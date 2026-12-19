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

// D3D8on11 native renderer, milestone M4: the draw path.
//
// - FVF input layouts (stream 0, plus a per-instance "defaults" stream for the elements an FVF lacks)
// - the fixed-function vertex stage (transforms, XYZRHW, lighting, texgen and texture transforms) and the texture
//   stage cascade in one precompiled ubershader pair (shaders/ff.hlsl), driven by constant buffers
// - the D3D9 rasterisation rules: pixel centres at integers (half-pixel offset in the vertex shader)
// - blend, depth/stencil, rasteriser and sampler state objects from small caches keyed by the D3D8 values
// - DrawPrimitive, DrawIndexedPrimitive, DrawPrimitiveUP, DrawIndexedPrimitiveUP (UP data and triangle fans
//   go through dynamic ring buffers)
// - reading the back buffer (CopyRects from it), so frame captures work on this renderer
//
// M5: fog (vertex, range and table fog, fog from the specular alpha), BUMPENVMAP / BUMPENVMAPLUMINANCE, cube
// textures, and two D3D8 rules measured with the draw self-test (d3d8on11_selftest_draw.cpp): SetLOD adds to
// MAXMIPLEVEL, and a stage that reads a missing texture ends the cascade.
// The game's D3D8 shaders are drawn with HLSL ports from the legacy shader registry (d3d8on11_legacy.cpp).
//
// M7 (each rule measured on D3D8 with the draw self-test): ZBIAS as a constant plus slope-scaled depth bias, user clip
// planes (SV_ClipDistance), point sizes and point sprites (geometry shader gs_point, sprite coordinates computed in the
// pixel shader), D3DRS_WRAPn (geometry shader gs_wrap). Stencil and COLORWRITEENABLE were mapped in M4 and are now
// compared with D3D8 as well.
//
// Not handled yet (each is logged once when the game uses it): shaders not in the registry (pixel shader draws
// fall back to the fixed-function stages, vertex shader draws are skipped), render targets other than the
// back buffer (M9), point sizes, wrapping and clip planes with a ported D3D8 vertex shader, PREMODULATE (not in this
// device's caps).
//
// The fixed-function formulas follow the Direct3D 8/9 documentation; no code is taken from d3d8to11 (MIT) or
// W3DNext (GPL-3).

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include <float.h>
#include <math.h>
#include <string.h>

#include "ff_vs.h"
#include "ff_ps.h"
#include "ff_ps1.h"
#include "ff_ps2.h"
#include "ff_gs_point.h"
#include "ff_gs_wrap.h"

