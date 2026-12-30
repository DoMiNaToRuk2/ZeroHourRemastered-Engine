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

// 0 Hour Remastered (nuke clouds): the mushroom cloud of nukes drawn as a lit 3D volumetric cloud.
//
// DRAWING ONLY. The particle drawing code (W3DParticleSystemManager::doParticles) shows us every particle system once per
// drawn frame. The game's own mushroom systems (Nuke*, NukeCannon*, NukeGLA*) tell us where and when a nuke went off; we then
// hand a mushroom shape (W3DRemasterNukeCloudMath.h) to the shared cloud renderer and, while that renderer is drawing, the
// classic cap / stem / rolling ring / flat fireball-disc systems are not drawn (they still run exactly as before - nothing about the particles
// changes). Flash, ground fire ring, blast / shock waves and the radiation glow stay (our cloud draws its own glowing fireball).
// Nothing the game logic reads is touched, no random numbers are drawn, nothing is saved.
// Switch: the cloud renderer's RemasterVolumetricClouds (Off when missing). Implementation: W3DRemasterNukeCloud.cpp.

#pragma once

#include "Lib/BaseType.h"

class ParticleSystem;

/// Once per drawn particle frame, before the systems are looked at (moves the clouds on, testing aid).
void RemasterNukeCloud_FrameBegin();

/// For every particle system in the draw loop. True = do not draw this system (its new cloud is drawn instead).
Bool RemasterNukeCloud_SkipSystem(ParticleSystem* sys);

/// The parts of a neutron shell's blast (its particles are the game's; the drawing gives them better pictures).
enum RemasterNeutronPart
{
	REMASTER_NEUTRON_NONE = 0,
	REMASTER_NEUTRON_HIDDEN,	///< the flat fire ring: the cloud renderer draws it
	REMASTER_NEUTRON_HEART,		///< the sparks of the white-hot heart
	REMASTER_NEUTRON_FIRE,		///< the fireball they turn into
	REMASTER_NEUTRON_SMOKE,		///< the dark puffs
	REMASTER_NEUTRON_FLAME,		///< the wide orange flame of the first moment
	REMASTER_NEUTRON_FLARE,		///< the light on the ground
	REMASTER_NEUTRON_LENS,		///< the lens flare of the first tenths of a second
	REMASTER_NEUTRON_LAIDFLARE	///< the same light with 3D clouds off (only laid on the ground properly)
};

/// What the system RemasterNukeCloud_SkipSystem was just asked about is of a neutron shell's blast (RemasterNeutronPart).
Int RemasterNukeCloud_NeutronPart(const ParticleSystem* sys);

/// Test looks 1 to 3 of the neutron shell: tints the game's own light on the ground (nothing for the approved look, 0)
void RemasterNukeCloud_NeutronLight(Real rgb[3]);
