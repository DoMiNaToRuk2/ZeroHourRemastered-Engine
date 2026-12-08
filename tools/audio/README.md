# tools/audio: proving the OpenAL back end against Miles

0 Hour Remastered, Phase 5 chunk 3. These tools prove, without starting the game, that the OpenAL Soft back end
(`Core/GameEngineDevice/.../OpenALAudioDevice`) tells the game the same audio lengths as Miles, to the millisecond.
Lengths matter because scripts read them (`ScriptEngine` -> `AudioManager::getAudioLengthMS` -> `getFileLengthMS`)
and so they reach the game logic and its CRC.

Nothing here touches the game install: the game's audio is read from read-only copies taken out of the `.big`
archives (`bigextract.py`), and Miles is run from copies of `mss32.dll` and `MSS\`.

## The tools

| File | What it does |
|---|---|
| `miles_lengths.cpp` | 32-bit only. Loads a copy of `mss32.dll`, does `AIL_quick_startup(1,0,44100,16,2)` like the game, and for every file writes Miles' answer: `AIL_open_stream` + `AIL_stream_ms_position` (the game's `getFileLengthMS`), `AIL_WAV_info`, and the size and CRC-32 of `AIL_decompress_ADPCM`'s output. With the third argument `pc24` it first sets the x87 FPU to the game's mode (24-bit precision, round to nearest, as `setFPMode()` in `GameLogic.cpp` does), which is the mode the game measures in. |
| `miles_providers.cpp` | 32-bit only. Lists Miles' 3D providers and filters in order, and which ones open. The OpenAL back end offers the same list. |
| `length_table_test.cpp` | x86 or x64. For every row of a Miles table, checks that `AudioFileFormat::milesLengthMS` gives Miles' length (or fails where Miles fails), and that our IMA ADPCM decoder gives Miles' bytes (size and CRC-32). Exit code 0 = all equal. |
| `shim_test.cpp` | x86 or x64. Runs `OpenALMilesShim` (the Miles API on OpenAL Soft) with OpenAL Soft's silent `null` output: lengths through the stream API for the whole game table, 2D/3D samples ending with their callbacks after their length, pause and resume, removed callbacks, a sound freed while held, a WAV stream, a looping MP3 stream (loop count and end), the quick API, and (since the callback fix) a running end callback that is revoked or not, the callback serials, and a freed sound being refused. |
| `miles_levels.cpp` | 32-bit only. Measures Miles' mixer silently: replaces `mss32.dll`'s waveOut imports with a capture (and hides DirectSound so Miles uses waveOut), then plays 1 kHz tones and noise as 2-D samples, streams, the quick API and 3-D samples (distances, volume, pan on a circle with `pan`, occlusion with `occl`) and prints each output channel's gain. Usage `miles_levels.exe <tmp> ["Miles Fast 2D Positional Audio"] [speaker type] [pan\|occl\|pitch]` in a folder with copies of `mss32.dll` and `MSS\`. Build `cl /O2 /EHsc /MD miles_levels.cpp winmm.lib user32.lib`. |
| `shim_levels.cpp`, `shim_levels.py` | The same cases through `OpenALMilesShim` with OpenAL Soft's wave writer as output (`ALSOFT_DRIVERS=wave`, `ALSOFT_CONF` naming the file); `python shim_levels.py <out.wav> <cases.txt> <miles output>` prints the levels and the difference to Miles. Build as `shim_test.cpp`. |
| `loopback_rec.cpp` | Records what the PC plays (WASAPI loopback, 32-bit float WAV) for the in-game A/B tests: `loopback_rec <out.wav> <seconds> [delay]`. |
| `ab_compare.py` | Compares a Miles and an OpenAL recording of the same scene: lines them up, then level, left/right balance, share above 4 kHz, peaks, clipping; exit code 0 when level and balance are within 1 dB. |
| `openal-soft/` | Own vcpkg manifest and triplets that build OpenAL Soft as a DLL (`build-openal-soft.bat <root> [x86\|x64]`), for the game's `RTS_OPENAL_SOFT_DIR`. |
| `bigextract.py` | Read-only extraction of the `.wav` and `.mp3` entries of `.big` archives into a folder, `<out>\<archive>\<path>`. |
| `synthetic/synth*.py` | Generators for edge-case files (rounding ties, 32-bit overflow, which header fields Miles uses, odd chunk layouts, MP3 first-frame rules, ID3 tags). `synthN.py <folder>` recreates exactly the files `tables/miles_lengths_syntheticN_pc24.csv` was measured on (checked byte for byte). `f24lib.py` holds the 24-bit rounding helpers two of them use. |
| `tables/` | Miles' answers in the game's FPU mode: `miles_lengths_game_pc24.csv` (all 8,638 `.wav`/`.mp3` files in Audio, AudioEnglish, AudioEnglishZH, AudioZH, Music, MusicZH, Speech, SpeechEnglish, SpeechEnglishZH and SpeechZH `.big`; the 56 MP3s are all music) and the synthetic tables. |

## Results (2026-12-06)

- `length_table_test` on all tables, x86 and x64: **9,327 of 9,327 lengths equal to Miles**, and **3,307 of 3,307
  ADPCM decodes bit-identical** (3,236 of them game files). The only file not checked for ADPCM bytes is the
  synthetic `adpcm_3ch.wav`: Miles decodes 3-channel ADPCM with its own channel count but times it as mono; no game
  file has more than 2 channels, and the shim plays such a file as mono (its length still matches).
- `shim_test`, x86 (with FFmpeg) and x64 (without): all checks pass (x86 re-run after the callback fix, all pass); the stream API gives Miles' length for all
  8,638 game files; samples and streams end 10-50 ms after their length (5 ms service thread plus OpenAL's mixing
  period); the MP3 loop count falls after one pass and the stream ends after two (last x86 run: 22,313 ms and 44,563 ms for a 22,304 ms track; an earlier run gave 22,297 ms, as the decoded audio can be a few ms shorter than Miles' length).

## Rebuilding and re-running

Use a VS 2026 developer prompt (x86 for the Miles tools), one compiler process at a time:

```
cl /nologo /O2 /MD miles_lengths.cpp
cl /nologo /O2 /MD miles_providers.cpp
cl /nologo /O2 /EHsc /MD loopback_rec.cpp ole32.lib
cl /nologo /O2 /EHsc /MD /I<go-audio>\Core\GameEngineDevice\Include length_table_test.cpp ^
   <go-audio>\Core\GameEngineDevice\Source\OpenALAudioDevice\AudioFileFormat.cpp
