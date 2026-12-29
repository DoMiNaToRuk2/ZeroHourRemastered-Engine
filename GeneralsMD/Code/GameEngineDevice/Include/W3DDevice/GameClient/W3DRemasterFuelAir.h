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

// 0 Hour Remastered (Fuel Air Bomb): the game side of W3DRemasterFuelAirMath.h. DRAWING ONLY: told which effect lists were shown, looks at
// the particle systems while they are drawn; no random numbers, nothing the game logic reads.
//
// The MOAB's ignition uses the very same particle systems and the Aurora's bomb ends with the very same final effect, so a bomb is
// known by its effect lists (FX_DaisyCutterExplode, ...Ignite, ...FinalExplosion), never by a particle's name alone.

#pragma once

#include "Lib/BaseType.h"

struct Coord3D;
class ParticleSystem;

/// An effect list was shown here (from the shockwaves' hook). True = this is a fuel air bomb's detonation that is drawn as one cloud
/// (the older ring bloom is then not needed).
bool W3DRemasterFuelAir_FX(const char* fxName, const Coord3D* pos);
/// Every drawn frame: now = the logic time in frames, available = the renderer draws blasts
void W3DRemasterFuelAir_FrameBegin(float now, bool available);
/// For every particle system in the draw loop: true = the cloud is drawn instead of it
bool W3DRemasterFuelAir_SkipSystem(ParticleSystem* sys);
