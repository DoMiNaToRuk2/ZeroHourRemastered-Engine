// 0 Hour Remastered (RemasterGlowTracers): the sums behind the glowing bullet tracers. Drawing only.
//
// A classic tracer is one thin flat-coloured box flying from the muzzle towards the target. With the switch on the box keeps
// its place, speed, length and life exactly (those come from the game's data and are not changed here), and
//   - its colour is pushed towards white-hot, and
//   - a soft streak of light is drawn over it: a camera-facing strip, white-hot along its middle, the tracer's own colour
//     (a warm amber for the white / grey / tan ones) at its sides, fading to nothing at its edges and along a tail behind the
//     bullet. The tail never reaches back past the muzzle. It is added to the picture (it can only brighten), so it goes
//     above "white" in the HDR picture and the bloom picks it up.
// Plain C++ with no engine headers, so the offline self-test (gt_selftest.cpp) compiles this very file. No random numbers.

#pragma once

#include <math.h>

namespace RemasterGlowTracers
{
	struct Color
	{
		float r, g, b;
	};

	struct Vertex
	{
		float x, y, z;
		unsigned int argb;	// D3DCOLOR; additive, so alpha is not used (kept 0xFF)
	};

	// The streak, as multiples of the classic tracer's own length and width.
	const float GLOW_LENGTH = 2.0f;				// the streak reaches this many classic lengths back from the bullet's nose
	const float HOT_HALF_WIDTH = 1.1f;			// half width of the white-hot middle, in classic widths
	const float GLOW_HALF_WIDTH = 3.6f;			// half width of the whole soft streak, in classic widths
	const float GLOW_HALF_WIDTH_MIN = 0.7f;		// world units: never thinner than this (a 0.3 wide tracer would vanish)
	const float GLOW_HALF_WIDTH_MAX = 1.8f;		// world units: never a fat bar (the tank shell's streak is 0.5 wide)
	const float HOT_STRENGTH = 1.0f;			// how much light the middle adds (1 = a full white on top of the core)
	const float GLOW_STRENGTH = 0.5f;			// how much light is added where the hot middle ends
	const float MID_ROW_AT = 0.5f;				// where along the tail the brightness is MID_ROW_LIGHT
	const float MID_ROW_LIGHT = 0.45f;
	const float NOSE_CAP = 0.6f;				// the rounded front: this many glow half widths past the nose
	const float HOT_WHITE = 0.65f;				// how far the core goes from its own colour to white
	const float HOT_WHITE_KEEP_HUE = 0.55f;		// a pure colour (the red veteran tracers) goes this much less far, so red stays red
	const float WARM_SAT = 0.4f;				// colours less saturated than this count as "white-ish"
	const float WARM_MIX = 0.75f;				// and get this much of the warm amber in their glow
	const float WARM_R = 1.0f, WARM_G = 0.62f, WARM_B = 0.22f;

	const int COLUMNS = 5;						// edge, hot edge, middle, hot edge, edge
	const int ROWS = 4;							// tail end, mid tail, nose, front of the cap
	const int VERTEX_COUNT = COLUMNS * ROWS;
	const int INDEX_COUNT = (COLUMNS - 1) * (ROWS - 1) * 6;

	inline float clampf(float v, float lo, float hi)
	{
		return v < lo ? lo : (v > hi ? hi : v);
	}

	inline Color mix(const Color& a, const Color& b, float t)
	{
		Color c;
		c.r = a.r + (b.r - a.r) * t;
		c.g = a.g + (b.g - a.g) * t;
		c.b = a.b + (b.b - a.b) * t;
		return c;
	}

	// The colour with its largest part brought up to 1 (a grey tracer is a white light; black counts as white).
	inline Color fullBright(const Color& in)
	{
		Color c;
		c.r = clampf(in.r, 0.0f, 1.0f);
		c.g = clampf(in.g, 0.0f, 1.0f);
		c.b = clampf(in.b, 0.0f, 1.0f);
		float m = c.r > c.g ? c.r : c.g;
		if (c.b > m)
			m = c.b;
		if (m < 0.02f)
		{
			c.r = c.g = c.b = 1.0f;
			return c;
		}
		c.r /= m;
		c.g /= m;
		c.b /= m;
		return c;
	}

	// 0 = white / grey, 1 = a pure colour.
	inline float saturation(const Color& in)
	{
		const Color c = fullBright(in);
		float lo = c.r < c.g ? c.r : c.g;
		if (c.b < lo)
			lo = c.b;
		return 1.0f - lo;
	}

	// The white-hot colour of the tracer's core and of the streak's middle.
	inline Color hotColor(const Color& in)
	{
		const Color white = { 1.0f, 1.0f, 1.0f };
		return mix(fullBright(in), white, HOT_WHITE * (1.0f - HOT_WHITE_KEEP_HUE * saturation(in)));
	}

	// The colour of the soft light at the streak's sides: the tracer's own hue, or a warm amber for the white-ish ones (a
	// glowing bullet is a hot ember, never a pure white light). Red tracers stay red.
	inline Color glowColor(const Color& in)
	{
		const Color full = fullBright(in);
		const Color warm = { WARM_R, WARM_G, WARM_B };
		const float s = saturation(in);
		const float t = s >= WARM_SAT ? 0.0f : (1.0f - s / WARM_SAT) * WARM_MIX;
		return mix(full, warm, t);
	}

