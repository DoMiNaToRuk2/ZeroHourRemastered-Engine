// D3D8on11 native renderer: Direct3D 8 fixed-function pipeline on shader model 4 (milestone M4, docs\DX11_DESIGN.md 5.3).
// One vertex and one pixel "ubershader", compiled at build time with fxc (CMakeLists.txt). The D3D8 state is passed
// in constant buffers and selected with uniform branches, so no run-time shader compiler is needed.
// The formulas follow the Direct3D 8/9 documentation (fixed-function vertex processing, lighting and texture
// blending); no code is taken from d3d8to11 or W3DNext.
//
// The constant buffer layouts must match d3d8on11_draw.cpp (FFVSMatrices / FFVSConstants / FFPSConstants).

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
#define VSF_HAS_PSIZE 256u

// M10b (G17): the matrices that change with every object (D3DTS_WORLD) are a separate, small constant buffer, so a draw
// that only moved the world matrix uploads 192 bytes instead of rebuilding and uploading all of FFVSConstants.
cbuffer FFVSMatrices : register(b2)
{
	row_major float4x4 g_wvp;	// world * view * projection
	row_major float4x4 g_worldView;
	row_major float4x4 g_normalMatrix;	// inverse transpose of world * view (3x3 used)
};

cbuffer FFVSConstants : register(b0)
{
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
	// M7
	float4 g_clipPlanes[8];	// user clip planes in view space (D3D8 fixed function: given in world space); enabled ones only
	float4 g_pointParams;	// D3DRS_POINTSIZE, POINTSIZE_MIN, POINTSIZE_MAX (and D3DCAPS8.MaxPointSize), viewport height
	float4 g_pointScale;	// D3DRS_POINTSCALE_A, B, C; w: W4 the target's horizontal scale (1, or the render scale's in the scaled world)
	uint4 g_pointFlags;	// x: POINTSCALEENABLE, y: POINTSPRITEENABLE, z: clip plane mask (D3DRS_CLIPPLANEENABLE); w: W4 the vertical scale (float bits)
	uint4 g_wrap[2];	// per stage: D3DRS_WRAPn of the stage's texture coordinate set (D3DWRAPCOORD_0..3 = u, v, w, q)
};

// teamcol: the emissive alpha the game gives a team-colour material while RemasterTeamGlow is on (W3DAssetManager.cpp
// Recolor_Vertex_Material). D3D8 lighting never reads the emissive alpha and every other material leaves it 0.
#define TEAMGLOW_MATERIAL_MARK 0.625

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
	float4 psize : PSIZE;	// D3DFVF_PSIZE (x); 0 when the FVF has none
};

struct PSInput
{
	float4 position : SV_Position;
	float4 diffuse : COLOR0;
	float4 specular : COLOR1;
	nointerpolation float4 diffuseFlat : COLOR2;	// D3DSHADE_FLAT: the first vertex, as in D3D8
	nointerpolation float4 specularFlat : COLOR3;
	float4 fog : FOGCOORD;	// x: vertex fog factor (1 = no fog), y: eye depth (clip w, or 1 / rhw) for pixel fog;
	                      	// M7: z point size in pixels and w 1 for pre-transformed vertices (read by gs_point only)
	float4 tc[8] : TEXCOORD0;
};

