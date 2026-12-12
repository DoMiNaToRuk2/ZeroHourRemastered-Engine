/*
**	0 Hour Remastered: helicopter rotor wash - the pure simulation (no engine types; the offline self-test includes it).
**
**	Drawing only. A helicopter that hovers or lands low blows the air under its rotor outward:
**	  - over ground: puffs of dust start on a ring under the rotor's edge, roll outward along the ground, drift round the
**	    helicopter (the swirl), rise a little, grow and fade in one to two seconds; their colour is the ground's own colour
**	    (the caller passes it), so sand gives sandy dust, dirt brown, concrete grey, snow white;
**	  - over water: rings running outward on the surface, a low ring of fine spray and patches of white water, all made in
**	    the water-wakes pools (W3DRemasterWakesSim.h) so they are drawn and lit exactly like the other splashes.
**	How strong it is depends on the height above the ground / water: full when nearly landed, a faint wisp at normal flying
**	height, nothing higher up. A capped pool: when full, the oldest puff is replaced. Random numbers come from the caller
**	(the game passes GameClientRandom, the self-test its own): never the logic's random numbers.
*/
#pragma once

#include <math.h>
#include <string.h>

#include "W3DDevice/GameClient/W3DRemasterWakesSim.h"

namespace ZHRRotor
{
	inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
	inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

	/// Case-insensitive "does `name` contain `part`".
	inline bool containsNoCase(const char* name, const char* part)
	{
		if (name == nullptr || part == nullptr)
			return false;
		const size_t n = strlen(name), m = strlen(part);
		if (m == 0 || m > n)
			return false;
		for (size_t i = 0; i + m <= n; ++i)
		{
			size_t k = 0;
			for (; k < m; ++k)
			{
				char a = name[i + k], b = part[k];
				if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
				if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
				if (a != b)
					break;
			}
			if (k == m)
				return true;
		}
		return false;
	}

