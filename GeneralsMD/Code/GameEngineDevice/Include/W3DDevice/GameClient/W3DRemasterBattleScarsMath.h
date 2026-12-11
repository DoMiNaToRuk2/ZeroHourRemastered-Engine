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
	KIND_WRECK,	///< under a burnt-out vehicle: soft patchy charred ground with a few oily blotches, longer than wide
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

/// How much wider than the blast each kind's square is drawn.
const float WIDEN_SHELL = 1.50f, WIDEN_BLAST = 1.55f, WIDEN_BURN = 1.25f, WIDEN_WRECK = 1.05f, WIDEN_SOFT = 1.15f;

/// However many marks lie on top of each other, the soot never covers more of the ground than this: a much-shelled
/// place settles at a charred dark brown-grey with the ground's own detail still showing, not a pool of flat black.
/// The limit is not the same everywhere (stackCapAt): it wanders between STACK_CAP_LOW and STACK_CAP from place to
/// place, so heavily shelled ground comes out mottled - darker and lighter charred places - not one flat dark sheet.
/// One mark alone is held to the same limit, so a pool of marks is never lighter than a single one.
const float STACK_CAP = 0.80f;
const float STACK_CAP_LOW = 0.60f;

inline float noise2(float x, float y, uint32_t seed);

/// The stacking limit at a place on the map (world units), STACK_CAP_LOW..STACK_CAP: broad patches some 40 units
/// across, smaller ones inside them and a little difference from one ground corner to the next. A hash of the place.
inline float stackCapAt(float x, float y)
{
	const float broad = noise2(x * (1.0f / 46.0f) + 71.0f, y * (1.0f / 46.0f) + 13.0f, 0x5CA2u);
	const float mid = noise2(x * (1.0f / 17.0f) + 5.0f, y * (1.0f / 17.0f) + 91.0f, 0x5CA3u);
	const float fine = unit(hashPlace(x, y, 0x5CA4u));
	const float t = clamp01(0.50f * smooth(0.20f, 0.80f, broad) + 0.34f * mid + 0.16f * fine);
	return STACK_CAP_LOW + (STACK_CAP - STACK_CAP_LOW) * t;
}

/// How strong (0..1, at its darkest point) a new mark may be drawn at a place where the older marks under it already
/// cover 'covered' of the ground, so that all of them together stay within cap (the limit at that place).
inline float capAlpha(float want, float covered, float cap = STACK_CAP)
{
	if (covered >= cap)
		return 0.0f;
	if (covered < 0.0f)
		covered = 0.0f;
	const float room = (cap - covered) / (1.0f - covered);
	return want < room ? want : room;
}

/// The burnt patch a wreck leaves (halfLength = half the hull's length, world units): half the width of the square its
/// picture is drawn in. The picture's soot is at half strength about two thirds of the way out and gone by about 0.8, and
/// the picture is 1.7 times longer than wide, so the patch reads as about nine tenths of the hull, long the way the
/// hull lay, and feathers out at about the hull's own outline.
const float WRECK_PATCH_WIDEN = 1.80f;
inline float wreckPatchRadius(float halfLength)
{
	const float r = halfLength * WRECK_PATCH_WIDEN;
	return r < 8.0f ? 8.0f : (r > 42.0f ? 42.0f : r);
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
	// The dense soot of a picture fills about the middle 60% of its square (the rest is smears, flecks and a clear
	// border), so the square is drawn wider than the blast: the dark middle then comes out about as big as the classic
	// round mark was. No two marks are quite the same size.
	static const float widen[KIND_COUNT] = { WIDEN_SHELL, WIDEN_BLAST, WIDEN_BURN, WIDEN_WRECK, WIDEN_SOFT };
	p.radius = blastRadius * widen[kind] * (0.80f + 0.44f * unit(hash32(h ^ 0x68E31DA4u)));
	if (p.radius < 6.0f)
		p.radius = 6.0f;
	p.angle = 6.2831853f * unit(hash32(h ^ 0xB5297A4Du));
	// (when drawn, every mark is also held to the stacking limit of its place) one mark alone is dark soot, not a black hole; a great burn is wide and lighter still; a wreck's
	// patch is charred ground: its picture is thin, patchy and full of gaps, so it comes out clearly lighter than a shell's soot
	// (no two marks are quite as dark as each other either)
	static const float base[KIND_COUNT] = { 0.82f, 0.84f, 0.78f, 0.88f, 0.60f };
	p.strength = base[kind] * (0.85f + 0.15f * unit(hash32(h ^ 0x1B56C4E9u)));
	return p;
}

