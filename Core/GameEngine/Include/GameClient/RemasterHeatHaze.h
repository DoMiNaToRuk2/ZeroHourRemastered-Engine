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

// 0 Hour Remastered (heat haze): shimmering air over fires, burning wrecks, flame weapons, beams and exhausts.
//
// DRAWING ONLY. The particle drawing code and the laser drawing code tell the collector what hot things they are drawing this
// frame (read only); the native renderer bends the finished 3D picture a little over them (W3DRemasterHeatHaze.cpp,
// d3d8on11_haze.cpp). Nothing the game logic reads is touched, no random numbers are drawn, nothing is saved.
// Switch: Options.ini RemasterHeatHaze = On / Off (Off when missing), -remasterHeatHaze on|off.

#pragma once

#include "Lib/BaseType.h"

class ParticleSystem;

/// True while the heat haze is on and the native renderer can draw it (set by the renderer features' set-up). The drawing code's
/// hooks test this one flag; false = they do nothing at all.
extern bool g_remasterHeatHazeCollect;

/// Testing aid (-remasterHeatHaze log): also note the hot systems that are NOT on the screen, so a test job's log can say where
/// on the map the fires are. False = one test.
extern bool g_remasterHeatHazeScan;
void RemasterHeatHaze_ScanParticles(ParticleSystem* sys);

/// Is the switch on? (GlobalData.cpp; false in headless runs)
bool RemasterHeatHaze_On();
bool RemasterSkyDome_On();	///< sky track: Options.ini RemasterSkyDome / -remasterSkyDome (GlobalData.cpp); drawing only

/// Particle drawing (W3DParticleSystemManager::doParticles), once per drawn system whose particles were just culled against the
/// screen: a fire, flame or exhaust system adds its on-screen particles to this frame's heat.
void RemasterHeatHaze_NoteParticles(ParticleSystem* sys);

/// Laser drawing (W3DLaserDraw::doDrawModule), once per drawn beam: world start and end, the beam's outer width.
void RemasterHeatHaze_NoteBeam(const Coord3D* start, const Coord3D* end, Real width);

/// Hot air of a fire that is drawn as a cloud (W3DRemasterNapalmLook.cpp), once per drawn frame.
void RemasterHeatHaze_NoteHeat(float x, float y, float z, float radius, float strength);
