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

/// Black napalm: dark plum, pink-violet, light pink, white-pink (the hue of the original black napalm)
inline void blueColour(float t, float* rgb)
{
	static const float key[6][4] = {
		{ 0.00f, 0.00f, 0.00f, 0.00f }, { 0.18f, 0.20f, 0.070f, 0.23f }, { 0.40f, 0.62f, 0.32f, 0.70f },
		{ 0.62f, 0.87f, 0.50f, 0.89f }, { 0.82f, 0.99f, 0.76f, 0.97f }, { 1.00f, 1.00f, 0.95f, 1.00f } };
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
		// a standing flame of burning fuel: a broad, hot foot, a few tongues of different height that lean, curl and tear off
		const float t = (float)(cell - CELL_FLAME) / (float)(FLAME_AGES - 1);
		const float climb = t * 2.1f, mid = fabsf(u);
		u += 0.14f;	// (the fire of this noise burns a little to the right: into the middle of the cell)
		const float foot = 0.92f - 0.50f * u * u - 0.36f * fbm(u * 4.3f + 401.0f, t * 1.1f, 3.0f, 3);
		const float up0 = clamp01((foot - v) / 1.72f);
		// the air rolls: what is higher is pushed about more, in round swirls that climb with the fire
		const float wx = fbm(u * 1.5f + 301.0f, v * 1.25f + climb, t * 0.8f, 3) - 0.5f;
		const float wy = fbm(u * 1.7f + 337.0f, v * 1.45f + climb, t * 0.8f + 9.0f, 3) - 0.5f;
		const float sx = fbm(u * 3.6f + 353.0f, v * 3.2f + climb * 1.7f, t * 1.2f, 3) - 0.5f;
		const float uu = u + wx * (0.12f + 1.25f * up0 * up0 + 0.25f * up0) + sx * 0.55f * up0, up = up0 + (wy * 0.75f + sx * 0.20f) * smooth(0.10f, 0.55f, up0);
		// how high the fire stands here: two or three tongues, lower towards the sides
		const float tall = (0.28f + 1.02f * smooth(0.28f, 0.72f, fbm(uu * 2.9f + 313.0f, t * 1.1f, 5.0f, 3))) * (1.0f - 0.72f * uu * uu);
		const float left = tall - up;	// distance to the flame's own edge above
		const float side = (1.0f - smooth(0.42f - 0.16f * t, 0.76f - 0.20f * t, fabsf(u) + (sx + wx) * 0.35f)) * (1.0f - smooth(0.42f, 0.80f, fabsf(u)) * smooth(0.12f, 0.36f, up0))
			* (1.0f - smooth(0.38f, 0.58f - 0.04f * t, mid));	// (no thin arms standing at the sides)
		const float shape = smooth(0.0f, 0.24f, left) * side * smooth(0.0f, 0.10f, up0);
		const float gaps = fbm(uu * 4.6f + 357.0f, up * 2.2f - climb * 1.9f, t * 1.7f, 4);
		const float open = 0.34f + 0.08f * t;
		body = shape * smooth(open, open + 0.16f, gaps + 0.55f * (1.0f - up0) * (1.0f - up0));
		// hottest in the foot, deep red in the tips; rolling lumps inside
		const float roll = fbm(uu * 6.4f + 303.0f, up * 2.6f - climb * 2.1f, t * 1.9f, 4);
		h = body * (0.30f + 0.78f * smooth(0.0f, 0.70f, left)) * (0.34f + 0.98f * smooth(0.30f, 0.66f, roll)) * (1.18f - 0.80f * up0) * (1.0f - 0.36f * t);
		h = h > 0.17f * body ? h : 0.17f * body;
		a = body * (0.66f + 0.24f * smooth(0.50f, 0.05f, up0)) * smooth(0.02f, 0.28f, h);	// (most solid at its foot)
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
		out[0] = heat * (blue ? 0.82f : 1.00f);
		out[1] = heat * (blue ? 0.36f : 0.46f);
		out[2] = heat * (blue ? 0.90f : 0.13f);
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
/// A dying flame turns red (black napalm: deeper pink-violet) instead of just paler
inline void cooling(Puff& p, float k, bool blue)
{
	// (never quite white: a half see-through white patch over the ground looks grey)
	p.rgba[1] *= blue ? 0.74f + 0.22f * k : 0.52f + 0.42f * k;
	p.rgba[2] *= blue ? 1.0f : 0.20f + 0.44f * k;
}
/// The fire wall's flames turn red before they turn faint: a faint yellow over the ground looks like mud
inline void wallFade(Puff& p, float k, bool blue)
{
	p.rgba[1] *= blue ? 1.0f : 0.46f + 0.46f * k * k;
	p.rgba[2] *= blue ? 1.0f : 0.12f + 0.40f * k * k;	// (yellow, not cream)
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
			p.rgba[1] *= blue ? 0.90f : 0.94f;
			p.rgba[2] *= blue ? 1.0f : 0.65f;
		}
		out[n++] = p;
	}
	return n;
}