	/// Is an aircraft with this object name a helicopter? (The game's helicopters: Chinook, Comanche, Helix, with every
	/// general's prefix and the film versions; "Helicopter" / "Copter" for map or mod units.) Their rotor blades, wreck
	/// hulls, rockets and the Helix's add-on bunker / tower / gun are separate objects and are not helicopters.
	inline bool isRotorName(const char* name)
	{
		static const char* const yes[] = { "chinook", "comanche", "helix", "helicopter", "copter" };
		static const char* const no[] = { "blades", "rubble", "hull", "missile", "rocket", "bunker", "tower", "cannon", "debris", "crate" };
		bool hit = false;
		for (size_t i = 0; i < sizeof(yes) / sizeof(yes[0]) && !hit; ++i)
			hit = containsNoCase(name, yes[i]);
		if (!hit)
			return false;
		for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); ++i)
			if (containsNoCase(name, no[i]))
				return false;
		return true;
	}

	const float HEIGHT_FULL = 8.0f;		///< at or below this height above the ground / water the wash is at full strength
	const float HEIGHT_NONE = 130.0f;	///< at or above this height there is none (helicopters fly at about 100)

	/// The rotor's radius from the unit's size (bounding-circle radius): Comanche about 12, Chinook / Helix 20 and more.
	inline float rotorRadius(float unitRadius)
	{
		return clampf(unitRadius, 10.0f, 30.0f);
	}

	/// 0..1 from the height above the surface: 1 nearly landed, about 0.45 at half flying height, under 0.1 at flying height.
	inline float strength(float heightAboveSurface)
	{
		if (heightAboveSurface <= HEIGHT_FULL)
			return 1.0f;
		if (heightAboveSurface >= HEIGHT_NONE)
			return 0.0f;
		const float k = (HEIGHT_NONE - heightAboveSurface) / (HEIGHT_NONE - HEIGHT_FULL);
		return powf(k, 1.8f);
	}

	/// The dust ring is wider the higher the helicopter is (the downwash spreads on its way down).
	inline float ringRadius(float rotor, float heightAboveSurface)
	{
		const float h = clampf(heightAboveSurface, 0.0f, HEIGHT_NONE);
		return rotor * (0.95f + 0.75f * h / HEIGHT_NONE);
	}

	struct Puff
	{
		float x, y, z;			///< centre
		float vx, vy, vz;		///< world units / s
		float lift;				///< height of the centre above the ground when born (so the caller can keep it on the slope)
		float age, life;		///< seconds
		float size0, size1;		///< half-size at birth / at the end of its life
		float alpha;			///< peak opacity
		float spin, spinRate;	///< picture rotation (radians, radians / s)
		float rgb[3];			///< the ground's colour where it was raised (unlit, 0..1)
		bool used;
	};

	const int MAX_PUFFS = 1100;

	struct World
	{
		ZHRWakes::Pool<Puff, MAX_PUFFS> puffs;
		int spawnedPuffs = 0, spawnedRings = 0, spawnedDrops = 0, spawnedFoam = 0;	///< totals, for the log / self-test
		void clear() { puffs.clear(); }
	};

	/// Per helicopter: fractions of puffs / drops / foam carried to the next frame, the time to the next water ring.
	struct Emitter
	{
		float dustCarry = 0.0f, dropCarry = 0.0f, foamCarry = 0.0f, ringTimer = 0.0f;
	};

	typedef float (*Rand01)();

	/// Dust puffs per second at strength s for a rotor of that radius.
	inline float dustRate(float s, float rotor)
	{
		return 85.0f * s * (0.6f + 0.4f * rotor / 20.0f);
	}

	/// How much dust the ground gives (0.4..1) from its colour: grass and other green ground gives much less than bare
	/// sand, dirt, rock or snow.
	inline float dustAmount(const float rgb[3])
	{
		const float green = rgb[1] - (rgb[0] > rgb[2] ? rgb[0] : rgb[2]);	// how far green leads the other two
		return 1.0f - 0.6f * clampf(green / 0.06f, 0.0f, 1.0f);
	}

	/// One dust puff's start values; (px, py) = where on the ground it starts (already chosen by the caller, so the caller
	/// can ask the ground's height / colour and skip water there), (ox, oy) = unit vector from the helicopter outward.
	inline void initPuff(Puff& p, float px, float py, float groundZ, float ox, float oy, float rotor, float s, const float rgb[3], Rand01 rnd)
	{
		const float out = (9.0f + 13.0f * rnd()) * (0.45f + 0.55f * s) * (0.7f + 0.3f * rotor / 20.0f);
		const float swirl = out * (0.45f + 0.25f * rnd());	// round the helicopter, always the same way (the rotor's turn)
		p.size0 = rotor * (0.12f + 0.06f * rnd());
		p.size1 = rotor * (0.34f + 0.22f * rnd()) * (0.75f + 0.25f * s);
		p.lift = p.size0 * 0.55f;
		p.x = px; p.y = py; p.z = groundZ + p.lift;
		p.vx = ox * out - oy * swirl; p.vy = oy * out + ox * swirl;
		p.vz = 1.5f + 4.5f * rnd() * s;
		p.age = 0.0f; p.life = 1.1f + 0.9f * rnd();
		p.alpha = (0.10f + 0.21f * s) * (0.75f + 0.25f * rnd()) * dustAmount(rgb);
		p.spin = rnd() * 6.2831853f; p.spinRate = (rnd() - 0.5f) * 1.6f;
		p.rgb[0] = rgb[0]; p.rgb[1] = rgb[1]; p.rgb[2] = rgb[2];
		p.used = true;
	}

	/// How many dust puffs to make this frame (the caller makes them with initPuff). At most 6 a frame per helicopter.
	inline int dustCount(Emitter& e, float s, float rotor, float dt)
	{
		if (!(s > 0.0f) || !(dt > 0.0f))
			return 0;
		e.dustCarry += dustRate(s, rotor) * dt;
		int n = (int)e.dustCarry;
		if (n > 8) n = 8;
		e.dustCarry -= (float)n;
		if (e.dustCarry > 2.0f)
			e.dustCarry = 2.0f;
		return n;
	}

	/// The wash on water under a helicopter at (x, y), strength s, for dt seconds: rings running outward, a low ring of fine
	/// spray, patches of white water. Made in the water-wakes pools. Returns how many things were made.
	inline int emitWater(ZHRWakes::World& w, World& stats, Emitter& e, float x, float y, float waterZ, float rotor, float heightAboveSurface, float s, float dt, Rand01 rnd)
	{
		if (!(s > 0.0f) || !(dt > 0.0f))
			return 0;
		int made = 0;
		const float ring = ringRadius(rotor, heightAboveSurface);
		e.ringTimer -= dt;
		if (e.ringTimer <= 0.0f)
		{
			e.ringTimer = (0.45f + 0.35f * rnd()) / (0.35f + 0.65f * s);
			ZHRWakes::emitRing(w, x, y, waterZ, ring * 0.55f, ring * (1.5f + 0.7f * s), 1.5f + 0.5f * rnd(), 0.22f + 0.48f * s);
			++stats.spawnedRings; ++made;
		}
		e.dropCarry += 90.0f * s * (0.6f + 0.4f * rotor / 20.0f) * dt;
		int drops = (int)e.dropCarry;
		if (drops > 10) drops = 10;
		e.dropCarry -= (float)drops;
		if (e.dropCarry > 2.0f) e.dropCarry = 2.0f;
		for (int i = 0; i < drops; ++i)
		{
			const float a = rnd() * 6.2831853f, ox = cosf(a), oy = sinf(a);
			const float r = ring * (0.80f + 0.35f * rnd());
			ZHRWakes::Drop& d = w.drops.add(); ++w.spawnedDrops; ++stats.spawnedDrops; ++made;
			d.x = x + ox * r; d.y = y + oy * r; d.z = waterZ + 0.4f; d.waterZ = waterZ;
			const float out = (10.0f + 14.0f * rnd()) * (0.5f + 0.5f * s);
			const float swirl = out * 0.5f;
			d.vx = ox * out - oy * swirl; d.vy = oy * out + ox * swirl;
			d.vz = (14.0f + 12.0f * rnd()) * (0.5f + 0.5f * s);	// low: the spray is blown flat along the water (it falls back within half a second)
			d.age = 0.0f; d.life = 0.5f + 0.5f * rnd();
			d.size = (2.0f + 2.2f * rnd()) * (0.8f + 0.2f * rotor / 20.0f);
			d.alpha = 0.35f + 0.40f * s;
			d.used = true;
		}
		e.foamCarry += 26.0f * s * dt;
		int foam = (int)e.foamCarry;
		if (foam > 3) foam = 3;
		e.foamCarry -= (float)foam;
		for (int i = 0; i < foam; ++i)
		{
			const float a = rnd() * 6.2831853f, ox = cosf(a), oy = sinf(a);
			const float r = ring * (0.75f + 0.30f * rnd());
			ZHRWakes::Foam& f = w.foam.add(); ++w.spawnedFoam; ++stats.spawnedFoam; ++made;
			f.x = x + ox * r; f.y = y + oy * r; f.z = waterZ;
			f.ax = -oy; f.ay = ox;	// lying along the ring
			f.vx = ox * 7.0f * s; f.vy = oy * 7.0f * s;
			f.age = 0.0f; f.life = 1.3f + 0.9f * rnd();
			f.size0 = rotor * 0.14f; f.size1 = rotor * 0.34f;
			f.stretch = 1.9f;
			f.alpha = 0.30f + 0.50f * s;
			f.spin = 0.0f;
			f.drag = 0.9f;
			f.used = true;
		}
		return made;
	}

	/// Advance the dust by dt seconds (0 while paused: nothing moves, nothing fades).
	inline void step(World& w, float dt)
	{
		if (!(dt > 0.0f))
			return;
		const float drag = expf(-1.5f * dt);	// the air slows the dust quickly once it is away from the rotor
		for (int i = 0; i < MAX_PUFFS; ++i)
		{
			Puff& p = w.puffs.items[i];
			if (!p.used) continue;
			p.age += dt;
			if (p.age >= p.life) { p.used = false; continue; }
			p.x += p.vx * dt; p.y += p.vy * dt; p.z += p.vz * dt;
			p.lift += p.vz * dt;
			p.vx *= drag; p.vy *= drag;
			p.spin += p.spinRate * dt;
		}
	}

	/// Current half-size of a puff: grows fast, then slowly.
	inline float puffSize(const Puff& p)
	{
		const float k = clampf(p.age / p.life, 0.0f, 1.0f);
		const float e = 1.0f - (1.0f - k) * (1.0f - k);
		return lerpf(p.size0, p.size1, e);
	}

	/// Current opacity of a puff: a quick fade-in (first 15%), then a soft fade-out.
	inline float puffAlpha(const Puff& p)
	{
		if (!(p.life > 0.0f) || p.age >= p.life || p.age < 0.0f)
			return 0.0f;
		const float k = p.age / p.life;
		const float in = k < 0.15f ? k / 0.15f : 1.0f;
		const float out = 1.0f - k;
		return p.alpha * in * out;
	}

	/// The dust's colour: the ground's own colour, made a little lighter and greyer (fine dust is paler than the ground it
	/// comes from), then lit by the map's light. Out 0..1.
	inline void dustColour(const float ground[3], const float ambient[3], const float diffuse[3], float out[3])
	{
		float g[3] = { ground[0], ground[1], ground[2] };
		if (g[0] + g[1] + g[2] < 0.06f)	// no colour known: a neutral sandy grey
		{
			g[0] = 0.50f; g[1] = 0.45f; g[2] = 0.38f;
		}
		const float y = 0.299f * g[0] + 0.587f * g[1] + 0.114f * g[2];
		const float veg = (1.0f - dustAmount(g)) / 0.6f;
		for (int i = 0; i < 3; ++i)
		{
			static const float tan[3] = { 1.08f, 1.0f, 0.88f };	// dry dust is warm grey whatever grows on the ground
			const float warm = lerpf(1.0f, tan[i], clampf((0.9f - y) / 0.4f, 0.0f, 1.0f));	// snow stays white
			float c = lerpf(g[i], y * warm, 0.50f + 0.35f * veg);	// half the ground's own colour (little of it over grass)
			c = c + (1.0f - c) * 0.30f;				// paler than the ground
			const float light = clampf((ambient[i] + diffuse[i] * 0.8f) * 0.9f, 0.0f, 1.15f);
			out[i] = clampf(c * light, 0.0f, 1.0f);
		}
	}
}
