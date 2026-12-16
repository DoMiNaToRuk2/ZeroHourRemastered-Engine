/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 TheSuperHackers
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

//////// RemasterFFmpegVideoPlayer.cpp ///////////////////////////
// Stephan Vedder, April 2025
// 0 Hour Remastered (Phase 5 chunk 4): reworked so every caller sees what BinkVideoPlayer gives it.
// docs/FFMPEG_VIDEO.md lists each Bink behaviour the game relies on and how this file reproduces it.
/////////////////////////////////////////////////

//----------------------------------------------------------------------------
//         Includes
//----------------------------------------------------------------------------

#include "Lib/BaseType.h"
#include "VideoDevice/FFmpeg/RemasterFFmpegVideoPlayer.h"
#include "VideoDevice/FFmpeg/RemasterFFmpegFile.h"
#include "VideoDevice/FFmpeg/FFmpegMovieAudio.h"
#include "Common/AudioAffect.h"
#include "Common/RemasterComfort.h"	// 0 Hour Remastered: RemasterMasterVolume
#include "Common/GameAudio.h"
#include "Common/GameMemory.h"
#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "Common/Registry.h"
#include "Common/FileSystem.h"
#include "Common/File.h"

#if !defined(_WIN64)
#include "VideoDevice/Bink/BinkVideoPlayer.h"
#endif
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log): our own movies' close line

extern "C" {
	#include <libavcodec/avcodec.h>
	#include <libavformat/avformat.h>
	#include <libavutil/avutil.h>
	#include <libavutil/channel_layout.h>
	#include <libavutil/mem.h>
	#include <libavutil/opt.h>
	#include <libavutil/pixdesc.h>
	#include <libswresample/swresample.h>
	#include <libswscale/swscale.h>
}

#include <math.h>
#include <string.h>

#if defined(RTS_FFMPEG_DELAYLOAD)
#include <windows.h>
#include <delayimp.h>
#endif

#if defined(RTS_FFMPEG_DELAYLOAD) && defined(_WIN64)
// 0 Hour Remastered (x64): the 64-bit FFmpeg DLLs live in GameData\x64 (next to the 64-bit OpenAL32.dll), so they
// never clash with 32-bit FFmpeg DLLs of the same names next to a 32-bit exe in the shared GameData folder. The
// delay-load helper asks this hook first; FFmpeg's own DLLs load each other from the same folder
// (LOAD_WITH_ALTERED_SEARCH_PATH). Any other delay-loaded DLL (the MSVC runtime satellites) loads as before.
static FARPROC WINAPI zhrMediaDelayLoadHook(unsigned dliNotify, PDelayLoadInfo pdli)
{
	if (dliNotify != dliNotePreLoadLibrary || pdli == nullptr || pdli->szDll == nullptr)
		return nullptr;
	const char *name = pdli->szDll;
	if (_strnicmp(name, "av", 2) != 0 && _strnicmp(name, "sw", 2) != 0)
		return nullptr;
	wchar_t path[MAX_PATH * 2];
	DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
	if (n == 0 || n >= MAX_PATH * 2)
		return nullptr;
	wchar_t *slash = wcsrchr(path, L'\\');
	if (slash == nullptr)
		return nullptr;
	slash[1] = 0;
	size_t len = wcslen(path);
	if (wcscat_s(path, MAX_PATH * 2, L"x64\\") != 0)
		return nullptr;
	len += 4;
	if (MultiByteToWideChar(CP_ACP, 0, name, -1, path + len, (int)(MAX_PATH * 2 - len)) == 0)
		return nullptr;
	return reinterpret_cast<FARPROC>(LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH));
}
extern "C" const PfnDliHook __pfnDliNotifyHook2 = zhrMediaDelayLoadHook;
#endif


//----------------------------------------------------------------------------
//         Defines
//----------------------------------------------------------------------------
#define VIDEO_LANG_PATH_FORMAT "Data/%s/Movies/%s.%s"
#define VIDEO_PATH	"Data\\Movies"
#define VIDEO_EXT		"bik"

