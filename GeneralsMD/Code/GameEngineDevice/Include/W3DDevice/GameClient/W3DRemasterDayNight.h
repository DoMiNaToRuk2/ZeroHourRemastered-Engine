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

// dncore track (RemasterDayNight): the day and night cycle's render-side clock. See tracks\daynight-api.md.
// DRAWING ONLY: the clock is the wall clock of drawn frames (stopped while the game is paused), never the logic's frame or
// TheGlobalData's time of day; nothing here writes anything the logic, scripts or AI read.

#pragma once

/// RemasterDayNight resolved (Options.ini RemasterDayNight On / -remasterDayNight on|off|log; Off when missing; off when headless)
bool W3DRemaster_DayNightOn();
/// advance the clock (call once per scene; repeated calls in one frame add nothing); also notices a new game (the clock restarts
/// at the map's own time of day)
void W3DRemaster_DayNightTick();
/// on, in a game (not the shell map), with a map: the cycle is drawn this frame
bool W3DRemaster_DayNightActive();
/// the phase now, 0..1 (0 midnight, 0.25 sunrise, 0.5 noon, 0.75 sunset)
float W3DRemaster_DayNightPhase();
/// the phase the game started at (the map's own time of day)
float W3DRemaster_DayNightStartPhase();
/// 0 = full day .. 1 = full night
float W3DRemaster_DayNightNight();
/// 0 = Light (the default), 1 = Normal
int W3DRemaster_DayNightDarkness();
/// the multiply for the world (1,1,1 when inactive)
void W3DRemaster_DayNightMultiply(float out[3]);
/// dntune: the renderer's colour balance now (RemasterDayNightFrame.balance, 0..1; 0 when inactive)
float W3DRemaster_DayNightBalance();
/// towards the sun or moon now from the map's own direction (classic returned when inactive)
void W3DRemaster_DayNightSunTowards(const float classic[3], float out[3]);
