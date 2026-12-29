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

// 0 Hour Remastered (blast rework, 22 Dec 2026): the look of every nuclear explosion and of the MOAB over its life, as ONE cloud of
// the shape W3DREMASTER_CLOUD_BLAST (shaders\clouds.hlsl, Blast()). Plain sums only, no random numbers.
//
// User: "more like Reforged ... not keen on all this grey smoke ... cinematic, cost next to nothing in terms of FPS, destructive ...
// focus on nuclear explosion colours". So: a white flash, then a huge glowing white-yellow ball that stays hot for seconds and
// climbs on a burning stem, orange and deep red cracks between dark billows as it cools, a low wall of sand-coloured dust lit by
// the fire; it breaks up into dark warm wisps instead of standing there as a grey smoke cloud.

#pragma once

#include "W3DDevice/GameClient/W3DRemasterNukeCloudMath.h"

namespace ZHRBlast
{
	enum Style { STYLE_MISSILE = 0, STYLE_GLA, STYLE_SHELL, STYLE_REACTOR, STYLE_MOAB, STYLE_COUNT, STYLE_NEUTRON = 20 };	// (the neutron shell has its own sums: neutronAt)

	struct Look
	{
		float ball;			///< the ball's full radius
		float top;			///< how high its centre climbs
		float climb;		///< seconds to get most of the way up
		float stem;			///< stem width (0 = none)
		float ringR, ring;	///< the dust wall's radius and thickness (0 = none)
		float flat;			///< the ball's flatness (1 = round)
		float hot;			///< seconds until the fire has clearly cooled
		float life;			///< seconds
		float flash;		///< strength of the white flash
		float flashTime;	///< how fast it goes (seconds)
	};

	inline const Look& look(int style)
	{
		static const Look s_looks[STYLE_COUNT] =
		{
			//  ball    top   climb stem  ringR   ring  flat  hot   life  flash fTime
			{  86.0f, 188.0f, 4.2f, 1.0f, 190.0f, 1.0f, 0.86f, 9.6f, 16.0f, 1.00f, 0.34f },	// Nuclear Missile
			{  76.0f, 165.0f, 4.0f, 1.0f, 150.0f, 0.9f, 0.86f, 8.6f, 14.5f, 0.90f, 0.32f },	// GLA nuke (SCUD Storm / tractor)
			{  27.0f,  66.0f, 2.0f, 0.9f,  46.0f, 0.5f, 0.86f, 3.6f,  6.5f, 0.45f, 0.14f },	// Nuke Cannon shell, Battlemaster death
			{  44.0f, 104.0f, 3.0f, 1.0f,  84.0f, 0.9f, 0.86f, 5.8f, 10.0f, 0.75f, 0.24f },	// Chinese nuclear reactor
			{ 100.0f,  52.0f, 1.6f, 0.0f, 165.0f, 1.0f, 0.60f, 3.4f,  7.0f, 0.80f, 0.20f },	// MOAB: wide and low, a fuel-air fireball
		};
		return s_looks[style < 0 || style >= STYLE_COUNT ? 0 : style];
	}

	const float NEUTRON_RADIUS = 70.0f;	///< the neutron shell's real blast radius (NeutronBlastBehavior in weaponobjects.ini)
	const float NEUTRON_LIFE = 2.8f;

