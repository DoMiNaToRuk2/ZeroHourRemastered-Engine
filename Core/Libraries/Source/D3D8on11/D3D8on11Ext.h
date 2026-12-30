/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// D3D8on11 W1 (docs\DX11_DESIGN.md section 5.6, PLAN.md "Next phase"): the private extension interface of the native
// renderer. The renderer features (F1-F9) reach the Direct3D 11 device through it and learn from the pass markers which
// part of the frame the game is drawing.
//
// IDirect3DDevice8::QueryInterface(IID_IRemasterD3D11Ext) on the native device (RemasterRenderer = DX11, the default)
// returns an IRemasterD3D11Ext*. It is not reference counted and stays valid while the IDirect3DDevice8 lives (Reset and
// a device loss keep it; the D3D11 device and context it hands out can change at a Reset, so ask for them each frame).
// Every other device (System32 D3D8, dgVoodoo, the d3d8proxy testing renderer, the automatic DX8 fallback) returns
// E_NOINTERFACE, so every feature turns itself off there and the DX8 path stays as it is.
//
// The markers change nothing by themselves: they record which pass the following D3D8 calls belong to. With -d3d8trace the
// log has the pass sequence of every frame (see NativeDevice8::NotePassFrame).

#pragma once

#include <d3d8.h>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

// {A3C1E5F2-7B4D-4C8E-9F10-2D6B8E4A1C37}
static const GUID IID_IRemasterD3D11Ext = { 0xa3c1e5f2, 0x7b4d, 0x4c8e, { 0x9f, 0x10, 0x2d, 0x6b, 0x8e, 0x4a, 0x1c, 0x37 } };

/// The interface version. A caller that needs more than it was built against checks Version().
/// 1: W1 (markers, native draws). 2: W2 (readable scene depth: RequestSceneDepth, GetSceneDepth, SetDebugView).
/// 3: W3 (the world target: SetWorldSettings, GetWorldInfo; the hdr debug view).
/// 4: Phase 6 prerequisite 2 (DropTextureCpuCopy: textures the game can reload give up their CPU copy).
/// 5: F1 (the post chain: RemasterPostSettings.postAA = RemasterPostAA, WorldSceneDone).
/// 6: W4 (render scale: RemasterWorldSettings.renderScale and lodBias; WorldSceneDone ends the scaled world).
/// 7: F2 (RemasterWorldSettings.sharpen: the scaled world's downsample sharpened at fractional scales).
/// 8: W3c/G53 (RemasterWorldSettings.msaaBlend: with MSAA the HDR world target's blends follow the 8-bit target's rule).
/// 9: F3 chunk 2 (tone mapping: the RemasterTonemap curves, RemasterHdrSettings / SetHdrSettings appended at the end; with a
///    curve the HDR world is written back at WorldSceneDone; the HDR world target with post-AA and with a render scale).
/// 10: F3 chunk 3 (bloom: RemasterHdrSettings.bloom and its fields accepted; the debug views BLOOM and BLOOM_SOURCE).
/// 11: F3 chunk 4 (tuning: RemasterHdrSettings.filmExposure, filmToe and bloomScatter in three former reserved fields; 0 = as
///     version 10, so a caller that leaves them 0 gets version 10's picture).
/// 12: W5/F5 chunk 2 (sun shadow maps: RemasterShadowSettings / SetShadowSettings and RemasterShadowFrame / SetShadowFrame
///     appended at the end; the debug view SHADOW).
/// 13: W5/F5 chunk 3 (soft and stable shadows: RemasterShadowSettings.filter 0 / 1 / 2 = soft / pcf / hard, softness, fit and
///     fitOffset, and RemasterShadowFrame.sunPosition, in former reserved fields; a version 12 renderer refuses them).
/// 14: W5/F5 chunk 4 (tuning: RemasterShadowSettings.model (physical darkness), length, terrain; RemasterShadowFrame.ambient and
///     diffuse, in former reserved fields; SetShadowFrame also inside TERRAIN (the terrain's depth copy only for an armed frame);
///     SetShadowCasterMode appended at the end: draws that do not cast, and draws that only cast).
/// 15: W5/F5 chunk 5 (SetShadowLights appended at the end: the frame's dynamic point lights (fires, explosions), whose light the
///     shadow never removes; the physical model keeps the map's shadow colour's hue, shadows the faces turned away from the sun as
///     the classic volumes do, and keeps a minimum strength on dim maps).
/// 16: F6 (soft particles: RemasterSoftParticleSettings / SetSoftParticleSettings, SetSoftParticleFrame and SetSoftParticleClass
///     appended at the end; the debug views SOFT_DEPTH and SOFT_FADE (6 and 7)).
/// 17: F4 chunk 2 (screen-space ambient occlusion: RemasterAoSettings / SetAoSettings and RemasterAoFrame / SetAoFrame appended at
///     the end; the debug views AO and AO_RAW (8 and 9)). F4 chunk 3 (still version 17, never shipped before it): the
///     settings' edgeFade (in place of a reserved field) and REMASTER_AO_FLAG_MULTI_BOUNCE, WriteAoDepth appended.
/// 18: F7 chunk 2 (normal maps on units and buildings: RemasterNormalMapSettings / SetNormalMapSettings and SetNormalMapFrame
///     appended at the end; the debug views NORMALS and NM_COVERAGE (10 and 11; 8 and 9 are F4's)). F7 chunk 3 (the terrain, before
///     version 18 lands): RemasterNormalMapSettings.terrain (was reserved[0]), SetNormalMapTerrainLights appended, SetNormalMapFrame
///     also arms TERRAIN; chunk 3b: SetNormalMapTerrainClass appended (roads, 3-way blend tiles); chunk 4:
///     RemasterNormalMapSettings.specular (was reserved[0]), SetCompanionRoughness appended; chunk 5a: the debug view NM_SPECULAR (15).
/// 19: F8 chunk 2 (water: RemasterWaterSettings / SetWaterSettings, RemasterWaterFrame / SetWaterFrame and SetWaterDraw appended
///     at the end, after F4's (17) and F7's (18) calls; chunk 3b: SetWaterSky and the debug views WATER_DEPTH, WATER_REFLECT
///     and WATER_FOAM (12-14); chunk 3c: WaterDrawsShaded).
/// 20: F9 (temporal anti-aliasing: RemasterTaaSettings / SetTaaSettings, SetTaaFrame and (chunk 3) RemasterTaaObject /
///     SetTaaObject appended at the end).
/// 21: look track (renderer lighting options): RemasterHdrSettings.grade (the stronger colour grade, 0..1, in the last reserved
///     field; 0 = version 20's picture; a version 20 renderer refuses anything but 0 in it); RemasterLookSettings / SetLookSettings
///     appended at the end (the low evening sun's colour and moving cloud shadows, both in the sun shadow map's pass).
/// 22: fx track (lit particles: RemasterFxSettings / SetFxSettings and RemasterFxFrame / SetFxFrame appended at the end).
/// 23: fog track (distance and low height haze: RemasterFogFrame / SetFogFrame appended at the end).
/// 24: heat haze track (shimmering air over heat sources: RemasterHazeFrame / SetHazeFrame appended at the end).
/// 25: sky track (a sky and far land where nothing of the map is drawn: RemasterSkyFrame / SetSkyFrame appended at the end).
/// 26: small visuals track (hemisphere sky / ground ambient, alpha to coverage: RemasterSmallVisSettings / SetSmallVisSettings appended at the end;
///     team colour glow maps: SetCompanionTeamGlow appended after it).
/// 27: cloudcore track (volumetric clouds: RemasterCloud / RemasterCloudFrame / SetCloudFrame appended at the end).
/// 28: dncore track (day and night cycle: RemasterDayNightFrame / SetDayNightFrame appended at the end).
/// 29: dnlights track (night lights: RemasterNightLight / RemasterNightLightFrame / SetNightLightFrame appended at the end).
/// 30: prewarm (PrepareFeatures appended at the end: the lit particles', scene lights', heat haze's and night lights' objects made while a
///     map loads instead of at their first use in the match).
/// 31: water bed (RemasterWaterBed / SetWaterBed appended at the end: the map's smoothed standing-water depth and distance to the
///     shore, made once per map, for the water's colour: one smooth gradient from the beach to open water).
/// 32: terrain normals (RemasterTerrainNormals / SetTerrainNormals appended at the end: the height map's smooth vertex normals, made
///     once per map, so the sun shadow map's receivers shade the terrain by its smooth slope instead of each triangle's own).
/// 33: soft terrain shadows (RemasterTerrainNormals.heights appended: the height map's heights; REMASTER_SHADOW_TERRAIN_MESH: the
///     height map's own draws. With the heights the terrain shadows itself and everything on it from its smooth height field, with a
///     penumbra that widens with the distance to the hill, instead of the height map's triangles in the shadow map).
#define REMASTER_D3D11_EXT_VERSION 33

/// The passes of a frame. WORLD is the 3D world of the tactical view (W3DDisplay::draw's drawViews(); also the menus' shell
/// map); the UI, mouse, videos and letterbox follow it outside any pass. The others nest inside WORLD in this order (from
/// RTS3DScene): TERRAIN (the height map, drawn first), OPAQUE (non-stencil shadow decals, opaque meshes, occluded objects,
/// trees, stencil shadows), WATER (the static sort lists), TRANSLUCENT (translucent meshes without per-polygon sorting),
/// PARTICLES (particles, heat-haze smudges and the sorted translucent polygons).
enum RemasterPass
{
	REMASTER_PASS_WORLD = 0,
	REMASTER_PASS_TERRAIN,
	REMASTER_PASS_OPAQUE,
	REMASTER_PASS_WATER,
	REMASTER_PASS_TRANSLUCENT,
	REMASTER_PASS_PARTICLES,
	REMASTER_PASS_COUNT
};

/// What the renderer knows about the pass the game is in (GetPassState).
struct RemasterPassState
{
	UINT size;	///< sizeof(RemasterPassState), set by the caller
	UINT openPasses;	///< bit (1 << RemasterPass) for every pass begun and not yet ended
	int innermost;	///< the pass begun last that is still open, -1 = none
	BOOL worldOnBackBuffer;	///< the WORLD pass began with the back buffer as the render target (a screen filter's
	                       	///< render-to-texture starts later, inside it: see targetIsBackBuffer)
	BOOL targetIsBackBuffer;	///< the current colour target is the back buffer
	UINT worldTargetChanges;	///< SetRenderTarget calls that changed the colour target inside WORLD in this frame
	UINT worldBackBufferReads;	///< back-buffer reads inside WORLD in this frame (heat haze's CopyRects, GetBackBuffer + LockRect)
	unsigned long long frame;	///< presents so far (the frame the markers belong to)
};

/// F1: the post-process anti-aliasing of the world (RemasterPostSettings.postAA).
enum RemasterPostAA
{
	REMASTER_POST_AA_OFF = 0,	///< nothing (the default; nothing that is drawn changes)
	REMASTER_POST_AA_FXAA = 1,	///< our own FXAA-style filter (shaders/post.hlsl): one full-screen pass
	REMASTER_POST_AA_SMAA = 2,	///< SMAA 1x, the reference's high preset (shaders/smaa.hlsl, MIT): three full-screen passes
	REMASTER_POST_AA_COUNT
};

/// Settings of the post-processing chain (SetPostSettings). Until version 4 the renderer only stored them (W1). From
/// version 5 (F1) postAA is applied: when the game reports the world's 3D scene complete (WorldSceneDone), the world's
/// picture in the back buffer (resolved first with MSAA) is anti-aliased and written back over it, before the drawables'
/// icon UI, the floating text and the UI are drawn, so those stay exactly as they are. MSAA is unchanged and combines
/// with it. With postAA = OFF nothing is made and nothing that is drawn changes.
struct RemasterPostSettings
{
	UINT size;	///< sizeof(RemasterPostSettings), set by the caller
	UINT postAA;	///< RemasterPostAA (0 = off); an unknown value is refused
	UINT reserved[6];	///< zero
};

/// W2: the scene depth (GetSceneDepth). The renderer makes it only while at least one caller has requested it
/// (RequestSceneDepth) or a debug view needs it; otherwise nothing at all is done and the picture is unchanged.
///
/// At the end of every OPAQUE pass inside WORLD whose depth target is the scene's depth buffer (the back buffer's automatic
/// depth/stencil, also when a screen filter draws the world into a texture), the depth buffer is converted into a single-
/// sample R32_FLOAT texture of view-space depth: with MSAA the closest of the pixel's samples (Texture2DMS), linearised with
/// the D3D8 projection and viewport that were current when OPAQUE began (the camera is applied inside the world pass, so
/// WORLD's begin is too early). Pixels no geometry covered hold the far plane. Terrain, opaque meshes, trees and shadow
/// decals are in it; water, translucent meshes and particles (drawn after OPAQUE) are not.
struct RemasterSceneDepth
{
	UINT size;	///< sizeof(RemasterSceneDepth), set by the caller
	BOOL valid;	///< linearDepth was written in the current frame (frame == the present count)
	unsigned long long frame;	///< the frame (presents so far) linearDepth was last written in
	ID3D11ShaderResourceView* linearDepth;	///< R32_FLOAT, single sample, width x height: view-space depth in world units
	ID3D11ShaderResourceView* rawDepth;	///< R24_UNORM_X8_TYPELESS view of the scene depth buffer itself (Texture2DMS when
	                                   	///< samples > 1); it cannot be read while the buffer is bound as the depth target
	UINT width, height, samples;
	float nearZ, farZ;	///< view-space depth of the projection's near and far planes
	float projection[16];	///< the D3D8 projection (row-major, D3DMATRIX order) the linearisation used
	float viewportMinZ, viewportMaxZ;	///< the D3D8 viewport's depth range it used
};