namespace
{
	// Picture conversion. Bink 1 stores BT.601 YUV 4:2:0; FFmpeg's decoder does not state the range, and
	// swscale's default for that is the limited (16-235) range. The A/B capture test against Bink (see
	// docs/FFMPEG_VIDEO.md) decides whether Bink used the full range; switch this constant if it did.
	const int kMovieSourceFullRange = 0;
	// No scaling ever happens (the buffer is the movie's size); the flags only pick the chroma upsampling.
	// swscale has full chroma interpolation for the 24/32-bit outputs only, so the 16-bit buffers are filled from
	// the same 32-bit conversion (see RemasterFFmpegVideoStream::frameRender) and show the same colours, cut to 5/6 bits.
	const int kMovieSwsFlags = SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT;

	// A stream more than this far behind its clock (the game stalled, the window was minimised) restarts its
	// clock at the current frame instead of racing through the missed frames.
	const double kMaxLagSeconds = 1.0;
	// Sound that would come this late after the output ran dry is dropped so picture and sound stay together.
	const double kAudioLateSeconds = 0.02;

	// Reads the licence strings of the five FFmpeg libraries. The DLLs are delay-loaded (RTS_FFMPEG_DELAYLOAD), so
	// these are the first FFmpeg calls and they load the DLLs; a missing DLL or a missing export (a different
	// FFmpeg version) is caught here and means "no FFmpeg" instead of a crash. No C++ objects in this function:
	// __try cannot be mixed with object unwinding.
	Bool readFFmpegLicences(const char **licences)
	{
#if defined(RTS_FFMPEG_DELAYLOAD)
		__try
		{
#endif
			licences[0] = avutil_license();
			licences[1] = avcodec_license();
			licences[2] = avformat_license();
			licences[3] = swscale_license();
			licences[4] = swresample_license();
			return true;
#if defined(RTS_FFMPEG_DELAYLOAD)
		}
		__except (GetExceptionCode() == VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND)
			|| GetExceptionCode() == VcppException(ERROR_SEVERITY_ERROR, ERROR_PROC_NOT_FOUND)
			? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
		{
			return false;
		}
#endif
	}

	// 0 Hour Remastered: our own movies (entries named "ZHR_<name>.<ext>", e.g. the logo intro ZHR_LogoIntro.mp4) carry
	// their real file extension; every game movie entry is a bare name that gets ".bik", exactly as before.
	AsciiString movieFileName(const AsciiString &filename)
	{
		AsciiString name = filename;
		if (!(filename.startsWith("ZHR_") && strchr(filename.str(), '.') != nullptr))
		{
			name.concat('.');
			name.concat(VIDEO_EXT);
		}
		return name;
	}

	File *openMovieFile(const char *path)
	{
		// BinkOpen read loose files only; TheFileSystem also finds them, and a movie a mod packs in a .big too.
		return TheFileSystem->openFile(path, File::READ | File::BINARY);
	}
}

//----------------------------------------------------------------------------
//         Public Functions
//----------------------------------------------------------------------------


//============================================================================
// RemasterFFmpegVideoPlayer::RemasterFFmpegVideoPlayer
//============================================================================

RemasterFFmpegVideoPlayer::RemasterFFmpegVideoPlayer()
{

}

//============================================================================
// RemasterFFmpegVideoPlayer::~RemasterFFmpegVideoPlayer
//============================================================================

RemasterFFmpegVideoPlayer::~RemasterFFmpegVideoPlayer()
{
	deinit();
}

//============================================================================
// RemasterFFmpegVideoPlayer::init
//============================================================================

void	RemasterFFmpegVideoPlayer::init()
{
	// Need to load the stuff from the ini file.
	VideoPlayer::init();

	initializeBinkWithMiles();
}

//============================================================================
// RemasterFFmpegVideoPlayer::deinit
//============================================================================

void RemasterFFmpegVideoPlayer::deinit()
{
	if (TheAudio)
		TheAudio->releaseHandleForBink();
	m_soundAllowed = false;
	closeAllStreams();
	FFmpegMovieAudio_Shutdown();
	VideoPlayer::deinit();
}

//============================================================================
// RemasterFFmpegVideoPlayer::reset
//============================================================================

void	RemasterFFmpegVideoPlayer::reset()
{
	VideoPlayer::reset();
}

//============================================================================
// RemasterFFmpegVideoPlayer::update
//============================================================================

void	RemasterFFmpegVideoPlayer::update()
{
	VideoPlayer::update();

}

//============================================================================
// RemasterFFmpegVideoPlayer::loseFocus
//============================================================================

void	RemasterFFmpegVideoPlayer::loseFocus()
{
	VideoPlayer::loseFocus();
}

//============================================================================
// RemasterFFmpegVideoPlayer::regainFocus
//============================================================================

