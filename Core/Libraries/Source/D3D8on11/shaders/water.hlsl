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


// D3D8on11 F8 (water, docs\plans\F8-water.md, chunk 2): the pixel shaders the game's marked water draws get in place of the
// classic ones (DFFC98B0 standing water, 63222F72 rivers). The vertex data, the fixed-function vertex shader, the four texture
// stages (water texture, sparkles, noise, shroud or bank alpha), the depth test and the shroud are the game's own; these
// shaders read two more inputs made at the pass's first marked draw: the view depth of the scene and of the terrain alone
// (t21, waterresolve.hlsl) and a copy of the world drawn so far (t22). The output is the final colour (the blend is replaced by
// a plain write of rgb; the target's alpha, the classic soft-edge opacity, is kept).
//
// Per pixel: the classic colour of the draw (its lit shade times its texture: every map's look) is the colour of deep water;
// the bed seen through the water (the copy, shifted by the ripples) is absorbed along the view ray (exp(-sigma L), sigma per
// channel from the classic colour and the clarity); the sky (from the map's ambient and sun colours) is reflected by the
// Fresnel term; the sun makes a glint on the ripples; everything fades to the bed as the depth under the surface goes to 0
// (no hard line where the water polygon cuts the land). Where something other than the terrain is under the water, the
// water's opacity over it never exceeds the classic opacity (fairness: nothing is harder to see than in classic).

#include "legacy.hlsl"

cbuffer WaterConstants : register(b8)
{
	float4 g_wProj;	// P11, P22, P31, P32
	float4 g_wViewport;	// X, Y, 1 / W, 1 / H
	float4 g_wPixels;	// pixels per world unit at view depth 1 (P22 H / 2), copy width, copy height, glint limit
	float4 g_wInvView0;	// the inverse view's columns: world.x = dot(float4(view, 1), g_wInvView0)
	float4 g_wInvView1;
	float4 g_wInvView2;
	float4 g_wSun;	// xyz: world direction towards the sun, w: 1 if the sun lights the surface
	float4 g_wSunColor;	// rgb: the sun's colour, w: reflection strength
	float4 g_wAmbient;	// rgb: the ambient colour, w: clarity
	float4 g_wParams;	// x: waves, y: time (seconds), z: feather layers (combined classic opacity), w: unused
	uint4 g_wMode;	// x: classic blend (0 alpha, 1 destination alpha, 2 additive, 3 destination alpha additive), y: parts, z: kind, w: unused
	float4 g_wShade;	// the classic shade the vertex colours were made from (rivers: before the shroud), 0..1
};

Texture2D<float2> g_waterDepth : register(t21);	// x: the scene's closest view depth, y: the terrain's
Texture2D<float4> g_waterColor : register(t22);	// the world drawn so far (single sample)

static const uint WPART_DEPTH = 1u;
static const uint WPART_REFRACTION = 2u;
static const uint WPART_REFLECTION = 4u;
static const uint WPART_SPECULAR = 8u;
static const uint WPART_SPARKLES = 16u;

float3 WaterViewPos(float2 pix, float z)
{
	const float2 ndc = float2((pix.x - g_wViewport.x) * g_wViewport.z * 2.0 - 1.0, 1.0 - (pix.y - g_wViewport.y) * g_wViewport.w * 2.0);
	return float3((ndc.x - g_wProj.z) * z / g_wProj.x, (ndc.y - g_wProj.w) * z / g_wProj.y, z);
}

float3 WaterToWorld(float3 v)
{
	const float4 h = float4(v, 1.0);
	return float3(dot(h, g_wInvView0), dot(h, g_wInvView1), dot(h, g_wInvView2));
}

float WaterFog(PSInput input)
{
	float f = 1.0;
	if (g_fogPS.x != 0u)
	{
		f = input.fog.x;
		if (g_fogPS.x == 2u)
			f = FogFactor(g_fogPS.y, g_fogPS.z != 0u ? input.fog.y : input.position.z, g_fogParamsPS);
	}
	return saturate(f);
}