const float SMOKE_FRAMES = 66.0f;	///< how many logic frames the smoke of a hit lasts

/// The dark smoke that a shot leaves: every other one where it hit, the ones between over the last third of the jet (smaller,
/// thinner). Rises, spreads and thins. frames = logic frames since the hit.
inline bool smokePuff(const Shot& s, float frames, bool soft, Puff& p)
{
	const float a = frames / SMOKE_FRAMES;
	if (!s.hit || a <= 0.0f || a >= 1.0f)
		return false;
	const float k = (soft ? 0.27f : 0.20f) * smooth(0.10f, 0.34f, a) * (1.0f - smooth(0.42f, 1.0f, a));
	if ((s.id & 1u) != 0)
	{
		float flown = 0.0f;
		for (int c = 0; c < 3; ++c)
			flown += (s.end[c] - s.from[c]) * s.dir[c];
		if (flown < 40.0f)	// a target close by: no smoke over the shooter
			return false;
		const float before = flown * (0.10f + 0.24f * rnd(s.id, 93));
		for (int c = 0; c < 3; ++c)
			p.pos[c] = s.end[c] - s.dir[c] * before + (rnd(s.id, 90 + c) - 0.5f) * 7.0f;
		p.pos[0] += 7.0f * a;
		p.pos[1] += 4.0f * a;
		p.pos[2] += 5.0f + 26.0f * a;
		set3(p.axis, 0.0f, 0.0f, 0.0f);
		p.size = 8.0f + 20.0f * a;
		p.cell = (unsigned char)(CELL_SMOKE + (int)(rnd(s.id, 95) * 2.999f));
		p.turn = (unsigned char)(rnd(s.id, 96) * 255.0f + 26.0f * a);
		tint(p, 0.80f * k, 0.80f * k);
		return true;
	}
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
	float ahead[3];	///< the way the camera looks
	float eye[3];	///< where it is
};

