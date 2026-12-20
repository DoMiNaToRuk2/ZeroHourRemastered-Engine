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

// 0 Hour Remastered (gas clouds: toxin / anthrax fields drawn as volumetric ground fog). Plain sums only (no engine types),
// so the offline self-test can check them. DRAWING ONLY: the game's poison fields are logic objects that fire a weapon every
// 500 ms; that weapon's FX starts one of the field particle systems below with the emission radius set to the weapon's damage
// radius. We read those (client) particle systems: where they are, how wide, what colour, and when new ones stop coming.
// No random numbers.

#pragma once

#include <math.h>
#include <string.h>
#include <ctype.h>

namespace ZHRGas
{
	enum Kind
	{
		KIND_NONE = 0,
		KIND_TOXIN,		///< PoisonFieldSmall / Medium / Large (green)
		KIND_ANTHRAX,	///< AnthraxFieldSmall / Medium / Large (anthrax beta: blue-violet)
		KIND_GAMMA,		///< GC_Chem_Anthrax...Gamma... (anthrax gamma: purple)
		KIND_RADIATION,	///< RadiationFieldSmall / Medium / Large (orange; only when radiation is handed to us)
		KIND_COUNT
	};

	// field life (logic frames, 30 a second)
	const int FADE_IN_FRAMES = 36;		///< the fog grows in over 1.2 s while the first puddles spread
	const int NEW_SYSTEM_GAP = 24;		///< the weapon fires every 15 frames; 24 without a new system = the field is gone
	const int FADE_OUT_FRAMES = 60;		///< the classic puddle particles fade over 60 frames (2 s) - so do we
	const int MAX_FIELDS = 96;

	// the fog's ground grid (gaspolish): GROUND_N x GROUND_N heights over the renderer's density box, so the fog follows slopes
	const int GROUND_N = 6;
	const float FOG_RADIUS = 0.94f;	///< the drawn fog's radius x the field's (the renderer's soft rim then ends on the field's circle)
	/// half the side of the ground grid for a field of this radius (the renderer's box: 1.08 x the drawn fog's radius)
	inline float groundHalf(float fieldRadius) { return 1.08f * FOG_RADIUS * fieldRadius; }
	/// the world offset of grid node i (0..GROUND_N-1) from the field's centre on one axis
	inline float groundNode(int i, float fieldRadius) { const float h = groundHalf(fieldRadius); return -h + (2.0f * h) * (float)i / (float)(GROUND_N - 1); }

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

	/// Which gas a particle system template is (by its name). Only the field systems (the ones the field weapons start);
	/// sprays, trails, puddles of the shells, lens flares and explosions stay classic.
	inline int classify(const char* templateName, bool withRadiation)
	{
		if (!containsNoCase(templateName, "Field") || containsNoCase(templateName, "Fire"))
			return KIND_NONE;
		if (containsNoCase(templateName, "Poison"))
			return KIND_TOXIN;
		if (containsNoCase(templateName, "Anthrax"))
			return containsNoCase(templateName, "Gamma") ? KIND_GAMMA : KIND_ANTHRAX;
		if (withRadiation && containsNoCase(templateName, "Radiation"))
			return KIND_RADIATION;
		return KIND_NONE;
	}

