// 0 Hour Remastered (Phase 5, x64): a silent stand-in for the Miles Sound System (mss32.dll).
//
// There is no 64-bit Miles. Until the OpenAL Soft back end (Phase 5 chunk 3) replaces MilesAudioManager on
// x64, these functions let the unchanged Miles code compile and link: they do nothing and report "no
// device" (AIL_quick_startup returns 0 and AIL_quick_handles gives a null driver), which is the path
// MilesAudioManager::openDevice already takes when a PC has no sound device: it turns sound off quietly.
// Only built for x64 (cmake/x64-deps.cmake); the 32-bit build still uses the real mss32.dll.
//
// Written for this project from the function list in the Miles SDK stub header (mss.h); the signatures
// must match it exactly because float arguments travel in different registers from integer ones on x64.

#include <windows.h>
#include <mmsystem.h>
#include <string.h>

// mss.h marks every function __declspec(dllimport); defining them here needs plain declarations.
#define __declspec(x)
#include <mss.h>
#undef __declspec
#undef AIL_startup

#pragma warning(disable : 4100) // unreferenced parameter

namespace
{
char g_noAudio[] = "Zero Hour Remastered x64: no Miles audio (silent device)";
char g_emptyString[] = "";
}

extern "C" {

int MSS_auto_cleanup(void)
{
	return 0;
}

float __stdcall AIL_3D_sample_volume(H3DSAMPLE sample)
{
	return 0.0f;
}

void __stdcall AIL_set_3D_sample_volume(H3DSAMPLE sample, float volume)
{
}

void __stdcall AIL_end_3D_sample(H3DSAMPLE sample)
{
}

void __stdcall AIL_resume_3D_sample(H3DSAMPLE sample)
{
}

void __stdcall AIL_stop_3D_sample(H3DSAMPLE sample)
{
}

void __stdcall AIL_start_3D_sample(H3DSAMPLE sample)
{
}

unsigned int __stdcall AIL_3D_sample_loop_count(H3DSAMPLE sample)
{
	return 0;
}

void __stdcall AIL_set_3D_sample_offset(H3DSAMPLE sample, unsigned int offset)
{
}

int __stdcall AIL_3D_sample_length(H3DSAMPLE sample)
{
	return 0;
}

unsigned int __stdcall AIL_3D_sample_offset(H3DSAMPLE sample)
{
	return 0;
}

int __stdcall AIL_3D_sample_playback_rate(H3DSAMPLE sample)
{
	return 0;
}

void __stdcall AIL_set_3D_sample_playback_rate(H3DSAMPLE sample, int playback_rate)
{
}

int __stdcall AIL_set_3D_sample_file(H3DSAMPLE sample, const void* file_image)
{
	return 0;
}

HPROVIDER __stdcall AIL_set_sample_processor(HSAMPLE sample, SAMPLESTAGE pipeline_stage, HPROVIDER provider)
{
	return nullptr;
}

void __stdcall AIL_set_filter_sample_preference(HSAMPLE sample, const char* name, const void* val)
{
}

void __stdcall AIL_release_sample_handle(HSAMPLE sample)
{
}

void __stdcall AIL_close_3D_provider(HPROVIDER lib)
{
}

int __stdcall AIL_set_preference(unsigned int number, int value)
{
	return 0;
}

int __stdcall AIL_waveOutOpen(HDIGDRIVER* driver, LPHWAVEOUT* waveout, int id, LPWAVEFORMAT format)
{
	if (driver) *driver = nullptr;
	if (waveout) *waveout = nullptr;
	return -1;
}

void __stdcall AIL_waveOutClose(HDIGDRIVER driver)
{
}

void __stdcall AIL_set_3D_sample_loop_count(H3DSAMPLE sample, unsigned int count)
{
}

void __stdcall AIL_set_stream_playback_rate(HSTREAM stream, int rate)
{
}

int __stdcall AIL_stream_playback_rate(HSTREAM stream)
{
	return 0;
}

void __stdcall AIL_stream_ms_position(HSTREAM sample, S32* total_milliseconds, S32* current_milliseconds)
{
	if (total_milliseconds) *total_milliseconds = 0;
	if (current_milliseconds) *current_milliseconds = 0;
}

void __stdcall AIL_set_stream_ms_position(HSTREAM stream, int pos)
{
}

int __stdcall AIL_stream_loop_count(HSTREAM stream)
{
	return 0;
}

void __stdcall AIL_set_stream_loop_block(HSTREAM stream, int loop_start, int loop_end)
{
}

void __stdcall AIL_set_stream_loop_count(HSTREAM stream, int count)
{
}

int __stdcall AIL_stream_volume(HSTREAM stream)
{
	return 0;
}

void __stdcall AIL_set_stream_volume(HSTREAM stream, int volume)
{
}

int __stdcall AIL_stream_pan(HSTREAM stream)
{
	return 0;
}

void __stdcall AIL_set_stream_pan(HSTREAM stream, int pan)
{
}

void __stdcall AIL_close_stream(HSTREAM stream)
{
}

void __stdcall AIL_pause_stream(HSTREAM stream, int onoff)
{
}

AIL_stream_callback __stdcall AIL_register_stream_callback(HSTREAM stream, AIL_stream_callback callback)
{
	return nullptr;
}

AIL_3dsample_callback __stdcall AIL_register_3D_EOS_callback(H3DSAMPLE sample, AIL_3dsample_callback EOS)
{
	return nullptr;
}

AIL_sample_callback __stdcall AIL_register_EOS_callback(HSAMPLE sample, AIL_sample_callback EOS)
{
	return nullptr;
}

void __stdcall AIL_start_stream(HSTREAM stream)
{
}

HSTREAM __stdcall AIL_open_stream_by_sample(HDIGDRIVER driver, HSAMPLE sample, const char* file_name, int mem)
{
	return nullptr;
}

void __stdcall AIL_set_sample_playback_rate(HSAMPLE sample, int playback_rate)
{
}

int __stdcall AIL_sample_playback_rate(HSAMPLE sample)
{
	return 0;
}

void __stdcall AIL_sample_ms_position(HSAMPLE sample, long* total_ms, long* current_ms)
{
	if (total_ms) *total_ms = 0;
	if (current_ms) *current_ms = 0;
}

void __stdcall AIL_set_sample_ms_position(HSAMPLE sample, int pos)
{
}

int __stdcall AIL_sample_loop_count(HSAMPLE sample)
{
	return 0;
}

void __stdcall AIL_set_sample_loop_count(HSAMPLE sample, int count)
{
}

int __stdcall AIL_sample_volume(HSAMPLE sample)
{
	return 0;
}

void __stdcall AIL_set_sample_volume(HSAMPLE sample, int volume)
{
}

int __stdcall AIL_sample_pan(HSAMPLE sample)
{
	return 0;
}

void __stdcall AIL_set_sample_pan(HSAMPLE sample, int pan)
{
}

void __stdcall AIL_end_sample(HSAMPLE sample)
{
}

void __stdcall AIL_resume_sample(HSAMPLE sample)
{
}

void __stdcall AIL_stop_sample(HSAMPLE sample)
{
}

void __stdcall AIL_start_sample(HSAMPLE sample)
{
}

void __stdcall AIL_init_sample(HSAMPLE sample)
{
}

int __stdcall AIL_set_named_sample_file( HSAMPLE sample, const char* file_name, const void* file_image, int file_size, int block)
{
	return 0;
}

void __stdcall AIL_set_3D_sample_effects_level(H3DSAMPLE sample, float effect_level)
{
}

void __stdcall AIL_set_3D_sample_distances(H3DSAMPLE sample, float max_dist, float min_dist)
{
}

void __stdcall AIL_set_3D_velocity_vector(H3DSAMPLE sample, float x, float y, float z)
{
}

void __stdcall AIL_set_3D_position(H3DPOBJECT obj, float X, float Y, float Z)
{
}

void __stdcall AIL_set_3D_orientation( H3DPOBJECT obj, float X_face, float Y_face, float Z_face, float X_up, float Y_up, float Z_up)
{
}

int __stdcall AIL_WAV_info(const void* data, AILSOUNDINFO* info)
{
	if (info) memset(info, 0, sizeof(*info));
	return 0;
}

void __stdcall AIL_stop_timer(HTIMER timer)
{
}

void __stdcall AIL_release_timer_handle(HTIMER timer)
{
}

void __stdcall AIL_shutdown(void)
{
}

int __stdcall AIL_enumerate_filters(HPROENUM* next, HPROVIDER* dest, char** name)
{
	if (dest) *dest = nullptr;
	if (name) *name = nullptr;
	return 0;
}

void __stdcall AIL_set_file_callbacks(AIL_file_open_callback opencb, AIL_file_close_callback closecb, AIL_file_seek_callback seekcb, AIL_file_read_callback readcb)
{
}

void __stdcall AIL_release_3D_sample_handle(H3DSAMPLE sample)
{
}

H3DSAMPLE __stdcall AIL_allocate_3D_sample_handle(HPROVIDER lib)
{
	return nullptr;
}

void __stdcall AIL_set_3D_user_data(H3DPOBJECT obj, unsigned int index, void *value)
{
}

void __stdcall AIL_unlock(void)
{
}

void __stdcall AIL_lock(void)
{
}

void __stdcall AIL_set_3D_speaker_type(HPROVIDER lib, int speaker_type)
{
}

void __stdcall AIL_close_3D_listener(H3DPOBJECT listener)
{
}

int __stdcall AIL_enumerate_3D_providers(HPROENUM* next, HPROVIDER* dest, char** name)
{
	if (dest) *dest = nullptr;
	if (name) *name = nullptr;
	return 0;
}

M3DRESULT __stdcall AIL_open_3D_provider(HPROVIDER lib)
{
	return 1;
}

char* __stdcall AIL_last_error(void)
{
	return g_noAudio;
}

H3DPOBJECT __stdcall AIL_open_3D_listener(HPROVIDER lib)
{
	return nullptr;
}

void * __stdcall AIL_3D_user_data(H3DSAMPLE sample, unsigned int index)
{
	return nullptr;
}

void * __stdcall AIL_sample_user_data(HSAMPLE sample, unsigned int index)
{
	return nullptr;
}

HSAMPLE __stdcall AIL_allocate_sample_handle(HDIGDRIVER dig)
{
	return nullptr;
}

void __stdcall AIL_set_sample_user_data(HSAMPLE sample, unsigned int index, void *value)
{
}

int __stdcall AIL_decompress_ADPCM(const AILSOUNDINFO *info, void **outdata, unsigned long *outsize)
{
	if (outdata) *outdata = nullptr;
	if (outsize) *outsize = 0;
	return 0;
}

void __stdcall AIL_get_DirectSound_info(HSAMPLE sample, AILLPDIRECTSOUND *lplpDS, AILLPDIRECTSOUNDBUFFER *lplpDSB)
{
	if (lplpDS) *lplpDS = nullptr;
	if (lplpDSB) *lplpDSB = nullptr;
}

void __stdcall AIL_mem_free_lock(void *ptr)
{
}

HSTREAM __stdcall AIL_open_stream(HDIGDRIVER dig, const char *filename, int stream_mem)
{
	return nullptr;
}

int __stdcall AIL_startup(void)
{
	return 1;
}

void __stdcall AIL_quick_unload(HAUDIO audio)
{
}

HAUDIO __stdcall AIL_quick_load_and_play(const char *filename, unsigned int loop_count, int wait_request)
{
	return nullptr;
}

void __stdcall AIL_quick_set_volume(HAUDIO audio, float volume, float extravol)
{
}

int __stdcall AIL_quick_startup( int use_digital, int use_MIDI, unsigned int output_rate, int output_bits, int output_channels)
{
	return 0;
}

void __stdcall AIL_quick_handles(HDIGDRIVER *pdig, HMDIDRIVER *pmdi, HDLSDEVICE *pdls)
{
	if (pdig) *pdig = nullptr;
	if (pmdi) *pmdi = nullptr;
	if (pdls) *pdls = nullptr;
}

void __stdcall AIL_sample_volume_pan(HSAMPLE sample, float *volume, float *pan)
{
	if (volume) *volume = 0.0f;
	if (pan) *pan = 0.5f;
}

void __stdcall AIL_set_3D_sample_occlusion(H3DSAMPLE sample, float occlusion)
{
}

char * __stdcall AIL_set_redist_directory(const char *dir)
{
	return g_emptyString;
}

int __stdcall AIL_set_sample_file(HSAMPLE sample, const void *file_image, int block)
{
	return 0;
}

void __stdcall AIL_set_sample_volume_pan(HSAMPLE sample, float volume, float pan)
{
}

void __stdcall AIL_set_stream_volume_pan(HSTREAM stream, float volume, float pan)
{
}

void __stdcall AIL_stream_volume_pan(HSTREAM stream, float *volume, float *pan)
{
	if (volume) *volume = 0.0f;
	if (pan) *pan = 0.5f;
}

unsigned long __stdcall AIL_get_timer_highest_delay(void)
{
	return 0;
}

} // extern "C"
