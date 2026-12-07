# 0 Hour Remastered (Phase 5 chunk 4): the 32-bit triplet for builds with the FFmpeg video player
# (preset win32-vcpkg-ffmpeg). Everything as x86-windows-static-md, except that FFmpeg (LGPL) is linked as DLLs.
# A separate triplet, so the normal 32-bit build's libraries keep their vcpkg hashes and are never rebuilt.
include("${CMAKE_CURRENT_LIST_DIR}/x86-windows-static-md.cmake")

if(PORT STREQUAL "ffmpeg")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()
