/*
**	0 Hour Remastered: water wakes and splashes - the pure simulation (no engine types; the offline self-test includes it).
**
**	Three capped pools, all client-side and drawing only:
**	  - foam: flat pieces of foam lying on the water (the churned trail at a boat's stern, the two arms of its V-wake that
**	    drift outward, the white water left by a splash); they grow, drift, slow down and fade out over 3-6 seconds;
**	  - rings: flat expanding rings on the water (splashes, units entering / leaving water, gentle ripples round a
**	    floating unit that is standing still);
**	  - drops: spray droplets (bow spray at speed, splash bursts) that fly up, fall back and vanish at the surface.
**	A full pool replaces its oldest entry, so the cost per frame is bounded. Random numbers come from the caller (the game
**	passes GameClientRandom; the self-test passes its own LCG): never the logic's random numbers.
*/
#pragma once

#include <math.h>

namespace ZHRWakes
{
	/// What a unit is doing relative to the water under it.
	enum WaterState { STATE_DRY = 0, STATE_FLOAT = 1, STATE_FORD = 2, STATE_AIR = 3 };

	/// waterDepth = water surface - river bed at the unit; z = the unit's own height.
	inline WaterState classify(bool underwater, float z, float waterZ, float terrainZ)
	{
		if (!underwater)
			return STATE_DRY;
		const float depth = waterZ - terrainZ;
		if (depth < 0.6f)
			return STATE_DRY;					// a wet film: nothing to churn
		if (z > waterZ + 6.0f)
			return STATE_AIR;					// flying / hovering high over the water
		if (z >= waterZ - 2.5f)
			return STATE_FLOAT;					// on the surface: boats, hovercraft, amphibious units, drones skimming
		return STATE_FORD;						// below the surface: driving / wading through on the bed
	}

	struct Foam
	{
		float x, y, z;			///< centre on the surface
		float ax, ay;			///< long axis (unit vector on the water plane)
		float vx, vy;			///< drift (world units / s), slowed by the water
		float age, life;		///< seconds
		float size0, size1;		///< half-width at birth / at the end of its life
		float stretch;			///< half-length = half-width * stretch
		float alpha;			///< peak opacity
		float spin;				///< texture rotation (radians) so neighbours do not repeat
		float drag;				///< how fast the water slows its drift (1/s): churn stops quickly, the V's arms keep spreading
		bool used;
	};

	struct Ring
	{
		float x, y, z;
		float r0, r1;			///< radius at birth / at the end of its life
		float age, life;
		float alpha;
		bool used;
	};

	struct Drop
	{
		float x, y, z;
		float vx, vy, vz;
		float waterZ;			///< the surface it falls back into
		float age, life;
		float size;				///< half-size of the billboard
		float alpha;
		bool used;
	};

	const int MAX_FOAM = 1400;
	const int MAX_RINGS = 160;
	const int MAX_DROPS = 900;

	/// 0 -> 1 -> 0 over a life: a quick fade-in (first 8%), then a soft fade-out.
	inline float fade(float age, float life)
	{
		if (!(life > 0.0f) || age >= life || age < 0.0f)
			return 0.0f;
		const float k = age / life;
		const float in = k < 0.08f ? k / 0.08f : 1.0f;
		const float out = 1.0f - k;
		return in * out * sqrtf(out);
	}

	/// Shore fade: foam on water shallower than ~5 units thins out to nothing where the water ends (the depth fade of
	/// our water's own shore foam band).
	inline float shoreFade(float waterDepth)
	{
		if (!(waterDepth > 0.0f))
			return 0.0f;
		const float k = waterDepth / 5.0f;
		return k >= 1.0f ? 1.0f : k * k * (3.0f - 2.0f * k);
	}

	template <class T, int N>
	struct Pool
	{
		T items[N];
		int next = 0;
		int live = 0;
		Pool() { clear(); }
		void clear() { for (int i = 0; i < N; ++i) items[i].used = false; next = 0; live = 0; }
		/// A free slot, else the oldest (ring order) one is reused.
		T& add()
		{
			for (int tries = 0; tries < N; ++tries)
			{
				T& t = items[next];
				next = (next + 1) % N;
				if (!t.used)
				{
					++live;
					t.used = true;
					return t;
				}
			}
			T& t = items[next];	// all used: take the oldest in ring order
			next = (next + 1) % N;
			t.used = true;
			return t;
		}
		int count() const { int c = 0; for (int i = 0; i < N; ++i) c += items[i].used ? 1 : 0; return c; }
	};

