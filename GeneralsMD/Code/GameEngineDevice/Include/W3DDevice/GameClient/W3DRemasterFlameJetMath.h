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

// 0 Hour Remastered (flamethrower, part of the RemasterNewFire switch): the plain sums of the Dragon Tank's fire.
//
// DRAWING ONLY. A real flamethrower throws a thin, white-hot rope of burning fuel that widens, tears into rolling orange fire
// and ends in a burning splash with dark smoke. The game marks its stream with invisible shots, one every 4 logic frames; here
// the fire between two shots is a row of puffs that travel WITH the shots, so the jet flows, has no gaps and always points where
// it is thrown. Hit, drips, smoke and fire wall are the game's own particles with another picture, colour, drawn size and
// drawn place. Nothing is written back to the game, no game random numbers (hashes only).
// One picture, 8 x 8 cells (ZHR_FlameJet), and the same shapes in black napalm's blue (ZHR_FlameJetBlue).

#pragma once

#include "W3DDevice/GameClient/W3DRemasterNewFireMath.h"

namespace ZHRJet
{
using namespace ZHRFire;

const int CELLS_LOG2 = 3, JET_CELL = 128, JET_ATLAS = JET_CELL << CELLS_LOG2;	// 1024 x 1024
enum Cell { CELL_ROPE = 0, CELL_SMOKE = 4, CELL_GLOW = 7, CELL_TONGUE = 8, CELL_BILLOW = 24, CELL_FLAME = 48 };
const int ROPES = 4, SMOKES = 3, TONGUES = 4, TONGUE_AGES = 4, BILLOWS = 3, BILLOW_AGES = 8, FLAME_AGES = 16;

/// Which part of the flamethrower a particle system is (by its exact name; 0 = none of them)
enum Role { ROLE_NONE = 0, ROLE_NOZZLE, ROLE_JET, ROLE_HAZE, ROLE_HIT, ROLE_SPRAY, ROLE_WALL };

inline bool same(const char* a, const char* b)
{
	while (*a != 0 && lower(*a) == lower(*b))
	{
		++a;
		++b;
	}
	return *a == 0 && *b == 0;
}

inline Role roleOf(const char* name, bool* blue)
{
	static const struct { const char* name; Role role; } parts[] = {
		{ "FlameThrowerTrail01", ROLE_NOZZLE }, { "FlameThrowerTrail02", ROLE_JET }, { "FlameThrowerTrail03", ROLE_HAZE },
		{ "FlamethrowerTarget", ROLE_HIT }, { "FlameThrowerSpray", ROLE_SPRAY } };
	*blue = false;
	if (name == nullptr || lower(name[0]) != 'f')
		return ROLE_NONE;
	if (same(name, "FireWallSegmentSystem"))
		return ROLE_WALL;
	*blue = true;
	if (same(name, "FireWallSegmentUpgradedSystem"))
		return ROLE_WALL;
	for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i)
	{
		if (!starts(name, parts[i].name))
			continue;
		size_t n = 0;
		while (parts[i].name[n] != 0)
			++n;
		*blue = same(name + n, "Upgraded");
		if (*blue || name[n] == 0)
			return parts[i].role;
	}
	*blue = false;
	return ROLE_NONE;
}

// ------------------------------------------------------------------------------------------------------------- the picture
/// Burning fuel: soot-dark red, orange, yellow, white-hot
inline void fuelColour(float t, float* rgb)
{
	static const float key[6][4] = {
		{ 0.00f, 0.00f, 0.00f, 0.00f }, { 0.18f, 0.30f, 0.055f, 0.012f }, { 0.40f, 0.86f, 0.27f, 0.035f },
		{ 0.62f, 1.00f, 0.50f, 0.085f }, { 0.82f, 1.00f, 0.80f, 0.33f }, { 1.00f, 1.00f, 0.97f, 0.82f } };
	t = clamp01(t);
	int i = 0;
	while (i < 4 && t > key[i + 1][0])
		++i;
	const float f = (t - key[i][0]) / (key[i + 1][0] - key[i][0]);
	for (int c = 0; c < 3; ++c)
		rgb[c] = mix(key[i][c + 1], key[i + 1][c + 1], f);
}

