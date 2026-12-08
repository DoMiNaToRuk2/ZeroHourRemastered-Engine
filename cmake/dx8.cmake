FetchContent_Declare(
    dx8
    GIT_REPOSITORY https://github.com/TheSuperHackers/min-dx8-sdk.git
    GIT_TAG        7bddff8c01f5fb931c3cb73d4aa8e66d303d97bc
)

FetchContent_MakeAvailable(dx8)

# 0 Hour Remastered (x64 chunk 7), comparison builds only: ON compiles the 32-bit build against our own D3D8/D3DX8
# declarations (Core/Libraries/Source/X64Compat/dx8decl) while still linking the SDK's d3d8.lib/d3dx8.lib, so the
# exe can be compared with the normal 32-bit build (tools/x64/pe-section-compare.py). Never ON for a shipped exe.
option(ZHR_X86_DX8DECL_CHECK "32-bit comparison build: compile against dx8decl instead of the SDK headers" OFF)
if(ZHR_X86_DX8DECL_CHECK)
    target_include_directories(d3d8lib BEFORE INTERFACE ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/X64Compat/dx8decl)
endif()
