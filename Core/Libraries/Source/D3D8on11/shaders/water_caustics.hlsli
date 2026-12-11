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

// 0 Hour Remastered (RemasterWaterCaustics): the flickering light patterns the sun makes on the bed of shallow water, for
// water.hlsl. Drawing only, our own maths, no texture.
//
// A network of bright lines: two smooth noise fields drift across the bed in different directions; where they are equal
// (abs of their difference near 0) there is a line, so the lines bend, split and join all the time as the fields slide past
// each other. Two such networks of different size are laid over each other (the min of the two distances). The lines get a
// slightly wider red and a slightly narrower blue core (a faint colour fringe, like light split by the waves). Far from the
// camera, where a line would be thinner than a pixel, the lines get wider and dimmer in step, so the pattern melts into
// its average instead of shimmering.
//
// This file is written in the part of HLSL that is also C++ (no swizzles, no out parameters), so the offline self-test
// (scratchpad\caustics\ca_selftest.cpp) compiles the very same code with a few small float2 / float4 helper types.

#define WATER_CAUSTIC_CELL_A 9.0	// world units per noise cell of the big network
#define WATER_CAUSTIC_CELL_B 5.2	// ... and of the small one
#define WATER_CAUSTIC_WIDTH 0.13	// a line's half width, as a difference of the two noise values
#define WATER_CAUSTIC_DRIFT 0.09	// noise cells per second each field drifts (the lines themselves move faster and change shape)
#define WATER_CAUSTIC_FADE_MIN 4.0	// the patterns are gone at this depth (world units) at least ...
#define WATER_CAUSTIC_FADE_MAX 10.0	// ... and at most (1.5 x the map's TransparentWaterDepth in between)

float WaterCausticHash(float2 p)
{
	const float2 q = frac(p * float2(0.1031, 0.1030));
	const float s = dot(q, float2(q.y + 33.33, q.x + 33.33));
	return frac((q.x + q.y + 2.0 * s) * (q.x + s));
}

/// a smooth value noise in 0..1
float WaterCausticNoise(float2 p)
{
	const float2 i = floor(p);
	const float2 f = p - i;
	const float2 u = f * f * (float2(3.0, 3.0) - f * float2(2.0, 2.0));
	const float a = WaterCausticHash(i), b = WaterCausticHash(i + float2(1.0, 0.0)), c = WaterCausticHash(i + float2(0.0, 1.0)), d = WaterCausticHash(i + float2(1.0, 1.0));
	return (a + (b - a) * u.x) + ((c + (d - c) * u.x) - (a + (b - a) * u.x)) * u.y;
}

/// one network: x: how far (as a difference of noise values, 0 = on a line) the point p is from the nearest line at time t;
/// y: the first field's own value (0..1), used to make the light patchy (bright knots, faint stretches).
/// The two fields are turned by different angles (no grid shows) and drift in different directions.
float2 WaterCausticNet(float2 p, float t, float cell, float seed)
{
	const float2 a = float2(p.x * 0.80 - p.y * 0.60, p.x * 0.60 + p.y * 0.80) / cell + float2(WATER_CAUSTIC_DRIFT * t + seed, 0.6 * WATER_CAUSTIC_DRIFT * t);
	const float2 b = float2(p.x * 0.28 + p.y * 0.96, p.y * 0.28 - p.x * 0.96) / (cell * 0.77) + float2(seed * 1.7 - 0.7 * WATER_CAUSTIC_DRIFT * t, 31.0 - WATER_CAUSTIC_DRIFT * t);
	const float na = WaterCausticNoise(a);
	return float2(abs(na - WaterCausticNoise(b)), na);
}

/// a line's brightness (0..1) at distance d from it, for a line of half width w: a sharp bright core with a soft skirt
float WaterCausticLine(float d, float w)
{
	const float x = saturate(1.0 - d / w);
	return x * x * (0.6 + 0.4 * x);
}

/// The patterns' light at the bed point p (world xy; the caller has already moved it to where the sunbeam entered the water)
/// at time t (seconds); footprint: world units one pixel covers there. Returns rgb: the light in 0..1 (the colour fringe:
/// red a little wider, blue a little narrower), w: the pattern's long-run average of the green channel (for the caller's
/// gentle darkening between the lines, so the bed's overall brightness hardly changes).
float4 WaterCaustics(float2 p, float t, float footprint)
{
	const float2 netA = WaterCausticNet(p, t, WATER_CAUSTIC_CELL_A, 0.0);
	const float2 netB = WaterCausticNet(p, t, WATER_CAUSTIC_CELL_B, 17.0);
	const float d = min(netA.x, netB.x * 1.35);	// the small network's lines are thinner
	// patchy like the real thing: bright knots where both fields are high, faint stretches where they are low
	const float patch = 0.25 + 3.0 * netA.y * netB.y;
	// far away: a line never gets thinner than about a pixel and a half; it gets dimmer by the same factor
	const float wide = WATER_CAUSTIC_WIDTH + 0.6 * footprint / WATER_CAUSTIC_CELL_B;
	const float thin = WATER_CAUSTIC_WIDTH / wide;	// 1 near the camera, towards 0 far away (where the patches melt too)
	const float keep = min(thin * (0.55 + 0.45 * thin) * (1.0 + (patch - 1.0) * thin), 1.0);
	return float4(WaterCausticLine(d, wide * 1.3) * keep, WaterCausticLine(d, wide) * keep, WaterCausticLine(d, wide * 0.75) * keep, 0.14);
}

/// how strong the patterns are with h world units of water over the bed: nothing at the waterline, full from a quarter
/// unit of depth, fading from 10% of fadeDepth to nothing at fadeDepth and beyond
float WaterCausticDepthFade(float h, float fadeDepth)
{
	if (h <= 0.0 || h >= fadeDepth)
		return 0.0;
	const float inT = saturate(h * 4.0);
	const float outT = saturate((h - 0.10 * fadeDepth) / (0.90 * fadeDepth));
	return inT * inT * (3.0 - 2.0 * inT) * (1.0 - outT * outT * (3.0 - 2.0 * outT)) * (1.0 - 0.5 * outT);
}

/// the depth where the patterns are gone, from the map's TransparentWaterDepth (the depth the classic water hides its bed at)
float WaterCausticFadeDepth(float transparentDepth)
{
	return min(max(1.5 * transparentDepth, WATER_CAUSTIC_FADE_MIN), WATER_CAUSTIC_FADE_MAX);
}

/// how much the sun can give (0..1): its brightness (the map's sun colour, luminance x 1.3) times its height (0 at and
/// under the horizon, full from about 20 degrees up)
float WaterCausticSun(float sunR, float sunG, float sunB, float sunUpZ, float sunLights)
{
	if (sunLights <= 0.0 || sunUpZ <= 0.0)
		return 0.0;
	return saturate(1.3 * (0.299 * sunR + 0.587 * sunG + 0.114 * sunB)) * saturate(sunUpZ * 3.0);
}
