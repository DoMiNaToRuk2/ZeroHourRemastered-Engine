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

// 0 Hour Remastered (RemasterWaterRainRipples): rain on water, for water.hlsl. Drawing only, our own maths, no texture.
//
// The water's world xy is cut into square cells (three layers of different size, each turned by its own angle so no grid
// shows). In every cell one raindrop lands per period at a place and a moment picked by a hash of the cell and of the period's
// number: a tiny bright splash dot at the hit, then a ring (with a fainter second ring inside it) that grows and dies before it
// reaches the cell's border, so no cell has to look at its neighbours. How many cells are busy follows the rain's strength.
//
// This file is written in the part of HLSL that is also C++ (no swizzles, no out parameters), so the offline self-test
// (scratchpad\rainripples\rr_selftest.cpp) compiles the very same code with a few small float2 / float4 helper types.

#define WATER_RAIN_LAYERS 3
#define WATER_RAIN_CENTRE_MIN 0.35	// the hit lies in the middle 30% of its cell ...
#define WATER_RAIN_CENTRE_SPAN 0.30
#define WATER_RAIN_RADIUS 0.30	// ... and the ring ends 0.30 cells from it: always inside the cell (0.35 - 0.30 > 0)
#define WATER_RAIN_WIDTH 0.075	// the ring's width (cells)
#define WATER_RAIN_SLOPE 0.30	// the ring's steepest slope when it is new
#define WATER_RAIN_SPLASH_LIFE 0.16	// the splash dot shows for this first part of the drop's life

float WaterRainHash(float2 p)
{
	float2 q = frac(p * float2(0.1031, 0.1030));
	const float s = dot(q, float2(q.y + 33.33, q.x + 33.33));
	q = q + float2(s, s);
	return frac((q.x + q.y) * q.x);
}

/// How strong a drop's ring is at `life` (0 = it lands, 1 = gone): 0 at both ends (nothing pops in or out).
float WaterRainEnvelope(float life)
{
	const float a = saturate(life / 0.08);
	const float b = 1.0 - saturate(life);
	return a * b * sqrt(b);	// lingers a little longer than a square fall-off, still 0 at the end
}

/// The share of a layer's cells that get a drop each period at a rain strength of 0..1 (0 = none).
float WaterRainDensity(float strength)
{
	return strength <= 0.0 ? 0.0 : saturate(0.30 + 0.62 * strength);
}

/// One layer. p: the layer's own coordinates (world units), t: seconds, cell: the cell's size, period: seconds between drops
/// of one cell, density: 0..1, seed: the layer's number, footprint: world units per pixel.
/// Returns x, y: the surface's slope (d height / dx, dy) in the layer's coordinates; z: the ring's crest (0..1, for a faint
/// highlight); w: the splash dot (0..1).
float4 WaterRainLayer(float2 p, float t, float cell, float period, float density, float seed, float footprint)
{
	const float2 g = p / cell;
	const float2 id = floor(g);
	const float2 f = g - id;
	// the cell's own delay, then the number of its current drop and how far that drop is through its life
	const float cyc = t / period + WaterRainHash(id + float2(seed * 13.7, seed * 5.3));
	const float n = floor(cyc);
	const float life = cyc - n;
	const float nm = n - 64.0 * floor(n / 64.0);	// small numbers for the hashes (the pattern repeats after 64 drops)
	const float h1 = WaterRainHash(id + float2(nm * 7.13 + seed, nm * 3.71 + 2.0 * seed));
	const float h2 = WaterRainHash(id + float2(nm * 5.21 + 11.0 + seed, nm * 9.17 + 5.0));
	const float h3 = WaterRainHash(id + float2(nm * 2.39 + 23.0, nm * 6.43 + 3.0 * seed + 7.0));
	if (h3 >= density)
		return float4(0.0, 0.0, 0.0, 0.0);
	const float2 c = float2(WATER_RAIN_CENTRE_MIN + WATER_RAIN_CENTRE_SPAN * h1, WATER_RAIN_CENTRE_MIN + WATER_RAIN_CENTRE_SPAN * h2);
	const float2 dv = f - c;	// cells
	const float d = length(dv);
	const float inv = 1.0 / max(d, 1e-4);
	const float env = WaterRainEnvelope(life);
	// the outer ring and a fainter one at 55% of its radius; each a bump exp(-x^2) across the ring's width
	const float r = WATER_RAIN_RADIUS * life;
	const float x1 = (d - r) / WATER_RAIN_WIDTH;
	const float x2 = (d - 0.55 * r) / WATER_RAIN_WIDTH;
	const float b1 = exp(-x1 * x1);
	const float b2 = 0.5 * exp(-x2 * x2);
	// far away, where a ring is thinner than about a pixel, it fades out (no shimmer)
	const float fade = saturate((WATER_RAIN_WIDTH * cell / max(footprint, 1e-4) - 0.45) * 1.25);
	// the last trace of a ring is taken to exactly 0 over the outer 6% of the cell: no seam between cells
	const float edgeX = 0.5 - abs(f.x - 0.5);
	const float edgeY = 0.5 - abs(f.y - 0.5);
	const float window = saturate((edgeX < edgeY ? edgeX : edgeY) / 0.06);
	const float amp = env * fade * window;
	const float m = -2.0 * (x1 * b1 + x2 * b2) * WATER_RAIN_SLOPE * amp;	// the bump's slope along the radius
	// the splash dot: bright for the first moments at the hit, about a fifth of the ring's reach wide
	const float sd = d / (0.20 * WATER_RAIN_RADIUS);
	const float splash = exp(-sd * sd) * saturate(1.0 - life / WATER_RAIN_SPLASH_LIFE) * saturate(life / 0.02) * fade;
	return float4(dv.x * inv * m, dv.y * inv * m, (b1 + b2) * amp, splash);
}

/// All layers at world xy p. strength: the rain's strength 0..1. Returns x, y: the slope to add to the water's ripples (world
/// axes), z: the rings' crests (0..about 1.5), w: the splash dots (0..about 1).
float4 WaterRain(float2 p, float t, float strength, float footprint)
{
	const float density = WaterRainDensity(strength);
	if (density <= 0.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	// layer 0: straight; layer 1: turned 37 degrees; layer 2: turned -61 degrees (cos, sin)
	const float2 p1 = float2(0.7986 * p.x + 0.6018 * p.y + 3.1, -0.6018 * p.x + 0.7986 * p.y + 1.7);
	const float2 p2 = float2(0.4848 * p.x - 0.8746 * p.y - 2.3, 0.8746 * p.x + 0.4848 * p.y + 4.9);
	const float4 a = WaterRainLayer(p, t, 7.0, 0.95, density, 1.0, footprint);
	const float4 b = WaterRainLayer(p1, t, 10.0, 1.30, density, 2.0, footprint);
	const float4 c = WaterRainLayer(p2, t, 14.0, 1.75, density, 3.0, footprint);
	// the slopes back into world axes (the turns' transposes)
	return float4(a.x + 0.7986 * b.x - 0.6018 * b.y + 0.4848 * c.x + 0.8746 * c.y,
		a.y + 0.6018 * b.x + 0.7986 * b.y - 0.8746 * c.x + 0.4848 * c.y,
		a.z + b.z + c.z, a.w + b.w + c.w);
}
