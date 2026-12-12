// 0 Hour Remastered (RemasterSmokeShadows / RemasterSmokeCap): the sums behind smoke shadows and the extra smoke budget.
// Drawing only.
//
// Smoke shadows: thick smoke (burning buildings and wrecks, damaged units, explosion smoke) throws a soft, faint shadow
// on the ground and on the low parts of units under it. Each chosen smoke puff is followed along the line to the sun
// (the same classic point sun the shadow map uses, and the same RemasterShadowLength) down to the ground; there a soft
// round dark spot is laid (our own picture made in code). The spots are drawn just over the ground before the smoke
// itself, so the smoke is never darkened by its own shadow. Puffs close to the ground cast almost nothing (the smoke
// itself covers that place); thin, fading puffs cast less. Many overlapping spots darken together but never more than
// a real shadow (SPOT_ALPHA_MAX each, and few spots per system).
//
// Smoke cap: the game removes old particles once the particle cap is reached. With RemasterSmokeCap on, smoke particles
// (alpha-blended, camera-facing, the smoke priorities) get an extra budget on top of the cap, so big battles keep their
// smoke columns; every other particle still sees the classic cap (the smoke in the extra budget is not counted against
// them). Particles are client-only pictures (each player's cap is his own setting already); game logic never reads them.
// Plain C++ with no engine headers, so the offline self-test (ss_selftest.cpp) compiles this very file. No random numbers.

#pragma once

#include <math.h>

namespace ZHRSmokeShadow
{
	// the game's ParticleSystemInfo::ParticleShaderType and ParticlePriorityType numbers
	enum { SHADER_ADDITIVE = 1, SHADER_ALPHA = 2, SHADER_ALPHA_TEST = 3, SHADER_MULTIPLY = 4 };
	enum { PRI_WEAPON_EXPLOSION = 1, PRI_SCORCHMARK, PRI_DUST_TRAIL, PRI_BUILDUP, PRI_DEBRIS_TRAIL, PRI_UNIT_DAMAGE_FX,
		PRI_DEATH_EXPLOSION, PRI_SEMI_CONSTANT, PRI_CONSTANT, PRI_WEAPON_TRAIL, PRI_AREA_EFFECT, PRI_CRITICAL, PRI_ALWAYS_RENDER };

	// Is this a smoke system? Camera-facing, plain particles, alpha blended (fire, sparks and flashes are additive), not
	// ground-aligned, of the priorities that make smoke: explosions, damaged / dying units, burning buildings and wrecks.
	// Not: dust trails behind vehicles, construction dust, debris trails, weapon trails, scorch, area fields, superweapons.
	inline bool isSmoke(int shader, int priority, bool billboard, bool groundAligned, bool plainParticles)
	{
		if (!plainParticles || !billboard || groundAligned || shader != SHADER_ALPHA)
			return false;
		switch (priority)
		{
			case PRI_WEAPON_EXPLOSION: case PRI_UNIT_DAMAGE_FX: case PRI_DEATH_EXPLOSION: case PRI_SEMI_CONSTANT: case PRI_CONSTANT:
				return true;
			default:
				return false;
		}
	}

	// ---------------- shadows ----------------

	const int MAX_SPOTS = 280;				// per frame at trim level 0
	const int MAX_PER_SYSTEM = 12;			// spots per smoke system (spread over its puffs)
	const float MIN_SIZE = 6.0f;			// puffs smaller than this (half-width) cast nothing
	const float MIN_ALPHA = 0.05f;			// fainter puffs cast nothing
	const float HEIGHT_IN0 = 2.0f, HEIGHT_IN1 = 14.0f;	// puffs this high over the ground fade in their shadow
	const float SPOT_ALPHA_MAX = 0.24f;		// darkest a single spot gets (black at this alpha)
	const float SPOT_GROW = 1.6f;			// spot half-width = puff half-width x this + height x BLUR
	const float BLUR = 0.10f;				// higher puffs: wider, softer spots
	const float MAX_SPOT = 110.0f;			// largest spot half-width
	const float MAX_REACH = 420.0f;			// longest sideways reach of a shadow (low sun)
	const float LIFT = 8.0f;				// spots lie this high over the ground: what is lower (ground, infantry, hulls) is darkened

	inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
	inline float smooth01(float v) { v = clamp01(v); return v * v * (3.0f - 2.0f * v); }

	// how many spots at trim level 0..4
	inline int spotsFor(int trimLevel)
	{
		static const int share[5] = { 4, 3, 2, 1, 0 };
		if (trimLevel < 0) trimLevel = 0;
		if (trimLevel > 4) trimLevel = 4;
		return MAX_SPOTS * share[trimLevel] / 4;
	}