/// Soldiers near a flamethrower's fire must stay recognisable: a puff that would be painted over one is moved straight away from
/// the eye until it stands just behind him. On the screen it keeps its place and size (it grows by as much as it is farther
/// away), so nothing jumps; only what covers what changes. One in ten stays in front, faint: he is burning.
/// feet = n soldiers, x y z each; most = how much thinner (0..1).
/// thin = it is not moved, only made thinner there (the jet). What reaches below his feet would be cut off by the ground there:
/// it stays where it is and is made thinner too.
inline void behindSoldiers(Puff& p, const float* feet, int n, const View& view, unsigned id, bool thin, float most)
{
	float to[3] = { p.pos[0] - view.eye[0], p.pos[1] - view.eye[1], p.pos[2] - view.eye[2] };
	const float deep = to[0] * view.ahead[0] + to[1] * view.ahead[1] + to[2] * view.ahead[2];
	if (n <= 0 || deep < 20.0f)
		return;
	float ax = 0.0f, ay = 0.0f, px = 0.0f, py = 0.0f;
	for (int c = 0; c < 3; ++c)
	{
		ax += p.axis[c] * view.right[c];
		ay += p.axis[c] * view.up[c];
		px += to[c] * view.right[c];
		py += to[c] * view.up[c];
	}
	const float wide = 0.40f * fabsf(p.size), al = sqrtf(ax * ax + ay * ay);
	const float hx = al > 0.01f ? 0.8f * fabsf(ax) + wide * fabsf(ay) / al : wide, hy = al > 0.01f ? 0.8f * fabsf(ay) + wide * fabsf(ax) / al : wide;
	float push = 0.0f, over = 0.0f, below = 0.0f;
	const float tx = thin ? hx + 3.0f : 0.55f * hx, ty = thin ? hy + 5.0f : 0.75f * hy;	// (its edges are nearly clear)
	for (int i = 0; i < n; ++i)
	{
		float f[3], bz = 0.0f, bx = 0.0f, by = 0.0f;
		for (int c = 0; c < 3; ++c)
		{
			f[c] = feet[i * 3 + c] - view.eye[c];
			bz += f[c] * view.ahead[c];
		}
		const float need = bz + 2.5f - deep;
		if (need <= 0.0f || need > 50.0f)
			continue;
		f[2] += 6.0f;	// his middle
		for (int c = 0; c < 3; ++c)
		{
			bx += f[c] * view.right[c];
			by += f[c] * view.up[c];
		}
		const float k = bz / deep;
		const float dx = fabsf(px * k - bx), dy = fabsf(py * k - by), near_ = 1.0f - smooth(36.0f, 50.0f, need);
		const float w = (1.0f - smooth(hx + 3.0f, hx + 9.0f, dx)) * (1.0f - smooth(hy + 5.0f, hy + 12.0f, dy)) * near_;
		const float on = (1.0f - smooth(tx, tx + 6.0f, dx)) * (1.0f - smooth(ty, ty + 7.0f, dy)) * near_;
		const float all = need * smooth(0.0f, 0.25f, w);	// (all the way at once: half way it would still be painted over him)
		push = push > all ? push : all;
		if (w > 0.0f)	// how much of it is below his feet
		{
			const float b = clamp01((by - 6.0f * view.up[2] - (py * k - hy)) / (2.0f * hy + 0.01f));
			below = below > b ? below : b;
		}
		over = over > on ? over : on;
	}
	const bool few = rnd(id, 71) < 0.10f;
	const float dim = 1.0f - most * over * (thin ? 1.0f : (few ? 0.9f : smooth(0.0f, 0.14f, below)));
	for (int c = 0; c < 4; ++c)
		p.rgba[c] *= dim;
	if (thin || few || below > 0.14f || push <= 0.0f)
		return;
	const float k = 1.0f + push / deep;
	for (int c = 0; c < 3; ++c)
	{
		p.pos[c] = view.eye[c] + to[c] * k;
		p.axis[c] *= k;
	}
	p.size *= k;
}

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
		if (id % 4u == 0)	// licks standing up out of the splash (they grow out of it: never one tongue alone)
		{
			p.size *= 0.45f + 0.55f * smooth(0.05f, 0.40f, age);
			p.cell = (unsigned char)(CELL_FLAME + (int)(age * 11.0f + r1 * 4.0f));
			for (int c = 0; c < 3; ++c)
			{
				p.pos[c] += view.up[c] * p.size * 0.30f + (c < 2 ? view.away[c] * 3.0f : 0.0f);
				p.axis[c] = view.right[c] * p.size * (r1 < 0.5f ? -1.0f : 1.0f) * (view.soft ? 0.55f : 0.46f);
			}
			p.size *= r1 < 0.5f ? -1.12f : 1.12f;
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
		tint(p, 0.9f * k, 0.30f * k);	// (mostly light: with more cover its edge shows as a dark ring)
		p.rgba[1] *= blue ? 0.50f : 0.55f;	// orange (pink) hot, not white
		p.rgba[2] *= blue ? 1.0f : 0.20f;
		return true;
	}

	case ROLE_WALL:
	{
		// burning fuel on the ground: flames with their feet on it, tall ones and low broad ones
		const float k = smooth(0.0f, 0.12f, age) * (1.0f - smooth(0.80f, 1.0f, age));
		if (k <= 0.01f)
			return false;
		// an old flame burns low before it goes out; it does not turn into a big pale ghost
		const float low = (1.0f - 0.45f * smooth(0.55f, 1.0f, age)) * (0.55f + 0.45f * smooth(0.0f, 0.28f, age));	// (and it grows when it is new)
		p.pos[2] = ground + (p.pos[2] - ground) * 0.10f * age;
		const float in = (r2 - 0.5f) * 13.0f;	// not all in one line, nor evenly spaced
		const float along = (rnd(id, 7) - 0.5f) * 13.0f;
		p.pos[0] += view.away[0] * in + view.right[0] * along;
		p.pos[1] += view.away[1] * in + view.right[1] * along;
		const int frame = (int)(age * 9.0f + rnd(id, 8) * 7.0f);	// (neighbours of one age do not look alike)
		p.cell = (unsigned char)(CELL_FLAME + (frame > FLAME_AGES - 1 ? FLAME_AGES - 1 : frame));
		// a few tower over the rest, most are middling; the tall ones are slimmer
		const float high = r2 * r2;
		// a fifth of them are small: tongues licking up between the feet of the others
		const bool little = rnd(id, 4) < 0.20f;
		p.size = full * (little ? 0.42f + 0.16f * r2 : 0.66f + 0.74f * high) * low;
		const float half = full * (little ? 0.18f + 0.08f * r0 : 0.38f + 0.18f * r0 - 0.04f * high) * (r1 < 0.5f ? -1.0f : 1.0f);
		const float lean = 0.36f * (rnd(id, 5) - 0.5f);	// no two stand quite alike
		for (int c = 0; c < 3; ++c)
		{
			p.pos[c] += view.up[c] * p.size * 0.42f;
			p.axis[c] = (view.right[c] + view.up[c] * lean) * half * 1.04f;
		}
		if (r1 < 0.5f)
			p.size = -p.size;	// half of them mirrored (axis and size both turned round)
		const float hot = 1.0f - (0.12f + 0.40f * rnd(id, 6)) * smooth(0.10f, 0.7f, age);	// not all equally bright
		tint(p, k * (0.80f + 0.20f * hot), (blue ? 0.96f : 0.84f) * k);	// (more light than cover: where flames run together they glow)
		cooling(p, k * k * hot * hot, blue);
		wallFade(p, k, blue);
		return true;
	}
	default:
		return false;
	}
}

