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


// D3D8on11 heat haze track (d3d8on11_haze.cpp): shimmering air over fires, burning wrecks, flame weapons, beams and exhausts.
//
// Pass 1 (vs_mask / ps_mask), into a half-size one-channel target: every heat source is one soft ellipse (six vertices made from
// SV_VertexID, the ellipse's centre and axes come ready in clip space from the CPU), added up. A source hidden behind the solid
// scene (the scene's depth is nearer than the source's front) adds nothing.
// Pass 2 (vs_full / ps_composite), over the sources' screen rectangle of the world's picture: where the mask is not 0, the pixel
// is replaced by the picture's copy read a little to the side. The shift is our own noise (hashed value noise, two sizes, taller
// than wide, rising and changing with the frame's clock), at most g_amp.x pixels at mask 1. Where the mask is 0 nothing is written.

#define HAZE_MAX_SOURCES 64

cbuffer HazeConstants : register(b0)
{
	float4 g_lin;	// the projection's _33, _34, _43, _44
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: depth pixels per mask pixel (2)
	float4 g_size;	// xy: 1 / the picture's size in pixels, zw: the picture's size
	float4 g_amp;	// x: the most shift in pixels, y: the clock in seconds, z: the noise's cell width in pixels, w: 1 / the mask's soft edge
	float4 g_centre[HAZE_MAX_SOURCES];	// xy: the ellipse's centre in clip space, z: the source's depth, w: its strength
	float4 g_axes[HAZE_MAX_SOURCES];	// xy: axis a, zw: axis b (clip space)
	float4 g_extra[HAZE_MAX_SOURCES];	// x: the source's radius in depth units
};

Texture2DMS<float> g_depthMS : register(t0);
Texture2D<float> g_depth : register(t1);
Texture2D<float> g_mask : register(t2);
Texture2D<float4> g_scene : register(t3);
SamplerState g_linear : register(s0);

struct MaskVertex
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
	nointerpolation float3 source : TEXCOORD1;	// x: depth, y: strength, z: radius
};

MaskVertex vs_mask(uint id : SV_VertexID)
{
	static const float2 corners[6] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1) };
	const uint s = id / 6;
	const float2 c = corners[id % 6];
	MaskVertex o;
	o.position = float4(g_centre[s].xy + c.x * g_axes[s].xy + c.y * g_axes[s].zw, 0.0, 1.0);
	o.uv = c;
	o.source = float3(g_centre[s].z, g_centre[s].w, g_extra[s].x);
	return o;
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

// HAZE-MATHS-BEGIN (scalars only: also compiled as C++ by the offline self-test)
// The ellipse's soft shape: 1 at the centre, 0 at the edge (q = the squared distance from the centre, 1 at the edge), no step anywhere
float HazeBlob(float q)
{
	float f = 1.0 - q;
	if (f < 0.0)
		f = 0.0;
	return f * f * (3.0 - 2.0 * f);
}

// How much of a source shows: 1 when the solid scene is behind the source's middle, 0 when the scene is a whole radius in front of it
float HazeVisible(float sceneDepth, float sourceDepth, float radius)
{
	float v = (sceneDepth - sourceDepth + radius) / radius;
	if (v < 0.0)
		v = 0.0;
	if (v > 1.0)
		v = 1.0;
	return v;
}

// The composite's blend weight: 0 at mask 0, 1 from 1 / edge on (so the shifted picture comes in smoothly at a source's rim)
float HazeBlend(float mask, float edge)
{
	float a = mask * edge;
	if (a > 1.0)
		a = 1.0;
	return a * a * (3.0 - 2.0 * a);
}

// The mask's sum of sources to the shimmer's amount: in proportion for a small fire, levelling off smoothly at 1 for an inferno
float HazeAmount(float mask)
{
	return 1.0 - exp(-mask);
}
// HAZE-MATHS-END

float ps_mask(MaskVertex v) : SV_Target
{
	const float q = dot(v.uv, v.uv);
	if (q >= 1.0)
		discard;
	const int2 p = int2(v.position.xy * g_depthMap.w);
	const float raw = RawDepth(p);
	const float scene = raw >= 1.0 ? 1e9 : Linearise(raw);
	return v.source.y * HazeBlob(q) * HazeVisible(scene, v.source.x, v.source.z);
}

float4 vs_full(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float Hash3(float3 p)
{
	p = frac(p * float3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yzx + 33.33);
	return frac((p.x + p.y) * p.z);
}

// Smooth value noise in 0..1 (our own: a hashed lattice blended with a smooth step)
float ValueNoise(float3 p)
{
	const float3 i = floor(p);
	float3 f = p - i;
	f = f * f * (3.0 - 2.0 * f);
	const float a = lerp(lerp(Hash3(i), Hash3(i + float3(1, 0, 0)), f.x), lerp(Hash3(i + float3(0, 1, 0)), Hash3(i + float3(1, 1, 0)), f.x), f.y);
	const float b = lerp(lerp(Hash3(i + float3(0, 0, 1)), Hash3(i + float3(1, 0, 1)), f.x), lerp(Hash3(i + float3(0, 1, 1)), Hash3(i + float3(1, 1, 1)), f.x), f.y);
	return lerp(a, b, f.z);
}

float4 ps_composite(float4 position : SV_Position) : SV_Target
{
	const float2 uv = position.xy * g_size.xy;
	const float m = g_mask.SampleLevel(g_linear, uv, 0);
	if (m <= 0.002)
		discard;
	// rising, wobbling air: cells taller than wide that drift up the screen and change shape with the clock; a second, larger and
	// slower layer keeps it from looking like one repeating pattern
	const float t = g_amp.y;
	const float2 cell = position.xy / g_amp.z;
	const float3 p1 = float3(cell.x, cell.y * 0.55 + t * 2.6, t * 1.9);
	const float3 p2 = float3(cell.x * 0.43 + 17.0, cell.y * 0.24 + t * 1.1, t * 0.8 + 5.0);
	const float nx = (ValueNoise(p1) - 0.5) * 1.3 + (ValueNoise(p2) - 0.5) * 0.9;
	const float ny = (ValueNoise(p1 + float3(31.7, 11.3, 7.1)) - 0.5) * 0.7 + (ValueNoise(p2 + float3(5.9, 23.1, 3.3)) - 0.5) * 0.5;
	const float strength = HazeAmount(m);
	const float2 shift = float2(nx, ny) * (g_amp.x * strength);
	const float2 suv = clamp((position.xy + shift) * g_size.xy, g_size.xy * 0.5, 1.0 - g_size.xy * 0.5);
	// a shifted read that lands outside every source (mask 0 there) is still the true picture of that place, so no halo can form;
	// the weight only brings the shifted picture in smoothly at the rim
	const float3 c = g_scene.SampleLevel(g_linear, suv, 0).rgb;
	return float4(c, HazeBlend(m, g_amp.w));
}
