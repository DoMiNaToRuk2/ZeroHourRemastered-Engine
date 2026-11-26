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

// D3D8on11 W2 (PLAN.md "Next phase"): the readable scene depth. At the end of the OPAQUE pass the scene's depth buffer
// (D24S8, read through an R24_UNORM_X8_TYPELESS view) is turned into single-sample view-space depth (R32_FLOAT); with MSAA
// the closest of the pixel's samples is taken. The debug view (-remasterDebugView depth) draws it over the world.

cbuffer DepthConstants : register(b0)
{
	float4 g_proj;	// the D3D8 projection's z and w columns: _33, _34, _43, _44 (row vectors: z_clip = z _33 + _43, w = z _34 + _44)
	float4 g_viewport;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: unused
	float4 g_range;	// x: near, y: far, z: contrast of the debug view, w: band spacing in world units
	float4 g_centre;	// xy: the pixel whose depth is the debug view's middle grey (the screen centre)
};

Texture2DMS<float> g_depthMS : register(t0);	// the scene depth with MSAA
Texture2D<float> g_depth : register(t1);	// the scene depth without MSAA
Texture2D<float> g_linear : register(t2);	// the linear depth (debug view)

// Full-screen triangle from the vertex id; no vertex buffer or input layout.
float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// Depth buffer value -> view-space depth: undo the viewport's depth range, then solve the projection for z.
float Linearise(float d)
{
	const float ndc = (d - g_viewport.x) * g_viewport.y;
	const float z = (g_proj.z - ndc * g_proj.w) / (ndc * g_proj.y - g_proj.x);
	return abs(z);
}

float ps_resolve(float4 position : SV_Position) : SV_Target
{
	return Linearise(g_depth.Load(int3(int2(position.xy), 0)));
}

float ps_resolve_ms(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	const uint samples = (uint)g_viewport.z;
	// The closest sample (the game's depth test is LESSEQUAL): at an edge the foreground object wins.
	float d = g_depthMS.Load(p, 0);
	[unroll] for (uint i = 1; i < 8; ++i)
	{
		if (i < samples)
			d = min(d, g_depthMS.Load(p, i));
	}
	return Linearise(d);
}

float4 ps_debug_depth(float4 position : SV_Position) : SV_Target
{
	const float z = g_linear.Load(int3(int2(position.xy), 0));
	if (z >= g_range.y * 0.9999)
		return float4(0.05, 0.08, 0.30, 1.0);	// the far plane: nothing was drawn there
	// Near light, far dark: the depth at the screen centre is middle grey, and the ratio to it is mapped through tanh, so a
	// view of any height uses the whole grey range (half the centre's depth is almost white, 1.5 times it almost black).
	const float zc = clamp(g_linear.Load(int3(int2(g_centre.xy), 0)), g_range.x, g_range.y);
	float v = 0.5 - 0.5 * tanh(g_range.z * log(max(z, g_range.x) / zc));
	// A darker line every g_range.w units of depth, so the slope of the terrain and the steps at object edges show.
	const float band = frac(z / g_range.w);
	if (band < 0.06)
		v *= 0.7;
	return float4(v, v, v, 1.0);
}
