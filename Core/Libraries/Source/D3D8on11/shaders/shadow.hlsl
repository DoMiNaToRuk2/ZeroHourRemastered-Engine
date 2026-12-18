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

// D3D8on11 W5/F5 chunks 2 and 3 (docs\DX11_DESIGN.md sections 0.70, 0.71): the sun shadow map.
//
// Casters: right after the game draws an opaque (or alpha-tested) mesh inside OPAQUE, the same primitives are drawn again
// depth-only into the shadow map with the light's orthographic view-projection (vs_caster for the fixed-function input
// layouts, vs_caster_trees for Trees.vso's, with the same sway). Alpha-tested casters keep only the texels that pass the
// game's alpha test (stage 0's texture).
//
// Receivers: at OPAQUE's end one full-screen triangle (per sample with MSAA) reads the scene depth, rebuilds the world
// position with the camera's inverse view-projection, looks it up in the map (2 x 2 hardware PCF) and multiplies the
// world drawn so far by 1 - shade x (1 - lit x ramp(N.L)): faces turned away from the sun are shadowed, as the classic
// volumes shadow them, apart from the terrain's (told from objects by the depth copied at the terrain pass's end).
// W5/F5 chunk 5 gates (section 0.74): the light of the OPAQUE pass's additive draws stays unshadowed (Masked); the physical
// model's N.L uses the game's own sun (g_realSun), not the length-scaled one.
// W5/F5 chunk 5 (section 0.73): the frame's dynamic point lights (DynamicLight) keep their light; the physical model's hue and
// minimum strength (Shade).

cbuffer CasterConstants : register(b6)
{
	row_major float4x4 g_worldLight;	// the draw's world x the light's view-projection
	float4 g_alpha;	// x: the alpha reference (0..1), y: D3DCMPFUNC, z: stage 0's texture coordinate set, w: unused
};

// The fixed-function input layouts (shaders/ff.hlsl VSInput, the same elements in the same order: the layouts were made
// against ff_vs's signature and the registers must match)
struct CasterInput
{
	float4 position : POSITION;
	float4 normal : NORMAL;
	float4 diffuse : COLOR0;
	float4 specular : COLOR1;
	float4 tc0 : TEXCOORD0;
	float4 tc1 : TEXCOORD1;
	float4 tc2 : TEXCOORD2;
	float4 tc3 : TEXCOORD3;
	float4 tc4 : TEXCOORD4;
	float4 tc5 : TEXCOORD5;
	float4 tc6 : TEXCOORD6;
	float4 tc7 : TEXCOORD7;
	float4 psize : PSIZE;
};

struct CasterOutput
{
	float4 position : SV_Position;
	float2 tc : TEXCOORD0;
};

CasterOutput vs_caster(CasterInput input)
{
	CasterOutput o;
	o.position = mul(float4(input.position.xyz, 1.0), g_worldLight);
	const uint set = (uint)g_alpha.z;
	float4 tc = input.tc0;
	tc = set == 1 ? input.tc1 : tc;
	tc = set == 2 ? input.tc2 : tc;
	tc = set == 3 ? input.tc3 : tc;
	tc = set == 4 ? input.tc4 : tc;
	tc = set == 5 ? input.tc5 : tc;
	tc = set == 6 ? input.tc6 : tc;
	tc = set == 7 ? input.tc7 : tc;
	o.tc = tc.xy;
	return o;
}

// Trees.vso (shaders/legacy.hlsl vs_trees): the same sway, the light instead of c4..c7
cbuffer LegacyVSConstants : register(b1)
{
	float4 vc[96];
};

struct TreeInput
{
	float4 v0 : V0;
	float4 v1 : V1;
	float4 v2 : V2;
	float4 v7 : V7;
};

CasterOutput vs_caster_trees(TreeInput input)
{
	CasterOutput o;
	float4 r2 = input.v1.wwzw;
	r2 = input.v0 - r2;
	const int a0 = (int)floor(input.v1.x + 0.5);
	const float4 r0 = vc[clamp(a0 + 8, 0, 95)];
	const float4 r1 = r2.zzzw * r0 + input.v0;
	o.position = mul(r1, g_worldLight);
	o.tc = input.v7.xy;
	return o;
}

Texture2D g_casterTexture : register(t0);
SamplerState g_casterSampler : register(s0);

bool AlphaPasses(float a)
{
	const float ref = g_alpha.x;
	const uint f = (uint)g_alpha.y;
	// D3DCMP_NEVER 1, LESS 2, EQUAL 3, LESSEQUAL 4, GREATER 5, NOTEQUAL 6, GREATEREQUAL 7, ALWAYS 8 (on 8-bit values)
	const float av = round(saturate(a) * 255.0), rv = round(ref * 255.0);
	bool ok = true;
	ok = f == 1 ? false : ok;
	ok = f == 2 ? av < rv : ok;
	ok = f == 3 ? av == rv : ok;
	ok = f == 4 ? av <= rv : ok;
	ok = f == 5 ? av > rv : ok;
	ok = f == 6 ? av != rv : ok;
	ok = f == 7 ? av >= rv : ok;
	return ok;
}

void ps_caster_alpha(CasterOutput input)
{
	if (!AlphaPasses(g_casterTexture.Sample(g_casterSampler, input.tc).a))
		discard;
}

