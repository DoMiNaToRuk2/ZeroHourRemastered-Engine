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

// Zero Hour Remastered (new fire, switch RemasterNewFire): the plain sums.
//
// DRAWING ONLY. The game's fire and fireball particles keep their place, size, turn, life and number; only the PICTURE on
// each particle and its colour change:
//   * two flipbook pictures made in code (ZHR_FireBall, ZHR_Flame; 4 x 4 moments each): a rolling, billowing ball of fire that
//     is white-hot in the middle and cools through yellow, orange and red to dark soot; a looser flame with tongues and embers.
//   * each particle shows the moment that matches its age, so it starts hot and compact and ends as cooling, sooty wisps.
//   * the picture is drawn "glow plus cover" (premultiplied): its colour adds light like the classic fire, its alpha covers
//     what is behind, so soot can darken and a pile of fire particles no longer burns out to a flat white blob.
// No random numbers at all (hashes of the position in the picture). Everything here is plain C++ so the offline self-test
// (scratchpad\fire\nf_selftest.cpp) can include it without the game.

#pragma once

#include <math.h>
#include <stddef.h>

namespace ZHRFire
{

enum Kind
{
	KIND_NONE = 0,
	KIND_BALL = 1,	///< explosion fireballs (ZHR_FireBall)
	KIND_FLAME = 2,	///< lasting fires and flame weapons (ZHR_Flame)
	KIND_JET = 3,		///< the flamethrower (ZHR_FlameJet, W3DRemasterFlameJetMath.h; not picked by classify)
	KIND_JETBLUE = 4,	///< the same with black napalm
	KIND_ART = 5,		///< black napalm and the Aurora's bomb (ZHR_FireArt, W3DRemasterFireArtMath.h)
	KIND_COUNT
};

const int SHADER_ADDITIVE = 1, SHADER_ALPHA = 2, SHADER_OTHER = 0;

// ---------------------------------------------------------------------------------------------------------------- look
const int FRAMES_LOG2 = 2;						///< 4 x 4 moments in one picture
const int FRAMES = 1 << (2 * FRAMES_LOG2);		///< 16
const int CELL = 128;							///< one moment is 128 x 128
const int ATLAS = CELL << FRAMES_LOG2;			///< 512 x 512

/// How strongly a particle covers what is behind it (the picture's alpha is multiplied by this and by the particle's glow)
const float COVER_BALL = 0.70f, COVER_FLAME = 0.50f;
/// Young particles are pushed towards white-hot, old ones towards deep red (0 = the game's own colour only)
const float BASE_PUSH = 0.35f, HOT_PUSH = 0.50f, COOL_PUSH = 0.08f;

inline char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

inline bool has(const char* name, const char* word)
{
	if (name == nullptr || word == nullptr)
		return false;
	size_t w = 0;
	while (word[w] != 0)
		++w;
	for (size_t i = 0; name[i] != 0; ++i)
	{
		size_t k = 0;
		while (k < w && name[i + k] != 0 && lower(name[i + k]) == lower(word[k]))
			++k;
		if (k == w)
			return true;
	}
	return false;
}

inline bool starts(const char* name, const char* word)
{
	if (name == nullptr || word == nullptr)
		return false;
	size_t k = 0;
	while (word[k] != 0 && name[k] != 0 && lower(name[k]) == lower(word[k]))
		++k;
	return word[k] == 0;
}

/// Is this tint a fire's: white, grey, yellow, orange or red (the classic fire pictures are orange themselves, so most fire
/// systems tint them white). Toxin greens and the blue "upgraded" flames are not - those stay classic.
inline bool warm(float r, float g, float b)
{
	return r > 0.12f && r >= g * 0.8f && r >= b * 0.9f && g >= b * 0.9f;
}

/// Which of our pictures a particle system gets. systemName / pictureName as in ParticleSystem.ini; shader SHADER_*;
/// isParticle = Type PARTICLE (streaks, volume particles and drawables are never changed); the system's first colour keys
/// (r, g, b of the brightest of the first three keys) decide whether it is fire at all.
inline Kind classify(const char* systemName, const char* pictureName, int shader, bool isParticle, float r, float g, float b)
{
	if (systemName == nullptr || pictureName == nullptr || !isParticle || shader != SHADER_ADDITIVE)
		return KIND_NONE;
	static const char* const never[] = { "Toxi", "Anthrax", "Chem", "Poison", "Gamma", "Radiat", "Neutron", "Water", "Splash", "Snow", "Microwave",
		"EMP", "Flash", "Flare", "Spark", "Heal", "Repair", "Cash", "Hack", "Laser", "Sonic", "BuildUp", "Crate", "PilotLight",
		"Shockwave", "Wave", "Ember", "Backblast", "_Test" };
	for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); ++i)
		if (has(systemName, never[i]))
			return KIND_NONE;
	if (!warm(r, g, b))
		return KIND_NONE;
	// Nearly every fire in the game uses the explosion picture (EXExplo03), so the NAME says which is which: a blast is a
	// fireball; a fire that keeps burning (building / wreck / napalm / fire storm / flame weapon) is an upright flame.
	static const char* const blast[] = { "Explo", "Mushroom", "Slave", "ArmsFlame", "Fireball", "Firebase", "Ring" };
	static const char* const lasting[] = { "Fire", "Flame", "Burn", "Napalm", "Molotov", "Inferno", "Smolder", "Magma" };
	bool isBlast = false, isLasting = false;
	for (size_t i = 0; i < sizeof(blast) / sizeof(blast[0]); ++i)
		isBlast = isBlast || has(systemName, blast[i]);
	for (size_t i = 0; i < sizeof(lasting) / sizeof(lasting[0]); ++i)
		isLasting = isLasting || has(systemName, lasting[i]);
	if (has(systemName, "FireStorm"))	// the fire storm's ring is fire too
		isBlast = false;
	if (starts(pictureName, "EXexplo01") || starts(pictureName, "EXexplo03") || starts(pictureName, "EXFireball"))
		return (isLasting && !isBlast) ? KIND_FLAME : KIND_BALL;
	if (starts(pictureName, "EXFire01") || starts(pictureName, "EXFthrower01") || starts(pictureName, "EXFthrower02") || starts(pictureName, "EXFthrower06"))
		return KIND_FLAME;
	return KIND_NONE;
}

