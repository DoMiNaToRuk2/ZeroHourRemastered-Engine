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

// 0 Hour Remastered (fire art): the look of black napalm (missiles, Inferno Cannon, fire storm), of the Aurora's bomb and the
// light limit of stacked flares and toxin puddles.
//
// DRAWING ONLY. Plain sums on what the game's particles are doing; every choice is a hash of a particle's number or of a place.
//  * Black napalm: hundreds of particles burn on one spot. Drawn as pure light they add up to a white-violet blob, so here each
//    one covers about as much as it shines ("glow plus cover"): however many lie over each other, the pile keeps its flames and
//    its violet. Colours, places, sizes and times are the game's own (ParticleSystem.ini: blue-violet
//    128 118 248 / 157 167 255 / 111 111 208 / 43 43 134, lit with a short orange 165 91 10): violet flames, a small pale heart.
//    Its embers, ring and flat flare stay the game's; stacked flares share their light, its sparks burn unevenly in gold.
//  * Aurora bomb (400 damage, radius 20): flash, tall narrow fire, thrown up earth, falling clods, dust. Small, but it hits.
//  * Light limit: where many flares or toxin puddles stack, they share the brightness the place may have.
// One picture, 8 x 8 cells (ZHR_FireArt).

#pragma once

#include "W3DDevice/GameClient/W3DRemasterFlameJetMath.h"

namespace ZHRArt
{
using namespace ZHRJet;

/// Cells of the picture (the cells from CELL_BILLOW on have the shapes of the flamethrower's picture, in black napalm's colours)
enum ArtCell { ART_PLUME = 0, ART_SMOKE = 4, ART_GLOW = 7, ART_FUEL = 8, ART_BURST = 40 };
const int PLUMES = 4, FUELS = 2, BURSTS = 2, BURST_AGES = 4, BLACKS = 2;	///< (BLACKS: black napalm's billows, cells 24 to 39)

/// What a particle system is here (0 = nothing; numbered after ZHRJet::Role, both live in one table)
enum Role { BLACK_NONE = 0, BLACK_FIRST = 16, BLACK_FIRE = BLACK_FIRST, BLACK_STORM, BLACK_RING, BLACK_FIELD, BLACK_TRAIL,
	SCUD_FIRE, SCUD_VAPOUR, SCUD_SMOKE,	///< (what a SCUD Storm warhead throws up; told by its effect list, not by name)
	NEUTRON_HEART, NEUTRON_FIRE, NEUTRON_SMOKE };	///< (a neutron shell's: RemasterNukeCloud_NeutronPart)

inline int roleOf(const char* name)
{
	static const struct { const char* name; int role; } parts[] = {
		{ "BlackNapalm", BLACK_FIRE }, { "FireStormMainUpgraded", BLACK_STORM }, { "FireStormMainRingUpgraded", BLACK_RING },
		{ "InfernoCannonFireUpgraded", BLACK_FIELD }, { "InfernoTrailUpgraded", BLACK_TRAIL } };
	if (name != nullptr)
		for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i)
			if (same(name, parts[i].name))
				return parts[i].role;
	return BLACK_NONE;
}

// ------------------------------------------------------------------------------------------------------------- the picture
/// Black napalm: deep indigo, blue-violet, lavender, and only the very hottest is pale (the hues of its particles in the game)
inline void blackColour(float t, float* rgb)
{
	static const float key[6][4] = {
		{ 0.00f, 0.00f, 0.00f, 0.00f }, { 0.18f, 0.140f, 0.065f, 0.32f }, { 0.40f, 0.43f, 0.235f, 0.80f },
		{ 0.62f, 0.72f, 0.46f, 0.97f }, { 0.82f, 0.94f, 0.75f, 1.00f }, { 1.00f, 1.00f, 0.95f, 1.00f } };
	t = clamp01(t);
	int i = 0;
	while (i < 4 && t > key[i + 1][0])
		++i;
	const float f = (t - key[i][0]) / (key[i + 1][0] - key[i][0]);
	for (int c = 0; c < 3; ++c)
		rgb[c] = mix(key[i][c + 1], key[i + 1][c + 1], f);
}

/// Which of the flamethrower's shapes a cell borrows (-1 = its own)
inline int shapeOf(int cell)
{
	if (cell < ART_SMOKE || (cell >= ART_BURST && cell < ART_BURST + BURSTS * BURST_AGES))
		return -1;
	if (cell >= ART_FUEL && cell < ART_FUEL + FUELS * BILLOW_AGES)
		return cell - ART_FUEL + CELL_BILLOW;
	return cell;
}

