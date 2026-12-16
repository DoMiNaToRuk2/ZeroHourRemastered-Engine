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

// 0 Hour Remastered (nuke clouds, switch RemasterVolumetricClouds): the SHAPE of a nuclear mushroom cloud over its life.
// Plain sums only (no engine types, no random numbers) so the offline self-test can run them. Every look number is here.
//
// A nuke "event" (found from the game's own mushroom particle systems, see W3DRemasterNukeCloud.cpp) is described at age t
// (seconds since the blast) as up to PRIM_COUNT soft volumes - fireball, cap dome, cap rim (rolling torus), stem, ground
// surge ring - plus one light inside (the fireball). The cloud renderer (cloudcore) draws those volumes. Timing is stretched
// to the classic effect's own life so the new cloud lasts exactly as long as the old one.

#pragma once

#include <math.h>

#include "W3DDevice/GameClient/W3DRemasterCloudsMath.h"

namespace ZHRNuke
{
	enum Family { FAMILY_NONE = 0, FAMILY_BIG = 1, FAMILY_SMALL = 2, FAMILY_GLA = 3, FAMILY_COUNT = 4 };
	enum PrimType { PRIM_ELLIPSOID = 0, PRIM_TORUS = 1, PRIM_CAPSULE = 2 };
	enum PrimId { P_FIREBALL = 0, P_CAP = 1, P_RIM = 2, P_STEM = 3, P_SURGE = 4, PRIM_COUNT = 5 };

	struct Prim
	{
		int type;			///< PrimType
		float c[3];			///< centre (capsule: bottom centre)
		float rx, rz;		///< ellipsoid radii (horizontal, vertical); torus: major radius, minor radius; capsule: bottom radius, height
		float squash;		///< torus: vertical scale of the tube (1 = round); capsule: top radius / bottom radius
		float density;		///< 0..1 (0 = do not draw)
		float albedo[3];	///< smoke colour lit by the scene (0..1)
		float emit[3];		///< light the volume gives off itself (HDR, 0.. a few)
		float billow;		///< 0..1 how strongly the surface rolls (noise speed along the roll direction)
	};

	struct Light
	{
		float p[3];			///< position
		float col[3];		///< colour x intensity (HDR)
		float radius;		///< reach
	};

	struct Shape
	{
		Prim prim[PRIM_COUNT];
		Light light;
		float fade;			///< overall 0..1 (already multiplied into every density)
		float scale;		///< profileScale(): billow size and light reach
		float uScale;		///< age -> "Nuclear Missile fireball seconds" (the colour and heat clock)
		float grey;			///< Profile::grey
		int fireOnly;		///< Profile::fireOnly (1: P_FIREBALL = the fireball, P_CAP = the low smoke puff, the rest unused;
							///< 2: P_FIREBALL ball, P_RIM dark collar, P_CAP fiery base smoke, P_STEM fire column, P_SURGE dust ring)
		float heat;			///< FIREBALL_COLLAR: 1 white-hot .. 0 cold smoke (the night colour ramp is chosen from it)
		float pale;			///< FIREBALL_COLLAR: 0..1 how far the smoke has turned light grey (Profile::paleSmoke over time)
		float bounds[3];	///< centre of a box that holds everything
		float extent[3];	///< half sizes of that box
	};

	inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
	inline float smooth(float a, float b, float x) { const float t = clamp01((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
	inline float rise(float t, float tau) { return 1.0f - expf(-t / tau); }
	inline float mixf(float a, float b, float t) { return a + (b - a) * t; }

	/// The classic effect of ONE blast, measured from the game's own particle systems (W3DRemasterNukeCloud.cpp reads each
	/// system's template: lifetime, size growth, drift, emission radius and speed, and its height above the ground). Heights are
	/// above the ground, times are seconds since the blast. The new cloud follows these, so every mushroom source keeps the
	/// size, height, timing and proportions of its own classic effect (Nuke Cannon shell / Nuke Battlemaster death small and
	/// low and short, Nuclear Missile big and long).
	struct Profile
	{
		float fireR, fireZ0, fireZ1, fireT0, fireT1;	///< fireball (MushroomExplosion): outer radius, centre height start / end, start / end
		float capR, capZ0, capZ1, capT0, capT1;			///< cap (MushroomCloudRing): outer radius, height start / end, start / end
		float ringR, ringZ0, ringZ1, ringT0, ringT1;	///< hot rolling ring (MushroomRing)
		float stemR, stemTop, stemT0, stemT1;			///< stem (MushroomStem): outer radius, top, start / end
		float surgeR;									///< ground ring (Shockwave)
		float life;										///< when the last part is gone
		// family look (set by defaultProfile, never measured): side by side with the classic effect (nuke\other boards)
		float fireK;		///< fireball radius / measured fireR (the classic particles are soft: their visible edge is inside fireR)
		float capK;			///< cap width / measured capR (the classic Nuclear Missile cap spreads into a wide smoke mass)
		float surgeK;		///< ground ring strength (0 = none: the small mushrooms have no dust ring)
		float fadeA, fadeB;	///< the cloud fades out from fadeA x life to fadeB x life
		float grey;			///< 0..1 how grey the smoke is (the classic Nuclear Missile smoke is grey, the small ones warm)
		int fireOnly;		///< 1 = no mushroom: one round fireball that climbs a little and cools to dark smoke, plus a faint low
							///< smoke puff (the classic NukeCannon* effect has no visible stem, cap on a stalk or dust ring)
							///< 2 = FIREBALL_COLLAR: a big glowing ball in a dark rolling smoke collar over low fiery base smoke
		// FIREBALL_COLLAR look (fireOnly 2)
		float ballK;		///< ball radius / measured capR (the classic ball's visible size at +3 s)
		float baseK;		///< base smoke radius / ball radius
		float heatTau;		///< heat falls as exp(-t / (heatTau x life)): white-yellow -> orange -> red -> smoke
		float paleSmoke;	///< 0..1: once the fire dies (from about +4 s) the smoke turns light grey and stays longer (the classic
							///< Nuclear Missile's light grey smoke field) instead of cooling to dark brown
	};

	/// The classic numbers of each family (INIZH.big, FX list offsets and delays included), used for any part that is not seen.
	inline void defaultProfile(int family, Profile& p)
	{
		if (family == FAMILY_SMALL)
		{
			// NukeCannon* (Nuke Cannon shell, Nuke Battlemaster / Overlord death, nuke MiG, Helix bomb, carpet bomb, power plant)
			p.fireR = 31.0f; p.fireZ0 = 40.0f; p.fireZ1 = 74.0f; p.fireT0 = 0.2f; p.fireT1 = 6.87f;
			p.capR = 24.0f; p.capZ0 = 45.0f; p.capZ1 = 106.0f; p.capT0 = 2.0f; p.capT1 = 8.17f;
			p.ringR = 30.0f; p.ringZ0 = 35.0f; p.ringZ1 = 65.0f; p.ringT0 = 1.0f; p.ringT1 = 4.83f;
			p.stemR = 20.0f; p.stemTop = 80.0f; p.stemT0 = 0.2f; p.stemT1 = 5.7f;
			p.surgeR = 34.0f; p.life = 8.17f;
			p.fireK = 0.8f; p.capK = 1.0f; p.surgeK = 0.0f; p.fadeA = 0.5f; p.fadeB = 1.0f; p.grey = 0.0f;
			p.fireOnly = 1;
			p.ballK = 1.0f; p.baseK = 1.0f; p.heatTau = 0.3f; p.paleSmoke = 0.0f;
		}
		else if (family == FAMILY_GLA)
		{
			p.fireR = 57.0f; p.fireZ0 = 90.0f; p.fireZ1 = 190.0f; p.fireT0 = 0.2f; p.fireT1 = 18.5f;
			p.capR = 80.0f; p.capZ0 = 105.0f; p.capZ1 = 255.0f; p.capT0 = 2.0f; p.capT1 = 22.33f;
			p.ringR = 45.0f; p.ringZ0 = 50.0f; p.ringZ1 = 170.0f; p.ringT0 = 1.0f; p.ringT1 = 14.8f;
			p.stemR = 40.0f; p.stemTop = 207.0f; p.stemT0 = 2.0f; p.stemT1 = 16.2f;
			p.surgeR = 120.0f; p.life = 22.33f;
			p.fireK = 1.1f; p.capK = 1.0f; p.surgeK = 0.0f; p.fadeA = 0.45f; p.fadeB = 0.95f; p.grey = 0.15f;
			// the classic GLA nuke (user's reference picture, 2026-12-16): a yellow ball in a dark smoke collar over red-orange
			// smoke at the foot, no dust ring
			p.fireOnly = 2;
			p.ballK = 0.9f; p.baseK = 1.4f; p.heatTau = 0.36f; p.paleSmoke = 0.0f;
		}
		else
		{
			// Nuke* (Nuclear Missile)
			p.fireR = 57.0f; p.fireZ0 = 90.0f; p.fireZ1 = 180.0f; p.fireT0 = 0.2f; p.fireT1 = 13.5f;
			p.capR = 88.0f; p.capZ0 = 105.0f; p.capZ1 = 345.0f; p.capT0 = 2.0f; p.capT1 = 22.33f;
			p.ringR = 50.0f; p.ringZ0 = 50.0f; p.ringZ1 = 250.0f; p.ringT0 = 1.0f; p.ringT1 = 14.8f;
			p.stemR = 45.0f; p.stemTop = 280.0f; p.stemT0 = 2.0f; p.stemT1 = 16.2f;
			p.surgeR = 150.0f; p.life = 22.33f;
			p.fireK = 1.3f; p.capK = 1.35f; p.surgeK = 1.0f; p.fadeA = 0.45f; p.fadeB = 0.95f; p.grey = 0.6f;
			// the GLA nuke's look at the Nuclear Missile's own size: a bigger, whiter ball and the wide grey ground smoke
			p.fireOnly = 2;
			p.ballK = 0.95f; p.baseK = 1.3f; p.heatTau = 0.45f;
			// user (2026-12-16): the late smoke is light grey like the classic missile's, not brown-black
			p.paleSmoke = 1.0f;
		}
	}

	/// Keeps a measured profile sane (odd mod data) and works out its life. Safe to call again after more parts are seen.
	inline void finishProfile(Profile& p)
	{
		p.capR = p.capR < 10.0f ? 10.0f : (p.capR > 160.0f ? 160.0f : p.capR);
		if (p.fireR < 8.0f) p.fireR = 8.0f;
		if (p.fireR > p.capR * 1.3f + 20.0f) p.fireR = p.capR * 1.3f + 20.0f;
		// the RTS camera sits only ~300-760 units up: a taller cap reaches the camera and is seen as a flat grey ceiling (nk5p)
		if (p.capZ1 > 280.0f) p.capZ1 = 280.0f;
		if (p.capZ1 < p.capZ0 + 10.0f) p.capZ1 = p.capZ0 + 10.0f;
		if (p.fireZ1 > p.capZ1) p.fireZ1 = p.capZ1;
		if (p.stemTop > p.capZ1) p.stemTop = p.capZ1;
		if (p.stemR < p.capR * 0.15f) p.stemR = p.capR * 0.15f;
		if (p.stemR > p.capR * 0.6f) p.stemR = p.capR * 0.6f;
		if (p.surgeR < p.capR * 0.9f) p.surgeR = p.capR * 0.9f;
		if (p.surgeR > p.capR * 2.5f) p.surgeR = p.capR * 2.5f;
		if (p.capT1 < p.capT0 + 1.0f) p.capT1 = p.capT0 + 1.0f;
		if (p.fireT1 < p.fireT0 + 1.0f) p.fireT1 = p.fireT0 + 1.0f;
		if (p.stemT1 < p.stemT0 + 1.0f) p.stemT1 = p.stemT0 + 1.0f;
		float life = p.capT1;
		if (p.fireT1 > life) life = p.fireT1;
		if (p.stemT1 > life) life = p.stemT1;
		p.life = life < 3.0f ? 3.0f : (life > 30.0f ? 30.0f : life);
	}

	/// The size of the billows and the light for a cloud of this profile (1 = the Nuclear Missile).
	inline float profileScale(const Profile& p) { return powf(p.capR / 88.0f, 0.75f); }

	/// Blackbody-ish heat colour, h 1 = white-hot .. 0 = dark red (multiply by an intensity).
	inline void heatColour(float h, float out[3])
	{
		h = clamp01(h);
		out[0] = 1.0f;
		out[1] = clamp01(0.18f + 0.95f * h * h + 0.15f * h);
		out[2] = clamp01(-0.15f + 1.05f * h * h * h);
	}

	/// The fire colour used at night, h 1 = white-hot .. 0 = deep red-orange. Green never drops below ~0.34 of red and blue stays
	/// at 0 until white-hot: a pure red glow on top of the blue-grey moonlit smoke read as salmon pink (r17_1 night pictures).
	inline void heatColourNight(float h, float out[3])
	{
		h = clamp01(h);
		out[0] = 1.0f;
		out[1] = clamp01(0.34f + 0.26f * h + 0.36f * h * h);
		out[2] = clamp01(-0.30f + 1.15f * h * h * h);
	}

	/// How much "night" the scene light is, 0 (day) .. 1 (night), from the map's terrain diffuse light (0..1 per channel) and
	/// whether the map is set to night. A day map (diffuse brightness >= 0.55) always gives exactly 0, so the day look is unchanged.
	inline float nightAmount(float diffuseR, float diffuseG, float diffuseB, bool nightMap)
	{
		if (nightMap)
			return 1.0f;
		const float lum = 0.3f * diffuseR + 0.59f * diffuseG + 0.11f * diffuseB;
		return 1.0f - smooth(0.25f, 0.55f, lum);
	}

	/// A box that holds every primitive (for culling / the volume's bounds).
	inline void finishBounds(Shape& s)
	{
		float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
		for (int i = 0; i < PRIM_COUNT; ++i)
		{
			const Prim& p = s.prim[i];
			float r, zlo, zhi;
			if (p.type == PRIM_ELLIPSOID) { r = p.rx; zlo = p.c[2] - p.rz; zhi = p.c[2] + p.rz; }
			else if (p.type == PRIM_TORUS) { r = p.rx + p.rz; zlo = p.c[2] - p.rz * p.squash; zhi = p.c[2] + p.rz * p.squash; }
			else { r = p.rx; zlo = p.c[2]; zhi = p.c[2] + p.rz; }
			const float pad = r * 0.15f;	// the noise pushes the surface out a little
			if (p.c[0] - r - pad < lo[0]) lo[0] = p.c[0] - r - pad;
			if (p.c[1] - r - pad < lo[1]) lo[1] = p.c[1] - r - pad;
			if (zlo - pad < lo[2]) lo[2] = zlo - pad;
			if (p.c[0] + r + pad > hi[0]) hi[0] = p.c[0] + r + pad;
			if (p.c[1] + r + pad > hi[1]) hi[1] = p.c[1] + r + pad;
			if (zhi + pad > hi[2]) hi[2] = zhi + pad;
		}
		for (int k = 0; k < 3; ++k)
		{
			s.bounds[k] = 0.5f * (lo[k] + hi[k]);
			s.extent[k] = 0.5f * (hi[k] - lo[k]);
		}
	}

	/// The small family (NukeCannon*): the classic effect is a round glowing fireball that starts about 40 up, climbs about 45,
	/// turns orange-red then dark and is gone by about 8 s, with a faint low smoke puff under it. No stem, no cap, no dust ring.
	/// P_FIREBALL = the fireball, P_CAP = the low smoke puff; everything else is off.
	inline void fireOnlyShape(const Profile& P, float t, float x, float y, float groundZ, Shape& s)
	{
		const float life = P.life;
		const float tl = t / life;
		for (int i = 0; i < PRIM_COUNT; ++i)
		{
			Prim& p = s.prim[i];
			p.type = PRIM_ELLIPSOID;
			p.c[0] = x; p.c[1] = y; p.c[2] = groundZ;
			p.rx = p.rz = 1.0f;
			p.squash = 1.0f;
			p.density = 0.0f;
			p.albedo[0] = p.albedo[1] = p.albedo[2] = 0.0f;
			p.emit[0] = p.emit[1] = p.emit[2] = 0.0f;
			p.billow = 0.0f;
		}
		// heat 1 (white-yellow) at the blast, yellow-orange at 2 s, orange-red at 4 s, dark from about 5 s (classic timing)
		const float heat = clamp01(1.0f - 1.6f * tl);
		float hc[3];
		heatColour(heat, hc);
		const float E = 5.0f * expf(-tl / 0.06f) + 2.4f * (1.0f - smooth(0.3f, 0.72f, tl));
		const float cool = smooth(0.25f, 0.7f, tl);

		Prim& fb = s.prim[P_FIREBALL];
		const float R = P.fireK * P.fireR;
		// fast bloom to full size in about a second, then the smoke keeps swelling a little
		const float fbR = R * (0.35f + 0.65f * rise(t, 0.35f)) * (1.0f + 0.12f * smooth(0.3f, 1.0f, tl));
		// the classic ball's soft particles reach well below its centre: drawn a third of a radius lower, it sits on the
		// ground like the classic one, then climbs steadily about 45 up
		const float z0 = P.fireZ0 - 0.35f * R;
		const float z1 = z0 + 45.0f * (R / 25.0f > 1.4f ? 1.4f : R / 25.0f);
		float fbZ = groundZ + mixf(z0, z1, tl);
		if (fbZ < groundZ + fbR * 0.75f) fbZ = groundZ + fbR * 0.75f;
		fb.c[2] = fbZ;
		fb.rx = fbR; fb.rz = fbR * mixf(1.0f, 0.88f, cool);
		fb.density = s.fade;
		fb.albedo[0] = mixf(0.72f, 0.34f, cool); fb.albedo[1] = mixf(0.56f, 0.32f, cool); fb.albedo[2] = mixf(0.42f, 0.31f, cool);
		fb.emit[0] = hc[0] * E; fb.emit[1] = hc[1] * E; fb.emit[2] = hc[2] * E;
		fb.billow = mixf(1.0f, 0.5f, cool);

		// the faint low smoke puff the classic leaves at the foot, lit warm by the fire above while it burns
		Prim& sm = s.prim[P_CAP];
		const float smR = R * (0.7f + 0.5f * rise(t, 1.5f));
		sm.c[2] = groundZ + smR * 0.2f;
		sm.rx = smR; sm.rz = smR * 0.36f;
		sm.density = s.fade * smooth(0.8f, 2.2f, t) * 0.45f;
		sm.albedo[0] = mixf(0.55f, 0.30f, cool); sm.albedo[1] = mixf(0.40f, 0.26f, cool); sm.albedo[2] = mixf(0.30f, 0.23f, cool);
		const float smE = 0.25f * E;
		sm.emit[0] = hc[0] * smE; sm.emit[1] = hc[1] * smE; sm.emit[2] = hc[2] * smE;
		sm.billow = 0.6f;

		s.light.p[0] = x; s.light.p[1] = y; s.light.p[2] = fbZ;
		const float g = (3.0f * expf(-tl / 0.08f) + 1.0f * (1.0f - smooth(0.3f, 0.7f, tl))) * s.fade;
		s.light.col[0] = hc[0] * g; s.light.col[1] = hc[1] * g; s.light.col[2] = hc[2] * g;
		s.light.radius = fbR * 3.0f;
	}

	inline void clearPrims(float x, float y, float groundZ, Shape& s)
	{
		for (int i = 0; i < PRIM_COUNT; ++i)
		{
			Prim& p = s.prim[i];
			p.type = PRIM_ELLIPSOID;
			p.c[0] = x; p.c[1] = y; p.c[2] = groundZ;
			p.rx = p.rz = 1.0f;
			p.squash = 1.0f;
			p.density = 0.0f;
			p.albedo[0] = p.albedo[1] = p.albedo[2] = 0.0f;
			p.emit[0] = p.emit[1] = p.emit[2] = 0.0f;
			p.billow = 0.0f;
		}
	}

	inline void setEmit(Prim& p, const float hc[3], float e) { p.emit[0] = hc[0] * e; p.emit[1] = hc[1] * e; p.emit[2] = hc[2] * e; }
	inline void setAlbedo(Prim& p, float r, float g, float b) { p.albedo[0] = r; p.albedo[1] = g; p.albedo[2] = b; }

	/// FIREBALL_COLLAR (the big family, Nuke* and NukeGLA*): the classic GLA nuke's look at each effect's own size, height and
	/// timing. A big ball lit from inside climbs from the classic fireball height towards the classic cap height and cools from
	/// white-yellow through orange and red to dark smoke; a dark smoke collar rolls outward round its lower half; fiery smoke
	/// billows low round the foot; a short wide fire column joins them once the ball has lifted off; the Nuclear Missile also
	/// throws a wide grey dust ring along the ground. No thin mushroom stem.
	inline void fireballCollarShape(const Profile& P, float t, float x, float y, float groundZ, Shape& s)
	{
		clearPrims(x, y, groundZ, s);
		const float life = P.life;
		const float tl = t / life;
		const float h = expf(-t / (P.heatTau * life));
		s.heat = h;
		float hc[3], hcBase[3], hcCol[3];
		heatColour(h, hc);
		heatColour(h * 0.58f, hcBase);
		// the hot updraft stays yellow-orange longer than the ball (never white), like the classic GLA nuke's yellow column
		const float hk = sqrtf(h);
		heatColour(hk > 0.8f ? 0.8f : hk, hcCol);
		const float flash = expf(-t / 0.5f);
		const float E = 6.0f * flash + 3.4f * powf(h, 1.8f);
		const float Ef = E - 6.0f * flash;
		const float cool = smooth(0.3f, 0.85f, 1.0f - h);
		// the Nuclear Missile's smoke turns light grey once the fire dies (0 at +3 s, all grey by about +7 s) and the ball's
		// glow fades into it from about +4.5 s to +11 s (the classic still shows a hot core at +6 s)
		const float L = P.paleSmoke;
		const float pg = L * smooth(0.16f * life, 0.31f * life, t);
		const float pb = L * smooth(0.2f * life, 0.5f * life, t);
		s.pale = pg;
		const float paleA[3] = { 0.74f, 0.73f, 0.71f };

		// the ball: full size in about a second, then it swells a little as it climbs
		const float R0 = P.ballK * P.capR;
		const float Rb = R0 * (0.3f + 0.7f * rise(t, 0.45f)) * (1.0f + 0.18f * smooth(0.0f, 1.0f, tl));
		// the RTS camera sits ~450 up: the ball's top stays below ~310 (higher reads as a flat ceiling)
		float zTop = 0.85f * P.capZ1;
		if (zTop > 310.0f - 1.18f * R0) zTop = 310.0f - 1.18f * R0;
		if (zTop < P.fireZ0) zTop = P.fireZ0;
		const float tau = clamp01(t / (0.85f * life));
		float zb = groundZ + P.fireZ0 + (zTop - P.fireZ0) * (1.0f - powf(1.0f - tau, 1.6f));
		if (zb < groundZ + 0.75f * Rb) zb = groundZ + 0.75f * Rb;
		Prim& fb = s.prim[P_FIREBALL];
		fb.c[2] = zb;
		fb.rx = Rb; fb.rz = Rb * mixf(0.96f, 0.84f, cool);
		fb.density = s.fade;
		setAlbedo(fb, mixf(0.76f, mixf(0.24f, paleA[0], L), cool), mixf(0.60f, mixf(0.22f, paleA[1], L), cool), mixf(0.45f, mixf(0.20f, paleA[2], L), cool));
		setEmit(fb, hc, E * (1.0f - 0.9f * pb));
		fb.billow = mixf(1.0f, 0.5f, cool);

		// the dark collar round the ball's lower half, rolling outward
		Prim& co = s.prim[P_RIM];
		co.type = PRIM_TORUS;
		co.rx = Rb * (0.74f + 0.2f * rise(t, 4.0f));
		co.rz = Rb * (0.38f + 0.06f * rise(t, 4.0f));
		co.squash = 0.8f;
		co.c[2] = zb - 0.32f * Rb;
		co.density = s.fade * smooth(0.3f, 1.6f, t);
		setAlbedo(co, mixf(mixf(0.13f, 0.2f, cool), paleA[0], pg), mixf(mixf(0.12f, 0.19f, cool), paleA[1], pg), mixf(mixf(0.11f, 0.18f, cool), paleA[2], pg));
		setEmit(co, hcBase, 0.05f * E * (1.0f - pg));
		co.billow = 0.8f;

		// the fiery smoke billowing low round the foot (red-orange while the fire burns, then dust; the missile's greys more)
		Prim& ba = s.prim[P_CAP];
		const float Rs = P.baseK * R0 * (0.5f + 0.5f * rise(t, 1.2f)) * (1.0f + 0.15f * smooth(0.0f, 1.0f, tl));
		ba.rx = Rs; ba.rz = Rs * 0.27f;
		ba.c[2] = groundZ + ba.rz * 0.8f;
		ba.density = s.fade * smooth(0.15f, 1.0f, t) * (1.0f - smooth(mixf(0.3f, 0.5f, L) * life, mixf(0.7f, 0.95f, L) * life, t));
		const float dg = P.grey * cool;
		setAlbedo(ba, mixf(mixf(mixf(0.66f, 0.46f, cool), 0.50f, dg), paleA[0], pg), mixf(mixf(mixf(0.47f, 0.40f, cool), 0.48f, dg), paleA[1], pg),
			mixf(mixf(mixf(0.33f, 0.35f, cool), 0.45f, dg), paleA[2], pg));
		setEmit(ba, hcBase, (0.6f * Ef + 1.5f * flash) * (1.0f - 0.9f * pg));
		ba.billow = 0.9f;

		// a short wide fire column under the ball once it has lifted clear of the base smoke
		Prim& fc = s.prim[P_STEM];
		fc.type = PRIM_CAPSULE;
		const float colTop = zb - 0.55f * Rb - groundZ;
		const float baseTop = 2.0f * ba.rz;
		fc.rx = Rb * 0.48f;
		fc.rz = colTop > 1.0f ? colTop : 1.0f;
		fc.squash = 1.25f;
		fc.density = s.fade * smooth(baseTop * 0.8f, baseTop + 0.5f * Rb, colTop) * smooth(0.2f, 0.4f, h) * 0.8f;
		setAlbedo(fc, mixf(0.62f, paleA[0], pg), mixf(0.46f, paleA[1], pg), mixf(0.30f, paleA[2], pg));
		setEmit(fc, hcCol, 1.3f * hk * (1.0f - flash) * (1.0f - 0.8f * pg));
		fc.billow = 1.0f;

		// the wide grey dust ring the classic Nuclear Missile throws along the ground
		Prim& su = s.prim[P_SURGE];
		su.type = PRIM_TORUS;
		su.rx = P.surgeR * 0.55f * (0.35f + 0.65f * rise(t, 1.6f));
		su.rz = P.surgeR * 0.3f * (0.6f + 0.4f * rise(t, 3.0f));
		su.squash = 0.5f;
		su.c[2] = groundZ + su.rz * su.squash * 0.8f;
		su.density = s.fade * P.surgeK * smooth(0.1f, 0.7f, t) * (1.0f - smooth(mixf(0.45f, 0.55f, L) * life, mixf(0.85f, 0.95f, L) * life, t)) * 0.75f;
		setAlbedo(su, mixf(mixf(0.64f, 0.62f, P.grey), paleA[0], pg), mixf(mixf(0.55f, 0.60f, P.grey), paleA[1], pg), mixf(mixf(0.45f, 0.57f, P.grey), paleA[2], pg));
		setEmit(su, hcBase, (0.12f * Ef + 0.8f * flash) * (1.0f - pg));
		su.billow = 0.7f;

		s.light.p[0] = x; s.light.p[1] = y; s.light.p[2] = zb;
		const float g = (4.0f * flash + 2.2f * powf(h, 1.5f)) * s.fade * (1.0f - 0.85f * pb);
		s.light.col[0] = hc[0] * g; s.light.col[1] = hc[1] * g; s.light.col[2] = hc[2] * g;
		s.light.radius = Rb * 2.5f;
	}

	/// The shape at age t seconds, following the classic effect P of this blast; groundZ = ground height under the blast;
	/// windX / windY = how far the wind has carried something at cap height by now (units). Returns false once the cloud is gone.
	inline bool shapeAt(const Profile& P, float t, float x, float y, float groundZ, float windX, float windY, Shape& s)
	{
		const float life = P.life;
		if (t < 0.0f || life <= 0.0f || t >= life)
			return false;
		const float S = profileScale(P);
		s.scale = S;
		// colour and heat run on the fireball's own clock, slower than the old look: the classic fireball stays yellow-orange
		// for most of its life
		const float fireDur = P.fireT1 - P.fireT0;
		s.uScale = 0.6f * 13.3f / fireDur;
		const float u = t * s.uScale;

		// overall fade: in over 0.15 s, out over the second half of the classic life (the classic particles fade the same way)
		s.fade = smooth(0.0f, 0.15f, t) * (1.0f - smooth(P.fadeA * life, P.fadeB * life, t));
		s.grey = P.grey;
		s.fireOnly = P.fireOnly;
		s.heat = 0.0f;
		s.pale = 0.0f;
		if (P.fireOnly == 2)
		{
			fireballCollarShape(P, t, x, y, groundZ, s);
			finishBounds(s);
			return true;
		}
		if (P.fireOnly)
		{
			fireOnlyShape(P, t, x, y, groundZ, s);
			finishBounds(s);
			return true;
		}

		const float heat = expf(-u / 2.6f);
		const float glow = 7.0f * expf(-u / 1.5f) + 0.5f * expf(-u / 3.5f) + 0.6f * expf(-u / 5.0f);
		const float wk = 1.0f;
		const float cx = x + windX * wk, cy = y + windY * wk;

		const float cool = smooth(1.0f, 8.0f, u);
		const float capAlb[3] = { mixf(0.70f, 0.40f, cool), mixf(0.55f, 0.36f, cool), mixf(0.40f, 0.33f, cool) };
		const float dustAlb[3] = { mixf(0.64f, 0.46f, cool), mixf(0.52f, 0.40f, cool), mixf(0.39f, 0.34f, cool) };
		float hc[3];
		heatColour(heat, hc);

		// fireball: the classic MushroomExplosion, a glowing ball at its own height that drifts up and fades out over its life
		Prim& fb = s.prim[P_FIREBALL];
		fb.type = PRIM_ELLIPSOID;
		const float tf = t - P.fireT0;
		const float tauF = clamp01(tf / fireDur);
		const float fbR = P.fireK * P.fireR * (0.3f + 0.7f * rise(tf > 0.0f ? tf : 0.0f, 0.3f + 0.03f * fireDur));
		float fbZ = groundZ + mixf(P.fireZ0, P.fireZ1, 1.0f - (1.0f - tauF) * (1.0f - tauF));
		if (fbZ < groundZ + fbR * 0.7f) fbZ = groundZ + fbR * 0.7f;
		fb.c[0] = mixf(x, cx, 0.5f); fb.c[1] = mixf(y, cy, 0.5f); fb.c[2] = fbZ;
		fb.rx = fbR; fb.rz = fbR * mixf(1.0f, 0.8f, tauF);
		fb.squash = 1.0f;
		fb.density = s.fade * (1.0f - smooth(0.45f, 0.95f, tauF));
		fb.albedo[0] = capAlb[0]; fb.albedo[1] = capAlb[1]; fb.albedo[2] = capAlb[2];
		const float fbE = 5.0f * expf(-u / 1.4f) + 0.6f * heat + 1.2f * expf(-u / 4.5f);
		fb.emit[0] = hc[0] * fbE; fb.emit[1] = hc[1] * fbE; fb.emit[2] = hc[2] * fbE;
		fb.billow = 1.0f;

		// cap: the classic MushroomCloudRing. Before it starts it hides inside the fireball (the renderer always draws a cap),
		// then it grows to the classic radius and climbs from its start height towards the classic top
		const float tauC = clamp01((t - P.capT0) / (P.capT1 - P.capT0));
		const float b = smooth(P.capT0 - 0.6f, P.capT0 + 0.15f * (P.capT1 - P.capT0), t);
		const float zc = groundZ + P.capZ0 + (P.capZ1 - P.capZ0) * 0.85f * (1.0f - powf(1.0f - tauC, 1.5f));
		const float capR = mixf(fbR * 0.55f, P.capK * P.capR * (0.6f + 0.4f * rise(tauC, 0.3f)), b);
		const float capZ = mixf(fbZ, zc, b);
		Prim& cap = s.prim[P_CAP];
		cap.type = PRIM_ELLIPSOID;
		cap.c[0] = cx; cap.c[1] = cy; cap.c[2] = capZ;
		cap.rx = capR; cap.rz = capR * mixf(0.56f, 0.46f, cool);
		cap.squash = 1.0f;
		cap.density = s.fade * smooth(0.1f, 0.6f, t);
		cap.albedo[0] = capAlb[0]; cap.albedo[1] = capAlb[1]; cap.albedo[2] = capAlb[2];
		const float capE = 1.6f * heat * heat;
		cap.emit[0] = hc[0] * capE; cap.emit[1] = hc[1] * capE; cap.emit[2] = hc[2] * capE;
		cap.billow = mixf(1.0f, 0.35f, cool);

		// cap rim: the rolling doughnut under the dome (the renderer draws its own from the cap; kept for the offline preview)
		Prim& rim = s.prim[P_RIM];
		rim.type = PRIM_TORUS;
		rim.c[0] = cx; rim.c[1] = cy; rim.c[2] = capZ - capR * 0.18f;
		rim.rx = capR * 0.72f; rim.rz = capR * 0.38f;
		rim.squash = 0.8f;
		rim.density = s.fade * smooth(P.ringT0, P.ringT0 + 1.0f, t);
		rim.albedo[0] = capAlb[0] * 0.95f; rim.albedo[1] = capAlb[1] * 0.95f; rim.albedo[2] = capAlb[2] * 0.95f;
		const float rimE = 1.1f * heat * heat;
		rim.emit[0] = hc[0] * rimE; rim.emit[1] = hc[1] * rimE; rim.emit[2] = hc[2] * rimE;
		rim.billow = mixf(1.0f, 0.4f, cool);

		// stem: the classic MushroomStem's width; it thins away once the classic stem is gone
		Prim& st = s.prim[P_STEM];
		st.type = PRIM_CAPSULE;
		st.c[0] = mixf(x, cx, 0.25f); st.c[1] = mixf(y, cy, 0.25f); st.c[2] = groundZ;
		const float stemTop = capZ - capR * 0.30f - groundZ;
		// the classic stem is gone at stemT1: the new one thins over the last 40% of its life (it lingered at +15 s), but never
		// below a third (the renderer always draws a stem with the cap's density, and a hairline one glowed like a beam)
		st.rx = P.stemR * 0.8f * smooth(P.stemT0, P.stemT0 + 1.2f, t) * (1.0f - 0.65f * smooth(P.stemT0 + 0.6f * (P.stemT1 - P.stemT0), P.stemT1, t));
		st.rz = stemTop > 1.0f ? stemTop : 1.0f;
		st.squash = 0.62f;
		st.density = s.fade * smooth(P.stemT0, P.stemT0 + 1.2f, t) * 0.8f;
		st.albedo[0] = dustAlb[0]; st.albedo[1] = dustAlb[1]; st.albedo[2] = dustAlb[2];
		const float stE = 0.6f * heat * heat;
		st.emit[0] = hc[0] * stE; st.emit[1] = hc[1] * stE; st.emit[2] = hc[2] * stE;
		st.billow = 0.6f;

		// ground ring: the classic shock wave ring's size
		Prim& su = s.prim[P_SURGE];
		su.type = PRIM_TORUS;
		const float surgeR = P.surgeR * (P.capK > 1.0f ? 0.65f : 0.45f + 0.4f * rise(t, 0.12f * life));
		const float tube = P.surgeR * (0.18f + 0.1f * rise(t, 0.15f * life));
		su.c[0] = mixf(x, cx, 0.12f); su.c[1] = mixf(y, cy, 0.12f); su.c[2] = groundZ + tube * 0.45f;
		su.rx = surgeR; su.rz = tube;
		su.squash = 0.45f;
		su.density = s.fade * smooth(0.1f, 0.5f, t) * (1.0f - smooth(0.25f * life, 0.6f * life, t)) * 0.5f * P.surgeK;
		su.albedo[0] = dustAlb[0]; su.albedo[1] = dustAlb[1]; su.albedo[2] = dustAlb[2];
		su.emit[0] = su.emit[1] = su.emit[2] = 0.0f;
		su.billow = 0.8f;

		// the light inside: at the fireball, moving into the cap once it has formed
		s.light.p[0] = fb.c[0]; s.light.p[1] = fb.c[1]; s.light.p[2] = mixf(fb.c[2], capZ, b * 0.6f);
		const float g = glow * s.fade;
		s.light.col[0] = hc[0] * g; s.light.col[1] = hc[1] * g; s.light.col[2] = hc[2] * g;
		s.light.radius = S * 120.0f + capR * 1.3f;

		finishBounds(s);
		return true;
	}

	/// Signed "inside-ness" of a point for one primitive: > 0 inside (1 at the core), <= 0 outside. Used by the offline preview
	/// (and by a renderer that wants an analytic shape under its noise).
	inline float primField(const Prim& p, float px, float py, float pz)
	{
		const float dx = px - p.c[0], dy = py - p.c[1], dz = pz - p.c[2];
		if (p.type == PRIM_ELLIPSOID)
		{
			const float q = sqrtf((dx * dx + dy * dy) / (p.rx * p.rx) + (dz * dz) / (p.rz * p.rz));
			return 1.0f - q;
		}
		if (p.type == PRIM_TORUS)
		{
			const float rr = sqrtf(dx * dx + dy * dy) - p.rx;
			const float zz = dz / (p.squash > 0.05f ? p.squash : 0.05f);
			return 1.0f - sqrtf(rr * rr + zz * zz) / p.rz;
		}
		// capsule: radius goes from rx at the bottom to rx*squash at the top, waist pinched a little at 60%
		if (dz < 0.0f || dz > p.rz)
			return -1.0f;
		const float h = dz / p.rz;
		const float r = p.rx * mixf(1.0f, p.squash, h) * (1.0f - 0.18f * expf(-((h - 0.6f) * (h - 0.6f)) / 0.04f)) * (1.0f + 0.5f * expf(-h / 0.06f));
		return 1.0f - sqrtf(dx * dx + dy * dy) / r;
	}

	inline float cap4(float v) { return v < 0.0f ? 0.0f : (v > 4.0f ? 4.0f : v); }
	inline float cap64(float v) { return v < 0.0f ? 0.0f : (v > 64.0f ? 64.0f : v); }

	/// The shape as clouds for the shared cloud renderer (W3DRemasterClouds_Add, immediate mode): [0] the mushroom (stem, cap,
	/// ground ring), [1] the fireball (a glowing ball); FIREBALL_COLLAR: up to PRIM_COUNT. Returns how many to draw;
	/// groundZ = the ground under the blast.
	/// night = nightAmount() of the scene: 0 = the day look exactly; at night the fire glows deep orange / red from the core
	/// (tighter glow, no blue in it) and the smoke is darker, so it cools to dark grey and never reads salmon pink.
	/// sunRGB / ambRGB = the map's terrain diffuse / ambient light: pale smoke takes out their tint so it stays neutral grey
	/// under a warm desert sun, as the classic unlit smoke sprites do.
	inline int toClouds(const Shape& s, float t, float life, float x, float y, float groundZ, float seed, W3DRemasterCloudDesc out[PRIM_COUNT], float night = 0.0f,
		const float* sunRGB = nullptr, const float* ambRGB = nullptr)
	{
		const float S = s.scale;
		const float u = t * s.uScale;
		int n = 0;
		night = clamp01(night);
		// Preserve a short incandescent flash. Let red embers persist inside a cooling smoke shell.
        const float flash = expf(-u * 3.6f);
        const float hot = expf(-u * 1.22f);
        const float hue[3] = { 1.0f, 0.22f + 0.55f * hot + 0.23f * flash, 0.02f + 0.12f * hot + 0.66f * flash };
        const float cooling = smooth(3.4f, 9.8f, u);
        const float coals = expf(-u / 3.7f) * (1.f - smooth(6.f,12.f,u)) * (1.0f - 0.5f * s.grey);
        const float shell[3] = { mixf(.92f,1.f,cooling), mixf(.72f,1.f,cooling), mixf(.58f,1.f,cooling) };	// warm tan, not red: the classic smoke is grey
        const float smokeDark = mixf(1.0f, 0.62f, night);	// moonlit smoke: darker, so the end is dark grey
		// moonlight is blue: a red glow on blue-lit smoke reads mauve / pink, so at night the smoke is warmed a little (less blue)
		// while the fire is still alive - it then lights a neutral grey, and the glow on it reads orange
		const float warm = night * (1.0f - smooth(8.0f, 16.0f, u));
		const float tint[3] = { smokeDark * mixf(1.0f, 1.06f, warm), smokeDark, smokeDark * mixf(1.0f, 0.72f, warm) };
		if (s.fireOnly == 2)
		{
			// ball, collar, base smoke, fire column, dust ring; at night the fire takes the deep orange ramp
			float hn[3], hd[3];
			heatColourNight(s.heat, hn);
			heatColour(s.heat, hd);
			static const int order[PRIM_COUNT] = { P_FIREBALL, P_RIM, P_CAP, P_STEM, P_SURGE };
			float sunN[3] = { 1.0f, 1.0f, 1.0f }, ambN[3] = { 1.0f, 1.0f, 1.0f };
			for (int pass = 0; pass < 2; ++pass)
			{
				const float* c = pass == 0 ? sunRGB : ambRGB;
				float* o = pass == 0 ? sunN : ambN;
				if (c == nullptr || s.pale <= 0.0f)
					continue;
				const float lum = 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
				for (int k = 0; k < 3; ++k)
				{
					const float r = c[k] > 0.02f ? lum / c[k] : 1.6f;
					// the shaded side only half way: the sky light in it is already cooler, fully neutralised it turned blue
					const float lo = pass == 0 ? 0.6f : 0.8f, hi = pass == 0 ? 1.6f : 1.25f;
					o[k] = mixf(1.0f, r < lo ? lo : (r > hi ? hi : r), (pass == 0 ? 0.9f : 0.5f) * s.pale);
				}
			}
			for (int i = 0; i < PRIM_COUNT; ++i)
			{
				const int id = order[i];
				const Prim& p = s.prim[id];
				if (p.density <= 0.004f || (id == P_STEM && p.rz < 4.0f))
					continue;
				W3DRemasterCloudDesc& d = out[n++];
				float em[3];
				for (int k = 0; k < 3; ++k)
					em[k] = mixf(p.emit[k], hd[k] > 0.01f ? p.emit[k] / hd[k] * hn[k] : p.emit[0] * hn[k], night);
				if (p.type == PRIM_TORUS)
				{
					ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_TORUS);
					d.radius = p.rx + p.rz;
					d.shapeParams[0] = p.rx / d.radius;
					d.height = 2.0f * p.rz * p.squash;
					d.z = p.c[2] - p.rz * p.squash;
				}
				else if (p.type == PRIM_CAPSULE)
				{
					ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_COLUMN);
					d.radius = p.rx;
					d.shapeParams[0] = p.squash;
					d.height = p.rz;
					d.z = p.c[2];
				}
				else
				{
					ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_PUFF);
					d.radius = p.rx;
					d.height = 2.0f * p.rz;
					d.z = p.c[2] - p.rz;
				}
				d.x = p.c[0]; d.y = p.c[1];
				d.opacity = p.density;
				const bool ball = id == P_FIREBALL;
				// how much of the fire's own light shows on the lit and shaded sides (the collar and the dust stay smoke)
				const float emLit = ball || id == P_STEM ? 0.3f : 0.18f;
				const float emShade = ball ? 0.55f : (id == P_STEM ? 0.5f : 0.35f);
				for (int k = 0; k < 3; ++k)
				{
					d.litColor[k] = cap4(p.albedo[k] * 1.3f * tint[k] * sunN[k] + em[k] * emLit);
					// light grey smoke is soft: its shaded side stays light (the classic sprites have no deep shadow)
					d.shadeColor[k] = cap4(p.albedo[k] * mixf(0.38f, 0.62f, s.pale) * tint[k] * ambN[k] + em[k] * emShade);
				}
				if (ball)
				{
					// the ball's own glow, with dark veins and hotter cells through its surface (cloud shader: puff p0)
					for (int k = 0; k < 3; ++k)
						d.glowColor[k] = cap64(em[k] * 1.6f);
					d.glowRadius = p.rx * 1.55f;
					d.glowX = p.c[0]; d.glowY = p.c[1]; d.glowZ = p.c[2];
					d.shapeParams[0] = 1.0f;
					d.density = mixf(3.0f, 1.8f, 1.0f - s.heat) * mixf(1.0f, 0.75f, s.pale);
					d.noiseScale = S * 46.0f;
					d.shadow = 0.35f;
					d.rise = S * 22.0f;
					d.windDrift = 0.2f;
				}
				else
				{
					// the rest is lit by the ball (the collar's underside, the base smoke from above)
					for (int k = 0; k < 3; ++k)
						d.glowColor[k] = cap64(s.light.col[k] * (id == P_RIM ? 0.4f : 0.6f) * (1.0f - 0.7f * s.pale) + em[k] * 1.2f);
					d.glowX = s.light.p[0]; d.glowY = s.light.p[1];
					d.glowZ = id == P_CAP || id == P_SURGE ? p.c[2] + p.rz : s.light.p[2];
					d.glowRadius = id == P_SURGE ? p.rx + p.rz : (id == P_CAP ? p.rx * 1.3f : s.light.radius * 0.8f);
					d.density = (id == P_RIM ? 2.6f : (id == P_STEM ? 1.6f : 2.0f)) * mixf(1.0f, 0.75f, s.pale);
					d.noiseScale = S * (id == P_RIM ? 30.0f : (id == P_STEM ? 30.0f : 40.0f));
					d.shadow = id == P_SURGE ? 0.3f : 0.4f;
					d.rise = S * (id == P_STEM ? 40.0f : (id == P_RIM ? 6.0f : (id == P_CAP ? 9.0f : 3.0f)));
					d.windDrift = id == P_SURGE ? 0.5f : 0.3f;
				}
				d.churn = 1.0f + 2.0f * p.billow;
				d.seed = seed + 130.0f * (float)i;
			}
			return n;
		}
		if (s.fireOnly)
		{
			// [0] the fireball, [1] the low smoke puff: plain colours, the night look only darkens the smoke
			for (int i = 0; i < 2; ++i)
			{
				const Prim& p = s.prim[i == 0 ? P_FIREBALL : P_CAP];
				if (p.density <= 0.004f)
					continue;
				W3DRemasterCloudDesc& d = out[n++];
				ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_PUFF);
				d.x = p.c[0]; d.y = p.c[1]; d.z = p.c[2] - p.rz;
				d.radius = p.rx;
				d.height = 2.0f * p.rz;
				d.density = i == 0 ? mixf(2.8f, 1.5f, smooth(4.0f, 8.0f, t)) : 1.2f;
				d.opacity = p.density;
				for (int k = 0; k < 3; ++k)
				{
					d.litColor[k] = cap4(p.albedo[k] * 1.3f * smokeDark + p.emit[k] * 0.3f);
					d.shadeColor[k] = cap4(p.albedo[k] * 0.38f * smokeDark + p.emit[k] * 0.55f);
					d.glowColor[k] = cap64(p.emit[k] * (i == 0 ? 1.6f : 1.0f));
				}
				d.glowRadius = p.rx * (i == 0 ? 1.5f : 1.2f);
				d.glowX = p.c[0]; d.glowY = p.c[1]; d.glowZ = i == 0 ? p.c[2] : p.c[2] + p.rz;
				d.noiseScale = S * (i == 0 ? 38.0f : 30.0f);
				d.churn = 1.0f + 2.0f * p.billow;
				d.shadow = i == 0 ? 0.3f : 0.2f;
				d.seed = seed + (i == 0 ? 500.0f : 250.0f);
				d.rise = S * (i == 0 ? 22.0f : 6.0f);
				d.windDrift = i == 0 ? 0.2f : 0.4f;
			}
			return n;
		}
		const Prim& cap = s.prim[P_CAP];
		const Prim& st = s.prim[P_STEM];
		const Prim& su = s.prim[P_SURGE];
		const Prim& fb = s.prim[P_FIREBALL];
		float dens = cap.density;
		if (st.density > dens) dens = st.density;
		if (su.density > dens) dens = su.density;
		if (dens > 0.004f && s.fade > 0.004f)
		{
			W3DRemasterCloudDesc& d = out[n++];
			ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_MUSHROOM);
			d.x = x; d.y = y; d.z = groundZ;
			const float capTop = cap.c[2] + cap.rz - groundZ;
			float R = cap.rx * 1.18f;	// room for the billows: the density box must not cut the outline flat
			if (su.density > 0.01f && su.rx + su.rz > R) R = su.rx + su.rz;
			d.radius = R;
			d.height = capTop > 10.0f ? capTop * 1.14f : 10.0f;
			d.shapeParams[0] = st.rx / R;
			d.shapeParams[1] = (cap.c[2] - groundZ) / d.height;
			d.shapeParams[2] = cap.rz / d.height;
			d.shapeParams[3] = cap.rx / R;
			d.shapeParams[4] = su.density > 0.01f ? su.rx / R : 0.0f;
			d.shapeParams[5] = su.rz * su.squash / d.height;
			d.density = 2.2f * dens / s.fade;
			d.opacity = s.fade;
			for (int k = 0; k < 3; ++k)
			{
				d.litColor[k] = cap4(cap.albedo[k] * 1.46f * tint[k] * shell[k]);
				// the emit share of the shade is lit by the (blue) night sky - dropped at night (it tinted the cap pink)
				d.shadeColor[k] = cap4(cap.albedo[k] * 0.43f * tint[k] * shell[k] + cap.emit[0] * hue[k] * .1f);
				d.glowColor[k] = cap64((s.light.col[0]*.73f + 1.68f*coals) * hue[k]);
			}
			// grey smoke (the classic Nuclear Missile): lit and shade colours pulled towards their own brightness
			const float gl = 0.3f * d.litColor[0] + 0.59f * d.litColor[1] + 0.11f * d.litColor[2];
			const float gs = 0.3f * d.shadeColor[0] + 0.59f * d.shadeColor[1] + 0.11f * d.shadeColor[2];
			for (int k = 0; k < 3; ++k)
			{
				d.litColor[k] = mixf(d.litColor[k], gl, s.grey);
				d.shadeColor[k] = mixf(d.shadeColor[k], gs, s.grey);
			}
			d.glowRadius = s.light.radius * mixf(0.91f, 0.78f, night);	// night: the fire glows from the core, edges stay dark
			d.glowX = s.light.p[0]; d.glowY = s.light.p[1]; d.glowZ = s.light.p[2];
			// the noise must not change scale or speed from frame to frame: the game's TAA blends frames, and billows that
			// slide (a growing noiseScale far from the map origin, a changing rise times the cloud clock) blur into a flat haze
			d.noiseScale = S * 34.0f;
			d.churn = 1.0f + 2.0f * cap.billow;
			d.shadow = 0.45f;
			d.seed = seed;
			d.rise = S * 6.0f;
			d.scrollZ = -S * 34.0f * 4.0f * (life / 22.33f) * (1.0f - expf(-u / 4.0f));	// the fast early climb, integrated
			d.windDrift = 0.45f;
		}
		if (fb.density > 0.004f)
		{
			W3DRemasterCloudDesc& d = out[n++];
			ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_PUFF);
			d.x = fb.c[0]; d.y = fb.c[1]; d.z = fb.c[2] - fb.rz;
			d.radius = fb.rx;
			d.height = 2.0f * fb.rz;
			d.density = 2.6f;
			d.opacity = fb.density;
			for (int k = 0; k < 3; ++k)
			{
				const float em = fb.emit[0] * hue[k];	// day: hue = the day ramp, so this is fb.emit[k] exactly
				d.litColor[k] = cap4(fb.albedo[k] * 1.2f * tint[k] + em * 0.3f);
				d.shadeColor[k] = cap4(fb.albedo[k] * 0.4f * tint[k] + em * 0.5f);
				d.glowColor[k] = cap64(em * 1.55f);
			}
			d.glowRadius = fb.rx * 1.6f;
			d.glowX = fb.c[0]; d.glowY = fb.c[1]; d.glowZ = fb.c[2];
			d.noiseScale = S * 26.0f;
			d.churn = 3.0f;
			d.shadow = 0.3f;
			d.seed = seed + 500.0f;
			d.rise = S * 30.0f;
			d.windDrift = 0.2f;
		}
		return n;
	}
}
