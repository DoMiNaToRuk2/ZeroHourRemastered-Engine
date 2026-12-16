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
#include "water_rain.hlsli"	// RemasterWaterRainRipples: rain rings and splash dots
#include "water_caustics.hlsli"	// RemasterWaterCaustics: the sun's light patterns on the bed of shallow water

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
	float4 g_wParams;	// x: waves, y: time (seconds), z: feather layers (combined classic opacity), w: the foam band's depth (world units, 0 = none)
	uint4 g_wMode;	// x: classic blend (0 alpha, 1 destination alpha, 2 additive, 3 destination alpha additive), y: parts (low bits; the top 8 bits: RemasterWaterCaustics' strength in 1/255, 0 = none: nothing changes), z: kind, w: screen reflection steps (0 = sky only)
	float4 g_wShade;	// the classic shade the vertex colours were made from (rivers: before the shroud), 0..1
	row_major float4x4 g_wLight;	// chunk 3: world -> F5's light clip (valid when g_wShadow.x > 0)
	float4 g_wShadow;	// x: 1 if the shadow map is bound, y: bias towards the sun (world units), z: 1 / map size, w: chunk 3d: the map's TransparentWaterDepth (at least 2; always set)
	float4 g_wShadowShade;	// rgb: F5's darkness x (1 - the shadow colour), w: RemasterWaterRainRipples: the rain's strength on the water (0 = none: nothing changes)
	float4 g_wSpare;	// x: chunk 3b's debug view (0 the picture, 1 depth, 2 reflection, 3 foam), yzw: the sky plane's tint
	float4 g_wSky;	// chunk 3b: the sky plane: x texture coordinates per world unit (0 = none: the gradient), yz the scroll offset (0..1, wrapped on the CPU), w height
	float4 g_wBed;	// version 31: the map's water bed (t28): xy world position of texel (0, 0), z texels per world unit, w 1 when bound (0 = none)
	float4 g_wBed2;	// version 31: x the map's MinWaterOpacity, y its TransparentWaterDepth (the classic soft edge: opacity min(depth / y, x))
};

// Tail of the per-pass depth-resolve buffer, shared by standing water and rivers.
cbuffer WaterPassConstants : register(b9)
{
	float4 g_wPlay : packoffset(c2);
	float4 g_wEdge : packoffset(c3);
};

Texture2D<float2> g_waterDepth : register(t21);	// x: the scene's closest view depth, y: the terrain's
Texture2D<float4> g_waterColor : register(t22);	// the world drawn so far (single sample)
Texture2D<float> g_waterShadowMap : register(t23);	// chunk 3: F5's shadow map (when g_wShadow.x > 0)
SamplerComparisonState g_waterShadowCmp : register(s8);
Texture2D<float4> g_waterSky : register(t25);	// chunk 3b: the map's sky plane (the classic reflected cloud layer)
SamplerState g_waterSkySampler : register(s9);
Texture2D<float4> g_windSlopes : register(t31);
Texture2D<float2> g_waterBed : register(t28);	// version 31: x the smoothed standing-water depth, y the smoothed distance to the shore (world units)

static const uint WPART_DEPTH = 1u;
static const uint WPART_REFRACTION = 2u;
static const uint WPART_REFLECTION = 4u;
static const uint WPART_SPECULAR = 8u;
static const uint WPART_SPARKLES = 16u;
static const uint WPART_FOAM = 32u;
static const uint WPART_SHADOW = 64u;
static const uint WPART_SHOREWAVES = 128u;	// RemasterShoreWaves: small waves rolling onto the shores of standing water
static const uint WPART_REFRACT2 = 256u;	// RemasterWaterRefraction: what is seen through the water wobbles with the waves
static const float WATER_CLASSIC_FLOOR = 0.75;	// chunk 3f: the depth colour's opacity over terrain >= this x the classic opacity

/// pixel + distance in front of the camera -> "forward" view space: the view's x and y, z = the distance (positive for any
/// visible point, whichever way the camera's view z points: WaterBind folds W3D's right-handed z into g_wProj.zw and the
/// inverse view's z column, so WaterToWorld and WaterPixelOf take this space as it is)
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

/// view space -> pixel (the inverse of WaterViewPos)
float2 WaterPixelOf(float3 v)
{
	const float2 ndc = float2(v.x * g_wProj.x / v.z + g_wProj.z, v.y * g_wProj.y / v.z + g_wProj.w);
	return float2(g_wViewport.x + (ndc.x + 1.0) * 0.5 / g_wViewport.z, g_wViewport.y + (1.0 - ndc.y) * 0.5 / g_wViewport.w);
}

/// chunk 3: the sun's lit fraction at a point of the surface (3 x 3 PCF of F5's map; 1 outside it or without it)
float WaterShadowLit(float3 world)
{
	if (g_wShadow.x <= 0.0 || (g_wMode.y & WPART_SHADOW) == 0u)
		return 1.0;
	const float3 q = world + g_wSun.xyz * g_wShadow.y;
	const float4 l = mul(float4(q, 1.0), g_wLight);
	if (l.w <= 0.0)
		return 1.0;
	const float3 c = l.xyz / l.w;
	const float2 uv = c.xy * float2(0.5, -0.5) + 0.5;
	if (!(all(uv > 0.0) && all(uv < 1.0) && c.z < 1.0))
		return 1.0;
	float lit = 0.0;
	[unroll] for (int y = -1; y <= 1; ++y)
		[unroll] for (int x = -1; x <= 1; ++x)
			lit += g_waterShadowMap.SampleCmpLevelZero(g_waterShadowCmp, uv + float2(x, y) * g_wShadow.z, c.z);
	return lit / 9.0;
}

/// chunk 3: a smooth value noise in 0..1 (our own hash; no texture)
float WaterHash(float2 p)
{
	p = frac(p * float2(0.1031, 0.1030));
	p += dot(p, p.yx + 33.33);
	return frac((p.x + p.y) * p.x);
}

