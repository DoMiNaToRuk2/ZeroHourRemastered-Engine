/*
**	Zero Hour Remastered (wind, switches RemasterWind / RemasterWindStrength): the shared CLIENT wind - pure maths, no game
**	headers, so the offline self-test can include it on its own.
**
**	DRAWING ONLY. One wind per map: its direction and base strength come from the map's name (stable for that map - the
**	direction is the same one the snow flakes drift in, W3DRemasterSnowSim.h mapWind), and it is animated from the wind clock
**	(seconds of drawn game time, W3DRemasterWind.cpp). There are no random numbers at all: everything is an integer hash of
**	the map name, a time knot or a world cell. Nothing here is read by the game logic.
**
**	What it gives:
**	  - sample(p, x, y, t): direction (unit vector the air moves TO), strength (0 = calm, 1 = the designed breeze at the
**	    default slider, up to ~2.8 at slider 100 in a gust), gust (0..1, how much of a gust is passing this spot now) and
**	    airSpeed (world units per second at the ground, for drifting smoke / dust).
**	  - gusts are waves that roll across the map DOWNWIND (gustWave), under a slow map-wide swell (envelope).
**	  - the tree helpers (treeSlot / treeSlotSway) fill the tree vertex shader's sway table (Trees.vso c9.. c29): 7 bands
**	    across the wind x 3 phases = 21 entries; each tree uses the entry of the band it stands in and its own phase.
*/

#pragma once

#include <math.h>
#include <stdint.h>