/// Earth thrown up (its foot at u = -1, its top at u = +1): a narrow spray that opens, in streaks, with clods at its edge
inline void plume(int cell, float u, float v, float* out)
{
	const float s = 31.0f + 11.3f * (float)cell, along = clamp01((u + 0.96f) / 1.86f);
	const float streak = fbm(u * 1.5f + s, v / (0.28f + 0.72f * along) * 4.6f + s, 1.0f, 4);
	const float lump = fbm(u * 5.5f - s, v * 6.5f + s, 3.0f, 4);
	const float wide = (0.13f + 0.60f * powf(along, 0.75f)) * (0.55f + 0.95f * streak);
	const float body = (1.0f - smooth(0.45f, 1.0f, fabsf(v) / wide)) * smooth(0.0f, 0.06f, along);
	const float top = 1.0f - smooth(0.42f + 0.62f * (streak - 0.25f), 0.62f + 0.75f * (streak - 0.25f), along);
	float a = body * top * smooth(0.16f, 0.52f, 0.62f * lump + 0.55f * streak - 0.22f * along + 0.10f);
	float shade = 0.40f + 0.75f * lump * (0.55f + 0.45f * (1.0f - clamp01(v / wide * 0.5f + 0.5f)));
	// clods and grains
	for (int k = 0; k < 2; ++k)
	{
		const float n = k ? 19.0f : 10.0f, gx = (u + 1.0f) * 0.5f * n, gy = (v + 1.0f) * 0.5f * n;
		const int ix = (int)gx, iy = (int)gy;
		const float cx = (float)ix + 0.3f + 0.4f * hash01(ix, iy, cell * 7 + k), cy = (float)iy + 0.3f + 0.4f * hash01(iy, ix, cell * 7 + k + 3);
		const float d = sqrtf((gx - cx) * (gx - cx) + (gy - cy) * (gy - cy)), size = 0.10f + 0.20f * hash01(ix + 40, iy, cell * 7 + k);
		const float in = (1.0f - smooth(size * 0.6f, size, d)) * (hash01(ix, iy + 40, cell + k) < 0.45f ? 1.0f : 0.0f)
			* (1.0f - smooth(0.8f, 1.15f, fabsf(v) / (0.16f + 0.70f * along))) * (1.0f - smooth(0.80f, 0.93f, along));
		if (in > a)
		{
			a = in;
			shade = 0.34f;
		}
	}
	const float ex = fabsf(u) > fabsf(v) ? fabsf(u) : fabsf(v), rim = 1.0f - smooth(0.86f, 0.98f, ex);
	a = clamp01(a) * rim;
	out[0] = out[1] = out[2] = clamp01(shade) * a;
	out[3] = a;
}

/// Fire of a hard hit: brown soot, dull orange, orange, yellow, white (no neon red)
inline void burstColour(float t, float* rgb)
{
	static const float key[6][4] = {
		{ 0.00f, 0.00f, 0.00f, 0.00f }, { 0.18f, 0.20f, 0.060f, 0.022f }, { 0.40f, 0.70f, 0.255f, 0.060f },
		{ 0.60f, 0.98f, 0.50f, 0.125f }, { 0.80f, 1.00f, 0.80f, 0.38f }, { 1.00f, 1.00f, 0.97f, 0.85f } };
	t = clamp01(t);
	int i = 0;
	while (i < 4 && t > key[i + 1][0])
		++i;
	const float f = (t - key[i][0]) / (key[i + 1][0] - key[i][0]);
	for (int c = 0; c < 3; ++c)
		rgb[c] = mix(key[i][c + 1], key[i + 1][c + 1], f);
}

/// A tongue of a burst (its foot at u = -1, its tip at u = +1): wide and ragged at the foot, torn into licks towards the tip
inline void burst(int cell, float u, float v, float* out)
{
	const int variant = (cell - ART_BURST) / BURST_AGES;
	const float t = (float)((cell - ART_BURST) % BURST_AGES) / (float)(BURST_AGES - 1), s = 511.0f + 37.7f * (float)variant;
	const float along = clamp01((u + 0.94f) / 1.84f);
	const float wx = fbm(u * 1.7f - t * 0.8f + s, v * 1.9f - s, t * 0.8f, 3) - 0.5f, wy = fbm(u * 2.0f - t * 0.8f - s, v * 1.7f + s, t * 0.8f + 5.0f, 3) - 0.5f;
	const float vv = v + wy * (0.35f + 1.15f * along), uu = along + wx * 0.45f * smooth(0.05f, 0.5f, along);
	const float lick = fbm(uu * 2.2f - t * 1.1f + s, vv * 5.2f + s, t, 4);
	const float tall = 0.30f + 1.15f * smooth(0.30f, 0.70f, fbm(uu * 0.6f + s, vv * 3.4f - s, t * 0.9f, 3));
	const float wide = (0.80f - 0.46f * smooth(0.05f, 0.95f, along)) * (0.50f + 1.0f * lick);
	const float across = fabsf(vv) / wide;
	float body = (1.0f - smooth(0.25f, 1.0f, across)) * (1.0f - smooth(tall - 0.42f, tall, uu + 0.10f * across)) * smooth(0.0f, 0.10f, along)
		* (1.0f - 0.8f * smooth(0.55f, 0.90f, along));	// (no thin curling tentacles)
	const float gaps = fbm(uu * 3.4f - t * 1.6f + 57.0f, vv * 4.4f + s, t * 1.3f + 5.0f, 4), open = 0.26f + 0.20f * t;
	body *= smooth(open, open + 0.26f, gaps + 0.40f * (1.0f - uu) * (1.0f - 0.6f * t));
	const float vein = fabsf(fbm(uu * 4.2f - t * 1.2f + 7.0f, vv * 3.8f - s, t * 1.4f, 4) - 0.5f) * 2.0f;
	const float heat = body * (1.16f - 0.72f * clamp01(uu)) * (1.0f - 0.42f * clamp01(across)) * (0.46f + 0.64f * smooth(0.03f, 0.42f, vein)) * (1.10f - 0.78f * t);
	const float ex = fabsf(u) > fabsf(v) ? fabsf(u) : fabsf(v), rim = 1.0f - smooth(0.84f, 0.98f, ex);
	burstColour(heat * rim, out);
	out[3] = clamp01(body * (0.80f * smooth(0.02f, 0.34f, heat) + (0.18f + 0.40f * t) * (1.0f - smooth(0.1f, 0.5f, heat)))) * rim;
}

