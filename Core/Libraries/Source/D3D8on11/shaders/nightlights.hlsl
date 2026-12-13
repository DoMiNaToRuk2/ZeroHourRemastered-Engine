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

// D3D8on11 dnlights track (night lights, d3d8on11_nightlights.cpp): at OPAQUE's end each light is one quad over its screen rectangle.
// The pixel's view-space position and normal come from the scene's depth (as fxlight.hlsl). Dual-source blend ONE / SRC1_COLOR:
// Two passes (the scene target is UNORM: a blend factor above 1 would be clamped, so one dual-source pass could not brighten):
// ps_pool with DEST_COLOR / ONE: out = dest x (1 + the pools' light) (the light takes the colour of what it falls on);
// ps_main with ONE / ONE: out = dest + added, added = lit
// windows / a lamp's halo (light of their own). Our own code; no textures.

#define NL_MAX 192

cbuffer NightLightConstants : register(b0)
{
	float4 g_lin;	// the projection's _33, _34, _43, _44
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: strength
	float4 g_pixel;	// pixel -> view space (x right, y up, positive depth)
	float4 g_misc;	// x: count, y: the first pool (windows and glows are 0 .. y - 1), z: the target's width, w: height
	float4 g_item[NL_MAX * 6];	// rect; pos + radius; colour + kind; axisX + half x; axisY + half y; up + height
	float4 g_extra[NL_MAX];	// x: seed, y: lit share, z: centre depth
};

Texture2DMS<float> g_depthMS : register(t0);
Texture2D<float> g_depth : register(t1);

struct NlVertex
{
	float4 position : SV_Position;
	nointerpolation uint light : TEXCOORD0;
};

NlVertex Corner(uint id, uint inst)
{
	// two triangles: corners 0 1 2, 2 1 3 of the light's screen rectangle
	const uint corner = id < 3u ? id : (id == 3u ? 2u : (id == 4u ? 1u : 3u));
	const float4 r = g_item[inst * 6u];
	NlVertex o;
	o.position = float4((corner & 1u) ? r.z : r.x, (corner & 2u) ? r.y : r.w, 0.0, 1.0);
	o.light = inst;
	return o;
}

/// windows and glows: lights 0 .. g_misc.y - 1, one instance each
NlVertex vs_main(uint id : SV_VertexID, uint inst : SV_InstanceID)
{
	return Corner(id, inst);
}

/// merge24: the pools: lights g_misc.y .. count - 1, one instance each (SV_InstanceID always starts at 0)
NlVertex vs_pool(uint id : SV_VertexID, uint inst : SV_InstanceID)
{
	return Corner(id, inst + (uint)(g_misc.y + 0.5));
}

float RawDepth(int2 p)
{
	// dntune: one read (a uniform branch), not both
	float d;
	[branch] if (g_depthMap.z > 1.0)
		d = g_depthMS.Load(p, 0);
	else
		d = g_depth.Load(int3(p, 0));
	return d;
}

float Linearise(float d)
{
	const float ndc = (d - g_depthMap.x) * g_depthMap.y;
	return abs((g_lin.z - ndc * g_lin.w) / (ndc * g_lin.y - g_lin.x));
}

float3 ViewPos(float2 px, float d)
{
	return float3((px.x * g_pixel.x + g_pixel.y) * d, (px.y * g_pixel.z + g_pixel.w) * d, d);
}

float3 NeighbourPos(int2 p, int2 o, float3 centre, out float gap)
{
	const int2 q = clamp(p + o, int2(0, 0), int2(g_misc.zw) - 1);
	const float raw = RawDepth(q);
	const float3 v = ViewPos(float2(q) + 0.5, Linearise(raw));
	gap = raw >= 1.0 ? 1e30 : abs(v.z - centre.z);
	return v;
}

