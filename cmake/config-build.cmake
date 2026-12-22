# Do we want to build extra SDK stuff or just the game binary?
option(RTS_BUILD_CORE_TOOLS "Build core tools" ON)
option(RTS_BUILD_CORE_EXTRAS "Build core extra tools/tests" OFF)
option(RTS_BUILD_ZEROHOUR "Build Zero Hour code." ON)
option(RTS_BUILD_GENERALS "Build Generals code." ON)
option(RTS_BUILD_OPTION_DEBUG "Build code with the \"Debug\" configuration." OFF)
option(RTS_BUILD_OPTION_ASAN "Build code with Address Sanitizer." OFF)
option(RTS_BUILD_OPTION_VC6_FULL_DEBUG "Build VC6 with full debug info." OFF)
cmake_dependent_option(RTS_BUILD_OPTION_TESTS "Build the unit tests." OFF "NOT IS_VS6_BUILD" OFF)
cmake_dependent_option(RTS_BUILD_OPTION_BENCHMARKS "Build the benchmarks." OFF "NOT IS_VS6_BUILD" OFF)
# GenOnline @feature bobtista 15/12/2026 The rendering tests need a GPU device, so they build only on request.
cmake_dependent_option(GGC_BUILD_RENDERING_TESTS "Build the rendering unit tests. They create a render device." OFF "RTS_BUILD_OPTION_TESTS" OFF)
option(SAGE_USE_SDL3 "Use SDL3 for Zero Hour windowing and input. Requires GGC_RENDER_BACKEND=bgfx." OFF)
# 0 Hour Remastered (Phase 5 chunk 3): the OpenAL Soft audio back end, built in but only used when Options.ini has
# "RemasterAudio = OpenAL" (Miles stays the default). Needs the vcpkg feature "openal" (the root CMakeLists adds it);
# MP3 music and speech need RTS_BUILD_OPTION_FFMPEG too. OFF, so the shipped build is unchanged.
option(RTS_BUILD_OPTION_OPENAL "Zero Hour Remastered: OpenAL Soft audio back end (chosen in Options.ini)" OFF)
# 0 Hour Remastered (Phase 5 chunk 5): where the LGPL media DLLs (OpenAL32.dll, FFmpeg) go next to the exe. The 64-bit
# build puts them in an "x64" subfolder so they never clash with 32-bit DLLs of the same name in the shared GameData
# folder (the game loads them from there: OpenALMilesShim, FFmpeg delay-load hook). 32-bit keeps them next to the exe.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(RTS_MEDIA_DLL_DIR "x64")
else()
    set(RTS_MEDIA_DLL_DIR ".")
endif()
# Where OpenAL Soft comes from: a prefix with include/AL, bin/OpenAL32.dll and share/ (made by
# tools/audio/openal-soft/build-openal-soft.bat, which links it as a DLL). Empty: the vcpkg manifest feature "openal" in
# VCPKG_INSTALLED_DIR, which needs a triplet that links openal-soft dynamically (the x64 one does; the shipped x86
# triplet does not, and changing it would change every package's ABI hash, so 32-bit builds use this path).
set(RTS_OPENAL_SOFT_DIR "" CACHE PATH "Zero Hour Remastered: OpenAL Soft prefix (include, bin, share); empty = vcpkg manifest feature")

# 0 Hour Remastered options (client/platform only - never gameplay).
# PORTABLE: data next to the exe (Zero Hour) + ZH_Generals subfolder (Generals base data), user data in
#           <exe folder>\UserData, no registry writes. Keeps the game fully separate from any retail/GO install.
# OFFLINE:  no Generals Online services: no Sentry crash upload, no Steam app loading, no online lobby/login/updater.
option(RTS_BUILD_OPTION_REMASTER_PORTABLE "Zero Hour Remastered portable mode." ON)
option(RTS_BUILD_OPTION_REMASTER_OFFLINE "Zero Hour Remastered: compile out Generals Online online services." ON)
if(RTS_BUILD_OPTION_REMASTER_PORTABLE)
    add_compile_definitions(RTS_REMASTER_PORTABLE=1)
endif()
if(RTS_BUILD_OPTION_REMASTER_OFFLINE)
    add_compile_definitions(RTS_REMASTER_OFFLINE=1)
endif()
# D3D11: builds the D3D8on11 library (Core/Libraries/Source/D3D8on11) into the game, so the opt-in renderers
#        -renderer d3d8proxy / d3d11native exist. The default renderer stays System32's d3d8.dll either way.
option(RTS_BUILD_OPTION_REMASTER_D3D11 "Zero Hour Remastered: build the opt-in D3D8on11 renderer library." ON)

if(NOT RTS_BUILD_ZEROHOUR AND NOT RTS_BUILD_GENERALS)
    set(RTS_BUILD_ZEROHOUR TRUE)
    message("You must select one project to build, building Zero Hour by default.")
endif()

