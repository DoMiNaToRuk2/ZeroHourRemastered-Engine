/*
**	0 Hour Remastered: upgraded map snow (RemasterSnowFX). Header-only flake maths, no engine types, so the offline
**	self-test (scratchpad\snow\snow_selftest.cpp) checks exactly the code the game runs.
**
**	Drawing only: nothing here is read by the game logic; randomness is integer hashes of the flake's world cell
**	(never GameLogicRandom), so the same map shows the same snow pattern every time.
**
**	The snow is three depth layers, each a world-anchored lattice of falling flakes (so moving the camera never drags
**	the snow with it):
**	  0 near: a few big soft flakes just in front of the lens, very faint, faded out right at the camera;
**	  1 mid:  between the camera and the battlefield;
**	  2 far:  a dense curtain of small flakes falling onto the ground around the point the camera looks at.
**	Each flake drifts with a gentle wind (direction from the map name hash), sways a little, fades in at the top and
**	out at the bottom / sides of its layer, and is never drawn more opaque than kMaxAlpha (units stay readable).
*/
#pragma once

#include <stdint.h>
#include <math.h>
#include <string.h>

namespace ZhrSnow
{

struct V3 { float x, y, z; };

static const int   kLayers   = 3;
static const float kMaxAlpha = 0.6f;	///< no flake is ever drawn more opaque than this

struct LayerDef
{
	float centreFrac;	///< layer centre along camera -> look-at point (fraction of that distance); far layer = 1 (on the ground)
	float minCentre, maxCentre;	///< clamp of the centre distance (world units)
	float halfFrac, minHalf, maxHalf;	///< horizontal half-size of the layer box (fraction of the look distance, clamped)
	float halfZFrac, minHalfZ, maxHalfZ;	///< vertical half-size (kept fixed: a zoom must not re-shuffle the falling pattern)
	float spacing;	///< world distance between flake columns
	int   perColumn;	///< flakes per column (spread over the column height)
	int   maxColumns;	///< cap; the box shrinks to keep within it
	float size;	///< flake diameter (world units)
	float alpha;	///< base opacity
	float speed;	///< multiple of the map's fall speed
	float sway;	///< side-to-side sway amplitude (world units)
	float nearFade0, nearFade1;	///< view depth where the flake fades in (0 at nearFade0, full at nearFade1)
	int   soft;	///< 1 = use the soft (blurred) flake texture
};

// The three layers. Distances in world units (a tank is about 25-30 units long; the default camera looks at the ground
// from about 400 units away).
static const LayerDef kLayerDefs[kLayers] =
{
	// centreFrac min  max   halfFrac min  max   halfZ  min  max  spacing per  maxCol size alpha speed sway near0 near1 soft
	{  0.16f,    35.f, 90.f, 0.0f,    45.f, 45.f, 0.0f, 40.f, 40.f, 9.0f, 2,  400,   2.6f, 0.30f, 1.35f, 2.5f, 14.f, 40.f, 1 },
	{  0.45f,    60.f, 700.f,0.28f,   60.f, 220.f,0.0f, 90.f, 90.f, 8.0f, 2,  2200,  1.9f, 0.45f, 1.15f, 2.0f, 30.f, 70.f, 1 },
	{  1.00f,    0.f,  1e9f, 0.80f,  150.f, 600.f,0.0f, 75.f, 75.f, 7.0f, 1,  8000,  1.4f, 0.58f, 1.00f, 1.5f, 40.f, 90.f, 0 },
};

inline uint32_t hash3(int32_t a, int32_t b, int32_t c)
{
	uint32_t h = (uint32_t)a * 0x8da6b343u ^ (uint32_t)b * 0xd8163841u ^ (uint32_t)c * 0xcb1ab31fu;
	h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
	return h;
}
inline float h01(uint32_t h) { return (float)(h & 0xffffffu) / 16777216.0f; }

/// FNV-1a of a name, case-insensitive (map names are typed in either case).
inline uint32_t nameHash(const char* s)
{
	uint32_t h = 2166136261u;
	for (; s && *s; ++s)
	{
		unsigned char c = (unsigned char)*s;
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
		h ^= c; h *= 16777619u;
	}
	return h;
}

/// True when the map's weather texture is a snow flake (ExSnowFlake*.tga). Maps that use the weather system for rain
/// (EXRainDrop.tga: Eastern Everglades, Flooded Plains, Rocky Rampage, Winding River, GC_LaserGeneral) keep their
/// original look: RemasterSnowFX only upgrades snow.
inline bool isSnowTexture(const char* name)
{
	if (name == nullptr) return false;
	char low[260]; size_t n = 0;
	for (; name[n] && n < sizeof(low) - 1; ++n)
	{
		char c = name[n];
		low[n] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
	}
	low[n] = 0;
	return strstr(low, "snow") != nullptr && strstr(low, "rain") == nullptr;
}

inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
inline float smooth(float e0, float e1, float x)
{
	float t = clamp01((x - e0) / (e1 - e0));
	return t * t * (3.f - 2.f * t);
}
inline float posmod(float a, float m) { float r = fmodf(a, m); return r < 0.f ? r + m : r; }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/// Per-frame inputs.
struct Frame
{
	V3    cam;	///< camera position
	V3    look;	///< point on the ground the camera looks at
	double t;	///< seconds of snow time
	float fall;	///< the map's fall speed (SnowVelocity, world units / s)
	float windX, windY;	///< wind drift (world units / s)
};

/// The box of one layer this frame.
struct LayerBox
{
	V3    c;	///< centre
	float half;	///< horizontal half-size
	float halfZ;	///< vertical half-size
	float zLow;	///< bottom of the column range
	float H;	///< column height (2 * halfZ)
	float v;	///< fall speed of this layer
	int   x0, x1, y0, y1;	///< column index range [x0, x1) x [y0, y1)
};

inline float lookDistance(const Frame& f)
{
	float dx = f.look.x - f.cam.x, dy = f.look.y - f.cam.y, dz = f.look.z - f.cam.z;
	float d = sqrtf(dx * dx + dy * dy + dz * dz);
	return d < 50.f ? 50.f : d;
}

inline LayerBox layerBox(const Frame& f, int L)
{
	const LayerDef& d = kLayerDefs[L];
	LayerBox b;
	float D = lookDistance(f);
	float dx = (f.look.x - f.cam.x) / D, dy = (f.look.y - f.cam.y) / D, dz = (f.look.z - f.cam.z) / D;
	b.halfZ = clampf(d.halfZFrac * D, d.minHalfZ, d.maxHalfZ);
	b.half  = clampf(d.halfFrac * D, d.minHalf, d.maxHalf);
	if (d.centreFrac >= 1.f)
	{	// on the ground at the look-at point; the column reaches a little below the ground (the terrain hides it)
		b.c.x = f.look.x; b.c.y = f.look.y; b.c.z = f.look.z + b.halfZ - 8.f;
	}
	else
	{
		float cd = clampf(d.centreFrac * D, d.minCentre, d.maxCentre);
		b.c.x = f.cam.x + dx * cd; b.c.y = f.cam.y + dy * cd; b.c.z = f.cam.z + dz * cd;
	}
	// keep within the column cap
	float maxHalf = 0.5f * d.spacing * sqrtf((float)d.maxColumns);
	if (b.half > maxHalf) b.half = maxHalf;
	b.H = 2.f * b.halfZ;
	b.zLow = b.c.z - b.halfZ;
	float fall = f.fall < 1.5f ? 1.5f : f.fall;
	b.v = fall * 1.4f * d.speed;
	// the wind slants every flake by windX * z / v; walk the columns whose flakes land inside the box at its mid height
	float ox = f.windX * b.c.z / b.v, oy = f.windY * b.c.z / b.v;
	b.x0 = (int)floorf((b.c.x - ox - b.half) / d.spacing);
	b.x1 = (int)floorf((b.c.x - ox + b.half) / d.spacing) + 1;
	b.y0 = (int)floorf((b.c.y - oy - b.half) / d.spacing);
	b.y1 = (int)floorf((b.c.y - oy + b.half) / d.spacing) + 1;
	return b;
}

struct Flake { V3 p; float size; float alpha; };

/// World position, size and opacity (before the camera-depth fades) of flake k of column (ix, iy) of layer L.
/// Returns false when the flake is fully faded (nothing to draw).
inline bool flake(const Frame& f, int L, const LayerBox& b, int ix, int iy, int k, Flake& out)
{
	const LayerDef& d = kLayerDefs[L];
	uint32_t h0 = hash3(ix, iy, L * 16 + k);
	uint32_t h1 = hash3(iy, ix, L * 16 + k + 101);
	uint32_t h2 = hash3(ix + 7919, iy - 104729, L * 16 + k + 211);
	float jx = h01(h0), jy = h01(h1), ph = h01(h2);
	float phase = ((float)k + ph) / (float)d.perColumn;	// spread the column's flakes over its height

	// world-anchored fall: the pattern repeats every H in z; we show the copy inside [zLow, zLow + H)
	float P = phase * b.H - (float)fmod(f.t * (double)b.v, (double)b.H);
	float z = b.zLow + posmod(P - b.zLow, b.H);
	float u = (z - b.zLow) / b.H;	// 0 bottom .. 1 top

	// gentle wind: slanted fall (offset proportional to absolute height, so it is continuous along the flake's path)
	float fallTime = z / b.v;
	float x = ((float)ix + jx) * d.spacing + f.windX * fallTime;
	float y = ((float)iy + jy) * d.spacing + f.windY * fallTime;
	// sway: each flake its own slow wobble
	float w = 0.55f + 0.6f * h01(h0 >> 7);
	float s1 = sinf((float)fmod(f.t * w, 6283.185307) + ph * 6.2831853f);
	float s2 = cosf((float)fmod(f.t * w * 0.73, 6283.185307) + jx * 6.2831853f);
	x += d.sway * s1;
	y += d.sway * 0.8f * s2;

	// fades: in at the top, out at the bottom (not for the ground layer: the terrain hides it), out at the box sides
	float a = d.alpha;
	a *= smooth(1.0f, 0.88f, u);
	if (d.centreFrac < 1.f) a *= smooth(0.0f, 0.12f, u);
	float ex = fabsf(x - b.c.x) / b.half, ey = fabsf(y - b.c.y) / b.half;
	float e = ex > ey ? ex : ey;
	a *= 1.f - smooth(0.78f, 1.0f, e);
	if (a <= 0.004f) return false;

	out.p.x = x; out.p.y = y; out.p.z = z;
	out.size = d.size * (0.7f + 0.6f * h01(h1 >> 5));
	out.alpha = a;
	return true;
}

/// Camera-depth part: fade right in front of the lens, and grow far flakes to at least minPx pixels while lowering
/// their opacity to keep the same brightness (no shimmering 1-pixel dots). pxPerUnit1 = pixels per world unit at depth 1.
inline bool depthAdjust(int L, float depth, float pxPerUnit1, float minPx, float& size, float& alpha)
{
	const LayerDef& d = kLayerDefs[L];
	if (depth <= 1.f) return false;
	alpha *= smooth(d.nearFade0, d.nearFade1, depth);
	float px = size * pxPerUnit1 / depth;
	if (px < minPx && px > 0.f)
	{
		float r = px / minPx;
		alpha *= r * r;
		size *= minPx / px;
	}
	if (alpha > kMaxAlpha) alpha = kMaxAlpha;
	return alpha > 0.004f;
}

/// Light the flakes with the map's sun and ambient (night maps get dim blue snow, desert-lit maps warm).
inline void flakeColour(const float amb[3], const float dif[3], float out[3])
{
	static const float tint[3] = { 0.93f, 0.96f, 1.0f };
	for (int i = 0; i < 3; ++i)
	{
		float v = amb[i] + 0.75f * dif[i];
		v = v < 0.12f ? 0.12f : v;
		out[i] = clamp01(v * tint[i]);
	}
}

/// Wind for the map: a fixed direction from the map name hash, speed 0.35 x the fall speed.
inline void mapWind(const char* mapName, float fall, float& wx, float& wy)
{
	uint32_t h = nameHash(mapName);
	float ang = h01(h) * 6.2831853f;
	float s = (fall < 1.5f ? 1.5f : fall) * 0.35f;
	wx = cosf(ang) * s; wy = sinf(ang) * s;
}

} // namespace ZhrSnow