namespace d3d8on11
{

template <typename T>
static void SafeRelease(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

static inline float BitsFloat(DWORD d)
{
	float f;
	memcpy(&f, &d, 4);
	return f;
}

static inline void ColorToFloat4(D3DCOLOR c, float* out)
{
	out[0] = ((c >> 16) & 0xFF) / 255.0f;
	out[1] = ((c >> 8) & 0xFF) / 255.0f;
	out[2] = (c & 0xFF) / 255.0f;
	out[3] = ((c >> 24) & 0xFF) / 255.0f;
}

static inline void Value4(const D3DCOLORVALUE& c, float* out)
{
	out[0] = c.r;
	out[1] = c.g;
	out[2] = c.b;
	out[3] = c.a;
}

// D3DCAPS8.MaxActiveLights of the oracle device (RTX 4090, D3D8): 10. The game uses up to 4.
static const UINT MAX_ACTIVE_LIGHTS = 10;

// Constant buffer layouts: must match shaders/ff.hlsl
struct FFLightConstants
{
	float diffuse[4];
	float specular[4];
	float ambient[4];
	float position[4];
	float direction[4];
	float atten[4];
	float spot[4];
};

/// M10b (G17): slot b2, rebuilt when D3DTS_WORLD (or view, projection) changes
struct FFVSMatrices
{
	float wvp[16];
	float worldView[16];
	float normalMatrix[16];
};
static_assert(sizeof(FFVSMatrices) == 192, "constant buffer size");

struct FFVSConstants
{
	float texMatrix[8][16];
	float rhwScale[4];
	float pixelOffset[4];
	float matDiffuse[4];
	float matAmbient[4];
	float matSpecular[4];
	float matEmissive[4];
	float globalAmbient[4];
	float matPower[4];
	UINT flags[4];
	UINT texCoord[8][4];
	UINT texDims[8];
	FFLightConstants lights[MAX_ACTIVE_LIGHTS];
	float fogParams[4];	///< start, end, density, 1 / (end - start)
	UINT fogVS[4];	///< x: vertex fog formula (0 = factor from the specular alpha), y: range fog
	// M7
	float clipPlanes[8][4];	///< user clip planes in view space
	float pointParams[4];	///< POINTSIZE, POINTSIZE_MIN, min(POINTSIZE_MAX, MaxPointSize), viewport height
	float pointScale[4];	///< POINTSCALE_A, B, C; w: W4 the target's horizontal scale (1 outside the scaled world)
	UINT pointFlags[4];	///< x: POINTSCALEENABLE, y: POINTSPRITEENABLE, z: CLIPPLANEENABLE mask; w: W4 the vertical scale (float bits)
	UINT wrap[8];	///< per stage: D3DRS_WRAPn of the stage's coordinate set
};
static_assert(sizeof(FFVSConstants) % 16 == 0, "constant buffer size");

struct FFPSConstants
{
	UINT colorOp[8][4];
	UINT alphaOp[8][4];
	UINT stage[8][4];	///< result argument, STAGE_*, projected component
	float tfactor[4];
	UINT flags[4];
	float fogColor[4];
	float fogParams[4];	///< table fog: start, end, density, 1 / (end - start)
	UINT fogPS[4];	///< x: 0 off, 1 vertex fog, 2 table fog; y: table formula; z: 1 = eye depth (w), 0 = z
	float bumpMat[8][4];	///< D3DTSS_BUMPENVMAT00, 01, 10, 11
	float bumpLum[8][4];	///< D3DTSS_BUMPENVLSCALE, D3DTSS_BUMPENVLOFFSET
	float missingTexture[4];	///< D3DTA_TEXTURE on a stage without a texture
};
static_assert(sizeof(FFPSConstants) % 16 == 0, "constant buffer size");

enum : UINT
{
	VSF_RHW = 1,
	VSF_LIGHTING = 2,
	VSF_NORMALIZE = 4,
	VSF_LOCALVIEWER = 8,
	VSF_SPECULAR = 16,
	VSF_COLORVERTEX = 32,
	VSF_HAS_DIFFUSE = 64,
	VSF_HAS_SPECULAR = 128,
	VSF_HAS_PSIZE = 256,
	PSF_SPECULAR_ADD = 1,
	PSF_FLAT = 2,
	PSF_A2C = 8,	///< small visuals track: alpha to coverage (the alpha sharpened around the reference; FinishPixel)
	PSF_TEAMGLOW = 16,	///< small visuals track: stage 0's team colour glow map at t27 is added before fog (FinishPixel)
	PSF_SPRITE = 4,	///< M7: point sprite coordinates from the pixel position (gs_point puts the square in diffuseFlat)
	STAGE_NONE = 0,
	STAGE_2D = 1,
	STAGE_CUBE = 2,
};

// What D3DTA_TEXTURE reads on a stage that has no texture. Never read in practice: a stage that reads its texture
// without one ends the cascade (StageReadsTexture), so only stages that do not read it run without a texture.
static const float MISSING_TEXTURE[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

// True when the colour or alpha operation of a stage uses D3DTA_TEXTURE as one of the arguments it reads.
// Measured in the M5 self-test on D3D8: such a stage without a texture acts as D3DTOP_DISABLE (the cascade ends there,
// later stages do not run); a stage without a texture that does not read it runs normally.
static bool StageReadsTexture(const DWORD* t)
{
	auto reads = [](DWORD op, DWORD a0, DWORD a1, DWORD a2)
	{
		if (op == D3DTOP_DISABLE)
			return false;
		auto tex = [](DWORD a) { return (a & D3DTA_SELECTMASK) == D3DTA_TEXTURE; };
		if (op == D3DTOP_BUMPENVMAP || op == D3DTOP_BUMPENVMAPLUMINANCE)
			return true;
		if (op == D3DTOP_BLENDTEXTUREALPHA || op == D3DTOP_BLENDTEXTUREALPHAPM)
			return true;
		const bool use1 = op != D3DTOP_SELECTARG2;
		const bool use2 = op != D3DTOP_SELECTARG1;
		const bool use0 = op == D3DTOP_MULTIPLYADD || op == D3DTOP_LERP;
		return (use1 && tex(a1)) || (use2 && tex(a2)) || (use0 && tex(a0));
	};
	return reads(t[D3DTSS_COLOROP], t[D3DTSS_COLORARG0], t[D3DTSS_COLORARG1], t[D3DTSS_COLORARG2])
		|| reads(t[D3DTSS_ALPHAOP], t[D3DTSS_ALPHAARG0], t[D3DTSS_ALPHAARG1], t[D3DTSS_ALPHAARG2]);
}

static float FogScale(float start, float end)
{
	return end != start ? 1.0f / (end - start) : 0.0f;
}

static const UINT RING_VB_SIZE = 4 * 1024 * 1024;
static const UINT RING_IB_SIZE = 1 * 1024 * 1024;

// Slot 1 (per instance, so every vertex of a non-instanced draw reads element 0): normal 0, diffuse white,
// specular black, texture coordinates 0. These are the D3D8 values for elements missing from the FVF.
static const UINT DEFAULTS_NORMAL = 0;
static const UINT DEFAULTS_DIFFUSE = 16;
static const UINT DEFAULTS_SPECULAR = 20;
static const UINT DEFAULTS_TEXCOORD = 24;
static const UINT DEFAULTS_SIZE = 48;

static void MatMul(const D3DMATRIX& a, const D3DMATRIX& b, D3DMATRIX& r)
{
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
}

// Inverse transpose of the upper 3x3 (row-vector convention: n' = n * N), as D3D transforms normals.
static void NormalMatrix(const D3DMATRIX& m, float* out16)
{
	const double a = m._11, b = m._12, c = m._13;
	const double d = m._21, e = m._22, f = m._23;
	const double g = m._31, h = m._32, i = m._33;
	const double c11 = e * i - f * h, c12 = -(d * i - f * g), c13 = d * h - e * g;
	const double c21 = -(b * i - c * h), c22 = a * i - c * g, c23 = -(a * h - b * g);
	const double c31 = b * f - c * e, c32 = -(a * f - c * d), c33 = a * e - b * d;
	const double det = a * c11 + b * c12 + c * c13;
	memset(out16, 0, 16 * sizeof(float));
	if (fabs(det) < 1e-30)
	{
		out16[0] = m._11; out16[1] = m._12; out16[2] = m._13;
		out16[4] = m._21; out16[5] = m._22; out16[6] = m._23;
		out16[8] = m._31; out16[9] = m._32; out16[10] = m._33;
	}
	else
	{
		// (M^-1)^T = cofactor matrix / det
		const double s = 1.0 / det;
		out16[0] = (float)(c11 * s); out16[1] = (float)(c12 * s); out16[2] = (float)(c13 * s);
		out16[4] = (float)(c21 * s); out16[5] = (float)(c22 * s); out16[6] = (float)(c23 * s);
		out16[8] = (float)(c31 * s); out16[9] = (float)(c32 * s); out16[10] = (float)(c33 * s);
	}
	out16[15] = 1.0f;
}

// General 4x4 inverse (Gauss-Jordan with partial pivoting, in double). False when the matrix is singular.
static bool InvertMatrix(const D3DMATRIX& m, double inv[4][4])
{
	double a[4][8];
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
		{
			a[i][j] = m.m[i][j];
			a[i][j + 4] = i == j ? 1.0 : 0.0;
		}
	for (int col = 0; col < 4; ++col)
	{
		int pivot = col;
		for (int r = col + 1; r < 4; ++r)
			if (fabs(a[r][col]) > fabs(a[pivot][col]))
				pivot = r;
		if (fabs(a[pivot][col]) < 1e-30)
			return false;
		if (pivot != col)
			for (int j = 0; j < 8; ++j)
			{
				const double t = a[col][j];
				a[col][j] = a[pivot][j];
				a[pivot][j] = t;
			}
		const double d = a[col][col];
		for (int j = 0; j < 8; ++j)
			a[col][j] /= d;
		for (int r = 0; r < 4; ++r)
		{
			if (r == col || a[r][col] == 0.0)
				continue;
			const double f = a[r][col];
			for (int j = 0; j < 8; ++j)
				a[r][j] -= f * a[col][j];
		}
	}
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			inv[i][j] = a[i][j + 4];
	return true;
}

static UINT VertexCount(D3DPRIMITIVETYPE type, UINT primitives)
{
	switch (type)
	{
	case D3DPT_POINTLIST: return primitives;
	case D3DPT_LINELIST: return primitives * 2;
	case D3DPT_LINESTRIP: return primitives + 1;
	case D3DPT_TRIANGLELIST: return primitives * 3;
	case D3DPT_TRIANGLESTRIP:
	case D3DPT_TRIANGLEFAN: return primitives + 2;
	default: return 0;
	}
}

// D3DPRIMITIVETYPE values 1..5 equal D3D11_PRIMITIVE_TOPOLOGY POINTLIST..TRIANGLESTRIP; fans become lists.
static D3D11_PRIMITIVE_TOPOLOGY Topology(D3DPRIMITIVETYPE type)
{
	return type == D3DPT_TRIANGLEFAN ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST : (D3D11_PRIMITIVE_TOPOLOGY)type;
}

static UINT TexCoordComponents(DWORD fvf, UINT set)
{
	switch ((fvf >> (16 + set * 2)) & 3)
	{
	case D3DFVF_TEXTUREFORMAT1: return 1;
	case D3DFVF_TEXTUREFORMAT3: return 3;
	case D3DFVF_TEXTUREFORMAT4: return 4;
	default: return 2;
	}
}

// ---------------------------------------------------------------------------------------------------
// Set-up and tear-down

bool NativeDevice8::InitDrawing()
{
	m_drawReady = false;
	if (FAILED(m_device->CreateVertexShader(g_ff_vs, sizeof(g_ff_vs), nullptr, &m_ffVS))
		|| FAILED(m_device->CreatePixelShader(g_ff_ps, sizeof(g_ff_ps), nullptr, &m_ffPS))
		|| FAILED(m_device->CreatePixelShader(g_ff_ps1, sizeof(g_ff_ps1), nullptr, &m_ffPS1))
		|| FAILED(m_device->CreatePixelShader(g_ff_ps2, sizeof(g_ff_ps2), nullptr, &m_ffPS2))
		|| FAILED(m_device->CreateGeometryShader(g_ff_gs_point, sizeof(g_ff_gs_point), nullptr, &m_ffGSPoint))
		|| FAILED(m_device->CreateGeometryShader(g_ff_gs_wrap, sizeof(g_ff_gs_wrap), nullptr, &m_ffGSWrap)))
	{
		Log("D3D8on11: creating the fixed-function shaders failed; nothing will be drawn");
		return false;
	}

	D3D11_BUFFER_DESC bd = {};
	bd.Usage = D3D11_USAGE_DYNAMIC;
	bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	bd.ByteWidth = sizeof(FFVSConstants);
	if (FAILED(m_device->CreateBuffer(&bd, nullptr, &m_vsConstants11)))
		return false;
	bd.ByteWidth = sizeof(FFVSMatrices);
	if (FAILED(m_device->CreateBuffer(&bd, nullptr, &m_vsMatrices11)))
		return false;
	bd.ByteWidth = sizeof(FFPSConstants);
	if (FAILED(m_device->CreateBuffer(&bd, nullptr, &m_psConstants11)))
		return false;
	// D3D8 shader constants for the legacy shader ports (slot b1)
	bd.ByteWidth = sizeof(m_vsConstants);
	if (FAILED(m_device->CreateBuffer(&bd, nullptr, &m_vsLegacyConstants11)))
		return false;
	bd.ByteWidth = sizeof(m_psConstants);
	if (FAILED(m_device->CreateBuffer(&bd, nullptr, &m_psLegacyConstants11)))
		return false;
	m_vsConstantsDirty = true;
	m_psConstantsDirty = true;

	unsigned char defaults[DEFAULTS_SIZE] = {};
	const DWORD white = 0xFFFFFFFF;
	memcpy(defaults + DEFAULTS_DIFFUSE, &white, 4);
	// Measured on D3D8 (M6 self-test): a vertex without a specular colour has specular (0, 0, 0, 1), so its fog factor
	// (the specular alpha) is 1, no fog.
	const DWORD opaqueBlack = 0xFF000000;
	memcpy(defaults + DEFAULTS_SPECULAR, &opaqueBlack, 4);
	D3D11_BUFFER_DESC dd = {};
	dd.Usage = D3D11_USAGE_IMMUTABLE;
	dd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	dd.ByteWidth = DEFAULTS_SIZE;
	D3D11_SUBRESOURCE_DATA init = { defaults, 0, 0 };
	if (FAILED(m_device->CreateBuffer(&dd, &init, &m_vertexDefaults)))
		return false;

	m_ringVB.size = RING_VB_SIZE;
	m_ringVB.bind = D3D11_BIND_VERTEX_BUFFER;
	m_ringIB.size = RING_IB_SIZE;
	m_ringIB.bind = D3D11_BIND_INDEX_BUFFER;
	for (RingBuffer* r : { &m_ringVB, &m_ringIB })
	{
		D3D11_BUFFER_DESC rd = {};
		rd.Usage = D3D11_USAGE_DYNAMIC;
		rd.BindFlags = r->bind;
		rd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		rd.ByteWidth = r->size;
		if (FAILED(m_device->CreateBuffer(&rd, nullptr, &r->buffer)))
			return false;
		r->pos = r->size;	// the first append discards
	}

	{
		D3D11_SAMPLER_DESC sd = {};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sd.MaxAnisotropy = 1;
		sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sd.MaxLOD = D3D11_FLOAT32_MAX;
		if (FAILED(m_device->CreateSamplerState(&sd, &m_defaultSampler)))
			return false;
	}

	m_vsShadow.assign(sizeof(FFVSConstants), 0);
	m_psShadow.assign(sizeof(FFPSConstants), 0);
	m_vsBuild.assign(sizeof(FFVSConstants), 0);
	m_psBuild.assign(sizeof(FFPSConstants), 0);
	m_vsShadow[0] ^= 1;	// force the first upload
	m_psShadow[0] ^= 1;
	memset(m_matShadow, 0, sizeof(m_matShadow));
	m_matShadowValid = false;
	m_matBuiltWorldSerial = m_matBuiltVsSerial = 0;
	m_lastLayout = nullptr;
	m_matrixCacheValid = false;
	m_lightCacheSerial = 0;
	m_vsBuiltSerial = m_psBuiltSerial = m_outBuiltSerial = 0;	// build everything on the first draw
	InvalidateBoundState();
	m_drawReady = true;
	return true;
}

void NativeDevice8::ReleaseDrawing()
{
	if (m_context)
		m_context->ClearState();
	ReleaseGpuTimers();
	ReleaseTexturePool();
	for (auto& it : m_inputLayouts)
		SafeRelease(it.second);
	m_inputLayouts.clear();
	m_lastLayout = nullptr;
	m_matrixCacheValid = false;
	m_lightCacheSerial = 0;
	m_vsBuiltSerial = m_psBuiltSerial = m_outBuiltSerial = 0;
	m_matBuiltWorldSerial = m_matBuiltVsSerial = 0;
	m_matShadowValid = false;
	for (auto& it : m_blendStates)
		SafeRelease(it.second);
	m_blendStates.clear();
	for (auto& it : m_depthStates)
		SafeRelease(it.second);
	m_depthStates.clear();
	for (auto& it : m_rasterStates)
		SafeRelease(it.second);
	m_rasterStates.clear();
	for (auto& it : m_samplers)
		SafeRelease(it.second);
	m_samplers.clear();
	memset(m_lastSampler, 0, sizeof(m_lastSampler));
	SafeRelease(m_ringVB.buffer);
	SafeRelease(m_ringIB.buffer);
	SafeRelease(m_vertexDefaults);
	SafeRelease(m_vsConstants11);
	SafeRelease(m_vsMatrices11);
	SafeRelease(m_psConstants11);
	SafeRelease(m_vsLegacyConstants11);
	SafeRelease(m_psLegacyConstants11);
	ReleaseLegacyShaders();
	SafeRelease(m_ffVS);
	SafeRelease(m_ffPS);
	SafeRelease(m_ffPS1);
	SafeRelease(m_ffPS2);
	SafeRelease(m_ffGSPoint);
	SafeRelease(m_ffGSWrap);
	SafeRelease(m_defaultSampler);
	m_drawReady = false;
	InvalidateBoundState();
}

void NativeDevice8::Skip(DrawSkip reason)
{
	++m_skips[reason];
	++m_skippedDraws;
}

const D3DMATRIX& NativeDevice8::Transform(DWORD state) const
{
	static const D3DMATRIX identity = { { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } } };
	if (state < TRANSFORM_SLOTS)
		return m_transformArray[state];
	auto it = m_transforms.find(state);
	return it != m_transforms.end() ? it->second : identity;
}

D3DMATRIX& NativeDevice8::TransformSlot(DWORD state)
{
	static const D3DMATRIX identity = { { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } } };
	if (state < TRANSFORM_SLOTS)
		return m_transformArray[state];
	auto it = m_transforms.find(state);
	if (it == m_transforms.end())
		it = m_transforms.emplace(state, identity).first;
	return it->second;
}

// ---------------------------------------------------------------------------------------------------
// Unhandled render states: logged once, never silently ignored

void NativeDevice8::NoteRenderState(DWORD state, DWORD value)
{
	char key[48];
	switch (state)
	{
	// Consumed by the draw path
	case D3DRS_ZENABLE:
		if (value == D3DZB_USEW)
			LogOnce("rs.ZENABLE.USEW", "D3DRS_ZENABLE = D3DZB_USEW is drawn as a z-buffer");
		return;
	case D3DRS_FILLMODE:
		if (value == D3DFILL_POINT)
			LogOnce("rs.FILLMODE.POINT", "D3DRS_FILLMODE = D3DFILL_POINT is drawn solid");
		return;
	case D3DRS_SHADEMODE:
		if (value == D3DSHADE_PHONG)
			LogOnce("rs.SHADEMODE.PHONG", "D3DRS_SHADEMODE = D3DSHADE_PHONG is drawn Gouraud");
		return;
	case D3DRS_ZWRITEENABLE: case D3DRS_ALPHATESTENABLE: case D3DRS_SRCBLEND: case D3DRS_DESTBLEND: case D3DRS_CULLMODE:
	case D3DRS_ZFUNC: case D3DRS_ALPHAREF: case D3DRS_ALPHAFUNC: case D3DRS_ALPHABLENDENABLE: case D3DRS_SPECULARENABLE:
	case D3DRS_STENCILENABLE: case D3DRS_STENCILFAIL: case D3DRS_STENCILZFAIL: case D3DRS_STENCILPASS: case D3DRS_STENCILFUNC:
	case D3DRS_STENCILREF: case D3DRS_STENCILMASK: case D3DRS_STENCILWRITEMASK: case D3DRS_TEXTUREFACTOR: case D3DRS_LIGHTING:
	case D3DRS_AMBIENT: case D3DRS_COLORVERTEX: case D3DRS_LOCALVIEWER: case D3DRS_NORMALIZENORMALS:
	case D3DRS_DIFFUSEMATERIALSOURCE: case D3DRS_SPECULARMATERIALSOURCE: case D3DRS_AMBIENTMATERIALSOURCE:
	case D3DRS_EMISSIVEMATERIALSOURCE: case D3DRS_MULTISAMPLEMASK: case D3DRS_COLORWRITEENABLE: case D3DRS_BLENDOP:
	case D3DRS_FOGENABLE: case D3DRS_FOGCOLOR: case D3DRS_FOGSTART: case D3DRS_FOGEND: case D3DRS_FOGDENSITY: case D3DRS_RANGEFOGENABLE:
	// M7
	case D3DRS_CLIPPLANEENABLE: case D3DRS_POINTSPRITEENABLE: case D3DRS_POINTSCALEENABLE:
	case D3DRS_WRAP0: case D3DRS_WRAP1: case D3DRS_WRAP2: case D3DRS_WRAP3: case D3DRS_WRAP4: case D3DRS_WRAP5: case D3DRS_WRAP6: case D3DRS_WRAP7:
		return;
	case D3DRS_ZBIAS:
		if (value > 16)
			LogOnce("rs.ZBIAS.range", "D3DRS_ZBIAS = %lu is above the D3D8 range 0..16; applied as given", (unsigned long)value);
		return;
	// No effect on what is drawn here (lines are 1 pixel, no patches, no dithering on 32-bit targets, D3D11 always clips,
	// software vertex processing is the same as hardware here, MSAA follows the target).
	case D3DRS_LASTPIXEL: case D3DRS_DITHERENABLE: case D3DRS_CLIPPING: case D3DRS_SOFTWAREVERTEXPROCESSING:
	case D3DRS_MULTISAMPLEANTIALIAS: case D3DRS_PATCHSEGMENTS: case D3DRS_PATCHEDGESTYLE: case D3DRS_DEBUGMONITORTOKEN:
	case D3DRS_ZVISIBLE: case D3DRS_POINTSIZE: case D3DRS_POINTSIZE_MIN:
	case D3DRS_POINTSIZE_MAX: case D3DRS_POINTSCALE_A: case D3DRS_POINTSCALE_B: case D3DRS_POINTSCALE_C: case D3DRS_TWEENFACTOR:
	case D3DRS_POSITIONORDER: case D3DRS_NORMALORDER:
		return;
	case D3DRS_FOGTABLEMODE: case D3DRS_FOGVERTEXMODE:
		if (value > D3DFOG_LINEAR)
		{
			snprintf(key, sizeof(key), "rs.%lu.%lu", (unsigned long)state, (unsigned long)value);
			LogOnce(key, "render state %lu = %lu is not a D3DFOGMODE; drawn as D3DFOG_LINEAR", (unsigned long)state, (unsigned long)value);
		}
		return;
	default:
		break;
	}
	// Everything else is not implemented (vertex blending, line patterns, edge antialiasing, W buffering: never seen).
	// Their D3D8 default is 0.
	if (value == 0)
		return;
	snprintf(key, sizeof(key), "rs.%lu", (unsigned long)state);
	LogOnce(key, "render state %lu = 0x%lX is not implemented", (unsigned long)state, (unsigned long)value);
}

// ---------------------------------------------------------------------------------------------------
// Input layouts

ID3D11InputLayout* NativeDevice8::InputLayout(DWORD fvf)
{
	// M10b: most draws use the FVF of the draw before
	if (m_lastLayout && m_lastLayoutFvf == fvf)
		return m_lastLayout;
	auto it = m_inputLayouts.find(fvf);
	if (it != m_inputLayouts.end())
	{
		m_lastLayoutFvf = fvf;
		m_lastLayout = it->second;
		return it->second;
	}

	std::vector<D3D11_INPUT_ELEMENT_DESC> el;
	auto add = [&](const char* semantic, UINT index, DXGI_FORMAT format, UINT slot, UINT offset)
	{
		D3D11_INPUT_ELEMENT_DESC d = {};
		d.SemanticName = semantic;
		d.SemanticIndex = index;
		d.Format = format;
		d.InputSlot = slot;
		d.AlignedByteOffset = offset;
		d.InputSlotClass = slot == 0 ? D3D11_INPUT_PER_VERTEX_DATA : D3D11_INPUT_PER_INSTANCE_DATA;
		d.InstanceDataStepRate = slot == 0 ? 0 : 1;
		el.push_back(d);
	};

	UINT offset = 0;
	const DWORD position = fvf & D3DFVF_POSITION_MASK;
	if (position == D3DFVF_XYZRHW)
	{
		add("POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0);
		offset = 16;
	}
	else
	{
		add("POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0);
		offset = 12;
		if (position >= D3DFVF_XYZB1 && position <= D3DFVF_XYZB5)
		{
			// Blend weights: WW3D skins on the CPU, so D3DRS_VERTEXBLEND is off and the weights are ignored, as in D3D8.
			offset += 4 * ((position - D3DFVF_XYZRHW) / 2);	// XYZB1 (0x6) .. XYZB5 (0xE): 1..5 floats
		}
		else if (position != D3DFVF_XYZ)
		{
			char key[48];
			snprintf(key, sizeof(key), "fvf.position.0x%lX", (unsigned long)fvf);
			LogOnce(key, "FVF 0x%lX has no position this renderer understands; its draws are skipped", (unsigned long)fvf);
			m_inputLayouts[fvf] = nullptr;
			return nullptr;
		}
	}
	if (fvf & D3DFVF_NORMAL)
	{
		add("NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offset);
		offset += 12;
	}
	else
	{
		add("NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, DEFAULTS_NORMAL);
	}
	if (fvf & D3DFVF_PSIZE)
	{
		add("PSIZE", 0, DXGI_FORMAT_R32_FLOAT, 0, offset);
		offset += 4;
	}
	else
	{
		add("PSIZE", 0, DXGI_FORMAT_R32_FLOAT, 1, DEFAULTS_NORMAL);	// unused: D3DRS_POINTSIZE applies
	}
	if (fvf & D3DFVF_DIFFUSE)
	{
		add("COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, offset);
		offset += 4;
	}
	else
	{
		add("COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 1, DEFAULTS_DIFFUSE);
	}
	if (fvf & D3DFVF_SPECULAR)
	{
		add("COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 0, offset);
		offset += 4;
	}
	else
	{
		add("COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 1, DEFAULTS_SPECULAR);
	}
	const UINT sets = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
	static const DXGI_FORMAT formats[5] = { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT };
	for (UINT s = 0; s < 8; ++s)
	{
		if (s < sets)
		{
			const UINT n = TexCoordComponents(fvf, s);
			add("TEXCOORD", s, formats[n], 0, offset);
			offset += n * 4;
		}
		else
		{
			add("TEXCOORD", s, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, DEFAULTS_TEXCOORD);
		}
	}

	ID3D11InputLayout* layout = nullptr;
	HRESULT hr;
	{
		ProfileScope prof(m_profile, PROF_STATE_CREATE);
		hr = m_device->CreateInputLayout(el.data(), (UINT)el.size(), g_ff_vs, sizeof(g_ff_vs), &layout);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: CreateInputLayout for FVF 0x%lX failed (hr 0x%08lX)", (unsigned long)fvf, (unsigned long)hr);
		layout = nullptr;
	}
	else
	{
		char buf[64];
		snprintf(buf, sizeof(buf), "0x%lX (%u bytes)", (unsigned long)fvf, offset);
		TraceNote("draw", "inputlayout", buf);
	}
	m_inputLayouts[fvf] = layout;
	return layout;
}

// ---------------------------------------------------------------------------------------------------
// Vertex stage constants

void NativeDevice8::ApplyVertexMatrices()
{
	// M10b (G17): world * view * projection, world * view and the normal matrix (slot b2). D3DTS_WORLD changes for almost
	// every object and feeds only these, so it bumps m_worldSerial and leaves the rest of the vertex constants alone.
	if (m_matBuiltWorldSerial == m_worldSerial && m_matBuiltVsSerial == m_vsSerial)
		return;
	const D3DMATRIX& world = Transform(D3DTS_WORLD);
	const D3DMATRIX& view = Transform(D3DTS_VIEW);
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	// M10b: the products are kept while world, view and projection stay the same (same inputs, same order of operations,
	// so the same bits).
	if (!m_matrixCacheValid || memcmp(&m_matrixCacheIn[0], &world, 64) != 0 || memcmp(&m_matrixCacheIn[1], &view, 64) != 0
		|| memcmp(&m_matrixCacheIn[2], &proj, 64) != 0)
	{
		D3DMATRIX worldView, wvp;
		MatMul(world, view, worldView);
		MatMul(worldView, proj, wvp);
		memcpy(m_matrixCacheOut[0], &wvp, 64);
		memcpy(m_matrixCacheOut[1], &worldView, 64);
		NormalMatrix(worldView, m_matrixCacheOut[2]);
		m_matrixCacheIn[0] = world;
		m_matrixCacheIn[1] = view;
		m_matrixCacheIn[2] = proj;
		m_matrixCacheValid = true;
	}
	static_assert(sizeof(m_matShadow) == sizeof(FFVSMatrices), "matrix shadow");
	if (!m_matShadowValid || memcmp(m_matShadow, m_matrixCacheOut, sizeof(m_matShadow)) != 0)
	{
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (FAILED(m_context->Map(m_vsMatrices11, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			LogOnce("cb.vsmat.map", "Map of the vertex matrix constant buffer failed; draws use stale matrices until it succeeds");
			return;
		}
		memcpy(mapped.pData, m_matrixCacheOut, sizeof(m_matShadow));
		m_context->Unmap(m_vsMatrices11, 0);
		memcpy(m_matShadow, m_matrixCacheOut, sizeof(m_matShadow));
		m_matShadowValid = true;
		++m_profile.vsMatrixUploads;
	}
	m_matBuiltWorldSerial = m_worldSerial;
	m_matBuiltVsSerial = m_vsSerial;
}

void NativeDevice8::ApplyVertexConstants(DWORD fvf)
{
	ProfileScope prof(m_profile, PROF_VS_CONSTANTS);
	ApplyVertexMatrices();
	// M10b (G17): nothing this builder reads changed since the last build for the same FVF, so the constants it would
	// build are the ones already uploaded (TouchVertexState lists the inputs; D3DTS_WORLD only feeds the matrices).
	if (m_vsBuiltSerial == m_vsSerial && m_vsBuiltFvf == fvf)
	{
		++m_vsSkips;
		return;
	}
	const unsigned long long serial = m_vsSerial;
	FFVSConstants& c = *reinterpret_cast<FFVSConstants*>(m_vsBuild.data());
	memset(&c, 0, sizeof(c));
	const DWORD* rs = m_renderStates;
	const bool rhw = (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
	const D3DMATRIX& view = Transform(D3DTS_VIEW);

	const float vw = m_viewport.Width ? (float)m_viewport.Width : 1.0f;
	const float vh = m_viewport.Height ? (float)m_viewport.Height : 1.0f;
	c.rhwScale[0] = 2.0f / vw;
	c.rhwScale[1] = -2.0f / vh;
	c.rhwScale[2] = (float)m_viewport.X;
	c.rhwScale[3] = (float)m_viewport.Y;
	// D3D9 samples pixels at integer positions, D3D11 at +0.5: move everything half a pixel right and down.
	c.pixelOffset[0] = 1.0f / vw;
	c.pixelOffset[1] = -1.0f / vh;
	c.pixelOffset[2] = m_viewport.MinZ;
	c.pixelOffset[3] = m_viewport.MaxZ > m_viewport.MinZ ? 1.0f / (m_viewport.MaxZ - m_viewport.MinZ) : 1.0f;

	UINT flags = 0;
	if (rhw)
		flags |= VSF_RHW;
	if (rs[D3DRS_LIGHTING] && !rhw)
		flags |= VSF_LIGHTING;
	if (rs[D3DRS_NORMALIZENORMALS])
		flags |= VSF_NORMALIZE;
	if (rs[D3DRS_LOCALVIEWER])
		flags |= VSF_LOCALVIEWER;
	if (rs[D3DRS_SPECULARENABLE])
		flags |= VSF_SPECULAR;
	if (rs[D3DRS_COLORVERTEX])
		flags |= VSF_COLORVERTEX;
	if (fvf & D3DFVF_DIFFUSE)
		flags |= VSF_HAS_DIFFUSE;
	if (fvf & D3DFVF_SPECULAR)
		flags |= VSF_HAS_SPECULAR;
	if (fvf & D3DFVF_PSIZE)
		flags |= VSF_HAS_PSIZE;
	c.flags[0] = flags;
	c.flags[1] = (rs[D3DRS_DIFFUSEMATERIALSOURCE] & 3) | ((rs[D3DRS_AMBIENTMATERIALSOURCE] & 3) << 2)
		| ((rs[D3DRS_SPECULARMATERIALSOURCE] & 3) << 4) | ((rs[D3DRS_EMISSIVEMATERIALSOURCE] & 3) << 6);

	if (flags & VSF_LIGHTING)
	{
		for (D3DRENDERSTATETYPE s : { D3DRS_DIFFUSEMATERIALSOURCE, D3DRS_AMBIENTMATERIALSOURCE, D3DRS_SPECULARMATERIALSOURCE, D3DRS_EMISSIVEMATERIALSOURCE })
			if (rs[s] > D3DMCS_COLOR2)
			{
				char key[48];
				snprintf(key, sizeof(key), "lighting.materialsource.%d.%lu", (int)s, (unsigned long)rs[s]);
				LogOnce(key, "material source render state %d = %lu is not a D3DMATERIALCOLORSOURCE; the material colour is used", (int)s, (unsigned long)rs[s]);
			}
		Value4(m_material.Diffuse, c.matDiffuse);
		Value4(m_material.Ambient, c.matAmbient);
		Value4(m_material.Specular, c.matSpecular);
		Value4(m_material.Emissive, c.matEmissive);
		c.matPower[0] = m_material.Power;
		ColorToFloat4(rs[D3DRS_AMBIENT], c.globalAmbient);

		// M10b: the lights in view space are kept while no light, no light enable and the view stay the same.
		if (m_lightCacheSerial != m_lightSerial || memcmp(&m_lightCacheView, &view, 64) != 0)
		{
			m_lightCache.assign(sizeof(c.lights), 0);
			m_lightCacheCount = BuildLights(view, reinterpret_cast<FFLightConstants*>(m_lightCache.data()));
			m_lightCacheSerial = m_lightSerial;
			m_lightCacheView = view;
		}
		memcpy(c.lights, m_lightCache.data(), sizeof(c.lights));
		c.flags[2] = m_lightCacheCount;
		if (m_smallVis.skyAmbient)	// small visuals track: hemisphere ambient
			c.flags[2] = SmallVisSkyAmbient(view, c.globalAmbient, c.lights, m_lightCacheCount);
	}
	BuildRestOfVertexConstants(&c, fvf, rhw, view);
	if (memcmp(m_vsBuild.data(), m_vsShadow.data(), sizeof(FFVSConstants)) != 0)
	{
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (SUCCEEDED(m_context->Map(m_vsConstants11, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			memcpy(mapped.pData, m_vsBuild.data(), sizeof(FFVSConstants));
			m_context->Unmap(m_vsConstants11, 0);
			m_vsShadow.swap(m_vsBuild);
			++m_profile.vsUploads;
		}
		else
		{
			// The draw then uses the previous constants; the upload is retried on the next draw.
			LogOnce("cb.vs.map", "Map of the vertex constant buffer failed; draws use stale vertex constants until it succeeds");
			return;
		}
	}
	m_vsBuiltSerial = serial;
	m_vsBuiltFvf = fvf;
}

// The enabled lights (in the order of their indices, at most MAX_ACTIVE_LIGHTS) in view space; returns their number.
UINT NativeDevice8::BuildLights(const D3DMATRIX& view, void* outLights)
{
	FFLightConstants* lights = static_cast<FFLightConstants*>(outLights);
	{
		UINT count = 0;
		for (const auto& e : m_lightEnables)
		{
			if (!e.second)
				continue;
			if (count >= MAX_ACTIVE_LIGHTS)
			{
				LogOnce("lighting.toomany", "more than %u lights enabled (D3DCAPS8.MaxActiveLights); the extra lights are ignored", MAX_ACTIVE_LIGHTS);
				break;
			}
			auto lit = m_lights.find(e.first);
			if (lit == m_lights.end())
				continue;
			const D3DLIGHT8& l = lit->second;
			if (l.Type != D3DLIGHT_POINT && l.Type != D3DLIGHT_SPOT && l.Type != D3DLIGHT_DIRECTIONAL)
			{
				char key[40];
				snprintf(key, sizeof(key), "lighting.type.%d", (int)l.Type);
				LogOnce(key, "light %lu has type %d, which is not a D3DLIGHTTYPE; the light is ignored", (unsigned long)e.first, (int)l.Type);
				continue;
			}
			FFLightConstants& o = lights[count++];
			Value4(l.Diffuse, o.diffuse);
			Value4(l.Specular, o.specular);
			Value4(l.Ambient, o.ambient);
			// Lights are given in world space; lighting is done in view space.
			const float px = l.Position.x, py = l.Position.y, pz = l.Position.z;
			o.position[0] = px * view._11 + py * view._21 + pz * view._31 + view._41;
			o.position[1] = px * view._12 + py * view._22 + pz * view._32 + view._42;
			o.position[2] = px * view._13 + py * view._23 + pz * view._33 + view._43;
			o.position[3] = (float)l.Type;
			float dx = l.Direction.x * view._11 + l.Direction.y * view._21 + l.Direction.z * view._31;
			float dy = l.Direction.x * view._12 + l.Direction.y * view._22 + l.Direction.z * view._32;
			float dz = l.Direction.x * view._13 + l.Direction.y * view._23 + l.Direction.z * view._33;
			const float len = sqrtf(dx * dx + dy * dy + dz * dz);
			if (len > 0.0f)
			{
				dx /= len;
				dy /= len;
				dz /= len;
			}
			o.direction[0] = dx;
			o.direction[1] = dy;
			o.direction[2] = dz;
			o.direction[3] = l.Type == D3DLIGHT_DIRECTIONAL ? FLT_MAX : l.Range;
			o.atten[0] = l.Attenuation0;
			o.atten[1] = l.Attenuation1;
			o.atten[2] = l.Attenuation2;
			o.atten[3] = l.Falloff;
			o.spot[0] = cosf(l.Theta * 0.5f);
			o.spot[1] = cosf(l.Phi * 0.5f);
		}
		return count;
	}
}

// Everything of the vertex constants after the matrices and the lights (texture coordinates, fog, clip planes, point
// sizes, WRAPn).
void NativeDevice8::BuildRestOfVertexConstants(void* constants, DWORD fvf, bool rhw, const D3DMATRIX& view)
{
	FFVSConstants& c = *static_cast<FFVSConstants*>(constants);
	const DWORD* rs = m_renderStates;

	// Texture coordinates: source set, texgen and transform per stage
	const UINT sets = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
	for (UINT s = 0; s < 8; ++s)
		c.texDims[s] = s < sets ? TexCoordComponents(fvf, s) : 0;
	for (UINT s = 0; s < 8; ++s)
	{
		const DWORD index = m_textureStageStates[s][D3DTSS_TEXCOORDINDEX];
		const DWORD set = index & 0xFFFF;
		UINT texgen = 0;
		switch (index & 0xFFFF0000)
		{
		case D3DTSS_TCI_PASSTHRU: texgen = 0; break;
		case D3DTSS_TCI_CAMERASPACENORMAL: texgen = 1; break;
		case D3DTSS_TCI_CAMERASPACEPOSITION: texgen = 2; break;
		case D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR: texgen = 3; break;
		default:
		{
			char key[48];
			snprintf(key, sizeof(key), "tss.texcoordindex.0x%lX", (unsigned long)(index & 0xFFFF0000));
			LogOnce(key, "D3DTSS_TEXCOORDINDEX texgen 0x%lX is not implemented (pass-through used)", (unsigned long)(index & 0xFFFF0000));
			break;
		}
		}
		if (rhw && texgen != 0)
			texgen = 0;	// no camera space for pre-transformed vertices
		c.texCoord[s][0] = set < 8 ? set : 7;
		c.texCoord[s][1] = texgen;
		const DWORD ttf = m_textureStageStates[s][D3DTSS_TEXTURETRANSFORMFLAGS];
		const DWORD count = ttf & 0xFF;
		if (count >= D3DTTFF_COUNT1 && count <= D3DTTFF_COUNT4)
		{
			c.texCoord[s][2] = 1;
			memcpy(c.texMatrix[s], &Transform(D3DTS_TEXTURE0 + s), 64);
		}
		else if (count > D3DTTFF_COUNT4 || (ttf & ~(DWORD)(0xFF | D3DTTFF_PROJECTED)) != 0)
		{
			char key[48];
			snprintf(key, sizeof(key), "tss.ttf.0x%lX", (unsigned long)ttf);
			LogOnce(key, "D3DTSS_TEXTURETRANSFORMFLAGS 0x%lX is not a D3D8 value; drawn without a texture transform", (unsigned long)ttf);
		}
	}

	// Vertex fog: only with FOGENABLE, FOGTABLEMODE NONE and untransformed vertices (otherwise the factor is the
	// specular alpha, or the pixel shader computes table fog).
	if (rs[D3DRS_FOGENABLE] && rs[D3DRS_FOGTABLEMODE] == D3DFOG_NONE && !rhw && rs[D3DRS_FOGVERTEXMODE] != D3DFOG_NONE)
	{
		const float start = BitsFloat(rs[D3DRS_FOGSTART]), end = BitsFloat(rs[D3DRS_FOGEND]);
		c.fogParams[0] = start;
		c.fogParams[1] = end;
		c.fogParams[2] = BitsFloat(rs[D3DRS_FOGDENSITY]);
		c.fogParams[3] = FogScale(start, end);
		c.fogVS[0] = rs[D3DRS_FOGVERTEXMODE] <= D3DFOG_LINEAR ? rs[D3DRS_FOGVERTEXMODE] : D3DFOG_LINEAR;
		c.fogVS[1] = rs[D3DRS_RANGEFOGENABLE] ? 1 : 0;
	}

	// M7: user clip planes. D3D8 fixed-function planes are in world space; the shader tests view-space positions, so each
	// plane P becomes inverse(view) * P (row vectors: p_world = p_view * inverse(view)). D3D8 does not clip pre-transformed
	// vertices with them, and D3DRS_CLIPPING = FALSE does not turn them off (both measured in the self-test).
	const DWORD planes = rhw ? 0 : (rs[D3DRS_CLIPPLANEENABLE] & 0xFF);
	if (planes)
	{
		double inv[4][4];
		if (InvertMatrix(view, inv))
		{
			for (UINT p = 0; p < 8; ++p)
			{
				if (!(planes & (1u << p)))
					continue;
				const float* w = m_clipPlanes[p];
				for (int i = 0; i < 4; ++i)
					c.clipPlanes[p][i] = (float)(inv[i][0] * w[0] + inv[i][1] * w[1] + inv[i][2] * w[2] + inv[i][3] * w[3]);
			}
			c.pointFlags[2] = planes;
		}
		else
		{
			LogOnce("clip.view", "the view matrix cannot be inverted; user clip planes are ignored for such draws");
		}
	}

	// M7: point size (used by gs_point for point lists)
	{
		const float maxPoint = m_parent->Oracle().Caps().MaxPointSize;
		float maxSize = BitsFloat(rs[D3DRS_POINTSIZE_MAX]);
		if (!(maxSize <= maxPoint))
			maxSize = maxPoint;
		c.pointParams[0] = BitsFloat(rs[D3DRS_POINTSIZE]);
		c.pointParams[1] = BitsFloat(rs[D3DRS_POINTSIZE_MIN]);
		c.pointParams[2] = maxSize;
		c.pointParams[3] = (float)m_viewport.Height;
		c.pointScale[0] = BitsFloat(rs[D3DRS_POINTSCALE_A]);
		c.pointScale[1] = BitsFloat(rs[D3DRS_POINTSCALE_B]);
		c.pointScale[2] = BitsFloat(rs[D3DRS_POINTSCALE_C]);
		c.pointFlags[0] = rs[D3DRS_POINTSCALEENABLE] ? 1 : 0;
		c.pointFlags[1] = rs[D3DRS_POINTSPRITEENABLE] ? 1 : 0;
		// W4: the target's scale (1 outside the scaled world): gs_point gives a point sprite's square in the target's pixels,
		// which the pixel shader's coordinates (SV_Position) are in. BindTargets touches this state when the scale changes.
		float targetScale[2] = { 1.0f, 1.0f };
		if (m_targetScaled)
		{
			targetScale[0] = (float)((double)m_worldScaledWidth / m_pp.BackBufferWidth);
			targetScale[1] = (float)((double)m_worldScaledHeight / m_pp.BackBufferHeight);
		}
		c.pointScale[3] = targetScale[0];
		memcpy(&c.pointFlags[3], &targetScale[1], sizeof(float));
	}

	// M7: D3DRS_WRAPn applies to texture coordinate set n of the vertex, so a stage gets the WRAPn of the set its
	// TEXCOORDINDEX selects (measured: stage 0 with TEXCOORDINDEX 1 wraps with WRAP1, not WRAP0).
	for (UINT s = 0; s < 8; ++s)
		c.wrap[s] = StageWrapMask(s);
}

UINT NativeDevice8::StageWrapMask(UINT stage) const
{
	const DWORD set = m_textureStageStates[stage][D3DTSS_TEXCOORDINDEX] & 0xFFFF;
	return set < 8 ? (UINT)(m_renderStates[D3DRS_WRAP0 + set] & 0xF) : 0u;
}

// ---------------------------------------------------------------------------------------------------
// Pixel stage: texture stages, textures, samplers, alpha test

ID3D11SamplerState* NativeDevice8::Sampler(const SamplerKey& key)
{
	auto it = m_samplers.find(key);
	if (it != m_samplers.end())
		return it->second;

	D3D11_SAMPLER_DESC sd = {};
	const bool aniso = key.min == D3DTEXF_ANISOTROPIC || key.mag == D3DTEXF_ANISOTROPIC;
	if (key.min > D3DTEXF_ANISOTROPIC || key.mag > D3DTEXF_ANISOTROPIC || key.mip > D3DTEXF_LINEAR)
		LogOnce("sampler.filter", "texture filter beyond POINT/LINEAR/ANISOTROPIC (min %lu mag %lu mip %lu) is sampled linear",
			(unsigned long)key.min, (unsigned long)key.mag, (unsigned long)key.mip);
	const bool minLinear = key.min >= D3DTEXF_LINEAR;
	const bool magLinear = key.mag >= D3DTEXF_LINEAR;
	const bool mipLinear = key.mip >= D3DTEXF_LINEAR;
	if (aniso)
		sd.Filter = D3D11_FILTER_ANISOTROPIC;
	else
		sd.Filter = (D3D11_FILTER)((minLinear ? 0x10 : 0) | (magLinear ? 0x4 : 0) | (mipLinear ? 0x1 : 0));
	D3D11_TEXTURE_ADDRESS_MODE* modes[3] = { &sd.AddressU, &sd.AddressV, &sd.AddressW };
	for (int i = 0; i < 3; ++i)
	{
		// D3DTEXTUREADDRESS values 1..5 equal D3D11_TEXTURE_ADDRESS_MODE WRAP..MIRROR_ONCE
		const DWORD a = key.address[i];
		*modes[i] = (a >= D3DTADDRESS_WRAP && a <= D3DTADDRESS_MIRRORONCE) ? (D3D11_TEXTURE_ADDRESS_MODE)a : D3D11_TEXTURE_ADDRESS_WRAP;
	}
	float bias = BitsFloat(key.lodBias);
	bias = bias < -16.0f ? -16.0f : (bias > 15.99f ? 15.99f : bias);
	sd.MipLODBias = bias;
	sd.MaxAnisotropy = key.anisotropy < 1 ? 1 : (key.anisotropy > 16 ? 16 : key.anisotropy);
	sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
	ColorToFloat4(key.border, sd.BorderColor);
	sd.MinLOD = (float)key.minLod;
	// D3DTEXF_NONE as the mip filter samples only the most detailed level (D3DTSS_MAXMIPLEVEL / SetLOD)
	sd.MaxLOD = key.mip == D3DTEXF_NONE ? (float)key.minLod : D3D11_FLOAT32_MAX;

	ID3D11SamplerState* s = nullptr;
	HRESULT createResult;
	{
		ProfileScope prof(m_profile, PROF_STATE_CREATE);
		createResult = m_device->CreateSamplerState(&sd, &s);
	}
	if (FAILED(createResult))
	{
		Log("D3D8on11: CreateSamplerState failed");
		s = nullptr;
	}
	m_samplers[key] = s;
	return s;
}

// The colour and alpha operation of one fixed-function stage into the pixel constants; values that are not D3D8 ones
// are logged once.
static void NoteStageOps(const DWORD* t, UINT* colorOp, UINT* alphaOp, UINT* stage)
{
	colorOp[0] = t[D3DTSS_COLOROP];
	colorOp[1] = t[D3DTSS_COLORARG1];
	colorOp[2] = t[D3DTSS_COLORARG2];
	colorOp[3] = t[D3DTSS_COLORARG0];
	alphaOp[0] = t[D3DTSS_ALPHAOP];
	alphaOp[1] = t[D3DTSS_ALPHAARG1];
	alphaOp[2] = t[D3DTSS_ALPHAARG2];
	alphaOp[3] = t[D3DTSS_ALPHAARG0];
	stage[0] = t[D3DTSS_RESULTARG] == D3DTA_TEMP ? D3DTA_TEMP : D3DTA_CURRENT;
	for (DWORD op : { t[D3DTSS_COLOROP], t[D3DTSS_ALPHAOP] })
	{
		// PREMODULATE is not in this device's TextureOpCaps (oracle 0x03FEFFFF), so a D3D8 game cannot rely on it.
		if (op == D3DTOP_PREMODULATE || op > D3DTOP_LERP || op == 0)
		{
			char key[32];
			snprintf(key, sizeof(key), "tss.op.%lu", (unsigned long)op);
			LogOnce(key, "texture stage operation %lu is not implemented; treated as SELECTARG1", (unsigned long)op);
		}
	}
	for (DWORD arg : { t[D3DTSS_COLORARG0], t[D3DTSS_COLORARG1], t[D3DTSS_COLORARG2], t[D3DTSS_ALPHAARG0], t[D3DTSS_ALPHAARG1], t[D3DTSS_ALPHAARG2] })
	{
		if ((arg & D3DTA_SELECTMASK) > D3DTA_TEMP || (arg & ~(DWORD)(D3DTA_SELECTMASK | D3DTA_COMPLEMENT | D3DTA_ALPHAREPLICATE)) != 0)
		{
			char key[32];
			snprintf(key, sizeof(key), "tss.arg.0x%lX", (unsigned long)arg);
			LogOnce(key, "texture stage argument 0x%lX is not a D3D8 value; read as D3DTA_CURRENT", (unsigned long)arg);
		}
	}
}

void NativeDevice8::ApplyPixelState(int legacyTextures, bool pointSprite)
{
	ProfileScope prof(m_profile, PROF_PIXEL_STATE);
	// M10b (G17): nothing this builder reads changed since the last build (TouchPixelState lists the inputs), and what it
	// bound is still bound (m_bound.valid: Present, target changes and other passes clear it), so the result is the same.
	const UINT a2c = m_smallVis.alphaToCoverage ? SmallVisAlphaMode() : 0u;	// small visuals track
	if (m_bound.valid && m_psBuiltSerial == m_psSerial && m_psBuiltLegacyTextures == legacyTextures && m_psBuiltPointSprite == pointSprite && m_psBuiltA2C == a2c)
	{
		++m_psSkips;
		return;
	}
	const unsigned long long serial = m_psSerial;
	bool uploaded = true;
	FFPSConstants& c = *reinterpret_cast<FFPSConstants*>(m_psBuild.data());
	memset(&c, 0, sizeof(c));
	const DWORD* rs = m_renderStates;

	// With a D3D8 pixel shader (port) bound the texture stage operations are not used, but the textures, samplers,
	// texture coordinates and the bump matrices of the stages the shader samples are.
	const bool legacy = legacyTextures >= 0;
	UINT stages = 0;
	if (legacy)
		stages = (UINT)(legacyTextures > 8 ? 8 : legacyTextures);
	else
		while (stages < 8 && m_textureStageStates[stages][D3DTSS_COLOROP] != D3DTOP_DISABLE)
			++stages;

	ID3D11ShaderResourceView* srvs[16] = {};	///< 0..7: 2D textures of the stages, 8..15: cube textures
	ID3D11SamplerState* samplers[8] = {};
	for (UINT s = 0; s < 8; ++s)
	{
		const DWORD* t = m_textureStageStates[s];
		c.bumpMat[s][0] = BitsFloat(t[D3DTSS_BUMPENVMAT00]);
		c.bumpMat[s][1] = BitsFloat(t[D3DTSS_BUMPENVMAT01]);
		c.bumpMat[s][2] = BitsFloat(t[D3DTSS_BUMPENVMAT10]);
		c.bumpMat[s][3] = BitsFloat(t[D3DTSS_BUMPENVMAT11]);
		c.bumpLum[s][0] = BitsFloat(t[D3DTSS_BUMPENVLSCALE]);
		c.bumpLum[s][1] = BitsFloat(t[D3DTSS_BUMPENVLOFFSET]);
	}
	for (UINT s = 0; s < stages; ++s)
	{
		const DWORD* t = m_textureStageStates[s];
		if (!legacy)
			NoteStageOps(t, c.colorOp[s], c.alphaOp[s], c.stage[s]);
		const DWORD ttf = t[D3DTSS_TEXTURETRANSFORMFLAGS];
		if (ttf & D3DTTFF_PROJECTED)
		{
			const DWORD count = ttf & 0xFF;
			c.stage[s][2] = (count >= 2 && count <= 4) ? count : 0;
		}

		IDirect3DBaseTexture8* tex = m_textures[s];
		const D3DRESOURCETYPE type = tex ? tex->GetType() : D3DRTYPE_TEXTURE;
		GpuTexture* gpu = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		if (tex && type != D3DRTYPE_TEXTURE && type != D3DRTYPE_CUBETEXTURE)
		{
			LogOnce("texture.volume", "volume textures are not sampled (never created: CreateVolumeTexture fails, gap G1); the stage counts as having no texture");
		}
		else if (tex)
		{
			gpu = GetGpuTexture(tex);
			srv = gpu ? gpu->SRV() : nullptr;	// (a twin made on a lost device is released here)
			const bool twin = srv && gpu->Twin().current;	// W4 (G59): the twin of the scaled world's size holds its contents
			if (twin)
			{
				srv = gpu->Twin().srv;
				++m_scaleTwinSamples;
			}
			if (!srv)
			{
				LogOnce("texture.nosrv", "a texture without a D3D11 copy (format %s, pool %d) is bound; the stage counts as having no texture",
					gpu ? FormatName(gpu->Format()) : "?", gpu ? (int)gpu->Pool() : -1);
			}
			else if ((twin ? gpu->Twin().texture : gpu->Texture()) == m_targetResource || gpu->Texture() == m_targetDepthResource)
			{
				// M9: D3D8 leaves sampling the texture that is being drawn into undefined; D3D11 would unbind one of the two.
				LogOnce("texture.istarget", "a stage samples the texture that is the current render target or depth surface; the stage counts as having no texture");
				srv = nullptr;
			}
			else if (gpu->Gpu().conv == GpuConv::Depth)
			{
				LogOnce("texture.depth", "a depth texture is sampled: D3D11 returns the depth value, NVIDIA's D3D8 driver a shadow comparison");
			}
		}
		if (!srv)
		{
			// D3D8: a stage that reads its texture without one acts as D3DTOP_DISABLE, so the cascade ends here.
			if (!legacy && StageReadsTexture(t))
			{
				stages = s;
				break;
			}
			continue;
		}
		if (type == D3DRTYPE_CUBETEXTURE)
		{
			srvs[8 + s] = srv;
			c.stage[s][1] = STAGE_CUBE;
		}
		else
		{
			srvs[s] = srv;
			c.stage[s][1] = STAGE_2D;
		}

		SamplerKey key;
		memset(&key, 0, sizeof(key));
		key.address[0] = t[D3DTSS_ADDRESSU];
		key.address[1] = t[D3DTSS_ADDRESSV];
		key.address[2] = t[D3DTSS_ADDRESSW];
		key.mag = t[D3DTSS_MAGFILTER];
		key.min = t[D3DTSS_MINFILTER];
		key.mip = t[D3DTSS_MIPFILTER];
		key.anisotropy = t[D3DTSS_MAXANISOTROPY];
		// IDirect3DBaseTexture8::SetLOD (managed textures only) drops the top levels of the copy the driver sees, and
		// D3DTSS_MAXMIPLEVEL counts from that copy's top level, so the two add up (measured in the M5 self-test: LOD 2 with
		// MAXMIPLEVEL 1 samples level 3 on D3D8).
		const DWORD lod = gpu->Pool() == D3DPOOL_MANAGED ? tex->GetLOD() : 0;
		const DWORD maxMip = t[D3DTSS_MAXMIPLEVEL];
		DWORD minLod = lod + maxMip;
		if (gpu->Levels() > 0 && minLod > gpu->Levels() - 1)
			minLod = gpu->Levels() - 1;
		key.minLod = minLod;
		key.lodBias = t[D3DTSS_MIPMAPLODBIAS];
		if (m_targetScaled)
		{
			// W4: the scaled world adds its mip LOD bias (RemasterWorldSettings.lodBias) to the stage's
			const float bias = BitsFloat(key.lodBias) + m_worldSettings.lodBias;
			memcpy(&key.lodBias, &bias, sizeof(bias));
		}
		key.border = t[D3DTSS_BORDERCOLOR];
		if (!m_lastSampler[s] || !(m_lastSamplerKey[s] == key))
		{
			m_lastSamplerKey[s] = key;
			m_lastSampler[s] = Sampler(key);
		}
		samplers[s] = m_lastSampler[s];
	}

	ColorToFloat4(rs[D3DRS_TEXTUREFACTOR], c.tfactor);
	c.flags[0] = stages;
	m_psStages = stages;
	if (rs[D3DRS_ALPHATESTENABLE] && rs[D3DRS_ALPHAFUNC] != D3DCMP_ALWAYS)
		c.flags[1] = rs[D3DRS_ALPHAFUNC] >= D3DCMP_NEVER && rs[D3DRS_ALPHAFUNC] <= D3DCMP_ALWAYS ? rs[D3DRS_ALPHAFUNC] : 0;
	c.flags[2] = rs[D3DRS_ALPHAREF] & 0xFF;
	c.flags[3] = (rs[D3DRS_SPECULARENABLE] ? PSF_SPECULAR_ADD : 0) | (rs[D3DRS_SHADEMODE] == D3DSHADE_FLAT ? PSF_FLAT : 0)
		| (pointSprite ? PSF_SPRITE : 0) | (a2c ? PSF_A2C : 0);
	// small visuals track (team colour glow, SetCompanionTeamGlow): stage 0's linked glow map, bound at t27
	ID3D11ShaderResourceView* glowSrv = nullptr;
	if (!legacy && !pointSprite && stages > 0 && c.stage[0][1] == STAGE_2D && m_textures[0] && m_textures[0]->GetType() == D3DRTYPE_TEXTURE)
	{
		GpuTexture* d = GetGpuTexture(m_textures[0]);
		IDirect3DBaseTexture8* glow = d ? d->GlowCompanion() : nullptr;
		GpuTexture* g = glow ? GetGpuTexture(glow) : nullptr;
		glowSrv = g ? g->SRV() : nullptr;
		if (glowSrv)
		{
			c.flags[3] |= PSF_TEAMGLOW;
			if (++m_smallVisGlowDraws == 1 || m_smallVisGlowDraws == 20000)
				LogSmallVisSummary();	// proof that it runs (first, then once more)
		}
	}
	for (int i = 0; i < 4; ++i)
		c.missingTexture[i] = MISSING_TEXTURE[i];

	// Fog: table (pixel) fog when D3DRS_FOGTABLEMODE is set, else vertex fog or the specular alpha (vertex shader).
	if (rs[D3DRS_FOGENABLE])
	{
		ColorToFloat4(rs[D3DRS_FOGCOLOR], c.fogColor);
		const DWORD table = rs[D3DRS_FOGTABLEMODE];
		if (table != D3DFOG_NONE)
		{
			const float start = BitsFloat(rs[D3DRS_FOGSTART]), end = BitsFloat(rs[D3DRS_FOGEND]);
			c.fogPS[0] = 2;
			c.fogPS[1] = table <= D3DFOG_LINEAR ? table : D3DFOG_LINEAR;
			// Eye depth (w) with a perspective projection ("W-friendly"), else the depth-buffer z; pre-transformed vertices use z.
			const bool rhw = (m_vertexShader & 1) == 0 && (m_vertexShader & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
			const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
			const bool affine = proj._14 == 0.0f && proj._24 == 0.0f && proj._34 == 0.0f && proj._44 == 1.0f;
			c.fogPS[2] = (!rhw && !affine) ? 1 : 0;
			c.fogParams[0] = start;
			c.fogParams[1] = end;
			c.fogParams[2] = BitsFloat(rs[D3DRS_FOGDENSITY]);
			c.fogParams[3] = FogScale(start, end);
		}
		else
		{
			c.fogPS[0] = 1;
		}
	}

	if (memcmp(m_psBuild.data(), m_psShadow.data(), sizeof(FFPSConstants)) != 0)
	{
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (SUCCEEDED(m_context->Map(m_psConstants11, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			memcpy(mapped.pData, m_psBuild.data(), sizeof(FFPSConstants));
			m_context->Unmap(m_psConstants11, 0);
			m_psShadow.swap(m_psBuild);
			++m_profile.psUploads;
		}
		else
		{
			LogOnce("cb.ps.map", "Map of the pixel constant buffer failed; draws use stale pixel constants until it succeeds");
			uploaded = false;
		}
	}

	for (UINT s = 0; s < stages; ++s)
	{
		for (UINT slot : { s, 8 + s })
		{
			// A shader port samples every stage it uses, so a stage without a texture must not keep an old one bound.
			const bool bindNull = legacy && slot == s && !srvs[slot] && (!m_bound.valid || m_bound.srv[slot] != nullptr);
			if ((srvs[slot] && (!m_bound.valid || m_bound.srv[slot] != srvs[slot])) || bindNull)
			{
				m_context->PSSetShaderResources(slot, 1, &srvs[slot]);
				m_bound.srv[slot] = srvs[slot];
			}
		}
		if (samplers[s] && (!m_bound.valid || m_bound.sampler[s] != samplers[s]))
		{
			m_context->PSSetSamplers(s, 1, &samplers[s]);
			m_bound.sampler[s] = samplers[s];
		}
	}
	if (glowSrv)
		m_context->PSSetShaderResources(27, 1, &glowSrv);	// small visuals track: the team colour glow map (PSF_TEAMGLOW)
	if (uploaded)
	{
		m_psBuiltSerial = serial;
		m_psBuiltLegacyTextures = legacyTextures;
		m_psBuiltPointSprite = pointSprite;
		m_psBuiltA2C = a2c;
	}
}

// ---------------------------------------------------------------------------------------------------
// Output merger and rasteriser

static D3D11_BLEND AlphaBlendFactor(D3D11_BLEND b)
{
	// D3D11 has no colour factors for the alpha channel; D3D8 uses the alpha of the same operand there.
	switch (b)
	{
	case D3D11_BLEND_SRC_COLOR: return D3D11_BLEND_SRC_ALPHA;
	case D3D11_BLEND_INV_SRC_COLOR: return D3D11_BLEND_INV_SRC_ALPHA;
	case D3D11_BLEND_DEST_COLOR: return D3D11_BLEND_DEST_ALPHA;
	case D3D11_BLEND_INV_DEST_COLOR: return D3D11_BLEND_INV_DEST_ALPHA;
	default: return b;
	}
}

static D3D11_BLEND BlendFactor(DWORD b)
{
	// D3DBLEND values 1..11 equal D3D11_BLEND ZERO..SRC_ALPHA_SAT
	if (b >= D3DBLEND_ZERO && b <= D3DBLEND_SRCALPHASAT)
		return (D3D11_BLEND)b;
	return D3D11_BLEND_ONE;
}

void NativeDevice8::ApplyOutputState(bool points)
{
	ProfileScope prof(m_profile, PROF_OUTPUT_STATE);
	const DWORD* rs = m_renderStates;
	// M10b (G17): no render state and no target changed since the last build, and its states are still bound. Perf (A5): the
	// alpha-to-coverage mode is part of the key, as in ApplyPixelState (it also reads the open passes).
	const UINT a2c = m_smallVis.alphaToCoverage ? SmallVisAlphaMode() : 0u;	// small visuals track
	if (m_bound.valid && m_outBuiltSerial == m_outSerial && m_outBuiltPoints == points && m_outBuiltA2C == a2c)
	{
		++m_outSkips;
		if (rs[D3DRS_ZBIAS] & 0xFF)
			++m_biasDraws;
		return;
	}
	const unsigned long long serial = m_outSerial;

	// Blend
	DWORD src = rs[D3DRS_SRCBLEND], dst = rs[D3DRS_DESTBLEND];
	if (src == D3DBLEND_BOTHSRCALPHA)
	{
		src = D3DBLEND_SRCALPHA;
		dst = D3DBLEND_INVSRCALPHA;
	}
	else if (src == D3DBLEND_BOTHINVSRCALPHA)
	{
		src = D3DBLEND_INVSRCALPHA;
		dst = D3DBLEND_SRCALPHA;
	}
	if (src > D3DBLEND_BOTHINVSRCALPHA || dst > D3DBLEND_SRCALPHASAT || src == 0 || dst == 0)
		LogOnce("rs.blendfactor", "blend factors %lu / %lu are not D3D8 values; drawn with ONE", (unsigned long)src, (unsigned long)dst);
	const DWORD op = (rs[D3DRS_BLENDOP] >= D3DBLENDOP_ADD && rs[D3DRS_BLENDOP] <= D3DBLENDOP_MAX) ? rs[D3DRS_BLENDOP] : D3DBLENDOP_ADD;
	DWORD writeMask = rs[D3DRS_COLORWRITEENABLE] & 0xF;
	if (m_targetNoAlpha)
		writeMask &= 0x7;	// an X8 back buffer has no alpha: keep it at 1 (the clear writes 1), as D3D8 reads it
	const bool blend = rs[D3DRS_ALPHABLENDENABLE] != 0;
	const bool coverage = a2c != 0;	// small visuals track: alpha to coverage
	if (!coverage && m_smallVis.alphaToCoverage)
		SmallVisCountA2CMiss();	// summary: why not
	if (coverage && (++m_smallVisA2CDraws == 1 || m_smallVisA2CDraws == 5000))
		LogSmallVisSummary();	// small visuals track: proof that it runs (first draw, then once more)
	const unsigned long long blendKey = (blend ? 1ull : 0ull) | ((unsigned long long)(src & 0xF) << 1) | ((unsigned long long)(dst & 0xF) << 5)
		| ((unsigned long long)op << 9) | ((unsigned long long)writeMask << 12) | (coverage ? 1ull << 16 : 0ull);
	ID3D11BlendState* bs = nullptr;
	auto bit = m_blendStates.find(blendKey);
	if (bit != m_blendStates.end())
	{
		bs = bit->second;
	}
	else
	{
		D3D11_BLEND_DESC bd = {};
		bd.AlphaToCoverageEnable = coverage ? TRUE : FALSE;
		D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
		t.BlendEnable = blend ? TRUE : FALSE;
		t.SrcBlend = BlendFactor(src);
		t.DestBlend = BlendFactor(dst);
		t.BlendOp = (D3D11_BLEND_OP)op;	// D3DBLENDOP 1..5 equal D3D11_BLEND_OP ADD..MAX
		t.SrcBlendAlpha = AlphaBlendFactor(t.SrcBlend);
		t.DestBlendAlpha = AlphaBlendFactor(t.DestBlend);
		t.BlendOpAlpha = t.BlendOp;
		t.RenderTargetWriteMask = (UINT8)writeMask;	// D3DCOLORWRITEENABLE bits equal D3D11_COLOR_WRITE_ENABLE bits
		HRESULT createResult;
		{
			ProfileScope prof(m_profile, PROF_STATE_CREATE);
			createResult = m_device->CreateBlendState(&bd, &bs);
		}
		if (FAILED(createResult))
		{
			Log("D3D8on11: CreateBlendState failed (key 0x%llX)", blendKey);
			bs = nullptr;
		}
		m_blendStates[blendKey] = bs;
	}
	const UINT sampleMask = rs[D3DRS_MULTISAMPLEMASK];
	if (!m_bound.valid || m_bound.blend != bs || m_bound.sampleMask != sampleMask)
	{
		m_context->OMSetBlendState(bs, nullptr, sampleMask);
		m_bound.blend = bs;
		m_bound.sampleMask = sampleMask;
	}

	// Depth and stencil (D3DCMPFUNC and D3DSTENCILOP values equal the D3D11 ones)
	// M9: the depth surface BindTargets bound for the current render target (the D3D8 one, or a substitute)
	const bool depthBound = m_targetDSV != nullptr;
	const bool zEnable = depthBound && rs[D3DRS_ZENABLE] != D3DZB_FALSE;
	const bool stencil = depthBound && rs[D3DRS_STENCILENABLE] != 0;
	auto cmp = [](DWORD f) { return (f >= D3DCMP_NEVER && f <= D3DCMP_ALWAYS) ? f : (DWORD)D3DCMP_ALWAYS; };
	auto sop = [](DWORD o) { return (o >= D3DSTENCILOP_KEEP && o <= D3DSTENCILOP_DECR) ? o : (DWORD)D3DSTENCILOP_KEEP; };
	unsigned long long depthKey = (zEnable ? 1ull : 0ull) | ((rs[D3DRS_ZWRITEENABLE] ? 1ull : 0ull) << 1) | ((unsigned long long)cmp(rs[D3DRS_ZFUNC]) << 2);
	if (stencil)
	{
		depthKey |= 1ull << 6;
		depthKey |= (unsigned long long)sop(rs[D3DRS_STENCILFAIL]) << 7;
		depthKey |= (unsigned long long)sop(rs[D3DRS_STENCILZFAIL]) << 11;
		depthKey |= (unsigned long long)sop(rs[D3DRS_STENCILPASS]) << 15;
		depthKey |= (unsigned long long)cmp(rs[D3DRS_STENCILFUNC]) << 19;
		depthKey |= (unsigned long long)(rs[D3DRS_STENCILMASK] & 0xFF) << 23;
		depthKey |= (unsigned long long)(rs[D3DRS_STENCILWRITEMASK] & 0xFF) << 31;
	}
	ID3D11DepthStencilState* ds = nullptr;
	auto dit = m_depthStates.find(depthKey);
	if (dit != m_depthStates.end())
	{
		ds = dit->second;
	}
	else
	{
		D3D11_DEPTH_STENCIL_DESC dd = {};
		dd.DepthEnable = zEnable ? TRUE : FALSE;
		dd.DepthWriteMask = rs[D3DRS_ZWRITEENABLE] ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
		dd.DepthFunc = (D3D11_COMPARISON_FUNC)cmp(rs[D3DRS_ZFUNC]);
		dd.StencilEnable = stencil ? TRUE : FALSE;
		dd.StencilReadMask = (UINT8)(rs[D3DRS_STENCILMASK] & 0xFF);
		dd.StencilWriteMask = (UINT8)(rs[D3DRS_STENCILWRITEMASK] & 0xFF);
		dd.FrontFace.StencilFailOp = (D3D11_STENCIL_OP)sop(rs[D3DRS_STENCILFAIL]);
		dd.FrontFace.StencilDepthFailOp = (D3D11_STENCIL_OP)sop(rs[D3DRS_STENCILZFAIL]);
		dd.FrontFace.StencilPassOp = (D3D11_STENCIL_OP)sop(rs[D3DRS_STENCILPASS]);
		dd.FrontFace.StencilFunc = (D3D11_COMPARISON_FUNC)cmp(rs[D3DRS_STENCILFUNC]);
		dd.BackFace = dd.FrontFace;	// D3D8 has one-sided stencil
		HRESULT createResult;
		{
			ProfileScope prof(m_profile, PROF_STATE_CREATE);
			createResult = m_device->CreateDepthStencilState(&dd, &ds);
		}
		if (FAILED(createResult))
		{
			Log("D3D8on11: CreateDepthStencilState failed (key 0x%llX)", depthKey);
			ds = nullptr;
		}
		m_depthStates[depthKey] = ds;
	}
	// W3c (G53): into the HDR world target with MSAA a blend gets the 8-bit target's rule (d3d8on11_world.cpp); with every key
	// at its default WORLD is never drawn into a separate target, so this is one test
	m_outMsaaBlend = false;
	if (m_worldActive)
	{
		const bool stencilWrites = stencil && (rs[D3DRS_STENCILWRITEMASK] & 0xFF) != 0
			&& (sop(rs[D3DRS_STENCILFAIL]) != D3DSTENCILOP_KEEP || sop(rs[D3DRS_STENCILZFAIL]) != D3DSTENCILOP_KEEP || sop(rs[D3DRS_STENCILPASS]) != D3DSTENCILOP_KEEP);
		m_outMsaaBlend = WorldMsaaBlendWanted(blend, src, dst, op, stencil, zEnable && rs[D3DRS_ZWRITEENABLE] != 0, stencilWrites, points)
			&& (sampleMask & ((1u << m_sampleCount) - 1u)) == ((1u << m_sampleCount) - 1u);
		m_outMsaaWriteMask = writeMask;
	}
	const UINT stencilRef = rs[D3DRS_STENCILREF] & 0xFF;
	if (!m_bound.valid || m_bound.depth != ds || m_bound.stencilRef != stencilRef)
	{
		m_context->OMSetDepthStencilState(ds, stencilRef);
		m_bound.depth = ds;
		m_bound.stencilRef = stencilRef;
	}
	if (!m_bound.valid || m_bound.rtv != m_targetRTV || m_bound.dsv != m_targetDSV)
	{
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
		m_bound.rtv = m_targetRTV;
		m_bound.dsv = m_targetDSV;
		m_shadowCasterTargetBound = false;	// W5/F5 chunk 4: the shadow map of a cast-only run is no longer bound
	}

	// Rasteriser: D3DCULL_CCW culls counter-clockwise triangles, D3D11's default front face is clockwise. Points are never
	// culled (gs_point draws them as quads).
	const DWORD cull = points ? (DWORD)D3DCULL_NONE : rs[D3DRS_CULLMODE];
	const DWORD fill = rs[D3DRS_FILLMODE] == D3DFILL_WIREFRAME ? 1u : 0u;
	// D3DRS_ZBIAS (M7, measured in the self-test on this PC's D3D8 driver): a ZBIAS of n moves the depth towards the
	// viewer by n units of the 24-bit depth buffer plus n / 4 times the polygon's depth slope max(|dz/dx|, |dz/dy|) per
	// pixel, which is D3D11's DepthBias = -n and SlopeScaledDepthBias = -n / 4 (no clamp).
	const DWORD zbias = rs[D3DRS_ZBIAS] & 0xFF;
	if (zbias)
		++m_biasDraws;
	// W4: in the scaled world a polygon's depth slope per pixel is 1 / s of its slope per back-buffer pixel, so the slope part
	// is multiplied by s to move the depth by the same amount as at the back buffer's size (decals keep their margin).
	float slopeScale = 1.0f;
	if (zbias && m_targetScaled)
		slopeScale = (float)m_worldScaledWidth / (float)m_pp.BackBufferWidth;
	DWORD slopeBits = 0;
	if (slopeScale != 1.0f)
		memcpy(&slopeBits, &slopeScale, sizeof(slopeBits));
	const unsigned long long rasterKey = (cull & 3) | (fill << 2) | ((unsigned long long)zbias << 3) | ((unsigned long long)slopeBits << 32);
	ID3D11RasterizerState* rasterState = nullptr;
	auto rit = m_rasterStates.find(rasterKey);
	if (rit != m_rasterStates.end())
	{
		rasterState = rit->second;
	}
	else
	{
		D3D11_RASTERIZER_DESC rd = {};
		rd.FillMode = fill ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
		rd.CullMode = cull == D3DCULL_CW ? D3D11_CULL_FRONT : (cull == D3DCULL_CCW ? D3D11_CULL_BACK : D3D11_CULL_NONE);
		rd.FrontCounterClockwise = FALSE;
		rd.DepthClipEnable = TRUE;
		rd.MultisampleEnable = TRUE;
		rd.DepthBias = -(INT)zbias;
		rd.SlopeScaledDepthBias = -0.25f * (float)zbias * slopeScale;
		rd.DepthBiasClamp = 0.0f;
		HRESULT createResult;
		{
			ProfileScope prof(m_profile, PROF_STATE_CREATE);
			createResult = m_device->CreateRasterizerState(&rd, &rasterState);
		}
		if (FAILED(createResult))
		{
			Log("D3D8on11: CreateRasterizerState failed");
			rasterState = nullptr;
		}
		m_rasterStates[rasterKey] = rasterState;
	}
	if (!m_bound.valid || m_bound.raster != rasterState)
	{
		m_context->RSSetState(rasterState);
		m_bound.raster = rasterState;
	}
	m_outBuiltSerial = serial;
	m_outBuiltPoints = points;
	m_outBuiltA2C = a2c;
}

// ---------------------------------------------------------------------------------------------------
// Draw preparation

bool NativeDevice8::PrepareDraw(D3DPRIMITIVETYPE type, UINT primitiveCount)
{
	ProfileScope prof(m_profile, PROF_PREPARE);
	struct InPrepare	// Phase 7 perf (P3): BeforeGpuResourceWrite does not run the recorded casters in here
	{
		bool& flag;
		explicit InPrepare(bool& f) : flag(f) { flag = true; }
		~InPrepare() { flag = false; }
	} inPrepare(m_inPrepareDraw);
	if (m_lost)
	{
		++m_lostDraws;	// device loss: draws are dropped until Reset (see TestCooperativeLevel)
		return false;
	}
	if (!m_drawReady || primitiveCount == 0 || VertexCount(type, primitiveCount) == 0)
	{
		Skip(SKIP_NOT_READY);
		return false;
	}
	if (!m_targetRTV)
	{
		// M9: render targets are bound by BindTargets; a target without a D3D11 view (its texture could not be created,
		// logged there) cannot be drawn into.
		LogOnce("draw.rendertarget", "the render target has no D3D11 view; its draws are skipped");
		Skip(SKIP_RENDER_TARGET);
		return false;
	}
	if (m_phEnabled)
		PixelHistoryDraw(type, primitiveCount);	// testing aid -d3d11PixelHistory (rebinds: m_bound is invalidated)
	const DWORD fvf = m_vertexShader;
	LegacyShader* legacyVS = nullptr;
	LegacyShader* legacyPS = nullptr;
	if (fvf & 1)
	{
		// Programmable vertex shader (odd handles): a port from the legacy shader registry, else the draw is skipped.
		legacyVS = FindLegacyShader(false, fvf);
		if (!legacyVS)
		{
			char key[48];
			snprintf(key, sizeof(key), "draw.vertexshader.%lu", (unsigned long)fvf);
			auto it = m_vertexShaderFunctions.find(fvf);
			const unsigned long long hash = it != m_vertexShaderFunctions.end() ? HashShaderTokens(it->second.data(), nullptr) : 0;
			LogOnce(key, "vertex shader %016llX (handle %lu) has no port in the legacy shader registry; its draws are skipped", hash, (unsigned long)fvf);
			Skip(SKIP_VERTEX_SHADER);
			return false;
		}
	}
	if (m_pixelShader)
	{
		legacyPS = FindLegacyShader(true, m_pixelShader);
		if (!legacyPS)
		{
			char key[48];
			snprintf(key, sizeof(key), "draw.pixelshader.%lu", (unsigned long)m_pixelShader);
			auto it = m_pixelShaderFunctions.find(m_pixelShader);
			const unsigned long long hash = it != m_pixelShaderFunctions.end() ? HashShaderTokens(it->second.data(), nullptr) : 0;
			LogOnce(key, "pixel shader %016llX (handle %lu) has no port in the legacy shader registry; drawn with the fixed-function texture stages",
				hash, (unsigned long)m_pixelShader);
			++m_pixelShaderFallbackDraws;
		}
	}
	if (m_viewport.Width == 0 || m_viewport.Height == 0)
	{
		Skip(SKIP_VIEWPORT);
		return false;
	}
	ID3D11InputLayout* layout = legacyVS ? legacyVS->layout : InputLayout(fvf);
	if (!layout)
	{
		Skip(SKIP_NOT_READY);
		return false;
	}
	// F6: a marked particle draw in an armed PARTICLES pass (the depth it fades against is made at the first one; that pass
	// rebinds, so it comes before anything here is bound). Off, this is the only test.
	const UINT softKind = (m_softArmed && m_softClass != 0) ? SoftDrawKind(type, fvf, legacyVS != nullptr || legacyPS != nullptr) : 0u;
	// F8: a marked water draw in an armed WATER pass (its depth and colour copies are made at the first one, which rebinds, so
	// it comes before anything here is bound). Off, this is the only test.
	const UINT waterKind = (m_waterArmed && m_waterDrawKind != 0) ? WaterDrawKind(legacyVS == nullptr ? legacyPS : nullptr) : 0u;

	if (!m_bound.valid)
	{
		ID3D11Buffer* vsBuffers[3] = { m_vsConstants11, m_vsLegacyConstants11, m_vsMatrices11 };
		ID3D11Buffer* psBuffers[2] = { m_psConstants11, m_psLegacyConstants11 };
		m_context->VSSetConstantBuffers(0, 3, vsBuffers);
		m_context->PSSetConstantBuffers(0, 2, psBuffers);
		m_context->GSSetConstantBuffers(0, 1, &m_vsConstants11);	// the geometry shaders read the vertex constants
		const UINT stride = DEFAULTS_SIZE, offset = 0;
		m_context->IASetVertexBuffers(1, 1, &m_vertexDefaults, &stride, &offset);
		m_bound.vb = nullptr;	// stream 0 and the index buffer are bound by the draw call after this
		m_bound.ib = nullptr;
		// Every sampler slot the shader declares gets a sampler (the debug layer warns about empty slots); the stages
		// in use replace theirs below. Texture slots of unused stages are never sampled.
		ID3D11SamplerState* samplers[8];
		for (int i = 0; i < 8; ++i)
		{
			samplers[i] = m_defaultSampler;
			m_bound.sampler[i] = m_defaultSampler;
		}
		for (int i = 0; i < 16; ++i)
			m_bound.srv[i] = nullptr;
		m_context->PSSetSamplers(0, 8, samplers);
	}
	if (!m_bound.valid || m_bound.layout != layout)
	{
		m_context->IASetInputLayout(layout);
		m_bound.layout = layout;
	}
	ID3D11VertexShader* vs = legacyVS ? legacyVS->vs : m_ffVS;
	// F7 chunk 2: a lit, textured, opaque mesh draw of an armed OPAQUE pass gets the normal-mapped twin (vs_main_nm, ps_main_nm*).
	// Off, this is the only test.
	bool nmDraw = false;
	ID3D11PixelShader* nmTerrainPS = nullptr;	// F7 chunk 3: the base terrain's (3b: or a road port's) twin in an armed TERRAIN pass
	bool nmDetailFF = false;	// F7 chunk 3b: terrain detail through the fixed-function stages
	if (m_nmArmed && m_nmTerrainPass)
	{
		bool wrap = false;
		for (UINT s = 0; s < 8 && !wrap; ++s)
			wrap = StageWrapMask(s) != 0;
		nmTerrainPS = NmTerrainShader(type, fvf, legacyVS, legacyPS, wrap, &nmDetailFF);
		if (nmTerrainPS || nmDetailFF)
		{
			vs = m_nmVS;
			m_nmTerrainPrimitives += primitiveCount;
		}
	}
	else if (m_nmArmed)
	{
		bool wrap = false;
		for (UINT s = 0; s < 8 && !wrap; ++s)
			wrap = StageWrapMask(s) != 0;
		nmDraw = NmDrawWanted(type, fvf, legacyVS != nullptr || legacyPS != nullptr, wrap);
		if (nmDraw)
		{
			vs = m_nmVS;
			m_nmPrimitives += primitiveCount;
		}
	}
	if (!m_bound.valid || m_bound.vs != vs)
	{
		m_context->VSSetShader(vs, nullptr, 0);
		m_bound.vs = vs;
	}
	if (legacyVS || legacyPS)
		++m_legacyDraws;
	m_drawLegacyVS = legacyVS;	// W5/F5 chunk 2: the shadow map's caster rule

	// M7: geometry shaders for point lists (sizes and sprites, gs_point) and for D3DRS_WRAPn on triangles (gs_wrap). They
	// read the fixed-function vertex shader's output, so a ported D3D8 vertex shader draws without them (logged).
	ID3D11GeometryShader* gs = nullptr;
	if (type == D3DPT_POINTLIST)
	{
		gs = m_ffGSPoint;
	}
	else if (type >= D3DPT_TRIANGLELIST)
	{
		for (UINT s = 0; s < 8 && !gs; ++s)
			if (StageWrapMask(s))
				gs = m_ffGSWrap;
	}
	if (legacyVS)
	{
		if (gs)
			LogOnce("draw.gs.legacyvs", "a point list or D3DRS_WRAPn with a ported D3D8 vertex shader is drawn without point sizes / wrapping");
		if (m_renderStates[D3DRS_CLIPPLANEENABLE] & 0xFF)
			LogOnce("draw.clip.legacyvs", "user clip planes with a ported D3D8 vertex shader are ignored");
		gs = nullptr;
	}
	else if ((m_renderStates[D3DRS_CLIPPLANEENABLE] & 0xFF) && (fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW)
	{
		++m_clipPlaneDraws;
	}
	if (gs == m_ffGSPoint && gs)
		++m_pointDraws;
	else if (gs)
		++m_wrapDraws;
	if (!m_bound.valid || m_bound.gs != gs)
	{
		m_context->GSSetShader(gs, nullptr, 0);
		m_bound.gs = gs;
	}
	SetTopology(Topology(type));

	D3D11_VIEWPORT vp;
	vp.TopLeftX = (float)m_viewport.X;
	vp.TopLeftY = (float)m_viewport.Y;
	vp.Width = (float)m_viewport.Width;
	vp.Height = (float)m_viewport.Height;
	vp.MinDepth = m_viewport.MinZ < 0.0f ? 0.0f : (m_viewport.MinZ > 1.0f ? 1.0f : m_viewport.MinZ);
	vp.MaxDepth = m_viewport.MaxZ < vp.MinDepth ? vp.MinDepth : (m_viewport.MaxZ > 1.0f ? 1.0f : m_viewport.MaxZ);
	if (m_targetScaled)
	{
		// W4: the scaled world. Only the D3D11 viewport grows; the vertex constants keep the D3D8 viewport, so XYZRHW
		// positions, point sizes and the half-pixel offset keep their place in the picture (d3d8on11_world.cpp).
		const double sx = (double)m_worldScaledWidth / m_pp.BackBufferWidth, sy = (double)m_worldScaledHeight / m_pp.BackBufferHeight;
		vp.TopLeftX = (float)(m_viewport.X * sx);
		vp.TopLeftY = (float)(m_viewport.Y * sy);
		vp.Width = (float)(m_viewport.Width * sx);
		vp.Height = (float)(m_viewport.Height * sy);
	}
	// F9: TAA's sub-pixel jitter, for projected draws into the world's target with the scene's depth buffer, from TERRAIN's
	// begin until TAA runs at TRANSLUCENT's begin. Only the D3D11 viewport moves (no matrix, shader or constant), so every vertex
	// path moves alike; XYZRHW draws (screen quads) keep their pixels. Off, this test is all.
	if (m_taaJitterActive && (legacyVS != nullptr || (fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW) && TaaTargetOk())	// chunk 4: also the scaled world (scaled pixels)
	{
		vp.TopLeftX += m_taaJitter[0];
		vp.TopLeftY += m_taaJitter[1];
		++m_taaJitteredDraws;
	}
	if (!m_bound.valid || memcmp(&vp, &m_bound.viewport, sizeof(vp)) != 0)
	{
		m_context->RSSetViewports(1, &vp);
		m_bound.viewport = vp;
	}

	// A vertex shader port still reads the viewport constants (half-pixel offset) of the fixed-function constants.
	ApplyVertexConstants(legacyVS ? (DWORD)D3DFVF_XYZ : fvf);
	if (legacyVS)
		UploadLegacyConstants(true);
	ApplyOutputState(type == D3DPT_POINTLIST);
	ApplyPixelState(legacyPS ? (int)legacyPS->entry->textures : -1, gs == m_ffGSPoint && gs && m_renderStates[D3DRS_POINTSPRITEENABLE]);
	// M10b (G44): the fixed-function pixel shader variant for the number of active stages ApplyPixelState found
	ID3D11PixelShader* ps = legacyPS ? legacyPS->ps : (m_psStages <= 1 ? m_ffPS1 : (m_psStages == 2 ? m_ffPS2 : m_ffPS));
	if (softKind)
	{
		// F6: the same cascade, faded by the distance to the scene behind the particle (b7, t20)
		ps = m_psStages <= 1 ? m_ffPSSoft1 : (m_psStages == 2 ? m_ffPSSoft2 : m_ffPSSoft);
		SoftBind(softKind);
		// fx track: lit smoke and dust (b13); off or not an alpha-blended billboard / volume, the soft shader stays
		if (m_fxArmed)
		{
			if (ID3D11PixelShader* lit = FxDrawShader(softKind))
			{
				ps = lit;
				FxBind();
			}
		}
	}
	if (nmDraw || nmDetailFF)
	{
		// F7 chunk 2: the same cascade with the per-pixel lighting delta (b10 the vertex constants, b11, t24); 3b: in its terrain
		// mode for terrain detail (the terrain lights, b11)
		ps = m_psStages <= 1 ? m_nmPS1 : (m_psStages == 2 ? m_nmPS2 : m_nmPS);
		NmBind();
	}
	if (nmTerrainPS)
	{
		// F7 chunk 3: the terrain port with the per-pixel lighting delta for the terrain lights (b11)
		ps = nmTerrainPS;
		NmBind();
	}
	if (waterKind)
	{
		// F8: the new water shader in place of the classic one (same vertices, textures, depth test and shroud); its own blend
		ps = m_waterPS[waterKind - 1];
		WaterBind(waterKind);
	}
	if (!m_bound.valid || m_bound.ps != ps)
	{
		m_context->PSSetShader(ps, nullptr, 0);
		m_bound.ps = ps;
	}
	if (m_profile.enabled)
		WarmNoteBound(vs, gs, ps, layout);	// prewarm 2: -d3d11Profile's first-use file
	if (legacyPS)
	{
		UploadLegacyConstants(false, legacyPS->entry->clampConstants);
		NoteUnboundStages(*legacyPS);
	}
	m_bound.valid = true;
	++m_draws;
	if (m_renderTarget != m_backBuffer)
		++m_targetDraws;
	return true;
}

void NativeDevice8::SetTopology(D3D11_PRIMITIVE_TOPOLOGY topology)
{
	if (!m_bound.valid || m_bound.topology != topology)
	{
		m_context->IASetPrimitiveTopology(topology);
		m_bound.topology = topology;
	}
}

void NativeDevice8::BindVertexBuffer(ID3D11Buffer* vb, UINT stride, UINT offset)
{
	// The cache compares pointers: safe, because the context holds a reference to what is bound.
	if (m_bound.vb != vb || m_bound.vbStride != stride || m_bound.vbOffset != offset)
	{
		m_context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
		m_bound.vb = vb;
		m_bound.vbStride = stride;
		m_bound.vbOffset = offset;
	}
}

void NativeDevice8::BindIndexBuffer(ID3D11Buffer* ib, DXGI_FORMAT format, UINT offset)
{
	if (m_bound.ib != ib || m_bound.ibFormat != format || m_bound.ibOffset != offset)
	{
		m_context->IASetIndexBuffer(ib, format, offset);
		m_bound.ib = ib;
		m_bound.ibFormat = format;
		m_bound.ibOffset = offset;
	}
}

bool NativeDevice8::RingAppend(RingBuffer& ring, const void* data, UINT bytes, UINT align, UINT& offset)
{
	if (!ring.buffer || bytes == 0)
		return false;
	if (bytes > ring.size)
	{
		// Grow (power of two above the request)
		UINT size = ring.size;
		while (size < bytes)
			size *= 2;
		D3D11_BUFFER_DESC rd = {};
		rd.Usage = D3D11_USAGE_DYNAMIC;
		rd.BindFlags = ring.bind;
		rd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		rd.ByteWidth = size;
		ID3D11Buffer* b = nullptr;
		if (FAILED(m_device->CreateBuffer(&rd, nullptr, &b)))
			return false;
		if (m_bound.vb == ring.buffer)
			m_bound.vb = nullptr;
		if (m_bound.ib == ring.buffer)
			m_bound.ib = nullptr;
		SafeRelease(ring.buffer);
		ring.buffer = b;
		ring.size = size;
		ring.pos = size;
		Log("D3D8on11: ring buffer grown to %u bytes", size);
	}
	UINT pos = (ring.pos + align - 1) / align * align;
	D3D11_MAP mode = D3D11_MAP_WRITE_NO_OVERWRITE;
	if (pos + bytes > ring.size)
	{
		pos = 0;
		mode = D3D11_MAP_WRITE_DISCARD;
	}
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(m_context->Map(ring.buffer, 0, mode, 0, &mapped)))
	{
		LogOnce("ring.map", "Map of a ring buffer failed; the draw is skipped");
		return false;
	}
	memcpy((unsigned char*)mapped.pData + pos, data, bytes);
	m_context->Unmap(ring.buffer, 0);
	ring.pos = pos + bytes;
	offset = pos;
	return true;
}

bool NativeDevice8::DrawFan(UINT primitiveCount, const void* indices, bool index32, UINT firstVertex, INT baseVertex)
{
	// D3D11 has no triangle fans: (0, i + 1, i + 2) as a list. indices == null: non-indexed, vertices from firstVertex.
	const UINT count = primitiveCount * 3;
	const UINT size = index32 ? 4 : 2;
	m_fanScratch.resize((size_t)count * size);
	for (UINT i = 0; i < primitiveCount; ++i)
	{
		UINT v[3];
		if (indices)
		{
			for (int k = 0; k < 3; ++k)
			{
				const UINT src = k == 0 ? 0 : i + k;
				v[k] = index32 ? static_cast<const UINT*>(indices)[src] : static_cast<const WORD*>(indices)[src];
			}
		}
		else
		{
			v[0] = firstVertex;
			v[1] = firstVertex + i + 1;
			v[2] = firstVertex + i + 2;
		}
		for (int k = 0; k < 3; ++k)
		{
			if (index32)
				reinterpret_cast<UINT*>(m_fanScratch.data())[i * 3 + k] = v[k];
			else
				reinterpret_cast<WORD*>(m_fanScratch.data())[i * 3 + k] = (WORD)v[k];
		}
	}
	UINT offset = 0;
	if (!RingAppend(m_ringIB, m_fanScratch.data(), count * size, 4, offset))
		return false;
	BindIndexBuffer(m_ringIB.buffer, index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
	m_context->DrawIndexed(count, offset / size, baseVertex);
	return true;
}

// ---------------------------------------------------------------------------------------------------
// IDirect3DDevice8 draw calls

HRESULT NativeDevice8::DrawPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount)
{
	ProfileScope prof(m_profile, PROF_DRAW);
	FirstUseProbe firstUse(*this);	// prewarm 2: -d3d11Profile only
	TraceCall(M_Dev_DrawPrimitive);
	TraceDraw(M_Dev_DrawPrimitive, PrimitiveType, PrimitiveCount);
	VertexBuffer8* vb = static_cast<VertexBuffer8*>(m_streams[0]);
	if (!vb || !vb->Gpu().Buffer())
	{
		Skip(SKIP_NO_STREAM);
		return D3D_OK;
	}
	if (!PrepareDraw(PrimitiveType, PrimitiveCount))
		return D3D_OK;
	BindVertexBuffer(vb->Gpu().Buffer(), m_streamStrides[0], 0);
	if (m_shadowCasterMode == 2u && ShadowCastOnly(PrimitiveType, false, VertexCount(PrimitiveType, PrimitiveCount), StartVertex, 0))
		return D3D_OK;	// W5/F5 chunk 4: a cast-only draw (nothing into the target)
	MsaaRunBeforeDraw(PrimitiveType == D3DPT_TRIANGLEFAN);	// G64 chunk 3: closes the open run unless this draw joins it
	if (PrimitiveType == D3DPT_TRIANGLEFAN)
	{
		const bool index32 = StartVertex + PrimitiveCount + 2 > 0xFFFF;
		DrawFan(PrimitiveCount, nullptr, index32, StartVertex, 0);
		if (m_outMsaaBlend)
			++m_msaaBlendSkipped;	// W3c: a fan stays per sample
	}
	else
	{
		m_context->Draw(VertexCount(PrimitiveType, PrimitiveCount), StartVertex);
		if (m_outMsaaBlend)
			WorldMsaaBlendAfterDraw(false, VertexCount(PrimitiveType, PrimitiveCount), StartVertex, 0);	// W3c (G53)
		if (m_shadowArmed)
			ShadowCasterAfterDraw(PrimitiveType, false, VertexCount(PrimitiveType, PrimitiveCount), StartVertex, 0);	// W5/F5 chunk 2
		if (m_aoArmed)
			AoAfterDraw(false, VertexCount(PrimitiveType, PrimitiveCount), StartVertex, 0);	// F4 chunk 2
		if (m_taaJitterActive)
			TaaObjectAfterDraw(PrimitiveType, false, VertexCount(PrimitiveType, PrimitiveCount), StartVertex, 0, true);	// F9 chunk 3: a moving mesh into the velocity target
	}
	return D3D_OK;
}

HRESULT NativeDevice8::DrawIndexedPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT minIndex, UINT NumVertices, UINT startIndex, UINT primCount)
{
	ProfileScope prof(m_profile, PROF_DRAW);
	FirstUseProbe firstUse(*this);	// prewarm 2: -d3d11Profile only
	TraceCall(M_Dev_DrawIndexedPrimitive);
	TraceDraw(M_Dev_DrawIndexedPrimitive, PrimitiveType, primCount);
	VertexBuffer8* vb = static_cast<VertexBuffer8*>(m_streams[0]);
	IndexBuffer8* ib = static_cast<IndexBuffer8*>(m_indices);
	if (!vb || !vb->Gpu().Buffer())
	{
		Skip(SKIP_NO_STREAM);
		return D3D_OK;
	}
	if (!ib || !ib->Gpu().Buffer())
	{
		Skip(SKIP_NO_INDICES);
		return D3D_OK;
	}
	if (!PrepareDraw(PrimitiveType, primCount))
		return D3D_OK;
	BindVertexBuffer(vb->Gpu().Buffer(), m_streamStrides[0], 0);
	const bool index32 = ib->Format() == D3DFMT_INDEX32;
	if (m_shadowCasterMode == 2u)
	{
		// W5/F5 chunk 4: a cast-only draw (nothing into the target)
		if (PrimitiveType != D3DPT_TRIANGLEFAN)
			BindIndexBuffer(ib->Gpu().Buffer(), index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
		ShadowCastOnly(PrimitiveType, true, VertexCount(PrimitiveType, primCount), startIndex, (INT)m_baseVertexIndex);
		return D3D_OK;
	}
	MsaaRunBeforeDraw(PrimitiveType == D3DPT_TRIANGLEFAN);	// G64 chunk 3
	if (PrimitiveType == D3DPT_TRIANGLEFAN)
	{
		const std::vector<unsigned char>& data = ib->Gpu().Data();
		const size_t first = (size_t)startIndex * (index32 ? 4 : 2);
		if (first + (size_t)(primCount + 2) * (index32 ? 4 : 2) <= data.size())
		{
			DrawFan(primCount, data.data() + first, index32, 0, (INT)m_baseVertexIndex);
			if (m_outMsaaBlend)
				++m_msaaBlendSkipped;	// W3c: a fan stays per sample
		}
		else
			LogOnce("draw.fan.range", "an indexed triangle fan reads past the end of its index buffer; the draw is dropped");
		return D3D_OK;
	}
	BindIndexBuffer(ib->Gpu().Buffer(), index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
	m_context->DrawIndexed(VertexCount(PrimitiveType, primCount), startIndex, (INT)m_baseVertexIndex);
	if (m_outMsaaBlend)
		WorldMsaaBlendAfterDraw(true, VertexCount(PrimitiveType, primCount), startIndex, (INT)m_baseVertexIndex);	// W3c (G53)
	if (m_shadowArmed)
		ShadowCasterAfterDraw(PrimitiveType, true, VertexCount(PrimitiveType, primCount), startIndex, (INT)m_baseVertexIndex);	// W5/F5 chunk 2
	if (m_aoArmed)
		AoAfterDraw(true, VertexCount(PrimitiveType, primCount), startIndex, (INT)m_baseVertexIndex);	// F4 chunk 2
	if (m_taaJitterActive)
		TaaObjectAfterDraw(PrimitiveType, true, VertexCount(PrimitiveType, primCount), startIndex, (INT)m_baseVertexIndex, true);	// F9 chunk 3: a moving mesh into the velocity target
	return D3D_OK;
}

HRESULT NativeDevice8::DrawPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT PrimitiveCount, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride)
{
	ProfileScope prof(m_profile, PROF_DRAW);
	FirstUseProbe firstUse(*this);	// prewarm 2: -d3d11Profile only
	TraceCall(M_Dev_DrawPrimitiveUP);
	TraceDraw(M_Dev_DrawPrimitiveUP, PrimitiveType, PrimitiveCount);
	const UINT vertices = VertexCount(PrimitiveType, PrimitiveCount);
	if (pVertexStreamZeroData && VertexStreamZeroStride && vertices && PrepareDraw(PrimitiveType, PrimitiveCount))
	{
		UINT offset = 0;
		if (RingAppend(m_ringVB, pVertexStreamZeroData, vertices * VertexStreamZeroStride, 16, offset))
		{
			BindVertexBuffer(m_ringVB.buffer, VertexStreamZeroStride, offset);
			if (m_shadowCasterMode == 2u && ShadowCastOnly(PrimitiveType, false, vertices, 0, 0))
			{
				// W5/F5 chunk 4: a cast-only draw (nothing into the target)
			}
			else
			{
			MsaaRunBeforeDraw(PrimitiveType == D3DPT_TRIANGLEFAN);	// G64 chunk 3
			if (PrimitiveType == D3DPT_TRIANGLEFAN)
			{
				DrawFan(PrimitiveCount, nullptr, vertices > 0xFFFF, 0, 0);
				if (m_outMsaaBlend)
					++m_msaaBlendSkipped;	// W3c: a fan stays per sample
			}
			else
			{
				m_context->Draw(vertices, 0);
				if (m_outMsaaBlend)
					WorldMsaaBlendAfterDraw(false, vertices, 0, 0);	// W3c (G53)
				if (m_shadowArmed)
					ShadowCasterAfterDraw(PrimitiveType, false, vertices, 0, 0);	// W5/F5 chunk 2
				if (m_aoArmed)
					AoAfterDraw(false, vertices, 0, 0);	// F4 chunk 2
				if (m_taaJitterActive)
					TaaObjectAfterDraw(PrimitiveType, false, vertices, 0, 0);	// F9 chunk 3: a moving mesh into the velocity target
			}
			}
		}
	}
	// D3D8: DrawPrimitiveUP leaves stream 0 unset
	SafeRelease(m_streams[0]);
	m_streamStrides[0] = 0;
	return D3D_OK;
}

HRESULT NativeDevice8::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertexIndices, UINT PrimitiveCount, CONST void* pIndexData, D3DFORMAT IndexDataFormat, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride)
{
	ProfileScope prof(m_profile, PROF_DRAW);
	FirstUseProbe firstUse(*this);	// prewarm 2: -d3d11Profile only
	TraceCall(M_Dev_DrawIndexedPrimitiveUP);
	TraceDraw(M_Dev_DrawIndexedPrimitiveUP, PrimitiveType, PrimitiveCount);
	const UINT indices = VertexCount(PrimitiveType, PrimitiveCount);
	const bool index32 = IndexDataFormat == D3DFMT_INDEX32;
	if (pIndexData && pVertexStreamZeroData && VertexStreamZeroStride && indices && PrepareDraw(PrimitiveType, PrimitiveCount))
	{
		UINT vbOffset = 0;
		const UINT vertexBytes = (MinVertexIndex + NumVertexIndices) * VertexStreamZeroStride;
		if (RingAppend(m_ringVB, pVertexStreamZeroData, vertexBytes, 16, vbOffset))
		{
			BindVertexBuffer(m_ringVB.buffer, VertexStreamZeroStride, vbOffset);
			if (m_shadowCasterMode == 2u && PrimitiveType == D3DPT_TRIANGLEFAN)
			{
				ShadowCastOnly(PrimitiveType, true, indices, 0, 0);	// W5/F5 chunk 4: a cast-only fan: nothing (fans never cast)
			}
			else if (m_shadowCasterMode == 2u)
			{
				// W5/F5 chunk 4: a cast-only draw (nothing into the target)
				UINT ibOffset = 0;
				const UINT size = index32 ? 4 : 2;
				if (RingAppend(m_ringIB, pIndexData, indices * size, 4, ibOffset))
				{
					BindIndexBuffer(m_ringIB.buffer, index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
					ShadowCastOnly(PrimitiveType, true, indices, ibOffset / size, 0);
				}
			}
			else
			{
			MsaaRunBeforeDraw(PrimitiveType == D3DPT_TRIANGLEFAN);	// G64 chunk 3
			if (PrimitiveType == D3DPT_TRIANGLEFAN)
			{
				DrawFan(PrimitiveCount, pIndexData, index32, 0, 0);
				if (m_outMsaaBlend)
					++m_msaaBlendSkipped;	// W3c: a fan stays per sample
			}
			else
			{
				UINT ibOffset = 0;
				const UINT size = index32 ? 4 : 2;
				if (RingAppend(m_ringIB, pIndexData, indices * size, 4, ibOffset))
				{
					BindIndexBuffer(m_ringIB.buffer, index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
					m_context->DrawIndexed(indices, ibOffset / size, 0);
					if (m_outMsaaBlend)
						WorldMsaaBlendAfterDraw(true, indices, ibOffset / size, 0);	// W3c (G53)
					if (m_shadowArmed)
						ShadowCasterAfterDraw(PrimitiveType, true, indices, ibOffset / size, 0);	// W5/F5 chunk 2
					if (m_aoArmed)
						AoAfterDraw(true, indices, ibOffset / size, 0);	// F4 chunk 2
					if (m_taaJitterActive)
						TaaObjectAfterDraw(PrimitiveType, true, indices, ibOffset / size, 0);	// F9 chunk 3: a moving mesh into the velocity target
				}
			}
			}
		}
	}
	SafeRelease(m_streams[0]);
	m_streamStrides[0] = 0;
	SafeRelease(m_indices);
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// MSAA resolve of the back buffer (Present, and reads and copies of the back buffer in d3d8on11_targets.cpp)

DXGI_FORMAT NativeDevice8::ResolveFormat()
{
	if (m_parent->SrgbResolve())
		return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
	LogOnce("resolve.linear", "this GPU cannot resolve B8G8R8A8_UNORM_SRGB; MSAA is resolved linearly (anti-aliased edges differ from NVIDIA's D3D8 by a few levels)");
	return DXGI_FORMAT_B8G8R8A8_UNORM;
}

void NativeDevice8::ResolveScene()
{
	// NVIDIA's D3D8/D3D9 driver resolves MSAA gamma-correctly by default ("gamma correct antialiasing"): measured on the
	// menu frames, a half-covered 0xA8 line over 0x09 resolves to 0x7B, which is the sRGB-space average (a linear
	// average gives 0x58). Resolving through an sRGB view does the same. M10: a GPU that cannot resolve sRGB resolves
	// linearly (logged once). The other vendors' D3D8 resolves were never measured (gap G15).
	m_context->ResolveSubresource(m_sceneResolved, 0, m_sceneColor, 0, ResolveFormat());
}

} // namespace d3d8on11