add_feature_info(CoreTools RTS_BUILD_CORE_TOOLS "Build Core Mod Tools")
add_feature_info(CoreExtras RTS_BUILD_CORE_EXTRAS "Build Core Extra Tools/Tests")
add_feature_info(ZeroHourStuff RTS_BUILD_ZEROHOUR "Build Zero Hour code")
add_feature_info(GeneralsStuff RTS_BUILD_GENERALS "Build Generals code")
add_feature_info(DebugBuild RTS_BUILD_OPTION_DEBUG "Building as a \"Debug\" build")
add_feature_info(AddressSanitizer RTS_BUILD_OPTION_ASAN "Building with address sanitizer")
include(${CMAKE_SOURCE_DIR}/GenOnline/cmake/config-build.cmake)

# 0 Hour Remastered x64 (Phase 5): state the floating-point model explicitly. /fp:precise is MSVC's default,
# so this is a guard: the logic must never be built with /fp:fast or /fp:contract (fused multiply-adds would
# change results against the 32-bit build and Generals Online).
if(MSVC AND NOT IS_VS6_BUILD AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_compile_options(core_config INTERFACE /fp:precise)
endif()

add_feature_info(Vc6FullDebug RTS_BUILD_OPTION_VC6_FULL_DEBUG "Building VC6 with full debug info")
add_feature_info(FFmpegSupport RTS_BUILD_OPTION_FFMPEG "Building with FFmpeg support")
add_feature_info(OpenALSupport RTS_BUILD_OPTION_OPENAL "Building with the OpenAL Soft audio back end")
add_feature_info(Tests RTS_BUILD_OPTION_TESTS "Building the unit tests")
add_feature_info(RenderingTests GGC_BUILD_RENDERING_TESTS "Building the rendering unit tests")
add_feature_info(Benchmarks RTS_BUILD_OPTION_BENCHMARKS "Building the benchmarks")
add_feature_info(SDL3Windowing SAGE_USE_SDL3 "Using SDL3 for Zero Hour windowing and input")

set(RTS_BUILD_OUTPUT_SUFFIX "" CACHE STRING "Suffix appended to output names of installable targets")

if(RTS_BUILD_ZEROHOUR)
    option(RTS_BUILD_ZEROHOUR_TOOLS "Build tools for Zero Hour" ON)
    option(RTS_BUILD_ZEROHOUR_EXTRAS "Build extra tools/tests for Zero Hour" OFF)
    option(RTS_BUILD_ZEROHOUR_DOCS "Build documentation for Zero Hour" OFF)

    add_feature_info(ZeroHourTools RTS_BUILD_ZEROHOUR_TOOLS "Build Zero Hour Mod Tools")
    add_feature_info(ZeroHourExtras RTS_BUILD_ZEROHOUR_EXTRAS "Build Zero Hour Extra Tools/Tests")
    add_feature_info(ZeroHourDocs RTS_BUILD_ZEROHOUR_DOCS "Build Zero Hour Documentation")
endif()

if(RTS_BUILD_GENERALS)
    option(RTS_BUILD_GENERALS_TOOLS "Build tools for Generals" ON)
    option(RTS_BUILD_GENERALS_EXTRAS "Build extra tools/tests for Generals" OFF)
    option(RTS_BUILD_GENERALS_DOCS "Build documentation for Generals" OFF)

    add_feature_info(GeneralsTools RTS_BUILD_GENERALS_TOOLS "Build Generals Mod Tools")
    add_feature_info(GeneralsExtras RTS_BUILD_GENERALS_EXTRAS "Build Generals Extra Tools/Tests")
    add_feature_info(GeneralsDocs RTS_BUILD_GENERALS_DOCS "Build Generals Documentation")
endif()


if(NOT IS_VS6_BUILD)
    # Because we set CMAKE_CXX_STANDARD_REQUIRED and CMAKE_CXX_EXTENSIONS in the compilers.cmake this should be enforced.
    target_compile_features(deps_config INTERFACE cxx_std_20)
endif()

if(IS_VS6_BUILD AND RTS_BUILD_OPTION_VC6_FULL_DEBUG)
    target_compile_options(deps_config INTERFACE ${RTS_FLAGS} /Zi)
else()
    target_compile_options(deps_config INTERFACE ${RTS_FLAGS})
endif()

if(UNIX)
    target_compile_definitions(deps_config INTERFACE _UNIX)
endif()


# This disables a lot of warnings steering developers to use windows only functions/function names.
if(MSVC)
    target_compile_definitions(core_config INTERFACE _CRT_NONSTDC_NO_WARNINGS _CRT_SECURE_NO_WARNINGS $<$<CONFIG:DEBUG>:_DEBUG_CRT>)
endif()

if(SAGE_USE_SDL3)
    target_compile_definitions(core_config INTERFACE SAGE_USE_SDL3)
endif()

if(RTS_BUILD_OPTION_DEBUG)
    target_compile_definitions(core_config INTERFACE RTS_DEBUG WWDEBUG DEBUG)
else()
    target_compile_definitions(core_config INTERFACE RTS_RELEASE NDEBUG)
endif()