	typedef float (*Rand01)();

	struct World
	{
		Pool<Foam, MAX_FOAM> foam;
		Pool<Ring, MAX_RINGS> rings;
		Pool<Drop, MAX_DROPS> drops;
		int spawnedFoam = 0, spawnedRings = 0, spawnedDrops = 0;	///< totals, for the log / self-test
		void clear() { foam.clear(); rings.clear(); drops.clear(); }
	};

	inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
	inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

	/// Speed (world units / s) at which a unit's wake is at full strength (boats and hovercraft drive at 30-40).
	const float FULL_SPEED = 36.0f;

	/// How far a unit travels between two wake drops (world units): bigger and faster units drop them further apart.
	inline float wakeSpacing(float radius)
	{
		return clampf(radius * 0.45f, 3.0f, 9.0f);
	}

	/// One step of a moving unit's wake, dropped at its stern each wakeSpacing of travel.
	/// (x, y) = unit centre, (hx, hy) = unit heading (unit vector), speed world units / s, radius = the unit's size,
	/// ford = wading on the bed (a smaller, browner-free churn: no V arms, less foam).
	inline void emitWake(World& w, float x, float y, float waterZ, float hx, float hy, float speed, float radius, bool ford, Rand01 rnd)
	{
		const float s = clampf(speed / FULL_SPEED, 0.0f, 1.4f);
		if (s < 0.05f)
			return;
		const float r = clampf(radius, 3.0f, 40.0f);
		const float sx = x - hx * r * 0.85f, sy = y - hy * r * 0.85f;	// the stern
		const float px = -hy, py = hx;									// to the unit's left
		// churned white water right behind the stern: spreads to about the hull's width and more
		{
			Foam& f = w.foam.add(); ++w.spawnedFoam;
			f.x = sx + (rnd() - 0.5f) * r * 0.2f; f.y = sy + (rnd() - 0.5f) * r * 0.2f; f.z = waterZ;
			f.ax = hx; f.ay = hy;
			f.vx = -hx * speed * 0.10f; f.vy = -hy * speed * 0.10f;
			f.age = 0.0f; f.life = (ford ? 2.2f : 3.6f) + 1.6f * s + rnd() * 0.8f;
			f.size0 = r * (ford ? 0.40f : 0.55f); f.size1 = r * (ford ? 0.9f : 1.35f) * (0.7f + 0.5f * s);
			f.stretch = 1.25f + 0.5f * s;
			f.alpha = (ford ? 0.36f : 0.62f) * (0.45f + 0.55f * clampf(s, 0.0f, 1.0f));
			f.spin = rnd() * 6.2831853f;
			f.drag = 1.1f;
			f.used = true;
		}
		if (ford)
			return;
		// the V: two arms that start at the hull's sides and keep spreading outward (a real wake opens at up to ~20 degrees;
		// 14 here keeps it inside the play view)
		for (int side = -1; side <= 1; side += 2)
		{
			Foam& f = w.foam.add(); ++w.spawnedFoam;
			const float off = r * 0.55f;
			f.x = x - hx * r * 0.3f + px * off * side; f.y = y - hy * r * 0.3f + py * off * side; f.z = waterZ;
			const float out = speed * 0.25f;	// tan(14 deg) = 0.25: the arm's opening
			f.vx = px * out * side - hx * speed * 0.05f; f.vy = py * out * side - hy * speed * 0.05f;
			// the arm's own direction: along the V line
			float ax = -hx + px * 0.25f * side, ay = -hy + py * 0.25f * side;
			const float al = sqrtf(ax * ax + ay * ay);
			f.ax = ax / al; f.ay = ay / al;
			f.age = 0.0f; f.life = 3.0f + 2.5f * clampf(s, 0.0f, 1.0f) + rnd() * 0.6f;
			f.size0 = r * 0.16f; f.size1 = r * 0.42f;
			f.stretch = 2.2f;
			f.alpha = 0.50f * clampf(s * 1.2f, 0.0f, 1.0f);
			f.spin = 0.0f;
			f.drag = 0.12f;
			f.used = true;
		}
	}