/// W2: the debug views (SetDebugView; testing aid -remasterDebugView). They draw over the world at the end of WORLD, so the
/// UI stays on top.
enum RemasterDebugView
{
	REMASTER_DEBUG_VIEW_OFF = 0,
	REMASTER_DEBUG_VIEW_DEPTH = 1,	///< the scene depth: near light, far dark (middle grey = the depth at the screen centre), a line every 50 units,
	                              	///< pixels at the far plane (no geometry) dark blue
	REMASTER_DEBUG_VIEW_HDR = 2,	///< W3: the range of the HDR world target instead of the tonemapped world: pixels whose channels are all at most 1
	                            	///< in grey at half their brightness, pixels with a channel above 1 from red (just above) through orange and
	                            	///< yellow to white (8 and more); only with the HDR world target (RemasterHDR)
	REMASTER_DEBUG_VIEW_BLOOM = 3,	///< F3 chunk 3 (version 10): the bloom as it is added to the world (strength included), instead of the
	                              	///< world; only while the bloom runs (RemasterHdrSettings.bloom with a strength above 0)
	REMASTER_DEBUG_VIEW_BLOOM_SOURCE = 4,	///< F3 chunk 3 (version 10): the bloom's source (the thresholded half-size prefilter, before
	                                     	///< the blur), instead of the world; only while the bloom runs
	REMASTER_DEBUG_VIEW_SHADOW = 5,	///< W5/F5 chunk 2 (version 12): the shadow map's multiplier in grey instead of the world under it (white = lit),
	                               	///< written where the shadows are applied (the end of OPAQUE), so water, effects and the UI are drawn over it
	REMASTER_DEBUG_VIEW_SOFT_DEPTH = 6,	///< F6 (version 16): the depth the soft particles fade against (the closest sample of each pixel; blue where
	                                   	///< the pixel's samples span more than one unit: MSAA edges), drawn over the world at the end of WORLD;
	                                   	///< only in frames with a soft particle draw
	REMASTER_DEBUG_VIEW_SOFT_FADE = 7,	///< F6 (version 16): soft particle draws output their fade instead of their colour (red where faded
	                                  	///< away, green where at full strength), in their own blend
	REMASTER_DEBUG_VIEW_AO = 8,	///< F4 chunk 2 (version 17): the ambient occlusion's final multiplier in grey instead of the world under it
	                           	///< (white = unoccluded), written at OPAQUE's end, so water, effects and the UI are drawn over it
	REMASTER_DEBUG_VIEW_AO_RAW = 9,	///< F4 chunk 2 (version 17): the same before the denoise
	REMASTER_DEBUG_VIEW_NORMALS = 10,	///< F7 chunk 2 (version 18): the normal-mapped draws output their view-space normal as colour
	REMASTER_DEBUG_VIEW_NM_COVERAGE = 11,	///< F7 chunk 2 (version 18): the normal-mapped draws tinted green (every other draw classic)
	REMASTER_DEBUG_VIEW_WATER_DEPTH = 12,	///< F8 chunk 3b (version 19): armed water draws output the depth under the surface in grey (white = 40
	                                     	///< units or more), red where an object is under the water (the visibility clamp), cyan in the soft edge
	REMASTER_DEBUG_VIEW_WATER_REFLECT = 13,	///< F8 chunk 3b: armed water draws output the screen reflection times its confidence; where it found
	                                       	///< nothing, dark magenta (the sky would be used)
	REMASTER_DEBUG_VIEW_WATER_FOAM = 14,	///< F8 chunk 3b: armed water draws output the foam (white) inside its band (dark blue)
	REMASTER_DEBUG_VIEW_NM_SPECULAR = 15,	///< F7 chunk 5a (version 18): the normal-mapped draws output only their sun specular (black
						///< where none)
	REMASTER_DEBUG_VIEW_COUNT
};

/// W3: what the world (the WORLD pass) is drawn into (SetWorldSettings).
///
/// With BACKBUFFER (the default) the world is drawn into the back buffer itself, exactly as before W3. Otherwise, when WORLD
/// begins on the back buffer, the back buffer's contents are copied into a separate world target of the same size and
/// multisample count (sharing the scene's depth buffer), every D3D8 draw and clear of "the back buffer" inside WORLD goes
/// into that target, and when WORLD ends it is written back to the back buffer through the tonemap; the UI is then drawn
/// over it at its exact original pixels. Every D3D8 read of the back buffer while WORLD is drawn into the world target
/// (the heat haze's CopyRects, GetBackBuffer + LockRect or CopyRects for screenshots and frame captures, the first
/// GetFrontBuffer) first gets an 8-bit picture of the world target through one conversion blit (values above 1 clamped),
/// and a D3D8 write into the back buffer then is copied into the world target, so they see and change what they would see
/// and change without it. A world drawn into a texture (a screen filter's render-to-texture) stays in that texture.
enum RemasterWorldTarget
{
	REMASTER_WORLD_TARGET_BACKBUFFER = 0,	///< the back buffer itself (the default; nothing changes)
	REMASTER_WORLD_TARGET_LDR = 1,	///< a separate B8G8R8A8 target (testing aid: must give the same picture as BACKBUFFER)
	REMASTER_WORLD_TARGET_HDR = 2,	///< a separate R16G16B16A16_FLOAT target (RemasterHDR): colours above 1 survive until WORLD ends
	REMASTER_WORLD_TARGET_COUNT
};

/// W3: how the world target is written to the back buffer when WORLD ends (after the exposure).
/// F3 (version 9, docs\DX11_DESIGN.md sections 0.64 and 0.65): every value but NEUTRAL is a curve of the HDR world target
/// (REMASTER_WORLD_TARGET_HDR only; refused with another target). With a curve the HDR world is written back where the game
/// reports the 3D scene complete (WorldSceneDone), so the drawables' health bars, floating text and everything after them are
/// drawn into the 8-bit back buffer untouched; when WorldSceneDone never comes, WORLD's end writes it back (counted, logged
/// once). NEUTRAL keeps W3's write-back at WORLD's end (RemasterHDR alone, unchanged). The curves work on the encoded colour
/// the game blends in, per channel, then RemasterHdrSettings.tonemapStrength blends the plain clamp (0) with the curve (1).
enum RemasterTonemap
{
	REMASTER_TONEMAP_NEUTRAL = 0,	///< none: the colour is clamped to 0..1, as the 8-bit back buffer clamps it (the classic picture)
	REMASTER_TONEMAP_CLAMP = 1,	///< the plain clamp, written back at WorldSceneDone (the "moved but neutral" case; also what the
	                           	///< game uses for the HDR world target with post-AA or a render scale and no curve)
	REMASTER_TONEMAP_ACES = 2,	///< classic-anchored: the identity up to the knee K (bit for bit the classic value), above it a
	                          	///< shoulder that maps [K, W] (W = the white point) onto [K, 1] with slope 1 at K (the extended
	                          	///< Reinhard curve in units of 1 - K); W and above give 1, as the 8-bit clip did
	REMASTER_TONEMAP_ACES_FULL = 3,	///< the filmic ACES fit (F3 chunk 5: the shipped "Film" look with filmExposure / filmToe) (Narkowicz 2015) in linear light (sRGB decoded and
	                               	///< encoded again), exposure matched so mid-grey 0.18 stays 0.18; darker shadows, richer colour
	REMASTER_TONEMAP_HUE = 4,	///< testing aid: ACES's shoulder on the largest channel, the ratios of the channels kept
	REMASTER_TONEMAP_COUNT
};

/// W3: with MSAA, how the world target's samples reach the back buffer when it is written back (and when a reader inside
/// WORLD gets its 8-bit picture). Each sample by itself is right: the back buffer's own (gamma-correct) resolve then treats
/// the world's edges exactly as it treats an 8-bit world's (self-test rt_world.msaa_edge). AVERAGE (the plain average of
/// the pixel's samples in all of them) is a testing aid: measured in section 0.39, it moves the edges further from the
/// 8-bit world's picture, in the self-test and in game.
enum RemasterWorldResolve
{
	REMASTER_WORLD_RESOLVE_AUTO = 0,	///< PER_SAMPLE
	REMASTER_WORLD_RESOLVE_PER_SAMPLE = 1,	///< every sample by itself (the back buffer's resolve then decides)
	REMASTER_WORLD_RESOLVE_AVERAGE = 2,	///< the plain average of the pixel's samples, in all of them (testing aid)
	REMASTER_WORLD_RESOLVE_COUNT
};

/// W3c (G53, version 8, docs\DX11_DESIGN.md section 0.57): with MSAA, how a blended draw into the HDR world target treats a
/// pixel whose samples it covers all (every sample inside the primitive and passing the depth and stencil tests). Measured
/// with the self-test (rt_world.blendrule): the 8-bit target (the back buffer, the LDR twin, NVIDIA's D3D8 driver) blends
/// such a pixel once, with the average of its samples as the destination, and writes the one result into all of them; a
/// pixel the draw covers only partly is blended sample by sample. The float target blends every sample by itself. For a
/// blend that is linear in the destination the average of the per-sample results is the result of the average, so after
/// such a draw every pixel it covered fully is set to its own average (two more passes of the draw's primitives). On this
/// PC's GPU a few fully covered pixels on triangle edges (about one in ten) are still blended sample by sample by the 8-bit
/// target; which ones is not visible to an application, so those stay different.
enum RemasterWorldMsaaBlend
{
	REMASTER_WORLD_MSAA_BLEND_AUTO = 0,	///< PIXEL
	REMASTER_WORLD_MSAA_BLEND_PIXEL = 1,	///< the 8-bit rule for the stencil-tested blends and the multiplies (a DESTCOLOR /
	                                    	///< INVDESTCOLOR factor, or ZERO with SRCCOLOR / INVSRCCOLOR: the stencil shadows, the
	                                    	///< shroud, projected shadows); the many small blends (particles, alpha) per sample
	REMASTER_WORLD_MSAA_BLEND_SAMPLE = 2,	///< every sample by itself (the float target's own blend, section 0.39; testing aid)
	REMASTER_WORLD_MSAA_BLEND_ALL = 3,	///< the 8-bit rule for every blend linear in the destination (testing aid: its cost)
	REMASTER_WORLD_MSAA_BLEND_COUNT
};

/// W3: the world target's settings (SetWorldSettings). They take effect at the next WORLD begin.
///
/// W4 (version 6, docs\DX11_DESIGN.md section 0.50): renderScale above 1 draws the world's 3D scene into an 8-bit target of
/// renderScale x the back buffer's size (rounded to whole pixels; the back buffer's sample count and the scene's MSAA
/// quality, with its own depth/stencil buffer), whatever the target is (BACKBUFFER or LDR; HDR with a render scale is
/// refused, except with a curve (F3, version 9: an R16G16B16A16_FLOAT scaled world, downsampled into a 1x float intermediate
/// that the curve writes back; at every scale and sample count, its memory measured in docs\DX11_DESIGN.md section 0.65)). While it is bound in the back buffer's place the renderer scales the D3D11 viewport and the Clear
/// rectangles (XYZRHW vertices, point sizes and the D3D8 half-pixel offset are converted with the D3D8 viewport, so they land
/// on the same picture positions at the larger size) and adds lodBias to every texture stage's mip LOD bias. The D3D8 state
/// the game sets and reads back (GetViewport, the surfaces' sizes) is never scaled. The scaled world is downsampled into the
/// back buffer (an area-weighted box filter, averaged in linear light where the GPU resolves MSAA gamma-correctly) when the
/// 3D scene is complete (WorldSceneDone), or when WORLD ends if that never came; what is drawn after it (the drawables'
/// icon UI, floating text, the UI, the mouse) is drawn at its original size and pixels. A read of the back buffer inside the
/// scaled world gets the downsampled picture first; a write into it is upsampled (nearest) into the scaled world.
struct RemasterWorldSettings
{
	UINT size;	///< sizeof(RemasterWorldSettings), set by the caller
	UINT target;	///< RemasterWorldTarget
	UINT tonemap;	///< RemasterTonemap
	float exposure;	///< the world's colour is multiplied by this before the tonemap (1 = unchanged; > 0)
	UINT resolve;	///< RemasterWorldResolve (0 = AUTO)
	float renderScale;	///< version 6 (W4): 0 or 1 = off (the default); 1 < s <= 2 = the world drawn at s x the back buffer's size
	float lodBias;	///< version 6 (W4): added to every texture stage's mip LOD bias while the scaled world is bound (-4..4; the
	              	///< game passes -log2(renderScale) unless the testing aid -remasterRenderScaleLodBias says otherwise)
	float sharpen;	///< version 7 (F2): 0 (the default) = the plain area-weighted downsample; 0 < x <= 1 = the downsample at the scene's
	              	///< end (and for a read of the back buffer inside the scaled world) followed by a contrast-adaptive sharpen of
	              	///< that strength (above 0.8 it acts as 0.8, where each neighbour's weight reaches 0.2; each window pixel
	              	///< against its four neighbours, in the encoded colour; a flat area stays
	              	///< exactly flat). The game passes min(0.3, 0.4 x (2 - renderScale)): 0.2 at 1.5, 0 at 2 (docs\DX11_DESIGN.md
	              	///< section 0.54). Ignored (stored as 0) without a render scale.
	UINT msaaBlend;	///< version 8 (G53): RemasterWorldMsaaBlend (0 = AUTO); only the HDR world target with MSAA uses it
};