// ---------------------------------------------------------------------------------------------------
// The receivers (W5/F5 chunk 3: soft and stable; docs\DX11_DESIGN.md section 0.71)
//
// The light is the classic shadows' point sun (g_flags.z 1): the map holds its central projection onto the ground plane, so
// its texel grid is fixed in the world and every object's shadow points away from the same point as its classic volume.
// The chunk 2 fit (an orthographic box, g_flags.z 0) stays as a testing aid with the hard filter.
//
// Filters (g_flags.y): 0 soft, contact-hardening (a blocker search gives the average height of what shadows the receiver
// above it; the penumbra's radius grows with that height x the sun's cotangent, so an edge is sharp where an object meets
// the ground and soft at the end of a long shadow); 1 pcf (a fixed radius); 2 hard (chunk 2's 2 x 2 comparison). The taps lie
// on a Vogel disk turned by a hash of the receiver's map texel: fixed in the world, so nothing crawls when the camera pans
// and captures stay repeatable. Each tap's reference depth follows the receiver's plane (receiver-plane depth bias), so
// sloped receivers do not shadow themselves inside a wide kernel.
//
// MSAA: ps_apply_px_ms runs once per pixel where all samples lie on one surface (most of the screen) and writes every sample;
// ps_apply_ms runs per sample only where they do not (silhouettes). The two use the same edge test, so each pixel is
// multiplied exactly once.

cbuffer ApplyConstants : register(b0)
{
	row_major float4x4 g_invViewProj;	// the camera's NDC -> world (homogeneous)
	row_major float4x4 g_light;	// world -> light clip (x, y -1..1, z / w 0..1)
	float4 g_vp;	// the D3D8 viewport: x, y, 2 / width, 2 / height
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), zw: the half-pixel offset the vertex stage adds in NDC
	float4 g_camera;	// xyz: the camera's world position, w: 1 = the shadow debug view
	float4 g_sun;	// xyz: towards the sun (the directional fit), w: the normal offset in world units
	float4 g_shade;	// xyz: darkness x (1 - the shadow colour), w: the depth bias in world units along the light
	float4 g_flags;	// x: 1 = t3 / t4 hold the depth at the terrain pass's end, y: the filter (0 soft, 1 pcf, 2 hard), z: 1 = point sun
	float4 g_lightPos;	// xyz: the point sun
	float4 g_soft;	// x: penumbra radius per world unit of (height difference x cot elevation), y / z: the radius's minimum / maximum
	              	// in map texels, w: the pcf filter's radius in texels
	float4 g_map;	// x: the map's size, y: 1 / size, z: a texel's world size on the ground plane, w: map depth per world unit of height
	float4 g_conv;	// x: a, y: the box's top z, z: the sun's z (depth = a (top - z) / (sunZ - z)), w: unused
	float4 g_edge;	// x: the viewport depth at infinity (MinZ + proj._33 (MaxZ - MinZ)), y: the relative depth step that makes an MSAA
	              	// edge (0 = any step), zw: the map's first texel in world texels (mod 1024), so the filter's rotation follows the world
	float4 g_phys;	// W5/F5 chunk 4: xyz the terrain's shadowed / lit ratio A / (A + D sin(elevation)), w 1 = the physical model
	float4 g_ambient;	// xyz the ambient light A, w the darkness (physical model)
	float4 g_diffuse;	// xyz the sun's diffuse light D
	float4 g_tint;	// W5/F5 chunk 5: xyz 1 - the map's shadow colour (the classic darkening's hue), w its luminance
	float4 g_extra;	// W5/F5 chunk 5: x the dynamic lights' count, y the physical model's minimum darkening, z the flat ground's N.L
	float4 g_lightA[16];	// W5/F5 chunk 5, the dynamic point lights: xyz the position, w the inner range
	float4 g_lightB[16];	// xyz the diffuse light, w the outer range
	float4 g_lightC[16];	// xyz the ambient light
	float4 g_realSun;	// W5/F5 chunk 5 gates: xyz towards the game's sun without the length (the physical model's N.L), w 1 = t6 / t7 hold the
	                 	// additive draws' mask
	float4 g_look;	// look track (version 21): x the evening colour 0..1, y the cloud shadows' strength 0..1, z 1 / the clouds' size, w unused
	float4 g_cloud;	// look track: xy the clouds' drift in world units
	float4 g_terrainN;	// version 32: xy world x, y of t8's texel (0, 0), z texels per world unit, w 1 = t8 holds the terrain's smooth normals
	float4 g_terrainNSize;	// xy t8's width and height (texels)
	float4 g_terrainH;	// version 33: x the lowest height, y the heights' span, z 1 = t9 / t10 hold the heights, w the penumbra per unit of distance
	float4 g_terrainH2;	// x the penumbra's floor (world units), y the longest reach, z t10's cell (texels), w the taps
	float4 g_terrainH3;	// x the receiver's height bias, y the mips' lod bias, zw t10's width and height
};

Texture2D<float> g_shadowMap : register(t0);
Texture2DMS<float> g_sceneDepthMS : register(t1);
Texture2D<float> g_sceneDepth : register(t2);
Texture2DMS<float> g_terrainDepthMS : register(t3);
Texture2D<float> g_terrainDepth : register(t4);
SamplerComparisonState g_shadowCmp : register(s0);
SamplerState g_shadowPoint : register(s1);
Texture2D<float> g_shadowMinMap : register(t5);	// the smallest depth of each kMinTile x kMinTile texel tile of the map
Texture2DMS<float4> g_maskMS : register(t6);	// W5/F5 chunk 5 gates: the light the OPAQUE pass's additive draws added (RGB)
Texture2D<float4> g_mask : register(t7);
Texture2D<float4> g_terrainNormal : register(t8);	// version 32: the height map's smooth vertex normals (RemasterTerrainNormals)
SamplerState g_terrainSampler : register(s2);	// bilinear, clamped
Texture2D<float> g_terrainHeight : register(t9);	// version 33: the heights (0..1 over g_terrainH.xy) with mips of the highest heights
Texture2D<float> g_terrainHeightMax : register(t10);	// the highest height of each g_terrainH2.z cell and its neighbours

