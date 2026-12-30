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

// 0 Hour Remastered (cloudcore track): the volumetric clouds' pure maths - the cloud description, designed defaults, key
// blending over a cloud's life, the starting-point looks (nuke mushroom, toxin, anthrax) and the quality / trim rules.
// No game headers, no device: offline-testable. Drawing only: nothing here is ever read by the game logic.

#pragma once

#include <math.h>
#include <string.h>

enum W3DRemasterCloudShape
{
	W3DREMASTER_CLOUD_FOG = 0,	///< ground-hugging layer (toxin, anthrax fields)
	W3DREMASTER_CLOUD_MUSHROOM = 1,	///< stem + cap + ground ring (nuke); small high cap = rising fireball
	W3DREMASTER_CLOUD_PUFF = 2,	///< one rounded heap (gas shell bursts, small clouds); an ellipsoid: foot z = centre - rz, height = 2 rz
	W3DREMASTER_CLOUD_TORUS = 3,	///< a ring (cap rim, ground surge): shapeParams[0] = ring middle radius (x radius), tube reaches radius
	W3DREMASTER_CLOUD_COLUMN = 4,	///< an upright column (stem): radius at the foot, shapeParams[0] x radius at the top
	W3DREMASTER_CLOUD_BLAST = 5,	///< one whole big explosion in one cheap pass (see W3DRemasterBlastMath.h)
	W3DREMASTER_CLOUD_FUELAIR = 6,	///< the Fuel Air Bomb in the same cheap pass (see W3DRemasterFuelAirMath.h)
	W3DREMASTER_CLOUD_NAPALM = 7,	///< black napalm, the enhanced looks (see W3DRemasterNapalmLookMath.h)
	W3DREMASTER_CLOUD_ALPHA = 8,	///< the Alpha Aurora's bomb, test looks (see W3DRemasterAlphaMath.h)
};

/// One cloud as the game side describes it (world units, z up). Every field blends between keys (shape comes from the first key).
struct W3DRemasterCloudDesc
{
	float x, y, z;	///< the middle of the cloud's foot (z = the ground there)
	float radius;	///< 1..5000: sideways reach
	float height;	///< 1..5000: reach above z
	int shape;	///< W3DRemasterCloudShape
	float density;	///< 0..8 (1 = designed thick smoke)
	float opacity;	///< 0..1
	float litColor[3];	///< 0..4 colour where the sun lights it
	float shadeColor[3];	///< 0..4 colour in its own shade (times the sky light)
	float glowColor[3];	///< 0..64 HDR light of a fire inside (0 = none)
	float glowRadius;	///< 0..5000 that light's reach
	float glowX, glowY, glowZ;	///< where that light sits (world)
	float noiseScale;	///< 4..5000: size of the largest billows
	float churn;	///< 0..8: how fast the billows roll (1 = designed)
	float shadow;	///< 0..1: how much it darkens the ground under it
	float seed;	///< 0..1000: another look
	float rise;	///< world units per second the billows climb through the shape (a rising column); 0 = none
	float windDrift;	///< 0..1: how much the shared client wind carries the billows (the cloud itself stays put)
	float shapeParams[6];	///< see W3DRemasterClouds.h
	float scrollX, scrollY, scrollZ;	///< world units added to the billows' place (set it yourself per frame for your own roll / scroll)
	/// FOG only: the ground's height minus z on a 6 x 6 grid over x, y +- 1.08 x radius (x fastest); the fog follows it. 0 = flat.
	float ground[36];
};

/// A key of a timed cloud: at = 0..1 of its life
struct W3DRemasterCloudKey
{
	float at;
	W3DRemasterCloudDesc desc;
};

