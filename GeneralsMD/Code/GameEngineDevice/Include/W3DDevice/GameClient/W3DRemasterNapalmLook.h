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
// 0 Hour Remastered (black napalm, the enhanced looks): the game side of W3DRemasterNapalmLookMath.h. DRAWING ONLY: reads the black
// napalm particle systems while they are drawn; no random numbers, nothing the game logic reads. TESTING AID so far: without
// -remasterBlastLook 1..3 on the command line nothing of it runs and black napalm is drawn as approved (W3DRemasterFireArtMath.h).
//
// To drop it: delete W3DRemasterNapalmLook.h/.cpp, W3DRemasterNapalmLookMath.h, clouds_napalm.hlsli and every line that names them.
// To drop one look only: its LOOK_ value in W3DRemasterNapalmLookMath.h and its "f.look" branches in clouds_napalm.hlsli.

#pragma once

#include <list>
#include <vector>

#include "W3DDevice/GameClient/W3DRemasterFlameJetMath.h"

class ParticleSystem;

/// 0 = the approved look
int W3DRemasterNapalmLook_Look();
/// Once a drawn frame: follows the fires, hands one cloud each to the renderer, adds burning drops to puffs (the fire art's sprites)
void W3DRemasterNapalmLook_Frame(const std::list<ParticleSystem*>& systems, std::vector<ZHRJet::Puff>& puffs);
/// Is this system's fire drawn as that cloud (its own puffs are not drawn then)?
bool W3DRemasterNapalmLook_Owns(ParticleSystem* sys);
/// Is there such a fire within reach of this place?
bool W3DRemasterNapalmLook_Near(float x, float y, float reach);
/// A new map
void W3DRemasterNapalmLook_Forget();
