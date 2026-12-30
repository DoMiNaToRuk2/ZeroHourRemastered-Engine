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
// 0 Hour Remastered (black napalm): the game side of W3DRemasterNapalmMath.h. DRAWING ONLY: reads the black napalm particle systems while
// they are drawn; no random numbers, nothing the game logic reads. A fire that gets no cloud (3D clouds off, too many fires, no room in
// the frame's cloud list) is drawn as flame pictures at the game's own particles: W3DRemasterFireArtMath.h, blackPuffs.

#pragma once

#include <list>
#include <vector>

#include "W3DDevice/GameClient/W3DRemasterFlameJetMath.h"

class ParticleSystem;
struct Coord3D;

/// Once a drawn frame: follows the fires, hands one cloud each to the renderer, adds burning drops to puffs (the fire art's sprites)
void W3DRemasterNapalm_Frame(const std::list<ParticleSystem*>& systems, std::vector<ZHRJet::Puff>& puffs);
/// Is this system's fire drawn as that cloud (its own puffs are not drawn then)?
bool W3DRemasterNapalm_Owns(ParticleSystem* sys);
/// Is there such a fire within reach of this place?
bool W3DRemasterNapalm_Near(float x, float y, float reach);
/// Where a black napalm system burns: a missile's fire field hangs on its drawable, others on an object; their own place is only the
/// offset there. If what it hung on is gone: its fire's place, else (guess) the middle of its particles. false = nowhere
bool W3DRemasterNapalm_PlaceOf(ParticleSystem* sys, Coord3D& at, bool guess);
/// A new map
void W3DRemasterNapalm_Forget();
