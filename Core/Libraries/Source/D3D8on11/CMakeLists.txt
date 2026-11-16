# 0 Hour Remastered: D3D8on11, an opt-in in-process implementation of the Direct3D 8 interfaces
# (docs\DX11_DESIGN.md). Only used when the game selects -renderer d3d8proxy / d3d11native.
set(D3D8ON11_SRC
    D3D8on11.h
    d3d8on11_d3d.cpp
    d3d8on11_device.cpp
    d3d8on11_device.h
    d3d8on11_methods.inl
    d3d8on11_native.h
    d3d8on11_oracle.cpp
    d3d8on11_oracle_default.inl
    d3d8on11_proxy.cpp
    d3d8on11_resources.cpp
    d3d8on11_trace.cpp
    d3d8on11_trace.h
)

add_library(d3d8on11 STATIC)
target_sources(d3d8on11 PRIVATE ${D3D8ON11_SRC})
target_include_directories(d3d8on11 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# d3d8.h and the IID_IDirect3D8 / IID_IDirect3DDevice8 GUIDs come from the DX8 SDK target.
# d3d11.dll and dxgi.dll are loaded at run time (no import libraries), so the default renderer never loads them.
target_link_libraries(d3d8on11 PUBLIC d3d8lib)
