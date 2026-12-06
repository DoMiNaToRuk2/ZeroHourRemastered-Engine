# Phase 5 (x64) audit: build system, libraries, D3D8on11, tools, packaging

Scope: read-only audit of the worktree `go-x64` (branch `x64`, = go-src 6641bfde0). Paths are relative to that worktree unless they start with `root:` (the project root repo) or `go-src:` (read only, the existing 32-bit build tree).
Nothing in go-src, GameData, the root repo or the registry was changed. No build was run. Compiler use: one preprocess-only check, one `/Zs` (syntax-only) pass over the 20 D3D8on11 .cpp files, and two tiny test programs, all at Idle priority, one compiler at a time, no /MP, with no `-d3d11Profile` game running (shadow chunk 5 capture games were running; they were not profile runs).
Scratch outputs: `X64\archcheck\`, `X64\shimcheck\`, `X64\crtcheck\`.

## 0. Headline findings (most important first)

1. **x64 float maths is NOT automatically identical. The x64 CRT's single-precision functions (sinf, cosf, tanf, asinf, acosf, expf, logf, log10f, powf) give different answers from the 32-bit game.** Tested over 1,048,576 inputs each (`X64\crtcheck\crtcheck.cpp`, `run.txt`): sinf differs for 1,422 inputs, cosf 1,388, asinf 66,647, acosf 20,405, log10f 895, powf 425, tanf 255, expf 101, logf 97. Each difference is 1 ulp. The double versions (sin, cos, atan2, sqrt, acos, pow) gave 0 differences, and so did `+ - * /`, sqrtf, atanf, atan2f, fmodf and floorf. The game's PC_24 control word changes nothing (x86 default vs x86 PC_24: 0 differences in every function).
   Reason: on x86 the UCRT header makes the float functions inline wrappers around the double ones, e.g. `sinf(x)` is `(float)sin(x)` (Windows Kits 10.0.26100.0 `ucrt\corecrt_math.h:787-790`, the `#else` branch of the `_M_X64` test at :750). On x64 the same names call separate float implementations in ucrtbase.dll. C++ `std::sin(float)` and `sin(floatValue)` (through `<cmath>`) also end up in `sinf`.
   Logic code calls them directly: about 23 sinf, 23 cosf, 6 powf, 4 logf, 2 each of tanf, log10f, expf, asinf, acosf (GameLogic, `Trig.cpp`, the WWMath headers `matrix3.h`, `matrix3d.h`, `vector3.h` and `wwmath.h`, which are FROZEN). Calls through `sin(float)` overloads add more.
   **Fix (x64 only, no change to frozen files):** make the x64 build send every float CRT call to the double function and round the result, exactly as the x86 header does. The cleanest way without touching call sites is one non-frozen x64-only .cpp that defines the import pointers `__imp_sinf`, `__imp_cosf` (and the rest) pointing to small `(float)::sin((double)x)` functions. The linker uses an object's symbol before the import library's, so no source file changes. Check it with `dumpbin /imports` (no float maths imports from ucrtbase) and with an extended copy of this test (all float functions, exhaustive 2^32 for sin/cos/acos/asin). The other option is a forced-include header, but that cannot reach the STL's already-parsed `std::sin(float)` overloads.
   `Core/GameEngine/Source/Common/Diagnostic/SimulationMathCrc.cpp` already CRCs log10f and the WWMath functions, so it will show this problem in the game too.
2. **/arch:SSE2 is proven for ordinary code, but not because of config-build.cmake:57.** The x86 compiler with the build's Release flags and no `/arch` gives `_M_IX86_FP == 2` (SSE2 is the default); `/arch:IA32` gives 0 (`X64\archcheck\out_*.txt`). x64 accepts `/arch:SSE2` silently. Float-to-integer conversions (int, unsigned, int64, uint64, from float and double, including negative, out-of-range and -0 values) gave identical results on x86 and x64 (`X64\crtcheck\conv_x86.txt` = `conv_x64.txt`). No `#pragma float_control`, `fenv_access`, `fp_contract` or `/fp:` option exists anywhere in the tree. What remains is the inline x87 code (inventory 2a/2b) and finding 1.
   Recommendation: add an explicit `/fp:precise` to `core_config` for x64 (it is already the default, so this is a guard, not a change), and never use `/arch:AVX2`, `/fp:fast` or `/fp:contract` on game code, because they can fuse multiply-adds.
