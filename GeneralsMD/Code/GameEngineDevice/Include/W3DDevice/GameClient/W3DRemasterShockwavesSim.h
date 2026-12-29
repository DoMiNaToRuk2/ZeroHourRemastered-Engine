/*
**	0 Hour Remastered: SHOCKWAVE RINGS - the pure part (no engine types; the offline self-test includes it alone).
**
**	When something really big goes off (nuclear missile, SCUD Storm warheads, MOAB / daisy cutter, nuke cannon shells, the
**	particle cannon's beam landing, a building coming down) a ring of dust and pressed air runs outwards over the ground
**	from the blast, fast at first and slowing, thinning out as it goes. LOOK ONLY: nothing the game plays with is read
**	back from here or changed, the real blast, its damage and its timing are untouched.
**
**	Here: which effects start a ring and how big (pick), how a ring grows and fades (radiusAt / dustAlpha / frontAlpha /
**	airStrength), the short list of running rings (Pool) and the two ring pictures (texel). No random numbers at all:
**	every choice is a hash of the place, so the same battle always shows the same rings.
*/
#pragma once

#include <math.h>
#include <string.h>
#include <ctype.h>

namespace ZHRShock
{
	inline float clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
	inline float mix(float a, float b, float t) { return a + (b - a) * t; }
	/// 0 at a, 1 at b (a may be > b), smooth in between.
	inline float smooth(float a, float b, float v)
	{
		float t = clamp((v - a) / (b - a), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	inline unsigned int hash32(unsigned int x)
	{
		x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
		return x;
	}
	inline unsigned int hash2(int x, int y, unsigned int seed)
	{
		return hash32((unsigned int)x * 0x9E3779B1U ^ hash32((unsigned int)y * 0x85EBCA77U ^ seed));
	}
	inline float hash01(int x, int y, unsigned int seed) { return (float)(hash2(x, y, seed) & 0xFFFFFF) / 16777216.0f; }

	/// Smooth value noise, 0..1.
	inline float vnoise(float x, float y, unsigned int seed)
	{
		const float fx = floorf(x), fy = floorf(y);
		const int ix = (int)fx, iy = (int)fy;
		float tx = x - fx, ty = y - fy;
		tx = tx * tx * (3.0f - 2.0f * tx); ty = ty * ty * (3.0f - 2.0f * ty);
		const float a = hash01(ix, iy, seed), b = hash01(ix + 1, iy, seed), c = hash01(ix, iy + 1, seed), d = hash01(ix + 1, iy + 1, seed);
		return mix(mix(a, b, tx), mix(c, d, tx), ty);
	}
	inline float fbm(float x, float y, unsigned int seed)
	{
		return 0.5f * vnoise(x, y, seed) + 0.3f * vnoise(x * 2.1f, y * 2.1f, seed + 17) + 0.2f * vnoise(x * 4.3f, y * 4.3f, seed + 31);
	}

	// ------------------------------------------------------------------------------------------------------------------
	// Which effects start a ring, and how big
	// ------------------------------------------------------------------------------------------------------------------
	enum Kind
	{
		KIND_NONE = 0,
		KIND_NUKE,		///< the nuclear missile
		KIND_SCUD,		///< one SCUD Storm warhead (a storm is nine of them, each with its own ring)
		KIND_BIGBOMB,	///< MOAB, daisy cutter, fuel-air bomb
		KIND_SHELL,		///< nuke cannon shell, SCUD launcher missile, bomb truck
		KIND_BEAM,		///< the particle cannon's beam landing
		KIND_BUILDING,	///< a building coming down: dust only, hardly any pressure line
		KIND_COUNT
	};

	struct Spec
	{
		int kind;		///< Kind
		float radius;	///< world units: how far the ring runs (a tank is about 10 wide, the screen about 500)
		float seconds;	///< how long it takes
		float dust;		///< 0..1: the dust ring's opacity at its strongest
		float front;	///< 0..1: the thin pale pressure line's opacity at its strongest
		float air;		///< 0..1: the strength of the ring of bent air above it (for the screen distortion pass)
	};

	inline bool has(const char* lowerName, const char* word) { return strstr(lowerName, word) != nullptr; }

	inline Spec spec(int kind, float radius, float seconds, float dust, float front, float air)
	{
		Spec s;
		s.kind = kind; s.radius = radius; s.seconds = seconds; s.dust = dust; s.front = front; s.air = air;
		return s;
	}

	/// The ring for an effect list (FXList) by its name; kind KIND_NONE = no ring. Only the real detonations: never a
	/// launch, an ignition, a muzzle flash, a damage-state puff, a toxin / anthrax cloud.
	inline Spec pick(const char* name)
	{
		char n[96];
		size_t i = 0;
		for (; name != nullptr && name[i] != 0 && i < sizeof(n) - 1; ++i)
			n[i] = (char)tolower((unsigned char)name[i]);
		n[i] = 0;
		const Spec none = spec(KIND_NONE, 0, 0, 0, 0, 0);
		if (i == 0)
			return none;
		if (has(n, "muzzle") || has(n, "ignit") || has(n, "launch") || has(n, "damagetransition") || has(n, "trail") || has(n, "exhaust")
			|| has(n, "structuredamaged") || has(n, "crushing") || has(n, "toppl") || has(n, "disguise") || has(n, "carpetbomb")
			|| has(n, "napalm") || has(n, "mine"))
			return none;
		// --- nuke cannon first (its names also hold "nuke")
		if (has(n, "nukecannon"))
			return spec(KIND_SHELL, 95.0f, 1.15f, 0.40f, 0.30f, 0.50f);
		// --- the nuclear missile (FX_Nuke, SupW_FX_Nuke, FX_NukeGLA, FX_BaikonurNuke, the convoy nuke of the campaign)
		if (has(n, "fx_nuke") || has(n, "baikonurnuke") || has(n, "convoynuke"))
			return spec(KIND_NUKE, 420.0f, 3.2f, 0.62f, 0.34f, 1.00f);
		// --- SCUD Storm warheads, then the SCUD launcher's missile
		if (has(n, "scudstormmissiledetonation"))
			return spec(KIND_SCUD, 125.0f, 1.35f, 0.50f, 0.24f, 0.60f);
		if (has(n, "scudmissiledetonation"))
			return spec(KIND_SHELL, 75.0f, 1.0f, 0.36f, 0.26f, 0.45f);
		// --- the Aurora's bomb: small and very fast (radius 20 of damage)
		if (has(n, "fx_aurorabombdetonate") && !has(n, "airf_"))
			return spec(KIND_SHELL, 32.0f, 0.42f, 0.10f, 0.50f, 0.45f);
		// --- the big bombs
		if (has(n, "moab") && (has(n, "finalexplosion") || has(n, "blast")))
			return spec(KIND_BIGBOMB, 330.0f, 2.6f, 0.58f, 0.30f, 0.90f);
		if (has(n, "daisycutter") && has(n, "finalexplosion"))
			return spec(KIND_BIGBOMB, 240.0f, 2.1f, 0.56f, 0.28f, 0.80f);
		if (has(n, "aurorabombexplode"))
			return spec(KIND_BIGBOMB, 130.0f, 1.4f, 0.42f, 0.32f, 0.60f);
		if (has(n, "bombtruck") && has(n, "detonation"))
			return has(n, "highexplosive") ? spec(KIND_SHELL, 90.0f, 1.1f, 0.40f, 0.28f, 0.50f) : spec(KIND_SHELL, 65.0f, 0.95f, 0.34f, 0.22f, 0.40f);
		// --- the particle cannon's beam landing
		if (has(n, "particleuplinkcannon_beamhitsground"))
			return spec(KIND_BEAM, 60.0f, 0.9f, 0.34f, 0.20f, 0.50f);
		// --- buildings coming down: a low skirt of dust, hardly any pressure line
		if (has(n, "commandcenterdeath"))
			return spec(KIND_BUILDING, 110.0f, 1.9f, 0.50f, 0.10f, 0.25f);
		if (has(n, "largestructuredeath") || has(n, "structurelargedeath") || has(n, "particleuplinkdeath"))
			return spec(KIND_BUILDING, 95.0f, 1.7f, 0.48f, 0.10f, 0.22f);
		if (has(n, "structurecollapsefinal"))
			return spec(KIND_BUILDING, 80.0f, 1.5f, 0.44f, 0.06f, 0.18f);
		if (has(n, "structuremediumdeath"))
			return spec(KIND_BUILDING, 70.0f, 1.4f, 0.42f, 0.08f, 0.18f);
		if (has(n, "smallstructuredeath") || has(n, "structuresmalldeath"))
			return spec(KIND_BUILDING, 50.0f, 1.2f, 0.36f, 0.06f, 0.14f);
		return none;
	}

	// ------------------------------------------------------------------------------------------------------------------
	// How a ring grows and fades. t = its age / its duration, 0..1 (outside: nothing is drawn)
	// ------------------------------------------------------------------------------------------------------------------
	const float START = 0.08f;	///< the ring comes out of the fireball at this part of its final radius

	/// The radius of the ring's leading edge: fast at first, slowing (never shrinking), reaches spec.radius at t = 1.
	inline float radiusAt(const Spec& s, float t)
	{
		t = clamp(t, 0.0f, 1.0f);
		return s.radius * (START + (1.0f - START) * (1.0f - powf(1.0f - t, 2.4f)));
	}
	/// One shared fade: in over the first fifteenth, then thinning out to nothing at t = 1.
	inline float fade(float t)
	{
		if (t <= 0.0f || t >= 1.0f)
			return 0.0f;
		return smooth(0.0f, 0.07f, t) * powf(1.0f - t, 1.6f);
	}
	inline float dustAlpha(const Spec& s, float t) { return clamp(s.dust * fade(t), 0.0f, 1.0f); }
	/// The pressure line is gone well before the dust.
	inline float frontAlpha(const Spec& s, float t)
	{
		if (t <= 0.0f || t >= 1.0f)
			return 0.0f;
		return clamp(0.36f * s.front * smooth(0.0f, 0.04f, t) * powf(1.0f - t, 3.5f), 0.0f, 1.0f);
	}
	/// The bent-air ring above the ground ring (for the screen distortion pass): its strength 0..1 and its width.
	inline float airStrength(const Spec& s, float t)
	{
		if (t <= 0.0f || t >= 1.0f)
			return 0.0f;
		return clamp(s.air * smooth(0.0f, 0.04f, t) * powf(1.0f - t, 2.0f), 0.0f, 1.0f);
	}
	inline float airWidth(const Spec& s, float t) { return 6.0f + 0.12f * radiusAt(s, t); }

	/// The bent-air ring as soft round patches of shimmering air for the heat haze pass (which draws round patches, not
	/// rings): patches of radius `patchRadius` set side by side round the circle, at most `room` of them. Returns how many
	/// and their spacing angle; patch i sits at angle turn + i x step. Nothing for a ring too faint to see.
	const int AIR_PATCHES_MAX = 32;
	const float AIR_HAZE = 1.2f;	///< a full-strength ring shimmers this much of a full fire
	inline int airPatches(float radius, float width, float strength, int room, float* patchRadius, float* step)
	{
		if (strength < 0.03f || radius <= 0.0f || room < 6)
			return 0;
		float pr = clamp(width * 0.9f, 6.0f, 60.0f);
		int n = (int)(6.2831853f * radius / (1.4f * pr) + 0.5f);
		if (n < 8) n = 8;
		if (n > AIR_PATCHES_MAX) n = AIR_PATCHES_MAX;
		if (n > room) n = room;
		// too few patches for the circle (a wide ring, or several rings sharing the room): wider patches close the gaps, but
		// never so wide that the ring turns into a disc
		const float gap = 6.2831853f * radius / (float)n / 1.5f;
		if (gap > pr)
			pr = clamp(gap < width * 1.6f ? gap : width * 1.6f, pr, 70.0f);
		*patchRadius = pr;
		*step = 6.2831853f / (float)n;
		return n;
	}

	// ------------------------------------------------------------------------------------------------------------------
	// The ring pictures. One square picture per layer; the ring's leading edge lies at EDGE of the half-size, so a ring
	// of radius R is drawn on a square of half-size R / EDGE and simply grows with it.
	// ------------------------------------------------------------------------------------------------------------------
	const int LAYERS = 2;			///< 0 = the dust ring, 1 = the thin pale pressure line
	const float EDGE = 0.92f;		///< where the leading edge lies in the picture (0 = middle, 1 = the square's edge)
	const float INNER = 0.54f;		///< nothing is drawn inside this part of the half-size (the dust layer is clear there)
	const float FRONT_INNER = 0.80f;	///< the same for the pressure line layer

	/// One texel, u and v in -1..1. out = r, g, b (the layer's own colour, lit by the ground's light when drawn), alpha.
	inline void texel(int layer, float u, float v, float out[4])
	{
		const float r = sqrtf(u * u + v * v);
		if (r >= 0.995f || r < 0.02f)
		{
			out[0] = out[1] = out[2] = 0.7f; out[3] = 0.0f;
			return;
		}
		const float cx = u / r, cy = v / r;	// the point on the unit circle: noise of it has no seam
		// streaks along the way the ring travels: the same all the way in along one direction, broken up a little by r
		const float streak = 0.55f * vnoise(cx * 7.0f + 11.0f, cy * 7.0f + 5.0f, 101) + 0.45f * vnoise(cx * 19.0f + 3.0f, cy * 19.0f + 9.0f, 202);
		if (layer == 1)
		{
			// the line wanders with the dust's leading edge (no compass circle) and is a soft pale band, not a pencil line
			const float wander = 0.6f * vnoise(cx * 2.6f + 31.0f, cy * 2.6f + 17.0f, 505) + 0.4f * streak;
			const float d = (r - (EDGE - 0.012f + 0.05f * (wander - 0.5f))) / 0.022f;
			float a = expf(-d * d) * (0.04f + 0.96f * streak * streak * 1.6f);
			a *= smooth(0.99f, 0.96f, r);
			out[0] = 0.90f; out[1] = 0.86f; out[2] = 0.78f;
			out[3] = clamp(a, 0.0f, 1.0f);
			return;
		}
		// the leading edge wanders in broad lobes so the ring is not a compass circle
		const float lobes = 0.6f * vnoise(cx * 2.6f + 31.0f, cy * 2.6f + 17.0f, 505) + 0.4f * streak;
		const float edge = 0.895f + 0.11f * (lobes - 0.5f);
		// billows: big lumps of dust and small puffs; the cloud breaks into them towards its inner side
		const float lumpy = fbm(u * 5.0f + 40.0f, v * 5.0f + 40.0f, 303);
		const float puffs = fbm(u * 15.0f + 7.0f, v * 15.0f + 7.0f, 606);
		const float fine = vnoise(u * 38.0f, v * 38.0f, 404);
		const float lead = smooth(edge + 0.045f, edge - 0.055f, r + 0.05f * (puffs - 0.5f));	// soft, puffy outer edge
		const float tail = powf(smooth(INNER + 0.03f, edge - 0.05f, r), 1.25f);	// thickest behind the edge, thinning inwards
		const float lumps = smooth(0.34f, 0.74f, 0.55f * lumpy + 0.45f * puffs + 0.42f * tail - 0.16f);
		float a = lead * tail * lumps * (0.55f + 0.60f * streak);
		a *= 0.86f + 0.28f * fine;
		const float tone = 0.88f + 0.24f * lumpy;
		out[0] = clamp(0.78f * tone, 0.0f, 1.0f);
		out[1] = clamp(0.71f * tone, 0.0f, 1.0f);
		out[2] = clamp(0.60f * tone, 0.0f, 1.0f);
		out[3] = clamp(a, 0.0f, 1.0f);
	}

	/// True when a ground square (centre distance d from the ring's middle, half-diagonal hd) can show any of a layer.
	inline bool cellInRing(int layer, float d, float hd, float half)
	{
		const float inner = (layer == 1 ? FRONT_INNER : INNER) * half;
		return d + hd > inner && d - hd < half;
	}

	// ------------------------------------------------------------------------------------------------------------------
	// The running rings
	// ------------------------------------------------------------------------------------------------------------------
	const int MAX_RINGS = 32;
	const float MERGE_SECONDS = 1.0f;	///< two effects of one blast (a building has several) make one ring

	struct Ring
	{
		float x, y, z;		///< the blast's place on the ground
		Spec s;
		int born;			///< logic frame it starts at (may lie ahead: the test storm's later warheads)
		float turn;			///< the picture is turned by this (radians), a hash of the place
	};

	struct Pool
	{
		Ring r[MAX_RINGS];
		int count;
		int fps;			///< logic frames a second
		unsigned int added, merged, dropped;

		Pool() : count(0), fps(30), added(0), merged(0), dropped(0) {}
		void clear() { count = 0; added = merged = dropped = 0; }

		/// A ring's age as 0..1 (< 0 not started, >= 1 over).
		float t(const Ring& k, int frame) const
		{
			const float life = k.s.seconds * (float)fps;
			return life > 0.0f ? (float)(frame - k.born) / life : 2.0f;
		}

		void removeAt(int i)
		{
			for (int k = i; k + 1 < count; ++k)
				r[k] = r[k + 1];
			--count;
		}

		/// Drops the rings that are over.
		void age(int frame)
		{
			for (int i = count - 1; i >= 0; --i)
				if (t(r[i], frame) >= 1.0f)
					removeAt(i);
		}

		/// A new ring. Returns false when it was folded into a ring of the same blast or there was no room.
		bool add(float x, float y, float z, const Spec& s, int frame)
		{
			if (s.kind == KIND_NONE || s.radius <= 0.0f || s.seconds <= 0.0f)
				return false;
			age(frame);
			for (int i = 0; i < count; ++i)
			{
				Ring& k = r[i];
				const float dx = k.x - x, dy = k.y - y;
				const float near2 = 0.3f * (k.s.radius < s.radius ? k.s.radius : s.radius);
				const int df = frame - k.born;
				if (dx * dx + dy * dy < near2 * near2 && df >= 0 && (float)df < MERGE_SECONDS * (float)fps)
				{
					// the same blast: one ring, the bigger of the two, started when the first one started
					if (s.radius > k.s.radius)
						k.s = s;
					++merged;
					return false;
				}
			}
			if (count >= MAX_RINGS)
			{
				++dropped;
				return false;
			}
			Ring& k = r[count++];
			k.x = x; k.y = y; k.z = z;
			k.s = s;
			k.born = frame;
			k.turn = 6.2831853f * hash01((int)floorf(x), (int)floorf(y), 77);
			++added;
			return true;
		}
	};
}
