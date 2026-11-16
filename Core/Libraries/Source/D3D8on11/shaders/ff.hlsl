// D3D8on11 native renderer: Direct3D 8 fixed-function pipeline on shader model 4 (milestone M4, docs\DX11_DESIGN.md 5.3).
// One vertex and one pixel "ubershader", compiled at build time with fxc (CMakeLists.txt). The D3D8 state is passed
// in constant buffers and selected with uniform branches, so no run-time shader compiler is needed.
// The formulas follow the Direct3D 8/9 documentation (fixed-function vertex processing, lighting and texture
// blending); no code is taken from d3d8to11 or W3DNext.
//
// The constant buffer layouts must match d3d8on11_draw.cpp (FFVSConstants / FFPSConstants).

struct FFLight
{
	float4 diffuse;
	float4 specular;
	float4 ambient;
	float4 position;	// view space; w = D3DLIGHTTYPE
	float4 direction;	// view space, normalised; w = range
	float4 atten;	// attenuation 0, 1, 2, falloff
	float4 spot;	// cos(theta / 2), cos(phi / 2)
};

// g_vsFlags.x
#define VSF_RHW 1u
#define VSF_LIGHTING 2u
#define VSF_NORMALIZE 4u
#define VSF_LOCALVIEWER 8u
#define VSF_SPECULAR 16u
#define VSF_COLORVERTEX 32u
#define VSF_HAS_DIFFUSE 64u
#define VSF_HAS_SPECULAR 128u

cbuffer FFVSConstants : register(b0)
{
	row_major float4x4 g_wvp;	// world * view * projection
	row_major float4x4 g_worldView;
	row_major float4x4 g_normalMatrix;	// inverse transpose of world * view (3x3 used)
	row_major float4x4 g_texMatrix[8];
	float4 g_rhwScale;	// 2 / viewport width, -2 / viewport height, viewport x, viewport y
	float4 g_pixelOffset;	// 1 / viewport width, -1 / viewport height (D3D9 pixel centres), min z, 1 / (max z - min z)
	float4 g_matDiffuse;
	float4 g_matAmbient;
	float4 g_matSpecular;
	float4 g_matEmissive;
	float4 g_globalAmbient;
	float4 g_matPower;	// x: specular power
	uint4 g_vsFlags;	// x: VSF_*, y: material sources (2 bits each: diffuse, ambient, specular, emissive), z: light count
	uint4 g_texCoord[8];	// per stage: x: vertex texture coordinate set, y: texgen (0 passthru, 1 normal, 2 position, 3 reflection), z: transform on
	uint4 g_texDims[2];	// components (1..4) of each vertex texture coordinate set, 0 when the set is not in the vertex
	FFLight g_lights[10];	// D3DCAPS8.MaxActiveLights of the oracle device
	float4 g_fogParams;	// fog start, end, density, 1 / (end - start)
	uint4 g_fogVS;	// x: vertex fog formula (0: none, the factor is the specular alpha; 1 EXP, 2 EXP2, 3 LINEAR), y: range fog
};

struct VSInput
{
	float4 position : POSITION;
	float4 normal : NORMAL;	// float4 (w unused) avoids an fxc internal error with a float3 input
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
};

struct PSInput
{
	float4 position : SV_Position;
	float4 diffuse : COLOR0;
	float4 specular : COLOR1;
	nointerpolation float4 diffuseFlat : COLOR2;	// D3DSHADE_FLAT: the first vertex, as in D3D8
	nointerpolation float4 specularFlat : COLOR3;
	float4 fog : FOGCOORD;	// x: vertex fog factor (1 = no fog), y: eye depth (clip w, or 1 / rhw) for pixel fog
	float4 tc[8] : TEXCOORD0;
};

// D3DFOGMODE: 1 EXP, 2 EXP2, 3 LINEAR (Direct3D 8 fog formulas). params: start, end, density, 1 / (end - start).
float FogFactor(uint mode, float d, float4 params)
{
	if (mode == 1u)
		return exp(-d * params.z);
	if (mode == 2u)
	{
		const float x = d * params.z;
		return exp(-x * x);
	}
	return (params.y - d) * params.w;
}