/// One texel, "glow plus cover" (premultiplied). heat, cover = the borrowed shape there; higher = the smoke's cover a little towards the light
inline void colourOf(int cell, float heat, float cover, float higher, float* out)
{
	if (cell == ART_GLOW)
	{
		out[0] = out[1] = out[2] = heat;
		out[3] = 0.0f;
		return;
	}
	if (cell < ART_GLOW)	// smoke and dust: white, shaded like a lump lit from above; the caller colours it
	{
		const float shade = clamp01(0.70f + 1.05f * (cover - higher));
		out[0] = out[1] = out[2] = shade * cover;
		out[3] = cover;
		return;
	}
	if (cell < ART_FUEL + FUELS * BILLOW_AGES)
	{
		burstColour(heat, out);
		out[3] = cover;
		return;
	}
	blackColour(clamp01((heat - 0.10f) * 1.30f), out);	// (bright tongues with real gaps between them)
	// it covers nearly as much as it shines: a pile of it glows, but keeps its tongues and its violet
	float a = 0.86f * cover;
	const float most = out[0] > out[2] ? out[0] : out[2];
	if (a < most * 0.80f)
		a = most * 0.80f;
	out[3] = clamp01(a);
}

// --------------------------------------------------------------------------------------------------------- black napalm
const int BLACK_PUFFS = 2;	///< at most per particle