// What the fixed-function vertex shader writes: the pixel shader's inputs, then (M7) the user clip distances. The extra
// elements follow the pixel shader's, so every pixel shader (fixed function and the legacy ports) still matches the
// vertex shader's output signature (shader model 4 allows 16 outputs: 13 + 2).
struct VSOutput
{
	PSInput ps;
	float4 clip0 : SV_ClipDistance0;	// user clip planes 0..3 (1 when disabled)
	float4 clip1 : SV_ClipDistance1;	// planes 4..7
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

// teamcol (RemasterTeamGlow): the team colour's own light g (the team colour times the glow strength) on a lit colour (0..1).
// The lit colour is first pulled towards the team colour's hue at its own brightness (by the glow strength), so a coloured
// light (the blue of a night map, the cold light of snow) no longer turns pink violet; then the glow fills the room left below
// 1 on the largest channel, so it lifts the team colour in shade and at night and never pushes it towards white. In white light
// a lit team colour is already of the team colour's hue and only the fill is added.
float3 TeamGlowApply(float3 lit, float3 g)
{
	const float gm = max(g.r, max(g.g, g.b));
	if (!(gm > 0.0))
		return lit;
	const float m = max(lit.r, max(lit.g, lit.b));
	const float3 mixed = lerp(lit, g * (m / gm), saturate(gm));
	return saturate(mixed + g * saturate(1.0 - max(mixed.r, max(mixed.g, mixed.b))));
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

VSOutput vs_main(VSInput input)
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
		// teamcol (RemasterTeamGlow): a team-colour material (the game marks its emissive alpha with TEAMGLOW_MATERIAL_MARK) keeps
		// its hue and saturation in bright light: the lit part is limited on its largest channel (not channel by channel, which
		// turned pale colours such as pink white on snow maps), then the glow is applied by TeamGlowApply. Every other material
		// is the classic sum, clamped.
		[branch] if (abs(g_matEmissive.a - TEAMGLOW_MATERIAL_MARK) < 0.001 && ((sources >> 6) & 3u) == 0u)
		{
			const float3 litPart = ca.rgb * (g_globalAmbient.rgb + ambientSum) + cd.rgb * diffuseSum;
			const float m = max(litPart.r, max(litPart.g, litPart.b));
			const float3 lit = m > 1.0 ? litPart / m : max(litPart, 0.0);
			diffuse.rgb = TeamGlowApply(lit, ce.rgb);
		}
		else
		{
			diffuse.rgb = saturate(ce.rgb + ca.rgb * (g_globalAmbient.rgb + ambientSum) + cd.rgb * diffuseSum);
		}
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

	VSOutput r;
	r.ps = o;

	// Point size (M7, measured in the self-test): D3DRS_POINTSIZE or the vertex's D3DFVF_PSIZE; with POINTSCALEENABLE and
	// untransformed vertices it is viewport height * size * sqrt(1 / (A + B d + C d^2)) with d the camera-space distance;
	// then clamped to POINTSIZE_MIN .. POINTSIZE_MAX (and D3DCAPS8.MaxPointSize). Pre-transformed points are never scaled.
	const bool rhw = (flags & VSF_RHW) != 0;
	float size = (flags & VSF_HAS_PSIZE) != 0 ? input.psize.x : g_pointParams.x;
	if (g_pointFlags.x != 0u && !rhw)
	{
		const float d = length(viewPos);
		const float q = g_pointScale.x + g_pointScale.y * d + g_pointScale.z * d * d;
		size = q > 0.0 ? g_pointParams.w * size * sqrt(1.0 / q) : g_pointParams.z;
	}
	size = clamp(size, g_pointParams.y, g_pointParams.z);
	r.ps.fog.z = size;
	r.ps.fog.w = rhw ? 1.0 : 0.0;

	// User clip planes (D3DRS_CLIPPLANEENABLE): fixed-function planes are in world space (here moved to view space);
	// D3D8 does not clip pre-transformed vertices with them, and D3DRS_CLIPPING = FALSE does not turn them off.
	float dist[8];
	const uint planes = rhw ? 0u : g_pointFlags.z;
	[unroll] for (uint p = 0; p < 8; ++p)
		dist[p] = (planes & (1u << p)) != 0 ? dot(float4(viewPos, 1.0), g_clipPlanes[p]) : 1.0;
	r.clip0 = float4(dist[0], dist[1], dist[2], dist[3]);
	r.clip1 = float4(dist[4], dist[5], dist[6], dist[7]);
	return r;
}

// ---------------------------------------------------------------------------------------------------
// Geometry shaders (M7): point sprites / point sizes, and D3DRS_WRAPn. Bound only for the draws that need them.

uint StageWrap(uint s)
{
	const uint4 w = g_wrap[s >> 2];
	const uint i = s & 3u;
	return i == 0u ? w.x : (i == 1u ? w.y : (i == 2u ? w.z : w.w));
}

// D3D8 draws a point of size s as the screen-aligned square [x - s/2, x + s/2] x [y - s/2, y + s/2] around the vertex
// (with the D3D9 pixel centres; measured: the same coverage as a quad with the top-left rule), whether point sprites
// are on or not. With D3DRS_POINTSPRITEENABLE every stage's coordinates run from (0, 0) at the top left to (1, 1) at the
// bottom right; otherwise the whole square has the vertex's values. A point is not culled by its centre: the parts
// inside the viewport are drawn.
[maxvertexcount(4)]
void gs_point(point VSOutput input[1], inout TriangleStream<VSOutput> stream)
{
	VSOutput v = input[0];
	const float size = v.ps.fog.z;
	const float4 p = v.ps.position;
	// half the size in clip space: (size / 2) pixels * (2 / viewport size) * w
	const float hx = size * 0.5 * g_rhwScale.x * p.w;
	const float hy = size * 0.5 * g_rhwScale.y * p.w;	// g_rhwScale.y is negative: +hy moves down
	// Point sprites: the pixel shader computes each stage's coordinates from its pixel position (StageCoord), as the
	// D3D8 driver does: interpolating 0..1 across the quad is not exact where a coordinate falls on a texel edge (a size
	// 5 sprite's centre pixel must sample u = 0.5 exactly). The top-left corner of the square in D3D11 pixel
	// coordinates: the centre is X + (ndc.x + 1) * W / 2, Y + (1 - ndc.y) * H / 2 (the half-pixel offset is in p).
	// W4: in the scaled world (render scale) the D3D11 viewport is s x the D3D8 one, so SV_Position is in scaled pixels; the
	// square is given in the same pixels (x, y: its top-left corner; z, w: its width and height), at s = 1 exactly the D3D8 one.
	float4 sprite = float4(0.0, 0.0, 0.0, 0.0);
	bool isSprite = false;
	if (g_pointFlags.y != 0u && p.w != 0.0)
	{
		const float cx = g_rhwScale.z + (p.x / p.w + 1.0) / g_rhwScale.x;
		const float cy = g_rhwScale.w + (p.y / p.w - 1.0) / g_rhwScale.y;
		const float2 targetScale = float2(g_pointScale.w, asfloat(g_pointFlags.w));
		sprite = float4((cx - 0.5 * size) * targetScale.x, (cy - 0.5 * size) * targetScale.y, size * targetScale.x, size * targetScale.y);
		isSprite = true;
	}
	[unroll] for (uint c = 0; c < 4; ++c)
	{
		const float sx = (c & 1u) != 0 ? 1.0 : -1.0;
		const float sy = (c & 2u) != 0 ? 1.0 : -1.0;
		VSOutput o = v;
		o.ps.position = float4(p.x + sx * hx, p.y + sy * hy, p.z, p.w);
		if (v.ps.fog.w != 0.0)
			o.ps.position.z = clamp(p.z, 0.0, p.w);	// pre-transformed points are drawn whatever their z (measured)
		if (isSprite)
			o.ps.diffuseFlat = sprite;	// PSF_SPRITE: the pixel shader reads the square from here (a point has one colour)
		stream.Append(o);
	}
}

// D3DRS_WRAPn: wrapped coordinates are interpolated the short way round a circle of circumference 1. Measured on D3D8
// (self-test wrap cases): a wrapped component of the second and third vertex that differs from the first vertex's by
// 0.5 or more is moved by exactly 1 towards it, once (0.75 -> 0.25 becomes 0.75 -> 1.25, and 1.75 -> 0.25 becomes
// 1.75 -> 1.25, not 1.75 -> 2.25).
[maxvertexcount(3)]
void gs_wrap(triangle VSOutput input[3], inout TriangleStream<VSOutput> stream)
{
	VSOutput v[3];
	v[0] = input[0];
	v[1] = input[1];
	v[2] = input[2];
	[unroll] for (uint s = 0; s < 8; ++s)
	{
		const uint w = StageWrap(s);
		if (w != 0u)
		{
			[unroll] for (uint k = 1; k < 3; ++k)
			{
				const float4 d = v[k].ps.tc[s] - v[0].ps.tc[s];
				const float4 shift = (float4)(d >= 0.5) - (float4)(d <= -0.5);
				const float4 mask = float4((w & 1u) != 0 ? 1.0 : 0.0, (w & 2u) != 0 ? 1.0 : 0.0, (w & 4u) != 0 ? 1.0 : 0.0, (w & 8u) != 0 ? 1.0 : 0.0);
				v[k].ps.tc[s] -= shift * mask;
			}
		}
	}
	stream.Append(v[0]);
	stream.Append(v[1]);
	stream.Append(v[2]);
}

// ---------------------------------------------------------------------------------------------------
// Pixel side: the texture stage cascade (D3DTSS_COLOROP / ALPHAOP), bump mapping, alpha test, fog (M4, M5)

// g_psFlags.w
#define PSF_SPECULAR_ADD 1u
#define PSF_FLAT 2u
#define PSF_A2C 8u	// small visuals track: alpha to coverage (FinishPixel)
#define PSF_TEAMGLOW 16u	// small visuals track: stage 0's team colour glow map (t27) added before fog (FinishPixel)
#define PSF_SPRITE 4u	// M7: a point list with D3DRS_POINTSPRITEENABLE; diffuseFlat holds the square (gs_point)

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
Texture2D<float4> g_teamGlow : register(t27);	// small visuals track: the team colour glow map of stage 0's texture (PSF_TEAMGLOW)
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
	// M7 point sprites (D3DRS_POINTSPRITEENABLE): every stage gets (0, 0) at the top left of the square to (1, 1) at the
	// bottom right, computed from the pixel centre like the D3D8 driver does
	if ((g_psFlags.w & PSF_SPRITE) != 0)
		return float3((input.position.xy - input.diffuseFlat.xy) / input.diffuseFlat.zw, 0.0);	// W4: zw the square's size in target pixels
	float3 c = input.tc[i].xyz;
	const uint projected = g_stage[i].z;
	if (projected != 0u)
	{
		const float q = projected == 4u ? input.tc[i].w : (projected == 3u ? input.tc[i].z : input.tc[i].y);
		c.xy = q != 0.0 ? c.xy / q : c.xy;
	}
	return c;
}

