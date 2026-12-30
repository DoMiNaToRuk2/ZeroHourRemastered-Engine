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

// D3D8on11 cloudcore track: the CPU half of the volumetric clouds, pure maths (no device, no game headers), so the renderer
// (d3d8on11_clouds.cpp) and the offline picture harness (scratch tools) build the very same constants and noise.
//  - ZhrClouds::checkFrame: SetCloudFrame's range checks.
//  - ZhrClouds::makeNoise: ZHR_CloudNoise, our own tileable 3D noise (RGBA8, n^3): R = Perlin-Worley billows, G / B = Worley
//    detail at two sizes, A = Perlin. Hashes only (no random generator of the game or of the C library).
//  - ZhrClouds::build: the camera, the light and every cloud's box, screen rectangle and parameters for shaders\clouds.hlsl,
//    back to front.

#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace ZhrClouds
{

const int kNoiseSize = 64;	///< the noise texture's side (64^3 RGBA8 = 1 MB)
const int kMax = REMASTER_CLOUD_MAX;
const int kGroundN = REMASTER_CLOUD_GROUND_N;	///< the fog's ground grid's side
const int kGroundVec = (kGroundN * kGroundN + 3) / 4;	///< float4 per cloud

/// Steps through a cloud and towards the sun, by quality (low, medium, high)
inline int marchSteps(unsigned quality) { return quality >= 2 ? 64 : (quality == 1 ? 40 : 24); }
inline int lightSteps(unsigned quality) { return quality >= 2 ? 5 : (quality == 1 ? 4 : 2); }

// gas2 (cheaper fog, user 2026-12-19: "very expensive ... super low FPS"): the FOG clouds (the toxin / anthrax fields) are marched
// in a smaller picture (a part of the back buffer's size), with steps fitted to the ray's length through the fog, and scaled up
// over the scene with the depth (ps_upsample). The other shapes (nuke, shock waves) keep the full-size march unchanged.
/// The small picture's size as a part of the back buffer's, by quality
inline float fogScale(unsigned quality) { return quality >= 2 ? 0.5f : (quality == 1 ? 0.5f : 0.375f); }
/// The most steps through one fog cloud (fewer when the ray's path through it is short), towards the sun, for its ground shadow.
/// The same as the full-size march (fewer light steps made the fog whiter and thinner-looking): the saving is the picture's size
inline int fogSteps(unsigned quality) { return marchSteps(quality); }
inline int fogLightSteps(unsigned quality) { return lightSteps(quality); }
inline int fogShadowSteps(unsigned quality) { return quality >= 2 ? 6 : (quality == 1 ? 4 : 3); }
/// The shortest step through the fog, x its height
inline float fogMinStep(unsigned quality) { return quality >= 2 ? 0.04f : (quality == 1 ? 0.06f : 0.1f); }
/// The frame's budget: the nearest fog clouds get the full steps until their small-picture area x steps reaches this many
/// small pictures marched at full steps; the rest (farther, behind) get half the steps (at least 8)
inline float fogBudgetScreens(unsigned quality) { return quality >= 2 ? 3.0f : (quality == 1 ? 2.0f : 1.5f); }

/// The fog's small picture (gas2); nullptr to build() = the old way (every cloud full size, in one back-to-front list)
struct FogFast
{
	unsigned lowW, lowH;	///< the small picture's size
};

struct Constants
{
	float lin[4];	///< the projection's _33, _34, _43, _44
	float depthMap[4];	///< viewport MinZ, 1 / (MaxZ - MinZ), samples, 0
	float k[4];	///< pixel to view slope: x / d = px * k0 + k1, y / d = py * k2 + k3
	float camPos[4];	///< xyz world, w: the clock
	float right[4];	///< xyz: the camera's right in the world, w: march steps
	float up[4];	///< xyz: the camera's up, w: light steps
	float fwd[4];	///< xyz: the camera's forward (one unit of view depth), w: 1 / noise size
	float sun[4];	///< xyz: towards the sun (unit), w: 0
	float sunColor[4];	///< rgb, w: 0
	float sky[4];	///< rgb, w: 0
	float ground[4];	///< rgb, w: 0
	float rect[kMax][4];	///< clip-space rectangle x0, y0, x1, y1
	float c0[kMax][4];	///< position xyz, radius
	float c1[kMax][4];	///< height, shape, extinction per unit density (world), opacity
	float c2[kMax][4];	///< litColor, 1 / noiseScale
	float c3[kMax][4];	///< shadeColor, churn
	float c4[kMax][4];	///< glowColor, 1 / glowRadius (0 = none)
	float c5[kMax][4];	///< glowPosition, shadow
	float c6[kMax][4];	///< offset (+ seed), density
	float c7[kMax][4];	///< shapeParams 0..3
	float c8[kMax][4];	///< shapeParams 4..5, the light march's length, 0
	float boxMin[kMax][4];	///< the density's box (world)
	float boxMax[kMax][4];
	float terrain[kMax * kGroundVec][4];	///< FOG: the ground grid (RemasterCloud.ground), kGroundVec float4 per cloud
	float low[4];	///< gas2: target pixels per small pixel (x, y), the fog's shortest step (x its height), ground shadow steps
	float low2[4];	///< gas2: steps towards the sun, the small picture's width, height, 0
	float fogRect[4];	///< gas2: clip-space rectangle round every fog cloud (a small pixel's margin)
};

inline bool inRange(float v, float lo, float hi) { return v >= lo && v <= hi; }	// false for NaN

/// SetCloudFrame's checks (true = acceptable)
inline bool checkFrame(const RemasterCloudFrame& f)
{
	bool ok = f.size == sizeof(RemasterCloudFrame) && f.count <= (unsigned)kMax && f.quality <= 2u && (f.flags & ~1u) == 0u && inRange(f.time, 0.0f, 1e7f);
	for (unsigned r : f.reserved)
		ok = ok && r == 0;
	for (int k = 0; k < 3 && ok; ++k)
		ok = inRange(f.sunTowards[k], -1e7f, 1e7f) && inRange(f.sunColor[k], 0.0f, 4.0f) && inRange(f.skyColor[k], 0.0f, 4.0f) && inRange(f.groundColor[k], 0.0f, 4.0f);
	for (float v : f.view)
		ok = ok && inRange(v, -1e7f, 1e7f);
	for (unsigned i = 0; ok && i < f.count; ++i)
	{
		const RemasterCloud& c = f.clouds[i];
		ok = inRange(c.radius, 1.0f, 5000.0f) && inRange(c.height, 1.0f, 5000.0f) && c.shape < (unsigned)REMASTER_CLOUD_SHAPE_COUNT
			&& inRange(c.density, 0.0f, 8.0f) && inRange(c.opacity, 0.0f, 1.0f) && inRange(c.noiseScale, 4.0f, 5000.0f) && inRange(c.churn, 0.0f, 8.0f)
			&& inRange(c.glowRadius, 0.0f, 5000.0f) && inRange(c.shadow, 0.0f, 1.0f) && inRange(c.seed, 0.0f, 1000.0f) && c.reserved[0] == 0.0f && c.reserved[1] == 0.0f;
		for (int k = 0; k < 3 && ok; ++k)
			ok = inRange(c.position[k], -1e6f, 1e6f) && inRange(c.litColor[k], 0.0f, 4.0f) && inRange(c.shadeColor[k], 0.0f, 4.0f)
				&& inRange(c.glowColor[k], 0.0f, 64.0f) && inRange(c.glowPosition[k], -1e6f, 1e6f) && inRange(c.offset[k], -1e7f, 1e7f);
		for (int k = 0; k < 6 && ok; ++k)
			ok = inRange(c.shapeParams[k], -4.0f, 4.0f);
		for (float g : c.ground)
			ok = ok && inRange(g, -5000.0f, 5000.0f);
	}
	return ok;
}

// ---------------------------------------------------------------------------------------------------
// ZHR_CloudNoise

inline uint32_t hash3(int x, int y, int z, uint32_t salt)
{
	uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ (uint32_t)z * 0xcb1ab31fu ^ salt * 0x9e3779b9u;
	h ^= h >> 15;
	h *= 0x2c1b3c6du;
	h ^= h >> 12;
	h *= 0x297a2d39u;
	h ^= h >> 15;
	return h;
}
inline float h01(uint32_t h) { return (float)(h & 0xffffffu) / 16777216.0f; }
inline int wrap(int v, int p) { v %= p; return v < 0 ? v + p : v; }
inline float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

/// Tileable gradient noise of period p cells at the point (x, y, z) in cells; about -1..1
inline float perlin(float x, float y, float z, int p, uint32_t salt)
{
	const int ix = (int)floorf(x), iy = (int)floorf(y), iz = (int)floorf(z);
	const float fx = x - ix, fy = y - iy, fz = z - iz;
	float v[8];
	for (int c = 0; c < 8; ++c)
	{
		const int dx = c & 1, dy = (c >> 1) & 1, dz = (c >> 2) & 1;
		const uint32_t h = hash3(wrap(ix + dx, p), wrap(iy + dy, p), wrap(iz + dz, p), salt);
		// one of 12 edge directions
		static const float g[12][3] = { {1,1,0},{-1,1,0},{1,-1,0},{-1,-1,0},{1,0,1},{-1,0,1},{1,0,-1},{-1,0,-1},{0,1,1},{0,-1,1},{0,1,-1},{0,-1,-1} };
		const float* gg = g[h % 12u];
		v[c] = gg[0] * (fx - dx) + gg[1] * (fy - dy) + gg[2] * (fz - dz);
	}
	const float u = fade(fx), w = fade(fy), t = fade(fz);
	const float a = v[0] + (v[1] - v[0]) * u, b = v[2] + (v[3] - v[2]) * u, c = v[4] + (v[5] - v[4]) * u, d = v[6] + (v[7] - v[6]) * u;
	const float e = a + (b - a) * w, f = c + (d - c) * w;
	return e + (f - e) * t;
}

/// Tileable cellular noise of period p cells: 1 - the distance to the nearest feature point (0..1; 1 at a point: round billows)
inline float worley(float x, float y, float z, int p, uint32_t salt)
{
	const int ix = (int)floorf(x), iy = (int)floorf(y), iz = (int)floorf(z);
	float best = 9.0f;
	for (int dz = -1; dz <= 1; ++dz)
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int cx = ix + dx, cy = iy + dy, cz = iz + dz;
				const uint32_t h = hash3(wrap(cx, p), wrap(cy, p), wrap(cz, p), salt);
				const float px = cx + h01(h), py = cy + h01(h * 747796405u + 1u), pz = cz + h01(h * 2891336453u + 7u);
				const float ddx = px - x, ddy = py - y, ddz = pz - z;
				const float d2 = ddx * ddx + ddy * ddy + ddz * ddz;
				if (d2 < best)
					best = d2;
			}
	const float d = sqrtf(best);
	return d < 1.0f ? 1.0f - d : 0.0f;
}

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline float remap(float v, float lo0, float hi0, float lo1, float hi1) { return lo1 + (v - lo0) / (hi0 - lo0 > 1e-6f ? hi0 - lo0 : 1e-6f) * (hi1 - lo1); }

