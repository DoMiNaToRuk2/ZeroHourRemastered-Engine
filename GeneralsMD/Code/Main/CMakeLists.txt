add_executable(z_generals WIN32)

# Use a binary name that doesn't conflict with original game.
if(RTS_BUILD_OPTION_REMASTER_PORTABLE)
    set_target_properties(z_generals PROPERTIES OUTPUT_NAME "0HourRemastered${RTS_BUILD_OUTPUT_SUFFIX}")
elseif("${CMAKE_SYSTEM}" MATCHES "Windows")
    set_target_properties(z_generals PROPERTIES OUTPUT_NAME "GeneralsOnlineZH${RTS_BUILD_OUTPUT_SUFFIX}")
else()
    set_target_properties(z_generals PROPERTIES OUTPUT_NAME "GeneralsOnlineZH${RTS_BUILD_OUTPUT_SUFFIX}")
endif()

if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    # 0 Hour Remastered x64: there is no x64 d3d8.lib/d3dx8.lib; d3d8lib (cmake/x64-deps.cmake) carries the
    # DX8 headers, the Windows SDK's dinput8/dxguid and our d3dx8compat, and the Miles/Bink targets are
    # our own no-op x64 libraries (never mss32.dll/binkw32.dll).
    target_link_libraries(z_generals PRIVATE
        binkstub
        comctl32
        core_debug
        core_profile_legacy
        d3d8lib
        imm32
        milesstub
        vfw32
        winmm
        z_gameengine
        z_gameenginedevice
        zi_always
        zhr_x64_crt_float
    )
    # The no-op Miles/Bink functions are declared dllimport by their SDK headers; the linker binds those
    # imports to the static definitions (LNK4217/LNK4286 are the notes that it did so).
    target_link_options(z_generals PRIVATE "/IGNORE:4217,4286")
else()
target_link_libraries(z_generals PRIVATE
    binkstub
    comctl32
    core_debug
    core_profile_legacy
    d3d8
    d3dx8
    dinput8
    dxguid
    imm32
    milesstub
    vfw32
    winmm
    z_gameengine
    z_gameenginedevice
    zi_always
)
endif()

# TODO Originally referred to build host and user, replace with git info perhaps?
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/GeneratedVersion.h
"#pragma once

#define VERSION_LOCALBUILDNUM 0
#define VERSION_BUILDUSER \"\"
#define VERSION_BUILDLOC \"\"
"
)

# Based on original binary values for these variables.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/BuildVersion.h
"#pragma once

#define VERSION_MAJOR 1
#define VERSION_MINOR 4
#define VERSION_BUILDNUM 601
"
)

if(MSVC)
    target_link_options(z_generals PRIVATE "/NODEFAULTLIB:libci.lib")
endif()

# 0 Hour Remastered: large address aware, so the 32-bit game gets 4 GB of address space on 64-bit Windows
# instead of 2 GB (room for HD textures). Only the game exe; the pointer audit is in the project's tests\README.md.
# Test with -remasterReserveLowMemory <MB> (WinMain.cpp), which pushes later allocations above 2 GB.
if(RTS_BUILD_OPTION_REMASTER_PORTABLE AND MSVC)
    target_link_options(z_generals PRIVATE "/LARGEADDRESSAWARE")
endif()

target_include_directories(z_generals PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
)

target_sources(z_generals PRIVATE
    VCRuntimeCheck.cpp
    WinMain.cpp
    WinMain.h
)

