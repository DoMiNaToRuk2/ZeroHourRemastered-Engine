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

// sky track (RemasterSkyDome): the sky's colours for a map, from its own light (the terrain's first global light: ambient and sun),
// its time of day and its weather. Pure and header-only, so the offline self-test (sky_selftest.cpp) checks the same code the game
// runs. Drawing only.

#pragma once

#include <math.h>
#include "W3DDevice/GameClient/W3DRemasterFogShape.h"

enum W3DRemasterSkyTime
{
	W3DREMASTER_SKY_MORNING = 0,
	W3DREMASTER_SKY_AFTERNOON,
	W3DREMASTER_SKY_EVENING,
	W3DREMASTER_SKY_NIGHT
};

struct W3DRemasterSkyShape
{
	float zenith[3], horizon[3], haze[3], ground[3], cloudLit[3], cloudDark[3], glow[3];
	float sunDirection[3];	///< a unit vector towards the sun (or the moon), never below 3 degrees over the horizon
	float cloudCover, cloudOpacity, stars, hazeAmount, hills, landHazeDistance;
};

inline float W3DRemaster_SkyClamp(float v, float lo, float hi)
{
	return v > lo ? (v < hi ? v : hi) : lo;	// NaN gives lo
}

inline void W3DRemaster_SkyMix(const float a[3], float r, float g, float b, float t, float out[3])
{
	out[0] = a[0] + (r - a[0]) * t;
	out[1] = a[1] + (g - a[1]) * t;
	out[2] = a[2] + (b - a[2]) * t;
}

/// time: the map's time of day; snowy: its weather; fog: RemasterFog's strength 0..1 (more haze on the horizon);
/// lightTravel: the direction the sun's light travels (the terrain light's "position": it points down)
inline void W3DRemaster_SkyShape(W3DRemasterSkyTime time, bool snowy, float fog, const float ambient[3], const float diffuse[3], const float lightTravel[3],
	W3DRemasterSkyShape& out)
{
	fog = W3DRemaster_SkyClamp(fog, 0.0f, 1.0f);
	// the haze: the fog track's own colour for this light, so the horizon runs into the distance haze
	W3DRemasterFogShape fogShape;
	W3DRemaster_FogShape(1.0f, ambient, diffuse, fogShape);
	float lum = 0.0f;
	static const float weights[3] = { 0.30f, 0.59f, 0.11f };
	for (int k = 0; k < 3; ++k)
	{
		out.haze[k] = fogShape.color[k];
		lum += weights[k] * (W3DRemaster_SkyClamp(ambient[k], 0.0f, 2.0f) + 0.5f * W3DRemaster_SkyClamp(diffuse[k], 0.0f, 2.0f));
	}
	// how bright the map is lit (about 0.9 on a sunny map): the sky follows it, so a dim map does not get a blazing sky
	const float level = W3DRemaster_SkyClamp(lum / 0.9f, 0.35f, 1.15f);
	const bool night = time == W3DREMASTER_SKY_NIGHT;
	float zen[3], hor[3];
	if (night)
	{
		zen[0] = 0.020f; zen[1] = 0.034f; zen[2] = 0.078f;
		const float dimHaze[3] = { out.haze[0] * 0.55f, out.haze[1] * 0.55f, out.haze[2] * 0.55f };
		W3DRemaster_SkyMix(dimHaze, 0.055f, 0.085f, 0.160f, 0.5f, hor);
		out.cloudLit[0] = 0.15f; out.cloudLit[1] = 0.18f; out.cloudLit[2] = 0.25f;
		out.cloudDark[0] = 0.045f; out.cloudDark[1] = 0.055f; out.cloudDark[2] = 0.085f;
		out.glow[0] = 0.20f; out.glow[1] = 0.24f; out.glow[2] = 0.32f;	// the moon
		out.stars = 0.85f;
		out.cloudCover = 0.38f;
		out.cloudOpacity = 0.75f;
	}
	else if (time == W3DREMASTER_SKY_EVENING)
	{
		zen[0] = 0.20f * level; zen[1] = 0.25f * level; zen[2] = 0.47f * level;
		W3DRemaster_SkyMix(out.haze, 1.00f * level, 0.60f * level, 0.34f * level, 0.6f, hor);
		out.cloudLit[0] = 1.00f * level; out.cloudLit[1] = 0.74f * level; out.cloudLit[2] = 0.52f * level;
		out.cloudDark[0] = 0.40f * level; out.cloudDark[1] = 0.35f * level; out.cloudDark[2] = 0.45f * level;
		out.glow[0] = 1.00f; out.glow[1] = 0.55f; out.glow[2] = 0.24f;
		out.stars = 0.0f;
		out.cloudCover = 0.48f;
		out.cloudOpacity = 0.9f;
	}
	else
	{
		zen[0] = 0.22f * level; zen[1] = 0.40f * level; zen[2] = 0.74f * level;
		W3DRemaster_SkyMix(out.haze, 0.70f * level, 0.80f * level, 0.92f * level, 0.55f, hor);
		if (time == W3DREMASTER_SKY_MORNING)
			W3DRemaster_SkyMix(hor, 0.96f * level, 0.84f * level, 0.70f * level, 0.3f, hor);	// a little of the dawn left
		const float white = level < 1.0f ? level : 1.0f;
		out.cloudLit[0] = 1.00f * white; out.cloudLit[1] = 0.98f * white; out.cloudLit[2] = 0.95f * white;
		out.cloudDark[0] = 0.60f * level; out.cloudDark[1] = 0.65f * level; out.cloudDark[2] = 0.74f * level;
		out.glow[0] = 1.00f; out.glow[1] = 0.92f; out.glow[2] = 0.78f;
		out.stars = 0.0f;
		out.cloudCover = 0.44f;
		out.cloudOpacity = 0.92f;
	}
	if (snowy)
	{
		// a snow sky: grey and closed, the clouds flat
		const float grey = night ? 0.12f : level;
		W3DRemaster_SkyMix(zen, 0.58f * grey, 0.62f * grey, 0.69f * grey, 0.78f, zen);
		W3DRemaster_SkyMix(hor, 0.80f * grey, 0.83f * grey, 0.86f * grey, 0.7f, hor);
		W3DRemaster_SkyMix(out.cloudLit, 0.86f * grey, 0.88f * grey, 0.91f * grey, 0.7f, out.cloudLit);
		W3DRemaster_SkyMix(out.cloudDark, 0.52f * grey, 0.56f * grey, 0.62f * grey, 0.7f, out.cloudDark);
		out.cloudCover = 0.86f;
		out.cloudOpacity = 0.95f;
		out.stars *= 0.15f;
		for (int k = 0; k < 3; ++k)
			out.glow[k] *= 0.35f;
	}
	for (int k = 0; k < 3; ++k)
	{
		out.zenith[k] = W3DRemaster_SkyClamp(zen[k], 0.0f, 2.0f);
		out.horizon[k] = W3DRemaster_SkyClamp(hor[k], 0.0f, 2.0f);
	}
	// the far land: the haze's colour darker and a touch earthier (snow: nearly the haze, the land is white)
	const float earth[3] = { 1.05f, 1.0f, 0.88f };
	for (int k = 0; k < 3; ++k)
		out.ground[k] = W3DRemaster_SkyClamp(out.haze[k] * (snowy ? 0.94f : 0.70f * earth[k]), 0.0f, 2.0f);
	out.hazeAmount = 0.55f + 0.35f * fog;
	out.hills = 0.9f;
	out.landHazeDistance = 2600.0f - 1100.0f * fog;
	// towards the sun: against the light's travel; kept a little over the horizon
	float d[3] = { -lightTravel[0], -lightTravel[1], -lightTravel[2] };
	float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (!(len > 1e-4f) || !(len < 1e12f))
	{
		d[0] = 0.0f; d[1] = 0.0f; d[2] = 1.0f;
		len = 1.0f;
	}
	for (int k = 0; k < 3; ++k)
		d[k] /= len;
	if (d[2] < 0.0f)
		d[2] = -d[2];
	if (d[2] < 0.05f)
	{
		d[2] = 0.05f;
		len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		for (int k = 0; k < 3; ++k)
			d[k] /= len;
	}
	for (int k = 0; k < 3; ++k)
		out.sunDirection[k] = d[k];
}

