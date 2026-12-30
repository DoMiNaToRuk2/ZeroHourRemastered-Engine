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

// 0 Hour Remastered (Alpha Aurora, drawing only): its bomb as one cloud of the shape W3DREMASTER_CLOUD_ALPHA (shaders\clouds_alpha.hlsli,
// Alpha()). Plain sums only, no random numbers, no game headers (the offline picture harness uses it too).

#pragma once

#include "W3DDevice/GameClient/W3DRemasterNukeCloudMath.h"

namespace ZHRAlpha
{
	/// Seconds from the bomb's opening until the last smoke has gone
	const float LIFE = 6.4f;
	/// ... and until only its scorched ground is left (the shader's ball, dust, sparks and light have ended by then)
	const float GROUND_ONLY = 1.05f + 3.41f;

	/// Fills d; false = nothing to draw. t = seconds since the bomb opened, slopeX / slopeY = the ground's rise per unit under it
	inline bool cloudAt(float t, float x, float y, float groundZ, float slopeX, float slopeY, float seed, float night, W3DRemasterCloudDesc& d)
	{
		if (t < 0.0f || t >= LIFE)
			return false;
		ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_ALPHA);
		d.x = x; d.y = y; d.z = groundZ;
		const bool scorch = t >= GROUND_ONLY;	// (drawn within 60 of the middle, up to 10 high: a small rectangle will do)
		d.radius = scorch ? 85.0f : 190.0f;	// how far its light reaches
		d.height = scorch ? 20.0f : 110.0f;
		d.glowColor[0] = t;
		d.glowColor[1] = night;
		d.glowRadius = 0.0f;
		d.glowX = slopeX; d.glowY = slopeY; d.glowZ = 0.0f;
		d.opacity = 1.0f - ZHRNuke::smooth(LIFE - 0.5f, LIFE, t);
		d.density = 1.0f;
		d.churn = 0.0f;
		d.shadow = 0.0f;
		d.rise = 0.0f;
		d.windDrift = 0.0f;
		d.seed = seed;
		return true;
	}
}
