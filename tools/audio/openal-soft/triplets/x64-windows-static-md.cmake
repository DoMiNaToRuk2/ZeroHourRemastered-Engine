# 0 Hour Remastered: copy of go-src branch x64 triplets/x64-windows-static-md.cmake, for tools/audio/openal-soft only.
# Static libraries with the dynamic CRT (/MD), matching CMAKE_MSVC_RUNTIME_LIBRARY.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

# The LGPL media libraries replacing the 32-bit-only Miles and Bink on x64 are linked as DLLs.
if(PORT STREQUAL "ffmpeg" OR PORT STREQUAL "openal-soft")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()

# Match the engine's _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR: std::mutex built with the
# constexpr constructor (VS 2022 17.10+) crashes in mtx_do_lock on older msvcp140.dll.
set(VCPKG_C_FLAGS "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR")
set(VCPKG_CXX_FLAGS "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR")

# Exclude compiler version from ABI hash so that weekly GitHub runner image
# updates don't invalidate the binary cache. Minor MSVC version bumps do not
# cause ABI incompatibilities for this project.
set(VCPKG_DISABLE_COMPILER_TRACKING ON)

# The gamenetworkingsockets port does not forward static linkage to its
# protobuf lookup, so it would otherwise compile with PROTOBUF_USE_DLLS.
if(PORT STREQUAL "gamenetworkingsockets")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DProtobuf_USE_STATIC_LIBS=ON)
endif()

# 0 Hour Remastered (OpenAL back end): the same toolset as the x86 triplet (OpenAL Soft 1.25.2 does not compile with
# MSVC 14.52's STL: alc.cpp:1784 takes the address of std::unique_ptr::operator*, now a template).
set(VCPKG_PLATFORM_TOOLSET_VERSION 14.51)
