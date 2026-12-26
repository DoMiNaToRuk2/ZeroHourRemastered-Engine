add_executable(z_generals WIN32)
include(${CMAKE_SOURCE_DIR}/GenOnline/cmake/zerohour-main.cmake)

# RTS.RC is compiled only with MSVC, see below. Other compilers get the generated FileInfo.rc on its own.
if(MSVC)
    set(rts_rc_file RC_FILE RTS.RC)
endif()

# Use a binary name that doesn't conflict with original game.
set_target_file_info(z_generals
    OUTPUT_NAME generalszh
    OUTPUT_SUFFIX
    DESCRIPTION "Game App"
    ${rts_rc_file}
    VERSION_HEADERS
)

# Zero Hour Remastered: the portable build is named ZeroHourRemastered<suffix> (ZeroHourRemastered64.exe on x64). GO's
# GenOnline/cmake/zerohour-main.cmake renames the exe to genonline_zerohour<suffix> in a deferred call, so the name is
# set again in a deferred call registered after it (deferred calls run in the order they were made).
if(RTS_BUILD_OPTION_REMASTER_PORTABLE)
    set_target_properties(z_generals PROPERTIES OUTPUT_NAME "ZeroHourRemastered${RTS_BUILD_OUTPUT_SUFFIX}")
    cmake_language(DEFER CALL set_target_properties z_generals PROPERTIES OUTPUT_NAME "ZeroHourRemastered${RTS_BUILD_OUTPUT_SUFFIX}")
endif()

target_link_libraries(z_generals PRIVATE
    z_gameenginedevice
    zi_always
)

if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    # 0 Hour Remastered x64: there is no x64 d3d8.lib/d3dx8.lib; d3d8lib (cmake/x64-deps.cmake) carries the DX8
    # headers, the Windows SDK's dinput8/dxguid and our d3dx8compat, and reaches the exe through z_gameenginedevice.
    # Miles and Bink are GO's run-time loaders (Dependencies/Miles, Dependencies/Bink), whose x64 build is a set of
    # silent stand-ins (never mss32.dll/binkw32.dll). zhr_x64_crt_float gives the x86-identical single-precision CRT
    # maths (Core/Libraries/Source/X64Compat): it must stay linked into the exe.
    target_link_libraries(z_generals PRIVATE
        d3d8lib
        zhr_x64_crt_float
    )
    # Functions declared dllimport by the SDK headers but defined statically: the linker binds those imports to the
    # static definitions (LNK4217/LNK4286 are the notes that it did so).
    target_link_options(z_generals PRIVATE "/IGNORE:4217,4286")
endif()

if(WIN32)
    target_link_libraries(z_generals PRIVATE
        comctl32
        imm32
        vfw32
        winmm
    )
endif()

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
)

if(UNIX AND NOT APPLE)
    target_sources(z_generals PRIVATE ZhrBrutalScriptsEmbed.cpp)
    set_source_files_properties(ZhrBrutalScriptsEmbed.cpp PROPERTIES
        COMPILE_DEFINITIONS "ZHR_BRUTAL_SCB_PATH=\"${CMAKE_CURRENT_SOURCE_DIR}/ZHR_BrutalSkirmishScripts.scb\""
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ZHR_BrutalSkirmishScripts.scb"
    )
endif()

if(SAGE_USE_SDL3)
    # SDL3Main.cpp has a portable main(). The CRT calls it directly while the exe keeps the WINDOWS subsystem.
    target_sources(z_generals PRIVATE SDL3Main.cpp)
    target_link_libraries(z_generals PRIVATE sdl3lib)
    if(MSVC)
        target_link_options(z_generals PRIVATE "/ENTRY:mainCRTStartup")
    endif()
    if(WIN32)
        add_custom_command(TARGET z_generals POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:SDL3::SDL3>" "$<TARGET_FILE_DIR:z_generals>"
        )
    endif()
else()
    target_sources(z_generals PRIVATE
        WinMain.cpp
        WinMain.h
    )
endif()

if(WIN32)
	# discord-rpc.dll (32-bit only) and sentry's crash daemon are copied by GenOnline/cmake/zerohour-main.cmake.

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

# RTS.RC is optional for MinGW builds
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