float Hash(float3 p)
{
	p = frac(p * float3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return frac((p.x + p.y) * p.z);
}

struct NlOut
{
	float4 added;
	float4 keep;	///< the pools' light (0..1; the pool pass multiplies the pixel by 1 + this)
};

NlOut Shade(NlVertex input)
{
	NlOut o;
	o.added = float4(0.0, 0.0, 0.0, 0.0);
	o.keep = float4(0.0, 0.0, 0.0, 0.0);
	const uint i = input.light;
	const float4 lpos = g_item[i * 6u + 1u];
	const float4 col = g_item[i * 6u + 2u];
	const uint kind = (uint)(col.w + 0.5);
	const float3 colour = col.rgb * g_depthMap.w;
	const int2 p = int2(input.position.xy);
	const float raw = RawDepth(p);
	const float sceneZ = raw >= 1.0 ? 1e30 : Linearise(raw);

	if (kind == 2u)
	{
		// GLOW: the closest distance between this pixel's view ray and the bulb; hidden when the scene is in front of the bulb
		const float3 ray = normalize(ViewPos(input.position.xy, 1.0));
		const float along = dot(lpos.xyz, ray);
		if (along <= 1.0 || sceneZ < lpos.z - lpos.w * 0.75)
			return o;
		const float d = length(lpos.xyz - ray * along);
		const float x = d / max(lpos.w, 0.1);
		const float core = exp(-x * x * 4.0);
		const float halo = 0.35 / (1.0 + x * x * 6.0) * saturate(1.0 - x / 2.5);
		o.added = float4(colour * (core + halo), 0.0);
		return o;
	}
	if (raw >= 1.0)
		return o;
	const float3 P = ViewPos(input.position.xy, sceneZ);
	// dntune: out of reach (most of a pool's rectangle) or outside a windows box: done before the 4 neighbour reads
	const float3 rel = P - lpos.xyz;
	const float4 ax = g_item[i * 6u + 3u];
	const float4 ay = g_item[i * 6u + 4u];
	const float4 up = g_item[i * 6u + 5u];
	const float3 L = float3(dot(rel, ax.xyz), dot(rel, ay.xyz), dot(rel, up.xyz));
	if (kind == 0u)
	{
		if (dot(rel, rel) >= lpos.w * lpos.w)
			return o;
	}
	else if (abs(L.x) > ax.w * 1.06 || abs(L.y) > ay.w * 1.06 || L.z < 2.0 || L.z > up.w * 0.9)
		return o;
	// The normal from the neighbours on the side whose depth is closer (no smearing across an object's edge)
	float gr, gl, gd, gu;
	const float3 R = NeighbourPos(p, int2(1, 0), P, gr);
	const float3 Lf = NeighbourPos(p, int2(-1, 0), P, gl);
	const float3 Dn = NeighbourPos(p, int2(0, 1), P, gd);
	const float3 Up = NeighbourPos(p, int2(0, -1), P, gu);
	const float3 dx = gr <= gl ? R - P : P - Lf;
	const float3 dy = gd <= gu ? Dn - P : P - Up;
	float3 n = cross(dy, dx);
	const float nl = length(n);
	n = nl > 1e-12 ? n / nl : float3(0.0, 0.0, -1.0);
	if (dot(n, P) > 0.0)
		n = -n;	// facing the camera

	if (kind == 0u)
	{
		// POOL: full inside a quarter of the reach, a soft square falloff to none at the reach; wrapped N.L
		const float3 v = lpos.xyz - P;
		const float d = length(v);
		const float inner = lpos.w * 0.25;
		const float a = saturate(1.0 - (d - inner) / max(lpos.w - inner, 1e-3));
		const float w = a * a * saturate((dot(n, v / max(d, 1e-4)) + 0.3) / 1.3);
		o.keep = float4(saturate(colour * w), 0.0);
		return o;
	}

	// WINDOWS: the pixel in the building's box (local x / y on the ground, z up from the floor; L above)
	const float nUp = dot(n, up.xyz);
	if (abs(nUp) > 0.45)
		return o;	// roofs and the ground: no windows
	const float nx = dot(n, ax.xyz), ny = dot(n, ay.xyz);
	const bool faceX = abs(nx) > abs(ny);	// the wall faces along local x: it runs along y
	const float u = faceX ? L.y : L.x;
	const float face = faceX ? (nx > 0.0 ? 1.0 : 2.0) : (ny > 0.0 ? 3.0 : 4.0);
	// window cells: 9 units along the wall, 11 high (a storey), the first storey's sill 3 units up
	const float cw = 9.0, ch = 11.0;
	const float cu = u / cw, cv = (L.z - 3.0) / ch;
	const float2 cell = floor(float2(cu, cv));
	const float2 f = float2(cu, cv) - cell;
	const float2 fw = max(fwidth(float2(cu, cv)), 1e-3);
	const float2 lo = smoothstep(float2(0.28, 0.30) - fw, float2(0.28, 0.30) + fw, f);
	const float2 hi = 1.0 - smoothstep(float2(0.72, 0.74) - fw, float2(0.72, 0.74) + fw, f);
	const float pane = lo.x * lo.y * hi.x * hi.y;
	if (pane <= 0.0 || cv < 0.0)
		return o;
	const float seed = g_extra[i].x;
	const float h = Hash(float3(cell.x + face * 37.0, cell.y + seed, seed * 0.37 + face));
	const float litShare = g_extra[i].y;
	if (h >= litShare)
		return o;
	const float h2 = Hash(float3(cell.y + 11.0, cell.x - seed, face * 3.1));
	// mostly warm lamp light, a few cool (screens) ones; each window a little brighter or dimmer
	const float3 warm = float3(1.0, 0.70, 0.36), cool = float3(0.62, 0.78, 1.0);
	const float3 tint = h2 < 0.14 ? cool : warm;
	const float bright = 0.65 + 0.35 * frac(h2 * 7.13);
	// soft inner gradient: a little brighter in the middle of the pane
	const float2 c = abs(f - 0.51) / 0.22;
	const float glow = 0.8 + 0.2 * saturate(1.0 - dot(c, c) * 0.5);
	// facing away from the camera at a grazing angle: a little dimmer (the window is seen edge-on)
	const float facing = saturate(abs(n.z) * 1.6 + 0.35);
	o.added = float4(colour * tint * (bright * glow * pane * facing), 0.0);
	return o;
}

uint KindOf(NlVertex input)
{
	return (uint)(g_item[input.light * 6u + 2u].w + 0.5);
}

/// windows and glows (added light of their own); blend ONE / ONE
float4 ps_main(NlVertex input) : SV_Target0
{
	if (KindOf(input) == 0u)
		discard;
	return float4(Shade(input).added.rgb, 0.0);
}

/// pools; blend DEST_COLOR / ONE: the pixel x (1 + light)
float4 ps_pool(NlVertex input) : SV_Target0
{
	if (KindOf(input) != 0u)
		discard;
	return float4(Shade(input).keep.rgb, 0.0);
}