/// The far land in the map's own ground colour: tex is the average unlit colour of the map's ground near its edges (0..1, from the
/// terrain textures, read only), lit like flat ground by the map's light and washed a little towards the haze. Leaves out.ground as it
/// is when tex is missing or black (the haze-based colour then stays).
inline void W3DRemaster_SkyGroundFromMap(const float tex[3], const float ambient[3], const float diffuse[3], const float lightTravel[3],
	W3DRemasterSkyShape& out)
{
	float t[3], sum = 0.0f;
	for (int k = 0; k < 3; ++k)
	{
		t[k] = W3DRemaster_SkyClamp(tex[k], 0.0f, 1.0f);
		sum += t[k];
	}
	if (!(sum > 0.03f))
		return;
	// how much the sun lights flat ground: the light's travel points down
	float len = sqrtf(lightTravel[0] * lightTravel[0] + lightTravel[1] * lightTravel[1] + lightTravel[2] * lightTravel[2]);
	float down = (len > 1e-4f && len < 1e12f) ? -lightTravel[2] / len : 0.7f;
	down = W3DRemaster_SkyClamp(down, 0.0f, 1.0f);
	for (int k = 0; k < 3; ++k)
	{
		const float light = W3DRemaster_SkyClamp(ambient[k], 0.0f, 2.0f) + W3DRemaster_SkyClamp(diffuse[k], 0.0f, 2.0f) * down;
		const float lit = t[k] * W3DRemaster_SkyClamp(light, 0.15f, 1.6f);
		out.ground[k] = W3DRemaster_SkyClamp(lit + (out.haze[k] - lit) * 0.18f, 0.0f, 2.0f);
	}
}

/// The edge fade's width for a map border of border world units: short, so the border strip turns into far land just past the play
/// area's edge, where the game's own border shroud has already gone black (nothing when the map has none)
inline float W3DRemaster_SkyEdgeWidth(float border)
{
	if (!(border > 20.0f))
		return 0.0f;
	const float w = border * 0.3f;
	return w < 40.0f ? 40.0f : (w < 200.0f ? w : 200.0f);
}
