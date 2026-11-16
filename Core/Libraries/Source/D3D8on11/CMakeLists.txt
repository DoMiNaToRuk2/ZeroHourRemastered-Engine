# 0 Hour Remastered: D3D8on11, an opt-in in-process implementation of the Direct3D 8 interfaces
# (docs\DX11_DESIGN.md). Only used when the game selects -renderer d3d8proxy / d3d11native.
set(D3D8ON11_SRC
    D3D8on11.h
    d3d8on11_methods.inl
    d3d8on11_proxy.cpp
    d3d8on11_trace.cpp
    d3d8on11_trace.h
)

add_library(d3d8on11 STATIC)
target_sources(d3d8on11 PRIVATE ${D3D8ON11_SRC})
target_include_directories(d3d8on11 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# d3d8.h and the IID_IDirect3D8 / IID_IDirect3DDevice8 GUIDs come from the DX8 SDK target.
target_link_libraries(d3d8on11 PUBLIC d3d8lib)
