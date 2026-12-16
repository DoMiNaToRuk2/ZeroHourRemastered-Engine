# 0 Hour Remastered (x64 prep): x64 copy of x86-windows-static-md.cmake for the win64-vcpkg preset.
# Static libraries with the dynamic CRT (/MD), matching CMAKE_MSVC_RUNTIME_LIBRARY.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

# The LGPL media libraries replacing the 32-bit-only Miles and Bink on x64 are linked as DLLs.
# ffmpeg: the stock vcpkg port (preset win64-vcpkg puts $VCPKG_ROOT/ports/ffmpeg first in VCPKG_OVERLAY_PORTS); GO's
# trimmed overlay port in GenOnline/cmake/ports stops on dynamic linkage, so GO's own x64 preset (win64-vcpkg-bgfx-sdl3,
# modern media, static FFmpeg) does not build with this triplet. openal-soft: GO's overlay port, which builds a DLL too.
if(PORT STREQUAL "ffmpeg" OR PORT STREQUAL "openal-soft")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()

# Match the engine's _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR: std::mutex built with the
# constexpr constructor (VS 2022 17.10+) crashes in mtx_do_lock on older msvcp140.dll.
set(VCPKG_C_FLAGS "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR")
set(VCPKG_CXX_FLAGS "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR")

# 0 Hour Remastered: keep the builder's folder names (user name) out of the libraries linked into the game exe.
# /d1trimfile cuts a folder off the start of __FILE__ (asserts and error texts in GameNetworkingSockets, protobuf,
# abseil, curl, OpenSSL, ...), so "<buildtrees>/curl/src/.../openssl.c" is stored as "\curl\src\...\openssl.c".
# Trimmed: the vcpkg build-tree root (bt, bt64), the packages root and the installed root that the port builds read
# headers from, then the user profile as a catch-all. MSVC matches either slash kind, case-insensitively. A folder
# with a space is skipped (the flag would be split). Only file-name strings change, no code. FFmpeg and OpenAL Soft
# are left as they were: they are DLLs, and the shipped ones come from tools\media-dlls. OpenSSL gets the flags
# through the _CL_ variable that cl.exe reads, so its "compiler:" text (built from its CFLAGS) stays as it was.
set(ZHR_TRIM_FLAGS "")
set(zhr_trim_dirs "")
if(DEFINED CURRENT_BUILDTREES_DIR)
    get_filename_component(zhr_trim_dir "${CURRENT_BUILDTREES_DIR}" DIRECTORY)
    list(APPEND zhr_trim_dirs "${zhr_trim_dir}")
endif()
if(DEFINED CURRENT_PACKAGES_DIR)
    get_filename_component(zhr_trim_dir "${CURRENT_PACKAGES_DIR}" DIRECTORY)
    list(APPEND zhr_trim_dirs "${zhr_trim_dir}")
endif()
if(DEFINED _VCPKG_INSTALLED_DIR)
    list(APPEND zhr_trim_dirs "${_VCPKG_INSTALLED_DIR}")
endif()
if(DEFINED ENV{USERPROFILE})
    list(APPEND zhr_trim_dirs "$ENV{USERPROFILE}")
endif()
foreach(zhr_trim_dir IN LISTS zhr_trim_dirs)
    file(TO_CMAKE_PATH "${zhr_trim_dir}" zhr_trim_dir)
    if(NOT zhr_trim_dir STREQUAL "" AND NOT zhr_trim_dir MATCHES " ")
        string(APPEND ZHR_TRIM_FLAGS " /d1trimfile:${zhr_trim_dir}")
    endif()
endforeach()
if(PORT STREQUAL "openssl")
    set(ENV{_CL_} "${ZHR_TRIM_FLAGS}")
elseif(NOT PORT STREQUAL "ffmpeg" AND NOT PORT STREQUAL "openal-soft")
    string(APPEND VCPKG_C_FLAGS "${ZHR_TRIM_FLAGS}")
    string(APPEND VCPKG_CXX_FLAGS "${ZHR_TRIM_FLAGS}")
endif()

# Exclude compiler version from ABI hash so that weekly GitHub runner image
# updates don't invalidate the binary cache. Minor MSVC version bumps do not
# cause ABI incompatibilities for this project.
set(VCPKG_DISABLE_COMPILER_TRACKING ON)

# 0 Hour Remastered: GO's triplet pins the v143 toolset 14.44 here; ours keeps building every port with MSVC 14.51
# (the same toolset as the 32-bit triplet in root tools/triplets; the game links with 14.51 or newer, see below).

# The pinned curl port exposes SSPI but leaves NTLM disabled without this option.
if(PORT STREQUAL "curl")
    list(APPEND VCPKG_CMAKE_CONFIGURE_OPTIONS "-DCURL_ENABLE_NTLM=ON")
endif()

# The gamenetworkingsockets port does not forward static linkage to its
# protobuf lookup, so it would otherwise compile with PROTOBUF_USE_DLLS.
if(PORT STREQUAL "gamenetworkingsockets")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DProtobuf_USE_STATIC_LIBS=ON)
endif()

# 0 Hour Remastered: build deps with the same MSVC toolset as the 32-bit triplet (root tools/triplets).
set(VCPKG_PLATFORM_TOOLSET_VERSION 14.51)

# The x64 game is built Release only (an x64 Debug build stops on the frozen setFPMode, X64_PLAN.md
# section 3), so the libraries are built once, in release, which halves the dependency build time.
set(VCPKG_BUILD_TYPE release)
