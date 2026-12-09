# Phase 5: the 64-bit (x64) build, remaining work

Branch `x64` of the go-src repo (worktree `go-x64`), made from go-src `6641bfde0`. This file is the plan
for the rest of Phase 5, written at the end of the prep run of 2026-12-06. Paths are relative to this
worktree unless they say otherwise. "Frozen" means the path is listed in the root repo's
`tools\frozen-paths.txt`; changing it needs the user's OK first.

The goal (PLAN.md, "Phase 5: x64 and media"): a 64-bit exe whose logic gives the same results as the
32-bit build and Generals Online. That means autotest CRCs identical to the 32-bit build, GO's 32-bit
replays with no mismatch, saves that load, pictures identical, and performance at least equal. The
32-bit build stays the reference until x64 passes every gate.

The full audit notes this plan is based on are copied into `docs/x64-audits/` (`audit_asm.md`,
`audit_ptr.md`, `audit_build.md`, `audit_media.md`, `inventory.md`), because the scratchpad they were
written in can be wiped by a reboot. Their harnesses and logs are still only in the scratchpad
(`...\scratchpad\phase9\X64\`, folders `asm_audit`, `asmtest`, `crtcheck`, `archcheck`, `shimcheck`,
`ptrfix`).

---

## 1. What the prep run already did

No full build, no configure, no game run, nothing downloaded, nothing pushed, go-src and the root repo
untouched.

| What | Result |
|---|---|
| Four read-only audits: inline asm and x87, pointer size, build system, audio/video | `docs/x64-audits/`. About 620 pointer-cast and 410 size_t warnings were sorted by hand; no pointer-size problem reaches logic, the CRC, replays or packets. |
| Is the 32-bit build already SSE2? | Yes, but not because of `cmake/config-build.cmake:57` (that line is only in the `optimized` preset). MSVC 14.52 x86 defaults to `_M_IX86_FP == 2` and `/fp:precise`; the real `.obj` files use `movss`/`mulss`. |
| Commit `31dc0aaa3` "Phase 5 x64 prep: portable replacements for the non-frozen inline asm" | New `Core/Libraries/Source/WWVegas/WWLib/stackcapture.h`; the register-capture asm in `WWLib/Except.cpp`, `debug/debug_stack.cpp`, `StackDump.cpp` (GeneralsMD and Generals), `_ReturnAddress()` and `__debugbreak()` in `debug/debug_debug.cpp`. The x86 objects are unchanged (`.text`, relocations and symbols identical for all 5 TUs). |
| Commit `73d4db95f` "x64 prep: pointer-size fixes in non-frozen code, x64 CMake preset" | 23 files. `WindowMsgData` is `uintptr_t` (`Core/GameEngine/Include/GameClient/GameWindow.h`), which also fixes the cast in frozen `GameLogicDispatch.cpp:247` without editing it; a real x64 crash fixed in `GadgetListBox.cpp` (GLM_GET_SELECTION); audio handles, surface-lock pointer and thread handle made pointer-sized; 16-byte memory-pool alignment on x64 (`GameMemory.cpp`); crash reporting ported to StackWalk64 and the AMD64 CONTEXT; presets `win64-vcpkg` and `win64-vcpkg-debug`; overlay triplet `triplets/x64-windows-static-md.cmake`. 26 x86 objects compared byte for byte: 0 differ. |
| The frozen `wwmath.h` x64 replacements | Written and proven as a proposal only (section 3). Not applied. |
| This plan | The commit that adds this file and `docs/x64-audits/`. |

---

## 2. Remaining work in chunks

Each chunk ends with a short report. Quick chunks use reduced checks; the full gate set runs in
chunk 6. Hours are agent run time. Compiles and test runs that need a quiet PC (speed tests, the
exhaustive 2^32 checks) are scheduled when no other workflow is measuring.

Chunks 3 and 4 do not depend on chunk 1: the audio and video replacements are built into the
**32-bit** build first, behind a switch, so they can be compared with Miles and Bink in the same exe
and proven not to change the CRC. That takes the media work off the x64 critical path.

### Chunk 1: the x64 build compiles, links and starts (about 24 h, range 20-30)

Work:
- `cmake/x64-deps.cmake` (new): the 64-bit branch that `CMakeLists.txt:52-56` lacks. It provides the
  DX8, Miles and Bink **headers only**, an INTERFACE `d3d8lib` target for x64 (Windows SDK `dinput8`,
  `dxguid`, `legacy_stdio_definitions`, the new `d3dx8compat`, no `/SAFESEH:NO`), and header-only
  `milesstub`/`binkstub` with `RTS_HAS_MILES=0` / `RTS_HAS_BINK=0`. Replace the bare
  `d3d8`/`d3dx8`/`dxguid` names in `GeneralsMD/Code/Main/CMakeLists.txt:12-28`.
- Never link `mss32.dll` or `binkw32.dll` on x64 (the exe would load GameData's 32-bit copies and fail
  with 0xC000007B). Until chunks 3 and 4 land, x64 uses the silent audio device and no movies.
- `d3dx8compat` (new static library, client and render only): the 18 D3DX functions the game uses
  (matrix maths, `D3DXCreateTexture`, `CreateTextureFromFileExA`, `LoadSurfaceFromSurface`,
  `FilterTexture` box and triangle filters, `GetFVFVertexSize`, `GetErrorStringA`) plus
  `D3DXAssembleShader` for the 5 constant shaders (`W3DWater.cpp:937,950,965`,
  `W3DProfilerFrameCapture.cpp:80`, `d3d8on11_selftest_draw.cpp:2853`) as a table of tokens assembled
  once by the 32-bit D3DX.
- x64 float maths: one new non-frozen x64-only `.cpp` that sends the C runtime float functions
  (`sinf`, `cosf`, `tanf`, `asinf`, `acosf`, `atanf`, `atan2f`, `expf`, `logf`, `log10f`, `powf`, ...)
  to `(float)f((double)x)`, which is what the x86 header does (`corecrt_math.h:787-790` in Windows
  Kits 10.0.26100.0). The build audit proposes defining the `__imp_` pointers; if the linker will not
  take that cleanly, use a forced-include header and check the STL overloads separately. Call
  `_set_FMA3_enable(0)` at start-up. Add an explicit `/fp:precise` for x64 and never use `/fp:fast`,
  `/fp:contract` or `/arch:AVX2` on game code.
- Apply the frozen `wwmath.h` patch (section 3) **only after the user's OK**. Without it the x64 build
  still compiles, but its `Inv_Sqrt`, `Sin`, `Cos` and `Float_To_Long` give different bits.
- Root `tools/build-go-x64.bat` (new; needs a root-repo commit, done by whichever run owns the root
  repo then): `vcvarsall x64 -vcvars_ver=14.52`, preset `win64-vcpkg`,
  `VCPKG_INSTALLED_DIR=%ZHR%\installed\<name>-x64` so the x86 libraries are never deleted, buildtrees
  `bt64`.
- Add `openal-soft` with `"platform": "x64"` to `vcpkg.json` (first download of a new library; see
  section 4).
- Small items: `VCRuntimeCheck.cpp:47,175,283` x64 redist link and text; skip the 32-bit
  `discord-rpc.dll` copy (`GeneralsMD/Code/Main/CMakeLists.txt:122-130`) when offline or 64-bit;
  `RTS_INSTALL_PREFIX_ZEROHOUR` stays inside the build folder (already in the preset).

Acceptance:
- `cmake --workflow --preset win64-vcpkg` builds `build/win64-vcpkg/GeneralsMD/Release/0HourRemastered64.exe`
  with 0 errors; the 32-bit build still builds and its `installed` folder is untouched.
- `dumpbin /imports`: no `mss32`, `binkw32`, `d3d8.dll`, and no float maths imports from ucrtbase.
- The exe starts, reaches the main menu and a skirmish on the D3D8on11 renderer, and exits cleanly.
- `check-frozen.ps1` passes (apart from the approved wwmath patch, if applied).
- The x86 objects of every touched TU still compare identical (`coffcmp.py`).

#### Chunk 1 progress (2026-12-06 night run): the x64 exe compiles and links

Done (branch x64, on top of remaster 9c68687ef):
- `build/win64-vcpkg/GeneralsMD/Release/0HourRemastered64.exe` links with 0 errors (x64, about 18.6 MB).
  It has **not been run yet** (the "starts, menu, skirmish" part of the acceptance is still open).
- `dumpbin /imports`: no `mss32`, `binkw32` or `d3d8.dll`. The only float maths imports are `roundf` and
  `lroundf` (exact functions). The other float maths goes through the double functions plus
  `_set_FMA3_enable`.
- Shared files changed for x64 (`GadgetListBox.cpp/.h`, `GameSpy/Chat.cpp`, `VCRuntimeCheck.cpp`, and the
  `GadgetListBox.h` users, sampled by `ControlBar.cpp`): x86 Release objects compiled from the old and new
  trees are identical (`coff_cmp.py`). For `VCRuntimeCheck.cpp` the only difference was the
  anonymous-namespace hash, which comes from the file path; the new file compiled at the old path gives
  an identical object. `GameSpyChat.cpp` is not in the x86 build. `check-frozen.ps1 -RepoPath go-x64`
  fails only on the approved `wwmath.h`.
- vcpkg: `ffmpeg` is `"platform": "!x64"` and `openal-soft` is `"platform": "x64"`, so the x86 plan is
  unchanged. The x64 triplet is release-only (`VCPKG_BUILD_TYPE release`, toolset 14.51), so there is
  no x64 Debug build yet. x64 libraries live in `go-x64/build/win64-vcpkg/vcpkg_installed`
  (buildtrees in `%LOCALAPPDATA%\vcpkg\bt64`). FFmpeg is OFF on x64 (`-DRTS_BUILD_OPTION_FFMPEG=OFF`),
  so there are no movies until chunk 4.
- `cmake/x64-deps.cmake`: DX8, Miles and Bink SDK **headers only** (FetchContent with a
  `SOURCE_SUBDIR` that does not exist, so the stub CMake files never run), `d3d8lib` = headers +
  `d3dx8compat` + `dinput8`, `dxguid`, `legacy_stdio_definitions`.
- Miles and Bink on x64: our own no-op libraries `zhr_miles_null` (99 `AIL_*` functions) and
  `zhr_bink_null` in `Core/Libraries/Source/X64Compat`. `AIL_quick_startup` fails, so the game turns
  sound off the same way it does on a PC with no sound device; `BinkOpen` returns null, so no movies.
  The SDK headers declare the functions `dllimport`; the exe links with `/IGNORE:4217,4286`.
- `d3dx8compat` (own code): matrix and vector maths, texture create/load/filter, cube and volume
  textures, `D3DXCreateTextureFromFileExA` (DDS and TGA), `GetFVFVertexSize`, `GetErrorStringA`, and
  `D3DXAssembleShader` as a table of the tokens the 32-bit D3DX made for the 4 constant shaders
  (matched after removing comments and extra spaces; anything else returns `D3DERR_INVALIDCALL`).
  Summation orders measured against the x86 `d3dx8.lib`: `D3DXVec4Transform` and `D3DXVec3Transform`
  add in pairs, `(a+b)+(c+d)` (0 differences in 9 million cases; this matters for logic because
  Bezier projectiles use it), `D3DXMatrixMultiply` adds left to right.
- CRT float redirect: `CrtFloatX64.cpp` (OBJECT library, linked only into the x64 exe) defines
  `sinf`, `cosf`, ... and their `__imp_` pointers as `(float)f((double)x)` and turns FMA3 off in
  `#pragma init_seg(lib)`. `/fp:precise` is set for x64 in `cmake/config-build.cmake`.
- `GadgetListBoxGetSelected` (about 40 callers): on x64 the `GLM_GET_SELECTION` message for a
  multi-select list box wrote an 8-byte pointer into a 4-byte `Int`. Now, on x64 only, it writes the
  same 4-byte value x86 writes unless the caller asks for the array through the new
  `GadgetListBoxGetSelectedArray` (used by the two callers that want `Int*`: `GameSpy/Chat.cpp` and
  `GameSpyChat.cpp`). All other callers pass `&Int`; the combo box list is never multi-select.
- Other items: `VCRuntimeCheck.cpp` x64 redist link and text; the 32-bit `discord-rpc.dll` copy is
  skipped on x64.

Build commands used (the root `tools/build-go-x64.bat` is still to be added by the run that owns the
root repo):
```
vcvarsall.bat x64 -vcvars_ver=14.52
cd /d <go-x64 long path>        (the long path; CMake's gitinfo step breaks with the 8.3 path)
cmake --preset win64-vcpkg "-DVCPKG_INSTALLED_DIR=<go-x64 8.3 path>\build\win64-vcpkg\vcpkg_installed" -DRTS_BUILD_OPTION_FFMPEG=OFF
cmake --build build\win64-vcpkg --config Release --target z_generals -j 12
```
CMake warns that the install prefix is outside the source tree (8.3 path against long path), so
install rules are off; that is harmless for now.

#### Chunk 1 first run (2026-12-07 08:32-08:36, exe built from 6d16e0262)

The exe was copied into GameData as `0HourRemastered_x64test.exe` (with its pdb; no extra DLLs are
needed: everything except system DLLs and the VC++ redist is linked statically) and run through
`tools\capture-batch.ps1 -Jobs 1 -AntiAliasing 4` with `-renderer dx11`. Options*.ini and settings.json
were unchanged afterwards; the test files were deleted.
- **Starts and reaches the menu:** shell map run, 300 frames captured, 60 fps, log line
  `Renderer: DX11 (native Direct3D 11, D3D8on11) on NVIDIA GeForce RTX 4090`, extension version 15.
- **Plays a game:** replay `AutoTest\tournament_desert_s1.rep` (Tournament Desert, 2 Hard AIs) windowed
  for 90 s (frames 1800 and 5400 captured), steady 60 fps, units, particles, control bar and minimap
  working, no crash.
- **Replay CRC check:** `-headless -replay "AutoTest\tournament_desert_s1.rep"` simulates the whole
  10:00 game in 6-7 s with **no `CRC Mismatch`** (x64 logic matches the 32-bit replay for this game).
- **Bug 1 - crash at exit (exit code 0xC0000005):** after the headless replay ends, a static destructor
  reads freed memory: `dynamic atexit destructor for AutoPoolClass<MultiListNodeClass,256>::Allocator`
  -> `ObjectPoolClass<MultiListNodeClass,256>::~ObjectPoolClass` (`WWLib/mempool.h:208`), called from
  `ucrtbase!execute_onexit_table` (r9 = `feeefeee`, the block list was already freed). Static destruction
  order / pool freed twice on x64; no Windows crash dump is written. Fix in the next chunk 1 run.
- **Bug 2 - wrong textures:** most terrain, rock and tree textures draw as solid magenta/red (the
  missing-texture colour); the UI, logo, some units and some trees are correct. Most likely the own
  `d3dx8compat` texture loader (`D3DXCreateTextureFromFileExA`, DDS/TGA formats or mip handling) - check
  which files fail first.
- Sound off (null Miles) and no movies, as expected.

#### Chunk 1 second run (2026-12-07 08:42-09:05): both first-run bugs fixed

Both bugs were 64-bit layout bugs in the original code, not in `d3dx8compat` and not in the static
destruction order:
- **Magenta textures (Bug 2):** `LegacyDDSURFACEDESC2` (`GeneralsMD/.../WW3D2/ddsfile.h`) declares the DX7
  `lpSurface` field as `void*`. On x64 that is 8 bytes plus 4 bytes of alignment, so the struct was 136 bytes
  instead of the file's 124; `DDSFileClass` reads `sizeof` bytes and rejects the file when that is not the
  header's `Size` (124), so **every DDS texture failed** and got the missing texture (0x7FFF00FF). The DDS files
  that failed included `TSCloudMed`/`TSNoiseUrb` (the terrain cloud and noise stages multiply the terrain,
  trees and rocks by magenta) and the building/rock textures. Fix: on `_WIN64` the field is `unsigned` (it is
  never used); `static_assert(sizeof == 124)` on both builds. Found with a temporary log of the names given
  the missing texture (962 lines before the fix, 1 after: `trstrtholecvr.tga`, probably absent from the
  data as on 32-bit; not checked yet). The temporary log is not committed.
- **Exit crash (Bug 1):** `ObjectPoolClass::Allocate_Object_Memory` (`WWLib/mempool.h`) writes the block
  link as a pointer (`*(void**)BlockListHead`, 8 bytes on x64) but placed the first object at
  `BlockListHead + 1` with `BlockListHead` a `uint32*`, i.e. 4 bytes further. On x64 the first object of each
  block overwrote the high half of the link (the dump's next pointer was `445e1d3c00000000`), and the
  destructor at exit followed it. Fix: the objects start at `(void**)BlockListHead + 1`. On 32-bit that is
  the same address as before (4 bytes), so 32-bit behaviour is unchanged; on x64 the pool objects are now
  also 8-byte aligned (they were 4-byte misaligned). `mempool.h` is not a frozen path. A first guess
  (skipping `shutdownMemoryManager` on x64) did not stop the crash and was dropped: cdb showed the DMA
  teardown is not what frees the blocks.
- **Results, exe built from this commit's sources (`0HourRemastered_x64test.exe` in GameData, deleted
  afterwards; `tools\capture-batch.ps1 -Jobs 1 -AntiAliasing 4`, `-renderer dx11`):** shell map menu run ok
  (frame 300); Tournament Desert replay windowed 64 s, frame 3600 captured, 60 fps, terrain, cloud
  shadows, trees, rocks and shadows draw correctly (no magenta); `-headless -replay
  "AutoTest	ournament_desert_s1.rep"` simulates 10:00 in 6 s, no `CRC Mismatch`, **exit code 0** (was
  0xC0000005; run twice). Options*.ini unchanged (2D2BBB11), installed exe 6C622D9D untouched,
  `check-frozen.ps1 -RepoPath go-x64` fails only on the approved `wwmath.h`.
- Not done in this run: a skirmish start from the menu (the replay covers a full game), and no 32-bit
  rebuild (both changes are x64-only in effect: an `#if defined(_WIN64)` and a pointer step that is 4 bytes
  on x86).

#### Chunk 1 skirmish (2026-12-07 09:34-09:43): in-game AI run from the menu; skirmish clicks not possible

- Exe from commit `63b0ac140` copied to GameData as `0HourRemastered_x64test.exe` (+pdb), launched
  `-win -xres 1600 -yres 900 -renderer dx11`. The main menu came up. The menu clicks for a skirmish could not be
  done: the desktop-control access request for the game window got no answer (user away), so no skirmish was
  started and that instance was stopped from the outside (exit code -1 is from that stop, not a crash).
- Fallback, same exe: `tools\capture-frames.ps1 -StartMission USA,1 -Frames 3600,7200 -Extra -renderer,dx11`.
  The mission starts through the main menu's own campaign path (fade, loading screen, mission) and runs with the
  AI enemy. Played 2:00 of game time at 60 fps (frame log: 7223 frames in 142 s, 60 fps steady); captures at
  1:00 and 2:00 (base, tanks, infantry, smoke, terrain, trees, cloud shadows) draw correctly, no magenta. The
  tool kills the game after the captures, so there is no menu exit and no exit code for this run (the clean exit,
  code 0, was shown by the headless replay in the second run).
- No new crash dumps (only the old `CrashMZ-20261201` one); no `ReleaseCrashInfo.txt` change. Sound off and no
  movies as expected on x64. Test exe/pdb deleted, Options*.ini restored (2D2BBB11, no Instance06+), installed
  exe 6C622D9D untouched.
- Still open for chunk 1: a real skirmish (vs 1 Easy AI) started by hand from the menu and quit through the menu.

Not done yet (later chunks):
- First-run bugs fixed (see "Chunk 1 second run"); still open for chunk 1: a skirmish started from the
  menu on x64 (see "Chunk 1 skirmish": an AI mission ran 2 min fine; the menu clicks were not possible).
- About 5,000 compiler warnings are not reviewed yet. Most are C4267 (size_t to int); the 108 C4311/C4302
  and 62 C4312 pointer-truncation warnings must be checked before the determinism work (chunk 2).
- `D3DXMatrixInverse` and the texture box/triangle filters are not yet proven bit-identical with the
  32-bit D3DX (chunk 5 picture checks).
- Audio file lengths with the null Miles (`getFileLengthMS`): must stay 0 ms as with sound off in
  Generals Online; check in chunk 2/3.

### Chunk 2: logic determinism proof against the 32-bit build (about 32 h, range 25-40)

Work:
- Run the exhaustive versions (all 2^32 inputs, stride 1) of `wwmath_test` for all six wwmath
  functions, and of the CRT check for every float function the logic calls, x86 against x64. About
  a minute each on 16 threads; needs a quiet PC.
- `sin`, `cos`, `tan` through `(float)f((double)x)` match x86 only below about 2^27 (tan below 2^31).
  Either log the argument ranges seen in the autotest and replays and prove they stay inside that
  range, or write the self-contained `zh_*` maths layer (no CRT, no FMA) from `audit_asm.md` and
  route the calls to it.
- `atan2` (63 logic call sites, for example `Locomotor.cpp:1298,1637,1770`): the x86 build uses x87
  `fpatan` at 64-bit precision. x64 `(float)atan2(double)` matched on 4M finite pairs; prove it on
  billions of random pairs plus atan2 inputs logged from replays, or write the fpatan model from
  `audit_asm.md`.
- Extend `Core/GameEngine/Source/Common/Diagnostic/SimulationMathCrc.cpp` to every maths function used
  by frozen logic, and compare its output on x86 and x64.
- A 32-bit diagnostic tripwire: `_statusfp2` at the end of each logic frame, logging any x87 overflow,
  underflow or invalid flag over the autotest and GO replays. 198 logic functions do x87 arithmetic on
  x86 (float return values); they equal SSE only while no intermediate leaves float range.
- Audio file length (this is CRC-relevant): the "speech complete" and "audio complete" script
  conditions turn a file's length in ms into logic frames (`ScriptEngine.cpp:7362,7397` via
  `GameAudio.cpp:948-964`). Make `getFileLengthMS` a plain file parser, write a 32-bit tool that records
  Miles' value for every audio file once, and require a 100% match (ship the table if MP3 cannot be
  matched by formula).
