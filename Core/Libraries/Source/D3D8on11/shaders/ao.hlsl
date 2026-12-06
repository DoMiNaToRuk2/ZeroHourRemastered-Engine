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

// D3D8on11 F4 chunk 2 (the F4 plan, docs\DX11_DESIGN.md): screen-space ambient occlusion, our own code after the published
// method of Jimenez et al. 2016 ("Practical Real-Time Strategies for Accurate Indirect Occlusion": a horizon search in a few
// screen-space slices around the view direction, the visible arc integrated analytically against the cosine of the normal
// projected into each slice).
//
// At OPAQUE's end of an armed frame:
//   1. ps_depth / ps_depth_ms: the scene's depth buffer into view-space depth (R32F; with MSAA the closest sample, as W2), the far
//      plane (no geometry) as kFar;
//   2. ps_main: per pixel (Low: per 2 x 2 pixels) the share of the hemisphere above the surface that nearby geometry leaves open,
//      normals rebuilt from the depth (from the neighbour on the side closer in depth, so silhouettes take their own surface's);
//      each slice's arc is divided by the open hemisphere's arc, so a pixel nothing occludes is exactly 1 (flat ground unchanged);
//      a sample counts only when it lies clearly above the pixel's tangent plane (kAngleBias: gentle terrain folds and the height
//      map's triangles stay open), within the radius (faded over the falloff) and, with a thickness, not far in front of it;
//   3. ps_denoise: a depth-aware 4 x 4 box matched to the 4 x 4 noise tile (0 to 2 passes);
//   4. ps_apply (ps_apply_px_ms once per pixel where its samples lie on one surface, ps_apply_ms per sample on edge pixels): each
//      sample takes the occlusion of the texel around it whose depth matches its own (joint bilateral), so a tank's occlusion
//      does not spill onto the ground samples of its edge pixels, and multiplies the world by 1 - strength x (1 - term); the
//      light the OPAQUE pass's additive draws added (t6 / t7) and depth-less overlays (t8 / t9) keep their light.
// The noise is a fixed function of the pixel (never of time), so a paused picture repeats exactly.

cbuffer AoConstants : register(b0)
{
	float4 g_proj;	// the D3D8 projection: _11, _22, _31, _32
	float4 g_proj2;	// _41, _42, _34, _44
	float4 g_lin;	// _33, _34, _43, _44 (depth buffer -> view-space depth, as W2)
	float4 g_vp;	// the D3D8 viewport: x, y, 2 / width, 2 / height
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), zw: the half-pixel offset the vertex stage adds in NDC
	float4 g_rect;	// the viewport in target pixels: x0, y0, x1, y1
	float4 g_ao0;	// x: radius (world units), y: 1 / (radius x falloff) (0 = a hard cut), z: strength, w: the angle bias (sine)
	float4 g_ao1;	// x: focal length in pixels (_11 x width / 2), y: the largest radius in pixels, z: slices, w: steps per side
	float4 g_ao2;	// x: thickness (0 = off), y: 1 / thickness, z: the occlusion's scale (1 High, 2 Low), w: debug (0 off, 1 the multiplier)
	float4 g_ao3;	// x: 1 = the ambient model, y: 1 = the terrain receives none (t4 / t5 hold the terrain's depth), z: 1 = t6 / t7 hold
	             	// the additive draws' mask, w: 1 = t8 / t9 hold the overlays' keep mask
	float4 g_sun;	// xyz: towards the sun in view space (0 = none)
	float4 g_ambient;	// xyz: the ambient light
	float4 g_diffuse;	// xyz: the sun's diffuse light
	float4 g_edge;	// x: the viewport depth at infinity, y: the relative MSAA edge step (0 = every pixel per sample)
	float4 g_size;	// x, y: the occlusion's size; z, w: the full size
};

Texture2DMS<float> g_depthMS : register(t0);	// the scene's depth buffer with MSAA
Texture2D<float> g_depth : register(t1);	// without MSAA
Texture2D<float> g_linear : register(t2);	// view-space depth (pass 1), full size
Texture2D<float> g_ao : register(t3);	// the occlusion term (passes 2 and 3)
Texture2DMS<float> g_terrainMS : register(t4);	// the depth at the terrain pass's end
Texture2D<float> g_terrain : register(t5);
Texture2DMS<float4> g_maskMS : register(t6);	// the light the OPAQUE pass's additive draws added (RGB)
Texture2D<float4> g_mask : register(t7);
Texture2DMS<float> g_keepMS : register(t8);	// 0 where a depth-less overlay was drawn
Texture2D<float> g_keep : register(t9);

static const float kFar = 1.0e9;	// view-space depth of the far plane (nothing drawn)
static const float kPi = 3.14159265;
static const float kHalfPi = 1.57079633;
static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);
static const float kOpen = 0.995;	// a visibility above this is exactly 1 (float noise on flat ground)