3. **An x64 configure skips the Miles stub, the Bink stub and the DX8 SDK completely** (`CMakeLists.txt:52-56`, only when `CMAKE_SIZEOF_VOID_P == 4`). The targets `milesstub`, `binkstub` and `d3d8lib` then do not exist. Linking them by name (GeneralsMD/Code/Main/CMakeLists.txt:13,17,18,20,22; Core/GameEngineDevice/CMakeLists.txt:230-233; Core/GameEngine/CMakeLists.txt:1195; Core/Libraries/Source/WWVegas/CMakeLists.txt:10-11; GeneralsMD/Code/Libraries/Source/WWVegas/CMakeLists.txt:6-7; Core/Libraries/Source/D3D8on11/CMakeLists.txt:144) turns them into plain library names (`milesstub.lib`, which does not exist). Worse, the include folders for `d3d8.h`, `mss.h` and `bink.h` disappear, so nearly every WW3D2/W3DDevice/D3D8on11 file fails to compile. So x64 needs its own x64 dependency block (section 3).
4. **D3DX8 has no x64 version.** `d3dx8.lib` in min-dx8-sdk is a 2.1 MB **static** x86 library (146 objects, no DLL). The game uses 18 D3DX functions: math (D3DXMatrixInverse x21, Scaling x13, Translation x11, Multiply x6, Transpose, RotationZ, Identity, Vec4Transform, Vec4Dot, Vec3Transform); textures (D3DXCreateTexture x4 in dx8wrapper.cpp:2611-2685, D3DXCreateTextureFromFileExA dx8wrapper.cpp:2724, D3DXLoadSurfaceFromSurface x4 in dx8wrapper.cpp:2776, missingtexture.cpp:105, surfaceclass.cpp:517,564, D3DXFilterTexture x6 in TerrainTex.cpp:200,357,430,842, W3DTreeBuffer.cpp:193, dx8wrapper.cpp:2782); D3DXGetFVFVertexSize x3; D3DXGetErrorStringA x2; and **D3DXAssembleShader** x5 (W3DWater.cpp:937,950,965, W3DProfilerFrameCapture.cpp:80, d3d8on11_selftest_draw.cpp:2853). x64 needs a small `d3dx8compat` library (not frozen; client/render only). The shader source text is constant, so the simplest way for the assembler is to put token arrays assembled by the x86 D3DX into the source and look them up by source text; a real assembler is not needed. Texture filters must match D3DX's box and triangle filters to keep pictures identical. Check this with frame-diff captures, 32-bit against x64.
5. **No x64 `d3d8.dll` exists on Windows.** There is `C:\Windows\SysWOW64\d3d8.dll` (x86), but no `System32\d3d8.dll`. So in x64 the `-renderer dx8` path and the automatic DX8 fallback (Core/Libraries/Source/WWVegas/WW3D2/dx8wrapper.cpp:288-299) can never work, and `-renderer dgvoodoo` / `d3d8proxy` need an x64 d3d8.dll (dgVoodoo ships one; third party). In x64 the D3D8on11 native renderer must be the only renderer, and "no D3D11 device" must give a clear message instead of a fallback.
6. **The x64 build must not write into the Steam install.** `GeneralsMD/CMakeLists.txt:16-38` reads the Steam/EA registry keys and caches `RTS_INSTALL_PREFIX_ZEROHOUR`. The existing 32-bit cache holds `C:/Program Files (x86)/Steam/steamapps/common/Command & Conquer Generals - Zero Hour` (go-src:build/win32-vcpkg/CMakeCache.txt:424). Any `cmake --install` or INSTALL target would copy the exe, PDB, crashpad_handler.exe and discord-rpc.dll there (lines 43-68). This is a hard-rule hazard that already exists today. The x64 preset below presets the variable to a folder inside its own build dir. `fetch_registry_value` (cmake/registry.cmake:4) skips the registry when the variable is already set, so this also stops the registry read.
7. **The vcpkg installed folder must be separate for x64.** build-go.bat passes `-DVCPKG_INSTALLED_DIR=%ZHR%\installed\%NAME%` (root:tools/build-go.bat:22). In manifest mode, vcpkg removes from that folder every package the current plan does not need, so an x64 configure there would delete the x86 libraries that the 32-bit build, and the other workflow, depend on. Use `%ZHR%\installed\remaster-x64` and a separate buildtrees root.

## 1. Toolchain and flags

