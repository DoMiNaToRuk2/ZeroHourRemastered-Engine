# 0 Hour Remastered (Phase 5, x64): our own replacements for the 32-bit-only parts of the build.
# Added by cmake/x64-deps.cmake on x64 only; the 32-bit build never compiles anything here.

# The D3DX8 functions the game calls (d3dx8.lib exists only for x86).
add_library(d3dx8compat STATIC
    D3DX8CompatMath.cpp
    D3DX8CompatMisc.cpp
    D3DX8CompatTex.cpp
)
target_link_libraries(d3dx8compat PRIVATE zhr_dx8_headers)

# Silent Miles (until OpenAL Soft, Phase 5 chunk 3) and movie-less Bink (until FFmpeg, chunk 4).
add_library(zhr_miles_null STATIC MilesNull.cpp)
target_link_libraries(zhr_miles_null PRIVATE zhr_miles_headers)
target_link_libraries(zhr_miles_null PUBLIC winmm)

add_library(zhr_bink_null STATIC BinkNull.cpp)
target_link_libraries(zhr_bink_null PRIVATE zhr_bink_headers)

# x86-identical single-precision CRT maths. An OBJECT library, so its object goes straight into the exe and
# always takes precedence over ucrt.lib's imports (a static library member would only be searched).
add_library(zhr_x64_crt_float OBJECT CrtFloatX64.cpp)

# Diagnostic build only (Phase 5 chunk 2): log every input of the trig, atan2 and pow functions to
# %ZHR_MATHLOG_DIR% at exit (MathInputLog.cpp). Never on for an exe that is shipped.
option(RTS_X64_MATH_INPUT_LOG "x64 diagnostic: log maths function inputs (MathInputLog.cpp)" OFF)
if(RTS_X64_MATH_INPUT_LOG)
    target_sources(zhr_x64_crt_float PRIVATE MathInputLog.cpp)
    target_compile_definitions(zhr_x64_crt_float PRIVATE ZHR_MATH_INPUT_LOG=1)
endif()

# Same code generation guards as the game: precise floating point, never contracted into FMA.
foreach(_zhr_target d3dx8compat zhr_miles_null zhr_bink_null zhr_x64_crt_float)
    target_compile_options(${_zhr_target} PRIVATE /fp:precise /W3)
endforeach()
