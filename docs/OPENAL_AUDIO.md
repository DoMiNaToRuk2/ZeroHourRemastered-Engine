# OpenAL Soft audio back end (Phase 5 chunk 3)

_Branch `media-audio` (based on `remaster` since 2026-12-06), 2026-12-06. Plan: `docs/X64_PLAN.md` chunk 3 and design: `docs/x64-audits/audit_media.md`, both on branch `x64`._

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
| end-of-sample / end-of-stream callbacks (Miles' timer thread) | a 5 ms service thread; the callback runs without the shim's lock (no deadlock with the cache's mutex) and is dropped if the handle was restarted, released or its callback removed meanwhile; one already running when its handle is taken away is revoked (see "End callbacks and the main thread") |
| `AIL_stop_*` / `AIL_resume_*` | pause / resume (a stopped sample does not end), as Miles |
| volume (float), pan | Miles' curves: gain volume^(5/3), 2-D pan law share^0.3 (0.812 per channel at the centre); see "Miles' curves" |
| 2D sounds, streams | direct stereo; mono is duplicated to both channels |
| 3D position, listener, distances | Miles Fast 2D Positional Audio computed in the shim (distance roll-off, pan, behind = 0.75), handed to OpenAL as a relative source at the angle that gives the same left/right gains |
| playback rate (pitch) | reset to the file's rate by `AIL_set_*sample_file`, as Miles; so 2D pitch shifts are lost (the manager sets them before the file) and 3D ones apply |
| occlusion | EFX low-pass, high-frequency gain mapped from the occlusion to give Miles' loss |
| resampling | OpenAL Soft's "Linear" resampler (Miles interpolates linearly; same spectrum) |
| delay filter (mix 0) | not rendered |
| streams | 4 queued buffers of 4,096 frames; WAV (PCM, IMA ADPCM) by our own decoder, MP3 by FFmpeg's libavcodec (`RTS_OPENAL_MP3`, see "Building it"); loop count as Miles (falls when a pass is heard); without FFmpeg an MP3 plays silence for its Miles length |
| `AIL_quick_load_and_play` (briefing voice) | whole file decoded into one buffer on its own source |
| `AIL_get_DirectSound_info` | our own DirectSound object (dsound.dll loaded at run time), so the 32-bit Bink player keeps movie sound and the speaker configuration still picks the provider |
| 3D providers, filters | the same names in the same order as Miles 6 lists them (`tools/audio/miles_providers.cpp`) |
| output | stereo, 44.1 kHz, HRTF off, no output limiter (Miles clips) |

## Building it (32-bit, no game needed)

The shipped x86 triplet links every vcpkg package statically and is shared with the shipped build, so OpenAL Soft
is built separately as a DLL with its own manifest and triplets, and the game is pointed at it:

```
tools\audio\openal-soft\build-openal-soft.bat <install root> x86
cmake --preset win32-vcpkg -B <build dir> -DRTS_BUILD_OPTION_OPENAL=ON ^
      -DRTS_OPENAL_SOFT_DIR=<install root>\x86-windows-static-md  (plus build-go.bat's usual -D options)
cmake --build <build dir> --config Release --target z_generals
```

- `RTS_OPENAL_SOFT_DIR` is a prefix with `include\AL`, `bin\OpenAL32.dll` and `share\` (licence texts). Left empty,
  the vcpkg manifest feature `openal` is used from `VCPKG_INSTALLED_DIR`; that needs a triplet linking openal-soft
  dynamically, which the x64 triplet on branch `x64` does (so x64 can keep the manifest route).
- MP3 decoding: with the OpenAL option on, the build links vcpkg's FFmpeg (already a dependency of the game) and
  defines `RTS_OPENAL_MP3` for the audio code only. It does not define `RTS_HAS_FFMPEG`, so movies stay on Bink.
- The build copies `OpenAL32.dll`, `OpenAL32-LICENSE.txt` and `OpenAL32-fmt-LICENSE.txt` next to the exe.
- 2026-12-06 build of this branch: see "Checked so far".

## Checked so far (no game needed)

- Full 32-bit build of `z_generals` with `RTS_BUILD_OPTION_OPENAL=ON` (go-audio `build\win32-openal`, own copy of
  the vcpkg packages, OpenAL Soft 1.25.2 DLL from the prefix): **builds and links**, no
  warnings from the new files. Output `build\win32-openal\cmake\GeneralsMD\Release\0HourRemastered.exe` (CRC32
  5E4156D7) with `OpenAL32.dll` (4ABA3A7C) and both licence texts copied next to it. The exe does not import
  `OpenAL32.dll` (loaded at run time) or any FFmpeg DLL (libavcodec's MP3 decoder is linked in); FFmpeg's static
  libraries add an import of the Windows system DLL `AVIFIL32.dll`. It still imports `mss32.dll` (Miles stays
  the default). Not run: it needs the game (list below). `build-openal-soft.bat` itself was not re-run tonight
  (the PC's one vcpkg slot was busy); the prefix used is the earlier `openal-soft` 1.25.2 x86 DLL build with the
  same triplet settings.
- Compile checks, one translation unit at a time: `OpenALMilesShim.cpp` (x86 with and without FFmpeg, x64 with and
  without), `OpenALAudioManager.cpp` (x86 release and debug defines, x64), `Win32GameEngine.cpp` with
  `RTS_HAS_OPENAL` (Miles' and the shim's declarations in one file).
- `tools/audio/length_table_test`: 9,327 / 9,327 lengths and 3,307 / 3,307 ADPCM decodes equal to Miles.
- `tools/audio/shim_test` (OpenAL Soft's silent null output), x86 with FFmpeg, after the callback fix: all pass,
  including the new checks: a running end callback whose handle is taken away is revoked (its file and start are
  dropped, nothing waits), an unrevoked one restarts its own handle normally, the callback serials, and a voice
  refusing a sound the cache has freed.

## Miles' curves (measured 2026-12-08, the A/B loudness fix)

The first game A/B (2026-12-07) found B 4.6-10 dB louder than Miles: the shim played Miles' float volume as a linear
gain and used OpenAL's own panning. Miles' real mixer was then measured offline and silently with the game's own
`mss32.dll` 6.5c: `tools/audio/miles_levels.cpp` makes Miles mix into a captured waveOut (DirectSound is kept away,
so nothing reaches the sound card) and plays test tones through the same calls as the manager. Results (gain of each
output channel for a 1 kHz tone, 44.1 kHz output):

- **Volume law** (2-D samples, streams, 3-D samples, quick API alike): gain = volume^(5/3). Volume 0.5 is -10.0 dB,
  0.1 is -33.3 dB (linear would be -6.0 and -20.0). This was most of the excess.
- **2-D pan law**: left (1-pan)^0.3, right pan^0.3; pan 0.5 (all the game uses) is 0.812 (-1.81 dB) per channel, for
  mono and stereo files. The shim used 1.0.
- **3-D (Miles Fast 2D Positional Audio, 2 speakers)**: the first distance `AIL_set_3D_sample_distances` is given is
  the minimum (full volume up to it, then min/distance), the second the maximum (silent beyond it). The manager passes
  MinRange, MaxRange in that order, so Miles' roll-off is on (the shim had none). Pan: lateral =
  direction . (up x face), pan = 0.5 + asin(lateral)/pi, left 1-pan, right pan (0.5 each straight ahead, -6.0 dB);
  sources behind the listener (direction . face <= 0) at 0.75 of that.
- **Resampling**: Miles interpolates linearly; OpenAL Soft's "Linear" resampler gives the same spectrum (22 kHz noise:
  share above 4 kHz 53.4 % both, above 8 kHz 20.8 % both; the default cubic spline was a little brighter).
- **Occlusion**: a low-pass losing 0.5 / 2.9 / 5.6 / 9.2 / 17 dB of white noise at 0.1 / 0.5 / 0.75 / 0.9 / 1.0; the
  EFX shelf's high-frequency gain is mapped to give the same loss (1 - occlusion was up to 3.5 dB too dark). The shelf
  keeps more above 8 kHz than Miles' filter at 0.5-0.75 (the share above 4 kHz is within 5 points).

`tools/audio/shim_levels.cpp` plays the same cases through the shim (OpenAL Soft's wave writer as output) and
`shim_levels.py` compares: every 2-D, stream, quick, 3-D distance, 3-D volume and 3-D pan case (72 positions on three
elevations) is within 0.05 dB of Miles (0.23 dB at volume 0.05, i.e. -45 dB), occlusion within 0.1 dB up to 0.9.
OpenAL's own stereo panning is only the means: the shim computes Miles' left and right gains and places the source at
the angle (`s_alPan`, OpenAL Soft 1.25's measured "basic" stereo law) whose left/right ratio matches.

Not covered: the "Dolby Surround" provider (picked by the manager when Windows reports headphones, quad, surround,
5.1 or 7.1 speakers); the shim plays it with the same 2-speaker law.

## End callbacks and the main thread (fixed 2026-12-06)

The review found that the shim runs end callbacks without its lock, while Miles holds its lock and makes a
main-thread `AIL_register_EOS_callback(nullptr)` / `AIL_stop_sample` / `AIL_close_stream` wait for a running
callback. A callback that had passed its generation check could still be inside `notifyOfAudioCompletion` (or
`playSample` for the next loop or portion) while the main thread stopped, erased and deleted the same
`PlayingAudio`: a possible use-after-free, or a sound restarted on a handle already back in the free pool. Waiting
like Miles is not safe here: the main thread can hold the file cache's mutex (`openFile` -> `freeEnoughSpaceForSample`
-> `closeAnySamplesUsingFile` -> `releaseMilesHandles`) while the callback waits for that mutex in `openFile`.

The fix never waits:

1. **Revoke** (shim): the service thread records which handle's callback it is running. When another thread takes
   that handle away (callback set to null, handle released, stream closed), the callback is marked revoked, and
   every later call it makes on that handle does nothing. So it cannot restart a sound, register a callback or set
   a file on a handle that may already belong to another sound. The end state is the one Miles gives (the main
   thread's stop wins); calls that only pause (`AIL_stop_sample` alone) do not revoke, so a looping sound paused
   on focus loss still gets its next loop.
2. **Keep the PlayingAudio** (manager): `releasePlayingAudio` reads the shim's callback serials; if a callback that
   started before the release is still running, the `PlayingAudio` is parked and freed by `update()` (or after
   `AIL_shutdown` in `closeDevice`) once that callback has returned. Its `closeFile` then also covers a file the
   revoked callback opened, so the cache's counts stay right. A revoked callback that no longer finds its
   `PlayingAudio` returns quietly (no `DEBUG_CRASH`).
3. **Sounds freed by the cache** (`AIL_mem_free_lock`, called under the cache's mutex) are only marked dead; the
   service thread deletes them under the shim lock after detaching every voice, and a voice refuses a sound that is
   no longer alive. This also covers the cache evicting a file that a callback has just opened.

Lock order stays: cache mutex -> playing-list locks -> shim lock -> grave lock; the service thread never holds the
shim lock while calling back.

## A/B tests that need the game (for the game track)

Setup, once:
- Exe: `go-audio\build\win32-openal\cmake\GeneralsMD\Release\0HourRemastered.exe` (CRC32 5E4156D7), copied into GameData
  under a test name, e.g. `0HourRemastered_oal.exe`, with `OpenAL32.dll`, `OpenAL32-LICENSE.txt` and
  `OpenAL32-fmt-LICENSE.txt` next to it. Remove all four afterwards. The same exe is both sides:
  **A (Miles)** = no `RemasterAudio` line in Options.ini; **B (OpenAL)** = `RemasterAudio = OpenAL`. Restore the
  Options.ini files afterwards as usual.
- Which back end runs: `tasklist /m OpenAL32.dll` lists the game process only with B (the DLL is loaded only when
  Options.ini asks for OpenAL).
- Recorder: `tools\audio\loopback_rec.exe <out.wav> <seconds> [delay]` (build line in its header) records the
  default output device; `python tools\audio\ab_compare.py <A.wav> <B.wav>` lines the takes up and prints level,
  left/right balance, share above 4 kHz, peaks and clipping (pass: level and balance within 1 dB). Same Windows
  volume, same in-game sliders, nothing else playing.

Tests (each A then B, same camera and actions; a replay or `-remasterPauseCamera` view keeps them repeatable):

1. **Starts and falls back.** B reaches the main menu with menu music (MP3 through FFmpeg) and click sounds; with
   `OpenAL32.dll` renamed away B runs on Miles (no crash, `tasklist` shows no OpenAL32.dll). Sound turned off in
   Options: no device opened, the game runs.
2. **Logic unchanged (once).** `tools\run-autotest.ps1` with B: 10/10 and the same CRCs as A. Audio lengths reach
   the script engine (proven equal for every file without the game; this is the in-game confirmation). One GO
   replay with B: CRC identical to A.
3. **2-D centre level**: 30 s of menu clicks and unit-selection voices (mono 2-D) and EVA speech.
   Pass: level within 1 dB, balance within 1 dB (the curves are in "Miles' curves"; offline they match to 0.05 dB).
4. **3-D panning and distance**: one unit's looping sound (e.g. a War Factory or Supply Center hum) with the unit
   at the left edge, centre and right edge of the screen, then scrolled away until silent. Pass: balance per
   position within 1.5 dB of A, the same point where it fades out.
5. **Occlusion**: a sound off screen with a LowPassCutoff (fight just off the edge). Pass: "above 4 kHz" share
   within 3 points of A; adjust the EFX gain mapping in `applyOcclusion` if not.
   Offline: the shim's occlusion levels and HF share match Miles within 0.1 dB for 0-0.9 (1.0, a cutoff of 0, is
   2.4 dB louder than Miles' near-silence; no shipped sound uses it).
6. **Pitch**: sounds with a PitchShift in their INI (many weapon sounds): 3-D ones must shift, 2-D ones must not
   (Miles resets the rate when the file is set). Listen and compare the spectra of a single shot.
   Offline (2026-12-08, `miles_levels.exe ... pitch` vs `shim_levels`): 2-D rate set before the file is reset to the
   file's rate by both (1000 Hz stays 1000 Hz), 3-D x1.25 / x0.8 / x1.05 give 1250 / 800 / 1050 Hz in both (within
   0.1 Hz), levels equal. In game only a quick smoke check is left (weapon shots sound pitched as with Miles).
7. **Big battle loudness**: 60 s of a large fight (many 3-D sounds). Pass: level within 1 dB, similar peak and
   clipping counts (both clip; OpenAL Soft's limiter is off).
8. **Music**: track change (next/previous), fade out and in, a mission script that waits for "music finished"
   (e.g. a campaign mission's music cue). Pass: same timing (within 100 ms per track), no gap or overlap.
9. **Speech and sliders**: EVA and unit speech interrupting each other; move the sound, speech and music sliders
   during play; alt-tab out and back (sounds pause and resume, loops continue). Pass: same as A.
10. **Briefing voice** (quick API): a campaign briefing. Pass: plays once, same level (1 dB).
11. **Movie sound** (Bink through the shim's DirectSound object): the intro or a campaign movie. Pass: sound
    plays, same level, in sync.
12. **Stress (the callback fix)**: a 20-minute skirmish, 7 hard AIs, many short and looping sounds, three map
    changes and ten alt-tabs, with B. Pass: no crash or hang, no sound that keeps playing after its unit or
    building is gone, memory flat (no growth from parked PlayingAudio).

## THIRD_PARTY.md entry (to add to the root `THIRD_PARTY.md`)

> ### OpenAL Soft (audio back end, Phase 5 chunk 3)
>
> | Code | Version | Licence | How it is used |
> |---|---|---|---|
> | **OpenAL Soft** by Chris Robinson and contributors (`kcat/openal-soft`) | 1.25.2 (vcpkg port `openal-soft`) | **LGPL-2.0-or-later** (GNU Library GPL 2); portions **BSD-3-Clause** (Archontis Politis, Anis A. Hireche, Christopher Robinson: spherical-harmonic code) and a modified **PFFFT** (BSD-like, Julien Pommier / UCAR) | a separate `OpenAL32.dll` next to the game, loaded at run time by full path (`LoadLibraryEx`, no import library); never linked into the exe; the user can replace it. Only with `RTS_BUILD_OPTION_OPENAL` and `RemasterAudio = OpenAL`. Licence texts: vcpkg's `share/openal-soft/copyright`, shipped next to the DLL as `OpenAL32-LICENSE.txt` (build copy and install step). |
> | **{fmt}** (Victor Zverovich and contributors), inside `OpenAL32.dll` | 12.2.1 (vcpkg port `fmt`) | **MIT** | linked into OpenAL Soft's DLL by vcpkg (`001-devendor-fmt.patch`); its licence ships as `OpenAL32-fmt-LICENSE.txt` |
>
> Built with MSVC toolset 14.51 (the triplets in `tools/audio/openal-soft/triplets` pin it: OpenAL Soft 1.25.2 does
> not compile with 14.52, `alc.cpp:1784`). MP3 decoding in the back end uses FFmpeg's libavcodec, already a GO
> dependency (vcpkg's static libraries, linked into the exe only with `RTS_BUILD_OPTION_OPENAL`; LGPL, compatible
> with the game's GPL-3; its own entry when chunk 4 ships FFmpeg as DLLs).