// --------------------------------------------------------------------------------------------------------------- noise
inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline float smooth(float a, float b, float x)
{
	float t = clamp01((x - a) / (b - a));
	return t * t * (3.0f - 2.0f * t);
}

inline unsigned hash3(int x, int y, int z)
{
	unsigned h = (unsigned)x * 0x8da6b343u ^ (unsigned)y * 0xd8163841u ^ (unsigned)z * 0xcb1ab31fu;
	h ^= h >> 13;
	h *= 0x5bd1e995u;
	h ^= h >> 15;
	h *= 0x27d4eb2du;
	h ^= h >> 16;
	return h;
}
inline float hash01(int x, int y, int z) { return (float)(hash3(x, y, z) & 0xFFFFFFu) / 16777215.0f; }

/// Smooth value noise in 3D, 0..1
inline float noise3(float x, float y, float z)
{
	const float fx = floorf(x), fy = floorf(y), fz = floorf(z);
	const int ix = (int)fx, iy = (int)fy, iz = (int)fz;
	float tx = x - fx, ty = y - fy, tz = z - fz;
	tx = tx * tx * (3.0f - 2.0f * tx);
	ty = ty * ty * (3.0f - 2.0f * ty);
	tz = tz * tz * (3.0f - 2.0f * tz);
	float v[2];
	for (int k = 0; k < 2; ++k)
	{
		const float a = mix(hash01(ix, iy, iz + k), hash01(ix + 1, iy, iz + k), tx);
		const float b = mix(hash01(ix, iy + 1, iz + k), hash01(ix + 1, iy + 1, iz + k), tx);
		v[k] = mix(a, b, ty);
	}
	return mix(v[0], v[1], tz);
}

/// A few layers of noise, 0..1 (about 0.5 on average)
inline float fbm(float x, float y, float z, int octaves)
{
	float sum = 0.0f, amp = 0.5f, total = 0.0f;
	for (int i = 0; i < octaves; ++i)
	{
		sum += amp * noise3(x, y, z);
		total += amp;
		x = x * 2.03f + 17.1f;
		y = y * 2.03f + 5.3f;
		z = z * 2.03f + 9.7f;
		amp *= 0.5f;
	}
	return sum / total;
}

