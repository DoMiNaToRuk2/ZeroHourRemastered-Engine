// 0 Hour Remastered (wind: drifting smoke + blowing sand): the sums. Drawing only.
//
// Smoke drift: a smoke / dust particle is DRAWN a little downwind of where the game keeps it. The game's particle is never
// moved (its position, speed and life are the game's); only the copy that goes to the screen gets an offset:
//     offset = wind direction x softCap( wind speed x windTime(age) )
// windTime(age) = age - TAU x (1 - e^(-age / TAU)): a new puff has not picked up the wind yet (it still moves with its
// own push), an older one travels with the wind. So a column of smoke leans more and more the higher (older) it gets.
// softCap keeps very old / very windy puffs from flying off (at most MAX_DRIFT units).
//
// Blowing sand: a sparse set of thin sand wisps lying just above the ground near the camera, each living a few seconds,
// sliding downwind and fading in and out. Stateless per wisp: wisp i in its life cycle k is placed by a hash of (i, k,
// the map) - no random numbers, nothing the game reads.
//
// Plain C++ with no engine headers, so the offline self-test (scratchpad drift\drift_selftest.cpp) compiles this file.

#pragma once

#include <math.h>

namespace ZHRWindDrift
{
	const float TAU = 1.1f;				// seconds: how long a new puff takes to pick up the wind
	const float MAX_DRIFT = 150.0f;		// world units: the most a puff is drawn away from its own place
	const float SMOKE_SHARE = 1.15f;	// smoke rides the air a little faster than the ground air (it is higher up)

	// seconds of travel with the wind for a puff of this age (seconds)
	inline float windTime(float age)
	{
		if (!(age > 0.0f))
			return 0.0f;
		return age - TAU * (1.0f - expf(-age / TAU));
	}

	// distance (world units) a puff of this age (seconds) is drawn downwind in air moving airSpeed world units per second
	// (the shared wind's Sample::airSpeed, already scaled by the wind's weight)
	inline float driftDistance(float airSpeed, float age)
	{
		if (!(airSpeed > 0.0f))
			return 0.0f;
		const float d = SMOKE_SHARE * airSpeed * windTime(age);
		return MAX_DRIFT * (1.0f - expf(-d / MAX_DRIFT));
	}

	// Which particle systems drift: camera-facing smoke / dust drawn with alpha or multiply blending (fire, sparks, flashes
	// and tracers are additive and stay), not ground-aligned (scorch rings, shock waves), and not the priorities that show
	// something the player must read where it is: weapon trails (missiles, shells), scorch marks, area effects (toxin /
	// radiation fields), critical (superweapons) and always-render.
	// priority uses the game's ParticlePriorityType numbers; shader the ParticleSystemInfo::ParticleShaderType numbers.
	enum { SHADER_ADDITIVE = 1, SHADER_ALPHA = 2, SHADER_ALPHA_TEST = 3, SHADER_MULTIPLY = 4 };
	enum { PRI_WEAPON_EXPLOSION = 1, PRI_SCORCHMARK, PRI_DUST_TRAIL, PRI_BUILDUP, PRI_DEBRIS_TRAIL, PRI_UNIT_DAMAGE_FX,
		PRI_DEATH_EXPLOSION, PRI_SEMI_CONSTANT, PRI_CONSTANT, PRI_WEAPON_TRAIL, PRI_AREA_EFFECT, PRI_CRITICAL, PRI_ALWAYS_RENDER };

	inline bool systemDrifts(int shader, int priority, bool billboard, bool groundAligned, bool plainParticles)
	{
		if (!plainParticles || !billboard || groundAligned)
			return false;
		if (shader != SHADER_ALPHA && shader != SHADER_MULTIPLY)
			return false;
		switch (priority)
		{
			case PRI_WEAPON_EXPLOSION: case PRI_DUST_TRAIL: case PRI_BUILDUP: case PRI_DEBRIS_TRAIL: case PRI_UNIT_DAMAGE_FX:
			case PRI_DEATH_EXPLOSION: case PRI_SEMI_CONSTANT: case PRI_CONSTANT:
				return true;
			default:
				return false;
		}
	}

	// ---------------- blowing sand ----------------

	const int MAX_WISPS = 240;			// at wind strength 1 and no trimming (merge15: 320 cost 6% fps in the big battle and looked busy)
	const float WISP_AREA = 520.0f;			// world units: wisps start inside a square of this half-width around the view's middle
	const float WISP_LIFE_MIN = 1.8f, WISP_LIFE_MAX = 3.6f;	// seconds
	const float WISP_SIZE_MIN = 16.0f, WISP_SIZE_MAX = 30.0f;	// half-width of the drawn square (the picture's streak runs along it)
	const float WISP_LIFT = 1.6f;			// world units over the ground
	const float WISP_ALPHA_MAX = 0.6f;

