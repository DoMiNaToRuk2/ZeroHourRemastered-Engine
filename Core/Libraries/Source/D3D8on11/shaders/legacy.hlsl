// D3D8on11 native renderer: HLSL ports of the game's D3D8 shaders (docs\DX11_DESIGN.md 5.4, milestone M8).
// Each entry point reproduces one ps.1.1 / vs.1.1 program instruction by instruction. The programs are identified by the
// FNV-1a 64 hash of their token stream (d3d8on11_legacy.cpp); the source of each is named next to it (the .nvp/.nvv
// files in GeneralsMD\Code\GameEngineDevice\Source\W3DDevice\GameClient\Shaders, or the D3DXAssembleShader strings
// in W3DWater.cpp), and the instructions are copied from the disassembly of the token stream the game creates.
//
// ps.1.1 rules used here: tN = the texture of stage N at the stage's (projected) coordinates; v0 / v1 = diffuse /
// specular; c0..c7 = SetPixelShaderConstant (clamped as measured on D3D8 when they are uploaded, M8 / G21, see
// UploadLegacyConstants); registers are not clamped inside the program (this device's MaxPixelShaderValue is 65504);
// the output r0.a is clamped and alpha-tested, then r0.rgb gets fog and only then is clamped to 0..1 (FinishPixel, M8).
// lrp d, s0, s1, s2 = s0 * s1 + (1 - s0) * s2; texbem tN, tM samples stage N at its coordinates plus
// BUMPENVMAT(N) * tM.xy.

#include "ff.hlsl"

cbuffer LegacyPSConstants : register(b1)
{
	float4 c[8];
};

// M8: what a ps.1.x texture instruction reads from a stage without a texture: white, (1, 1, 1, 1), measured on D3D8 in the
// self-test (shader_*_unbound cases; the fixed-function stages end the cascade there instead, G16). D3D11 would read
// (0, 0, 0, 0) from the empty slot.
static const float4 UNBOUND_STAGE = float4(1.0, 1.0, 1.0, 1.0);

float4 SampleOrUnbound(uint s, float2 uv, float2 dx, float2 dy)
{
	float4 r = UNBOUND_STAGE;
	[branch] if (g_stage[s].y != STAGE_NONE)
		r = SampleStage(s, uv, dx, dy);
	return r;
}

float4 Tex(uint s, PSInput input)
{
	const float2 uv = StageCoord(s, input).xy;
	return SampleOrUnbound(s, uv, ddx(uv), ddy(uv));
}

// texbem tN, tM: stage N at its coordinates plus BUMPENVMAT(N) * tM.xy (the gradients are those of the unperturbed
// coordinates, as the fixed-function BUMPENVMAP path does)
float4 TexBem(uint s, float4 bump, PSInput input)
{
	const float4 m = g_bumpMat[s];
	const float2 uv = StageCoord(s, input).xy;
	const float2 uvBumped = uv + float2(m.x * bump.x + m.z * bump.y, m.y * bump.x + m.w * bump.y);
	return SampleOrUnbound(s, uvBumped, ddx(uv), ddy(uv));
}

float4 V0(PSInput input)
{
	// PSF_SPRITE (M7): diffuseFlat holds the point sprite's square, and a point has one colour anyway
	return (g_psFlags.w & (PSF_FLAT | PSF_SPRITE)) == PSF_FLAT ? input.diffuseFlat : input.diffuse;
}

// 917FA22BD1875279 terrain.pso: tex t0 | tex t1 | lrp r0, v0.a, t1, t0 | mul r0, r0, v0
float4 ps_terrain(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input);
	float4 r0 = v0.a * t1 + (1.0 - v0.a) * t0;
	r0 = r0 * v0;
	return FinishPixel(r0, input);
}

// FC4B1CC02AE4C67A terrainnoise.pso: ... | mul r0, r0, t2
float4 ps_terrainnoise(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input);
	float4 r0 = v0.a * t1 + (1.0 - v0.a) * t0;
	r0 = r0 * v0;
	r0 = r0 * t2;
	return FinishPixel(r0, input);
}

// 8486A35F8E380A89 terrainnoise2.pso: ... | mul r0, r0, t2 | mul r0, r0, t3
float4 ps_terrainnoise2(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input), t3 = Tex(3, input);
	float4 r0 = v0.a * t1 + (1.0 - v0.a) * t0;
	r0 = r0 * v0;
	r0 = r0 * t2;
	r0 = r0 * t3;
	return FinishPixel(r0, input);
}