/// One particle of a black napalm system. at, full (its drawn width), age 0..1, id = its number; middle = of its system; ground = the
/// ground below it; glow = how brightly the violet flash of the hits lies here (0..1, several at once: the hottest moment). It burns where, as big and as long as the game's own particle. Returns how many puffs are drawn for it.
inline int blackPuffs(int role, const float* at, const float* middle, float full, float age, unsigned id, float ground, float glow, const ZHRJet::View& view, Puff* out)
{
	const float r0 = rnd(id, 21), r1 = rnd(id, 22), r2 = rnd(id, 23), r3 = rnd(id, 24);
	const float end = 1.0f - (role == BLACK_FIRE ? smooth(0.18f, 0.85f, age) : smooth(0.35f, role == BLACK_STORM ? 0.90f : 1.0f, age)), in = smooth(0.0f, 0.12f, age);
	int n = 0;
	if (role == BLACK_TRAIL)
	{
		Puff& p = *out;
		if (end <= 0.01f)
			return 0;
		set3(p.pos, at[0], at[1], at[2]);
		set3(p.axis, 0.0f, 0.0f, 0.0f);
		p.size = full * 1.25f;
		p.cell = (unsigned char)(CELL_BILLOW + (int)(r2 * ((float)BLACKS - 0.001f)) * BILLOW_AGES + (int)(age * 5.0f + r1));
		p.turn = (unsigned char)(r0 * 255.0f);
		tint(p, end, end);
		return 1;
	}
	float k = in * end;
	if (k <= 0.01f || (role == BLACK_FIRE && id % 2u != 0))	// (the first fire: half as many flames, each larger, so they can be told apart)
		return 0;
	const bool storm = role == BLACK_STORM || role == BLACK_RING;
	// (a field's particles stand on a ring of 20 and their glow reached far past it: these flames stand where that glow was)
	const float dx = at[0] - middle[0], dy = at[1] - middle[1], wide = role == BLACK_FIELD ? 0.25f + 0.75f * r3 : (role == BLACK_FIRE ? 0.32f * r3 * glow : 0.0f), px = at[0] + dx * wide, py = at[1] + dy * wide;
	const float reach = role == BLACK_FIELD ? 24.0f : (role == BLACK_RING ? 70.0f : 50.0f);
	const float far_ = clamp01(sqrtf(dx * dx + dy * dy) / reach);	// the heart is hot and pale, the rest burns violet to blue
	const float big = role == BLACK_RING ? 0.80f : (storm ? 0.70f : (role == BLACK_FIRE ? 1.10f + 0.35f * glow : 1.0f));	// (the storm's particles are huge: more detail, same reach)
	const float heart = role == BLACK_FIRE ? 0.78f * glow * (1.0f - smooth(0.20f, 0.90f, far_)) : 1.0f - smooth(0.08f, storm ? 0.55f : 0.42f, far_), burnt = age * (1.0f - heart);
	const float kind = rnd(id, 25);
	// (the first fire of a hit is dim in the game: 43 43 134; its fields and storms burn bright)
	const float thin = role == BLACK_STORM ? 0.55f : role != BLACK_FIRE ? 1.0f : mix(kind < 0.46f ? 0.55f : 0.36f, 0.86f, glow);
	const float hot = mix(1.0f, 0.88f, smooth(0.10f, 0.80f, far_)) * (0.84f + 0.22f * r3);
	// each flame of the first fire is born orange (165 91 10) at the edge of the place and turns blue-violet on its way in, and its fire storm burns yellow to orange for almost half of
	// each flame's life (254 205 92, 255 129 106) before it turns blue-violet
	const float warm = role == BLACK_STORM ? 1.0f - smooth(0.36f, 0.52f, age) : (role == BLACK_FIRE ? (1.0f - smooth(0.26f, 0.46f, age)) * (r2 < 0.22f ? 1.0f : 1.0f - glow) : 0.0f);
	if (warm > 0.01f)
	{
		Puff& p = out[n++];
		const float a = (storm ? smooth(0.0f, 0.06f, age) : smooth(0.0f, 0.08f, age)) * warm, b = age / (storm ? 0.52f : 0.42f);
		if (r0 < (storm ? 0.55f : 0.45f))	// tongues
		{
			const float half = 0.5f * big * full * (0.80f + 0.30f * r2), lean = 0.40f * (rnd(id, 26) - 0.5f);
			set3(p.pos, at[0], at[1], ground);
			for (int c = 0; c < 3; ++c)
			{
				p.axis[c] = (view.up[c] + view.right[c] * lean) * half;
				p.pos[c] += p.axis[c] * 0.86f;
			}
			p.size = half * (1.55f + 0.45f * r3) * (r1 < 0.5f ? -1.0f : 1.0f);
			p.cell = (unsigned char)(ART_BURST + (id & 1) * BURST_AGES + (int)(b * 1.9f));
			p.turn = 0;
		}
		else
		{
			p.size = (storm ? 0.84f : 0.60f) * big * (4.0f + full);
			const float low = ground + 0.28f * p.size;
			set3(p.pos, at[0], at[1], at[2] < low ? low : at[2]);
			set3(p.axis, 0.0f, 0.0f, 0.0f);
			p.cell = (unsigned char)(ART_FUEL + (id & 1) * BILLOW_AGES + (storm ? (int)(b * 3.9f) : (int)(0.6f + b * 3.2f)));
			p.turn = (unsigned char)(r0 * 255.0f + 30.0f * age * (r1 - 0.5f));
		}
		tint(p, a, a);
		k *= 1.0f - warm;
		if (k <= 0.01f)
			return n;
	}
	Puff& p = out[n++];
	if (kind < 0.46f)
	{
		// flames standing on the ground
		const float half = big * full * (0.40f + 0.24f * r0) * (r1 < 0.5f ? -1.0f : 1.0f), lean = 0.34f * (rnd(id, 26) - 0.5f);
		p.size = big * full * (0.90f + 0.55f * r2 * r2) * (1.0f - 0.35f * smooth(0.6f, 1.0f, age)) * (role == BLACK_RING ? 0.72f : 1.0f);
		set3(p.pos, px, py, ground + 1.0f);
		for (int c = 0; c < 3; ++c)
		{
			p.pos[c] += view.up[c] * p.size * 0.40f;
			p.axis[c] = (view.right[c] + view.up[c] * lean) * half;
		}
		if (r1 < 0.5f)
			p.size = -p.size;
		const int frame = (int)(burnt * 10.0f + rnd(id, 27) * (6.0f - 4.0f * heart));
		p.cell = (unsigned char)(CELL_FLAME + (frame > FLAME_AGES - 1 ? FLAME_AGES - 1 : frame));
		p.turn = 0;
	}
	else
	{
		// rolling fire between them, where the game has it
		p.size = big * (4.0f + full) * (0.95f + 0.35f * r2) * (0.85f + 0.35f * age);
		const float low = ground + 0.28f * p.size;
		set3(p.pos, px, py, role == BLACK_RING || at[2] < low ? low : at[2]);
		set3(p.axis, 0.0f, 0.0f, 0.0f);
		p.turn = (unsigned char)(r0 * 255.0f + 30.0f * age * (r1 - 0.5f));
		const int frame = (int)(burnt * 4.6f + (0.6f + r1 * 2.2f) * (1.0f - 0.8f * heart));
		p.cell = (unsigned char)(CELL_BILLOW + (int)(r2 * ((float)BLACKS - 0.001f)) * BILLOW_AGES + (frame > BILLOW_AGES - 1 ? BILLOW_AGES - 1 : frame));
	}
	tint(p, k * thin * (hot > 1.0f ? 1.0f : hot), k * thin * (0.80f - 0.44f * heart));	// (the heart adds up to a small pale glow)
	// some burn bluer, some pinker
	const float hue = rnd(id, 28);	// (and what dies away turns violet first: a faint pale flame looks grey)
	p.rgba[0] *= (0.84f + 0.16f * smooth(0.0f, 0.6f, hue)) * (0.70f + 0.30f * end);
	p.rgba[1] *= (1.0f - 0.16f * smooth(0.5f, 1.0f, hue)) * (0.50f + 0.50f * end);
	return n;
}

/// How much one burning particle lights the ground round it
inline float blackLight(int role, float age)
{
	return role == BLACK_TRAIL ? 0.0f : (role == BLACK_FIRE ? 0.001f : (role == BLACK_FIELD ? 0.022f : 0.036f)) * smooth(0.0f, 0.2f, age) * (1.0f - smooth(0.5f, 1.0f, age));
}