namespace ZhrCloudsMath
{

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float smooth01(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

/// The designed defaults for a shape (a grey-white cloud, lit by the map; place, size and colour still to set)
inline void defaults(W3DRemasterCloudDesc& d, int shape)
{
	memset(&d, 0, sizeof(d));
	d.radius = 100.0f;
	d.height = 60.0f;
	d.shape = shape;
	d.density = 1.0f;
	d.opacity = 1.0f;
	for (int k = 0; k < 3; ++k)
	{
		d.litColor[k] = 0.85f;
		d.shadeColor[k] = 0.55f;
	}
	d.noiseScale = 40.0f;
	d.churn = 1.0f;
	d.shadow = 0.5f;
	d.windDrift = 1.0f;
	if (shape == W3DREMASTER_CLOUD_FOG)
	{
		d.shapeParams[0] = 0.6f;	// top softness
		d.shapeParams[1] = 0.35f;	// edge softness
		d.shapeParams[2] = 0.6f;	// heaviness
	}
	else if (shape == W3DREMASTER_CLOUD_MUSHROOM)
	{
		d.height = 300.0f;
		d.radius = 150.0f;
		d.shapeParams[0] = 0.18f;	// stem radius (x radius)
		d.shapeParams[1] = 0.78f;	// cap centre height (x height)
		d.shapeParams[2] = 0.16f;	// cap half thickness (x height)
		d.shapeParams[3] = 0.62f;	// cap radius (x radius)
		d.shapeParams[4] = 0.75f;	// ground ring radius (x radius)
		d.shapeParams[5] = 0.1f;	// ground ring thickness (x height)
	}
}

/// Blends two descriptions (t 0..1); the shape and the seed come from a
inline void blend(const W3DRemasterCloudDesc& a, const W3DRemasterCloudDesc& b, float t, W3DRemasterCloudDesc& out)
{
	const float* pa = &a.x;
	const float* pb = &b.x;
	float* po = &out.x;
	// every member is a float but 'shape' (an int): blend member by member through the float view, then fix shape
	static_assert(sizeof(W3DRemasterCloudDesc) % sizeof(float) == 0, "floats only (and one int)");
	const int count = (int)(sizeof(W3DRemasterCloudDesc) / sizeof(float));
	for (int i = 0; i < count; ++i)
		po[i] = pa[i] + (pb[i] - pa[i]) * t;
	out.shape = a.shape;
	out.seed = a.seed;
}

/// The description at life fraction age (0..1) from keys sorted by 'at' (smooth between keys)
inline void evaluate(const W3DRemasterCloudKey* keys, int count, float age, W3DRemasterCloudDesc& out)
{
	if (count <= 0)
	{
		defaults(out, W3DREMASTER_CLOUD_PUFF);
		out.opacity = 0.0f;
		return;
	}
	if (count == 1 || age <= keys[0].at)
	{
		out = keys[0].desc;
		return;
	}
	for (int i = 0; i + 1 < count; ++i)
	{
		if (age <= keys[i + 1].at)
		{
			const float span = keys[i + 1].at - keys[i].at;
			const float t = span > 1e-6f ? (age - keys[i].at) / span : 1.0f;
			blend(keys[i].desc, keys[i + 1].desc, smooth01(t), out);
			return;
		}
	}
	out = keys[count - 1].desc;
}

/// Opacity factor of a timed cloud: fades in over fadeIn, out over fadeOut (fractions of its life)
inline float lifeFade(float age, float fadeIn, float fadeOut)
{
	if (!(age >= 0.0f) || age > 1.0f)
		return 0.0f;
	float f = 1.0f;
	if (fadeIn > 1e-4f && age < fadeIn)
		f = smooth01(age / fadeIn);
	if (fadeOut > 1e-4f && age > 1.0f - fadeOut)
		f *= smooth01((1.0f - age) / fadeOut);
	return f;
}

/// The drawn quality (0 low .. 2 high) from the chosen one and the RemasterAutoTrim level; -1 = classic (no clouds)
inline int trimmedQuality(int chosen, int trimLevel)
{
	if (trimLevel >= 3)
		return -1;
	int q = chosen - (trimLevel >= 2 ? 2 : trimLevel);
	return q < 0 ? 0 : (q > 2 ? 2 : q);
}

/// "low" / "medium" / "high" (or 0 / 1 / 2); fallback for anything else
inline int parseQuality(const char* s, int fallback)
{
	if (s == nullptr)
		return fallback;
	char w[16];
	int n = 0;
	for (; s[n] != 0 && n < 15; ++n)
		w[n] = (char)((s[n] >= 'A' && s[n] <= 'Z') ? s[n] - 'A' + 'a' : s[n]);
	w[n] = 0;
	if (strcmp(w, "low") == 0 || strcmp(w, "0") == 0)
		return 0;
	if (strcmp(w, "medium") == 0 || strcmp(w, "med") == 0 || strcmp(w, "1") == 0)
		return 1;
	if (strcmp(w, "high") == 0 || strcmp(w, "2") == 0)
		return 2;
	return fallback;
}

// ---------------------------------------------------------------------------------------------------
// Starting-point looks (the nuke and gas tracks tune their own; the test aid -remasterCloudTest shows these)

inline void setColor(float c[3], float r, float g, float b) { c[0] = r; c[1] = g; c[2] = b; }

/// A toxin field's ground fog (green, low, heavy) at x, y, z of the given radius
inline void toxinFog(W3DRemasterCloudDesc& d, float x, float y, float z, float radius)
{
	defaults(d, W3DREMASTER_CLOUD_FOG);
	d.x = x; d.y = y; d.z = z;
	d.radius = radius;
	d.height = radius * 0.2f + 10.0f;
	d.density = 0.75f;
	d.shapeParams[0] = 0.8f;	// a soft top
	d.shapeParams[1] = 0.5f;	// a wide soft edge
	d.shapeParams[2] = 0.8f;	// heavy: thickest at the ground
	setColor(d.litColor, 0.55f, 0.95f, 0.30f);
	setColor(d.shadeColor, 0.22f, 0.48f, 0.12f);
	setColor(d.glowColor, 0.05f, 0.14f, 0.02f);	// a faint sickly glow from within (also readable at night)
	d.glowRadius = radius * 1.2f;
	d.glowX = x; d.glowY = y; d.glowZ = z + d.height * 0.2f;
	d.noiseScale = radius * 0.6f + 10.0f;
	d.churn = 1.2f;
	d.shadow = 0.25f;
	d.windDrift = 0.6f;
}

/// An anthrax field's fog (the game's own colours: beta deeper blue, gamma purple)
inline void anthraxFog(W3DRemasterCloudDesc& d, float x, float y, float z, float radius, bool gamma)
{
	toxinFog(d, x, y, z, radius);
	if (!gamma)
	{
		setColor(d.litColor, 0.45f, 0.55f, 1.0f);
		setColor(d.shadeColor, 0.20f, 0.20f, 0.55f);
		setColor(d.glowColor, 0.04f, 0.05f, 0.16f);
	}
	else
	{
		setColor(d.litColor, 0.78f, 0.50f, 1.0f);
		setColor(d.shadeColor, 0.35f, 0.18f, 0.50f);
		setColor(d.glowColor, 0.10f, 0.04f, 0.14f);
	}
}

/// A nuke's cloud as 4 keys over its life (fireball -> mushroom -> cooling smoke -> spread and thin) at x, y, z with the cap's
/// final radius 'size' (about the radiation field's radius). keys must hold 5.
inline int nukeKeys(W3DRemasterCloudKey* keys, float x, float y, float z, float size)
{
	W3DRemasterCloudDesc d;
	defaults(d, W3DREMASTER_CLOUD_MUSHROOM);
	d.x = x; d.y = y; d.z = z;
	d.noiseScale = size * 0.35f;
	d.churn = 2.0f;
	d.shadow = 0.7f;
	d.glowX = x; d.glowY = y;
	d.windDrift = 0.3f;
	// 0: a fireball just off the ground
	W3DRemasterCloudDesc k0 = d;
	k0.radius = size * 0.55f;
	k0.height = size * 0.7f;
	k0.density = 2.0f;
	k0.rise = size * 0.25f;
	k0.shapeParams[0] = 0.12f; k0.shapeParams[1] = 0.5f; k0.shapeParams[2] = 0.42f; k0.shapeParams[3] = 0.8f; k0.shapeParams[4] = 0.5f; k0.shapeParams[5] = 0.12f;
	setColor(k0.litColor, 1.0f, 0.7f, 0.35f);
	setColor(k0.shadeColor, 0.9f, 0.35f, 0.1f);
	setColor(k0.glowColor, 14.0f, 6.0f, 1.6f);
	k0.glowRadius = size * 0.45f;
	k0.glowZ = z + k0.height * 0.5f;
	// 1: the mushroom stands, its cap still glowing inside
	W3DRemasterCloudDesc k1 = d;
	k1.radius = size * 1.0f;
	k1.height = size * 2.4f;
	k1.density = 1.6f;
	k1.rise = size * 0.12f;
	k1.shapeParams[0] = 0.14f; k1.shapeParams[1] = 0.8f; k1.shapeParams[2] = 0.15f; k1.shapeParams[3] = 0.62f; k1.shapeParams[4] = 0.62f; k1.shapeParams[5] = 0.05f;
	setColor(k1.litColor, 0.95f, 0.72f, 0.5f);
	setColor(k1.shadeColor, 0.5f, 0.3f, 0.2f);
	setColor(k1.glowColor, 4.0f, 1.4f, 0.35f);
	k1.glowRadius = size * 0.5f;
	k1.glowZ = z + k1.height * 0.8f;
	// 2: cooled to grey-brown smoke, the cap wide
	W3DRemasterCloudDesc k2 = k1;
	k2.radius = size * 1.25f;
	k2.height = size * 2.7f;
	k2.density = 1.2f;
	k2.rise = size * 0.05f;
	k2.shapeParams[0] = 0.13f; k2.shapeParams[1] = 0.82f; k2.shapeParams[2] = 0.14f; k2.shapeParams[3] = 0.66f; k2.shapeParams[4] = 0.68f; k2.shapeParams[5] = 0.045f;
	setColor(k2.litColor, 0.72f, 0.66f, 0.6f);
	setColor(k2.shadeColor, 0.36f, 0.32f, 0.3f);
	setColor(k2.glowColor, 0.0f, 0.0f, 0.0f);
	k2.glowRadius = 0.0f;
	// 3: spread out and thinning (the effect's end)
	W3DRemasterCloudDesc k3 = k2;
	k3.radius = size * 1.5f;
	k3.height = size * 2.8f;
	k3.density = 0.45f;
	k3.shapeParams[3] = 0.72f;
	k3.shapeParams[4] = 0.72f;
	keys[0].at = 0.0f;  keys[0].desc = k0;
	keys[1].at = 0.12f; keys[1].desc = k1;
	keys[2].at = 0.45f; keys[2].desc = k2;
	keys[3].at = 1.0f;  keys[3].desc = k3;
	return 4;
}

} // namespace ZhrCloudsMath
