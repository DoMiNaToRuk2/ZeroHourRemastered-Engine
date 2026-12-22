# Phase 5 (x64) prep: audio and video audit (Miles -> OpenAL Soft, Bink -> FFmpeg)

Read-only audit of the worktree `go-x64` (branch `x64`, from go-src 6641bfde0). All paths are relative to that worktree.
Nothing was built, downloaded or changed. No frozen path needs a change for this work (section 6).

## 0. Summary in plain English

- The game's own audio rules (which sound plays, priorities, voice limits, the 3D volume fade, fades, the file cache, the
  random choices) live in device-independent code (`Core/GameEngine/Source/Common/Audio/*`) and in the parts of
  `MilesAudioManager.cpp` that never touch Miles. Only 71 distinct `AIL_*` calls (about 105 call sites, all in
  `Core/GameEngineDevice/Source/MilesAudioDevice/MilesAudioManager.cpp`) talk to Miles. So the replacement is a port of
  that one file onto a thin OpenAL Soft back end, keeping every game-side decision verbatim.
- **Audio CAN affect game logic in one place, and it is CRC-relevant:** script conditions "speech complete" / "audio
  complete" turn the audio file's length in milliseconds into a number of logic frames
  (`GeneralsMD/.../ScriptEngine/ScriptEngine.cpp:7362-7363` and `:7397-7398`, via `AudioManager::getAudioLengthMS`,
  `Core/GameEngine/Source/Common/Audio/GameAudio.cpp:948-964`, which calls the device's `getFileLengthMS`,
  `MilesAudioManager.cpp:2574-2592`). TheSuperHackers already hit this: the headless dummy manager keeps the real Miles
  device open just so `getFileLengthMS` works "which is important for the CRC computation"
  (`Core/GameEngineDevice/Include/MilesAudioDevice/MilesAudioManager.h:364-366`). **The x64 length function must return
  exactly Miles' integer millisecond value for every file**, or GO replays and autotest CRCs can differ.
- A second, already non-deterministic link: script condition "music has completed N times"
  (`ScriptConditions.cpp:2686-2690` -> `MilesAudioManager.cpp:1405-1413`) depends on real playback time. It is wall-clock
  dependent in GO too (headless returns false). Keep the same meaning; it cannot be made "identical" and was never
  deterministic.
- Everything else (isCurrentlyPlaying from GameLogic modules, sample pools, priorities) only decides audio calls. Handles
  are not CRC'd or saved. With `GENERALS_ONLINE`, `RETAIL_COMPATIBLE_CRC` is 0 (`Core/GameEngine/Include/Common/GameDefines.h:108-114`),
  so logical audio is decoupled from the CRC (`GameAudio.cpp:427-438`). The random calls (`AudioEventRTS.cpp:339-411`)
  are made by device-independent code and do not change if the device changes.
- **Video cannot affect game logic.** Completion notifications to the script engine were removed by EA
  (`Display.cpp:246`, `InGameUI.cpp:4405`). The only link is `GameLogic::isIntroMoviePlaying` / the start-new-game gate
  (`GeneralsMD/.../GameLogic/System/GameLogic.cpp:2941, 3940`), which only delays when the map load starts, not what
  the simulation does.
- **An FFmpeg video player already exists upstream** in the tree (`Core/GameEngineDevice/Source/VideoDevice/FFmpeg/*`),
  off by default. It is a good base but has several real bugs (section 4.3): movie audio is never delivered, the frame
  count and frame index can disagree with Bink so loading and score screens can hang, looping menu videos never loop,
  timing drifts, volume is ignored, and the 24-bit path swaps red and blue. All fixable in 2-3 days.
- It also expects an `OpenALAudioDevice/OpenALAudioManager.h` + `OpenALAudioStream.h` that are not in our tree
  (`FFmpegVideoPlayer.cpp:49-51`, `#ifdef RTS_HAS_OPENAL` / `RTS_USE_OPENAL`). These come from an upstream fork/PR. We
  should write our own OpenAL manager as a port of our `MilesAudioManager.cpp` (it carries our W3b changes and the
  TheSuperHackers fixes), and give the video player the small stream interface it expects.
- Recommended: decode the original `.bik` files with FFmpeg (bink + binkaudio decoders, LGPL). Re-encoding is not
  simpler and changes the assets; keep it only as a fallback.
- Effort: about 13-20 working days in all (around 90 agent-hours), most of it in matching Miles' sound
  (pan law, distance roll-off, low-pass, centre level, clipping) by A/B loopback recordings, and in making the
  length table exact. Main risks: section 7.

## 1. Miles API surface used by the game