	/// The neutron shell (shaders\clouds.hlsl, Neutron()): the light envelopes at age t; the same cloud slot as every blast
	inline bool neutronAt(float t, float x, float y, float groundZ, float seed, float night, W3DRemasterCloudDesc& d)
	{
		using ZHRNuke::smooth;
		using ZHRNuke::rise;
		if (!(t >= 0.0f) || t >= NEUTRON_LIFE)
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_BLAST);
		const float full = NEUTRON_RADIUS;
		// out fast, a touch too far, then it settles at the real radius
		const float R = full * (0.10f + 0.90f * rise(t, 0.19f) + 0.07f * smooth(0.12f, 0.42f, t) * expf(-t / 0.40f) * sinf(8.5f * t));
		const float flash = expf(-t / 0.085f);
		const float reach = full * (1.45f + 2.8f * smooth(0.0f, 0.25f, flash));	// the glow's box: wide in the flash, then close round the dome
		d.x = x; d.y = y; d.z = groundZ;
		d.radius = reach;
		d.height = full;
		d.shapeParams[0] = R / reach;
		d.shapeParams[1] = 0.25f;	// the box's middle
		d.shapeParams[2] = t;
		d.shapeParams[3] = smooth(0.62f, 1.42f, t);	// eaten away: nothing of the dome outlives 1.45 s
		d.shapeParams[4] = full / reach;
		d.shapeParams[5] = 0.24f * smooth(0.70f, 1.15f, t) * (1.0f - smooth(1.15f, 1.8f, t));	// the edge left on the ground
		const float calm = 1.0f - 0.25f * night;	// a dark map needs less light
		d.litColor[0] = flash * calm;
		d.litColor[1] = (0.55f * expf(-t / 0.30f) + 0.45f * expf(-powf(t / 0.85f, 3.0f))) * calm;	// the core
		d.litColor[2] = (0.60f + 0.75f * expf(-t / 0.28f)) * (1.0f - smooth(1.20f, 1.45f, t)) * calm;	// the dome
		// the two waves of light that run down the dome (0.36 s and 0.66 s, 0.24 s long) break on the ground
		const float s1 = t - 0.60f, s2 = t - 0.90f;
		const float splash = 0.55f * ((s1 > 0.0f ? expf(-s1 / 0.10f) : expf(s1 / 0.02f)) + (s2 > 0.0f ? expf(-s2 / 0.10f) : expf(s2 / 0.02f)));
		d.glowColor[0] = (0.16f + 1.15f * expf(-t / 0.22f) + splash) * (1.0f - smooth(0.95f, 1.4f, t)) * calm;	// the light where the front meets the ground
		d.glowColor[1] = 0.26f;	// how far the daylight drops in the flash (shared out when several go off together)
		d.glowColor[2] = 1.0f * smooth(0.9f, 1.4f, t) * (1.0f - smooth(1.7f, 2.65f, t)) * (0.85f + 0.15f * sinf(9.0f * t)) * calm;	// the last haze over the ground
		d.shadeColor[0] = smooth(0.08f, 0.30f, t) * (1.0f - smooth(1.6f, 2.5f, t)) * calm;	// the arcs
		d.shadeColor[1] = smooth(0.04f, 0.35f, t) * (1.0f - smooth(0.9f, 1.9f, t)) * calm;	// the ionised air
		d.shadeColor[2] = 0.38f * smooth(0.0f, 0.12f, t) * (1.0f - smooth(0.7f, 1.45f, t)) * (1.0f - 0.6f * night);	// daylight it takes away
		// (a blast has no glow place: the shader reads these three)
		d.glowX = 1.0f;	// how strong what is inside the rim is (W3DRemasterNukeCloud.cpp lowers it where domes stand in each other)
		d.glowY = smooth(0.02f, 0.10f, t) * (1.0f + 1.0f * expf(-t / 0.22f) + 0.5f * splash) * (1.0f - smooth(0.95f, 1.45f, t)) * (1.0f - 0.35f * night);	// its light on the world outside
		d.glowZ = 0.62f * smooth(0.10f, 0.20f, t) * (1.0f - smooth(0.22f, 0.52f, t)) * calm;	// the gust past the rim
		d.density = 1.0f;
		d.opacity = 1.0f - smooth(2.5f, 2.8f, t);
		d.noiseScale = 60.0f;
		d.churn = 5.0f;	// tells the shader: Neutron(), not Blast()
		d.shadow = 0.0f;
		d.rise = 0.0f;
		d.windDrift = 0.0f;
		d.seed = seed;
		d.glowRadius = 0.0f;
		return true;
	}

	inline float life(int style) { return style == STYLE_NEUTRON ? NEUTRON_LIFE : look(style).life; }

	/// Fills d for the blast at age t (seconds); false = over (or not begun)
	inline bool cloudAt(int style, float t, float x, float y, float groundZ, float seed, float night, W3DRemasterCloudDesc& d)
	{
		using ZHRNuke::smooth;
		using ZHRNuke::rise;
		if (style == STYLE_NEUTRON)
			return neutronAt(t, x, y, groundZ, seed, night, d);
		const Look& L = look(style);
		if (!(t >= 0.0f) || t >= L.life)
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_BLAST);
		const float tl = t / L.life;
		// calmer blasts: a cooler core and half the flash, so the fire shows its detail instead of burning out to white
		const float heat = 0.8f * expf(-powf(t / L.hot, 1.9f));
		const float gone = smooth(0.58f, 1.0f, tl);
		const float flash = 0.5f * L.flash * expf(-t / L.flashTime);
		// bursts out in a third of a second, then keeps swelling slowly as it climbs
		const float ball = L.ball * (0.30f + 0.70f * rise(t, 0.10f + 0.0022f * L.ball)) * (1.0f + 0.22f * smooth(0.0f, 0.8f, tl));
		float zb = ball * L.flat * 0.62f + (L.top - L.ball * L.flat * 0.62f) * rise(t, L.climb) * smooth(0.0f, 0.12f * L.climb, t);
		if (zb < ball * L.flat * 0.55f)
			zb = ball * L.flat * 0.55f;
		const float stem = L.stem * smooth(0.25f * L.climb, 0.8f * L.climb, t) * (1.0f - 0.35f * tl);
		const float ringR = L.ringR * (0.25f + 0.75f * rise(t, 0.3f + 0.006f * L.ringR));

		d.x = x; d.y = y; d.z = groundZ;
		// the glow's reach: the whole picture during the flash, then about three balls
		d.radius = L.ball * (3.4f + 5.0f * (flash > 1.0f ? 1.0f : flash));
		d.height = zb + ball;
		d.shapeParams[0] = ball / d.radius;
		d.shapeParams[1] = zb / d.height;
		d.shapeParams[2] = heat;
		d.shapeParams[3] = L.flat;
		d.shapeParams[4] = ringR / d.radius;
		d.shapeParams[5] = gone;
		// the smoke itself: dark, warm brown-black (the fire gives it its colour)
		const float dark = 1.0f - 0.35f * night;
		d.litColor[0] = 0.37f * dark; d.litColor[1] = 0.30f * dark; d.litColor[2] = 0.255f * dark;
		d.shadeColor[0] = flash > 4.0f ? 4.0f : flash;
		d.shadeColor[1] = stem;
		// a dying nuke tank or cannon leaves a small radiation patch for only 2.5 seconds, right under this dust: on the small
		// blast the dust is thinner and settles within a second and a half, so the patch is seen like in the original
		const bool smallBlast = style == STYLE_SHELL;
		d.shadeColor[2] = L.ring * smooth(0.05f, 0.35f, t) * (1.0f - (smallBlast ? smooth(0.04f, 0.22f, tl) : smooth(0.42f, 0.82f, tl)));
		d.density = 1.0f;
		d.opacity = smooth(0.0f, 0.04f, t + 0.02f) * (1.0f - smooth(0.80f, 1.0f, tl));
		d.noiseScale = L.ball * 0.62f;
		d.churn = 1.0f;
		d.shadow = 0.0f;
		d.rise = 0.0f;
		d.windDrift = 0.0f;
		d.scrollZ = -(L.ball * 0.55f * rise(t, 0.3f * L.life) + L.ball * 0.03f * t);
		d.seed = seed;
		d.glowRadius = 0.0f;
		return true;
	}
}