float4 MaterialColor(uint source, float4 material, float4 vertexDiffuse, float4 vertexSpecular)
{
	// D3DMCS_COLOR1 / COLOR2 only when COLORVERTEX is on and the vertex has that colour.
	if ((g_vsFlags.x & VSF_COLORVERTEX) != 0)
	{
		if (source == 1u && (g_vsFlags.x & VSF_HAS_DIFFUSE) != 0)
			return vertexDiffuse;
		if (source == 2u && (g_vsFlags.x & VSF_HAS_SPECULAR) != 0)
			return vertexSpecular;
	}
	return material;
}

float4 ExpandTexCoord(float4 raw, uint dims)
{
	// D3D appends 1 after the last component of a vertex texture coordinate (2D: u, v, 1, 0) before the
	// texture transform, so a 2D translation lives in the third row of the matrix.
	if (dims == 1u)
		return float4(raw.x, 1.0, 0.0, 0.0);
	if (dims == 2u)
		return float4(raw.xy, 1.0, 0.0);
	if (dims == 3u)
		return float4(raw.xyz, 1.0);
	if (dims == 4u)
		return raw;
	return float4(0.0, 0.0, 0.0, 0.0);
}

PSInput vs_main(VSInput input)
{
	PSInput o;
	const uint flags = g_vsFlags.x;
	float3 viewPos = float3(0.0, 0.0, 0.0);
	float3 viewNormal = float3(0.0, 0.0, 0.0);
	float eyeDepth = 1.0;

	if ((flags & VSF_RHW) != 0)
	{
		// Pre-transformed vertex: screen x, y; z is the depth; w holds 1 / w. The extra half pixel turns the
		// D3D9 pixel centres (integers) into D3D11 ones (integers + 0.5).
		const float rhw = input.position.w;
		const float w = rhw != 0.0 ? 1.0 / rhw : 1.0;
		float4 p;
		p.x = (input.position.x - g_rhwScale.z) * g_rhwScale.x - 1.0 + g_pixelOffset.x;
		p.y = (input.position.y - g_rhwScale.w) * g_rhwScale.y + 1.0 + g_pixelOffset.y;
		p.z = (input.position.z - g_pixelOffset.z) * g_pixelOffset.w;
		p.w = 1.0;
		o.position = p * w;
		eyeDepth = w;
	}
	else
	{
		const float4 pos = float4(input.position.xyz, 1.0);
		o.position = mul(pos, g_wvp);
		eyeDepth = o.position.w;
		o.position.xy += g_pixelOffset.xy * o.position.w;
		viewPos = mul(pos, g_worldView).xyz;
		viewNormal = mul(input.normal.xyz, (float3x3)g_normalMatrix);
		if ((flags & VSF_NORMALIZE) != 0 && dot(viewNormal, viewNormal) > 0.0)
			viewNormal = normalize(viewNormal);
	}

	const float4 vertexDiffuse = (flags & VSF_HAS_DIFFUSE) != 0 ? input.diffuse : float4(1.0, 1.0, 1.0, 1.0);
	// D3D8 defaults (measured in the M6 self-test): diffuse white, specular (0, 0, 0, 1)
	const float4 vertexSpecular = (flags & VSF_HAS_SPECULAR) != 0 ? input.specular : float4(0.0, 0.0, 0.0, 1.0);
	float4 diffuse = vertexDiffuse;
	float4 specular = vertexSpecular;

	if ((flags & (VSF_LIGHTING | VSF_RHW)) == VSF_LIGHTING)
	{
		const uint sources = g_vsFlags.y;
		const float4 cd = MaterialColor(sources & 3u, g_matDiffuse, vertexDiffuse, vertexSpecular);
		const float4 ca = MaterialColor((sources >> 2) & 3u, g_matAmbient, vertexDiffuse, vertexSpecular);
		const float4 cs = MaterialColor((sources >> 4) & 3u, g_matSpecular, vertexDiffuse, vertexSpecular);
		const float4 ce = MaterialColor((sources >> 6) & 3u, g_matEmissive, vertexDiffuse, vertexSpecular);

		float3 ambientSum = float3(0.0, 0.0, 0.0);
		float3 diffuseSum = float3(0.0, 0.0, 0.0);
		float3 specularSum = float3(0.0, 0.0, 0.0);
		const float3 toEye = (flags & VSF_LOCALVIEWER) != 0 ? normalize(-viewPos) : float3(0.0, 0.0, -1.0);
		const uint count = min(g_vsFlags.z, 10u);
		for (uint i = 0; i < count; ++i)
		{
			const uint type = (uint)g_lights[i].position.w;
			float3 toLight;
			float attenuation = 1.0;
			if (type == 3u)	// D3DLIGHT_DIRECTIONAL
			{
				toLight = -g_lights[i].direction.xyz;
			}
			else
			{
				const float3 d = g_lights[i].position.xyz - viewPos;
				const float distance = length(d);
				toLight = distance > 0.0 ? d / distance : float3(0.0, 0.0, 0.0);
				if (distance > g_lights[i].direction.w)
				{
					attenuation = 0.0;
				}
				else
				{
					const float a = g_lights[i].atten.x + g_lights[i].atten.y * distance + g_lights[i].atten.z * distance * distance;
					attenuation = a > 0.0 ? 1.0 / a : 1.0;
				}
				if (type == 2u)	// D3DLIGHT_SPOT
				{
					// Measured on D3D8 (M6 self-test): the factor ((rho - cos(phi/2)) / (cos(theta/2) - cos(phi/2)))^falloff
					// is NOT clamped to 1 inside the inner cone, so the centre of a spot is brighter than the light's colour.
					const float rho = dot(-toLight, g_lights[i].direction.xyz);
					const float cosTheta = g_lights[i].spot.x;
					const float cosPhi = g_lights[i].spot.y;
					if (rho <= cosPhi)
						attenuation = 0.0;
					else
						attenuation *= pow(max((rho - cosPhi) / max(cosTheta - cosPhi, 1e-6), 0.0), g_lights[i].atten.w);
				}
			}
			ambientSum += g_lights[i].ambient.rgb * attenuation;
			const float nl = dot(viewNormal, toLight);
			if (nl > 0.0)
			{
				diffuseSum += g_lights[i].diffuse.rgb * (nl * attenuation);
				if ((flags & VSF_SPECULAR) != 0)
				{
					const float3 h = normalize(toLight + toEye);
					const float nh = dot(viewNormal, h);
					if (nh > 0.0)
						specularSum += g_lights[i].specular.rgb * (pow(abs(nh), g_matPower.x) * attenuation);
				}
			}
		}
		diffuse.rgb = saturate(ce.rgb + ca.rgb * (g_globalAmbient.rgb + ambientSum) + cd.rgb * diffuseSum);
		diffuse.a = saturate(cd.a);
		if ((flags & VSF_SPECULAR) != 0)
		{
			specular.rgb = saturate(cs.rgb * specularSum);
			specular.a = saturate(cs.a);
		}
		else
		{
			// Measured on D3D8 (M6 self-test): without SPECULARENABLE, lighting leaves the specular colour alone: the
			// vertex specular passes through, or the default (0, 0, 0, 1) when the vertex has none.
			specular = vertexSpecular;
		}
	}

	o.diffuse = diffuse;
	o.specular = specular;
	o.diffuseFlat = diffuse;
	o.specularFlat = specular;

	// Vertex fog (D3DRS_FOGVERTEXMODE) for untransformed vertices: camera-space z, or the distance with
	// D3DRS_RANGEFOGENABLE. Otherwise the factor is the specular alpha (pre-transformed vertices, D3DFOG_NONE).
	// The factor is interpolated unclamped and clamped per pixel, as the D3D8 driver does (measured in the M5 self-test).
	float fogFactor = specular.a;
	if ((flags & VSF_RHW) == 0 && g_fogVS.x != 0u)
	{
		const float d = g_fogVS.y != 0u ? length(viewPos) : viewPos.z;
		fogFactor = FogFactor(g_fogVS.x, d, g_fogParams);
	}
	o.fog = float4(fogFactor, eyeDepth, 0.0, 0.0);

	const float4 sets[8] = { input.tc0, input.tc1, input.tc2, input.tc3, input.tc4, input.tc5, input.tc6, input.tc7 };
	const uint dims[8] = { g_texDims[0].x, g_texDims[0].y, g_texDims[0].z, g_texDims[0].w, g_texDims[1].x, g_texDims[1].y, g_texDims[1].z, g_texDims[1].w };
	[unroll] for (uint s = 0; s < 8; ++s)
	{
		const uint4 t = g_texCoord[s];
		float4 c;
		if (t.y == 1u)
		{
			c = float4(viewNormal, 1.0);	// D3DTSS_TCI_CAMERASPACENORMAL
		}
		else if (t.y == 2u)
		{
			c = float4(viewPos, 1.0);	// D3DTSS_TCI_CAMERASPACEPOSITION
		}
		else if (t.y == 3u)
		{
			// D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR
			const float3 e = (flags & VSF_LOCALVIEWER) != 0 ? normalize(-viewPos) : float3(0.0, 0.0, -1.0);
			c = float4(2.0 * dot(e, viewNormal) * viewNormal - e, 1.0);
		}
		else
		{
			const uint set = min(t.x, 7u);
			c = ExpandTexCoord(sets[set], dims[set]);
		}
		if (t.z != 0u)
			c = mul(c, g_texMatrix[s]);
		o.tc[s] = c;
	}
	return o;
}