/// F3 (version 9, SetHdrSettings): the settings of the curve (and, from version 10, the bloom) of the HDR world target. They
/// take effect at the next write-back. The defaults (until the game sets them): strength 1, knee 0.85, white point 2.5, no bloom.
/// Version 10 (F3 chunk 3, docs\DX11_DESIGN.md section 0.66): the bloom runs with a curve (RemasterWorldSettings.tonemap not
/// NEUTRAL; the game sets CLAMP for a bloom without a curve) when bloom is 1 and bloomStrength is above 0; otherwise its passes
/// are not run at all. It is built from the HDR world where the 3D scene is complete (before any UI): a half-size
/// R11G11B10_FLOAT prefilter (each texel = 2 x 2 pixels x every sample, exposure applied, a soft threshold on the largest
/// channel, Karis-weighted 1 / (1 + luma) against single-pixel sparks), bloomLevels levels in all (the prefilter and a 13-tap
/// downsample per level), a 3 x 3 tent upsample added level by level, and it is added to every sample before the curve:
/// out = Curve(exposure x hdr + bloomStrength x bloom / bloomLevels). The bloom fields are checked only when bloom is 1.
struct RemasterHdrSettings
{
	UINT size;	///< sizeof(RemasterHdrSettings), set by the caller
	float tonemapStrength;	///< 0..1: the plain clamp (0) blended with the curve (1)
	float knee;	///< REMASTER_TONEMAP_ACES / HUE: the knee K, 0.5..0.99 (the curve is the identity up to it)
	float whitePoint;	///< REMASTER_TONEMAP_ACES / HUE: the white point W, above 1 and up to 64 (W and above map to 1)
	UINT bloom;	///< version 10: 0 = off, 1 = on (version 9 refused anything but 0)
	float bloomStrength;	///< version 10: 0..2 (0 = the passes are not run)
	float bloomThreshold;	///< version 10: 0.1..16, on the largest channel after the exposure (1 = only what the 8-bit target clipped)
	float bloomKnee;	///< version 10: 0..1, the soft start above the threshold as a fraction of it (0 = hard: max - threshold)
	UINT bloomLevels;	///< version 10: 3..7 levels (the radius; 0 = 6)
	// Version 11 (F3 chunk 4, docs\DX11_DESIGN.md section 0.67): three former reserved fields; 0 = version 10's picture (a version
	// 10 renderer refuses anything but 0 in them). Checked whatever bloom is.
	float filmExposure;	///< REMASTER_TONEMAP_ACES_FULL: an exposure compensation in stops, -2..2, applied in linear light before the
	                   	///< filmic fit (0 = the mid-grey-matched exposure of version 9)
	float filmToe;	///< REMASTER_TONEMAP_ACES_FULL: 0..1, lifts the fit's toe (the fit's linear term moved from 0.03 towards 0.14, its
	              	///< exposure solved again so mid-grey stays put): shadows and dark mid-tones keep more of the classic level (0 = the fit)
	float bloomScatter;	///< bloom: 0 (= 1) or 0.5..2, the weight of each coarser level against the one above it in the upsample (level k
	                   	///< counts scatter^k; above 1 = a wider, softer glow); the composite divides by the sum of the weights
	float grade;	///< version 21 (look track): 0..1, the stronger colour grade after the curve (more contrast, darker shadows, warmer
	            	///< mid-tones and highlights, a little more saturation); 0 = none (version 20's picture). The 3D world only, any curve
};

/// W3: the world target as it is now (GetWorldInfo).
struct RemasterWorldInfo
{
	UINT size;	///< sizeof(RemasterWorldInfo), set by the caller
	UINT target;	///< the RemasterWorldTarget in use (BACKBUFFER also when a separate target could not be made)
	BOOL active;	///< WORLD is open and is being drawn into the world target
	ID3D11ShaderResourceView* color;	///< the world target (Texture2DMS when samples > 1), null with BACKBUFFER; not AddRef'd,
	                                	///< valid until the next Reset or device loss; it cannot be read while it is bound
	UINT format;	///< its DXGI_FORMAT (0 with BACKBUFFER)
	UINT width, height, samples;	///< the world target's size (W4: renderScale x the back buffer's with a render scale)
	unsigned long long worldPasses;	///< WORLD passes drawn into the world target so far
	unsigned long long backBufferReads;	///< back-buffer reads converted from the world target so far (heat haze, captures)
};

/// W5/F5 (version 12, docs\DX11_DESIGN.md section 0.70): the sun shadow map's settings (SetShadowSettings). With enabled 0 (the
/// default) nothing is recorded or drawn and SetShadowFrame refuses every frame, so the picture is the classic one.
struct RemasterShadowSettings
{
	UINT size;	///< sizeof(RemasterShadowSettings), set by the caller
	UINT enabled;	///< 0 = off, 1 = on
	UINT mapSize;	///< the shadow map's width and height: 0 = 4096; else 1024, 2048, 4096 or 8192
	float darkness;	///< 0..1.5: the shadow's strength against the map's classic shadow colour (1 = the classic darkening on sunlit flat ground)
	float depthBias;	///< the receivers' depth bias along the light in world units, 0..16 (0 = the default 0.6)
	float normalBias;	///< the receivers' offset along their normal in shadow-map texels, 0..8 (0 = the default 1.5)
	float slopeBias;	///< the casters' slope-scaled depth bias, 0..16 (0 = the default 2)
	UINT filter;	///< version 13: 0 = soft (contact-hardening: sharp where an object meets the ground, softer with the distance from its
	            	///< caster), 1 = pcf (a fixed soft edge), 2 = hard (chunk 2's 2 x 2 hardware comparison filter); anything else is refused
	float softness;	///< version 13: 0..2, the penumbra's scale (0 = a one-texel anti-aliased edge; the game's default 1)
	UINT fit;	///< version 13: 0 = stable (the classic point sun's projection onto the ground plane, its texel grid fixed in the world,
	         	///< the box snapped to whole texels and its size to steps); 1 = chunk 2's fit (testing aid: an orthographic box
	         	///< refitted every frame without snapping, and the hard filter)
	float fitOffset[2];	///< version 13, testing aid: world units added to the fit's placement only (the shimmer test: with fit 0 the picture
	                   	///< must not change); 0 normally, each -64..64
	UINT model;	///< version 14: 0 = classic (a shadowed pixel x (1 - darkness (1 - the map's shadow colour))); 1 = physical (x 1 - darkness
	           	///< (1 - (A + D (1 - s) N.L) / (A + D N.L)) per channel, from RemasterShadowFrame.ambient and diffuse; the terrain with a flat N.L)
	float length;	///< version 14: 0.5..2, the shadows' length (the sun's horizontal distance scaled about the ground under the screen's
	             	///< centre; 0 = 1, the map's sun); render only, the game's light is not changed
	UINT terrain;	///< version 14: 1 = the terrain (every caster-like draw of the TERRAIN pass of an armed frame) casts too; 0 = it does not
	UINT edges;	///< weak-PC option (RemasterShadowQuality = Low): with MSAA, 0 = fine (pixels on object outlines shaded per sample), 1 = simple
	           	///< (every pixel shaded once; slightly rougher shadow edges along outlines, much cheaper on weak GPUs)
	UINT reserved[1];	///< zero
};

/// W5/F5 (version 12): one frame's sun and fit (SetShadowFrame), given inside the OPAQUE pass of a WORLD pass, before its first draw.
struct RemasterShadowFrame
{
	UINT size;	///< sizeof(RemasterShadowFrame), set by the caller
	float sunDirection[3];	///< world space (z up), from the ground towards the sun; normalised by the renderer; z must be above 0
	float shadowColor[3];	///< the map's classic shadow colour, 0..1 per channel: the multiplier of a shadowed sunlit flat surface at darkness 1
	float groundMinZ, groundMaxZ;	///< the terrain's lowest and highest point (world units)
	float casterHeight;	///< how far above groundMaxZ casters reach (0 = 200)
	float sunPosition[3];	///< version 13: the classic shadows' sun, a point (W3DShadowManager's LightPosWorld, 10000 units away), so each
	                     	///< object's shadow points away from it as its classic volume does; all 0 = a sun infinitely far along sunDirection.
	                     	///< Must lie above groundMaxZ + casterHeight
	UINT ambient;	///< version 14: the objects' ambient light, 0x00RRGGBB (the physical model; 0 with model 0)
	UINT diffuse;	///< version 14: the sun's diffuse light, 0x00RRGGBB (the physical model; 0 with model 0)
	UINT reserved[1];	///< zero
};

/// W5/F5 chunk 4 (version 14): SetShadowCasterMode's values.
enum RemasterShadowCasterMode
{
	REMASTER_SHADOW_CAST = 0,	///< the default: drawn, and cast while a frame is armed (if the draw qualifies)
	REMASTER_SHADOW_NO_CAST = 1,	///< drawn, never cast (infantry that keep their classic decal)
	REMASTER_SHADOW_CAST_ONLY = 2,	///< never drawn into the target; cast while a frame is armed (objects just off screen whose shadow
	                              	///< can reach into the view)
	REMASTER_SHADOW_TERRAIN_MESH = 3,	///< version 33: the height map's own draws: cast as REMASTER_SHADOW_CAST, except while the renderer
	                                 	///< shadows the terrain from the heights (RemasterTerrainNormals.heights), then never
};

/// W5/F5 chunk 5 (version 15): one dynamic point light of the frame (SetShadowLights), as the terrain's dynamic lighting uses it
/// (W3DDynamicLight): full strength within innerRange, fading linearly to nothing at outerRange.
struct RemasterShadowLight
{
	float position[3];	///< world space
	float innerRange, outerRange;	///< world units; outerRange > innerRange >= 0
	float diffuse[3];	///< 0..8 per channel (x N.L)
	float ambient[3];	///< 0..8 per channel
};

/// W5/F5 chunk 5 (version 15): the most lights SetShadowLights takes.
#define REMASTER_SHADOW_MAX_LIGHTS 16

/// F6 (version 16): the classes of particle draws the game marks (SetSoftParticleClass). 0 = not a soft particle (every other draw).
enum RemasterSoftParticleClass
{
	REMASTER_SOFT_NONE = 0,
	REMASTER_SOFT_BILLBOARD = 1,	///< camera-facing particle quads (smoke, dust, fire, explosions, sparks)
	REMASTER_SOFT_STREAK = 2,	///< streaks (missile and jet trails)
	REMASTER_SOFT_VOLUME = 3,	///< the layers of volume particles
	REMASTER_SOFT_CLASS_COUNT
};

/// F6: RemasterSoftParticleSettings.curve, the shape of the fade over its length.
enum RemasterSoftParticleCurve
{
	REMASTER_SOFT_CURVE_LINEAR = 0,
	REMASTER_SOFT_CURVE_SMOOTH = 1,	///< smoothstep
	REMASTER_SOFT_CURVE_CONTRAST = 2,	///< the contrast curve (a steeper middle, soft ends)
	REMASTER_SOFT_CURVE_COUNT
};

/// F6: RemasterSoftParticleSettings.depthRule, which of an MSAA pixel's depth samples the particle fades against.
enum RemasterSoftParticleDepthRule
{
	REMASTER_SOFT_DEPTH_MINMAX = 0,	///< the closest sample if the particle is in front of all of them, else the farthest (no halo at edges)
	REMASTER_SOFT_DEPTH_CLOSEST = 1,	///< testing aid: the closest sample (halos at the edges of objects in front of the particle)
	REMASTER_SOFT_DEPTH_FARTHEST = 2,	///< testing aid: the farthest sample
	REMASTER_SOFT_DEPTH_RULE_COUNT
};

/// F6 (version 16): the soft particles' settings (SetSoftParticleSettings). With enabled 0 (the default) nothing is made or
/// changed and SetSoftParticleFrame refuses every pass, so the picture is the classic one.
///
/// While a PARTICLES pass is armed (SetSoftParticleFrame), each draw the game marked with a class in `classes` that is blended
/// (additive, alpha, additive alpha, multiply or 2x modulate), depth-tested without depth writes, not alpha-tested, drawn with
/// fixed-function untransformed vertices into the scene's depth buffer, gets a pixel shader that fades its contribution by
/// the view-space distance d between the particle and the opaque scene behind it: f = curve(saturate(d / D)). D is
/// constDistance if it is above 0, else clamp(fade x the particle's size, minDistance, maxDistance) for billboards and volume
/// layers (the size from the quad's texture-coordinate derivatives) and the streaks' constant streakDistance. At f = 1 the
/// draw is exactly the classic one, at f = 0 it leaves the pixel unchanged: the fade only ever removes light or opacity.
/// The depth is made once per armed pass, at its first soft draw, from the scene's depth buffer at that moment.
struct RemasterSoftParticleSettings
{
	UINT size;	///< sizeof(RemasterSoftParticleSettings), set by the caller
	UINT enabled;	///< 0 = off, 1 = on, 2 = testing aid: the depth is made, nothing is softened (resolveonly)
	float fade;	///< 0.05..4: the fade length as a fraction of each particle's size
	float minDistance;	///< 0.1..100 world units: the shortest fade length
	float maxDistance;	///< minDistance..400 world units: the longest
	float constDistance;	///< 0 = the size-aware length; else 0.1..400 world units for every soft draw (testing aid)
	float streakDistance;	///< 0.1..400 world units: the streaks' fade length (when constDistance is 0)
	UINT curve;	///< RemasterSoftParticleCurve
	UINT depthRule;	///< RemasterSoftParticleDepthRule
	UINT classes;	///< bit (1 << class) for each class that is softened (0 = none)
	float glowFloor;	///< 0..1: the least strength an additive draw (additive, screen, additive alpha: glows, fire, sparks) is faded to,
	                	///< f = max(f, glowFloor), so a glow sprite placed on or inside a model keeps at least that much (0 = no floor)
	UINT reserved[3];	///< zero
};

/// F4 (version 17, docs\DX11_DESIGN.md, the F4 plan): RemasterAoSettings.quality.
enum RemasterAoQuality
{
	REMASTER_AO_LOW = 0,	///< the occlusion at half resolution (a depth-aware upsample), 2 slices x 4 steps per side
	REMASTER_AO_HIGH = 1,	///< full resolution, 3 slices x 6 steps per side
	REMASTER_AO_QUALITY_COUNT
};

/// F4: RemasterAoSettings.model.
enum RemasterAoModel
{
	REMASTER_AO_MULTIPLY = 0,	///< the whole pixel is darkened by the occlusion (the classic SSAO look)
	REMASTER_AO_AMBIENT = 1,	///< only the ambient share of the pixel's light, A / (A + D N.L), from RemasterAoFrame's lights: strong in
	                        	///< shade, weak in direct sun
	REMASTER_AO_MODEL_COUNT
};

/// F4: RemasterAoSettings.flags.
#define REMASTER_AO_FLAG_NO_TERRAIN 0x1u	///< testing aid: the terrain receives no occlusion (it still occludes)
#define REMASTER_AO_FLAG_PIXEL_EDGES 0x2u	///< testing aid: with MSAA every sample takes its pixel's value (no per-sample pass on edges)
#define REMASTER_AO_FLAG_MULTI_BOUNCE 0x4u	///< F4 chunk 3: light bounced between nearby bright surfaces lifts their occlusion (Jimenez et al. 2016's
                                      	///< fit, the pixel's colour as its albedo), so snow and sand do not turn grey