void	RemasterFFmpegVideoPlayer::regainFocus()
{
	VideoPlayer::regainFocus();
}

//============================================================================
// RemasterFFmpegVideoPlayer::calculateMovieAudioVolume
//============================================================================

Int RemasterFFmpegVideoPlayer::calculateMovieAudioVolume( Real volume )
{
	// Same as BinkVideoPlayer: never let volume go to 0, as Bink would interpret that as "play at full volume".
	Int mod = (Int) ((volume * 0.8f) * 100) + 1;
	return (32768*mod)/100;
}

//============================================================================
// movieGainFromBinkVolume
//============================================================================

// 0 Hour Remastered: Bink does not play its volume (0..32768) as a linear gain. Measured in the game (Bink vs FFmpeg
// A/B, aligned loopback recordings at speech volume 10, 35, 70 and 100): Bink's level is 1.045 * (v/32768)^(5/3)
// of the FFmpeg output at gain 1, within 0.05 dB at every setting (the same volume^(5/3) law Miles uses).
static Real movieGainFromBinkVolume( Int binkVolume )
{
	if ( binkVolume <= 0 )
		return 0.0f;
	// 0 Hour Remastered (comfort options): the master volume scales movie sound too (exactly 1 at the default 100).
	const Real v = binkVolume / 32768.0f * RemasterMasterVolume_LevelFromPercent(RemasterMasterVolume_Percent());
	Real gain = 1.045f * powf( v, 5.0f / 3.0f );
	return gain > 1.0f ? 1.0f : gain;
}

//============================================================================
// RemasterFFmpegVideoPlayer::setVolume
//============================================================================

void RemasterFFmpegVideoPlayer::setVolume( Real volume )
{
	// Push the new volume to every open stream's audio output (BinkSetVolume on every stream before).
	const Real gain = movieGainFromBinkVolume( calculateMovieAudioVolume( volume ) );
	for ( VideoStreamInterface* stream = firstStream(); stream != nullptr; stream = stream->next() )
	{
		static_cast<RemasterFFmpegVideoStream*>( stream )->setGain( gain );
	}
}

//============================================================================
// RemasterFFmpegVideoPlayer::createStream
//============================================================================

VideoStreamInterface* RemasterFFmpegVideoPlayer::createStream( File* file )
{

	if ( file == nullptr )
	{
		return nullptr;
	}

	RemasterFFmpegFile* ffmpegHandle = NEW RemasterFFmpegFile();
	if(!ffmpegHandle->open(file))
	{
		delete ffmpegHandle;
		return nullptr;
	}

	const Real gain = movieGainFromBinkVolume( calculateMovieAudioVolume( TheAudio->getVolume(AudioAffect_Speech) ) );
	RemasterFFmpegVideoStream *stream = NEW RemasterFFmpegVideoStream(ffmpegHandle, m_soundAllowed, gain);

	stream->m_next = m_firstStream;
	stream->m_player = this;
	m_firstStream = stream;

	return stream;
}

//============================================================================
// RemasterFFmpegVideoPlayer::open
//============================================================================

VideoStreamInterface*	RemasterFFmpegVideoPlayer::open( AsciiString movieTitle )
{
	VideoStreamInterface*	stream = nullptr;

	const Video* pVideo = getVideo(movieTitle);
	if (pVideo) {
		DEBUG_LOG(("RemasterFFmpegVideoPlayer::open() - About to open movie file"));
		const AsciiString fileName = movieFileName(pVideo->m_filename);	// name + ".bik" (our ZHR_ movies: as given)

		// The same three places, in the same order, as BinkVideoPlayer::open.
		if (TheGlobalData->m_modDir.isNotEmpty())
		{
			char filePath[ _MAX_PATH ];
			snprintf( filePath, ARRAY_SIZE(filePath), "%s%s\\%s", TheGlobalData->m_modDir.str(), VIDEO_PATH, fileName.str() );
			File* file = openMovieFile(filePath);
			DEBUG_ASSERTLOG(!file, ("opened movie file %s", filePath));
			if (file)
			{
				stream = createStream( file );
				if (stream)
					return stream;
			}
		}

		char localizedFilePath[ _MAX_PATH ];
		snprintf( localizedFilePath, ARRAY_SIZE(localizedFilePath), "Data/%s/Movies/%s", GetRegistryLanguage().str(), fileName.str() );
		File* file = openMovieFile(localizedFilePath);
		DEBUG_ASSERTLOG(!file, ("opened localized movie file %s", localizedFilePath));
		if (file)
		{
			stream = createStream( file );
		}
		if (!stream)
		{
			char filePath[ _MAX_PATH ];
			snprintf( filePath, ARRAY_SIZE(filePath), "%s\\%s", VIDEO_PATH, fileName.str() );
			file = openMovieFile(filePath);
			DEBUG_ASSERTLOG(!file, ("opened movie file %s", filePath));
			stream = createStream( file );
		}
		if (stream != nullptr && fileName.startsWith("ZHR_"))
			static_cast<RemasterFFmpegVideoStream*>(stream)->m_remasterLogName = fileName;
	}

	return stream;
}