- Compiler actually used: **MSVC 14.52.37025** (root:tools/build-go.bat:17 `vcvarsall x64_x86 -vcvars_ver=14.52`; go-src compile_commands.json shows `MSVC\1452~1.370\bin\Hostx64\x86\cl.exe`). The vcpkg triplet override pins **14.51** for dependencies (root:tools/triplets/x86-windows-static-md.cmake last line). The project memory says "MSVC 14.51". This is not an x64 problem, but the x64 build should use exactly the same pair (14.52 for the game, 14.51 for the libraries) so that 32-bit and x64 code generation can be compared. Someone should decide which number is right and fix the memory or the script.
- Host/target: the x64 build uses `vcvarsall x64 -vcvars_ver=14.52` (native x64 tools). The `fxc.exe` lookup in Core/Libraries/Source/D3D8on11/CMakeLists.txt:41-46 finds the x86 fxc. It is a build-time tool and runs fine on x64.
- `cmake/compilers.cmake` adds `/MP` globally (a full build only; irrelevant to these checks). `/DEBUG /OPT:REF /OPT:ICF` and `/INCREMENTAL:NO` work on x64.
- cmake/config-build.cmake:48-64 (`RTS_BUILD_OPTION_OPTIMIZED`, only the `win32-vcpkg-optimized` preset): `/arch:SSE2` is accepted on x64 (and changes nothing). `/Ob3 /GL /LTCG` are fine. Our real build does not use this block (inventory section 1).
- cmake/config-build.cmake:66-75: `/guard:cf /DYNAMICBASE /NXCOMPAT` are fine on x64. On x64 the linker adds `/HIGHENTROPYVA` by default with /DYNAMICBASE, so the exe and heaps can sit above 4 GB. That is good: it exposes pointer truncation early.
- GeneralsMD/Code/Main/CMakeLists.txt:57-59 `/LARGEADDRESSAWARE`: the x64 default anyway. Keep it (harmless) or put it under `CMAKE_SIZEOF_VOID_P EQUAL 4`.
- GeneralsMD/Code/Main/CMakeLists.txt:78-82 `_go_redist_arch` already follows `CMAKE_SIZEOF_VOID_P` (x64 finds the x64 msvcp140.dll version). The delay-loads at :112-119 work on x64.
- The min-dx8-sdk target adds `/SAFESEH:NO` (go-src:build/win32-vcpkg/_deps/dx8-src/CMakeLists.txt:17). /SAFESEH is x86-only, so the x64 d3d8lib target must not carry it.
- The D3D8on11 target does not link `core_config` (its compile line has no `/std:c++20`, `/guard:cf` or RTS_FLAGS; compile_commands.json entry for d3d8on11_ext.cpp). This is the same on x64. It is worth fixing for both builds later, because without `/guard:cf` the shim is the only part of the game outside CFG.
- EABrowserDispatch: `midl.exe` runs without `/env` (Core/Libraries/Source/EABrowserDispatch/CMakeLists.txt:10-13). Only `BrowserDispatch_i.c` (GUID constants) is compiled, so its output does not depend on the architecture. Low risk; add `/env x64` on x64 to be tidy.

## 2. Every prebuilt or 32-bit-only library or DLL, and the x64 answer

