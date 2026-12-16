cmake_minimum_required(VERSION 3.28)

# Use packagename_ROOT for FindPackage.
if(POLICY CMP0074)
    cmake_policy(SET CMP0074 NEW)
endif()

# Disable default MSVC setting CRT type so we can set it ourselves.
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

# Disable default MSVC warning level so we can set it ourselves.
if(POLICY CMP0092)
    cmake_policy(SET CMP0092 NEW)
endif()

# Allow specifying MSVC debug configurations.
#if(POLICY CMP0141)
#    cmake_policy(SET CMP0141 NEW)
#endif()

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/")

include(FeatureSummary)
include(CMakeDependentOption)

# We don't support in tree builds, so help people make the right choice.
if (CMAKE_BINARY_DIR STREQUAL CMAKE_SOURCE_DIR)
    message(FATAL_ERROR "Building in-source is not supported! Create a build dir and remove ${CMAKE_SOURCE_DIR}/CMakeCache.txt")
endif()

# Define VCPKG feature before the project block
# since they need to be initialized before the toolchain is
include(cmake/config-vcpkg.cmake)

# 0 Hour Remastered (Phase 5 chunks 3/4): our own FFmpeg video player / the OpenAL back end's MP3 decoder use the
# vcpkg.json feature "remaster-ffmpeg" (LGPL DLLs, stock vcpkg ffmpeg port: see the presets win64-vcpkg and
# win32-vcpkg-ffmpeg), and our OpenAL Soft back end the feature "openal" unless the build brings its own OpenAL Soft
# (RTS_OPENAL_SOFT_DIR, see tools/audio/openal-soft). GO's modern media (RTS_BUILD_OPTION_MODERN_MEDIA, feature
# "openal-audio", static trimmed overlay ports) is the other path; our presets turn it off. vcpkg reads
# VCPKG_MANIFEST_FEATURES at the first project() call; the options themselves are in cmake/config-build.cmake.
if(RTS_BUILD_OPTION_OPENAL OR (RTS_BUILD_OPTION_FFMPEG AND NOT RTS_BUILD_OPTION_MODERN_MEDIA))
    list(APPEND VCPKG_MANIFEST_FEATURES "remaster-ffmpeg")
endif()
if(RTS_BUILD_OPTION_OPENAL AND NOT RTS_OPENAL_SOFT_DIR)
    list(APPEND VCPKG_MANIFEST_FEATURES "openal")
endif()

# Top level project, doesn't really affect anything.
project(genzh LANGUAGES C CXX)

# This file handles extra settings wanted/needed for different compilers.
include(cmake/compilers.cmake)

# Debug symbol stripping for Release builds (MinGW)
include(cmake/debug_strip.cmake)

include(FetchContent)

# MinGW-w64 specific configuration
if(MINGW)
    include(cmake/mingw.cmake)
endif()

# Find/Add build dependencies and stubs shared by all projects
if(((WIN32 OR "${CMAKE_SYSTEM}" MATCHES "Windows") AND ${CMAKE_SIZEOF_VOID_P} EQUAL 4) OR GGC_RENDER_BACKEND STREQUAL "bgfx")
    include(cmake/dx8.cmake)
elseif(WIN32 AND MSVC AND ${CMAKE_SIZEOF_VOID_P} EQUAL 8)
    # 0 Hour Remastered x64 (Phase 5): headers-only stubs plus our own x64 replacements.
    include(cmake/x64-deps.cmake)
endif()

if (IS_VS6_BUILD)
    include(cmake/stlport.cmake)
else()
    add_library(stlport INTERFACE)
endif()

include(cmake/config.cmake)
include(cmake/fileinfo.cmake)
include(cmake/icu.cmake)
include(cmake/gamespy.cmake)
if (IS_VS6_BUILD)
    add_library(gamemath INTERFACE)
else()
    include(cmake/gamemath.cmake)
endif()
include(cmake/lzhl.cmake)
include(cmake/stb.cmake)

if(RTS_BUILD_OPTION_PROFILE_TRACY)
    include(cmake/tracy.cmake)
else()
    add_library(core_profile_tracy INTERFACE)
endif()

# Must come after config.cmake, which sets IS_VS6_BUILD, and before Core, which selects the backend sources.
include(cmake/render-backend.cmake)

if(SAGE_USE_SDL3)
    include(cmake/sdl3.cmake)
endif()

if(RTS_BUILD_OPTION_TESTS)
    # Must come before the subdirectories that add tests.
    enable_testing()
    include(cmake/googletest.cmake)
endif()

if(RTS_BUILD_OPTION_BENCHMARKS)
    include(cmake/googlebenchmark.cmake)
endif()

add_subdirectory(Dependencies)

add_subdirectory(resources)

include(GenOnline/cmake/genonline.cmake)

add_subdirectory(Core)

# Add main build targets
if(RTS_BUILD_ZEROHOUR)
    add_subdirectory(GeneralsMD)
endif()

if(RTS_BUILD_GENERALS)
    add_subdirectory(Generals)
endif()

if(RTS_BUILD_OPTION_TESTS)
    add_subdirectory(Tests)
endif()

if(RTS_BUILD_OPTION_BENCHMARKS)
    add_subdirectory(Benchmarks)
endif()

feature_summary(WHAT ENABLED_FEATURES DESCRIPTION "Enabled features:")
feature_summary(WHAT DISABLED_FEATURES DESCRIPTION "Disabled features:")