// ---------------------------------------------------------------------------------------------------- the Aurora's bomb
const float STRIKE_LIFE = 3.2f;		///< seconds
const int STRIKE_PUFFS = 120;		///< at most

/// The puffs of one bomb at age t (seconds). at = the hit on the ground; sun = the ground's own light (r, g, b); seed = its place.
inline int strikePuffs(const float* at, float t, unsigned seed, const float* sun, Puff* out)
{
	int n = 0;
	if (t < 0.0f || t >= STRIKE_LIFE)
		return 0;
	const float earth[3] = { 0.74f * sun[0], 0.55f * sun[1], 0.37f * sun[2] };
	const auto coat = [](Puff& p, const float* c, float k, float dark, float warm)
	{
		p.rgba[0] = k * (c[0] * dark + warm);
		p.rgba[1] = k * (c[1] * dark + 0.42f * warm);
		p.rgba[2] = k * (c[2] * dark + 0.12f * warm);
		p.rgba[3] = k;
	};
	const float glow = expf(-t / 0.16f);
	// the flash: one hard point of light with a few spikes
	if (t < 0.22f)
	{
		const float k = 1.0f - smooth(0.03f, 0.22f, t);
		for (int i = 0; i < 5; ++i)
		{
			Puff& p = out[n++];
			set3(p.pos, at[0], at[1], at[2] + 6.0f);
			set3(p.axis, 0.0f, 0.0f, 0.0f);
			p.cell = ART_GLOW;
			p.turn = 0;
			p.size = i == 0 ? 58.0f : (i == 1 ? 26.0f : 4.5f);
			if (i > 1)
			{
				const float a = (rnd(seed, 40 + i) - 0.5f) * 0.5f + (float)(i - 3) * 1.05f, l = 30.0f + 26.0f * rnd(seed, 50 + i);
				set3(p.axis, sinf(a) * l * 0.8f, sinf(a) * l * 0.5f, cosf(a) * l);
			}
			p.rgba[0] = k;
			p.rgba[1] = k * (i == 0 ? 0.72f : 0.94f);
			p.rgba[2] = k * (i == 0 ? 0.42f : 0.82f);
			p.rgba[3] = 0.0f;
		}
	}
	// dust driven out along the ground, fast, then it hangs and thins
	for (int i = 0; i < 22; ++i)
	{
		const float r1 = rnd(seed, 100 + i), r2 = rnd(seed, 130 + i), r3 = rnd(seed, 160 + i), life = 1.5f + 1.5f * r3;
		if (t >= life)
			continue;
		const float a = 6.2831853f * ((float)i * 0.382f + 0.12f * r1), go = 1.0f - expf(-t / 0.17f), far_ = (7.0f + 25.0f * sqrtf(r2)) * go + 5.0f * t;
		Puff& p = out[n++];
		set3(p.pos, at[0] + cosf(a) * far_ + 3.0f * t, at[1] + sinf(a) * far_ + 2.0f * t, at[2] + 3.5f + (3.0f + 5.0f * r3) * go + 3.0f * t);
		set3(p.axis, 0.0f, 0.0f, 0.0f);
		p.size = 8.0f + (17.0f + 14.0f * r1) * go + 7.0f * t;
		p.cell = (unsigned char)(ART_SMOKE + i % SMOKES);
		p.turn = (unsigned char)(r3 * 255.0f + 14.0f * t * (r2 - 0.5f));
		coat(p, earth, (0.34f + 0.24f * r1) * smooth(0.0f, 0.06f, t) * (1.0f - smooth(0.25f, 1.0f, t / life)), 1.15f, 0.55f * glow);
	}
	// earth thrown up in narrow sprays
	for (int i = 0; i < 11; ++i)
	{
		const float r1 = rnd(seed, 200 + i), r2 = rnd(seed, 230 + i), r3 = rnd(seed, 260 + i), life = 0.80f + 0.55f * r3;
		if (t >= life)
			continue;
		const float a = 6.2831853f * ((float)i + 0.8f * r1) / 11.0f, out_ = i < 3 ? 0.10f + 0.14f * r2 : 0.30f + 0.42f * r2;
		const float tall = (i < 3 ? 46.0f + 12.0f * r2 : 24.0f + 18.0f * r3) * (1.0f - expf(-t / 0.11f)), sink = 26.0f * t * t;
		const float half = 0.5f * tall, up = sqrtf(1.0f - out_ * out_);
		Puff& p = out[n++];
		set3(p.axis, cosf(a) * out_ * half, sinf(a) * out_ * half, up * half);
		set3(p.pos, at[0] + cosf(a) * (3.0f + 5.0f * t) + p.axis[0], at[1] + sinf(a) * (3.0f + 5.0f * t) + p.axis[1], at[2] - 1.0f + p.axis[2] * (1.0f - 0.25f * t) - 0.45f * sink);
		p.size = (9.0f + 9.0f * r1) * (0.55f + 0.85f * smooth(0.0f, 0.5f, t)) * (r2 < 0.5f ? -1.0f : 1.0f);
		p.cell = (unsigned char)(ART_PLUME + i % PLUMES);
		p.turn = 0;
		coat(p, earth, smooth(0.0f, 0.04f, t) * (1.0f - smooth(0.38f, 1.0f, t / life)), 1.0f, 0.65f * glow);
	}
	// smoke standing up out of the hole: the fire turns into it
	for (int i = 0; i < 10; ++i)
	{
		const float r1 = rnd(seed, 300 + i), r2 = rnd(seed, 330 + i), r3 = rnd(seed, 360 + i), start = 0.05f + 0.028f * (float)i, s = t - start, life = 1.4f + 1.2f * r3;
		if (s <= 0.0f || s >= life)
			continue;
		const float go = 1.0f - expf(-s / 0.34f);
		Puff& p = out[n++];
		set3(p.pos, at[0] + (r1 - 0.5f) * 15.0f + 7.0f * s, at[1] + (r2 - 0.5f) * 15.0f + 5.0f * s, at[2] + 6.0f + (8.0f + 3.6f * (float)i) * go + 5.0f * s);
		set3(p.axis, 0.0f, 0.0f, 0.0f);
		p.size = 10.0f + 14.0f * go + 7.0f * s;
		p.cell = (unsigned char)(ART_SMOKE + (i + 1) % SMOKES);
		p.turn = (unsigned char)(r3 * 255.0f + 22.0f * s * (r1 - 0.5f));
		const float soot[3] = { 0.26f * sun[0], 0.215f * sun[1], 0.18f * sun[2] };
		coat(p, soot, 0.66f * smooth(0.0f, 0.12f, s) * (1.0f - smooth(0.28f, 1.0f, s / life)), 1.0f, 0.42f * expf(-t / 0.17f));
	}
	// the fire: a burst of uneven tongues out of one ragged foot, over in half a second
	for (int i = 0; i < 10; ++i)
	{
		const float r1 = rnd(seed, 400 + i), r2 = rnd(seed, 430 + i), r3 = rnd(seed, 460 + i), life = 0.24f + 0.26f * r3, b = t / life;
		if (b >= 1.0f)
			continue;
		const bool mid = i < 4;
		const float a = 6.2831853f * ((float)i * 0.382f + 0.2f * r1), out_ = mid ? 0.08f + 0.26f * r2 : 0.55f + 0.32f * r2, up = sqrtf(1.0f - out_ * out_);
		const float half = 0.5f * (mid ? 34.0f + 20.0f * r3 : 21.0f + 14.0f * r1) * (1.0f - expf(-t / 0.055f)) + 4.0f * t;
		Puff& p = out[n++];
		set3(p.axis, cosf(a) * out_ * half, sinf(a) * out_ * half, up * half);
		set3(p.pos, at[0] + cosf(a) * 3.0f + p.axis[0], at[1] + sinf(a) * 3.0f + p.axis[1], at[2] - 3.0f + p.axis[2] + 10.0f * t);
		p.size = half * (mid ? 1.75f + 0.45f * r2 : 1.7f + 0.6f * r2) * (r1 < 0.5f ? -1.0f : 1.0f);
		p.cell = (unsigned char)(ART_BURST + (i & 1) * BURST_AGES + (int)(b * ((float)BURST_AGES - 0.01f)));
		p.turn = 0;
		const float k = 1.0f - smooth(0.50f, 1.0f, b);
		tint(p, k * (1.0f - 0.25f * b), k);
	}
	// its rolling heart, low in the hole
	for (int i = 0; i < 11; ++i)
	{
		const float r1 = rnd(seed, 600 + i), r2 = rnd(seed, 630 + i), r3 = rnd(seed, 660 + i), life = 0.30f + 0.32f * r3, b = t / life, high = (float)i / 10.0f;
		if (b >= 1.0f)
			continue;
		const float a = 6.2831853f * ((float)i * 0.382f + 0.2f * r1), go = 1.0f - expf(-t / 0.07f), side = 12.0f * (1.0f - 0.7f * high) * sqrtf(r2) * go;
		Puff& p = out[n++];
		set3(p.pos, at[0] + cosf(a) * side, at[1] + sinf(a) * side, at[2] + 2.0f + 22.0f * high * go + 24.0f * t);
		set3(p.axis, 0.0f, 0.0f, 0.0f);
		p.size = (19.0f - 7.0f * high + 8.0f * r2) * (0.45f + 0.75f * go);
		p.cell = (unsigned char)(ART_FUEL + (i & 1) * BILLOW_AGES + (int)(0.8f + b * 6.9f));
		p.turn = (unsigned char)(r3 * 255.0f + 30.0f * t * (r1 - 0.5f));
		const float k = 1.0f - smooth(0.45f, 1.0f, b);
		tint(p, k, k);
	}
	// clods on their way up and down again
	for (int i = 0; i < 22; ++i)
	{
		const float r1 = rnd(seed, 500 + i), r2 = rnd(seed, 530 + i), r3 = rnd(seed, 560 + i), a = 6.2831853f * r1;
		const float vh = 10.0f + 34.0f * r2, vz = 42.0f + 46.0f * r3, g = 98.0f, z = vz * t - 0.5f * g * t * t;
		if (z < 0.0f)
			continue;
		const float fall = vz - g * t, len = sqrtf(vh * vh + fall * fall), half = 0.9f + 0.8f * r2;
		Puff& p = out[n++];
		set3(p.pos, at[0] + cosf(a) * vh * t, at[1] + sinf(a) * vh * t, at[2] + 1.0f + z);
		set3(p.axis, cosf(a) * vh / len * half, sinf(a) * vh / len * half, fall / len * half);
		p.size = 1.0f + 1.1f * r3;
		p.turn = 0;
		if (i % 4 == 0)	// glowing ones
		{
			const float k = 1.0f - smooth(0.25f, 0.80f, t);
			p.cell = ART_GLOW;
			p.size *= 1.6f;
			p.rgba[0] = k; p.rgba[1] = 0.55f * k; p.rgba[2] = 0.18f * k; p.rgba[3] = 0.0f;
		}
		else
		{
			p.cell = (unsigned char)(ART_SMOKE + i % SMOKES);
			p.size *= 1.5f;
			coat(p, earth, 1.0f, 0.42f, 0.0f);
		}
	}
	return n;
}

