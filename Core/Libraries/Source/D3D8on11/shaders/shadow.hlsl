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

// D3D8on11 W5/F5 chunk 2 (docs\DX11_DESIGN.md section 0.70): the sun shadow map.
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
// The receivers

cbuffer ApplyConstants : register(b0)
{
	row_major float4x4 g_invViewProj;	// the camera's NDC -> world (homogeneous)
	row_major float4x4 g_light;	// world -> light clip (x, y -1..1, z 0..1)
	float4 g_vp;	// the D3D8 viewport: x, y, 2 / width, 2 / height
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), zw: the half-pixel offset the vertex stage adds in NDC
	float4 g_camera;	// xyz: the camera's world position, w: 1 = the shadow debug view
	float4 g_sun;	// xyz: towards the sun, w: the normal offset in world units
	float4 g_shade;	// xyz: darkness x (1 - the shadow colour), w: the depth bias in light clip units
	float4 g_flags;	// x: 1 = t3 / t4 hold the depth at the terrain pass's end
};

Texture2D<float> g_shadowMap : register(t0);
Texture2DMS<float> g_sceneDepthMS : register(t1);
Texture2D<float> g_sceneDepth : register(t2);
Texture2DMS<float> g_terrainDepthMS : register(t3);
Texture2D<float> g_terrainDepth : register(t4);
SamplerComparisonState g_shadowCmp : register(s0);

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

float4 Shade(float3 world, float3 dx, float3 dy, float d, bool terrain)
{
	float3 n = cross(dy, dx);
	const float len = length(n);
	n = len > 1e-12 ? n / len : float3(0.0, 0.0, 1.0);
	n = dot(n, g_camera.xyz - world) < 0.0 ? -n : n;
	const float ndl = dot(n, g_sun.xyz);
	// Faces turned away from the sun are in shadow, as inside the classic volumes; the terrain's are left to its own smooth
	// lighting (its faces would show as hard triangles)
	const float ramp = saturate(ndl * 5.0);
	const float3 p = world + n * g_sun.w;
	const float4 lc = mul(float4(p, 1.0), g_light);
	const float2 uv = lc.xy * float2(0.5, -0.5) + 0.5;
	float lit = 1.0;
	if (all(uv > 0.0) && all(uv < 1.0) && lc.z < 1.0)
		lit = g_shadowMap.SampleCmpLevelZero(g_shadowCmp, uv, lc.z - g_shade.w);
	const float s = terrain ? (1.0 - lit) * ramp : 1.0 - lit * ramp;
	if (d >= 1.0)
		return float4(1.0, 1.0, 1.0, 1.0);	// no geometry (the far plane)
	if (g_camera.w > 0.5)
	{
		const float g = 1.0 - s * 0.6;
		return float4(g, g, g, 1.0);
	}
	return float4(1.0 - s * g_shade.xyz, 1.0);
}

// The surface's slope from the neighbours on the side whose depth is closer to this pixel's, so a pixel on a silhouette
// takes its normal from its own surface and not from the step to what lies behind it (no dark or light outlines).
float3 Pick(float3 world, float d, float3 wa, float da, float3 wb, float db)
{
	return abs(da - d) < abs(db - d) ? world - wa : wb - world;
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
	return Shade(world, dx, dy, d, terrain);
}

float4 ps_apply_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	const int2 px = int2(position.xy);
	const float d = g_sceneDepthMS.Load(px, sampleIndex);	// per sample: the sample's own depth and position
	const float dl = g_sceneDepthMS.Load(px - int2(1, 0), sampleIndex), dr = g_sceneDepthMS.Load(px + int2(1, 0), sampleIndex);
	const float du = g_sceneDepthMS.Load(px - int2(0, 1), sampleIndex), dd = g_sceneDepthMS.Load(px + int2(0, 1), sampleIndex);
	const float3 world = WorldOf(position.xy, d);
	const float3 dx = Pick(world, d, WorldOf(position.xy - float2(1.0, 0.0), dl), dl, WorldOf(position.xy + float2(1.0, 0.0), dr), dr);
	const float3 dy = Pick(world, d, WorldOf(position.xy - float2(0.0, 1.0), du), du, WorldOf(position.xy + float2(0.0, 1.0), dd), dd);
	const bool terrain = g_flags.x > 0.5 && g_terrainDepthMS.Load(px, sampleIndex) == d;
	return Shade(world, dx, dy, d, terrain);
}
