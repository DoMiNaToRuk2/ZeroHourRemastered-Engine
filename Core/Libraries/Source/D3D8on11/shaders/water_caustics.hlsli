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
// Soft patches of light, not a drawn net: two smooth noise fields drift across the bed in different directions; where they
// are equal (abs of their difference near 0) the light gathers, so the bright places bend, split and join all the time as
// the fields slide past each other. The bands are wide and soft-edged (a smooth bell, no sharp core); two such layers of
// different size are added (brighter where they cross), and a third, slow and large field cuts gaps into them, so about
// half of the bed gets no pattern at all at any moment. The caller shows them near the waterline only (see
// WaterCausticShoreFade): strongest at the shore, gone within 18 world units of it and in deep water. A very faint colour fringe (red a little wider, blue a little
// narrower). Far from the camera the bands get wider and dimmer in step, so the pattern melts away instead of shimmering.
//
// This file is written in the part of HLSL that is also C++ (no swizzles, no out parameters), so the offline self-test
// (scratchpad\caustics\ca_selftest.cpp) compiles the very same code with a few small float2 / float4 helper types.

#define WATER_CAUSTIC_CELL_A 9.0	// world units per noise cell of the big layer
#define WATER_CAUSTIC_CELL_B 5.0	// ... and of the small one
#define WATER_CAUSTIC_CELL_GAP 12.0	// ... and of the slow field that cuts the gaps
#define WATER_CAUSTIC_WIDTH 0.34	// a band's half width, as a difference of the two noise values (wide: soft patches, not lines)
#define WATER_CAUSTIC_DRIFT 0.20	// noise cells per second each field drifts (the patches themselves move faster and change shape)
#define WATER_CAUSTIC_MEAN 0.15	// the long-run average of the pattern's green channel near the camera (measured by the self-test)
#define WATER_CAUSTIC_FADE_MIN 5.0	// the patterns are gone at this depth (world units) at least ...
#define WATER_CAUSTIC_FADE_MAX 8.0	// ... and at most (2.2 x the map's TransparentWaterDepth in between; the flat beds of the maps' shallow lakes, 3 to 4 units down, still get about half: there the distance from the shore does the fading)
#define WATER_CAUSTIC_SHORE_FULL 3.0	// full strength within this distance (world units) of the waterline ...
#define WATER_CAUSTIC_SHORE_REACH 18.0	// ... and nothing from this distance on (a lake's rim only, never its middle)
#define WATER_CAUSTIC_GAIN 11.0	// how bright the patches are on the bed (times the bed's own, greyed picture)
#define WATER_CAUSTIC_CAP 0.12	// the most light they ever add (of full white) in full daylight; approached softly, never clipped flat; scaled down with the game's strength (night, rain)
#define WATER_CAUSTIC_SHALLOW 1.2	// water shallower than this gets the patterns wherever it is (full under 0.3 units)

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

/// a band's brightness (0..1) at distance d from its middle, for a band of half width w: a smooth bell, no sharp core
float WaterCausticLine(float d, float w)
{
	const float x = saturate(1.0 - d / w);
	return x * x * (3.0 - 2.0 * x);
}

/// The patterns' light at the bed point p (world xy; the caller has already moved it to where the sunbeam entered the water)
/// at time t (seconds); footprint: world units one pixel covers there. Returns rgb: the light in 0..1 (a very faint colour
/// fringe: red a little wider, blue a little narrower), w: the pattern's long-run average of the green channel.
float4 WaterCaustics(float2 p, float t, float footprint)
{
	const float2 netA = WaterCausticNet(p, t, WATER_CAUSTIC_CELL_A, 0.0);
	const float2 netB = WaterCausticNet(p, t, WATER_CAUSTIC_CELL_B, 17.0);
	// gaps: a slow, large field; below its middle there is no pattern at all (about half of the bed), soft edges
	const float g = WaterCausticNoise(float2(p.x * 0.91 + p.y * 0.41, p.y * 0.91 - p.x * 0.41) / WATER_CAUSTIC_CELL_GAP + float2(0.3 * WATER_CAUSTIC_DRIFT * t, 53.0 - 0.2 * WATER_CAUSTIC_DRIFT * t));
	const float gt = saturate((g - 0.50) / 0.20);
	const float gaps = gt * gt * (3.0 - 2.0 * gt);
	// far away: a band never gets narrower than a few pixels; it gets dimmer by the same factor
	const float wide = WATER_CAUSTIC_WIDTH + 0.8 * footprint / WATER_CAUSTIC_CELL_B;
	const float thin = WATER_CAUSTIC_WIDTH / wide;	// 1 near the camera, towards 0 far away
	const float keep = gaps * thin * thin * (0.5 + 0.5 * thin);
	const float r = min(0.60 * WaterCausticLine(netA.x, wide * 1.12) + 0.45 * WaterCausticLine(netB.x, wide * 1.20), 1.0);
	const float gr = min(0.60 * WaterCausticLine(netA.x, wide) + 0.45 * WaterCausticLine(netB.x, wide * 1.08), 1.0);
	const float bl = min(0.60 * WaterCausticLine(netA.x, wide * 0.90) + 0.45 * WaterCausticLine(netB.x, wide * 0.97), 1.0);
	return float4(r * keep, gr * keep, bl * keep, WATER_CAUSTIC_MEAN);
}

/// how strong the patterns are with h world units of water over the bed: nothing at the waterline, full from 0.2 to 0.5
/// units of depth, then falling quickly at first (half is gone a third of the way down) to nothing at fadeDepth
float WaterCausticDepthFade(float h, float fadeDepth)
{
	if (h <= 0.0 || h >= fadeDepth)
		return 0.0;
	const float inT = saturate(h * 5.0);
	const float outT = 1.0 - saturate((h - 0.5) / (fadeDepth - 0.5));
	return inT * inT * (3.0 - 2.0 * inT) * outT * sqrt(outT);
}

/// how strong the patterns are dist world units from the waterline (the caller's estimate; huge when no shore is near) over
/// water h deep: full at the shore, falling quickly, nothing from WATER_CAUSTIC_SHORE_REACH on - except in very shallow
/// water, which always gets them
float WaterCausticShoreFade(float dist, float h)
{
	const float st = 1.0 - saturate((dist - WATER_CAUSTIC_SHORE_FULL) / (WATER_CAUSTIC_SHORE_REACH - WATER_CAUSTIC_SHORE_FULL));
	return max(st * st, 1.0 - saturate((h - 0.3) / (WATER_CAUSTIC_SHALLOW - 0.3)));
}

/// the depth where the patterns are gone, from the map's TransparentWaterDepth (the depth the classic water hides its bed at)
float WaterCausticFadeDepth(float transparentDepth)
{
	return min(max(2.2 * transparentDepth, WATER_CAUSTIC_FADE_MIN), WATER_CAUSTIC_FADE_MAX);
}

/// how much the sun can give (0..1): its brightness (the map's sun colour, luminance x 1.3) times its height (0 at and
/// under the horizon, full from about 20 degrees up)
float WaterCausticSun(float sunR, float sunG, float sunB, float sunUpZ, float sunLights)
{
	if (sunLights <= 0.0 || sunUpZ <= 0.0)
		return 0.0;
	return saturate(1.3 * (0.299 * sunR + 0.587 * sunG + 0.114 * sunB)) * saturate(sunUpZ * 3.0);
}
