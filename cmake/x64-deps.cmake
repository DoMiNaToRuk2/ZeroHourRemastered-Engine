# 0 Hour Remastered (Phase 5, x64): the 64-bit counterpart of miles.cmake, bink.cmake and dx8.cmake.
#
# The three SDK stubs used by the 32-bit build are x86-only: min-dx8-sdk ships x86 import/static
# libraries (d3d8.lib, d3dx8.lib, dinput8.lib, dxguid.lib, plus /SAFESEH:NO), and the Miles and Bink
# stubs build DLLs named mss32.dll and binkw32.dll, which on x64 would pick up GameData's 32-bit copies
# and fail with 0xC000007B. On x64 only their HEADERS are used (SOURCE_SUBDIR points at a folder that
# does not exist, so their CMakeLists.txt files never run), and:
#   d3d8lib  -> our own DX8 declarations (X64Compat/dx8decl), the Windows SDK's x64 dinput8/dxguid, and our own d3dx8compat library
#               (the 18 D3DX8 functions the game uses; Core/Libraries/Source/X64Compat).
#   milesstub -> the Miles header and our own "silent" no-op implementation (x64 has no Miles; the
#               OpenAL Soft back end replaces it in Phase 5 chunk 3).
#   binkstub  -> the Bink header and our own no-op implementation that never opens a movie (the FFmpeg
#               player replaces it in Phase 5 chunk 4).
# The targets keep the 32-bit names so no other CMakeLists.txt needs to know the architecture.

include(FetchContent)

FetchContent_Declare(
    miles
    GIT_REPOSITORY https://github.com/TheSuperHackers/miles-sdk-stub.git
    GIT_TAG        6e32700d7ba4b4713a03bf1f5ffc3b0ac8d17264
    SOURCE_SUBDIR  zhr-x64-headers-only
)
FetchContent_Declare(
    bink
    GIT_REPOSITORY https://github.com/TheSuperHackers/bink-sdk-stub.git
    GIT_TAG        180fc4620ed72fd700347ab837a5271fd0259901
    SOURCE_SUBDIR  zhr-x64-headers-only
)
FetchContent_MakeAvailable(miles bink)

# Comparison builds only (x64 chunk 7): ON compiles against the original DirectX 8 SDK headers (min-dx8-sdk) so the
# exe can be compared with the dx8decl build (tools/x64/pe-section-compare.py). Never ON for a released build.
option(ZHR_X64_DX8_SDK_HEADERS "x64 comparison build: use the DirectX 8 SDK headers instead of dx8decl" OFF)
if(ZHR_X64_DX8_SDK_HEADERS)
    FetchContent_Declare(
        dx8
        GIT_REPOSITORY https://github.com/TheSuperHackers/min-dx8-sdk.git
        GIT_TAG        7bddff8c01f5fb931c3cb73d4aa8e66d303d97bc
        SOURCE_SUBDIR  zhr-x64-headers-only
    )
    FetchContent_MakeAvailable(dx8)
    set(ZHR_DX8_HEADER_DIR ${dx8_SOURCE_DIR})
else()
    set(ZHR_DX8_HEADER_DIR ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/X64Compat/dx8decl)
endif()

# Headers only (used by d3dx8compat itself, which must not link d3d8lib: d3d8lib links it).
add_library(zhr_dx8_headers INTERFACE)
# x64 chunk 7: our own D3D8/D3DX8 declarations (written from the public API reference) instead of the
# Microsoft DirectX 8 SDK headers; dinput.h then comes from the Windows SDK like dsound.h and ddraw.h already did.
target_include_directories(zhr_dx8_headers INTERFACE ${ZHR_DX8_HEADER_DIR})
target_compile_definitions(zhr_dx8_headers INTERFACE BUILD_WITH_D3D8)

add_library(zhr_miles_headers INTERFACE)
target_include_directories(zhr_miles_headers INTERFACE ${miles_SOURCE_DIR} ${miles_SOURCE_DIR}/mss)

add_library(zhr_bink_headers INTERFACE)
target_include_directories(zhr_bink_headers INTERFACE ${bink_SOURCE_DIR})

add_subdirectory(${CMAKE_SOURCE_DIR}/Core/Libraries/Source/X64Compat ${CMAKE_BINARY_DIR}/X64Compat)

add_library(d3d8lib INTERFACE)
# dinput8, dxguid and legacy_stdio_definitions come from the Windows SDK / MSVC x64 library folders.
target_link_libraries(d3d8lib INTERFACE zhr_dx8_headers d3dx8compat dinput8 dxguid legacy_stdio_definitions)
target_link_options(d3d8lib INTERFACE /NODEFAULTLIB:libci.lib)

add_library(milesstub INTERFACE)
target_link_libraries(milesstub INTERFACE zhr_miles_headers zhr_miles_null)

add_library(binkstub INTERFACE)
target_link_libraries(binkstub INTERFACE zhr_bink_headers zhr_bink_null)
