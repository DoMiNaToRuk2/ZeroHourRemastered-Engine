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

// 0 Hour Remastered: testing aids for renderer work (docs\DX11_DESIGN.md, milestone M0). Client only;
// each one does nothing unless its command line switch is given.

#pragma once

/// -remasterDumpCaps <file>: writes the D3D8 caps oracle (caps, adapter, formats, MSAA, texture memory)
/// of the device that was just created.
void W3DRemaster_DumpCapsIfRequested();

/// -d3d8on11SelfTest <report> [-d3d8on11SelfTestRef <D3D8 report>]: runs the D3D8on11 resource self-test
/// (milestone M3) on the device that was just created, under any renderer, writes the report and ends the
/// process with exit code 0 (pass) or 1 (fail), because the test leaves the device in an arbitrary state.
void W3DRemaster_SelfTestIfRequested();

/// Lag fix: above normal process priority while the game has the focus (called at the start of every W3DDisplay::draw).
void W3DRemaster_FocusPriority();

/// -remasterCaptureFrames <f1,f2,...> [-remasterCaptureDir <dir>]: saves the finished back buffer as
/// <dir>\f<frame>.png the first time the logic frame reaches each listed frame. F9 testing aid: an entry "f.j" saves the j-th
/// rendered frame after the logic reached frame f (0 = the first; smooth mode draws several per logic frame) as
/// <dir>\f<frame>_<jj>.png. Call right before the frame is presented (once per rendered frame).
void W3DRemaster_CaptureFrameIfRequested();

/// Smooth track (RemasterAutoTrim): called once per drawn frame (from W3DRemaster_CaptureFrameIfRequested). Watches the frame
/// rate and moves the trim level. Drawing only.
void W3DRemaster_AutoTrimFrame();
/// The trim level now: 0 = everything drawn .. 4 (RemasterAutoTrim::levelText). Read by client drawing code only.
int W3DRemaster_AutoTrimLevel();
/// Smoothness checks: tell the long-frame log that this much of the current frame went on a first-time load (sound files).
/// Any thread. Only feeds the "RemasterLongFrame" release-log lines.
void W3DRemaster_NoteLoadStall(double milliseconds);
void W3DRemaster_NoteModelTime(double milliseconds);	///< models made or loaded on the main thread (long-frame log)
/// The normal and roughness map files that will be linked to this texture; they may not exist. None when normal maps are off.
void W3DRemaster_NormalMapFiles(const char* textureName, std::vector<AsciiString>& files);
/// Paints the track dust picture (W3DParticleSys.cpp) during the loading screen instead of at the first dust of the match.
void W3DRemaster_PrepareTrackDust();

/// -remasterCaptureList (W3DRemasterCaptureList.cpp): saves the finished back buffer as a PNG (the same code as the captures
/// above); false when it could not be read or written.
bool W3DRemaster_SaveBackBufferPNG(const char* pathname);

/// -remasterCaptureList: switches the native renderer's debug view while the game runs (names as -remasterDebugView: depth,
/// hdr, bloom, bloomsource, shadow; empty, off or none = off). 1 = set, 0 = unknown name (nothing changed), -1 = the renderer
/// has no extension of the version the view needs (nothing changed).
int W3DRemaster_SetDebugViewByName(const char* name);

// ---------------------------------------------------------------------------------------------------
// W1 (PLAN.md "Next phase", docs\DX11_DESIGN.md section 5.6): the native renderer's extension interface and the pass
// markers. With DX8, dgVoodoo, the proxy or after the automatic DX8 fallback the device has no extension: every marker is
// one test of a null pointer, and one release-log line says the renderer features are off.

/// The passes, in the values of RemasterPass (D3D8on11Ext.h; checked there at compile time).
enum W3DRemasterPass
{
	W3DREMASTER_PASS_WORLD = 0,	///< W3DDisplay::draw: drawViews() (the tactical view's 3D world, also the shell map)
	W3DREMASTER_PASS_TERRAIN,	///< RTS3DScene::Customized_Render: the height map
	W3DREMASTER_PASS_OPAQUE,	///< RTS3DScene::Flush: shadow decals, opaque meshes, occluded objects, trees, stencil shadows
	W3DREMASTER_PASS_WATER,	///< RTS3DScene::Flush: the static sort lists (water)
	W3DREMASTER_PASS_TRANSLUCENT,	///< RTS3DScene::Flush: translucent meshes without per-polygon sorting
	W3DREMASTER_PASS_PARTICLES,	///< RTS3DScene::Flush: particles, heat-haze smudges, the sorted translucent polygons
};

/// Installed as DX8Wrapper_DeviceHook by W3DDisplay::init: asks each new device once for the extension and writes the
/// "Renderer features:" line to the release log.
void W3DRemaster_InstallDeviceHook();
/// shade (plan B): the release-log summary of smooth shading on round parts (W3DDisplay's destructor); nothing when it is off
void W3DRemaster_LogSmoothShadingSummary();

/// Begin (true) or end (false) a pass; nothing at all without the extension.
void W3DRemaster_MarkPass(W3DRemasterPass pass, bool begin);

/// true when the device is the native renderer (the extension is there).
bool W3DRemaster_HasRendererExtension();

class CameraClass;
/// F8 chunk 3 (RemasterWater): called by RTS3DScene::Flush right after the Terrain pass begins. Arms the scene's water frame
/// when the feature is on, the pass is the default scene pass (sceneAllows), the shell is not active and a water area's box
/// meets the camera's frustum (otherwise the frame costs nothing). WATER's and WORLD's end disarm it.
void W3DRemaster_WaterSceneBegin(const CameraClass& camera, bool sceneAllows);

