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

// 0 Hour Remastered (gas clouds): the small adapter between the gas field tracker (W3DRemasterGasClouds.cpp) and the shared
// volumetric cloud renderer (cloudcore, W3DRemasterClouds.h). Only W3DRemasterGasSink.cpp knows the renderer's API. DRAWING ONLY.

#pragma once

struct W3DRemasterGasCloud
{
	float x, y, z;		///< field centre on the ground (world units)
	float radius;		///< field radius (= the weapon's damage radius); the fog never spills past it
	float height;		///< fog slab height (densest at the ground)
	float strength;		///< 0..1 overall density (fade in / out with the field's life)
	float r, g, b;		///< base colour 0..1
	float glow;			///< small self-light 0..1 (reads at night)
	unsigned int seed;	///< per-field look (not random: from the slot and the first frame)
	float ground[36];	///< the ground minus z on ZHRGas' 6 x 6 grid (x fastest): the fog follows slopes
};

bool W3DRemasterGasSink_Available();				///< the renderer draws clouds this frame (switch on, not trimmed to classic)
void W3DRemasterGasSink_Draw(const W3DRemasterGasCloud& c);	///< draw this field's fog in the current frame (call every drawn frame)