- Exhaustive check on an Intel CPU if one is available (the fsin/fcos 66-bit-pi model is proven on
  AMD Zen 4 only).

Acceptance:
- 0 mismatches in every exhaustive maths check, x86 against x64.
- Autotest 10/10 on x64 with CRCs identical to the 32-bit build, frame by frame.
- GO replays Gate A/B and the four suite replays on x64: no mismatch, identical score screens.
- Saves: an x86 save loads on x64 and the reverse, with the logic CRC identical after the load (save
  files are not byte-identical because `hash_map` iteration order differs; that is expected).
- The tripwire logs no x87 exception flag over the autotest and the replays.

#### Chunk 2 progress (2026-12-07, commits ee9f1c619, 7144b7271; root 793e145, e44c2bd)

Tools:
- `-simMathCrcReport <file>` writes 1M samples for every maths function the logic uses.
- `-fpTripwire <file>` records x87 exception flags on x86 for each logic frame.
- `-replayCRCLog <file>` logs the CRC for each frame.
- `RTS_X64_MATH_INPUT_LOG` (off by default) logs each unique CRT maths input.
- `tools\x64\mathcheck.cpp`, `compare-mathcheck.ps1`, `replay-compare.ps1` and `d3dxcheck.cpp`.

Offline results (exhaustive 2^32, x86 game flags against x64 with CrtFloatX64):
- These are identical:
  - every WWMath function.
  - float CRT: asinf, acosf, atanf, expf, logf, log10f, sqrtf, coshf, tanhf, floorf, ceilf, lroundf.
  - double CRT: sqrt, floor, ceil.
  - float-rounded double CRT: asin/acos/atan.
  - Over 2^26 pairs: atan2f, WWMath::Atan2 and float-rounded atan2.
