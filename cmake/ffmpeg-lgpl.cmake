# 0 Hour Remastered (Phase 5 chunk 4): FFmpeg may only ship as LGPL DLLs.
# Stops the configure step if the vcpkg FFmpeg in use was built with a GPL or nonfree feature, or as static
# libraries (static LGPL linking would need the game's object files to be shipped for relinking).
# The game also checks the licence strings of the loaded DLLs at run time (FFmpegVideoPlayer::librariesAreLGPL).

function(rts_check_ffmpeg_lgpl)
    if(NOT DEFINED VCPKG_INSTALLED_DIR OR NOT DEFINED VCPKG_TARGET_TRIPLET)
        message(WARNING "FFmpeg does not come from vcpkg: make sure it is an LGPL build (no --enable-gpl / --enable-nonfree) linked as DLLs.")
        return()
    endif()

    set(status_file "${VCPKG_INSTALLED_DIR}/vcpkg/status")
    if(EXISTS "${status_file}")
        file(READ "${status_file}" status_text)
        foreach(feature gpl nonfree)
            string(REGEX MATCH "Package: ffmpeg\nFeature: ${feature}\nArchitecture: ${VCPKG_TARGET_TRIPLET}\n([^\n]+\n)*Status: install ok installed" hit "${status_text}")
            if(hit)
                message(FATAL_ERROR "The vcpkg FFmpeg for ${VCPKG_TARGET_TRIPLET} has the '${feature}' feature. Only LGPL FFmpeg may be used (see vcpkg.json, feature ffmpeg).")
            endif()
        endforeach()
    endif()

    file(GLOB avcodec_dlls "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/avcodec-*.dll")
    if(WIN32 AND NOT avcodec_dlls)
        message(FATAL_ERROR "FFmpeg for ${VCPKG_TARGET_TRIPLET} is not built as DLLs. Use a triplet that links ffmpeg dynamically: x86-windows-static-md-ffmpeg (preset win32-vcpkg-ffmpeg) or x64-windows-static-md (preset win64-vcpkg).")
    endif()
endfunction()

# 0 Hour Remastered: the FFmpeg DLLs the game links (file names for /DELAYLOAD, full paths for copying next to the
# exe). Empty when FFmpeg does not come from vcpkg.
function(rts_ffmpeg_dll_names out_names out_paths)
    set(names "")
    set(paths "")
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        foreach(lib avcodec avformat avutil swresample swscale)
            file(GLOB dll "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/${lib}-*.dll")
            if(dll)
                list(GET dll 0 dll)
                get_filename_component(name "${dll}" NAME)
                list(APPEND names "${name}")
                list(APPEND paths "${dll}")
            endif()
        endforeach()
    endif()
    set(${out_names} "${names}" PARENT_SCOPE)
    set(${out_paths} "${paths}" PARENT_SCOPE)
endfunction()