/// F4 (version 17): the ambient occlusion's settings (SetAoSettings). With enabled 0 (the default) nothing is made or drawn and
/// SetAoFrame refuses every frame, so the picture is the classic one.
///
/// While a frame is armed (SetAoFrame), at OPAQUE's end (after the shadow map's multiply) the renderer reads the scene's depth
/// buffer, works out how much of each pixel's hemisphere the nearby geometry hides (a horizon search in a few screen-space
/// slices, cosine-weighted, after Jimenez et al. 2016; our own code), filters it with a depth-aware filter and multiplies the
/// world drawn so far by 1 - strength x (1 - visibility) (per sample on MSAA edges). Water, translucent meshes, particles, the
/// drawables' icon UI and the UI come later and are never darkened. The light the OPAQUE pass's additive draws added (glows,
/// burning decals) and depth-less overlays (the player-colour outline of units behind buildings) keep their light.
struct RemasterAoSettings
{
	UINT size;	///< sizeof(RemasterAoSettings), set by the caller
	UINT enabled;	///< 0 = off, 1 = on
	UINT quality;	///< RemasterAoQuality
	float strength;	///< 0..2 (1 = the full occlusion)
	float radius;	///< the occlusion's reach in world units, 2..64
	float falloff;	///< 0..1: the share of the radius over which distant occluders fade out (0 = a hard cut at the radius)
	float thickness;	///< 0 = off, else 1..1000 world units: an occluder more than this in front of the receiver counts less (none at twice it)
	UINT model;	///< RemasterAoModel
	UINT slices;	///< 0 = the quality's; else 1..8 screen-space directions per pixel
	UINT steps;	///< 0 = the quality's; else 1..16 samples per side of each direction
	UINT denoise;	///< 0..2 passes of the depth-aware filter
	UINT flags;	///< REMASTER_AO_FLAG_* (0 = the default)
	float edgeFade;	///< F4 chunk 3: 0..0.25, the share of the screen's smaller side over which the occlusion fades out towards the
	               	///< screen's edges (geometry entering the screen does not make the ground near the edge pop; 0 = none)
	UINT reserved[3];	///< zero
};

/// F4 (version 17): one frame's light (SetAoFrame), given inside the TERRAIN or OPAQUE pass of a WORLD pass.
struct RemasterAoFrame
{
	UINT size;	///< sizeof(RemasterAoFrame), set by the caller
	float sunDirection[3];	///< world space (z up), from the ground towards the sun (the ambient model's N.L); normalised by the renderer
	UINT ambient;	///< the objects' ambient light, 0x00RRGGBB (the ambient model)
	UINT diffuse;	///< the sun's diffuse light, 0x00RRGGBB (the ambient model)
	UINT reserved[4];	///< zero
};

/// F7 (version 18): where the normal-mapped draws take their normal from (RemasterNormalMapSettings.source).
enum RemasterNormalMapSource
{
	REMASTER_NM_SOURCE_FLAT = 0,	///< testing aid: (0, 0, 1) everywhere; the twins run and the picture is the classic one (the delta is exactly 0)
	REMASTER_NM_SOURCE_DERIVED = 1,	///< the stage-0 texture's own luminance as a height field (generated per pixel, nothing loaded)
	REMASTER_NM_SOURCE_BUMPS = 2,	///< testing aid: a fixed pattern of 8 x 8 domes per texture (orientation checks)
	REMASTER_NM_SOURCE_COUNT
};

/// F7 (version 18): the normal maps' settings (SetNormalMapSettings). With enabled 0 (the default) nothing is made or changed and
/// SetNormalMapFrame refuses every pass, so the picture is the classic one.
///
/// While an OPAQUE pass is armed (SetNormalMapFrame), each draw into the world that uses the fixed-function vertex path with
/// untransformed, lit vertices that carry a normal, a 2D texture on stage 0 with its coordinates straight from the vertex, no
/// blending, no geometry shader (point lists, D3DRS_WRAPn) and a triangle topology is drawn with a twin of the fixed-function
/// shaders (vs_main_nm, ps_main_nm*) that adds a per-pixel lighting delta to the vertex-lit diffuse colour: for each light,
/// diffuse x attenuation x (sat(Np.L) - sat(Ng.L)) x the material's diffuse, where Ng is the interpolated geometric normal and Np
/// the normal-mapped one (tangent frame from screen-space derivatives). A flat normal gives exactly the classic pixel.
struct RemasterNormalMapSettings
{
	UINT size;	///< sizeof(RemasterNormalMapSettings), set by the caller
	UINT enabled;	///< 0 = off, 1 = on
	UINT source;	///< RemasterNormalMapSource
	float strength;	///< 0..4: scales the tangent-space slope (1 = as made)
	float derivedScale;	///< 0..64: the derived source's height scale (slope per unit of luminance over 1/256 of the texture)
	UINT flipY;	///< 0 = DirectX green convention (+Y = +v), 1 = flipped (testing aid)
	UINT companions;	///< 1 = a draw whose stage-0 texture has a linked normal map (SetCompanionTextures) uses it instead of source
	UINT terrain;	///< F7 chunk 3: 1 = the terrain too (TERRAIN passes may be armed; the base terrain draws through the terrain.pso,
	             	///< terrainnoise.pso and terrainnoise2.pso ports get a twin); 0 = units and buildings only
	float specular;	///< F7 chunk 4: 0..1, the sun's specular on units and buildings whose texture has a linked roughness map
	               	///< (SetCompanionRoughness); 0 = none
	UINT reserved[1];	///< zero
};

/// F7 chunk 3 (version 18): the terrain's global lights (SetNormalMapTerrainLights). The game bakes the terrain's lighting into
/// its vertex colours on the CPU (ambient + sum of sat(N.L) x diffuse over these lights), so the renderer needs them to add the
/// per-pixel delta diffuse x (sat(Np.L) - sat(Ng.L)) to that colour.
struct RemasterNormalMapTerrainLights
{
	UINT size;	///< sizeof(RemasterNormalMapTerrainLights), set by the caller
	UINT count;	///< 0..3 lights used
	float toLight[3][4];	///< world space, from the ground towards each light (xyz, normalised by the renderer; w unused)
	float diffuse[3][4];	///< each light's diffuse colour (rgb 0..2; a unused)
	float texelWorld;	///< world units per texel of the terrain atlas at its full size (0.001..100; the classic 10 / 64)
	UINT reserved[3];	///< zero
};

/// F8 (version 19): the kinds of water draws the game marks (SetWaterDraw). 0 = not a water draw.
enum RemasterWaterDrawKind
{
	REMASTER_WATER_DRAW_NONE = 0,
	REMASTER_WATER_DRAW_TRAPEZOID = 1,	///< standing water (W3DWater drawTrapezoidWater, pixel shader DFFC98B0)
	REMASTER_WATER_DRAW_RIVER = 2,	///< rivers (W3DWater drawRiverWater, pixel shader 63222F72)
	REMASTER_WATER_DRAW_KIND_COUNT
};

/// F8: RemasterWaterSettings.parts, the parts of the new shading that are drawn (testing aid -remasterWaterParts; all by default).
enum RemasterWaterPart
{
	REMASTER_WATER_PART_DEPTH = 1,	///< depth colour (absorption along the view ray) and the soft shore edge
	REMASTER_WATER_PART_REFRACTION = 2,	///< the bed wobbles through the ripples
	REMASTER_WATER_PART_REFLECTION = 4,	///< Fresnel reflection of the sky
	REMASTER_WATER_PART_SPECULAR = 8,	///< the sun's glint on the ripples
	REMASTER_WATER_PART_SPARKLES = 16,	///< the classic sparkles (WaterSurfaceBubbles x noise) on top, at half strength
	REMASTER_WATER_PART_FOAM = 32,	///< chunk 3: shore and contact foam where the water is shallow
	REMASTER_WATER_PART_SHADOW = 64,	///< chunk 3: the surface's glint, reflection and colour darkened by the F5 shadow map (when it is on)
	REMASTER_WATER_PART_ALL = 127,
	REMASTER_WATER_PART_SHOREWAVES = 128,	///< RemasterShoreWaves (an extra, not in ALL): small waves rolling onto the shores of standing water
	REMASTER_WATER_PART_REFRACT2 = 256,	///< RemasterWaterRefraction (an extra, not in ALL): the bed and things under the water wobble with the waves (needs the part refraction)
	REMASTER_WATER_PART_EXTRAS = 128 | 256	///< the extras SetWaterSettings accepts on top of ALL
};

/// F8 chunk 3: RemasterWaterSettings.reflection
enum RemasterWaterReflection
{
	REMASTER_WATER_REFLECTION_SKY = 0,	///< the sky only (RemasterWaterReflection = Off: no screen reflection)
	REMASTER_WATER_REFLECTION_SCREEN = 1,	///< screen-space reflection of what is on screen, the sky where it finds nothing (the default)
	REMASTER_WATER_REFLECTION_PLANAR = 2,	///< not built: treated as SCREEN
};

/// F8 (version 19): the water's settings (SetWaterSettings). With enabled 0 (the default) nothing is made or changed and
/// SetWaterFrame refuses every frame, so the picture is the classic one.
struct RemasterWaterSettings
{
	UINT size;	///< sizeof(RemasterWaterSettings), set by the caller
	UINT enabled;	///< 0 = off, 1 = on
	float reflectionStrength;	///< 0..2 (1 = Schlick Fresnel, F0 0.02)
	float clarity;	///< 0..2: how far one sees into the water (1 = the default absorption; 0 = opaque at once)
	float waves;	///< 0..2: ripple strength and refraction wobble (0 = a flat mirror)
	UINT parts;	///< RemasterWaterPart bits (0 = only the classic colour, through the new composite)
	float foam;	///< chunk 3: 0..2, the shore foam band's depth as a multiple of half the map's TransparentWaterDepth (0 = no foam; chunk 3d)
	UINT reflection;	///< chunk 3: RemasterWaterReflection (0..2)
	UINT quality;	///< chunk 3: 0 = Medium (16 screen-reflection steps), 1 = High (32)
	UINT reserved[1];	///< zero
};

/// F8 (version 19): one frame's water inputs (SetWaterFrame), given at the TERRAIN pass's begin inside WORLD.
struct RemasterWaterFrame
{
	UINT size;	///< sizeof(RemasterWaterFrame), set by the caller
	float sunDirection[3];	///< world direction the sun's light travels (terrain light 0, TheGlobalData->m_terrainLightPos[0]), unit length
	float sunColor[3];	///< terrain light 0's diffuse colour (0..2)
	float ambient[3];	///< the terrain's ambient colour (0..2)
	float shoreDepth;	///< the map's TransparentWaterDepth (world units, 0..1000)
	float minOpacity;	///< the map's MinWaterOpacity (0..1)
	UINT additive;	///< the map uses additive water (AdditiveBlending)
	UINT featherLayers;	///< TheGlobalData->m_featherWater (0..5): only the first layer is drawn while armed; its alpha is that layer's
	float rain;	///< RemasterWaterRainRipples: the rain's strength on the water, 0..1 (0 = none: the picture is unchanged). Was reserved[0] (zero), so the size and older callers are unchanged
	UINT reserved[1];	///< zero
	float caustics;	///< RemasterWaterCaustics: the strength of the sunlight patterns on the bed of shallow water, 0..1 (0 = none: the picture is unchanged; the game folds the switch, the time of day and the weather into it). Was reserved[1] (zero), so the size and older callers are unchanged
};

/// F8 chunk 3b (version 19): the map's sky plane for the reflection (SetWaterSky): the classic reflected cloud layer of the time
/// of day (W3DWater's sky texture, its density, scroll and corner colours). Reflected rays that find nothing on screen read it
/// where they meet a plane `height` above the surface, faded into the sky gradient towards the horizon.
struct RemasterWaterSky
{
	UINT size;	///< sizeof(RemasterWaterSky), set by the caller
	IDirect3DBaseTexture8* texture;	///< a 2D texture of this device; the game keeps it alive while the frame is armed (not referenced)
	float texelsPerUnit;	///< texture coordinates per world unit (0..1]
	float scroll[2];	///< texture coordinates per second (u, v; -10..10)
	float height;	///< the plane's height above the water (world units, 10..10000)
	float tint[3];	///< the classic sky plane's mean corner colour (0..1)
	UINT reserved[2];	///< zero
};

/// Version 31: the map's water bed (SetWaterBed), made once per map by the game from its height map and standing water areas.
/// A grid of texels, texel (i, j) at world (origin[0] + i / texelsPerUnit, origin[1] + j / texelsPerUnit), two floats each: the
/// smoothed depth of standing water there (world units, 0 on land) and the smoothed distance to the nearest shore (world units).
/// The standing water's colour (its shelf, depth tint and darkening) reads it instead of the depth around each pixel: the maps'
/// flat stepped shallow sea floors shade as one smooth gradient. The waterline, foam, shore waves, caustics and clarity keep the
/// depth under each pixel.
struct RemasterWaterBed
{
	UINT size;	///< sizeof(RemasterWaterBed), set by the caller
	UINT width, height;	///< texels (1..2048 each)
	const float* texels;	///< width x height x 2 floats (row j = width texels), copied by the call
	float origin[2];	///< world x, y of texel (0, 0)
	float texelsPerUnit;	///< texels per world unit (0..1]
	UINT reserved[2];	///< zero
};

/// Version 32: the terrain's smooth normals (SetTerrainNormals), made once per map by the game from its height map as the classic
/// terrain lighting makes them (central differences at each height map vertex). Texel (i, j) at world (origin[0] + i / texelsPerUnit,
/// origin[1] + j / texelsPerUnit), three floats each (x, y, z of a unit normal). The sun shadow map's receivers read it (bilinear)
/// for terrain pixels in place of the slope of each triangle, which showed as hard triangles, stair-step lines and square patches.
struct RemasterTerrainNormals
{
	UINT size;	///< sizeof(RemasterTerrainNormals), set by the caller
	UINT width, height;	///< texels (2..2048 each)
	const float* texels;	///< width x height x 3 floats (row j = width texels), copied by the call
	float origin[2];	///< world x, y of texel (0, 0)
	float texelsPerUnit;	///< texels per world unit (0..1]
	UINT reserved[2];	///< zero
	const float* heights;	///< version 33: width x height world z values (the texels' order; -1000..10000), copied by the call; null = none.
	                     	///< A version 32 caller's size (without this field) counts as null
};

