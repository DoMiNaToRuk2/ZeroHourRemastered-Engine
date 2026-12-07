cmake_minimum_required(VERSION 3.25)

project(z_generals LANGUAGES C CXX)

if (RTS_BUILD_ZEROHOUR_DOCS)
    find_package(Doxygen REQUIRED)
    doxygen_add_docs(z_docs Code)
endif()

# Set where the build results will end up
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

# Add main build targets
add_subdirectory(Code)

# 0 Hour Remastered: never install into the retail/Steam Zero Hour folder. The upstream registry lookup that
# pointed the install step at the retail install is removed, and any install prefix outside this source tree
# (for example a value cached by an older configure) is ignored, so 'cmake --install' can only write inside
# the project. (User decision 2026-12-06.)
if(RTS_INSTALL_PREFIX_ZEROHOUR)
    get_filename_component(_rts_zh_prefix "${RTS_INSTALL_PREFIX_ZEROHOUR}" ABSOLUTE)
    cmake_path(IS_PREFIX CMAKE_SOURCE_DIR "${_rts_zh_prefix}" NORMALIZE _rts_zh_prefix_inside)
    if(NOT _rts_zh_prefix_inside)
        message(WARNING "RTS_INSTALL_PREFIX_ZEROHOUR (${RTS_INSTALL_PREFIX_ZEROHOUR}) is outside the source tree; install rules disabled to protect the retail Zero Hour install.")
        unset(RTS_INSTALL_PREFIX_ZEROHOUR)
        unset(RTS_INSTALL_PREFIX_ZEROHOUR CACHE)
    endif()
endif()

if(RTS_INSTALL_PREFIX_ZEROHOUR)
    install(TARGETS z_generals RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
    install(FILES $<TARGET_PDB_FILE:z_generals> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    if(EXISTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/sentry-native/crashpad_handler.exe")
        # sentry's crashpad backend needs this watcher executable next to the game (see Main/CMakeLists.txt).
        install(PROGRAMS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/sentry-native/crashpad_handler.exe"
            DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
    endif()
    if(WIN32)
        # discord-rpc.dll is copied next to the build output in Main/CMakeLists.txt.
        set(DISCORD_RPC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Code/GameEngine/Source/GameNetwork/GeneralsOnline/Vendor/DiscordRPC")
        install(FILES "${DISCORD_RPC_DIR}/discord-rpc.dll" DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES "${DISCORD_RPC_DIR}/LICENSE.txt" DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" RENAME discord-rpc-LICENSE.txt)
        # 0 Hour Remastered (Phase 5 chunk 3): OpenAL Soft's DLL (LGPL, see THIRD_PARTY.md) with the OpenAL back end.
        if(RTS_OPENAL_SOFT_DIR)
            set(OPENAL_SOFT_INSTALL_PREFIX "${RTS_OPENAL_SOFT_DIR}")
        else()
            set(OPENAL_SOFT_INSTALL_PREFIX "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        endif()
        if(RTS_BUILD_OPTION_OPENAL AND EXISTS "${OPENAL_SOFT_INSTALL_PREFIX}/bin/OpenAL32.dll")
            install(FILES "${OPENAL_SOFT_INSTALL_PREFIX}/bin/OpenAL32.dll" DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}/${RTS_MEDIA_DLL_DIR}")
            # Its licence texts ship next to it: OpenAL Soft (LGPL) and {fmt} (MIT, linked into the DLL).
            if(EXISTS "${OPENAL_SOFT_INSTALL_PREFIX}/share/openal-soft/copyright")
                install(FILES "${OPENAL_SOFT_INSTALL_PREFIX}/share/openal-soft/copyright"
                    DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}/${RTS_MEDIA_DLL_DIR}" RENAME OpenAL32-LICENSE.txt)
            endif()
            if(EXISTS "${OPENAL_SOFT_INSTALL_PREFIX}/share/fmt/copyright")
                install(FILES "${OPENAL_SOFT_INSTALL_PREFIX}/share/fmt/copyright"
                    DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}/${RTS_MEDIA_DLL_DIR}" RENAME OpenAL32-fmt-LICENSE.txt)
            endif()
        endif()
    endif()
    if(RTS_FFMPEG_DLL_PATHS)
        # 0 Hour Remastered: the LGPL FFmpeg DLLs of the FFmpeg video player and their licence (Main/CMakeLists.txt).
        install(FILES ${RTS_FFMPEG_DLL_PATHS} DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}/${RTS_MEDIA_DLL_DIR}")
        install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/ffmpeg/copyright"
            DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}/${RTS_MEDIA_DLL_DIR}" RENAME FFmpeg-LICENSE.txt OPTIONAL)
    endif()

    if(TARGET z_worldbuilder)
        install(TARGETS z_worldbuilder RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:z_worldbuilder> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()

    if(TARGET core_particleeditor)
        install(TARGETS core_particleeditor RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:core_particleeditor> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()

    if(TARGET core_debugwindow)
        install(TARGETS core_debugwindow RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:core_debugwindow> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()

    if(TARGET z_guiedit)
        install(TARGETS z_guiedit RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:z_guiedit> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()

    if(TARGET z_imagepacker)
        install(TARGETS z_imagepacker RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:z_imagepacker> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()

    if(TARGET z_mapcachebuilder)
        install(TARGETS z_mapcachebuilder RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:z_mapcachebuilder> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()

    if(TARGET z_w3dview)
        install(TARGETS z_w3dview RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:z_w3dview> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()

    if(TARGET z_wdump)
        install(TARGETS z_wdump RUNTIME DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}")
        install(FILES $<TARGET_PDB_FILE:z_wdump> DESTINATION "${RTS_INSTALL_PREFIX_ZEROHOUR}" OPTIONAL)
    endif()
else()
    message(STATUS "Zero Hour install path not found. Registry keys for 'Command and Conquer Generals Zero Hour' not found. "
                   "Zero Hour targets will be built, but not installed. "
                   "You can specify the path manually by setting RTS_INSTALL_PREFIX_ZEROHOUR.")
endif()
