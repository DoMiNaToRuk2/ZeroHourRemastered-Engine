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

// 0 Hour Remastered (truck bomb): the high explosive bomb truck's and the demo trap's blast over its life, as ONE cloud in the blast
// slot (shaders\clouds.hlsl, Blast()): a low burst of fire that tears open and thins
// away into the classic effect's own fireball (which burns on in the middle for two seconds more), and a wall of dust racing out to the
// real reach. It takes
// the place of the flat, see-through orange disc (EXFireRing) of the classic effect. Plain sums only, no random numbers.

#pragma once

#include "W3DDevice/GameClient/W3DRemasterNukeCloudMath.h"

namespace ZHRTruck
{
	enum Style { STYLE_TRUCK = 0, STYLE_DEMO, STYLE_TOXIN, STYLE_ANTHRAX, STYLE_TRAP, STYLE_COUNT };

	struct Look
	{
		float ball;		///< the fire's full radius
		float reach;	///< where the dust wall ends: the weapon's outer damage radius
		float life;		///< seconds
		float flash;	///< strength of the flash
		float smoke[3];	///< the smoke's and the dust's own colour
	};

	inline const Look& look(int style)
	{
		static const Look s_looks[STYLE_COUNT] =
		{
			{ 37.0f, 85.0f, 1.9f, 0.50f, { 0.38f, 0.33f, 0.29f } },	// high explosive bomb truck (2000 damage within 50, 200 within 85)
			{ 37.0f, 85.0f, 1.9f, 0.50f, { 0.38f, 0.32f, 0.28f } },	// the Demolition General's
			{ 34.0f, 85.0f, 1.9f, 0.42f, { 0.34f, 0.36f, 0.22f } },	// with toxin: the dust is tinged with it
			{ 34.0f, 85.0f, 1.9f, 0.42f, { 0.30f, 0.32f, 0.36f } },	// with anthrax beta
			{ 21.0f, 50.0f, 1.5f, 0.34f, { 0.38f, 0.33f, 0.29f } },	// demo trap (600 within 25, 400 within 50)
		};
		return s_looks[style < 0 || style >= STYLE_COUNT ? 0 : style];
	}

	inline float life(int style) { return look(style).life; }

	/// Fills d for the blast at age t (seconds); false = over (or not begun)
	inline bool cloudAt(int style, float t, float x, float y, float groundZ, float seed, float night, W3DRemasterCloudDesc& d)
	{
		using ZHRNuke::smooth;
		using ZHRNuke::rise;
		const Look& L = look(style);
		if (!(t >= 0.0f) || t >= L.life)
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_BLAST);
		const float tl = t / L.life;
		const float flash = L.flash * expf(-t / 0.075f);
		// out in a fifth of a second, then it only swells a little and climbs
		const float ball = L.ball * (0.25f + 0.75f * rise(t, 0.085f)) * (1.0f + 0.20f * smooth(0.0f, 0.7f, tl));
		const float flat = 0.62f + 0.16f * smooth(0.0f, 0.4f, tl);
		const float zb = ball * flat * 0.45f + L.ball * 0.55f * smooth(0.05f, 0.65f, tl);
		const float heat = 0.86f * expf(-powf(t / (0.56f * L.life), 2.0f));	// still burning when it is gone: no dark smoke before the fireball
		d.x = x; d.y = y; d.z = groundZ;
		d.radius = L.ball * (3.2f + 3.0f * (flash > 1.0f ? 1.0f : flash));
		if (d.radius < L.reach * 1.35f)
			d.radius = L.reach * 1.35f;
		d.height = zb + ball;
		d.shapeParams[0] = ball / d.radius;
		d.shapeParams[1] = zb / d.height;
		d.shapeParams[2] = heat;
		d.shapeParams[3] = flat;
		d.shapeParams[4] = L.reach * (0.22f + 0.78f * rise(t, 0.20f)) / d.radius;
		d.shapeParams[5] = smooth(0.08f, 0.50f, tl);
		const float dark = 1.0f - 0.35f * night;
		for (int k = 0; k < 3; ++k)
			d.litColor[k] = L.smoke[k] * dark;
		d.shadeColor[0] = flash;
		d.shadeColor[1] = 0.0f;
		d.shadeColor[2] = 2.0f + 0.85f * smooth(0.02f, 0.10f, t) * (1.0f - smooth(0.30f, 0.98f, tl));	// the dust wall (+ 2: it outlasts the fire ball)
		d.density = 1.0f;
		d.opacity = smooth(0.0f, 0.03f, t + 0.015f) * (1.0f - smooth(0.78f, 1.0f, tl));
		d.noiseScale = L.ball * 0.70f;
		d.churn = 1.0f;
		d.shadow = 0.0f;
		d.rise = 0.0f;
		d.windDrift = 0.0f;
		d.scrollZ = -(L.ball * 0.60f * rise(t, 0.3f * L.life) + L.ball * 0.05f * t);
		d.seed = seed;
		d.glowRadius = 0.0f;
		return true;
	}
}
