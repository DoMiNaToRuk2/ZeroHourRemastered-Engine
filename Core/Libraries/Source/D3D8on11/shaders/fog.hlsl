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


// D3D8on11 fog track (d3d8on11_fog.cpp): at the end of WORLD everything drawn so far is blended (SRCALPHA / INVSRCALPHA, colour
// only) towards the haze colour by one shared term from the scene's depth: a distance haze that starts beyond the camera's look-at
// point and a low haze over ground below the look-at height, both only beyond the clear play area. Nothing-drawn pixels (depth 1:
// the sky, the void beyond the map) get the sky amount. The haze never reaches 1 (the caller's maxima are below 1).

cbuffer FogConstants : register(b0)
{
	float4 g_lin;	// the projection's _33, _34, _43, _44
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: the sky amount
	float4 g_pixel;	// x = (px * x + y) * d, y = (py * z + w) * d (the shaders' space: x right, y up, d the positive depth)
	float4 g_color;	// rgb: the haze colour; w: the distance haze's most
	float4 g_look;	// xyz: the look-at point in the shaders' space; w: the low haze's most
	float4 g_up;	// xyz: world up in the shaders' space; w: 1 / the low haze's height range
	float4 g_range;	// x: start distance, y: 1 / (full - start), z: the low haze's start distance, w: unused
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

float4 ps_main(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	const float raw = RawDepth(p);
	if (raw >= 1.0)
	{
		if (!(g_depthMap.w > 0.0))
			discard;	// perf (weak GPUs): no sky haze - blending 0 would leave the pixel exactly as it is
		return float4(g_color.rgb, g_depthMap.w);
	}
	const float d = Linearise(raw);
	const float3 P = float3((position.x * g_pixel.x + g_pixel.y) * d, (position.y * g_pixel.z + g_pixel.w) * d, d);
	const float dist = length(P);
	// distance haze: smooth from the start distance to the full one
	float t = saturate((dist - g_range.x) * g_range.y);
	t = t * t * (3.0 - 2.0 * t);
	const float far = g_color.w * t;
	// low haze: half strength at the look-at height, full half a range below it (valleys, water), none half a range above it (hills,
	// tall buildings, the tops of units stand out of it); only beyond the clear area (it fades in over the same span)
	const float above = dot(P - g_look.xyz, g_up.xyz);
	const float low = saturate(0.5 - above * g_up.w);
	const float g = saturate((dist - g_range.z) * g_range.y);
	const float lowHaze = g_look.w * low * low * g;
	const float f = 1.0 - (1.0 - far) * (1.0 - lowHaze);
	if (!(f > 0.0))
		discard;	// perf (weak GPUs): no haze here (near the camera, most of the screen) - same pixel, no blend
	return float4(g_color.rgb, f);
}