// ---------------------------------------------------------------------------------------------------
// Pixel side: the texture stage cascade (D3DTSS_COLOROP / ALPHAOP), bump mapping, alpha test, fog (M4, M5)

// g_psFlags.w
#define PSF_SPECULAR_ADD 1u
#define PSF_FLAT 2u

// g_stage[s].y: what is bound to the stage
#define STAGE_NONE 0u
#define STAGE_2D 1u
#define STAGE_CUBE 2u

cbuffer FFPSConstants : register(b0)
{
	uint4 g_colorOp[8];	// op, arg1, arg2, arg0
	uint4 g_alphaOp[8];	// op, arg1, arg2, arg0
	uint4 g_stage[8];	// x: result argument (D3DTA_CURRENT or D3DTA_TEMP), y: STAGE_*, z: projected component (0 = not projected)
	float4 g_tfactor;
	uint4 g_psFlags;	// x: active stages, y: alpha test function (0 = off), z: alpha reference (0..255), w: PSF_*
	float4 g_fogColor;
	float4 g_fogParamsPS;	// table fog start, end, density, 1 / (end - start)
	uint4 g_fogPS;	// x: 0 no fog, 1 vertex fog (interpolated factor), 2 pixel (table) fog; y: table formula; z: 1 = eye depth (w), 0 = z
	float4 g_bumpMat[8];	// D3DTSS_BUMPENVMAT00, 01, 10, 11 of each stage
	float4 g_bumpLum[8];	// x: D3DTSS_BUMPENVLSCALE, y: D3DTSS_BUMPENVLOFFSET
	float4 g_missingTexture;	// what D3DTA_TEXTURE reads on a stage without a texture
};