// F7 chunk 3 (normal maps on the terrain, docs\plans\F7-normalmaps.md): twins of the three terrain ports above (and in 3b of
// roadnoise2.pso for the roads and 3-way blend tiles) for the base
// terrain draws of an armed TERRAIN pass (vs_main_nm in front of them, shader model 5). The game bakes the terrain's lighting into
// v0.rgb on the CPU (ambient + sum of sat(N.L) x diffuse over its global lights), so the twin adds, for each of those lights,
// diffuse x (sat(Np.L) - sat(Ng.L)) to v0.rgb and then runs the port's own instructions unchanged. Ng is the triangle's normal
// (from the derivatives of the view-space position), Np the same with the detail of the blended tile colour: its luminance as a
// height field, differenced in screen space one atlas texel or more apart and turned into a normal by the surface gradient
// (no tangent frame, so flipped and rotated tiles and the blend tile need nothing). With the flat source (or no lights) the
// delta is skipped and the pixel is the port's. Ports above unchanged: their bytecode stays the same.
// blend is a literal at every call site, so the road port (blend false) compiles without the t1 samples.
float NmTerrainHeight(float2 uv0, float2 uv1, float2 dx0, float2 dy0, float2 dx1, float2 dy1, float a, bool blend)
{
	const float4 c0 = SampleOrUnbound(0, uv0, dx0, dy0);
	if (!blend)
		return dot(c0.rgb, float3(0.299, 0.587, 0.114));
	const float4 c1 = SampleOrUnbound(1, uv1, dx1, dy1);
	return dot(a * c1.rgb + (1.0 - a) * c0.rgb, float3(0.299, 0.587, 0.114));
}

// v0 with the terrain lights' delta; np the detail normal (the debug view). blend: the height is lerp(t0, t1, v0.a) (the
// terrain ports), else t0 alone (the road port). texelWorld > 0: world units per atlas texel (the base terrain, from the game);
// 0: measured here from the derivatives (roads: their textures are stretched along the road).
float4 TerrainLitV0(VSOutputNM nm, bool blend, float texelWorld, out float3 np)
{
	const PSInput input = nm.ps;
	float4 v0 = V0(input);
	const float2 uv0 = StageCoord(0, input).xy, uv1 = StageCoord(1, input).xy;
	const float2 dx0 = ddx(uv0), dy0 = ddy(uv0), dx1 = ddx(uv1), dy1 = ddy(uv1);
	const float3 viewPos = nm.nmPosition.xyz;
	const float3 dp1 = ddx(viewPos), dp2 = ddy(viewPos);
	float ngLen;
	const float3 ng = NmFacetNormal(viewPos, dp1, dp2, ngLen);
	np = ng;
	[branch] if (g_nmMode.z != 0u && ngLen > 1e-30 && g_stage[0].y == STAGE_2D)
	{
		// F7 chunk 3c: the linked normal atlas (same layout as the colour atlas) at the tile's and the blend tile's coordinates,
		// each through its own cotangent frame (tiles and blend tiles may be flipped or rotated), blended like the colour
		const float3 n0 = NmCotangentPerturb(ng, dp1, dp2, dx0, dy0, NmTangentNormal(uv0, dx0, dy0));
		float3 n = n0;
		if (blend)
		{
			const float3 n1 = NmCotangentPerturb(ng, dp1, dp2, dx1, dy1, NmTangentNormal(uv1, dx1, dy1));
			const float3 m = lerp(n0, n1, v0.a);
			const float ml = dot(m, m);
			n = ml > 1e-30 ? m * rsqrt(ml) : ng;
		}
		np = n;
		v0.rgb = saturate(v0.rgb + NmTerrainLightDelta(np, ng));
	}
	else if (g_nmMode.x != 0u && ngLen > 1e-30 && g_stage[0].y == STAGE_2D)
	{
		uint w, h, levels;
		g_tex0.GetDimensions(0, w, h, levels);
		const float texels = max(length(dx0), length(dy0)) * (float)max(max(w, h), 1u);
		const float k = clamp(1.0 / max(texels, 1e-4), 1.0, 8.0);	// screen pixels per step: at least one texel
		const float tw = texelWorld > 0.0 ? texelWorld : 0.5 * (length(dp1) + length(dp2)) / max(texels, 1e-6);
		const float scale = g_nmParams.x * g_nmParams.y * tw / (2.0 * k);
		const float a = blend ? v0.a : 0.0;
		const float hx = (NmTerrainHeight(uv0 + k * dx0, uv1 + k * dx1, dx0, dy0, dx1, dy1, a, blend) - NmTerrainHeight(uv0 - k * dx0, uv1 - k * dx1, dx0, dy0, dx1, dy1, a, blend)) * scale;
		const float hy = (NmTerrainHeight(uv0 + k * dy0, uv1 + k * dy1, dx0, dy0, dx1, dy1, a, blend) - NmTerrainHeight(uv0 - k * dy0, uv1 - k * dy1, dx0, dy0, dx1, dy1, a, blend)) * scale;
		np = NmSurfaceGradient(ng, dp1, dp2, hx, hy);
		v0.rgb = saturate(v0.rgb + NmTerrainLightDelta(np, ng));
	}
	return v0;
}