### 1.1 Where Miles is used
- `Core/GameEngineDevice/Source/MilesAudioDevice/MilesAudioManager.cpp` (3384 lines): every runtime `AIL_*` call.
- `Core/GameEngineDevice/Include/MilesAudioDevice/MilesAudioManager.h`: `#include "mss/mss.h"` (:25), Miles handle types
  in `PlayingAudio` (:56-62: `HSAMPLE`, `H3DSAMPLE`, `HSTREAM`), `ProviderInfo` (:109 `HPROVIDER`), `OpenAudioFile`
  (:115 `AILSOUNDINFO`), members (:306-330: providers, `HDIGDRIVER m_digitalHandle`, `H3DPOBJECT m_listener`,
  `HPROVIDER m_delayFilter`, `std::list<HAUDIO> m_audioForcePlayed`, sample pools). Also the headless
  `MilesAudioManagerDummy` (:364-412).
- Factory: `GeneralsMD/Code/GameEngineDevice/Include/Win32Device/Common/Win32GameEngine.h:39, 111-117`
  (`createAudioManager(dummy)`; dummy = headless, `GameEngine.cpp:619`).
- Bink audio routing: `MilesAudioManager.cpp:2952-2983` (`getHandleForBink` / `releaseHandleForBink`).
- Build: `cmake/miles.cmake` (stub fetch), `milesstub` linked at `Core/GameEngineDevice/CMakeLists.txt:233` and
  `GeneralsMD/Code/Main/CMakeLists.txt:22`. Runtime: `mss32.dll` + `MSS\*.asi/.flt/.m3d` from GameData (32-bit only).
- `Core/Libraries/Source/WWVegas/WWAudio/*` also uses Miles but is not linked into the game (tools only; see inventory).
- `MilesAudioManager.cpp:41` includes `<dsound.h>` only for the speaker-config query (:1687-1726).

### 1.2 Every AIL call (MilesAudioManager.cpp line numbers) and its OpenAL Soft equivalent