Texture2D<float4> g_tex0 : register(t0);
Texture2D<float4> g_tex1 : register(t1);
Texture2D<float4> g_tex2 : register(t2);
Texture2D<float4> g_tex3 : register(t3);
Texture2D<float4> g_tex4 : register(t4);
Texture2D<float4> g_tex5 : register(t5);
Texture2D<float4> g_tex6 : register(t6);
Texture2D<float4> g_tex7 : register(t7);
TextureCube<float4> g_cube0 : register(t8);
TextureCube<float4> g_cube1 : register(t9);
TextureCube<float4> g_cube2 : register(t10);
TextureCube<float4> g_cube3 : register(t11);
TextureCube<float4> g_cube4 : register(t12);
TextureCube<float4> g_cube5 : register(t13);
TextureCube<float4> g_cube6 : register(t14);
TextureCube<float4> g_cube7 : register(t15);
SamplerState g_samp0 : register(s0);
SamplerState g_samp1 : register(s1);
SamplerState g_samp2 : register(s2);
SamplerState g_samp3 : register(s3);
SamplerState g_samp4 : register(s4);
SamplerState g_samp5 : register(s5);
SamplerState g_samp6 : register(s6);
SamplerState g_samp7 : register(s7);

float4 SampleStage(uint s, float2 uv, float2 dx, float2 dy)
{
	// Explicit gradients (computed outside flow control), so sampling inside the uniform branches is exact.
	switch (s)
	{
	case 0u: return g_tex0.SampleGrad(g_samp0, uv, dx, dy);
	case 1u: return g_tex1.SampleGrad(g_samp1, uv, dx, dy);
	case 2u: return g_tex2.SampleGrad(g_samp2, uv, dx, dy);
	case 3u: return g_tex3.SampleGrad(g_samp3, uv, dx, dy);
	case 4u: return g_tex4.SampleGrad(g_samp4, uv, dx, dy);
	case 5u: return g_tex5.SampleGrad(g_samp5, uv, dx, dy);
	case 6u: return g_tex6.SampleGrad(g_samp6, uv, dx, dy);
	default: return g_tex7.SampleGrad(g_samp7, uv, dx, dy);
	}
}

