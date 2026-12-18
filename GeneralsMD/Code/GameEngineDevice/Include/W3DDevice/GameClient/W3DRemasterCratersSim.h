/*
**	0 Hour Remastered: battle scars, CRATERS - the pure part (no engine types; the offline self-test includes it).
**
**	A crater is a flat picture laid on the ground where a shell, bomb or missile went off: a dark scorched middle, a ring of
**	lighter churned-up dirt that looks raised (its light and dark sides are worked out from the map's sun, like a normal
**	map but baked into the picture once per map), and dirt flecks and soot streaks thrown out around it. LOOK ONLY: the
**	ground's real heights, pathing and everything units use are never touched.
**
**	Here: which blast effects leave a crater and how big (pick), the capped list where the oldest fade away (Pool), and
**	the pictures themselves (texel). No random numbers at all: every choice is a hash of the place, so the same battle
**	always leaves the same craters.
*/
#pragma once

#include <math.h>
#include <string.h>
#include <ctype.h>

namespace ZHRCraters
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
	// Which blast effects leave a crater, and how big
	// ------------------------------------------------------------------------------------------------------------------
	const float RADIUS_MIN = 3.2f;		///< world units (a tank is about 10 wide): a tank shell's pock mark
	const float RADIUS_MAX = 34.0f;		///< the biggest bombs
	const float QUAD_SCALE = 2.2f;		///< the picture's half-size = radius x this (room for the thrown-out dirt)
	const float RIM_AT = 1.0f / QUAD_SCALE;	///< where the rim's crest lies in the picture (0 = middle, 1 = edge)

	inline bool has(const char* lowerName, const char* word) { return strstr(lowerName, word) != nullptr; }

	/// The crater radius for a blast effect (FXList) that was shown on the ground, 0 = no crater. `name` = the FXList's
	/// name, scorchRadius = its TerrainScorch radius (0 = none), shake = its camera shake (0 none, 1 subtle .. 4 severe, 5 cine).
	inline float pick(const char* name, float scorchRadius, int shake, bool* shallow = nullptr)
	{
		if (shallow) *shallow = false;
		char n[96];
		size_t i = 0;
		for (; name != nullptr && name[i] != 0 && i < sizeof(n) - 1; ++i)
			n[i] = (char)tolower((unsigned char)name[i]);
		n[i] = 0;
		// A shallow, smaller centre inside the wider soot layer. No crater during setup.
		if (!strcmp(n, "fx_daisycutterexplode") || !strcmp(n, "fx_moabexplode"))
			return 0.0f;
		const bool fuel = !strcmp(n, "fx_daisycutterfinalexplosion");
		if (fuel || !strcmp(n, "fx_moabfinalexplosion") || !strcmp(n, "weaponfx_moab_blast"))
		{
			if (shallow) *shallow = true;
			return fuel ? 17.0f : 24.0f;
		}
		// only things that go off: shells, bombs, missiles, mines and the like ...
		const bool weapon = has(n, "detonat") || has(n, "bomb") || has(n, "barrage") || has(n, "blast") || has(n, "howitzer") || has(n, "shell")
			|| has(n, "missile") || has(n, "rocket") || has(n, "artillery") || has(n, "nuke") || has(n, "daisycutter") || has(n, "moab")
			|| has(n, "targetexplode") || has(n, "crashexplosion") || has(n, "bunkerbuster");
		if (!weapon)
			return 0.0f;
		// ... and not: vehicles / buildings dying (the wreck's own burnt patch is another feature), fire, gas, stun, bullets,
		// things being launched or set up
		if (has(n, "death") || has(n, "die") || has(n, "explosionone") || has(n, "disarm") || has(n, "flashbang") || has(n, "emp")
			|| has(n, "molotov") || has(n, "dragon") || has(n, "cleanup") || has(n, "toxintruck") || has(n, "toxinmissile") || has(n, "toxinshell")
			|| has(n, "disguise") || has(n, "success") || (has(n, "launch") && !has(n, "detonat")) || has(n, "ignite") || has(n, "clustermine") || has(n, "gattling")
			|| has(n, "leaflet") || has(n, "laser") || has(n, "microwave") || has(n, "midair") || has(n, "damaged") || has(n, "flare")
			|| has(n, "trail") || has(n, "exhaust") || (has(n, "fire") && !has(n, "firebase")))
			return 0.0f;
		float r;
		if (scorchRadius > 0.0f)
			r = 2.2f + 0.19f * scorchRadius;			// the effect's own burn mark says how big the blast is
		else if (shake >= 4)
			r = 13.0f;
		else if (shake == 3)
			r = 9.0f;
		else if (shake == 2)
			r = 6.5f;
		else if (shake == 1)
			r = 5.0f;
		else if (has(n, "tomahawk") || has(n, "scud") || has(n, "artillery") || has(n, "howitzer") || has(n, "bomb"))
			r = 6.5f;
		else if (has(n, "missile") || has(n, "rocket"))
			r = 4.2f;
		else
			r = 3.6f;									// tank shells
		return clamp(r, RADIUS_MIN, RADIUS_MAX);
	}

	// ------------------------------------------------------------------------------------------------------------------
	// The capped list
	// ------------------------------------------------------------------------------------------------------------------
	const int SHALLOW = 4; // indices 0..3 are the original ground impacts
	const int VARIANTS = SHALLOW + 1;				///< different crater pictures
	const int MAX_CAP = 256;
	const int SPARE = 16;				///< craters still fading out may sit on top of the cap
	const unsigned int FADE_IN = 10;	///< 30ths of a second (the explosion's flash hides it)
	const unsigned int FADE_OUT = 240;	///< 30ths of a second (8 s): the oldest crater melts away when a new one needs its place
	const unsigned int LIFE_SECONDS = 300;	///< fpsnight: a crater stays at full strength for 5 minutes of game time ...
	const unsigned int AGE_FADE_SECONDS = 30;	///< ... then melts over 30 s into the scorch mark that lies under it (15-minute life)

	struct Crater
	{
		float x, y, z;			///< centre (z = where the blast was; the picture follows the ground)
		float radius;
		int variant;			///< 0 .. VARIANTS-1
		float tint;				///< 0.88 .. 1.06
		unsigned int born;		///< logic frame
		unsigned int fadeFrom;	///< logic frame the fade-out started at, 0 = staying
	};

	struct Pool
	{
		Crater c[MAX_CAP + SPARE];
		int count;
		int cap;
		unsigned int rate;		///< logic frames a second (the fade times above are in 30ths of a second)
		unsigned int life;		///< logic frames at full strength, 0 = no timed fade
		unsigned int added, merged, retired, expired;

		Pool() : count(0), cap(96), rate(30), life(LIFE_SECONDS * 30), added(0), merged(0), retired(0), expired(0) {}
		void clear() { count = 0; added = merged = retired = expired = 0; }
		void setCap(int n) { cap = n < 0 ? 0 : (n > MAX_CAP ? MAX_CAP : n); }
		/// Logic rate (30 classic, 60 here) and full-strength life in seconds (0 = forever).
		void setRate(unsigned int perSecond, unsigned int lifeSeconds = LIFE_SECONDS)
		{
			rate = perSecond == 0 ? 30 : perSecond;
			life = lifeSeconds * rate;
		}
		unsigned int fadeIn() const { unsigned int f = FADE_IN * rate / 30; return f == 0 ? 1 : f; }
		unsigned int fadeOut() const { unsigned int f = FADE_OUT * rate / 30; return f == 0 ? 1 : f; }
		unsigned int ageFade() const { unsigned int f = AGE_FADE_SECONDS * rate; return f == 0 ? 1 : f; }
		/// How long the fade that started at fadeFrom lasts: the long one for a crater that grew old, the short one for a
		/// crater pushed out by the cap.
		unsigned int fadeLength(const Crater& k) const { return (life != 0 && k.fadeFrom == k.born + life) ? ageFade() : fadeOut(); }

		void removeAt(int i)
		{
			for (int k = i; k + 1 < count; ++k)
				c[k] = c[k + 1];
			--count;
		}

		/// How visible a crater is at a logic frame, 0..1.
		float alpha(const Crater& k, unsigned int frame) const
		{
			float a = 1.0f;
			const unsigned int in = fadeIn();
			if (frame < k.born + in)
				a = frame <= k.born ? 0.0f : (float)(frame - k.born) / (float)in;
			if (k.fadeFrom != 0)
			{
				const float f = frame <= k.fadeFrom ? 1.0f : 1.0f - (float)(frame - k.fadeFrom) / (float)fadeLength(k);
				a *= f < 0.0f ? 0.0f : f;
			}
			return a;
		}

		/// Starts the slow fade of craters older than `life`, drops the craters that have faded out. Returns true when any is
		/// still fading (in or out).
		bool age(unsigned int frame)
		{
			bool moving = false;
			for (int i = count - 1; i >= 0; --i)
			{
				if (c[i].fadeFrom == 0 && life != 0 && frame >= c[i].born + life && c[i].born + life != 0)
				{
					c[i].fadeFrom = c[i].born + life;	// fades from the moment it grew old (also when found late)
					++expired;
				}
				if (c[i].fadeFrom != 0 && frame >= c[i].fadeFrom + fadeLength(c[i]))
				{
					removeAt(i);
					++retired;
				}
				else if (c[i].fadeFrom != 0 || frame < c[i].born + fadeIn())
					moving = true;
			}
			return moving;
		}

		/// A blast at (x, y). Returns true when the list changed. A blast on top of an existing crater only makes that one
		/// bigger (never a pile of identical pictures); a full list starts fading its oldest crater out.
		bool add(float x, float y, float z, float radius, unsigned int frame, bool shallow = false)
		{
			if (cap <= 0 || radius <= 0.0f)
				return false;
			age(frame);
			for (int i = 0; i < count; ++i)
			{
				const float dx = x - c[i].x, dy = y - c[i].y;
				const float big = radius > c[i].radius ? radius : c[i].radius;
				if (dx * dx + dy * dy < 0.55f * 0.55f * big * big)
				{
					++merged;
					bool changed = false;
					if (radius > c[i].radius * 1.15f)
					{
						if (shallow) c[i].variant = SHALLOW;
						c[i].radius = radius;		// a bigger blast in the same hole: the hole grows
						changed = true;
					}
					if (c[i].fadeFrom != 0)
					{
						// hit again while melting away: it stays (starts where its fade had got to)
						const float a = alpha(c[i], frame);
						const unsigned int in = (unsigned int)(a * (float)fadeIn());
						c[i].fadeFrom = 0;
						c[i].born = frame >= in ? frame - in : 0;
						changed = true;
					}
					else if (frame >= c[i].born + fadeIn())
						c[i].born = frame - fadeIn();	// a fresh blast in the same hole: its 5 minutes start again (no visible change)
					return changed;
				}
			}
			int staying = 0;
			for (int i = 0; i < count; ++i)
				if (c[i].fadeFrom == 0)
					++staying;
			if (staying >= cap)
			{
				int oldest = -1;		// a hit again crater counts as new, so look for the oldest one still staying
				for (int i = 0; i < count; ++i)
					if (c[i].fadeFrom == 0 && (oldest < 0 || c[i].born < c[oldest].born))
						oldest = i;
				if (oldest >= 0)
					c[oldest].fadeFrom = frame > 0 ? frame : 1;
			}
			if (count >= cap + SPARE || count >= MAX_CAP + SPARE)
			{
				// a storm of blasts: the faintest of the fading ones goes at once (the oldest one when none is fading)
				int gone = 0;
				float faintest = 2.0f;
				for (int i = 0; i < count; ++i)
					if (c[i].fadeFrom != 0)
					{
						const float a = alpha(c[i], frame);
						if (a < faintest)
						{
							faintest = a;
							gone = i;
						}
					}
				removeAt(gone);
				++retired;
			}
			Crater& k = c[count++];
			const int qx = (int)floorf(x * 0.5f), qy = (int)floorf(y * 0.5f);
			const unsigned int h = hash2(qx, qy, 0xC4A7E5u);
			k.x = x; k.y = y; k.z = z;
			k.radius = clamp(radius * (0.88f + 0.24f * (float)(h & 0xFF) / 255.0f), RADIUS_MIN, RADIUS_MAX);
			k.variant = shallow ? SHALLOW : (int)((h >> 8) % (unsigned int)SHALLOW);
			k.tint = 0.88f + 0.18f * (float)((h >> 16) & 0xFF) / 255.0f;
			k.born = frame;
			k.fadeFrom = 0;
			++added;
			return true;
		}
	};

	// ------------------------------------------------------------------------------------------------------------------
	// The pictures
	// ------------------------------------------------------------------------------------------------------------------
	/// The crater's make-believe height at picture position (u, v) in -1..1 (0 = flat ground, below 0 = the bowl, above 0 =
	/// the thrown-up rim). Only used to work out light and shade; nothing in the game ever has this height.
	inline float heightAt(int variant, float u, float v)
	{
		const unsigned int seed = 0x5EED00u + (unsigned int)variant * 7919u;
		const float r = sqrtf(u * u + v * v);
		const float ang = atan2f(v, u);
		// an uneven outline: the rim wanders in and out by up to ~12%
		const float wob = 0.88f + 0.24f * vnoise(cosf(ang) * 1.6f + 7.3f, sinf(ang) * 1.6f + 3.1f, seed);
		const float q = r / (RIM_AT * wob);		// 1 at the rim's crest
		const float lump = fbm(u * 9.0f + 20.0f, v * 9.0f + 20.0f, seed + 3) - 0.5f;
		float h;
		if (q < 1.0f)
		{
			const float e = (q - 1.0f) / 0.24f;
			h = -0.60f * (1.0f - powf(q, 2.4f)) + 0.42f * expf(-e * e);
			h += lump * 0.10f * smooth(0.2f, 0.9f, q);
		}
		else
		{
			const float e = (q - 1.0f) / 0.38f;
			h = 0.42f * expf(-e * e);
			h += lump * 0.16f * smooth(2.0f, 1.0f, q);
		}
		return h;
	}

	/// One pixel of crater picture `variant` at (u, v) in -1..1, for a sun shining from (sunX, sunY, sunZ) (a unit vector
	/// pointing from the ground to the sun, world axes = picture axes). rgba 0..1; rgb is what the ground's own light is
	/// multiplied with (1 = as bright as flat lit ground of that colour).
	inline void texel(int variant, float u, float v, float sunX, float sunY, float sunZ, float rgba[4])
	{
		const unsigned int seed = 0x5EED00u + (unsigned int)variant * 7919u;
		const float r = sqrtf(u * u + v * v);
		const float ang = atan2f(v, u);
		const float wob = 0.88f + 0.24f * vnoise(cosf(ang) * 1.6f + 7.3f, sinf(ang) * 1.6f + 3.1f, seed);
		const float q = r / (RIM_AT * wob);

		// light and shade from the make-believe height (a baked normal map)
		const float e = 0.012f;
		const float hx = (heightAt(variant, u + e, v) - heightAt(variant, u - e, v)) / (2.0f * e);
		const float hy = (heightAt(variant, u, v + e) - heightAt(variant, u, v - e)) / (2.0f * e);
		const float RELIEF = 0.34f;
		float nx = -hx * RELIEF, ny = -hy * RELIEF, nz = 1.0f;
		const float nl = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
		nx *= nl; ny *= nl; nz *= nl;
		const float sz = sunZ < 0.25f ? 0.25f : sunZ;
		float shade = (nx * sunX + ny * sunY + nz * sz) / sz;		// 1 on flat ground
		shade = clamp(shade, 0.35f, 1.65f);
		shade = 1.0f + (shade - 1.0f) * 0.85f;

		// colours: burnt black-brown in the bowl, churned dirt on the rim and around it
		const float grain = fbm(u * 26.0f + 5.0f, v * 26.0f + 9.0f, seed + 11);
		const float patch = fbm(u * 6.0f + 1.0f, v * 6.0f + 4.0f, seed + 23);
		const float burnt = smooth(1.05f, 0.45f, q + (patch - 0.5f) * 0.35f);		// 1 in the bowl, 0 from the rim out
		float col[3];
		const float dirt[3] = { 0.47f, 0.39f, 0.30f }, soot[3] = { 0.085f, 0.075f, 0.068f };
		for (int k = 0; k < 3; ++k)
			col[k] = mix(dirt[k], soot[k], burnt) * (0.82f + 0.36f * grain);

		// how much of the ground it covers
		float a = mix(0.80f, 0.93f, burnt);										// bowl and rim
		a *= smooth(1.75f, 1.05f, q + (patch - 0.5f) * 0.5f);					// the thrown-up dirt thins out past the rim
		// soot streaks thrown outwards
		const float ray = vnoise(ang * 5.5f + 40.0f, r * 1.5f, seed + 41) * vnoise(ang * 13.0f + 3.0f, 0.5f, seed + 43);
		const float streak = smooth(0.22f, 0.5f, ray) * smooth(2.05f, 1.0f, q) * smooth(0.7f, 1.1f, q) * 0.5f;
		if (streak > a)
		{
			const float t = a <= 0.0f ? 1.0f : clamp((streak - a) / streak, 0.0f, 1.0f);
			for (int k = 0; k < 3; ++k)
				col[k] = mix(col[k], soot[k] * 1.6f, t);
			shade = mix(shade, 1.0f, t);
			a = streak;
		}
		// dirt flecks: small clods lying around the crater, fewer further out
		{
			const float cell = 34.0f;
			const float gx = (u + 1.0f) * 0.5f * cell, gy = (v + 1.0f) * 0.5f * cell;
			const int cx = (int)floorf(gx), cy = (int)floorf(gy);
			float best = 0.0f, bestTone = 0.5f;
			for (int oy = -1; oy <= 1; ++oy)
				for (int ox = -1; ox <= 1; ++ox)
				{
					const unsigned int h = hash2(cx + ox, cy + oy, seed + 61);
					const float px = (float)(cx + ox) + 0.15f + 0.7f * (float)(h & 0xFF) / 255.0f;
					const float py = (float)(cy + oy) + 0.15f + 0.7f * (float)((h >> 8) & 0xFF) / 255.0f;
					const float size = 0.22f + 0.30f * (float)((h >> 16) & 0xFF) / 255.0f;		// in cells
					const float fu = px / cell * 2.0f - 1.0f, fv = py / cell * 2.0f - 1.0f;
					const float fq = sqrtf(fu * fu + fv * fv) / RIM_AT;
					const float chance = 0.75f * smooth(2.1f, 1.1f, fq) * smooth(0.9f, 1.2f, fq);	// most near the rim, none at the edge
					if ((float)((h >> 24) & 0xFF) / 255.0f >= chance)
						continue;
					const float dx = gx - px, dy = gy - py;
					const float d = sqrtf(dx * dx + dy * dy) / size;
					const float f = smooth(1.0f, 0.25f, d);
					if (f > best)
					{
						best = f;
						bestTone = (float)((h >> 4) & 0xFF) / 255.0f;
					}
				}
			const float fa = best * 0.85f;
			if (fa > a)
			{
				const float t = clamp((fa - a) / fa, 0.0f, 1.0f);
				for (int k = 0; k < 3; ++k)
					col[k] = mix(col[k], dirt[k] * (0.45f + 0.5f * bestTone), t);
				shade = mix(shade, 1.0f, t);
				a = fa;
			}
		}
		if (variant == SHALLOW)
		{
			// Airburst: keep the local soil visible through a shallow, broken ash rim.
			// Baked once with the other decals. Directional noise is continuous across +/- pi.
			const float grit = fbm(u * 49.0f, v * 49.0f, seed + 261);
			const float fan = fbm(cosf(ang) * 13.0f + r, sinf(ang) * 13.0f - r, seed + 101);
			const float edge = q + (fan - 0.5f) * 0.46f + (grain - 0.5f) * 0.42f;
			const float lip = smooth(0.52f, 1.0f, edge) * smooth(1.54f, 1.0f, edge);
			const float ash = smooth(0.37f, 0.78f, patch * 0.38f + grain * 0.35f + grit * 0.27f);
			const float body = smooth(1.68f, 0.63f, edge);
			const float dust = smooth(1.99f, 0.94f, edge) * smooth(0.48f, 0.75f, fan);
			const float tone = 0.13f + 0.24f * ash + 0.19f * lip + 0.12f * (grit - 0.5f);
			const float coverage = body * (0.68f + 0.22f * (grain - 0.5f)) + lip * 0.15f + dust * 0.26f;
			const float blend = smooth(0.0f, 0.32f, coverage);
			col[0] = mix(col[0], tone, blend);
			col[1] = mix(col[1], tone * (0.94f - 0.08f * lip), blend);
			col[2] = mix(col[2], tone * (0.87f - 0.15f * lip), blend);
			a = a * (1.0f - blend) * 0.58f + coverage;
			shade = mix(1.0f, shade, 0.58f);
		}
		a *= smooth(0.985f, 0.90f, r);		// exactly nothing at the picture's edge
		const float mx = fabsf(u) > fabsf(v) ? fabsf(u) : fabsf(v);
		a *= smooth(0.995f, 0.93f, mx);
		for (int k = 0; k < 3; ++k)
			rgba[k] = clamp(col[k] * shade, 0.0f, 1.0f);
		rgba[3] = clamp(a, 0.0f, 1.0f);
	}
}