| Group | Miles call (lines) | What the game uses it for | OpenAL Soft design |
|---|---|---|---|
| Start/stop | `AIL_set_redist_directory` (1422), `AIL_startup` (1423), `AIL_quick_startup(useDigital,useMidi,rate,bits,channels)` (1430), `AIL_quick_handles` (1433), `AIL_shutdown` (1459) | open the default DirectSound output at AudioSettings' rate/bits/channels; fail -> `setOn(false, All)` (1438-1440) | `alcOpenDevice(nullptr)` + `alcCreateContext` with attributes `ALC_FREQUENCY = m_outputRate`, `ALC_HRTF_SOFT = ALC_FALSE`, `ALC_OUTPUT_LIMITER_SOFT` (see 7.4), `ALC_OUTPUT_MODE_SOFT` (stereo basic unless 5.1/7.1 detected), enough `ALC_MONO_SOURCES`/`ALC_STEREO_SOURCES`. Same failure path. |
| Providers | `AIL_enumerate_3D_providers` (2846), `AIL_open_3D_provider` (1737, 1751), `AIL_close_3D_provider` (1784), `AIL_set_3D_speaker_type` (1803), `AIL_3D_*_SPEAKER` consts (1697-1722), `AIL_get_DirectSound_info` (1688) | builds a name list; picks "Dolby Surround" for headphone/quad/surround/5.1/7.1 speaker configs, else "Miles Fast 2D Positional Audio" (1728-1752); names are compared against INI/prefs (`GameAudio.cpp:982`, `:1124-1125`) | keep a fixed fake provider list with the same two names (plus whatever the INI's `m_preferred3DProvider[]` names) so every name lookup and `isCurrentProviderHardwareAccelerated` behaves as today. Speaker type from `IMMDevice` channel mask or OpenAL Soft's output mode. The provider has no audible meaning in OpenAL; output layout is handled by OpenAL Soft. |
| Listener | `AIL_open_3D_listener` (2861), `AIL_close_3D_listener` (1779), `AIL_set_3D_orientation(listener, fx,fy,fz, 0,0,-1)` (2626), `AIL_set_3D_position(listener,...)` (2637) | microphone position/facing from the camera (`GameAudio.cpp:290-334`) | `alListener3f(AL_POSITION)`, `alListenerfv(AL_ORIENTATION, {fx,fy,fz, 0,0,+1})`. Miles/DS3D is left-handed with up = -Z; OpenAL is right-handed, so up = +Z gives the same "right = +X" (derivation: LH right = up x fwd = (0,0,-1)x(0,1,0) = (1,0,0); RH right = fwd x up = (0,1,0)x(0,0,1) = (1,0,0)). **Must be confirmed with a test tone at screen right.** Keep the W3b "only when changed, bit for bit" cache (2621-2641); it is free in OpenAL too. |
| 2D samples | `AIL_allocate_sample_handle` (2904), `AIL_release_sample_handle` (1234), `AIL_init_sample` (2784, 2907), `AIL_set_sample_user_data` (2908), `AIL_sample_user_data` (238, debug), `AIL_set_sample_file(sample, buffer, 0)` (2794), `AIL_start_sample` (2797), `AIL_stop_sample` (531, 1037), `AIL_resume_sample` (597), `AIL_set_sample_volume_pan` (1282, 1317, 2157, 2455), `AIL_sample_volume_pan` (1281, 2156), `AIL_set_sample_playback_rate` / `AIL_sample_playback_rate` (1324) | pool of `m_sampleCount2D` voices (2893-2912); UI/unit-voice sounds; pan is always 0.5 (centre) | pool of N OpenAL sources, non-spatial (`AL_SOURCE_RELATIVE = AL_TRUE` at 0,0,0, or `AL_SOURCE_SPATIALIZE_SOFT = AL_FALSE`). One `ALuint` buffer per cached file. Volume -> `AL_GAIN` (Miles' float volume is linear 0..1, to confirm by measurement); pan 0.5 -> centre, see 7.3 for the centre level. Rate: `AL_PITCH = REAL_TO_INT(rate * pitchShift) / rate` so the rounding is the same as Miles. Pause = `alSourcePause`; resume = `alSourcePlay`. |
| 3D samples | `AIL_allocate_3D_sample_handle` (2915), `AIL_release_3D_sample_handle` (1242), `AIL_set_3D_user_data` (2918), `AIL_3D_user_data` (293, debug), `AIL_set_3D_sample_file` (2811), `AIL_set_3D_sample_distances(min,max)` (2818, 2820), `AIL_set_3D_position` (2355, 2827), `AIL_set_3D_sample_volume` (1285, 1344, 2171, 2461), `AIL_set_3D_sample_playback_rate` / `AIL_3D_sample_playback_rate` (1351), `AIL_set_3D_sample_occlusion(1 - lowPassFreq)` (1356, set once at start and only when off screen), `AIL_start_3D_sample` (2831), `AIL_stop_3D_sample` (542, 1047), `AIL_resume_3D_sample` (608) | pool of `m_sampleCount3D` positional voices; files must be mono (3166-3171) | spatial sources, `alDistanceModel(AL_INVERSE_DISTANCE_CLAMPED)` with `AL_REFERENCE_DISTANCE = min`, `AL_MAX_DISTANCE = max`, `AL_ROLLOFF_FACTOR = 1` (DS3D-style, which Miles copies). NOTE the game ALSO attenuates by distance itself in `getEffectiveVolume` (2663-2728: silence beyond max, optional fade exponent), so both stack, exactly as with Miles. Occlusion -> EFX `AL_FILTER_LOWPASS` with `AL_LOWPASS_GAINHF` from a curve measured against Miles (see 7.2). Velocity never set, so no Doppler in either. |
| Streams | `AIL_open_stream(dig, filename, 0)` (693, 2581), `AIL_close_stream` (1057, 2589), `AIL_start_stream` (2775), `AIL_pause_stream(s, 1/0)` (562, 628), `AIL_set_stream_volume_pan` (707, 1290, 1293, 2186, 2467), `AIL_stream_volume_pan` (1288, 2185), `AIL_set_stream_loop_count(s, 1000000)` (2771, music only), `AIL_stream_loop_count` (1408), `AIL_stream_ms_position(s, &total, nullptr)` (2587) | music (looped 1,000,000 times), speech/EVA (`AT_Streaming`), file length for scripts | streaming source with a buffer queue (e.g. 4 x 100-250 ms) refilled by the audio service thread (1.4). Decoders: WAV PCM, WAV IMA ADPCM, MP3. Loop by rewinding the decoder at end of data and counting completed loops (for `hasMusicTrackCompleted`). Length: a pure file-parse function, NOT a device call (section 2). |
| Callbacks | `AIL_register_EOS_callback` (1036, 2787), `AIL_register_3D_EOS_callback` (1046, 2814), `AIL_register_stream_callback` (1056, 2774); handlers at 3038-3053 | end of sample/stream -> `notifyOfAudioCompletion` (1512-1584), which chains attack -> loop -> decay, starts the next loop, restarts music, or marks the voice Stopping. Runs on Miles' timer thread; the lists are protected by critical sections and an interlocked status for exactly that reason (1083-1091, 1151-1170, 2387-2392) | an audio service thread (every ~5 ms) checks `AL_SOURCE_STATE == AL_STOPPED` on voices the game believes are playing and not paused, and calls `notifyOfAudioCompletion(slotId, type)`. This keeps the existing threading contract unchanged. **x64 bug avoided:** the Miles handlers cast a pointer handle to `UnsignedInt` (3040, 3046, 3052) and `findPlayingAudioFrom` casts it back (1593, 1604, 1615); with OpenAL use small slot ids (1..N) so nothing is truncated. |
| File I/O | `AIL_set_file_callbacks(open, close, seek, read)` (440; handlers 3056-3084, with a 32-bit-only size check at 3058-3062) | lets Miles stream from `.big` archives via `TheFileSystem` | decoders read through `TheFileSystem->openFile(name, READ or STREAMING)` directly; no callbacks needed. |
| Decoding | `AIL_WAV_info` (3163), `AIL_decompress_ADPCM` (3176), `AIL_mem_free_lock` (3249) | the sample cache loads whole WAV files; IMA ADPCM is decoded to PCM once; anything else is rejected (3188-3193) | own WAV parser and standard Microsoft IMA ADPCM decoder (about 150 lines; deterministic, can be checked bit-exact against `AIL_decompress_ADPCM` on the 32-bit build). Keep `AudioFileCache` (3089-3318) unchanged: it decides eviction by size and priority. |
| Filters | `AIL_enumerate_filters` (2878, looks for "Mono Delay Filter"), `AIL_set_sample_processor(DP_FILTER)` (1331), `AIL_set_filter_sample_preference("Mono Delay Time"/"Mono Delay"/"Mono Delay Mix")` (1332-1336) | only for 2D sounds whose remaining delay is > 0 when they start. The game already holds back requests whole frames at a time (`shouldProcessRequestThisFrame`, 2480-2502), so the remaining delay is under one logic frame; feedback and mix are set to 0 | measure first: with mix 0 the Miles filter may be silent-delay or a no-op. Faithful version: start the source after the remaining delay (service thread timer, < 17 ms). If the measurement shows no audible delay, do nothing. |
| Quick API | `AIL_quick_load_and_play(file, 1, 0)` (3026), `AIL_quick_set_volume(h, vol, 0.5)` (3031), `AIL_quick_unload` (1217) | campaign briefing voice on the load screen (`LoadScreen.cpp:231, 614`), played outside the pools, volume = event volume x speech volume | one extra non-spatial streaming source outside the pools; released in `stopAllAudioImmediately` as today. |
| Debug only | `AIL_MSS_version` (141), `AIL_get_timer_highest_delay` (156) | debug display | print OpenAL Soft version / service-thread latency. |

### 1.3 Game-side behaviour that must stay verbatim (no Miles calls inside)
`doesViolateLimit` (1848-1929), `isPlayingAlready` (1932), `isObjectPlayingVoice` (1961), `findLowestPrioritySound` /
`killLowestPrioritySoundImmediately` (1992-2136), `getEffectiveVolume` (2663-2728), `startNextLoop` (2731-2764),
request processing (2261-2278, 2480-2523), fades (`processFadingList` 2427-2477, linear over `m_fadeAudioFrames`
frames), the W3b position caches (2350-2358, 2621-2641), `AudioFileCache` (3089-3318), the minimum-volume cull
(2336-2343), `friend_forcePlayAudioEventRTS` (2986-3033), and the pool sizes from AudioSettings (`m_sampleCount2D`,
`m_sampleCount3D`, `m_streamCount`, `GameAudio.cpp:101-106`). Voice limits and priorities are enforced by the
game through those pool sizes, not by Miles, so they carry over unchanged if the OpenAL pools have the same sizes.

**One subtle voice-limit detail:** `getHandleForBink` takes one sample from the 2D pool when the video player starts
(`MilesAudioManager.cpp:2958`, called from `BinkVideoPlayer::init -> initializeBinkWithMiles`, `BinkVideoPlayer.cpp:128-134, 305-318`)
and keeps it until the provider changes. So in GO the 2D pool really has `m_sampleCount2D - 1` free voices. The OpenAL
manager must reserve one 2D slot for movie audio the same way, or the 2D voice limit changes by one.

### 1.4 Proposed structure
- New `Core/GameEngineDevice/Source/OpenALAudioDevice/OpenALAudioManager.cpp/.h`: a copy of `MilesAudioManager` with the
  `AIL_*` calls replaced by a small back-end API (`Voice2D`, `Voice3D`, `StreamVoice`, `Listener`), slot ids instead of
  Miles handles, and an `OpenALAudioManagerDummy` for headless (no device, but `getFileLengthMS` still works because it
  is a pure parse).
- `OpenALAudioStream` (the small class the upstream FFmpeg player expects: `reset`, `bufferData`, `play`, `update`) for
  movie audio.
- Decoders: WAV PCM/IMA ADPCM (own code), MP3 via either FFmpeg (already a dependency; `mp3float` decoder, LGPL) or a
  public-domain single-header decoder (dr_mp3/minimp3). FFmpeg avoids a second decoder and a second licence; a header
  decoder is lighter. Either is fine because decoded sample values never reach game logic.
- Factory switch in `Win32GameEngine.h:111-117`: `RTS_HAS_OPENAL` -> `OpenALAudioManager`. **Build the OpenAL path for
  the 32-bit build too** (x86 OpenAL Soft exists) with a key such as `RemasterAudio = Miles | OpenAL`. That lets us
  A/B the two back ends in the same exe, run autotest/replays 32-bit with OpenAL to prove CRCs do not change, and make
  loopback recordings for the sound match, before any x64 work.
- `GameAudio.h` (not frozen): change `notifyOfAudioCompletion(UnsignedInt handle, ...)` usage to slot ids (or
  `uintptr_t`) and `getHandleForBink()` to return the movie stream object.
- Remove `<dsound.h>` from the new manager.

## 2. The CRC-relevant part: file length in milliseconds

- Path: script condition -> `ScriptEngine::isSpeechComplete` / `isAudioComplete` (`ScriptEngine.cpp:7349-7414`, FROZEN,
  no change needed) -> `AudioManager::getAudioLengthMS` (`GameAudio.cpp:948-964`: picks attack/sound/decay files with
  `generateFilename`, which uses `GameLogicRandomValueUnchanged` for `AC_RANDOM` logical audio, `AudioEventRTS.cpp:339-411`)
  -> `getFileLengthMS` x 3 -> frames = `REAL_TO_UNSIGNEDINT(ms / MSEC_PER_LOGICFRAME_REAL)`.
- Miles: `AIL_open_stream` + `AIL_stream_ms_position(stream, &total, nullptr)`, returns integer ms (`long`), 0 if the
  file cannot be opened or the device is off (`MilesAudioManager.cpp:2574-2592`). Format-specific rounding is Miles'
  own (WAV PCM, WAV IMA ADPCM, MP3 via `mssmp3.asi`). The exact formula is unknown, especially for MP3 (frame count
  versus bitrate estimate, encoder delay, VBR).
- **Plan:**
  1. A tiny 32-bit tool (or a debug key in the 32-bit Miles build) that walks every audio file in the game's BIGs
     (`Data\Audio\Sounds`, `Speech`, `Tracks`, the localized folders) and writes `name, Miles total ms` to a CSV.
     Needs the user's OK to run once against GameData (outside this prep run).
  2. Implement `getFileLengthMS` as a pure parser (no device, works headless and with `-noaudio`) and make it match
     the CSV on 100% of files. If any MP3 cannot be matched by formula, ship the CSV as a lookup table (it contains only
     file names and numbers; generated from the user's own copy).
  3. Gate: CSV diff = 0, plus autotest and GO replays (which already cover scripts that ask for speech length when
     present).
- Decision for the user (small): GO returns 0 when audio is off (`-noaudio` / failed device), which can desync a
  `-noaudio` player from the others on maps that use these conditions. The x64 parser would return the real length
  always. That matches GO with audio on (the normal case, and what the headless build already does since the
  TheSuperHackers fix). Recommendation: always return the real length; it only differs from GO in a case where GO
  itself is already inconsistent between players.

## 3. Other audio timing that touches logic (none must change)

- `hasMusicTrackCompleted` (`MilesAudioManager.cpp:1405-1413`, used by `ScriptConditions.cpp:2689`): number of
  completed loops of the playing music stream, wall-clock driven. Not deterministic in GO either; headless returns
  false. Keep the meaning (count loops in the stream voice).
- `isCurrentlyPlaying` is called from GameLogic modules (`FiringTracker.cpp:161`, `TurretAI.cpp:792/805`,
  `JetAIUpdate.cpp:2670/2679`, `RailroadGuideAIUpdate.cpp:319/756`, `MissileLauncherBuildingUpdate.cpp:59-183`,
  `SpectreGunshipUpdate.cpp:714/723`, `TensileFormationUpdate.cpp:241`). Each result only decides whether to add or
  remove an audio event; the stored `AudioHandle` (e.g. `FiringTracker::m_audioHandle`) is not part of the CRC.
  Handles come from `allocateNewHandle` in device-independent code. With `RETAIL_COMPATIBLE_CRC = 0` the logical-audio
  path is decoupled (`GameAudio.cpp:427-438`). So voice timing differences (OpenAL vs Miles) cannot change the
  simulation. This should still be proven with the 32-bit A/B (section 1.4).
- Audio volume, culling, and sample selection by audio RNG (`GameAudioRandomValue`) are client-only.

## 4. Bink video

### 4.1 API surface (`Core/GameEngineDevice/Source/VideoDevice/Bink/BinkVideoPlayer.cpp`)
| Call (line) | Use |
|---|---|
| `BinkOpen(path, BINKPRELOADALL)` (255, 265, 271) | opens `<modDir>Data\Movies\X.bik`, then `Data/<language>/Movies/X.bik`, then `Data\Movies\X.bik` directly from disk (not through `TheFileSystem`); whole file preloaded |
| `BinkWait` (206, 349, 358) | frame pacing: `isFrameReady = !BinkWait` |
| `BinkSetVolume(h, 0, vol)` (208, 235) | movie volume = `(32768 * (int(speechVolume * 0.8 * 100) + 1)) / 100` (`calculateMovieAudioVolume`, 218-223); updated live when the speech slider moves (`MilesAudioManager.cpp:2419-2422`) |
| `BinkSoundUseDirectSound(lpDS)` (312), `BinkSetSoundTrack(0, nullptr)` (298, 316) | movie audio through Miles' DirectSound object (`getHandleForBink`) or silent |
| `BinkDoFrame` (367), `BinkCopyToBuffer(h, mem, pitch, height, xPos, yPos, BINKSURFACE32/24/565/555)` (407), `BinkNextFrame` (421), `BinkGoto(h, i, 0)` (448), `BinkClose` (338) | decode, convert YUV to the locked texture's format at (xPos,yPos), advance, seek, close |
| Fields `FrameNum` (430: `frameIndex = FrameNum - 1`), `Frames` (439), `Width` (466), `Height` (457) | 0-based index, exact frame count from the Bink header, size |

### 4.2 Consumers and what they rely on
- `Display::update` (`Core/GameEngine/Source/GameClient/Display.cpp:255-272`, test at 263): stop after `frameIndex == frameCount-1`.
- `LoadScreen.cpp:543-590` and `:1054-1100`: busy loop `while (frameIndex < frameCount - 1)`; `frameGoto(frameCount)` for
  low-memory machines (600, 1102; Generals only). **If frameIndex never reaches frameCount-1, the load screen hangs.**
- `ScoreScreen.cpp:837-853`: same loop shape.
- `WindowVideoManager.cpp:230-245`: menu/background videos rely on Bink wrapping to frame 0 after the last frame
  (`frameIndex() == 0` -> stop, pause on last frame, or loop).
- `InGameUI.cpp:1901, 4371, 4426`: in-game and radar cameo movies (script actions, client only).
- Video buffer: `W3DDisplay.cpp:3198-3239` picks the back-buffer format, else X8R8G8B8 / R8G8B8 / R5G6B5 / X1R5G5B5
  (forced R5G6B5 on low-memory or GeForce2). `W3DVideoBuffer::allocate` (`W3DVideoBuffer.cpp:117-135`): `width()` and
  `height()` are the video size; only the texture is padded to a power of two. So conversion is 1:1, no scaling.
- Video files: `.bik` (Bink 1, 2003 era) listed in `Video.ini` (parsed by `INIVideo.cpp:55-56`). Not inspected
  (GameData is off-limits in this run). **To do with the user's OK:** run `ffprobe` (read-only) on copies of every
  `.bik` to record codec fourcc (BIKf..BIKi expected), size, frame rate, frame count, audio tracks/rate/channels, and
  confirm FFmpeg decodes all of them to the last frame.

### 4.3 The upstream FFmpeg player (`Core/GameEngineDevice/Source/VideoDevice/FFmpeg/*`): bugs to fix before use
Wired at `Core/GameEngineDevice/CMakeLists.txt:236-249` (`RTS_BUILD_OPTION_FFMPEG`, default OFF in
`cmake/config-build.cmake:15`), selected in `W3DGameClient.h:49-50, 114-117`.
1. **Movie audio is never delivered:** `FFmpegFile::decodePacket` only calls the frame callback when
   `frame->width > 0 && frame->height > 0` (`FFmpegFile.cpp:260-261`); audio frames have width 0, so the audio branch
   in `FFmpegVideoPlayer::onFrame` never runs. Also everything audio is behind `RTS_USE_OPENAL`, which nothing defines.
2. **Frame count can differ from Bink:** `getNumFrames` = container duration x average frame rate
   (`FFmpegFile.cpp:364`), not the header's frame count. Use `AVStream::nb_frames` (the Bink demuxer fills it from the
   header). If the estimate is one too high, the load and score screen loops never end.
3. **Frame index is off by one versus Bink:** `getCurrentFrame` returns `codec_ctx->frame_num` (`FFmpegFile.cpp:372`),
   which is 1 after the first frame is decoded; Bink's `FrameNum - 1` is 0 there. Keep an own 0-based counter.
4. **No wrap at the end:** Bink's `BinkNextFrame` after the last frame goes back to frame 0, which
   `WindowVideoManager` needs for looping and "play once". FFmpeg stops (`frameNext` does nothing when `m_good` is false,
   `FFmpegVideoPlayer.cpp:529-534`). Seek to 0 and reset the counter at end of stream.
5. **Timing drift and clock:** `getFrameTime` is integer ms (`1000u / fps`, `FFmpegFile.cpp:389`, 33 instead of 33.33 at
   30 fps, about 1% fast, so audio and video drift apart over a long movie) and uses `system_clock`
   (`FFmpegVideoPlayer.cpp:329, 425-426`), which can jump. Use `steady_clock` and exact rational time
   (`frameIndex * den / num`), slaved to the movie audio's play position when there is audio (as Bink does).
6. **Volume ignored:** `setVolume` is empty (`FFmpegVideoPlayer.h:124`) and the computed volume is unused
   (`FFmpegVideoPlayer.cpp:187-219`, `createStream`). Apply `calculateMovieAudioVolume`'s result / 32768 as the source gain.
7. **24-bit path colour swap:** `TYPE_R8G8B8 -> AV_PIX_FMT_RGB24` (`FFmpegVideoPlayer.cpp:477`); D3D `R8G8B8` is B,G,R in
   memory, so it should be `AV_PIX_FMT_BGR24`. (X8R8G8B8 -> BGR0, 565 and 555 are right.)
8. **Seek math is wrong:** `seekFrame` computes `time_base x frame x fps` (`FFmpegFile.cpp:277-279`); it should be
   `frame / (fps x time_base)`, and it uses `AVSEEK_FLAG_ANY` (can land on a non-key frame). Only needed by the wrap
   (seek to 0) and Generals' low-memory path; seek to 0 with `AVSEEK_FLAG_BACKWARD` and flush the decoders.
9. **No seek callback for custom IO:** `avio_alloc_context(..., readPacket, nullptr, nullptr)` (`FFmpegFile.cpp:81`).
   Add a seek callback (needed for rewinding) or preload the file into memory like `BINKPRELOADALL`
   (`readEntireAndClose`), which also avoids disk stalls.
10. **Colour conversion:** `sws_getCachedContext(... SWS_BICUBIC ...)` with no colour-space/range setup
    (`FFmpegVideoPlayer.cpp:492-499`). Bink's own YUV->RGB may use different coefficients/range than swscale's
    default (BT.601 limited). Compare a few frames with the 32-bit Bink output and set `sws_setColorspaceDetails`
    to match; use `SWS_POINT`/`SWS_BILINEAR` (no scaling happens, but chroma upsampling still uses the flag).
11. `xPos/yPos` of the buffer are ignored (Bink honours them). Always 0 today, but honour them for safety.
12. `initializeBinkWithMiles` is an empty shell (`FFmpegVideoPlayer.cpp:289`); replace with "get the movie stream
    from the OpenAL manager" and keep the reserved 2D slot behaviour (1.3).

### 4.4 Recommendation: FFmpeg decode of the original files (not a re-encode)
- FFmpeg has native Bink 1 video and Bink audio (RDFT/DCT) decoders under LGPL, so the game's `.bik` files and any
  mod's `.bik` files keep working with no asset change.
- Re-encoding to, say, VP9/Opus in WebM would be no simpler (still FFmpeg for decoding), adds a generation loss, needs a
  conversion step for every install/mod, and means distributing converted EA assets. Keep it only as a fallback if a
  file does not decode.
- Picture: Bink's and FFmpeg's YUV->RGB will not be bit-identical. Proposal for the acceptance rule: movies are
  checked by eye and by a small per-pixel tolerance against 32-bit Bink captures; the "picture identical at tolerance 0"
  rule applies to the game scenes (which contain no movie). This needs the user's OK.

## 5. Build and licences (design only; nothing downloaded)
- vcpkg: `vcpkg.json` already lists `ffmpeg` (line 17). Add `openal-soft`. Overlay triplet `x64-windows-static-md`
  (new, next to `triplets/x86-windows-static-md.cmake`) with
  `if(PORT MATCHES "^(ffmpeg|openal-soft)$") set(VCPKG_LIBRARY_LINKAGE dynamic) endif()` so both are DLLs (LGPL
  relinking). Make sure the ffmpeg port's `gpl`/`nonfree` features are off; ideally restrict to avcodec, avformat,
  avutil, swscale, swresample and the decoders/demuxers we use (bink, binkaudio_rdft, binkaudio_dct, mp3float if used,
  adpcm_ima_wav, pcm_s16le/u8; demuxers bink, wav, mp3).
- PLAN.md notes FFmpeg's build breaks on a space in the project's path; vcpkg already lives in `%LOCALAPPDATA%\zhr`.
- Ship: `OpenAL32.dll` (OpenAL Soft), `avcodec-*.dll`, `avformat-*.dll`, `avutil-*.dll`, `swscale-*.dll`,
  `swresample-*.dll`, their licence texts and source links in `THIRD_PARTY.md`. Load OpenAL Soft from the game folder
  (not a system `OpenAL32.dll` from Creative's installer, which can be a different implementation): either name it
  `soft_oal.dll` and link to that, or load with `LoadLibraryEx(..., LOAD_LIBRARY_SEARCH_APPLICATION_DIR)`.
- OpenAL Soft reads `%APPDATA%\alsoft.ini` if present; set the important behaviour (HRTF off, limiter, output mode,
  frequency) through context attributes so a user's ini cannot change the sound by accident.
- CMake: new `RTS_BUILD_OPTION_OPENAL`, link `milesstub`/`binkstub` only when the Miles/Bink back ends are built (x86).
  The x64 build drops `milesstub` and `binkstub` entirely (their stubs compile for x64 but there is no runtime).

## 6. Frozen paths
None of the audio/video files are frozen: `Core/GameEngineDevice/*`, `Core/GameEngine/Source/Common/Audio/*`,
`Core/GameEngine/Include/Common/GameAudio.h`, `Core/GameEngine/Source/GameClient/*`, `GeneralsMD/.../GameClient/*`.
`ScriptEngine.cpp` / `ScriptConditions.cpp` (GameLogic) are frozen but need no change. No frozen proposal was written.

## 7. Risks (most serious first)
1. **Length table not exact (CRC).** If `getFileLengthMS` differs from Miles by even 1 ms on a file a map's script
   asks about, the frame count can differ and the game desyncs from GO / the replay. Mitigation: the CSV golden test
   over every audio file (section 2); ship the table if needed. Likelihood medium for MP3, low for WAV.
2. **3D sound not matching Miles "Fast 2D Positional".** Unknown: its pan law, whether it attenuates sounds behind the
   listener, its distance curve, and how occlusion is applied (it may even be ignored by that provider). Mitigation:
   loopback recordings of test tones at known positions/distances with both back ends in the 32-bit A/B build, then fit.
   Also confirm the handedness (left/right) with one test.
3. **Centre level of 2D mono sounds.** If Miles plays a centred mono sound at full level on both channels and OpenAL Soft
   uses constant power (-3 dB per side), UI sounds and unit voices would be 3 dB quieter. Fix by playing 2D mono as
   stereo (duplicate at load) or a fixed gain, after measuring.
4. **Mixing and clipping.** Miles sums and hard-clips; OpenAL Soft mixes in float and may apply a limiter. Loud battles
   could sound "compressed". Decide `ALC_OUTPUT_LIMITER_SOFT` after an A/B; also resampler choice (OpenAL Soft default
   cubic/bsinc vs Miles' linear) gives small timbre differences.
5. **Video hangs.** The frame count/index issues (4.3 items 2-4) can freeze load and score screens; must be tested on
   every movie, including ones that end on a partial frame.
6. **Threading.** The completion path re-enters the manager from a background thread exactly as Miles did; if the
   service thread polls at a different rate the attack -> loop -> decay gaps change slightly (audible only). Keep about
   5 ms polling.
7. **Device changes.** OpenAL Soft (1.23+) can follow the Windows default device; Miles did not. An improvement, but
   test headset unplug and alt-tab (pause/resume via `loseFocus`).
8. **Licence hygiene.** Make sure no GPL FFmpeg parts slip in through vcpkg default features.

## 8. Effort estimate
| Work | Days |
|---|---|
| OpenAL back end + port of MilesAudioManager (pools, listener, streams, service thread, quick API, dummy) | 4-6 |
| Decoders (WAV, IMA ADPCM, MP3) + streaming + loop counting | 2-3 |
| Miles-exact length function + 32-bit CSV tool + golden test | 1-2 |
| Sound matching by loopback A/B (pan, roll-off, occlusion, centre level, limiter) | 3-4 |
| FFmpeg player fixes (4.3), movie audio stream, volume | 2-3 |
| vcpkg x64 triplet with dynamic ffmpeg/openal-soft, CMake options, THIRD_PARTY.md | 1-2 |
| Tests: every movie to the end, load/score screens, menu loops, briefing voice, music next/prev, EVA, sliders, focus, 32-bit A/B autotest and replays with OpenAL | 2-3 |
| **Total** | **15-23 days (about 90 agent-hours)** |

Order: build the OpenAL and fixed FFmpeg back ends in the **32-bit** build first (switchable), prove CRC/replay parity
and sound match there, then switch x64 to them. This removes media from the x64 critical path.
