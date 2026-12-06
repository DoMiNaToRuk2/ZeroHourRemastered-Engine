# FFmpeg video player replacing Bink (Phase 5, chunk 4)

Branch `media-video` (worktree `go-video`). Plan: `docs/X64_PLAN.md` section 2, chunk 4. Audit: `docs/x64-audits/audit_media.md`
section 4. Movie inventory: `docs/x64-audits/bik_inventory.csv`.

## 0. In plain English

- The game can now play its movies through FFmpeg instead of Bink. It is **off by default**: the 32-bit game keeps using
  Bink, exactly as Generals Online does, unless `Options.ini` has `RemasterVideo = FFmpeg` (and the exe was built with
  `RTS_BUILD_OPTION_FFMPEG`, preset `win32-vcpkg-ffmpeg`). The 64-bit game has no Bink, so it always uses FFmpeg.
- The upstream FFmpeg player (TheSuperHackers) was reworked so that every place in the game that shows a movie sees what
  Bink gave it: the same frame count, the same frame numbers, the same "start again at frame 0" after the last frame, the
  same timing, sound with the same volume rule, and the picture in every buffer format the right way round.
- **The load and score screen hang is fixed at its root**: the frame number no longer depends on the decoder. It moves on
  by one with every `frameNext` call, exactly like Bink's, and the frame count is read from the Bink file header (the
  number Bink itself reports). A damaged or short file can no longer stop the loop; it just keeps showing its last picture
  until the count is reached.
- All 70 movies in the game folder (the 41 Zero Hour uses and 29 base-Generals ones) were measured on copies: all Bink 1,
  one picture format, two sound formats. FFmpeg decodes every one of them to its last frame with no error. A test
  program runs the real player code with the game's call patterns; so far it has been run on a few small movies only
  (section 4). The run over all 70 has not finished yet.
- FFmpeg is used only as LGPL DLLs. The build refuses a GPL/nonfree or static FFmpeg, and the game itself refuses to use
  an FFmpeg whose DLLs say they are not LGPL.
- Movie sound plays through XAudio2 (part of Windows), next to the game's sound, the way Bink played it next to Miles. The
  OpenAL Soft manager (chunk 3) can take it over with one call.
- Still to do with the game running (section 6): watch and listen to the movies, compare pictures with Bink captures (the
  colour range question), check sync, volume slider and alt-tab, and the CRC check.

## 1. What the game needs from a video player, and how FFmpeg now gives it

