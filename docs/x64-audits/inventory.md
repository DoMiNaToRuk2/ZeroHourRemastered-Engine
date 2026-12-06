# Phase 5 (x64) prep inventory

Worktree: `C:\Users\rich-\Desktop\AI PROJECTS\Zero Hour REMASTERED\go-x64`, branch `x64`, made from go-src commit 6641bfde0 (W5/F5 chunk 4, verified).
All paths below are relative to that worktree. "FROZEN" means the path matches `tools\frozen-paths.txt` (needs the user's OK to change).

## 0. Setup done
- `git -C go-src worktree add -b x64 ...\go-x64 6641bfde0`: done. go-src is still on `remaster` at 9c68687ef with a clean status, as before.
- `go-x64/` added to the root repo's `.git\info\exclude`. The root `git status` is clean.

## 1. /arch:SSE2 ("already SSE2"): only partly true, and not for the reason PLAN.md gives
- `cmake/config-build.cmake:57` adds `/arch:SSE2`, but only inside `if(MSVC AND RTS_BUILD_OPTION_OPTIMIZED ...)` (line 49). That is only set by the `win32-vcpkg-optimized` preset.
- The real build (`tools\build-go.bat:22`) uses the `win32-vcpkg` preset. The go-src build cache has `RTS_BUILD_OPTION_OPTIMIZED:BOOL=OFF` (go-src/build/win32-vcpkg/CMakeCache.txt:349), and no `/arch:` or `/fp:` flag appears anywhere in compile_commands.json. So line 57 is NOT used.
- Our 32-bit build still uses SSE2 for ordinary float math, because MSVC x86 has defaulted to `/arch:SSE2` with `/fp:precise` since VS2012. To prove it, compile one tiny TU with the same flags and check `_M_IX86_FP == 2`. I did not do this in this run because capture runs were in progress, but it is a sub-second preprocess-only check. x64 always uses SSE2, so plain C++ float code should give the same results.
- **The real determinism risk is x87 code, not compiler flags. See section 2a (inline x87 in WWMath) and section 2b (x87 control word set in GameLogic).**

## 2. Inline assembly (24 files match `_asm`/`__asm`; 2 are comment-only)
Status means: ACTIVE = compiled in today's MSVC 14.5 x86 Release build. Dead = preprocessed out (VC6-only `_MSC_VER < 1300`, `#if 0`, Intel-compiler-only, or a 0 macro). MSVC x64 rejects `__asm` only where it gets compiled, so dead blocks need no change for x64.

### 2a. Simulation-relevant (affects CRCs). ALL FROZEN
| File:line | Status | What | x64 note |
|---|---|---|---|
| Core/Libraries/Source/WWVegas/WWMath/wwmath.h:316-327 (FROZEN) | ACTIVE (`_MSC_VER && _M_IX86`) | `Float_To_Long(float)`: x87 `fld/fistp`, rounding comes from the control word (round-to-nearest, see 2b) | The x64 `#else` (line 329) is `(long)f`, which truncates. **Different results.** Use `_mm_cvtss_si32` / `lrintf` (round-to-nearest-even) to match. |
| wwmath.h:335-347 (FROZEN) | ACTIVE | `Float_To_Long(double)`: x87 `fld/fistp` | Same problem. Use `_mm_cvtsd_si32`. |
| wwmath.h:353-367 (FROZEN) | ACTIVE | `Cos`: x87 `fcos`, stored to float | The x64 fallback `cosf` can differ in the last bit from fcos rounded to float. Bit-identical results need an fcos emulation (80-bit argument reduction) or a proof that the float results match for the inputs that occur. Highest risk item. |
| wwmath.h:375-389 (FROZEN) | ACTIVE | `Sin`: x87 `fsin` | Same as Cos. |
| wwmath.h:565-579 (FROZEN) | ACTIVE | `Sqrt`: x87 `fsqrt` | Probably safe: fsqrt rounded to float should equal `_mm_sqrt_ss`, because sqrt is correctly rounded and double rounding is harmless for sqrt from 24 to 64 bits. Still prove it with an exhaustive 2^32 test. |
| wwmath.h:613-~650 (FROZEN) | ACTIVE | `Inv_Sqrt`: Intel integer-trick plus x87 Newton steps, using `[esp-8]/[esp-12]` scratch below the stack pointer | The x64 fallback differs. Port the same algorithm to SSE scalar with the same step order. The intermediates sit in x87 registers, but with PC_24 set (see 2b) they are rounded to 24-bit mantissas, so single-precision SSE may match. The exponent range differs, so prove it. Needs an exhaustive compare. |
| wwmath.h:110-122 (FROZEN) | ACTIVE | declaration split on `_M_IX86` | Header only. |
| Core/Libraries/Source/WWVegas/WWMath/vp.cpp:49-63,68-90 (FROZEN) | Dead (`__ICL` only; the macros are never expanded elsewhere) | SSE transpose | Nothing to do, but it is in a frozen file. |
| Core/Libraries/Source/WWVegas/WWMath/matrix3d.cpp:800,1015 (FROZEN) | Dead (`#if 0` at 746) | | Nothing to do. |
| Core/Libraries/Source/WWVegas/WWMath/quat.cpp:269 (FROZEN) | Dead (`#if 0` at 253) | | Nothing to do. |
| Core/GameEngine/Include/Common/crc.h:95 | Dead (VC6 branch; line 74 uses the C++ path for modern MSVC) | | Not frozen. Nothing to do. |

Users of the x87 WWMath helpers inside frozen logic: `WWMath::Sqrt` in 8 files, `Inv_Sqrt` 6, `Sin`/`Cos` 5, `Float_To_Long` 2 (counted across GameLogic and WWMath). Diagnostic `Core/GameEngine/Source/Common/Diagnostic/SimulationMathCrc.cpp` (not frozen) already CRCs `WWMath::Sin` and `log10f` etc. Use it as the first x86-vs-x64 oracle.

### 2b. Not asm, but x87 state (FROZEN, ACTIVE, blocks x64)
- GeneralsMD/Code/GameEngine/Source/GameLogic/System/GameLogic.cpp:201-224 (FROZEN) `setFPMode()`: `_controlfp(newVal, _MCW_PC | _MCW_RC)` with `_PC_24` at line 218/220. On x64 the CRT does not support `_MCW_PC`: it calls the invalid-parameter handler, which crashes a Release build with /guard. It needs an `#ifdef _M_IX86` guard around the `_MCW_PC` part. Rounding (`_MCW_RC`, `_RC_NEAR`) and exception masks still apply to SSE (MXCSR) on x64. The 32-bit build's PC_24 only affects x87 code (the 2a asm and any x87 code in the CRT), which supports porting 2a to SSE single precision.
- Generals/Code/GameEngine/Source/GameLogic/System/GameLogic.cpp:196-204 (FROZEN, vanilla tree, not built): same issue.
- GeneralsMD/.../Include/GameLogic/FPUControl.h and Generals/... copy (FROZEN): declares `setFPMode`. Callers include Core/GameEngine/Source/Common/INI/INI.cpp (FROZEN), LoadScreen.cpp, MapUtil.cpp, W3DModelDraw.cpp, W3DWaterTracks.cpp and SimulationMathCrc.cpp:68 (`_fpreset`).
- Core/Libraries/Source/D3D8on11/d3d8on11_trace.cpp:81-88: `__control87_2` is already guarded with `_M_IX86`. Fine.

### 2c. Client/debug-only asm, ACTIVE today (not frozen; needs x64 replacements)
| File:line | Guard | What | x64 replacement |
|---|---|---|---|
| Core/Libraries/Source/WWVegas/WWLib/Except.cpp:1336 | `_MSC_VER` | reads EIP/EBP/ESP for a stack walk | `RtlCaptureContext` plus `StackWalk64` with `IMAGE_FILE_MACHINE_AMD64` (Rip/Rsp/Rbp) |
| Core/Libraries/Source/debug/debug_debug.cpp:310 | `_MSC_VER` | `[ebp+4]` return address | `_ReturnAddress()` |
| debug_debug.cpp:438, 712 | `_MSC_VER` | `int 3` | `__debugbreak()` |
| Core/Libraries/Source/debug/debug_stack.cpp:368 | `_MSC_VER` | EIP/EBP/ESP capture | `RtlCaptureContext` / `RtlCaptureStackBackTrace` |
| GeneralsMD/Code/GameEngine/Source/Common/System/StackDump.cpp:73, 333 | `RTS_DEBUG \|\| IG_DEBUG_STACKTRACE` (**IG_DEBUG_STACKTRACE is defined in our build**) and `_MSC_VER` | EIP/ESP/EBP capture for crash dumps | `RtlCaptureContext`, with the CONTEXT fields made x64-aware |
| Generals/Code/GameEngine/Source/Common/System/StackDump.cpp:73, 333 | same | vanilla tree, not built | same |
| Core/Libraries/Source/profile/profile_funclevel.cpp:50,67,82,121 | `HAS_PROFILE` (profile builds only) | `_penter/_pexit` hooks | x64 has no inline asm for `_penter`; needs a separate .asm file or this feature disabled on x64 |
| Core/Libraries/Source/WWVegas/WWLib/cpudetect.cpp:139, mpu.cpp:115 | none (macro `ASM_RDTSC` defined but never used) | | delete the macro or leave it (harmless) |

### 2d. Dead asm (VC6-only `_MSC_VER < 1300`, `#if 0`, or switched off). Nothing to do for x64
- Core/Libraries/Include/Lib/BaseType.h:157,173 (VC6)
- Core/Libraries/Source/WWVegas/WW3D2/dx8wrapper.h:1071,1147 (VC6, inside `#if 0`/`#else`)
- Core/Libraries/Source/WWVegas/WWDebug/wwmemlog.cpp:323-334 (`MEMLOG_USE_FASTCRITICALSECTION` is 0, lines 76/82)
- Core/Libraries/Source/WWVegas/WWLib/mutex.h:166-178 (VC6)
- Core/Libraries/Source/WWVegas/WWLib/TARGA.cpp:834 (VC6)
- Core/Libraries/Source/WWVegas/WWLib/cpudetect.cpp:820 (VC6)
- Core/Libraries/Source/profile/internal.h:61,73,143 (VC6)
- Dependencies/Utility/Utility/intrin_compat.h:26,35,49-61 (VC6)
- Core/Tools/timingTest/timingTest.cpp:39 (VC6; tool)
- Core/Tools/WW3D/pluglib/wwmath.h:207-220 (`_M_IX86`; Max plugin tool, not in the game)
- Comment-only matches: Generals/... and GeneralsMD/Code/GameEngineDevice/Source/W3DDevice/GameClient/W3DBridgeBuffer.cpp:430

## 3. Miles Sound System (32-bit only at run time)
Build side: `cmake/miles.cmake` fetches TheSuperHackers/miles-sdk-stub (header plus stub import lib `mss32.lib`, built x86 today: go-src/build/win32-vcpkg/_deps/miles-build/Release/mss32.lib). CMakeLists.txt:53 includes it. Linked as `milesstub` in GeneralsMD/Code/Main/CMakeLists.txt:22 and Core/GameEngineDevice/CMakeLists.txt:233. The stub compiles for x64, but the real `mss32.dll` and its .asi/.flt/.m3d providers are 32-bit only, so there is no runtime for x64. This is why OpenAL Soft is needed.

Files using the Miles API (number of `AIL_` call sites):
- Core/GameEngineDevice/Source/MilesAudioDevice/MilesAudioManager.cpp (101). The main game audio device. Pointer and handle casts to fix:
  - `:238` `(int)AIL_sample_user_data(...)`, `:293` `(int)AIL_3D_user_data(...)`, `:2908`/`:2918` `(void*)(i+1)`: index stored in a pointer slot. Fine on x64 if cast through `intptr_t`.
  - `:3052` `notifyOfAudioCompletion((UnsignedInt) streamCompleted, ...)`: **truncates a pointer handle to 32 bits**. Same pattern for samples elsewhere in the file; check every `notifyOfAudioCompletion` caller.
  - `:3056-3065` `streamingFileOpen` with a `sizeof(U32) != sizeof(File*)` check (RTS_DEBUG only). It returns the handle through `void**`, which is fine.
  - Miles stub header `mss.h:127` `typedef unsigned long U32`.
- Core/GameEngineDevice/Include/MilesAudioDevice/MilesAudioManager.h (1)
- GeneralsMD/Code/GameEngineDevice/Include/Win32Device/Common/Win32GameEngine.h:39,115-116: factory `NEW MilesAudioManager` / `MilesAudioManagerDummy`. This is the switch point for an `OpenALAudioManager`.
- Core/GameEngine/Include/Common/GameSounds.h: Miles references in comments and types.
- WWAudio library (Core/Libraries/Source/WWVegas/WWAudio/*: WWAudio.cpp 41, soundstreamhandle.cpp 25, sound2dhandle.cpp 24, sound3dhandle.cpp 17, Sound3D.cpp 8, FilteredSound.cpp 4, Listener.cpp 2, Utils.h 2, SoundBuffer.cpp 1, plus headers). `core_wwaudio` is commented out in Core/Libraries/Source/WWVegas/CMakeLists.txt:37 and not linked into z_generals. It is used only by tools, so no port is needed for the game.
- Tools (not in the game): Core/Tools/Babylon/BabylonDlg.cpp (3), VerifyDlg.cpp (13); MapCacheBuilder, WorldBuilder (headers only).
- Comment-only: GeneralsMD/.../GameClient/Drawable.cpp:1285-1287, Win32GameEngine.cpp:124.
- Not frozen: none of the Miles files are frozen paths. Audio is client-side, but sound *selection* uses GameLogic RNG via GameClient. The replacement must not change which RNG it calls (logic vs client random).

## 4. Bink video (32-bit only at run time)
Build side: `cmake/bink.cmake` fetches TheSuperHackers/bink-sdk-stub (`binkw32.lib`, x86 today: go-src/build/win32-vcpkg/_deps/bink-build/Release/binkw32.lib). CMakeLists.txt:54 includes it. Linked as `binkstub` in GeneralsMD/Code/Main/CMakeLists.txt:13 and Core/GameEngineDevice/CMakeLists.txt:230. The real `binkw32.dll` is 32-bit only.
- Core/GameEngineDevice/Source/VideoDevice/Bink/BinkVideoPlayer.cpp (72 `Bink*` uses), Include/VideoDevice/Bink/BinkVideoPlayer.h (10)
- GeneralsMD/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h:48,117 `createVideoPlayer() -> NEW BinkVideoPlayer` (Generals/ copy is the same)
- Core/GameEngine/Source/GameClient/VideoPlayer.cpp:182 (comment)
- Core/GameEngineDevice/Source/MilesAudioDevice/MilesAudioManager.cpp (1, Bink audio routing through Miles)
- **An FFmpeg video player already exists upstream** (TheSuperHackers): Core/GameEngineDevice/Source/VideoDevice/FFmpeg/FFmpegVideoPlayer.cpp, FFmpegFile.cpp (and headers), wired at Core/GameEngineDevice/CMakeLists.txt:236-249 (`find_package(FFMPEG)`, defines `RTS_HAS_FFMPEG`). W3DGameClient.h:49-50,114-115 picks it when `RTS_HAS_FFMPEG` is defined. The option `RTS_BUILD_OPTION_FFMPEG` defaults OFF (cmake/config-build.cmake:15) and is OFF in our cache (:346). vcpkg.json already lists `ffmpeg`, and avcodec/avformat/avutil/swscale/swresample .lib are already built **static** in %LOCALAPPDATA%\zhr\installed\remaster\x86-windows-static-md. For LGPL, the planned design is to link FFmpeg dynamically: use an x64 dynamic-library triplet override for ffmpeg (or `VCPKG_LIBRARY_LINKAGE dynamic` for PORT ffmpeg in the triplet) and make sure GPL features are off. The player's audio output currently goes through Miles, so the FFmpeg audio path must go to the new OpenAL device.
- None of the Bink/FFmpeg files are frozen.

## 5. Toolchain, presets and 32-bit-only third-party pieces
CMake/presets (all 32-bit today, none frozen):
- CMakePresets.json: every Windows preset is 32-bit: `win32*` (lines 107-203, `architecture: Win32`, triplet `x86-windows-static-md` at ~152), `vc6*`, `msvc-wine`, `mingw-w64-i686*` (211-243). Build and workflow presets mirror them (244-560). **A new `win64-vcpkg` preset is needed** (`architecture: x64`, triplet `x64-windows-static-md`).
- triplets/x86-windows-static-md.cmake, triplets/x86-windows.cmake: only x86 triplets exist. Need x64 copies. Our overrides live in the root repo `tools\triplets\*.cmake` (copied by build-go.bat:15) and add `VCPKG_PLATFORM_TOOLSET_VERSION 14.51`.
- tools\build-go.bat:17 (root repo): `vcvarsall.bat x64_x86` (cross-compiling to x86). x64 needs `x64`. Line 22: `--preset win32-vcpkg`. Needs an x64 copy of the script; leave the original alone.
- cmake/toolchains/mingw-w64-i686.cmake: i686 only (not used by us).
- cmake/config-build.cmake:49-58: `/arch:SSE2` (optimized preset only; on x64 MSVC warns and ignores it). Line 15: FFmpeg option.
- cmake/miles.cmake, cmake/bink.cmake: stubs (section 3/4).
- cmake/dx8.cmake: min-dx8-sdk (headers plus d3d8 import libs). Check for x64 import libs. The DX8 path (d3d8.dll System32) is 32-bit only on Windows, so x64 must use D3D8on11 (Core/Libraries/Source/D3D8on11, loads d3d11/dxgi at run time, CMakeLists.txt:143). Also check `-renderer d3d8proxy/dgVoodoo` options: dgVoodoo's d3d8 has an x64 build, but it is third-party.
- cmake/gamespy.cmake (GamespySDK), cmake/lzhl.cmake, cmake/stlport.cmake (VC6 only), cmake/zlib.cmake, cmake/tracy.cmake, cmake/stb.cmake: source deps that should build for x64. GameSpy and lzhl need a pointer-size audit.
- GeneralsMD/Code/Main/CMakeLists.txt:88 `${_go_redist_arch}` msvcp140 lookup and :113-116 delay-loads: check that the arch variable follows the target.

Prebuilt binaries in the source tree (checked the PE/COFF machine field):
| Binary | Machine | Used by game? | x64 plan |
|---|---|---|---|
| GeneralsMD/Code/GameEngine/Source/GameNetwork/GeneralsOnline/Vendor/libsodium/libsodium.lib | x86 | yes (GO networking/crypto) | build libsodium for x64 (vcpkg `libsodium`), same version |
| GeneralsMD/Code/GameEngine/Source/GameNetwork/GeneralsOnline/Vendor/DiscordRPC/discord-rpc.dll | x86 | yes (copied by Main/CMakeLists.txt:125-126; GeneralsMD/CMakeLists.txt:51-53) | x64 build of discord-rpc, or turn it off in the offline/portable build |
| GeneralsMD/Run/BrowserEngine.dll, Generals/Run/BrowserEngine.dll | x86 | legacy WOL browser | not needed (offline) |
| Core/Tools/wolSetup/WOLAPI/wolapi.dll, woldbg.dll | x86 | tool only | not needed |
| miles stub mss32.lib / milescleanup.lib, bink stub binkw32.lib (fetched, built) | x86 | yes | replaced by OpenAL Soft / FFmpeg |
| vcpkg static libs (GameNetworkingSockets, abseil, protobuf, webrtc, curl, OpenSSL, sentry/crashpad, ffmpeg, zlib) | x86 static-md | yes | rebuild with an x64-windows-static-md triplet (ffmpeg as a dynamic library) |
| Game runtime DLLs in GameData (mss32.dll, binkw32.dll, Miles .asi/.flt, etc.) | x86 | yes | not inspected (GameData is off-limits this run) |

## 6. Frozen-path summary (files in this inventory)
FROZEN: Core/Libraries/Source/WWVegas/WWMath/wwmath.h, vp.cpp, matrix3d.cpp, quat.cpp; GeneralsMD/ and Generals/ .../GameLogic/System/GameLogic.cpp; GeneralsMD/ and Generals/ .../Include/GameLogic/FPUControl.h; Core/GameEngine/Source/Common/INI/INI.cpp (caller of setFPMode only).
Only **wwmath.h (2a)** and **GameLogic.cpp setFPMode (2b)** need real x64 changes. Each needs a patch under `frozen-proposals\` and the user's OK. Everything else in sections 2c-5 is outside the frozen paths.

## 7. Notes for the next auditors (not inventoried in depth this run)
- `long` is 32-bit on Windows x64 (LLP64), so `sizeof(long)` and file formats using `long` stay the same. The risks are `(int)`/`(UnsignedInt)`/`(DWORD)` casts of pointers, pointer-keyed std::map/sort/hash, Xfer of pointers or `size_t`, and the network packet structs.
- `wwmath.h:302` `Is_Valid_Double` reads `unsigned long` from a double: fine on LLP64.
