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
//
// F4 chunk 3:
//   - the ambient model takes the sun's visibility from the shadow map's receivers' pass (t10 / t11, "lit": the occlusion takes
//     away only the light the sun does not add where the sun really reaches) and the frame's dynamic point lights (fires keep
//     their light): share = A / (A + D N.L lit + dynamic);
//   - terrain pixels (the depth at the terrain pass's end, t4 / t5) take their normal from a 5 x 5 plane fit, so the height map's
//     triangles do not show as facets;
//   - multi-bounce (t12, the world's colour so far as the albedo): Jimenez et al. 2016's fit lifts the occlusion of bright surfaces;
//   - the occlusion fades out towards the screen's edges (g_ao4.w pixels), so geometry entering the screen does not make it pop.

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
	float4 g_ao2;	// x: thickness (0 = off), y: 1 / thickness, z: the occlusion's scale (1 High, 2 Low; fpsnight: High on the scaled world = the render scale, e.g. 1.5), w: debug (0 off, 1 the multiplier)
	float4 g_ao3;	// x: 1 = the ambient model, y: 1 = the terrain receives none (t4 / t5 hold the terrain's depth), z: 1 = t6 / t7 hold
	             	// the additive draws' mask, w: 1 = t8 / t9 hold the overlays' keep mask
	float4 g_sun;	// xyz: towards the sun in view space (0 = none)
	float4 g_ambient;	// xyz: the ambient light
	float4 g_diffuse;	// xyz: the sun's diffuse light
	float4 g_edge;	// x: the viewport depth at infinity, y: the relative MSAA edge step (0 = every pixel per sample), z: 1 = MSAA,
	              	// w: 1 = MSAA edges per pixel (testing aid)
	float4 g_size;	// x, y: the occlusion's size; z, w: the full size
	float4 g_ao4;	// x: 1 = t10 / t11 hold the sun's visibility, y: 1 = terrain normals by plane fit (t4 / t5), z: 1 = multi-bounce
	             	// (t12), w: the edge fade in target pixels (0 = none)
	float4 g_ao5;	// x: the dynamic lights' count
	float4 g_lightA[16];	// xyz: a dynamic light's position in view space, w: its inner range
	float4 g_lightB[16];	// xyz: its diffuse, w: its outer range
	float4 g_lightC[16];	// xyz: its ambient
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
Texture2DMS<float> g_litMS : register(t10);	// F4 chunk 3: the sun's visibility (the shadow map's receivers' pass)
Texture2D<float> g_lit : register(t11);
Texture2D<float4> g_colour : register(t12);	// F4 chunk 3: the world drawn so far, one sample per pixel (multi-bounce)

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

/// F4 chunk 3: the pixel is terrain (its depth has not changed since the terrain pass's end)
bool IsTerrain(int2 px)
{
	const float t = g_edge.z > 0.5 ? g_terrainMS.Load(px, 0) : g_terrain.Load(int3(px, 0));
	const float d = g_edge.z > 0.5 ? g_depthMS.Load(px, 0) : g_depth.Load(int3(px, 0));
	return t == d;
}

/// F4 chunk 3: the terrain's normal from a plane through the 5 x 5 pixels around it (the two central differences two pixels out
/// and the two diagonal ones, summed), so the height map's triangles do not show as facets; small where a neighbour lies on
/// another surface (a silhouette): the pixel's own normal is kept
float3 PlaneFitNormal(int2 px, float z, float2 centre, float3 N, float3 V)
{
	static const int2 o[8] = { int2(2, 0), int2(-2, 0), int2(0, 2), int2(0, -2), int2(2, 2), int2(-2, -2), int2(-2, 2), int2(2, -2) };
	float3 p[8];
	const float tol = 0.05 * z + 2.0;
	[unroll]
	for (int i = 0; i < 8; ++i)
	{
		const float zs = LinearAt(px + o[i]);
		if (abs(zs - z) > tol)
			return N;
		p[i] = ViewPos(centre + float2(o[i]), zs);
	}
	float3 n = cross(p[0] - p[1], p[2] - p[3]) + cross(p[4] - p[5], p[6] - p[7]);
	const float len = length(n);
	if (len < 1e-12)
		return N;
	n /= len;
	return dot(n, V) < 0.0 ? -n : n;
}

/// F4 chunk 3: the sun's visibility at px (sample 0 with MSAA)
float SunLit(int2 px)
{
	return g_edge.z > 0.5 ? g_litMS.Load(px, 0) : g_lit.Load(int3(px, 0));
}

