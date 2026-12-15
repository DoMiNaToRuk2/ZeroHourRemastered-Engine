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
	enum Family { FAMILY_NONE = 0, FAMILY_BIG = 1, FAMILY_SMALL = 2, FAMILY_COUNT = 3 };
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
		float bounds[3];	///< centre of a box that holds everything
		float extent[3];	///< half sizes of that box
	};

	inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
	inline float smooth(float a, float b, float x) { const float t = clamp01((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
	inline float rise(float t, float tau) { return 1.0f - expf(-t / tau); }
	inline float mixf(float a, float b, float t) { return a + (b - a) * t; }

	/// Classic life of each family in seconds (fallback when the templates cannot be read): big = 2 s delay + (10 + 600) frames,
	/// small = 2 s + (10 + 175) frames.
	inline float classicLife(int family) { return family == FAMILY_BIG ? 22.33f : 8.17f; }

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

	/// The shape at age t seconds. life = the classic effect's life in seconds; groundZ = ground height under the blast;
	/// windX / windY = how far the wind has carried something at cap height by now (units; the caller works it out from the
	/// shared client wind; lower parts get less of it). Returns false once the cloud is gone (t >= life).
	inline bool shapeAt(int family, float t, float life, float x, float y, float groundZ, float windX, float windY, Shape& s)
	{
		if (t < 0.0f || life <= 0.0f || t >= life)
			return false;
		const bool big = family == FAMILY_BIG;
		const float S = big ? 1.0f : 0.40f;		// size scale
		const float T = life / 22.33f;			// time scale: the small one plays its whole life in ~8 s
		const float u = t / T;					// "big nuke seconds"

		// overall fade: in over 0.15 s, out over the last 35% of the classic life (the classic cap fades the same way)
		s.fade = smooth(0.0f, 0.15f, u) * (1.0f - smooth(0.65f * 22.33f, 22.33f, u));

		const float heat = expf(-u / 2.6f);						// 1 at the blast, 0.21 at 4 s, ~0 by 12 s
		const float glow = 7.0f * expf(-u / 1.5f) + 0.5f * expf(-u / 3.5f);	// inner light strength

		// cap: rises fast then slows; grows wide. Kept fairly low (top ~320 units on the big one): the RTS camera sits only ~300-760 units
		// up, so a taller cloud reaches the camera and is seen only as a flat grey ceiling (nk5p)
		const float capR = S * (30.0f + 104.0f * rise(u, 3.2f) + 1.6f * u);
		const float capZ = groundZ + S * (60.0f + 170.0f * rise(u, 3.5f) + 3.0f * u);
		const float wk = 1.0f;		// cap gets the full wind
		const float cx = x + windX * wk, cy = y + windY * wk;

		// smoke colour: hot dusty tan first, then cooling to grey-brown
		const float cool = smooth(1.0f, 8.0f, u);
		const float capAlb[3] = { mixf(0.70f, 0.40f, cool), mixf(0.55f, 0.36f, cool), mixf(0.40f, 0.33f, cool) };
		const float dustAlb[3] = { mixf(0.64f, 0.46f, cool), mixf(0.52f, 0.40f, cool), mixf(0.39f, 0.34f, cool) };
		float hc[3];
		heatColour(heat, hc);

		// fireball: a bright ball that rises and swells into the cap during the first seconds
		Prim& fb = s.prim[P_FIREBALL];
		fb.type = PRIM_ELLIPSOID;
		const float fbR = S * (14.0f + 62.0f * rise(u, 0.55f));
		fb.c[0] = mixf(x, cx, 0.5f); fb.c[1] = mixf(y, cy, 0.5f);
		fb.c[2] = mixf(groundZ + fbR * 0.7f, capZ - capR * 0.15f, smooth(0.2f, 3.5f, u));
		fb.rx = fbR * mixf(1.0f, 0.85f, smooth(1.0f, 4.0f, u)); fb.rz = fbR * mixf(1.0f, 0.7f, smooth(1.0f, 4.0f, u));
		fb.squash = 1.0f;
		fb.density = s.fade * (1.0f - smooth(1.4f, 3.4f, u));	// melts into the cap (no ball-in-a-ball look)
		fb.albedo[0] = capAlb[0]; fb.albedo[1] = capAlb[1]; fb.albedo[2] = capAlb[2];
		const float fbE = 5.0f * expf(-u / 1.4f) + 0.6f * heat;
		fb.emit[0] = hc[0] * fbE; fb.emit[1] = hc[1] * fbE; fb.emit[2] = hc[2] * fbE;
		fb.billow = 1.0f;

		// cap dome: wide flattened ball on top
		Prim& cap = s.prim[P_CAP];
		cap.type = PRIM_ELLIPSOID;
		cap.c[0] = cx; cap.c[1] = cy; cap.c[2] = capZ + capR * 0.12f;
		cap.rx = capR * 0.95f; cap.rz = capR * mixf(0.56f, 0.44f, cool);	// domed first, flatter and wider as it cools
		cap.squash = 1.0f;
		cap.density = s.fade * smooth(0.6f, 2.2f, u);
		cap.albedo[0] = capAlb[0]; cap.albedo[1] = capAlb[1]; cap.albedo[2] = capAlb[2];
		const float capE = 1.6f * heat * heat;
		cap.emit[0] = hc[0] * capE; cap.emit[1] = hc[1] * capE; cap.emit[2] = hc[2] * capE;
		cap.billow = mixf(1.0f, 0.35f, cool);

		// cap rim: the rolling doughnut under the dome (the toroidal vortex of a real mushroom)
		Prim& rim = s.prim[P_RIM];
		rim.type = PRIM_TORUS;
		rim.c[0] = cx; rim.c[1] = cy; rim.c[2] = capZ - capR * 0.18f;
		rim.rx = capR * 0.72f; rim.rz = capR * 0.38f;
		rim.squash = 0.8f;
		rim.density = s.fade * smooth(0.9f, 2.6f, u);
		rim.albedo[0] = capAlb[0] * 0.95f; rim.albedo[1] = capAlb[1] * 0.95f; rim.albedo[2] = capAlb[2] * 0.95f;
		const float rimE = 1.1f * heat * heat;
		rim.emit[0] = hc[0] * rimE; rim.emit[1] = hc[1] * rimE; rim.emit[2] = hc[2] * rimE;
		rim.billow = mixf(1.0f, 0.4f, cool);

		// stem: from the ground up into the rim, sucked in at the waist, leaning with the wind (bottom stays put)
		Prim& st = s.prim[P_STEM];
		st.type = PRIM_CAPSULE;
		st.c[0] = mixf(x, cx, 0.25f); st.c[1] = mixf(y, cy, 0.25f); st.c[2] = groundZ;
		const float stemTop = capZ - capR * 0.30f - groundZ;
		st.rx = (capR * 0.28f + S * 8.0f) * (big ? 1.0f : 0.78f);	// the nuke cannon's stem a little slimmer (it read as a thick column)
		st.rz = stemTop > 1.0f ? stemTop : 1.0f;
		st.squash = 0.62f;		// thinner at the top
		st.density = s.fade * smooth(1.2f, 3.4f, u) * (1.0f - 0.55f * smooth(8.0f, 18.0f, u)) * 0.8f;
		st.albedo[0] = dustAlb[0]; st.albedo[1] = dustAlb[1]; st.albedo[2] = dustAlb[2];
		const float stE = 0.6f * heat * heat;
		st.emit[0] = hc[0] * stE; st.emit[1] = hc[1] * stE; st.emit[2] = hc[2] * stE;
		st.billow = 0.6f;

		// base surge: a low dust ring rolling outward over the ground
		Prim& su = s.prim[P_SURGE];
		su.type = PRIM_TORUS;
		const float surgeR = S * (40.0f + 230.0f * rise(u, 3.0f));
		const float tube = S * (20.0f + 38.0f * rise(u, 4.0f));
		su.c[0] = mixf(x, cx, 0.12f); su.c[1] = mixf(y, cy, 0.12f); su.c[2] = groundZ + tube * 0.45f;
		su.rx = surgeR; su.rz = tube;
		su.squash = 0.45f;
		su.density = s.fade * smooth(0.25f, 1.2f, u) * (1.0f - smooth(6.0f, 14.0f, u)) * 0.7f;
		su.albedo[0] = dustAlb[0]; su.albedo[1] = dustAlb[1]; su.albedo[2] = dustAlb[2];
		su.emit[0] = su.emit[1] = su.emit[2] = 0.0f;
		su.billow = 0.8f;

		// the light inside: at the fireball / cap core
		s.light.p[0] = fb.c[0]; s.light.p[1] = fb.c[1]; s.light.p[2] = mixf(fb.c[2], capZ, smooth(2.0f, 5.0f, u));
		const float g = glow * s.fade;
		s.light.col[0] = hc[0] * g; s.light.col[1] = hc[1] * g; s.light.col[2] = hc[2] * g;
		s.light.radius = S * 120.0f + capR * 1.3f;

		// a box that holds everything (for culling / the volume's bounds)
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
	/// ground ring), [1] the fireball (a glowing ball). Returns how many to draw (0..2); groundZ = the ground under the blast.
	/// night = nightAmount() of the scene: 0 = the day look exactly; at night the fire glows deep orange / red from the core
	/// (tighter glow, no blue in it) and the smoke is darker, so it cools to dark grey and never reads salmon pink.
	inline int toClouds(int family, const Shape& s, float t, float life, float x, float y, float groundZ, float seed, W3DRemasterCloudDesc out[2], float night = 0.0f)
	{
		const float S = family == FAMILY_BIG ? 1.0f : 0.40f;
		const float u = t / (life / 22.33f);
		int n = 0;
		night = clamp01(night);
		// Preserve a short incandescent flash. Let red embers persist inside a cooling smoke shell.
        const float flash = expf(-u * 3.6f);
        const float hot = expf(-u * 1.22f);
        const float hue[3] = { 1.0f, 0.105f + 0.58f * hot + 0.35f * flash, 0.009f + 0.79f * flash };
        const float cooling = smooth(3.4f, 9.8f, u);
        const float coals = expf(-u / 3.7f) * (1.f - smooth(6.f,12.f,u));
        const float shell[3] = { mixf(.74f,1.f,cooling), mixf(.43f,1.f,cooling), mixf(.38f,1.f,cooling) };
        const float smokeDark = mixf(1.0f, 0.62f, night);	// moonlit smoke: darker, so the end is dark grey
		// moonlight is blue: a red glow on blue-lit smoke reads mauve / pink, so at night the smoke is warmed a little (less blue)
		// while the fire is still alive - it then lights a neutral grey, and the glow on it reads orange
		const float warm = night * (1.0f - smooth(8.0f, 16.0f, u));
		const float tint[3] = { smokeDark * mixf(1.0f, 1.06f, warm), smokeDark, smokeDark * mixf(1.0f, 0.72f, warm) };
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
			if (su.rx + su.rz > R) R = su.rx + su.rz;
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
