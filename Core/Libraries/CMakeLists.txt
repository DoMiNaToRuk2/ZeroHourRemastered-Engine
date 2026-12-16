# Base headers and debug utilities shared by all libraries
add_subdirectory(Source/Lib)

# WW common libraries decended from earliest C&C games
add_subdirectory(Source/WWVegas)

# debugging library
add_subdirectory(Source/debug)

# crash dump library
add_subdirectory(Source/MiniDumper)

add_subdirectory(Source/Compression)

# 0 Hour Remastered: opt-in D3D8 implementation (see docs\DX11_DESIGN.md)
if(RTS_BUILD_OPTION_REMASTER_D3D11)
    add_subdirectory(Source/D3D8on11)
endif()