static const uint kMinTile = 16;

/// The tile minimum (W5/F5 chunk 3, speed) in two steps of 4 x 4 (the map, then the result of the first step, bound as
/// t0): one pixel per 4 x 4 texels of t0, 4 Gathers
float ps_shadow_min(float4 position : SV_Position) : SV_Target
{
	float w = 0.0, h = 0.0;
	g_shadowMap.GetDimensions(w, h);
	const float2 base = floor(position.xy) * 4.0, inv = float2(1.0 / w, 1.0 / h);
	// at the corner between texels (x, y) and (x + 1, y + 1) Gather returns exactly those four
	const float4 a = g_shadowMap.GatherRed(g_shadowPoint, (base + float2(1.0, 1.0)) * inv);
	const float4 b = g_shadowMap.GatherRed(g_shadowPoint, (base + float2(3.0, 1.0)) * inv);
	const float4 c = g_shadowMap.GatherRed(g_shadowPoint, (base + float2(1.0, 3.0)) * inv);
	const float4 d = g_shadowMap.GatherRed(g_shadowPoint, (base + float2(3.0, 3.0)) * inv);
	const float4 m = min(min(a, b), min(c, d));
	return min(min(m.x, m.y), min(m.z, m.w));
}

/// True when no map texel within rTexels of uv (as Gather and the bilinear compare read them) lies below refMax: every tap
/// of the filter then finds the receiver lit, so the filter's result is exactly 1
bool NothingBelow(float2 uv, float rTexels, float refMax)
{
	const float2 t = uv * g_map.x;
	const int last = (int)(g_map.x / kMinTile + 0.5) - 1;
	const int2 lo = clamp((int2)floor((t - rTexels) / kMinTile), 0, last);
	const int2 hi = clamp((int2)floor((t + rTexels) / kMinTile), 0, last);
	[loop]
	for (int y = lo.y; y <= hi.y; ++y)
	{
		[loop]
		for (int x = lo.x; x <= hi.x; ++x)
		{
			if (g_shadowMinMap.Load(int3(x, y, 0)) < refMax)
				return false;
		}
	}
	return true;
}

