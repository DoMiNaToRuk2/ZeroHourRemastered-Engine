/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// FILE: OpenALMilesShim.cpp
// 0 Hour Remastered (Phase 5 chunk 3): the Miles 6 calls MilesAudioManager uses, on OpenAL Soft. See OpenALMilesShim.h.
//
// How Miles' behaviour is kept (and where it cannot be measured without the game, marked "A/B"):
// - Voices: one OpenAL source per Miles 2-D or 3-D sample handle, allocated once like Miles' pools, so the voice
//   limits and the order handles are reused in are the manager's own (it keeps its stacks of free handles).
// - Completion: a service thread polls every 5 ms (Miles' timer runs at a similar rate) and calls the registered
//   end-of-sample / end-of-stream callback when a started, unpaused source has stopped. Unlike Miles the callback
//   runs WITHOUT the shim's lock held (Miles holds its own mutex), so a main thread that holds the file cache's
//   mutex and stops a sample can never deadlock against a callback that opens a file. A callback is dropped if
//   the handle was restarted, re-registered or released after the end was seen (generation check).
//   A callback that is already running when the main thread takes its handle away (removes its callback or
//   releases it, as the manager's releaseMilesHandles does) is "revoked" instead of waited for: every later call
//   it makes on that handle does nothing, so it cannot restart a sound on a handle that is back in the manager's
//   free pool. The manager keeps the PlayingAudio such a callback may still be reading alive until the callback
//   has returned (AIL_shim_callbacks_started / _finished). Nothing ever waits for a callback, so there is no
//   deadlock with the file cache's mutex.
// - Sound objects freed by the cache (AIL_mem_free_lock) are only marked dead; the service thread deletes them under
//   the shim lock after detaching every voice, and handles check that a sound object is still alive before use.
// - AIL_stop_sample / AIL_resume_sample are pause / resume, as in Miles; a stopped sample does not complete.
// - Volume: linear gain, as Miles 6's float volume. 2-D sounds and streams are played as direct stereo: a mono file
//   is duplicated to both channels at the given volume (A/B: Miles' centre pan law; MONO_2D_GAIN tunes it).
//   Pan is always 0.5 in the game; other values are stored and returned but not applied.
// - 3-D: no OpenAL distance attenuation (AL_NONE). The game fades 3-D volume by distance itself
//   (getEffectiveVolume) and passes Miles its min/max distances swapped (max, min), so Miles' own roll-off does not
//   start inside the game's audible range (A/B). Panning is OpenAL Soft's stereo panning from the listener's
//   orientation; Miles' left-handed up vector (0,0,-1) becomes OpenAL's (0,0,+1), which keeps left and right.
//   Doppler is off (the game never sets velocities).
// - Pitch: Miles' sample playback rate. AIL_set_sample_file / AIL_set_3D_sample_file reset the rate to the file's
//   rate, as Miles does; the manager sets the 2-D pitch shift before AIL_set_sample_file, so 2-D sounds play at
//   pitch 1, and 3-D sounds get the pitch shift (A/B).
// - Occlusion (3-D sounds off screen with a LowPassCutoff): an EFX low-pass with high-frequency gain 1-occlusion.
//   Like any other Miles 3-D sample property it is kept until set again (A/B).
// - The delay filter the manager attaches to 2-D samples is given mix 0 by the manager, so it is not rendered.
// - Lengths: AIL_open_stream accepts exactly the files Miles opens, and AIL_stream_ms_position reports Miles' length
//   to the millisecond (AudioFileFormat::milesLengthMS; proven against Miles for every game audio file).
// - Output: stereo, 44.1 kHz (AudioSettings.ini), HRTF off, no output limiter (Miles clips).
// - Movies: AIL_get_DirectSound_info returns a DirectSound object of our own, so the 32-bit Bink player
//   (BinkSoundUseDirectSound) keeps its sound; its speaker configuration also picks the provider, as with Miles.
// - MP3 (music, most speech) is decoded with FFmpeg's libavcodec when the build has it (RTS_OPENAL_MP3, set with the OpenAL
//   option whenever vcpkg's FFmpeg is found, or RTS_HAS_FFMPEG); without it,
//   an MP3 stream plays silence for its Miles length, so completion timing stays the same.

#include <windows.h>
#include <mmreg.h>
#include <dsound.h>

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>
#include <deque>
#include <set>
#include <algorithm>

#define AL_NO_PROTOTYPES
#define ALC_NO_PROTOTYPES
#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>
#include <AL/efx.h>

#if defined(RTS_HAS_FFMPEG) || defined(RTS_OPENAL_MP3)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
}
#endif

#include "OpenALAudioDevice/OpenALMilesShim.h"

extern HWND ApplicationHWnd;

namespace OpenALAudio
{

using namespace AudioFileFormat;

// Tunables (A/B against Miles).
static const float MONO_2D_GAIN = 1.0f;          // a mono 2-D sound, stream or briefing at pan 0.5: gain on each channel
static const DWORD SERVICE_PERIOD_MS = 5;
static const int STREAM_BUFFERS = 4;
static const size_t STREAM_CHUNK_FRAMES = 4096;  // ~93 ms at 44.1 kHz; 4 of them queued
static const S32 DEFAULT_SAMPLE_RATE = 22050;    // the rate a freshly initialised 2-D sample reports

//-------------------------------------------------------------------------------------------------
// OpenAL entry points (OpenAL32.dll is loaded by full path from the exe's folder)
//-------------------------------------------------------------------------------------------------
struct ALFunctions
{
	LPALCOPENDEVICE alcOpenDevice;
	LPALCCLOSEDEVICE alcCloseDevice;
	LPALCCREATECONTEXT alcCreateContext;
	LPALCDESTROYCONTEXT alcDestroyContext;
	LPALCMAKECONTEXTCURRENT alcMakeContextCurrent;
	LPALCISEXTENSIONPRESENT alcIsExtensionPresent;
	LPALCGETSTRING alcGetString;
	LPALGETERROR alGetError;
	LPALISEXTENSIONPRESENT alIsExtensionPresent;
	LPALGETPROCADDRESS alGetProcAddress;
	LPALGETSTRING alGetString;
	LPALDISTANCEMODEL alDistanceModel;
	LPALDOPPLERFACTOR alDopplerFactor;
	LPALLISTENERF alListenerf;
	LPALLISTENER3F alListener3f;
	LPALLISTENERFV alListenerfv;
	LPALGENSOURCES alGenSources;
	LPALDELETESOURCES alDeleteSources;
	LPALSOURCEI alSourcei;
	LPALSOURCEF alSourcef;
	LPALSOURCE3F alSource3f;
	LPALGETSOURCEI alGetSourcei;
	LPALSOURCEPLAY alSourcePlay;
	LPALSOURCESTOP alSourceStop;
	LPALSOURCEPAUSE alSourcePause;
	LPALSOURCEREWIND alSourceRewind;
	LPALSOURCEQUEUEBUFFERS alSourceQueueBuffers;
	LPALSOURCEUNQUEUEBUFFERS alSourceUnqueueBuffers;
	LPALGENBUFFERS alGenBuffers;
	LPALDELETEBUFFERS alDeleteBuffers;
	LPALBUFFERDATA alBufferData;
	// EFX (optional)
	LPALGENFILTERS alGenFilters;
	LPALDELETEFILTERS alDeleteFilters;
	LPALFILTERI alFilteri;
	LPALFILTERF alFilterf;
};

static ALFunctions al;
static HMODULE s_alModule = nullptr;
static bool s_alLoadTried = false;
static bool s_alLoaded = false;

static bool loadOpenAL()
{
	if (s_alLoadTried)
		return s_alLoaded;
	s_alLoadTried = true;

	wchar_t path[MAX_PATH * 2];
	DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
	if (n == 0 || n >= MAX_PATH * 2)
		return false;
	wchar_t *slash = wcsrchr(path, L'\\');
	if (!slash)
		return false;
	slash[1] = 0;
	if (wcslen(path) + 16 >= MAX_PATH * 2)
		return false;
#if defined(_WIN64)
	// 0 Hour Remastered (x64): the 64-bit DLL lives in GameData\x64, so it never clashes with a 32-bit OpenAL32.dll
	// next to the 32-bit exe in the shared GameData folder.
	wcscat_s(path, MAX_PATH * 2, L"x64\\OpenAL32.dll");
#else
	wcscat_s(path, MAX_PATH * 2, L"OpenAL32.dll");
#endif
	// Full path only: never a system-wide OpenAL32.dll (e.g. a hardware router) from the search path.
	s_alModule = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!s_alModule)
		return false;

