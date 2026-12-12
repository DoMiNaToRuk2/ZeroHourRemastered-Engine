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

// FILE: OpenALMilesShim.h
// 0 Hour Remastered (Phase 5 chunk 3): the part of the Miles Sound System 6 API that MilesAudioManager uses,
// re-implemented on OpenAL Soft. OpenALAudioManager.cpp is MilesAudioManager.cpp with this header in place of
// mss.h, so the game-side logic (voice pools, priorities, limits, loops, attack/sound/decay portions, fades,
// completion callbacks, the file cache and its size accounting) stays line for line the same as with Miles.
//
// Everything is in namespace OpenALAudio, so it never clashes with the real mss.h (which Win32GameEngine.h
// also includes). Only the calls, types and constants the manager uses exist here. What each call does, and
// where it knowingly differs from Miles, is written next to it in OpenALMilesShim.cpp.
//
// OpenAL32.dll (OpenAL Soft, LGPL) is loaded at run time from the exe's folder; nothing links against it.

#pragma once

#include <stdint.h>
#include <stddef.h>
#include "OpenALAudioDevice/AudioFileFormat.h"

// mss.h (included before this header in Win32GameEngine.h) defines some of these names as macros; they are
// set aside here and restored at the end, so both APIs can be declared in one translation unit.
#pragma push_macro("AIL_startup")
#undef AIL_startup
#pragma push_macro("AIL_MSS_version")
#undef AIL_MSS_version
#pragma push_macro("HPROENUM_FIRST")
#undef HPROENUM_FIRST
#pragma push_macro("AIL_3D_2_SPEAKER")
#undef AIL_3D_2_SPEAKER
#pragma push_macro("AIL_3D_HEADPHONE")
#undef AIL_3D_HEADPHONE
#pragma push_macro("AIL_3D_SURROUND")
#undef AIL_3D_SURROUND
#pragma push_macro("AIL_3D_4_SPEAKER")
#undef AIL_3D_4_SPEAKER
#pragma push_macro("AIL_3D_51_SPEAKER")
#undef AIL_3D_51_SPEAKER
#pragma push_macro("AIL_3D_71_SPEAKER")
#undef AIL_3D_71_SPEAKER

