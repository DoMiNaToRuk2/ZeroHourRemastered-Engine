add_subdirectory(Dependencies)
add_subdirectory(Core)

if(RTS_BUILD_ZEROHOUR)
    add_executable(z_googletest)
    target_link_libraries(z_googletest PRIVATE
        corei_googletest
        z_gameenginedevice
        zi_always
    )
    # GenOnline @bugfix bobtista 15/12/2026 WWAudio is built only with legacy media.
    if(RTS_NEEDS_LEGACY_MEDIA)
        target_link_libraries(z_googletest PRIVATE z_wwaudio)
    endif()
    if(NOT WIN32)
        # The tests rely on the Windows header, which the compat folder stands in for.
        target_compile_options(z_googletest PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-include$<SEMICOLON>windows.h>)
    endif()
    add_test(NAME z_googletest COMMAND z_googletest)
endif()

if(RTS_BUILD_GENERALS)
    add_executable(g_googletest)
    target_link_libraries(g_googletest PRIVATE
        corei_googletest
        g_gameenginedevice
        g_wwaudio
        gi_always
    )
    add_test(NAME g_googletest COMMAND g_googletest)
endif()