	// How thick the gas fog is drawn (Options.ini RemasterGasDensity / -remasterGasDensity low|medium|high|thick; default
	// Medium). The user found the first fog too hard to see through ("shrouding units inside"): Medium is clearly thinner,
	// Low a light haze, High a bit thinner than the first look, Thick = the first look (r18_1 .. merge28). Drawing only,
	// same cost at every level (only the numbers handed to the renderer change).
	enum Density { DENSITY_LOW = 0, DENSITY_MEDIUM, DENSITY_HIGH, DENSITY_THICK, DENSITY_COUNT };
	struct DensityLook
	{
		float opacity;		///< the fog's overall opacity (x the field's fade in / out)
		float density;		///< the renderer's density (optical thickness)
		float heavy;		///< how much thicker the fog is at the ground than at its top (0 = even)
		float seeThrough;	///< units / anything standing in the fog show through it this much more (1 = fully clear on them)
		float glow;			///< the glow from within x (keeps the danger colour readable when the fog is thin)
		float bottomClear;	///< the bottom ~14 units (unit height) this much thinner than the fog above (0 = even)
	};
	inline DensityLook densityLook(int level)
	{
		switch (level)
		{
		case DENSITY_LOW:		{ DensityLook l = { 0.38f, 0.24f, 0.20f, 0.90f, 1.30f, 0.75f }; return l; }
		case DENSITY_HIGH:		{ DensityLook l = { 0.72f, 0.45f, 0.40f, 0.70f, 1.05f, 0.40f }; return l; }
		case DENSITY_THICK:		{ DensityLook l = { 0.85f, 0.55f, 0.50f, 0.50f, 1.00f, 0.00f }; return l; }
		default:				{ DensityLook l = { 0.56f, 0.34f, 0.30f, 0.82f, 1.15f, 0.60f }; return l; }	// Medium
		}
	}
	/// "low" / "medium" / "high" / "thick" (or 0..3); fallback for anything else
	inline int parseDensity(const char* s, int fallback)
	{
		if (s == 0)
			return fallback;
		while (*s == ' ' || *s == '\t')
			++s;
		if (tolower((unsigned char)s[0]) == 'l' || s[0] == '0') return DENSITY_LOW;
		if (tolower((unsigned char)s[0]) == 'm' || s[0] == '1') return DENSITY_MEDIUM;
		if (tolower((unsigned char)s[0]) == 'h' || s[0] == '2') return DENSITY_HIGH;
		if (tolower((unsigned char)s[0]) == 't' || tolower((unsigned char)s[0]) == 'c' || s[0] == '3') return DENSITY_THICK;
		return fallback;
	}

	/// The billow size for a field radius: like the other fields' (0.22 x radius + 6), but never larger than a large field's
	/// (radius 140). The Anthrax Bomb's field (radius 300, the same AnthraxFieldLarge / GC_Chem_AnthraxFieldGammaLarge systems
	/// as the SCUD Storm / large fields) otherwise got billows twice as big over a 600-unit flat slab and read as a flat tinted
	/// sheet over the classic puddles - the same rolling heaps as a SCUD field now.
	inline float noiseScale(float radius)
	{
		const float n = radius * 0.22f + 6.0f;
		return n > 36.8f ? 36.8f : n;
	}

	inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

	/// Is a field system at (x, y) with this radius the same field as one we already follow?
	inline bool sameField(float fx, float fy, float fr, float x, float y, float r)
	{
		const float dx = fx - x, dy = fy - y;
		float tol = 0.35f * (fr < r ? fr : r);
		if (tol < 3.0f)
			tol = 3.0f;
		const float rr = fr > r ? fr - r : r - fr;
		return dx * dx + dy * dy <= tol * tol && rr <= 0.25f * (fr > r ? fr : r) + 0.5f;
	}

	/// How strong the fog is (0..1) at logic frame `now`: grows in from the first system, holds while new systems keep
	/// coming, then fades exactly like the last classic puddles do (60 frames after the field stopped making new ones).
	/// Returns < 0 when the field is completely gone (forget it).
	inline float strength(int now, int firstFrame, int lastNewFrame)
	{
		if (now < firstFrame)
			now = firstFrame;
		const float in = clamp01((float)(now - firstFrame + 1) / (float)FADE_IN_FRAMES);
		const int quiet = now - lastNewFrame - NEW_SYSTEM_GAP;
		if (quiet <= 0)
			return in * in * (3.0f - 2.0f * in);
		if (quiet >= FADE_OUT_FRAMES)
			return -1.0f;
		const float out = 1.0f - (float)quiet / (float)FADE_OUT_FRAMES;
		const float s = in < out ? in : out;
		return s * s * (3.0f - 2.0f * s);
	}

	/// gas2 (-remasterGasLog on): a particle system name that looks toxic (toxin, poison, anthrax, gamma, radiation, chem), logged
	/// once with whether it became a 3D cloud
	inline bool looksLikeGas(const char* name)
	{
		static const char* const words[] = { "Toxin", "Poison", "Anthrax", "Gamma", "Radiation", "Chem" };
		for (const char* w : words)
			if (containsNoCase(name, w))
				return true;
		return false;
	}