/// F9 (version 20): RemasterTaaSettings.clip, how the history is held to the current frame's neighbourhood.
enum RemasterTaaClip
{
	REMASTER_TAA_CLIP_VARIANCE = 0,	///< towards the mean, onto mean +- clipWidth x sigma of the 3x3 neighbourhood (YCoCg)
	REMASTER_TAA_CLIP_OFF = 1,	///< testing aid: no clip (ghosting shows)
	REMASTER_TAA_CLIP_AABB = 2,	///< testing aid (chunk 4 boards): towards the centre, onto the 3x3 neighbourhood's min-max box (YCoCg)
	REMASTER_TAA_CLIP_COUNT
};

/// F9 (version 20): RemasterTaaSettings.history, how the history is read at the reprojected place.
enum RemasterTaaHistory
{
	REMASTER_TAA_HISTORY_CATMULL = 0,	///< 5-tap Catmull-Rom (sharper)
	REMASTER_TAA_HISTORY_BILINEAR = 1,	///< testing aid: bilinear (softer in motion)
	REMASTER_TAA_HISTORY_COUNT
};

/// F9 (version 20): SetTaaFrame's flags.
enum RemasterTaaFrameFlags
{
	REMASTER_TAA_FRAME_CUT = 1,	///< the camera jumped (the history is thrown away)
	REMASTER_TAA_FRAME_STILL = 2,	///< the game's logic is paused: with the camera still too, the history accumulates longer
	REMASTER_TAA_FRAME_ALL = 3
};

/// F9 (version 20, docs\plans\F9-TAA.md): temporal anti-aliasing of the opaque world (SetTaaSettings). With enabled 0 (the
/// default) nothing is made or changed, SetTaaFrame refuses every frame and the picture is the classic one.
///
/// While a frame is armed (SetTaaFrame at TERRAIN's begin), every projected draw (not XYZRHW) into the world's target with the
/// scene's depth buffer is moved by a sub-pixel jitter (a Halton(2,3) point; the first frame after a reset is not moved) through
/// the D3D11 viewport only. At TRANSLUCENT's begin the world drawn so far (terrain, models, trees, shadows, water) is blended
/// with the previous frames' history, reprojected with the depth and the previous frame's camera; history that was off screen
/// or behind another surface is thrown away, and the rest is clipped to the current neighbourhood's colours. The WATER pass's
/// draws (water animates in place, with no motion of its own) are marked reactive: their pixels take at least half of the new
/// frame (chunk 3f). The result is
/// written back into the world's target (colour only: alpha keeps the shore opacity). Translucent meshes, particles, the
/// health bars, text and the UI are drawn after it without jitter. F1's post-process anti-aliasing is skipped in frames TAA ran
/// (unless withPostAA). A world drawn into a texture (screen filters) is refused. With a render scale above 1
/// (chunk 4) TAA works on the scaled world at its size (jitter in scaled pixels) before the downsample.
struct RemasterTaaSettings
{
	UINT size;	///< sizeof(RemasterTaaSettings), set by the caller
	UINT enabled;	///< 0 = off, 1 = on
	float stability;	///< 0..1: how much history is kept; the new frame's weight is 0.2 at 0 down to 0.05 at 1
	float sharpen;	///< 0..1: the sharpen of the written picture (0 = none); never fed back into the history
	UINT jitter;	///< 0 = no jitter (temporal smoothing only, testing aid), 8 or 16 = the Halton(2,3) sequence's length
	UINT clip;	///< RemasterTaaClip
	UINT history;	///< RemasterTaaHistory
	float clipWidth;	///< 0.5..4: the variance clip's width in standard deviations (1.25)
	UINT withPostAA;	///< 1 = testing aid: F1's FXAA/SMAA still runs after TAA
	UINT debugView;	///< testing aid (chunk 3): RemasterTaaDebugView, drawn into the world in place of TAA's result (the UI stays on top)
	UINT motion;	///< testing aid (chunk 4 boards): RemasterTaaMotion (0 = full, the default)
	UINT reference;	///< testing aid: 0 = off; 2..256: in still frames (the game paused, the camera still) an equal average of the first n
					///< jittered frames after a reset (Halton(2,3) x n, clip off, no still floor): the supersampled reference
	UINT point;	///< testing aid (chunk 4 boards): RemasterTaaPoint, where TAA runs (0 = at TRANSLUCENT's begin, the default)
};

/// F9 chunk 4 (version 20): RemasterTaaSettings.point, where in the frame TAA runs (testing aid for the boards, plan 2.B).
enum RemasterTaaPoint
{
	REMASTER_TAA_POINT_OPAQUE = 0,	///< approach A: at TRANSLUCENT's begin; effects are drawn after it without jitter
	REMASTER_TAA_POINT_SCENE = 1,	///< approach B: at WorldSceneDone; translucents and particles are jittered too and marked reactive (0.5)
	REMASTER_TAA_POINT_COUNT
};

/// F9 chunk 4 (version 20): RemasterTaaSettings.motion, which motion TAA follows (testing aid for the boards).
enum RemasterTaaMotion
{
	REMASTER_TAA_MOTION_FULL = 0,	///< the camera, moving meshes, skins, trees, the reactive mask (water, moving decals)
	REMASTER_TAA_MOTION_CAMERA = 1,	///< the camera's reprojection only (no velocity target, no reactive mask)
	REMASTER_TAA_MOTION_RIGID = 2,	///< the camera and rigid / camera-facing meshes (no skins, trees or reactive mask)
	REMASTER_TAA_MOTION_COUNT
};

/// F9 chunk 3 (version 20): RemasterTaaSettings.debugView.
enum RemasterTaaDebugView
{
	REMASTER_TAA_DEBUG_NONE = 0,
	REMASTER_TAA_DEBUG_VELOCITY = 1,	///< object motion as colour (red: x, green: y, 8 px = full), camera-only pixels as the world dimmed
	REMASTER_TAA_DEBUG_AGE = 2,	///< the history's age as grey (white = 32 frames), red where the history was thrown away this frame
	REMASTER_TAA_DEBUG_REACTIVE = 3,	///< chunk 3f: the reactive mask as blue (full = no history), the world dimmed elsewhere
	REMASTER_TAA_DEBUG_COUNT
};

/// F9 chunk 3 (version 20): RemasterTaaObject.kind.
enum RemasterTaaObjectKind
{
	REMASTER_TAA_OBJECT_RIGID = 1,	///< a mesh drawn with its own world matrix (a hull, a turret, a barrel, a building)
	REMASTER_TAA_OBJECT_FACING = 2,	///< a camera-facing mesh (ALIGNED / ORIENTED): its matrix turns with the camera
	REMASTER_TAA_OBJECT_SKIN = 3,	///< a skin deformed on the CPU and drawn (indexed, from the draw's base vertex) with an identity world matrix: its vertices are kept for the next frame
	REMASTER_TAA_OBJECT_KIND_COUNT
};

/// F9 chunk 3 (version 20): the mesh whose draws follow (SetTaaObject). The renderer keeps each id's world matrix from frame to
/// frame; a draw in OPAQUE whose matrix changed since the previous frame is drawn again into the velocity target (the screen
/// motion of each pixel from the previous frame), so the history follows the moving object instead of being clipped.
struct RemasterTaaObject
{
	UINT size;	///< sizeof(RemasterTaaObject), set by the caller
	UINT kind;	///< RemasterTaaObjectKind
	unsigned long long id;	///< the mesh (its address); never 0
	unsigned long long model;	///< its model (its address): a freed and reused id with another model starts again
	UINT vertexCount;	///< the model's vertex count (the same check)
	UINT baseVertex;	///< a skin's first vertex in the shared buffer (0 otherwise)
	UINT reserved[2];	///< zero
};

/// Look track (version 21, SetLookSettings): renderer-only lighting looks inside the sun shadow map's pass (they need the shadow
/// map on: RemasterShadowSettings.enabled). The game's lights, its sun and everything the logic reads are never changed. All 0 (the
/// default) = version 20's picture.
struct RemasterLookSettings
{
	UINT size;	///< sizeof(RemasterLookSettings), set by the caller
	float evening;	///< 0..1: the low evening sun's colour (sunlit surfaces golden, shadowed ones cooler); 0 = off. The longer shadows of
	              	///< the evening look are the game's RemasterShadowSettings.length
	float cloudStrength;	///< 0..1: moving cloud shadows (the share of the sun's light a cloud takes away); 0 = off
	float cloudSize;	///< the clouds' typical size in world units, 200..5000 (0 = 900)
	float cloudSpeed;	///< world units per second the clouds drift, 0..200 (0 = still clouds)
	float cloudTime;	///< testing aid: the clouds' clock in seconds, 0..100000 (fixed pictures); below 0 = the renderer's own clock (normal)
	UINT reserved[2];	///< zero
};

/// fx track (version 22): the most point lights RemasterFxFrame carries.
#define REMASTER_FX_MAX_LIGHTS 16

/// fx track (version 22): the effects' settings (SetFxSettings). With litParticles 0 (the default) nothing changes.
///
/// Lit particles: inside a PARTICLES pass armed for the soft particles (F6, which must be on) and given a frame (SetFxFrame), every
/// soft alpha-blended (SRCALPHA / INVSRCALPHA) billboard or volume draw (smoke, dust) is shaded: a normal is made from the
/// sprite's own alpha (its slope across the puff, as if the puff were a round cloud), and the sun and the ambient light of the
/// frame light it; the result is divided by the light a camera-facing flat sprite gets, so a puff's middle keeps its classic
/// colour and only its sun side gets brighter and its far side darker (strength 0 = the classic colours). The frame's point
/// lights (fires, explosions) add their light to the smoke near them (fireLight). density thickens the smoke and dust:
/// alpha x (1 + density), the renderer only (no particle more is made). Additive draws (fire, glows, sparks) are never changed.
///
/// Scene lights (explosion and fire light): with sceneLights 1, a frame given inside TERRAIN or OPAQUE (SetFxFrame) lights the
/// world drawn by OPAQUE's end (terrain, units, buildings, trees) per pixel with its point lights: each pixel's position and normal
/// from the scene's depth, the pixel multiplied by 1 + sceneStrength x the light it gets (so the light takes the colour of what it
/// falls on). Water, translucent meshes and particles drawn after OPAQUE are not lit by it. At most maxLights lights (the first
/// ones of the frame) are used. With sceneShadows 1 each light is blocked where the scene's depth shows something between the pixel
/// and the light within a short distance of the pixel (screen-space shadows; nothing off the screen casts).
struct RemasterFxSettings
{
	UINT size;	///< sizeof(RemasterFxSettings), set by the caller
	UINT litParticles;	///< 0 = off, 1 = on
	float litStrength;	///< 0..1: how much the sun's direction shades the puffs (0 = flat, the classic colours)
	float density;	///< 0..2: extra opacity of the lit draws, alpha x (1 + density)
	float fireLight;	///< 0..4: the frame's point lights on the lit draws (0 = none)
	float bend;	///< 0.1..4: how round the puffs look (the normal's slope per unit of alpha slope; 0 = 1)
	float wrap;	///< 0..1: light wrapped around the puff's far side (0 = the plain N.L)
	UINT sceneLights;	///< 0 = off, 1 = the frame's point lights light the opaque world per pixel at OPAQUE's end
	float sceneStrength;	///< 0..4: their strength (1 = the light's colour added once over the pixel's own)
	UINT maxLights;	///< 0 = REMASTER_FX_MAX_LIGHTS; else 1..REMASTER_FX_MAX_LIGHTS: the most lights used by the scene lights
	UINT sceneShadows;	///< 0 = off, 1 = the scene lights are blocked by what stands between a pixel and the light (screen-space shadows:
				///< a short march through the scene's depth towards each light, so a tank next to a fire throws a shadow away from it)
	UINT reserved[1];	///< zero
};

/// fx track (version 22): one point light of a frame (a fire or an explosion: the game's dynamic lights).
struct RemasterFxLight
{
	float position[3];	///< world space
	float innerRange, outerRange;	///< world units; outerRange > innerRange >= 0 (full light inside innerRange, none beyond outerRange)
	float color[3];	///< 0..8 per channel (the light's diffuse plus its ambient)
};

/// fx track (version 22): the frame's lights (SetFxFrame), given inside the PARTICLES pass of a WORLD pass, before its first draw.
struct RemasterFxFrame
{
	UINT size;	///< sizeof(RemasterFxFrame), set by the caller
	float sunDirection[3];	///< world space (z up), from the ground towards the sun; normalised by the renderer; not 0
	float sunColor[3];	///< the sun's diffuse light, 0..2 per channel
	float ambient[3];	///< the scene's ambient light, 0..2 per channel
	UINT lightCount;	///< 0..REMASTER_FX_MAX_LIGHTS
	RemasterFxLight lights[REMASTER_FX_MAX_LIGHTS];
	UINT reserved[4];	///< zero
};

/// fog track (version 23): one WORLD pass's haze (SetFogFrame), given inside the WORLD pass before WorldSceneDone. At
/// WorldSceneDone (before the curve, bloom, a render scale's end and the icon UI) the world drawn so far (terrain, water, units, buildings, trees, translucent meshes and particles) is blended towards color by one
/// shared term read from the scene's depth: a distance haze that starts at clearScale x the camera's distance to lookAt (the play
/// area round the look-at point stays clear) and reaches distanceMax at fullScale x that distance, and a low haze over ground
/// thickest over low ground (half at lookAt's height, see heightRange; only beyond the clear area too); nothing-drawn pixels (sky, the void beyond the map) get
/// skyAmount. Both terms are capped below 1, so nothing is ever hidden. Nothing that is drawn changes without a frame.
struct RemasterFogFrame
{
	UINT size;	///< sizeof(RemasterFogFrame), set by the caller
	float color[3];	///< the haze colour, 0..2 per channel (the map's own light)
	float lookAt[3];	///< world space (z up): the camera's look-at point on the ground (the clear play area's centre)
	float clearScale;	///< 0.5..8: the haze starts at this x the camera's distance to lookAt
	float fullScale;	///< clearScale..16 (and > clearScale): the distance haze is at its most at this x that distance
	float distanceMax;	///< 0..0.9: the distance haze's most
	float heightMax;	///< 0..0.9: the low height haze's most
	float heightRange;	///< 1..5000 world units: the low haze is half at lookAt's height, full half this below it, none half this above it
	float skyAmount;	///< 0..0.95: the haze over pixels with nothing drawn (sky, the void beyond the map)
	UINT reserved[4];	///< zero
};