	inline unsigned int hash(unsigned int x)
	{
		x ^= x >> 16; x *= 0x7feb352du;
		x ^= x >> 15; x *= 0x846ca68bu;
		x ^= x >> 16;
		return x;
	}
	inline float unit(unsigned int h) { return (float)(h & 0xffffffu) / 16777216.0f; }	// 0..1

	struct Wisp
	{
		float startX, startY;	// world, where this life began (relative to the view's middle at that moment - see place())
		float travel;			// world units travelled so far this life
		float alpha;			// 0..1 of WISP_ALPHA_MAX (fade in, hold, fade out)
		float size;
		unsigned int cycle;		// which life (changes = a new place)
	};

	// Wisp i at time t (seconds): which life it is in and how far through it (0..1). Each wisp has its own life length and
	// offset so they do not blink together.
	inline void lifeOf(int i, unsigned int seed, double t, unsigned int* cycle, float* u, float* life)
	{
		const unsigned int h = hash((unsigned int)i * 2654435761u ^ seed);
		const float L = WISP_LIFE_MIN + (WISP_LIFE_MAX - WISP_LIFE_MIN) * unit(h);
		const double phase = (double)unit(hash(h + 1u)) * L;
		const double x = (t + phase) / (double)L;
		const double k = floor(x);
		*cycle = (unsigned int)(long long)k;
		*u = (float)(x - k);
		*life = L;
	}

	// fade: in over the first 25 %, out over the last 40 %, smooth
	inline float fade(float u)
	{
		float a = 1.0f;
		if (u < 0.25f)
		{
			const float s = u / 0.25f;
			a = s * s * (3.0f - 2.0f * s);
		}
		else if (u > 0.6f)
		{
			const float s = (1.0f - u) / 0.4f;
			a = s * s * (3.0f - 2.0f * s);
		}
		return a;
	}

	// where a new life starts: a point in the square of half-width WISP_AREA around (cx, cy), moved upwind by half the distance
	// it will travel so the wisps cover the view evenly
	inline void place(int i, unsigned int seed, unsigned int cycle, float cx, float cy, float dirX, float dirY, float travelAll,
		float* x, float* y, float* size)
	{
		const unsigned int h = hash(hash((unsigned int)i * 0x9e3779b9u + cycle * 0x85ebca6bu) ^ seed);
		*x = cx + WISP_AREA * (2.0f * unit(h) - 1.0f) - dirX * 0.5f * travelAll;
		*y = cy + WISP_AREA * (2.0f * unit(hash(h ^ 0x51ed27u)) - 1.0f) - dirY * 0.5f * travelAll;
		*size = WISP_SIZE_MIN + (WISP_SIZE_MAX - WISP_SIZE_MIN) * unit(hash(h + 7u));
	}

	// wisp speed (world units / s) for a wind strength (1 = the designed breeze; up to ~4 at the top of the slider in a
	// gust): sand skims a little faster than the ground air (the wisps are the grains in the gust), capped
	inline float sandSpeed(float strength)
	{
		if (!(strength > 0.0f))
			return 0.0f;
		const float v = 30.0f + 50.0f * strength;
		return v > 200.0f ? 200.0f : v;
	}

	// how many wisps: none in calm air (strength <= 0.15), all from strength 1; fewer at each trim level (level 4 = none)
	inline int wispCount(float strength, int trimLevel)
	{
		if (!(strength > 0.15f))
			return 0;
		float f = (strength - 0.15f) / 0.85f;
		if (f > 1.0f)
			f = 1.0f;
		float n = (float)MAX_WISPS * f;
		static const float trim[5] = { 1.0f, 0.75f, 0.5f, 0.25f, 0.0f };
		const int l = trimLevel < 0 ? 0 : trimLevel > 4 ? 4 : trimLevel;
		return (int)(n * trim[l] + 0.5f);
	}

	// the picture's turn (0..255 = 0..360 degrees, the game's ground-particle convention: turn t lays the picture's u along
	// (-cos t, sin t), see W3DRemasterGroundParticlesMath.h place()) that lays the streak along the wind with u growing
	// UPWIND (u = 0 is the picture's downwind head): t = minus the wind's angle
	inline unsigned char angleByte(float dirX, float dirY)
	{
		float a = -atan2f(dirY, dirX);
		if (a < 0.0f)
			a += 6.28318530718f;
		int b = (int)(a / 6.28318530718f * 255.0f + 0.5f);
		return (unsigned char)(b % 255);
	}
}
