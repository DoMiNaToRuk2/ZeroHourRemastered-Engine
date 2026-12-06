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
- The FFmpeg DLLs are normal (not delay-loaded) imports. A 32-bit exe built with the option needs them next to it to
  start at all, even when it plays movies through Bink. The normal 32-bit build (option OFF) does not import them.

## 3. Licence: LGPL DLLs only

- `vcpkg.json` feature `ffmpeg` asks for `ffmpeg` with `default-features: false` and only `avcodec`, `avformat`,
  `swresample`, `swscale` (plus `avutil`, always built). No `gpl`, `nonfree` (and no `avdevice`/`avfilter`, which are not
  needed).
- DLLs: the x64 triplet (`triplets/x64-windows-static-md.cmake`) already links `ffmpeg` dynamically. For the 32-bit test
  build a new triplet `triplets/x86-windows-static-md-ffmpeg.cmake` (= the normal 32-bit triplet + `ffmpeg` dynamic) is used
  by the new preset `win32-vcpkg-ffmpeg`, so the normal 32-bit build's libraries keep their vcpkg hashes and are never
  rebuilt. **Note:** `tools\build-go.bat` copies the root `tools\triplets` over vcpkg's overlay folder; a 32-bit FFmpeg
  build through that script needs `x86-windows-static-md-ffmpeg.cmake` copied into `tools\triplets` too (root repo, not
  done here). The preset alone works with `cmake --preset win32-vcpkg-ffmpeg` (it uses the repo's `triplets` folder).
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
rate/channels, queue float samples, frames pending, flush, gain, service). Its `getHandleForBink` should keep reserving one
2D voice and return non-null while movie sound is allowed (as Miles does), and `releaseHandleForBink` should free it.
Without a factory, XAudio2 is used, which works with either audio manager.

## 6. Tests that need the game (not run here: the game belongs to the other workflow)

Build `win32-vcpkg-ffmpeg`, set `RemasterVideo = FFmpeg`, unless noted.

1. **Intro**: EA logo and sizzle play to the end with sound, in step; ESC skips; the game continues to the shell map.
   Repeat at 640x480 (the `*640` movies).
2. **Campaign load screens**: start USA 1, China 1, GLA 1 (and one more of each, especially China 5, GLA 3, GLA 4, USA 3,
   USA 5, whose old count was wrong): the briefing movie plays to its end with sound and the map loads. No hang. The
   briefing voice (Miles) still plays.
3. **Generals Challenge load screen**: portraits (15 and 30 fps ones), `VS_small` and the background stop on their last
   frame and the screen finishes.
4. **Min-spec path**: force `TheGameLODManager->didMemPass()` false (debug) and check the challenge load screen shows
   the last movie frame and continues.
5. **Score screen** movie after a campaign mission that has one: plays and ends.
6. **In-game script movies** (`InGameUI::playMovie` / cameo), if a mission uses them: play once and close.
7. **Picture**: native captures of the same frames with Bink and with FFmpeg (EA logo frame 48, `MD_China01_0` frame 769,
   a portrait) and the per-pixel difference. Decides `kMovieSourceFullRange` in `FFmpegVideoPlayer.cpp` (limited range
   now) and checks the user's movie-frame tolerance. Also the 16-bit buffer path (forced R5G6B5).
8. **Sound**: loopback recording of a briefing with Bink and with FFmpeg: level (Bink's volume 32768 = gain 1 assumed
   linear), left/right, sync with the lips, nothing cut at the end that Bink kept.
9. **Speech slider** during a briefing: movie volume follows live; at 0 the movie is nearly silent as with Bink.
10. **Sound off** (`-noaudio` or audio disabled in options): movies play silently, no error.
11. **Alt-tab / minimise** during a long movie: picture and sound continue or resume in step (Bink's sound may mute when
    unfocused; compare).
12. **CRC**: autotest 10/10 and a GO replay with `RemasterVideo = FFmpeg`, CRCs identical to the Bink build.
13. **x64** (after chunk 1): every movie above on the 64-bit exe.
14. **Debug build** with FFmpeg ON compiles and runs (debug logging uses `av_get_pix_fmt_name`, now included).
