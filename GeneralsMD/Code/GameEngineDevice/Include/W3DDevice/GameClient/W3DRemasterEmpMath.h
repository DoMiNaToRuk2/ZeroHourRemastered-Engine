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

// 0 Hour Remastered (EMP bomb): the electromagnetic pulse over its life, as ONE cloud in the blast slot (W3DREMASTER_CLOUD_BLAST with
// churn 6: shaders\clouds_emp.hlsli). Plain sums only, no random numbers.
//
// Timing follows the game's own: the machines go dead 0.3 s after the bomb bursts (EMPPulseEffectSpheroid, StartFadeTime) within 200
// units (EMPUpdate's EffectRadius), so the pulse is out there by then. The classic ball of lightning is about 100 units wide and
// goes after 3 s; the classic second flash (EMPLensFlare2) comes at 2.17 s: here the bubble lets go and a second, faint pulse runs out.

#pragma once

#include "W3DDevice/GameClient/W3DRemasterNukeCloudMath.h"

namespace ZHREmp
{
	const float RADIUS = 200.0f;	///< the real reach (EMPUpdateModuleData::m_effectRadius)
	const float LIFE = 3.3f;	///< seconds
	const float LETGO = 2.17f;	///< the classic second flash

	/// Fills d for the pulse at age t (seconds); false = over (or not begun)
	inline bool cloudAt(float t, float x, float y, float groundZ, float seed, float night, W3DRemasterCloudDesc& d)
	{
		using ZHRNuke::smooth;
		using ZHRNuke::rise;
		if (!(t >= 0.0f) || t >= LIFE)
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_BLAST);
		const float calm = 1.0f - 0.25f * night;	// a dark map needs less light
		const float late = t - LETGO;
		const float go = smooth(0.0f, 0.55f, late);	// the bubble lets go
		const float gather = smooth(-0.42f, -0.02f, late);	// it gathers strength just before
		const float reach = RADIUS * 1.35f;
		const float flash = expf(-t / 0.075f) + (late > 0.0f ? 0.15f * expf(-late / 0.10f) * smooth(0.0f, 0.04f, late) : 0.0f);
		d.x = x; d.y = y; d.z = groundZ;
		d.radius = reach;
		d.height = RADIUS * 0.5f;
		d.shapeParams[0] = RADIUS / reach;
		d.shapeParams[1] = RADIUS * (0.05f + 0.95f * rise(t, 0.125f)) / reach;	// the pulse's front
		// the bubble swells quickly, breathes, and runs out after the second pulse as it lets go
		d.shapeParams[2] = (96.0f * (0.12f + 0.88f * rise(t, 0.20f)) * (1.0f + 0.05f * sinf(t * 7.0f) * (1.0f - go)) + 60.0f * go) / reach;
		d.shapeParams[3] = t;
		d.shapeParams[4] = RADIUS * (late > 0.0f ? 0.10f + 0.90f * rise(late, 0.20f) : 0.0f) / reach;
		d.shapeParams[5] = late > 0.0f ? 0.50f * expf(-late / 0.32f) * calm : 0.0f;
		d.litColor[0] = flash * (1.0f - 0.45f * night);
		d.litColor[1] = (0.50f + 0.65f * expf(-t / 0.35f) + 0.07f * sinf(t * 23.0f) + 0.05f * sinf(t * 41.0f) + 0.18f * gather) * smooth(0.0f, 0.05f, t) * (1.0f - smooth(-0.05f, 0.35f, late)) * calm;	// the core
		d.litColor[2] = (0.72f + 0.50f * expf(-t / 0.40f)) * (1.0f - 0.48f * smooth(0.7f, 1.2f, t) * (1.0f - gather)) * smooth(0.02f, 0.12f, t) * (1.0f - go) * calm;	// the bubble
		d.glowColor[0] = (0.10f + 1.15f * expf(-t / 0.26f)) * (1.0f - smooth(0.45f, 1.0f, t)) * calm;	// the pulse's light
		d.glowColor[2] = 0.26f * smooth(0.40f, 0.60f, t) * (1.0f - smooth(-0.15f, 0.15f, late)) * calm;	// thin ripples from the core while the bubble stands
		d.glowColor[1] = 0.80f * smooth(0.28f, 0.45f, t) * (1.0f - smooth(0.7f, 2.4f, t)) * calm;	// how far it reached
		d.shadeColor[0] = (0.55f + 0.75f * expf(-t / 0.6f)) * smooth(0.03f, 0.12f, t) * (1.0f - smooth(1.9f, 3.1f, t)) * calm;	// the lightning
		d.shadeColor[1] = smooth(0.10f, 0.40f, t) * (1.0f - smooth(1.2f, 2.9f, t)) * calm;	// the static
		d.shadeColor[2] = 0.42f * smooth(0.0f, 0.12f, t) * (1.0f - smooth(1.3f, 2.9f, t)) * (1.0f - 0.6f * night);	// daylight it holds back
		d.density = 1.0f;
		d.opacity = 1.0f - smooth(LIFE - 0.35f, LIFE, t);
		d.noiseScale = 60.0f;
		d.churn = 6.0f;	// tells the shader: Emp(), not Blast()
		d.shadow = 0.0f;
		d.rise = 0.0f;
		d.windDrift = 0.0f;
		d.seed = seed;
		d.glowRadius = 0.0f;
		return true;
	}
}
