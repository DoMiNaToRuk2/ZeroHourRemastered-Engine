# WW common libraries decended from earliest C&C games
add_subdirectory(Source/WWVegas)

# profiling library
add_subdirectory(Source/profile)

# debugging library
add_subdirectory(Source/debug)

add_subdirectory(Source/EABrowserDispatch)
add_subdirectory(Source/EABrowserEngine)
add_subdirectory(Source/Compression)

# 0 Hour Remastered: opt-in D3D8 implementation (see docs\DX11_DESIGN.md)
if(RTS_BUILD_OPTION_REMASTER_D3D11)
    add_subdirectory(Source/D3D8on11)
endif()