	// every k-th puff of a system with n drawn puffs so it gets at most MAX_PER_SYSTEM spots
	inline int strideFor(int n)
	{
		if (n <= MAX_PER_SYSTEM)
			return 1;
		return (n + MAX_PER_SYSTEM - 1) / MAX_PER_SYSTEM;
	}

	// Where a puff at (px, py, pz) throws its shadow: along the line from the sun at (sx, sy, sz) down to groundZ (the
	// ground under the puff), the sideways part stretched by lengthScale (RemasterShadowLength) and kept within MAX_REACH.
	// Returns false when the sun is below the puff's height (no shadow).
	inline bool project(float px, float py, float pz, float groundZ, float sx, float sy, float sz, float lengthScale, float& gx, float& gy)
	{
		const float dx = px - sx, dy = py - sy, dz = pz - sz;	// from the sun to the puff
		if (!(dz < -1.0f))
			return false;
		const float h = pz - groundZ;
		if (h <= 0.0f)
		{
			gx = px;
			gy = py;
			return true;
		}
		const float t = h / -dz;	// how far on past the puff to come down h
		float ox = dx * t * lengthScale, oy = dy * t * lengthScale;
		const float len = sqrtf(ox * ox + oy * oy);
		if (len > MAX_REACH)
		{
			ox *= MAX_REACH / len;
			oy *= MAX_REACH / len;
		}
		gx = px + ox;
		gy = py + oy;
		return true;
	}

	// a spot's darkness (alpha of black) for a puff of this alpha, half-width and height over the ground; sunUp 0..1 is how
	// high the sun stands (a low sun spreads the shadow wider and fainter)
	inline float spotAlpha(float puffAlpha, float size, float height, float sunUp)
	{
		if (puffAlpha < MIN_ALPHA || size < MIN_SIZE)
			return 0.0f;
		const float thick = smooth01((puffAlpha - MIN_ALPHA) / 0.35f);
		const float high = smooth01((height - HEIGHT_IN0) / (HEIGHT_IN1 - HEIGHT_IN0));
		const float big = smooth01((size - MIN_SIZE) / 14.0f);
		const float sun = 0.55f + 0.45f * clamp01(sunUp);
		return SPOT_ALPHA_MAX * thick * high * big * sun;
	}

	// a system with many spots: each one fainter, so a whole plume stays a soft shadow (iteration 2: 4 spots keep full
	// darkness, 12 spots get 0.58 of it each)
	inline float shareFor(int spotsInSystem)
	{
		if (spotsInSystem <= 4)
			return 1.0f;
		return sqrtf(4.0f / (float)spotsInSystem);
	}

	inline float spotSize(float size, float height)
	{
		const float s = size * SPOT_GROW + (height > 0.0f ? height : 0.0f) * BLUR;
		return s < MAX_SPOT ? s : MAX_SPOT;
	}

	// the soft spot picture (alpha 0..1 at u, v in 0..1): round, soft all the way out, a little uneven like smoke
	inline float spotPicture(float u, float v)
	{
		const float x = 2.0f * u - 1.0f, y = 2.0f * v - 1.0f;
		const float r = sqrtf(x * x + y * y);
		if (r >= 1.0f)
			return 0.0f;
		const float a = atan2f(y, x);
		const float wobble = 1.0f + 0.08f * sinf(3.0f * a + 0.7f) + 0.05f * sinf(5.0f * a + 2.1f);
		const float k = clamp01(1.0f - r * wobble);
		return smooth01(k) * smooth01(k * 1.6f);
	}

	// ---------------- extra smoke budget ----------------

	const int CAP_EXTRA_PERCENT = 60;		// smoke may use this much more than the particle cap (trim level 0)

	inline int capExtraPercent(int trimLevel)
	{
		static const int share[5] = { 4, 3, 2, 1, 0 };
		if (trimLevel < 0) trimLevel = 0;
		if (trimLevel > 4) trimLevel = 4;
		return CAP_EXTRA_PERCENT * share[trimLevel] / 4;
	}

	// How many particles the cap test should remove before a new one is made (the classic sum is count - cap).
	// smokeCount = smoke particles alive now. extraPercent 0 = classic exactly.
	//  - a smoke particle may go up to cap + extra;
	//  - any other particle sees the count without the smoke that sits in the extra budget, so it meets the classic cap.
	inline int excess(int count, int cap, int smokeCount, int extraPercent, bool isSmokeParticle)
	{
		if (extraPercent <= 0 || cap <= 0)
			return count - cap;
		const int extra = (int)((long long)cap * extraPercent / 100);
		if (isSmokeParticle)
			return count - (cap + extra);
		int inExtra = count - cap;
		if (inExtra < 0) inExtra = 0;
		if (inExtra > extra) inExtra = extra;
		if (inExtra > smokeCount) inExtra = smokeCount;
		return count - inExtra - cap;
	}
}