/// The bomb's light on the ground: width and strength at age t
inline float strikeLight(float t, float* width)
{
	*width = 80.0f + 34.0f * smooth(0.0f, 0.12f, t);
	return 0.95f * expf(-t / 0.13f) + 0.30f * (1.0f - smooth(0.10f, 0.75f, t));
}

// ------------------------------------------------------------------------------------------------------- the light limit
/// What a SCUD Storm warhead throws up: rolling fire (a third of the game's balls, that cover each other), green vapour (the game's hard green balls) and its dark smoke. full = the drawn width, alpha =
/// the game's own, heat = the fire burning there (vapour in the fire is not seen). Returns the puffs.
inline int scudPuffs(int role, const float* pos, float full, float age, float alpha, unsigned id, float heat, const float* sun, Puff* out)
{
	const float r0 = rnd(id, 41), r1 = rnd(id, 42), r2 = rnd(id, 43);
	Puff& p = *out;
	if (role == SCUD_FIRE)
	{
		const float gone = 1.0f - smooth(0.50f, 0.92f, age);
		if (id % 3u != 0 || gone <= 0.01f)
			return 0;
		set3(p.pos, pos[0], pos[1], pos[2] + 4.0f + 16.0f * age);
		set3(p.axis, 0.0f, 0.0f, 0.0f);
		p.size = (10.0f + full * (0.70f + 0.68f * r1)) * (1.0f + 0.25f * age);
		const float burnt = 0.9f + powf(age, 0.55f) * 5.3f + 2.6f * r2;	// yellow at first, then orange, then torn soot
		p.cell = (unsigned char)(ART_FUEL + (int)(id / 3u % 2u) * BILLOW_AGES + (burnt > 7.0f ? 7 : (int)burnt));
		p.turn = (unsigned char)(r0 * 255.0f + 50.0f * age * (r1 - 0.5f));
		const float light = gone * (1.0f - 0.36f * r2);
		tint(p, light, gone);
		p.rgba[1] *= 1.0f - 0.16f * r2;
		return 1;
	}
	const bool smoke = role == SCUD_SMOKE;
	const float k = smoke ? 0.62f * alpha * (0.6f + 0.4f * r1) : 0.40f * smooth(0.0f, 0.25f, age) * (1.0f - smooth(0.35f, 1.0f, age)) / (1.0f + 0.6f * heat);
	if (k <= 0.01f || (smoke && r2 < 0.45f))
		return 0;
	set3(p.pos, pos[0] + 10.0f * age * (0.5f + r0), pos[1] + 6.0f * age * (0.5f + r1), pos[2] + 2.0f + 5.0f * age);
	set3(p.axis, 0.0f, 0.0f, 0.0f);
	p.size = (smoke ? 9.0f + full * 1.9f : 8.0f + full * 1.9f) * (0.75f + 0.6f * r1) + 10.0f * age;
	p.cell = (unsigned char)(ART_SMOKE + (int)(r2 * 2.999f));
	p.turn = (unsigned char)(r0 * 255.0f + 30.0f * age * (r1 - 0.5f));
	static const float dark[3] = { 0.150f, 0.165f, 0.105f }, green[3] = { 0.150f, 0.400f, 0.095f };
	for (int c = 0; c < 3; ++c)
		p.rgba[c] = k * (smoke ? dark[c] * sun[c] : green[c] * (0.35f + 0.65f * sun[c]));
	p.rgba[3] = k;
	return 1;
}

