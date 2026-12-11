// 0 Hour Remastered (battle scars): the pure maths of the lasting scorch marks - picking a shape, the slow fade, cutting a
// mark to the ground's triangles and painting our own scorch pictures. VISUAL ONLY, header-only, no engine includes, so
// the offline self-test (scratchpad\scorch\sc_selftest.cpp) compiles exactly this code. Nothing here uses random numbers:
// every "random" choice is a hash of where the mark is, so the same blast always gives the same mark.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace RemasterScarsMath
{

// ---- the picture sheet: ATLAS_CELLS x ATLAS_CELLS pictures, each CELL_PIXELS square ----
const int ATLAS_CELLS = 4;
const int CELL_PIXELS = 256;
const int ATLAS_PIXELS = ATLAS_CELLS * CELL_PIXELS;	// 1024

/// What kind of mark a picture is. The sheet holds several different pictures of each.
enum Kind
{
	KIND_SHELL = 0,	///< a shell / rocket hit: small soot blob with a few streaks
	KIND_BLAST,	///< a bomb / big explosion: dark core, long soot rays, speckle
	KIND_BURN,	///< a superweapon / very large fire: a wide, patchy, ragged charred area
	KIND_WRECK,	///< under a burnt-out vehicle: dense soot and oil, slightly oval
	KIND_SOFT,	///< a plain soft dark patch (the classic "shadow" scorch)
	KIND_COUNT
};

/// First picture and number of pictures of each kind on the sheet (16 in all).
inline int kindFirst(int kind)
{
	static const int first[KIND_COUNT] = { 0, 6, 10, 13, 15 };
	return first[kind < 0 || kind >= KIND_COUNT ? 0 : kind];
}
inline int kindCount(int kind)
{
	static const int count[KIND_COUNT] = { 6, 4, 3, 2, 1 };
	return count[kind < 0 || kind >= KIND_COUNT ? 0 : kind];
}
inline int kindOfVariant(int variant)
{
	for (int k = KIND_COUNT - 1; k > 0; --k)
		if (variant >= kindFirst(k))
			return k;
	return KIND_SHELL;
}

// ---- hashes (instead of random numbers) ----
inline uint32_t hash32(uint32_t x)
{
	x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
	return x;
}
inline uint32_t hash2(int32_t a, int32_t b, uint32_t salt)
{
	return hash32((uint32_t)a * 0x9E3779B1u ^ hash32((uint32_t)b + 0x85EBCA6Bu * (salt + 1u)));
}
/// 0 <= result < 1
inline float unit(uint32_t h)
{
	return (float)(h >> 8) * (1.0f / 16777216.0f);
}
/// The hash of a place on the map (quarter-unit grid) and a salt.
inline uint32_t hashPlace(float x, float y, uint32_t salt)
{
	return hash2((int32_t)floorf(x * 4.0f), (int32_t)floorf(y * 4.0f), salt);
}

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline float smooth(float a, float b, float v)
{
	if (a == b)
		return v < a ? 0.0f : 1.0f;
	const float t = clamp01((v - a) / (b - a));
	return t * t * (3.0f - 2.0f * t);
}

/// The kind of mark a blast of this size leaves (world units; a tank is about 25 long).
inline int kindForRadius(float radius)
{
	if (radius < 28.0f)
		return KIND_SHELL;
	if (radius < 95.0f)
		return KIND_BLAST;
	return KIND_BURN;
}

/// Everything decided for a new mark from where it is and how big the blast was.
struct Pick
{
	int variant;	///< which picture on the sheet
	float radius;	///< half the mark's width, world units
	float angle;	///< rotation, radians
	float strength;	///< how dark at its darkest, 0..1
};

inline Pick pick(float x, float y, float blastRadius, int kind)
{
	Pick p;
	if (kind < 0 || kind >= KIND_COUNT)
		kind = kindForRadius(blastRadius);
	const uint32_t h = hashPlace(x, y, 17u + (uint32_t)kind);
	p.variant = kindFirst(kind) + (int)(hash32(h ^ 0xA511E9B3u) % (uint32_t)kindCount(kind));
	// The soot of a picture fills only the middle of its square (the rest is thin smears, flecks and a clear border), so
	// the square is drawn wider than the blast: the dark middle then comes out about as big as the blast itself (as big
	// as the classic round mark was). No two marks are quite the same size.
	static const float widen[KIND_COUNT] = { 1.90f, 1.95f, 1.30f, 1.60f, 1.15f };
	p.radius = blastRadius * widen[kind] * (0.90f + 0.28f * unit(hash32(h ^ 0x68E31DA4u)));
	if (p.radius < 6.0f)
		p.radius = 6.0f;
	p.angle = 6.2831853f * unit(hash32(h ^ 0xB5297A4Du));
	static const float base[KIND_COUNT] = { 0.90f, 0.94f, 0.94f, 0.92f, 0.60f };
	p.strength = base[kind] * (0.88f + 0.12f * unit(hash32(h ^ 0x1B56C4E9u)));
	return p;
}

// ---- the slow fade (times in logic frames, 30 a second) ----
const uint32_t FRAMES_PER_SECOND = 30;
const uint32_t SETTLE_FRAMES = 75 * FRAMES_PER_SECOND;	// fresh soot is darkest; it settles to SETTLED over this long
const float SETTLED = 0.80f;
const float FADE_FROM = 0.60f;	// the last 40% of a mark's life is the slow fade
const uint32_t EVICT_FRAMES = 4 * FRAMES_PER_SECOND;	// a mark pushed out by the count limit fades over this long
const int ALPHA_STEPS = 64;	// the fade moves in this many steps (so the ground is only rebuilt when a step changes)

/// How visible a mark is, 0..1 (before its own strength). age = frames since it was made; lifeFrames 0 = never fades;
/// evictAge = frames since the count limit pushed it out, negative = not pushed out.
inline float fade(uint32_t age, uint32_t lifeFrames, int32_t evictAge)
{
	float a = 1.0f - (1.0f - SETTLED) * smooth(0.0f, (float)SETTLE_FRAMES, (float)age);
	if (lifeFrames > 0)
	{
		if (age >= lifeFrames)
			return 0.0f;
		const float t = (float)age / (float)lifeFrames;
		if (t > FADE_FROM)
		{
			const float f = 1.0f - (t - FADE_FROM) / (1.0f - FADE_FROM);
			a *= f * (0.35f + 0.65f * f);	// eases out: the last traces linger, then go
		}
	}
	if (evictAge >= 0)
	{
		if ((uint32_t)evictAge >= EVICT_FRAMES)
			return 0.0f;
		a *= 1.0f - (float)evictAge / (float)EVICT_FRAMES;
	}
	return a;
}

/// The fade as a whole number of steps, 0..ALPHA_STEPS.
inline int fadeStep(uint32_t age, uint32_t lifeFrames, int32_t evictAge)
{
	const float a = fade(age, lifeFrames, evictAge);
	int s = (int)(a * (float)ALPHA_STEPS + 0.5f);
	if (s == 0 && a > 0.0f)
		s = 1;
	return s;
}

// ---- cutting a mark out of the ground ----
/// A corner of a cut ground triangle. lx / ly are the place inside the mark's square (-1..1).
struct ClipVertex
{
	float x, y, z;
	float lx, ly;
};

const int CLIP_MAX = 8;	// a triangle cut by 4 edges has at most 7 corners

/// Cut a polygon by one edge of the mark's square: keeps the side where sign * (axis ? ly : lx) <= 1.
inline int clipEdge(const ClipVertex* in, int n, ClipVertex* out, int axis, float sign)
{
	int m = 0;
	for (int i = 0; i < n; ++i)
	{
		const ClipVertex& a = in[i];
		const ClipVertex& b = in[(i + 1) % n];
		const float da = 1.0f - sign * (axis ? a.ly : a.lx);
		const float db = 1.0f - sign * (axis ? b.ly : b.lx);
		if (da >= 0.0f)
		{
			if (m < CLIP_MAX)
				out[m++] = a;
		}
		if ((da >= 0.0f) != (db >= 0.0f))
		{
			const float t = da / (da - db);
			ClipVertex v;
			v.x = a.x + (b.x - a.x) * t;
			v.y = a.y + (b.y - a.y) * t;
			v.z = a.z + (b.z - a.z) * t;
			v.lx = a.lx + (b.lx - a.lx) * t;
			v.ly = a.ly + (b.ly - a.ly) * t;
			if (m < CLIP_MAX)
				out[m++] = v;
		}
	}
	return m;
}

/// Cut one ground triangle (world x, y, z of its 3 corners) to the square of a mark at (cx, cy) with half-width radius,
/// turned by (cosA, sinA). Returns the corner count of what is left (0 = the triangle misses the mark) in out[].
inline int clipTriangle(const float tri[3][3], float cx, float cy, float radius, float cosA, float sinA, ClipVertex out[CLIP_MAX])
{
	ClipVertex a[CLIP_MAX], b[CLIP_MAX];
	const float inv = 1.0f / radius;
	bool allLeft = true, allRight = true, allDown = true, allUp = true;
	for (int i = 0; i < 3; ++i)
	{
		const float dx = tri[i][0] - cx, dy = tri[i][1] - cy;
		a[i].x = tri[i][0]; a[i].y = tri[i][1]; a[i].z = tri[i][2];
		a[i].lx = (dx * cosA + dy * sinA) * inv;
		a[i].ly = (-dx * sinA + dy * cosA) * inv;
		allLeft = allLeft && a[i].lx < -1.0f;
		allRight = allRight && a[i].lx > 1.0f;
		allDown = allDown && a[i].ly < -1.0f;
		allUp = allUp && a[i].ly > 1.0f;
	}
	if (allLeft || allRight || allDown || allUp)
		return 0;
	int n = clipEdge(a, 3, b, 0, 1.0f);
	if (n >= 3) n = clipEdge(b, n, a, 0, -1.0f);
	if (n >= 3) n = clipEdge(a, n, b, 1, 1.0f);
	if (n >= 3) n = clipEdge(b, n, a, 1, -1.0f);
	if (n < 3)
		return 0;
	for (int i = 0; i < n; ++i)
		out[i] = a[i];
	return n;
}

/// Where on the picture sheet a place inside a mark's square (-1..1) is.
inline void atlasUV(int variant, float lx, float ly, float* u, float* v)
{
	const int col = variant % ATLAS_CELLS, row = variant / ATLAS_CELLS;
	*u = ((float)col + 0.5f + 0.5f * lx) / (float)ATLAS_CELLS;
	*v = ((float)row + 0.5f + 0.5f * ly) / (float)ATLAS_CELLS;
}

// ---- painting the pictures (our own procedural art, ZHR_BattleScars) ----
inline float lattice(int x, int y, uint32_t seed)
{
	return unit(hash2(x, y, seed));
}
/// Smooth value noise, 0..1.
inline float noise2(float x, float y, uint32_t seed)
{
	const float fx = floorf(x), fy = floorf(y);
	const int ix = (int)fx, iy = (int)fy;
	float tx = x - fx, ty = y - fy;
	tx = tx * tx * (3.0f - 2.0f * tx);
	ty = ty * ty * (3.0f - 2.0f * ty);
	const float a = lattice(ix, iy, seed), b = lattice(ix + 1, iy, seed);
	const float c = lattice(ix, iy + 1, seed), d = lattice(ix + 1, iy + 1, seed);
	return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
}
/// A few octaves of it, 0..1.
inline float fbm(float x, float y, uint32_t seed, int octaves)
{
	float sum = 0.0f, amp = 0.5f, total = 0.0f;
	for (int i = 0; i < octaves; ++i)
	{
		sum += amp * noise2(x, y, seed + (uint32_t)i * 101u);
		total += amp;
		x = x * 2.03f + 13.7f;
		y = y * 2.03f + 7.3f;
		amp *= 0.5f;
	}
	return sum / total;
}
/// Noise around a circle (angle in radians) that joins up with itself, 0..1.
inline float ringNoise(float angle, float freq, uint32_t seed, int octaves)
{
	return fbm(cosf(angle) * freq + 31.0f, sinf(angle) * freq + 57.0f, seed, octaves);
}

/// One pixel of one picture: px, py in -1..1 across the cell. Gives the soot colour (0..1 each) and how much it covers.
inline void paint(int variant, float px, float py, float rgb[3], float* alpha)
{
	const int kind = kindOfVariant(variant);
	const uint32_t seed = 1000u + (uint32_t)variant * 7919u;
	float x = px, y = py;
	if (kind == KIND_WRECK)
		y *= 1.35f;	// a vehicle is longer than wide
	const float r = sqrtf(x * x + y * y);
	const float ang = atan2f(y, x);
	float a = 0.0f;
	float ash = 0.0f;	// 0 = black soot, 1 = pale ash / scorched earth
	const float grain = fbm(px * 22.0f, py * 22.0f, seed + 5u, 3);	// fine speckle
	const float blotch = fbm(px * 5.0f, py * 5.0f, seed + 9u, 4);	// broad unevenness
	// soot streaks are never ruler-straight: the angle they are looked up with wanders a little with distance
	const float wander = ang + (fbm(px * 3.0f + 40.0f, py * 3.0f + 40.0f, seed + 6u, 2) - 0.5f) * 0.9f;
	const float mottle = 0.74f + 0.26f * smooth(0.25f, 0.70f, blotch);	// the soot is never one flat black
	if (kind == KIND_SOFT)
	{
		a = smooth(0.92f, 0.10f, r) * 0.95f;
	}
	else if (kind == KIND_SHELL)
	{
		// a soft soot blob with a wobbly outline, a few broad smears thrown outwards and a faint smudge around it
		const float outline = 0.44f + 0.20f * ringNoise(ang, 1.6f, seed + 1u, 3);
		const float core = smooth(outline, outline * 0.20f, r);
		const float rays = powf(ringNoise(wander, 3.2f, seed + 2u, 2), 2.0f) * 1.7f;
		const float reach = 0.55f + 0.36f * ringNoise(ang, 2.4f, seed + 3u, 2);
		const float streak = clamp01(rays) * smooth(reach, reach * 0.20f, r);
		const float smudge = smooth(0.90f, 0.30f, r) * smooth(0.42f, 0.68f, fbm(px * 3.0f, py * 3.0f, seed + 7u, 3)) * 0.20f;
		a = core * mottle + streak * 0.36f * (0.5f + 0.5f * grain) + smudge;
		ash = smooth(outline * 0.4f, outline * 1.1f, r) * 0.60f;
	}
	else if (kind == KIND_BLAST)
	{
		// dark ragged core, soot smears reaching out, flecks of thrown soot, a thin haze over it all
		const float outline = 0.38f + 0.16f * ringNoise(ang, 2.2f, seed + 1u, 3);
		const float core = smooth(outline * 1.20f, outline * 0.25f, r);
		const float rays = powf(ringNoise(wander, 5.0f, seed + 2u, 2), 2.0f) * 1.9f;
		const float reach = 0.62f + 0.32f * ringNoise(ang, 3.0f, seed + 3u, 2);
		const float streak = clamp01(rays) * smooth(reach, reach * 0.25f, r);
		const float fleck = smooth(0.62f, 0.78f, fbm(px * 34.0f, py * 34.0f, seed + 4u, 2)) * smooth(0.95f, 0.45f, r) * smooth(0.10f, 0.40f, r);
		const float haze = smooth(0.90f, 0.25f, r) * 0.20f * (0.5f + blotch);
		a = core * mottle + streak * 0.42f * (0.5f + 0.5f * grain) + fleck * 0.30f + haze;
		ash = smooth(outline * 0.3f, outline * 1.5f, r) * 0.65f;
	}
	else if (kind == KIND_BURN)
	{
		// a wide charred area: ragged outline eaten into by noise, patchy inside (darker and lighter burnt ground),
		// paler ash towards the rim
		const float outline = 0.66f + 0.20f * ringNoise(ang, 2.6f, seed + 1u, 4);
		const float inside = (1.0f - r / outline) + (fbm(px * 7.0f, py * 7.0f, seed + 2u, 4) - 0.5f) * 0.55f;
		const float body = smooth(0.0f, 0.34f, inside);
		const float patch = 0.66f + 0.34f * smooth(0.30f, 0.70f, fbm(px * 3.3f, py * 3.3f, seed + 3u, 4));
		const float fleck = smooth(0.64f, 0.80f, fbm(px * 40.0f, py * 40.0f, seed + 4u, 2)) * smooth(0.97f, 0.60f, r) * 0.22f;
		a = body * patch * (0.74f + 0.26f * blotch) * (0.88f + 0.12f * grain) + fleck * (1.0f - body);
		ash = smooth(0.15f, 0.85f, r / outline) * 0.55f * (0.6f + 0.4f * blotch);
	}
	else	// KIND_WRECK
	{
		// dense soot where the hull sat, an oily stain creeping out of it
		const float outline = 0.52f + 0.16f * ringNoise(ang, 2.0f, seed + 1u, 3);
		const float core = smooth(outline, outline * 0.40f, r);
		const float oilEdge = outline * 1.25f + (fbm(px * 6.0f, py * 6.0f, seed + 2u, 3) - 0.5f) * 0.45f;
		const float oil = smooth(oilEdge, oilEdge * 0.55f, r) * 0.45f;
		a = core * (0.70f + 0.30f * mottle) + oil * (1.0f - core) + smooth(0.6f, 0.8f, grain) * 0.10f * smooth(0.9f, 0.5f, r);
		ash = smooth(outline * 0.7f, outline * 1.3f, r) * 0.30f;
	}
	// every picture ends well inside its cell (so neighbours on the sheet never show at a mark's edge)
	const float edge = px * px > py * py ? fabsf(px) : fabsf(py);
	a *= smooth(0.97f, 0.86f, edge) * smooth(0.99f, 0.90f, sqrtf(px * px + py * py));
	*alpha = clamp01(a);
	// soot: near black with a little warm brown; ash: dusty grey-brown. The ground's own colour shows through the
	// thin parts, so this only needs to be dark and slightly uneven.
	const float t = clamp01(ash * (0.75f + 0.5f * grain));
	rgb[0] = 0.070f + (0.200f - 0.070f) * t;
	rgb[1] = 0.060f + (0.165f - 0.060f) * t;
	rgb[2] = 0.052f + (0.130f - 0.052f) * t;
}

/// Paint the whole sheet as ATLAS_PIXELS x ATLAS_PIXELS A8R8G8B8 pixels (alpha = how much soot).
inline void paintAtlas(uint32_t* pixels)
{
	for (int cell = 0; cell < ATLAS_CELLS * ATLAS_CELLS; ++cell)
	{
		const int ox = (cell % ATLAS_CELLS) * CELL_PIXELS, oy = (cell / ATLAS_CELLS) * CELL_PIXELS;
		for (int j = 0; j < CELL_PIXELS; ++j)
		{
			const float py = ((float)j + 0.5f) / (float)CELL_PIXELS * 2.0f - 1.0f;
			uint32_t* row = pixels + (size_t)(oy + j) * ATLAS_PIXELS + ox;
			for (int i = 0; i < CELL_PIXELS; ++i)
			{
				const float px = ((float)i + 0.5f) / (float)CELL_PIXELS * 2.0f - 1.0f;
				float rgb[3], a;
				paint(cell, px, py, rgb, &a);
				const uint32_t A = (uint32_t)(a * 255.0f + 0.5f);
				const uint32_t R = (uint32_t)(clamp01(rgb[0]) * 255.0f + 0.5f);
				const uint32_t G = (uint32_t)(clamp01(rgb[1]) * 255.0f + 0.5f);
				const uint32_t B = (uint32_t)(clamp01(rgb[2]) * 255.0f + 0.5f);
				row[i] = (A << 24) | (R << 16) | (G << 8) | B;
			}
		}
	}
}

/// The next smaller copy of a square A8R8G8B8 picture (each pixel the average of 2 x 2). size = the bigger one's width.
inline void halve(const uint32_t* bigger, int size, uint32_t* smaller)
{
	const int half = size / 2;
	for (int j = 0; j < half; ++j)
	{
		for (int i = 0; i < half; ++i)
		{
			const uint32_t p[4] = { bigger[(size_t)(2 * j) * size + 2 * i], bigger[(size_t)(2 * j) * size + 2 * i + 1],
				bigger[(size_t)(2 * j + 1) * size + 2 * i], bigger[(size_t)(2 * j + 1) * size + 2 * i + 1] };
			uint32_t out = 0;
			for (int c = 0; c < 4; ++c)
			{
				const int shift = c * 8;
				const uint32_t sum = ((p[0] >> shift) & 255u) + ((p[1] >> shift) & 255u) + ((p[2] >> shift) & 255u) + ((p[3] >> shift) & 255u);
				out |= ((sum + 2u) / 4u) << shift;
			}
			smaller[(size_t)j * half + i] = out;
		}
	}
}

}	// namespace RemasterScarsMath