// M10b (G44): the cascade for at most maxStages stages (a literal, so the loops below unroll to that many). ps_main runs
// all 8; ps_main1 and ps_main2 are the same code for draws with at most one or two active stages (most of the game's
// draws), which then neither interpolate nor differentiate the coordinates of the stages they cannot use.
float4 PixelMain(PSInput input, const uint maxStages)
{
	const bool flat = (g_psFlags.w & (PSF_FLAT | PSF_SPRITE)) == PSF_FLAT;
	const float4 diffuse = flat ? input.diffuseFlat : input.diffuse;
	const float4 specular = flat ? input.specularFlat : input.specular;

	float3 uv[8];
	float3 dx[8];
	float3 dy[8];
	[unroll] for (uint i = 0; i < maxStages; ++i)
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
	[unroll] for (uint s = 0; s < maxStages; ++s)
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

float4 ps_main(PSInput input) : SV_Target
{
	return PixelMain(input, 8u);
}

float4 ps_main1(PSInput input) : SV_Target
{
	return PixelMain(input, 1u);
}

float4 ps_main2(PSInput input) : SV_Target
{
	return PixelMain(input, 2u);
}

// The output stage shared by the fixed-function pixel shader and the D3D8 pixel shader ports (legacy.hlsl):
// alpha test, then fog. D3D8 applies both to the output of ps.1.x shaders as well.
float4 FinishPixel(float4 current, PSInput input)
{
	// M8: D3D8 fogs a ps.1.x result before clamping it (shader_trapezoidwater_fog: an r0.rgb above 1 stays above 1 until
	// after the fog blend), so the colour is clamped at the end. The fixed-function cascade is already within 0..1.
	current.a = saturate(current.a);
	const uint func = g_psFlags.y;
	// small visuals track (alpha to coverage; the draw is GREATER or GREATEREQUAL, unblended, into a multisampled target): the
	// alpha is sharpened to one pixel of width around the reference, so the cut-out keeps its size and the coverage mask the
	// output merger makes of it steps across the edge. The alpha's slope is taken outside the branch (gradients may not sit in
	// flow control).
	const float alphaSlope = fwidth(current.a);
	// small visuals track (team colour glow): the team-colour parts give off a little light of their own, sampled like stage 0
	// (its sampler, its coordinates; the gradients are taken outside the branch)
	const float2 glowUV = input.tc[0].xy;
	const float2 glowDX = ddx(glowUV);
	const float2 glowDY = ddy(glowUV);
	// teamcol: TeamGlowApply (the plain sum, clamped channel by channel, turned pale colours such as pink white in bright light)
	[branch] if ((g_psFlags.w & PSF_TEAMGLOW) != 0u)
	{
		const float3 lit = saturate(current.rgb);
		current.rgb = TeamGlowApply(lit, g_teamGlow.SampleGrad(g_samp0, glowUV, glowDX, glowDY).rgb);
	}
	if ((g_psFlags.w & PSF_A2C) != 0u)
	{
		const float ref = ((float)g_psFlags.z + (func == 5u ? 0.5 : -0.5)) / 255.0;
		const float sharp = saturate((current.a - ref) / max(alphaSlope, 1.0 / 4096.0) + 0.5);
		if (sharp <= 0.0)
			discard;
		current.a = sharp;
	}
	else if (func != 0u)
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
	return saturate(current);
}

// F6 (soft particles, docs\DX11_DESIGN.md section 0.76): the same pixel shader for the particle draws the game marks, with the
// draw's output faded by the distance between the particle and the opaque scene behind it. The entry points above are not
// changed (their bytecode stays the same); these run the same PixelMain and FinishPixel, then scale the result so the blend
// leaves the pixel unchanged at f = 0 and gives exactly the classic result at f = 1. Constants and the depth are bound by
// d3d8on11_soft.cpp (b7, t20) only for these draws.
cbuffer FFSoftConstants : register(b7)
{
	float4 g_softParams;	// x: fade (a fraction of the size), y: shortest length, z: longest length, w: constant length (0 = size-aware)
	float4 g_softView;	// x: world units per pixel per unit of depth, 2 / sqrt(P11 P22 W H); y: the streaks' length; z: the glow floor
	uint4 g_softMode;	// x: blend kind (1 scale rgba, 2 scale alpha, 3 scale alpha, 4 lerp to 1, 5 lerp to 0.5); y: curve; z: depth rule;
	                 	// w: the draw's class (1 billboard, 2 streak, 3 volume), bit 8 the fade debug view
};

Texture2D<float2> g_softDepth : register(t20);	// x: the closest of the pixel's samples, y: the farthest (view-space depth)

float SoftFade(PSInput input)
{
	// The size before any branch or discard: a billboard quad lies at one view depth and spans texture coordinates 0..1 over
	// its size, so the world units per texture unit at this pixel are its size (rotation-invariant: the area ratio).
	const float2 uv = input.tc[0].xy;
	const float2 du = ddx(uv);
	const float2 dv = ddy(uv);
	const float det = abs(du.x * dv.y - du.y * dv.x);
	const float p = input.fog.y;
	const float2 z = g_softDepth.Load(int3(int2(input.position.xy), 0));
	const uint rule = g_softMode.z;
	const float behind = rule == 1u ? z.x : (rule == 2u ? z.y : (p <= z.x ? z.x : z.y));
	const uint cls = g_softMode.w & 0xFFu;
	float d = g_softParams.w;
	if (d <= 0.0)
	{
		const float size = det > 1e-20 ? p * g_softView.x * rsqrt(det) : g_softParams.z / max(g_softParams.x, 1e-6);
		d = cls == 2u ? g_softView.y : clamp(g_softParams.x * size, g_softParams.y, g_softParams.z);
	}
	const float x = saturate((behind - p) / d);
	const uint curve = g_softMode.y;
	if (curve == 1u)
		return x * x * (3.0 - 2.0 * x);
	if (curve == 2u)
		return x < 0.5 ? 2.0 * x * x : 1.0 - 2.0 * (1.0 - x) * (1.0 - x);
	return x;
}

// glowfix: how much of the glow floor a pixel keeps, from the shape of the opaque surface behind it. The floor is meant for
// glows on walls and models (a light on a building wall); against the ground it held a low fire at half strength right down to
// where the ground hides it, so fires were cut off by a straight line at ground level. Going up the screen, the depth of the
// ground (and of anything facing up) grows - by about cot(camera pitch) per world unit across the view - while the depth of a
// wall shrinks or stays. So: no floor where the surface behind is ground-like (the fire fades softly into the ground), the
// full floor against walls and models, a smooth blend between.
float SoftFloorShare(PSInput input)
{
	const int2 px = int2(input.position.xy);
	const int2 up = int2(px.x, max(px.y - 3, 0));
	const float z0 = g_softDepth.Load(int3(px, 0)).x;
	const float z1 = g_softDepth.Load(int3(up, 0)).x;
	const float rows = (float)(px.y - up.y);
	const float worldPerRow = max(z0 * g_softView.x, 1e-4);
	const float slope = rows > 0.5 ? (z1 - z0) / (rows * worldPerRow) : 0.0;
	// Big sprites (fire, fireballs: wider than about 10-25 world units) get no floor at all, so a fire behind a ridge or on a
	// camera-facing slope fades softly too; the small glow sprites on walls keep it.
	const float2 du = ddx(input.tc[0].xy);
	const float2 dv = ddy(input.tc[0].xy);
	const float det = abs(du.x * dv.y - du.y * dv.x);
	const float size = det > 1e-20 ? input.fog.y * g_softView.x * rsqrt(det) : 0.0;
	return (1.0 - smoothstep(0.05, 0.3, slope)) * (1.0 - smoothstep(10.0, 25.0, size));
}

float4 SoftPixel(PSInput input, const uint maxStages)
{
	const uint kind = g_softMode.x;
	// Additive draws (glows, fire, sparks) keep at least the glow floor, so a glow sprite placed on or inside a model is not
	// faded away (0 = no floor: the same as without it). glowfix: not against the ground (SoftFloorShare).
	float f = SoftFade(input);
	const float floorShare = SoftFloorShare(input);	// outside the branch (it takes screen derivatives)
	if (kind == 1u || kind == 3u)
		f = max(f, g_softView.z * floorShare);
	float4 c = PixelMain(input, maxStages);
	if ((g_softMode.w & 0x100u) != 0u)
	{
		// Debug view softfade: red where the particle is faded away, green where it is at full strength.
		const float3 m = float3(1.0 - f, f, 0.0);
		if (kind == 1u)
			return float4(m * max(c.r, max(c.g, c.b)), c.a);
		if (kind == 2u || kind == 3u)
			return float4(m, c.a);
		return float4(lerp(float3(1.0, 1.0, 1.0), m, 0.5), 1.0);
	}
	if (kind == 1u)
		return c * f;
	if (kind == 2u || kind == 3u)
		return float4(c.rgb, c.a * f);
	if (kind == 4u)
		return lerp(float4(1.0, 1.0, 1.0, 1.0), c, f);
	if (kind == 5u)
		return lerp(float4(0.5, 0.5, 0.5, 0.5), c, f);
	return c;
}

float4 ps_main_soft(PSInput input) : SV_Target
{
	return SoftPixel(input, 8u);
}

float4 ps_main_soft1(PSInput input) : SV_Target
{
	return SoftPixel(input, 1u);
}

float4 ps_main_soft2(PSInput input) : SV_Target
{
	return SoftPixel(input, 2u);
}

// fx track (lit particles, d3d8on11_fx.cpp): the soft alpha-blended particle draws (smoke, dust) of a PARTICLES pass given a frame
// by SetFxFrame. The soft entry points above are not changed (their bytecode stays the same); these run the same SoftFade and
// PixelMain, then light the colour: a normal from the slope of the sprite's alpha (a round puff), the sun and the ambient, divided
// by the light a flat camera-facing sprite gets (so the puff's middle keeps its classic colour), plus the frame's point lights;
// the alpha is thickened by the density. Bound by d3d8on11_fx.cpp (b13) only for these draws.
#define FX_MAX_LIGHTS 16
cbuffer FFFxConstants : register(b13)
{
	float4 g_fxSun;	// xyz: view space, towards the sun (unit); w: strength (0..1)
	float4 g_fxSunColor;	// rgb: the sun's diffuse; w: density (alpha x (1 + w))
	float4 g_fxAmbient;	// rgb: the ambient; w: bend
	float4 g_fxMisc;	// x: wrap, y: fire light, z: light count, w: unused
	float4 g_fxPixel;	// view x = (px * x + y) * depth, view y = (py * z + w) * depth
	float4 g_fxPad;
	float4 g_fxLightPos[FX_MAX_LIGHTS];	// xyz: view space; w: inner range
	float4 g_fxLightColor[FX_MAX_LIGHTS];	// rgb: colour; w: 1 / (outer - inner)
};

float3 FxShade(float3 n)
{
	const float wrap = g_fxMisc.x;
	const float nl = saturate((dot(n, g_fxSun.xyz) + wrap) / (1.0 + wrap));
	return g_fxAmbient.rgb + g_fxSunColor.rgb * nl;
}

// smokefix: the relative slope of the puff's overall shape per texture unit (gradient of the alpha / the alpha), from a small
// mip of the sprite (about 8 texels across) with taps a fifth of the puff to each side, so the light follows one round, soft
// shape. It used to be the pixel-to-pixel change of the full-size alpha: up close one 8-bit / BC3 alpha step between two texels
// of a 1024 texture is a slope of 4 per puff (76 degrees), so every compression step was lit as a ridge and the smoke looked
// like embossed, wrinkled leather. The narrow edge of a puff was lit as a hard bright ring in the same way; the wide taps and
// the floor under the alpha (the slope fades out where the puff is nearly clear) leave no ring.
float2 FxPuffSlope(float2 uv)
{
	if (g_stage[0].y != STAGE_2D)
		return float2(0.0, 0.0);
	uint w, h, levels;
	g_tex0.GetDimensions(0, w, h, levels);
	const float level = clamp(floor(log2(max((float)max(w, h), 1.0)) + 0.5) - 3.0, 0.0, max((float)levels - 1.0, 0.0));
	const float t = 0.1875;
	// inside the sprite: past its border a wrapped texture gives the puff's other side
	const float r = g_tex0.SampleLevel(g_samp0, float2(saturate(uv.x + t), uv.y), level).a;
	const float l = g_tex0.SampleLevel(g_samp0, float2(saturate(uv.x - t), uv.y), level).a;
	const float d = g_tex0.SampleLevel(g_samp0, float2(uv.x, saturate(uv.y + t)), level).a;
	const float u = g_tex0.SampleLevel(g_samp0, float2(uv.x, saturate(uv.y - t)), level).a;
	return float2(r - l, d - u) / (2.0 * t * max(0.25 * (r + l + d + u), 0.25));
}

float4 LitPixel(PSInput input, const uint maxStages)
{
	// Only alpha-blended soft draws without the fade debug view come here (FxDrawShader)
	const float f = SoftFade(input);
	const float2 uv = input.tc[0].xy;
	const float2 du = ddx(uv);
	const float2 dv = ddy(uv);
	const float det = abs(du.x * dv.y - du.y * dv.x);
	float4 c = PixelMain(input, maxStages);
	const float edge = length(float2(ddx(c.a), ddy(c.a)));	// for the density below, outside the branch (screen derivatives)
	// smokefix: the empty part of the sprite and what is faded away (under a quarter of an 8-bit step even at the most density)
	// needs no light; this pays for the taps of FxPuffSlope
	float4 o = float4(c.rgb, c.a * f);
	[branch] if (c.a * f * (1.0 + g_fxSunColor.w) >= 0.001)
	{
		// The slope of the alpha across the puff, per particle size (pixels per texture unit), relative to the alpha itself (the
		// vertex alpha of a fading particle scales both alike): the outward direction on the screen
		const float sizePx = det > 1e-12 ? rsqrt(det) : 0.0;
		const float2 slope = FxPuffSlope(uv);	// per texture unit
		float2 s = -float2(dot(slope, du), dot(slope, dv)) * (sizePx * g_fxAmbient.w);
		const float sl = length(s);
		if (sl > 3.0)
			s *= 3.0 / sl;
		const float3 n = normalize(float3(s.x, -s.y, -1.0));	// view space: x right, y up, the camera looks along +z
		const float3 flat = max(FxShade(float3(0.0, 0.0, -1.0)), float3(0.05, 0.05, 0.05));
		const float3 shade = lerp(float3(1.0, 1.0, 1.0), FxShade(n) / flat, g_fxSun.w);
		float3 rgb = c.rgb * shade;
		const uint count = (uint)g_fxMisc.z;
		if (count > 0u && g_fxMisc.y > 0.0)
		{
			const float depth = input.fog.y;
			const float3 p = float3((input.position.x * g_fxPixel.x + g_fxPixel.y) * depth, (input.position.y * g_fxPixel.z + g_fxPixel.w) * depth, depth);
			float3 add = float3(0.0, 0.0, 0.0);
			[loop] for (uint i = 0u; i < count; ++i)
			{
				const float d = length(g_fxLightPos[i].xyz - p);
				const float a = saturate(1.0 - (d - g_fxLightPos[i].w) * g_fxLightColor[i].w);
				add += g_fxLightColor[i].rgb * (a * a);
			}
			rgb += c.rgb * add * g_fxMisc.y;
		}
		// The density thickens puffs, not specks: a sprite under 6 pixels across gets none, from 24 pixels the full amount (small
		// debris and spark sprites turned into dark opaque blocks when thickened)
		// and not hard-edged sprites either (debris specks, often small tiles of a texture atlas, so their texture size says little):
		// where the alpha changes by more than 1/6 per pixel there is no thickening (a smoke puff changes by ~0.02 per pixel)
		const float thick = g_fxSunColor.w * saturate((sizePx - 6.0) / 18.0) * saturate(1.0 - 6.0 * edge);
		o = float4(rgb, saturate(c.a * (1.0 + thick)) * f);
	}
	return o;
}

float4 ps_main_lit(PSInput input) : SV_Target
{
	return LitPixel(input, 8u);
}

float4 ps_main_lit1(PSInput input) : SV_Target
{
	return LitPixel(input, 1u);
}

float4 ps_main_lit2(PSInput input) : SV_Target
{
	return LitPixel(input, 2u);
}

// F7 chunk 2 (normal maps on units and buildings, docs\plans\F7-normalmaps.md): a twin of the fixed-function shaders for the lit,
// textured, opaque mesh draws of an armed OPAQUE pass. The entry points above are not changed (their bytecode stays the same).
// vs_main_nm runs vs_main unchanged and adds the view-space position, the view-space normal and the material's diffuse colour
// (shader model 5: more than 16 outputs). The pixel twins run the same cascade as PixelMain with one change: the diffuse colour
// gets a lighting delta, for each light diffuse x attenuation x (sat(Np.L) - sat(Ng.L)) x the material's diffuse, where Ng is
// the smooth geometric normal and Np the normal-mapped one. With a flat normal Np is Ng and the delta is exactly 0, so the pixel
// is the classic one. The tangent frame comes from screen-space derivatives (no tangents in any vertex format). The normal is
// derived from the stage-0 texture's luminance as a height field (source "derived"), a fixed dome pattern ("bumps", orientation
// checks) or flat ("flat", the proof that the twins change nothing). Constants: b10 the vertex constants (FFVSConstants), b11 F7's; t24 the linked normal map.

struct VSOutputNM
{
	PSInput ps;
	float4 clip0 : SV_ClipDistance0;
	float4 clip1 : SV_ClipDistance1;
	float4 nmPosition : NMPOSITION;	// view space (xyz)
	float4 nmNormal : NMNORMAL;	// view space, as vs_main computes it (xyz)
	float4 nmDiffuse : NMDIFFUSE;	// the material's diffuse colour (D3DRS_DIFFUSEMATERIALSOURCE)
};

VSOutputNM vs_main_nm(VSInput input)
{
	const VSOutput c = vs_main(input);
	VSOutputNM r;
	r.ps = c.ps;
	r.clip0 = c.clip0;
	r.clip1 = c.clip1;
	const uint flags = g_vsFlags.x;
	const float4 pos = float4(input.position.xyz, 1.0);
	r.nmPosition = float4(mul(pos, g_worldView).xyz, 1.0);
	r.nmNormal = float4(mul(input.normal.xyz, (float3x3)g_normalMatrix), 0.0);
	const float4 vertexDiffuse = (flags & VSF_HAS_DIFFUSE) != 0 ? input.diffuse : float4(1.0, 1.0, 1.0, 1.0);
	const float4 vertexSpecular = (flags & VSF_HAS_SPECULAR) != 0 ? input.specular : float4(0.0, 0.0, 0.0, 1.0);
	r.nmDiffuse = MaterialColor(g_vsFlags.y & 3u, g_matDiffuse, vertexDiffuse, vertexSpecular);
	return r;
}

// The vertex constants again, for the pixel twins (the same buffer as b0 of the vertex shader, bound at b10 for these draws only;
// the layout must match FFVSConstants up to the lights).
cbuffer FFVSConstantsNM : register(b10)
{
	row_major float4x4 n_texMatrix[8];
	float4 n_rhwScale;
	float4 n_pixelOffset;
	float4 n_matDiffuse;
	float4 n_matAmbient;
	float4 n_matSpecular;
	float4 n_matEmissive;
	float4 n_globalAmbient;
	float4 n_matPower;
	uint4 n_vsFlags;
	uint4 n_texCoord[8];
	uint4 n_texDims[2];
	FFLight n_lights[10];
};

cbuffer FFNormalMapConstants : register(b11)
{
	float4 g_nmParams;	// x: strength (scales the tangent-space slope), y: the derived source's height scale, z: +1 or -1 (green flip),
	                  	// w: the sun's specular (chunk 4; 0 = none)
	uint4 g_nmMode;	// x: source (0 flat, 1 derived, 2 bumps), y: debug view (0 off, 1 normals, 2 coverage), z: the draw's linked
	               	// normal map at t24 (0 none, 1 X, Y in red, green; 2 DXT5nm: X in alpha, Y in green)
	// F7 chunk 3 (the terrain twins, legacy.hlsl): the terrain lights in view space (towards the light), their diffuse colours,
	// x: the number of lights, y: world units per texel of the terrain atlas (the base terrain's height scale is y x g_nmParams.y)
	float4 g_nmTerrainDir[3];
	float4 g_nmTerrainDiffuse[3];
	float4 g_nmTerrainParams;
};

Texture2D<float4> g_nmTex : register(t24);
Texture2D<float4> g_nmRough : register(t26);	// F7 chunk 4: red roughness, green metallic (g_nmTerrainParams.w = 1 when bound)

// An 8-bit unsigned channel as a signed component: the code 128 is exactly 0 (so a flat map gives exactly the classic pixel)
float NmSigned(float c)
{
	return clamp((c * 255.0 - 128.0) / 127.0, -1.0, 1.0);
}

float NmLuminance(float2 uv, float2 dx, float2 dy)
{
	return dot(g_tex0.SampleGrad(g_samp0, uv, dx, dy).rgb, float3(0.299, 0.587, 0.114));
}

// The tangent-space normal (x along +u, y along +v, z out of the surface); (0, 0, 1) is flat.
float3 NmTangentNormal(float2 uv, float2 dx, float2 dy)
{
	const uint source = g_nmMode.x;
	float2 slope = float2(0.0, 0.0);
	float3 linked = float3(0.0, 0.0, 0.0);
	if (g_nmMode.z != 0u)
	{
		// The linked normal map (made from our own HD texture output), sampled with stage 0's sampler at its coordinates
		const float4 c = g_nmTex.SampleGrad(g_samp0, uv, dx, dy);
		float2 n = g_nmMode.z == 2u ? float2(NmSigned(c.a), NmSigned(c.g)) : float2(NmSigned(c.r), NmSigned(c.g));
		n *= g_nmParams.x;
		n.y *= g_nmParams.z;
		linked = float3(n, max(sqrt(saturate(1.0 - dot(n, n))), 0.05));
	}
	else if (source == 1u)
	{
		// The luminance as a height field: central differences one screen pixel's footprint apart (at least one texel), so the
		// slope is filtered like the texture and does not shimmer at a distance. The slope is per unit of texture coordinate,
		// scaled to a 256-texel reference so a texture's detail looks the same whatever its size.
		uint w, h, levels;
		g_tex0.GetDimensions(0, w, h, levels);
		const float texel = 1.0 / max((float)max(w, h), 1.0);
		const float e = max(texel, max(length(dx), length(dy)));
		const float hu = NmLuminance(uv + float2(e, 0.0), dx, dy) - NmLuminance(uv - float2(e, 0.0), dx, dy);
		const float hv = NmLuminance(uv + float2(0.0, e), dx, dy) - NmLuminance(uv - float2(0.0, e), dx, dy);
		slope = -float2(hu, hv) / (2.0 * e) * (g_nmParams.y / 256.0);
	}
	else if (source == 2u)
	{
		// Bumps: 8 x 8 domes per texture (orientation checks: the lit side of each dome faces the light).
		const float2 f = frac(uv * 8.0) - 0.5;
		const float r2 = dot(f, f);
		if (r2 < 0.16)
			slope = f / max(sqrt(0.16 - r2), 0.08);
	}
	slope *= g_nmParams.x;
	slope.y *= g_nmParams.z;
	return g_nmMode.z != 0u ? linked : float3(slope, 1.0);
}

// F7 chunk 3: the terrain's helpers (also used by the terrain ports' twins in legacy.hlsl).
// The triangle's normal from the derivatives of the view-space position, turned towards the camera; len2 its squared length
// before normalising (0 where it is not defined).
float3 NmFacetNormal(float3 viewPos, float3 dp1, float3 dp2, out float len2)
{
	float3 n = cross(dp1, dp2);
	len2 = dot(n, n);
	n = len2 > 1e-30 ? n * rsqrt(len2) : float3(0.0, 0.0, -1.0);
	return dot(n, viewPos) > 0.0 ? -n : n;
}

// The normal of a height field over the surface (Mikkelsen 2010, "Bump Mapping Unparametrized Surfaces on the GPU"): hx, hy are
// the height's change (world units) per screen pixel in x and y; no tangent frame, so any texture layout works.
float3 NmSurfaceGradient(float3 ng, float3 dp1, float3 dp2, float hx, float hy)
{
	const float3 r1 = cross(dp2, ng);
	const float3 r2 = cross(ng, dp1);
	const float det = dot(dp1, r1);
	const float3 grad = (det < 0.0 ? -1.0 : 1.0) * (hx * r1 + hy * r2);
	const float3 p = abs(det) * ng - grad;
	const float l = dot(p, p);
	return l > 1e-30 ? p * rsqrt(l) : ng;
}

// A tangent-space normal t (x along +u, y along +v, z out; from NmTangentNormal) turned into view space with the cotangent frame
// of the derivatives of the position and of the texture coordinate (handedness included: mirrored and rotated layouts work).
float3 NmCotangentPerturb(float3 ng, float3 dp1, float3 dp2, float2 duvdx, float2 duvdy, float3 t)
{
	if (t.x == 0.0 && t.y == 0.0)
		return ng;
	const float3 dp2perp = cross(dp2, ng);
	const float3 dp1perp = cross(ng, dp1);
	const float3 tu = dp2perp * duvdx.x + dp1perp * duvdy.x;
	const float3 tv = dp2perp * duvdx.y + dp1perp * duvdy.y;
	const float m = max(dot(tu, tu), dot(tv, tv));
	if (m <= 1e-30)
		return ng;
	const float inv = rsqrt(m);
	return normalize(tu * (inv * t.x) + tv * (inv * t.y) + ng * t.z);
}

// The terrain lights' delta: for each, diffuse x (sat(Np.L) - sat(Ng.L)) (0 where Np = Ng)
float3 NmTerrainLightDelta(float3 np, float3 ng)
{
	float3 delta = float3(0.0, 0.0, 0.0);
	const uint count = min((uint)g_nmTerrainParams.x, 3u);
	for (uint l = 0; l < count; ++l)
	{
		const float3 L = g_nmTerrainDir[l].xyz;
		delta += g_nmTerrainDiffuse[l].rgb * (saturate(dot(np, L)) - saturate(dot(ng, L)));
	}
	return delta;
}

// The stage cascade below is a copy of PixelMain's, kept separate so the classic shaders' bytecode stays byte-identical. A fix to
// PixelMain must be copied here too; ext.normalmap.flat (the twins with a flat normal: 0 px against the classic picture) catches a drift.
float4 PixelMainNM(VSOutputNM nm, const uint maxStages)
{
	const PSInput input = nm.ps;
	const bool flat = (g_psFlags.w & (PSF_FLAT | PSF_SPRITE)) == PSF_FLAT;
	float4 diffuse = flat ? input.diffuseFlat : input.diffuse;
	const float4 specular = flat ? input.specularFlat : input.specular;

	float3 uv[8];
	float3 dx[8];
	float3 dy[8];
	[unroll] for (uint i = 0; i < maxStages; ++i)
	{
		const float3 c = StageCoord(i, input);
		uv[i] = c;
		dx[i] = ddx(c);
		dy[i] = ddy(c);
	}

	// The lighting delta (before any branch: derivatives)
	const float3 viewPos = nm.nmPosition.xyz;
	const float3 dp1 = ddx(viewPos);
	const float3 dp2 = ddy(viewPos);
	float3 np = float3(0.0, 0.0, -1.0);
	if (g_nmMode.w == 1u)
	{
		// F7 chunk 3b: terrain detail (roads, 3-way blend tiles): prelit with the terrain's baked lighting, so the delta is for the
		// terrain lights (b11) on the triangle's normal, and the detail comes from stage 0's luminance in screen space
		float ngLen;
		const float3 ngT = NmFacetNormal(viewPos, dp1, dp2, ngLen);
		np = ngT;
		[branch] if ((g_nmMode.x != 0u || g_nmMode.z != 0u) && ngLen > 1e-30 && g_stage[0].y == STAGE_2D)
		{
			uint w, h, levels;
			g_tex0.GetDimensions(0, w, h, levels);
			const float2 d0x = dx[0].xy, d0y = dy[0].xy;
			const float texels = max(length(d0x), length(d0y)) * (float)max(max(w, h), 1u);
			const float k = clamp(1.0 / max(texels, 1e-4), 1.0, 8.0);
			const float texelWorld = 0.5 * (length(dp1) + length(dp2)) / max(texels, 1e-6);	// world units per texel here
			const float scale = g_nmParams.x * g_nmParams.y * texelWorld / (2.0 * k);
			const float2 uv0 = uv[0].xy;
			const float hx = (NmLuminance(uv0 + k * d0x, d0x, d0y) - NmLuminance(uv0 - k * d0x, d0x, d0y)) * scale;
			const float hy = (NmLuminance(uv0 + k * d0y, d0x, d0y) - NmLuminance(uv0 - k * d0y, d0x, d0y)) * scale;
			// F7 chunk 3c: a linked normal map (a road's own) is used as it is
			np = g_nmMode.z != 0u ? NmCotangentPerturb(ngT, dp1, dp2, d0x, d0y, NmTangentNormal(uv0, d0x, d0y)) : NmSurfaceGradient(ngT, dp1, dp2, hx, hy);
			diffuse.rgb = saturate(diffuse.rgb + NmTerrainLightDelta(np, ngT));
		}
	}
	else
	{
		const float nlen = dot(nm.nmNormal.xyz, nm.nmNormal.xyz);
		const float3 ng = nlen > 0.0 ? nm.nmNormal.xyz * rsqrt(nlen) : float3(0.0, 0.0, 0.0);
		np = ng;
		// a linked normal map is used whatever the source (with the flat source too: gate 1, ext.normalmap.companion)
		if ((g_nmMode.x != 0u || g_nmMode.z != 0u) && g_stage[0].y == STAGE_2D && nlen > 0.0)
		{
			const float3 t = NmTangentNormal(uv[0].xy, dx[0].xy, dy[0].xy);
			np = NmCotangentPerturb(ng, dp1, dp2, dx[0].xy, dy[0].xy, t);	// unchanged for a flat t
		}
		float3 delta = float3(0.0, 0.0, 0.0);
		const uint count = min(n_vsFlags.z, 10u);
		for (uint l = 0; l < count; ++l)
		{
			const uint type = (uint)n_lights[l].position.w;
			float3 toLight;
			float attenuation = 1.0;
			if (type == 3u)
			{
				toLight = -n_lights[l].direction.xyz;
			}
			else
			{
				const float3 d = n_lights[l].position.xyz - viewPos;
				const float distance = length(d);
				toLight = distance > 0.0 ? d / distance : float3(0.0, 0.0, 0.0);
				if (distance > n_lights[l].direction.w)
				{
					attenuation = 0.0;
				}
				else
				{
					const float a = n_lights[l].atten.x + n_lights[l].atten.y * distance + n_lights[l].atten.z * distance * distance;
					attenuation = a > 0.0 ? 1.0 / a : 1.0;
				}
				if (type == 2u)
				{
					const float rho = dot(-toLight, n_lights[l].direction.xyz);
					const float cosTheta = n_lights[l].spot.x;
					const float cosPhi = n_lights[l].spot.y;
					if (rho <= cosPhi)
						attenuation = 0.0;
					else
						attenuation *= pow(max((rho - cosPhi) / max(cosTheta - cosPhi, 1e-6), 0.0), n_lights[l].atten.w);
				}
			}
			delta += n_lights[l].diffuse.rgb * (attenuation * (saturate(dot(np, toLight)) - saturate(dot(ng, toLight))));
		}
		diffuse.rgb = saturate(diffuse.rgb + nm.nmDiffuse.rgb * delta);
	}

	// F7 chunk 4: the normal's change per pixel (outside any branch), for the specular's anti-aliasing
	const float3 npDx = ddx(np);
	const float3 npDy = ddy(np);

	if (g_nmMode.y == 1u)
		return float4(np * 0.5 + 0.5, 1.0);	// debug view normals: the view-space normal as colour

	float4 current = diffuse;
	float4 temp = float4(0.0, 0.0, 0.0, 0.0);
	float2 bumpOffset = float2(0.0, 0.0);
	float bumpLuminance = 1.0;
	const uint stages = g_psFlags.x;
	[unroll] for (uint s = 0; s < maxStages; ++s)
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
			if (co.x != 24u)
			{
				if (ao.x == 1u)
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
			if (g_stage[s].x == 5u)
				temp = result;
			else
				current = result;
		}
	}

	if ((g_psFlags.w & PSF_SPECULAR_ADD) != 0)
		current.rgb = saturate(current.rgb + specular.rgb);
	float3 specOut = float3(0.0, 0.0, 0.0);
	// F7 chunk 4: the sun's specular (light 0 when it is directional) from the linked roughness map: GGX, height-correlated Smith
	// visibility, Schlick Fresnel with F0 = lerp(0.04, the texture's colour, metallic); the roughness widened by the normal's
	// change over the pixel (geometric specular anti-aliasing) so highlights do not shimmer while the camera moves
	[branch] if (g_nmParams.w > 0.0 && g_nmTerrainParams.w > 0.5 && g_nmMode.w == 0u && n_vsFlags.z > 0u && (uint)n_lights[0].position.w == 3u)
	{
		const float4 rm = g_nmRough.SampleGrad(g_samp0, uv[0].xy, dx[0].xy, dy[0].xy);
		const float rough = clamp(rm.r, 0.08, 1.0);	// review pass 10: 0.04 let D reach ~3000 on smooth metal (white sparkles)
		const float metal = saturate(rm.g);
		const float a = rough * rough;
		const float kernel = dot(npDx, npDx) + dot(npDy, npDy);
		const float a2 = clamp(a * a + min(2.0 * kernel, 0.18), 1e-4, 1.0);
		const float3 V = normalize(-viewPos);
		const float3 L = -n_lights[0].direction.xyz;
		const float3 H = normalize(L + V);
		const float NdotL = saturate(dot(np, L));
		const float NdotV = max(dot(np, V), 1e-4);
		const float NdotH = saturate(dot(np, H));
		const float VdotH = saturate(dot(V, H));
		const float dd = NdotH * NdotH * (a2 - 1.0) + 1.0;
		const float D = a2 / (3.14159265 * dd * dd);
		const float vis = 0.5 / (NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2) + NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2) + 1e-5);
		const float3 base = g_tex0.SampleGrad(g_samp0, uv[0].xy, dx[0].xy, dy[0].xy).rgb;
		const float3 F0 = lerp(float3(0.04, 0.04, 0.04), base, metal);
		const float3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
		// at most 4x the sun's colour (times the strength) before the saturate, so a tiny highlight cannot blow out to white
		const float3 spec = min(D * vis * F * NdotL, 4.0) * n_lights[0].diffuse.rgb * g_nmParams.w;
		current.rgb = saturate(current.rgb + spec);
		specOut = saturate(spec);
	}
	if (g_nmMode.y == 3u)
		return float4(specOut, 1.0);	// debug view nmspecular (chunk 5a): only the sun specular (black without one)
	float4 o = FinishPixel(current, input);
	if (g_nmMode.y == 2u)
		o.rgb = lerp(o.rgb, float3(0.1, 0.9, 0.1), 0.45);	// debug view nmcoverage: the twins' draws tinted green
	return o;
}

