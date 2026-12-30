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

// 0 Hour Remastered (black napalm, the enhanced looks; drawing only): one burning place as one cloud of the shape
// W3DREMASTER_CLOUD_NAPALM (shaders\clouds_napalm.hlsli). Plain sums only, no random numbers, no game headers (the offline picture
// harness uses it too).

#pragma once

#include "W3DDevice/GameClient/W3DRemasterFireArtMath.h"
#include "W3DDevice/GameClient/W3DRemasterNukeCloudMath.h"

namespace ZHRNapalmLook
{
	enum Look { LOOK_APPROVED = 0, LOOK_RICHER, LOOK_CINEMATIC, LOOK_MAXIMUM, LOOK_COUNT };

	/// How a place burns now, read from the game's own particles there (each 0..1)
	struct Fire
	{
		float age;		///< seconds since it was lit
		float hit;		///< seconds since the last hit
		float main;		///< the hot fire of the first three seconds
		float low;		///< the dim flames that go on for some seconds
		float storm;	///< a fire storm
		float gone;		///< seconds since the last flame went out (0 = it burns)
		float wide;		///< how far its hits lie from its middle (world units)
	};

	const float WAVE = 1.25f;	///< look 2: seconds from one roll of fire over the ground to the next
	const float SMOKE_STAYS = 3.0f;	///< look 2: seconds its thin smoke curls on after the fire