float4 TerrainNM(VSOutputNM nm, const uint extraStages)
{
	const PSInput input = nm.ps;
	float3 np;
	const float4 v0 = TerrainLitV0(nm, true, g_nmTerrainParams.y, np);
	if (g_nmMode.y == 1u)
		return float4(np * 0.5 + 0.5, 1.0);	// debug view normals
	if (g_nmMode.y == 3u)
		return float4(0.0, 0.0, 0.0, 1.0);	// debug view nmspecular (chunk 5a): the terrain has no sun specular

	const float4 t0 = Tex(0, input), t1 = Tex(1, input);
	float4 r0 = v0.a * t1 + (1.0 - v0.a) * t0;
	r0 = r0 * v0;
	if (extraStages >= 1u)
	{
		const float4 t2 = Tex(2, input);
		r0 = r0 * t2;
	}
	if (extraStages >= 2u)
	{
		const float4 t3 = Tex(3, input);
		r0 = r0 * t3;
	}
	float4 o = FinishPixel(r0, input);
	if (g_nmMode.y == 2u)
		o.rgb = lerp(o.rgb, float3(0.1, 0.9, 0.1), 0.45);	// debug view nmcoverage
	return o;
}

// F7 chunk 3b: the roads' and 3-way blend tiles' port (roadnoise2.pso, with clouds and the light map): t0 * t1 * t2 * v0
float4 ps_roadnoise2_nm(VSOutputNM nm) : SV_Target
{
	const PSInput input = nm.ps;
	float3 np;
	const float4 v0 = TerrainLitV0(nm, false, 0.0, np);
	if (g_nmMode.y == 1u)
		return float4(np * 0.5 + 0.5, 1.0);
	if (g_nmMode.y == 3u)
		return float4(0.0, 0.0, 0.0, 1.0);	// debug view nmspecular
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input);
	float4 r0 = t0 * t1;
	r0 = r0 * t2;
	r0 = r0 * v0;
	float4 o = FinishPixel(r0, input);
	if (g_nmMode.y == 2u)
		o.rgb = lerp(o.rgb, float3(0.1, 0.9, 0.1), 0.45);
	return o;
}

float4 ps_terrain_nm(VSOutputNM input) : SV_Target
{
	return TerrainNM(input, 0u);
}

float4 ps_terrainnoise_nm(VSOutputNM input) : SV_Target
{
	return TerrainNM(input, 1u);
}

float4 ps_terrainnoise2_nm(VSOutputNM input) : SV_Target
{
	return TerrainNM(input, 2u);
}

// C87A4458147F757A roadnoise2.pso: tex t0 | tex t1 | tex t2 | mul r0, t0, t1 | mul r0, r0, t2 | mul r0, r0, v0
float4 ps_roadnoise2(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input);
	float4 r0 = t0 * t1;
	r0 = r0 * t2;
	r0 = r0 * v0;
	return FinishPixel(r0, input);
}

// BCCB4C19FEB86699 fterrain.pso: tex t0 | tex t1 | mul r0, t1, t0 | mul r0, r0, v0
float4 ps_fterrain(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input);
	float4 r0 = t1 * t0;
	r0 = r0 * v0;
	return FinishPixel(r0, input);
}

// DF24BBFCC57B6DCC fterrain0.pso: tex t1 | mov r0, t1 | mul r0, r0, v0
float4 ps_fterrain0(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	float4 r0 = Tex(1, input);
	r0 = r0 * v0;
	return FinishPixel(r0, input);
}

// AD3436FB9BBB8A0A fterrainnoise.pso: tex t0 | tex t1 | tex t2 | mul r0, t1, t0 | mul r0, r0, v0 | mul r0, r0, t2
float4 ps_fterrainnoise(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input);
	float4 r0 = t1 * t0;
	r0 = r0 * v0;
	r0 = r0 * t2;
	return FinishPixel(r0, input);
}

// D5970FCD1836A819 fterrainnoise2.pso: ... | mul r0, r0, t2 | mul r0, r0, t3
float4 ps_fterrainnoise2(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input), t3 = Tex(3, input);
	float4 r0 = t1 * t0;
	r0 = r0 * v0;
	r0 = r0 * t2;
	r0 = r0 * t3;
	return FinishPixel(r0, input);
}