	/// Bow spray: drops thrown forward-sideways off the bow. Returns how many were made.
	inline int emitBowSpray(World& w, float x, float y, float waterZ, float hx, float hy, float speed, float radius, float dt, float& carry, Rand01 rnd)
	{
		const float s = (speed - 14.0f) / (FULL_SPEED - 14.0f);
		if (s <= 0.0f)
			return 0;
		const float r = clampf(radius, 3.0f, 40.0f);
		carry += dt * (26.0f + 10.0f * r / 10.0f) * clampf(s, 0.0f, 1.3f);	// drops per second
		int made = 0;
		while (carry >= 1.0f && made < 12)
		{
			carry -= 1.0f;
			const float side = rnd() < 0.5f ? -1.0f : 1.0f;
			const float px = -hy * side, py = hx * side;
			Drop& d = w.drops.add(); ++w.spawnedDrops; ++made;
			d.x = x + hx * r * 0.85f + px * r * 0.3f; d.y = y + hy * r * 0.85f + py * r * 0.3f;
			d.z = waterZ + 0.5f; d.waterZ = waterZ;
			const float outward = 6.0f + 10.0f * rnd();
			d.vx = hx * speed * 0.55f + px * outward; d.vy = hy * speed * 0.55f + py * outward;
			d.vz = 9.0f + 12.0f * rnd() * clampf(s, 0.3f, 1.2f);
			d.age = 0.0f; d.life = 0.6f + 0.6f * rnd();
			d.size = 0.9f + 1.1f * rnd() + r * 0.03f;
			d.alpha = 0.55f;
			d.used = true;
		}
		if (carry > 4.0f)
			carry = 4.0f;
		return made;
	}

	/// A ring on the water.
	inline void emitRing(World& w, float x, float y, float waterZ, float r0, float r1, float life, float alpha)
	{
		Ring& g = w.rings.add(); ++w.spawnedRings;
		g.x = x; g.y = y; g.z = waterZ;
		g.r0 = r0; g.r1 = r1;
		g.age = 0.0f; g.life = life;
		g.alpha = alpha;
		g.used = true;
	}

	/// A splash: strength 0.2 (a bullet / small piece) .. 1 (a shell, a unit driving in) .. 3 (an aircraft wreck).
	/// Expanding rings, a burst of drops thrown up and out, a patch of white water.
	inline void emitSplash(World& w, float x, float y, float waterZ, float strength, Rand01 rnd)
	{
		const float k = clampf(strength, 0.1f, 3.0f);
		emitRing(w, x, y, waterZ, 1.0f + 1.5f * k, 10.0f + 16.0f * k, 1.6f + 0.8f * k, 0.55f);
		if (k >= 0.4f)
			emitRing(w, x, y, waterZ, 0.5f, 6.0f + 9.0f * k, 2.4f + 1.0f * k, 0.35f);
		{
			Foam& f = w.foam.add(); ++w.spawnedFoam;
			f.x = x; f.y = y; f.z = waterZ;
			f.ax = 1.0f; f.ay = 0.0f; f.vx = 0.0f; f.vy = 0.0f;
			f.age = 0.0f; f.life = 2.5f + 1.5f * k;
			f.size0 = 1.5f + 2.0f * k; f.size1 = 5.0f + 7.0f * k;
			f.stretch = 1.0f; f.alpha = clampf(0.35f + 0.2f * k, 0.0f, 0.75f);
			f.spin = rnd() * 6.2831853f;
			f.drag = 1.1f;
			f.used = true;
		}
		const int n = (int)(10.0f + 22.0f * k);
		for (int i = 0; i < n; ++i)
		{
			Drop& d = w.drops.add(); ++w.spawnedDrops;
			const float a = rnd() * 6.2831853f;
			const float out = (2.0f + 9.0f * rnd()) * (0.6f + 0.4f * k);
			d.x = x + cosf(a) * 0.6f * k; d.y = y + sinf(a) * 0.6f * k; d.z = waterZ + 0.3f; d.waterZ = waterZ;
			d.vx = cosf(a) * out; d.vy = sinf(a) * out;
			const bool column = i < n / 3;	// a third go nearly straight up: the splash column
			d.vz = column ? (22.0f + 18.0f * rnd()) * sqrtf(k) : (10.0f + 14.0f * rnd()) * sqrtf(k);
			if (column) { d.vx *= 0.25f; d.vy *= 0.25f; }
			d.age = 0.0f; d.life = 0.9f + 0.9f * rnd() * sqrtf(k);
			d.size = (column ? 1.6f : 1.0f) * (0.8f + 0.8f * rnd()) * (0.7f + 0.5f * k);
			d.alpha = 0.6f;
			d.used = true;
		}
	}

