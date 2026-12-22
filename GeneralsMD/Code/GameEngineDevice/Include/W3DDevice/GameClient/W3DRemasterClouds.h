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

// 0 Hour Remastered (cloudcore track): volumetric clouds - the game side's API (the shared core; the nuke and gas tracks use it).
// DRAWING ONLY: the clouds are pictures. Nothing here is read by the game logic; no random numbers; nothing saved or sent.
//
// Switches (Options.ini, Off / High when missing; the command line overrides):
//   RemasterVolumetricClouds = On|Off          -remasterVolumetricClouds on|off
//   RemasterCloudQuality = Low|Medium|High     -remasterCloudQuality low|medium|high
//   testing aid: -remasterCloudTest show|grid|<n>  (test clouds round the camera's first look-at point; see the .cpp)
// RemasterAutoTrim: level 1 = one quality step lower, level 2 = Low, level 3 and 4 = classic (no clouds: W3DRemasterClouds_Drawing()
// turns false, so the callers show the game's own particles again).
//
// Shape parameters (W3DRemasterCloudDesc.shapeParams):
//   FOG:      [0] top softness 0..1 (part of the height that fades), [1] edge softness 0..1 (part of the radius), [2] heaviness 0..1,
//             [3] see-through 0..1 (units standing in the fog show through this much more); desc.ground = the ground under it
//   MUSHROOM: [0] stem radius, [1] cap centre height, [2] cap half thickness (x height), [3] cap radius (x radius),
//             [4] ground ring radius (x radius, 0 = none), [5] ground ring thickness (x height)
//   PUFF:     [0] fire ball surface 0..1 (dark veins and hot cells in its glow; 0 = plain glow). A heap; height = 2 x radius gives a ball

#pragma once

#include "W3DDevice/GameClient/W3DRemasterCloudsMath.h"

class IRemasterD3D11Ext;

/// The switch (false when headless or off)
bool W3DRemasterClouds_On();
/// true while clouds are really drawn: the switch on, the renderer able (extension 27) and RemasterAutoTrim not at the classic
/// level. Callers that replace the game's own particles with a cloud hide those particles only while this is true.
bool W3DRemasterClouds_Drawing();
/// As W3DRemasterClouds_Drawing, for the one-pass blasts (W3DREMASTER_CLOUD_BLAST): they are so cheap that RemasterAutoTrim never
/// takes them away (the classic nuke's hundreds of grey sprites cost more).
bool W3DRemasterClouds_DrawingBlasts();
/// The quality being drawn (0 low .. 2 high; -1 when not drawing)
int W3DRemasterClouds_Quality();
/// The clouds' clock in seconds (real time while the game runs; stands still while paused)
float W3DRemasterClouds_Time();

/// Immediate mode: draw this cloud in the current drawn frame only (call every drawn frame while it should show). false = no room
/// (128 per frame) or clouds off.
bool W3DRemasterClouds_Add(const W3DRemasterCloudDesc& cloud);

/// Timed mode: the core blends the keys over the cloud's life (logic frames: it follows the game speed, pauses and replays) and
/// fades it in / out (fractions of its life). Returns an id (> 0), 0 when off or full (64 timed clouds). keys: 1..5, sorted by at.
int W3DRemasterClouds_Spawn(const W3DRemasterCloudKey* keys, int keyCount, unsigned int startLogicFrame, unsigned int lifeFrames,
	float fadeIn, float fadeOut);
/// Moves a timed cloud's foot (and its glow) by the given world offset change: follow an object. false = unknown id.
bool W3DRemasterClouds_Move(int id, float x, float y, float z);
/// Ends a timed cloud early: it fades out over fadeFrames logic frames (0 = at once).
void W3DRemasterClouds_End(int id, unsigned int fadeFrames);
/// Forgets every timed cloud (a new map does it by itself).
void W3DRemasterClouds_Clear();

// --- called by the renderer features (W3DRemasterRenderTools.cpp) ---
/// After the device is made: reads the switches, logs, and lets the renderer make its noise (no hitch at the first cloud)
void W3DRemasterClouds_DeviceReady(IRemasterD3D11Ext* ext);
/// The view's 3D scene is complete: this frame's clouds go to the renderer (drawn at WorldSceneDone right after)
void W3DRemasterClouds_Submit(IRemasterD3D11Ext* ext);