//============================================================================
// RemasterFFmpegVideoPlayer::load
//============================================================================

VideoStreamInterface*	RemasterFFmpegVideoPlayer::load( AsciiString movieTitle )
{
	return open(movieTitle); // load() used to have the same body as open(), so I'm combining them.  Munkee.
}

//============================================================================
//============================================================================
void RemasterFFmpegVideoPlayer::notifyVideoPlayerOfNewProvider( Bool nowHasValid )
{
	if (!nowHasValid) {
		TheAudio->releaseHandleForBink();
		m_soundAllowed = false;	// BinkSetSoundTrack(0, nullptr): movies opened from now on are silent
	} else {
		initializeBinkWithMiles();
	}
}

//============================================================================
//============================================================================
void RemasterFFmpegVideoPlayer::initializeBinkWithMiles()
{
	// The same call Bink made, so the audio manager reserves its movie voice exactly as before (one 2D sample
	// in the Miles manager). Movie sound itself goes to XAudio2 or the audio manager's own output.
	void *driver = TheAudio->getHandleForBink();
	m_soundAllowed = (driver != nullptr);
}

//============================================================================
// RemasterFFmpegVideoPlayer::librariesAreLGPL
//============================================================================

Bool RemasterFFmpegVideoPlayer::librariesAreLGPL()
{
	static Int s_checked = -1;
	if (s_checked < 0)
	{
		const char *licenses[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
		if (!readFFmpegLicences(licenses))
		{
			DEBUG_LOG(("FFmpeg DLLs missing or from another FFmpeg version: FFmpeg video disabled"));
			s_checked = 0;
			return false;
		}
		Bool ok = true;
		for (const char *license : licenses)
		{
			// LGPL builds report "LGPL version 2.1 or later" (or "LGPL version 3 or later"); anything else
			// (GPL, nonfree) must not ship with this game.
			if (license == nullptr || strncmp(license, "LGPL", 4) != 0)
				ok = false;
		}
		DEBUG_LOG(("FFmpeg %s, licence %s / %s / %s / %s / %s -> %s", av_version_info(), licenses[0], licenses[1], licenses[2],
			licenses[3], licenses[4], ok ? "LGPL, usable" : "NOT LGPL, FFmpeg video disabled"));
		s_checked = ok ? 1 : 0;
	}
	return s_checked == 1;
}

// For FFmpeg users outside the video player that do not include the engine headers (the OpenAL back end's MP3 decoder,
// OpenALMilesShim.cpp): the same guarded check, to be called before their first FFmpeg call.
bool RemasterFFmpegLibrariesAreLGPL()
{
	return RemasterFFmpegVideoPlayer::librariesAreLGPL() ? true : false;
}

//============================================================================
// RemasterFFmpegVideoPlayer::createSelectedPlayer
//============================================================================

VideoPlayerInterface *RemasterFFmpegVideoPlayer::createSelectedPlayer()
{
#if defined(_WIN64)
	// No 64-bit Bink exists; FFmpeg is the only player. A non-LGPL FFmpeg build plays no movies.
	if (librariesAreLGPL())
		return NEW RemasterFFmpegVideoPlayer;
	return NEW NullVideoPlayer;
#else
	// 32-bit: Bink as in Generals Online unless the user picked FFmpeg (default off until Phase 8's launcher).
	OptionPreferences prefs;
	OptionPreferences::const_iterator it = prefs.find("RemasterVideo");
	if (it != prefs.end())
	{
		AsciiString value = it->second;
		value.trim();
		if (value.compareNoCase("FFmpeg") == 0 && librariesAreLGPL())
		{
			DEBUG_LOG(("RemasterVideo = FFmpeg: movies play through FFmpeg"));
			return NEW RemasterFFmpegVideoPlayer;
		}
	}
	return NEW BinkVideoPlayer;
#endif
}

//============================================================================
// RemasterFFmpegVideoStream::RemasterFFmpegVideoStream
//============================================================================

RemasterFFmpegVideoStream::RemasterFFmpegVideoStream(RemasterFFmpegFile* file, Bool withSound, Real gain)
: m_ffmpegFile(file)
{
	m_startTime = std::chrono::steady_clock::now();
	m_frameCount = m_ffmpegFile->getNumFrames();
	if (m_frameCount < 1)
		m_frameCount = 1;
	m_frame = av_frame_alloc();
	m_ffmpegFile->setFrameCallback(onFrame, this);

	if (withSound && m_ffmpegFile->hasAudio())
	{
		const Int channels = m_ffmpegFile->getNumChannels();
		m_audioRate = m_ffmpegFile->getSampleRate();
		m_audioChannels = channels >= 2 ? 2 : 1;
		m_ffmpegFile->getAudioTimeBase(m_audioTimeNum, m_audioTimeDen);

		m_audio = FFmpegMovieAudio_Create();
		if (m_audio != nullptr)
		{
			m_audio->setGain(gain);
			if (m_audioRate <= 0 || !m_audio->open(m_audioRate, m_audioChannels))
			{
				delete m_audio;
				m_audio = nullptr;
			}
		}
	}

	// Decode frame 0 now, as BinkOpen does; the sound that comes with it (Bink's pre-roll) starts playing.
	decodeUpTo(0);
}

//============================================================================
// RemasterFFmpegVideoStream::~RemasterFFmpegVideoStream
//============================================================================

RemasterFFmpegVideoStream::~RemasterFFmpegVideoStream()
{
	if (m_remasterLogName.isNotEmpty())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "FFmpeg movie %s closed: %d of %d pictures shown, %lld sound frames played (%s, %d Hz, %d channels)",
			m_remasterLogName.str(), m_remasterFramesShown, m_frameCount, (long long)m_remasterAudioFramesQueued,
			m_audio != nullptr ? "sound on" : "no sound", m_audioRate, m_audioChannels);
	}
	delete m_audio;
	m_audio = nullptr;
	swr_free(&m_swrContext);
	av_freep(&m_audioBuffer);
	av_frame_free(&m_frame);
	sws_freeContext(m_swsContext);
	av_freep(&m_packBuffer);
	delete m_ffmpegFile;
}

