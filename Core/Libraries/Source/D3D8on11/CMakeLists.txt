# 0 Hour Remastered: D3D8on11, an opt-in in-process implementation of the Direct3D 8 interfaces
# (docs\DX11_DESIGN.md). Only used when the game selects -renderer dx11 (alias d3d11native) / d3d8proxy.
set(D3D8ON11_SRC
    D3D8on11.h
    D3D8on11Ext.h
    d3d8on11_d3d.cpp
    d3d8on11_depth.cpp
    d3d8on11_device.cpp
    d3d8on11_device.h
    d3d8on11_draw.cpp
    d3d8on11_ext.cpp
    d3d8on11_formats.cpp
    d3d8on11_hdr.cpp
    d3d8on11_legacy.cpp
    d3d8on11_methods.inl
    d3d8on11_native.h
    d3d8on11_oracle.cpp
    d3d8on11_oracle_default.inl
    d3d8on11_pixelhistory.cpp
    d3d8on11_post.cpp
    d3d8on11_profile.h
    d3d8on11_proxy.cpp
    d3d8on11_resources.cpp
    d3d8on11_selftest.cpp
    d3d8on11_selftest.h
    d3d8on11_selftest_draw.cpp
    d3d8on11_shaderdis.cpp
    d3d8on11_shaderdis.h
    d3d8on11_smaa_tables.h
    d3d8on11_targets.cpp
    d3d8on11_trace.cpp
    d3d8on11_trace.h
    d3d8on11_world.cpp
    d3d8on11_shadow.cpp
    d3d8on11_soft.cpp
    d3d8on11_ao.cpp
    d3d8on11_normalmap.cpp
    d3d8on11_water.cpp
    d3d8on11_taa.cpp
    d3d8on11_fx.cpp
    d3d8on11_fog.cpp
    d3d8on11_haze.cpp
    d3d8on11_clouds.cpp
    d3d8on11_nightlights.cpp
    d3d8on11_sky.cpp
    d3d8on11_smallvis.cpp
    d3d8on11_daynight.cpp
    d3d8on11_warm.cpp
)

