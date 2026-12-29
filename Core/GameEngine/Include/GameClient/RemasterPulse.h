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

// 0 Hour Remastered (EMP bomb, truck bombs): their blasts drawn by the shared cloud renderer (W3DRemasterEmpMath.h,
// W3DRemasterTruckMath.h). DRAWING ONLY: it reads the game's particle systems while they are drawn (RemasterNukeCloud's two calls
// pass through here); no random numbers; nothing the logic reads.

#pragma once

#include "Lib/BaseType.h"

class ParticleSystem;
class Drawable;

/// Once per drawn particle frame: moves the blasts on and hands them to the cloud renderer
void RemasterPulse_FrameBegin();
/// True = do not draw this system: the new blast takes its place
Bool RemasterPulse_SkipSystem(ParticleSystem* sys);
/// The burning scraps a high explosive bomb truck throws out, with their flares and smoke: how much of them is still drawn (1 = any other
/// system, 0 = nothing). They hung in the air as separate balls long after the fireball; its own smoke is the end now
Real RemasterPulse_ScrapGain(ParticleSystem* sys);
/// How many EMP pulses are being drawn (the one test per object while there is none)
extern Int s_remasterPulseCount;
/// True = do not draw this model: the EMP bomb's classic ball of lightning (the EMP Patriot's own is another object and stays)
Bool RemasterPulse_HidesModel(const Drawable* draw);
/// True = this is the EMP bomb's second lens flare, shown the classic way (3D clouds off)
Bool RemasterPulse_IsClassicFlare(ParticleSystem* sys);