	bool ok = true;
#define LOAD_AL(name) \
	al.name = reinterpret_cast<decltype(al.name)>(reinterpret_cast<void *>(GetProcAddress(s_alModule, #name))); \
	if (!al.name) ok = false;
	LOAD_AL(alcOpenDevice)
	LOAD_AL(alcCloseDevice)
	LOAD_AL(alcCreateContext)
	LOAD_AL(alcDestroyContext)
	LOAD_AL(alcMakeContextCurrent)
	LOAD_AL(alcIsExtensionPresent)
	LOAD_AL(alcGetString)
	LOAD_AL(alGetError)
	LOAD_AL(alIsExtensionPresent)
	LOAD_AL(alGetProcAddress)
	LOAD_AL(alGetString)
	LOAD_AL(alDistanceModel)
	LOAD_AL(alDopplerFactor)
	LOAD_AL(alListenerf)
	LOAD_AL(alListener3f)
	LOAD_AL(alListenerfv)
	LOAD_AL(alGenSources)
	LOAD_AL(alDeleteSources)
	LOAD_AL(alSourcei)
	LOAD_AL(alSourcef)
	LOAD_AL(alSource3f)
	LOAD_AL(alGetSourcei)
	LOAD_AL(alSourcePlay)
	LOAD_AL(alSourceStop)
	LOAD_AL(alSourcePause)
	LOAD_AL(alSourceRewind)
	LOAD_AL(alSourceQueueBuffers)
	LOAD_AL(alSourceUnqueueBuffers)
	LOAD_AL(alGenBuffers)
	LOAD_AL(alDeleteBuffers)
	LOAD_AL(alBufferData)
#undef LOAD_AL
	if (!ok) {
		FreeLibrary(s_alModule);
		s_alModule = nullptr;
		return false;
	}
	s_alLoaded = true;
	return true;
}

bool isOpenALAvailable()
{
	return loadOpenAL();
}

//-------------------------------------------------------------------------------------------------
// Objects
//-------------------------------------------------------------------------------------------------
static const uint32_t SOUND_MAGIC = 0x4C415A30; // "0ZAL"

/// A decoded file image held by the manager's AudioFileCache (what Miles keeps as the file in memory).
struct ShimSound
{
	uint32_t magic;
	uint32_t rate;
	uint16_t channels;   // 1 or 2
	uint16_t bits;       // 8 or 16
	std::vector<uint8_t> pcm;
	ALuint bufferNative; // as stored (3-D samples; stereo 2-D samples)
	ALuint buffer2D;     // mono duplicated to stereo, for 2-D samples
};

struct Voice
{
	ALuint source;
	ALuint filter;
	bool is3D;
	bool alive;
	void *userData[8];
	void *callback;       // AILSAMPLECB or AIL3DSAMPLECB
	ShimSound *sound;
	ALuint attached;
	F32 volume;
	F32 pan;
	S32 rate;
	S32 fileRate;
	bool mono2D;
	bool started;         // started and not yet seen to end
	bool paused;
	unsigned generation;
	F32 occlusion;
	F32 minDist, maxDist;
};

struct ShimSample
{
	Voice v;
};

struct Shim3DObject
{
	bool isListener;
};

struct Shim3DSample : Shim3DObject
{
	Voice v;
};

struct ShimDriver
{
	int dummy;
};

struct ShimQuickAudio
{
	ALuint source;
	ALuint buffer;
	bool mono;
};

/// Reads a file through the manager's file callbacks (TheFileSystem, so .big archives work).
struct FileIO
{
	void *handle;
	uint64_t pos;
	uint64_t size;
};

class StreamDecoder
{
public:
	virtual ~StreamDecoder() {}
	virtual bool open() = 0;
	virtual uint32_t rate() const = 0;
	/// True if the file is mono (its output is still stereo: the one channel on both sides).
	virtual bool sourceMono() const = 0;
	/// Interleaved stereo 16-bit frames; returns fewer than asked only at the end of the file.
	virtual size_t read(int16_t *out, size_t frames) = 0;
	virtual bool rewind() = 0;
};

struct ShimStream
{
	FileIO io;
	std::string name;
	bool isMp3;
	WavInfo wav;
	uint64_t mp3Start;
	int32_t totalMs;
	bool alive;
	bool hasAL;
	ALuint source;
	ALuint buffers[STREAM_BUFFERS];
	std::vector<ALuint> freeBuffers;
	std::deque<std::pair<ALuint, bool> > queued; // buffer, a pass of the file ends in it
	StreamDecoder *decoder;
	bool silent;                // no decoder: silence for the Miles length
	ULONGLONG silentStart;
	ULONGLONG silentElapsed;
	S32 loopCount;              // Miles' loop count: 0 = forever; remaining passes as heard
	S32 decodeLoops;            // remaining passes as decoded
	bool started;
	bool paused;
	bool decoderEOF;
	uint64_t passFrames;        // frames decoded since the last rewind
	F32 volume;
	F32 pan;
	AILSTREAMCB callback;
	unsigned generation;
};

//-------------------------------------------------------------------------------------------------
// Global state
//-------------------------------------------------------------------------------------------------
struct ShimState
{
	CRITICAL_SECTION lock;        // voices, streams, listener (recursive)
	CRITICAL_SECTION graveLock;   // leaf lock: freed sounds' buffers
	bool locksReady;

	ALCdevice *device;
	ALCcontext *context;
	bool efx;
	bool directChannels;
	ShimDriver driver;
	bool started;

	AIL_file_open_callback fileOpen;
	AIL_file_close_callback fileClose;
	AIL_file_seek_callback fileSeek;
	AIL_file_read_callback fileRead;

	std::vector<Voice *> voices;
	std::vector<ShimSample *> samples2D;
	std::vector<Shim3DSample *> samples3D;
	std::vector<ShimStream *> streams;
	std::vector<ShimStream *> closedStreams;
	std::set<ShimQuickAudio *> quickAudios;
	std::set<ShimSound *> liveSounds;
	std::vector<ShimSound *> deadSounds; // freed by the cache; deleted under the shim lock (graveLock guards the list)
	bool deferSoundDeletes;              // device running: freed sounds go to deadSounds (graveLock)

	Shim3DObject listener;
	bool listenerOpen;

	HANDLE thread;
	HANDLE stopEvent;
	DWORD serviceThreadId;

	// The end callback the service thread is running now (shim lock guards these).
	const void *cbHandle;        // its HSAMPLE / H3DSAMPLE / HSTREAM, or null
	bool cbRevoked;              // the main thread took the handle away meanwhile
	volatile LONG cbStarted;     // serial of the last callback started
	volatile LONG cbFinished;    // serial of the last callback finished

	HMODULE dsoundModule;
	IDirectSound *directSound;
};

static ShimState g;

static void initLocks()
{
	if (!g.locksReady) {
		InitializeCriticalSection(&g.lock);
		InitializeCriticalSection(&g.graveLock);
		g.locksReady = true;
		g.listener.isListener = true;
	}
}

struct ShimLock
{
	ShimLock() { EnterCriticalSection(&g.lock); }
	~ShimLock() { LeaveCriticalSection(&g.lock); }
};

static bool running()
{
	return g.started && g.context != nullptr;
}

/// Shim lock held. A thread other than the service thread is taking this handle away (callback removed, handle
/// released or stream closed): an end callback for it that is running now must not touch the handle any more.
static void revokeRunningCallback(const void *handle)
{
	if (handle && handle == g.cbHandle && GetCurrentThreadId() != g.serviceThreadId)
		g.cbRevoked = true;
}

/// Shim lock held. True for a call the service thread makes, from a revoked end callback, on that callback's own
/// handle: the call is dropped (the handle may already belong to another sound).
static bool droppedForRevokedCallback(const void *handle)
{
	return g.cbRevoked && handle == g.cbHandle && GetCurrentThreadId() == g.serviceThreadId;
}

//-------------------------------------------------------------------------------------------------
// File access through the manager's callbacks
//-------------------------------------------------------------------------------------------------
static bool fileOpen(const char *name, FileIO &io)
{
	io.handle = nullptr;
	io.pos = 0;
	io.size = 0;
	if (!g.fileOpen || !g.fileSeek || !g.fileRead || !g.fileClose)
		return false;
	void *h = nullptr;
	if (!g.fileOpen(name, &h) || !h)
		return false;
	io.handle = h;
	S32 end = g.fileSeek(h, 0, 2);
	io.size = end > 0 ? (uint64_t)end : 0;
	g.fileSeek(h, 0, 0);
	io.pos = 0;
	return true;
}

static void fileClose(FileIO &io)
{
	if (io.handle && g.fileClose)
		g.fileClose(io.handle);
	io.handle = nullptr;
}

static size_t fileReadAt(FileIO &io, uint64_t offset, void *dest, size_t bytes)
{
	if (!io.handle || offset >= io.size || bytes == 0)
		return 0;
	if (io.pos != offset) {
		g.fileSeek(io.handle, (S32)offset, 0);
		io.pos = offset;
	}
	U32 got = g.fileRead(io.handle, dest, (U32)bytes);
	io.pos += got;
	return got;
}

class FileByteReader : public ByteReader
{
public:
	explicit FileByteReader(FileIO &io) : m_io(io) {}
	virtual uint64_t size() { return m_io.size; }
	virtual size_t readAt(uint64_t offset, void *dest, size_t bytes) { return fileReadAt(m_io, offset, dest, bytes); }
private:
	FileIO &m_io;
};

static bool isMp3Name(const char *name)
{
	size_t n = strlen(name);
	return n >= 4 && _stricmp(name + n - 4, ".mp3") == 0;
}

//-------------------------------------------------------------------------------------------------
// Decoders (output: interleaved stereo 16-bit)
//-------------------------------------------------------------------------------------------------
static inline int16_t pcm8To16(uint8_t v)
{
	return (int16_t)(((int)v - 128) << 8);
}

/// PCM and IMA ADPCM WAV data, read in pieces through FileIO.
class WavStreamDecoder : public StreamDecoder
{
public:
	WavStreamDecoder(FileIO &io, const WavInfo &info) : m_io(io), m_info(info), m_pos(0), m_frame(0), m_totalFrames(0), m_pendingPos(0) {}
	virtual bool open()
	{
		const uint64_t avail64 = m_io.size > m_info.dataOffset ? m_io.size - m_info.dataOffset : 0;
		m_avail = (uint32_t)(std::min<uint64_t>)(avail64, m_info.dataLength);
		m_srcChannels = m_info.stereo ? 2 : 1;
		if (m_info.format == WAVE_FORMAT_PCM_) {
			const uint32_t unit = (uint32_t)(m_info.bits / 8) * m_srcChannels;
			if (unit == 0)
				return false;
			m_avail -= m_avail % unit;
			m_totalFrames = m_avail / unit;
		} else if (m_info.format == WAVE_FORMAT_IMA_ADPCM_) {
			if (m_info.blockAlign == 0 || m_info.samplesPerBlock == 0)
				return false;
			m_totalFrames = imaAdpcmOutputFrames(m_info, m_avail);
		} else {
			return false;
		}
		return true;
	}
	virtual uint32_t rate() const { return m_info.rate; }
	virtual bool sourceMono() const { return !m_info.stereo; }
	virtual bool rewind()
	{
		m_pos = 0;
		m_frame = 0;
		m_pending.clear();
		m_pendingPos = 0;
		return true;
	}
	virtual size_t read(int16_t *out, size_t frames)
	{
		size_t done = 0;
		while (done < frames && m_frame < m_totalFrames) {
			if (m_info.format == WAVE_FORMAT_PCM_) {
				const uint32_t unit = (uint32_t)(m_info.bits / 8) * m_srcChannels;
				size_t want = (std::min<size_t>)(frames - done, (size_t)(m_totalFrames - m_frame));
				want = (std::min<size_t>)(want, 8192);
				m_raw.resize(want * unit);
				size_t got = fileReadAt(m_io, m_info.dataOffset + m_pos, m_raw.data(), want * unit) / unit;
				if (got == 0) {
					m_frame = m_totalFrames;
					break;
				}
				convert(m_raw.data(), got, out + done * 2);
				m_pos += got * unit;
				m_frame += (uint32_t)got;
				done += got;
			} else {
				if (m_pendingPos >= m_pending.size()) {
					if (!decodeBlock())
						break;
				}
				size_t pendingFrames = (m_pending.size() - m_pendingPos) / 2;
				size_t take = (std::min)(pendingFrames, frames - done);
				memcpy(out + done * 2, m_pending.data() + m_pendingPos, take * 2 * sizeof(int16_t));
				m_pendingPos += take * 2;
				done += take;
			}
		}
		return done;
	}
private:
	void convert(const uint8_t *src, size_t frames, int16_t *dst)
	{
		for (size_t i = 0; i < frames; ++i) {
			int16_t l, r;
			if (m_info.bits == 8) {
				l = pcm8To16(src[i * m_srcChannels]);
				r = m_srcChannels == 2 ? pcm8To16(src[i * 2 + 1]) : l;
			} else {
				const uint8_t *p = src + i * 2 * m_srcChannels;
				l = (int16_t)(p[0] | (p[1] << 8));
				r = m_srcChannels == 2 ? (int16_t)(p[2] | (p[3] << 8)) : l;
			}
			dst[i * 2] = l;
			dst[i * 2 + 1] = r;
		}
	}
	bool decodeBlock()
	{
		if (m_frame >= m_totalFrames || m_pos >= m_avail)
			return false;
		const uint32_t blockBytes = (std::min<uint32_t>)(m_info.blockAlign, m_avail - (uint32_t)m_pos);
		m_raw.resize(blockBytes);
		size_t got = fileReadAt(m_io, m_info.dataOffset + m_pos, m_raw.data(), blockBytes);
		if (got == 0)
			return false;
		uint32_t frames = (std::min<uint32_t>)(m_info.samplesPerBlock, m_totalFrames - m_frame);
		std::vector<int16_t> pcm((size_t)frames * m_srcChannels);
		imaAdpcmDecode(m_info, m_raw.data(), (uint32_t)got, pcm.data(), frames);
		m_pending.resize((size_t)frames * 2);
		for (uint32_t i = 0; i < frames; ++i) {
			m_pending[i * 2] = pcm[i * m_srcChannels];
			m_pending[i * 2 + 1] = pcm[i * m_srcChannels + (m_srcChannels - 1)];
		}
		m_pendingPos = 0;
		m_pos += blockBytes;
		m_frame += frames;
		return true;
	}

	FileIO &m_io;
	WavInfo m_info;
	uint32_t m_avail;
	uint32_t m_srcChannels;
	uint64_t m_pos;
	uint32_t m_frame;
	uint32_t m_totalFrames;
	std::vector<uint8_t> m_raw;
	std::vector<int16_t> m_pending;
	size_t m_pendingPos;
};

#if defined(RTS_HAS_FFMPEG) || defined(RTS_OPENAL_MP3)
/// MPEG audio through libavcodec, fed from Miles' first frame (after any ID3 tag), with libavcodec's own parser.
class Mp3StreamDecoder : public StreamDecoder
{
public:
	Mp3StreamDecoder(FileIO &io, uint64_t start)
		: m_io(io), m_start(start), m_ctx(nullptr), m_parser(nullptr), m_pkt(nullptr), m_frame(nullptr),
		  m_rate(0), m_mono(false), m_pendingPos(0) {}
	virtual ~Mp3StreamDecoder()
	{
		if (m_parser)
			av_parser_close(m_parser);
		if (m_ctx)
			avcodec_free_context(&m_ctx);
		if (m_pkt)
			av_packet_free(&m_pkt);
		if (m_frame)
			av_frame_free(&m_frame);
	}
	virtual bool open()
	{
		const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_MP3);
		if (!codec)
			return false;
		m_codec = codec;
		m_pkt = av_packet_alloc();
		m_frame = av_frame_alloc();
		if (!m_pkt || !m_frame)
			return false;
		if (!startDecoder())
			return false;
		// Decode up to the first audio to learn the sample rate (the AL buffers need it).
		while (m_pending.empty()) {
			if (!decodeMore())
				break;
		}
		return m_rate > 0;
	}
	virtual uint32_t rate() const { return (uint32_t)m_rate; }
	virtual bool sourceMono() const { return m_mono; }
	virtual bool rewind()
	{
		const int rateKeep = m_rate;
		if (m_parser) {
			av_parser_close(m_parser);
			m_parser = nullptr;
		}
		if (m_ctx)
			avcodec_free_context(&m_ctx);
		m_pending.clear();
		m_pendingPos = 0;
		if (!startDecoder())
			return false;
		m_rate = rateKeep;
		return true;
	}
	virtual size_t read(int16_t *out, size_t frames)
	{
		size_t done = 0;
		while (done < frames) {
			if (m_pendingPos >= m_pending.size()) {
				m_pending.clear();
				m_pendingPos = 0;
				if (!decodeMore())
					break;
				continue;
			}
			size_t pendingFrames = (m_pending.size() - m_pendingPos) / 2;
			size_t take = (std::min)(pendingFrames, frames - done);
			memcpy(out + done * 2, m_pending.data() + m_pendingPos, take * 2 * sizeof(int16_t));
			m_pendingPos += take * 2;
			done += take;
		}
		return done;
	}
private:
	bool startDecoder()
	{
		m_ctx = avcodec_alloc_context3(m_codec);
		if (!m_ctx)
			return false;
		if (avcodec_open2(m_ctx, m_codec, nullptr) < 0)
			return false;
		m_parser = av_parser_init(AV_CODEC_ID_MP3);
		if (!m_parser)
			return false;
		m_filePos = m_start;
		m_inLen = 0;
		m_inPos = 0;
		m_fileEOF = false;
		m_parserFlushed = false;
		m_draining = false;
		m_drained = false;
		return true;
	}
	void appendFrame()
	{
		const int frames = m_frame->nb_samples;
		const int ch = m_frame->ch_layout.nb_channels;
		if (frames <= 0 || ch <= 0)
			return;
		if (m_rate == 0) {
			m_rate = m_frame->sample_rate;
			m_mono = (ch == 1);
		}
		const size_t base = m_pending.size();
		m_pending.resize(base + (size_t)frames * 2);
		int16_t *dst = m_pending.data() + base;
		const int c1 = ch > 1 ? 1 : 0;
		switch (m_frame->format) {
			case AV_SAMPLE_FMT_FLTP: {
				const float *l = (const float *)m_frame->extended_data[0];
				const float *r = (const float *)m_frame->extended_data[c1];
				for (int i = 0; i < frames; ++i) {
					dst[i * 2] = toS16(l[i]);
					dst[i * 2 + 1] = toS16(r[i]);
				}
				break;
			}
			case AV_SAMPLE_FMT_FLT: {
				const float *p = (const float *)m_frame->extended_data[0];
				for (int i = 0; i < frames; ++i) {
					dst[i * 2] = toS16(p[i * ch]);
					dst[i * 2 + 1] = toS16(p[i * ch + c1]);
				}
				break;
			}
			case AV_SAMPLE_FMT_S16P: {
				const int16_t *l = (const int16_t *)m_frame->extended_data[0];
				const int16_t *r = (const int16_t *)m_frame->extended_data[c1];
				for (int i = 0; i < frames; ++i) {
					dst[i * 2] = l[i];
					dst[i * 2 + 1] = r[i];
				}
				break;
			}
			case AV_SAMPLE_FMT_S16: {
				const int16_t *p = (const int16_t *)m_frame->extended_data[0];
				for (int i = 0; i < frames; ++i) {
					dst[i * 2] = p[i * ch];
					dst[i * 2 + 1] = p[i * ch + c1];
				}
				break;
			}
			default:
				memset(dst, 0, (size_t)frames * 2 * sizeof(int16_t));
				break;
		}
	}
	static int16_t toS16(float f)
	{
		float v = f * 32768.0f;
		if (v > 32767.0f) v = 32767.0f;
		if (v < -32768.0f) v = -32768.0f;
		return (int16_t)lrintf(v);
	}
	bool receiveAll()
	{
		bool any = false;
		for (;;) {
			int r = avcodec_receive_frame(m_ctx, m_frame);
			if (r < 0) {
				if (r == AVERROR_EOF)
					m_drained = true;
				break;
			}
			appendFrame();
			av_frame_unref(m_frame);
			any = true;
		}
		return any;
	}
	/// Decodes at least one more frame into m_pending; false at the end of the file.
	bool decodeMore()
	{
		for (;;) {
			if (m_drained)
				return false;
			if (m_draining) {
				return receiveAll();
			}
			if (m_inPos >= m_inLen && !m_fileEOF) {
				m_inLen = fileReadAt(m_io, m_filePos, m_in, IN_CHUNK);
				m_inPos = 0;
				m_filePos += m_inLen;
				if (m_inLen == 0)
					m_fileEOF = true;
				memset(m_in + m_inLen, 0, AV_INPUT_BUFFER_PADDING_SIZE);
			}
			uint8_t *data = nullptr;
			int size = 0;
			if (m_inPos < m_inLen) {
				int used = av_parser_parse2(m_parser, m_ctx, &data, &size, m_in + m_inPos, (int)(m_inLen - m_inPos), AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
				if (used < 0)
					return false;
				m_inPos += used;
			} else if (!m_parserFlushed) {
				av_parser_parse2(m_parser, m_ctx, &data, &size, nullptr, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
				m_parserFlushed = true;
			} else {
				avcodec_send_packet(m_ctx, nullptr);
				m_draining = true;
				continue;
			}
			if (size > 0) {
				m_pkt->data = data;
				m_pkt->size = size;
				// One MP3 packet gives at most one frame and every frame is taken at once, so the decoder never
				// refuses a packet (EAGAIN); a damaged packet is skipped.
				avcodec_send_packet(m_ctx, m_pkt);
				if (receiveAll())
					return true;
			}
		}
	}

	enum { IN_CHUNK = 16384 };
	FileIO &m_io;
	uint64_t m_start;
	const AVCodec *m_codec;
	AVCodecContext *m_ctx;
	AVCodecParserContext *m_parser;
	AVPacket *m_pkt;
	AVFrame *m_frame;
	int m_rate;
	bool m_mono;
	uint8_t m_in[IN_CHUNK + AV_INPUT_BUFFER_PADDING_SIZE];
	size_t m_inLen;
	size_t m_inPos;
	uint64_t m_filePos;
	bool m_fileEOF;
	bool m_parserFlushed;
	bool m_draining;
	bool m_drained;
	std::vector<int16_t> m_pending;
	size_t m_pendingPos;
};
#endif

static StreamDecoder *createDecoder(ShimStream *s)
{
	StreamDecoder *d = nullptr;
	if (s->isMp3) {
#if defined(RTS_HAS_FFMPEG) || defined(RTS_OPENAL_MP3)
		d = new Mp3StreamDecoder(s->io, s->mp3Start);
#endif
	} else {
		d = new WavStreamDecoder(s->io, s->wav);
	}
	if (d && !d->open()) {
		delete d;
		d = nullptr;
	}
	return d;
}

//-------------------------------------------------------------------------------------------------
// Sounds (the cache's file images)
//-------------------------------------------------------------------------------------------------
/// Shim lock held. Only a sound the cache has not freed is accepted (a freed one stays allocated until the service
/// thread deletes it under the shim lock, so the result can be used until the lock is released).
static ShimSound *toSound(const void *image)
{
	ShimSound *s = (ShimSound *)image;
	if (!s)
		return nullptr;
	initLocks();
	EnterCriticalSection(&g.graveLock);
	const bool live = g.liveSounds.count(s) != 0;
	LeaveCriticalSection(&g.graveLock);
	if (!live || s->magic != SOUND_MAGIC)
		return nullptr;
	return s;
}

static ALenum alFormat(int channels, int bits)
{
	if (channels == 2)
		return bits == 8 ? AL_FORMAT_STEREO8 : AL_FORMAT_STEREO16;
	return bits == 8 ? AL_FORMAT_MONO8 : AL_FORMAT_MONO16;
}

/// The buffer a voice plays the sound from (made on first use). Call with the shim lock held.
static ALuint soundBuffer(ShimSound *s, bool for2D)
{
	if (!running())
		return 0;
	const bool dup = for2D && s->channels == 1;
	ALuint &buf = dup ? s->buffer2D : s->bufferNative;
	if (buf)
		return buf;
	al.alGetError();
	al.alGenBuffers(1, &buf);
	if (al.alGetError() != AL_NO_ERROR) {
		buf = 0;
		return 0;
	}
	if (dup) {
		const size_t bytesPerSample = s->bits / 8;
		const size_t frames = s->pcm.size() / bytesPerSample;
		std::vector<uint8_t> stereo(frames * bytesPerSample * 2);
		for (size_t i = 0; i < frames; ++i) {
			memcpy(&stereo[i * bytesPerSample * 2], &s->pcm[i * bytesPerSample], bytesPerSample);
			memcpy(&stereo[i * bytesPerSample * 2 + bytesPerSample], &s->pcm[i * bytesPerSample], bytesPerSample);
		}
		al.alBufferData(buf, alFormat(2, s->bits), stereo.data(), (ALsizei)stereo.size(), (ALsizei)s->rate);
	} else {
		al.alBufferData(buf, alFormat(s->channels, s->bits), s->pcm.data(), (ALsizei)s->pcm.size(), (ALsizei)s->rate);
	}
	if (al.alGetError() != AL_NO_ERROR) {
		al.alDeleteBuffers(1, &buf);
		buf = 0;
	}
	return buf;
}

static ShimSound *newSound(uint32_t rate, uint16_t channels, uint16_t bits)
{
	ShimSound *s = new ShimSound;
	s->magic = SOUND_MAGIC;
	s->rate = rate ? rate : 22050;
	s->channels = channels;
	s->bits = bits;
	s->bufferNative = 0;
	s->buffer2D = 0;
	initLocks();
	EnterCriticalSection(&g.graveLock);
	g.liveSounds.insert(s);
	LeaveCriticalSection(&g.graveLock);
	return s;
}

S32 AIL_WAV_info(const void *fileImage, size_t fileBytes, AILSOUNDINFO *info)
{
	memset(info, 0, sizeof(*info));
	if (!fileImage)
		return 0;
	MemoryReader reader(fileImage, fileBytes);
	WavInfo w;
	if (!parseWav(reader, w))
		return 0;
	info->wav = w;
	info->fileBytes = fileBytes;
	info->format = w.format;
	info->initial_ptr = fileImage;
	info->data_ptr = (const uint8_t *)fileImage + w.dataOffset;
	info->data_len = w.dataLength;
	info->rate = w.rate;
	info->bits = w.bits;
	info->channels = w.channels;
	info->block_size = w.blockAlign;
	const uint64_t avail64 = fileBytes > w.dataOffset ? fileBytes - w.dataOffset : 0;
	const uint32_t avail = (uint32_t)(std::min<uint64_t>)(avail64, w.dataLength);
	if (w.format == WAVE_FORMAT_IMA_ADPCM_) {
		info->samples = imaAdpcmOutputFrames(w, avail);
	} else {
		const uint32_t unit = (uint32_t)(w.bits / 8) * (w.stereo ? 2 : 1);
		info->samples = unit ? w.dataLength / unit : 0;
	}
	return 1;
}

S32 AIL_decompress_ADPCM(const AILSOUNDINFO *info, void **outImage, U32 *outSize)
{
	*outImage = nullptr;
	*outSize = 0;
	if (!info || info->wav.format != WAVE_FORMAT_IMA_ADPCM_ || !info->initial_ptr)
		return 0;
	const WavInfo &w = info->wav;
	const uint64_t avail64 = info->fileBytes > w.dataOffset ? info->fileBytes - w.dataOffset : 0;
	const uint32_t avail = (uint32_t)(std::min<uint64_t>)(avail64, w.dataLength);
	const uint32_t frames = imaAdpcmOutputFrames(w, avail);
	const uint16_t ch = w.stereo ? 2 : 1;
	ShimSound *s = newSound(w.rate, ch, 16);
	s->pcm.resize((size_t)frames * 2 * ch);
	if (frames)
		imaAdpcmDecode(w, (const uint8_t *)info->initial_ptr + w.dataOffset, avail, (int16_t *)s->pcm.data(), frames);
	*outImage = s;
	*outSize = (U32)(44 + (uint64_t)frames * 2 * ch);
	return 1;
}

S32 AIL_shim_load_PCM(const AILSOUNDINFO *info, void **outImage)
{
	*outImage = nullptr;
	if (!info || info->wav.format != WAVE_FORMAT_PCM_ || !info->initial_ptr)
		return 0;
	const WavInfo &w = info->wav;
	const uint16_t ch = w.stereo ? 2 : 1;
	const uint32_t unit = (uint32_t)(w.bits / 8) * ch;
	if (unit == 0)
		return 0;
	const uint64_t avail64 = info->fileBytes > w.dataOffset ? info->fileBytes - w.dataOffset : 0;
	uint32_t bytes = (uint32_t)(std::min<uint64_t>)(avail64, w.dataLength);
	bytes -= bytes % unit;
	ShimSound *s = newSound(w.rate, ch, w.bits);
	s->pcm.assign((const uint8_t *)info->initial_ptr + w.dataOffset, (const uint8_t *)info->initial_ptr + w.dataOffset + bytes);
	*outImage = s;
	return 1;
}

void AIL_mem_free_lock(void *ptr)
{
	if (!ptr)
		return;
	initLocks();
	// Leaf lock only: the cache calls this with its own mutex held. While the device runs, the sound is only
	// marked dead; the service thread (or shut-down) deletes it and its buffers under the shim lock, after any
	// voice still holding it lets go, so a voice call that is using it under the shim lock right now stays safe.
	ShimSound *s = (ShimSound *)ptr;
	bool deleteNow = false;
	EnterCriticalSection(&g.graveLock);
	if (g.liveSounds.erase(s) != 0) {
		if (g.deferSoundDeletes)
			g.deadSounds.push_back(s);
		else
			deleteNow = true; // no device: no voice or buffer can refer to it
	}
	LeaveCriticalSection(&g.graveLock);
	if (deleteNow) {
		s->magic = 0;
		delete s;
	}
}

U32 AIL_shim_callbacks_started()
{
	return (U32)InterlockedCompareExchange(&g.cbStarted, 0, 0);
}

U32 AIL_shim_callbacks_finished()
{
	return (U32)InterlockedCompareExchange(&g.cbFinished, 0, 0);
}

bool AIL_shim_in_revoked_callback()
{
	if (!g.locksReady)
		return false;
	ShimLock lock;
	return g.cbRevoked && g.cbHandle != nullptr && GetCurrentThreadId() == g.serviceThreadId;
}

/// Detaches every voice from freed sounds, then deletes their buffers and the sounds. Shim lock held.
static void processDeadBuffers()
{
	std::vector<ShimSound *> dead;
	EnterCriticalSection(&g.graveLock);
	dead.swap(g.deadSounds);
	LeaveCriticalSection(&g.graveLock);
	if (dead.empty())
		return;
	for (size_t i = 0; i < dead.size(); ++i) {
		ShimSound *s = dead[i];
		for (size_t k = 0; k < g.voices.size(); ++k) {
			Voice *v = g.voices[k];
			if (v->sound == s || (v->attached != 0 && (v->attached == s->bufferNative || v->attached == s->buffer2D))) {
				if (running()) {
					al.alSourceStop(v->source);
					al.alSourcei(v->source, AL_BUFFER, 0);
				}
				v->attached = 0;
				v->sound = nullptr;
				v->started = false;
			}
		}
		if (running()) {
			if (s->bufferNative)
				al.alDeleteBuffers(1, &s->bufferNative);
			if (s->buffer2D)
				al.alDeleteBuffers(1, &s->buffer2D);
		}
		s->magic = 0;
		delete s;
	}
	if (running())
		al.alGetError();
}

//-------------------------------------------------------------------------------------------------
// Voices
//-------------------------------------------------------------------------------------------------
static void applyGain(Voice *v)
{
	float gain = v->volume < 0.0f ? 0.0f : v->volume;
	if (v->mono2D)
		gain *= MONO_2D_GAIN;
	al.alSourcef(v->source, AL_GAIN, gain);
}

static void applyPitch(Voice *v)
{
	float pitch = 1.0f;
	if (v->fileRate > 0 && v->rate > 0)
		pitch = (float)v->rate / (float)v->fileRate;
	if (pitch < 0.01f) pitch = 0.01f;
	if (pitch > 16.0f) pitch = 16.0f;
	al.alSourcef(v->source, AL_PITCH, pitch);
}

static void applyOcclusion(Voice *v)
{
	if (!g.efx || !v->filter)
		return;
	if (v->occlusion > 0.0f) {
		float hf = 1.0f - v->occlusion;
		if (hf < 0.0f) hf = 0.0f;
		if (hf > 1.0f) hf = 1.0f;
		al.alFilterf(v->filter, AL_LOWPASS_GAIN, 1.0f);
		al.alFilterf(v->filter, AL_LOWPASS_GAINHF, hf);
		al.alSourcei(v->source, AL_DIRECT_FILTER, (ALint)v->filter);
	} else {
		al.alSourcei(v->source, AL_DIRECT_FILTER, AL_FILTER_NULL);
	}
}

static Voice *newVoice(bool is3D)
{
	Voice *v = new Voice;
	memset(v, 0, sizeof(*v));
	v->is3D = is3D;
	v->alive = true;
	v->volume = 1.0f;
	v->pan = 0.5f;
	v->rate = DEFAULT_SAMPLE_RATE;
	al.alGetError();
	al.alGenSources(1, &v->source);
	if (al.alGetError() != AL_NO_ERROR) {
		delete v;
		return nullptr;
	}
	if (is3D) {
		al.alSourcei(v->source, AL_SOURCE_RELATIVE, AL_FALSE);
		al.alSourcef(v->source, AL_ROLLOFF_FACTOR, 0.0f);
		if (g.efx) {
			al.alGenFilters(1, &v->filter);
			if (al.alGetError() == AL_NO_ERROR)
				al.alFilteri(v->filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
			else
				v->filter = 0;
		}
	} else {
		al.alSourcei(v->source, AL_SOURCE_RELATIVE, AL_TRUE);
		al.alSource3f(v->source, AL_POSITION, 0.0f, 0.0f, 0.0f);
		al.alSourcef(v->source, AL_ROLLOFF_FACTOR, 0.0f);
		if (g.directChannels)
			al.alSourcei(v->source, AL_DIRECT_CHANNELS_SOFT, AL_TRUE);
	}
	g.voices.push_back(v);
	return v;
}

static void voiceStopAndDetach(Voice *v)
{
	al.alSourceStop(v->source);
	al.alSourcei(v->source, AL_BUFFER, 0);
	v->attached = 0;
	v->sound = nullptr;
	v->started = false;
	v->paused = false;
}

static bool voiceSetFile(Voice *v, const void *image)
{
	voiceStopAndDetach(v);
	++v->generation;
	ShimSound *s = toSound(image);
	if (!s)
		return false;
	const bool for2D = !v->is3D;
	ALuint buf = soundBuffer(s, for2D);
	v->sound = s;
	v->mono2D = for2D && s->channels == 1;
	v->fileRate = (S32)s->rate;
	v->rate = (S32)s->rate; // Miles: setting the file resets the playback rate to the file's
	if (buf) {
		al.alSourcei(v->source, AL_BUFFER, (ALint)buf);
		v->attached = buf;
	}
	applyGain(v);
	applyPitch(v);
	return true;
}

static void voiceStart(Voice *v)
{
	++v->generation;
	al.alSourceStop(v->source);
	al.alSourceRewind(v->source);
	al.alSourcePlay(v->source);
	v->started = true;
	v->paused = false;
}

static void voicePause(Voice *v)
{
	if (v->started && !v->paused) {
		al.alSourcePause(v->source);
		v->paused = true;
	}
}

static void voiceResume(Voice *v)
{
	if (v->started && v->paused) {
		v->paused = false;
		ALint state = 0;
		al.alGetSourcei(v->source, AL_SOURCE_STATE, &state);
		if (state == AL_PAUSED)
			al.alSourcePlay(v->source);
	}
}

static Voice *voiceOf(HSAMPLE s) { return s ? &s->v : nullptr; }
static Voice *voiceOf3D(H3DSAMPLE s) { return (s && !s->isListener) ? &static_cast<Shim3DSample *>(s)->v : nullptr; }

//-------------------------------------------------------------------------------------------------
// Streams
//-------------------------------------------------------------------------------------------------
static void streamReleaseAL(ShimStream *s)
{
	if (!s->hasAL)
		return;
	if (running()) {
		al.alSourceStop(s->source);
		al.alSourcei(s->source, AL_BUFFER, 0);
		al.alDeleteSources(1, &s->source);
		al.alDeleteBuffers(STREAM_BUFFERS, s->buffers);
		al.alGetError();
	}
	s->hasAL = false;
	s->queued.clear();
	s->freeBuffers.clear();
}

static bool streamEnsureAL(ShimStream *s)
{
	if (s->hasAL)
		return true;
	if (!running())
		return false;
	al.alGetError();
	al.alGenSources(1, &s->source);
	if (al.alGetError() != AL_NO_ERROR)
		return false;
	al.alGenBuffers(STREAM_BUFFERS, s->buffers);
	if (al.alGetError() != AL_NO_ERROR) {
		al.alDeleteSources(1, &s->source);
		return false;
	}
	al.alSourcei(s->source, AL_SOURCE_RELATIVE, AL_TRUE);
	al.alSource3f(s->source, AL_POSITION, 0.0f, 0.0f, 0.0f);
	al.alSourcef(s->source, AL_ROLLOFF_FACTOR, 0.0f);
	if (g.directChannels)
		al.alSourcei(s->source, AL_DIRECT_CHANNELS_SOFT, AL_TRUE);
	s->hasAL = true;
	return true;
}

static void streamApplyGain(ShimStream *s)
{
	if (s->hasAL) {
		float gain = s->volume < 0.0f ? 0.0f : s->volume;
		if (s->decoder && s->decoder->sourceMono())
			gain *= MONO_2D_GAIN;
		al.alSourcef(s->source, AL_GAIN, gain);
	}
}

/// Decodes and queues into every free buffer. Shim lock held.
static void streamFill(ShimStream *s)
{
	if (!s->decoder)
		return;
	static std::vector<int16_t> chunk;
	chunk.resize(STREAM_CHUNK_FRAMES * 2);
	while (!s->freeBuffers.empty() && !s->decoderEOF) {
		size_t have = 0;
		bool endsPass = false;
		while (have < STREAM_CHUNK_FRAMES) {
			size_t got = s->decoder->read(chunk.data() + have * 2, STREAM_CHUNK_FRAMES - have);
			have += got;
			s->passFrames += got;
			if (have >= STREAM_CHUNK_FRAMES)
				break;
			// end of this pass of the file
			if (s->decodeLoops == 0 || s->decodeLoops > 1) {
				if (s->passFrames == 0 || !s->decoder->rewind()) {
					s->decoderEOF = true; // an empty file is not looped forever
					break;
				}
				if (s->decodeLoops > 1)
					--s->decodeLoops;
				s->passFrames = 0;
				endsPass = true;
				continue;
			}
			s->decoderEOF = true;
			break;
		}
		if (have == 0)
			break;
		ALuint b = s->freeBuffers.back();
		s->freeBuffers.pop_back();
		al.alBufferData(b, AL_FORMAT_STEREO16, chunk.data(), (ALsizei)(have * 2 * sizeof(int16_t)), (ALsizei)s->decoder->rate());
		al.alSourceQueueBuffers(s->source, 1, &b);
		s->queued.push_back(std::make_pair(b, endsPass));
	}
}

/// Keeps a started stream fed; returns true when it has just finished (all passes heard).
static bool streamService(ShimStream *s)
{
	if (!s->alive || !s->started || s->paused)
		return false;
	if (s->silent) {
		const ULONGLONG now = GetTickCount64();
		const ULONGLONG elapsed = s->silentElapsed + (now - s->silentStart);
		if (elapsed < (ULONGLONG)(s->totalMs > 0 ? s->totalMs : 0))
			return false;
		if (s->loopCount == 0 || s->loopCount > 1) {
			if (s->loopCount > 1)
				--s->loopCount;
			s->silentElapsed = 0;
			s->silentStart = now;
			return false;
		}
		s->started = false;
		return true;
	}
	if (!s->hasAL)
		return false;
	ALint processed = 0;
	al.alGetSourcei(s->source, AL_BUFFERS_PROCESSED, &processed);
	while (processed-- > 0 && !s->queued.empty()) {
		ALuint b = 0;
		al.alSourceUnqueueBuffers(s->source, 1, &b);
		const bool endsPass = s->queued.front().second;
		s->queued.pop_front();
		if (endsPass && s->loopCount > 1)
			--s->loopCount;
		s->freeBuffers.push_back(b);
	}
	streamFill(s);
	ALint state = 0;
	al.alGetSourcei(s->source, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING) {
		if (!s->queued.empty()) {
			al.alSourcePlay(s->source); // first start, or an underrun
		} else if (s->decoderEOF || !s->decoder) {
			s->started = false;
			return true;
		}
	}
	return false;
}

//-------------------------------------------------------------------------------------------------
// Service thread
//-------------------------------------------------------------------------------------------------
struct PendingCallback
{
	Voice *voice;
	ShimStream *stream;
	unsigned generation;
	void *handle;
};

static void serviceTick()
{
	std::vector<PendingCallback> pending;
	{
		ShimLock lock;
		if (!running())
			return;
		// Streams closed since the last tick: no callback in flight can refer to them any more.
		for (size_t i = 0; i < g.closedStreams.size(); ++i)
			delete g.closedStreams[i];
		g.closedStreams.clear();

		processDeadBuffers();

		for (size_t i = 0; i < g.samples2D.size(); ++i) {
			Voice *v = &g.samples2D[i]->v;
			if (!v->alive || !v->started || v->paused)
				continue;
			ALint state = 0;
			al.alGetSourcei(v->source, AL_SOURCE_STATE, &state);
			if (state == AL_STOPPED || state == AL_INITIAL) {
				v->started = false;
				if (v->callback) {
					PendingCallback p = { v, nullptr, v->generation, g.samples2D[i] };
					pending.push_back(p);
				}
			}
		}
		for (size_t i = 0; i < g.samples3D.size(); ++i) {
			Voice *v = &g.samples3D[i]->v;
			if (!v->alive || !v->started || v->paused)
				continue;
			ALint state = 0;
			al.alGetSourcei(v->source, AL_SOURCE_STATE, &state);
			if (state == AL_STOPPED || state == AL_INITIAL) {
				v->started = false;
				if (v->callback) {
					PendingCallback p = { v, nullptr, v->generation, static_cast<Shim3DObject *>(g.samples3D[i]) };
					pending.push_back(p);
				}
			}
		}
		for (size_t i = 0; i < g.streams.size(); ++i) {
			ShimStream *s = g.streams[i];
			if (streamService(s) && s->callback) {
				PendingCallback p = { nullptr, s, s->generation, s };
				pending.push_back(p);
			}
		}
	}

	for (size_t i = 0; i < pending.size(); ++i) {
		const PendingCallback &p = pending[i];
		void *cb = nullptr;
		{
			ShimLock lock;
			if (p.voice) {
				if (p.voice->alive && p.voice->generation == p.generation && !p.voice->started)
					cb = p.voice->callback;
			} else if (p.stream->alive && p.stream->generation == p.generation && !p.stream->started) {
				cb = (void *)p.stream->callback;
			}
			if (cb) {
				// From here on the main thread revokes this callback instead of it acting on a handle taken away.
				g.cbHandle = p.handle;
				g.cbRevoked = false;
				InterlockedIncrement(&g.cbStarted);
			}
		}
		if (!cb)
			continue;
		if (p.stream)
			((AILSTREAMCB)cb)((HSTREAM)p.handle);
		else if (p.voice->is3D)
			((AIL3DSAMPLECB)cb)((H3DSAMPLE)p.handle);
		else
			((AILSAMPLECB)cb)((HSAMPLE)p.handle);
		{
			ShimLock lock;
			g.cbHandle = nullptr;
			g.cbRevoked = false;
			InterlockedExchange(&g.cbFinished, g.cbStarted);
		}
	}
}

static DWORD WINAPI serviceThreadMain(LPVOID)
{
	while (WaitForSingleObject(g.stopEvent, SERVICE_PERIOD_MS) == WAIT_TIMEOUT)
		serviceTick();
	return 0;
}

//-------------------------------------------------------------------------------------------------
// Start-up / shut-down
//-------------------------------------------------------------------------------------------------
char *AIL_set_redist_directory(const char *dir)
{
	return const_cast<char *>(dir);
}

int AIL_startup()
{
	initLocks();
	return loadOpenAL() ? 1 : 0;
}

int AIL_quick_startup(int useDigital, int useMidi, U32 outputRate, int outputBits, int outputChannels)
{
	initLocks();
	if (!useDigital || !loadOpenAL())
		return 0;
	ShimLock lock;
	if (g.started)
		return 1;

	g.device = al.alcOpenDevice(nullptr);
	if (!g.device)
		return 0;

	std::vector<ALCint> attrs;
	attrs.push_back(ALC_FREQUENCY);
	attrs.push_back((ALCint)(outputRate ? outputRate : 44100));
	attrs.push_back(ALC_MONO_SOURCES);
	attrs.push_back(128);
	attrs.push_back(ALC_STEREO_SOURCES);
	attrs.push_back(32);
	if (al.alcIsExtensionPresent(g.device, "ALC_SOFT_HRTF")) {
		attrs.push_back(ALC_HRTF_SOFT);
		attrs.push_back(ALC_FALSE);
	}
	if (al.alcIsExtensionPresent(g.device, "ALC_SOFT_output_mode")) {
		// Miles' quick start-up opens a stereo (or mono) device; keep that.
		attrs.push_back(ALC_OUTPUT_MODE_SOFT);
		attrs.push_back(outputChannels == 1 ? ALC_MONO_SOFT : ALC_STEREO_BASIC_SOFT);
	}
	if (al.alcIsExtensionPresent(g.device, "ALC_SOFT_output_limiter")) {
		attrs.push_back(ALC_OUTPUT_LIMITER_SOFT);
		attrs.push_back(ALC_FALSE);
	}
	attrs.push_back(0);
	g.context = al.alcCreateContext(g.device, attrs.data());
	if (!g.context) {
		al.alcCloseDevice(g.device);
		g.device = nullptr;
		return 0;
	}
	al.alcMakeContextCurrent(g.context);
	al.alGetError();

	g.directChannels = al.alIsExtensionPresent("AL_SOFT_direct_channels") != AL_FALSE;
	g.efx = false;
	if (al.alcIsExtensionPresent(g.device, "ALC_EXT_EFX")) {
		al.alGenFilters = reinterpret_cast<LPALGENFILTERS>(al.alGetProcAddress("alGenFilters"));
		al.alDeleteFilters = reinterpret_cast<LPALDELETEFILTERS>(al.alGetProcAddress("alDeleteFilters"));
		al.alFilteri = reinterpret_cast<LPALFILTERI>(al.alGetProcAddress("alFilteri"));
		al.alFilterf = reinterpret_cast<LPALFILTERF>(al.alGetProcAddress("alFilterf"));
		g.efx = al.alGenFilters && al.alDeleteFilters && al.alFilteri && al.alFilterf;
	}

	al.alDistanceModel(AL_NONE);
	al.alDopplerFactor(0.0f);
	al.alListenerf(AL_GAIN, 1.0f);
	al.alListener3f(AL_POSITION, 0.0f, 0.0f, 0.0f);
	const ALfloat orientation[6] = { 0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f };
	al.alListenerfv(AL_ORIENTATION, orientation);

	g.started = true;
	EnterCriticalSection(&g.graveLock);
	g.deferSoundDeletes = true;
	LeaveCriticalSection(&g.graveLock);
	g.stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	g.serviceThreadId = 0;
	g.thread = CreateThread(nullptr, 0, serviceThreadMain, nullptr, 0, &g.serviceThreadId); // runs once we unlock
	if (g.thread)
		SetThreadPriority(g.thread, THREAD_PRIORITY_HIGHEST); // short work every 5 ms; must not starve behind the game
	return 1;
}

void AIL_quick_handles(HDIGDRIVER *dig, HMDIDRIVER *mdi, HDLSDEVICE *dls)
{
	if (dig)
		*dig = running() ? &g.driver : nullptr;
	if (mdi)
		*mdi = nullptr;
	if (dls)
		*dls = nullptr;
}

void AIL_set_file_callbacks(AIL_file_open_callback opencb, AIL_file_close_callback closecb, AIL_file_seek_callback seekcb, AIL_file_read_callback readcb)
{
	g.fileOpen = opencb;
	g.fileClose = closecb;
	g.fileSeek = seekcb;
	g.fileRead = readcb;
}

void AIL_shutdown()
{
	if (!g.locksReady)
		return;
	if (g.thread) {
		SetEvent(g.stopEvent);
		WaitForSingleObject(g.thread, INFINITE);
		CloseHandle(g.thread);
		g.thread = nullptr;
	}
	g.serviceThreadId = 0;
	if (g.stopEvent) {
		CloseHandle(g.stopEvent);
		g.stopEvent = nullptr;
	}

	ShimLock lock;
	if (g.started) {
		for (size_t i = 0; i < g.streams.size(); ++i) {
			ShimStream *s = g.streams[i];
			streamReleaseAL(s);
			delete s->decoder;
			s->decoder = nullptr;
			fileClose(s->io);
			s->alive = false;
			g.closedStreams.push_back(s);
		}
		g.streams.clear();
		for (std::set<ShimQuickAudio *>::iterator it = g.quickAudios.begin(); it != g.quickAudios.end(); ++it) {
			al.alSourceStop((*it)->source);
			al.alDeleteSources(1, &(*it)->source);
			al.alDeleteBuffers(1, &(*it)->buffer);
			delete *it;
		}
		g.quickAudios.clear();
		for (size_t i = 0; i < g.voices.size(); ++i) {
			Voice *v = g.voices[i];
			al.alSourceStop(v->source);
			al.alSourcei(v->source, AL_BUFFER, 0);
			al.alDeleteSources(1, &v->source);
			if (v->filter)
				al.alDeleteFilters(1, &v->filter);
		}
		processDeadBuffers();
		// Sounds still in the manager's cache lose their buffers (the cache frees them later, deleted at once
		// from now on).
		EnterCriticalSection(&g.graveLock);
		for (std::set<ShimSound *>::iterator it = g.liveSounds.begin(); it != g.liveSounds.end(); ++it) {
			if ((*it)->bufferNative)
				al.alDeleteBuffers(1, &(*it)->bufferNative);
			if ((*it)->buffer2D)
				al.alDeleteBuffers(1, &(*it)->buffer2D);
			(*it)->bufferNative = 0;
			(*it)->buffer2D = 0;
		}
		g.deferSoundDeletes = false;
		std::vector<ShimSound *> late;
		late.swap(g.deadSounds); // freed after processDeadBuffers took the list
		LeaveCriticalSection(&g.graveLock);
		for (size_t i = 0; i < late.size(); ++i) {
			if (late[i]->bufferNative)
				al.alDeleteBuffers(1, &late[i]->bufferNative);
			if (late[i]->buffer2D)
				al.alDeleteBuffers(1, &late[i]->buffer2D);
			late[i]->magic = 0;
			delete late[i];
		}
		al.alGetError();
		al.alcMakeContextCurrent(nullptr);
		al.alcDestroyContext(g.context);
		al.alcCloseDevice(g.device);
		g.context = nullptr;
		g.device = nullptr;
		g.started = false;
	}
	for (size_t i = 0; i < g.closedStreams.size(); ++i)
		delete g.closedStreams[i];
	g.closedStreams.clear();
	for (size_t i = 0; i < g.samples2D.size(); ++i)
		delete g.samples2D[i];
	for (size_t i = 0; i < g.samples3D.size(); ++i)
		delete g.samples3D[i];
	g.samples2D.clear();
	g.samples3D.clear();
	g.voices.clear();
	g.listenerOpen = false;
	if (g.directSound) {
		g.directSound->Release();
		g.directSound = nullptr;
	}
}

void AIL_MSS_version(char *buffer, U32 bufferSize)
{
	if (buffer && bufferSize)
		_snprintf_s(buffer, bufferSize, _TRUNCATE, "OpenAL Soft (0 Hour Remastered)");
}

S32 AIL_get_timer_highest_delay()
{
	return 0;
}

void AIL_get_DirectSound_info(HSAMPLE sample, AILLPDIRECTSOUND *lplpDS, AILLPDIRECTSOUNDBUFFER *lplpDSB)
{
	if (lplpDSB)
		*lplpDSB = nullptr;
	if (!lplpDS)
		return;
	*lplpDS = nullptr;
	if (!running())
		return;
	if (!g.directSound) {
		if (!g.dsoundModule)
			g.dsoundModule = LoadLibraryW(L"dsound.dll");
		typedef HRESULT (WINAPI *PFN_DirectSoundCreate)(LPCGUID, LPDIRECTSOUND *, LPUNKNOWN);
		PFN_DirectSoundCreate create = g.dsoundModule ?
			reinterpret_cast<PFN_DirectSoundCreate>(reinterpret_cast<void *>(GetProcAddress(g.dsoundModule, "DirectSoundCreate"))) : nullptr;
		IDirectSound *ds = nullptr;
		if (create && SUCCEEDED(create(nullptr, &ds, nullptr)) && ds) {
			HWND hwnd = ApplicationHWnd ? ApplicationHWnd : GetDesktopWindow();
			ds->SetCooperativeLevel(hwnd, DSSCL_PRIORITY);
			g.directSound = ds;
		}
	}
	*lplpDS = g.directSound;
}

//-------------------------------------------------------------------------------------------------
// Providers (the names and the ones that open, as Miles 6.x lists them on Windows; see tools/audio)
//-------------------------------------------------------------------------------------------------
struct ProviderEntry
{
	const char *name;
	bool opens;
};

static const ProviderEntry s_providers[] = {
	{ "Aureal A3D Interactive (TM)", false },
	{ "Aureal A3D 2.0 (TM)", false },
	{ "DirectSound3D Software Emulation", true },
	{ "DirectSound3D Hardware Support", false },
	{ "DirectSound3D 7+ Software - Pan and Volume", true },
	{ "DirectSound3D 7+ Software - Light HRTF", false },
	{ "DirectSound3D 7+ Software - Full HRTF", false },
	{ "Creative Labs EAX 3 (TM)", false },
	{ "Creative Labs EAX 2 (TM)", false },
	{ "Creative Labs EAX (TM)", false },
	{ "RAD Game Tools RSX 3D Audio", true },
	{ "Dolby Surround", true },
	{ "Miles Fast 2D Positional Audio", true },
};
static const unsigned PROVIDER_COUNT = sizeof(s_providers) / sizeof(s_providers[0]);

static const char *const s_filters[] = {
	"Autopan Filter", "BandPass Filter", "Capture Filter", "Chorus Filter", "Compressor Filter", "Flange Filter",
	"HighPass Filter", "Lagrangian Interpolator", "Mono Delay Filter", "Stereo Delay Filter", "Parametric EQ Filter",
	"Phaser Filter", "Resonator EQ Filter", "Ring Modulator Filter", "ShelvingEQ Filter", "Dolby Surround Filter",
};
static const unsigned FILTER_COUNT = sizeof(s_filters) / sizeof(s_filters[0]);

int AIL_enumerate_3D_providers(HPROENUM *next, HPROVIDER *dest, char **name)
{
	if (!next || *next >= PROVIDER_COUNT)
		return 0;
	const unsigned i = *next;
	*dest = (HPROVIDER)(uintptr_t)(0x100 + i);
	*name = const_cast<char *>(s_providers[i].name);
	++*next;
	return 1;
}

S32 AIL_open_3D_provider(HPROVIDER lib)
{
	const uintptr_t i = (uintptr_t)lib - 0x100;
	if (i >= PROVIDER_COUNT)
		return 1;
	return (s_providers[i].opens && running()) ? 0 : 8;
}

void AIL_close_3D_provider(HPROVIDER)
{
}

void AIL_set_3D_speaker_type(HPROVIDER, S32)
{
	// Output stays stereo whatever the speaker type (Miles' quick start-up output is stereo too).
}

int AIL_enumerate_filters(HPROENUM *next, HPROVIDER *dest, char **name)
{
	if (!next || *next >= FILTER_COUNT)
		return 0;
	const unsigned i = *next;
	*dest = (HPROVIDER)(uintptr_t)(0x200 + i);
	*name = const_cast<char *>(s_filters[i]);
	++*next;
	return 1;
}

H3DPOBJECT AIL_open_3D_listener(HPROVIDER)
{
	initLocks();
	ShimLock lock;
	g.listenerOpen = true;
	if (running()) {
		al.alListener3f(AL_POSITION, 0.0f, 0.0f, 0.0f);
	}
	return &g.listener;
}

void AIL_close_3D_listener(H3DPOBJECT)
{
	if (!g.locksReady)
		return;
	ShimLock lock;
	g.listenerOpen = false;
}

void AIL_set_3D_orientation(H3DPOBJECT obj, F32 xFace, F32 yFace, F32 zFace, F32 xUp, F32 yUp, F32 zUp)
{
	if (!obj || !obj->isListener)
		return;
	ShimLock lock;
	if (!running())
		return;
	// Miles is left-handed, OpenAL right-handed: the same front with the up vector negated gives the same
	// right-hand side (Miles: right = up x front; OpenAL: right = front x up).
	const ALfloat o[6] = { xFace, yFace, zFace, -xUp, -yUp, -zUp };
	al.alListenerfv(AL_ORIENTATION, o);
}

void AIL_set_3D_position(H3DPOBJECT obj, F32 x, F32 y, F32 z)
{
	if (!obj)
		return;
	ShimLock lock;
	if (!running())
		return;
	if (obj->isListener) {
		al.alListener3f(AL_POSITION, x, y, z);
	} else {
		if (droppedForRevokedCallback(obj))
			return;
		Voice *v = voiceOf3D(obj);
		al.alSource3f(v->source, AL_POSITION, x, y, z);
	}
}

//-------------------------------------------------------------------------------------------------
// 2-D samples
//-------------------------------------------------------------------------------------------------
HSAMPLE AIL_allocate_sample_handle(HDIGDRIVER dig)
{
	if (!dig)
		return nullptr;
	ShimLock lock;
	if (!running())
		return nullptr;
	// A released handle is reused first (its source is kept).
	for (size_t i = 0; i < g.samples2D.size(); ++i) {
		if (!g.samples2D[i]->v.alive) {
			Voice &v = g.samples2D[i]->v;
			v.alive = true;
			v.callback = nullptr;
			v.volume = 1.0f;
			v.pan = 0.5f;
			v.rate = DEFAULT_SAMPLE_RATE;
			memset(v.userData, 0, sizeof(v.userData));
			++v.generation;
			return g.samples2D[i];
		}
	}
	Voice *v = newVoice(false);
	if (!v)
		return nullptr;
	g.voices.pop_back();
	ShimSample *s = new ShimSample;
	s->v = *v;
	delete v;
	g.voices.push_back(&s->v);
	g.samples2D.push_back(s);
	return s;
}

void AIL_release_sample_handle(HSAMPLE s)
{
	Voice *v = voiceOf(s);
	if (!v)
		return;
	ShimLock lock;
	revokeRunningCallback(s);
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voiceStopAndDetach(v);
	v->callback = nullptr;
	v->alive = false;
	++v->generation;
}

void AIL_init_sample(HSAMPLE s)
{
	Voice *v = voiceOf(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (!running())
		return;
	voiceStopAndDetach(v);
	++v->generation;
	v->callback = nullptr;
	v->volume = 1.0f;
	v->pan = 0.5f;
	v->rate = DEFAULT_SAMPLE_RATE;
	v->fileRate = 0;
	v->mono2D = false;
	applyGain(v);
	applyPitch(v);
}

void AIL_set_sample_user_data(HSAMPLE s, U32 index, void *value)
{
	if (s && index < 8)
		s->v.userData[index] = value;
}

void *AIL_sample_user_data(HSAMPLE s, U32 index)
{
	return (s && index < 8) ? s->v.userData[index] : nullptr;
}

AILSAMPLECB AIL_register_EOS_callback(HSAMPLE s, AILSAMPLECB cb)
{
	Voice *v = voiceOf(s);
	if (!v)
		return nullptr;
	ShimLock lock;
	if (!cb)
		revokeRunningCallback(s);
	if (droppedForRevokedCallback(s))
		return nullptr;
	AILSAMPLECB old = (AILSAMPLECB)v->callback;
	v->callback = (void *)cb;
	if (!cb)
		++v->generation;
	return old;
}

S32 AIL_set_sample_file(HSAMPLE s, const void *fileImage, S32)
{
	Voice *v = voiceOf(s);
	if (!v)
		return 0;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return 0;
	if (!running())
		return 0;
	return voiceSetFile(v, fileImage) ? 1 : 0;
}

void AIL_start_sample(HSAMPLE s)
{
	Voice *v = voiceOf(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voiceStart(v);
}

void AIL_stop_sample(HSAMPLE s)
{
	Voice *v = voiceOf(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voicePause(v);
}

void AIL_resume_sample(HSAMPLE s)
{
	Voice *v = voiceOf(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voiceResume(v);
}

void AIL_set_sample_volume_pan(HSAMPLE s, F32 volume, F32 pan)
{
	Voice *v = voiceOf(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	v->volume = volume;
	v->pan = pan;
	if (running())
		applyGain(v);
}

void AIL_sample_volume_pan(HSAMPLE s, F32 *volume, F32 *pan)
{
	Voice *v = voiceOf(s);
	ShimLock lock;
	if (volume)
		*volume = v ? v->volume : 0.0f;
	if (pan)
		*pan = v ? v->pan : 0.5f;
}

S32 AIL_sample_playback_rate(HSAMPLE s)
{
	Voice *v = voiceOf(s);
	if (!v)
		return 0;
	ShimLock lock;
	return v->rate;
}

void AIL_set_sample_playback_rate(HSAMPLE s, S32 rate)
{
	Voice *v = voiceOf(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	v->rate = rate;
	if (running())
		applyPitch(v);
}

HPROVIDER AIL_set_sample_processor(HSAMPLE, SAMPLESTAGE, HPROVIDER)
{
	return nullptr;
}

void AIL_set_filter_sample_preference(HSAMPLE, const char *, const void *)
{
}

//-------------------------------------------------------------------------------------------------
// 3-D samples
//-------------------------------------------------------------------------------------------------
H3DSAMPLE AIL_allocate_3D_sample_handle(HPROVIDER)
{
	ShimLock lock;
	if (!running())
		return nullptr;
	for (size_t i = 0; i < g.samples3D.size(); ++i) {
		if (!g.samples3D[i]->v.alive) {
			Voice &v = g.samples3D[i]->v;
			v.alive = true;
			v.callback = nullptr;
			v.volume = 1.0f;
			v.rate = DEFAULT_SAMPLE_RATE;
			v.occlusion = 0.0f;
			memset(v.userData, 0, sizeof(v.userData));
			++v.generation;
			applyOcclusion(&v);
			return g.samples3D[i];
		}
	}
	Voice *v = newVoice(true);
	if (!v)
		return nullptr;
	g.voices.pop_back();
	Shim3DSample *s = new Shim3DSample;
	s->isListener = false;
	s->v = *v;
	delete v;
	g.voices.push_back(&s->v);
	g.samples3D.push_back(s);
	return s;
}

void AIL_release_3D_sample_handle(H3DSAMPLE s)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	revokeRunningCallback(s);
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voiceStopAndDetach(v);
	v->callback = nullptr;
	v->alive = false;
	++v->generation;
}

void AIL_set_3D_user_data(H3DSAMPLE s, U32 index, void *value)
{
	Voice *v = voiceOf3D(s);
	if (v && index < 8)
		v->userData[index] = value;
}

void *AIL_3D_user_data(H3DSAMPLE s, U32 index)
{
	Voice *v = voiceOf3D(s);
	return (v && index < 8) ? v->userData[index] : nullptr;
}

AIL3DSAMPLECB AIL_register_3D_EOS_callback(H3DSAMPLE s, AIL3DSAMPLECB cb)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return nullptr;
	ShimLock lock;
	if (!cb)
		revokeRunningCallback(s);
	if (droppedForRevokedCallback(s))
		return nullptr;
	AIL3DSAMPLECB old = (AIL3DSAMPLECB)v->callback;
	v->callback = (void *)cb;
	if (!cb)
		++v->generation;
	return old;
}

S32 AIL_set_3D_sample_file(H3DSAMPLE s, const void *fileImage)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return 0;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return 0;
	if (!running())
		return 0;
	return voiceSetFile(v, fileImage) ? 1 : 0;
}

void AIL_start_3D_sample(H3DSAMPLE s)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voiceStart(v);
}

void AIL_stop_3D_sample(H3DSAMPLE s)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voicePause(v);
}

void AIL_resume_3D_sample(H3DSAMPLE s)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (running())
		voiceResume(v);
}

void AIL_set_3D_sample_volume(H3DSAMPLE s, F32 volume)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	v->volume = volume;
	if (running())
		applyGain(v);
}

S32 AIL_3D_sample_playback_rate(H3DSAMPLE s)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return 0;
	ShimLock lock;
	return v->rate;
}

void AIL_set_3D_sample_playback_rate(H3DSAMPLE s, S32 rate)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	v->rate = rate;
	if (running())
		applyPitch(v);
}

void AIL_set_3D_sample_distances(H3DSAMPLE s, F32 maxDist, F32 minDist)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	v->maxDist = maxDist;
	v->minDist = minDist;
}

void AIL_set_3D_sample_occlusion(H3DSAMPLE s, F32 occlusion)
{
	Voice *v = voiceOf3D(s);
	if (!v)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	v->occlusion = occlusion;
	if (running())
		applyOcclusion(v);
}

//-------------------------------------------------------------------------------------------------
// Streams
//-------------------------------------------------------------------------------------------------
HSTREAM AIL_open_stream(HDIGDRIVER dig, const char *fileName, S32)
{
	if (!dig || !fileName || !running())
		return nullptr;
	ShimStream *s = new ShimStream;
	if (!fileOpen(fileName, s->io)) {
		delete s;
		return nullptr;
	}
	FileByteReader reader(s->io);
	int32_t ms = 0;
	if (!milesLengthMS(fileName, reader, ms)) {
		fileClose(s->io);
		delete s;
		return nullptr;
	}
	s->name = fileName;
	s->isMp3 = isMp3Name(fileName);
	memset(&s->wav, 0, sizeof(s->wav));
	s->mp3Start = 0;
	if (s->isMp3) {
		Mp3Header h;
		uint64_t off = 0;
		if (findMilesFirstMp3Frame(reader, off, h))
			s->mp3Start = off;
	} else {
		parseWav(reader, s->wav);
	}
	s->totalMs = ms;
	s->alive = true;
	s->hasAL = false;
	s->source = 0;
	memset(s->buffers, 0, sizeof(s->buffers));
	s->decoder = nullptr;
	s->silent = false;
	s->silentStart = 0;
	s->silentElapsed = 0;
	s->loopCount = 1;
	s->decodeLoops = 1;
	s->started = false;
	s->paused = false;
	s->decoderEOF = false;
	s->passFrames = 0;
	s->volume = 1.0f;
	s->pan = 0.5f;
	s->callback = nullptr;
	s->generation = 0;

	ShimLock lock;
	g.streams.push_back(s);
	return s;
}

void AIL_close_stream(HSTREAM s)
{
	if (!s)
		return;
	ShimLock lock;
	revokeRunningCallback(s);
	if (droppedForRevokedCallback(s))
		return;
	std::vector<ShimStream *>::iterator it = std::find(g.streams.begin(), g.streams.end(), s);
	if (it == g.streams.end())
		return;
	g.streams.erase(it);
	streamReleaseAL(s);
	delete s->decoder;
	s->decoder = nullptr;
	fileClose(s->io);
	s->alive = false;
	s->started = false;
	s->callback = nullptr;
	++s->generation;
	if (g.thread)
		g.closedStreams.push_back(s); // deleted by the service thread once no callback can be in flight
	else
		delete s;
}

void AIL_start_stream(HSTREAM s)
{
	if (!s)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (!s->alive || !running())
		return;
	++s->generation;
	s->paused = false;
	s->decoderEOF = false;
	s->passFrames = 0;
	s->decodeLoops = s->loopCount;
	if (!s->decoder && !s->silent) {
		s->decoder = createDecoder(s);
		if (!s->decoder)
			s->silent = true;
	} else if (s->decoder) {
		s->decoder->rewind();
	}
	if (s->silent) {
		s->silentStart = GetTickCount64();
		s->silentElapsed = 0;
		s->started = true;
		return;
	}
	if (!streamEnsureAL(s)) {
		s->silent = true;
		s->silentStart = GetTickCount64();
		s->silentElapsed = 0;
		s->started = true;
		return;
	}
	al.alSourceStop(s->source);
	al.alSourcei(s->source, AL_BUFFER, 0);
	s->queued.clear();
	s->freeBuffers.assign(s->buffers, s->buffers + STREAM_BUFFERS);
	streamApplyGain(s);
	streamFill(s);
	if (!s->queued.empty())
		al.alSourcePlay(s->source);
	s->started = true;
}

void AIL_pause_stream(HSTREAM s, S32 onOff)
{
	if (!s)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	if (!s->alive || !s->started || !running())
		return;
	if (onOff) {
		if (s->paused)
			return;
		s->paused = true;
		if (s->silent)
			s->silentElapsed += GetTickCount64() - s->silentStart;
		else if (s->hasAL)
			al.alSourcePause(s->source);
	} else {
		if (!s->paused)
			return;
		s->paused = false;
		if (s->silent)
			s->silentStart = GetTickCount64();
		else if (s->hasAL && !s->queued.empty())
			al.alSourcePlay(s->source);
	}
}

AILSTREAMCB AIL_register_stream_callback(HSTREAM s, AILSTREAMCB cb)
{
	if (!s)
		return nullptr;
	ShimLock lock;
	if (!cb)
		revokeRunningCallback(s);
	if (droppedForRevokedCallback(s))
		return nullptr;
	AILSTREAMCB old = s->callback;
	s->callback = cb;
	if (!cb)
		++s->generation;
	return old;
}

void AIL_set_stream_volume_pan(HSTREAM s, F32 volume, F32 pan)
{
	if (!s)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	s->volume = volume;
	s->pan = pan;
	if (running())
		streamApplyGain(s);
}

void AIL_stream_volume_pan(HSTREAM s, F32 *volume, F32 *pan)
{
	ShimLock lock;
	if (volume)
		*volume = s ? s->volume : 0.0f;
	if (pan)
		*pan = s ? s->pan : 0.5f;
}

void AIL_set_stream_loop_count(HSTREAM s, S32 count)
{
	if (!s)
		return;
	ShimLock lock;
	if (droppedForRevokedCallback(s))
		return;
	s->loopCount = count;
	s->decodeLoops = count;
}

S32 AIL_stream_loop_count(HSTREAM s)
{
	if (!s)
		return 0;
	ShimLock lock;
	return s->loopCount;
}

void AIL_stream_ms_position(HSTREAM s, S32 *totalMilliseconds, S32 *currentMilliseconds)
{
	if (totalMilliseconds)
		*totalMilliseconds = s ? s->totalMs : 0;
	if (currentMilliseconds)
		*currentMilliseconds = 0;
}

//-------------------------------------------------------------------------------------------------
// Quick API: the whole file decoded into one buffer, played once on its own 2-D source.
//-------------------------------------------------------------------------------------------------
static bool decodeWholeFile(const char *fileName, std::vector<int16_t> &stereo, uint32_t &rate, bool &mono)
{
	ShimStream tmp;
	if (!fileOpen(fileName, tmp.io))
		return false;
	FileByteReader reader(tmp.io);
	tmp.isMp3 = isMp3Name(fileName);
	tmp.mp3Start = 0;
	memset(&tmp.wav, 0, sizeof(tmp.wav));
	bool ok = true;
	if (tmp.isMp3) {
		Mp3Header h;
		uint64_t off = 0;
		ok = findMilesFirstMp3Frame(reader, off, h);
		tmp.mp3Start = off;
	} else {
		ok = parseWav(reader, tmp.wav);
	}
	StreamDecoder *d = ok ? createDecoder(&tmp) : nullptr;
	if (d) {
		rate = d->rate();
		mono = d->sourceMono();
		const size_t CH = 16384;
		for (;;) {
			const size_t base = stereo.size();
			stereo.resize(base + CH * 2);
			const size_t got = d->read(stereo.data() + base, CH);
			stereo.resize(base + got * 2);
			if (got < CH)
				break;
		}
		delete d;
	}
	fileClose(tmp.io);
	return d != nullptr && !stereo.empty();
}

HAUDIO AIL_quick_load_and_play(const char *fileName, U32 loopCount, S32)
{
	if (!fileName || !running())
		return nullptr;
	std::vector<int16_t> pcm;
	uint32_t rate = 0;
	bool mono = false;
	if (!decodeWholeFile(fileName, pcm, rate, mono))
		return nullptr;
	ShimLock lock;
	if (!running())
		return nullptr;
	ShimQuickAudio *q = new ShimQuickAudio;
	q->mono = mono;
	al.alGetError();
	al.alGenSources(1, &q->source);
	al.alGenBuffers(1, &q->buffer);
	if (al.alGetError() != AL_NO_ERROR) {
		delete q;
		return nullptr;
	}
	al.alBufferData(q->buffer, AL_FORMAT_STEREO16, pcm.data(), (ALsizei)(pcm.size() * sizeof(int16_t)), (ALsizei)rate);
	al.alSourcei(q->source, AL_SOURCE_RELATIVE, AL_TRUE);
	al.alSource3f(q->source, AL_POSITION, 0.0f, 0.0f, 0.0f);
	al.alSourcef(q->source, AL_ROLLOFF_FACTOR, 0.0f);
	if (g.directChannels)
		al.alSourcei(q->source, AL_DIRECT_CHANNELS_SOFT, AL_TRUE);
	al.alSourcei(q->source, AL_BUFFER, (ALint)q->buffer);
	al.alSourcei(q->source, AL_LOOPING, loopCount == 0 ? AL_TRUE : AL_FALSE);
	al.alSourcePlay(q->source);
	g.quickAudios.insert(q);
	return q;
}

void AIL_quick_set_volume(HAUDIO audio, F32 volume, F32)
{
	if (!audio)
		return;
	ShimLock lock;
	if (running() && g.quickAudios.count(audio))
		al.alSourcef(audio->source, AL_GAIN, (volume < 0.0f ? 0.0f : volume) * (audio->mono ? MONO_2D_GAIN : 1.0f));
}

void AIL_quick_unload(HAUDIO audio)
{
	if (!audio)
		return;
	ShimLock lock;
	if (!g.quickAudios.count(audio))
		return;
	g.quickAudios.erase(audio);
	if (running()) {
		al.alSourceStop(audio->source);
		al.alDeleteSources(1, &audio->source);
		al.alDeleteBuffers(1, &audio->buffer);
	}
	delete audio;
}

} // namespace OpenALAudio