cl /nologo /O2 /EHsc /MD /std:c++20 -D_CRT_SECURE_NO_WARNINGS [-DRTS_HAS_FFMPEG /I<ffmpeg include>] ^
   /I<go-audio>\Core\GameEngineDevice\Include /I<openal-soft include> shim_test.cpp ^
   <go-audio>\Core\GameEngineDevice\Source\OpenALAudioDevice\OpenALMilesShim.cpp ^
   <go-audio>\Core\GameEngineDevice\Source\OpenALAudioDevice\AudioFileFormat.cpp ^
   /link [/LIBPATH:<ffmpeg lib> avcodec.lib swresample.lib avutil.lib strmiids.lib mfuuid.lib mfplat.lib bcrypt.lib] user32.lib ole32.lib advapi32.lib
```

```
python bigextract.py <copies>\audio <copy of Audio.big> <copy of AudioZH.big> ...
python synthetic\synth1.py <copies>\synthetic1        (and so on for 2-8 and 10)
miles_lengths.exe <copies>\audio <table.csv> pc24      (in a folder holding copies of mss32.dll and MSS\)
length_table_test.exe tables\miles_lengths_game_pc24.csv <copies>\audio tables\miles_lengths_synthetic1_pc24.csv <copies>\synthetic1 ...
shim_test.exe tables\miles_lengths_game_pc24.csv <copies>\audio   (OpenAL32.dll next to shim_test.exe)
```
