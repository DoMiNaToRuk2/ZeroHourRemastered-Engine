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


// D3D8on11 sky track (d3d8on11_sky.cpp): the picture where nothing of the map is drawn. Two pixel shaders share one set of sums:
//  - ps_sky, at OPAQUE's end, depth-tested at the far plane (only pixels nothing was drawn on; translucent things and particles are
//    drawn over it afterwards): above the horizon a sky (a gradient from the horizon colour to the zenith colour, a glow round the
//    sun or moon, stars at night, moving clouds from our own value noise, a haze band on the horizon and a far ridge of hills);
//    below the horizon the land going on past the map's edge, fading into the haze with distance.
//  - ps_edge, at WorldSceneDone, from the scene's depth: what is drawn outside the play area (the map's border strip) fades into that
//    same far land, so the map does not end in a hard line.
// All noise is computed (no texture). Nothing inside the play area changes.

cbuffer SkyConstants : register(b0)
{
	float4 g_lin;	// the projection's _33, _34, _43, _44
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: the clouds' clock (seconds)
	float4 g_pixel;	// x = (px * x + y) * d, y = (py * z + w) * d (the shaders' space: x right, y up, d the positive depth)
	float4 g_axisX;	// xyz: world x in the shaders' space; w: the camera's world x
	float4 g_axisY;	// xyz: world y; w: the camera's world y
	float4 g_axisZ;	// xyz: world z (up); w: the camera's height above the far land's plane
	float4 g_zenith;	// rgb; w: cloud cover 0..1
	float4 g_horizon;	// rgb; w: the clouds' opacity 0..1
	float4 g_haze;	// rgb; w: the horizon band's amount 0..1
	float4 g_ground;	// rgb: the far land; w: stars 0..1
	float4 g_cloudLit;	// rgb; w: the edge fade's most 0..1
	float4 g_cloudDark;	// rgb; w: 1 / the edge fade's width (world units)
	float4 g_glow;	// rgb: the glow round the sun / moon; w: the far land's haze distance (world units)
	float4 g_sun;	// xyz: towards the sun, world; w: the far hills' amount 0..1
	float4 g_play;	// the play area: min x, min y, max x, max y (world)
};

Texture2DMS<float> g_depthMS : register(t0);
Texture2D<float> g_depth : register(t1);

float4 vs_far(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 1.0, 1.0);	// on the far plane: the depth test keeps untouched pixels only
}

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// our own hashed value noise: an integer mix of the cell's corner, smooth between corners
float Hash(float2 cell)
{
	const int2 i = int2(cell);
	uint h = (uint)i.x * 0x9E3779B1u ^ (uint)i.y * 0x85EBCA77u;
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	h *= 0x297A2D39u;
	h ^= h >> 15;
	return (float)(h & 0xFFFFFFu) * (1.0 / 16777216.0);
}

float Noise(float2 p)
{
	const float2 c = floor(p);
	float2 f = p - c;
	f = f * f * (3.0 - 2.0 * f);
	const float a = Hash(c), b = Hash(c + float2(1.0, 0.0)), d = Hash(c + float2(0.0, 1.0)), e = Hash(c + float2(1.0, 1.0));
	return lerp(lerp(a, b, f.x), lerp(d, e, f.x), f.y);
}

float Fbm(float2 p)
{
	float v = 0.5 * Noise(p);
	p = p * 2.03 + float2(17.3, 9.1);
	v += 0.25 * Noise(p);
	p = p * 2.01 + float2(5.7, 23.9);
	v += 0.125 * Noise(p);
	p = p * 2.02 + float2(31.1, 3.3);
	v += 0.0625 * Noise(p);
	return v * (1.0 / 0.9375);
}

float3 WorldDir(float3 v)
{
	return float3(dot(v, g_axisX.xyz), dot(v, g_axisY.xyz), dot(v, g_axisZ.xyz));
}

// the far ridge's and the far land's haze-washed colour
float3 HillColour()
{
	return lerp(g_ground.rgb, g_haze.rgb, 0.62);
}

// The land past the map: world position w (xy) at distance dist from the camera. Mottled near, haze far.
float3 FarLand(float2 w, float dist)
{
	const float n = Fbm(w * 0.0021 + 301.0) * 0.7 + Noise(w * 0.011 + 77.0) * 0.3;
	const float3 land = g_ground.rgb * (0.84 + 0.32 * n);
	const float f = 1.0 - exp(-dist / g_glow.w);
	return lerp(land, lerp(HillColour(), g_haze.rgb, f * f), f);
}