// ---- the slow fade (times in logic frames, 30 a second) ----
const uint32_t FRAMES_PER_SECOND = 30;
const uint32_t SETTLE_FRAMES = 75 * FRAMES_PER_SECOND;	// fresh soot is darkest; it settles to SETTLED over this long
const float SETTLED = 0.90f;
const float FADE_FROM = 0.60f;	// the last 40% of a mark's life is the slow fade
const uint32_t EVICT_FRAMES = 8 * FRAMES_PER_SECOND;	// a mark pushed out by the count limit fades over this long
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

// ---- testing aid: a battlefield's worth of marks (-remasterBattleScarsFill <count>) ----
/// One mark of the test battlefield: where (from the middle), how big a blast, what and how old.
struct FillMark
{
	float dx, dy;	///< from the middle of the battlefield, world units
	float blastRadius;
	bool wreck;	///< the burnt patch of a wreck (else by size)
	float age;	///< 0..1 of a mark's life already gone
};
/// How far from the middle the test battlefield reaches.
inline float fillSpread(int count)
{
	const float r = 60.0f * sqrtf((float)(count < 1 ? 1 : count));
	return r < 300.0f ? 300.0f : (r > 2600.0f ? 2600.0f : r);
}
/// Mark number index of count: mostly shell hits, a good share of bigger blasts, some wrecks, a handful of great burns; denser
/// towards the middle; of every age (most still fresh, about a fifth already fading). All from hashes.
inline FillMark fillMark(int index, int count)
{
	FillMark f;
	const uint32_t h = hash32(0xF111u + (uint32_t)index * 0x9E3779B9u);
	const float ang = 6.2831853f * unit(h);
	const float dist = fillSpread(count) * powf(unit(hash32(h ^ 0x3C6EF372u)), 0.75f);
	f.dx = cosf(ang) * dist;
	f.dy = sinf(ang) * dist;
	const float roll = unit(hash32(h ^ 0xDAA66D2Bu)), size = unit(hash32(h ^ 0x7F4A7C15u));
	f.wreck = false;
	if (roll < 0.74f)
		f.blastRadius = 9.0f + 15.0f * size;
	else if (roll < 0.91f)
		f.blastRadius = 30.0f + 50.0f * size;
	else if (roll < 0.994f)
		f.blastRadius = 14.0f + 8.0f * size, f.wreck = true;
	else
		f.blastRadius = 100.0f + 130.0f * size;
	const float a = unit(hash32(h ^ 0x94D049BBu));
	f.age = a * a * 0.97f;
	return f;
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
		y *= 1.70f;	// a vehicle is longer than wide (the picture's x runs along the hull)
	else if (kind == KIND_SHELL || kind == KIND_BLAST)
		y *= 0.86f + 0.40f * unit(hash32(seed ^ 0x5BD1E995u));	// no two are the same roundness (a shell comes in at an angle)
	const float r = sqrtf(x * x + y * y);
	const float ang = atan2f(y, x);
	float a = 0.0f;
	float ash = 0.0f;	// 0 = black soot, 1 = pale ash / scorched earth
	const float grain = fbm(px * 22.0f, py * 22.0f, seed + 5u, 3);	// fine speckle
	const float blotch = fbm(px * 5.0f, py * 5.0f, seed + 9u, 4);	// broad unevenness
	// soot streaks are never ruler-straight: the angle they are looked up with wanders a little with distance
	const float wander = ang + (fbm(px * 3.0f + 40.0f, py * 3.0f + 40.0f, seed + 6u, 2) - 0.5f) * 0.9f;
	const float mottle = 0.82f + 0.18f * smooth(0.25f, 0.70f, blotch);	// the soot is never one flat black
	// a ragged outline: the distance the edges are looked up with is pushed in and out by fine noise, so the rim of the
	// soot is torn and crisp (still readable when the mark is only 30 pixels wide) instead of a soft round blur
	const float rag = fbm(px * 9.0f + 3.0f, py * 9.0f + 5.0f, seed + 11u, 3) - 0.5f;
	const float rr = r + rag * 0.15f;
	if (kind == KIND_SOFT)
	{
		a = smooth(0.92f, 0.10f, r) * 0.95f;
	}
	else if (kind == KIND_SHELL)
	{
		// a dense soot patch with a torn outline, a few broad smears thrown outwards and a faint smudge around it
		// (each picture has its own size of soot patch and its own rim: some crisp and torn, some soft and smoky)
		const float outline = 0.36f + 0.10f * unit(hash32(seed ^ 0x2C1B3C6Du)) + 0.32f * ringNoise(ang, 1.4f, seed + 1u, 3);
		const float core = smooth(outline, outline * (0.36f + 0.34f * unit(hash32(seed ^ 0x297A2D39u))), rr);
		const float rays = powf(ringNoise(wander, 3.2f, seed + 2u, 2), 2.0f) * 1.9f;
		const float reach = 0.70f + 0.26f * ringNoise(ang, 2.4f, seed + 3u, 2);
		const float streak = clamp01(rays) * smooth(reach, reach * 0.45f, rr) * 0.80f * (0.55f + 0.45f * grain);
		const float smudge = smooth(0.95f, 0.40f, r) * (0.06f + 0.16f * smooth(0.40f, 0.66f, fbm(px * 3.0f, py * 3.0f, seed + 7u, 3)));
		a = 1.0f - (1.0f - core * mottle) * (1.0f - streak) * (1.0f - smudge);
		ash = smooth(outline * 0.55f, outline * 1.15f, r) * 0.55f;
	}
	else if (kind == KIND_BLAST)
	{
		// dark torn core, soot smears reaching out, flecks of thrown soot, a thin haze over it all
		const float outline = 0.38f + 0.30f * ringNoise(ang, 2.0f, seed + 1u, 3);
		const float core = smooth(outline * 1.08f, outline * 0.64f, rr);
		const float rays = powf(ringNoise(wander, 5.0f, seed + 2u, 2), 2.0f) * 2.1f;
		const float reach = 0.74f + 0.23f * ringNoise(ang, 3.0f, seed + 3u, 2);
		const float streak = clamp01(rays) * smooth(reach, reach * 0.40f, rr) * 0.85f * (0.55f + 0.45f * grain);
		const float fleck = smooth(0.62f, 0.74f, fbm(px * 34.0f, py * 34.0f, seed + 4u, 2)) * smooth(0.96f, 0.50f, r) * smooth(0.10f, 0.40f, r) * 0.42f;
		const float haze = smooth(0.93f, 0.30f, r) * 0.20f * (0.5f + blotch);
		a = 1.0f - (1.0f - core * mottle) * (1.0f - streak) * (1.0f - fleck) * (1.0f - haze);
		ash = smooth(outline * 0.45f, outline * 1.5f, r) * 0.60f;
	}
	else if (kind == KIND_BURN)
	{
		// a wide charred area: ragged outline eaten into by noise, patchy inside (darker and lighter burnt ground),
		// paler ash towards the rim
		const float outline = 0.68f + 0.20f * ringNoise(ang, 2.6f, seed + 1u, 4);
		const float inside = (1.0f - r / outline) + (fbm(px * 7.0f, py * 7.0f, seed + 2u, 4) - 0.5f) * 0.55f;
		const float body = smooth(0.0f, 0.20f, inside);
		const float patch = 0.70f + 0.30f * smooth(0.30f, 0.70f, fbm(px * 3.3f, py * 3.3f, seed + 3u, 4));
		const float fleck = smooth(0.64f, 0.78f, fbm(px * 40.0f, py * 40.0f, seed + 4u, 2)) * smooth(0.97f, 0.60f, r) * 0.30f;
		a = body * patch * (0.78f + 0.22f * blotch) * (0.90f + 0.10f * grain) + fleck * (1.0f - body);
		// the very middle of a great burn is burnt blackest
		a = 1.0f - (1.0f - a) * (1.0f - smooth(outline * 0.55f, outline * 0.10f, rr) * 0.55f);
		ash = smooth(0.25f, 0.90f, r / outline) * 0.55f * (0.6f + 0.4f * blotch);
	}
	else	// KIND_WRECK
	{
		// Charred ground where a hull burnt out: no hard core and no clean outline. The outline has a few broad lobes
		// and bays (the distance it is looked up with wanders with broad noise and its reach changes round the patch),
		// its rim is torn by fine noise, bare ground shows through in gaps towards the rim, it is patchy inside, flecks
		// of pale ash lie on it and a little thrown soot lies just outside it. Only a few blotches near the middle,
		// where fuel and oil burnt, are a little darker.
		const float wob = (fbm(px * 2.4f + 11.0f, py * 2.4f + 17.0f, seed + 1u, 3) - 0.5f) * 0.52f;
		const float rw = r + wob + rag * 0.24f;
		const float outline = 0.60f + 0.34f * ringNoise(ang, 2.1f, seed + 3u, 3);
		float body = smooth(outline, outline * 0.72f, rw);
		const float gaps = smooth(0.54f, 0.70f, fbm(px * 6.5f + 2.0f, py * 6.5f + 8.0f, seed + 12u, 3)) * smooth(0.18f, 0.60f, rw / outline);
		body *= 1.0f - 0.55f * gaps;
		const float patch = 0.76f + 0.24f * smooth(0.28f, 0.66f, blotch);
		const float oil = smooth(0.46f, 0.62f, fbm(px * 4.2f + 5.0f, py * 4.2f + 9.0f, seed + 2u, 3)) * smooth(0.60f, 0.12f, r) * body;
		const float fleck = smooth(0.69f, 0.79f, fbm(px * 24.0f + 1.0f, py * 24.0f + 4.0f, seed + 13u, 2));
		const float thrown = smooth(0.62f, 0.76f, fbm(px * 21.0f + 9.0f, py * 21.0f + 3.0f, seed + 14u, 2)) * smooth(outline * 1.30f, outline * 0.70f, rw) * 0.26f;
		const float dust = smooth(0.94f, 0.40f, rw) * 0.07f * (0.4f + blotch);
		a = body * patch * (0.86f + 0.14f * grain);
		a = 1.0f - (1.0f - a) * (1.0f - oil * 0.42f) * (1.0f - dust);
		a = a * (1.0f - 0.25f * fleck) + thrown * (1.0f - body);
		ash = smooth(outline * 0.30f, outline * 0.95f, rw) * 0.80f;
		ash = ash + (1.45f - ash) * fleck * body;	// ash flecks are paler than the rim's dust
	}
	// every picture ends well inside its cell (so neighbours on the sheet never show at a mark's edge)
	const float edge = px * px > py * py ? fabsf(px) : fabsf(py);
	a *= smooth(0.97f, 0.86f, edge) * smooth(0.99f, 0.90f, sqrtf(px * px + py * py));
	*alpha = clamp01(a);
	// soot: near black with a little warm brown; ash: dusty grey-brown. The ground's own colour shows through the
	// thin parts, so this only needs to be dark and slightly uneven.
	const float t = clamp01(ash * (0.75f + 0.5f * grain));
	if (kind == KIND_WRECK)
	{
		// charred earth: dark brown-grey, paler and dustier towards the rim, with flecks of pale grey ash
		const float t2 = ash * (0.75f + 0.5f * grain);
		const float pale = t2 > 1.0f ? (t2 - 1.0f > 0.6f ? 0.6f : t2 - 1.0f) : 0.0f;
		rgb[0] = 0.115f + (0.235f - 0.115f) * t + 0.20f * pale;
		rgb[1] = 0.094f + (0.196f - 0.094f) * t + 0.19f * pale;
		rgb[2] = 0.078f + (0.158f - 0.078f) * t + 0.17f * pale;
	}
	else
	{
		// (charred, not pitch black: where many marks lie on each other the ground ends up this colour, lit by the sun)
		rgb[0] = 0.112f + (0.215f - 0.112f) * t;
		rgb[1] = 0.094f + (0.180f - 0.094f) * t;
		rgb[2] = 0.078f + (0.145f - 0.078f) * t;
	}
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