// The ripples' slope (d height / dx, d height / dy) at p (world units for standing water, the river's own coordinates scaled
// to world units for rivers): a fixed sum of directional waves, each faded out where it is smaller than a few pixels.
float2 WaterSlope(float2 p, float t)
{
	static const float4 waves[6] =
	{
		// direction xy (unit), wavelength (world units), slope amplitude
		float4(0.80, 0.60, 31.0, 0.050),
		float4(-0.50, 0.87, 19.0, 0.045),
		float4(0.97, -0.26, 12.5, 0.040),
		float4(-0.92, -0.39, 8.3, 0.035),
		float4(0.31, 0.95, 5.4, 0.030),
		float4(-0.17, -0.98, 3.6, 0.025),
	};
	const float2 fw = fwidth(p);
	const float footprint = max(fw.x, fw.y);
	float2 g = float2(0.0, 0.0);
	[unroll] for (uint i = 0; i < 6; ++i)
	{
		const float4 w = waves[i];
		const float k = 6.2831853 / w.z;
		const float speed = 1.1 * sqrt(w.z);
		const float phase = k * (dot(w.xy, p) - speed * t);
		const float fade = saturate(w.z / (6.0 * max(footprint, 1e-4)) - 0.5);
		g += w.xy * (w.w * fade * cos(phase));
	}
	return g;
}