/// sky track (version 25): one WORLD pass's sky (SetSkyFrame), given inside the WORLD pass before OPAQUE ends. At OPAQUE's end the
/// pixels nothing was drawn on (depth-tested at the far plane) get a sky above the horizon (a gradient from horizon to zenith, a
/// glow round the sun or moon, stars, moving clouds of computed noise, a haze band on the horizon, a far ridge of hills) and far land
/// below it (fading into haze with distance); the water, translucent meshes and particles are then drawn over it. At WorldSceneDone
/// what was drawn outside the play area (playMin..playMax) is blended into the same far land over edgeWidth, at most edgeMax.
/// Nothing inside the play area changes; nothing changes without a frame.
struct RemasterSkyFrame
{
	UINT size;	///< sizeof(RemasterSkyFrame), set by the caller
	float zenith[3];	///< 0..2 per channel: the sky overhead
	float horizon[3];	///< 0..2: the sky at the horizon
	float haze[3];	///< 0..2: the haze lying on the horizon and over the far land (the fog track's colour)
	float ground[3];	///< 0..2: the far land near the map
	float cloudLit[3];	///< 0..2: the clouds' sunlit side
	float cloudDark[3];	///< 0..2: the clouds' shaded side
	float glow[3];	///< 0..4: the glow round the sun (or the moon)
	float sunDirection[3];	///< world space (z up), a unit vector TOWARDS the sun
	float cloudCover;	///< 0..1
	float cloudOpacity;	///< 0..1 (0 = no clouds)
	float stars;	///< 0..1
	float hazeAmount;	///< 0..1: the horizon band's most
	float hills;	///< 0..1: the far ridge's opacity
	float time;	///< 0..1e6 seconds: the clouds' clock
	float groundHeight;	///< world z of the far land's plane (the ground height where the camera looks)
	float landHazeDistance;	///< 100..1e6 world units: the far land is about two thirds haze at this distance
	float playMin[2], playMax[2];	///< world x, y: the play area (inside it nothing is touched)
	float edgeWidth;	///< 0..1e5 world units: what is drawn outside the play area is fully faded this far out (0 = no edge fade)
	float edgeMax;	///< 0..1: that fade's most
	UINT reserved[4];	///< zero
};

/// heat haze track (version 24): one heat source (a fire, a burning wreck, a flame weapon's stream, a piece of a beam, an exhaust).
#define REMASTER_HAZE_MAX_SOURCES 64
struct RemasterHazeSource
{
	float position[3];	///< world space (z up): the source's middle
	float radius;	///< 0.5..500 world units
	float strength;	///< 0..4 (1 = a full fire)
	float rise;	///< 0..2: how far the shimmering column stands above the source and how much taller than wide it is (0 = a round blob)
	float reserved[2];	///< zero
};

/// heat haze track (version 24): one WORLD pass's heat sources (SetHazeFrame), given inside the WORLD pass before WorldSceneDone. At
/// WorldSceneDone (before the fog track's haze, the curve, bloom, a render scale's end and the icon UI) the world's picture is
/// read a little to the side through moving noise where a source's soft ellipse lies (at most about 4 pixels of a 1080-line
/// picture x strength). A source behind the solid scene, off the screen or smaller than a few pixels adds nothing; pixels no
/// source covers are never written. Nothing that is drawn changes without a frame.
struct RemasterHazeFrame
{
	UINT size;	///< sizeof(RemasterHazeFrame), set by the caller
	UINT count;	///< 0..REMASTER_HAZE_MAX_SOURCES
	float time;	///< seconds, 0..1e7: the noise's clock (the caller stops it while the game is paused)
	float strength;	///< 0..8: scales every shift (1 = the designed look)
	UINT reserved[4];	///< zero
	float view[12];	///< the camera's world-to-view matrix, three rows of four (x right, y up, the camera looks along -z; row . (x, y, z, 1)).
				///< Given by the caller because the device's own view matrix is stale here (the particles are drawn with an identity view)
	RemasterHazeSource sources[REMASTER_HAZE_MAX_SOURCES];
};

/// small visuals track (version 26, SetSmallVisSettings). All zero (the default) = nothing changes.
/// skyAmbient: every draw lit by the fixed-function lighting gets a hemisphere ambient in place of the flat one. With A the
/// draw's own ambient (D3DRS_AMBIENT), a face looking straight up gets A x skyScale, one looking straight down A x groundScale
/// and the others the straight line between them by the world-space height (z) of their normal. It is done with the classic
/// lighting sum (the ambient becomes the mean of the two and two directional lights along +z / -z carry the difference), so the
/// normal-mapped draws get it per pixel. Draws that already use more than 8 lights keep the flat ambient. Ground that is lit on
/// the CPU (the terrain, trees) is not changed.
/// alphaToCoverage: inside WORLD, an alpha-tested (GREATER / GREATEREQUAL), unblended, depth-writing draw into a multisampled
/// target is drawn with alpha to coverage: the alpha is sharpened around the reference to one pixel of width, so the cut-out
/// keeps its size and its edge gets as many steps as the target has samples. Without multisampling nothing changes.
struct RemasterSmallVisSettings
{
	UINT size;	///< sizeof(RemasterSmallVisSettings), set by the caller
	UINT skyAmbient;	///< 0 = off, 1 = on
	float skyScale[3];	///< 0..4 per channel: the ambient of a face looking up, as a multiple of the draw's ambient
	float groundScale[3];	///< 0..4 per channel: the same for a face looking down
	UINT alphaToCoverage;	///< 0 = off, 1 = on
	UINT reserved[3];	///< zero
};

/// cloudcore track (version 27): one volumetric cloud (a nuke's mushroom, a toxin or anthrax field's ground fog, a gas puff).
/// The renderer marches through a soft density made of the shape below and our own 3D noise (billows), lit by the sun (with
/// self-shadowing), the sky and ground light and an optional light inside (a fireball). Drawing only: it never changes the game.
#define REMASTER_CLOUD_MAX 128
enum RemasterCloudShape
{
	REMASTER_CLOUD_SHAPE_FOG = 0,	///< a ground-hugging layer: a soft-edged disc of radius x height, thickest at the ground; it follows
	///< RemasterCloud.ground; shape[3] 0..1 = how much thinner it is in front of units standing in it (they stay readable)
	REMASTER_CLOUD_SHAPE_MUSHROOM,	///< stem + cap + ground ring (shape[0..5]); with a small cap high up = a rising fireball
	REMASTER_CLOUD_SHAPE_PUFF,	///< one soft rounded heap (a ball when height = 2 x radius, flatter when lower)
	REMASTER_CLOUD_SHAPE_TORUS,	///< a ring standing on its foot: shape[0] = the ring's middle radius (x radius), its tube reaches radius
	REMASTER_CLOUD_SHAPE_COLUMN,	///< an upright column from the foot to height: radius at the foot, shape[0] x radius at the top
	REMASTER_CLOUD_SHAPE_BLAST,	///< one whole big explosion (fire ball, smoke collar, stem, ground ring, glow, light on the ground) in one
	///< cheap pass drawn in the small picture. radius = the glow's reach; shape[0] ball radius (x radius), [1] ball centre (x height),
	///< [2] heat 0..1, [3] flatness of the ball (1 round), [4] ground ring radius (x radius), [5] how far it has dissolved 0..1;
	///< litColor = the smoke's own colour; shadeColor = flash, stem, ground ring strength (each 0..1)
	REMASTER_CLOUD_SHAPE_FUELAIR,	///< the Fuel Air Bomb, drawn like BLAST; its values: shaders\clouds.hlsl, FuelAir()
	REMASTER_CLOUD_SHAPE_NAPALM,	///< black napalm (enhanced looks), drawn like BLAST; its values: shaders\clouds_napalm.hlsli
	REMASTER_CLOUD_SHAPE_ALPHA,	///< the Alpha Aurora's bomb (test looks), drawn the same way: shaders\clouds_alpha.hlsli
	REMASTER_CLOUD_SHAPE_COUNT
};
struct RemasterCloud
{
	float position[3];	///< world (z up): the middle of the cloud's foot (z = the ground there)
	float radius;	///< 1..5000 world units: how far it reaches sideways from the middle
	float height;	///< 1..5000 world units: how high it reaches above position z
	UINT shape;	///< RemasterCloudShape
	float density;	///< 0..8: thickness (1 = the designed thick smoke: about 6 optical depths through its narrow side)
	float opacity;	///< 0..1: overall fade (the lifetime's fade in / out)
	float litColor[3];	///< 0..4: the colour where the sun lights it (its albedo)
	float noiseScale;	///< 4..5000 world units: the size of the largest billows
	float shadeColor[3];	///< 0..4: the colour deep inside / on the side away from the sun (multiplies the sky light)
	float churn;	///< 0..8: how fast the billows roll and change (1 = the designed slow roll)
	float glowColor[3];	///< 0..64 (HDR): the light of a fire inside (0 = none); it lights the cloud from within
	float glowRadius;	///< 0..5000 world units: that light's reach
	float glowPosition[3];	///< world: where that light sits
	float shadow;	///< 0..1: how much the cloud darkens the ground and units under it (sun light through it)
	float offset[3];	///< world units the billows are moved by (wind drift, rising); change it smoothly
	float seed;	///< 0..1000: another look of the same cloud
	float shapeParams[6];	///< by shape, see RemasterCloudShape and docs (cloud-api.md); unused ones 0
	float reserved[2];	///< zero
	/// FOG only (gaspolish): the ground's height minus position z on a REMASTER_CLOUD_GROUND_N x REMASTER_CLOUD_GROUND_N grid over
	/// the density box (x fastest; from position - 1.08 x radius to position + 1.08 x radius on x and y): the fog's foot follows
	/// it (slopes, dips), so the fog never floats or sinks. -5000..5000; all 0 = flat (every other shape ignores it).
	float ground[36];
};
#define REMASTER_CLOUD_GROUND_N 6
/// RemasterCloudFrame.flags
enum RemasterCloudFrameFlags
{
	REMASTER_CLOUD_FRAME_PREPARE = 1,	///< make the noise and shaders now (count may be 0): no first-cloud hitch later
};
/// cloudcore track (version 27): one WORLD pass's clouds (SetCloudFrame), given inside the WORLD pass before WorldSceneDone. At
/// WorldSceneDone (before the heat haze, the fog track's haze, the curve, bloom, a render scale's end and the icon UI) every cloud on
/// the screen is drawn over the complete 3D scene, back to front, hidden by the solid scene in front of it.
struct RemasterCloudFrame
{
	UINT size;	///< sizeof(RemasterCloudFrame), set by the caller
	UINT count;	///< 0..REMASTER_CLOUD_MAX
	UINT quality;	///< 0 = low, 1 = medium, 2 = high (march steps and light steps)
	UINT flags;	///< RemasterCloudFrameFlags
	float time;	///< seconds, 0..1e7: the billows' clock (the caller stops it while the game is paused)
	float sunTowards[3];	///< world direction towards the sun (not normalised; z > 0)
	float sunColor[3];	///< 0..4: the sun's light (the map's diffuse light)
	float skyColor[3];	///< 0..4: the light from the sky (the map's ambient light)
	float groundColor[3];	///< 0..4: light bounced up from the ground
	float view[12];	///< the camera's world-to-view matrix, three rows of four (as RemasterHazeFrame.view)
	UINT reserved[4];	///< zero
	RemasterCloud clouds[REMASTER_CLOUD_MAX];
};

/// dncore track (version 28): one WORLD pass's day and night light (SetDayNightFrame), given inside the WORLD pass before OPAQUE
/// ends. At OPAQUE's end (after the shadows' multiply, the ambient occlusion and the scene lights, BEFORE the sky track's sky, the
/// water, translucent meshes, particles and the UI) every pixel drawn so far becomes pixel x multiply + add (one full-screen pass,
/// dual-source blending, nothing read): the terrain, units, buildings and trees take the light of the hour, while fires, glows,
/// explosions, water, selection and health bars drawn later keep their own brightness. multiply 1,1,1 and add 0 = no change.
struct RemasterDayNightFrame
{
	UINT size;	///< sizeof(RemasterDayNightFrame), set by the caller
	float multiply[3];	///< 0..2 per channel
	float add[3];	///< 0..0.25 per channel (a little moon / sky light so night is never pitch black)
	float balance;	///< 0..1 (dntune): turn a warm-coloured scene's measured average colour this much towards grey (0 = none)
	UINT reserved[2];	///< zero
};

/// dnlights track (version 29): the most lights one RemasterNightLightFrame carries.
#define REMASTER_NIGHT_LIGHT_MAX 192

/// RemasterNightLight.kind
enum RemasterNightLightKind
{
	REMASTER_NIGHT_LIGHT_POOL = 0,	///< a soft point light: the opaque world round it is lit (multiplied by 1 + the light it gets)
	REMASTER_NIGHT_LIGHT_WINDOWS = 1,	///< a building's box: its walls inside the box get lit windows (added light of their own)
	REMASTER_NIGHT_LIGHT_GLOW = 2,	///< a lamp's bulb: a small soft halo round the point (added), hidden by what stands in front of it
	REMASTER_NIGHT_LIGHT_KIND_COUNT
};

/// dnlights track (version 29): one night light, in world space (z up).
struct RemasterNightLight
{
	UINT kind;	///< RemasterNightLightKind
	float position[3];	///< POOL / GLOW: the light's centre; WINDOWS: the middle of the box's floor (ground level)
	float radius;	///< POOL: the light's reach (> 0, world units; full inside a quarter of it); GLOW: the halo's radius; WINDOWS: ignored
	float color[3];	///< 0..8 per channel: the light's colour times its strength (0 = off)
	float axisX[2];	///< WINDOWS: the box's local x direction on the ground (normalised by the renderer); otherwise ignored
	float half[3];	///< WINDOWS: half the box's length (x), half its width (y) and its full height (z), world units; otherwise ignored
	float seed;	///< WINDOWS: 0..1000, which windows are lit; otherwise ignored
	float lit;	///< WINDOWS: 0..1, the share of windows that are lit; otherwise ignored
};