float3 Sky(float3 d)
{
	const float h = d.z;
	const float up = saturate(h);
	float3 sky = lerp(g_horizon.rgb, g_zenith.rgb, saturate(up * 1.3));
	// the glow round the sun (or the moon), and its disc
	const float s = saturate(dot(d, g_sun.xyz));
	const float s2 = s * s, s4 = s2 * s2, s8 = s4 * s4, s16 = s8 * s8, s64 = s16 * s16 * s16 * s16;
	sky += g_glow.rgb * (0.16 * s8 + 0.34 * s64 + 1.5 * smoothstep(0.99975, 0.99990, s));
	// stars
	if (g_ground.w > 0.0)
	{
		const float2 sp = d.xy / (1.0 + abs(d.z)) * 260.0 + 2000.0;
		const float2 cell = floor(sp);
		const float r = Hash(cell);
		const float2 at = float2(Hash(cell + 91.0), Hash(cell + 173.0)) * 0.6 + 0.2;
		const float spot = saturate(1.0 - length(sp - cell - at) * 3.2);
		sky += g_ground.w * step(0.972, r) * spot * spot * (0.35 + 0.65 * Hash(cell + 311.0)) * saturate(h * 8.0);
	}
	// clouds on a plane high above the camera, drifting; lit from the sun's side
	const float2 uv = d.xy / (up + 0.11) * 0.9 + float2(g_axisX.w, g_axisY.w) * (1.0 / 7000.0) + g_depthMap.w * float2(0.006, 0.0035) + 50.0;
	const float n = Fbm(uv);
	const float towards = Fbm(uv + g_sun.xy * 0.3);
	const float th = lerp(0.74, 0.30, g_zenith.w);
	const float dens = smoothstep(th, th + 0.24, n) * g_horizon.w * smoothstep(0.0, 0.07, h);
	const float lit = saturate(0.62 + (n - towards) * 2.6);
	sky = lerp(sky, lerp(g_cloudDark.rgb, g_cloudLit.rgb, lit), dens);
	// the haze lying on the horizon
	sky = lerp(sky, g_haze.rgb, exp(-up * 9.0) * g_haze.w);
	return sky;
}

float4 ps_sky(float4 position : SV_Position) : SV_Target
{
	const float3 v = normalize(float3(position.x * g_pixel.x + g_pixel.y, position.y * g_pixel.z + g_pixel.w, 1.0));
	const float3 d = WorldDir(v);
	const float h = d.z;
	const float aa = max(fwidth(h), 0.0002) * 1.5;
	float3 col = Sky(d);
	// a far ridge of hills standing in the haze, a little above the horizon
	const float2 round = d.xy / max(length(d.xy), 0.0001);
	const float ridge = 0.006 + 0.05 * Fbm(round * 2.6 + 40.0) * (0.55 + 0.45 * Noise(round * 9.0 + 12.0));
	col = lerp(col, HillColour(), g_sun.w * (1.0 - smoothstep(ridge - aa, ridge + aa, h)));
	// below the horizon: the land going on
	const float down = max(-h, 0.00002);
	const float dist = min(g_axisZ.w / down, 4.0e6);
	const float3 land = FarLand(float2(g_axisX.w, g_axisY.w) + d.xy * dist, dist);
	col = lerp(land, col, smoothstep(-aa, aa, h));
	return float4(col, 1.0);
}

float RawDepth(int2 p)
{
	const float single = g_depth.Load(int3(p, 0));
	// A partially covered pixel may have sky at sample zero and black terrain
	// border at another sample. Find coverage before discarding that pixel.
	float z = g_depthMS.Load(p, 0);
	[branch] if (z >= 1.0)
	{
		[loop] for (int i = 1; i < (int)g_depthMap.z; ++i)
			z = min(z, g_depthMS.Load(p, i));
	}
	return g_depthMap.z > 1.0 ? z : single;
}

float4 ps_edge(float4 position : SV_Position) : SV_Target
{
	const float raw = RawDepth(int2(position.xy));
	if (raw >= 1.0)
		discard;
	const float ndc = (raw - g_depthMap.x) * g_depthMap.y;
	const float depth = abs((g_lin.z - ndc * g_lin.w) / (ndc * g_lin.y - g_lin.x));
	const float3 P = float3((position.x * g_pixel.x + g_pixel.y) * depth, (position.y * g_pixel.z + g_pixel.w) * depth, depth);
	const float2 w = float2(g_axisX.w, g_axisY.w) + WorldDir(P).xy;
	const float2 outside = max(g_play.xy - w, w - g_play.zw);
	const float o = max(max(outside.x, outside.y), 0.0) * g_cloudDark.w;
	// rises fast just past the edge (where the border shroud goes black), then eases into full far land
	const float r = 1.0 - saturate(o);
	const float f = (1.0 - r * r * r) * g_cloudLit.w;
	if (f <= 0.0)
		discard;
	return float4(FarLand(w, length(P)), f);
}