// 6647B04FD7453096 Trees.pso: tex t0 | mov r0, v0 | mul r0, r0, t0 | mul_x2 r0.rgb, r0, c1 | mov r0.a, t0.a
float4 ps_trees(PSInput input) : SV_Target
{
	const float4 t0 = Tex(0, input);
	float4 r0 = V0(input);
	r0 = r0 * t0;
	r0.rgb = 2.0 * (r0.rgb * c[1].rgb);
	r0.a = t0.a;
	return FinishPixel(r0, input);
}

// 63222F72D4D2BDFF W3DWater.cpp (assembled at run time): tex t0..t3 | mul r0.rgb, v0, t0 | mov r0.a, t0 |
// mul r1, t1, t2 | add r1.rgb, r1, t3 | mul r1.rgb, r1, v0.a | +mul r0.a, r0, t3 | add r0.rgb, r0, r1
float4 ps_water_63222F72(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input), t3 = Tex(3, input);
	float4 r0, r1;
	r0.rgb = v0.rgb * t0.rgb;
	r0.a = t0.a;
	r1 = t1 * t2;
	r1.rgb = r1.rgb + t3.rgb;
	r1.rgb = r1.rgb * v0.a;
	r0.a = r0.a * t3.a;
	r0.rgb = r0.rgb + r1.rgb;
	return FinishPixel(r0, input);
}

// BD0296462C2BEE74 W3DWater.cpp (assembled at run time): tex t0 | tex t1 | texbem t2, t1 | mul r0, v0, t0 |
// mul r1.rgb, t2, c0 | add r0.rgb, r0, r1
float4 ps_water_BD029646(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input);
	const float4 t2 = TexBem(2, t1, input);
	float4 r0, r1;
	r0 = v0 * t0;
	r1.rgb = t2.rgb * c[0].rgb;
	r0.rgb = r0.rgb + r1.rgb;
	return FinishPixel(r0, input);
}

// DFFC98B068DE7A82 W3DWater.cpp (assembled at run time): tex t0..t3 | mul r0, v0, t0 | mad r0.rgb, t1, t2, r0 |
// mul r0.rgb, r0, t3
float4 ps_water_DFFC98B0(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input), t1 = Tex(1, input), t2 = Tex(2, input), t3 = Tex(3, input);
	float4 r0 = v0 * t0;
	r0.rgb = t1.rgb * t2.rgb + r0.rgb;
	r0.rgb = r0.rgb * t3.rgb;
	return FinishPixel(r0, input);
}

// 65083492B92C2DFF monochrome.pso (W3DShaderManager, ScreenBWFilter: the black-and-white screen filter; created only when
// the screen render texture exists, i.e. without MSAA): tex t0 | dp3 r1, t0, c0 | mul r1, r1, c1 | lrp r0, c2, r1, t0.
// dp3 writes its result to all four channels.
float4 ps_monochrome(PSInput input) : SV_Target
{
	const float4 t0 = Tex(0, input);
	float4 r1 = dot(t0.rgb, c[0].rgb).xxxx;
	r1 = r1 * c[1];
	const float4 r0 = c[2] * r1 + (1.0 - c[2]) * t0;
	return FinishPixel(r0, input);
}

// 0E701EF314493A7A wave.pso (W3DWater, WATER_TYPE_2_PVSHADER; GameData.ini has WaterType = 0, so the game never creates
// it): tex t0 | texbem t1, t0 | mul r0, t1, v0
float4 ps_wave(PSInput input) : SV_Target
{
	const float4 v0 = V0(input);
	const float4 t0 = Tex(0, input);
	const float4 t1 = TexBem(1, t0, input);
	return FinishPixel(t1 * v0, input);
}

// W3DProfilerFrameCapture swizzle shader (ps.1.4, assembled at run time; only in builds with PROFILER_ENABLED):
// texld r0, t0 | mov r1.a, r0.r | mov r2.a, r0.g | mov r3.a, r0.b | mul r0.rgb, r3.a, c0 | mad r0.rgb, r2.a, c1, r0 |
// mad r0.rgb, r1.a, c2, r0 (r0.a keeps the texture's alpha)
float4 ps_swizzle(PSInput input) : SV_Target
{
	float4 r0 = Tex(0, input);
	const float r1a = r0.r, r2a = r0.g, r3a = r0.b;
	r0.rgb = r3a * c[0].rgb;
	r0.rgb = r2a * c[1].rgb + r0.rgb;
	r0.rgb = r1a * c[2].rgb + r0.rgb;
	return FinishPixel(r0, input);
}