/// Fills rgba (n^3 x 4 bytes, x fastest) with ZHR_CloudNoise. Each channel is then stretched to the full range (its mean to
/// the middle, two standard deviations to either end), so the billows have strong contrast whatever the mixes give.
inline void makeNoise(unsigned char* rgba, int n)
{
	const size_t count = (size_t)n * n * n;
	float* vals = new float[count * 4];
	for (int z = 0; z < n; ++z)
		for (int y = 0; y < n; ++y)
			for (int x = 0; x < n; ++x)
			{
				const float u = (x + 0.5f) / n, v = (y + 0.5f) / n, w = (z + 0.5f) / n;
				// Perlin fbm, period 4 cells at the base
				float pf = 0.0f, amp = 1.0f, norm = 0.0f;
				for (int o = 0, f = 4; o < 4; ++o, f *= 2, amp *= 0.5f)
				{
					pf += amp * perlin(u * f, v * f, w * f, f, 11u + o);
					norm += amp;
				}
				pf = clamp01(pf / norm * 0.9f + 0.5f);
				// Worley fbm at three sizes
				const float w1 = worley(u * 4, v * 4, w * 4, 4, 101u), w2 = worley(u * 8, v * 8, w * 8, 8, 102u), w3 = worley(u * 16, v * 16, w * 16, 16, 103u);
				const float w4 = worley(u * 32, v * 32, w * 32, 32, 104u);
				const float wl = w1 * 0.625f + w2 * 0.25f + w3 * 0.125f;
				// Perlin-Worley: the Perlin's soft shapes, made round and billowy by the cells
				const float pw = clamp01(remap(pf, wl - 1.0f, 1.0f, 0.0f, 1.0f));
				float* o = vals + 4 * ((size_t)(z * n + y) * n + x);
				o[0] = pw * 0.5f + wl * 0.5f;
				o[1] = w2 * 0.625f + w3 * 0.25f + w4 * 0.125f;
				o[2] = w3 * 0.625f + w4 * 0.375f;
				o[3] = pf;
			}
	for (int ch = 0; ch < 4; ++ch)
	{
		double s = 0.0, s2 = 0.0;
		for (size_t i = 0; i < count; ++i)
		{
			s += vals[i * 4 + ch];
			s2 += (double)vals[i * 4 + ch] * vals[i * 4 + ch];
		}
		const double mean = s / count, var = s2 / count - mean * mean;
		const float sd = var > 1e-12 ? (float)sqrt(var) : 1.0f;
		for (size_t i = 0; i < count; ++i)
		{
			const float v = clamp01(0.5f + (vals[i * 4 + ch] - (float)mean) / (4.0f * sd));
			rgba[i * 4 + ch] = (unsigned char)(v * 255.0f + 0.5f);
		}
	}
	delete[] vals;
}