//============================================================================
// RemasterFFmpegVideoStream::secondsSinceStart
//============================================================================

double RemasterFFmpegVideoStream::secondsSinceStart() const
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_startTime).count();
}

//============================================================================
// RemasterFFmpegVideoStream::setGain
//============================================================================

void RemasterFFmpegVideoStream::setGain(Real gain)
{
	if (m_audio != nullptr)
		m_audio->setGain(gain);
}

//============================================================================
// RemasterFFmpegVideoStream::onFrame
//============================================================================

void RemasterFFmpegVideoStream::onFrame(AVFrame *frame, Int streamIndex, Int streamType, void *userData)
{
	RemasterFFmpegVideoStream *videoStream = static_cast<RemasterFFmpegVideoStream *>(userData);
	if (frame == nullptr)
		return;

	if (streamType == AVMEDIA_TYPE_VIDEO) {
		if (frame->data[0] == nullptr || frame->width <= 0 || frame->height <= 0) {
			DEBUG_LOG(("RemasterFFmpegVideoStream: invalid video frame"));
			return;
		}
		av_frame_unref(videoStream->m_frame);
		if (av_frame_ref(videoStream->m_frame, frame) < 0) {
			DEBUG_LOG(("RemasterFFmpegVideoStream: failed to reference the video frame"));
			return;
		}
		videoStream->m_gotFrame = true;
	}
	else if (streamType == AVMEDIA_TYPE_AUDIO) {
		videoStream->onAudioFrame(frame);
	}
}

//============================================================================
// RemasterFFmpegVideoStream::onAudioFrame
//============================================================================