	// How far the streak reaches back from the nose: GLOW_LENGTH classic lengths, but never past the muzzle. The classic
	// box starts with its tail at the muzzle, so the nose is at "length" and has flown "travelled" since.
	inline float streakLength(float length, float travelled)
	{
		if (length < 0.0f)
			length = 0.0f;
		if (travelled < 0.0f)
			travelled = 0.0f;
		const float want = length * GLOW_LENGTH;
		const float room = length + travelled;
		return want < room ? want : room;
	}

	inline float glowHalfWidth(float width)
	{
		return clampf(width * GLOW_HALF_WIDTH, GLOW_HALF_WIDTH_MIN, GLOW_HALF_WIDTH_MAX);
	}

	// The white-hot middle: a little wider than the classic box, never wider than a third of the streak.
	inline float hotHalfWidth(float width)
	{
		const float h = width * HOT_HALF_WIDTH;
		const float cap = glowHalfWidth(width) / 3.0f;
		return h < cap ? h : cap;
	}

	inline unsigned int packLight(const Color& c, float strength)
	{
		const unsigned int r = (unsigned int)(clampf(c.r * strength, 0.0f, 1.0f) * 255.0f + 0.5f);
		const unsigned int g = (unsigned int)(clampf(c.g * strength, 0.0f, 1.0f) * 255.0f + 0.5f);
		const unsigned int b = (unsigned int)(clampf(c.b * strength, 0.0f, 1.0f) * 255.0f + 0.5f);
		return 0xFF000000u | (r << 16) | (g << 8) | b;
	}

	// The strip's corners. tail / nose: world places of the streak's two ends; eye: the camera; fade: the tracer's own
	// opacity (1 = fresh, 0 = gone). Returns false (nothing to draw) when the streak has no length or no light.
	// Layout: row by row from the tail, COLUMNS corners a row, left edge to right edge.
	inline bool buildStreak(const float tail[3], const float nose[3], const float eye[3], float hotHalf, float glowHalf,
		const Color& hot, const Color& glow, float fade, Vertex out[VERTEX_COUNT])
	{
		if (!(fade > 0.004f) || !(glowHalf > 0.0f))	// written this way so a broken (not-a-number) opacity draws nothing
			return false;
		if (fade > 1.0f)
			fade = 1.0f;
		float ax = nose[0] - tail[0], ay = nose[1] - tail[1], az = nose[2] - tail[2];
		const float len = sqrtf(ax * ax + ay * ay + az * az);
		if (len < 1.0e-3f)
			return false;
		ax /= len;
		ay /= len;
		az /= len;
		// sideways: across the flight line and across the line of sight, so the strip faces the camera
		const float vx = eye[0] - nose[0], vy = eye[1] - nose[1], vz = eye[2] - nose[2];
		float sx = ay * vz - az * vy, sy = az * vx - ax * vz, sz = ax * vy - ay * vx;
		float sl = sqrtf(sx * sx + sy * sy + sz * sz);
		if (sl < 1.0e-4f)
		{
			// looking straight along the tracer: any direction across it will do
			if (fabsf(az) < 0.9f)
			{
				sx = ay; sy = -ax; sz = 0.0f;
			}
			else
			{
				sx = 0.0f; sy = az; sz = -ay;
			}
			sl = sqrtf(sx * sx + sy * sy + sz * sz);
		}
		sx /= sl;
		sy /= sl;
		sz /= sl;
		if (hotHalf > glowHalf)
			hotHalf = glowHalf;

		const float cap = glowHalf * NOSE_CAP;
		const float rowAt[ROWS] = { 0.0f, len * MID_ROW_AT, len, len + cap };
		const float rowLight[ROWS] = { 0.0f, MID_ROW_LIGHT, 1.0f, 0.0f };
		const float colAt[COLUMNS] = { -glowHalf, -hotHalf, 0.0f, hotHalf, glowHalf };
		for (int r = 0; r < ROWS; ++r)
		{
			const float light = rowLight[r] * fade;
			const unsigned int edge = 0xFF000000u;
			const unsigned int side = packLight(glow, GLOW_STRENGTH * light);
			const unsigned int middle = packLight(hot, HOT_STRENGTH * light);
			const unsigned int colColor[COLUMNS] = { edge, side, middle, side, edge };
			const float px = tail[0] + ax * rowAt[r], py = tail[1] + ay * rowAt[r], pz = tail[2] + az * rowAt[r];
			for (int c = 0; c < COLUMNS; ++c)
			{
				Vertex& v = out[r * COLUMNS + c];
				v.x = px + sx * colAt[c];
				v.y = py + sy * colAt[c];
				v.z = pz + sz * colAt[c];
				v.argb = colColor[c];
			}
		}
		return true;
	}

	inline void streakIndices(unsigned short out[INDEX_COUNT])
	{
		int n = 0;
		for (int r = 0; r < ROWS - 1; ++r)
		{
			for (int c = 0; c < COLUMNS - 1; ++c)
			{
				const unsigned short a = (unsigned short)(r * COLUMNS + c);
				const unsigned short b = (unsigned short)(a + 1);
				const unsigned short d = (unsigned short)(a + COLUMNS);
				const unsigned short e = (unsigned short)(d + 1);
				out[n++] = a; out[n++] = b; out[n++] = d;
				out[n++] = b; out[n++] = e; out[n++] = d;
			}
		}
	}
}
