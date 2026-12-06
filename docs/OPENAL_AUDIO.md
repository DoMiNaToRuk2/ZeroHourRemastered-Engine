# OpenAL Soft audio back end (Phase 5 chunk 3)

_Branch `media-audio`, 2026-12-06. Plan: `docs/X64_PLAN.md` chunk 3; design: `docs/x64-audits/audit_media.md`._

## What it is

- `RTS_BUILD_OPTION_OPENAL` (CMake, **default OFF**) builds a second audio back end into the game next to Miles. The
  shipped build is unchanged: with the option off nothing new is compiled, linked or installed.
- With the option on, Miles stays the default. The OpenAL back end is used only when `Options.ini` has
  `RemasterAudio = OpenAL` (Phase 8's launcher will set it) **and** `OpenAL32.dll` loads from the exe's own folder;
  otherwise the game makes the Miles manager as before (`Win32GameEngine::createAudioManager`).
- It works in the 32-bit build and compiles for x64 (Miles has no 64-bit DLL, so x64 needs it).

## How it keeps Miles' behaviour

`OpenALAudioManager.cpp` is `MilesAudioManager.cpp` copied line for line, in `namespace OpenALAudio`, with the
Miles calls served by `OpenALMilesShim` (the 60-odd `AIL_*` calls the manager uses, re-implemented on OpenAL Soft).
So everything on the game side is literally the same code: voice pools (4 2D, 25 3D, 3 streams from
AudioSettings.ini) and the order handles are reused in, priorities and interrupts, `getEffectiveVolume` (the
game's own distance fade), attack/sound/decay portions, loops and their delays, fades, speech/music rules,
`hasMusicTrackCompleted`, the file cache and its size accounting, the movie voice, the forced briefing voice. The
differences from `MilesAudioManager.cpp` are marked "0 Hour Remastered (OpenAL)": names, namespace, the cache
keeping decoded sounds as shim objects, two 64-bit-clean casts, and the selection function.

Audio lengths (they reach the CRC): `AIL_open_stream` accepts exactly the files Miles opens and
`AIL_stream_ms_position` reports Miles' length to the millisecond, through `AudioFileFormat::milesLengthMS`, which
copies Miles' arithmetic in the game's FPU mode. Proven for every audio file of the game and 689 edge-case files
(`tools/audio/README.md`). With sound off the device is not opened and lengths stay 0, as in Generals Online.

The shim, call by call (details in the comments of `OpenALMilesShim.cpp`):

| Miles | OpenAL back end |
|---|---|
| 2D / 3D sample handles | one OpenAL source each, made once; released handles are reused |
| end-of-sample / end-of-stream callbacks (Miles' timer thread) | a 5 ms service thread; the callback runs without the shim's lock (no deadlock with the cache's mutex) and is dropped if the handle was restarted, released or its callback removed meanwhile |
| `AIL_stop_*` / `AIL_resume_*` | pause / resume (a stopped sample does not end), as Miles |
| volume (float) | linear gain |
| 2D sounds, streams | direct stereo; mono is duplicated to both channels |
| 3D position, listener | OpenAL panning, distance model none (see A/B 2), Miles' up (0,0,-1) becomes (0,0,+1) |
| playback rate (pitch) | reset to the file's rate by `AIL_set_*sample_file`, as Miles; so 2D pitch shifts are lost (the manager sets them before the file) and 3D ones apply |
| occlusion | EFX low-pass, high-frequency gain 1 - occlusion |
| delay filter (mix 0) | not rendered |
| streams | 4 queued buffers of 4,096 frames; WAV (PCM, IMA ADPCM) by our own decoder, MP3 by FFmpeg's libavcodec (`RTS_HAS_FFMPEG`); loop count as Miles (falls when a pass is heard); without FFmpeg an MP3 plays silence for its Miles length |
| `AIL_quick_load_and_play` (briefing voice) | whole file decoded into one buffer on its own source |
| `AIL_get_DirectSound_info` | our own DirectSound object (dsound.dll loaded at run time), so the 32-bit Bink player keeps movie sound and the speaker configuration still picks the provider |
| 3D providers, filters | the same names in the same order as Miles 6 lists them (`tools/audio/miles_providers.cpp`) |
| output | stereo, 44.1 kHz, HRTF off, no output limiter (Miles clips) |

## Checked so far (no game needed)

- Compile checks, one translation unit at a time: `OpenALMilesShim.cpp` (x86 with and without FFmpeg, x64 with and
  without), `OpenALAudioManager.cpp` (x86 release and debug defines, x64), `Win32GameEngine.cpp` with
  `RTS_HAS_OPENAL` (Miles' and the shim's declarations in one file).
- `tools/audio/length_table_test`: 9,327 / 9,327 lengths and 3,307 / 3,307 ADPCM decodes equal to Miles.
- `tools/audio/shim_test` (OpenAL Soft's silent null output): x86 and x64 pass.
- Not done here: a full CMake configure/build with the option on (needs vcpkg's manifest install and the whole
  build; left to the main session's build).

## Still to test in the game (A/B against Miles, loopback recordings)

1. Centre level of 2D mono sounds and mono speech (`MONO_2D_GAIN`, now 1.0 on each channel).
2. 3D: pan law and left/right, and the distance roll-off. The game passes Miles its min/max distances swapped,
   so Miles' own roll-off should not start inside the game's audible range; the back end uses no roll-off.
3. Occlusion low-pass strength (and that it stays on a 3D handle until set again, as assumed for Miles).
4. 2D pitch shift lost and 3D pitch shift applied, as in Miles.
5. Clipping / loudness in big battles (no limiter, like Miles' clipping).
6. Music: next / previous track, fades, "music finished N times" script conditions.
7. EVA and unit speech, interrupting speech, the speech/sound/music sliders, focus loss (pause / resume).
8. Mission briefing voice (quick API) and its volume.
9. Movie sound with the 32-bit Bink player (DirectSound object), and with the x64 FFmpeg player once chunk 4 lands.
10. The 32-bit build with `RemasterAudio = OpenAL`: autotest 10/10 and GO replays with CRCs identical to Miles.
11. A missing `OpenAL32.dll` falls back to Miles; sound off gives 0 ms lengths.
12. Stress (long skirmish with many short and looping sounds, map changes, alt-tab): no crash or stuck sound.

## Known risk: end callbacks run without the shim's lock (review, 2026-12-06)

Miles runs an end callback while holding its own lock, so a main-thread `AIL_register_EOS_callback(nullptr)` /
`AIL_stop_sample` / `AIL_close_stream` (in `releaseMilesHandles`) waits for a callback already running, and only
then does the manager erase and delete the `PlayingAudio`. The shim drops its lock before calling back (to avoid
the cache-mutex deadlock Miles' design allows), so a callback that has passed its generation check can still be
inside `notifyOfAudioCompletion` (finding the `PlayingAudio`, or `playSample` for the next loop or portion, which
may read a file) while the main thread stops, erases and deletes that same `PlayingAudio`. The window is small,
but the result is not only "a new sound cut short": it can be a use-after-free (a crash) or a sound restarted on
a handle the manager has already put back in its free pool. A fix that keeps both safety properties would make
the main thread's callback-removing calls wait for an in-flight callback on that same handle, except when the
main thread holds the file cache's mutex (the deadlock case); that needs the user's decision and in-game testing.

## THIRD_PARTY.md entry (to add to the root `THIRD_PARTY.md`)

> ### OpenAL Soft (audio back end, Phase 5 chunk 3)
>
> | Code | Version | Licence | How it is used |
> |---|---|---|---|
> | **OpenAL Soft** by Chris Robinson and contributors (`kcat/openal-soft`) | 1.25.2 (vcpkg port `openal-soft`) | **LGPL-2.0-or-later** (GNU Library GPL 2); portions **BSD-3-Clause** (Archontis Politis, Anis A. Hireche, Christopher Robinson: spherical-harmonic code) and a modified **PFFFT** (BSD-like, Julien Pommier / UCAR) | a separate `OpenAL32.dll` next to the game, loaded at run time by full path (`LoadLibraryEx`, no import library); never linked into the exe; the user can replace it. Only with `RTS_BUILD_OPTION_OPENAL` and `RemasterAudio = OpenAL`. Licence texts: vcpkg's `share/openal-soft/copyright`, shipped next to the DLL as `OpenAL32-LICENSE.txt` (build copy and install step). |
> | **{fmt}** (Victor Zverovich and contributors), inside `OpenAL32.dll` | 12.2.1 (vcpkg port `fmt`) | **MIT** | linked into OpenAL Soft's DLL by vcpkg (`001-devendor-fmt.patch`); its licence ships as `OpenAL32-fmt-LICENSE.txt` |
>
> Built with MSVC toolset 14.51 for this one port (the triplets pin it: OpenAL Soft 1.25.2 does not compile with
> 14.52, `alc.cpp:1784`). MP3 decoding in the back end uses FFmpeg's libavcodec, already a GO dependency
> (section 3; LGPL, its own entry when chunk 4 ships it as DLLs).