- These differ:
  - sinf/cosf/tanf and their float-rounded double forms, for large arguments only (about 110 of 256 chunks, from chunk 72 upward).
  - sinhf in 2 chunks.
  - powf, fmodf and float-rounded pow differ only in the sign of NaN results.
  - Double results of sin, cos, tan, asin, acos, atan, exp, log, log10, atan2 and pow differ by up to 1 ulp. This matters only where logic keeps a double.
- Next step: job 05's maths input logs (`mathcheck logged`) decide whether the logic's real arguments ever reach the differing ranges. If they do, route those calls to a `zh_*` maths layer or fix the NaN sign.

D3DX (d3dxcheck, 16.7M finite cases against the real x86 d3dx8.lib): the x64-c5 branch matches bit for bit on Inverse, Multiply, Transpose, Vec3Transform, Vec4Transform, Scaling and Translation. RotationZ differs: D3DX uses x87 `fsincos`. Its only caller is pointgr.cpp, which is particle rendering only.

### Chunk 3: OpenAL Soft audio (about 55 h, range 45-70)

Work (design in `audit_media.md`):
- Port `Core/GameEngineDevice/Source/MilesAudioDevice/MilesAudioManager.cpp` (71 distinct `AIL_*` calls)
  to an `OpenALAudioManager` on a thin back end. Keep all game-side rules word for word (limits,
  priorities, `getEffectiveVolume`, fades, `AudioFileCache`, random choices).