/// F4 chunk 3: the light of the frame's dynamic point lights at view position P with normal N (the shadows' DynamicLight, in view
/// space): full within the inner range, nothing at the outer one; diffuse x N.L plus ambient
float3 DynamicLight(float3 P, float3 N)
{
	float3 sum = float3(0.0, 0.0, 0.0);
	const uint count = (uint)(g_ao5.x + 0.5);
	[loop]
	for (uint i = 0; i < count; ++i)
	{
		const float3 v = g_lightA[i].xyz - P;
		const float dist = length(v);
		const float inner = g_lightA[i].w, outer = g_lightB[i].w;
		if (dist >= outer)
			continue;
		const float f = saturate(1.0 - (dist - inner) / max(outer - inner, 1e-3));
		const float ndl = dist > 1e-3 ? saturate(dot(v / dist, N)) : 1.0;
		sum += f * (g_lightB[i].xyz * ndl + g_lightC[i].xyz);
	}
	return sum;
}

/// fpsnight item 4: the target pixel occlusion texel q is computed at: floor(q x scale) (whole scales: q x scale as before; a scale of 1.5
/// = the display's density on the 1.5x scaled world: within half a pixel of the q x scale + 0.5 centre TermAt assumes)
int2 SourcePixel(int2 q)
{
	return int2(floor(float2(q) * g_ao2.z + 1e-3));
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
	const int2 px = SourcePixel(q);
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
	if (g_ao4.y > 0.5 && IsTerrain(px))
		N = PlaneFitNormal(px, z, centre, N, V);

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
		// the ambient model: only the ambient share of the pixel's light, A / (A + D N.L lit + dynamic) (chunk 3: lit, dynamic)
		const float lit = g_ao4.x > 0.5 ? SunLit(px) : 1.0;
		const float a = dot(g_ambient.xyz, kLuma), d = dot(g_diffuse.xyz, kLuma) * saturate(dot(N, g_sun.xyz)) * lit;
		const float dyn = g_ao5.x > 0.5 ? dot(DynamicLight(P, N), kLuma) : 0.0;
		share = a + d + dyn > 1e-4 ? a / (a + d + dyn) : 1.0;
	}
	// chunk 3: the screen-edge fade (the occlusion of geometry just past the edge is unknown)
	float fade = 1.0;
	if (g_ao4.w > 0.0)
	{
		const float2 c = float2(px) + 0.5;
		const float e = min(min(c.x - g_rect.x, g_rect.z - c.x), min(c.y - g_rect.y, g_rect.w - c.y));
		fade = saturate(e / g_ao4.w);
	}
	return 1.0 - (1.0 - vis) * share * fade;
}

// ---------------------------------------------------------------------------------------------------
// 3. The denoise (at the occlusion's resolution)

float SourceDepth(int2 q)
{
	return LinearAt(SourcePixel(q));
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
	const float2 a = (pos - 0.5) / scale;	// texel q was computed at target pixel q * scale (centre q * scale + 0.5)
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

/// F4 chunk 3: Jimenez et al. 2016's multi-bounce fit: the occlusion x of a surface of albedo a, lifted by the light its bright
/// surroundings bounce back (per channel)
float3 MultiBounce(float x, float3 albedo)
{
	const float3 a = 2.0404 * albedo - 0.3324;
	const float3 b = -4.7951 * albedo + 0.6417;
	const float3 c = 2.7552 * albedo + 0.6903;
	return max(float3(x, x, x), ((x * a + b) * x + c) * x);
}

float4 Multiplier(float term, bool terrain, float keep, int2 px)
{
	float3 t = float3(term, term, term);
	if (g_ao4.z > 0.5 && g_ao2.w < 0.5)
		t = MultiBounce(term, saturate(g_colour.Load(int3(px, 0)).rgb));
	float3 m = saturate(1.0 - g_ao0.z * (1.0 - t));
	m = terrain ? float3(1.0, 1.0, 1.0) : m;
	m = lerp(m, float3(1.0, 1.0, 1.0), saturate(keep));
	return float4(m, 1.0);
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
	return Multiplier(TermAt(position.xy, z), terrain, keep, px);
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
	return Multiplier(TermAt(pos, z), terrain, keep, px);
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
	return Multiplier(TermAt(position.xy, z), terrain, keep, px);
}

float4 ps_apply_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	const int2 px = int2(position.xy);
	if (!IsEdge(px))
		discard;
	return ApplySample(px, sampleIndex, float2(px) + 0.5 + g_depthMS.GetSamplePosition(sampleIndex));
}