float4 SampleCube(uint s, float3 uvw, float3 dx, float3 dy)
{
	switch (s)
	{
	case 0u: return g_cube0.SampleGrad(g_samp0, uvw, dx, dy);
	case 1u: return g_cube1.SampleGrad(g_samp1, uvw, dx, dy);
	case 2u: return g_cube2.SampleGrad(g_samp2, uvw, dx, dy);
	case 3u: return g_cube3.SampleGrad(g_samp3, uvw, dx, dy);
	case 4u: return g_cube4.SampleGrad(g_samp4, uvw, dx, dy);
	case 5u: return g_cube5.SampleGrad(g_samp5, uvw, dx, dy);
	case 6u: return g_cube6.SampleGrad(g_samp6, uvw, dx, dy);
	default: return g_cube7.SampleGrad(g_samp7, uvw, dx, dy);
	}
}

float4 Argument(uint arg, float4 current, float4 diffuse, float4 specular, float4 tex, float4 temp)
{
	float4 v;
	switch (arg & 0xFu)
	{
	case 0u: v = diffuse; break;	// D3DTA_DIFFUSE
	case 2u: v = tex; break;	// D3DTA_TEXTURE
	case 3u: v = g_tfactor; break;	// D3DTA_TFACTOR
	case 4u: v = specular; break;	// D3DTA_SPECULAR
	case 5u: v = temp; break;	// D3DTA_TEMP
	default: v = current; break;	// D3DTA_CURRENT
	}
	if ((arg & 0x10u) != 0)	// D3DTA_COMPLEMENT
		v = 1.0 - v;
	if ((arg & 0x20u) != 0)	// D3DTA_ALPHAREPLICATE
		v = v.aaaa;
	return v;
}