// ---------------------------------------------------------------------------------------------------------------- heat
/// The colour of fire at a temperature 0..1: black, deep red, orange, yellow, white-hot.
inline void heatColour(float t, float* rgb)
{
	static const float key[6][4] = {
		{ 0.00f, 0.00f, 0.00f, 0.00f },
		{ 0.16f, 0.36f, 0.085f, 0.02f },
		{ 0.38f, 0.90f, 0.33f, 0.06f },
		{ 0.62f, 1.00f, 0.56f, 0.10f },
		{ 0.82f, 1.00f, 0.86f, 0.40f },
		{ 1.00f, 1.00f, 0.97f, 0.84f } };
	t = clamp01(t);
	int i = 0;
	while (i < 4 && t > key[i + 1][0])
		++i;
	const float f = (t - key[i][0]) / (key[i + 1][0] - key[i][0]);
	for (int c = 0; c < 3; ++c)
		rgb[c] = mix(key[i][c + 1], key[i + 1][c + 1], f);
}

/// One texel of one moment of a picture. kind KIND_BALL / KIND_FLAME, frame 0..15, u and v -1..1 across the moment's square.
/// out = premultiplied: r, g, b the light it gives (0..1), a how much it covers what is behind (0..1).
inline void texel(int kind, int frame, float u, float v, float* out)
{
	const float t = (float)frame / (float)(FRAMES - 1);	// 0 = just lit, 1 = burnt out
	const float seed = kind == KIND_BALL ? 3.0f : 41.0f;
	const float r = sqrtf(u * u + v * v);
	out[0] = out[1] = out[2] = out[3] = 0.0f;
	if (r >= 1.0f)
		return;

	// the fire rolls: the pattern drifts outwards from the middle and turns over (third noise axis) as it ages
	const float roll = t * 1.6f;
	const float wx = fbm(u * 1.7f + seed, v * 1.7f - seed, roll, 3) - 0.5f;
	const float wy = fbm(u * 1.7f - seed * 2.0f, v * 1.7f + seed * 3.0f, roll + 7.0f, 3) - 0.5f;
	const float drift = 1.0f - 0.28f * t;	// sampling nearer the middle = the pattern moves out
	const float pu = u * drift + wx * 0.55f, pv = v * drift + wy * 0.55f - (kind == KIND_FLAME ? t * 0.35f : 0.0f);

	float body, temp, soot;
	if (kind == KIND_BALL)
	{
		// a ball with a lumpy, billowing edge that swells a little
		const float edge = 0.70f + 0.20f * sqrtf(t);
		const float lumps = fbm(pu * 2.3f + 11.0f, pv * 2.3f + 23.0f, roll * 1.3f + seed, 4);
		const float rr = r + (lumps - 0.5f) * (0.42f + 0.25f * t);
		body = 1.0f - smooth(edge - 0.30f, edge, rr);
		// creases between the billows: thin cool veins that widen as the ball cools
		const float vein = fabsf(fbm(pu * 3.4f + 31.0f, pv * 3.4f + 3.0f, roll * 1.7f, 4) - 0.5f) * 2.0f;
		const float crease = smooth(0.02f, 0.22f + 0.30f * t, vein);
		const float cool = powf(1.0f - t, 1.35f);
		const float core = 1.0f - 0.55f * smooth(0.0f, edge, rr);
		temp = body * core * (0.30f + 0.70f * crease) * (0.07f + 1.19f * cool) * (0.75f + 0.5f * lumps);
		// burnt-out moments break up into wisps
		const float holes = smooth(0.30f + 0.15f * t, 0.62f, fbm(pu * 2.9f + 57.0f, pv * 2.9f + 71.0f, roll * 2.0f, 4) + 0.38f * (1.0f - t * t));
		body *= mix(1.0f, holes, smooth(0.35f, 1.0f, t));
		soot = smooth(0.30f, 0.85f, t) * (0.35f + 0.65f * (1.0f - crease));
	}
	else
	{
		// an upright flame (the top of the square is up on the screen): round at the foot, tongues that lick upwards, sway
		// more the higher they are and tear into loose licks; the whole pattern climbs as the particle ages
		const float climb = t * 1.1f;
		const float h = clamp01((0.74f - v) / 1.56f);	// 0 = foot, 1 = tip
		const float sway = fbm(u * 1.3f + seed, v * 1.1f + climb * 2.0f, roll + 3.0f, 3) - 0.5f;
		const float uu = u + sway * (0.12f + 0.62f * h);
		const float tongue = fbm(uu * 3.8f + 13.0f, v * 1.2f + climb * 2.6f + 29.0f, roll * 1.5f + seed, 4);
		float width = 0.72f * sqrtf(clamp01(h * 4.5f)) * powf(1.0f - h, 0.70f) * (0.50f + 1.0f * tongue);
		if (width < 0.001f)
			width = 0.001f;
		const float across = fabsf(uu) / width;	// 0 = the middle of the flame, 1 = its edge
		const float shape = (v < 0.74f) ? (1.0f - smooth(0.40f, 1.0f, across)) * smooth(0.0f, 0.20f, h) : 0.0f;	// soft foot: no hard round bottoms
		const float gaps = fbm(uu * 4.8f + 57.0f, v * 2.0f + climb * 3.4f + 71.0f, roll * 2.0f, 4);
		const float open = 0.40f + 0.16f * t;
		body = shape * smooth(open, open + 0.18f, gaps + 0.50f * (1.0f - h) * (1.0f - 0.4f * t));
		const float lick = fbm(uu * 5.2f + 3.0f, v * 2.6f + climb * 4.0f + 47.0f, roll * 2.4f, 3);
		temp = body * (0.40f + 0.80f * lick) * (0.20f + 0.98f * powf(1.0f - t, 1.1f)) * (1.22f - 0.80f * h) * (1.0f - 0.30f * clamp01(across));
		soot = smooth(0.50f, 1.0f, t) * (0.25f + 0.45f * h);
	}
	temp = clamp01(temp);

	float rgb[3];
	heatColour(temp, rgb);
	// cover: the bright fire is fairly solid, the cooling parts turn to patchy soot
	const float sootPatch = smooth(0.35f, 0.70f, fbm(pu * 3.1f + 91.0f, pv * 3.1f + 77.0f, roll, 3));
	float a = body * (kind == KIND_BALL ? 1.0f : 0.8f) * (0.34f * smooth(0.05f, 0.5f, temp) + soot * (0.08f + 0.20f * sootPatch) * (1.0f - smooth(0.25f, 0.7f, temp)));

	// embers: a few bright specks flying out of the older moments
	const int specks = kind == KIND_BALL ? 4 : 3;	// few and small: on a big particle a speck is a big dot
	if (t > 0.2f)
	{
		for (int i = 0; i < specks; ++i)
		{
			const float ang = hash01(i, 7, kind) * 6.2831853f;
			const float reach = (0.30f + 0.52f * hash01(i, 9, kind)) * (0.45f + 0.55f * t);
			const float ex = cosf(ang) * reach, ey = sinf(ang) * reach - (kind == KIND_FLAME ? 0.25f * t : 0.0f);
			const float d2 = (u - ex) * (u - ex) + (v - ey) * (v - ey);
			const float size = 0.009f + 0.006f * hash01(i, 11, kind);
			const float glow = expf(-d2 / (size * size)) * (1.0f - smooth(0.6f, 1.0f, t)) * smooth(0.2f, 0.35f, t) * 0.6f;
			rgb[0] += glow * 1.0f;
			rgb[1] += glow * 0.62f;
			rgb[2] += glow * 0.18f;
		}
	}

	// nothing may touch the square's edge (the moments sit side by side in one picture)
	const float rim = 1.0f - smooth(0.86f, 0.99f, r);
	out[0] = clamp01(rgb[0]) * rim;
	out[1] = clamp01(rgb[1]) * rim;
	out[2] = clamp01(rgb[2]) * rim;
	out[3] = clamp01(a) * rim;
}