// ---------------------------------------------------------------------------------------------------
// The frame's constants

/// The camera and the picture, as the renderer knows them
struct View
{
	float proj33, proj34, proj43, proj44, proj11, proj22, proj31, proj32;
	float minZ, maxZ;
	double vx, vy, vw, vh;	///< the viewport in the target's pixels
	unsigned width, height;	///< the target's size
	unsigned samples;
};

/// The cloud's density box (world): the noise may push it a little beyond radius / height
inline void densityBox(const RemasterCloud& c, float mn[3], float mx[3])
{
	if (c.shape == (unsigned)REMASTER_CLOUD_SHAPE_FUELAIR || c.shape == (unsigned)REMASTER_CLOUD_SHAPE_NAPALM || c.shape == (unsigned)REMASTER_CLOUD_SHAPE_ALPHA)
	{
		// all its light reaches; glowPosition is the ground's slope there: on a hillside the ground lies lower on one side
		const float slope = 0.6f * c.radius * (fabsf(c.glowPosition[0]) + fabsf(c.glowPosition[1]));
		for (int k = 0; k < 3; ++k)
		{
			mn[k] = c.position[k] - (k == 2 ? 30.0f + slope : c.radius);
			mx[k] = c.position[k] + (k == 2 ? c.height + 60.0f + slope : c.radius);
		}
		return;
	}
	if (c.shape == (unsigned)REMASTER_CLOUD_SHAPE_BLAST)
	{
		// the glow's sphere round the ball
		const float zb = c.position[2] + c.shapeParams[1] * c.height;
		for (int k = 0; k < 3; ++k)
		{
			mn[k] = (k == 2 ? zb : c.position[k]) - c.radius;
			mx[k] = (k == 2 ? zb : c.position[k]) + c.radius;
		}
		return;
	}
	const float wide = (c.shape == (unsigned)REMASTER_CLOUD_SHAPE_COLUMN && c.shapeParams[0] > 1.0f) ? c.shapeParams[0] : 1.0f;
	const float r = c.radius * 1.08f * wide;
	mn[0] = c.position[0] - r;
	mn[1] = c.position[1] - r;
	float gLo = 0.0f, gHi = 0.0f;
	if (c.shape == (unsigned)REMASTER_CLOUD_SHAPE_FOG)
		for (float g : c.ground)
		{
			gLo = g < gLo ? g : gLo;
			gHi = g > gHi ? g : gHi;
		}
	mn[2] = c.position[2] + gLo - c.height * 0.04f - 2.0f;
	mx[0] = c.position[0] + r;
	mx[1] = c.position[1] + r;
	mx[2] = c.position[2] + gHi + c.height * 1.06f;
}