/// dnlights track (version 29): one WORLD pass's night lights (SetNightLightFrame), given inside the WORLD pass before OPAQUE ends. At
/// OPAQUE's end (after the sun's shadows, the ambient occlusion and the explosion light, before the water and everything translucent)
/// each light on the screen is drawn over its screen rectangle from the scene's depth: pools light what is drawn round them, window
/// boxes put lit windows on the vertical walls inside the box, glows add a soft halo. Sky / nothing-drawn pixels only get the glows.
/// Nothing changes without a frame.
struct RemasterNightLightFrame
{
	UINT size;	///< sizeof(RemasterNightLightFrame), set by the caller
	UINT count;	///< 0..REMASTER_NIGHT_LIGHT_MAX
	float strength;	///< 0..4: everything times this (the caller's night amount)
	UINT reserved[4];	///< zero
	RemasterNightLight lights[REMASTER_NIGHT_LIGHT_MAX];	///< (the camera is the scene's own: the device's view and projection at OPAQUE's end)
};

class IRemasterD3D11Ext
{
public:
	/// REMASTER_D3D11_EXT_VERSION of the renderer.
	virtual UINT STDMETHODCALLTYPE Version() = 0;
	/// The Direct3D 11 device and immediate context (not AddRef'd; valid until the next Reset or device loss).
	virtual ID3D11Device* STDMETHODCALLTYPE GetDevice() = 0;
	virtual ID3D11DeviceContext* STDMETHODCALLTYPE GetContext() = 0;
	/// Pass markers. Begin and end must pair up and nest (WORLD around the others); a mismatch is counted and logged once.
	/// They change nothing that is drawn.
	virtual void STDMETHODCALLTYPE MarkPass(RemasterPass pass, BOOL begin) = 0;
	/// Fills state (state->size must be set); false if the size is unknown.
	virtual BOOL STDMETHODCALLTYPE GetPassState(RemasterPassState* state) = 0;
	/// Stores the post-processing settings (settings->size must be set); false if the size is unknown.
	virtual BOOL STDMETHODCALLTYPE SetPostSettings(const RemasterPostSettings* settings) = 0;
	/// Direct3D 11 drawing outside the D3D8 calls. Between BeginNativeDraw and EndNativeDraw the caller may change any
	/// state of the context; EndNativeDraw makes the renderer bind its own state again on the next D3D8 draw (render
	/// targets, viewport, shaders, constant buffers, input layout, buffers, blend/depth/raster states, textures, samplers),
	/// so the D3D8 drawing after it is the same as without the native draw. BeginNativeDraw returns false (and the caller
	/// must not draw) while the device is lost or not ready, or inside another BeginNativeDraw.
	virtual BOOL STDMETHODCALLTYPE BeginNativeDraw() = 0;
	virtual void STDMETHODCALLTYPE EndNativeDraw() = 0;

	// Version 2 (W2)
	/// A feature that needs the scene depth requests it once (TRUE) and lets it go (FALSE) when it is turned off; the
	/// requests are counted. Without a request (and without a debug view) the renderer does nothing extra.
	virtual void STDMETHODCALLTYPE RequestSceneDepth(BOOL on) = 0;
	/// Fills depth (depth->size must be set); false if the size is unknown. The views are not AddRef'd and stay valid
	/// until the next Reset or device loss; depth->valid says whether this frame's OPAQUE pass has produced linearDepth.
	virtual BOOL STDMETHODCALLTYPE GetSceneDepth(RemasterSceneDepth* depth) = 0;
	/// Sets the debug view (RemasterDebugView); false for an unknown value (the view is then off).
	virtual BOOL STDMETHODCALLTYPE SetDebugView(UINT view) = 0;

	// Version 3 (W3)
	/// Sets what the world is drawn into and how it reaches the back buffer (settings->size must be set); false if the size,
	/// the target, the tonemap or the exposure is unknown or out of range (nothing is changed then). Takes effect at the
	/// next WORLD begin; BACKBUFFER (the default) changes nothing that is drawn.
	virtual BOOL STDMETHODCALLTYPE SetWorldSettings(const RemasterWorldSettings* settings) = 0;
	/// Fills info (info->size must be set); false if the size is unknown.
	virtual BOOL STDMETHODCALLTYPE GetWorldInfo(RemasterWorldInfo* info) = 0;

	// Version 4 (Phase 6 prerequisite 2, docs\DX11_DESIGN.md section 0.42)
	/// The caller can make this texture's contents again by itself after a device loss (W3D: a texture of the asset manager,
	/// loaded from its file; DX8Wrapper::Reset_Device invalidates all of them, and each is loaded from its file again when next
	/// used). The renderer then makes the texture's D3D11 copy (if it has none yet) and frees its CPU copy (the D3D8 managed
	/// pool's system-memory copy), so the texture's texels are held once instead of twice. Nothing drawn changes. A later LockRect, CopyRects
	/// or UpdateTexture that reads or writes the texture first reads the D3D11 copy back into a new CPU copy (a staging copy,
	/// as D3D8's managed pool allows), and the texture keeps it from then on. Returns false (and nothing changes) for a texture
	/// whose CPU copy is kept: not a 2D texture of the managed pool, a dynamic one, or a format whose D3D11 copy is converted.
	virtual BOOL STDMETHODCALLTYPE DropTextureCpuCopy(IDirect3DBaseTexture8* texture) = 0;

	// Version 5 (F1, docs\DX11_DESIGN.md section 0.49)
	/// The game calls this inside WORLD once the 3D scene of the view is complete in the back buffer (W3DView::draw: after
	/// the scene, a screen filter's composite and its second scene pass; before the drawables' icon UI (health bars,
	/// veterancy, ...), their floating text, the view's 2D scene and the UI). With RemasterPostSettings.postAA set, the
	/// post chain runs here: once per WORLD pass, only while the back buffer (or the 8-bit world twin) is the render target;
	/// with an HDR world target written back at WORLD's end (RemasterHDR alone, tonemap NEUTRAL) it is skipped (logged once). It draws through the D3D11 context and then makes the next
	/// D3D8 draw bind its whole state again, as EndNativeDraw does. With postAA off it does nothing.
	/// Version 6 (W4): with a render scale the scaled world is downsampled into the back buffer here first (before the post
	/// chain), so everything the game draws after this call is drawn at the back buffer's size.
	virtual void STDMETHODCALLTYPE WorldSceneDone() = 0;

	// Version 9 (F3 chunk 2, docs\DX11_DESIGN.md section 0.65). Appended: call it only when Version() >= 9 (an older renderer's
	// vtable ends above). Version 9's WorldSceneDone also ends the HDR world target when RemasterWorldSettings.tonemap is a
	// curve (before the post chain, which then runs on the curve's 8-bit picture).
	/// Stores the HDR settings (settings->size must be set); false (nothing changed, logged once) for a wrong size, a value
	/// out of range or a bloom (chunk 3). Version 10 (F3 chunk 3): bloom 1 with its fields in range is accepted. Version 11
	/// (F3 chunk 4): filmExposure, filmToe and bloomScatter in range are accepted (a version 10 renderer refuses them unless 0).
	virtual BOOL STDMETHODCALLTYPE SetHdrSettings(const RemasterHdrSettings* settings) = 0;

	// Version 12 (W5/F5 chunk 2, docs\DX11_DESIGN.md section 0.70). Appended: call them only when Version() >= 12.
	/// Stores the shadow settings (settings->size must be set); false (nothing changed, logged once) for a wrong size or a value
	/// out of range. Takes effect at the next SetShadowFrame.
	virtual BOOL STDMETHODCALLTYPE SetShadowSettings(const RemasterShadowSettings* settings) = 0;
	/// Called once per OPAQUE pass inside WORLD, before its first draw. TRUE: from now until OPAQUE ends every opaque mesh and
	/// alpha-tested tree drawn with the camera's view into the scene is also drawn depth-only from the sun into the shadow map, and
	/// at OPAQUE's end the world drawn so far is darkened where the map says it is in shadow (water, translucent meshes,
	/// particles and everything after OPAQUE are not); the caller then leaves out the classic shadows it replaces. FALSE (the
	/// shadows off, a wrong size or value, not inside OPAQUE within WORLD, a depth target other than the scene's, a render
	/// scale, the objects failed): nothing is drawn and the caller keeps its classic shadows for this pass.
	/// Version 14: also accepted inside TERRAIN (within WORLD); the frame then stays armed through OPAQUE (the map is applied at
	/// OPAQUE's end), TERRAIN's end copies the terrain's depth, and with RemasterShadowSettings.terrain the TERRAIN pass's draws cast too.
	virtual BOOL STDMETHODCALLTYPE SetShadowFrame(const RemasterShadowFrame* frame) = 0;

	// Version 14 (W5/F5 chunk 4, docs\DX11_DESIGN.md section 0.72). Appended: call it only when Version() >= 14.
	/// Sets how the following draws take part in the shadow map (RemasterShadowCasterMode) until the next call; false (nothing
	/// changed) for an unknown value. CAST_ONLY draws are never drawn into the render target (with or without an armed frame).
	virtual BOOL STDMETHODCALLTYPE SetShadowCasterMode(UINT mode) = 0;

	// Version 15 (W5/F5 chunk 5, docs\DX11_DESIGN.md section 0.73). Appended: call it only when Version() >= 15.
	/// The armed frame's dynamic point lights (fires, explosions; at most REMASTER_SHADOW_MAX_LIGHTS), given after SetShadowFrame
	/// accepted the frame and before OPAQUE ends: the shadow darkens a pixel only by the share of its light the sun gives, so
	/// ground and objects lit by a fire are not darkened by the sun's shadow. SetShadowFrame clears them. False (nothing
	/// changed, logged once) without an armed frame, for more than the maximum, or a value out of range or NaN.
	virtual BOOL STDMETHODCALLTYPE SetShadowLights(const RemasterShadowLight* lights, UINT count) = 0;

	// Version 16 (F6, soft particles, docs\DX11_DESIGN.md section 0.76). Appended: call them only when Version() >= 16.
	/// Stores the soft particles' settings (settings->size must be set); false (nothing changed, logged once) for a wrong size or
	/// a value out of range or NaN. Takes effect at the next SetSoftParticleFrame.
	virtual BOOL STDMETHODCALLTYPE SetSoftParticleSettings(const RemasterSoftParticleSettings* settings) = 0;
	/// Called once per PARTICLES pass inside WORLD, before its first draw. TRUE (armed): until PARTICLES ends, the draws marked
	/// with SetSoftParticleClass are softened. FALSE (off, armed FALSE, not inside PARTICLES within WORLD, the device not ready):
	/// nothing is softened in that pass. PARTICLES' end disarms it.
	virtual BOOL STDMETHODCALLTYPE SetSoftParticleFrame(BOOL armed) = 0;
	/// The class (RemasterSoftParticleClass) of the following draws until the next call; false (nothing changed) for an unknown
	/// class. Costs nothing but a store; draws outside an armed pass are never softened.
	virtual BOOL STDMETHODCALLTYPE SetSoftParticleClass(UINT cls) = 0;

