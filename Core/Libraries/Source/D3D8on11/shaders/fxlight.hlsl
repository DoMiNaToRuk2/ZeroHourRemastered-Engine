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


// D3D8on11 fx track (explosion and fire light, d3d8on11_fx.cpp): at the end of OPAQUE the world drawn so far (terrain, units,
// buildings, trees) is lit per pixel by the frame's point lights (fires, explosions): each pixel's position and normal come from
// the scene's depth buffer, and the blend (DESTCOLOR, ONE) multiplies the pixel by 1 + the light it gets, so the light takes the
// colour of what it falls on. Sky and nothing-drawn pixels (depth 1) are left alone.

#define FX_MAX_LIGHTS 16

cbuffer FxLightConstants : register(b0)
{
	float4 g_lin;	// the projection's _33, _34, _43, _44
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: strength
	float4 g_pixel;	// x = (px * x + y) * d, y = (py * z + w) * d (the shaders' space: x right, y up, d the positive depth)
	float4 g_misc;	// x: light count, y: wrap, z: the target's width, w: height
	float4 g_shadow;	// x: steps (0 = no shadows), y: the longest march, z: the blocker's thickness, w: the bias per unit marched
	float4 g_lightPos[FX_MAX_LIGHTS];	// xyz: the shaders' space; w: inner range
	float4 g_lightColor[FX_MAX_LIGHTS];	// rgb: colour; w: 1 / (outer - inner)
};

Texture2DMS<float> g_depthMS : register(t0);
Texture2D<float> g_depth : register(t1);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float RawDepth(int2 p)
{
	const float ms = g_depthMS.Load(p, 0);
	const float single = g_depth.Load(int3(p, 0));
	return g_depthMap.z > 1.0 ? ms : single;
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

// Screen-space shadow: march from the pixel towards the light (at most g_shadow.y units and never the last stretch next to the light,
// which may sit inside the burning thing itself); blocked when the scene's depth at a step is in front of the march by more than the
// bias and less than the thickness. Returns 1 (lit) .. 0 (blocked); the steps start at a per-pixel offset (TAA blends the noise).
float ShadowTo(float3 P, float3 L, float dist, float jitter)
{
	const uint steps = (uint)g_shadow.x;
	const float len = min(g_shadow.y, dist - 15.0);
	if (steps == 0u || len <= 2.0)
		return 1.0;
	const float3 dir = (L - P) / dist;
	[loop] for (uint k = 0u; k < steps; ++k)
	{
		const float t = len * ((float)k + jitter) / (float)steps;
		const float3 S = P + dir * t;
		if (S.z <= 1.0)
			break;
		const float2 px = float2((S.x / S.z - g_pixel.y) / g_pixel.x, (S.y / S.z - g_pixel.w) / g_pixel.z);
		if (any(px < 0.0) || any(px >= g_misc.zw))
			break;
		const float raw = RawDepth(int2(px));
		if (raw >= 1.0)
			continue;
		const float front = S.z - Linearise(raw);
		if (front > 1.0 + t * g_shadow.w && front < g_shadow.z)
			return 0.0;
	}
	return 1.0;
}

float4 ps_main(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	const float raw = RawDepth(p);
	if (raw >= 1.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	const float3 P = ViewPos(position.xy, Linearise(raw));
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
	const uint count = (uint)g_misc.x;
	const float wrap = g_misc.y;
	float3 add = float3(0.0, 0.0, 0.0);
	const float jitter = frac(52.9829189 * frac(dot(position.xy, float2(0.06711056, 0.00583715))));	// interleaved gradient noise
	[loop] for (uint i = 0u; i < count; ++i)
	{
		const float3 v = g_lightPos[i].xyz - P;
		const float d = length(v);
		const float a = saturate(1.0 - (d - g_lightPos[i].w) * g_lightColor[i].w);
		float w = a * a * saturate((dot(n, v / max(d, 1e-4)) + wrap) / (1.0 + wrap));
		if (w > 0.002 && g_shadow.x > 0.0)
			w *= ShadowTo(P, g_lightPos[i].xyz, d, jitter);
		add += g_lightColor[i].rgb * w;
	}
	return float4(add * g_depthMap.w, 0.0);
}