/// The game's own neutron shell with better pictures: the white-hot sparks and the fireball they turn into are rolling fire that covers
/// what is behind it (hundreds of them no longer add up to a flat white ball), its dark puffs are lumpy smoke. Places, times and
/// colours are the particles'. full = the drawn width, life = the particle's life in seconds. Returns the puffs.
inline int neutronPuffs(int role, const float* pos, float full, float age, float life, float alpha, unsigned id, const float* sun, Puff* out)
{
	const float r0 = rnd(id, 51), r1 = rnd(id, 52), r2 = rnd(id, 53), t = age * life;
	Puff& p = *out;
	set3(p.pos, pos[0], pos[1], pos[2]);
	set3(p.axis, 0.0f, 0.0f, 0.0f);
	if (role == NEUTRON_SMOKE)
	{
		const bool clump = r2 < 0.42f;	// dark clumps with thin smoke between them
		float k = (clump ? 1.95f : 0.45f) * alpha;
		k = k > 0.95f ? 0.95f : k;
		if (k <= 0.01f)
			return 0;
		p.size = 3.0f + full * (clump ? 1.05f + 0.35f * r1 : 1.5f) + 4.0f * t;
		p.cell = (unsigned char)(ART_SMOKE + (int)(id % 3u));
		p.turn = (unsigned char)(r0 * 255.0f + 24.0f * t * (r1 - 0.5f));
		const float lit = 0.12f * (1.0f - smooth(0.05f, 0.50f, t)), grey = (0.75f + 0.5f * r1) * (0.45f + 0.55f * (0.30f * sun[0] + 0.59f * sun[1] + 0.11f * sun[2]));	// (lit by the fire round it at first)
		p.rgba[0] = k * (0.33f * grey + lit);
		p.rgba[1] = k * (0.305f * grey + 0.36f * lit);
		p.rgba[2] = k * (0.285f * grey + 0.05f * lit);
		p.rgba[3] = k;
		return 1;
	}
	float burnt, gone;
	if (role == NEUTRON_HEART)
	{
		gone = smooth(0.42f, 0.62f, age) * (1.0f - smooth(0.88f, 1.0f, age));	// (the game lights them after 0.4 s)
		p.size = 21.0f + 12.0f * r1;
		burnt = 0.2f + 1.2f * r2;
	}
	else
	{
		gone = 1.0f - smooth(0.32f + 0.24f * r1, 0.70f + 0.22f * r1, t);
		if (id % 2u != 0)
			return 0;
		gone *= 0.80f;
		p.size = 8.0f + full * (0.27f + 0.23f * r1);
		p.pos[0] += (r2 - 0.5f) * 0.45f * p.size;	// (the game's lie on a few straight lines: a seam showed)
		p.pos[1] += (r0 - 0.5f) * 0.45f * p.size;
		p.pos[2] += 5.0f * t * t;
		burnt = 0.4f + 2.6f * t + 1.2f * r2;	// yellow, orange, then torn soot
	}
	if (gone <= 0.01f)
		return 0;
	p.cell = (unsigned char)(ART_FUEL + (int)(id / 6u % 2u) * BILLOW_AGES + (burnt > 7.0f ? 7 : (int)burnt));
	p.turn = (unsigned char)(r0 * 255.0f + 40.0f * t * (r1 - 0.5f));
	tint(p, gone * (1.0f - 0.35f * r2), (role == NEUTRON_HEART ? 0.55f : 0.34f) * gone);	// (half of it adds up: yellow-hot in the middle, soft at its edge)
	return 1;
}

