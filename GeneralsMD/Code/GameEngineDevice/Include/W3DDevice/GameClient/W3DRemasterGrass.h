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

// 0 Hour Remastered (grasscore track): ground cover - GPU-instanced grass tufts, flowers, weeds, low shrubs and dry scrub on the
// terrain. Placed once per map from the terrain's texture classes (stable hashes of the map cells), drawn each frame as one
// native Direct3D 11 draw per visible patch, right after the terrain (so the shadow map, the ambient occlusion and TAA treat it
// as part of the world). Sways in the shared client wind, flattens round units, clears under structures.
// Switches: Options.ini RemasterGrass = On|Off (Off when missing), RemasterGrassDensity = Low|Medium|High|Ultra (High when
// missing); command line -remasterGrass on|off|log, -remasterGrassDensity <level>. RemasterAutoTrim level 1 = one density lower,
// 2 = Low, 3+ = off. DRAWING ONLY: nothing is written back to the game; no random generator.

#pragma once

class IRemasterD3D11Ext;
class CameraClass;

bool W3DRemasterGrass_On();	///< the switch (false when headless)
void W3DRemasterGrass_DeviceReady(IRemasterD3D11Ext* ext);	///< once the renderer's extension is known (W3DRemaster_InitRendererFeatures)
void W3DRemasterGrass_Prepare();	///< places the grass during the loading screen instead of in the first drawn frame
void W3DRemasterGrass_Draw(CameraClass& camera);	///< inside the OPAQUE pass's begin of the tactical view's scene
void W3DRemasterGrass_Shutdown();
/// A scorch mark / crater / wreck patch at x, y (BaseHeightMapRenderObjClass::addScorch): the ground cover there burns low and dark
void W3DRemasterGrass_AddScorch(float x, float y, float radius);
