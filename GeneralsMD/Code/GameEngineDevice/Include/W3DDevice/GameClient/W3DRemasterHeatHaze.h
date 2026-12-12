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

// 0 Hour Remastered (heat haze): the frame's heat sources, collected from what the particle and laser drawing code draws.
// Drawing only (see GameClient/RemasterHeatHaze.h).

#pragma once

struct W3DRemasterHazeSource
{
	float x, y, z;	///< world
	float radius;
	float strength;
	float rise;
};

struct W3DRemasterHazeStats
{
	int fire, flame, exhaust, beam;	///< sources by kind in the frame just taken
	int particles;	///< hot on-screen particles added
	int dropped;	///< particles the table had no room for
	float strongest;	///< the strongest source's strength
	float strongestX, strongestY;	///< and where it is
	const char* topSystem;	///< the on-screen particle system that added the most heat ("" when none)
};

/// Turns the collecting on or off (off also empties it). scan: the testing aid that also notes hot systems off the screen.
void W3DRemasterHeatHaze_Enable(bool on, bool scan);

/// Testing aid: the hottest places on the whole map in the frame just drawn, as "x,y(weight) x,y(weight) ..." (empty when none).
void W3DRemasterHeatHaze_ScanText(char* text, int size);

/// Takes everything collected since the last call (and empties the collector): up to max sources, strongest first.
/// seconds = the shimmer's clock (it stands still while paused is true).
int W3DRemasterHeatHaze_Take(W3DRemasterHazeSource* out, int max, bool paused, float* seconds, W3DRemasterHazeStats* stats);