float WaterNoise(float2 p)
{
	const float2 i = floor(p);
	const float2 f = frac(p);
	const float2 u = f * f * (3.0 - 2.0 * f);
	const float a = WaterHash(i), b = WaterHash(i + float2(1.0, 0.0)), c = WaterHash(i + float2(0.0, 1.0)), d = WaterHash(i + float2(1.0, 1.0));
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

/// chunk 3h: how far (world units, horizontally) from the surface point pW the nearest shore is: a point of the scene behind the
/// water (the bed, or anything standing in it) at or above the surface, at most 40 units above it (not aircraft). 24 taps on
/// three rings around the pixel, out to WATER_SHORE_RADIUS world units; 2 x the radius when none is found.
#define WATER_SHORE_RADIUS 16.0
float WaterShoreDistance(float2 pixPos, float3 pW, float footprint)
{
	const float rPix = clamp(WATER_SHORE_RADIUS / max(footprint, 1e-3), 2.0, 64.0);
	const int2 maxPix = int2(g_wPixels.yz) - 1;
	float best = 2.0 * WATER_SHORE_RADIUS;
	[unroll] for (uint ring = 1u; ring <= 3u; ++ring)
	{
		[unroll] for (uint k = 0u; k < 8u; ++k)
		{
			const float a = ((float)k + 0.5 * (float)(ring & 1u)) * 0.78539816;
			const int2 q = clamp(int2(pixPos + float2(cos(a), sin(a)) * (rPix * (float)ring / 3.0)), int2(0, 0), maxPix);
			const float d = g_waterDepth.Load(int3(q, 0)).x;
			const float3 w = WaterToWorld(WaterViewPos(float2(q) + 0.5, d));
			if (w.z >= pW.z - 0.25 && w.z <= pW.z + 40.0)
				best = min(best, length(w.xy - pW.xy));
		}
	}
	return best;
}

/// chunk 3: the foam's coverage (0..1) at world xy with h world units of water under the surface. A band that thins out
/// towards foamDepth, broken up by two scrolling layers of noise; at a distance where the noise is smaller than a pixel it
/// becomes its mean (no shimmer).
float WaterFoam(float2 p, float h, float t, float footprint, float shoreDist)
{
	const float band = g_wParams.w;
	if (band <= 0.0 || h >= band)
		return 0.0;
	const float x = h / band;	// 0 at the shore, 1 at the band's end
	const float detail = saturate((5.5 / max(footprint, 1e-4) - 2.0) * 0.3);	// 1 near, 0 where a noise cell (5.5 units) is smaller than 2 pixels
	float n = WaterNoise(p * 0.18 + float2(0.11, 0.07) * t) * 0.6 + WaterNoise(p * 0.45 - float2(0.05, 0.13) * t) * 0.4;
	n = lerp(0.5, n, detail);
	// the shoreline's lapping: a slow wave that moves the band's edge in and out
	const float lap = 0.15 * sin(t * 0.9 + dot(p, float2(0.031, 0.027)));
	float edge = 1.0 - smoothstep(0.35, 1.0, x + lap);
	// chunk 3h: only near a real shoreline: the bed (or anything standing in the water) reaches the surface within 8-16 units.
	// 3g estimated that distance as depth / bed slope, but the slope changes from one terrain triangle to the next, so a wide
	// flat shallow shelf (Tournament Desert by the rocks) still had foam on its slightly steeper triangles (sandy flecks).
	edge *= 1.0 - smoothstep(0.5 * WATER_SHORE_RADIUS, WATER_SHORE_RADIUS, shoreDist);
	const float threshold = lerp(0.25, 0.75, saturate(x + lap));
	return edge * smoothstep(threshold - 0.12, threshold + 0.12, n);
}

// RemasterShoreWaves: small waves that roll onto the shores of standing water. The block between the two marker lines is
// plain maths in the part of HLSL that is also C++ (no swizzles, no textures, no semantics): the offline self-test
// (shorewaves_selftest) compiles exactly this text, so keep it that way.
// SHOREWAVE-MATHS-BEGIN
static const float SHORE_PERIOD = 6.0;	// seconds from one wave to the next at a point of the shore
static const float SHORE_FRONTS = 1.6;	// wave fronts between the outer end of the zone and the shore
static const float SHORE_SWASH = 0.16;	// the part of the zone next to the waterline the foam sheet runs up and drains from
static const float SHORE_WIDTH = 16.0;	// the zone the shader uses: world units from the waterline

/// p: world xy; h: how far from the waterline the point is (any measure that is 0 at the waterline and grows towards the
/// open water: the shader gives the distance in world units); zone: where the waves begin (water beyond is untouched); t: seconds; nearShore: 0..1, 1 beside a real, sloping shore (0 on flat shelves
/// and far from any shore); n: the foam's own break-up noise (0..1).
/// Returns x: the foam's coverage (0..1); y: the swell's slope along the seaward direction; z: how wet the bed at the
/// waterline is (0..1); w: the foam's coverage that also shows inside the soft edge (the sheet that runs up to the waterline).
/// A wave front is a line of equal h, so it lies along the shore whatever the shore's shape; it travels towards the
/// waterline, slower as it gets close (sqrt, like real swell in shallowing water), its foam crest growing from nothing at
/// the zone's outer end. When it reaches the waterline the foam becomes a thin sheet that drains back and fades, leaving the
/// bed wet until the next wave. Each area of the map has its own arrival time and its sets swell and calm slowly, so a long
/// beach never moves as one.
float4 WaterShoreWave(float2 p, float h, float zone, float t, float nearShore, float n)
{
	if (zone <= 0.0 || h >= zone || nearShore <= 0.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	const float x = saturate(h / zone);	// 0 at the waterline, 1 at the zone's outer end
	const float area = WaterNoise(p * 0.011);	// about 90 world units from one arrival time to another
	const float sets = WaterNoise(p * 0.021 + float2(37.0, 11.0) + float2(0.013, -0.009) * t);
	const float strength = (0.7 + 0.3 * sets) * nearShore;
	const float clock = t / SHORE_PERIOD + 1.7 * area;
	const float phase = SHORE_FRONTS * sqrt(x) + clock;
	const float f = phase - floor(phase);	// 0 on a crest, growing towards the open water behind it
	const float grow = 1.0 - smoothstep(0.2, 1.0, x);
	const float trail = lerp(0.42, 0.16, x);	// the foam left behind the crest: longer in the shallows
	const float crest = max(smoothstep(0.93, 1.0, f), 1.0 - smoothstep(0.0, trail, f)) * grow;
	// the swash: s = 0 when a crest reaches the waterline; the sheet's upper edge then drains back down and the sheet fades
	const float s = clock - floor(clock);
	const float lead = SHORE_SWASH * smoothstep(0.0, 0.55, s);
	const float sheet = smoothstep(lead - 0.03, lead + 0.01, x) * (1.0 - smoothstep(0.9 * SHORE_SWASH, 1.5 * SHORE_SWASH, x)) * (1.0 - smoothstep(0.05, 0.6, s));
	const float cover = saturate(1.5 * max(crest, 0.9 * sheet)) * strength;	// a solid crest line with a thinning trail
	// broken up by the foam's noise: solid where the coverage is high, lace where it is low
	const float threshold = lerp(0.8, 0.05, cover);
	const float foam = saturate(1.25 * cover) * smoothstep(threshold - 0.12, threshold + 0.12, n);
	const float swell = 0.05 * grow * strength * sin(6.2831853 * f);
	const float wet = (1.0 - smoothstep(0.7 * SHORE_SWASH, 1.6 * SHORE_SWASH, x)) * max(1.0 - 0.5 * s, smoothstep(0.85, 1.0, s)) * nearShore;	// dries by half, wetted again as the next crest arrives
	const float lift = foam * (1.0 - smoothstep(1.5 * SHORE_SWASH, 2.5 * SHORE_SWASH, x));
	return float4(foam, swell, wet, lift);
}
// SHOREWAVE-MATHS-END

// RemasterWaterRefraction: what is seen through the water (the bed, the shore under water, units wading) wobbles with the
// waves. The block between the two marker lines is plain maths in the part of HLSL that is also C++ (scalars only): the
// offline self-test (refraction_selftest) compiles exactly this text, so keep it that way.
// REFRACTION-MATHS-BEGIN
static const float REFRACT_REACH = 14.0;	// world units the bed's picture shifts per unit of surface slope under deep water
static const float REFRACT_DEPTH = 5.0;	// the path through the water (world units) at which 63% of that reach is there
static const float REFRACT_CALM = 1.5;	// world units of depth next to the waterline over which the wobble grows from nothing
static const float REFRACT_MAX_PIXELS = 40.0;	// no shift is ever longer than this
static const float REFRACT_EDGE_PIXELS = 48.0;	// the shift fades to nothing over this many pixels next to the screen's edges (more than the longest shift: no sample is ever off the screen)
static const float REFRACT_BEHIND = 0.25;	// world units a sample must be behind the water's surface to count at all
static const float REFRACT_BEHIND_FULL = 1.5;	// ... and to keep the whole shift

/// How far (world units, per unit of surface slope) the picture of what is under the water shifts: h = the depth under the
/// surface, pathLength = the view ray's length through the water. 0 at the waterline, growing with the depth, levelling off.
float WaterRefractReach(float h, float pathLength)
{
	if (h <= 0.0 || pathLength <= 0.0)
		return 0.0;
	const float d = min(pathLength, 3.0 * h);	// a low camera's long path does not make the shallows swim
	return REFRACT_REACH * (1.0 - exp(-d / REFRACT_DEPTH)) * smoothstep(0.0, REFRACT_CALM, h);
}

/// 1 inside the picture, 0 at (and beyond) its edges: the shift never reaches for pixels that are not on the screen.
float WaterRefractEdgeFade(float px, float py, float left, float top, float width, float height)
{
	const float dx = min(px - left, left + width - px);
	const float dy = min(py - top, top + height - py);
	return saturate(min(dx, dy) / REFRACT_EDGE_PIXELS);
}

/// The factor that keeps a shift of lengthPixels within REFRACT_MAX_PIXELS.
float WaterRefractLimit(float lengthPixels)
{
	return lengthPixels > REFRACT_MAX_PIXELS ? REFRACT_MAX_PIXELS / lengthPixels : 1.0;
}

/// How much of its shift a pixel keeps, from what the shifted place shows: sceneDepth = the view depth of the scene there,
/// surfaceDepth = the water surface's there. 0 when the scene is in front of the surface or on it (the bank, a unit's part
/// above the water: never smeared into the water), 1 when it is well behind (under water).
float WaterRefractKeep(float sceneDepth, float surfaceDepth)
{
	return smoothstep(REFRACT_BEHIND, REFRACT_BEHIND_FULL, sceneDepth - surfaceDepth);
}

/// 1 if a sample of the scene at view depth sceneDepth may be used as "seen through the water" (surface at surfaceDepth).
float WaterRefractUsable(float sceneDepth, float surfaceDepth)
{
	return sceneDepth - surfaceDepth > REFRACT_BEHIND ? 1.0 : 0.0;
}
// REFRACTION-MATHS-END

/// chunk 3: a screen-space reflection: the ray from the surface (view space) along dirV is marched in screen space against the
/// scene's depth (steps, then 4 refinements). Returns the colour drawn so far where it hits and the confidence (0 = nothing
/// found: the sky). No jitter and no history: a still frame repeats exactly.
float4 WaterScreenReflect(float3 startV, float3 dirV, float surfaceZWorld, const uint steps)
{
	float maxLen = 800.0;
	if (dirV.z < 0.0)
		maxLen = min(maxLen, (startV.z - 2.0) / -dirV.z);	// stop before the camera's near plane
	if (maxLen <= 1.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	const float3 endV = startV + dirV * maxLen;
	const float2 p0 = WaterPixelOf(startV);
	float2 p1 = WaterPixelOf(endV);
	// clip the segment to the viewport
	const float2 lo = g_wViewport.xy + 0.5, hi = g_wViewport.xy + 1.0 / g_wViewport.zw - 0.5;
	const float2 d = p1 - p0;
	float sMax = 1.0;
	if (d.x > 0.0) sMax = min(sMax, (hi.x - p0.x) / d.x);
	if (d.x < 0.0) sMax = min(sMax, (lo.x - p0.x) / d.x);
	if (d.y > 0.0) sMax = min(sMax, (hi.y - p0.y) / d.y);
	if (d.y < 0.0) sMax = min(sMax, (lo.y - p0.y) / d.y);
	sMax = saturate(sMax);
	const float pixels = length(d) * sMax;
	if (pixels < 2.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	const float iz0 = 1.0 / startV.z, iz1 = 1.0 / endV.z;
	float prev = 0.0;
	float hitS = -1.0;
	[loop] for (uint i = 1u; i <= steps; ++i)
	{
		// steps a little denser near the start (small objects close to the water are found first)
		const float u = (float)i / (float)steps;
		const float s = sMax * u * u * 0.5 + sMax * u * 0.5;
		const float2 pix = p0 + d * s;
		const float rayZ = 1.0 / lerp(iz0, iz1, s);
		const float sceneZ = g_waterDepth.Load(int3(pix, 0)).x;
		const float prevZ = 1.0 / lerp(iz0, iz1, prev);
		const float thickness = abs(rayZ - prevZ) + 6.0 + 0.01 * rayZ;
		if (rayZ > sceneZ + 0.25 && rayZ - sceneZ < thickness)
		{
			// refine between the last step in front and this one
			float a = prev, b = s;
			[unroll] for (uint k = 0u; k < 4u; ++k)
			{
				const float m = 0.5 * (a + b);
				const float mz = 1.0 / lerp(iz0, iz1, m);
				if (mz > g_waterDepth.Load(int3(p0 + d * m, 0)).x + 0.25)
					b = m;
				else
					a = m;
			}
			hitS = b;
			break;
		}
		prev = s;
	}
	if (hitS < 0.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	const float2 hitPix = p0 + d * hitS;
	const int2 hp = int2(hitPix);
	const float hitZ = g_waterDepth.Load(int3(hp, 0)).x;
	// what is under the water (the bed seen through it, other water) is not a reflection
	const float3 hitW = WaterToWorld(WaterViewPos(hitPix, hitZ));
	if (hitW.z < surfaceZWorld - 1.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	// confidence: fades near the screen's edges, at the ray's far end, and for rays towards the camera
	const float2 edgeDist = min(hitPix - g_wViewport.xy, g_wViewport.xy + 1.0 / g_wViewport.zw - hitPix) * g_wViewport.zw;
	const float edgeFade = saturate(min(edgeDist.x, edgeDist.y) / 0.08);
	const float farFade = 1.0 - smoothstep(0.7, 1.0, hitS);
	const float towards = saturate(1.0 + dirV.z * 1.5);
	return float4(g_waterColor.Load(int3(hp, 0)).rgb, edgeFade * farFade * towards);
}

/// chunk 3b: the sky seen along R (world, z up) from a surface point: the map's sky plane where the ray meets it g_wSky.w
/// above the surface (scrolling with the water's clock, tinted like the classic sky plane), faded into the gradient towards
/// the horizon where the plane's texture would stretch. Without a sky plane: the gradient.
float3 WaterSky(float3 surfaceW, float3 R, float3 gradient, float t)
{
	if (g_wSky.x <= 0.0)
		return gradient;
	const float rz = max(R.z, 0.05);
	const float2 hit = surfaceW.xy + R.xy * (g_wSky.w / rz);
	const float2 uv = hit * g_wSky.x + g_wSky.yz;	// yz: the scroll offset, wrapped on the CPU
	const float3 plane = g_waterSky.Sample(g_waterSkySampler, uv).rgb * g_wSpare.yzw;
	return lerp(gradient, plane, smoothstep(0.05, 0.35, R.z));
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

// The long swell and wind sea travel at different phase speeds. Vary the
// directions and phase continuously in world space, not in screen space.
float2 WaterSlope(float2 p, float t, out float2 micro, out float wind)
{
    const float2 swell = sin(float2(dot(p,float2(.037,.018))-.52*t,
                                    dot(p,float2(-.024,.051))-.65*t));
    const float2 q = p + swell*float2(3.67,2.26);
    const float2 uv0 = (q - float2(6.4,2.35)*t)/443.7;
    const float2 uv1 = (q - float2(3.45,-1.54)*t)/174.1;
    const float2 a = g_windSlopes.Sample(g_waterSkySampler,uv0).xy - .5;
    const float2 b = g_windSlopes.Sample(g_waterSkySampler,uv1).zw - .5;
    const float2 shortP = q + a*1.95 + b*.65;
    const float2 c = g_windSlopes.Sample(g_waterSkySampler,(shortP - float2(2.35,.65)*t)/71.65).xy - .5;
    const float2 d = g_windSlopes.Sample(g_waterSkySampler,(shortP - float2(1.29,-.48)*t)/27.85).zw - .5;
    wind = saturate(.49 + .21*swell.x + .15*swell.y + .34*dot(a,float2(.88,.47)));
    micro = (.16*c + .102*d)*(.67+.66*wind);
    return float2(.017,.008)*swell.x + float2(-.006,.012)*swell.y +
           (.229*a + .211*b)*(.75+.50*wind);
}

/// version 31: the map's water bed at a world position, bilinear between its 4 nearest texels (clamped at the grid's edges)
float2 WaterBedAt(float2 world)
{
	uint w, hgt;
	g_waterBed.GetDimensions(w, hgt);
	const float2 t = (world - g_wBed.xy) * g_wBed.z;
	const float2 fl = floor(t);
	const float2 fr = t - fl;
	const int2 maxT = int2((int)w - 1, (int)hgt - 1);
	const int2 a = clamp(int2(fl), int2(0, 0), maxT);
	const int2 b = clamp(int2(fl) + 1, int2(0, 0), maxT);
	const float2 v00 = g_waterBed.Load(int3(a.x, a.y, 0));
	const float2 v10 = g_waterBed.Load(int3(b.x, a.y, 0));
	const float2 v01 = g_waterBed.Load(int3(a.x, b.y, 0));
	const float2 v11 = g_waterBed.Load(int3(b.x, b.y, 0));
	return lerp(lerp(v00, v10, fr.x), lerp(v01, v11, fr.x), fr.y);
}

static const float WATER_BED_OPEN = 0.016;	///< version 31: the colour's depth grows by this per world unit away from the shore (open water turns a deeper blue)
static const float WATER_BED_OPEN_MAX = 20.0;	///< ... up to this depth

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
	// version 31: standing water over the terrain reads the map's water bed (made once per map: the depth under its water areas
	// smoothed over about 40 world units where the floor is flat and stepped). The maps' shallow floors are flat terraces 0.625
	// units apart, so the depth under each pixel steps, and the bed's clarity, the classic soft edge and the colour all stepped
	// with it (a pale band, then a hard wavy line). Their depth hO follows the bed's (kept near the depth under the pixel, and
	// equal to it at the waterline); the waterline, foam, shore waves, refraction and caustics keep the depth under the pixel.
	const bool useBed = kind == 1u && g_wBed.w > 0.5 && !additive && !object && (parts & (WPART_DEPTH|WPART_REFRACTION))==(WPART_DEPTH|WPART_REFRACTION);
	const float2 bedS = useBed ? WaterBedAt(surfaceW.xy) : float2(h, 0.0);
	const float hO = useBed ? lerp(h, clamp(bedS.x, 0.5 * h, 1.5 * h + 0.75), smoothstep(0.15, 1.0, h)) : h;
	const float pathO = useBed ? pathLength * (hO / max(h, 1e-3)) : pathLength;
	if (useBed && (mode == 1u || mode == 3u) && g_wBed2.y > 0.0)
		classicAlpha = 1.0 - pow(saturate(1.0 - min(hO / g_wBed2.y, g_wBed2.x)), layers);	// the classic soft edge at that depth
	// The soft edge (the bed as it was shows where the water is 0 deep, fading out with the depth). Over the water bed it fades
	// with hO over 1 unit: the bed showed a third through the maps' first terrace (1 unit deep) and not at all past the next
	// one, the pale band and its hard wavy edge; hO equals the depth under the pixel at the waterline, so the line stays soft.
	const float edge = (parts & WPART_DEPTH) == 0u ? 1.0 : (useBed ? saturate(hO) : saturate(h / 1.5));

	// Ripples: world xy for standing water; for rivers the same, so the banks and the standing water match (the river's own
	// texture still flows with its coordinates).
	const float waves = g_wParams.x;
	float2 micro;
	float wind;
	float2 calmSlope = WaterSlope(surfaceW.xy, g_wParams.y, micro, wind) * waves;	// the calm ripples (plus the shore waves' swell, added below)
	const float2 fwp = fwidth(surfaceW.xy);	// outside any branch (the foam's distance fade)
	const float footprint = max(fwp.x, fwp.y);
	// RemasterWaterRainRipples: on a rainy map every drop makes a small ring and a splash dot (water_rain.hlsli), and a fine
	// restless chop roughens the whole surface (near the camera; far away it averages out and only the mirror gets duller).
	// g_wShadowShade.w is 0 without rain: rainFx stays 0 and every line below gives the picture it gave before.
	const float rain = g_wShadowShade.w;
	float4 rainFx = float4(0.0, 0.0, 0.0, 0.0);	// xy: slope, z: ring crests, w: splash dots
	float2 chop = float2(0.0, 0.0);
	if (rain > 0.0)
	{
		rainFx = WaterRain(surfaceW.xy, g_wParams.y, rain, footprint);
		const float chopFade = saturate(0.55 / max(footprint, 1e-4) - 1.0);	// 1 near, 0 where a chop cell (0.55 units) is a pixel
		const float2 cp = surfaceW.xy * 1.8;
		chop = float2(WaterNoise(cp + float2(1.3, -0.9) * g_wParams.y) - 0.5, WaterNoise(cp.yx + 17.0 - float2(0.8, 1.1) * g_wParams.y) - 0.5)
			* (0.14 * rain * chopFade);
	}

	// RemasterShoreWaves (standing water only; rivers flow along their banks): the terrain's depth under the surface on this
	// view ray (not the units standing in the water) and its slope in the world, from screen derivatives taken outside any branch
	const float camHeight = camera.z - surfaceW.z;
	const float hBed = max(camHeight * (depth.y / max(zSurface, 1e-3) - 1.0), 0.0);
	const float2 dpx = ddx(surfaceW.xy), dpy = ddy(surfaceW.xy);
	const float dhx = ddx(hBed), dhy = ddy(hBed);
	const float dzx = ddx(zSurface), dzy = ddy(zSurface);
	const float shoreZone = (kind == 1u && (parts & WPART_SHOREWAVES) != 0u) ? clamp(2.0 * g_wShadow.w, 4.0, 10.0) : 0.0;
	const bool foamOn = (parts & WPART_FOAM) != 0u && g_wParams.w > 0.0;
	// chunk 3h: the shore search only inside the band (WaterFoam returns 0 beyond it)
	float shoreDist = 2.0 * WATER_SHORE_RADIUS;
	if (foamOn && h < g_wParams.w)
		shoreDist = WaterShoreDistance(input.position.xy, surfaceW, footprint);
	float4 shore = float4(0.0, 0.0, 0.0, 0.0);
	float shoreNear = 0.0;
	if (hBed < shoreZone)
	{
		const float det = dpx.x * dpy.y - dpx.y * dpy.x;
		float2 bedGrad = float2(0.0, 0.0);	// d depth / d world xy: points to the open water
		if (abs(det) > 1e-8)
			bedGrad = float2(dhx * dpy.y - dhy * dpx.y, dpx.x * dhy - dpy.x * dhx) / det;
		const float bedSlope = length(bedGrad);
		// The distance to the waterline (world units): 8 steps of 2 units up the bed's slope, in screen space (the terrain's
		// depth against the water plane's), the crossing found by interpolation: smooth along a beach whatever its steepness,
		// and nothing on a flat shelf whose shore is further than 16 units (it would flash as a whole).
		float dist = -1.0;
		if (bedSlope > 0.01)
		{
			const float2 dir = bedGrad * (-1.0 / bedSlope);
			const float2 pixPerUnit = float2(dir.x * dpy.y - dir.y * dpy.x, dpx.x * dir.y - dpx.y * dir.x) / det;
			const float zPerUnit = dzx * pixPerUnit.x + dzy * pixPerUnit.y;
			const int2 maxPix = int2(g_wPixels.yz) - 1;
			float prevH = hBed, prevS = 0.0;
			[unroll] for (uint i = 1u; i <= 8u; ++i)
			{
				const float sStep = 2.0 * (float)i;
				const int2 q = clamp(int2(input.position.xy + pixPerUnit * sStep), int2(0, 0), maxPix);
				const float hS = camHeight * (g_waterDepth.Load(int3(q, 0)).y / max(zSurface + zPerUnit * sStep, 1e-3) - 1.0);
				if (dist < 0.0)
				{
					if (hS <= 0.0)
						dist = prevS + (sStep - prevS) * prevH / max(prevH - hS, 1e-4);
					prevH = hS;
					prevS = sStep;
				}
			}
		}
		// fades out towards 16 units from the shore and where the water gets deep (steep banks)
		const float nearShore = dist >= 0.0 ? (1.0 - smoothstep(0.75 * SHORE_WIDTH, SHORE_WIDTH, dist)) * (1.0 - smoothstep(0.6 * shoreZone, shoreZone, hBed)) : 0.0;
		shoreNear = nearShore;
		if (nearShore > 0.0)
		{
			const float t = g_wParams.y;
			const float detail = saturate((5.5 / max(footprint, 1e-4) - 2.0) * 0.3);	// the foam's own noise and distance fade
			const float fn = WaterNoise(surfaceW.xy * 0.18 + float2(0.11, 0.07) * t) * 0.6 + WaterNoise(surfaceW.xy * 0.45 - float2(0.05, 0.13) * t) * 0.4;
			shore = WaterShoreWave(surfaceW.xy, dist, SHORE_WIDTH, t, nearShore, lerp(0.5, fn, detail));
			calmSlope += bedGrad * (shore.y * waves / max(bedSlope, 1e-4));	// a subtle swell under each crest
		}
	}
	const float2 detailSlope = micro * waves;
    const float2 slope = calmSlope + rainFx.xy + chop + detailSlope;	// merge8: both effects; each adds 0 when its switch is off
	const float3 n = normalize(float3(-slope, 1.0));

	// Refraction: the bed seen through the ripples, never an object in front of the water.
	float3 bed = bed0.rgb;
	if ((parts & (WPART_REFRACTION | WPART_REFRACT2)) == (WPART_REFRACTION | WPART_REFRACT2) && waves > 0.0)
	{
		// RemasterWaterRefraction: the picture under the water shifts along the surface's slope (the calm ripples, the shore
		// waves' swell, the rain's rings and chop), further the deeper the water, by a whole-number-free amount (4 blended
		// samples: it glides instead of jumping from pixel to pixel). The world shift becomes a pixel shift through the
		// surface's own screen derivatives, so it is right for any camera turn, tilt and zoom.
		const float2 shiftW = (calmSlope + 0.5 * rainFx.xy + chop) * WaterRefractReach(h, pathLength);
		const float det = dpx.x * dpy.y - dpx.y * dpy.x;
		float2 offset = abs(det) > 1e-8 ? float2(shiftW.x * dpy.y - shiftW.y * dpy.x, dpx.x * shiftW.y - dpx.y * shiftW.x) / det
			: shiftW * (g_wPixels.x / max(zSurface, 1.0));
		offset *= WaterRefractLimit(length(offset));
		offset *= WaterRefractEdgeFade(input.position.x, input.position.y, g_wViewport.x, g_wViewport.y, 1.0 / g_wViewport.z, 1.0 / g_wViewport.w);
		const int2 maxPix = int2(g_wPixels.yz) - 1;
		// what is at the shifted place? In front of the water's surface there (the bank, a hull above the water): no shift;
		// just behind it: part of the shift (no hard line around things standing in the water or along the waterline)
		const int2 q1 = clamp(int2(input.position.xy + offset), int2(0, 0), maxPix);
		offset *= WaterRefractKeep(g_waterDepth.Load(int3(q1, 0)).x, zSurface + dzx * offset.x + dzy * offset.y);
		// 4 blended samples around the final place; each one must itself be under the water
		const float zs = zSurface + dzx * offset.x + dzy * offset.y;
		const float2 pf = input.position.xy + offset - 0.5;
		const float2 fl = floor(pf);
		const float2 fr = pf - fl;
		float3 sum = float3(0.0, 0.0, 0.0);
		float wsum = 0.0;
		[unroll] for (uint k = 0u; k < 4u; ++k)
		{
			const int2 o = int2((int)(k & 1u), (int)(k >> 1u));
			const int2 q = clamp(int2(fl) + o, int2(0, 0), maxPix);
			const float w = (o.x != 0 ? fr.x : 1.0 - fr.x) * (o.y != 0 ? fr.y : 1.0 - fr.y)
				* WaterRefractUsable(g_waterDepth.Load(int3(q, 0)).x, zs + dzx * ((float)o.x - fr.x) + dzy * ((float)o.y - fr.y));
			sum += g_waterColor.Load(int3(q, 0)).rgb * w;
			wsum += w;
		}
		if (wsum > 0.05)
			bed = sum / wsum;
	}
	else if ((parts & WPART_REFRACTION) != 0u && waves > 0.0)
	{
		const float pxPerUnit = g_wPixels.x / max(zSurface, 1.0);
		float2 offset = (calmSlope + 0.5 * rainFx.xy + chop) * (6.0 * saturate(h / 6.0)) * pxPerUnit;	// the rings and the chop bend the bed's picture a little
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
		// chunk 3d: the absorption length scales with the map's TransparentWaterDepth (the depth where the classic water is fully
		// opaque): at clarity 1 a path of that length lets through about a third of the bed in the water's own colour and
		// about a tenth or less in the others, so the maps' shallow lakes keep their colour and only their shores show the bed
		const float3 sigma = (1.25 - 0.75 * tint) * 2.0 / max(clarity * g_wShadow.w, 1e-3);
		opacity = 1.0 - exp(-sigma * pathO);
		// Never more opaque than the classic water over anything that is not the terrain, nor than the classic floor at the bed.
		if (object)
			opacity = min(opacity, classicAlpha);
		else
			// chunk 3f: over the terrain at least 3/4 of the classic opacity, so beds the maps hid under opaque classic water
			// (Tournament Desert's sand-and-gravel river bed) show only faintly, as a lighter shallow tint
			opacity = max(opacity, (float3)(WATER_CLASSIC_FLOOR * classicAlpha * ((parts & WPART_REFRACTION) != 0u ? smoothstep(0.,2.,hO) : 1.)));
	}
	else
	{
		opacity = float3(classicAlpha, classicAlpha, classicAlpha);
	}

	// chunk 3: the sun's shadow at the surface (F5's map): the water's own colour is lit less, the glint goes
	const float lit = WaterShadowLit(surfaceW);
	// The depth for the water's colour (not its waterline): the terrain's depth averaged over a circle of about 2 cells (radius
	// 9 world units, two rings of 6), so the maps' 8-bit heights (flat terraces 0.625 units apart, joined by a staircase of
	// cells) shade as a smooth slope instead of a hard zig-zag line. Places off the screen are left out; land counts as 0.
	float hSmooth = h;
	float hColour = h;	// version 31: the depth for the water's colour (with the open water term on standing water)
	if (useBed)
	{
		// version 31: the water bed's depth (less smoothed on steep shores): one smooth gradient. Away from the shore the colour's
		// depth grows on (a smooth maximum), so the open water of all-shallow maps turns a deeper blue; steep shores are deeper
		// than that anyway.
		hSmooth = bedS.x;
		const float open = min(bedS.y * WATER_BED_OPEN, WATER_BED_OPEN_MAX);
		const float dd = hSmooth - open;
		hColour = 0.5 * (hSmooth + open + sqrt(dd * dd + 0.25));
	}
	else if (!additive && !object && (parts & (WPART_DEPTH|WPART_REFRACTION))==(WPART_DEPTH|WPART_REFRACTION))
	{
		const float sDet = dpx.x * dpy.y - dpx.y * dpy.x;
		if (abs(sDet) > 1e-8)
		{
			float sum = hBed, cnt = 1.0;
			[unroll] for (uint si = 0u; si < 12u; ++si)
			{
				const float ringR = si < 6u ? 4.5 : 9.0;
				const float ang = ((float)si + (si < 6u ? 0.0 : 0.5)) * 1.04719755;
				const float2 v = float2(cos(ang), sin(ang)) * ringR;
				const float2 px = float2(v.x * dpy.y - v.y * dpy.x, dpx.x * v.y - dpx.y * v.x) / sDet;
				const float2 qf = input.position.xy + px;
				if (qf.x >= 0.0 && qf.y >= 0.0 && qf.x < g_wPixels.y && qf.y < g_wPixels.z)
				{
					const float hS = camHeight * (g_waterDepth.Load(int3(int2(qf), 0)).y / max(zSurface + dzx * px.x + dzy * px.y, 1e-3) - 1.0);
					sum += max(hS, 0.0);
					cnt += 1.0;
				}
			}
			hSmooth = sum / cnt;
			hColour = hSmooth;
		}
	}
	// Less red light returns from a long path. Keep additive, shrouded and stylised maps intact.
    if(!additive && !object && (parts & (WPART_DEPTH|WPART_REFRACTION))==(WPART_DEPTH|WPART_REFRACTION)) {
        float optical = smoothstep(.5,16.,hColour);
        float daylight = saturate(g_wSun.z*2.) * saturate(g_wSun.w);
        deep *= lerp(float3(1.,1.,1.),float3(.61,.96,1.075),optical*daylight);
        bed *= lerp(float3(1.,1.,1.),float3(.80,1.025,1.055),smoothstep(.4,6.,hSmooth)*daylight);
    }
    deep *= 1.0 - g_wShadowShade.rgb * ((1.0 - lit) * 0.6);

	const float fog = WaterFog(input);
	const float3 deepFogged = lerp(g_fogColor.rgb, deep * shroud, fog);
	float3 colour;
	if (additive)
		colour = bed + deepFogged * opacity;	// additive maps: the water only adds light
	else
		colour = lerp(bed, deepFogged, opacity);
	// Surface scattering over terrain only. Units retain the native visibility rules.
    if (kind==1u && !additive && !object && (parts & (WPART_DEPTH|WPART_REFRACTION))==(WPART_DEPTH|WPART_REFRACTION)) {
        float2 p=surfaceW.xy;
        float t=g_wParams.y;
        float macro=WaterNoise(p*.022+float2(.043,-.029)*t);
        float fine=WaterNoise(p*.071+float2(-.074,.042)*t+calmSlope);
        float patch=.72*macro+.28*fine;
        float day=saturate(g_wSun.w*g_wSun.z*2.);
        float3 lighting=lerp(float3(.23,.29,.49),float3(1.,1.,1.),day);
        float optical=hColour*(1.+.28*(patch-.5));
        float shelf=smoothstep(.1,2.6,optical);
        float deepMix=smoothstep(.68,5.6,optical);
        float3 sea=lerp(float3(.063,.47,.49),float3(.027,.205,.304),deepMix);
        sea += float3(.024,.121,.145)*(patch-.5);
        sea += float3(.014,.049,.057)*(wind-.5)*saturate(waves);
        sea *= lerp(1.,.78,smoothstep(4.,20.,hColour));
        float depthFade=saturate(.87-.25*(g_wAmbient.w-1.));
        float3 scatter=sea*lighting*shroud*(.56+.44*lit)*fog + g_fogColor.rgb*(1.-fog);
        colour=lerp(colour,scatter,depthFade*shelf);
        if ((parts & WPART_SPECULAR)!=0u) {
            // Very sparse, wind-aligned broken caps on the steep faces.
            float crest = dot(slope, float2(.87,.49));
            float froth = smoothstep(.123,.215,crest)*smoothstep(.38,.86,wind);
            colour += float3(.45,.65,.69)*froth*shroud*lit*fog*day*edge*.39;
        }
    }





    if ((parts & WPART_SPARKLES) != 0u)
		colour += sparkle * shroud * 0.5 * fog * max(max(opacity.r, opacity.g), opacity.b);

	// RemasterWaterCaustics: the sun's soft, slowly shifting patches of light on the terrain under very shallow water
	// (water_caustics.hlsli). A little light on the bed's own picture (a dark or shrouded bed gets none), almost white
	// (barely tinted by the sun), scaled by the sun's brightness and height and by the game's strength (night, rain and
	// snow dim it), gone in the sun's shadow, at the waterline, 18 units away from it (the rim of a lake only, never its
	// middle, however shallow the lake) and in deep water. The strength is 0 with the switch off: nothing below runs and the picture is unchanged.
	const float caustic = (float)(g_wMode.y >> 24) * (1.0 / 255.0);
	if (caustic > 0.0 && !object)
	{
		const float sunGive = WaterCausticSun(g_wSunColor.r, g_wSunColor.g, g_wSunColor.b, g_wSun.z, g_wSun.w);
		float amount = caustic * sunGive * lit * WaterCausticDepthFade(h, WaterCausticFadeDepth(g_wShadow.w));
		const float causticDet = dpx.x * dpy.y - dpx.y * dpy.x;
		if (amount > 0.0)
		{
			// How far is the waterline? 16 looks at the terrain's depth around this place (8 directions, 7 and 18 world units
			// away, the second ring turned by half a step); where the bed there is above the water, the crossing is taken
			// in a straight line between here and there. Places off the screen are not looked at.
			float shoreAway = 1e6;
			if (hBed >= 0.3 && abs(causticDet) > 1e-8)
			{
				[unroll] for (uint ci = 0u; ci < 16u; ++ci)
				{
					const float ringR = ci < 8u ? 7.0 : WATER_CAUSTIC_SHORE_REACH;
					const float ang = ((float)ci + (ci < 8u ? 0.0 : 0.5)) * 0.78539816;
					const float2 v = float2(cos(ang), sin(ang)) * ringR;
					const float2 px = float2(v.x * dpy.y - v.y * dpy.x, dpx.x * v.y - dpx.y * v.x) / causticDet;
					const float2 qf = input.position.xy + px;
					if (qf.x >= 0.0 && qf.y >= 0.0 && qf.x < g_wPixels.y && qf.y < g_wPixels.z)
					{
						const float hS = camHeight * (g_waterDepth.Load(int3(int2(qf), 0)).y / max(zSurface + dzx * px.x + dzy * px.y, 1e-3) - 1.0);
						if (hS <= 0.0)
							shoreAway = min(shoreAway, ringR * hBed / max(hBed - hS, 1e-3));
					}
				}
			}
			amount *= WaterCausticShoreFade(shoreAway, hBed);
		}
		if (amount > 0.0)
		{
			// where the sunbeam that lands on this bed point entered the water (towards the sun, further with depth), bent a
			// little by the ripples above it
			const float2 beam = bedW.xy + g_wSun.xy * (h / max(g_wSun.z, 0.35)) + calmSlope * (1.5 * h);
			const float4 cp = WaterCaustics(beam, g_wParams.y, footprint);
			const float sunPeak = max(max(g_wSunColor.r, g_wSunColor.g), max(g_wSunColor.b, 1e-3));
			const float3 tint = lerp(float3(1.0, 1.0, 1.0), g_wSunColor.rgb / sunPeak, 0.25);
			// a little brighter in the patches (nothing is darkened between them worth the name); seen through the water a
			// little better than the bed itself (the light also glows in the water above the bed); a small, capped amount
			// (round 2: mostly by the water's clearest colour for all three, so green water does not turn the light yellow-green)
			const float3 clear = saturate(1.0 - opacity);
			const float3 through = additive ? float3(1.0, 1.0, 1.0) : sqrt(lerp(clear, (float3)max(max(clear.r, clear.g), clear.b), 0.75));
			// (the bed's own colour, mostly greyed: sunlight on yellow sand under green water should stay close to white light)
			const float3 ground = lerp(bed, (float3)dot(bed, float3(0.299, 0.587, 0.114)), 0.8);
			// round 2: the cap is approached softly (x / (1 + x / cap)), so a bright patch keeps its soft top
			const float3 light = max(ground * (tint * cp.rgb * WATER_CAUSTIC_GAIN - cp.w * 0.3) * (amount * fog) * through, (float3)(-0.02));
			// (the cap itself follows the game's strength and the sun: at night and in the rain the most they can add is a few levels)
			colour += light / (1.0 + max(light, (float3)0.0) / max(WATER_CAUSTIC_CAP * saturate(caustic * sunGive), 1e-4));
		}
	}

	// Reflection of the sky (the map's own light colours), by the Fresnel term.
	const float3 I = normalize(surfaceW - camera);
	float4 ssrSeen = float4(0.0, 0.0, 0.0, 0.0);	// chunk 3b: for the reflection debug view
	if ((parts & WPART_REFLECTION) != 0u)
	{
		const float3 R = reflect(I, n);
		const float cosTheta = saturate(dot(-I, n));
		const float f = (0.056 + 0.944 * pow(1.0 - cosTheta, 4.05)) * g_wSunColor.w;
		const float3 light = g_wAmbient.rgb + 0.5 * g_wSunColor.rgb;
		const float3 sky = lerp(light * float3(0.85, 0.90, 1.0), light * float3(0.50, 0.66, 1.0), saturate(R.z));
		float3 reflected = lerp(g_fogColor.rgb, WaterSky(surfaceW, R, sky, g_wParams.y) * shroud, fog);
		// chunk 3: what is on screen above the water (trees, buildings, units, the far bank), the sky where nothing is found.
		// A calmer normal than the glint's keeps the reflected picture from breaking up.
		if (g_wMode.w > 0u)
		{
			const float3 Rs = reflect(I, normalize(float3(-(calmSlope * 0.278 + detailSlope * .065 + rainFx.xy * 0.5 + chop), 1.0)));
			// world -> forward view space (the transpose of the inverse view's rotation, z column already signed)
			const float3 Rv = Rs.x * g_wInvView0.xyz + Rs.y * g_wInvView1.xyz + Rs.z * g_wInvView2.xyz;
			const float4 ssr = WaterScreenReflect(surfaceV, Rv, surfaceW.z, g_wMode.w);
			// rain: a rough surface mirrors less sharply: the reflected picture gives way to the plain sky by up to 30%
			reflected = lerp(reflected, ssr.rgb, ssr.a * (1.0 - 0.3 * rain));	// the copy is already fogged and shrouded
			ssrSeen = ssr;
		}
		// Preserve a readable silhouette near hulls and piers.
        const float contact = .15 * ssrSeen.a * (1.-.5*rain) * g_wSunColor.w;
        colour = lerp(colour, reflected, saturate(f + contact) * edge);
	}

	// chunk 3: shore and contact foam where the water is shallow (the same rule around anything standing in the water), lit
	// by the sun (in its shadow, the ambient alone) and the ambient
	float foam = 0.0;
	if (foamOn)
		foam = WaterFoam(surfaceW.xy, h, g_wParams.y, footprint, shoreDist);
	foam = max(foam, shore.x);
    if(shoreZone>0. && !object  && hBed<2.0 && foamOn) {
        float2 p=surfaceW.xy;
        float wash=WaterNoise(p*.067+g_wParams.y*.091);
        float foamN=WaterNoise(p*.49+g_wParams.y*float2(.2,-.05)+wash);
        float run=.72+.235*sin(1.44*g_wParams.y+wash*3.5)+.32*wash;
        float froth=1.-smoothstep(.11,.47,abs(hBed-run)+.40*(.5-foamN));
                float coast=smoothstep(.013,.048,length(float2(dhx,dhy))/max(.0001,footprint))*smoothstep(.06,.58,h);
        // only next to land (the shore search above): a ramp between two flat terraces of the sea floor is no coast
        float lace=shoreNear*coast*max(froth*(.65+.35*foamN),(.18+.64*foamN)*(1.-smoothstep(.18,1.25,hBed-run+foamN*.43)));
        foam=lerp(foam,lace,saturate(1.-smoothstep(1.25,2.,hBed))*shoreNear)*smoothstep(.05,.58,hBed);
        shore.w=lerp(shore.w,lace,(1.-smoothstep(1.25,2.,hBed))*shoreNear)*smoothstep(.08,.75,hBed);
    }	// RemasterShoreWaves: the waves' crests and run-up are the same foam
	if (foam > 0.0)
	{
		float3 foamLight = saturate(g_wAmbient.rgb + g_wSunColor.rgb * (saturate(g_wSun.z) * g_wSun.w * lit)) * 0.85;
		// chunk 3h: foam is white: keep only a third of the light's tint (Tournament Desert's orange light made it sand-coloured)
		foamLight = lerp((float3)dot(foamLight, float3(0.299, 0.587, 0.114)), foamLight, 0.35);
		const float3 foamColour = lerp(g_fogColor.rgb, (foamLight + .26*g_wSun.w*shore.w*lit) * shroud, fog);
		// the waves' crests are a little more solid than the standing band (shore.x = 0 without them: the band's 0.4 / 0.6)
		const float crestMix = saturate(shore.x);
		colour = additive ? colour + foamColour * (foam * (0.4 + 0.17 * crestMix)) : lerp(colour, foamColour, foam * (0.68 + 0.26 * crestMix));
	}

	// RemasterWaterRainRipples: the rings' crests catch some of the sky's light and each new drop shows as a tiny pale
	// splash; white-ish like the foam (a third of the light's tint), shrouded, fogged and gone where the water is 0 deep.
	if (rain > 0.0)
	{
		float3 rainLight = saturate(g_wAmbient.rgb + 0.5 * g_wSunColor.rgb) * 0.85;
		rainLight = lerp((float3)dot(rainLight, float3(0.299, 0.587, 0.114)), rainLight, 0.35);
		// each ring is lit like a small wave: its side towards the sun a little lighter, the other a little darker
		const float2 sunSide = normalize(g_wSun.xy + float2(1e-3, 2e-3));
		const float ringShade = -dot(rainFx.xy, sunSide);
		colour += rainLight * shroud * ((rainFx.z * 0.22 + ringShade * 0.55 + rainFx.w * 0.45) * fog * edge);
	}

	// The sun's glint on the ripples.
	if ((parts & WPART_SPECULAR) != 0u && g_wSun.w > 0.0)
	{
		const float3 H = normalize(g_wSun.xyz - I);
		const float nh = saturate(dot(n, H));
		const float sunUp = saturate(g_wSun.z * 4.0);
		// rain: the sharp mirror-like spark mostly goes, the broad sheen stays (a rougher surface)
		        // Conserve a broad low-energy lobe when tiny wavelets fall below one
        // pixel. A soft shoulder rolls off highlights before the HDR bloom pass.
        const float unresolved = smoothstep(.18,1.9,footprint);
        const float width = lerp(1590.,215.,unresolved);
        const float pin = pow(nh,width) * lerp(1.35,.205,unresolved) * (1.-.72*rain);
        const float sheen = .158*pow(nh,104.) + .037*pow(nh,16.);
        const float3 glint = g_wSunColor.rgb*(pin+sheen)*sunUp;
        const float peak = max(glint.r,max(glint.g,glint.b));
        const float cap = min(g_wPixels.w, .92);
        colour += glint * (cap/(cap+peak)) * shroud * fog * edge * lit;
	}

	// chunk 3b: the debug views (-remasterDebugView waterdepth | waterreflect | waterfoam) replace the colour
	const float dbgView = g_wSpare.x;
	if (dbgView > 0.5)
	{
		float3 shown;
		if (dbgView < 1.5)
		{
			// the depth under the surface (white = 40 units), red over an object (the clamp), cyan in the soft edge
			const float g = saturate(h / 40.0);
			shown = object ? float3(1.0, 0.5 * g, 0.5 * g) : (h < 1.5 ? float3(0.0, 0.8, 0.8) * (0.4 + 0.6 * edge) : float3(g, g, g));
		}
		else if (dbgView < 2.5)
		{
			// what the screen reflection found, by its confidence; dark magenta where the sky is used
			shown = ssrSeen.rgb * ssrSeen.a + float3(0.25, 0.0, 0.25) * (1.0 - ssrSeen.a);
		}
		else
		{
			// the foam (white) inside its band (dark blue)
			const float band = g_wParams.w;
			// (RemasterShoreWaves: the waves' zone in dark green, dark red where it is not 'near a sloping shore')
			shown = (band > 0.0 && h < band) ? lerp(float3(0.0, 0.0, 0.35), float3(1.0, 1.0, 1.0), foam)
				: (hBed < shoreZone ? lerp(shoreNear > 0.0 ? float3(0.0, 0.3, 0.0) : float3(0.3, 0.0, 0.0), float3(1.0, 1.0, 1.0), foam) : float3(0.0, 0.0, 0.0));
		}
		return float4(shown, bed0.a);
	}

	// The soft edge: the bed as it was, where the water is 0 deep.
	// RemasterShoreWaves: the bed at the waterline is wet (a little darker) after each wave, and the foam sheet shows right up
	// to the waterline; both fade out over the last quarter unit of depth, so the water polygon's cut stays invisible
	const float atLine = saturate(h * 4.0);
	colour = lerp(bed0.rgb * (1.0 - 0.16 * shore.z * atLine), colour, max(edge, shore.w * atLine));
	if (kind == 2u)
		colour = lerp(bed0.rgb, colour, saturate(t3.a));	// the river's banks

	// Outside the map, water can project above the last terrain sample. With
	// clear scene depth ps_edge cannot see it, so fade to the pre-water sky
	// here. A distant bed alone is never a reason to remove in-bounds water.
	if (g_wEdge.y > 0.0 && depth.x >= g_wEdge.z)
	{
		const float2 outside = max(g_wPlay.xy - surfaceW.xy, surfaceW.xy - g_wPlay.zw);
		const float r = 1.0 - saturate(max(outside.x, outside.y) * g_wEdge.x);
		colour = lerp(colour, bed0.rgb, (1.0 - r * r * r) * g_wEdge.y);
	}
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