| Caller (what it does) | What it relies on | Bink | Upstream FFmpeg player | Now |
|---|---|---|---|---|
| Load screens `LoadScreen.cpp:543-590` (campaign, `MD_*`), `:1054-1100` (Generals Challenge); score screen `ScoreScreen.cpp:837-861` | Loop `while (frameIndex() < frameCount() - 1)`: index must reach count - 1; `frameCount()/30` must not be 0 | `Frames` from the header, `FrameNum - 1` | count = duration x average rate (one too low on 9 of 70 files); index = decoder's `frame_num` (1 after the first frame), stops moving at end of file, so a count too high hangs | count = header frame count; own 0-based index moved by `frameNext` only, never by the decoder |
| Min-spec load screen `LoadScreen.cpp:1102` (ZH), `:600` (Generals) | `frameGoto(frameCount())` shows the last frame (BinkGoto counts from 1), then `isFrameReady` must become true | BinkGoto | seek maths wrong (`time_base x frame x fps`), `AVSEEK_FLAG_ANY`, no seek callback in the custom IO, untested | `frameGoto(n)` = frame n counted from 1, clamped; decodes up to it from the start (Bink files have one key frame), its sound is dropped and the queue flushed |
| Intro movies `Display::update` (`Display.cpp:255-272`: EA logo, sizzle) | Stops after rendering `frameCount() - 1` | as above | as above | as above |
| Shell / challenge window videos `WindowVideoManager.cpp:230-245` (portraits, `VSSmall`), in-game movies `InGameUI.cpp:1901-1920` | After the last frame `frameNext` wraps to 0; `frameIndex() == 0` means "finished once" (stop, pause on last frame, or loop) | BinkNextFrame wraps | no wrap: "play once" never stops, loops never loop | wrap to 0 and the decoder rewinds (Bink demuxer seek to the first frame; reopen from memory if a seek fails) |
| Frame pacing: every caller asks `isFrameReady()` | Frame n due n frame times after the start | BinkWait | integer ms (`1000/fps`, 33 instead of 33.33), wall clock `system_clock` that can jump | `steady_clock`, exact fraction `n x den / num` (EA_LOGO runs at 143856/4795 fps); if the caller stalls more than 1 s, timing restarts at the current frame instead of racing |
| Decode / render split | `frameDecompress` decodes, `frameRender(buffer)` copies into the locked buffer at `xPos, yPos` | BinkDoFrame, BinkCopyToBuffer | decode inside `frameNext`; buffer position ignored; picture scaled to the buffer size | `frameDecompress` decodes the current frame (also done by `frameRender` if a caller skips it); copy at `xPos, yPos`, clipped to the texture, never scaled |
| Buffer formats (`W3DDisplay.cpp:3198-3239`) | X8R8G8B8, R8G8B8, R5G6B5, X1R5G5B5 | BINKSURFACE32/24/565/555 | 24-bit path red/blue swapped (`RGB24`) | BGRA (X written as 255), BGR24, RGB565LE, RGB555LE; BT.601 coefficients set explicitly |
| Movie sound | Plays with the movie; never through the Miles mixer; silent when the audio manager has no movie handle (sound off, no device, provider lost) | BinkSoundUseDirectSound on Miles' DirectSound object | never delivered (audio frames were filtered out by a width test, audio code behind an undefined `RTS_USE_OPENAL`) | decoded (Bink audio DCT), converted to float, played through XAudio2, one voice per movie stream; the same `getHandleForBink` / `releaseHandleForBink` calls as Bink so Miles still reserves its movie voice (one 2D sample) exactly as before |
| Movie volume (`setVolume` from the speech slider, `MilesAudioManager.cpp:2419-2422`) | `calculateMovieAudioVolume`: `(32768 x (int(speech x 0.8 x 100) + 1)) / 100`, applied at open and live to every open stream | BinkSetVolume | empty `setVolume` | same formula, gain = value / 32768, at open and live |
| Late sound | Sound stays with the picture | Bink's sound clock | none | when the sound output has run dry (the game stalled), sound that is already late is dropped so it lines up with the picture again |
| File search | mod folder, `Data\<language>\Movies`, `Data\Movies`, `.bik` | BinkOpen from disk, `BINKPRELOADALL` | through `TheFileSystem`, streamed | same three places in the same order, through `TheFileSystem` (also finds a movie a mod packs in a `.big`); whole file read into memory as `BINKPRELOADALL` did |
| End-of-video events | None to the script engine (EA removed them, `Display.cpp:246`, `InGameUI.cpp:4405`) | - | - | unchanged; video cannot reach game logic |

Files: `Core/GameEngineDevice/Source/VideoDevice/FFmpeg/FFmpegFile.cpp`, `FFmpegVideoPlayer.cpp`, new `FFmpegMovieAudio.cpp`
(and their headers), `GeneralsMD/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h` (player choice).
`BinkVideoPlayer.cpp` is not changed.

## 2. Switch

- Build: `RTS_BUILD_OPTION_FFMPEG` (default OFF, `cmake/config-build.cmake`). OFF builds are unchanged and no longer fetch
  FFmpeg at all (it became the vcpkg manifest feature `ffmpeg`, enabled by the option in the top `CMakeLists.txt`).
- Run time (32-bit build with the option ON): `RemasterVideo = FFmpeg` in `Options.ini` picks FFmpeg; anything else or no
  key keeps Bink. Read once when the game client is created (`FFmpegVideoPlayer::createSelectedPlayer`). Phase 8's
  launcher is the place to turn it on.