	// Version 17 (F4 chunk 2, screen-space ambient occlusion). Appended: call them only when Version() >= 17.
	/// Stores the ambient occlusion's settings (settings->size must be set); false (nothing changed, logged once) for a wrong size or
	/// a value out of range or NaN. Takes effect at the next SetAoFrame.
	virtual BOOL STDMETHODCALLTYPE SetAoSettings(const RemasterAoSettings* settings) = 0;
	/// Called once per WORLD pass inside its TERRAIN or OPAQUE pass, before OPAQUE's first draw. TRUE: at OPAQUE's end the world drawn
	/// so far is darkened by its ambient occlusion. FALSE (off, a wrong size or value, not inside TERRAIN or OPAQUE within WORLD, a
	/// depth target other than the scene's, a render scale, the device not ready): nothing is drawn for that pass.
	virtual BOOL STDMETHODCALLTYPE SetAoFrame(const RemasterAoFrame* frame) = 0;
	/// F4 chunk 3 (testing aid, -remasterCaptureDepth): writes the view-space depth (world units from the camera, the closest
	/// sample of each pixel; 1e9 where nothing was drawn) of the last WORLD pass the ambient occlusion was applied to as a
	/// little-endian greyscale .pfm file (rows bottom to top, as the format has them). FALSE (nothing written, logged once) when
	/// the occlusion has not run since the last Reset or the file cannot be written. Reads back from the GPU: slow, never per frame.
	virtual BOOL STDMETHODCALLTYPE WriteAoDepth(const char* path) = 0;
	// Version 18 (F7 chunk 2, normal maps, docs\plans\F7-normalmaps.md). Appended: call them only when Version() >= 18.
	/// Stores the normal maps' settings (settings->size must be set); false (nothing changed, logged once) for a wrong size or a
	/// value out of range or NaN. Takes effect at the next SetNormalMapFrame.
	virtual BOOL STDMETHODCALLTYPE SetNormalMapSettings(const RemasterNormalMapSettings* settings) = 0;
	/// Called once per OPAQUE pass inside WORLD, before its first draw. TRUE (armed): until OPAQUE ends, the qualifying draws are
	/// normal-mapped. FALSE (off, armed FALSE, not inside OPAQUE within WORLD, the device not ready): nothing changes in that pass.
	/// OPAQUE's end disarms it. F7 chunk 3: also once per TERRAIN pass (with settings.terrain 1 and the terrain lights set): there
	/// only the base terrain draws (the terrain ports) are normal-mapped; TERRAIN's end disarms it.
	virtual BOOL STDMETHODCALLTYPE SetNormalMapFrame(BOOL armed) = 0;
	/// Links a normal map to a 2D texture of this device (normal null unlinks). The normal map is a 2D texture of this device in
	/// A8R8G8B8 / X8R8G8B8 (X in red, Y in green, 128 = 0) or DXT5 (DXT5nm: X in alpha, Y in green), DirectX convention (+Y = +v);
	/// any size (it is sampled at the diffuse texture's coordinates). The diffuse texture references it until it is released or
	/// relinked. False (nothing changed, logged once) for a texture that is not this device's 2D texture or another format.
	virtual BOOL STDMETHODCALLTYPE SetCompanionTextures(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* normal) = 0;
	/// F7 chunk 3: the terrain's global lights for the TERRAIN passes armed after it (SetNormalMapFrame inside TERRAIN); false
	/// (nothing changed, logged once) for a wrong size, a count above 3 or a value out of range or NaN. Without a call no TERRAIN
	/// pass is armed.
	virtual BOOL STDMETHODCALLTYPE SetNormalMapTerrainLights(const RemasterNormalMapTerrainLights* lights) = 0;
	/// F7 chunk 3b: the class of the following draws until the next call: 0 (the default) none, 1 terrain detail (roads and the
	/// 3-way blend tiles: prelit with the terrain's baked lighting, drawn in TERRAIN after the base). In an armed TERRAIN pass, a
	/// class 1 draw through the fixed-function stages (lighting off, a 2D texture on stage 0 with its coordinates from the vertex,
	/// opaque or alpha-blended) or the roadnoise2.pso port gets the terrain lights' delta. False for an unknown class (nothing
	/// changed). Costs a store.
	virtual BOOL STDMETHODCALLTYPE SetNormalMapTerrainClass(UINT cls) = 0;
	/// F7 chunk 4: links a roughness map to a 2D texture of this device (rough null unlinks): red = roughness (0 smooth .. 1 rough),
	/// green = metallic; DXT1, DXT5, A8R8G8B8 or X8R8G8B8, any size. With settings.specular > 0 the normal-mapped mesh draws
	/// whose stage-0 texture has one add the sun's specular (GGX). False (nothing changed, logged once) as for SetCompanionTextures.
	virtual BOOL STDMETHODCALLTYPE SetCompanionRoughness(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* rough) = 0;
	// Version 19 (F8, water, docs\plans\F8-water.md). Appended: call them only when Version() >= 19.
	/// Stores the water's settings (settings->size must be set); false (nothing changed, logged once) for a wrong size or a value
	/// out of range or NaN. Takes effect at the next SetWaterFrame.
	virtual BOOL STDMETHODCALLTYPE SetWaterSettings(const RemasterWaterSettings* settings) = 0;
	/// Called at the TERRAIN pass's begin inside WORLD of a scene whose water may be seen. TRUE (armed): the scene's terrain-only
	/// depth is kept at TERRAIN's end, and inside WATER the draws marked with SetWaterDraw are shaded by the new water shader
	/// instead of the classic one (same geometry, depth test, textures and shroud). FALSE (off, a null frame, a value out of
	/// range, not inside TERRAIN within WORLD, the device not ready, a scaled world whose depth cannot be read): the classic water. WATER's or WORLD's end
	/// disarms it.
	virtual BOOL STDMETHODCALLTYPE SetWaterFrame(const RemasterWaterFrame* frame) = 0;
	/// The kind (RemasterWaterDrawKind) of the following draws until the next call, the water's clock (the classic animation
	/// phase) and the classic shade the draw's vertex colours were made from (A8R8G8B8, before the river's shroud). False
	/// (nothing changed) for an unknown kind. Costs nothing but a store; draws outside an armed WATER pass are never changed.
	virtual BOOL STDMETHODCALLTYPE SetWaterDraw(UINT kind, float clock, DWORD shade) = 0;
	/// F8 chunk 3b: the sky plane of the armed frame (after SetWaterFrame returned TRUE; until WATER's or WORLD's end). False
	/// (the sky gradient is used) for a wrong size, a value out of range, a texture that is not a 2D texture of this device, or
	/// no armed frame. Null = the gradient.
	virtual BOOL STDMETHODCALLTYPE SetWaterSky(const RemasterWaterSky* sky) = 0;
	/// F8 chunk 3c: how many marked water draws the new shader has shaded since the device was made (wraps). The game reads it
	/// around a draw to learn whether that draw was shaded (FeatherWater's extra layers are drawn only if it was not).
	virtual UINT STDMETHODCALLTYPE WaterDrawsShaded() = 0;

	// Version 20 (F9, temporal anti-aliasing, docs\plans\F9-TAA.md). Appended: call them only when Version() >= 20. (Versions 17-19
	// are F4's, F7's and F8's; their methods come before these, in version order.)
	/// Stores the TAA settings (settings->size must be set); false (nothing changed, logged once) for a wrong size or a value out
	/// of range or NaN. Off releases TAA's objects. Takes effect at the next SetTaaFrame.
	virtual BOOL STDMETHODCALLTYPE SetTaaSettings(const RemasterTaaSettings* settings) = 0;
	/// Called once per WORLD pass at TERRAIN's begin with RemasterTaaFrameFlags. TRUE (armed): this frame's projected world draws
	/// are jittered until TRANSLUCENT begins, where TAA runs. CUT throws the history away first (a camera jump the game knows of);
	/// STILL lets the history accumulate down to a 1/32 weight while the camera is also still. FALSE (off, unknown flags, not
	/// inside TERRAIN within WORLD, the world drawn into a texture, the device not ready): nothing is jittered and
	/// the history is thrown away (a second view in the same WORLD pass: refused, the history kept).
	virtual BOOL STDMETHODCALLTYPE SetTaaFrame(UINT flags) = 0;
	/// The mesh whose draws follow (null: none, the draws that follow move with the camera only). Called by the mesh renderer before
	/// each mesh's draws while a frame is armed. False (nothing changed) for a wrong size, an unknown kind, an id of 0 or TAA off.
	/// Costs a store; only OPAQUE draws of an armed frame use it.
	virtual BOOL STDMETHODCALLTYPE SetTaaObject(const RemasterTaaObject* object) = 0;

	// Version 21 (look track). Appended: call it only when Version() >= 21.
	/// Stores the look settings (settings->size must be set); false (nothing changed, logged once) for a wrong size, a value out of
	/// range or NaN, or a reserved field not 0. Takes effect at the next shadow map pass.
	virtual BOOL STDMETHODCALLTYPE SetLookSettings(const RemasterLookSettings* settings) = 0;

	// Version 22 (fx track: lit particles, d3d8on11_fx.cpp). Appended: call them only when Version() >= 22.
	/// Stores the effects' settings (settings->size must be set); false (nothing changed, logged once) for a wrong size or a value
	/// out of range or NaN. Takes effect at the next SetFxFrame.
	virtual BOOL STDMETHODCALLTYPE SetFxSettings(const RemasterFxSettings* settings) = 0;
	/// Called once per PARTICLES pass inside WORLD, after SetSoftParticleFrame and before the pass's first draw. TRUE: until PARTICLES
	/// ends, the soft alpha-blended particle draws are lit with this frame's sun, ambient and point lights. FALSE (off, a null
	/// frame, a wrong size, a value out of range or NaN, not inside PARTICLES within WORLD, the pass not armed for the soft
	/// particles): nothing is lit in that pass. Also once inside TERRAIN or OPAQUE (within WORLD, before OPAQUE ends): TRUE with
	/// sceneLights on, at least one light and the scene's depth buffer bound: at OPAQUE's end the world drawn so far is lit by the
	/// frame's point lights; FALSE: nothing is drawn for that pass.
	virtual BOOL STDMETHODCALLTYPE SetFxFrame(const RemasterFxFrame* frame) = 0;

	// Version 23 (fog track: distance and low height haze, d3d8on11_fog.cpp). Appended: call it only when Version() >= 23.
	/// Arms this WORLD pass's haze (call inside WORLD, before WorldSceneDone). TRUE: at WorldSceneDone the haze is drawn (when the
	/// scene's depth buffer is still the bound one; otherwise it is skipped and counted); a WORLD that ends without it draws none. FALSE (null, a wrong size, a value out of range or
	/// NaN, a reserved field not 0, not inside WORLD): nothing is drawn for that pass. A null frame disarms.
	virtual BOOL STDMETHODCALLTYPE SetFogFrame(const RemasterFogFrame* frame) = 0;

	// Version 24 (heat haze track, d3d8on11_haze.cpp). Appended: call it only when Version() >= 24.
	/// Arms this WORLD pass's heat haze (call inside WORLD, before WorldSceneDone). TRUE: at WorldSceneDone the sources on the screen
	/// are drawn (when the scene's depth buffer is still the bound one; otherwise skipped and counted). FALSE (null, no source,
	/// strength 0, a wrong size, a value out of range or NaN, a reserved field not 0, not inside WORLD): nothing is drawn.
	virtual BOOL STDMETHODCALLTYPE SetHazeFrame(const RemasterHazeFrame* frame) = 0;

	// Version 25 (sky track, d3d8on11_sky.cpp). Appended: call it only when Version() >= 25.
	/// Arms this WORLD pass's sky (call inside WORLD, before OPAQUE ends). TRUE: at OPAQUE's end the untouched pixels get the sky /
	/// far land (when the scene's depth buffer is the bound one; otherwise skipped and counted), and at WorldSceneDone the border
	/// strip fades into it. FALSE (null, a wrong size, a value out of range or NaN, a reserved field not 0, not inside WORLD):
	/// nothing is drawn for that pass. A null frame disarms.
	virtual BOOL STDMETHODCALLTYPE SetSkyFrame(const RemasterSkyFrame* frame) = 0;
	// Version 26 (small visuals track, d3d8on11_smallvis.cpp). Appended: call it only when Version() >= 26.
	/// The small visual extras' settings; they take effect at the next draw. FALSE (null, a wrong size, a value out of range or NaN,
	/// a reserved field not 0): the settings are unchanged.
	virtual BOOL STDMETHODCALLTYPE SetSmallVisSettings(const RemasterSmallVisSettings* settings) = 0;
	/// Team colour glow: links a glow map to a 2D texture of this device (glow null unlinks). Each draw whose stage-0 texture has
	/// one adds the glow map's colour (sampled like stage 0) to the pixel before fog: the team-colour parts give off a little
	/// light of their own. A8R8G8B8 or X8R8G8B8, the same size as the texture. FALSE (nothing changed, logged once): not 2D
	/// textures of this device, the same texture, another format or size.
	virtual BOOL STDMETHODCALLTYPE SetCompanionTeamGlow(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* glow) = 0;
	// Version 27 (cloudcore track, d3d8on11_clouds.cpp). Appended: call it only when Version() >= 27.
	/// Arms this WORLD pass's volumetric clouds (call inside WORLD, before WorldSceneDone). TRUE: at WorldSceneDone the clouds on
	/// the screen are drawn (when the scene's depth buffer is still the bound one; otherwise skipped and counted). FALSE (null, no
	/// cloud, a wrong size, a value out of range or NaN, a reserved field not 0, not inside WORLD): nothing is drawn. A frame with
	/// REMASTER_CLOUD_FRAME_PREPARE makes the noise and shaders (TRUE when they exist) and draws nothing when count is 0.
	virtual BOOL STDMETHODCALLTYPE SetCloudFrame(const RemasterCloudFrame* frame) = 0;
	// Version 28 (dncore track, d3d8on11_daynight.cpp). Appended: call it only when Version() >= 28.
	/// Arms this WORLD pass's day and night light (call inside WORLD, before OPAQUE ends). TRUE: at OPAQUE's end the pixels drawn so far
	/// are multiplied and lifted (RemasterDayNightFrame). FALSE (null, a wrong size, a value out of range or NaN, a reserved field not 0,
	/// not inside WORLD): nothing is drawn for that pass. A null frame disarms.
	virtual BOOL STDMETHODCALLTYPE SetDayNightFrame(const RemasterDayNightFrame* frame) = 0;
	// Version 29 (dnlights track, d3d8on11_nightlights.cpp). Appended: call it only when Version() >= 29.
	/// Arms this WORLD pass's night lights (call inside WORLD, before OPAQUE ends). TRUE: drawn at OPAQUE's end (when the scene's depth
	/// buffer is the bound one; otherwise skipped and counted). FALSE (null, count 0, a wrong size, a value out of range or NaN, a
	/// reserved field not 0, not inside WORLD, or OPAQUE already ended): nothing is drawn.
	virtual BOOL STDMETHODCALLTYPE SetNightLightFrame(const RemasterNightLightFrame* frame) = 0;
	// Version 30 (prewarm). Appended: call it only when Version() >= 30.
	/// Makes now the device objects the lit particles and scene lights (as their settings stand), the heat haze and the night lights
	/// would otherwise make at their first use (outside any pass, e.g. while a map loads): no hitch at the first explosion, heat
	/// source or night. Changes no picture. FALSE when the device is not ready or an object could not be made (that
	/// feature is then off until the next Reset, as it would have been at its first use). A Reset or a device loss drops them again.
	/// Prewarm 2 (same version): the first call per device also makes the ports of the game's shaders and draws every shader variant
	/// the current settings can use once into its own 1x1 targets (then waits for the GPU), so the driver's compiles are done
	/// before the match: the scene's targets and the draw state are bound again afterwards.
	virtual BOOL STDMETHODCALLTYPE PrepareFeatures() = 0;
	// Version 31 (water bed). Appended: call it only when Version() >= 31.
	/// The map's water bed (RemasterWaterBed) for the standing water's colour, kept until the next call (outside any pass, e.g.
	/// once per map). Null releases it (the colour then uses the depth around each pixel, as version 30). FALSE (nothing kept,
	/// logged once): a wrong size, a value out of range or NaN, a reserved field not 0, or the texture could not be made.
	virtual BOOL STDMETHODCALLTYPE SetWaterBed(const RemasterWaterBed* bed) = 0;
	// Version 32 (terrain normals). Appended: call it only when Version() >= 32.
	/// The terrain's smooth normals (RemasterTerrainNormals) for the sun shadow map's receivers, kept until the next call (outside any
	/// pass, e.g. once per map). Null releases them (terrain pixels then take the slope of their triangle, as version 31). FALSE
	/// (nothing kept, logged once): a wrong size, a value out of range or NaN, or a reserved field not 0.
	virtual BOOL STDMETHODCALLTYPE SetTerrainNormals(const RemasterTerrainNormals* normals) = 0;
};