	const float GRAVITY = 80.0f;	///< drops fall a little faster than real g in world units: the game's scale is compressed

	/// Advance everything by dt seconds (0 while paused: nothing moves, nothing fades).
	inline void step(World& w, float dt)
	{
		if (!(dt > 0.0f))
			return;
		for (int i = 0; i < MAX_FOAM; ++i)
		{
			Foam& f = w.foam.items[i];
			if (!f.used) continue;
			f.age += dt;
			if (f.age >= f.life) { f.used = false; continue; }
			f.x += f.vx * dt; f.y += f.vy * dt;
			const float drag = expf(-f.drag * dt);	// water slows the drifting foam
			f.vx *= drag; f.vy *= drag;
		}
		for (int i = 0; i < MAX_RINGS; ++i)
		{
			Ring& g = w.rings.items[i];
			if (!g.used) continue;
			g.age += dt;
			if (g.age >= g.life) g.used = false;
		}
		const float air = expf(-0.6f * dt);
		for (int i = 0; i < MAX_DROPS; ++i)
		{
			Drop& d = w.drops.items[i];
			if (!d.used) continue;
			d.age += dt;
			d.vz -= GRAVITY * dt;
			d.vx *= air; d.vy *= air;
			d.x += d.vx * dt; d.y += d.vy * dt; d.z += d.vz * dt;
			if (d.age >= d.life || (d.z < d.waterZ && d.vz < 0.0f)) d.used = false;
		}
	}

	/// Current half-width of a foam piece.
	inline float foamSize(const Foam& f)
	{
		const float k = clampf(f.age / f.life, 0.0f, 1.0f);
		const float e = 1.0f - (1.0f - k) * (1.0f - k);	// grows fast, then slowly
		return lerpf(f.size0, f.size1, e);
	}

	/// Current radius of a ring.
	inline float ringRadius(const Ring& g)
	{
		const float k = clampf(g.age / g.life, 0.0f, 1.0f);
		const float e = 1.0f - (1.0f - k) * (1.0f - k) * (1.0f - k);
		return lerpf(g.r0, g.r1, e);
	}

	/// Splash strength of something hitting the water: from its size (radius) and falling speed (world units / s).
	inline float impactStrength(float radius, float fallSpeed, bool aircraft)
	{
		const float r = clampf(radius, 0.5f, 40.0f);
		float k = 0.15f + r * 0.06f + clampf(fallSpeed, 0.0f, 400.0f) * 0.0025f;
		if (aircraft)
			k = k < 1.6f ? 1.6f : k;
		return clampf(k, 0.15f, 3.0f);
	}

	/// The foam's colour: our water's foam rule (map light, keeping only a third of its tint), as 0..1 rgb.
	inline void foamColour(const float ambient[3], const float diffuse[3], float out[3])
	{
		float c[3];
		for (int i = 0; i < 3; ++i)
			c[i] = clampf((ambient[i] + diffuse[i] * 0.8f) * 0.85f, 0.0f, 1.0f);
		const float y = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
		for (int i = 0; i < 3; ++i)
			out[i] = clampf(lerpf(y, c[i], 0.35f) * 1.05f, 0.0f, 1.0f);
	}
}