float4 Operation(uint op, float4 a1, float4 a2, float4 a0, float4 diffuse, float4 tex, float4 current)
{
	switch (op)
	{
	case 2u: return a1;	// SELECTARG1
	case 3u: return a2;	// SELECTARG2
	case 4u: return a1 * a2;	// MODULATE
	case 5u: return a1 * a2 * 2.0;	// MODULATE2X
	case 6u: return a1 * a2 * 4.0;	// MODULATE4X
	case 7u: return a1 + a2;	// ADD
	case 8u: return a1 + a2 - 0.5;	// ADDSIGNED
	case 9u: return (a1 + a2 - 0.5) * 2.0;	// ADDSIGNED2X
	case 10u: return a1 - a2;	// SUBTRACT
	case 11u: return a1 + a2 - a1 * a2;	// ADDSMOOTH
	case 12u: return lerp(a2, a1, diffuse.a);	// BLENDDIFFUSEALPHA
	case 13u: return lerp(a2, a1, tex.a);	// BLENDTEXTUREALPHA
	case 14u: return lerp(a2, a1, g_tfactor.a);	// BLENDFACTORALPHA
	case 15u: return a1 + a2 * (1.0 - tex.a);	// BLENDTEXTUREALPHAPM
	case 16u: return lerp(a2, a1, current.a);	// BLENDCURRENTALPHA
	case 18u: return float4(a1.rgb + a1.a * a2.rgb, a1.a);	// MODULATEALPHA_ADDCOLOR
	case 19u: return float4(a1.rgb * a2.rgb + a1.aaa, a1.a);	// MODULATECOLOR_ADDALPHA
	case 20u: return float4((1.0 - a1.a) * a2.rgb + a1.rgb, a1.a);	// MODULATEINVALPHA_ADDCOLOR
	case 21u: return float4((1.0 - a1.rgb) * a2.rgb + a1.aaa, a1.a);	// MODULATEINVCOLOR_ADDALPHA
	case 24u: return saturate(4.0 * dot(a1.rgb - 0.5, a2.rgb - 0.5)).xxxx;	// DOTPRODUCT3
	case 25u: return a0 + a1 * a2;	// MULTIPLYADD
	case 26u: return a0 * a1 + (1.0 - a0) * a2;	// LERP
	default: return a1;	// PREMODULATE (not in this device's TextureOpCaps): logged by the device, treated as SELECTARG1
	}
}

float4 FinishPixel(float4 current, PSInput input);

// Texture coordinates of a stage as the rasteriser delivers them to D3D8 (D3DTTFF_PROJECTED divides by the last
// transformed component).
float3 StageCoord(uint i, PSInput input)
{
	float3 c = input.tc[i].xyz;
	const uint projected = g_stage[i].z;
	if (projected != 0u)
	{
		const float q = projected == 4u ? input.tc[i].w : (projected == 3u ? input.tc[i].z : input.tc[i].y);
		c.xy = q != 0.0 ? c.xy / q : c.xy;
	}
	return c;
}