# HLSL is compiled at build time with the Windows SDK's fxc into headers (shader model 4.0), so the game
# needs no run-time shader compiler.
set(D3D8ON11_SHADER_OUT ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(TO_CMAKE_PATH "$ENV{WindowsSdkVerBinPath}" D3D8ON11_SDK_BIN)
find_program(D3D8ON11_FXC fxc.exe
    PATHS "${D3D8ON11_SDK_BIN}/x86" "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x86"
    NO_DEFAULT_PATH)
if(NOT D3D8ON11_FXC)
    find_program(D3D8ON11_FXC fxc.exe REQUIRED)
endif()

set(D3D8ON11_SHADER_HEADERS)
function(d3d8on11_shader source entry profile variable)
    set(output ${D3D8ON11_SHADER_OUT}/${variable}.h)
    add_custom_command(
        OUTPUT ${output}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${D3D8ON11_SHADER_OUT}
        COMMAND ${D3D8ON11_FXC} /nologo /O3 /WX /Qstrip_reflect /Qstrip_debug /T ${profile} /E ${entry} /Vn g_${variable} /Fh ${output} ${CMAKE_CURRENT_SOURCE_DIR}/${source}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${source} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ff.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/shaders/water_rain.hlsli ${CMAKE_CURRENT_SOURCE_DIR}/shaders/water_caustics.hlsli ${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds_emp.hlsli ${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds_neutron.hlsli ${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds_napalm.hlsli ${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds_alpha.hlsli
        COMMENT "fxc ${source} ${entry} (${profile})"
        VERBATIM)
    set(D3D8ON11_SHADER_HEADERS ${D3D8ON11_SHADER_HEADERS} ${output} PARENT_SCOPE)
endfunction()

d3d8on11_shader(shaders/selftest.hlsl vs_main vs_4_0 selftest_vs)
d3d8on11_shader(shaders/selftest.hlsl ps_main ps_4_0 selftest_ps)
# M9: copies between render targets of different DXGI formats
d3d8on11_shader(shaders/blit.hlsl vs_main vs_4_0 blit_vs)
d3d8on11_shader(shaders/blit.hlsl ps_main ps_4_0 blit_ps)
# M10: the D3D8 gamma ramp, applied when the frame is copied to the swap chain in fullscreen
d3d8on11_shader(shaders/gamma.hlsl vs_main vs_4_0 gamma_vs)
d3d8on11_shader(shaders/gamma.hlsl ps_main ps_4_0 gamma_ps)
# W2: the readable scene depth (resolve at the end of Opaque, the depth debug view). The MSAA resolve reads a multisampled
# depth view, which needs shader model 4.1 or later (the device is feature level 11_0).
d3d8on11_shader(shaders/scenedepth.hlsl vs_main vs_4_0 scenedepth_vs)
d3d8on11_shader(shaders/scenedepth.hlsl ps_resolve ps_4_0 scenedepth_resolve_ps)
d3d8on11_shader(shaders/scenedepth.hlsl ps_resolve_ms ps_5_0 scenedepth_resolve_ms_ps)
d3d8on11_shader(shaders/scenedepth.hlsl ps_debug_depth ps_4_0 scenedepth_debug_ps)
# W3: the conversion blit between the back buffer and the world target (per sample with MSAA: SV_SampleIndex needs 4.1+)
d3d8on11_shader(shaders/worldtarget.hlsl vs_main vs_4_0 worldtarget_vs)
d3d8on11_shader(shaders/worldtarget.hlsl ps_copy ps_4_0 worldtarget_ps)
d3d8on11_shader(shaders/worldtarget.hlsl ps_copy_ms ps_5_0 worldtarget_ms_ps)
d3d8on11_shader(shaders/worldtarget.hlsl ps_average_ms ps_5_0 worldtarget_avg_ps)
d3d8on11_shader(shaders/worldtarget.hlsl ps_msaacover ps_4_0 worldtarget_msaacover_ps)
d3d8on11_shader(shaders/worldtarget.hlsl ps_msaaaverage ps_5_0 worldtarget_msaaaverage_ps)
d3d8on11_shader(shaders/worldtarget.hlsl ps_msaablend ps_4_0 worldtarget_msaablend_ps)
# G64 chunk 3: testing aid -d3d11MsaaOverlap (pass 1 with a per-sample write count, the run's overlap count)
d3d8on11_shader(shaders/worldtarget.hlsl ps_msaacover_count ps_4_0 worldtarget_msaacovercount_ps)
d3d8on11_shader(shaders/worldtarget.hlsl ps_msaaoverlap ps_5_0 worldtarget_msaaoverlap_ps)
# Testing aid -d3d11PixelHistory (G53): every sample of one pixel of the colour target
d3d8on11_shader(shaders/pixelhistory.hlsl ps_probe ps_4_0 pixelhistory_ps)
d3d8on11_shader(shaders/pixelhistory.hlsl ps_probe_ms ps_5_0 pixelhistory_ms_ps)
# F1: the post chain (RemasterPostAA): its full-screen vertex shader and our FXAA-style filter; SMAA 1x (MIT, THIRD_PARTY.md)
d3d8on11_shader(shaders/post.hlsl vs_main vs_4_0 post_vs)
d3d8on11_shader(shaders/post.hlsl ps_fxaa ps_4_0 post_fxaa_ps)
d3d8on11_shader(shaders/smaa.hlsl ps_edges ps_4_0 smaa_edges_ps)
d3d8on11_shader(shaders/smaa.hlsl ps_weights ps_4_0 smaa_weights_ps)
d3d8on11_shader(shaders/smaa.hlsl ps_blend ps_4_0 smaa_blend_ps)
# W4: render scale (the scaled world's downsample into the back buffer, and the back buffer's upsample into it)
d3d8on11_shader(shaders/renderscale.hlsl ps_down ps_4_0 renderscale_down_ps)
d3d8on11_shader(shaders/renderscale.hlsl ps_up ps_4_0 renderscale_up_ps)
d3d8on11_shader(shaders/renderscale.hlsl ps_up_ms ps_5_0 renderscale_up_ms_ps)
# F3 chunk 2: the HDR world's write-back through a tone curve, and the float scaled world's resolve and downsample
d3d8on11_shader(shaders/hdrpost.hlsl ps_tonemap ps_4_0 hdrpost_tonemap_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_tonemap_ms ps_5_0 hdrpost_tonemap_ms_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_resolve_ms ps_5_0 hdrpost_resolve_ms_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_down ps_4_0 hdrpost_down_ps)
# F3 chunk 3: the bloom (prefilter, 13-tap downsample, tent upsample, the write-back with the bloom added)
d3d8on11_shader(shaders/hdrpost.hlsl ps_bloom_prefilter ps_4_0 hdrpost_bloom_prefilter_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_bloom_prefilter_ms ps_5_0 hdrpost_bloom_prefilter_ms_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_bloom_down ps_4_0 hdrpost_bloom_down_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_bloom_up ps_4_0 hdrpost_bloom_up_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_bloom_tonemap ps_4_0 hdrpost_bloom_tonemap_ps)
d3d8on11_shader(shaders/hdrpost.hlsl ps_bloom_tonemap_ms ps_5_0 hdrpost_bloom_tonemap_ms_ps)
# W5/F5 chunk 2: the sun shadow map
d3d8on11_shader(shaders/shadow.hlsl vs_caster vs_4_0 shadow_caster_vs)
d3d8on11_shader(shaders/shadow.hlsl vs_caster_trees vs_4_0 shadow_caster_trees_vs)
d3d8on11_shader(shaders/shadow.hlsl ps_caster_alpha ps_4_0 shadow_caster_alpha_ps)
d3d8on11_shader(shaders/shadow.hlsl vs_full vs_4_0 shadow_full_vs)
d3d8on11_shader(shaders/shadow.hlsl ps_apply ps_5_0 shadow_apply_ps)
d3d8on11_shader(shaders/shadow.hlsl ps_apply_ms ps_5_0 shadow_apply_ms_ps)
# W5/F5 chunk 3: MSAA pixels whose samples lie on one surface, once per pixel
d3d8on11_shader(shaders/shadow.hlsl ps_apply_px_ms ps_5_0 shadow_apply_px_ms_ps)
# RemasterShadowQuality = Low (weak PCs): every MSAA pixel once, no per-sample pass
d3d8on11_shader(shaders/shadow.hlsl ps_apply_px_ms_all ps_5_0 shadow_apply_px_ms_all_ps)
d3d8on11_shader(shaders/shadow.hlsl ps_apply_px_ms_all_lit ps_5_0 shadow_apply_px_ms_all_lit_ps)
d3d8on11_shader(shaders/shadow.hlsl ps_shadow_min ps_5_0 shadow_min_ps)
# F4 chunk 3: the receivers' pass with the sun's visibility for the ambient occlusion (only while it is armed)
d3d8on11_shader(shaders/shadow.hlsl ps_apply_lit ps_5_0 shadow_apply_lit_ps)
d3d8on11_shader(shaders/shadow.hlsl ps_apply_px_ms_lit ps_5_0 shadow_apply_px_ms_lit_ps)
d3d8on11_shader(shaders/shadow.hlsl ps_apply_ms_lit ps_5_0 shadow_apply_ms_lit_ps)
# F6: soft particles (the min/max depth at the first soft draw of a PARTICLES pass, its debug view; the soft fixed-function variants)
d3d8on11_shader(shaders/softparticle.hlsl vs_main vs_4_0 softparticle_vs)
d3d8on11_shader(shaders/softparticle.hlsl ps_resolve ps_4_0 softparticle_resolve_ps)
d3d8on11_shader(shaders/softparticle.hlsl ps_resolve_ms ps_5_0 softparticle_resolve_ms_ps)
d3d8on11_shader(shaders/softparticle.hlsl ps_debug ps_4_0 softparticle_debug_ps)
d3d8on11_shader(shaders/ff.hlsl ps_main_soft ps_4_0 ff_ps_soft)
d3d8on11_shader(shaders/ff.hlsl ps_main_soft1 ps_4_0 ff_ps_soft1)
d3d8on11_shader(shaders/ff.hlsl ps_main_soft2 ps_4_0 ff_ps_soft2)
# fx track: lit particles (the soft variants with the sun, the ambient and the frame's point lights)
d3d8on11_shader(shaders/ff.hlsl ps_main_lit ps_4_0 ff_ps_lit)
d3d8on11_shader(shaders/ff.hlsl ps_main_lit1 ps_4_0 ff_ps_lit1)
d3d8on11_shader(shaders/ff.hlsl ps_main_lit2 ps_4_0 ff_ps_lit2)
# fx track: explosion and fire light on the opaque world (at OPAQUE's end of a frame given inside TERRAIN or OPAQUE)
d3d8on11_shader(shaders/fxlight.hlsl vs_main vs_4_0 fxlight_vs)
d3d8on11_shader(shaders/fxlight.hlsl ps_main ps_5_0 fxlight_ps)
# fog track: distance and low height haze at WORLD's end (one term for everything drawn, from the scene's depth)
d3d8on11_shader(shaders/fog.hlsl vs_main vs_4_0 fog_vs)
d3d8on11_shader(shaders/fog.hlsl ps_main ps_5_0 fog_ps)
# heat haze track: shimmering air over heat sources (a half-size mask of soft ellipses, then the picture read aside through noise)
d3d8on11_shader(shaders/haze.hlsl vs_mask vs_4_0 haze_mask_vs)
d3d8on11_shader(shaders/haze.hlsl ps_mask ps_5_0 haze_mask_ps)
d3d8on11_shader(shaders/haze.hlsl vs_full vs_4_0 haze_full_vs)
d3d8on11_shader(shaders/haze.hlsl ps_composite ps_4_0 haze_composite_ps)
# cloudcore track: volumetric clouds (a ray march through our own 3D noise, lit by the sun with self-shadowing; dual-source blending)
d3d8on11_shader(shaders/clouds.hlsl vs_main vs_4_0 clouds_vs)
d3d8on11_shader(shaders/clouds.hlsl ps_main ps_5_0 clouds_ps)
# gas2 (cheaper fog): the fog clouds in a smaller picture, its depth, the scale-up over the scene
d3d8on11_shader(shaders/clouds.hlsl ps_fog ps_5_0 clouds_fog_ps)
d3d8on11_shader(shaders/clouds.hlsl ps_blast ps_5_0 clouds_blast_ps)	# blast rework: nukes and the MOAB
d3d8on11_shader(shaders/clouds.hlsl ps_fuelair ps_5_0 clouds_fuelair_ps)	# the Fuel Air Bomb
d3d8on11_shader(shaders/clouds.hlsl ps_napalm ps_5_0 clouds_napalm_ps)	# black napalm, the enhanced looks
d3d8on11_shader(shaders/clouds.hlsl ps_alpha ps_5_0 clouds_alpha_ps)	# the Alpha Aurora's bomb (test looks)
d3d8on11_shader(shaders/clouds.hlsl ps_lowdepth ps_5_0 clouds_lowdepth_ps)
d3d8on11_shader(shaders/clouds.hlsl ps_upsample ps_5_0 clouds_upsample_ps)
d3d8on11_shader(shaders/clouds.hlsl vs_fogrect vs_4_0 clouds_fogrect_vs)
# dnlights track: night lights at OPAQUE's end (light pools, lit windows on building walls, lamp halos; dual-source blending)
d3d8on11_shader(shaders/nightlights.hlsl vs_main vs_4_0 nightlights_vs)
d3d8on11_shader(shaders/nightlights.hlsl vs_pool vs_4_0 nightlights_pool_vs)
d3d8on11_shader(shaders/nightlights.hlsl ps_main ps_5_0 nightlights_ps)
d3d8on11_shader(shaders/nightlights.hlsl ps_pool ps_5_0 nightlights_pool_ps)
# sky track: a sky and far land where nothing of the map is drawn (computed noise; the border strip's fade from the scene's depth)
d3d8on11_shader(shaders/sky.hlsl vs_far vs_4_0 sky_far_vs)
d3d8on11_shader(shaders/sky.hlsl vs_main vs_4_0 sky_vs)
d3d8on11_shader(shaders/sky.hlsl ps_sky ps_5_0 sky_ps)
d3d8on11_shader(shaders/sky.hlsl ps_edge ps_5_0 sky_edge_ps)
# dncore track: the day and night light at OPAQUE's end (a multiply and a lift, dual-source blending)
d3d8on11_shader(shaders/daynight.hlsl vs_main vs_4_0 daynight_vs)
d3d8on11_shader(shaders/daynight.hlsl ps_main ps_5_0 daynight_ps)
# F4 chunk 2: screen-space ambient occlusion (our own horizon search after Jimenez et al. 2016)
d3d8on11_shader(shaders/ao.hlsl vs_full vs_4_0 ao_vs)
d3d8on11_shader(shaders/ao.hlsl ps_depth ps_4_0 ao_depth_ps)
d3d8on11_shader(shaders/ao.hlsl ps_depth_ms ps_5_0 ao_depth_ms_ps)
d3d8on11_shader(shaders/ao.hlsl ps_main ps_5_0 ao_main_ps)
d3d8on11_shader(shaders/ao.hlsl ps_denoise ps_4_0 ao_denoise_ps)
d3d8on11_shader(shaders/ao.hlsl ps_apply ps_5_0 ao_apply_ps)
d3d8on11_shader(shaders/ao.hlsl ps_apply_px_ms ps_5_0 ao_apply_px_ms_ps)
d3d8on11_shader(shaders/ao.hlsl ps_apply_ms ps_5_0 ao_apply_ms_ps)
# F7 chunk 2: normal maps on units and buildings (the fixed-function twins; shader model 5 for the extra interpolants)
d3d8on11_shader(shaders/ff.hlsl vs_main_nm vs_5_0 ff_vs_nm)
d3d8on11_shader(shaders/ff.hlsl ps_main_nm ps_5_0 ff_ps_nm)
d3d8on11_shader(shaders/ff.hlsl ps_main_nm1 ps_5_0 ff_ps_nm1)
d3d8on11_shader(shaders/ff.hlsl ps_main_nm2 ps_5_0 ff_ps_nm2)
# F8: water (the depth resolve at the first marked water draw of an armed WATER pass; the trapezoid and river water shaders)
d3d8on11_shader(shaders/waterresolve.hlsl vs_resolve vs_4_0 water_vs)
d3d8on11_shader(shaders/waterresolve.hlsl ps_resolve ps_4_0 water_resolve_ps)
d3d8on11_shader(shaders/waterresolve.hlsl ps_resolve_ms ps_5_0 water_resolve_ms_ps)
d3d8on11_shader(shaders/water.hlsl ps_water_trapezoid ps_4_0 water_trapezoid_ps)
d3d8on11_shader(shaders/water.hlsl ps_water_river ps_4_0 water_river_ps)
# F9: temporal anti-aliasing (the closest depth, the blend, the write-back)
d3d8on11_shader(shaders/taa.hlsl vs_main vs_4_0 taa_vs)
d3d8on11_shader(shaders/taa.hlsl ps_depth ps_4_0 taa_depth_ps)
d3d8on11_shader(shaders/taa.hlsl ps_depth_ms ps_5_0 taa_depth_ms_ps)
d3d8on11_shader(shaders/taa.hlsl ps_blend ps_4_0 taa_blend_ps)
d3d8on11_shader(shaders/taa.hlsl ps_write ps_4_0 taa_write_ps)
# F9 chunk 3: a moving mesh's redraw into the velocity target
d3d8on11_shader(shaders/taa.hlsl vs_velocity vs_4_0 taa_velocity_vs)
d3d8on11_shader(shaders/taa.hlsl ps_velocity ps_5_0 taa_velocity_ps)
d3d8on11_shader(shaders/taa.hlsl vs_velocity_skin vs_4_0 taa_velocity_skin_vs)
d3d8on11_shader(shaders/taa.hlsl vs_velocity_trees vs_4_0 taa_velocity_trees_vs)
d3d8on11_shader(shaders/taa.hlsl ps_reactive ps_4_0 taa_reactive_ps)
d3d8on11_shader(shaders/taa.hlsl ps_reactive_full ps_4_0 taa_reactive_full_ps)
# F9 chunk 3h: the reactive weight of a fixed-function draw blended by its source alpha (its own pixel's alpha)
d3d8on11_shader(shaders/ff.hlsl ps_main_reactive ps_4_0 ff_ps_reactive)
d3d8on11_shader(shaders/ff.hlsl ps_main_reactive1 ps_4_0 ff_ps_reactive1)
d3d8on11_shader(shaders/ff.hlsl ps_main_reactive2 ps_4_0 ff_ps_reactive2)
d3d8on11_shader(shaders/ff.hlsl vs_main vs_4_0 ff_vs)
d3d8on11_shader(shaders/ff.hlsl ps_main ps_4_0 ff_ps)
# M10b (G44): the same pixel shader for draws with at most one or two active texture stages
d3d8on11_shader(shaders/ff.hlsl ps_main1 ps_4_0 ff_ps1)
d3d8on11_shader(shaders/ff.hlsl ps_main2 ps_4_0 ff_ps2)
# M7: point sizes / point sprites and D3DRS_WRAPn
d3d8on11_shader(shaders/ff.hlsl gs_point gs_4_0 ff_gs_point)
d3d8on11_shader(shaders/ff.hlsl gs_wrap gs_4_0 ff_gs_wrap)
# Ports of the game's D3D8 shaders (legacy shader registry, d3d8on11_legacy.cpp)
foreach(entry ps_terrain ps_terrainnoise ps_terrainnoise2 ps_roadnoise2 ps_fterrain ps_fterrain0 ps_fterrainnoise ps_fterrainnoise2
        ps_trees ps_water_63222F72 ps_water_BD029646 ps_water_DFFC98B0 ps_monochrome ps_wave ps_swizzle)
    d3d8on11_shader(shaders/legacy.hlsl ${entry} ps_4_0 legacy_${entry})
endforeach()
d3d8on11_shader(shaders/legacy.hlsl vs_trees vs_4_0 legacy_vs_trees)
d3d8on11_shader(shaders/legacy.hlsl vs_wave vs_4_0 legacy_vs_wave)
# F7 chunk 3: the terrain ports' normal-mapped twins (shader model 5: vs_main_nm's outputs)
foreach(entry ps_terrain_nm ps_terrainnoise_nm ps_terrainnoise2_nm ps_roadnoise2_nm)
    d3d8on11_shader(shaders/legacy.hlsl ${entry} ps_5_0 legacy_${entry})
endforeach()

add_library(d3d8on11 STATIC)
target_sources(d3d8on11 PRIVATE ${D3D8ON11_SRC} ${D3D8ON11_SHADER_HEADERS} shaders/selftest.hlsl shaders/ff.hlsl shaders/legacy.hlsl shaders/blit.hlsl shaders/gamma.hlsl shaders/scenedepth.hlsl shaders/worldtarget.hlsl shaders/pixelhistory.hlsl shaders/post.hlsl shaders/smaa.hlsl shaders/renderscale.hlsl shaders/hdrpost.hlsl shaders/shadow.hlsl shaders/softparticle.hlsl shaders/ao.hlsl shaders/water.hlsl shaders/waterresolve.hlsl shaders/taa.hlsl)
set_source_files_properties(shaders/selftest.hlsl shaders/ff.hlsl shaders/legacy.hlsl shaders/blit.hlsl shaders/gamma.hlsl shaders/scenedepth.hlsl shaders/worldtarget.hlsl shaders/pixelhistory.hlsl shaders/post.hlsl shaders/smaa.hlsl shaders/renderscale.hlsl shaders/hdrpost.hlsl shaders/shadow.hlsl shaders/softparticle.hlsl shaders/ao.hlsl shaders/water.hlsl shaders/waterresolve.hlsl shaders/taa.hlsl PROPERTIES HEADER_FILE_ONLY TRUE)
target_include_directories(d3d8on11 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(d3d8on11 PRIVATE ${D3D8ON11_SHADER_OUT})
# d3d8.h and the IID_IDirect3D8 / IID_IDirect3DDevice8 GUIDs come from the DX8 SDK target.
# d3d11.dll and dxgi.dll are loaded at run time (no import libraries), so the default renderer never loads them.
target_link_libraries(d3d8on11 PUBLIC d3d8lib)