- Small slot numbers instead of handles, a 5 ms service thread for end-of-sound, buffer-queue streaming,
  own WAV and IMA ADPCM decoders, MP3 through FFmpeg or a public-domain decoder, the same pool sizes,
  one 2D voice reserved for movie sound (as `:2958` does).
- Build it into the 32-bit build behind a switch (`RTS_BUILD_OPTION_OPENAL`) and match Miles by
  loopback A/B recordings: pan law, roll-off (`AL_INVERSE_DISTANCE_CLAMPED`), occlusion low-pass,
  the centre level of 2D mono sounds, limiter against Miles' clipping, left/right (OpenAL up = 0,0,+1).
- Load OpenAL Soft from the app's own folder, never a system `OpenAL32.dll`.

Acceptance:
- 32-bit with OpenAL switched on: autotest 10/10 and GO replays with CRCs identical to the Miles build.
- A/B recordings within agreed level and position tolerances; EVA, speech, music next/previous, the
  sliders and focus loss all behave as with Miles.
- x64 plays the same sounds; the "music finished N times" condition keeps its meaning (it depends on
  real playback time in GO too, so it cannot be made identical).

### Chunk 4: FFmpeg video (about 22 h, range 18-30)

Work: start from TheSuperHackers' FFmpeg player already in the tree and fix the bugs the media audit
found:
- movie sound never delivered (`FFmpegFile.cpp:260-261`);
- frame count and index differ from Bink's, so load and score screens can hang (`FFmpegFile.cpp:364,372`,
  `FFmpegVideoPlayer.cpp:529-534`);
- looping menu videos do not loop; integer-ms timing on a wall clock that can jump (`:329,425-426`);
- volume ignored (`FFmpegVideoPlayer.h:124`);
- red and blue swapped on the 24-bit path (`FFmpegVideoPlayer.cpp:477`);
- wrong seek maths and no seek callback (`FFmpegFile.cpp:81,273-279`).

Decode the original `.bik` files; do not re-encode them. FFmpeg is linked as LGPL DLLs only, with no
GPL or nonfree parts, listed in `THIRD_PARTY.md`.

Acceptance:
- Every movie plays to its last frame with sound, in sync, on 32-bit (switched on) and x64.
- Load and score screens never hang; menu videos loop.
- Movie frames match Bink captures within the tolerance the user agrees (section 4).
- The CRC is unchanged with FFmpeg switched on (video cannot reach logic, but it is checked).

### Chunk 5: D3D8on11 renderer, tools and packaging on x64 (about 12 h, range 8-16)

Work:
- The D3D8on11 shim already compiles for x64 with no pointer or size warnings (all 20 files). On x64 it
  is the only renderer: Windows has no 64-bit `d3d8.dll`, so `RemasterRenderer = DX8/DGVOODOO` turns
  into DX11 with one log line, and a missing D3D11 device gives a clear error instead of a fallback
  (`dx8wrapper.cpp:260-299`).
