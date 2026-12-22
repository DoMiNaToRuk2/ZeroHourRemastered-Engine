
# Print some information
message(STATUS "CMAKE_CXX_COMPILER: ${CMAKE_CXX_COMPILER}")
message(STATUS "CMAKE_CXX_COMPILER_ID: ${CMAKE_CXX_COMPILER_ID}")
message(STATUS "CMAKE_CXX_COMPILER_VERSION: ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "CMAKE_INSTALL_PREFIX: ${CMAKE_INSTALL_PREFIX}")
if (DEFINED MSVC_VERSION)
    message(STATUS "MSVC_VERSION: ${MSVC_VERSION}")
endif()

# Detect MinGW-w64
if(MINGW)
    message(STATUS "MinGW-w64 detected")
    set(IS_MINGW_BUILD TRUE)
else()
    set(IS_MINGW_BUILD FALSE)
endif()

# Set variable for VS6 to handle special cases.
if (DEFINED MSVC_VERSION AND MSVC_VERSION LESS 1300)
    set(IS_VS6_BUILD TRUE)
else()
    set(IS_VS6_BUILD FALSE)
endif()

# Make release builds have debug information too.
if(MSVC)
    # Create PDB for Release as long as debug info was generated during compile.
    string(APPEND CMAKE_EXE_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")

    # /INCREMENTAL:NO prevents PDB size bloat in Debug configuration(s).
    add_link_options("/INCREMENTAL:NO")

    # 0 Hour Remastered: keep the builder's folder names out of the exe. /d1trimfile cuts the source root off
    # __FILE__ (asserts, crash logs), so "C:\...\go-x64\Core\x.cpp" becomes "\Core\x.cpp"; the build folder sits
    # under the source root, so FetchContent sources are trimmed too. /PDBALTPATH:%_PDB% stores only the PDB file
    # name in the exe instead of its full path. No trailing backslash: it would escape the closing quote.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND NOT IS_VS6_BUILD)
        file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" ZHR_TRIM_ROOT)
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/d1trimfile:${ZHR_TRIM_ROOT}>")
        # The library headers (vcpkg's installed folder, under the builder's user profile) are outside the source root.
        if(VCPKG_INSTALLED_DIR)
            file(TO_NATIVE_PATH "${VCPKG_INSTALLED_DIR}" ZHR_TRIM_VCPKG)
            add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/d1trimfile:${ZHR_TRIM_VCPKG}>")
        endif()
        add_link_options("/PDBALTPATH:%_PDB%")
    endif()
else()
    # We go a bit wild here and assume any other compiler we are going to use supports -g for debug info.
    # Add debug symbols to Release builds for crash dump analysis, profiling, and post-mortem debugging.
    # For MinGW, symbols will be stripped to separate .debug files (matching MSVC PDB workflow).
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " -g")
    string(APPEND CMAKE_C_FLAGS_RELEASE " -g")
endif()

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)  # Ensures only ISO features are used
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if (NOT IS_VS6_BUILD)
    if (MSVC)
        # Multithreaded build.
        add_compile_options(/MP)
        # Enforce strict __cplusplus version
        add_compile_options(/Zc:__cplusplus)
    else()
        add_compile_options(-Wsuggest-override)
        # Prevent FMA contraction (a*b+c -> fmadd) which skips intermediate
        # rounding and breaks cross-platform deterministic math parity with MSVC (/fp:precise).
        add_compile_options(-ffp-contract=off)
    endif()
else()
    if(RTS_BUILD_OPTION_VC6_FULL_DEBUG)
        set_property(GLOBAL PROPERTY JOB_POOLS compile=1 link=1)
    else()
        # Define two pools: 'compile' with plenty of slots, 'link' with just one
        set_property(GLOBAL PROPERTY JOB_POOLS compile=0 link=1)
    endif()

    # Tell CMake that all compile steps go into 'compile'
    set(CMAKE_JOB_POOL_COMPILE compile)
    # and all link steps go into 'link' (so only one link ever runs since vc6 can't handle multithreaded linking)
    set(CMAKE_JOB_POOL_LINK link)
endif()

if(RTS_BUILD_OPTION_ASAN)
    if(MSVC)
        set(ENV{ASAN_OPTIONS} "shadow_scale=2")
        add_compile_options(/fsanitize=address)
        add_link_options(/fsanitize=address)
    else()
        add_compile_options(-fsanitize=address)
        add_link_options(-fsanitize=address)
    endif()
endif()
