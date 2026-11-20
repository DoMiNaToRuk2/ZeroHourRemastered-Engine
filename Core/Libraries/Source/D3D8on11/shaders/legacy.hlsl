// D3D8on11 native renderer: HLSL ports of the game's D3D8 shaders (docs\DX11_DESIGN.md 5.4, milestone M8).
// Each entry point reproduces one ps.1.1 / vs.1.1 program instruction by instruction. The programs are identified by the
// FNV-1a 64 hash of their token stream (d3d8on11_legacy.cpp); the source of each is named next to it (the .nvp/.nvv
// files in GeneralsMD\Code\GameEngineDevice\Source\W3DDevice\GameClient\Shaders, or the D3DXAssembleShader strings
// in W3DWater.cpp), and the instructions are copied from the disassembly of the token stream the game creates.
//
// ps.1.1 rules used here: tN = the texture of stage N at the stage's (projected) coordinates; v0 / v1 = diffuse /
// specular; c0..c7 = SetPixelShaderConstant; registers are not clamped inside the program (this device's
// MaxPixelShaderValue is 65504); the output r0 is clamped to 0..1, then alpha test and fog apply (FinishPixel).
// lrp d, s0, s1, s2 = s0 * s1 + (1 - s0) * s2; texbem tN, tM samples stage N at its coordinates plus
// BUMPENVMAT(N) * tM.xy.

#include "ff.hlsl"

cbuffer LegacyPSConstants : register(b1)
{
	float4 c[8];
};

float4 Tex(uint s, PSInput input)
{
	const float2 uv = StageCoord(s, input).xy;
	return SampleStage(s, uv, ddx(uv), ddy(uv));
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
	const float4 m = g_bumpMat[2];
	const float2 uv = StageCoord(2, input).xy;
	const float2 uvBumped = uv + float2(m.x * t1.x + m.z * t1.y, m.y * t1.x + m.w * t1.y);
	const float4 t2 = SampleStage(2, uvBumped, ddx(uv), ddy(uv));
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