| Item | Where | Arch | Used by the game exe? | x64 plan |
|---|---|---|---|---|
| `d3d8.lib` (import lib for d3d8.dll) | min-dx8-sdk (cmake/dx8.cmake), linked at Main/CMakeLists.txt:17 | x86 | linked, but **not imported**: d3d8.dll is loaded at run time (dumpbin /dependents of go-src's 0HourRemastered.exe has no D3D8.dll) | drop on x64; keep the headers |
| `d3dx8.lib` | min-dx8-sdk, Main/CMakeLists.txt:18 | x86, **static** | yes (18 functions, finding 4) | new `d3dx8compat` static library |
| `dinput8.lib`, `dxguid.lib` | min-dx8-sdk | x86 | yes (DINPUT8.dll is imported) | Windows SDK x64 copies exist (Windows Kits 10.0.22621/26100 `um\x64`). Link those by name on x64. min-dx8-sdk's `dinput.h` already uses UINT_PTR (`dinput.h:646,658,1209`) |
| DX8 headers `d3d8.h`, `d3d8types.h`, `d3d8caps.h`, `d3dx8*.h` | min-dx8-sdk | headers | yes | reuse; the Windows SDK has **no** d3d8.h. Note `#pragma pack(4)` at d3d8types.h:24 and d3d8caps.h:20: on x64 structs with pointers (D3DLOCKED_RECT.pBits, D3DPRESENT_PARAMETERS.hDeviceWindow) get 4-byte alignment. The game and the shim use the same header, so they agree. An outside x64 d3d8.dll (dgVoodoo) must use the same packing; it does if it was built with the original header |
| `mss32.dll` (Miles) via `milesstub` | cmake/miles.cmake: miles-sdk-stub builds a **SHARED** stub named mss32 (go-src:_deps/miles-src/CMakeLists.txt:13-14) | x86 | **statically imported** (`mss32.dll` is in the exe's import list) | on x64 do not link milesstub at all. Compile MilesAudioManager.cpp out and pick the OpenAL device in Win32GameEngine.h:115-116. Otherwise the x64 exe imports mss32.dll, finds GameData's 32-bit copy and fails to start (0xC000007B) |
| `binkw32.dll` via `binkstub` | cmake/bink.cmake, also a SHARED stub (bink-src/CMakeLists.txt:10,20) | x86 | **statically imported** | the same: compile BinkVideoPlayer out and use the FFmpeg player (W3DGameClient.h:49-50,114-115) |
| `libsodium.lib` | GeneralsMD/Code/GameEngine/Source/GameNetwork/GeneralsOnline/Vendor/libsodium/libsodium.lib | x86 | **no. Correction to the inventory:** it is referenced nowhere (no CMake, no `#pragma comment`, no include, no `sodium_`/`crypto_` call in the tree) | ignore it; no x64 build needed |
| `discord-rpc.dll` | .../Vendor/DiscordRPC/discord-rpc.dll | x86 | loaded at run time only (DiscordRichPresence.cpp:120), and only under `#if !RTS_REMASTER_OFFLINE` (GameEngine.cpp:866-869), so **never in our build** | the POST_BUILD copy (Main/CMakeLists.txt:123-130) and the install rule (GeneralsMD/CMakeLists.txt:50-55) still copy the x86 DLL. On x64 (or whenever OFFLINE is on) skip them |
| `steam_api.dll` | loaded at OnlineServices_Init.cpp:209 | x86 (Steam's) | only under `#if !RTS_REMASTER_OFFLINE` (WinMain.cpp:1069) | not needed. An x64 online build would need steam_api64.dll |
| GO anticheat plugin `plugins/<name>/<name>.dll` | PluginInterfaces.cpp:114, from OnlineServices_Init.cpp:905-911 (online init only) | GO's, x86 | offline: no | not needed |
| `BrowserEngine.dll` | GeneralsMD/Run, Generals/Run; loaded at dx8webbrowser.cpp:77 (only when the COM class is not registered) | x86 | legacy WOL browser; the load fails safely on x64 (the `if(lib)` check) | not needed. Note: the 32-bit path calls `DllRegisterServer` (dx8webbrowser.cpp:80-83), which writes to the registry. That is existing behaviour and not part of x64 |
| `DebugWindow.dll`, `ParticleEditor.dll` | ScriptEngine.cpp:526,533 (only with `-scriptDebug` in windowed mode or `-particleEdit`) | built from Core/Tools (not built by us) | no | if wanted, build them x64 together with the exe |
| `dbghelp.dll`, `imagehlp.dll` | DbgHelpLoader.cpp:98-125, Except.cpp:440,1165, debug_stack.cpp:81-86 | system | crash and stack dumps | System32 has x64 versions. **But see section 6: Except.cpp and debug_stack.cpp keep the function pointers in 32-bit integers** |
| Sentry/crashpad | vcpkg `sentry-native` static, `crashpad_handler.exe` copied by Main/CMakeLists.txt:132-141 | x86 today | linked, never started (`GENERALS_ONLINE_USE_SENTRY` is off when OFFLINE: NextGenMP_defines.h:106) | rebuild for x64 through the triplet. Better: put `find_package(sentry)` at GeneralsMD/Code/GameEngine/CMakeLists.txt:1228 under `NOT RTS_BUILD_OPTION_REMASTER_OFFLINE`, if the remaining sentry calls are all inside that guard (to be checked), to save build time and size |
| vcpkg static libs (curl+openssl, GameNetworkingSockets 1.6.0 with abseil/protobuf/webrtc, zlib, stb, ffmpeg 9.0.2) | %LOCALAPPDATA%\zhr\installed\remaster\x86-windows-static-md | x86 | yes (GNS/curl are linked even offline: GameEngine/CMakeLists.txt:1225-1235) | rebuild as `x64-windows-static-md` (section 3). The installed `x64-windows` folder holds host tools only (protobuf, pkgconf, ffmpeg-bin2c, vcpkg helpers), not target libraries |
| FFmpeg | vcpkg.json lists `ffmpeg`; installed features avcodec, avdevice, avfilter, avformat, swresample, swscale; **no `gpl` feature** (vcpkg status) | x86 static today, and unused (`RTS_BUILD_OPTION_FFMPEG` OFF, config-build.cmake:15) | no | x64: dynamic per port (LGPL), `RTS_BUILD_OPTION_FFMPEG=ON`. FFmpeg's own Bink decoder plays the game's .bik files (to be shown in the media audit) |
| OpenAL Soft | not in vcpkg.json; the port exists in %LOCALAPPDATA%\zhr\vcpkg\ports\openal-soft | — | — | add as `{ "name": "openal-soft", "platform": "x64" }` and link it dynamically. The platform qualifier keeps the 32-bit build's dependency plan unchanged |
| GameSpy SDK (FetchContent, TheSuperHackers fork 07e3d15) | cmake/gamespy.cmake | built from source | yes (linked) | builds from source; it already has `_WIN64` branches (gt2encode.c:66, stdint/stdint.h:33, inttypes.h:178). It still needs a pointer-size pass by the pointer auditor (gt2/peer/gp handles) |
| lzhl (FetchContent) | cmake/lzhl.cmake | source | yes | no asm, no `_WIN64` needed. Plain C++; the pointer auditor should check it |
| zlib 1.1.4 (FetchContent) | cmake/zlib.cmake | source | yes (`libzlib`, Z_PREFIX) | builds for x64 (zlib 1.1.4 is 64-bit clean for buffers under 4 GB) |
| stlport | cmake/stlport.cmake | VC6 only | no (`add_library(stlport INTERFACE)` for modern MSVC, CMakeLists.txt:59-63) | nothing |
| Tracy | cmake/tracy.cmake | source | profile preset only | builds for x64 |
| `wolapi.dll`, `woldbg.dll` | Core/Tools/wolSetup/WOLAPI | x86 | tool only | not needed |
| Game run-time DLLs in GameData (mss32.dll, binkw32.dll, Miles providers, dgVoodoo D3D8.dll in GameData\dx11) | GameData | x86 | yes for 32-bit | not inspected (GameData is off limits). Packaging must keep them away from the x64 exe (section 8) |

No `.asm`/MASM files and no `enable_language(ASM...)` exist in the tree. Tracked binaries (git ls-files): only the 6 listed above (wolapi.dll, woldbg.dll, two BrowserEngine.dll, discord-rpc.dll, libsodium.lib).

## 3. What it takes to configure and build x64 (CMake work, all outside the frozen paths)

1. **CMakeLists.txt:52-56**: add an `else()` branch for 64-bit Windows that includes new `cmake/x64-deps.cmake`. It should:
   - fetch min-dx8-sdk **headers only** (`FetchContent_Populate`, or `FetchContent_Declare(... SOURCE_SUBDIR none)`, so its CMakeLists with the x86 libs and `/SAFESEH:NO` does not run). Define `add_library(d3d8lib INTERFACE)` with the include dir, `BUILD_WITH_D3D8`, `dinput8`, `dxguid` (Windows SDK x64), `legacy_stdio_definitions` and the new `d3dx8compat`;
   - fetch the miles and bink stubs **headers only**, and define `milesstub`/`binkstub` as INTERFACE targets that only add include folders (some files include `mss.h`/`bink.h` only for types: MilesAudioManager.h, BinkVideoPlayer.h, WWVegas). Add `RTS_HAS_MILES=0`/`RTS_HAS_BINK=0` definitions so the factories pick OpenAL/FFmpeg.
2. **GeneralsMD/Code/Main/CMakeLists.txt:12-28**: replace the bare names `d3d8 d3dx8 dxguid` with `d3d8lib` (it carries them per architecture). On x64 drop `binkstub`/`milesstub`. Lines 122-130: skip the discord-rpc copy on x64 or OFFLINE.
3. **Core/GameEngineDevice/CMakeLists.txt:221-249**: on x64 leave MilesAudioDevice and VideoDevice/Bink sources out of the target, add the new OpenAL audio device sources, and require `RTS_BUILD_OPTION_FFMPEG`. `find_package(FFMPEG REQUIRED)` (:237) uses vcpkg's FindFFMPEG wrapper. With dynamic FFmpeg, vcpkg's applocal step (`VCPKG_APPLOCAL_DEPS`, on by default in vcpkg.cmake) copies avcodec-*.dll and the rest next to the exe after each link.
4. **vcpkg.json**: add `openal-soft` with `"platform": "x64"`. ffmpeg is already listed for every platform; keep its default features, which are LGPL. Add a check (for example in the x64 build script) that the vcpkg status has no `Feature: gpl` for ffmpeg.
5. **New overlay triplet** `x64-windows-static-md.cmake`, for both triplets/ in the repo and root:tools/triplets (build-go.bat copies root:tools/triplets/*.cmake to %ZHR%\triplets):
   ```cmake
   set(VCPKG_TARGET_ARCHITECTURE x64)
   set(VCPKG_CRT_LINKAGE dynamic)
   set(VCPKG_LIBRARY_LINKAGE static)
   set(VCPKG_C_FLAGS "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR")
   set(VCPKG_CXX_FLAGS "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR")
   set(VCPKG_DISABLE_COMPILER_TRACKING ON)
   if(PORT STREQUAL "gamenetworkingsockets")
       set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DProtobuf_USE_STATIC_LIBS=ON)
   endif()
   # LGPL libraries are linked dynamically (DLLs next to the exe, replaceable by the user)
   if(PORT MATCHES "^(ffmpeg|openal-soft)$")
       set(VCPKG_LIBRARY_LINKAGE dynamic)
   endif()
   set(VCPKG_PLATFORM_TOOLSET_VERSION 14.51)
   ```
6. **New root script** (proposal; another agent owns the root repo, so this run does not commit it) `root:tools/build-go-x64.bat`, a copy of build-go.bat with: `vcvarsall.bat x64 -vcvars_ver=14.52`; `cmake --preset win64-vcpkg "-DVCPKG_OVERLAY_TRIPLETS=%ZHR%\triplets" "-DVCPKG_INSTALLED_DIR=%ZHR%\installed\%NAME%-x64"` (finding 7); the existence test on `build\win64-vcpkg\build.ninja`; `cmake --build build\win64-vcpkg --config Release --target z_generals`. Leave build-go.bat and build.bat alone.
7. **Source changes needed only so x64 compiles and links** (all non-frozen; the logic-side ones are in the inventory and the other audits): the inline asm in inventory section 2c (Except.cpp:1336, debug_debug.cpp:310,438,712, debug_stack.cpp:368, StackDump.cpp:73,333), the GetProcAddress truncation in section 6 below, VCRuntimeCheck (section 7), the d3dx8compat library (finding 4), the float CRT redirect (finding 1), and the frozen proposals for wwmath.h and setFPMode (inventory 2a/2b).

## 4. The exact CMake presets to add (CMakePresets.json)

Configure preset, after `win32-vcpkg-pgo-use` (around line 202):
```json
{
    "name": "win64-vcpkg",
    "inherits": "default-vcpkg",
    "hidden": false,
    "displayName": "Windows 64bit VCPKG Release (0 Hour Remastered x64)",
    "architecture": {
        "value": "x64",
        "strategy": "external"
    },
    "cacheVariables": {
        "VCPKG_TARGET_TRIPLET": "x64-windows-static-md",
        "VCPKG_INSTALL_OPTIONS": "--x-buildtrees-root=$env{LOCALAPPDATA}/vcpkg/bt64",
        "RTS_FLAGS": "/W3",
        "RTS_BUILD_OUTPUT_SUFFIX": "64",
        "RTS_INSTALL_PREFIX_ZEROHOUR": "${sourceDir}/build/${presetName}/install",
        "RTS_BUILD_OPTION_FFMPEG": "ON",
        "RTS_BUILD_ZEROHOUR": "ON",
        "RTS_BUILD_GENERALS": "OFF",
        "RTS_BUILD_CORE_TOOLS": "OFF",
        "RTS_BUILD_ZEROHOUR_TOOLS": "OFF",
        "RTS_BUILD_CORE_EXTRAS": "OFF",
        "RTS_BUILD_ZEROHOUR_EXTRAS": "OFF"
    },
    "vendor": {
        "jetbrains.com/clion": {
            "toolchain": "Visual Studio"
        }
    }
},
{
    "name": "win64-vcpkg-debug",
    "inherits": "win64-vcpkg",
    "displayName": "Windows 64bit VCPKG Debug (0 Hour Remastered x64)",
    "cacheVariables": {
        "RTS_BUILD_OPTION_DEBUG": "ON"
    }
}
```
Build presets (after the `win32-vcpkg-debug` build preset, around line 315):
```json
{ "name": "win64-vcpkg", "configurePreset": "win64-vcpkg", "displayName": "Build Windows 64bit VCPKG Release", "description": "Build Windows 64bit VCPKG Release", "configuration": "Release" },
{ "name": "win64-vcpkg-debug", "configurePreset": "win64-vcpkg-debug", "displayName": "Build Windows 64bit VCPKG Debug", "description": "Build Windows 64bit VCPKG Debug", "configuration": "Debug" }
```
Workflow preset (after `win32-vcpkg`, around line 480):
```json
{ "name": "win64-vcpkg", "steps": [ { "type": "configure", "name": "win64-vcpkg" }, { "type": "build", "name": "win64-vcpkg" } ] }
```
What this gives:
- Build folder `build/win64-vcpkg` (from `default-vcpkg`'s `binaryDir: ${sourceDir}/build/${presetName}`), separate from `build/win32-vcpkg`.
- Exe `build/win64-vcpkg/GeneralsMD/Release/0HourRemastered64.exe` (Main/CMakeLists.txt:5 appends `RTS_BUILD_OUTPUT_SUFFIX`), so it never overwrites `0HourRemastered.exe`. The tools' quiet-PC checks (`Get-Process -Name '0HourRemastered*'`) also see it.
- Separate vcpkg buildtrees (`bt64`), so an x86 and an x64 vcpkg build of the same port cannot share a source folder at the same time.
- The install prefix is inside the build folder (finding 6), and the registry is not read.
- `"strategy": "external"` with `x64` means the caller must start CMake in an x64 vcvars environment (like win32-vcpkg needs x64_x86); the script does that.

## 5. D3D8on11 shim (Core/Libraries/Source/D3D8on11, 20 .cpp, ~31,400 lines)

- **x64 syntax check passed:** all 20 translation units compile in the x64 front end (`cl /Zs /std:c++20 /W3 /w14311 /w14302 /w14312 /w14826`, x64 MSVC 14.52, with go-src's generated shader headers and the DX8 headers). There were **0 errors and 0 pointer-truncation, pointer-extension or size_t warnings** (C4311, C4302, C4312, C4826, C4267). The only warnings are 16 harmless C4996 "unsafe CRT" warnings (fopen/strcpy/strncat/sscanf/_controlfp), which the game targets silence with `_CRT_SECURE_NO_WARNINGS` (but d3d8on11 does not link core_config). Logs: `X64\shimcheck\x64_*.txt`.
- **Handles are counters, not pointers:** vertex shader handles are `(m_nextVertexShader++ << 1) | 1` (d3d8on11_device.cpp:2375), pixel shader handles `m_nextPixelShader++` (:2517), state-block tokens `m_nextStateBlock++` (:2206). They are kept in `std::map<DWORD,...>`. D3D8's DWORD handle API is therefore safe on x64 as it is.
- **COM vtables:** the shim's objects derive from the D3D8 interfaces in `d3d8.h` (STDMETHOD = `__stdcall`, which x64 ignores). The game and the shim are compiled from the same header into the same exe, so the vtable layouts agree automatically. Nothing is shared across a process or DLL boundary, except d3d11.dll/dxgi.dll, which are loaded with GetProcAddress (d3d8on11_d3d.cpp:234,468,550) through function-pointer types from the Windows SDK, so they are correct on x64.
- **Extension interface** (D3D8on11Ext.h, version 14): `IRemasterD3D11Ext` is a pure-virtual class returned by QueryInterface. Every settings struct starts with `UINT size` and is checked against `sizeof` on both sides (d3d8on11_ext.cpp:163,177, d3d8on11_hdr.cpp:122, d3d8on11_depth.cpp:107). On x64 the structs holding `ID3D11ShaderResourceView*` (RemasterSceneDepth, RemasterWorldInfo) get bigger and have padding, but both sides are compiled together, so the size checks still pass. Nothing is saved to disk or sent over the network. `RemasterPostSettings` is compared with `memcmp` (d3d8on11_ext.cpp:184); its fields are UINT/float with no padding, so that is safe. No change is needed. If the struct layout is ever shared with an outside tool, add `static_assert`s.
- **FP state trace:** d3d8on11_trace.cpp:81-89 already has an x64 branch (MXCSR only).
- **Generated shaders:** fxc runs at build time (CMakeLists.txt:41-58) and produces byte arrays. They do not depend on the architecture.
- **d3d8proxy:** loads a real `d3d8.dll` by path (d3d8on11_proxy.cpp:398). On x64 only an x64 wrapper DLL could serve (finding 5). Treat it as a testing renderer for 32-bit only.
- **Selftest:** d3d8on11_selftest_draw.cpp:2853 uses D3DXAssembleShader. It needs the d3dx8compat assembler table (finding 4) or must skip that case on x64.

## 6. Pointer truncations found while auditing the build (not logic; for the pointer audit)

- Core/Libraries/Source/WWVegas/WWLib/Except.cpp:445,451 and :1169,1175: `unsigned long *fptr = (unsigned long*)&_SymCleanup; *fptr = (unsigned long)GetProcAddress(...)`. This walks a table of function pointers 4 bytes at a time. On x64 it would write half-pointers into 8-byte slots, and the crash handler would crash. Use `FARPROC*`/`void**`.
- Core/Libraries/Source/debug/debug_stack.cpp:92-96: `unsigned *funcptr = gDbg.funcPtr; *funcptr = (unsigned)GetProcAddress(...)`. The same problem; `gDbg.funcPtr` must become `FARPROC[]`/`uintptr_t[]`.
- GeneralsMD/Code/Main/WinMain.cpp:964: prints a pointer with `0x%08X`. Cosmetic; use `%p`. The `-remasterReserveLowMemory` testing aid (WinMain.cpp:898-982) could get an x64 mode that reserves the whole low 4 GB, so that any remaining 32-bit truncation fails at once.

## 7. Launcher, GO integration and the VC++ runtime check

- GeneralsMD/Code/Main/VCRuntimeCheck.cpp:47 (`https://aka.ms/vc14/vc_redist.x86.exe`), :175 (`GeneralsOnline_vc_redist.x86.exe`), :283 (message text "(x86)"): hard-coded for x86. On x64 this needs `vc_redist.x64.exe` under `#if defined(_M_X64)`. Otherwise an x64 machine without the x64 redistributable would download and install the x86 one and loop. (This downloads from Microsoft only after the user agrees in a dialog; nothing changes there.)
- The online, Steam, Sentry and Discord code is all compiled out by `RTS_REMASTER_OFFLINE` (GameEngine.cpp:535-538,866-869; WinMain.cpp:1069-1071; NextGenMP_defines.h:106). The x64 build needs no GO service DLLs. GO's 32-bit replays are files read by the game; no GO integration code is involved.
- The ARM check at Core/GameEngine/Source/GameNetwork/GameSpy/MainMenuUtils.cpp:854 does not matter for x64.
- The exe manifest declares `processorArchitecture="*"` (GeneralsMD/Code/Main/app.manifest:16), which is fine for x64.
- Launchers: root:`Play Remastered*.bat` all start `GameData\0HourRemastered.exe`. Add a separate `Play Remastered (x64).bat` that starts `GameData\0HourRemastered64.exe` (no `-renderer dx8`/`dgvoodoo` variants for x64, see finding 5).

## 8. Packaging and coexistence of the 32-bit and x64 builds

- No installer exists. "Packaging" is root:build.bat, which copies the one exe into GameData. EA data is never redistributed (PLAN.md:468).
- **Build folders:** `build/win32-vcpkg` and `build/win64-vcpkg`. **Exes:** `0HourRemastered.exe` and `0HourRemastered64.exe`. **vcpkg trees:** `installed\remaster` and `installed\remaster-x64`. **Buildtrees:** `vcpkg/bt` and `vcpkg/bt64`.
- **DLL clash in GameData:** the x64 exe will run from GameData too, because the portable layout keeps data next to the exe (config-build.cmake:18-19). GameData holds 32-bit DLLs (mss32, binkw32, Miles providers, possibly discord-rpc). Once the x64 exe no longer imports them, they cannot hurt it. But the new x64 DLLs (avcodec-*.dll, avformat, avutil, swresample, swscale, OpenAL32.dll; OpenAL Soft keeps the name OpenAL32.dll even on x64) must not share a folder with any future 32-bit copies. Proposal: put the x64 DLLs in `GameData\x64\`. Delay-load them (`/DELAYLOAD`) and call `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` + `AddDllDirectory(<exe dir>\x64)` at the very start of WinMain (both work on Windows 8+). The licence texts for FFmpeg and OpenAL Soft (LGPL) go next to them, and THIRD_PARTY.md gets an entry.
- **UserData is shared** (Options.ini, saves, replays). That is what the acceptance test "saves load" needs. Options.ini keys that make no sense on x64 (`RemasterRenderer = DX8/DGVOODOO`, `RemasterD3D8Library`) must fall back to DX11 with a log line, not fail.
- **Root tools:** most scripts take `-Exe` (capture-batch.ps1:60, capture-frames.ps1:8, capture-screens.ps1:5, d3d8on11-selftest.ps1:3, frame-rate.ps1:10, fullscreen-mode-test.ps1:9, parity-check.ps1:7, perf-campaign.ps1:6, perf-run.ps1:8, renderer-fallback-test.ps1:7, trace-maps.ps1:7, run-autotest.ps1:26), so `-Exe 0HourRemastered64.exe` works. Hard-coded to `0HourRemastered.exe`: game-ui.ps1:41, gamma-test.ps1:67, trace-replays.ps1:37 (add `-Exe`). mem-high.ps1 walks only the first 4 GB (`while (addr < 0x100000000UL)`, mem-high.ps1:41) and describes a 32-bit process. It needs an x64 mode that walks up to 0x7FFFFFFFFFFF. renderer-fallback-test.ps1:53 starts the SysWOW64 (32-bit) PowerShell to see the 32-bit modules; for x64 it must use the 64-bit one.
- **WorldBuilder and the other tools** (GeneralsMD/Code/Tools/*): not built by us (build-go.bat:22 turns tools off). WorldBuilder needs MFC. MFC is installed only for toolset 14.51 (`atlmfc\lib\x86` and `x64`), not for 14.52, which build-go.bat uses. WorldBuilder also links d3d8lib and renders through the same DX8 wrapper, so it would need D3D8on11 on x64. Recommendation: leave WorldBuilder and the MFC tools 32-bit. They do not load the game exe or its DLLs; they are separate exes linking the same static libraries. ScriptEngine's debug DLLs are optional (section 2).

## 9. Frozen paths

This audit needs no change to a frozen path beyond what the inventory already lists (wwmath.h, GameLogic.cpp setFPMode). The float CRT redirect (finding 1) is meant to go in a new non-frozen file and changes no call site. If the user would rather edit the frozen WWMath headers instead (for example `WWMath::Sin` calling `(float)sin(double)`), that needs a frozen proposal and their OK.

## 10. Estimate (build side only; not the OpenAL/FFmpeg players, the x87 asm ports or the pointer audit)

Presets, triplet and x64 build script: 2 h. x64 dependency block (headers-only DX8/Miles/Bink, d3d8lib for x64, source gating): 4 h. d3dx8compat (math, texture create/load/filter matching D3DX, assembled-shader table, error strings): 10-14 h including image-diff checks. Float CRT redirect plus the exhaustive equivalence test: 4 h. VCRuntimeCheck, discord copy, install prefix, Except/debug_stack pointer tables: 2 h. DLL subfolder, delay-load and launcher: 2 h. Root tools (`-Exe` on 3 scripts, mem-high x64, fallback test): 2 h. Total about 26-30 h.