/// Black napalm: near-black violet, violet-blue, pale blue, white-hot
inline void blueColour(float t, float* rgb)
{
	static const float key[6][4] = {
		{ 0.00f, 0.00f, 0.00f, 0.00f }, { 0.18f, 0.085f, 0.030f, 0.24f }, { 0.40f, 0.34f, 0.17f, 0.86f },
		{ 0.62f, 0.55f, 0.41f, 1.00f }, { 0.82f, 0.78f, 0.74f, 1.00f }, { 1.00f, 0.97f, 0.94f, 1.00f } };
	t = clamp01(t);
	int i = 0;
	while (i < 4 && t > key[i + 1][0])
		++i;
	const float f = (t - key[i][0]) / (key[i + 1][0] - key[i][0]);
	for (int c = 0; c < 3; ++c)
		rgb[c] = mix(key[i][c + 1], key[i + 1][c + 1], f);
}

/// One texel of one cell: heat 0..1 (picks the colour), cover 0..1. u, v -1..1; ropes and tongues fly towards +u, flames stand
/// with their tip at v = -1.
inline void field(int cell, float u, float v, float* heat, float* cover)
{
	*heat = *cover = 0.0f;
	const float r = sqrtf(u * u + v * v);
	if (cell == CELL_GLOW)
	{
		const float g = clamp01(1.0f - r);
		*heat = g * g * (3.0f - 2.0f * g);	// the caller colours it by itself
		return;
	}
	float body = 0.0f, h = 0.0f, a = 0.0f;
	if (cell < CELL_SMOKE)
	{
		// a rope of fuel: long, thin, white in the middle, frayed sideways
		const float s = 5.0f + 9.3f * (float)cell;
		const float wob = (fbm(u * 1.5f + s, s * 0.7f, 0.0f, 2) - 0.5f) * 0.38f;
		const float ends = smooth(-1.0f, -0.35f, u) * (1.0f - smooth(0.35f, 1.0f, u));
		const float fray = fbm(u * 2.6f + s, v * 2.2f + s, 2.0f, 4);
		const float across = fabsf(v - wob) / (0.70f * (0.45f + 1.05f * fray));
		body = (1.0f - smooth(0.30f, 1.0f, across)) * ends;
		const float streak = fbm(u * 1.9f + s, (v - wob) * 7.5f + s, 4.0f, 3);
		h = body * (0.66f + 0.46f * streak) * (1.18f - 0.50f * clamp01(across));
		a = 0.85f * smooth(0.0f, 0.45f, h);
	}
	else if (cell < CELL_GLOW)
	{
		const float s = 71.0f + 13.7f * (float)cell;
		const float n = fbm(u * 1.9f + s, v * 1.9f - s, 1.0f, 5);
		const float rr = r + (n - 0.5f) * 0.95f;
		a = (1.0f - smooth(0.15f, 0.88f, rr)) * (0.55f + 0.75f * fbm(u * 3.6f - s, v * 3.6f + s, 5.0f, 4));
		*cover = clamp01(a) * (1.0f - smooth(0.84f, 0.98f, r));
		return;
	}
	else if (cell < CELL_BILLOW)
	{
		// a tongue of fire thrown forward: thick rolling head, licks trailing behind it, tearing open with age
		const int variant = (cell - CELL_TONGUE) / TONGUE_AGES;
		const float t = (float)((cell - CELL_TONGUE) % TONGUE_AGES) / (float)(TONGUE_AGES - 1);
		const float s = 113.0f + 17.9f * (float)variant;
		const float wx = fbm(u * 1.6f + s, v * 1.9f, t * 0.7f, 3) - 0.5f, wy = fbm(u * 1.4f - s, v * 1.8f + s, t * 0.7f + 3.0f, 3) - 0.5f;
		const float pu = u + wx * 0.55f, pv = v + wy * (0.42f + 0.30f * t);
		const float along = clamp01((u + 1.0f) * 0.5f);
		const float width = (0.16f + 0.62f * smooth(0.02f, 0.62f, along)) * sqrtf(1.0f - smooth(0.66f, 0.99f, along));
		const float lick = fbm(pu * 2.1f - t * 0.8f + s, pv * 4.4f + s, t * 1.1f, 4);
		const float across = fabsf(pv) / (width * (0.55f + 0.95f * lick) + 0.001f);
		body = (1.0f - smooth(0.40f, 1.0f, across)) * smooth(0.0f, 0.22f, along);
		const float gaps = fbm(pu * 2.7f + 31.0f, pv * 4.6f + s, t * 1.4f + 5.0f, 4);
		const float open = 0.30f + 0.22f * t;
		body *= smooth(open, open + 0.22f, gaps + 0.42f * (1.0f - clamp01(across)) * (1.0f - 0.45f * t));
		const float vein = fabsf(fbm(pu * 3.0f + 7.0f, pv * 3.7f - s, t * 1.5f, 4) - 0.5f) * 2.0f;
		h = body * (0.60f + 0.42f * smooth(0.02f, 0.40f, vein)) * (1.16f - 0.42f * clamp01(across)) * (1.0f - 0.36f * t);
		a = body * (0.80f * smooth(0.02f, 0.40f, h) + 0.10f * t);
	}
	else if (cell < CELL_FLAME)
	{
		// rolling, billowing fire: lumps with cooler creases, from white-hot to torn dark red and soot
		const int variant = (cell - CELL_BILLOW) / BILLOW_AGES;
		const float t = (float)((cell - CELL_BILLOW) % BILLOW_AGES) / (float)(BILLOW_AGES - 1);
		const float s = 211.0f + 23.3f * (float)variant, roll = t * 1.2f;
		const float wx = fbm(u * 1.6f + s, v * 1.6f - s, roll, 3) - 0.5f, wy = fbm(u * 1.6f - s, v * 1.6f + s, roll + 7.0f, 3) - 0.5f;
		const float in = 1.0f - 0.25f * t, pu = u * in + wx * 0.70f, pv = v * in + wy * 0.70f;
		const float edge = 0.74f + 0.12f * t;
		const float lumps = fbm(pu * 2.2f + s, pv * 2.2f + 23.0f, roll * 1.2f, 4);
		const float rr = r + (lumps - 0.5f) * (0.75f + 0.35f * t);
		body = 1.0f - smooth(edge - 0.34f, edge, rr);
		const float vein = fabsf(fbm(pu * 2.9f + 31.0f, pv * 2.9f + s, roll * 1.5f, 4) - 0.5f) * 2.0f;
		const float crease = smooth(0.02f, 0.26f + 0.26f * t, vein);
		h = body * (0.50f + 0.50f * crease) * (0.72f + 0.55f * lumps) * (1.0f - 0.35f * smooth(0.0f, edge, rr)) * (1.10f - 0.80f * powf(t, 0.85f));
		const float torn = smooth(0.32f + 0.14f * t, 0.60f, fbm(pu * 2.7f + 57.0f, pv * 2.7f + s, roll * 1.8f, 4) + 0.42f * (1.0f - t * t));
		body *= mix(1.0f, torn, smooth(0.25f, 0.9f, t));
		h *= mix(1.0f, torn, smooth(0.25f, 0.9f, t));
		a = body * (0.78f * smooth(0.02f, 0.42f, h) + 0.34f * smooth(0.45f, 1.0f, t) * (1.0f - 0.7f * crease));
	}
	else
	{
		// a standing flame of burning fuel: a ragged, hot, solid foot (its neighbours run into it), licks that climb and tear off
		const float t = (float)(cell - CELL_FLAME) / (float)(FLAME_AGES - 1);
		const float climb = t * 1.5f;
		const float foot = 0.90f - 0.30f * u * u - 0.26f * fbm(u * 4.2f + 401.0f, t * 1.3f, 3.0f, 3);
		const float up = clamp01((foot - v) / 1.70f);
		const float sway = fbm(u * 1.2f + 301.0f, v * 1.0f + climb * 1.6f, t * 1.4f, 3) - 0.5f;
		const float uu = u + sway * (0.10f + 0.90f * up);
		const float tongue = fbm(uu * 4.4f + 313.0f, v * 0.80f + climb * 2.0f, t * 2.0f, 4);
		const float width = 0.98f * powf(1.0f - up, 0.75f) * (0.26f + 1.42f * tongue) + 0.001f;
		const float across = fabsf(uu) / width;
		const float shape = (1.0f - smooth(0.35f, 1.0f, across)) * smooth(0.0f, 0.13f, up);
		const float gaps = fbm(uu * 5.2f + 357.0f, v * 1.3f + climb * 2.9f, t * 2.4f, 4);
		const float open = 0.38f + 0.12f * t;
		body = shape * smooth(open, open + 0.18f, gaps + 0.60f * (1.0f - up) * (1.0f - up));
		const float lick = fbm(uu * 6.5f + 303.0f, v * 1.5f + climb * 3.3f, t * 2.6f, 4);
		h = body * (0.27f + 0.86f * smooth(0.22f, 0.80f, lick)) * (1.25f - 0.70f * up) * (1.0f - 0.30f * clamp01(across)) * (1.0f - 0.22f * t);
		h = h > 0.20f * body ? h : 0.20f * body;
		a = body * (0.70f + 0.24f * smooth(0.45f, 0.05f, up)) * smooth(0.02f, 0.30f, h);	// (most solid at its foot)
	}
	// nothing touches the cell's edge (the cells sit side by side)
	const float ex = fabsf(u) > fabsf(v) ? fabsf(u) : fabsf(v);
	const float rim = 1.0f - smooth(0.86f, 0.98f, ex);
	*heat = clamp01(h * rim);
	*cover = clamp01(a * rim);
}