float4 ps_main(PSInput input) : SV_Target
{
	const bool flat = (g_psFlags.w & PSF_FLAT) != 0;
	const float4 diffuse = flat ? input.diffuseFlat : input.diffuse;
	const float4 specular = flat ? input.specularFlat : input.specular;

	float3 uv[8];
	float3 dx[8];
	float3 dy[8];
	[unroll] for (uint i = 0; i < 8; ++i)
	{
		const float3 c = StageCoord(i, input);
		uv[i] = c;
		dx[i] = ddx(c);
		dy[i] = ddy(c);
	}

	float4 current = diffuse;
	float4 temp = float4(0.0, 0.0, 0.0, 0.0);
	// D3DTOP_BUMPENVMAP(LUMINANCE) on stage s perturbs the coordinates of stage s + 1 (and scales its colour by the
	// luminance): u' = u + M00 du + M10 dv, v' = v + M01 du + M11 dv, L' = saturate(L * lscale + loffset).
	float2 bumpOffset = float2(0.0, 0.0);
	float bumpLuminance = 1.0;
	const uint stages = g_psFlags.x;
	[unroll] for (uint s = 0; s < 8; ++s)
	{
		[branch] if (s < stages)
		{
			const uint4 co = g_colorOp[s];
			const uint4 ao = g_alphaOp[s];
			float4 tex = g_missingTexture;
			const uint kind = g_stage[s].y;
			if (kind == STAGE_2D)
				tex = SampleStage(s, uv[s].xy + bumpOffset, dx[s].xy, dy[s].xy);
			else if (kind == STAGE_CUBE)
				tex = SampleCube(s, uv[s], dx[s], dy[s]);
			tex.rgb *= bumpLuminance;
			bumpOffset = float2(0.0, 0.0);
			bumpLuminance = 1.0;

			float4 result;
			const bool bump = co.x == 22u || co.x == 23u;
			if (bump)
			{
				// The bump stage leaves the colour unchanged; its texture holds du, dv (and the luminance in blue).
				const float4 m = g_bumpMat[s];
				bumpOffset = float2(m.x * tex.x + m.z * tex.y, m.y * tex.x + m.w * tex.y);
				if (co.x == 23u)
					bumpLuminance = saturate(tex.z * g_bumpLum[s].x + g_bumpLum[s].y);
				result = current;
			}
			else
			{
				const float4 c1 = Argument(co.y, current, diffuse, specular, tex, temp);
				const float4 c2 = Argument(co.z, current, diffuse, specular, tex, temp);
				const float4 c0 = Argument(co.w, current, diffuse, specular, tex, temp);
				result = saturate(Operation(co.x, c1, c2, c0, diffuse, tex, current));
			}
			if (co.x != 24u)	// DOTPRODUCT3 replicates its result into alpha as well
			{
				if (ao.x == 1u)	// alpha DISABLE: alpha passes through
				{
					result.a = current.a;
				}
				else
				{
					const float4 a1 = Argument(ao.y, current, diffuse, specular, tex, temp);
					const float4 a2 = Argument(ao.z, current, diffuse, specular, tex, temp);
					const float4 a0 = Argument(ao.w, current, diffuse, specular, tex, temp);
					result.a = (ao.x == 22u || ao.x == 23u) ? current.a : saturate(Operation(ao.x, a1.aaaa, a2.aaaa, a0.aaaa, diffuse, tex, current).a);
				}
			}
			if (g_stage[s].x == 5u)	// D3DTSS_RESULTARG = D3DTA_TEMP
				temp = result;
			else
				current = result;
		}
	}

	if ((g_psFlags.w & PSF_SPECULAR_ADD) != 0)
		current.rgb = saturate(current.rgb + specular.rgb);
	return FinishPixel(current, input);
}

// The output stage shared by the fixed-function pixel shader and the D3D8 pixel shader ports (legacy.hlsl):
// alpha test, then fog. D3D8 applies both to the output of ps.1.x shaders as well.
float4 FinishPixel(float4 current, PSInput input)
{
	current = saturate(current);
	const uint func = g_psFlags.y;
	if (func != 0u)
	{
		// D3D8 alpha test compares the 8-bit alpha with D3DRS_ALPHAREF
		const uint a = (uint)(saturate(current.a) * 255.0 + 0.5);
		const uint ref = g_psFlags.z;
		bool passed;
		switch (func)
		{
		case 1u: passed = false; break;	// NEVER
		case 2u: passed = a < ref; break;	// LESS
		case 3u: passed = a == ref; break;	// EQUAL
		case 4u: passed = a <= ref; break;	// LESSEQUAL
		case 5u: passed = a > ref; break;	// GREATER
		case 6u: passed = a != ref; break;	// NOTEQUAL
		case 7u: passed = a >= ref; break;	// GREATEREQUAL
		default: passed = true; break;	// ALWAYS
		}
		if (!passed)
			discard;
	}

	// Fog (D3DRS_FOGENABLE): the colour moves towards D3DRS_FOGCOLOR, alpha is unchanged. Pixel (table) fog uses the eye
	// depth (w) when the projection is a perspective one, else the depth-buffer z, as D3D8 does.
	if (g_fogPS.x != 0u)
	{
		float f = input.fog.x;
		if (g_fogPS.x == 2u)
			f = FogFactor(g_fogPS.y, g_fogPS.z != 0u ? input.fog.y : input.position.z, g_fogParamsPS);
		current.rgb = lerp(g_fogColor.rgb, current.rgb, saturate(f));
	}
	return current;
}