namespace OpenALAudio
{

typedef unsigned long U32;
typedef long S32;
typedef float F32;

struct ShimDriver;
struct ShimSample;
struct Shim3DObject;
struct ShimStream;
struct ShimQuickAudio;

typedef ShimDriver *HDIGDRIVER;
typedef ShimSample *HSAMPLE;
typedef Shim3DObject *H3DPOBJECT;
typedef H3DPOBJECT H3DSAMPLE;
typedef ShimStream *HSTREAM;
typedef ShimQuickAudio *HAUDIO;
typedef void *HPROVIDER;
typedef unsigned int HPROENUM;
typedef void *AILLPDIRECTSOUND;
typedef void *AILLPDIRECTSOUNDBUFFER;
typedef void *HMDIDRIVER;
typedef void *HDLSDEVICE;

#ifndef AILCALLBACK
#define AILCALLBACK __stdcall // as mss.h
#endif

enum { HPROENUM_FIRST = 0 };
enum SAMPLESTAGE { DP_FILTER = 0 };

enum
{
	AIL_3D_2_SPEAKER = 0,
	AIL_3D_HEADPHONE = 1,
	AIL_3D_SURROUND = 2,
	AIL_3D_4_SPEAKER = 3,
	AIL_3D_51_SPEAKER = 4,
	AIL_3D_71_SPEAKER = 5,
};

// Same values as mmreg.h; the manager compares AILSOUNDINFO::format with them.
#ifndef WAVE_FORMAT_PCM
#define WAVE_FORMAT_PCM 1
#endif
#ifndef WAVE_FORMAT_IMA_ADPCM
#define WAVE_FORMAT_IMA_ADPCM 0x11
#endif

// Miles' AILSOUNDINFO plus what the shim needs to decode the file later (wav, fileBytes).
struct AILSOUNDINFO
{
	int format;
	const void *data_ptr;
	unsigned int data_len;
	unsigned int rate;
	int bits;
	int channels;
	unsigned int samples;
	unsigned int block_size;
	const void *initial_ptr;
	// shim only
	AudioFileFormat::WavInfo wav;
	size_t fileBytes;
};

typedef void (AILCALLBACK *AILSAMPLECB)(HSAMPLE);
typedef void (AILCALLBACK *AIL3DSAMPLECB)(H3DSAMPLE);
typedef void (AILCALLBACK *AILSTREAMCB)(HSTREAM);
typedef U32 (AILCALLBACK *AIL_file_open_callback)(char const *fileName, void **fileHandle);
typedef void (AILCALLBACK *AIL_file_close_callback)(void *fileHandle);
typedef S32 (AILCALLBACK *AIL_file_seek_callback)(void *fileHandle, S32 offset, U32 type);
typedef U32 (AILCALLBACK *AIL_file_read_callback)(void *fileHandle, void *buffer, U32 bytes);

// ---- start-up / shut-down ----------------------------------------------------------------------
/// True if OpenAL32.dll can be loaded from the exe's folder and has every entry point the shim needs.
bool isOpenALAvailable();
char *AIL_set_redist_directory(const char *dir);
int AIL_startup();
void AIL_shutdown();
int AIL_quick_startup(int useDigital, int useMidi, U32 outputRate, int outputBits, int outputChannels);
void AIL_quick_handles(HDIGDRIVER *dig, HMDIDRIVER *mdi, HDLSDEVICE *dls);
void AIL_set_file_callbacks(AIL_file_open_callback opencb, AIL_file_close_callback closecb, AIL_file_seek_callback seekcb, AIL_file_read_callback readcb);
void AIL_MSS_version(char *buffer, U32 bufferSize);
S32 AIL_get_timer_highest_delay();
void AIL_get_DirectSound_info(HSAMPLE sample, AILLPDIRECTSOUND *lplpDS, AILLPDIRECTSOUNDBUFFER *lplpDSB);

// ---- providers and filters ---------------------------------------------------------------------
int AIL_enumerate_3D_providers(HPROENUM *next, HPROVIDER *dest, char **name);
S32 AIL_open_3D_provider(HPROVIDER lib);
void AIL_close_3D_provider(HPROVIDER lib);
void AIL_set_3D_speaker_type(HPROVIDER lib, S32 speakerType);
int AIL_enumerate_filters(HPROENUM *next, HPROVIDER *dest, char **name);
H3DPOBJECT AIL_open_3D_listener(HPROVIDER lib);
void AIL_close_3D_listener(H3DPOBJECT listener);
void AIL_set_3D_orientation(H3DPOBJECT obj, F32 xFace, F32 yFace, F32 zFace, F32 xUp, F32 yUp, F32 zUp);
void AIL_set_3D_position(H3DPOBJECT obj, F32 x, F32 y, F32 z);

// ---- 2-D samples -------------------------------------------------------------------------------
HSAMPLE AIL_allocate_sample_handle(HDIGDRIVER dig);
void AIL_release_sample_handle(HSAMPLE s);
void AIL_init_sample(HSAMPLE s);
void AIL_set_sample_user_data(HSAMPLE s, U32 index, void *value);
void *AIL_sample_user_data(HSAMPLE s, U32 index);
AILSAMPLECB AIL_register_EOS_callback(HSAMPLE s, AILSAMPLECB cb);
S32 AIL_set_sample_file(HSAMPLE s, const void *fileImage, S32 block);
void AIL_start_sample(HSAMPLE s);
void AIL_stop_sample(HSAMPLE s);
void AIL_resume_sample(HSAMPLE s);
void AIL_set_sample_volume_pan(HSAMPLE s, F32 volume, F32 pan);
void AIL_sample_volume_pan(HSAMPLE s, F32 *volume, F32 *pan);
S32 AIL_sample_playback_rate(HSAMPLE s);
void AIL_set_sample_playback_rate(HSAMPLE s, S32 rate);
HPROVIDER AIL_set_sample_processor(HSAMPLE s, SAMPLESTAGE stage, HPROVIDER provider);
void AIL_set_filter_sample_preference(HSAMPLE s, const char *name, const void *value);

// ---- 3-D samples -------------------------------------------------------------------------------
H3DSAMPLE AIL_allocate_3D_sample_handle(HPROVIDER lib);
void AIL_release_3D_sample_handle(H3DSAMPLE s);
void AIL_set_3D_user_data(H3DSAMPLE s, U32 index, void *value);
void *AIL_3D_user_data(H3DSAMPLE s, U32 index);
AIL3DSAMPLECB AIL_register_3D_EOS_callback(H3DSAMPLE s, AIL3DSAMPLECB cb);
S32 AIL_set_3D_sample_file(H3DSAMPLE s, const void *fileImage);
void AIL_start_3D_sample(H3DSAMPLE s);
void AIL_stop_3D_sample(H3DSAMPLE s);
void AIL_resume_3D_sample(H3DSAMPLE s);
void AIL_set_3D_sample_volume(H3DSAMPLE s, F32 volume);
S32 AIL_3D_sample_playback_rate(H3DSAMPLE s);
void AIL_set_3D_sample_playback_rate(H3DSAMPLE s, S32 rate);
/// Miles 6.5 order (measured): the minimum (full volume up to it) first, the maximum (silent beyond it) second.
void AIL_set_3D_sample_distances(H3DSAMPLE s, F32 minDist, F32 maxDist);
void AIL_set_3D_sample_occlusion(H3DSAMPLE s, F32 occlusion);

// ---- streams -----------------------------------------------------------------------------------
HSTREAM AIL_open_stream(HDIGDRIVER dig, const char *fileName, S32 streamMem);
void AIL_close_stream(HSTREAM s);
void AIL_start_stream(HSTREAM s);
void AIL_pause_stream(HSTREAM s, S32 onOff);
AILSTREAMCB AIL_register_stream_callback(HSTREAM s, AILSTREAMCB cb);
void AIL_set_stream_volume_pan(HSTREAM s, F32 volume, F32 pan);
void AIL_stream_volume_pan(HSTREAM s, F32 *volume, F32 *pan);
void AIL_set_stream_loop_count(HSTREAM s, S32 count);
S32 AIL_stream_loop_count(HSTREAM s);
void AIL_stream_ms_position(HSTREAM s, S32 *totalMilliseconds, S32 *currentMilliseconds);

// ---- quick API (mission briefing voice) --------------------------------------------------------
HAUDIO AIL_quick_load_and_play(const char *fileName, U32 loopCount, S32 waitForCompletion);
void AIL_quick_set_volume(HAUDIO audio, F32 volume, F32 pan);
void AIL_quick_unload(HAUDIO audio);

// ---- file images held by the manager's AudioFileCache --------------------------------------------
/// Miles' AIL_WAV_info, but it is told the size of the image (Miles reads the header without one).
/// Returns 0 (and format 0) if the image is not a WAV file Miles would accept.
S32 AIL_WAV_info(const void *fileImage, size_t fileBytes, AILSOUNDINFO *info);
/// Decodes an IMA ADPCM image like Miles. *outImage is an opaque sound object for AIL_set_sample_file and
/// AIL_set_3D_sample_file; *outSize is the size Miles' decompressed image would have (44-byte header + PCM16),
/// which the cache uses for its size accounting. Free it with AIL_mem_free_lock.
S32 AIL_decompress_ADPCM(const AILSOUNDINFO *info, void **outImage, U32 *outSize);
/// 0 Hour Remastered: the PCM counterpart of AIL_decompress_ADPCM (Miles plays PCM images in place; the shim
/// turns them into the same opaque sound object, so the cache can delete its copy of the file).
S32 AIL_shim_load_PCM(const AILSOUNDINFO *info, void **outImage);
void AIL_mem_free_lock(void *ptr);

/// 0 Hour Remastered: end callbacks run on the shim's service thread without its lock. One the main thread takes
/// the handle away from while it runs is revoked (its later calls on that handle do nothing) rather than waited
/// for. These serials let the manager keep a PlayingAudio alive until every callback that was running when it
/// was released has returned: safe to delete once (S32)(AIL_shim_callbacks_finished() - started) >= 0, where
/// started is AIL_shim_callbacks_started() read after the release.
U32 AIL_shim_callbacks_started();
U32 AIL_shim_callbacks_finished();
/// True inside an end callback whose handle the main thread has taken away meanwhile.
bool AIL_shim_in_revoked_callback();
/// 0 Hour Remastered (comfort options): the master volume as a gain 0..1 on the OpenAL listener (scales every
/// source). May be called before or after the device is opened; 1 = unchanged.
void AIL_shim_set_master_gain(F32 gain);
/// The listener gain OpenAL reports right now, or -1 if the device is not running.
F32 AIL_shim_master_gain();
/// Zero Hour Remastered (sound track): the output device to open (OpenAL or Windows name; empty / "Default" = the
/// Windows default) and the soft output limiter. Call before AIL_quick_startup.
void AIL_shim_set_output_device(const char *name);
void AIL_shim_set_output_limiter(bool on);
/// After start-up: 0 default asked, 1 picked device opened, -1 picked device not in the list, -2 found but would not
/// open (both fall back to the default). openedName gets the device OpenAL opened.
int AIL_shim_output_device_result(const char **openedName);
/// 0 off, 1 on, -1 asked for but the OpenAL DLL has no output limiter.
int AIL_shim_output_limiter_result();
/// Zero Hour Remastered (sound track): how many times the output device was lost (headset unplugged, USB device
/// gone) and the sound moved to the Windows default device; name gets the device now playing. 0 = never.
int AIL_shim_device_reopens(const char **name);
/// Zero Hour Remastered (sound track): audio peak meter for tests (-remasterAudioPeakLog). Every 5 ms tick the shim adds
/// up gain x loudest sample of every playing voice and stream per channel (master volume included): a worst-case
/// estimate of the mix before the limiter (1.0 = full scale; above 1.0 Miles-style output would clip).
void AIL_shim_set_peak_meter(bool on);
/// Takes the figures since the last call: highest peak, ticks counted, ticks above 1.0, most voices playing at once.
bool AIL_shim_take_peak(F32 *maxPeak, U32 *ticks, U32 *ticksOver, U32 *maxVoices);

} // namespace OpenALAudio

#pragma pop_macro("AIL_3D_71_SPEAKER")
#pragma pop_macro("AIL_3D_51_SPEAKER")
#pragma pop_macro("AIL_3D_4_SPEAKER")
#pragma pop_macro("AIL_3D_SURROUND")
#pragma pop_macro("AIL_3D_HEADPHONE")
#pragma pop_macro("AIL_3D_2_SPEAKER")
#pragma pop_macro("HPROENUM_FIRST")
#pragma pop_macro("AIL_MSS_version")
#pragma pop_macro("AIL_startup")