/// The texel's drawn colour, "glow plus cover" (premultiplied)
inline void colourOf(int cell, float heat, float cover, bool blue, float* out)
{
	if (cell == CELL_GLOW)
	{
		out[0] = heat * (blue ? 0.34f : 1.00f);
		out[1] = heat * (blue ? 0.24f : 0.46f);
		out[2] = heat * (blue ? 1.00f : 0.13f);
		out[3] = 0.0f;
		return;
	}
	if (cell >= CELL_SMOKE && cell < CELL_GLOW)
	{
		out[0] = cover * (blue ? 0.095f : 0.115f);
		out[1] = cover * (blue ? 0.085f : 0.095f);
		out[2] = cover * (blue ? 0.115f : 0.080f);
		out[3] = cover;
		return;
	}
	if (blue)
		blueColour(heat, out);
	else
		fuelColour(heat, out);
	out[3] = cover;
}

// ---------------------------------------------------------------------------------------------------------- what is drawn
struct Puff
{
	float pos[3];
	float axis[3];	///< half of its length, along the way it is stretched (0 0 0 = a plain square turned by "turn")
	float size;		///< full width (across the axis); below 0 with a turned-round axis = the picture mirrored
	float rgba[4];
	unsigned char cell, turn;
};

inline void set3(float* o, float x, float y, float z) { o[0] = x; o[1] = y; o[2] = z; }
inline void tint(Puff& p, float light, float cover) { p.rgba[0] = p.rgba[1] = p.rgba[2] = light; p.rgba[3] = cover; }
/// A dying flame turns red (black napalm: deep blue) instead of just paler
inline void cooling(Puff& p, float k, bool blue)
{
	// (never quite white: a half see-through white patch over the ground looks grey)
	p.rgba[blue ? 0 : 1] *= blue ? 0.70f + 0.20f * k : 0.60f + 0.34f * k;
	p.rgba[blue ? 1 : 2] *= blue ? 0.70f + 0.26f * k : 0.34f + 0.36f * k;
}
inline float rnd(unsigned id, int k) { return hash01((int)id, k, 77); }