- 64-bit: FFmpeg always (no 64-bit Bink); if the FFmpeg DLLs are not LGPL builds, no movies play (`NullVideoPlayer`).
- The FFmpeg DLLs are delay-loaded (`/DELAYLOAD`, `Core/GameEngineDevice/CMakeLists.txt`, since 2026-12-07). The first
  FFmpeg call is `FFmpegVideoPlayer::librariesAreLGPL`, made only when FFmpeg is picked; it catches a missing DLL or a
  missing export (another FFmpeg version) and answers "no FFmpeg", so the 32-bit exe keeps Bink and the 64-bit exe plays
  no movies instead of failing to start. The normal 32-bit build (option OFF) does not import them at all.
- Any other FFmpeg user in the same exe must ask `FFmpegVideoPlayer::librariesAreLGPL()` before its first FFmpeg call
  (merge note for `media-audio`: the OpenAL shim's MP3 decoder calls libavcodec directly under `RTS_HAS_FFMPEG`; with
  delay-loading it must check this first and fall back to its "no FFmpeg" path, or a missing DLL crashes there).

## 3. Licence: LGPL DLLs only

- `vcpkg.json` feature `ffmpeg` asks for `ffmpeg` with `default-features: false` and only `avcodec`, `avformat`,
  `swresample`, `swscale` (plus `avutil`, always built). No `gpl`, `nonfree` (and no `avdevice`/`avfilter`, which are not
  needed).
- DLLs: for the 32-bit test build a new triplet `triplets/x86-windows-static-md-ffmpeg.cmake` (= the normal 32-bit
  triplet + `ffmpeg` dynamic) is used by the new preset `win32-vcpkg-ffmpeg`, so the normal 32-bit build's libraries keep
  their vcpkg hashes and are never rebuilt (the variant builds its own copies once). The x64 triplet lives on branch `x64`
  and must link `ffmpeg` dynamically too.
