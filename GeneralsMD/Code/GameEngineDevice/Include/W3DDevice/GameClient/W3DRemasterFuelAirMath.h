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

// 0 Hour Remastered (Fuel Air Bomb, drawing only): the bomb over its life as one cloud of the shape W3DREMASTER_CLOUD_FUELAIR
// (shaders\clouds.hlsl, FuelAir()). Plain sums only, no random numbers, no game headers (the offline picture harness uses it too).

#pragma once

#include "W3DDevice/GameClient/W3DRemasterNukeCloudMath.h"

namespace ZHRFuelAir
{
	const float BLAST_LIFE = 7.6f;	///< seconds from the detonation until the last smoke has gone
	const float FRONT_START = 0.66f;	///< seconds from the ignition until the flame front leaves the middle
	const float FRONT_TIME = 0.34f;	///< and how long it takes through the mist (the detonation comes 1.0 to 1.1 s after the ignition)
	const float WAIT_IGNITE = 6.0f, WAIT_BLAST = 2.0f;	///< seconds the mist waits for the next step before it fades

	/// The three moments: seconds since the bomb opened, since the ignition and since the detonation (negative = not yet)
	struct Times { float open, ignite, blast; };

	inline bool over(const Times& t)
	{
		if (t.blast >= 0.0f)
			return t.blast >= BLAST_LIFE;
		return t.ignite >= 0.0f ? t.ignite >= WAIT_BLAST + 1.0f : t.open >= WAIT_IGNITE + 1.0f;
	}

	inline float frontAt(float ignite)
	{
		const float x = (ignite - FRONT_START) / FRONT_TIME;
		if (ignite < 0.0f)
			return 0.0f;
		// a glimmer where it was lit, then outwards ever faster
		const float glim = 9.0f * ZHRNuke::smooth(0.05f, 0.5f, ignite);
		const float c = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
		return glim + 96.0f * c * c * (1.6f - 0.6f * c);
	}

	/// Fills d; false = nothing to draw. slopeX / slopeY = the ground's rise per unit under the bomb.
	inline bool cloudAt(const Times& t, float x, float y, float groundZ, float slopeX, float slopeY, float seed, float night, W3DRemasterCloudDesc& d)
	{
		using ZHRNuke::smooth;
		using ZHRNuke::rise;
		if (over(t) || t.open < 0.0f)
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_FUELAIR);
		const float b = t.blast;
		const bool lit = b >= 0.0f;
		const float front = frontAt(t.ignite);
		float mist = smooth(0.0f, 0.7f, t.open);
		if (!lit)
			mist *= t.ignite >= 0.0f ? 1.0f - smooth(WAIT_BLAST, WAIT_BLAST + 1.0f, t.ignite) : 1.0f - smooth(WAIT_IGNITE, WAIT_IGNITE + 1.0f, t.open);
		else
			mist *= 1.0f - smooth(0.0f, 0.30f, b);
		float R = front > 14.0f ? 0.80f * front : 0.0f, H = 0.30f * R;
		float heat = 1.12f, cover = 0.0f, gone = 0.0f, flash = t.ignite < 0.0f ? 0.30f * expf(-t.open / 0.09f) : 0.0f, burn = 0.0f, dust = 0.0f, dustR = 0.0f, shell = 0.0f, roll = 0.0f, zp = 10.0f, Rp = 1.0f;
		if (lit)
		{
			const float out = rise(b, 0.15f), in = smooth(1.0f, 4.4f, b);
			R += (132.0f - R) * out;
			H += (52.0f - H) * rise(b, 0.20f);
			R *= (1.0f + 0.07f * smooth(0.2f, 1.4f, b)) * (1.0f - 0.64f * in);
			H *= (1.0f + 0.22f * smooth(0.2f, 1.4f, b)) * (1.0f - 0.50f * in);
			// the fire is drawn in and climbs
			Rp = (18.0f + 34.0f * smooth(0.1f, 1.6f, b) - 8.0f * in + 14.0f * smooth(4.0f, 8.0f, b)) * smooth(0.0f, 0.4f, b) + 1.0f;
			zp = 22.0f + 46.0f * smooth(0.2f, 2.0f, b) + 62.0f * smooth(1.0f, 6.0f, b);
			heat = 0.98f * expf(-powf(b / 3.3f, 1.8f));
			cover = 0.52f * smooth(0.0f, 1.7f, b) + 0.48f * smooth(1.4f, 5.0f, b);
			gone = smooth(3.3f, 7.3f, b);
			flash = 0.55f * expf(-b / 0.10f);
			burn = smooth(0.15f, 0.9f, b) * (1.0f - smooth(4.8f, 7.5f, b));
			dustR = 105.0f + 150.0f * rise(b, 0.55f);
			dust = smooth(0.02f, 0.18f, b) * (1.0f - smooth(0.9f, 2.6f, b));
			shell = b < 0.62f ? 70.0f + 420.0f * b : 0.0f;
			roll = 0.3f + 1.4f * rise(b, 1.2f);
		}
		d.x = x; d.y = y; d.z = groundZ;
		d.radius = 430.0f - 170.0f * smooth(0.3f, 3.0f, b);	// how far its light reaches
		d.height = 200.0f;
		d.shapeParams[0] = R * 0.01f;
		d.shapeParams[1] = H * 0.01f;
		d.shapeParams[2] = heat;
		d.shapeParams[3] = cover;
		d.shapeParams[4] = dustR * 0.01f;
		d.shapeParams[5] = gone;
		d.shadeColor[0] = flash;
		d.shadeColor[1] = dust;
		d.shadeColor[2] = mist;
		d.churn = roll;
		d.glowColor[0] = front * 0.1f;
		d.glowColor[1] = zp * 0.1f;
		d.glowColor[2] = Rp * 0.1f;
		d.glowRadius = shell;
		d.glowX = slopeX; d.glowY = slopeY; d.glowZ = burn;
		// oily soot, nearly black
		const float dark = 1.0f - 0.35f * night;
		d.litColor[0] = 0.140f * dark; d.litColor[1] = 0.129f * dark; d.litColor[2] = 0.121f * dark;
		// the billows are carried out with the dome and drawn in with it, half of it as growth of their own
		d.density = lit ? powf(132.0f / (R > 30.0f ? R : 30.0f), 0.55f) : 2.0f;
		if (d.density > 2.0f)
			d.density = 2.0f;
		d.opacity = lit ? 1.0f - smooth(BLAST_LIFE - 1.0f, BLAST_LIFE, b) : 1.0f;
		d.noiseScale = 58.0f;
		d.shadow = 0.0f;
		d.rise = 0.0f;
		d.windDrift = 0.0f;
		d.scrollZ = lit ? -(34.0f * rise(b, 1.2f) + 13.0f * b) : 0.0f;
		d.seed = seed;
		return true;
	}
}