/// A whole picture: ATLAS x ATLAS texels, 4 floats each (r, g, b, a), moment f in column f % 4, row f / 4.
inline void texelAtlas(int kind, int x, int y, float* out)
{
	const int cx = x / CELL, cy = y / CELL;
	const float u = ((float)(x - cx * CELL) + 0.5f) / (float)CELL * 2.0f - 1.0f;
	const float v = ((float)(y - cy * CELL) + 0.5f) / (float)CELL * 2.0f - 1.0f;
	texel(kind, cy * (1 << FRAMES_LOG2) + cx, u, v, out);
}

// ------------------------------------------------------------------------------------------------------- per particle
/// Which moment a particle shows: its age (0 = new, 1 = about to go) picks it; "personality" (the particle's number) starts
/// neighbours up to two moments apart so a burst does not flip pictures in step.
inline int frameOf(float age, unsigned personality)
{
	const float span = (float)(FRAMES - 3);
	int f = (int)(clamp01(age) * span + 0.5f) + (int)(personality % 3u);
	return f < 0 ? 0 : (f > FRAMES - 1 ? FRAMES - 1 : f);
}

/// The particle's drawn colour. in: the game's own colour (r, g, b) for this particle now (the classic glow ignores the
/// particle's alpha, so do we), its age 0..1.
/// out rgba: rgb multiplies the picture's light, a multiplies the picture's cover.
/// The game fades fire out by fading its colour to black; the cover follows (a little slower, so soot lingers) and is 0 when
/// the colour is 0, so nothing is left behind when the game's particle has gone dark.
inline void particleColour(int kind, float r, float g, float b, float age, float* out)
{
	r = clamp01(r);
	g = clamp01(g);
	b = clamp01(b);
	age = clamp01(age);
	float glow = r > g ? (r > b ? r : b) : (g > b ? g : b);
	// young: towards white-hot (keeps the game's brightness), old: towards deep red
	// (our picture carries the fire colours itself, so the game's orange tint is always taken back a little: BASE_PUSH)
	const float hot = BASE_PUSH + HOT_PUSH * (1.0f - smooth(0.0f, 0.4f, age));
	const float cold = COOL_PUSH * smooth(0.45f, 1.0f, age);
	float cr = mix(r, glow, hot), cg = mix(g, glow * 0.96f, hot), cb = mix(b, glow * 0.86f, hot);
	cg *= 1.0f - 0.45f * cold;
	cb *= 1.0f - 0.75f * cold;
	// the picture's own colours are darker than the classic flat picture in the cooler parts: lift so the whole reads as bright
	// and old particles give less light, so a pile of burnt-out ones does not add up to a flat red sheet
	// (a lasting fire is many particles on one spot all the time: less each, or the flame shapes burn out to a flat sheet)
	// cooling fire also loses its colour: old particles drift towards a warm smoky grey-brown (no neon red or orange sheet
	// where a burnt-out blast or a wreck fire piles up), fireballs more than flames
	const float grey = (kind == KIND_FLAME ? 0.20f : 0.35f) * smooth(0.50f, 1.0f, age);
	const float lum = 0.30f * cr + 0.59f * cg + 0.11f * cb;
	cr = mix(cr, lum, grey);
	cg = mix(cg, lum * 0.85f, grey);
	cb = mix(cb, lum * 0.70f, grey);
	const float lift = (kind == KIND_FLAME ? 0.92f : 1.10f) * (1.0f - (kind == KIND_FLAME ? 0.50f : 0.68f) * smooth(0.45f, 1.0f, age));
	out[0] = clamp01(cr * lift);
	out[1] = clamp01(cg * lift);
	out[2] = clamp01(cb * lift);
	const float cover = kind == KIND_BALL ? COVER_BALL : COVER_FLAME;
	out[3] = cover * clamp01(sqrtf(glow) * 1.35f);
}

/// The turn a flame particle is drawn with. The game gives its fire particles any turn at all (fine for a round blob); a
/// flame has an up, so it only leans: the game's turn (0..255 = a full circle) becomes a lean of at most about 25 degrees.
inline unsigned char flameLean(unsigned char gameTurn)
{
	const int lean = ((int)gameTurn - 128) * 18 / 128;	// -18..17 of 256
	return (unsigned char)(lean & 0xFF);
}

} // namespace ZHRFire
