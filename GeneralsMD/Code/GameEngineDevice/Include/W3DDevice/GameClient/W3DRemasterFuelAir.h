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
// The Alpha Aurora (Superweapon General) opens with AirF_FX_AuroraBombExplode and ends with that same final effect too: it keeps the
// game's own, much smaller fire (AuroraArt in W3DParticleSys.cpp) and is only listened for, so that it is not taken for a Fuel Air Bomb.

#pragma once

#include "Lib/BaseType.h"

struct Coord3D;
class ParticleSystem;

/// A mod brings its own particle systems or effect lists: the blasts that are known by their effect list are shown as its author made
/// them (Fuel Air Bomb, neutron shell, black napalm, Aurora, SCUD Storm)
bool W3DRemasterFuelAir_ModEffects();
/// The effect lists W3DRemasterFuelAir_FX listens for: its own spelling of the name (lives for ever), nullptr = any other
const char* W3DRemasterFuelAir_KnownFX(const char* fxName);
/// An effect list was shown here (from the shockwaves' hook). true = this is the detonation of a bomb that is drawn as one cloud: the
/// older ring bloom is then not needed
bool W3DRemasterFuelAir_FX(const char* fxName, const Coord3D* pos);
/// Every drawn frame: now = the logic time in frames, available = the renderer draws blasts
void W3DRemasterFuelAir_FrameBegin(float now, bool available);
/// Is this system (one of those the neutron shell has too) part of an Alpha Aurora's blast?
bool W3DRemasterFuelAir_IsAlphaAurora(ParticleSystem* sys);
/// Is the cloud of an Alpha Aurora's bomb (W3DRemasterAlphaMath.h) drawn where this system's particles are, or at this place? false = its
/// fire is the game's own particles alone (3D clouds or New Fire off, too many bombs, no room in the frame's cloud list)
bool W3DRemasterFuelAir_AlphaCloudOver(ParticleSystem* sys);
bool W3DRemasterFuelAir_AlphaCloudAt(float x, float y);
/// For every particle system in the draw loop: true = the cloud is drawn instead of it
bool W3DRemasterFuelAir_SkipSystem(ParticleSystem* sys);