float4 ps_main_nm(VSOutputNM input) : SV_Target
{
	return PixelMainNM(input, 8u);
}

float4 ps_main_nm1(VSOutputNM input) : SV_Target
{
	return PixelMainNM(input, 1u);
}

float4 ps_main_nm2(VSOutputNM input) : SV_Target
{
	return PixelMainNM(input, 2u);
}

// F9 (TAA, chunk 3h): the reactive mask for a fixed-function draw blended by its source alpha (a water wake, a decal, an effect):
// the draw's own pixel (same stages, alpha test and all), its weight 0.5 scaled by how visible the pixel is, so the fully
// transparent parts of a quad keep the normal history. Alpha 0.25 and above takes the full 0.5. Read by TaaReactiveAfterDraw only;
// the entry points above are not changed.
float ReactiveWeight(float4 c)
{
	return 0.5 * saturate(c.a * 4.0);
}

float ps_main_reactive(PSInput input) : SV_Target
{
	return ReactiveWeight(PixelMain(input, 8u));
}

float ps_main_reactive1(PSInput input) : SV_Target
{
	return ReactiveWeight(PixelMain(input, 1u));
}

float ps_main_reactive2(PSInput input) : SV_Target
{
	return ReactiveWeight(PixelMain(input, 2u));
}