# Stamp the file version of the runtime this toolset ships, the minimum VCRuntimeCheck.cpp accepts
if(MSVC AND NOT IS_VS6_BUILD)
    # cl.exe lives in VC/Tools/MSVC/<ver>/bin/Host<arch>/<arch>
    get_filename_component(_go_vc_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_go_vc_dir "${_go_vc_dir}/../../../../../.." ABSOLUTE)
    set(_go_redist_version_file "${_go_vc_dir}/Auxiliary/Build/Microsoft.VCRedistVersion.default.txt")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_go_redist_arch x64)
    else()
        set(_go_redist_arch x86)
    endif()

    set(_go_msvcp "")
    if(EXISTS "${_go_redist_version_file}")
        file(STRINGS "${_go_redist_version_file}" _go_redist_dir_version LIMIT_COUNT 1)
        string(STRIP "${_go_redist_dir_version}" _go_redist_dir_version)
        file(GLOB _go_msvcp "${_go_vc_dir}/Redist/MSVC/${_go_redist_dir_version}/${_go_redist_arch}/Microsoft.VC*.CRT/msvcp140.dll")
    endif()

    set(_go_msvcp_version "")
    if(_go_msvcp)
        list(GET _go_msvcp 0 _go_msvcp)
        execute_process(
            COMMAND powershell -NoProfile -NonInteractive -Command "(Get-Item -LiteralPath '${_go_msvcp}').VersionInfo.FileVersion"
            OUTPUT_VARIABLE _go_msvcp_version
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    endif()

    if(_go_msvcp_version MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
        message(STATUS "VC++ runtime check requires ${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3} or newer")
        set_source_files_properties(VCRuntimeCheck.cpp PROPERTIES COMPILE_DEFINITIONS
            "GO_VCREDIST_MAJOR=${CMAKE_MATCH_1};GO_VCREDIST_MINOR=${CMAKE_MATCH_2};GO_VCREDIST_BUILD=${CMAKE_MATCH_3}")
    else()
        message(WARNING "Could not read the toolset's msvcp140.dll version, the VC++ runtime check falls back to the compiler version")
    endif()

    # New STL features live in satellite DLLs older redistributables lack, and a missing import stops the
    # loader before any game code runs. Delay-load them so VCRuntimeCheck.cpp can detect and install instead.
    # LNK4199 is the harmless "no imports found" warning for satellites the exe doesn't use (yet).
    target_link_options(z_generals PRIVATE
        "/DELAYLOAD:msvcp140_atomic_wait.dll"
        "/DELAYLOAD:msvcp140_1.dll"
        "/DELAYLOAD:msvcp140_2.dll"
        "/DELAYLOAD:msvcp140_codecvt_ids.dll"
        "/IGNORE:4199"
    )
    target_link_libraries(z_generals PRIVATE delayimp)
endif()

if(WIN32)
	# The bundled discord-rpc.dll is 32-bit (and only loaded by online builds); the x64 build does not copy it.
	if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
	add_custom_command(TARGET z_generals POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"${CMAKE_CURRENT_SOURCE_DIR}/../GameEngine/Source/GameNetwork/GeneralsOnline/Vendor/DiscordRPC/discord-rpc.dll"
			"$<TARGET_FILE_DIR:z_generals>/discord-rpc.dll"
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"${CMAKE_CURRENT_SOURCE_DIR}/../GameEngine/Source/GameNetwork/GeneralsOnline/Vendor/DiscordRPC/LICENSE.txt"
			"$<TARGET_FILE_DIR:z_generals>/discord-rpc-LICENSE.txt"
	)
	endif()

	# 0 Hour Remastered (Phase 5 chunk 5): the media DLL folder (x64 subfolder on 64-bit, see cmake/config-build.cmake).
	if(RTS_BUILD_OPTION_OPENAL OR RTS_BUILD_OPTION_FFMPEG)
		add_custom_command(TARGET z_generals POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:z_generals>/${RTS_MEDIA_DLL_DIR}"
		)
	endif()

	# 0 Hour Remastered (Phase 5 chunk 3): OpenAL Soft (LGPL) stays a separate DLL next to the game, loaded at run time.
	if(RTS_BUILD_OPTION_OPENAL)
		if(RTS_OPENAL_SOFT_DIR)
			set(OPENAL_SOFT_PREFIX "${RTS_OPENAL_SOFT_DIR}")
		else()
			set(OPENAL_SOFT_PREFIX "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
		endif()
		find_file(OPENAL_SOFT_DLL NAMES OpenAL32.dll PATHS "${OPENAL_SOFT_PREFIX}/bin" NO_DEFAULT_PATH)
		if(OPENAL_SOFT_DLL)
			add_custom_command(TARGET z_generals POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different "${OPENAL_SOFT_DLL}" "$<TARGET_FILE_DIR:z_generals>/${RTS_MEDIA_DLL_DIR}/OpenAL32.dll"
			)
			# The LGPL text (and the MIT text of {fmt}, linked into the DLL) go next to the DLL, as THIRD_PARTY.md says.
			set(OPENAL_SOFT_SHARE "${OPENAL_SOFT_PREFIX}/share")
			if(EXISTS "${OPENAL_SOFT_SHARE}/openal-soft/copyright")
				add_custom_command(TARGET z_generals POST_BUILD
					COMMAND ${CMAKE_COMMAND} -E copy_if_different "${OPENAL_SOFT_SHARE}/openal-soft/copyright" "$<TARGET_FILE_DIR:z_generals>/${RTS_MEDIA_DLL_DIR}/OpenAL32-LICENSE.txt"
				)
			endif()
			if(EXISTS "${OPENAL_SOFT_SHARE}/fmt/copyright")
				add_custom_command(TARGET z_generals POST_BUILD
					COMMAND ${CMAKE_COMMAND} -E copy_if_different "${OPENAL_SOFT_SHARE}/fmt/copyright" "$<TARGET_FILE_DIR:z_generals>/${RTS_MEDIA_DLL_DIR}/OpenAL32-fmt-LICENSE.txt"
				)
			endif()
		else()
			message(WARNING "RTS_BUILD_OPTION_OPENAL: OpenAL32.dll not found in ${OPENAL_SOFT_PREFIX}/bin; the game will fall back to Miles.")
		endif()
	endif()

	if(EXISTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/sentry-native/crashpad_handler.exe")
		# sentry's crashpad backend is an out-of-process watcher: it needs its
		# own executable next to the game, at the default handler path sentry
		# looks for (see sentry_options_set_handler_path in sentry.h).
		add_custom_command(TARGET z_generals POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				"${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/sentry-native/crashpad_handler.exe"
				"$<TARGET_FILE_DIR:z_generals>/crashpad_handler.exe"
		)
	endif()

	# 0 Hour Remastered: builds with the FFmpeg video player (RTS_BUILD_OPTION_FFMPEG) get the LGPL FFmpeg DLLs and
	# their licence next to the exe. The DLLs are delay-loaded (Core/GameEngineDevice/CMakeLists.txt).
	if(RTS_FFMPEG_DLL_PATHS)
		foreach(_rts_ffmpeg_dll IN LISTS RTS_FFMPEG_DLL_PATHS)
			add_custom_command(TARGET z_generals POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_rts_ffmpeg_dll}" "$<TARGET_FILE_DIR:z_generals>/${RTS_MEDIA_DLL_DIR}"
			)
		endforeach()
		if(EXISTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/ffmpeg/copyright")
			add_custom_command(TARGET z_generals POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different
					"${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/ffmpeg/copyright"
					"$<TARGET_FILE_DIR:z_generals>/${RTS_MEDIA_DLL_DIR}/FFmpeg-LICENSE.txt"
			)
		endif()
	endif()
endif()

# RC files optional for MinGW builds
# Icon: LoadIcon() handles missing resource gracefully (uses default system icon)
# Manifest: DPI awareness metadata (nice to have but not essential)
if(MSVC)
    # VS2005 and later adds default manifest, we need to turn it off to prevent conflict with custom manifest
    if(NOT IS_VS6_BUILD)
        target_link_options(z_generals PRIVATE
            "/MANIFEST:NO"
        )
    endif()

    target_sources(z_generals PRIVATE
        RTS.RC
    )
endif()

# Strip debug symbols to separate file for MinGW Release builds
# This creates generalszh${RTS_BUILD_OUTPUT_SUFFIX}.exe.debug (similar to MSVC .pdb files)
if(MINGW AND COMMAND add_debug_strip_target)
    add_debug_strip_target(z_generals)
endif()