/// One invisible shot of the stream as the drawing knows it
struct Shot
{
	unsigned id;
	float from[3];		///< where it left the muzzle
	float at[3];		///< where it is drawn now (a shot that has hit flies on in thought: the fire behind it still has to arrive)
	float dir[3];		///< the way it flies
	float step;			///< how far it flies in one logic frame
	bool hit;
	float end[3];		///< where it hit
	float gap;			///< logic frames until the next shot left
	float shift[3];		///< from where the game let it go to the mouth of the DRAWN barrel (the game's tank stands level, the drawn one tilts)
	float lead[3];		///< from its way to the way the drawn barrel points
	float bend;			///< over how much of the flight the drawn jet comes back to its real path
};

/// How far the drawn jet is beside the shots' real path, d in front of the barrel's mouth: at the mouth of the drawn barrel it
/// leaves the way the barrel points, then it comes back smoothly (all zero on level ground).
inline void muzzleShift(const Shot& s, float d, float* out)
{
	const float t = clamp01(d / s.bend), u = 1.0f - t;
	const float place = (1.0f + 2.0f * t) * u * u, way = t * u * u * s.bend;
	for (int c = 0; c < 3; ++c)
		out[c] = s.shift[c] * place + s.lead[c] * way;
}

const int SHOT_FRAMES = 4;			///< the weapon's rhythm: a shot every 4 logic frames
const int PUFFS_PER_SHOT = 9;		///< at most (rope 3, tongues 4, billows 2)
const float MUZZLE_BACK = 3.0f;		///< the first drawn place of a shot is this far in front of the barrel's mouth