	/// gas2 (user 2026-12-19: "when toxin tractor ... died i dont think i saw cloud"): the radius the fog is drawn with. The small
	/// fields (a dying toxin tractor, toxin / anthrax shells and rockets, Scorpion / Marauder gamma shells: radius 7.5 or 12) made a
	/// fog smaller than their own classic puddle, which reaches half a particle further than the damage circle; so a small field's
	/// fog covers its puddle (radius + half the largest particle), fading to the plain radius from radius 20 to 40 (medium and
	/// large fields keep their look). Drawing only.
	inline float drawRadius(float radius, float particleSize)
	{
		const float k = clamp01((40.0f - radius) / 20.0f);
		return radius + 0.5f * (particleSize > 0.0f ? particleSize : 0.0f) * k;
	}

	/// gas2: the bottom band (units' height) that RemasterGasDensity makes thinner reaches 14 units, but never more than 0.6 x the
	/// fog's height (medium and large fields: 14, as before): the 8-unit fog of a small field lay wholly inside it and all but vanished
	inline float clearBand(float fogH)
	{
		const float b = 0.7f * fogH;
		return b < 14.0f ? b : 14.0f;
	}

	/// Fog layer height for a field radius: low and heavy (0.28 x the radius, 8..32 units - tall enough for rolling billows
	/// on its top, low enough that infantry and vehicles stay readable).
	inline float fogHeight(float radius)
	{
		float h = radius * 0.28f;
		return h < 8.0f ? 8.0f : (h > 32.0f ? 32.0f : h);
	}

	/// How strongly the fog glows from within for the map's sun brightness (the brightest diffuse channel, 0..2): 0.4 x the
	/// colour on day maps, rising to 1.0 on dark night maps (the sun-lit colour fades there and the toxic glow carries it).
	inline float glowForSun(float sunBrightness)
	{
		float t = (sunBrightness - 0.35f) / (0.8f - 0.35f);
		t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
		t = t * t * (3.0f - 2.0f * t);
		return 1.0f - 0.6f * t;
	}

	/// The renderer's sunlit and shaded colours from the fog colour. The sunlit tops are the fog colour itself (the earlier
	/// c x 0.8 + 0.2 lifted every channel toward white, and in strong sun, above all on snow maps, the Anthrax Bomb's blue
	/// read as pale grey-lavender); the shaded parts are deep.
	inline void fogLightColours(float r, float g, float b, float lit[3], float shade[3])
	{
		lit[0] = r * 0.95f + 0.03f;
		lit[1] = g * 0.95f + 0.03f;
		lit[2] = b * 0.95f + 0.03f;
		shade[0] = r * 0.3f;
		shade[1] = g * 0.3f;
		shade[2] = b * 0.3f;
	}

	/// The fog colour from the system's brightest colour key (0..1 each): the game's own hue, a little calmer (mixed 20%
	/// toward its own grey; anthrax beta a little stronger instead) and never too dark to read. glow = small self-light so it
	/// still reads at night.
	inline void fogColour(int kind, float r, float g, float b, float out[3], float* glow)
	{
		float top = r > g ? (r > b ? r : b) : (g > b ? g : b);
		if (top < 0.05f)	// no usable colour key: our defaults
		{
			if (kind == KIND_TOXIN) { r = 0.18f; g = 0.79f; b = 0.26f; }
			else if (kind == KIND_ANTHRAX) { r = 0.34f; g = 0.38f; b = 0.82f; }
			else if (kind == KIND_GAMMA) { r = 0.50f; g = 0.22f; b = 0.85f; }
			else { r = 1.0f; g = 0.66f; b = 0.32f; }
			top = r > g ? (r > b ? r : b) : (g > b ? g : b);
		}
		const float grey = (r + g + b) / 3.0f;
		// anthrax beta's key (86, 96, 209) is much greyer than the toxin green and gamma purple: in the fog it read as slate
		// grey (gaschk 2026-12-19, a real Anthrax Bomb), so it is made a little more blue instead of calmer
		const float toGrey = kind == KIND_ANTHRAX ? -0.25f : 0.2f;
		r = r + (grey - r) * toGrey;
		g = g + (grey - g) * toGrey;
		b = b + (grey - b) * toGrey;
		top = r > g ? (r > b ? r : b) : (g > b ? g : b);
		const float k = top > 0.0f ? 0.85f / top : 1.0f;	// brightest channel to 0.85
		out[0] = clamp01(r * k);
		out[1] = clamp01(g * k);
		out[2] = clamp01(b * k);
		*glow = kind == KIND_RADIATION ? 0.50f : 0.40f;	// a toxic glow from within (reads at night)
	}
}
