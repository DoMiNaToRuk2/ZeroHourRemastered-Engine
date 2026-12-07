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


// D3D8on11 F6 (soft particles, docs\DX11_DESIGN.md section 0.76): the depth the particles fade against. At the first soft draw
// of an armed PARTICLES pass the scene's depth buffer (D24S8 through an R24_UNORM_X8_TYPELESS view) is turned into a
// single-sample R32G32_FLOAT texture of view-space depth: x the closest of the pixel's samples, y the farthest (equal without
// MSAA). The debug view (-remasterDebugView softdepth) draws x over the world, blue where the samples differ.

cbuffer SoftConstants : register(b0)
{
	float4 g_proj;	// the D3D8 projection's z and w columns: _33, _34, _43, _44
	float4 g_viewport;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: unused
	float4 g_range;	// x: near, y: far, z: contrast of the debug view, w: band spacing in world units
	float4 g_centre;	// xy: the pixel whose depth is the debug view's middle grey
};

Texture2DMS<float> g_depthMS : register(t0);
Texture2D<float> g_depth : register(t1);
Texture2D<float2> g_soft : register(t2);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float Linearise(float d)
{
	const float ndc = (d - g_viewport.x) * g_viewport.y;
	const float z = (g_proj.z - ndc * g_proj.w) / (ndc * g_proj.y - g_proj.x);
	return abs(z);
}

float2 ps_resolve(float4 position : SV_Position) : SV_Target
{
	const float z = Linearise(g_depth.Load(int3(int2(position.xy), 0)));
	return float2(z, z);
}

float2 ps_resolve_ms(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	const uint samples = (uint)g_viewport.z;
	float lo = g_depthMS.Load(p, 0);
	float hi = lo;
	[unroll] for (uint i = 1; i < 8; ++i)
	{
		if (i < samples)
		{
			const float d = g_depthMS.Load(p, i);
			lo = min(lo, d);
			hi = max(hi, d);
		}
	}
	return float2(Linearise(lo), Linearise(hi));
}

float4 ps_debug(float4 position : SV_Position) : SV_Target
{
	const float2 z = g_soft.Load(int3(int2(position.xy), 0));
	if (z.x >= g_range.y * 0.9999)
		return float4(0.05, 0.08, 0.30, 1.0);
	const float zc = clamp(g_soft.Load(int3(int2(g_centre.xy), 0)).x, g_range.x, g_range.y);
	float v = 0.5 - 0.5 * tanh(g_range.z * log(max(z.x, g_range.x) / zc));
	if (frac(z.x / g_range.w) < 0.06)
		v *= 0.7;
	if (z.y - z.x > 1.0)
		return float4(0.2 * v, 0.4 * v, 1.0, 1.0);
	return float4(v, v, v, 1.0);
}
