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
    if(NOT avcodec_dlls)
        message(FATAL_ERROR "FFmpeg for ${VCPKG_TARGET_TRIPLET} is not built as DLLs. Use a triplet that links ffmpeg dynamically: x86-windows-static-md-ffmpeg (preset win32-vcpkg-ffmpeg) or x64-windows-static-md (preset win64-vcpkg).")
    endif()
endfunction()