/// Builds the constants; returns how many clouds are drawn (on the screen, back to front in the arrays). rect* = the union of
/// their screen rectangles in the target's pixels.
inline int build(const RemasterCloudFrame& f, const View& v, Constants& c, int& rx0, int& ry0, int& rx1, int& ry1,
	const FogFast* fast = nullptr, int* fogCount = nullptr)
{
	memset(&c, 0, sizeof(c));
	const float flip = v.proj34 < 0.0f ? -1.0f : 1.0f;
	c.lin[0] = v.proj33;
	c.lin[1] = v.proj34;
	c.lin[2] = v.proj43;
	c.lin[3] = v.proj44;
	c.depthMap[0] = v.minZ;
	c.depthMap[1] = v.maxZ > v.minZ ? 1.0f / (v.maxZ - v.minZ) : 1.0f;
	c.depthMap[2] = (float)v.samples;
	const double k0 = 2.0 / (v.vw * v.proj11), k1 = (-2.0 * v.vx / v.vw - 1.0 - flip * v.proj31) / v.proj11;
	const double k2 = -2.0 / (v.vh * v.proj22), k3 = (2.0 * v.vy / v.vh + 1.0 - flip * v.proj32) / v.proj22;
	c.k[0] = (float)k0;
	c.k[1] = (float)k1;
	c.k[2] = (float)k2;
	c.k[3] = (float)k3;
	// the view matrix's rows are the camera's axes in the world; the camera sits at -R^T t
	const float* m = f.view;
	for (int k = 0; k < 3; ++k)
	{
		c.right[k] = m[k];
		c.up[k] = m[4 + k];
		c.fwd[k] = flip * m[8 + k];
		c.camPos[k] = -(m[k] * m[3] + m[4 + k] * m[7] + m[8 + k] * m[11]);
	}
	c.camPos[3] = f.time;
	c.right[3] = (float)marchSteps(f.quality);
	c.up[3] = (float)lightSteps(f.quality);
	c.fwd[3] = 1.0f / kNoiseSize;
	float sl = sqrtf(f.sunTowards[0] * f.sunTowards[0] + f.sunTowards[1] * f.sunTowards[1] + f.sunTowards[2] * f.sunTowards[2]);
	float sun[3] = { 0.0f, 0.0f, 1.0f };
	if (sl > 1e-6f && f.sunTowards[2] > 0.0f)
		for (int k = 0; k < 3; ++k)
			sun[k] = f.sunTowards[k] / sl;
	if (sun[2] < 0.25f)
	{
		// a very low sun would make the ground shadow endless: lift it to 14 degrees for the clouds
		const float h = sqrtf(sun[0] * sun[0] + sun[1] * sun[1]);
		const float s = h > 1e-6f ? 0.9682f / h : 0.0f;
		sun[0] *= s;
		sun[1] *= s;
		sun[2] = 0.25f;
	}
	for (int k = 0; k < 3; ++k)
	{
		c.sun[k] = sun[k];
		c.sunColor[k] = f.sunColor[k];
		c.sky[k] = f.skyColor[k];
		c.ground[k] = f.groundColor[k];
	}

	struct Item { int index; float depth; float x0, y0, x1, y1; };
	Item items[kMax];
	int n = 0;
	double ux0 = 1e9, uy0 = 1e9, ux1 = -1e9, uy1 = -1e9;
	const double lx = v.vx > 0.0 ? v.vx : 0.0, ly = v.vy > 0.0 ? v.vy : 0.0;
	const double hx = v.vx + v.vw < v.width ? v.vx + v.vw : v.width, hy = v.vy + v.vh < v.height ? v.vy + v.vh : v.height;
	for (unsigned i = 0; i < f.count; ++i)
	{
		const RemasterCloud& cl = f.clouds[i];
		if (!(cl.opacity > 0.002f) || !(cl.density > 0.0f))
			continue;
		float mn[3], mx[3];
		densityBox(cl, mn, mx);
		// the ground shadow reaches away from the sun: the box of what is drawn includes it
		float smn[3] = { mn[0], mn[1], mn[2] }, smx[3] = { mx[0], mx[1], mx[2] };
		if (cl.shadow > 0.0f && cl.shape != (unsigned)REMASTER_CLOUD_SHAPE_FUELAIR && cl.shape != (unsigned)REMASTER_CLOUD_SHAPE_NAPALM && cl.shape != (unsigned)REMASTER_CLOUD_SHAPE_ALPHA)	// (these three's shadow is their scorched ground)
		{
			const float reach = cl.height * 1.06f / sun[2];
			const float ox = -sun[0] * reach, oy = -sun[1] * reach;
			if (ox < 0.0f) smn[0] += ox; else smx[0] += ox;
			if (oy < 0.0f) smn[1] += oy; else smx[1] += oy;
			smn[2] -= cl.height * 0.25f + 20.0f;	// the ground beside may lie lower
		}
		bool behind = false, allBehind = true;
		double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
		float nearest = 1e30f;
		for (int k = 0; k < 8; ++k)
		{
			const float p[3] = { (k & 1) ? smx[0] : smn[0], (k & 2) ? smx[1] : smn[1], (k & 4) ? smx[2] : smn[2] };
			const float x = p[0] * m[0] + p[1] * m[1] + p[2] * m[2] + m[3];
			const float y = p[0] * m[4] + p[1] * m[5] + p[2] * m[6] + m[7];
			const float d = flip * (p[0] * m[8] + p[1] * m[9] + p[2] * m[10] + m[11]);
			if (d < nearest)
				nearest = d;
			if (!(d > 1.0f))
			{
				behind = true;
				continue;
			}
			allBehind = false;
			const double px = (x / d - k1) / k0, py = (y / d - k3) / k2;
			if (px < x0) x0 = px;
			if (px > x1) x1 = px;
			if (py < y0) y0 = py;
			if (py > y1) y1 = py;
		}
		if (allBehind)
			continue;
		if (behind)
		{
			x0 = lx; y0 = ly; x1 = hx; y1 = hy;	// the camera is inside or beside the box: the whole view
		}
		if (x0 < lx) x0 = lx;
		if (y0 < ly) y0 = ly;
		if (x1 > hx) x1 = hx;
		if (y1 > hy) y1 = hy;
		if (!(x1 > x0) || !(y1 > y0))
			continue;
		// the box's middle's depth orders them
		const float cx = 0.5f * (mn[0] + mx[0]), cy = 0.5f * (mn[1] + mx[1]), cz = 0.5f * (mn[2] + mx[2]);
		const float depth = flip * (cx * m[8] + cy * m[9] + cz * m[10] + m[11]);
		Item& it = items[n++];
		it.index = (int)i;
		it.depth = depth;
		it.x0 = (float)floor(x0);
		it.y0 = (float)floor(y0);
		it.x1 = (float)ceil(x1);
		it.y1 = (float)ceil(y1);
		(void)nearest;
	}
	// back to front (insertion sort: at most 128); gas2: with the small fog picture, every fog cloud first (back to front among
	// themselves, drawn into the small picture), then the other shapes (back to front, full size over it)
	const auto isFog = [&](const Item& it) { return fast != nullptr && (f.clouds[it.index].shape == (unsigned)REMASTER_CLOUD_SHAPE_FOG
		|| f.clouds[it.index].shape == (unsigned)REMASTER_CLOUD_SHAPE_BLAST
		|| f.clouds[it.index].shape == (unsigned)REMASTER_CLOUD_SHAPE_FUELAIR || f.clouds[it.index].shape == (unsigned)REMASTER_CLOUD_SHAPE_NAPALM
		|| f.clouds[it.index].shape == (unsigned)REMASTER_CLOUD_SHAPE_ALPHA); };
	for (int i = 1; i < n; ++i)
	{
		Item t = items[i];
		int j = i - 1;
		while (j >= 0 && (isFog(items[j]) == isFog(t) ? items[j].depth < t.depth : (!isFog(items[j]) && isFog(t))))
		{
			items[j + 1] = items[j];
			--j;
		}
		items[j + 1] = t;
	}
	int nFog = 0;
	while (nFog < n && isFog(items[nFog]))
		++nFog;
	if (fogCount)
		*fogCount = nFog;
	for (int s = 0; s < n; ++s)
	{
		const Item& it = items[s];
		const RemasterCloud& cl = f.clouds[it.index];
		if (it.x0 < ux0) ux0 = it.x0;
		if (it.y0 < uy0) uy0 = it.y0;
		if (it.x1 > ux1) ux1 = it.x1;
		if (it.y1 > uy1) uy1 = it.y1;
		c.rect[s][0] = (float)(it.x0 / v.width * 2.0 - 1.0);
		c.rect[s][1] = (float)(1.0 - it.y0 / v.height * 2.0);
		c.rect[s][2] = (float)(it.x1 / v.width * 2.0 - 1.0);
		c.rect[s][3] = (float)(1.0 - it.y1 / v.height * 2.0);
		float mn[3], mx[3];
		densityBox(cl, mn, mx);
		const float narrow = cl.radius < cl.height ? cl.radius : cl.height;
		for (int k = 0; k < 3; ++k)
		{
			c.c0[s][k] = cl.position[k];
			c.c2[s][k] = cl.litColor[k];
			c.c3[s][k] = cl.shadeColor[k];
			c.c4[s][k] = cl.glowColor[k];
			c.c5[s][k] = cl.glowPosition[k];
			c.c6[s][k] = cl.offset[k];
			c.boxMin[s][k] = mn[k];
			c.boxMax[s][k] = mx[k];
		}
		c.c6[s][0] += cl.seed * 37.0f;	// another place in the noise per seed
		c.c6[s][1] += cl.seed * 53.0f;
		c.c0[s][3] = cl.radius;
		c.c1[s][0] = cl.height;
		c.c1[s][1] = (float)cl.shape;
		c.c1[s][2] = 6.0f / (narrow > 1.0f ? narrow : 1.0f);	// about 6 optical depths through the narrow side at density 1
		c.c1[s][3] = cl.opacity;
		c.c2[s][3] = 1.0f / cl.noiseScale;
		c.c3[s][3] = cl.churn;
		c.c4[s][3] = cl.glowRadius > 0.5f ? 1.0f / cl.glowRadius : 0.0f;
		c.c5[s][3] = cl.shadow;
		c.c6[s][3] = cl.density;
		for (int k = 0; k < 4; ++k)
			c.c7[s][k] = cl.shapeParams[k];
		c.c8[s][0] = cl.shapeParams[4];
		c.c8[s][1] = cl.shapeParams[5];
		c.c8[s][2] = narrow * 0.8f;	// the light march's length
		if (cl.shape == (unsigned)REMASTER_CLOUD_SHAPE_FOG)
			for (int g = 0; g < kGroundN * kGroundN; ++g)
				c.terrain[s * kGroundVec + g / 4][g % 4] = cl.ground[g];
	}
	if (fast != nullptr && nFog > 0)
	{
		const unsigned q = f.quality;
		const double sx = (double)v.width / (double)fast->lowW, sy = (double)v.height / (double)fast->lowH;
		c.low[0] = (float)sx;
		c.low[1] = (float)sy;
		c.low[2] = fogMinStep(q);
		c.low[3] = (float)fogShadowSteps(q);
		c.low2[0] = (float)fogLightSteps(q);
		c.low2[1] = (float)fast->lowW;
		c.low2[2] = (float)fast->lowH;
		// the frame's budget, nearest first (the array is back to front)
		const int full = fogSteps(q);
		const int cheap = full / 2 > 8 ? full / 2 : 8;
		const double budget = fogBudgetScreens(q) * (double)fast->lowW * (double)fast->lowH * full;
		double spent = 0.0;
		double fx0 = 1e9, fy0 = 1e9, fx1 = -1e9, fy1 = -1e9;
		for (int s = nFog - 1; s >= 0; --s)
		{
			const Item& it = items[s];
			const double area = (double)(it.x1 - it.x0) * (double)(it.y1 - it.y0) / (sx * sy);
			const int steps = spent + area * full <= budget ? full : cheap;
			spent += area * steps;
			c.c8[s][3] = (float)steps;
			if (it.x0 < fx0) fx0 = it.x0;
			if (it.y0 < fy0) fy0 = it.y0;
			if (it.x1 > fx1) fx1 = it.x1;
			if (it.y1 > fy1) fy1 = it.y1;
		}
		// a small pixel's margin, on the small pixels' grid, inside the target
		fx0 = floor(fx0 / sx - 1.0) * sx;
		fy0 = floor(fy0 / sy - 1.0) * sy;
		fx1 = ceil(fx1 / sx + 1.0) * sx;
		fy1 = ceil(fy1 / sy + 1.0) * sy;
		if (fx0 < 0.0) fx0 = 0.0;
		if (fy0 < 0.0) fy0 = 0.0;
		if (fx1 > v.width) fx1 = v.width;
		if (fy1 > v.height) fy1 = v.height;
		c.fogRect[0] = (float)(fx0 / v.width * 2.0 - 1.0);
		c.fogRect[1] = (float)(1.0 - fy0 / v.height * 2.0);
		c.fogRect[2] = (float)(fx1 / v.width * 2.0 - 1.0);
		c.fogRect[3] = (float)(1.0 - fy1 / v.height * 2.0);
	}
	rx0 = n ? (int)ux0 : 0;
	ry0 = n ? (int)uy0 : 0;
	rx1 = n ? (int)ux1 : 0;
	ry1 = n ? (int)uy1 : 0;
	return n;
}

} // namespace ZhrClouds
