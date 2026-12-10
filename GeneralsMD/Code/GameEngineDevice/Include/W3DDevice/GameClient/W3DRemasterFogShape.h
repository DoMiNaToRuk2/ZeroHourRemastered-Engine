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

// 0 Hour Remastered fog track (RemasterFog): the haze of a strength 0..1 for the map's sun light (its ambient and diffuse, 0..2 per
// channel): the colour (the map's own light, a little desaturated, 0.04..0.9) and the shape handed to the renderer
// (RemasterFogFrame). Pure and header-only, so the offline self-test (fog_selftest.cpp) checks the same code the game runs.

#pragma once

struct W3DRemasterFogShape
{
	float color[3];
	float clearScale, fullScale, distanceMax, heightMax, heightRange, skyAmount;
};

/// The haze's shape for a strength (0..1) and the map's sun light (ambient, diffuse: the terrain's first global light); pure, so the
/// offline self-test can check it (W3DRemaster_FogShape)
inline void W3DRemaster_FogShape(float strength, const float ambient[3], const float diffuse[3], W3DRemasterFogShape& out)
{
	if (!(strength >= 0.0f))
		strength = 0.0f;
	if (strength > 1.0f)
		strength = 1.0f;
	float c[3];
	for (int k = 0; k < 3; ++k)
	{
		const float a = ambient[k] > 0.0f ? (ambient[k] < 2.0f ? ambient[k] : 2.0f) : 0.0f;	// NaN gives 0
		const float d = diffuse[k] > 0.0f ? (diffuse[k] < 2.0f ? diffuse[k] : 2.0f) : 0.0f;
		c[k] = a * 0.75f + d * 0.5f;	// the light that fills the air: the sky's (ambient) and some of the sun's
	}
	// a little less saturated than the light (air scatters all colours), and never black or blinding
	const float lum = c[0] * 0.30f + c[1] * 0.59f + c[2] * 0.11f;
	for (int k = 0; k < 3; ++k)
	{
		float v = c[k] + (lum - c[k]) * 0.25f;
		v = v < 0.04f ? 0.04f : (v > 0.9f ? 0.9f : v);
		out.color[k] = v;
	}
	out.clearScale = 1.0f;	// the haze starts at the look-at point (the screen's middle; everything nearer stays clear)
	out.fullScale = 1.5f;	// the game's camera is steep: the top of the screen is about 1.4-1.5 x the look-at distance away
	out.distanceMax = 0.6f * strength;
	out.heightMax = 0.32f * strength;
	out.heightRange = 50.0f;
	out.skyAmount = 0.8f * strength;
}