void RemasterFFmpegVideoStream::onAudioFrame(AVFrame *frame)
{
	if (m_audio == nullptr || m_skipAudio || frame->nb_samples <= 0)
		return;

	if (m_swrContext == nullptr) {
		AVChannelLayout outLayout;
		av_channel_layout_default(&outLayout, m_audioChannels);
		const int result = swr_alloc_set_opts2(&m_swrContext, &outLayout, AV_SAMPLE_FMT_FLT, m_audioRate,
			&frame->ch_layout, (AVSampleFormat)frame->format, frame->sample_rate, 0, nullptr);
		av_channel_layout_uninit(&outLayout);
		if (result < 0 || swr_init(m_swrContext) < 0) {
			DEBUG_LOG(("RemasterFFmpegVideoStream: cannot convert the movie sound, playing without it"));
			swr_free(&m_swrContext);
			delete m_audio;
			m_audio = nullptr;
			return;
		}
	}

	const int maxFrames = swr_get_out_samples(m_swrContext, frame->nb_samples);
	if (maxFrames <= 0)
		return;
	if (maxFrames > m_audioBufferFrames) {
		av_freep(&m_audioBuffer);
		m_audioBuffer = static_cast<float *>(av_malloc((size_t)maxFrames * m_audioChannels * sizeof(float)));
		m_audioBufferFrames = m_audioBuffer != nullptr ? maxFrames : 0;
		if (m_audioBuffer == nullptr)
			return;
	}

	UnsignedByte *out[1] = { reinterpret_cast<UnsignedByte *>(m_audioBuffer) };
	const int produced = swr_convert(m_swrContext, out, maxFrames, (const UnsignedByte **)frame->extended_data, frame->nb_samples);
	if (produced <= 0)
		return;

	Int skip = 0;
	if (m_audio->framesPending() == 0 && m_audioTimeNum > 0 && m_audioTimeDen > 0 && m_audioRate > 0) {
		// The output ran dry (the game stalled, or this is the first sound). This sound is due at the time of
		// its pass plus its timestamp; whatever part of it is already late is dropped, so the sound stays in
		// step with the picture as Bink's sound does.
		const Int64 pts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
		if (pts != AV_NOPTS_VALUE) {
			const double passStart = (double)m_passStartTick * m_ffmpegFile->getFrameRateDen() / m_ffmpegFile->getFrameRateNum();
			const double due = passStart + (double)pts * m_audioTimeNum / m_audioTimeDen;
			const double late = secondsSinceStart() - due;
			if (late > kAudioLateSeconds) {
				const double lateFrames = late * m_audioRate;
				skip = lateFrames >= (double)produced ? produced : (Int)lateFrames;
			}
		}
	}

	if (skip < produced)
		m_audio->queue(m_audioBuffer + (size_t)skip * m_audioChannels, produced - skip);
		m_remasterAudioFramesQueued += produced - skip;
}

//============================================================================
// RemasterFFmpegVideoStream::decodeNextVideoFrame
//============================================================================

Bool RemasterFFmpegVideoStream::decodeNextVideoFrame()
{
	m_gotFrame = false;
	while (!m_gotFrame && !m_endOfFile)
	{
		if (!m_ffmpegFile->decodePacket())
			m_endOfFile = true;	// the drained decoders may still have delivered a frame
	}
	return m_gotFrame;
}

//============================================================================
// RemasterFFmpegVideoStream::decodeUpTo
//============================================================================

void RemasterFFmpegVideoStream::decodeUpTo(Int index)
{
	if (index < m_decodedIndex)
	{
		// Back to an earlier frame: after the last frame (Bink's wrap to frame 0) or frameGoto backwards.
		if (!m_ffmpegFile->rewind())
		{
			DEBUG_LOG(("RemasterFFmpegVideoStream: rewind failed, keeping the last picture"));
			m_decodedIndex = index;
			return;
		}
		m_decodedIndex = -1;
		m_endOfFile = false;
	}

	while (m_decodedIndex < index)
	{
		if (!decodeNextVideoFrame())
		{
			// The file has fewer pictures than its header says: keep showing the last one. The frame index
			// still moves on with frameNext, so loops that wait for the last frame always end.
			m_decodedIndex = index;
			break;
		}
		++m_decodedIndex;
	}
}

//============================================================================
// RemasterFFmpegVideoStream::update
//============================================================================

void RemasterFFmpegVideoStream::update()
{
	if (m_audio != nullptr)
		m_audio->service();
}

//============================================================================
// RemasterFFmpegVideoStream::isFrameReady
//============================================================================