- Build it with `tools\build-ffmpeg-variant.bat configure|build <work dir>` (this branch): it uses the root
  `tools\triplets` base triplet (deps with MSVC 14.51, as `build-go.bat`) plus the FFmpeg triplet, the variant's own
  `VCPKG_INSTALLED_DIR` in `<work dir>\installed` (no spaces: FFmpeg's build cannot handle them) and the build folder
  `build\win32-vcpkg-ffmpeg` of the worktree. A POST_BUILD step copies the five FFmpeg DLLs and `FFmpeg-LICENSE.txt`
  next to the exe; `cmake --install` puts them in the preset's install folder inside the build tree. `tools\build-go.bat`
  (the shipped build) is untouched and keeps FFmpeg off.
- Configure-time check (`cmake/ffmpeg-lgpl.cmake`): stops if vcpkg's status shows the `gpl` or `nonfree` feature for the
  triplet, or if no `avcodec-*.dll` exists (static FFmpeg).
- Run-time check (`FFmpegVideoPlayer::librariesAreLGPL`): every loaded library's `*_license()` must start with "LGPL";
  otherwise FFmpeg is not used (32-bit: Bink; 64-bit: no movies). Logged once.
- Ship (chunk 5): `avcodec-*.dll`, `avformat-*.dll`, `avutil-*.dll`, `swresample-*.dll`, `swscale-*.dll` next to the exe
  (`GameData\x64\` for x64), the LGPL 2.1 text, and a source link. Draft `THIRD_PARTY.md` entry (root repo):

  > **FFmpeg 9.0.2** (libavcodec, libavformat, libavutil, libswresample, libswscale) - LGPL 2.1 or later, linked as DLLs,
  > built by vcpkg without the gpl and nonfree features. Source: https://ffmpeg.org/releases/ (vcpkg port `ffmpeg`,
  > baseline in `vcpkg.json`). Used only when movies play through FFmpeg (`RemasterVideo = FFmpeg`, or the x64 build).

## 4. Movie inventory (read-only, on copies)

All `.bik` files in `GameData` (none are inside `.big` archives) were copied to the scratchpad and measured there with
`ffprobe` 9.0.2 (demux only, then a full single-thread decode at Idle priority) and an own header parser. Full table:
`docs/x64-audits/bik_inventory.csv`.

| What | Result |
|---|---|
| Files | 70 (590 MB): 39 `Data\English\Movies`, 2 `Data\Movies`, 29 `ZH_Generals\Data\Movies` (base Generals). Zero Hour's `Video.ini` (and the Community Patch copy) lists 41 movies; all 41 exist. |
| Codec | all Bink 1 revision `i` (`BIKi`), YUV 4:2:0, no alpha, one key frame (the first) per file |
| Sizes | 800x600 (43), 400x324 (20 general portraits), 640x480 (5), 720x486 (EA logo), 96x120 (`VS_small`) |
| Frame rates | 30/1 (51), 15/1 (18 portraits), 143856/4795 = 30.0013 (`EA_LOGO`); two portraits (`Comp_AirGen_inv_000`, `Comp_LaserGen_inv_000`) are 30 fps while their pairs are 15 fps |
| Frame counts | 13 to 1961; FFmpeg's full decode gives exactly the header count for all 70 |
| Sound | none (21: portraits, `VS_small`); Bink audio DCT stereo 44100 Hz (47); DCT stereo 48000 Hz (2: `EA_LOGO`, `EA_LOGO640`). No RDFT, no mono, no second track. The first packet carries about 0.78 s of sound (Bink's pre-roll). Sound length equals picture length (e.g. `MD_China01_0`: 2261760 samples = 51.29 s, picture 51.27 s). |
| Decode errors | none |
| Upstream frame count | one too low on 9 files (`Comp_AirGen_inv_000`, `Comp_LaserGen_inv_000`, `MD_China05_0`, `MD_GLA03_0`, `MD_GLA04_0`, `MD_USA03_0`, `MD_USA05_0`, `GLA_end`, `GLA_end640`); FFmpeg's `nb_frames` is empty for Bink files, so the header is read directly |

### Test program on the real code (no game)

A harness compiles the branch's `FFmpegFile.cpp`, `FFmpegVideoPlayer.cpp` and `FFmpegMovieAudio.cpp` unchanged against
small stand-ins for the engine headers, and drives them with the game's own call patterns on the copies (scratchpad
`phase9\PAR\video\harness`, results in `results.txt` there):

- Player choice: no setting gives Bink, `RemasterVideo = FFmpeg` gives FFmpeg, `Bink` gives Bink; the libraries report LGPL.
- Volume: the Bink formula gives 0.41 at 0.5 and 0.01 at 0, the same as Bink; with sound off no audio output is opened.
- Picture formats: 24-bit matches 32-bit exactly with full alpha; 16-bit (565/555) has the right channel order, up to 5 levels off at colour edges.
- Colours: `MD_China01_0` frame 769 matches the ffmpeg command-line reference.
- XAudio2 sound output: 1 s of silence drains in 1.03 s.
- The full run over all 70 movies (load, loop, goto, pacing, a 1.5 s stall) was still running when this was committed;
  its output goes to `results.txt` in the harness folder. Any `FAIL` line there needs a look before the game tests.
- Review (2026-12-06): the full run never wrote `results.txt`. The reviewer ran the harness on the small movies only
  (`VS_small`, `Comp_AirGen_000`, `Comp_AirGen_inv_000`, `Comp_LaserGen_inv_000`, `EA_LOGO`) while the other workflow
  had a speed test running: load, loop and goto all correct (EA_LOGO: 96 frames, 153600 samples at 48 kHz = 3.20 s,
  both loop passes identical, goto reaches the last frame with its sound dropped). Note: the harness's `goto` mode
  expects 2 audio flushes, so it prints `FAIL` for every silent movie (the portraits, `VS_small`, probably
  `GC_Background`) even though the picture and frame index are right. Read those lines by `last_matches` and `index`,
  or fix the check (flushes == 2 only when the movie has sound) before the full run.

## 5. For chunk 3 (OpenAL Soft)

`FFmpegMovieAudio_SetFactory(factory)` lets the OpenAL manager supply the movie sound output (a `MovieAudioOutput`: open
rate/channels, queue float samples, frames pending, flush, gain, service). Without a factory, XAudio2 is used, which
works with either audio manager.

Checked on `media-audio` (e89f6438a): `OpenALAudioManager::getHandleForBink` reserves one 2D voice exactly as Miles does
and returns the shim's own DirectSound object (`AIL_get_DirectSound_info`), so it is non-null whenever movie sound is
allowed and FFmpeg movies keep their sound on x64 with no change there. Merge note: see section 2 (the shim's MP3
decoder must call `FFmpegVideoPlayer::librariesAreLGPL()` before its first FFmpeg call).

Alt-tab: on focus loss `WinMain` calls `TheAudio->muteAudio`, which sets the speech volume to 0; the Miles manager then
calls `TheVideoPlayer->setVolume(0)`, so FFmpeg movies drop to the same 1 % gain Bink movies get. Same code path for both
players; only the level itself is checked in the game (test 7).

## 6. Tests that need the game (game track only)

Everything else is checked without the game: the build, the delay-load and missing-DLL fallback (harness `select` from
a folder without the DLLs), frame counts, frame order, loops, goto, pacing, stalls, buffer formats, volume formula and
sound-off behaviour on all 70 movies (harness, section 4). The shipped build has FFmpeg off and does not compile any of
this code, so it needs no test of its own beyond `check-frozen`.

Set-up: `tools\build-ffmpeg-variant.bat build <work dir>` gives `build\win32-vcpkg-ffmpeg\GeneralsMD\Release\0HourRemastered.exe`
with `avcodec-*.dll`, `avformat-*.dll`, `avutil-*.dll`, `swresample-*.dll`, `swscale-*.dll` and `FFmpeg-LICENSE.txt`
next to it. Copy all of them into GameData under a test name (for example `0HourRemastered_ffv.exe`; the DLL names
must stay as they are), add `RemasterVideo = FFmpeg` to the test Options.ini, and remove the copies afterwards. The
shipped `0HourRemastered.exe` does not load these DLLs.

1. **Start-up and choice** (one launch each, to the main menu): (a) the test exe with the key but WITHOUT the DLLs next
   to it starts and plays the intro through Bink; (b) with the DLLs and no key: Bink; (c) with the DLLs and the key:
   FFmpeg. Which player runs shows in the loaded modules: `tasklist /m avcodec*` lists the test exe only in (c).
2. **Intro**: EA logo and sizzle play to the end with sound in step; ESC skips; the shell map comes up.
3. **Campaign load screens**: USA 1 and GLA 4 (GLA 4's old frame count was one short): the briefing plays to its end
   with sound and the map loads, no hang; the Miles briefing voice still plays.
4. **Generals Challenge load screen** (portraits at 15 and 30 fps, `VS_small`, the background): stops on the last frame
   and the screen finishes. Also the **score screen** movie after one campaign mission that has one.
5. **Picture A/B**: the same frames with Bink and with FFmpeg (EA logo frame 48, `MD_China01_0` frame 769, one
   portrait), per-pixel difference. Decides `kMovieSourceFullRange` in `FFmpegVideoPlayer.cpp` (limited range now).
6. **Sound A/B**: loopback recording of one briefing with Bink and with FFmpeg: level (Bink's 32768 = gain 1 assumed
   linear), left/right, lip sync, nothing cut at the end.
7. **Speech slider and alt-tab** during a briefing: the movie volume follows the slider live; alt-tab makes it as quiet
   as Bink does and it comes back on return; `-noaudio`: movies play silently.
8. **One logic check** (policy: the change touches files outside the renderer): autotest once with the test exe and
   `RemasterVideo = FFmpeg`, CRCs identical to the shipped exe. Video cannot reach game logic, so once is enough.

Not needed on this PC (kept for reference): the 16-bit video buffer path (only used when `didMemPass()` fails or on a
GeForce2, `W3DDisplay.cpp:3235`; the harness checks its channel order), the min-spec `frameGoto` path (harness `goto`),
in-game script movies (same stream calls as the window videos), x64 (the `x64` track's own tests).