- The x64 DLLs (OpenAL Soft, FFmpeg) and their licence texts go in `GameData\x64\`, loaded through
  `SetDefaultDllDirectories` + `AddDllDirectory` at the start of WinMain. New launcher
  `Play Remastered (x64).bat` for `0HourRemastered64.exe`; `UserData` stays shared.
- Root tool scripts: `-Exe` for `game-ui.ps1`, `gamma-test.ps1`, `trace-replays.ps1`; an x64 address
  walk for `mem-high.ps1`; 64-bit PowerShell for the x64 case of `renderer-fallback-test.ps1`.
- WorldBuilder and the MFC tools stay 32-bit.

Acceptance:
- The self-test passes on x64 as on 32-bit (MSAA 0/4/8).
- `parity-check.ps1` and native captures: x64 identical to 32-bit at tolerance 0 with every feature off
  and with every feature on (this is where `d3dx8compat`'s filters must match D3DX exactly).
- The 32-bit and x64 builds sit side by side in `GameData` without DLL clashes.

### Chunk 6: performance, full gates and install (about 12 h, range 10-16)

Work: the M10b rule (`perf-campaign.ps1`, `perf-verdict.ps1`) x64 against 32-bit; the full gate set;
install into `GameData` next to the 32-bit exe; update PLAN.md, `THIRD_PARTY.md` and the docs.

Acceptance (PLAN.md's Phase 5 list, all of it):
- `check-frozen.ps1` clean apart from changes the user approved.
- Autotest 10/10 with CRCs identical to the 32-bit build; Gate A/B and the four suite replays with no
  mismatch and identical score screens.
- Saves load both ways; audio and video checked.
- Pictures identical to 32-bit at tolerance 0, every feature off and on (movies under the agreed
  exception).
- Frame time at least equal to 32-bit (capped modes at their cap, lows not worse).
- Memory: the x64 exe works above 4 GB (a run with a low-memory reservation above 4 GB).

#### Chunks 3-6 progress (2026-12-07 evening; go-x64 5bec6e849..63a0fe020, root f1d8300..958c279)

Merged into x64: x64-c5 (exact D3DX Inverse and blits, reviewed clean), media-audio (OpenAL Soft back end) and
media-video (FFmpeg player). Merge conflicts only in CMakeLists.txt, CMakePresets.json and vcpkg.json: both media
libraries are now vcpkg manifest features (`openal`, `ffmpeg`), and the win64-vcpkg preset turns both on.

What the 64-bit build does now:
- Audio: always OpenAL Soft (no 64-bit Miles). Without the DLL it stays silent, as before.
- Movies: always FFmpeg (no 64-bit Bink), LGPL DLLs only (checked at configure time and at run time).
- DLLs: the 64-bit OpenAL32.dll, avcodec-63, avformat-63, avutil-61, swresample-7 and swscale-10, with their licence
  texts, go in `GameData\x64` (`RTS_MEDIA_DLL_DIR`). The exe stays in GameData as `0HourRemastered64.exe`, because
  portable mode reads the game data from the exe's folder. OpenAL is loaded by full path; FFmpeg is delay-loaded
  through a hook that looks in `x64\`. 32-bit DLL placement is unchanged.
- Renderer: always D3D8on11. A DX8/DGVOODOO/d3d8proxy choice or a d3d8 library in the shared Options.ini is logged
  and ignored. If D3D11 cannot start, the release log says why before the usual Direct3D error box.
- `-remasterReserveLowMemory 4096` reserves everything below 4 GB, so the game must run entirely above 4 GB.

Build:
- `VCPKG_INSTALLED_DIR=%LOCALAPPDATA%\zhr\installed\x64`: FFmpeg's build cannot take the space in the project path.
- Dependencies are built with MSVC 14.51 (the x64 triplet already pins it; OpenAL Soft 1.25.2 does not compile with
  the 14.52 STL). The game is built with 14.52.
- Root `tools\build-go-x64.bat` updated.

Offline checks:
- A test exe with the same delay-load hook finds all five FFmpeg DLLs only in `x64\`. All five report "LGPL
  version 2.1 or later", and the exe fails cleanly when they are missing. `x64\OpenAL32.dll` loads.
- dumpbin: FFmpeg is delay-loaded only; there is no mss32, binkw32 or d3d8 import and no CRT float maths import.
- Audio lengths: the shared AudioFileFormat code already matched Miles on x64, 9,327 of 9,327 (docs\OPENAL_AUDIO.md).
- Packaging: `make-release.ps1 -X64Dir <Release>` puts `0HourRemastered64.exe` in GameData and the DLLs in
  `GameData\x64`; `check-release.ps1` passes.

Tools:
- `check-frozen.ps1` now accepts the approved wwmath.h, as an exact blob only.
- `replay-compare.ps1` refuses Steam and Documents folders.
- `tools\x64\wav-level.py` measures loopback recordings.
- `d3d8on11-selftest.ps1 -NativeExe` runs the x64 native test against the 32-bit DX8 reference.

Game jobs queued (exe staged in tests\x64stage\media):
- 06 x64-media-run: autotest; autotest running entirely above 4 GB; sound, music, speech and movies with loopback
  recordings.
- 08 x64-perf: x64 against 32-bit, perf-campaign and verdict.
- 09 x64-pictures: self-test at MSAA 0/4/8; pictures x86 against x64 at tolerance 0, with the Classic and Remastered
  presets.

#### Iteration 3 notes (2026-12-07 20:30)

- The 32-bit build of the x64 branch (`build\win32-vcpkg`, media switches off, as shipped) was reconfigured after the
  media merges and builds clean at 06a5a7d35. Staged as `tests\x64stage\media\0HourRemastered_x86media.exe`
  (SHA-256 BFFA07CC8F5D809B...), the 32-bit reference for the final gates.
- Static look at where logic code calls sin/cos/tan (chunk 2): almost every call goes through `Common/System/Trig.cpp`
  with angles, and the CRT only differs from about 131072 upward. The one argument that grows without limit,
  `StealthUpdate::m_pulsePhase`, only sets the drawable's opacity (not in the CRC). So the maths input logs from job 05
  are expected to show no input in the differing ranges; they still decide it.

#### Iteration 4 notes (2026-12-07 evening)

- D3DXMatrixRotationZ is now bit-identical to the 32-bit d3dx8.lib. d3dx8.lib uses the x87 `fsincos`, so the x64
  version now uses the x87 models X87Compat::Fcos/Fsin (already proven for WWMath) instead of the CRT. For
  |angle| >= 2^63, fsincos does not reduce the angle: d3dx8.lib stores the angle as the cosine and an x87-stack-underflow
  NaN as the sine, and the x64 version copies that. Checked by `tools\x64\rotzcheck` (new) on all 2^32 angles in game
  FPU mode (24-bit precision): 0 differences in 4,294,967,296 angles. Spot checks (every 4099th angle) at 53- and 64-bit precision: 0 differences.
  `d3dxcheck` (4.2M finite cases per function) now gives the same hash on x86 and x64 for all 8 functions, RotationZ
  included. That removes the one known picture difference (pointgr.cpp particle rotation).
- `d3dxcheck.cpp` builds again: its x86 self-check of the reverted D3DX8CompatInverse.h only runs if that header exists.
- `-remasterReserveLowMemory` (reviewer pass 9): the log line now also shows a 64-byte malloc probe and a 64-byte
  process-heap probe, and the comment describes the 4 GB / 4096 case on x64. Judge "no 32-bit pointers" only on memory
  allocated after the reservation (small blocks may still come from heaps made before it).
- Branch x64-c5 has one later commit (ddaaea050) that is not merged: an earlier version of the x64 DLL folder and
  DX11-only work. It is superseded by 576a6842f and ccef2a807 on x64; do not merge it.

#### Iteration 5 notes (2026-12-07 evening)

- Compiler flags checked in both build trees (Release): x86 and x64 are both MSVC 14.52.37025, `/O2 /fp:precise`, no
  `/arch` (x86 default SSE2, x64 SSE2 only, so no FMA instructions in game code; ucrtbase FMA3 is turned off by
  CrtFloatX64). Logic arithmetic in `double` therefore runs in SSE2 on both builds, not in the x87 24-bit mode.
- Static audit of "logic keeps a double" (open point above): in the frozen paths the only `double` maths is
  PartitionManager's FASTER_GCO radius setup (`sqrtf`/`sqrt` of sums of squares; sqrt is correctly rounded, so
  identical) and timing/debug output. The 113 CRT maths calls in frozen code take `Real` arguments (float forms,
  already proven or logged); the only double-argument ones are `Trig.cpp` table generation (compiled out,
  REGENERATE_TRIG_TABLES) and `Matrix4::Init_Perspective` (camera only). So the 1-ulp double differences cannot reach
  the CRC; the job 05 maths input logs still decide the large-argument sinf/cosf/tanf question.
- Root 8158312: rotzcheck now refuses bad arguments and counts cases exactly (reviewer pass 13).

### Total remaining

About **157 hours** (range about 125-200): 24 + 32 + 55 + 22 + 12 + 12. PLAN.md's earlier guess of
60-90 hours did not include a full Miles port; audio alone is about a third of the total.

---

## 3. Frozen-path proposals (each needs the user's OK)

Only one exists. It is in the scratchpad, not committed:
`C:\Users\rich-\AppData\Local\Temp\claude\5a607069012edc82\159ad31b-5ec1-4295-bf83-981db48a18a2\scratchpad\phase9\X64\frozen-proposals\`

| Proposal | Frozen file | Reason in one line |
|---|---|---|
| `wwmath_x64_asm.patch` (full copies of both files in `wwmath_x64\`) | `Core/Libraries/Source/WWVegas/WWMath/wwmath.h` (plus a new, non-frozen `Core/Libraries/Source/WWVegas/WWLib/x87compat.h`) | x64 cannot compile the x87 assembly in `Inv_Sqrt`, `Sin`, `Cos`, `Sqrt` and `Float_To_Long`, and the existing 64-bit fallbacks give different answers that would desync movement and weapons, so the patch replaces only those 64-bit fallbacks with code proven to give exactly the 32-bit bits; the 32-bit build is not changed. |

Proof behind it: 0 mismatches against the verbatim asm on 346.7M inputs (Float_To_Long, Sqrt,
Inv_Sqrt) and 154.8M inputs (Sin, Cos), and equal hashes over 33M inputs for the x86 asm, the x64
replacement, and the patched header built for both. `git apply --check` passes on this branch. The
exhaustive 2^32 run is still to do (chunk 2).

Review update (section 6): Float_To_Long(float), Sqrt and Inv_Sqrt are now proven over **all 2^32**
inputs (asm against replacement on x86: 0 mismatches; x86 asm hash = x64 patched-header hash). Sin and Cos
are still sampled, but more widely: 7 whole binades of both signs, 40M new random inputs and 55M floats
near multiples of pi/2, all 0 mismatches and equal x86/x64 hashes. Their exhaustive run stays in chunk 2.

Because the scratchpad can be wiped by a reboot, apply or move the patch soon after the user decides.
If it is lost, it can be rebuilt from the design in `docs/x64-audits/audit_asm.md`.

Not frozen changes, for the record: `setFPMode` in `GameLogic.cpp:201-224` needs **no** change for the
Release build (on x64 the release CRT's `_controlfp` silently ignores the precision bits and still resets
MXCSR). **Correction (review):** the x64 *debug* CRT (`/MDd`, the `win64-vcpkg-debug` preset) asserts on the
same call (`ucrt\src\appcrt\tran\amd64\ieee.c(104): Assertion failed: (mask&~(_MCW_DN|_MCW_EM|_MCW_RC))==0`,
reproduced with the exact setFPMode sequence; MXCSR still ends at 0x1F80). setFPMode runs every logic frame,
so an x64 Debug build would stop on that assert each frame. Options: build x64 Release only, or a second
frozen proposal that drops `_MCW_PC` from the mask when `_WIN64` is defined (no effect on x86). The `GameLogicDispatch.cpp:247`
cast is fixed through the non-frozen `GameWindow.h` typedef. The CRT float redirect (chunk 1) goes in a
new non-frozen file. If the user would rather fix the float CRT calls inside the frozen WWMath headers
themselves, that would be a second proposal.

---

## 4. Decisions for the user

1. **Apply the frozen `wwmath.h` patch** (section 3). Needed before any x64 CRC check.
2. **Movie frames:** FFmpeg's decoding of `.bik` files cannot be bit-identical to Bink's. Accept a small
   picture tolerance for movie frames only (every other picture stays at tolerance 0)?
3. **New third-party libraries:** OpenAL Soft and FFmpeg (both LGPL, linked as DLLs, no GPL parts),
   fetched through vcpkg for the x64 build, with `THIRD_PARTY.md` entries.
4. **Reading game files for media tests:** a one-time 32-bit tool that records Miles' length for every
   audio file in the game's `.big` files, `ffprobe` on copies of the `.bik` files, and A/B loopback
   recordings of the 32-bit build.
5. **Audio length with sound off:** GO returns 0 ms when audio is off. Keep that (identical to GO), or
   always return the real length?
6. **Compiler version:** the game is built with MSVC 14.52 (`tools\build-go.bat:17`) while its comment,
   the vcpkg triplet and the project notes say 14.51. Plan: keep 14.52 for the game and 14.51 for the
   libraries on both builds; correct the notes. Which is meant?
7. **Install-prefix hazard in the 32-bit build** (exists today): the 32-bit CMake cache points
   `RTS_INSTALL_PREFIX_ZEROHOUR` at the Steam Zero Hour folder, so an INSTALL target would copy files
   there. The x64 preset already avoids it; set the same for `win32-vcpkg`?

---

## 5. Top risks

1. **C runtime float maths (CRC).** x64's own `sinf`, `cosf`, `asinf`, `acosf`, `log10f`, `powf` and
   others differ from x86 by 1 ulp on 0.01-6% of inputs. Missing a single call breaks GO replays.
   Chunk 1 reroutes them; chunk 2 proves it exhaustively.
2. **Large sine and cosine arguments.** Even `(float)sin((double)x)` differs from x86 on about 29% of
   inputs above 2^27. Either the game never passes such values (to be measured) or a self-contained
   maths layer is needed.
3. **atan2 at x87 64-bit precision** in movement code (63 sites). Sampled data matches; the full proof is
   still to do.
4. **The system maths library differs by PC.** `ucrtbase.dll` is part of Windows and uses FMA3 code on
   CPUs that have it. Both builds depend on it; `_set_FMA3_enable(0)` and, where needed, the
   self-contained layer remove the dependency.
5. **Audio length table (CRC).** 1 ms off on a file a script asks about can desync a replay.
6. **x87 intermediate range.** 198 logic functions use x87 maths on x86; they equal SSE only while
   nothing overflows or goes denormal. The tripwire checks the real data.
7. **fsin/fcos model proven on AMD only.** Intel documents the same 66-bit pi, but it is untested here.
8. **Pictures.** `d3dx8compat`'s texture filters must match D3DX exactly, or pictures change slightly.
9. **Video hangs.** A wrong frame count makes load and score screens loop forever.
10. **Sound matching.** Miles' positional sound has unknowns (pan law, centre level, roll-off, clipping);
    differences are audible, not CRC.
11. **Build hygiene.** A shared vcpkg `installed` folder would delete the x86 libraries; the x64 build must
    never write into the Steam install. Both are handled by the new preset and script; keep them so.
12. **Runtime-only checks still open.** The 16-byte memory-pool alignment and the x64 crash reporter
    (StackWalk64 symbol setup) have only been compile-checked.
13. **x64 Debug build and setFPMode.** The x64 debug CRT asserts on the frozen `setFPMode` every frame
    (section 3). Release is fine.
14. **Multi-select list boxes on x64.** See section 6, item 4.

---

## 6. Independent review of the prep run (2026-12-06)

A second agent re-checked branch `x64` (`6641bfde0..x64`) and the frozen proposal. Harnesses and logs:
`...\scratchpad\phase9\X64\review\` (`rv_wwmath.cpp`, `rv_base.cpp`, `ctlfp_dbg.cpp`, `tu_build.py`,
`coff_cmp.py`, `runall.log`, `runbase.log`). Every compile and run was at Idle priority, one compiler at a
time, with no `-d3d11Profile` game running.

1. **wwmath.h proposal, new inputs (MSVC 14.52, game flags, the real headers: unpatched `wwmath.h` on x86,
   the patched copy on x64).** For each set, asm and replacement were compared one input at a time on x86,
   and the x86 asm hash was compared with the x64 patched-header hash:
   - Float_To_Long(float), Sqrt, Inv_Sqrt: **all 2^32 inputs**, 0 mismatches, equal hashes.
   - Sin, Cos: the whole binades [0.5,1), [1,2), [2,4), [2^23,2^24), [2^27,2^28), [2^40,2^41) and
     [2^62,2^63) with both signs (117M inputs each); 40M random bit patterns from a new seed; 55M floats
     within 4 ulp of k*pi/2 (k up to 3M, plus sparse k up to 2^62); every float with 1 or 2 mantissa bits
     set at every exponent; the last 2^20 floats below 2^63; k/4096 and k degrees in radians. 0 mismatches,
     equal hashes. No input that differs was found.
   - The x64 build ran the frozen `setFPMode` sequence (including `_MCW_PC`) with the release CRT without
     trouble.
2. **Logic float-to-int helpers outside wwmath.h, x86 against x64, all 2^32 inputs:** `REAL_TO_INT_FLOOR`
   and `REAL_TO_INT_CEIL` (BaseType.h: `lroundf` plus `fast_float_floor`/`ceil`), `REAL_TO_INT`, `lroundf`
   itself (including NaN, inf and out-of-range values) and the frozen `WWMath::Float_To_Int_Chop` and
   `Float_To_Int_Floor`. All hashes are equal, so these need no x64 work. Add them to the
   SimulationMathCrc extension in chunk 2 anyway, because the x64 CRT redirect in chunk 1 must not
   change `lroundf`.
3. **The 32-bit build is unchanged, checked independently.** The base tree (`git archive 6641bfde0`) and
   go-x64 were compiled for x86 with go-src's own Release command line (no PCH; the PCH header was
   force-included from the same tree). Every non-debug section, its relocations and the symbol table are
   identical for GadgetListBox, GameMemory, GameLogicDispatch (frozen, via GameWindow.h), WWLib Except,
   debug_stack, debug_debug, MilesAudioManager and GeneralsMD StackDump. A read of every changed line
   found nothing that can reach a file format, a CRC input or an ordering on x86: every type swap is
   to the same type on x86 (`uintptr_t`/`ULONG_PTR`/`DWORD_PTR` = `unsigned int`/`unsigned long`, the same
   name mangling), and every other change is under `_WIN64`, `!_M_IX86` or `REMASTER_PORTABLE_ASM`.
4. **New x64 hazard from the GadgetListBox fix (not on x86).** `GLM_GET_SELECTION` now writes 8 bytes for
   a multi-select list (`GadgetListBox.cpp:1828`). Callers that pass the address of a 4-byte `Int` would
   then have their stack overwritten on x64, if the list is multi-select. One caller looks suspicious:
   `WOLLobbyMenu.cpp:1104-1105` passes `&selectedIndex` for `WOLCustomLobby.wnd:ListboxPlayers`, while the
   older `GameSpy/Chat.cpp:152-153` treats the lobby player list as multi-select (it passes an `Int*`).
   Whether the list is multi-select is set in the .wnd file in the game data, which this review did not
   read. Chunk 1: check every `GadgetListBoxGetSelected` caller (about 40) against the list's MULTISELECT
   flag. Where a caller passes `&Int` to a multi-select list, give it an `Int*` (the 32-bit build already
   reads a pointer into that Int there, so it is a GO bug on x86 too, just without the overwrite).
5. **x64 Debug: `setFPMode` asserts** (section 3). Second frozen proposal written:
   `frozen-proposals\setfpmode_x64_debug.patch` (drops `_MCW_PC` on `_WIN64` only; `git apply --check`
   passes). It is only needed if an x64 Debug build is wanted.
6. **Preset against plan.** `win64-vcpkg` sets `RTS_BUILD_OPTION_FFMPEG=ON`, which builds the FFmpeg
   video player that chunk 4 says can hang on load and score screens, while chunk 1 says "no movies"
   until chunk 4. Chunk 1 must either use a null video player with FFMPEG OFF, or accept FFMPEG ON and
   the known hang risk while it checks "reaches a skirmish".
7. **Estimates.** Chunk 1 also rebuilds the whole vcpkg dependency set for x64 (GameNetworkingSockets with
   abseil, protobuf and webrtc, curl with OpenSSL, sentry-native, FFmpeg as DLLs). That is a long
   full-CPU job that needs a quiet PC and fetches sources the x86 build already fetched once. Allow 2-4
   more hours there. The 157-hour total otherwise looks reasonable. Audio (chunk 3) is the biggest
   uncertainty, as the plan says.
8. **Doc fix.** `docs/x64-audits/audit_asm.md` section 2.1 said the AMD fsin/fcos "matched a correctly
   rounded result". The later harness shows the 66-bit-pi model is needed on AMD too. A superseding note
   was added there.

## User approval (2026-12-06)
The user approved the frozen-path change to Core/Libraries/Source/WWVegas/WWMath/wwmath.h (64-bit fallbacks only, bit-identical to the 32-bit x87 asm; new WWLib/x87compat.h), applied from docs/frozen-proposals/wwmath_x64_asm.patch. check-frozen on branch x64 must allow exactly this wwmath.h change. The setFPMode x64-debug patch and the other open questions are not yet approved.

Also approved by the user (2026-12-06): (1) OpenAL Soft replaces Miles and (2) FFmpeg replaces Bink, both LGPL as dynamic DLLs, with THIRD_PARTY.md entries; (3) a small picture tolerance for movie frames only (every other picture stays at tolerance 0); (4) one-time read-only measurement of copies of the game's audio and movie files (lengths, ffprobe, A/B recordings); (5) with sound off, audio lengths stay 0 ms as in Generals Online; (6) the install step can never write to the retail/Steam folder (registry lookup removed, any prefix outside the source tree ignored; also to be ported to branch remaster after W5/F5 chunk 5). Not approved (skipped): the setFPMode x64-debug patch.

### Chunk 1 skirmish from the menu (2026-12-07, done by hand with desktop control)

- Exe from commit `63b0ac140`, launched `-win -xres 1600 -yres 900 -renderer dx11`.
- Main menu > Solo Play > Skirmish, Alpine Assault (2), user vs Easy Army, $10000. Played 2:06: built 2 dozers and a Cold Fusion Reactor, steady 60 fps, terrain, units and UI correct.
- Quit with Esc > Exit Game > Yes > score screen > Exit > Main Menu > Exit Game. The process closed by itself, with no crash dump written. **Chunk 1 acceptance is complete.**
- Seen: the Solo Play submenu shows a button labelled `MISSING: 'GUI:CustomMission'`. It is not in the engine source, so it comes from the data files. Still to check whether the 32-bit installed exe shows the same label (likely data, not x64).

#### Final-gates prep (2026-12-08 morning)

- **D3DXMatrixInverse** (user decision 2026-12-07): the copy of d3dx8.lib's SSE routine is replaced by our own plain
  cofactor (adjugate / determinant) inverse in `Core/Libraries/Source/X64Compat/D3DX8CompatMath.cpp`. It is rendering
  only (shadow, water and terrain texture projection; every caller is in GameClient), so it no longer needs to equal the
  32-bit bits. Checked against a double-precision Gauss-Jordan inverse: on 500,000 camera-like matrices (rotation plus
  translation) the worst relative error is 3.3e-7 (float rounding); a 0 or NaN determinant still returns null and leaves
  the outputs untouched. d3dxcheck will now show a different Inverse hash on x64; that is expected.
- **Merged remaster 340f49f65 (F4 SSAO, extension 17)** into x64. check-frozen passed. Both builds clean (x64 exe
  SHA-256 BAC9D72AF81F95EC..., 32-bit reference AD15CDBC856A7F0D..., staged in `tests\x64stage\final`).

**Decision on the 18 differing lines of the job-05 maths report** (sinf, cosf, tanf, sin, cos, tan, asin, acos, atan, exp,
log, log10, atan2, pow, sin_f, cos_f, tan_f, d3dx_vec4_transform): they cannot reach the logic or the CRC. Reasons:
1. The report feeds every function 1M synthetic inputs, including any bit pattern, NaN/inf, and magnitudes up to 2^68.
   Offline (exhaustive 2^32), the float CRT functions only differ for large arguments (sinf/cosf/tanf from about 131072
   upward) or in the sign of NaN results; the double forms differ by up to 1 ulp in the double result.
2. The arguments the game really uses, logged from 4 replays (`tests\x64cmp\mathlog`, 64 files), were evaluated on both
   builds with `mathcheck logged`: every float form the logic uses is identical (sinf 184,081 inputs, max |x| 762;
   cosf 155,008; acosf 214; atan2f 60,631; and the float-rounded double forms sin_f, asin_f, acos_f, atan2_f, pow_f).
   Only the unrounded double results of sin/asin/acos/atan2 differ, and in the frozen paths those results are always
   stored straight into a float (`Real`) or into WWMath's float tables, where they are identical (iteration 5 audit:
   the only double kept by frozen logic is FASTER_GCO's sqrt, which is exact).
3. d3dx_vec4_transform: a replica of the report's D3DX test (x86 with the real d3dx8.lib in game FPU mode, against the
   x64 compat code) gives 1 difference in 851,968 results, and it is a NaN against a NaN (other payload) from a
   non-finite input; results from finite inputs: 0 differences. Game Bezier paths only use finite values.
4. The end-to-end proof agrees: the simulation CRC line, all 19 ww_* lines, autotest 10/10 and all 179 replays give
   identical CRCs on x86 and x64.

**Installed 2026-12-08 08:31** (job `05_x64_x64-final-install`, all 8 gates passed): GameData\0HourRemastered64.exe
SHA-256 BAC9D72AF81F95EC... (x64 head 6fb881f61 code), its 6 DLLs + 3 licence texts in GameData\x64. 32-bit exe 1B213E86
unchanged as fallback; Options*.ini 2D2BBB11; backup in scratchpad\x64\install_backup. Gates: self-test MSAA 0/4/8
0 debug errors; autotest 10/10 identical x86/x64; 179/179 replays identical; save x86 -> x64 -> x86 round trip OK;
sound + BNN movie OK; HUD 0 px different on 6 views (world 99.70-99.998%); debug-layer replay 0 errors/warnings;
licences present. Results in tests\x64cmp\final.
Open follow-ups (not gates): OpenAL menu music peak +2.1 dBFS (known loudness item); replace the DirectX 8 SDK headers
with our own declarations before a public 64-bit-only release; self-test needs an output path without spaces.

#### Re-merge of remaster (2026-12-08 12:30, go-x64 7d96dfb60 and 858b91fb9)

- 7d96dfb60 merges remaster 7fb792ec8 (media-video and media-audio as merged there, plus the LGPL guard). Conflicts:
  CMake copy/install paths keep x64's `GameData\x64` media DLL folder (`RTS_MEDIA_DLL_DIR`) and the win64 presets;
  `FFmpegVideoPlayer.cpp` keeps the x64 delay-load hook and takes remaster's Bink level law
  (`movieGainFromBinkVolume`) and `RemasterFFmpegLibrariesAreLGPL()`; docs take remaster. `vcpkg.json` is now exactly
  remaster's (the earlier merge had left a second, duplicate "ffmpeg" feature key), and the duplicate FFmpeg block in
  the top `CMakeLists.txt` is gone.
- 858b91fb9 merges remaster dfadd67cc (rscale: sun shadows and soft particles at render scale > 1). Clean, renderer only.
- check-frozen passed; x64 and 32-bit builds clean. The new build's 6 DLLs and licence texts are byte-identical to the
  installed GameData\x64. Exes staged in `tests\x64stage\regate`: x64 4DD85D4CB733C18F..., 32-bit BC7213B2E78C5C6D...
- Queued `05_x64_x64-regate-install` (same 8 gates as the final install; reinstall only if all pass and it is before
  15:00; skipped if it cannot start by 13:30). Result: `%TEMP%\zhr_gameresults\x64-regate-install.json`.

**Re-installed 2026-12-08 ~14:10** (job `05_x64_x64-regate-install`, all 8 gates passed again): GameData\0HourRemastered64.exe
SHA-256 4DD85D4CB733C18F... (x64 head 858b91fb9 code). 32-bit exe 1B213E86 unchanged; Options*.ini 2D2BBB11; GameData\x64
10 files byte-identical to before; previous exe BAC9D72A + pdb + x64 folder backed up in scratchpad\x64\install_backup_regate.
Gates: self-test MSAA 0/4/8 0 errors/warnings; autotest 10/10 identical (x86, x64, installed 32-bit); 179/179 replays
identical; save x86 -> x64 -> x86 round trip OK; menu music peak -6.7 dBFS (the +2.1 dBFS overshoot is gone with remaster's
OpenAL curves), briefing movie with sound peak -7.7 dBFS, BNN movie and USA mission 1 OK; HUD 0 px different on 6 views
(world 99.78-100%, only smoke puffs); debug-layer replay 33,370 presents 0 errors/warnings; licences present.
Results in tests\x64cmp\regate.
Follow-ups found by the job (not x64 issues): tools\capture-screens.ps1 does not quote paths with spaces (-Mode score misses
the score screen, -d3d8trace log not written; G7 was rerun by hand); the G4 skirmish setup rewrote GameData\UserData\Skirmish.ini
(was Whiteout with 7 Hard AI, now Alpine Assault with 1 Easy AI; no backup existed); the Solo Play menu shows a
"MISSING: GUI:CustomMission" button on the 32-bit test exe (not x64-specific; check the installed exes).

### Chunk 7 (LATER, planned 2026-12-08): our own D3D8 / D3DX8 declarations instead of the DirectX 8 SDK headers

Why: the x64 build still compiles against Microsoft's DirectX 8 SDK headers (fetched from min-dx8-sdk: d3d8.h,
d3d8types.h, d3d8caps.h, d3dx8*.h with d3dx8math.inl). No Microsoft code is in the exe any more (d3dx8compat replaces
d3dx8.lib, D3D8on11 replaces d3d8.dll), but a public 64-bit-only source release should not need those headers.
dinput.h, dsound.h, ddraw.h and basetsd.h are not part of this: on x64 they come from the Windows SDK, which every
builder has.

How much is used (measured 2026-12-08): 40 source files include a d3d8/d3dx8 header; 651 distinct `D3D*`/`IDirect3D*8`
names and 31 `D3DX*` names appear outside X64Compat.

Key fact that keeps the risk low: on x64 the exe never loads a real d3d8.dll (the DX11 renderer is always used,
ccef2a807). Every caller and the only implementation (D3D8on11) are compiled from the same header, so the COM vtable
order only has to agree with itself. The values that must stay exact are those that also live in data or on disk:
D3DFORMAT codes (DDS/TGA loading, texture cache), D3DRS_*/D3DTSS_*/D3DTOP_*/D3DBLEND_* values that W3D shader tables
store as numbers, FVF bits, D3DCAPS8 field layout, and the D3DX matrix/vector struct layouts (plain floats).

Steps (about 6-10 h, one chunk):
1. New folder `Core/Libraries/Source/X64Compat/dx8decl/` with our own `d3d8.h`, `d3d8types.h`, `d3d8caps.h`,
   `d3dx8.h` (+ core/math/tex as needed), written from the public API documentation, declaring only what the code
   uses. D3DX math classes (D3DXVECTOR2/3/4, D3DXMATRIX, D3DXQUATERNION, D3DXPLANE, D3DXCOLOR) as plain structs with
   the operators the code uses; functions already exist in d3dx8compat.
2. Find the needed set by building x64 with only the new folder on the include path and fixing errors one by one
   (`cmake/x64-deps.cmake`: `zhr_dx8_headers` points at dx8decl instead of `${dx8_SOURCE_DIR}`; drop the dx8
   FetchContent on x64 only). The 32-bit build keeps min-dx8-sdk (it links Microsoft's d3d8.lib/d3dx8.lib and must
   stay GO-identical).
3. Proof the values match: a small offline tool compiles a table of every enum/constant/struct size and offset with
   the SDK headers and with dx8decl and compares them (0 differences required); vtable order is checked by building
   D3D8on11 with `override` on every method.
4. Gates (game job): renderer self-test AA 0/4/8, autotest 10/10 x64 vs installed, HUD + pictures 0 px against the
   current x64 exe (pure header swap: pictures must be identical), D3D11 debug layer 0 errors. Logic cannot change
   (frozen paths untouched; WWMath uses its own types).
5. Release: tools\make-release.ps1 source zip without min-dx8-sdk for the x64 package; THIRD_PARTY.md note.

Not started on 2026-12-08: it does not fit the 15:30 end with its gates, and a partial header set cannot be committed
without breaking the build. Do it as one chunk in a later run.

### Chunk 7 progress (2026-12-08 23:14-23:45, branch dx8-headers in worktree go-dx8, from x64-next 3ecd15ee0)

- 45ac19012: `Core/Libraries/Source/X64Compat/dx8decl/` (d3d8.h, d3d8types.h, d3d8caps.h, d3dx8.h, d3dx8math.h, d3dx8core.h,
  d3dx8tex.h), written from the public Direct3D 8 / D3DX 8 API reference. All D3D8 enums and capability bits are declared in
  full; the interfaces in their documented method order; D3DX only what the game uses (its implementation is d3dx8compat).
  `cmake/x64-deps.cmake`: x64 compiles against dx8decl and no longer fetches min-dx8-sdk (dinput.h now comes from the
  Windows SDK, like dsound.h and ddraw.h already did). `ZHR_X64_DX8_SDK_HEADERS=ON` = comparison build with the SDK headers.
- 727258bb8: `cmake/dx8.cmake` `ZHR_X86_DX8DECL_CHECK=ON` = 32-bit comparison build against dx8decl (still links the SDK
  libraries). Default OFF; the shipped 32-bit build is unchanged.
- Values: root tools/x64/dx8decl-check (gen.py + build-dx8decl-check.bat) compiles one table of every constant, structure size
  and member offset declared in dx8decl against dx8decl and against the SDK headers: 1032 lines identical on x64 and on x86.
- Code: root tools/x64/obj-tree-compare.py --code compares every object file of two build trees function by function
  (bytes + relocations by symbol name). x64 dx8decl vs x64 SDK headers: 1112 of 1113 objects identical; x86 dx8decl vs x86
  SDK headers: 1103 of 1104 identical. The one difference in both is WinMain (the build-time string). So the header swap
  changes no generated code at all, logic included (BezierSegment, SimulationMathCrc, d3dx8compat, D3D8on11 all identical).
  Only the order of some zero-initialised globals inside an object differs (harmless), so the exes are not byte-identical.
- The 32-bit dx8decl build links Microsoft's d3dx8.lib, which also proves the D3DX function signatures (stdcall sizes) match.
- x64 dx8decl exe staged: tests\x64stage\dx8\0HourRemastered_dx8.exe (SHA-256 B39EFF08D5724241, commit 727258bb8) with the
  references 0HourRemastered_x64next.exe (A7D58025) and 0HourRemastered_x86next.exe (2CA02D9A). Game job queued:
  %TEMP%\zhr_gamequeue\30_dx8_check.json (20 replays identical vs x64-next, HUD 0 px, renderer self-test).
- Test branch dx8-next 6e7cc3090 = dx8-headers + merge of x64-next aea3723f0 (F7 normal maps, F8 water, F4 SSAO, HD textures):
  clean merge, no new D3D8 names; x64 builds clean with dx8decl and obj-tree-compare --code against the SDK-header build of the
  same merge: 1114 of 1115 objects identical (only WinMain's build-time string). The swap is safe for the combined build too.
- 2026-12-09 02:15: dx8-next 293812321 = also merged x64-next 361d3e004 (water-depth selftest fix only): dx8decl and SDK-header
  x64 builds again 1114 of 1115 objects identical (WinMain only).
- 2026-12-09 04:52-04:56: game job 30_dx8_check PASSED (exe B39EFF08 vs x64-next A7D58025; result
  %TEMP%\zhr_gameresults\dx8-check.json, files in tests\x64cmp\dx8). G1: 20 of 20 replays identical, in sync with the
  recordings, x87 tripwire 0. G2: Remastered preset, HUD rows 700+ 0 px different on all 4 views; whole pictures identical
  except one smoke puff in one view (run-to-run noise); frame 850 used instead of 1800 (short_desert.rep ends before 1800).
  G3: renderer self-test AA4 passed (0 failed checks, 0 errors/warnings).
- Remaining: merge dx8-headers into the x64 line once the combined build is settled (the merge only
  touches cmake/x64-deps.cmake, cmake/dx8.cmake and the new folder); step 5 (release zip without min-dx8-sdk, THIRD_PARTY note).

## x64-next (2026-12-08 15:27-15:57): HD textures merged, F8 water not yet

Branch `x64-next` (new; branch `x64` is unchanged at b180416e6, the installed 4DD85D4C code):
- Merge of `hd-x64` 7df1daa99 (HD textures, HD terrain, HD trees; job 20_tex_hd-x64 passed with the 4x pack). Clean merge,
  no hand-resolved hunks. `wwmath.h` unchanged (approved x64 version). tools\check-frozen.ps1 -RepoPath go-x64: PASSED.
- Release x64 build (preset win64-vcpkg, BelowNormal priority): 0 errors. Copy: `build\x64next\0HourRemastered64.exe`,
  SHA-256 A7D5802537F1878EBCC9ED47AD77B300EBF172099477751464F4D631AFF44570 (+ .pdb). Not installed, not in GameData.
  The 6 DLLs in the build's x64 folder are byte-identical to the installed GameData\x64.
- `f8-water` 631840126 was NOT merged: 10 files conflict (22 hunks) because F4 ambient occlusion (here, extension
  version 17) and F8 water (version 19 on its branch, F7's 18 not here) both append to the same renderer interface,
  debug-view tables and settings code. That needs a deliberate choice (version number, order of the calls, debug-view
  names and the version each view needs), so the merge was aborted cleanly. Planned path: merge go-f7 + go-f8 into
  remaster (f7f8 track), then re-merge remaster into x64-next.
- Draft game job (not queued): scratchpad tracks\05_x64_x64next-regate-install.draft.json (8 x64 gates + F8 palms
  board when F8 is in + HD 4x load). Needs a 32-bit build of the same commit staged first.
- 32-bit Release of dad7aafe2 (`build\win32-vcpkg`, media switches off as shipped, BelowNormal priority): 0 errors,
  SHA-256 2CA02D9AE17085CE50F1013B722211D6C3855639BE9B51A3ABFCBD503FB99AC8. Both exes + pdbs staged in
  `tests\x64stage\x64next` (0HourRemastered_x64next A7D58025..., 0HourRemastered_x86next 2CA02D9A...). Job still not
  queued; if F8 is merged first, rebuild and restage both.