Bool RemasterFFmpegVideoStream::isFrameReady()
{
	// As BinkWait: the current frame is due m_tick frame times after the start, timed with exact fractions on
	// a clock that never jumps.
	const double due = (double)m_tick * m_ffmpegFile->getFrameRateDen() / m_ffmpegFile->getFrameRateNum();
	const double now = secondsSinceStart();
	if (now < due)
		return false;

	if (now - due > kMaxLagSeconds)
	{
		// Far behind: show the current frame now and time the following ones from here.
		m_startTime += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(now - due));
	}
	return true;
}

//============================================================================
// RemasterFFmpegVideoStream::frameDecompress
//============================================================================

void RemasterFFmpegVideoStream::frameDecompress()
{
	// As BinkDoFrame: decode the current frame (and its sound).
	decodeUpTo(m_frameIndex);
	if (m_audio != nullptr)
		m_audio->service();
}

//============================================================================
// RemasterFFmpegVideoStream::frameRender
//============================================================================

void RemasterFFmpegVideoStream::frameRender( VideoBuffer *buffer )
{
	if (buffer == nullptr) {
		return;
	}

	// A caller that renders without frameDecompress still gets the current frame.
	decodeUpTo(m_frameIndex);

	if (m_frame == nullptr || m_frame->data[0] == nullptr) {
		return;
	}
	++m_remasterFramesShown;

	AVPixelFormat dstFormat;
	Int bytesPerPixel;
	switch (buffer->format()) {
		case VideoBuffer::TYPE_X8R8G8B8:
			// B,G,R,X in memory; X is written as 255 so the picture is opaque even where X is read as alpha.
			dstFormat = AV_PIX_FMT_BGRA;
			bytesPerPixel = 4;
			break;
		case VideoBuffer::TYPE_R8G8B8:
			// D3DFMT_R8G8B8 is B,G,R in memory.
			dstFormat = AV_PIX_FMT_BGR24;
			bytesPerPixel = 3;
			break;
		case VideoBuffer::TYPE_R5G6B5:
			dstFormat = AV_PIX_FMT_RGB565LE;
			bytesPerPixel = 2;
			break;
		case VideoBuffer::TYPE_X1R5G5B5:
			dstFormat = AV_PIX_FMT_RGB555LE;
			bytesPerPixel = 2;
			break;
		default:
			return;
	}

	// As BinkCopyToBuffer: the movie at its own size at (xPos, yPos), clipped to the buffer's texture.
	const Int x = (Int)buffer->xPos();
	const Int y = (Int)buffer->yPos();
	Int copyWidth = m_frame->width;
	Int copyHeight = m_frame->height;
	if (x + copyWidth > (Int)buffer->textureWidth())
		copyWidth = (Int)buffer->textureWidth() - x;
	if (y + copyHeight > (Int)buffer->textureHeight())
		copyHeight = (Int)buffer->textureHeight() - y;
	if (copyWidth <= 0 || copyHeight <= 0)
		return;

	// 16-bit buffers: convert to 32-bit first (full chroma interpolation, as the 24/32-bit buffers get), then pack.
	const Bool packTo16 = (bytesPerPixel == 2);
	const AVPixelFormat swsFormat = packTo16 ? AV_PIX_FMT_BGRA : dstFormat;
	const AVPixelFormat srcFormat = static_cast<AVPixelFormat>(m_frame->format);
	if (m_swsContext == nullptr || m_swsWidth != copyWidth || m_swsHeight != copyHeight || m_swsSrcFormat != (Int)srcFormat
		|| m_swsDstFormat != (Int)swsFormat) {
		sws_freeContext(m_swsContext);
		m_swsContext = sws_getContext(copyWidth, copyHeight, srcFormat, copyWidth, copyHeight, swsFormat,
			kMovieSwsFlags, nullptr, nullptr, nullptr);
		if (m_swsContext == nullptr) {
			DEBUG_LOG(("RemasterFFmpegVideoStream: no conversion %dx%d %s -> %s", copyWidth, copyHeight,
				av_get_pix_fmt_name(srcFormat), av_get_pix_fmt_name(swsFormat)));
			return;
		}
		const int *coefficients = sws_getCoefficients(SWS_CS_ITU601);
		sws_setColorspaceDetails(m_swsContext, coefficients, kMovieSourceFullRange, coefficients, 1, 0, 1 << 16, 1 << 16);
		m_swsWidth = copyWidth;
		m_swsHeight = copyHeight;
		m_swsSrcFormat = (Int)srcFormat;
		m_swsDstFormat = (Int)swsFormat;
	}

	if (packTo16) {
		const Int packStride = copyWidth * 4;
		const Int packBytes = packStride * copyHeight;
		if (packBytes > m_packBufferBytes) {
			av_freep(&m_packBuffer);
			m_packBuffer = static_cast<UnsignedByte *>(av_malloc((size_t)packBytes));
			m_packBufferBytes = m_packBuffer != nullptr ? packBytes : 0;
			if (m_packBuffer == nullptr)
				return;
		}
		UnsignedByte *packDst[4] = { m_packBuffer, nullptr, nullptr, nullptr };
		int packDstStride[4] = { packStride, 0, 0, 0 };
		if (sws_scale(m_swsContext, m_frame->data, m_frame->linesize, 0, copyHeight, packDst, packDstStride) < 0)
			return;
	}

	UnsignedByte *memory = static_cast<UnsignedByte *>(buffer->lock());
	if (memory == nullptr) {
		DEBUG_LOG(("RemasterFFmpegVideoStream: failed to lock the video buffer"));
		return;
	}

	UnsignedByte *target = memory + (size_t)y * buffer->pitch() + (size_t)x * bytesPerPixel;
	if (packTo16) {
		// B,G,R,X to R5G6B5 or X1R5G5B5 (X written as 0), little endian as the D3D formats are.
		const Bool is565 = (dstFormat == AV_PIX_FMT_RGB565LE);
		for (Int row = 0; row < copyHeight; ++row) {
			const UnsignedByte *src = m_packBuffer + (size_t)row * copyWidth * 4;
			UnsignedByte *out = target + (size_t)row * buffer->pitch();
			for (Int col = 0; col < copyWidth; ++col, src += 4, out += 2) {
				const unsigned b = src[0], g = src[1], r = src[2];
				const unsigned v = is565 ? (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
					: (((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
				out[0] = (UnsignedByte)(v & 0xff);
				out[1] = (UnsignedByte)(v >> 8);
			}
		}
	} else {
		UnsignedByte *dst[4] = { target, nullptr, nullptr, nullptr };
		int dstStride[4] = { (int)buffer->pitch(), 0, 0, 0 };
		const int result = sws_scale(m_swsContext, m_frame->data, m_frame->linesize, 0, copyHeight, dst, dstStride);
		if (result < 0) {
			DEBUG_LOG(("RemasterFFmpegVideoStream: sws_scale returned %d", result));
		}
	}
	buffer->unlock();
}

//============================================================================
// RemasterFFmpegVideoStream::frameNext
//============================================================================

void RemasterFFmpegVideoStream::frameNext()
{
	// As BinkNextFrame: one frame on; after the last frame the movie starts again at frame 0. Callers rely on
	// both: the load and score screens wait for frameCount() - 1, menu and in-game videos for the wrap to 0.
	++m_tick;
	if (m_frameIndex + 1 >= m_frameCount)
	{
		m_frameIndex = 0;
		m_passStartTick = m_tick;
	}
	else
	{
		++m_frameIndex;
	}
}

//============================================================================
// RemasterFFmpegVideoStream::frameIndex
//============================================================================

Int RemasterFFmpegVideoStream::frameIndex()
{
	return m_frameIndex;
}

//============================================================================
// RemasterFFmpegVideoStream::totalFrames
//============================================================================

Int	RemasterFFmpegVideoStream::frameCount()
{
	return m_frameCount;
}

//============================================================================
// RemasterFFmpegVideoStream::frameGoto
//============================================================================

void RemasterFFmpegVideoStream::frameGoto( Int index )
{
	// As BinkGoto, which counts frames from 1: frameGoto(frameCount()) shows the last frame.
	Int target = index;
	if (target < 1)
		target = 1;
	if (target > m_frameCount)
		target = m_frameCount;
	target -= 1;

	if (m_audio != nullptr)
		m_audio->flush();

	// Decode up to the target without its sound (Bink restarts sound at the new frame).
	m_skipAudio = true;
	decodeUpTo(target);
	m_skipAudio = false;

	m_frameIndex = target;
	m_passStartTick = m_tick - target;
}

//============================================================================
// VideoStream::height
//============================================================================

Int		RemasterFFmpegVideoStream::height()
{
	return m_ffmpegFile->getHeight();
}

//============================================================================
// VideoStream::width
//============================================================================

Int		RemasterFFmpegVideoStream::width()
{
	return m_ffmpegFile->getWidth();
}