namespace ZhrWind
{

const float PI2 = 6.2831853f;

const int TREE_BANDS = 7;	///< bands across the map, perpendicular to the wind (the gust wave's period is TREE_BANDS * BAND_WIDTH)
const int TREE_PHASES = 3;	///< per-tree phase groups inside a band
const int TREE_SLOTS = TREE_BANDS * TREE_PHASES;	///< 21: sway table entries 1..21 (Trees.vso c9..c29)
const float BAND_WIDTH = 64.0f;	///< world units (a tall tree is ~40-60 units)
const float GUST_PERIOD = TREE_BANDS * BAND_WIDTH;	///< 448 units between two gust fronts
const float GUST_SPEED = 85.0f;	///< world units per second the gust fronts roll downwind
const float AIR_SPEED = 26.0f;	///< world units per second of ground-level air at strength 1 (for drifting smoke / dust)
const float MAX_ANGLE = 0.38f;	///< radians: the most any tree leans (strength 100 in a full gust)

inline uint32_t mix(uint32_t h)
{
	h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
	return h;
}
inline uint32_t hash2(int32_t a, int32_t b, uint32_t seed)
{
	return mix((uint32_t)a * 0x8da6b343u ^ (uint32_t)b * 0xd8163841u ^ seed * 0xcb1ab31fu);
}
inline float h01(uint32_t h) { return (float)(h & 0xffffffu) / 16777216.0f; }

/// FNV-1a of a name, case-insensitive - the same as ZhrSnow::nameHash, so the snow drifts the way the trees lean.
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

/// The wind of one map (fixed while the map is played).
struct Params
{
	float dirX, dirY;	///< unit vector the air moves to
	float perpX, perpY;	///< dir turned 90 degrees (cross-wind)
	float mapBase;	///< 0.80 .. 1.20 from the map name
	float strength;	///< mapBase x slider / 50 (0 .. 2.4)
	uint32_t seed;	///< the map name's hash
	int percent;	///< the slider 0..100
};

inline Params makeParams(const char* mapName, int strengthPercent)
{
	Params p;
	if (strengthPercent < 0) strengthPercent = 0;
	if (strengthPercent > 100) strengthPercent = 100;
	const uint32_t h = nameHash(mapName);
	const float ang = h01(h) * PI2;	// = ZhrSnow::mapWind's direction
	p.dirX = cosf(ang); p.dirY = sinf(ang);
	p.perpX = -p.dirY; p.perpY = p.dirX;
	p.mapBase = 0.80f + 0.40f * h01(mix(h ^ 0x5f3759dfu));
	p.strength = p.mapBase * (float)strengthPercent / 50.0f;
	p.seed = h;
	p.percent = strengthPercent;
	return p;
}

inline float smooth01(float x) { return x * x * (3.0f - 2.0f * x); }

/// Smooth value noise in time (knots every `step` seconds), 0..1.
inline float timeNoise(uint32_t seed, float t, float step)
{
	const float u = t / step;
	const float fl = floorf(u);
	const int32_t i = (int32_t)fl;
	const float f = smooth01(u - fl);
	const float a = h01(hash2(i, 17, seed)), b = h01(hash2(i + 1, 17, seed));
	return a + (b - a) * f;
}

/// The slow map-wide swell: 0.55 (a lull) .. 1.45 (a strong spell), changing over ~5-10 seconds.
inline float envelope(const Params& p, float t)
{
	const float n = 0.7f * timeNoise(p.seed ^ 0xa511e9b3u, t, 5.5f) + 0.3f * timeNoise(p.seed ^ 0x63d83595u, t, 2.1f);
	return 0.55f + 0.90f * n;
}

/// The gust passing a spot `along` world units downwind (x * dir), 0..1. Fronts roll downwind at GUST_SPEED.
inline float gustWave(const Params& /*p*/, float along, float t)
{
	const float u = (along - GUST_SPEED * t) / GUST_PERIOD;	// whole numbers = the same place in the wave
	// the harmonic is in step with the main wave at its crest (g = 1 there): sharp gust fronts, broad lulls
	const float g = 0.62f * sinf(PI2 * u) + 0.38f * sinf(PI2 * 2.0f * u - 1.5707963f);
	float v = 0.5f + 0.5f * g;	// 0..1
	if (v < 0.0f) v = 0.0f;
	if (v > 1.0f) v = 1.0f;
	return v * sqrtf(v);	// peaky: short gusts, longer lulls
}

struct Sample
{
	float dirX, dirY;	///< unit vector the air moves to
	float strength;	///< 0 = calm; 1 = the designed breeze (default slider); more in gusts / at a higher slider
	float gust;	///< 0..1
	float airSpeed;	///< world units per second at the ground (AIR_SPEED x strength)
};

inline Sample sample(const Params& p, float x, float y, float t)
{
	Sample s;
	s.dirX = p.dirX; s.dirY = p.dirY;
	s.gust = gustWave(p, x * p.dirX + y * p.dirY, t);
	s.strength = p.strength * envelope(p, t) * (0.65f + 0.70f * s.gust);
	s.airSpeed = AIR_SPEED * s.strength;
	return s;
}

/// Which sway table entry (1..TREE_SLOTS) a tree standing at x, y uses: its band across the wind and its own phase.
inline int treeSlot(const Params& p, float x, float y)
{
	const float along = x * p.dirX + y * p.dirY;
	int band = (int)floorf(along / BAND_WIDTH) % TREE_BANDS;
	if (band < 0) band += TREE_BANDS;
	const int phase = (int)(hash2((int32_t)floorf(x), (int32_t)floorf(y), 0x2545f491u) % (uint32_t)TREE_PHASES);
	return 1 + band * TREE_PHASES + phase;
}

/// The sway vector of table entry `slot` (1..TREE_SLOTS) at wind time t, in the form Trees.vso wants: the vertex moves by
/// (its height above the tree's base) x out (x, y sideways; z = drop as the tree bends). Tops move most, the base not at all.
inline void treeSlotSway(const Params& p, int slot, float t, float out[3])
{
	const int s = slot - 1;
	const int band = s / TREE_PHASES, phase = s % TREE_PHASES;
	const float along = ((float)band + 0.5f) * BAND_WIDTH;
	const float gust = gustWave(p, along, t);
	const float S = p.strength * envelope(p, t);
	static const float kPeriod[TREE_PHASES] = { 2.35f, 1.90f, 1.55f };	// seconds of one flutter
	const float w = PI2 / kPeriod[phase];
	const float ph = (float)band * 1.37f + (float)phase * 2.09f + h01(p.seed) * PI2;
	const float lean = S * (0.045f + 0.120f * gust);	// the tree leans downwind, more while a gust passes
	const float amp = S * (0.026f + 0.050f * gust);	// and flutters around that lean
	float a = lean + amp * sinf(w * t + ph);
	float c = 0.42f * amp * sinf(w * 1.37f * t + ph * 1.9f + 0.7f);	// a little cross-wind
	if (a > MAX_ANGLE) a = MAX_ANGLE;
	if (a < -MAX_ANGLE) a = -MAX_ANGLE;
	const float sa = sinf(a), sc = sinf(c);
	out[0] = p.dirX * sa + p.perpX * sc;
	out[1] = p.dirY * sa + p.perpY * sc;
	out[2] = cosf(a) * cosf(c) - 1.0f;
}

} // namespace ZhrWind