/// Which light a system's particles share (0 = none, they are drawn as they are)
enum Share { SHARE_NONE = 0, SHARE_FLARE, SHARE_TOXIN, SHARE_ANTHRAX, SHARE_FIRE, SHARE_VIOLET, SHARE_COUNT,
	SHARE_NAPALM, SHARE_FLASH, SHARE_SPARK, SHARE_RING, SHARE_STORM_EMBER };	///< (these have no sum: a fire of black napalm, a flash inside one, its sparks and its ring. SHARE_VIOLET: its flat flares on the ground)

inline int shareOf(const char* name, const char* picture, bool additive)
{
	if (name == nullptr || picture == nullptr || !additive)
		return SHARE_NONE;
	if (starts(picture, "EXPuddle"))
	{
		if (starts(name, "PoisonField"))
			return SHARE_TOXIN;
		if (starts(name, "AnthraxField") || starts(name, "GC_Chem_AnthraxField"))
			return SHARE_ANTHRAX;
	}
	if (same(name, "InfernoCannonFlareUpgraded"))
		return SHARE_VIOLET;
	if (same(name, "BlackNapalmSparks"))
		return SHARE_SPARK;
	if (same(name, "InfernoCannonRingUpgraded"))
		return SHARE_RING;
	bool blue = false;
	if (starts(picture, "EXLnzFlar") && ZHRJet::roleOf(name, &blue) == ROLE_NONE)	// (the flamethrower's own glow stays as it is)
		return SHARE_FLASH;
	const int role = roleOf(name);
	if (role == BLACK_FIRE || role == BLACK_FIELD || role == BLACK_STORM)
		return SHARE_NAPALM;
	return SHARE_NONE;
}

const float SHARE_SQUARE = 24.0f;	///< the light is summed up in squares of this many units

/// How much one particle adds to a square at this distance (d) from it; full = its drawn width
inline float shareAt(float light, float full, float d)
{
	const float r = 0.5f * full + 0.35f * SHARE_SQUARE, q = d / r;
	return q >= 1.0f ? 0.0f : light * (1.0f - q * q);
}

/// The light a place may have before it is shared.
/// One toxin field alone has about 0.2 to 0.35, the fields of one anthrax bomb up to 1.4: those look as they always did
inline float shareMost(int share) { return share == SHARE_FLARE ? 0.34f : (share == SHARE_TOXIN ? 0.36f : (share == SHARE_VIOLET ? 2.0f : 1.4f)); }

/// What a particle is multiplied with where the summed light is "sum"
inline float shareGain(int share, float sum)
{
	const float most = shareMost(share);
	if (sum <= most)
		return 1.0f;
	const float over = sum / most;
	return share == SHARE_FLARE || share == SHARE_VIOLET ? 1.0f / over : powf(over, -0.90f);
}

} // namespace ZHRArt