const int WALL_EXTRAS = 1;	///< at most

/// The warm light of a fire wall on the ground at its feet: soft round patches lying on the ground (their own picture, under
/// the units). The flames within one square of the map share one patch: few patches, and it brightens and fades smoothly.
struct Glow
{
	int x, y;			///< which square
	bool blue;
	float light, at[3];	///< the sum of the flames' light; their places times their light
};
const float GLOW_SQUARE = 45.0f;

inline float wallLight(float age) { return 0.030f * smooth(0.0f, 0.35f, age) * (1.0f - smooth(0.45f, 1.0f, age)); }

inline void glowPatch(const Glow& g, Puff& p)
{
	set3(p.pos, g.at[0] / g.light, g.at[1] / g.light, g.at[2] / g.light + 0.8f);
	set3(p.axis, 0.0f, 0.0f, 0.0f);
	p.size = 76.0f;
	p.cell = p.turn = 0;
	const float k = 0.46f * g.light / (g.light + 0.60f);	// (never too much where walls cross)
	p.rgba[0] = k * (g.blue ? 0.82f : 1.00f);
	p.rgba[1] = k * (g.blue ? 0.36f : 0.40f);
	p.rgba[2] = k * (g.blue ? 0.90f : 0.11f);
	p.rgba[3] = 1.0f;
}

/// What goes with a fire wall's flame: thin dark smoke above it, a few sparks. Chosen by the particle's number, so only some
/// flames carry one. pos, age as in particlePuff. Returns puffs written.
inline int wallExtras(const float* pos, float age, unsigned id, float ground, bool blue, Puff* out)
{
	const float r0 = rnd(id, 11), r1 = rnd(id, 12), r2 = rnd(id, 13);
	int n = 0;
	if (id % 4u == 1)
	{
		// smoke: starts in the tips, rolls away with the wind
		const float k = 0.30f * smooth(0.10f, 0.45f, age) * (1.0f - smooth(0.50f, 1.0f, age));
		if (k > 0.004f)
		{
			Puff& p = out[n++];
			set3(p.pos, pos[0] + (r0 - 0.5f) * 10.0f + 7.0f * age, pos[1] + (r1 - 0.5f) * 10.0f + 4.0f * age, ground + 20.0f + 8.0f * r2 + 24.0f * age);
			// a wisp: long, leaning with the wind, each its own way
			p.size = 9.0f + 11.0f * age;
			set3(p.axis, (0.35f + 0.7f * (r1 - 0.5f)) * p.size, (0.20f + 0.7f * (r0 - 0.5f)) * p.size, 1.05f * p.size);
			p.cell = (unsigned char)(CELL_SMOKE + (int)(r2 * 2.999f));
			p.turn = (unsigned char)(r0 * 255.0f + 14.0f * age);
			tint(p, k, k);
			if (!blue)	// lit by the fire below (plain grey smoke turns yellow flames behind it to mud)
			{
				p.rgba[0] *= 1.70f;
				p.rgba[1] *= 0.80f;
				p.rgba[2] *= 0.45f;
			}
		}
	}
	else if (id % 4u == 3)
	{
		// a spark torn off the top
		const float k = smooth(0.12f, 0.25f, age) * (1.0f - smooth(0.60f, 1.0f, age)), swing = 6.2831853f * (r1 + 0.8f * age);
		if (k > 0.01f)
		{
			Puff& p = out[n++];
			set3(p.pos, pos[0] + (r0 - 0.5f) * 16.0f + 3.0f * cosf(swing), pos[1] + (r2 - 0.5f) * 16.0f + 3.0f * sinf(swing), ground + 6.0f + (30.0f + 22.0f * r2) * age);
			set3(p.axis, -0.5f * sinf(swing), 0.5f * cosf(swing), 1.0f);
			p.size = 0.95f;
			p.cell = (unsigned char)(CELL_ROPE + (int)(r1 * 3.999f));
			p.turn = 0;
			tint(p, k, 0.2f * k);
			p.rgba[1] *= blue ? 0.60f : 0.62f;
			p.rgba[2] *= blue ? 1.0f : 0.20f;
		}
	}
	return n;
}

} // namespace ZHRJet