/// W5/F5 chunk 2 (RemasterShadows): called by RTS3DScene::Flush right after the Opaque pass begins. sunTowards is the direction
/// from the ground towards the sun (the classic shadows' light), shadowColor the map's classic shadow colour (ARGB), minZ / maxZ
/// the terrain's height range; sceneAllows is false where the classic shadows are not drawn either (custom pass modes). Sets
/// DX8Wrapper_ClassicShadowsReplaced for this pass when the renderer's shadow map replaces the classic shadows (or when the
/// testing aid -remasterShadowClassic off leaves every shadow out); W3DRemaster_ShadowPassEnd clears it.
/// W5/F5 chunk 3: true while the sun shadow map is on and the shell is not active (the scene then fits the map to the view's terrain)
bool W3DRemaster_ShadowsWanted();
/// W5/F5 chunk 4: called at the Terrain pass's begin (so the terrain can cast and its depth is copied only for an armed frame);
/// ambient / diffuse are the objects' lights (0x00RRGGBB) for the physical model.
void W3DRemaster_ShadowPassBegin(bool sceneAllows, const float sunTowards[3], const float sunPosition[3], unsigned int shadowColor, float minZ, float maxZ,
	unsigned int ambient, unsigned int diffuse);
void W3DRemaster_ShadowPassEnd();
/// W5/F5 chunk 5: one of the frame's dynamic point lights (W3DDynamicLight: full within innerRange, none beyond outerRange)
struct W3DRemasterShadowLight
{
	float position[3];
	float innerRange, outerRange;
	float diffuse[3];
	float ambient[3];
};
/// W5/F5 chunk 5: the armed frame's dynamic point lights (fires, explosions; at most 16 are used): the shadow never takes away the
/// light they add. Nothing happens without an armed frame.
void W3DRemaster_ShadowLights(const W3DRemasterShadowLight* lights, int count);
/// fx track: true while the lit particles are on (the scene then collects its sun and dynamic lights for them)
bool W3DRemaster_FxWanted();
/// fx track: this scene's sun (towards it, not normalised), sun diffuse and ambient (0..1) and dynamic point lights, given at the
/// Terrain pass's begin; handed to the renderer at the Particles pass's begin. sceneAllows false (mirror and custom passes) = none.
/// fx track: diagnostics of the dynamic light list for the release log (read only): every 600 calls one line with the totals
void W3DRemaster_FxLightStats(int total, int enabled, int point, int ranged, int inView);
void W3DRemaster_FxSceneLights(bool sceneAllows, const float sunTowards[3], const float sunColor[3], const float ambient[3],
	const W3DRemasterShadowLight* lights, int count);
/// W5/F5 chunk 4: true while the map is on and objects just off screen should cast into the view (lengthScale: RemasterShadowLength)
bool W3DRemaster_ShadowOffscreenWanted(float* lengthScale);
/// the shadow look is not one of the long ones (RemasterShadowLength up to 1.25): shadows are kept at most as long as the object is high
bool W3DRemaster_ShadowLengthLimited();
/// the sun point the shadow map uses now (day and night cycle, length limit) from the map's own; in W3DScene.cpp
void W3DRemaster_ShadowSunPoint(const float classic[3], float out[3]);
/// W5/F5 chunk 4: RemasterShadowInfantryDecals = On with the map on: infantry keep their decal (and cast no map shadow)
bool W3DRemaster_ShadowInfantryDecalsKept();
/// W5/F5 chunk 4: true when this render object's classic shadow decal stays with the map on (infantry with RemasterShadowInfantryDecals)
class RenderObjClass;
bool W3DRemaster_ShadowKeepsDecal(RenderObjClass* robj);
/// W5/F5 chunk 4: between these the draws only cast into the armed shadow map and are never drawn into the picture (the scene's
/// objects just off screen); Begin returns false (and nothing is to be drawn) when no frame is armed
bool W3DRemaster_ShadowCastOnlyBegin();
void W3DRemaster_ShadowCastOnlyEnd();
/// Version 33: around the height map's own draws (the terrain mesh); the renderer leaves them out of the shadow map when it shadows
/// the terrain from the heights
void W3DRemaster_TerrainMeshShadowBegin();
void W3DRemaster_TerrainMeshShadowEnd();
/// F4 chunk 2 (RemasterSSAO): called at the Terrain pass's begin, right after W3DRemaster_ShadowPassBegin, with the same sun and
/// objects' lights; arms the renderer's ambient occlusion for this World pass (nothing while it is off, behind the menus or where
/// sceneAllows is false: the water's mirror, custom passes). F4 chunk 3: true when the renderer armed it (the frame's dynamic
/// lights are then handed over through W3DRemaster_ShadowLights for its ambient model).
bool W3DRemaster_AoPassBegin(bool sceneAllows, const float sunTowards[3], unsigned int ambient, unsigned int diffuse);

#include "W3DDevice/GameClient/W3DRemasterFogShape.h"	// fog track: the haze's shape (pure, offline self-test)

/// Begins a pass for the lifetime of the object.
class W3DRemasterPassScope
{
public:
	explicit W3DRemasterPassScope(W3DRemasterPass pass) : m_pass(pass) { W3DRemaster_MarkPass(pass, true); }
	~W3DRemasterPassScope() { W3DRemaster_MarkPass(m_pass, false); }

private:
	W3DRemasterPassScope(const W3DRemasterPassScope&);
	W3DRemasterPassScope& operator=(const W3DRemasterPassScope&);
	W3DRemasterPass m_pass;
};