float4 vs_full(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// ---------------------------------------------------------------------------------------------------
// 1. The prefilter

float Linearise(float d)
{
	if (d >= 1.0)
		return kFar;
	const float ndc = (d - g_depthMap.x) * g_depthMap.y;
	const float z = (g_lin.z - ndc * g_lin.w) / (ndc * g_lin.y - g_lin.x);
	return abs(z);
}

float ps_depth(float4 position : SV_Position) : SV_Target
{
	return Linearise(g_depth.Load(int3(int2(position.xy), 0)));
}

float ps_depth_ms(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	uint w, h, count;
	g_depthMS.GetDimensions(w, h, count);
	float d = g_depthMS.Load(p, 0);
	for (uint s = 1; s < count; ++s)
		d = min(d, g_depthMS.Load(p, s));	// the closest sample: at an edge the nearer surface wins
	return Linearise(d);
}

// ---------------------------------------------------------------------------------------------------
// 2. The horizon search

/// The view-space position of the surface at target pixel coordinate pixel (a pixel's centre is + 0.5) and view depth z
float3 ViewPos(float2 pixel, float z)
{
	const float2 ndc = float2((pixel.x - g_vp.x) * g_vp.z - 1.0, 1.0 - (pixel.y - g_vp.y) * g_vp.w) - g_depthMap.zw;
	const float w = z * g_proj2.z + g_proj2.w;
	return float3((ndc.x * w - z * g_proj.z - g_proj2.x) / g_proj.x, (ndc.y * w - z * g_proj.w - g_proj2.y) / g_proj.y, z);
}

bool Inside(int2 p)
{
	return p.x >= (int)g_rect.x && p.y >= (int)g_rect.y && p.x < (int)g_rect.z && p.y < (int)g_rect.w;
}

float LinearAt(int2 p)
{
	return Inside(p) ? g_linear.Load(int3(p, 0)) : kFar;
}

/// The 4 x 4 ordered pattern (0..15) at p, and the same transposed: the slices' rotation and the steps' offset
float Pattern(int2 p)
{
	static const float k[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
	return k[(p.y & 3) * 4 + (p.x & 3)];
}

/// The visible part of a slice between the horizon angles hNeg <= 0 <= hPos (measured from the view vector), weighted by the
/// cosine to the projected normal at angle n: the integral of cos(t - n) |sin t| over [hNeg, hPos]
float Arc(float h, float n, float cosN, float sinN)
{
	return 0.25 * (cosN + 2.0 * h * sinN - cos(2.0 * h - n));
}

float ps_main(float4 position : SV_Position) : SV_Target
{
	const int2 q = int2(position.xy);
	const int scale = (int)(g_ao2.z + 0.5);
	const int2 px = q * scale;
	if (!Inside(px))
		return 1.0;
	const float z = g_linear.Load(int3(px, 0));
	if (z >= kFar * 0.5)
		return 1.0;
	const float2 centre = float2(px) + 0.5;
	const float3 P = ViewPos(centre, z);
	// The normal from the neighbours on the side closer in depth
	const float zl = LinearAt(px - int2(1, 0)), zr = LinearAt(px + int2(1, 0));
	const float zu = LinearAt(px - int2(0, 1)), zd = LinearAt(px + int2(0, 1));
	const float3 dx = abs(zl - z) < abs(zr - z) ? P - ViewPos(centre - float2(1.0, 0.0), zl) : ViewPos(centre + float2(1.0, 0.0), zr) - P;
	const float3 dy = abs(zu - z) < abs(zd - z) ? P - ViewPos(centre - float2(0.0, 1.0), zu) : ViewPos(centre + float2(0.0, 1.0), zd) - P;
	const float3 V = normalize(-P);
	float3 N = cross(dx, dy);
	const float nl = length(N);
	N = nl > 1e-12 ? N / nl : V;
	N = dot(N, V) < 0.0 ? -N : N;

	const float radius = g_ao0.x;
	const float radiusPx = min(radius * g_ao1.x / max(z, 1e-3), g_ao1.y);
	if (radiusPx < 1.0)
		return 1.0;	// the reach is under a pixel
	const uint slices = (uint)(g_ao1.z + 0.5), steps = (uint)(g_ao1.w + 0.5);
	const float r1 = (Pattern(px) + 0.5) / 16.0;
	const float r2 = (Pattern(px.yx) + 0.5) / 16.0;
	float visSum = 0.0, weightSum = 0.0;
	[loop]
	for (uint s = 0; s < slices; ++s)
	{
		const float phi = (s + r1) * kPi / slices;
		const float2 d2 = float2(cos(phi), sin(phi));	// in pixels (y down)
		const float3 dir = float3(d2.x, -d2.y, 0.0);	// in view space (y up)
		const float3 ortho = dir - dot(dir, V) * V;
		const float3 axis = normalize(cross(dir, V));
		const float3 projN = N - axis * dot(N, axis);
		const float projLen = length(projN);
		if (projLen < 1e-4)
			continue;
		const float cosN = clamp(dot(projN, V) / projLen, -1.0, 1.0);
		const float n = (dot(ortho, projN) < 0.0 ? -1.0 : 1.0) * acos(cosN);
		const float sinN = sin(n);
		const float lowPos = cos(n + kHalfPi), lowNeg = cos(n - kHalfPi);
		float cPos = lowPos, cNeg = lowNeg;
		[loop]
		for (uint j = 0; j < steps; ++j)
		{
			float t = (j + r2) / steps;
			t *= t;	// denser near the pixel
			const float off = max(t * radiusPx, j + 1.0);
			const int2 o = int2(round(d2 * off));
			[unroll]
			for (int side = 0; side < 2; ++side)
			{
				const int2 sp = side == 0 ? px + o : px - o;
				if (!Inside(sp))
					continue;	// off screen: open
				const float zs = g_linear.Load(int3(sp, 0));
				if (zs >= kFar * 0.5)
					continue;
				const float3 delta = ViewPos(float2(sp) + 0.5, zs) - P;
				const float dist = length(delta);
				if (dist < 1e-3)
					continue;
				const float3 h = delta / dist;
				float w = g_ao0.y > 0.0 ? saturate((radius - dist) * g_ao0.y) : (dist < radius ? 1.0 : 0.0);
				const float e = dot(N, h);	// the sine of the sample's elevation above the tangent plane
				w *= saturate((e - g_ao0.w) / g_ao0.w);
				if (g_ao2.x > 0.0)
					w *= saturate(2.0 - (z - zs) * g_ao2.y);	// thin occluders far in front count less
				const float c = dot(h, V);
				if (side == 0)
					cPos = max(cPos, lerp(lowPos, c, w));
				else
					cNeg = max(cNeg, lerp(lowNeg, c, w));
			}
		}
		const float hPos = n + min(acos(clamp(cPos, -1.0, 1.0)) - n, kHalfPi);
		const float hNeg = n + max(-acos(clamp(cNeg, -1.0, 1.0)) - n, -kHalfPi);
		const float open = cosN + n * sinN;	// the arc with nothing in the way
		const float vis = open > 1e-4 ? (Arc(hNeg, n, cosN, sinN) + Arc(hPos, n, cosN, sinN)) / open : 1.0;
		visSum += projLen * saturate(vis);
		weightSum += projLen;
	}
	float vis = weightSum > 0.0 ? visSum / weightSum : 1.0;
	vis = vis > kOpen ? 1.0 : vis;
	float share = 1.0;
	if (g_ao3.x > 0.5)
	{
		// the ambient model: only the ambient share of the pixel's light, A / (A + D N.L)
		const float a = dot(g_ambient.xyz, kLuma), d = dot(g_diffuse.xyz, kLuma) * saturate(dot(N, g_sun.xyz));
		share = a + d > 1e-4 ? a / (a + d) : 1.0;
	}
	return 1.0 - (1.0 - vis) * share;
}

// ---------------------------------------------------------------------------------------------------
// 3. The denoise (at the occlusion's resolution)

float SourceDepth(int2 q)
{
	const int scale = (int)(g_ao2.z + 0.5);
	return LinearAt(q * scale);
}

float ps_denoise(float4 position : SV_Position) : SV_Target
{
	const int2 q = int2(position.xy);
	const float z = SourceDepth(q);
	if (z >= kFar * 0.5)
		return 1.0;
	const int2 last = int2(g_size.xy) - 1;
	float sum = 0.0, weight = 0.0;
	[unroll]
	for (int y = -2; y <= 1; ++y)
	{
		[unroll]
		for (int x = -2; x <= 1; ++x)
		{
			const int2 c = clamp(q + int2(x, y), int2(0, 0), last);
			const float zc = SourceDepth(c);
			const float w = zc >= kFar * 0.5 ? 0.0 : saturate(1.0 - abs(zc - z) / (0.02 * z + 0.5));
			sum += w * g_ao.Load(int3(c, 0));
			weight += w;
		}
	}
	return weight > 1e-4 ? sum / weight : g_ao.Load(int3(q, 0));
}

// ---------------------------------------------------------------------------------------------------
// 4. The multiply

/// The occlusion term at target position pos (pixels) for a surface at view depth z: the 2 x 2 texels around it, each weighted by
/// how well its depth matches z (a texel of another surface counts for next to nothing); none matching = the closest in depth
float TermAt(float2 pos, float z)
{
	const float scale = g_ao2.z;
	const float2 a = pos / scale - 0.5;
	const int2 base = (int2)floor(a);
	const float2 f = a - base;
	const int2 last = int2(g_size.xy) - 1;
	float sum = 0.0, weight = 0.0, best = 1.0, bestDiff = 1e30;
	[unroll]
	for (int k = 0; k < 4; ++k)
	{
		const int2 o = int2(k & 1, k >> 1);
		const int2 c = clamp(base + o, int2(0, 0), last);
		const float zc = SourceDepth(c);
		const float v = g_ao.Load(int3(c, 0));
		const float diff = abs(zc - z) / max(z, 1e-3);
		const float bw = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y);
		const float w = bw / (1.0 + diff * 200.0) * (diff < 0.05 ? 1.0 : 0.0);
		sum += w * v;
		weight += w;
		if (diff < bestDiff)
		{
			bestDiff = diff;
			best = v;
		}
	}
	return weight > 1e-4 ? sum / weight : best;
}

float MaskValue(float4 v)
{
	return saturate(max(v.r, max(v.g, v.b)));
}

float4 Multiplier(float term, bool terrain, float keep)
{
	float m = saturate(1.0 - g_ao0.z * (1.0 - term));
	m = terrain ? 1.0 : m;
	m = lerp(m, 1.0, saturate(keep));
	return float4(m, m, m, 1.0);
}

float4 ps_apply(float4 position : SV_Position) : SV_Target
{
	const int2 px = int2(position.xy);
	const float d = g_depth.Load(int3(px, 0));
	const float z = Linearise(d);
	const bool terrain = g_ao3.y > 0.5 && g_terrain.Load(int3(px, 0)) == d;
	float keep = g_ao3.z > 0.5 ? MaskValue(g_mask.Load(int3(px, 0))) : 0.0;
	keep = g_ao3.w > 0.5 ? max(keep, 1.0 - g_keep.Load(int3(px, 0))) : keep;
	if (z >= kFar * 0.5)
		return float4(1.0, 1.0, 1.0, 1.0);
	return Multiplier(TermAt(position.xy, z), terrain, keep);
}

/// The samples of px lie on more than one surface (the shadows' test: a relative depth step against the depth at infinity)
bool IsEdge(int2 px)
{
	uint w, h, count;
	g_depthMS.GetDimensions(w, h, count);
	float lo = 1.0, hi = 0.0;
	for (uint s = 0; s < count; ++s)
	{
		const float d = g_depthMS.Load(px, s);
		lo = min(lo, d);
		hi = max(hi, d);
	}
	return hi - lo > g_edge.y * max(g_edge.x - lo, 1e-7);
}

float4 ApplySample(int2 px, uint s, float2 pos)
{
	const float d = g_depthMS.Load(px, s);
	const float z = Linearise(d);
	const bool terrain = g_ao3.y > 0.5 && g_terrainMS.Load(px, s) == d;
	float keep = g_ao3.z > 0.5 ? MaskValue(g_maskMS.Load(px, s)) : 0.0;
	keep = g_ao3.w > 0.5 ? max(keep, 1.0 - g_keepMS.Load(px, s)) : keep;
	if (z >= kFar * 0.5)
		return float4(1.0, 1.0, 1.0, 1.0);
	return Multiplier(TermAt(pos, z), terrain, keep);
}

float4 ps_apply_px_ms(float4 position : SV_Position) : SV_Target
{
	const int2 px = int2(position.xy);
	if (g_edge.w < 0.5 && IsEdge(px))
		discard;
	// one surface: sample 0's depth and the pixel's centre; the masks averaged over the samples
	uint w, h, count;
	g_depthMS.GetDimensions(w, h, count);
	const float d = g_depthMS.Load(px, 0);
	const float z = Linearise(d);
	const bool terrain = g_ao3.y > 0.5 && g_terrainMS.Load(px, 0) == d;
	float keep = 0.0;
	for (uint s = 0; s < count; ++s)
	{
		float k = g_ao3.z > 0.5 ? MaskValue(g_maskMS.Load(px, s)) : 0.0;
		k = g_ao3.w > 0.5 ? max(k, 1.0 - g_keepMS.Load(px, s)) : k;
		keep += k;
	}
	keep /= (float)max(count, 1u);
	if (z >= kFar * 0.5)
		return float4(1.0, 1.0, 1.0, 1.0);
	return Multiplier(TermAt(position.xy, z), terrain, keep);
}

float4 ps_apply_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	const int2 px = int2(position.xy);
	if (!IsEdge(px))
		discard;
	return ApplySample(px, sampleIndex, float2(px) + 0.5 + g_depthMS.GetSamplePosition(sampleIndex));
}