	/// Fills the cloud of this fire; false = nothing to draw
	inline bool cloudAt(int look, const Fire& f, float x, float y, float z, float slopeX, float slopeY, float seed, float night, W3DRemasterCloudDesc& d)
	{
		using ZHRNuke::smooth;
		const float most = f.main > f.storm ? f.main : f.storm;
		const float hot = most > 0.70f * f.low ? most : 0.70f * f.low;
		const float dies = 1.0f - smooth(0.0f, look == LOOK_CINEMATIC ? SMOKE_STAYS : 0.8f, f.gone);
		const float smoke = (look == LOOK_CINEMATIC ? 1.3f + 1.5f * smooth(0.0f, 0.9f, f.gone) : 0.45f) * smooth(0.5f, 1.8f, f.age) * dies;
		if (hot < 0.01f && dies < 0.01f)
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_NAPALM);
		const float splashLife = look == LOOK_CINEMATIC ? 1.15f : 0.75f;
		float splash = (1.0f - smooth(0.45f * splashLife, splashLife, f.hit)) * smooth(0.0f, 0.06f, f.hit) * (look == LOOK_CINEMATIC ? 1.0f : 0.55f), wave = f.hit;
		if (look == LOOK_CINEMATIC && f.hit > splashLife)	// it keeps rolling outward, wave after wave
		{
			wave = fmodf(f.hit - splashLife, WAVE);
			splash = 0.85f * smooth(0.0f, 0.20f, wave) * (1.0f - smooth(0.60f * WAVE, WAVE, wave)) * smooth(0.75f, 0.95f, most);
		}
		const float open = 1.0f - expf(-f.age * 4.5f);	// it runs out over the ground
		const float R = ((33.0f + 6.0f * f.main) * (1.0f - f.storm) + 58.0f * f.storm + 0.8f * f.wide) * (0.30f + 0.70f * open);
		const float H = ((27.0f + 23.0f * f.main) * (1.0f - f.storm) + 58.0f * f.storm) * (0.35f + 0.65f * open) * (look == LOOK_CINEMATIC ? 1.0f + 0.7f * (f.gone < 3.0f ? f.gone / 3.0f : 1.0f) : 1.12f);	// (look 2: its smoke climbs on)
		d.x = x;
		d.y = y;
		d.z = z;
		d.radius = 2.7f * R + 20.0f;
		d.height = 2.4f * H + 12.0f;
		d.shadow = 0.0f;
		d.windDrift = 0.0f;
		d.seed = seed;
		d.shapeParams[0] = 0.01f * R;
		d.shapeParams[1] = 0.01f * H;
		d.shapeParams[2] = (float)look;
		d.shapeParams[3] = hot;
		d.shapeParams[4] = 0.24f + 0.34f * f.low * (1.0f - f.main) * (1.0f - f.storm) + 0.24f * f.storm + (look == LOOK_CINEMATIC ? 0.06f : 0.0f);	// share of orange flames
		d.shapeParams[5] = smoke;
		d.shadeColor[0] = splash;
		d.shadeColor[1] = wave < 4.0f ? wave : 4.0f;
		d.shadeColor[2] = look == LOOK_RICHER ? 0.0f : 1.0f - smooth(0.35f, 1.25f, f.hit);	// dust
		d.litColor[0] = 0.01f * R * 0.98f;
		d.litColor[1] = smooth(0.0f, 0.15f, f.hit) * (0.35f + 0.65f * hot) * smooth(0.0f, 0.35f, hot);
		d.litColor[2] = smooth(0.1f, 0.9f, f.age) * dies;
		d.glowX = slopeX;
		d.glowY = slopeY;
		d.glowZ = f.age;
		d.glowColor[0] = night;
		d.glowColor[1] = (look == LOOK_MAXIMUM ? 1.0f : look == LOOK_CINEMATIC ? 0.85f : 0.65f) * smooth(0.15f, 0.7f, f.age) * (0.45f + 0.55f * hot) * smooth(0.0f, 0.30f, hot);
		d.glowColor[2] = 1.0f * hot + 0.55f * splash;
		return true;
	}

	const int DROPS = 20, DROP_PUFFS = DROPS * 4;	///< looks 2 and 3: burning drops thrown out by the hit, each with a tail

	/// t = seconds since the hit. Returns the puffs (sprites of the fire art)
	inline int dropsAt(float t, float x, float y, float z, unsigned seed, ZHRJet::Puff* out)
	{
		int n = 0;
		if (t <= 0.0f || t > 1.6f)
			return 0;
		for (int i = 0; i < DROPS; ++i)
		{
			const float r1 = ZHRJet::rnd(seed, 700 + i), r2 = ZHRJet::rnd(seed, 730 + i), r3 = ZHRJet::rnd(seed, 760 + i);
			const float a = 6.2831853f * ((float)i + 0.8f * r1) / (float)DROPS, vh = 22.0f + 26.0f * r2, vz = 38.0f + 34.0f * r3, g = 92.0f;
			const float k0 = 1.0f - ZHRNuke::smooth(0.75f, 1.5f, t);
			for (int j = 0; j < 4; ++j)	// the drop, then its cooling tail
			{
				const float s = t - 0.045f * (float)j, high = vz * s - 0.5f * g * s * s;
				if (s <= 0.0f || high < 0.0f)
					continue;
				const float fall = vz - g * s, len = sqrtf(vh * vh + fall * fall), half = (0.5f + 0.022f * len) * 1.5f, k = k0 * (1.0f - 0.24f * (float)j);
				ZHRJet::Puff& p = out[n++];
				ZHRJet::set3(p.pos, x + cosf(a) * (6.0f + vh * s), y + sinf(a) * (6.0f + vh * s), z + 2.0f + high);
				ZHRJet::set3(p.axis, cosf(a) * vh / len * half, sinf(a) * vh / len * half, fall / len * half);
				p.size = (2.7f - 0.45f * (float)j) * (0.8f + 0.5f * r1);
				p.cell = ZHRArt::ART_GLOW;
				p.turn = 0;
				p.plane[0] = 0.0f;
				const float v = (float)j / 3.0f;	// gold, then violet
				p.rgba[0] = k * (1.0f - 0.45f * v);
				p.rgba[1] = k * (0.62f - 0.40f * v);
				p.rgba[2] = k * (0.18f + 0.82f * v);
				p.rgba[3] = 0.0f;
			}
		}
		return n;
	}
}