/// The fire between shot s and the one after it (next = null: none yet, or the stream was cut there). Returns puffs written.
inline int jetPuffs(const Shot& s, const Shot* next, bool blue, Puff* out)
{
	float tail[3];
	for (int c = 0; c < 3; ++c)
		tail[c] = next ? next->at[c] : s.at[c] - s.dir[c] * s.step * (float)SHOT_FRAMES;
	float way[3] = { s.at[0] - tail[0], s.at[1] - tail[1], s.at[2] - tail[2] };
	const float len = sqrtf(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
	// farther apart than the shots' own speed explains: the barrel swung round between them, no fire across
	const float most = 1.15f * s.step * s.gap + 5.0f;
	if (len < 0.5f || len > (most > 45.0f ? most : 45.0f))
		return 0;
	for (int c = 0; c < 3; ++c)
		way[c] /= len;
	// sideways, level with the ground
	float side[3] = { -way[1], way[0], 0.0f };
	const float sl = sqrtf(side[0] * side[0] + side[1] * side[1]);
	if (sl > 0.01f)
	{
		side[0] /= sl;
		side[1] /= sl;
	}
	else
		set3(side, 1.0f, 0.0f, 0.0f);

	int n = 0;
	for (int k = 0; k < PUFFS_PER_SHOT; ++k)
	{
		const int layer = k < 3 ? 0 : (k < 7 ? 1 : 2), of = layer == 0 ? 3 : (layer == 1 ? 4 : 2), i = layer == 0 ? k : (layer == 1 ? k - 3 : k - 7);
		const float f = ((float)i + 0.15f + 0.7f * rnd(s.id, k)) / (float)of;
		Puff p;
		float d = MUZZLE_BACK, over = -1.0f;
		for (int c = 0; c < 3; ++c)
		{
			p.pos[c] = s.at[c] + (tail[c] - s.at[c]) * f;
			d += (p.pos[c] - s.from[c]) * s.dir[c];
		}
		if (d < 0.4f)
			continue;	// still in the barrel
		if (s.hit)
		{
			over = 0.0f;
			for (int c = 0; c < 3; ++c)
				over += (p.pos[c] - s.end[c]) * s.dir[c];
			if (over > 2.0f)
				continue;	// it has arrived: the hit takes over
		}
		const float far01 = clamp01(d / 68.0f);
		const float r1 = rnd(s.id, k + 20), r2 = rnd(s.id, k + 40), r3 = rnd(s.id, k + 60);
		float half, light, cover, stray, rise;
		if (layer == 0)
		{
			// the rope: white-hot, thin, gone by two thirds of the way
			light = 1.0f - smooth(0.50f, 0.95f, far01);
			if (light <= 0.02f)
				continue;
			p.size = 3.6f + 8.0f * far01;
			half = 8.5f;
			cover = 0.90f * light;
			stray = 0.5f * far01;
			rise = 0.0f;
			p.cell = (unsigned char)(CELL_ROPE + (int)(r3 * 3.999f));
		}
		else if (layer == 1)
		{
			// tongues around it: they widen, tear and curl upwards the farther they are
			light = smooth(0.02f, 0.16f, far01) * (1.0f - 0.10f * far01);
			p.size = 5.0f + 18.0f * powf(far01, 0.85f) * (0.75f + 0.5f * r3);
			half = p.size * (1.10f - 0.42f * far01);
			cover = 1.10f * light;
			stray = 4.6f * far01;
			rise = 1.6f * far01 * far01;
			int age = (int)(far01 * 3.2f + r2 * 0.9f - 0.3f);
			age = age < 0 ? 0 : (age > TONGUE_AGES - 1 ? TONGUE_AGES - 1 : age);
			p.cell = (unsigned char)(CELL_TONGUE + (int)(rnd(s.id, k + 80) * 3.999f) * TONGUE_AGES + age);
		}
		else
		{
			// rolling fire over the far half
			light = smooth(0.30f, 0.55f, far01);
			if (light <= 0.02f)
				continue;
			p.size = 9.0f + 13.0f * far01 * (0.7f + 0.6f * r3);
			half = 0.0f;
			cover = 1.10f * light;
			stray = 6.0f * far01;
			rise = 3.2f * far01 * far01;
			p.cell = (unsigned char)(CELL_BILLOW + (int)(r2 * 2.999f) * BILLOW_AGES + (int)(1.2f + 2.6f * far01 * r3 + far01));
		}
		if (half > 0.0f && half > d + 0.6f)
			half = d + 0.6f;	// nothing behind the barrel's mouth
		for (int c = 0; c < 3; ++c)
			p.pos[c] += side[c] * (r1 - 0.5f) * 2.0f * stray;
		p.pos[2] += (r2 - 0.32f) * 1.2f * stray + rise;
		const float bend = layer == 1 ? 0.55f * far01 * (r1 - 0.25f) : 0.0f;
		float at[3], a[3], b[3];
		muzzleShift(s, d, at);
		muzzleShift(s, d + half, a);
		muzzleShift(s, d - half, b);
		for (int c = 0; c < 3; ++c)
			p.pos[c] += half > 0.0f ? (a[c] + b[c]) * 0.5f : at[c];	// (both its ends lie on the bent jet)
		set3(p.axis, way[0] * half + (a[0] - b[0]) * 0.5f, way[1] * half + (a[1] - b[1]) * 0.5f, (way[2] + bend) * half + (a[2] - b[2]) * 0.5f);
		p.turn = (unsigned char)(r1 * 255.0f);
		if (over > -5.0f)	// fades into the hit
		{
			const float left = clamp01((2.0f - over) / 7.0f);
			light *= left;
			cover *= left;
		}
		const float thin = 1.0f - 0.62f * smooth(0.50f, 0.88f, far01);	// what is burning stays visible
		tint(p, light * (0.35f + 0.65f * thin), cover * thin);
		if (layer != 0)	// the rope alone is white-hot
		{
			p.rgba[blue ? 0 : 1] *= 0.94f;
			p.rgba[blue ? 1 : 2] *= blue ? 0.94f : 0.65f;
		}
		out[n++] = p;
	}
	return n;
}

const float SMOKE_FRAMES = 66.0f;	///< how many logic frames the smoke of a hit lasts

/// The dark smoke that a shot leaves where it hit: rises, spreads and thins. frames = logic frames since the hit.
inline bool smokePuff(const Shot& s, float frames, bool soft, Puff& p)
{
	const float a = frames / SMOKE_FRAMES;
	if (!s.hit || a <= 0.0f || a >= 1.0f || (s.id & 1u) != 0)	// every other shot
		return false;
	const float k = (soft ? 0.27f : 0.20f) * smooth(0.10f, 0.34f, a) * (1.0f - smooth(0.42f, 1.0f, a));
	for (int c = 0; c < 3; ++c)
		p.pos[c] = s.end[c] + (rnd(s.id, 90 + c) - 0.5f) * 11.0f;
	p.pos[0] += 7.0f * a;
	p.pos[1] += 4.0f * a;
	p.pos[2] += 9.0f + 34.0f * a;
	set3(p.axis, 0.0f, 0.0f, 0.0f);
	p.size = 13.0f + 24.0f * a;
	p.cell = (unsigned char)(CELL_SMOKE + (int)(rnd(s.id, 95) * 2.999f));
	p.turn = (unsigned char)(rnd(s.id, 96) * 255.0f + 20.0f * a);
	tint(p, k, k);
	return true;
}

/// The camera the picture is drawn with
struct View
{
	float right[3], up[3];
	bool soft;		///< soft particles are on (fire fades where it touches a unit; without them it would cover the unit)
	float away[2];	///< level with the ground, away from the camera
};

/// One of the game's own particles of the flamethrower. in p: its place (pos), its drawn size (size), its turn; velocity per
/// particle frame, age 0..1, glow = the brightest of the game's colour (0..1), ground = the ground's height below it.
/// Returns false = not drawn.
inline bool particlePuff(Role role, Puff& p, const float* vel, float age, float glow, unsigned id, const View& view, float ground, bool blue)
{
	const float r0 = rnd(id, 1), r1 = rnd(id, 2), r2 = rnd(id, 3), full = p.size;
	set3(p.axis, 0.0f, 0.0f, 0.0f);
	switch (role)
	{
	case ROLE_NOZZLE:
		p.cell = CELL_GLOW;
		p.size = full * 1.7f;
		tint(p, 0.38f * clamp01(glow * 1.6f), 0.0f);
		return true;

	case ROLE_HAZE:
		// the game's huge faint glow squares (most of the classic stream's cost): a third stay, as a smaller warm glow
		if (id % 3u != 0)
			return false;
		p.cell = CELL_GLOW;
		p.size = 36.0f;
		tint(p, glow * 1.4f, 0.0f);
		return true;

	case ROLE_JET:
		// a stream particle whose shot the drawing does not know (started by hand or by a mod): a small rolling fire
		p.cell = (unsigned char)(CELL_BILLOW + (int)(r2 * 2.999f) * BILLOW_AGES + (int)(age * 5.0f + r1));
		p.turn = (unsigned char)(r0 * 255.0f);
		tint(p, glow, 0.8f * glow);
		return true;

	case ROLE_HIT:
	{
		// the splash: fire thrown outwards from the hit, rolling up as it burns out
		const float ang = r0 * 6.2831853f, out = (1.5f + 8.5f * sqrtf(age)) * (0.35f + 0.65f * r1);
		// what burns must stay visible: the splash stands behind it as the player sees it, and is see-through
		const float back = (view.soft ? 6.0f : 9.0f) * (0.45f + 0.55f * r2);
		// the game's splash flies on far through its target (12 frames, slowed by about 0.87 each): drawn nearer to where it
		// struck, most of all when it flies at the player and would hide what is behind it
		const float speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1]) + 0.001f;
		const float at = clamp01(-(vel[0] * view.away[0] + vel[1] * view.away[1]) / speed);
		const float pull = (0.25f + 0.55f * at) * (powf(0.87f, -12.0f * age) - 1.0f) / 0.13f;
		p.pos[0] += cosf(ang) * out + view.away[0] * back - vel[0] * pull;
		p.pos[1] += sinf(ang) * out + view.away[1] * back - vel[1] * pull;
		p.pos[2] += (r2 - 0.55f) * 6.0f + 9.0f * age * age;
		if (p.pos[2] < ground + 1.5f)
			p.pos[2] = ground + 1.5f;
		const float k = smooth(0.0f, 0.12f, age) * (1.0f - smooth(0.62f, 1.0f, age)) * (1.0f - 0.65f * at * smooth(0.20f, 0.60f, age));
		int frame = (int)(age * age * 4.6f + r1 * 1.3f);	// hot for the first half, then it burns out
		frame = frame > BILLOW_AGES - 1 ? BILLOW_AGES - 1 : frame;
		p.size = full * (0.40f + 0.42f * sqrtf(age)) * (0.8f + 0.4f * r2) * (view.soft ? 0.74f : 0.64f);
		if (id % 4u == 0)	// licks standing up out of the splash
		{
			p.cell = (unsigned char)(CELL_FLAME + (int)(age * 12.0f + r1 * 3.0f));
			for (int c = 0; c < 3; ++c)
			{
				p.pos[c] += view.up[c] * p.size * 0.30f;
				p.axis[c] = view.right[c] * p.size * 0.42f;
			}
			p.size *= 1.25f;
		}
		else
		{
			p.cell = (unsigned char)(CELL_BILLOW + (int)(r2 * 2.999f) * BILLOW_AGES + frame);
			p.turn = (unsigned char)(r0 * 255.0f + age * 26.0f * (r1 - 0.5f));
		}
		tint(p, (view.soft ? 0.88f : 0.74f) * k, (view.soft ? 0.66f : 0.46f) * k);
		cooling(p, k, blue);
		return k > 0.01f;
	}

	case ROLE_SPRAY:
	{
		// burning drops flung out of the splash, falling in an arc
		const float fall = 13.0f * age * age;
		float vx = vel[0], vy = vel[1], vz = vel[2] - 1.3f * age;
		p.pos[2] -= fall;
		if (p.pos[2] < ground + 0.4f)
			return false;
		const float len = sqrtf(vx * vx + vy * vy + vz * vz) + 0.001f, half = 1.8f - 0.9f * age;
		set3(p.axis, vx / len * half, vy / len * half, vz / len * half);
		p.cell = (unsigned char)(CELL_ROPE + (id & 3u));
		p.size = 1.3f - 0.5f * age;
		const float k = 1.0f - smooth(0.55f, 1.0f, age);
		tint(p, 0.9f * k, 0.7f * k);
		p.rgba[blue ? 0 : 1] *= 0.55f;	// orange (blue) hot, not white
		p.rgba[blue ? 1 : 2] *= blue ? 0.45f : 0.20f;
		return true;
	}

	case ROLE_WALL:
	{
		// burning fuel on the ground: flames with their feet on it, tall ones and low broad ones
		const float k = smooth(0.0f, 0.12f, age) * (1.0f - smooth(0.80f, 1.0f, age));
		if (k <= 0.01f)
			return false;
		// an old flame burns low before it goes out; it does not turn into a big pale ghost
		const float low = 1.0f - 0.45f * smooth(0.55f, 1.0f, age);
		p.pos[2] = ground + (p.pos[2] - ground) * 0.10f * age;
		const float in = (r2 - 0.5f) * 9.0f;	// not all in one line
		p.pos[0] += view.away[0] * in;
		p.pos[1] += view.away[1] * in;
		const bool wide = rnd(id, 4) < 0.30f;	// a third of them low and broad: the burning fuel between the tall ones
		const int frame = (int)(age * 13.0f + r1 * 3.0f);
		p.cell = (unsigned char)(CELL_FLAME + (frame > FLAME_AGES - 1 ? FLAME_AGES - 1 : frame));
		p.size = full * (wide ? 0.46f + 0.18f * r2 : 0.62f + 0.55f * r2) * low;	// different heights
		const float half = full * (wide ? 0.44f : 0.36f + 0.10f * r0) * (r1 < 0.5f ? -1.0f : 1.0f);
		for (int c = 0; c < 3; ++c)
		{
			p.pos[c] += view.up[c] * p.size * 0.42f;
			p.axis[c] = view.right[c] * half;
		}
		if (r1 < 0.5f)
			p.size = -p.size;	// half of them mirrored (axis and size both turned round)
		tint(p, k, k);
		cooling(p, k, blue);
		return true;
	}
	default:
		return false;
	}
}

} // namespace ZHRJet