float4 WaterPixel(PSInput input, const uint kind)
{
	const uint parts = g_wMode.y;
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input), t3 = Tex(3, input);

	// The classic draw's own colour (no sparkles), its classic opacity, the shroud factor and the sparkles.
	float3 deep;
	float classicAlpha;
	float3 shroud;
	float3 sparkle;
	if (kind == 2u)
	{
		// River (63222F72): v0 is the shade times the shroud (alpha too), t3 the banks' alpha
		const float s = g_wShade.a > 0.0 ? saturate(v0.a / g_wShade.a) : 1.0;
		shroud = float3(s, s, s);
		deep = g_wShade.rgb * t0.rgb;
		classicAlpha = t0.a * t3.a;
		sparkle = (t1.rgb * t2.rgb + t3.rgb) * g_wShade.a;
	}
	else
	{
		// Standing water (DFFC98B0): r0 = v0 t0, r0.rgb += t1 t2, r0.rgb *= t3 (the shroud)
		shroud = t3.rgb;
		deep = v0.rgb * t0.rgb;
		classicAlpha = v0.a * t0.a;
		sparkle = t1.rgb * t2.rgb;
	}

	const int2 pix = int2(input.position.xy);
	const float4 bed0 = g_waterColor.Load(int3(pix, 0));
	const uint mode = g_wMode.x;
	if (mode == 1u || mode == 3u)
		classicAlpha = bed0.a;	// the soft edge: the shoreline pass's destination alpha
	const float layers = max(g_wParams.z, 1.0);
	classicAlpha = 1.0 - pow(saturate(1.0 - classicAlpha), layers);	// FeatherWater: the layers' combined opacity
	const bool additive = mode >= 2u;

	// The surface and the bed in view space; the depth under the surface (vertical) and the path through the water.
	const float zSurface = input.fog.y;
	float2 depth = g_waterDepth.Load(int3(pix, 0));
	if (depth.x < zSurface)
		depth.x = max(depth.y, zSurface);	// an MSAA edge sample in front: the terrain behind
	const bool object = depth.x < depth.y - max(0.5, 0.002 * depth.y);
	const float3 surfaceV = WaterViewPos(input.position.xy, zSurface);
	const float3 bedV = WaterViewPos(input.position.xy, depth.x);
	const float3 surfaceW = WaterToWorld(surfaceV);
	const float3 bedW = WaterToWorld(bedV);
	const float3 camera = float3(g_wInvView0.w, g_wInvView1.w, g_wInvView2.w);
	const float h = max(surfaceW.z - bedW.z, 0.0);
	const float pathLength = length(bedV - surfaceV);
	const float edge = (parts & WPART_DEPTH) != 0u ? saturate(h / 1.5) : 1.0;

	// Ripples: world xy for standing water; for rivers the same, so the banks and the standing water match (the river's own
	// texture still flows with its coordinates).
	const float waves = g_wParams.x;
	const float2 slope = WaterSlope(surfaceW.xy, g_wParams.y) * waves;
	const float3 n = normalize(float3(-slope, 1.0));

	// Refraction: the bed seen through the ripples, never an object in front of the water.
	float3 bed = bed0.rgb;
	if ((parts & WPART_REFRACTION) != 0u && waves > 0.0)
	{
		const float pxPerUnit = g_wPixels.x / max(zSurface, 1.0);
		float2 offset = slope * (6.0 * saturate(h / 6.0)) * pxPerUnit;
		const float len = length(offset);
		if (len > 24.0)
			offset *= 24.0 / len;
		const int2 q = clamp(pix + int2(round(offset)), int2(0, 0), int2(g_wPixels.yz) - 1);
		const float2 dq = g_waterDepth.Load(int3(q, 0));
		if (dq.x > zSurface + 0.5)
			bed = g_waterColor.Load(int3(q, 0)).rgb;
	}

	// Depth colour: absorption along the view ray, per channel from the classic colour (blue lakes stay blue).
	float3 opacity;
	if ((parts & WPART_DEPTH) != 0u)
	{
		const float clarity = g_wAmbient.w;
		const float peak = max(max(deep.r, deep.g), max(deep.b, 1e-3));
		const float3 tint = deep / peak;
		const float3 sigma = (1.25 - 0.75 * tint) / max(clarity * 20.0, 1e-3);
		opacity = 1.0 - exp(-sigma * pathLength);
		// Never more opaque than the classic water over anything that is not the terrain, nor than the classic floor at the bed.
		if (object)
			opacity = min(opacity, classicAlpha);
	}
	else
	{
		opacity = float3(classicAlpha, classicAlpha, classicAlpha);
	}

	const float fog = WaterFog(input);
	const float3 deepFogged = lerp(g_fogColor.rgb, deep * shroud, fog);
	float3 colour;
	if (additive)
		colour = bed + deepFogged * opacity;	// additive maps: the water only adds light
	else
		colour = lerp(bed, deepFogged, opacity);
	if ((parts & WPART_SPARKLES) != 0u)
		colour += sparkle * shroud * 0.5 * fog * max(max(opacity.r, opacity.g), opacity.b);

	// Reflection of the sky (the map's own light colours), by the Fresnel term.
	const float3 I = normalize(surfaceW - camera);
	if ((parts & WPART_REFLECTION) != 0u)
	{
		const float3 R = reflect(I, n);
		const float cosTheta = saturate(dot(-I, n));
		const float f = (0.02 + 0.98 * pow(1.0 - cosTheta, 5.0)) * g_wSunColor.w;
		const float3 light = g_wAmbient.rgb + 0.5 * g_wSunColor.rgb;
		const float3 sky = lerp(light * float3(0.85, 0.90, 1.0), light * float3(0.50, 0.66, 1.0), saturate(R.z));
		colour = lerp(colour, lerp(g_fogColor.rgb, sky * shroud, fog), saturate(f) * edge);
	}

	// The sun's glint on the ripples.
	if ((parts & WPART_SPECULAR) != 0u && g_wSun.w > 0.0)
	{
		const float3 H = normalize(g_wSun.xyz - I);
		const float nh = saturate(dot(n, H));
		const float sunUp = saturate(g_wSun.z * 4.0);
		const float3 glint = g_wSunColor.rgb * (pow(nh, 600.0) * 5.0 + pow(nh, 60.0) * 0.12) * sunUp;
		colour += min(glint, g_wPixels.www) * shroud * fog * edge;
	}

	// The soft edge: the bed as it was, where the water is 0 deep.
	colour = lerp(bed0.rgb, colour, edge);
	if (kind == 2u)
		colour = lerp(bed0.rgb, colour, saturate(t3.a));	// the river's banks
	return float4(max(colour, 0.0), bed0.a);
}

float4 ps_water_trapezoid(PSInput input) : SV_Target
{
	return WaterPixel(input, 1u);
}

float4 ps_water_river(PSInput input) : SV_Target
{
	return WaterPixel(input, 2u);
}