float4 vs_full(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 WorldOf(float2 pixel, float d)
{
	const float2 ndc = float2((pixel.x - g_vp.x) * g_vp.z - 1.0, 1.0 - (pixel.y - g_vp.y) * g_vp.w) - g_depthMap.zw;
	const float z = (d - g_depthMap.x) * g_depthMap.y;
	const float4 w = mul(float4(ndc, z, 1.0), g_invViewProj);
	return w.xyz / w.w;
}

/// world -> (map u, map v, map depth)
float3 MapOf(float3 world)
{
	const float4 l = mul(float4(world, 1.0), g_light);
	const float3 c = l.xyz / l.w;
	return float3(c.xy * float2(0.5, -0.5) + 0.5, c.z);
}

float3 TowardsSun(float3 world)
{
	return g_flags.z > 0.5 ? normalize(g_lightPos.xyz - world) : g_sun.xyz;
}

static const uint kSearchTaps = 16;
static const uint kSoftTaps = 24;
static const uint kPcfTaps = 16;

/// The i-th of n points of a Vogel (golden angle) disk, turned by rot (cos, sin); power 0.5 = even density, 1.5 = denser
/// near the centre (the blocker search: small casters near the receiver are found first)
float2 Vogel(uint i, uint n, float2 rot, float power)
{
	const float r = pow((i + 0.5) / n, power);
	const float a = i * 2.39996323;
	const float2 v = float2(cos(a), sin(a)) * r;
	return float2(v.x * rot.x - v.y * rot.y, v.x * rot.y + v.y * rot.x);
}

/// The lit fraction (1 lit .. 0 shadowed) of a receiver at world with the normal n
float ShadowLit(float3 world, float3 n)
{
	const float3 toSun = TowardsSun(world);
	const float3 q = world + n * g_sun.w + toSun * g_shade.w;	// normal offset and depth bias (towards the sun)
	const float3 m = MapOf(q);
	if (!(all(m.xy > 0.0) && all(m.xy < 1.0) && m.z < 1.0))
		return 1.0;
	const uint filter = (uint)(g_flags.y + 0.5);
	if (filter == 2)
		return g_shadowMap.SampleCmpLevelZero(g_shadowCmp, m.xy, m.z);

	// The receiver's plane in map space: depth per map uv (clamped where the plane is nearly edge-on to the sun)
	float3 t1 = abs(n.z) < 0.9 ? cross(n, float3(0.0, 0.0, 1.0)) : cross(n, float3(1.0, 0.0, 0.0));
	t1 = normalize(t1);
	const float3 t2 = cross(n, t1);
	const float3 m1 = MapOf(q + t1 * g_map.z) - m, m2 = MapOf(q + t2 * g_map.z) - m;
	const float det = m1.x * m2.y - m2.x * m1.y;
	float2 grad = abs(det) > 1e-14 ? float2(m2.y * m1.z - m1.y * m2.z, m1.x * m2.z - m2.x * m1.z) / det : float2(0.0, 0.0);
	const float gradMax = 2.0 * g_map.w * g_map.z * g_map.x;	// at most 2 units of height per unit on the ground plane
	const float gl = length(grad);
	grad = gl > gradMax ? grad * (gradMax / gl) : grad;

	// A fixed rotation per world texel of the ground-plane grid: the pattern stays put in the world when the box moves
	const float2 texel = fmod(floor(m.xy * g_map.x) + g_edge.zw, 1024.0);
	const float angle = 6.2831853 * frac(52.9829189 * frac(dot(texel, float2(0.06711056, 0.00583715))));
	const float2 rot = float2(cos(angle), sin(angle));

	float radius = g_soft.w;
	if (filter == 0)
	{
		const float cotE = g_flags.z > 0.5 ? length(g_lightPos.xy - q.xy) / max(g_lightPos.z - q.z, 1.0) : length(g_sun.xy) / max(g_sun.z, 1e-3);
		const float search = clamp(g_soft.x * max(g_conv.y - q.z, 0.0) * cotE / g_map.z, g_soft.y, g_soft.z);
		// the taps reach search texels (plus Gather's second texel); their references at most |grad| x that far above m.z
		if (NothingBelow(m.xy, search + 1.0, m.z + length(grad) * (search + 1.0) * g_map.y))
			return 1.0;
		float sum = 0.0, count = 0.0;
		[loop]
		for (uint i = 0; i < kSearchTaps; ++i)
		{
			const float2 o = Vogel(i, kSearchTaps, rot, 1.5) * search;
			const float4 d4 = g_shadowMap.GatherRed(g_shadowPoint, m.xy + o * g_map.y);
			const float ref = m.z + dot(grad, o * g_map.y);
			const float4 b = (d4 < ref && d4 < 1.0) ? 1.0 : 0.0;	// the cleared map (1) never blocks
			sum += dot(b, d4);
			count += dot(b, 1.0);
		}
		if (count < 0.5)
			return 1.0;	// nothing above this receiver: lit
		const float db = sum / count;
		float heightAbove = 0.0;
		if (g_flags.z > 0.5)
		{
			const float zb = (g_conv.x * g_conv.y - db * g_conv.z) / (g_conv.x - db);	// the blockers' average height
			heightAbove = max(zb - q.z, 0.0);
		}
		else
		{
			heightAbove = max(m.z - db, 0.0) / max(g_map.w, 1e-9);
		}
		radius = clamp(g_soft.x * heightAbove * cotE / g_map.z, g_soft.y, g_soft.z);
	}
	else if (NothingBelow(m.xy, radius + 1.0, m.z + length(grad) * (radius + 1.0) * g_map.y))
		return 1.0;

	const uint taps = filter == 0 ? kSoftTaps : kPcfTaps;
	float lit = 0.0;
	[loop]
	for (uint k = 0; k < taps; ++k)
	{
		const float2 o = Vogel(k, taps, rot, 0.5) * radius;
		lit += g_shadowMap.SampleCmpLevelZero(g_shadowCmp, m.xy + o * g_map.y, min(m.z + dot(grad, o * g_map.y), 0.99999));
	}
	return lit / taps;
}

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

/// Version 32: the terrain's smooth normal at a world position, bilinear between the height map's vertex normals (the slope the
/// classic terrain lighting uses). The depth buffer's slope is one plane per triangle: its jumps showed as stair-step lines, square
/// patches and hard triangles wherever the shadow faded on faces turned from the sun.
float3 TerrainNormal(float2 xy)
{
	const float2 t = (xy - g_terrainN.xy) * g_terrainN.z + 0.5;	// texel (i, j)'s centre is vertex (i, j)
	const float3 n = g_terrainNormal.SampleLevel(g_terrainSampler, t / g_terrainNSize.xy, 0.0).xyz;
	const float len = length(n);
	return len > 1e-4 ? n / len : float3(0.0, 0.0, 1.0);
}

/// Version 33: the terrain's height at a world position (bilinear at lod 0; the mips of the highest heights further along a ray, so no ridge falls between two taps)
float TerrainHeight(float2 xy, float lod)
{
	const float2 t = (xy - g_terrainN.xy) * g_terrainN.z + 0.5;
	return g_terrainHeight.SampleLevel(g_terrainSampler, t / g_terrainNSize.xy, lod) * g_terrainH.y + g_terrainH.x;
}

/// The highest the terrain can be around xy: bilinear between the t10 cells round it (each holds its own and its neighbours' highest
/// height, so every value blended here is at least the highest height of the 2 x 2 cells round xy: at least 4 height texels each
/// way). Bilinear, not one cell's value: the march's reach below follows it smoothly, so it never jumps at a cell's edge (a jump
/// moved every tap and showed the cells as faint squares and straight lines on flat ground).
float TerrainCellMax(float2 xy)
{
	const float2 t = (xy - g_terrainN.xy) * g_terrainN.z;
	return g_terrainHeightMax.SampleLevel(g_terrainSampler, t / (g_terrainH2.z * g_terrainH3.zw), 0.0) * g_terrainH.y + g_terrainH.x;
}

/// Version 33: the share of the sun that the terrain lets through to world (1 lit .. 0 shadowed), marched along the ray to the sun
/// over the smooth height field. The penumbra widens with the distance to what blocks the ray, so a hill's shadow is sharp where
/// it starts and soft at its far end, and its outline follows the smooth heights instead of the height map's triangles. A terrain
/// receiver starts at the height field's own height, so the ray never meets the surface it starts on.
float TerrainLit(float3 world, bool terrain)
{
	if (g_terrainH.z < 0.5)
		return 1.0;
	const float3 toSun = TowardsSun(world);
	const float hl = length(toSun.xy);
	if (hl < 1e-4)
		return 1.0;
	const float2 dir = toSun.xy / hl;
	const float tanE = toSun.z / hl;
	// An object's lowest pixels can sit below the smooth heights (the drawn triangles differ from them on rough ground); they start
	// at the heights, as the ground around them does, so the base of a unit or building never turns dark on its own
	const float ground = TerrainHeight(world.xy, 0.0);
	const float z0 = (terrain ? ground : max(world.z, ground)) + g_terrainH3.x;
	// the highest terrain along the longest reach, every 8 height texels (each bilinear value covers at least 4 texels each way)
	const float longest = g_terrainH2.y;
	const float stepXY = 8.0 / max(g_terrainN.z, 1e-6);
	const int samples = min((int)ceil(longest / stepXY), 64);
	float top = TerrainCellMax(world.xy);
	[loop] for (int k = 1; k <= samples; ++k)
		top = max(top, TerrainCellMax(world.xy + dir * min(k * stepXY, longest)));
	const float reach = min(longest, (top - z0) / max(tanE, 1e-3));
	if (!(reach > 0.0))
		return 1.0;
	const uint taps = (uint)(g_terrainH2.w + 0.5);
	const float invTaps = 1.0 / taps;
	const float power = g_terrainN.w - 1.0;
	float s = 1.0, tPrev = 0.0;
	[loop]
	for (uint i = 1; i <= taps; ++i)
	{
		const float f = i * invTaps;
		const float t = reach * pow(f, power);
		const float step = t - tPrev;
		tPrev = t;
		const float lod = max(log2(max(step * g_terrainN.z, 1e-3)) + g_terrainH3.y, 0.0);
		const float h = TerrainHeight(world.xy + dir * t, lod);
		// The floor softens the height field's kinks; it grows in over the first 32 units from the receiver's height bias, so the
		// ground right next to a slope is not dimmed and a plane the sun reaches is never shadowed by its own first taps (with a
		// larger start the first taps, closer the shorter the reach, dimmed flat ground by up to 10 %, in squares of the height
		// map's cells where its slope changed)
		const float st = (z0 + t * tanE - h) / (g_terrainH.w * t + lerp(max(g_terrainH3.x, 0.05), g_terrainH2.x, saturate(t * (1.0 / 32.0))));
		// the last quarter of the longest reach lets its blockers go gradually: a far hill's shadow fades out instead of ending
		// in a line at the reach
		s = min(s, lerp(st, max(st, 1.0), saturate((t - 0.75 * longest) / (0.25 * longest))));
		if (s <= -1.0)
			break;
	}
	// nothing more than a few units above the receiver within reach: the march grows in with the reach, so its result meets the
	// early exit's 1 above without a step (the step drew the outline of where the highest terrain passed the receiver's height)
	return lerp(1.0, smoothstep(-1.0, 1.0, s), saturate(reach * (1.0 / 16.0)));
}

/// W5/F5 chunk 5: the light the frame's dynamic point lights (fires, explosions) add at world with the normal n, as the terrain's
/// dynamic lighting adds it (HeightMapRenderObjClass::doTheDynamicLight: full within the inner range, fading to nothing at the
/// outer one; diffuse x N.L plus ambient)
float3 DynamicLight(float3 world, float3 n)
{
	float3 sum = float3(0.0, 0.0, 0.0);
	const uint count = (uint)(g_extra.x + 0.5);
	[loop]
	for (uint i = 0; i < count; ++i)
	{
		const float3 v = g_lightA[i].xyz - world;
		const float dist = length(v);
		const float inner = g_lightA[i].w, outer = g_lightB[i].w;
		if (dist >= outer)
			continue;
		const float f = saturate(1.0 - (dist - inner) / max(outer - inner, 1e-3));
		const float ndl = dist > 1e-3 ? saturate(dot(v / dist, n)) : 1.0;
		sum += f * (g_lightB[i].xyz * ndl + g_lightC[i].xyz);
	}
	return sum;
}

/// W5/F5 chunk 5: a multiplier of luminance L in the hue of the map's classic shadow colour C (as the classic volumes tint): 1 at
/// L = 1, C itself at L = lum(C), and C's channel ratios (no stronger colour) below that; grey where C is (nearly) white
float3 Tinted(float L)
{
	const float3 c = 1.0 - g_tint.xyz;
	const float cl = 1.0 - g_tint.w;	// lum(C)
	if (g_tint.w < 0.02 || cl < 0.02)
		return float3(L, L, L);
	const float w = saturate((1.0 - L) / g_tint.w);
	return saturate(L * lerp(float3(1.0, 1.0, 1.0), c / cl, w));
}

// ---------------------------------------------------------------------------------------------------
// Look track (version 21). Our own code.
// CloudLight: the share of the sun's light that the moving clouds let through at a world position: four octaves of value noise
// over the ground plane (world x, y, drifting with g_cloud.xy), soft-edged cover above a threshold, scaled by the strength. Fixed
// in the world (no crawl when the camera pans); the clouds move only with the renderer's clock (never the game's logic).
// EveningTint: the low evening sun's colour, a multiplier between a cool, darker shade (where the sun does not reach) and a golden
// light (where it does), by the share of the sun the pixel gets; 1 at strength 0.

float CloudHash(float2 p)
{
	p = frac(p * float2(0.1031, 0.1030));
	p += dot(p, p.yx + 33.33);
	return frac((p.x + p.y) * p.x);
}

float CloudNoise(float2 p)
{
	const float2 i = floor(p);
	const float2 f = frac(p);
	const float2 u = f * f * (3.0 - 2.0 * f);
	const float a = CloudHash(i), b = CloudHash(i + float2(1.0, 0.0));
	const float c = CloudHash(i + float2(0.0, 1.0)), d = CloudHash(i + float2(1.0, 1.0));
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float CloudLight(float3 world)
{
	if (!(g_look.y > 0.0))
		return 1.0;
	float2 p = (world.xy + g_cloud.xy) * g_look.z;
	float n = 0.0, amp = 0.5;
	[unroll] for (int o = 0; o < 4; ++o)
	{
		n += amp * CloudNoise(p);
		p = float2(p.x * 1.6 - p.y * 1.2, p.x * 1.2 + p.y * 1.6) + 17.0;	// rotate and scale by 2 per octave
		amp *= 0.5;
	}
	const float cover = smoothstep(0.48, 0.68, n / 0.9375);
	return 1.0 - g_look.y * cover;
}

float3 EveningTint(float sunAmount)
{
	const float e = g_look.x;
	if (!(e > 0.0))
		return float3(1.0, 1.0, 1.0);
	const float3 warm = float3(1.04, 0.90, 0.70);
	const float3 cool = float3(0.74, 0.80, 0.96);
	return lerp(float3(1.0, 1.0, 1.0), lerp(cool, warm, saturate(sunAmount)), e);
}

/// F4 chunk 3: sunLit is the share of the sun's light that reaches the pixel (the shadow map's visibility, 1 where nothing is in
/// the way), for the ambient occlusion's ambient model; Shade below drops it (the shadows-only shaders are unchanged)
float4 ShadeL(float3 world, float3 dx, float3 dy, float d, bool terrain, out float sunLit)
{
	sunLit = 1.0;
	if (d >= 1.0)
		return float4(1.0, 1.0, 1.0, 1.0);	// no geometry (the far plane)
	float3 n = cross(dy, dx);
	const float len = length(n);
	n = len > 1e-12 ? n / len : float3(0.0, 0.0, 1.0);
	n = dot(n, g_camera.xyz - world) < 0.0 ? -n : n;
	// version 32: terrain pixels take the height map's smooth slope (for the fade below, the normal offset and the receiver plane)
	const bool smooth = terrain && g_terrainN.w > 0.5;
	n = smooth ? TerrainNormal(world.xy) : n;
	const float ndl = dot(n, TowardsSun(world));
	// Faces turned away from the sun are in shadow, as inside the classic volumes; the terrain's are left to its own smooth
	// lighting (its faces would show as hard triangles)
	const float ramp = saturate(ndl * 5.0);
	float mapLit = (terrain || ramp > 0.0) ? ShadowLit(world, n) : 0.0;
	[branch] if (mapLit > 0.0)
		mapLit *= TerrainLit(world, smooth);	// version 33: the march is skipped where the shadow map already shadows fully
	const float cloud = CloudLight(world);	// look track: the clouds' shadow
	const float lit = mapLit * cloud;
	sunLit = lit;
	// version 32: on the smooth terrain the map's shadow fades out on slopes turned from the shadow's sun (the terrain shadowing
	// itself at a grazing angle), the clouds' does not; how much light either takes is the sun's share of the slope's light below
	const float litT = lerp(1.0, mapLit, ramp) * cloud;
	const float s = smooth ? 1.0 - litT : (terrain ? (1.0 - lit) * ramp : 1.0 - lit * ramp);
	// W5/F5 chunk 5: the light of the frame's dynamic point lights (a fire, an explosion) is not the sun's: the shadow takes away
	// only the sun's share of the pixel's light (the flat ground's lighting A + D sin(elevation) against that plus the lights')
	const float3 dyn = g_extra.x > 0.5 ? DynamicLight(world, n) : float3(0.0, 0.0, 0.0);
	const float3 ground = g_ambient.xyz + g_diffuse.xyz * g_extra.z;
	const float sunShare = g_extra.x > 0.5 ? dot(ground, kLuma) / max(dot(ground + dyn, kLuma), 1e-4) : 1.0;
	if (g_camera.w > 0.5)
	{
		const float g = 1.0 - s * sunShare * 0.6;	// the debug view: the shadow's amount (chunk 5: less where dynamic lights shine)
		return float4(g, g, g, 1.0);
	}
	if (g_phys.w > 0.5)
	{
		// W5/F5 chunk 4, the physical model: a shadowed pixel keeps the light the sun does not add, (A + P + D lit N.L) / (A + P + D N.L)
		// (P: the dynamic lights). Chunk 5: as one luminance in the hue of the map's classic shadow colour (a per-channel ratio
		// tinted the shade green or grey where the map's art has it lavender), at least g_extra.y darker on a dim map (scaled by the
		// sun's share), and on the faces of objects turned away from the sun the classic volumes' darkening, as the original game
		// shadows them (the shadow side of a building keeps its look); lit faces are never changed. The terrain uses the flat
		// ground's ratio (its faces would show as facets).
		const float minDark = g_extra.y * sunShare;
		float L;
		if (smooth)
		{
			// version 32: the light the game's own sun adds to this slope (D N.L, as the classic terrain lighting adds it) is what the
			// shadow takes away: on flat ground exactly the flat ratio below, on slopes turned from the sun nothing more than the
			// classic lighting already took (no double darkening)
			const float l = saturate(dot(n, g_realSun.xyz));
			const float fullL = dot(g_ambient.xyz + dyn + g_diffuse.xyz * l, kLuma);
			const float kept = fullL > 1e-4 ? dot(g_ambient.xyz + dyn + g_diffuse.xyz * (litT * l), kLuma) / fullL : 1.0;
			L = 1.0 - max(1.0 - kept, minDark * (1.0 - litT) * saturate(l * 5.0));
		}
		else if (terrain)
		{
			const float full = dot(ground + dyn, kLuma);
			const float dark = max(1.0 - dot(g_ambient.xyz + dyn, kLuma) / max(full, 1e-4), minDark);
			L = 1.0 - s * dark;
		}
		else
		{
			// chunk 5 gates: the light the sun adds from the game's own sun (the length moves the shadow, not the light); a pixel with
			// no light at all keeps its own (no ratio)
			const float l = saturate(dot(n, g_realSun.xyz));
			const float fullL = dot(g_ambient.xyz + dyn + g_diffuse.xyz * l, kLuma);
			const float kept = fullL > 1e-4 ? dot(g_ambient.xyz + dyn + g_diffuse.xyz * (lit * l), kLuma) / fullL : 1.0;
			const float front = max(1.0 - kept, minDark * (1.0 - lit));
			const float back = max(g_tint.w * sunShare, minDark);	// the classic darkening (darkness 1; the strength is applied below)
			L = 1.0 - lerp(back, front, saturate(ndl * 10.0));
		}
		return float4(saturate(1.0 - g_ambient.w * (1.0 - Tinted(L))) * EveningTint(1.0 - s), 1.0);
	}
	return float4((1.0 - s * sunShare * g_shade.xyz) * EveningTint(1.0 - s), 1.0);
}

float4 Shade(float3 world, float3 dx, float3 dy, float d, bool terrain)
{
	float sunLit;
	return ShadeL(world, dx, dy, d, terrain, sunLit);
}

// The surface's slope from the neighbours on the side whose depth is closer to this pixel's, so a pixel on a silhouette
// takes its normal from its own surface and not from the step to what lies behind it (no dark or light outlines).
float3 Pick(float3 world, float d, float3 wa, float da, float3 wb, float db)
{
	return abs(da - d) < abs(db - d) ? world - wa : wb - world;
}

/// W5/F5 chunk 5 gates: the share m of the pixel's light that the OPAQUE pass's additive draws added (a glow, a burning decal) is
/// not the sun's: it stays unshadowed. lerp(shade, 1, m) keeps a little less than the exact (base shade + add) / (base + add)
/// wherever base + add <= 1, so it never brightens a pixel past its unshadowed value.
float MaskValue(float4 v)
{
	return saturate(max(v.r, max(v.g, v.b)));
}

float4 Masked(float4 shade, float m)
{
	return float4(lerp(shade.rgb, float3(1.0, 1.0, 1.0), m), shade.a);
}

float4 ps_apply(float4 position : SV_Position) : SV_Target
{
	const int2 px = int2(position.xy);
	const float d = g_sceneDepth.Load(int3(px, 0));
	const float dl = g_sceneDepth.Load(int3(px - int2(1, 0), 0)), dr = g_sceneDepth.Load(int3(px + int2(1, 0), 0));
	const float du = g_sceneDepth.Load(int3(px - int2(0, 1), 0)), dd = g_sceneDepth.Load(int3(px + int2(0, 1), 0));
	const float3 world = WorldOf(position.xy, d);
	const float3 dx = Pick(world, d, WorldOf(position.xy - float2(1.0, 0.0), dl), dl, WorldOf(position.xy + float2(1.0, 0.0), dr), dr);
	const float3 dy = Pick(world, d, WorldOf(position.xy - float2(0.0, 1.0), du), du, WorldOf(position.xy + float2(0.0, 1.0), dd), dd);
	const bool terrain = g_flags.x > 0.5 && g_terrainDepth.Load(int3(px, 0)) == d;
	const float m = g_realSun.w > 0.5 ? MaskValue(g_mask.Load(int3(px, 0))) : 0.0;
	return Masked(Shade(world, dx, dy, d, terrain), m);
}

/// Sample s of pixel px, at the sample's own position
float4 ShadeSampleL(int2 px, uint s, out float sunLit)
{
	const float2 pos = float2(px) + 0.5 + g_sceneDepthMS.GetSamplePosition(s);
	const float d = g_sceneDepthMS.Load(px, s);
	const float dl = g_sceneDepthMS.Load(px - int2(1, 0), s), dr = g_sceneDepthMS.Load(px + int2(1, 0), s);
	const float du = g_sceneDepthMS.Load(px - int2(0, 1), s), dd = g_sceneDepthMS.Load(px + int2(0, 1), s);
	const float3 world = WorldOf(pos, d);
	const float3 dx = Pick(world, d, WorldOf(pos - float2(1.0, 0.0), dl), dl, WorldOf(pos + float2(1.0, 0.0), dr), dr);
	const float3 dy = Pick(world, d, WorldOf(pos - float2(0.0, 1.0), du), du, WorldOf(pos + float2(0.0, 1.0), dd), dd);
	const bool terrain = g_flags.x > 0.5 && g_terrainDepthMS.Load(px, s) == d;
	return ShadeL(world, dx, dy, d, terrain, sunLit);
}

float4 ShadeSample(int2 px, uint s)
{
	float sunLit;
	return ShadeSampleL(px, s, sunLit);
}

/// The samples of px lie on more than one surface: their depths differ by more than the relative step g_edge.y (measured
/// against the distance to the depth at infinity, which is proportional to 1 / view distance)
bool IsEdge(int2 px)
{
	uint w, h, count;
	g_sceneDepthMS.GetDimensions(w, h, count);
	float lo = 1.0, hi = 0.0;
	for (uint s = 0; s < count; ++s)
	{
		const float d = g_sceneDepthMS.Load(px, s);
		lo = min(lo, d);
		hi = max(hi, d);
	}
	return hi - lo > g_edge.y * max(g_edge.x - lo, 1e-7);
}

float4 ps_apply_px_ms(float4 position : SV_Position) : SV_Target
{
	const int2 px = int2(position.xy);
	if (IsEdge(px))
		discard;
	float m = 0.0;
	if (g_realSun.w > 0.5)
	{
		uint w, h, count;
		g_maskMS.GetDimensions(w, h, count);
		for (uint s = 0; s < count; ++s)
			m += MaskValue(g_maskMS.Load(px, s));
		m /= (float)max(count, 1u);
	}
	return Masked(ShadeSample(px, 0), m);
}

float4 ps_apply_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	const int2 px = int2(position.xy);
	if (!IsEdge(px))
		discard;
	const float m = g_realSun.w > 0.5 ? MaskValue(g_maskMS.Load(px, sampleIndex)) : 0.0;
	return Masked(ShadeSample(px, sampleIndex), m);
}

// RemasterShadowQuality = Low (weak PCs): ps_apply_px_ms for every pixel, edges included (sample 0's surface); the per-sample
// pass is skipped. Shadow edges along object outlines are slightly rougher; most of a weak GPU's shadow cost is gone.
float4 ps_apply_px_ms_all(float4 position : SV_Position) : SV_Target
{
	const int2 px = int2(position.xy);
	float m = 0.0;
	if (g_realSun.w > 0.5)
	{
		uint w, h, count;
		g_maskMS.GetDimensions(w, h, count);
		for (uint s = 0; s < count; ++s)
			m += MaskValue(g_maskMS.Load(px, s));
		m /= (float)max(count, 1u);
	}
	return Masked(ShadeSample(px, 0), m);
}

// ---------------------------------------------------------------------------------------------------
// F4 chunk 3: the receivers' pass while the ambient occlusion is armed with its ambient model. The same multiply into the world
// (SV_Target0, the same blend) and the sun's visibility into the occlusion's R8 "lit" target (SV_Target1, written, not blended),
// so the occlusion takes away only the light the sun does not add where the sun really reaches. Used only while the occlusion is
// armed: with it off the entry points above run, unchanged.

struct LitOut
{
	float4 colour : SV_Target0;
	float lit : SV_Target1;
};

LitOut ps_apply_lit(float4 position : SV_Position)
{
	const int2 px = int2(position.xy);
	const float d = g_sceneDepth.Load(int3(px, 0));
	const float dl = g_sceneDepth.Load(int3(px - int2(1, 0), 0)), dr = g_sceneDepth.Load(int3(px + int2(1, 0), 0));
	const float du = g_sceneDepth.Load(int3(px - int2(0, 1), 0)), dd = g_sceneDepth.Load(int3(px + int2(0, 1), 0));
	const float3 world = WorldOf(position.xy, d);
	const float3 dx = Pick(world, d, WorldOf(position.xy - float2(1.0, 0.0), dl), dl, WorldOf(position.xy + float2(1.0, 0.0), dr), dr);
	const float3 dy = Pick(world, d, WorldOf(position.xy - float2(0.0, 1.0), du), du, WorldOf(position.xy + float2(0.0, 1.0), dd), dd);
	const bool terrain = g_flags.x > 0.5 && g_terrainDepth.Load(int3(px, 0)) == d;
	const float m = g_realSun.w > 0.5 ? MaskValue(g_mask.Load(int3(px, 0))) : 0.0;
	LitOut o;
	o.colour = Masked(ShadeL(world, dx, dy, d, terrain, o.lit), m);
	return o;
}

LitOut ps_apply_px_ms_lit(float4 position : SV_Position)
{
	const int2 px = int2(position.xy);
	if (IsEdge(px))
		discard;
	float m = 0.0;
	if (g_realSun.w > 0.5)
	{
		uint w, h, count;
		g_maskMS.GetDimensions(w, h, count);
		for (uint s = 0; s < count; ++s)
			m += MaskValue(g_maskMS.Load(px, s));
		m /= (float)max(count, 1u);
	}
	LitOut o;
	o.colour = Masked(ShadeSampleL(px, 0, o.lit), m);
	return o;
}

LitOut ps_apply_ms_lit(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex)
{
	const int2 px = int2(position.xy);
	if (!IsEdge(px))
		discard;
	const float m = g_realSun.w > 0.5 ? MaskValue(g_maskMS.Load(px, sampleIndex)) : 0.0;
	LitOut o;
	o.colour = Masked(ShadeSampleL(px, sampleIndex, o.lit), m);
	return o;
}

/// RemasterShadowQuality = Low: ps_apply_px_ms_lit for every pixel (see ps_apply_px_ms_all)
LitOut ps_apply_px_ms_all_lit(float4 position : SV_Position)
{
	const int2 px = int2(position.xy);
	float m = 0.0;
	if (g_realSun.w > 0.5)
	{
		uint w, h, count;
		g_maskMS.GetDimensions(w, h, count);
		for (uint s = 0; s < count; ++s)
			m += MaskValue(g_maskMS.Load(px, s));
		m /= (float)max(count, 1u);
	}
	LitOut o;
	o.colour = Masked(ShadeSampleL(px, 0, o.lit), m);
	return o;
}

