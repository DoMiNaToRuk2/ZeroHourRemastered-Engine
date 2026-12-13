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

// 0 Hour Remastered (dnlights track): night lights for the day and night cycle. As the drawn light goes from dusk into night,
// civilian buildings' windows switch on one by one (painted on the buildings' own walls by the renderer), warm light spills on
// the ground round them, street lamps get a glowing bulb and a sodium-coloured pool, and base buildings get a cool floodlight
// pool; at dawn it all switches off again. Each building has its own switch-on moment (a hash of its position), so a town lights
// up gradually. Extension version 29 (SetNightLightFrame), 64-bit native renderer only.
//
// DRAWING ONLY: read from client state (drawables, their templates and positions, the shroud); nothing is written back to the game;
// no GameLogicRandom (or any random generator); the night amount comes from the render-side day / night clock (never from or into
// TheGlobalData's time of day).
//
// Input: W3DRemaster_DayNightNight() of the day and night cycle (RemasterDayNight, dncore) while it is active (0 = day .. 1 = full
// night); else W3DRemasterNightLights_SetNight(night) if someone called it; else the testing aid.
// Testing aid -remasterNightLights on|off|log|<0..1>: on / log = lights from the map's own time of day while no cycle gives a
// night amount (night 1, evening 0.6, morning 0.25, day 0); a number forces that night amount.

#pragma once

class IRemasterD3D11Ext;

/// The day / night cycle's night amount for this drawn frame: 0 = day (no lights) .. 1 = full night. Values outside are clamped.
/// Called with a value, the lights are on for the rest of the match (the cycle owns them); not called, they follow the testing aid.
void W3DRemasterNightLights_SetNight(float night);

/// true while night lights may draw (the cycle is active or gave a night amount, or the testing aid is on) and the renderer has extension 29
bool W3DRemasterNightLights_Active();

/// Once per scene, at the TERRAIN pass's begin (W3DRemaster_MarkPass): collects this frame's lights and arms the renderer.
void W3DRemasterNightLights_SceneBegin(IRemasterD3D11Ext* ext);
