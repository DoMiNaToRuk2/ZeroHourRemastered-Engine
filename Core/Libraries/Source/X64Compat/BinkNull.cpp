// 0 Hour Remastered (Phase 5, x64): a stand-in for binkw32.dll that never opens a movie.
//
// There is no 64-bit Bink. Until the FFmpeg player (Phase 5 chunk 4) replaces BinkVideoPlayer on x64,
// BinkOpen returns null, which BinkVideoPlayer already treats as "this movie cannot be played" (the
// game skips it). The other functions are only reached with a handle BinkOpen returned, so they are
// never called; they are defined so the unchanged Bink code links.
// Only built for x64 (cmake/x64-deps.cmake); the 32-bit build still uses the real binkw32.dll.

// bink.h marks every function __declspec(dllimport); defining them here needs plain declarations.
#define __declspec(x)
#include <bink.h>
#undef __declspec

#pragma warning(disable : 4100) // unreferenced parameter

extern "C" {

HBINK __stdcall BinkOpen(const char *name, unsigned int flags)
{
	return nullptr;
}

void __stdcall BinkSetSoundTrack(unsigned int total_tracks, unsigned int *tracks)
{
}

int __stdcall BinkSetSoundSystem(SndOpenCallback open, unsigned long param)
{
	return 0;
}

void *__stdcall BinkOpenDirectSound(unsigned long param)
{
	return nullptr;
}

void __stdcall BinkClose(HBINK handle)
{
}

int __stdcall BinkWait(HBINK handle)
{
	return 0;
}

int __stdcall BinkDoFrame(HBINK handle)
{
	return 0;
}

int __stdcall BinkCopyToBuffer(
	HBINK handle, void *dest, int destpitch, unsigned int destheight, unsigned int destx, unsigned int desty, unsigned int flags)
{
	return 0;
}

void __stdcall BinkSetVolume(HBINK handle, unsigned int trackid, int volume)
{
}

void __stdcall BinkNextFrame(HBINK handle)
{
}

void __stdcall BinkGoto(HBINK handle, unsigned int frame, int flags)
{
}

} // extern "C"
