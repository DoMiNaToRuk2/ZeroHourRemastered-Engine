/*
**	0 Hour Remastered: rain (Options.ini RemasterRain = 0 off (default) / 1 some maps / 2 always, -remasterRain off|some|always).
**	Drawing only: camera-relative rain streaks in 3 depth layers, splash flecks on the ground near the camera, wet ground
**	(darker, with a cool sheen towards the horizon) and an overcast grade of the 3D world. Never read by the game logic; no
**	random numbers (hashes only); no audio.
*/
#pragma once

class RenderInfoClass;

/// After the terrain of the main 3D view is drawn: the wet ground (a full-screen multiply of what is drawn so far: the
/// ground, roads and decals). Nothing unless the current map has rain.
void W3DRemasterRain_AfterTerrain(RenderInfoClass &rinfo);

/// Before the particles of the main 3D view: the overcast grade, then the rain streaks and splash flecks.
void W3DRemasterRain_BeforeParticles(RenderInfoClass &rinfo);

/// True while the current map has rain (for the log / testing).
bool W3DRemasterRain_Active();
