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

	const float NEUTRON_LIFE = 2.1f;

	/// Which neutron shell is drawn (test switch -remasterBlastLook): 0 = the approved one, 1 richer, 2 cinematic, 3 maximum
	/// (shaders\clouds_neutron.hlsli; the last two leave smoke that lingers)
	inline int& neutronLook() { static int look = 0; return look; }
	inline float neutronLife() { return neutronLook() == 0 ? NEUTRON_LIFE : (neutronLook() == 1 ? 2.9f : (neutronLook() == 2 ? 4.8f : 4.0f)); }

	/// The neutron shell (shaders\clouds.hlsl, Neutron()) at age t: size, colours and times are those of the game's own fire ring
	/// (NeutronRing) and of the white glow after it, measured from the classic effect; the same cloud slot as every blast
	inline bool neutronAt(float t, float x, float y, float groundZ, float seed, float night, W3DRemasterCloudDesc& d)
	{
		using ZHRNuke::smooth;
		if (!(t >= 0.0f) || t >= neutronLife())
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_BLAST);
		const float R = 90.0f * (1.0f - expf(-(t + 0.016f) / 0.222f));	// (the ring's: small at first, 66 after 0.28 s, 86 when it goes)
		const float reach = 150.0f;
		d.x = x; d.y = y; d.z = groundZ;
		d.radius = reach;
		d.height = 100.0f;
		d.shapeParams[0] = R / reach;
		d.shapeParams[1] = 0.45f;	// the box's middle
		d.shapeParams[2] = t;
		d.shapeParams[3] = 1.0f - smooth(0.40f, 0.62f, t);	// the dark puffs in it
		// it hangs in the air like the ring (48 up) and is nearly as flat (the real blast radius is 70, passed on the way)
		d.shapeParams[4] = 48.0f / reach;
		d.shapeParams[5] = 0.07f * R / reach;
		const float calm = 1.0f - 0.25f * night;	// a dark map needs less light
		const float rim = 1.0f - smooth(0.38f, 0.67f, t);
		d.litColor[0] = 1.0f - smooth(0.06f, 0.52f, t);	// the fire inside
		d.litColor[1] = rim * calm;
		d.litColor[2] = rim;	// the film between
		d.shadeColor[0] = smooth(0.34f, 0.60f, t) * (1.0f - 0.55f * smooth(0.75f, 1.05f, t) - 0.45f * smooth(1.2f, 1.75f, t)) * calm;	// the white-hot heart
		d.shadeColor[1] = smooth(0.36f, 0.64f, t) * (1.0f - smooth(1.15f, 2.0f, t)) * calm;	// the fireball's light
		d.shadeColor[2] = smooth(0.0f, 0.10f, t) * (1.0f - smooth(0.36f, 0.68f, t)) * calm;	// the light at the shell's foot
		// (a blast has no glow place: the shader reads these)
		d.glowX = 50.0f + 8.0f * smooth(0.5f, 1.5f, t);	// the heart's height
		d.glowY = 17.0f;									// ... and radius
		d.glowZ = (float)neutronLook();
		d.glowColor[0] = calm;	// (looks 1 to 3 only)
		if (neutronLook() > 0)
		{
			// (looks 1 to 3 work their own light out: these carry the dust's colour and the light of the hour; the caller knows them better)
			d.litColor[0] = 0.52f; d.litColor[1] = 0.44f; d.litColor[2] = 0.36f;
			d.shadeColor[0] = d.shadeColor[1] = d.shadeColor[2] = 1.0f;
		}
		d.density = 1.0f;
		d.opacity = 1.0f;
		d.noiseScale = 60.0f;
		d.churn = 5.0f;	// tells the shader: Neutron(), not Blast()
		d.shadow = 0.0f;
		d.rise = 0.0f;
		d.windDrift = 0.0f;
		d.seed = seed;
		d.glowRadius = 0.0f;
		return true;
	}

	inline float life(int style) { return style == STYLE_NEUTRON ? neutronLife() : look(style).life; }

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