// ---------------------------------------------------------------------------------------------------
// Vertex shaders. Inputs are named after the D3D8 input registers (semantic V<n> = vn, built from the shader's
// D3DVSD declaration); c0..c95 = SetVertexShaderConstant. D3D8 expands a declared FLOAT2 to (x, y, 0, 1) and FLOAT3 to
// (x, y, z, 1), which the D3D11 input assembler does the same way for a float4 input.

cbuffer LegacyVSConstants : register(b1)
{
	float4 vc[96];
};

struct TreeInput
{
	float4 v0 : V0;	// position
	float4 v1 : V1;	// x: sway type (index into c8..), y: colour scale, z: z of the base of the tree
	float4 v2 : V2;	// diffuse (D3DCOLOR)
	float4 v7 : V7;	// texture coordinates
};

// ED7AAC208626763F Trees.vso: mov r2, v1.wwzw | add r2, v0, -r2 | mov a0.x, v1 | mov r0, c[a0.x + 8] |
// mad r1, r2.zzzw, r0, v0 | m4x4 oPos, r1, c4 | mov r2, v1.yyyw | mul oD0, v2, r2 | mov oT0, v7 | add r1, v0, c32 |
// mul oT1, r1, c33. The sway type is an integer, so the rounding of mov a0.x does not matter.
PSInput vs_trees(TreeInput input)
{
	PSInput o;
	float4 r2 = input.v1.wwzw;
	r2 = input.v0 - r2;
	const int a0 = (int)floor(input.v1.x + 0.5);
	const float4 r0 = vc[clamp(a0 + 8, 0, 95)];
	float4 r1 = r2.zzzw * r0 + input.v0;
	float4 pos = float4(dot(r1, vc[4]), dot(r1, vc[5]), dot(r1, vc[6]), dot(r1, vc[7]));
	const float w = pos.w;
	pos.xy += g_pixelOffset.xy * w;	// D3D9 pixel centres, as in vs_main
	o.position = pos;
	r2 = input.v1.yyyw;
	const float4 d0 = saturate(input.v2 * r2);
	o.diffuse = d0;
	o.diffuseFlat = d0;
	o.specular = float4(0.0, 0.0, 0.0, 0.0);
	o.specularFlat = o.specular;
	o.fog = float4(1.0, w, 0.0, 0.0);	// oFog is not written: no vertex fog
	r1 = input.v0 + vc[32];
	o.tc[0] = input.v7;
	o.tc[1] = r1 * vc[33];
	[unroll] for (uint i = 2; i < 8; ++i)
		o.tc[i] = float4(0.0, 0.0, 0.0, 1.0);
	return o;
}

struct WaveInput
{
	float4 v0 : V0;	// position (FLOAT3)
	float4 v1 : V1;	// diffuse (D3DCOLOR)
	float4 v2 : V2;	// bump map texture coordinates (FLOAT2)
};

// 6BCD228644A4BD8E wave.vso (W3DWater, WATER_TYPE_2_PVSHADER, never created with this game data): dp4 r0.x..w, v0, c2..c5 |
// mov oPos, r0 | rcp r1.w, r0.w | mul r1.xy, r0.xyyy, r1.w | mad oT1.xy, r1.xyyy, c6.xyyy, c6.zwww | mov oT0, v2 | mov oD0, v1.
// oT1.zw are not written (0, 1 here; only .xy are read by wave.pso's texbem).
PSInput vs_wave(WaveInput input)
{
	PSInput o;
	const float4 r0 = float4(dot(input.v0, vc[2]), dot(input.v0, vc[3]), dot(input.v0, vc[4]), dot(input.v0, vc[5]));
	float4 pos = r0;
	pos.xy += g_pixelOffset.xy * r0.w;	// D3D9 pixel centres, as in vs_main
	o.position = pos;
	const float rw = 1.0 / r0.w;
	const float2 r1 = r0.xy * rw;
	const float4 d0 = saturate(input.v1);
	o.diffuse = d0;
	o.diffuseFlat = d0;
	o.specular = float4(0.0, 0.0, 0.0, 0.0);
	o.specularFlat = o.specular;
	o.fog = float4(1.0, r0.w, 0.0, 0.0);	// oFog is not written: no vertex fog
	o.tc[0] = input.v2;
	o.tc[1] = float4(r1 * vc[6].xy + vc[6].zw, 0.0, 1.0);
	[unroll] for (uint i = 2; i < 8; ++i)
		o.tc[i] = float4(0.0, 0.0, 0.0, 1.0);
	return o;
}
