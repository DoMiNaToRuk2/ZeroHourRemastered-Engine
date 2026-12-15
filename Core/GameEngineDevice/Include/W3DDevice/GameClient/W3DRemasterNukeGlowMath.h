/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

// W3DRemasterNukeGlowMath.h - 0 Hour Remastered (nukeglow): the nuclear ground glow drawn round and soft. Drawing only.
//
// What the game draws: the nuke (NukeRadiationInitial), the radiation field it leaves (RadiationFieldSmall / Medium / Large,
// a new system every half second) and the Nuke Cannon shell (NukeCannonContamination) put dozens of ADDITIVE, ground-aligned
// "EXPuddle" squares in an orange colour on the ground, all turned the same way (AngleZ -5..5 degrees). Added up they go far
// past full brightness (up to 10x in the middle of a Nuke Cannon blast), so the ground turns a flat, blown-out yellow
// (red and green both clipped), and the outline of the pile of nearly axis-aligned squares reads square in a wide view.
//
// Drawn now (the particles, their number, place, size and timing are the game's, untouched):
//  - our own round picture with a smooth falloff to nothing at the rim (no corners), drawn 1.25x wider so the soft pictures
//    still cover the same ground;
//  - each puddle a little dimmer near the middle of its field (the game scatters them densest in the middle), so the glow is
//    even inside and fades out naturally towards the edge;
//  - the brightness of all the glow systems that overlap at one place is limited together to a target (about 0.21 of full
//    added light on average, peaks about 0.6), tinted a little deeper orange: a deep orange glow instead of a clipped yellow sheet.
// Pure maths, no engine types: checked offline.

#pragma once

#include <string.h>
#include <ctype.h>

namespace ZHRNukeGlow
{
	const float SIZE_SCALE = 1.25f;		///< drawn size x this (the soft picture covers ~1/3 of its square)
	const float KERNEL_AREA = 1.0f / 3.0f;	///< the picture's light over its square's area (falloff (1 - d^2)^2 on a disc)
	const float TARGET = 0.19f;		///< average added light (red) over a field's area at most (0.21 read golden on light sand)
	const float SCALE = 0.68f;		///< all glow particles x this
	const float GREEN = 0.72f;		///< green x this, blue x BLUE: deep orange even on light sand (0.80 / 0.50 before the tint was applied)
	const float BLUE = 0.45f;
	const int TEX = 64;			///< the picture's size
	const int MAX_SYSTEMS = 96;		///< glow systems looked at per frame (more are drawn with the gain 1 x SCALE)

	inline bool containsNoCase(const char* s, const char* what)
	{
		if (s == 0 || what == 0)
			return false;
		const size_t n = strlen(what);
		for (; *s != 0; ++s)
		{
			size_t i = 0;
			while (i < n && s[i] != 0 && tolower((unsigned char)s[i]) == tolower((unsigned char)what[i]))
				++i;
			if (i == n)
				return true;
		}
		return false;
	}

	/// Is this particle system a nuclear ground glow? Its template name, picture name, additive, laid on the ground, and the
	/// brightest of its colour keys (r, g, b in 0..1) is warm (orange / yellow: red the strongest, blue the weakest).
	inline bool classify(const char* templateName, const char* pictureName, bool additive, bool groundAligned, float r, float g, float b)
	{
		if (!additive || !groundAligned || !containsNoCase(pictureName, "EXPuddle"))
			return false;
		const bool nuclear = containsNoCase(templateName, "Radiation")
			|| (containsNoCase(templateName, "Nuke") && containsNoCase(templateName, "Contamination"));
		if (!nuclear)
			return false;
		return r > 0.2f && r >= g && g >= b;
	}

	/// How bright a puddle is drawn by where it sits in its field: q = distance from the field's middle / the field's radius.
	/// The game scatters puddles at a random distance (so they are densest in the middle): dimmer there, full from 0.7 out.
	inline float placeWeight(float q)
	{
		if (!(q > 0.0f))
			q = 0.0f;
		const float t = q < 0.7f ? q / 0.7f : 1.0f;
		return 0.4f + 0.6f * t;
	}

	/// One puddle's share of light for the brightness limit: red x place weight x drawn picture area (world units^2).
	inline float lightShare(float red, float weight, float size)
	{
		const float h = 0.5f * SIZE_SCALE * size;
		return red * weight * 3.14159265f * h * h * KERNEL_AREA;
	}

	/// The ground a field covers: radius + a third of the drawn mean puddle size.
	inline float footprint(float radius, float meanSize)
	{
		const float rr = radius + 0.35f * SIZE_SCALE * meanSize;
		return 3.14159265f * (rr > 1.0f ? rr * rr : 1.0f);
	}

	/// The gain for a place whose overlapping glow fields add up to 'density' (sum of light share / footprint).
	inline float gainFor(float density)
	{
		return density > TARGET ? TARGET / density : 1.0f;
	}

	/// Do two fields overlap enough to share one brightness limit?
	inline bool overlaps(float ax, float ay, float ar, float bx, float by, float br)
	{
		const float dx = ax - bx, dy = ay - by;
		const float m = 0.6f * (ar > br ? ar : br);
		return dx * dx + dy * dy <= m * m;
	}

	/// The picture (white, the particle's colour tints it): (1 - d^2)^2, d = distance from the middle / the radius, 0 at the rim.
	inline float texel(int x, int y)
	{
		const float c = 0.5f * (float)(TEX - 1);
		const float dx = ((float)x - c) / (0.5f * (float)TEX - 1.0f);
		const float dy = ((float)y - c) / (0.5f * (float)TEX - 1.0f);
		const float d2 = dx * dx + dy * dy;
		if (d2 >= 1.0f)
			return 0.0f;
		const float f = 1.0f - d2;
		return f * f;
	}
}
