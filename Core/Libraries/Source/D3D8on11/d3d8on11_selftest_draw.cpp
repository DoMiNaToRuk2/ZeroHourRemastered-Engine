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

// D3D8on11 draw self-test (part of -d3d8on11SelfTest), milestone M5 (docs\DX11_DESIGN.md).
//
// Draws fixed-function cases through the public IDirect3DDevice8 interface, so the same code runs on the real D3D8
// runtime and on d3d11native, and compares the images pixel by pixel (the D3D8 run writes the reference):
//   - every texture stage colour and alpha operation this device supports, the argument modifiers, TFACTOR, SPECULAR,
//     TEMP / RESULTARG, COLORARG0, multi-stage cascades, a stage without a texture, specular add, flat shading,
//     alpha test and blending;
//   - samplers: mip filters, MAXMIPLEVEL, IDirect3DBaseTexture8::SetLOD, MIPMAPLODBIAS, anisotropic and linear
//     filtering, every address mode with the border colour;
//   - texture coordinates: texture transforms, camera-space position / normal / reflection texgen, projected
//     coordinates, TEXCOORDINDEX;
//   - fog: vertex fog (linear, range, exp), table fog (linear, exp2), fog from the specular alpha, table fog of
//     pre-transformed vertices;
//   - BUMPENVMAP and BUMPENVMAPLUMINANCE, cube textures;
//   - lighting (M6): directional, point and spot lights, up to 4 (and 8) lights together, every material source with
//     and without COLORVERTEX, global and light ambient, emissive, specular with and without LOCALVIEWER,
//     NORMALIZENORMALS with scaled normals, attenuation and range, lit vertices without a normal.
//
// D3D8 draws into a lockable render target. d3d11native draws into the back buffer and reads it with CopyRects when the back
// buffer is single-sampled; since M9 it draws into a lockable render target like D3D8 when the back buffer is multisampled
// (and always for the M9 render-target cases, RunM9), so every case is compared strictly at every MSAA level.

#include "d3d8on11_selftest.h"
#include "d3d8on11_trace.h"

#include <d3dx8core.h>
#include <functional>
#include <math.h>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace d3d8on11
{

namespace
{

template <typename T>
void Release(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

inline DWORD FloatBits(float f)
{
	DWORD d;
	memcpy(&d, &f, 4);
	return d;
}

std::string Hex8(DWORD v)
{
	char buf[12];
	snprintf(buf, sizeof(buf), "%08lX", (unsigned long)v);
	return buf;
}

struct RhwVertex
{
	float x, y, z, rhw;
	DWORD diffuse, specular;
	float u0, v0, u1, v1;
};
const DWORD RHW_FVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2;

struct Vertex3D
{
	float x, y, z, nx, ny, nz;
	DWORD diffuse, specular;
	float u0, v0, u1, v1;
};
const DWORD V3D_FVF = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2;

// Corner colours: top left, top right, bottom left, bottom right
const DWORD DIFFUSE[4] = { 0x80FF4020, 0xFF20C060, 0x4010A0FF, 0xC0FFFF00 };
const DWORD SPECULAR[4] = { 0x40204080, 0xA0806040, 0x10C0C0C0, 0xF0004000 };
const DWORD TFACTOR = 0x9060A0C0;
const DWORD CLEAR_COLOR = 0x3C5A7896;
const DWORD FOG_COLOR = 0x00406080;

// D3DCAPS8.MaxActiveLights of the oracle device; the cases enable light indices up to 9 (probe_ten_lights)
const DWORD MAX_LIGHT_INDEX = 10;

// Known difference of the lit grid cases on a multisampled back buffer (see litCase). It is bounded: the measured
// difference is at most 6 levels with at least 97.36% of the pixels within 2, so a case beyond MSAA_GRID_MAX_DIFF or
// below MSAA_GRID_MIN_WITHIN2_PCT still fails instead of passing as a known difference.
const char* const MSAA_GRID_NOTE = "multisampled back buffer: interior grid edges; strict only with AntiAliasing = 0";
const int MSAA_GRID_MAX_DIFF = 12;
// M7: cases whose primitive edges pass through pixel centres (points, clip planes, wrapped triangles) or whose result depends
// on per-sample depth (the ZBIAS slope cases). On a multisampled back buffer the edge pixels are partly covered, so they are
// only compared strictly with AntiAliasing = 0; with MSAA they must still have MSAA_EDGE_MIN_WITHIN2_PCT within 2.
const char* const MSAA_EDGE_NOTE = "multisampled back buffer: partly covered edge pixels and per-sample depth; strict only with AntiAliasing = 0";
const double MSAA_EDGE_MIN_WITHIN2_PCT = 60.0;
const double MSAA_GRID_MIN_WITHIN2_PCT = 95.0;

void Identity(D3DMATRIX& m)
{
	memset(&m, 0, sizeof(m));
	m._11 = m._22 = m._33 = m._44 = 1.0f;
}

class DrawTests
{
public:
	DrawTests(IDirect3DDevice8* dev, bool native, const std::map<std::string, std::string>& reference, bool haveReference, std::vector<DrawTestLine>& out)
		: m_dev(dev), m_native(native), m_reference(reference), m_haveReference(haveReference), m_out(out)
	{
	}
	~DrawTests()
	{
		Release(m_texA);
		Release(m_texB);
		Release(m_texMip);
		Release(m_texSmall);
		Release(m_texBump);
		Release(m_texBumpL);
		Release(m_cube);
	}
	void Run();

private:
	void Line(const std::string& key, const std::string& value, bool fail = false) { m_out.push_back({ key, value, fail }); }
	bool Supported(D3DFORMAT format, D3DRESOURCETYPE type);
	IDirect3DTexture8* MakeTexture(UINT w, UINT h, UINT levels, D3DFORMAT format, const std::function<DWORD(UINT level, UINT x, UINT y)>& texel);
	void MakeTextures();
	void Reset();
	void Stage(DWORD s, DWORD cop, DWORD c1, DWORD c2, DWORD aop, DWORD a1, DWORD a2);
	void TSS(DWORD s, D3DTEXTURESTAGESTATETYPE t, DWORD v) { m_dev->SetTextureStageState(s, t, v); }
	void RS(D3DRENDERSTATETYPE r, DWORD v) { m_dev->SetRenderState(r, v); }
	void Filter(DWORD s, DWORD min, DWORD mag, DWORD mip)
	{
		TSS(s, D3DTSS_MINFILTER, min);
		TSS(s, D3DTSS_MAGFILTER, mag);
		TSS(s, D3DTSS_MIPFILTER, mip);
	}
	void QuadRhw(UINT w, UINT h, float u0, float v0, float u1, float v1, float zTop = 0.5f, float zBottom = 0.5f, bool sameFirstColors = false);
	void Quad3D();
	/// The plane of Quad3D as an n x n grid with varying normals and vertex colours, so per-vertex lighting is sampled
	/// at many points. normalScale scales the normals (NORMALIZENORMALS tests); withNormal = false draws an FVF
	/// without a normal.
	void Grid3D(UINT n, float normalScale = 1.0f, bool withNormal = true);
	/// One point per pixel of a 32 x 32 target, each with its own camera-space position (projecting to that pixel's
	/// centre), normal (every direction, including ones facing away) and vertex colours. A point of size 1 takes
	/// its vertex colour unchanged, so each pixel is one exact per-vertex lighting result. fvfVariant: 0 full,
	/// 1 without specular colour, 2 without diffuse colour.
	void Points3D(int fvfVariant = 0);
	/// knownDifference: a measured, documented difference from D3D8; reported but not counted as a failure.
	/// analyse: called with the captured pixels (M7: writes drawinfo.* lines, such as the measured ZBIAS offset).
	void Case(const std::string& name, UINT w, UINT h, const std::function<void()>& setup, const char* knownDifference = nullptr,
		const std::function<void(const std::vector<DWORD>&)>& analyse = nullptr);
	bool Capture(UINT w, UINT h, const std::function<void()>& setup, std::vector<DWORD>& pixels, std::string& error);
	void Compare(const std::string& name, UINT w, UINT h, const std::vector<DWORD>& pixels, const char* knownDifference);

	// M7: stencil, ZBIAS, COLORWRITEENABLE, clip planes, point sprites, WRAPn (d3d8on11_selftest_draw.cpp, RunM7)
	struct ColorRect { float x0, y0, x1, y1, zTop, zBottom; DWORD color; };
	void RunM7(const D3DCAPS8& caps);

	// M8: the game's D3D8 shader programs against the legacy shader registry's ports (RunM8)
	void RunM8(const D3DCAPS8& caps);
	/// Pre-transformed quad over w x h pixels with diffuse, specular and four texture coordinate sets (SHADER_UV)
	void ShaderQuad(UINT w, UINT h);
	/// Pre-transformed rectangles covering pixels [x0, x1) x [y0, y1), colour from the diffuse (stage 0 SELECTARG1).
	void DrawRects(const std::vector<ColorRect>& rects);
	/// Writes the 8-bit stencil value of every pixel of w x h into the red channel (additive blend of one pass per
	/// bit, STENCILFUNC EQUAL with STENCILMASK = STENCILREF = the bit) on a target cleared to black.
	void ReadStencil(UINT w, UINT h);
	void PerspectiveProjection();
	bool m_depth = false;	///< D3D8: the case's render target gets a D24S8 depth/stencil surface; both renderers clear it

	// M9: render targets (RunM9). Its cases are captured the D3D8 way on both renderers (a lockable render target,
	// read with LockRect), so d3d11native runs exactly the D3D8 call sequence.
	void RunM9(const D3DCAPS8& caps);
	bool m_rtCapture = false;

	IDirect3DDevice8* m_dev;
	bool m_native;
	const std::map<std::string, std::string>& m_reference;
	bool m_haveReference;
	std::vector<DrawTestLine>& m_out;
	IDirect3D8* m_d3d = nullptr;
	D3DDISPLAYMODE m_mode = {};
	UINT m_adapter = 0;
	DWORD m_compareMask = 0xFFFFFFFF;
	bool m_backBufferMsaa = false;	///< d3d11native: the back buffer the cases are read from is multisampled
	IDirect3DTexture8* m_texA = nullptr;
	IDirect3DTexture8* m_texB = nullptr;
	IDirect3DTexture8* m_texMip = nullptr;
	IDirect3DTexture8* m_texSmall = nullptr;
	IDirect3DTexture8* m_texBump = nullptr;
	IDirect3DTexture8* m_texBumpL = nullptr;
	IDirect3DCubeTexture8* m_cube = nullptr;
	unsigned m_cases = 0, m_matched = 0, m_failed = 0, m_known = 0;
};

bool DrawTests::Supported(D3DFORMAT format, D3DRESOURCETYPE type)
{
	return m_d3d && SUCCEEDED(m_d3d->CheckDeviceFormat(m_adapter, D3DDEVTYPE_HAL, m_mode.Format, 0, type, format));
}

IDirect3DTexture8* DrawTests::MakeTexture(UINT w, UINT h, UINT levels, D3DFORMAT format, const std::function<DWORD(UINT, UINT, UINT)>& texel)
{
	if (!Supported(format, D3DRTYPE_TEXTURE))
		return nullptr;
	IDirect3DTexture8* tex = nullptr;
	if (FAILED(m_dev->CreateTexture(w, h, levels, 0, format, D3DPOOL_MANAGED, &tex)))
		return nullptr;
	const UINT bytes = (format == D3DFMT_V8U8) ? 2 : 4;
	for (UINT l = 0; l < tex->GetLevelCount(); ++l)
	{
		D3DSURFACE_DESC d;
		tex->GetLevelDesc(l, &d);
		D3DLOCKED_RECT lr;
		if (FAILED(tex->LockRect(l, &lr, nullptr, 0)))
			continue;
		for (UINT y = 0; y < d.Height; ++y)
			for (UINT x = 0; x < d.Width; ++x)
			{
				const DWORD v = texel(l, x, y);
				memcpy((unsigned char*)lr.pBits + (size_t)y * lr.Pitch + (size_t)x * bytes, &v, bytes);
			}
		tex->UnlockRect(l);
	}
	return tex;
}

void DrawTests::MakeTextures()
{
	m_texA = MakeTexture(16, 16, 1, D3DFMT_A8R8G8B8, [](UINT, UINT x, UINT y)
	{
		const DWORD r = x * 17, g = y * 17, b = ((x * 7 + y * 3) & 15) * 17, a = 255 - (x + y) * 8;
		return (a << 24) | (r << 16) | (g << 8) | b;
	});
	m_texB = MakeTexture(16, 16, 1, D3DFMT_A8R8G8B8, [](UINT, UINT x, UINT y)
	{
		const DWORD r = (15 - y) * 17, g = ((x * 5) & 15) * 17, b = x * 16, a = (x * y + 40) & 0xFF;
		return (a << 24) | (r << 16) | (g << 8) | b;
	});
	static const DWORD levelColors[7] = { 0xFFE03020, 0xFF20E030, 0xFF3020E0, 0xFFE0E020, 0xFF20E0E0, 0xFFE020E0, 0xFF808080 };
	m_texMip = MakeTexture(64, 64, 7, D3DFMT_A8R8G8B8, [](UINT level, UINT x, UINT y)
	{
		DWORD c = levelColors[level < 7 ? level : 6];
		if ((x ^ y) & 1)
			c = (c & 0xFF000000) | ((c >> 1) & 0x007F7F7F);
		return (c & 0x00FFFFFF) | ((DWORD)(255 - ((x * 3 + y) & 63)) << 24);
	});
	m_texSmall = MakeTexture(4, 4, 1, D3DFMT_A8R8G8B8, [](UINT, UINT x, UINT y)
	{
		const DWORD r = x * 80, g = y * 80, b = ((x + y) & 1) * 255, a = 255 - x * 40 - y * 20;
		return (a << 24) | (r << 16) | (g << 8) | b;
	});
	m_texBump = MakeTexture(16, 16, 1, D3DFMT_V8U8, [](UINT, UINT x, UINT y)
	{
		const DWORD du = (DWORD)(unsigned char)(signed char)((int)x * 16 - 120), dv = (DWORD)(unsigned char)(signed char)((int)y * 16 - 120);
		return du | (dv << 8);
	});
	m_texBumpL = MakeTexture(16, 16, 1, D3DFMT_X8L8V8U8, [](UINT, UINT x, UINT y)
	{
		const DWORD du = (DWORD)(unsigned char)(signed char)(100 - (int)y * 12), dv = (DWORD)(unsigned char)(signed char)((int)x * 12 - 90);
		const DWORD l = (x + y) * 8;
		return du | (dv << 8) | (l << 16) | 0xFF000000;
	});
	if (Supported(D3DFMT_A8R8G8B8, D3DRTYPE_CUBETEXTURE) && SUCCEEDED(m_dev->CreateCubeTexture(8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_cube)))
	{
		for (UINT f = 0; f < 6; ++f)
		{
			D3DLOCKED_RECT lr;
			if (FAILED(m_cube->LockRect((D3DCUBEMAP_FACES)f, 0, &lr, nullptr, 0)))
				continue;
			for (UINT y = 0; y < 8; ++y)
				for (UINT x = 0; x < 8; ++x)
				{
					const DWORD r = f * 40 + x * 4, g = y * 30, b = 255 - f * 30;
					const DWORD v = 0xFF000000 | (r << 16) | (g << 8) | b;
					memcpy((unsigned char*)lr.pBits + (size_t)y * lr.Pitch + x * 4, &v, 4);
				}
			m_cube->UnlockRect((D3DCUBEMAP_FACES)f, 0);
		}
	}
}

void DrawTests::Reset()
{
	const DWORD rs[][2] =
	{
		{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
		{ D3DRS_SRCBLEND, D3DBLEND_ONE }, { D3DRS_DESTBLEND, D3DBLEND_ZERO }, { D3DRS_BLENDOP, D3DBLENDOP_ADD },
		{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_ALPHAFUNC, D3DCMP_ALWAYS }, { D3DRS_ALPHAREF, 0 }, { D3DRS_CULLMODE, D3DCULL_NONE },
		{ D3DRS_FOGENABLE, FALSE }, { D3DRS_FOGTABLEMODE, D3DFOG_NONE }, { D3DRS_FOGVERTEXMODE, D3DFOG_NONE }, { D3DRS_RANGEFOGENABLE, FALSE },
		{ D3DRS_FOGCOLOR, FOG_COLOR }, { D3DRS_FOGSTART, FloatBits(0.0f) }, { D3DRS_FOGEND, FloatBits(1.0f) }, { D3DRS_FOGDENSITY, FloatBits(1.0f) },
		{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF },
		{ D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE }, { D3DRS_TEXTUREFACTOR, TFACTOR },
		{ D3DRS_NORMALIZENORMALS, FALSE }, { D3DRS_LOCALVIEWER, FALSE }, { D3DRS_COLORVERTEX, TRUE }, { D3DRS_ZBIAS, 0 }, { D3DRS_WRAP0, 0 },
		{ D3DRS_WRAP1, 0 },
		// M7 (the D3D8 defaults)
		{ D3DRS_ZFUNC, D3DCMP_LESSEQUAL }, { D3DRS_STENCILFUNC, D3DCMP_ALWAYS }, { D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP },
		{ D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP }, { D3DRS_STENCILPASS, D3DSTENCILOP_KEEP }, { D3DRS_STENCILREF, 0 },
		{ D3DRS_STENCILMASK, 0xFFFFFFFF }, { D3DRS_STENCILWRITEMASK, 0xFFFFFFFF }, { D3DRS_CLIPPLANEENABLE, 0 },
		{ D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_POINTSCALEENABLE, FALSE }, { D3DRS_POINTSIZE, FloatBits(1.0f) },
		{ D3DRS_POINTSIZE_MIN, FloatBits(0.0f) }, { D3DRS_POINTSIZE_MAX, FloatBits(64.0f) }, { D3DRS_POINTSCALE_A, FloatBits(1.0f) },
		{ D3DRS_POINTSCALE_B, FloatBits(0.0f) }, { D3DRS_POINTSCALE_C, FloatBits(0.0f) }, { D3DRS_WRAP2, 0 }, { D3DRS_WRAP3, 0 },
		{ D3DRS_WRAP4, 0 }, { D3DRS_WRAP5, 0 }, { D3DRS_WRAP6, 0 }, { D3DRS_WRAP7, 0 },
	};
	for (const auto& s : rs)
		RS((D3DRENDERSTATETYPE)s[0], s[1]);
	for (DWORD s = 0; s < 8; ++s)
	{
		Stage(s, s == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE, D3DTA_TEXTURE, D3DTA_CURRENT, s == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE, D3DTA_TEXTURE, D3DTA_CURRENT);
		TSS(s, D3DTSS_COLORARG0, D3DTA_CURRENT);
		TSS(s, D3DTSS_ALPHAARG0, D3DTA_CURRENT);
		TSS(s, D3DTSS_RESULTARG, D3DTA_CURRENT);
		TSS(s, D3DTSS_TEXCOORDINDEX, s);
		TSS(s, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		TSS(s, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
		TSS(s, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
		TSS(s, D3DTSS_ADDRESSW, D3DTADDRESS_WRAP);
		TSS(s, D3DTSS_BORDERCOLOR, 0);
		Filter(s, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_NONE);
		TSS(s, D3DTSS_MIPMAPLODBIAS, 0);
		TSS(s, D3DTSS_MAXMIPLEVEL, 0);
		TSS(s, D3DTSS_MAXANISOTROPY, 1);
		TSS(s, D3DTSS_BUMPENVMAT00, FloatBits(1.0f));
		TSS(s, D3DTSS_BUMPENVMAT01, 0);
		TSS(s, D3DTSS_BUMPENVMAT10, 0);
		TSS(s, D3DTSS_BUMPENVMAT11, FloatBits(1.0f));
		TSS(s, D3DTSS_BUMPENVLSCALE, FloatBits(1.0f));
		TSS(s, D3DTSS_BUMPENVLOFFSET, 0);
		m_dev->SetTexture(s, nullptr);
	}
	D3DMATRIX id;
	Identity(id);
	m_dev->SetTransform(D3DTS_WORLD, &id);
	m_dev->SetTransform(D3DTS_VIEW, &id);
	m_dev->SetTransform(D3DTS_PROJECTION, &id);
	for (DWORD s = 0; s < 8; ++s)
		m_dev->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + s), &id);
	m_dev->SetPixelShader(0);
	if (m_texMip)
		m_texMip->SetLOD(0);

	// Lighting (D3D8 defaults: material sources COLOR1 / COLOR2 / MATERIAL / MATERIAL, no lights enabled)
	RS(D3DRS_AMBIENT, 0);
	RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
	RS(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR2);
	RS(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL);
	RS(D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL);
	for (DWORD i = 0; i < MAX_LIGHT_INDEX; ++i)
		m_dev->LightEnable(i, FALSE);
	D3DMATERIAL8 mat;
	memset(&mat, 0, sizeof(mat));
	m_dev->SetMaterial(&mat);
}

namespace
{
DWORD LerpColor(const DWORD c[4], float fx, float fy)
{
	DWORD out = 0;
	for (int ch = 0; ch < 4; ++ch)
	{
		auto v = [&](DWORD col) { return (float)((col >> (8 * ch)) & 0xFF); };
		const float top = v(c[0]) + (v(c[1]) - v(c[0])) * fx;
		const float bottom = v(c[2]) + (v(c[3]) - v(c[2])) * fx;
		const float r = top + (bottom - top) * fy;
		out |= (DWORD)(r + 0.5f) << (8 * ch);
	}
	return out;
}

struct VertexNoNormal
{
	float x, y, z;
	DWORD diffuse, specular;
	float u0, v0, u1, v1;
};
const DWORD VNN_FVF = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2;
}

void DrawTests::Grid3D(UINT n, float normalScale, bool withNormal)
{
	D3DMATRIX proj;
	memset(&proj, 0, sizeof(proj));
	const float zn = 1.0f, zf = 100.0f;
	proj._11 = 1.0f;
	proj._22 = 1.0f;
	proj._33 = zf / (zf - zn);
	proj._34 = 1.0f;
	proj._43 = -zn * zf / (zf - zn);
	m_dev->SetTransform(D3DTS_PROJECTION, &proj);

	// Only the middle of the plane is on screen (x, y within about +-z), so the grid spans -9..9.
	std::vector<Vertex3D> v;
	v.reserve((n + 1) * (n + 1));
	for (UINT j = 0; j <= n; ++j)
		for (UINT i = 0; i <= n; ++i)
		{
			const float fx = (float)i / n, fy = (float)j / n;
			Vertex3D r;
			r.x = -9.0f + 18.0f * fx;
			r.y = 9.0f - 18.0f * fy;
			r.z = 6.0f + 0.25f * r.y;
			// A bumpy normal field facing the camera (-z), so the lights see a range of angles
			const float nx = 0.6f * sinf(r.x * 0.45f), ny = 0.5f * cosf(r.y * 0.38f), nz = -1.0f;
			const float len = sqrtf(nx * nx + ny * ny + nz * nz);
			r.nx = normalScale * nx / len;
			r.ny = normalScale * ny / len;
			r.nz = normalScale * nz / len;
			r.diffuse = LerpColor(DIFFUSE, fx, fy);
			r.specular = LerpColor(SPECULAR, fx, fy);
			r.u0 = fx;
			r.v0 = fy;
			r.u1 = 2 * fx;
			r.v1 = 2 * fy;
			v.push_back(r);
		}
	std::vector<WORD> idx;
	idx.reserve(n * n * 6);
	for (UINT j = 0; j < n; ++j)
		for (UINT i = 0; i < n; ++i)
		{
			const WORD a = (WORD)(j * (n + 1) + i), b = (WORD)(a + 1), c = (WORD)(a + n + 1), d = (WORD)(c + 1);
			idx.push_back(a); idx.push_back(b); idx.push_back(c);
			idx.push_back(c); idx.push_back(b); idx.push_back(d);
		}
	if (withNormal)
	{
		m_dev->SetVertexShader(V3D_FVF);
		m_dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, (UINT)v.size(), (UINT)idx.size() / 3, idx.data(), D3DFMT_INDEX16, v.data(), sizeof(Vertex3D));
	}
	else
	{
		std::vector<VertexNoNormal> w;
		w.reserve(v.size());
		for (const Vertex3D& s : v)
			w.push_back({ s.x, s.y, s.z, s.diffuse, s.specular, s.u0, s.v0, s.u1, s.v1 });
		m_dev->SetVertexShader(VNN_FVF);
		m_dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, (UINT)w.size(), (UINT)idx.size() / 3, idx.data(), D3DFMT_INDEX16, w.data(), sizeof(VertexNoNormal));
	}
}

void DrawTests::Points3D(int fvfVariant)
{
	D3DMATRIX proj;
	memset(&proj, 0, sizeof(proj));
	const float zn = 1.0f, zf = 100.0f;
	proj._11 = 1.0f;
	proj._22 = 1.0f;
	proj._33 = zf / (zf - zn);
	proj._34 = 1.0f;
	proj._43 = -zn * zf / (zf - zn);
	m_dev->SetTransform(D3DTS_PROJECTION, &proj);

	DWORD fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX2;
	if (fvfVariant != 2)
		fvf |= D3DFVF_DIFFUSE;
	if (fvfVariant != 1)
		fvf |= D3DFVF_SPECULAR;
	std::vector<float> data;
	const UINT size = 32;
	for (UINT j = 0; j < size; ++j)
		for (UINT i = 0; i < size; ++i)
		{
			// the pixel centre (D3D9: integer screen coordinates) in normalised device coordinates
			const float ndcX = 2.0f * i / size - 1.0f, ndcY = 1.0f - 2.0f * j / size;
			const float u = (i + 0.5f) / size * 2.0f - 1.0f, v = (j + 0.5f) / size * 2.0f - 1.0f;
			const float z = 3.0f + 5.0f * ((i * 7 + j * 13) % 32) / 31.0f;
			float nx = 1.6f * u, ny = -1.6f * v, nz = -(1.0f - 0.9f * (u * u + v * v));
			const float len = sqrtf(nx * nx + ny * ny + nz * nz);
			nx /= len; ny /= len; nz /= len;
			const float fx = (float)i / (size - 1), fy = (float)j / (size - 1);
			const DWORD d = LerpColor(DIFFUSE, fx, fy), s = LerpColor(SPECULAR, fx, fy);
			auto push = [&](float f) { data.push_back(f); };
			auto pushBits = [&](DWORD b) { float f; memcpy(&f, &b, 4); data.push_back(f); };
			push(ndcX * z); push(ndcY * z); push(z);
			push(nx); push(ny); push(nz);
			if (fvf & D3DFVF_DIFFUSE)
				pushBits(d);
			if (fvf & D3DFVF_SPECULAR)
				pushBits(s);
			push(fx); push(fy); push(2 * fx); push(2 * fy);
		}
	const UINT stride = 4 * (6 + ((fvf & D3DFVF_DIFFUSE) ? 1 : 0) + ((fvf & D3DFVF_SPECULAR) ? 1 : 0) + 4);
	m_dev->SetVertexShader(fvf);
	m_dev->DrawPrimitiveUP(D3DPT_POINTLIST, size * size, data.data(), stride);
}

void DrawTests::Stage(DWORD s, DWORD cop, DWORD c1, DWORD c2, DWORD aop, DWORD a1, DWORD a2)
{
	TSS(s, D3DTSS_COLOROP, cop);
	TSS(s, D3DTSS_COLORARG1, c1);
	TSS(s, D3DTSS_COLORARG2, c2);
	TSS(s, D3DTSS_ALPHAOP, aop);
	TSS(s, D3DTSS_ALPHAARG1, a1);
	TSS(s, D3DTSS_ALPHAARG2, a2);
}

// Pre-transformed quad over w x h pixels (D3D9 pixel centres at integers, so the edges are at -0.5). Set 0 maps
// (u0, v0)..(u1, v1), set 1 twice that range. zTop / zBottom: depth of the top and bottom edge (for z fog).
void DrawTests::QuadRhw(UINT w, UINT h, float u0, float v0, float u1, float v1, float zTop, float zBottom, bool sameFirstColors)
{
	const float fw = (float)w - 0.5f, fh = (float)h - 0.5f;
	// sameFirstColors: the first vertex of both triangles (0 and 1) gets the same colours, so flat shading gives both
	// triangles one colour and the shared diagonal is not an MSAA edge on the d3d11native back buffer.
	const int c1 = sameFirstColors ? 0 : 1;
	const RhwVertex quad[4] =
	{
		{ -0.5f, -0.5f, zTop, 1.0f, DIFFUSE[0], SPECULAR[0], u0, v0, 2 * u0, 2 * v0 },
		{ fw, -0.5f, zTop, 1.0f, DIFFUSE[c1], SPECULAR[c1], u1, v0, 2 * u1, 2 * v0 },
		{ -0.5f, fh, zBottom, 1.0f, DIFFUSE[2], SPECULAR[2], u0, v1, 2 * u0, 2 * v1 },
		{ fw, fh, zBottom, 1.0f, DIFFUSE[3], SPECULAR[3], u1, v1, 2 * u1, 2 * v1 },
	};
	m_dev->SetVertexShader(RHW_FVF);
	m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(RhwVertex));
}

// A plane tilted away from the camera (camera-space z from about 4.8 at the bottom to 8 at the top of the image),
// larger than the view, with a perspective projection (90 degrees, near 1, far 100).
void DrawTests::Quad3D()
{
	D3DMATRIX proj;
	memset(&proj, 0, sizeof(proj));
	const float zn = 1.0f, zf = 100.0f;
	proj._11 = 1.0f;
	proj._22 = 1.0f;
	proj._33 = zf / (zf - zn);
	proj._34 = 1.0f;
	proj._43 = -zn * zf / (zf - zn);
	m_dev->SetTransform(D3DTS_PROJECTION, &proj);
	auto corner = [](float x, float y, DWORD d, DWORD s, float u, float v)
	{
		Vertex3D r;
		r.x = x;
		r.y = y;
		r.z = 6.0f + 0.25f * y;
		const float nx = x * 0.03f, ny = y * 0.03f, nz = -1.0f;
		const float len = sqrtf(nx * nx + ny * ny + nz * nz);
		r.nx = nx / len;
		r.ny = ny / len;
		r.nz = nz / len;
		r.diffuse = d;
		r.specular = s;
		r.u0 = u;
		r.v0 = v;
		r.u1 = 2 * u;
		r.v1 = 2 * v;
		return r;
	};
	const Vertex3D quad[4] =
	{
		corner(-10.0f, 10.0f, DIFFUSE[0], SPECULAR[0], 0.0f, 0.0f),
		corner(10.0f, 10.0f, DIFFUSE[1], SPECULAR[1], 1.0f, 0.0f),
		corner(-10.0f, -10.0f, DIFFUSE[2], SPECULAR[2], 0.0f, 1.0f),
		corner(10.0f, -10.0f, DIFFUSE[3], SPECULAR[3], 1.0f, 1.0f),
	};
	m_dev->SetVertexShader(V3D_FVF);
	m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex3D));
}

bool DrawTests::Capture(UINT w, UINT h, const std::function<void()>& setup, std::vector<DWORD>& pixels, std::string& error)
{
	IDirect3DSurface8* rt = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* oldRT = nullptr;
	IDirect3DSurface8* oldDS = nullptr;
	const bool viaRenderTarget = !m_native || m_rtCapture;
	if (viaRenderTarget)
	{
		if (FAILED(m_dev->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, TRUE, &rt)))
		{
			error = "CreateRenderTarget failed";
			return false;
		}
		if (m_depth && FAILED(m_dev->CreateDepthStencilSurface(w, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, &ds)))
		{
			Release(rt);
			error = "CreateDepthStencilSurface failed";
			return false;
		}
		m_dev->GetRenderTarget(&oldRT);
		if (FAILED(m_dev->GetDepthStencilSurface(&oldDS)))
			oldDS = nullptr;
		m_dev->SetRenderTarget(rt, ds);
	}
	else if (m_depth)
	{
		// d3d11native draws into the back buffer with its automatic D24S8 surface: clear all of it (the viewport of a
		// depth clear must cover the target there, gap G18)
		IDirect3DSurface8* bb = nullptr;
		D3DSURFACE_DESC desc = {};
		if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			bb->GetDesc(&desc);
			bb->Release();
		}
		const D3DVIEWPORT8 full = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
		m_dev->SetViewport(&full);
		m_dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0);
	}
	const D3DVIEWPORT8 vp = { 0, 0, w, h, 0.0f, 1.0f };
	m_dev->SetViewport(&vp);
	Reset();
	m_dev->Clear(0, nullptr, D3DCLEAR_TARGET | (m_depth && viaRenderTarget ? D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL : 0), CLEAR_COLOR, 1.0f, 0);
	m_dev->BeginScene();
	setup();
	m_dev->EndScene();
	Reset();

	bool ok = false;
	pixels.assign((size_t)w * h, 0);
	if (viaRenderTarget)
	{
		D3DLOCKED_RECT lr;
		if (SUCCEEDED(rt->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
		{
			for (UINT y = 0; y < h; ++y)
				memcpy(pixels.data() + (size_t)y * w, (const unsigned char*)lr.pBits + (size_t)y * lr.Pitch, w * 4);
			rt->UnlockRect();
			ok = true;
		}
		else
		{
			error = "LockRect of the render target failed";
		}
		m_dev->SetRenderTarget(oldRT, oldDS);
		Release(oldRT);
		Release(oldDS);
		Release(ds);
		Release(rt);
	}
	else
	{
		IDirect3DSurface8* bb = nullptr;
		IDirect3DSurface8* copy = nullptr;
		D3DSURFACE_DESC desc = {};
		if (FAILED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
			error = "GetBackBuffer failed";
		else if (FAILED(bb->GetDesc(&desc)) || FAILED(m_dev->CreateImageSurface(w, h, desc.Format, &copy)))
			error = "CreateImageSurface failed";
		else
		{
			const RECT r = { 0, 0, (LONG)w, (LONG)h };
			const POINT p = { 0, 0 };
			D3DLOCKED_RECT lr;
			if (FAILED(m_dev->CopyRects(bb, &r, 1, copy, &p)))
				error = "CopyRects from the back buffer failed";
			else if (FAILED(copy->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
				error = "LockRect of the copy failed";
			else
			{
				for (UINT y = 0; y < h; ++y)
					memcpy(pixels.data() + (size_t)y * w, (const unsigned char*)lr.pBits + (size_t)y * lr.Pitch, w * 4);
				copy->UnlockRect();
				ok = true;
			}
		}
		Release(copy);
		Release(bb);
	}
	return ok;
}

void DrawTests::Compare(const std::string& name, UINT w, UINT h, const std::vector<DWORD>& pixels, const char* knownDifference)
{
	if (!m_haveReference)
		return;
	auto it = m_reference.find("draw." + name);
	if (it == m_reference.end())
	{
		Line("drawcmp." + name, "not in the reference");
		return;
	}
	std::istringstream ref(it->second);
	std::string size;
	ref >> size;
	if (size != std::to_string(w) + "x" + std::to_string(h))
	{
		++m_failed;
		Line("drawcmp." + name, "size differs from the reference", true);
		return;
	}
	size_t exact = 0, within1 = 0, within2 = 0, count = 0;
	int maxDiff = 0;
	std::string first;
	for (size_t i = 0; i < pixels.size(); ++i)
	{
		std::string hex;
		if (!(ref >> hex))
			break;
		++count;
		const DWORD r = (DWORD)strtoul(hex.c_str(), nullptr, 16) & m_compareMask;
		const DWORD p = pixels[i] & m_compareMask;
		int d = 0;
		for (int c = 0; c < 4; ++c)
		{
			const int cd = abs((int)((r >> (8 * c)) & 0xFF) - (int)((p >> (8 * c)) & 0xFF));
			d = cd > d ? cd : d;
		}
		exact += d == 0;
		within1 += d <= 1;
		within2 += d <= 2;
		if (d > maxDiff)
			maxDiff = d;
		if (d > 2 && first.empty())
			first = " (first: pixel " + std::to_string(i % w) + "," + std::to_string(i / w) + " D3D8 " + hex + " D3D11 " + Hex8(pixels[i]) + ")";
	}
	char buf[160];
	snprintf(buf, sizeof(buf), "%zu px: %.2f%% exact, %.2f%% within 1, %.2f%% within 2, max %d", count, 100.0 * exact / (count ? count : 1),
		100.0 * within1 / (count ? count : 1), 100.0 * within2 / (count ? count : 1), maxDiff);
	const bool pass = count == pixels.size() && within2 == count;
	const bool withinKnownBound = count == pixels.size()
		&& (knownDifference != MSAA_GRID_NOTE || (maxDiff <= MSAA_GRID_MAX_DIFF && 100.0 * within2 >= MSAA_GRID_MIN_WITHIN2_PCT * count))
		&& (knownDifference != MSAA_EDGE_NOTE || 100.0 * within2 >= MSAA_EDGE_MIN_WITHIN2_PCT * count);
	if (pass)
	{
		++m_matched;
		Line("drawcmp." + name, std::string("match ") + buf);
	}
	else if (knownDifference && withinKnownBound)
	{
		++m_known;
		Line("drawcmp." + name, std::string("known difference (") + knownDifference + ") " + buf + first);
	}
	else
	{
		++m_failed;
		Line("drawcmp." + name, std::string("FAIL ") + buf + first, true);
	}
}

void DrawTests::Case(const std::string& name, UINT w, UINT h, const std::function<void()>& setup, const char* knownDifference,
	const std::function<void(const std::vector<DWORD>&)>& analyse)
{
	++m_cases;
	std::vector<DWORD> pixels;
	std::string error;
	if (!Capture(w, h, setup, pixels, error))
	{
		++m_failed;
		Line("draw." + name, "FAIL " + error, true);
		return;
	}
	std::string value = std::to_string(w) + "x" + std::to_string(h);
	value.reserve(value.size() + pixels.size() * 9);
	for (DWORD p : pixels)
		value += " " + Hex8(p);
	Line("draw." + name, value);
	if (analyse)
		analyse(pixels);
	Compare(name, w, h, pixels, knownDifference);
}

void DrawTests::Run()
{
	m_dev->GetDirect3D(&m_d3d);
	D3DDEVICE_CREATION_PARAMETERS cp = {};
	m_dev->GetCreationParameters(&cp);
	m_adapter = cp.AdapterOrdinal;
	if (m_d3d)
		m_d3d->GetAdapterDisplayMode(m_adapter, &m_mode);
	D3DCAPS8 caps = {};
	m_dev->GetDeviceCaps(&caps);
	if (m_native)
	{
		IDirect3DSurface8* bb = nullptr;
		D3DSURFACE_DESC desc = {};
		if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			bb->GetDesc(&desc);
			bb->Release();
		}
		// M9: with a multisampled back buffer every case is drawn into a single-sampled lockable render target, as on
		// D3D8, so the cases are compared strictly at every MSAA level (before M9 they were drawn into the multisampled back
		// buffer and partly covered edge pixels were bounded known differences). Without MSAA the cases still use the back
		// buffer, which keeps its CopyRects read covered.
		const bool backBufferMsaa = desc.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES;
		m_rtCapture = backBufferMsaa;
		m_backBufferMsaa = false;
		// An X8 back buffer has no alpha to compare
		if (desc.Format != D3DFMT_A8R8G8B8 && !m_rtCapture)
			m_compareMask = 0x00FFFFFF;
		Line("drawtest.backbuffer", std::string(desc.Format == D3DFMT_A8R8G8B8 ? "A8R8G8B8" : "no alpha")
			+ (backBufferMsaa ? ", multisampled: the cases are drawn into a single-sampled render target as on D3D8 (M9)" : ", single-sampled: the cases are drawn into the back buffer"));
	}
	MakeTextures();
	Line("drawtest.textures", std::string(m_texA && m_texB && m_texMip && m_texSmall ? "colour ok" : "colour MISSING")
		+ (m_texBump ? ", V8U8" : ", no V8U8") + (m_texBumpL ? ", X8L8V8U8" : ", no X8L8V8U8") + (m_cube ? ", cube" : ", no cube"));

	// --- Texture stage operations: stage 0, TEXTURE (op) DIFFUSE, COLORARG0 / ALPHAARG0 = TFACTOR
	struct Op { DWORD op; const char* name; DWORD alphaOp; };
	const Op ops[] =
	{
		{ D3DTOP_DISABLE, "DISABLE", D3DTOP_DISABLE }, { D3DTOP_SELECTARG1, "SELECTARG1", 0 }, { D3DTOP_SELECTARG2, "SELECTARG2", 0 },
		{ D3DTOP_MODULATE, "MODULATE", 0 }, { D3DTOP_MODULATE2X, "MODULATE2X", 0 }, { D3DTOP_MODULATE4X, "MODULATE4X", 0 },
		{ D3DTOP_ADD, "ADD", 0 }, { D3DTOP_ADDSIGNED, "ADDSIGNED", 0 }, { D3DTOP_ADDSIGNED2X, "ADDSIGNED2X", 0 },
		{ D3DTOP_SUBTRACT, "SUBTRACT", 0 }, { D3DTOP_ADDSMOOTH, "ADDSMOOTH", 0 }, { D3DTOP_BLENDDIFFUSEALPHA, "BLENDDIFFUSEALPHA", 0 },
		{ D3DTOP_BLENDTEXTUREALPHA, "BLENDTEXTUREALPHA", 0 }, { D3DTOP_BLENDFACTORALPHA, "BLENDFACTORALPHA", 0 },
		{ D3DTOP_BLENDTEXTUREALPHAPM, "BLENDTEXTUREALPHAPM", 0 }, { D3DTOP_BLENDCURRENTALPHA, "BLENDCURRENTALPHA", 0 },
		{ D3DTOP_MODULATEALPHA_ADDCOLOR, "MODULATEALPHA_ADDCOLOR", D3DTOP_MODULATE },
		{ D3DTOP_MODULATECOLOR_ADDALPHA, "MODULATECOLOR_ADDALPHA", D3DTOP_MODULATE },
		{ D3DTOP_MODULATEINVALPHA_ADDCOLOR, "MODULATEINVALPHA_ADDCOLOR", D3DTOP_MODULATE },
		{ D3DTOP_MODULATEINVCOLOR_ADDALPHA, "MODULATEINVCOLOR_ADDALPHA", D3DTOP_MODULATE },
		{ D3DTOP_DOTPRODUCT3, "DOTPRODUCT3", D3DTOP_SELECTARG1 }, { D3DTOP_MULTIPLYADD, "MULTIPLYADD", 0 }, { D3DTOP_LERP, "LERP", 0 },
	};
	for (const Op& o : ops)
	{
		if (o.op != D3DTOP_DISABLE && !(caps.TextureOpCaps & (1u << (o.op - 1))))
		{
			Line(std::string("draw.op_") + o.name, "skipped: not in TextureOpCaps");
			continue;
		}
		Case(std::string("op_") + o.name, 16, 16, [&]()
		{
			Stage(0, o.op, D3DTA_TEXTURE, D3DTA_DIFFUSE, o.alphaOp ? o.alphaOp : o.op, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			TSS(0, D3DTSS_COLORARG0, D3DTA_TFACTOR);
			TSS(0, D3DTSS_ALPHAARG0, D3DTA_TFACTOR);
			m_dev->SetTexture(0, m_texA);
			QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
		});
	}

	// --- Arguments, modifiers and cascades
	Case("arg_complement", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE | D3DTA_COMPLEMENT, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE | D3DTA_COMPLEMENT, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("arg_alphareplicate", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE | D3DTA_ALPHAREPLICATE, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("arg_tfactor_specular", 16, 16, [&]()
	{
		Stage(0, D3DTOP_ADD, D3DTA_TFACTOR, D3DTA_SPECULAR, D3DTOP_SELECTARG2, D3DTA_TFACTOR, D3DTA_SPECULAR);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("cascade_blendcurrentalpha", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_BLENDCURRENTALPHA, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_CURRENT);
		TSS(1, D3DTSS_TEXCOORDINDEX, 1);
		m_dev->SetTexture(0, m_texA);
		m_dev->SetTexture(1, m_texB);
		QuadRhw(16, 16, 0.0f, 0.0f, 0.5f, 0.5f);
	});
	if (caps.PrimitiveMiscCaps & D3DPMISCCAPS_TSSARGTEMP)
	{
		Case("cascade_temp", 16, 16, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			TSS(0, D3DTSS_RESULTARG, D3DTA_TEMP);
			Stage(1, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			Stage(2, D3DTOP_ADDSIGNED, D3DTA_TEMP, D3DTA_CURRENT, D3DTOP_MODULATE, D3DTA_TEMP, D3DTA_CURRENT);
			m_dev->SetTexture(0, m_texA);
			m_dev->SetTexture(1, m_texB);
			QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
		});
	}
	Case("cascade_multiplyadd_arg0", 16, 16, [&]()
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_MULTIPLYADD, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_LERP, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		TSS(1, D3DTSS_COLORARG0, D3DTA_CURRENT | D3DTA_COMPLEMENT);
		TSS(1, D3DTSS_ALPHAARG0, D3DTA_CURRENT);
		m_dev->SetTexture(0, m_texA);
		m_dev->SetTexture(1, m_texB);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("missing_texture_stage0", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("missing_texture_stage1", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SUBTRACT, D3DTA_CURRENT, D3DTA_TEXTURE);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	// What a stage without a texture does (gap G16): reads a value, or is skipped, and whether later stages still run
	Case("missing_texture_stage0_select", 16, 16, [&]()
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("missing_texture_stage0_then_stage1", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_CURRENT);
		m_dev->SetTexture(1, m_texB);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("missing_texture_stage1_select", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_CURRENT);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("missing_texture_stage1_then_stage2", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_CURRENT);
		Stage(2, D3DTOP_SUBTRACT, D3DTA_CURRENT, D3DTA_TEXTURE, D3DTOP_SUBTRACT, D3DTA_CURRENT, D3DTA_TEXTURE);
		TSS(2, D3DTSS_TEXCOORDINDEX, 0);
		m_dev->SetTexture(0, m_texA);
		m_dev->SetTexture(2, m_texB);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("missing_texture_stage1_no_texture_arg", 16, 16, [&]()
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_ADD, D3DTA_TFACTOR, D3DTA_CURRENT, D3DTOP_SUBTRACT, D3DTA_CURRENT, D3DTA_TFACTOR);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("specular_add", 16, 16, [&]()
	{
		RS(D3DRS_SPECULARENABLE, TRUE);
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("flat_shading", 16, 16, [&]()
	{
		RS(D3DRS_SHADEMODE, D3DSHADE_FLAT);
		RS(D3DRS_SPECULARENABLE, TRUE);
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f, 0.5f, 0.5f, true);
	});
	Case("alphatest_greaterequal", 16, 16, [&]()
	{
		RS(D3DRS_ALPHATESTENABLE, TRUE);
		RS(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
		RS(D3DRS_ALPHAREF, 0x60);
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	Case("blend_srcalpha", 16, 16, [&]()
	{
		RS(D3DRS_ALPHABLENDENABLE, TRUE);
		RS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		RS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});

	// --- Samplers (64x64 texture with 7 levels of distinct colours on 16x16 pixels: level 2 at a 1:1 footprint)
	auto mipCase = [&](const char* name, float u1, float v1, const std::function<void()>& states)
	{
		Case(name, 16, 16, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			m_dev->SetTexture(0, m_texMip);
			states();
			QuadRhw(16, 16, 0.0f, 0.0f, u1, v1);
		});
	};
	mipCase("mip_point", 1.0f, 1.0f, [&]() { Filter(0, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_POINT); });
	mipCase("mip_none", 1.0f, 1.0f, [&]() { Filter(0, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_NONE); });
	mipCase("mip_trilinear", 1.4f, 1.4f, [&]() { Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_LINEAR); });
	mipCase("mip_linear_point", 1.4f, 1.4f, [&]() { Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_POINT); });
	mipCase("maxmiplevel_1", 0.25f, 0.25f, [&]()
	{
		Filter(0, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_POINT);
		TSS(0, D3DTSS_MAXMIPLEVEL, 1);
	});
	mipCase("setlod_1", 0.25f, 0.25f, [&]()
	{
		Filter(0, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_POINT);
		m_texMip->SetLOD(1);
	});
	mipCase("setlod_2_maxmiplevel_1", 0.25f, 0.25f, [&]()
	{
		Filter(0, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_POINT);
		TSS(0, D3DTSS_MAXMIPLEVEL, 1);
		m_texMip->SetLOD(2);
	});
	mipCase("lodbias_minus1", 1.0f, 1.0f, [&]()
	{
		Filter(0, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_POINT);
		TSS(0, D3DTSS_MIPMAPLODBIAS, FloatBits(-1.0f));
	});
	mipCase("lodbias_plus05_trilinear", 1.0f, 1.0f, [&]()
	{
		Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_LINEAR);
		TSS(0, D3DTSS_MIPMAPLODBIAS, FloatBits(0.5f));
	});
	mipCase("anisotropic_4", 1.0f, 0.25f, [&]()
	{
		Filter(0, D3DTEXF_ANISOTROPIC, D3DTEXF_LINEAR, D3DTEXF_LINEAR);
		TSS(0, D3DTSS_MAXANISOTROPY, 4);
	});
	Case("mag_linear_clamp", 16, 16, [&]()
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texSmall);
		Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
		TSS(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
		TSS(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
	});
	struct Address { DWORD mode; const char* name; DWORD cap; };
	const Address addresses[] =
	{
		{ D3DTADDRESS_WRAP, "address_wrap", D3DPTADDRESSCAPS_WRAP }, { D3DTADDRESS_MIRROR, "address_mirror", D3DPTADDRESSCAPS_MIRROR },
		{ D3DTADDRESS_CLAMP, "address_clamp", D3DPTADDRESSCAPS_CLAMP }, { D3DTADDRESS_BORDER, "address_border", D3DPTADDRESSCAPS_BORDER },
		{ D3DTADDRESS_MIRRORONCE, "address_mirroronce", D3DPTADDRESSCAPS_MIRRORONCE },
	};
	for (const Address& a : addresses)
	{
		if (!(caps.TextureAddressCaps & a.cap))
		{
			Line(std::string("draw.") + a.name, "skipped: not in TextureAddressCaps");
			continue;
		}
		// 24x24 pixels over u, v = -0.5 .. 1.0: every pixel centre is a texel centre of the 16x16 texture
		Case(a.name, 24, 24, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			m_dev->SetTexture(0, m_texA);
			TSS(0, D3DTSS_ADDRESSU, a.mode);
			TSS(0, D3DTSS_ADDRESSV, a.mode);
			TSS(0, D3DTSS_BORDERCOLOR, 0x80FF8040);
			QuadRhw(24, 24, -0.5f, -0.5f, 1.0f, 1.0f);
		});
	}

	// --- Texture coordinates on the tilted 3D plane (bilinear filtering, so tiny coordinate differences stay small)
	auto texCase = [&](const char* name, IDirect3DTexture8* tex, const std::function<void()>& states)
	{
		Case(name, 32, 32, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			m_dev->SetTexture(0, tex);
			Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
			states();
			Quad3D();
		});
	};
	auto setTexMatrix = [&](DWORD stage, float m11, float m12, float m21, float m22, float m31, float m32, float m33, float m41, float m42, float m43)
	{
		D3DMATRIX m;
		Identity(m);
		m._11 = m11; m._12 = m12;
		m._21 = m21; m._22 = m22;
		m._31 = m31; m._32 = m32; m._33 = m33;
		m._41 = m41; m._42 = m42; m._43 = m43;
		m_dev->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + stage), &m);
	};
	texCase("tc_passthru", m_texA, [&]() {});
	texCase("tc_texcoordindex_1", m_texA, [&]() { TSS(0, D3DTSS_TEXCOORDINDEX, 1); });
	texCase("tc_transform_count2", m_texA, [&]()
	{
		// rotation and scale, translation in the third row (2D coordinates are expanded to (u, v, 1))
		setTexMatrix(0, 0.8f, 0.6f, -0.6f, 0.8f, 0.25f, 0.1f, 1.0f, 0.0f, 0.0f, 0.0f);
		TSS(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
	});
	texCase("tc_cameraspaceposition", m_texA, [&]()
	{
		TSS(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION);
		setTexMatrix(0, 0.1f, 0.0f, 0.0f, 0.1f, 0.03f, 0.02f, 1.0f, 0.5f, 0.5f, 0.0f);
		TSS(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
	});
	texCase("tc_cameraspacenormal", m_texA, [&]()
	{
		TSS(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACENORMAL);
		setTexMatrix(0, 2.0f, 0.0f, 0.0f, -2.0f, 0.0f, 0.0f, 1.0f, 0.5f, 0.5f, 0.0f);
		TSS(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
	});
	texCase("tc_reflection", m_texA, [&]()
	{
		TSS(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR);
		setTexMatrix(0, 1.5f, 0.0f, 0.0f, -1.5f, 0.0f, 0.0f, 1.0f, 0.5f, 0.5f, 0.0f);
		TSS(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
	});
	texCase("tc_reflection_localviewer", m_texA, [&]()
	{
		RS(D3DRS_LOCALVIEWER, TRUE);
		TSS(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR);
		setTexMatrix(0, 1.5f, 0.0f, 0.0f, -1.5f, 0.0f, 0.0f, 1.0f, 0.5f, 0.5f, 0.0f);
		TSS(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
	});
	texCase("tc_projected_count3", m_texA, [&]()
	{
		// (0.5 x + 0.5 z, -0.5 y + 0.5 z, z) / z: a projector at the camera, like the projected shadows and decals
		TSS(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION);
		setTexMatrix(0, 0.5f, 0.0f, 0.0f, -0.5f, 0.5f, 0.5f, 1.0f, 0.0f, 0.0f, 0.0f);
		TSS(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED);
	});
	texCase("tc_projected_count4", m_texA, [&]()
	{
		TSS(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION);
		D3DMATRIX m;
		memset(&m, 0, sizeof(m));
		m._11 = 0.5f; m._22 = -0.5f; m._31 = 0.5f; m._32 = 0.5f; m._34 = 1.0f; m._43 = 0.0f;
		m_dev->SetTransform(D3DTS_TEXTURE0, &m);
		TSS(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT4 | D3DTTFF_PROJECTED);
	});

	// --- Fog (stage 0 selects the diffuse colour)
	auto fogCase = [&](const char* name, bool rhw, const std::function<void()>& states)
	{
		Case(name, 32, 32, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
			RS(D3DRS_FOGENABLE, TRUE);
			states();
			if (rhw)
				QuadRhw(32, 32, 0.0f, 0.0f, 1.0f, 1.0f, 0.1f, 0.9f);
			else
				Quad3D();
		});
	};
	fogCase("fog_vertex_linear", false, [&]()
	{
		RS(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
		RS(D3DRS_FOGSTART, FloatBits(4.0f));
		RS(D3DRS_FOGEND, FloatBits(9.0f));
	});
	fogCase("fog_vertex_linear_range", false, [&]()
	{
		// distances 6.8 .. 11.3 on screen, 14.6 .. 16.5 at the (clipped) corners
		RS(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
		RS(D3DRS_RANGEFOGENABLE, TRUE);
		RS(D3DRS_FOGSTART, FloatBits(5.0f));
		RS(D3DRS_FOGEND, FloatBits(20.0f));
	});
	fogCase("fog_vertex_linear_inside", false, [&]()
	{
		// no clamping at the corners (z 3.5 .. 8.5)
		RS(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
		RS(D3DRS_FOGSTART, FloatBits(2.0f));
		RS(D3DRS_FOGEND, FloatBits(12.0f));
	});
	fogCase("fog_vertex_exp", false, [&]()
	{
		RS(D3DRS_FOGVERTEXMODE, D3DFOG_EXP);
		RS(D3DRS_FOGDENSITY, FloatBits(0.15f));
	});
	fogCase("fog_table_linear", false, [&]()
	{
		RS(D3DRS_FOGTABLEMODE, D3DFOG_LINEAR);
		RS(D3DRS_FOGSTART, FloatBits(4.0f));
		RS(D3DRS_FOGEND, FloatBits(9.0f));
	});
	fogCase("fog_table_exp2", false, [&]()
	{
		RS(D3DRS_FOGTABLEMODE, D3DFOG_EXP2);
		RS(D3DRS_FOGDENSITY, FloatBits(0.12f));
	});
	fogCase("fog_rhw_specular_alpha", true, [&]() {});
	fogCase("fog_rhw_vertexmode_linear", true, [&]()
	{
		RS(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
		RS(D3DRS_FOGSTART, FloatBits(0.2f));
		RS(D3DRS_FOGEND, FloatBits(0.8f));
	});
	fogCase("fog_rhw_table_linear", true, [&]()
	{
		RS(D3DRS_FOGTABLEMODE, D3DFOG_LINEAR);
		RS(D3DRS_FOGSTART, FloatBits(0.2f));
		RS(D3DRS_FOGEND, FloatBits(0.8f));
	});

	// --- Bump mapping: stage 0 diffuse, stage 1 BUMPENVMAP(LUMINANCE) with the bump texture, stage 2 adds the
	// environment texture at the perturbed coordinates of set 1.
	auto bumpCase = [&](const char* name, IDirect3DTexture8* bump, DWORD op, DWORD envFilter)
	{
		if (!bump || !(caps.TextureOpCaps & (1u << (op - 1))))
		{
			Line(std::string("draw.") + name, "skipped: format or operation not supported");
			return;
		}
		Case(name, 16, 16, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
			Stage(1, op, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_CURRENT);
			Stage(2, D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_CURRENT);
			TSS(1, D3DTSS_TEXCOORDINDEX, 0);
			TSS(2, D3DTSS_TEXCOORDINDEX, 1);
			TSS(1, D3DTSS_BUMPENVMAT00, FloatBits(0.25f));
			TSS(1, D3DTSS_BUMPENVMAT01, FloatBits(0.1f));
			TSS(1, D3DTSS_BUMPENVMAT10, FloatBits(-0.1f));
			TSS(1, D3DTSS_BUMPENVMAT11, FloatBits(0.25f));
			TSS(1, D3DTSS_BUMPENVLSCALE, FloatBits(0.75f));
			TSS(1, D3DTSS_BUMPENVLOFFSET, FloatBits(0.2f));
			Filter(2, envFilter, envFilter, D3DTEXF_NONE);
			m_dev->SetTexture(1, bump);
			m_dev->SetTexture(2, m_texB);
			QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
		});
	};
	bumpCase("bump_envmap_point", m_texBump, D3DTOP_BUMPENVMAP, D3DTEXF_POINT);
	bumpCase("bump_envmap_linear", m_texBump, D3DTOP_BUMPENVMAP, D3DTEXF_LINEAR);
	bumpCase("bump_envmap_luminance", m_texBumpL, D3DTOP_BUMPENVMAPLUMINANCE, D3DTEXF_LINEAR);

	// --- Lighting (M6) on the tilted plane as a 12 x 12 grid (per-vertex lighting sampled at 169 vertices). Stage 0
	// shows the lit diffuse colour; specular cases add the lit specular colour (SPECULARENABLE).
	auto colorValue = [](float r, float g, float b, float a)
	{
		D3DCOLORVALUE c;
		c.r = r; c.g = g; c.b = b; c.a = a;
		return c;
	};
	auto setMaterial = [&](D3DCOLORVALUE diffuse, D3DCOLORVALUE ambient, D3DCOLORVALUE specular, D3DCOLORVALUE emissive, float power)
	{
		D3DMATERIAL8 m;
		m.Diffuse = diffuse;
		m.Ambient = ambient;
		m.Specular = specular;
		m.Emissive = emissive;
		m.Power = power;
		m_dev->SetMaterial(&m);
	};
	auto defaultMaterial = [&]()
	{
		setMaterial(colorValue(0.9f, 0.75f, 0.6f, 0.8f), colorValue(0.5f, 0.6f, 0.7f, 1.0f), colorValue(0.8f, 0.8f, 0.9f, 0.6f), colorValue(0.0f, 0.0f, 0.0f, 0.0f), 12.0f);
	};
	auto light = [&](DWORD /*index*/, D3DLIGHTTYPE type, D3DCOLORVALUE diffuse, float px, float py, float pz, float dx, float dy, float dz)
	{
		D3DLIGHT8 l;
		memset(&l, 0, sizeof(l));
		l.Type = type;
		l.Diffuse = diffuse;
		l.Specular = colorValue(1.0f, 0.95f, 0.8f, 1.0f);
		l.Ambient = colorValue(0.0f, 0.0f, 0.0f, 0.0f);
		l.Position.x = px; l.Position.y = py; l.Position.z = pz;
		l.Direction.x = dx; l.Direction.y = dy; l.Direction.z = dz;
		l.Range = 100.0f;
		l.Attenuation0 = 1.0f;
		l.Falloff = 1.0f;
		l.Theta = 0.5f;
		l.Phi = 1.0f;
		return l;
	};
	auto setLight = [&](DWORD index, const D3DLIGHT8& l)
	{
		m_dev->SetLight(index, &l);
		m_dev->LightEnable(index, TRUE);
	};
	auto sun = [&](DWORD index)
	{
		// like the game's in-game lights: directional, from above and the side
		setLight(index, light(index, D3DLIGHT_DIRECTIONAL, colorValue(0.85f, 0.8f, 0.7f, 1.0f), 0, 0, 0, 0.4f, -0.3f, 0.85f));
	};
	// The grid has interior triangle edges, and the lit colour's gradient changes across them. On a multisampled back
	// buffer the samples of a pixel on such an edge take the colours of both triangles (each evaluated at the pixel
	// centre), while the D3D8 reference is drawn single-sampled: up to about 6 levels on steep gradients (specular,
	// spot and range edges). Measured: with AntiAliasing = 0 every grid case matches D3D8 within 2. The exact
	// per-vertex results are checked by the probe cases below, which have no interior edges.
	const char* gridMsaa = m_backBufferMsaa ? MSAA_GRID_NOTE : nullptr;
	auto litCase = [&](const char* name, const std::function<void()>& states, UINT grid = 12, float normalScale = 1.0f, bool withNormal = true)
	{
		Case(name, 32, 32, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
			RS(D3DRS_LIGHTING, TRUE);
			RS(D3DRS_COLORVERTEX, FALSE);
			defaultMaterial();
			states();
			if (grid)
				Grid3D(grid, normalScale, withNormal);
		}, grid ? gridMsaa : nullptr);
	};

	litCase("light_off_vertex_colour", [&]() { RS(D3DRS_LIGHTING, FALSE); });
	litCase("light_none_ambient_emissive", [&]()
	{
		RS(D3DRS_AMBIENT, 0x00305070);
		setMaterial(colorValue(0.9f, 0.75f, 0.6f, 0.8f), colorValue(0.5f, 0.6f, 0.7f, 1.0f), colorValue(0, 0, 0, 0), colorValue(0.2f, 0.1f, 0.05f, 0.5f), 0.0f);
	});
	litCase("light_directional", [&]() { sun(0); });
	litCase("light_directional_global_ambient", [&]()
	{
		RS(D3DRS_AMBIENT, 0x00383228);
		sun(0);
	});
	litCase("light_directional_unnormalized_dir", [&]()
	{
		setLight(0, light(0, D3DLIGHT_DIRECTIONAL, colorValue(0.9f, 0.9f, 0.9f, 1.0f), 0, 0, 0, 1.2f, -0.9f, 2.55f));
	});
	litCase("light_directional_light_ambient", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_DIRECTIONAL, colorValue(0.6f, 0.7f, 0.5f, 1.0f), 0, 0, 0, -0.3f, 0.2f, 0.9f);
		l.Ambient = colorValue(0.25f, 0.2f, 0.3f, 1.0f);
		setLight(0, l);
	});
	litCase("light_directional_colorvertex_game", [&]()
	{
		// the game's in-game setup: COLORVERTEX, diffuse and ambient from the vertex colour, global ambient
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
		RS(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_COLOR1);
		RS(D3DRS_AMBIENT, 0x003A352C);
		sun(0);
		setLight(1, light(1, D3DLIGHT_DIRECTIONAL, colorValue(0.3f, 0.3f, 0.4f, 1.0f), 0, 0, 0, -0.6f, 0.5f, 0.4f));
		setLight(2, light(2, D3DLIGHT_DIRECTIONAL, colorValue(0.2f, 0.25f, 0.2f, 1.0f), 0, 0, 0, 0.1f, 0.9f, 0.3f));
	});
	litCase("light_point", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_POINT, colorValue(1.0f, 0.9f, 0.7f, 1.0f), 2.0f, 1.0f, 2.0f, 0, 0, 0);
		l.Attenuation0 = 0.2f;
		l.Attenuation1 = 0.1f;
		l.Attenuation2 = 0.02f;
		l.Ambient = colorValue(0.1f, 0.05f, 0.0f, 1.0f);
		setLight(0, l);
	});
	litCase("light_point_inverse_distance", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_POINT, colorValue(3.0f, 2.5f, 2.0f, 1.0f), -1.0f, -2.0f, 1.0f, 0, 0, 0);
		l.Attenuation0 = 0.0f;
		l.Attenuation1 = 1.0f;
		setLight(0, l);
	});
	litCase("light_point_range", [&]()
	{
		// vertices farther than 6.5 from the light get nothing from it (diffuse and ambient)
		D3DLIGHT8 l = light(0, D3DLIGHT_POINT, colorValue(1.0f, 1.0f, 1.0f, 1.0f), 0.0f, 0.0f, 1.0f, 0, 0, 0);
		l.Range = 6.5f;
		l.Ambient = colorValue(0.2f, 0.2f, 0.0f, 1.0f);
		setLight(0, l);
	});
	litCase("light_spot", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_SPOT, colorValue(1.0f, 1.0f, 0.9f, 1.0f), 0.0f, 0.0f, 0.0f, 0.1f, 0.05f, 1.0f);
		l.Theta = 0.6f;
		l.Phi = 1.2f;
		l.Falloff = 1.0f;
		setLight(0, l);
	});
	litCase("light_spot_falloff", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_SPOT, colorValue(1.0f, 0.8f, 1.0f, 1.0f), 1.0f, -1.0f, 0.5f, -0.1f, 0.15f, 1.0f);
		l.Theta = 0.3f;
		l.Phi = 1.4f;
		l.Falloff = 2.5f;
		l.Attenuation0 = 0.5f;
		l.Attenuation1 = 0.05f;
		setLight(0, l);
	});
	litCase("light_four_mixed", [&]()
	{
		// the shell map's set: point lights and directional lights together
		RS(D3DRS_AMBIENT, 0x00202020);
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
		sun(0);
		D3DLIGHT8 p1 = light(1, D3DLIGHT_POINT, colorValue(0.8f, 0.3f, 0.1f, 1.0f), -3.0f, 2.0f, 3.0f, 0, 0, 0);
		p1.Attenuation0 = 0.0f; p1.Attenuation1 = 0.0f; p1.Attenuation2 = 0.05f; p1.Range = 12.0f;
		setLight(1, p1);
		D3DLIGHT8 p2 = light(2, D3DLIGHT_POINT, colorValue(0.1f, 0.4f, 0.9f, 1.0f), 4.0f, -3.0f, 4.0f, 0, 0, 0);
		p2.Attenuation0 = 0.3f; p2.Attenuation1 = 0.1f; p2.Range = 9.0f;
		setLight(2, p2);
		setLight(3, light(3, D3DLIGHT_DIRECTIONAL, colorValue(0.2f, 0.3f, 0.2f, 1.0f), 0, 0, 0, -0.5f, -0.5f, 0.7f));
	});
	litCase("light_eight", [&]()
	{
		for (DWORD i = 0; i < 8; ++i)
		{
			const float a = 0.8f * (float)i;
			setLight(i, light(i, D3DLIGHT_DIRECTIONAL, colorValue(0.08f + 0.02f * i, 0.12f, 0.15f - 0.01f * i, 1.0f), 0, 0, 0, cosf(a) * 0.6f, sinf(a) * 0.6f, 0.8f));
		}
	});
	litCase("light_sparse_indices", [&]()
	{
		// lights 1 and 5 enabled, 0 enabled then disabled
		sun(0);
		m_dev->LightEnable(0, FALSE);
		setLight(1, light(1, D3DLIGHT_DIRECTIONAL, colorValue(0.7f, 0.5f, 0.3f, 1.0f), 0, 0, 0, 0.3f, 0.3f, 0.9f));
		setLight(5, light(5, D3DLIGHT_DIRECTIONAL, colorValue(0.2f, 0.4f, 0.6f, 1.0f), 0, 0, 0, -0.3f, -0.3f, 0.9f));
	});
	// Material sources: every source with COLORVERTEX on, and the same states with COLORVERTEX off (sources ignored)
	for (int colorVertex = 0; colorVertex < 2; ++colorVertex)
	{
		Case(colorVertex ? "light_sources_colorvertex" : "light_sources_no_colorvertex", 32, 32, [&]()
		{
			Stage(0, D3DTOP_ADD, D3DTA_DIFFUSE, D3DTA_SPECULAR, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
			RS(D3DRS_LIGHTING, TRUE);
			RS(D3DRS_COLORVERTEX, colorVertex ? TRUE : FALSE);
			RS(D3DRS_SPECULARENABLE, TRUE);
			RS(D3DRS_AMBIENT, 0x00404040);
			RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR2);
			RS(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_COLOR1);
			RS(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR1);
			RS(D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_COLOR2);
			setMaterial(colorValue(0.5f, 0.5f, 0.5f, 0.5f), colorValue(0.2f, 0.3f, 0.4f, 1.0f), colorValue(0.6f, 0.6f, 0.6f, 0.4f), colorValue(0.05f, 0.1f, 0.0f, 0.0f), 6.0f);
			sun(0);
			Grid3D(12);
		}, gridMsaa);
	}
	litCase("light_diffuse_alpha_source", [&]()
	{
		// the lit diffuse alpha (diffuse source alpha) shown as colour
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE | D3DTA_ALPHAREPLICATE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
		sun(0);
	});
	litCase("light_specular_alpha", [&]()
	{
		// the lit specular alpha (specular source alpha), read through D3DTA_SPECULAR
		Stage(0, D3DTOP_SELECTARG1, D3DTA_SPECULAR | D3DTA_ALPHAREPLICATE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR2);
		sun(0);
	});
	litCase("light_specular_alpha_material", [&]()
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_SPECULAR | D3DTA_ALPHAREPLICATE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		RS(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
		sun(0);
	});
	litCase("light_specular_off_reads_specular", [&]()
	{
		// SPECULARENABLE off: what D3DTA_SPECULAR reads after lighting
		Stage(0, D3DTOP_SELECTARG1, D3DTA_SPECULAR, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		sun(0);
	});
	litCase("light_specular", [&]()
	{
		RS(D3DRS_SPECULARENABLE, TRUE);
		sun(0);
	});
	litCase("light_specular_localviewer", [&]()
	{
		RS(D3DRS_SPECULARENABLE, TRUE);
		RS(D3DRS_LOCALVIEWER, TRUE);
		sun(0);
	});
	litCase("light_specular_point_localviewer", [&]()
	{
		RS(D3DRS_SPECULARENABLE, TRUE);
		RS(D3DRS_LOCALVIEWER, TRUE);
		D3DLIGHT8 l = light(0, D3DLIGHT_POINT, colorValue(0.7f, 0.7f, 0.7f, 1.0f), 1.0f, 0.5f, 2.5f, 0, 0, 0);
		l.Attenuation0 = 0.5f;
		l.Attenuation1 = 0.05f;
		setLight(0, l);
	});
	litCase("light_specular_power_0", [&]()
	{
		RS(D3DRS_SPECULARENABLE, TRUE);
		setMaterial(colorValue(0.9f, 0.75f, 0.6f, 0.8f), colorValue(0.5f, 0.6f, 0.7f, 1.0f), colorValue(0.3f, 0.2f, 0.1f, 0.6f), colorValue(0, 0, 0, 0), 0.0f);
		sun(0);
	});
	litCase("light_specular_grazing", [&]()
	{
		// the light comes from behind the plane for part of the vertices (N.L < 0, N.H may be > 0)
		RS(D3DRS_SPECULARENABLE, TRUE);
		RS(D3DRS_LOCALVIEWER, TRUE);
		setMaterial(colorValue(0.9f, 0.75f, 0.6f, 0.8f), colorValue(0.5f, 0.6f, 0.7f, 1.0f), colorValue(1.0f, 1.0f, 1.0f, 1.0f), colorValue(0, 0, 0, 0), 2.0f);
		setLight(0, light(0, D3DLIGHT_DIRECTIONAL, colorValue(0.8f, 0.8f, 0.8f, 1.0f), 0, 0, 0, 0.98f, 0.0f, -0.2f));
	});
	// The world matrix scales by 2: the image is the same (the projection divides by z), but the transformed normals
	// change length, and NORMALIZENORMALS brings them back to unit length.
	auto scaleWorld = [&](float s)
	{
		D3DMATRIX w;
		Identity(w);
		w._11 = w._22 = w._33 = s;
		m_dev->SetTransform(D3DTS_WORLD, &w);
	};
	litCase("light_world_scaled", [&]() { scaleWorld(2.0f); sun(0); });
	litCase("light_world_scaled_normalize", [&]()
	{
		RS(D3DRS_NORMALIZENORMALS, TRUE);
		scaleWorld(2.0f);
		sun(0);
	});
	litCase("light_world_scaled_point", [&]()
	{
		scaleWorld(1.5f);
		D3DLIGHT8 l = light(0, D3DLIGHT_POINT, colorValue(1.0f, 0.9f, 0.7f, 1.0f), 2.0f, 1.0f, 3.0f, 0, 0, 0);
		l.Attenuation0 = 0.2f;
		l.Attenuation1 = 0.08f;
		setLight(0, l);
	});
	litCase("light_unnormalized_short_normals", [&]() { sun(0); }, 12, 0.6f);
	litCase("light_normalize_short_normals", [&]()
	{
		RS(D3DRS_NORMALIZENORMALS, TRUE);
		sun(0);
	}, 12, 0.6f);
	litCase("light_unnormalized_long_normals", [&]()
	{
		RS(D3DRS_AMBIENT, 0x00101010);
		setLight(0, light(0, D3DLIGHT_DIRECTIONAL, colorValue(0.5f, 0.45f, 0.4f, 1.0f), 0, 0, 0, 0.4f, -0.3f, 0.85f));
	}, 12, 1.5f);
	litCase("light_rotated_view", [&]()
	{
		// a view rotation, so light directions and positions really go through the view transform
		D3DMATRIX view;
		Identity(view);
		const float a = 0.3f, c = cosf(a), s = sinf(a);
		view._11 = c; view._13 = -s; view._31 = s; view._33 = c;
		view._41 = 1.5f; view._43 = -1.5f;
		D3DMATRIX world;
		Identity(world);
		world._11 = c; world._13 = s; world._31 = -s; world._33 = c;	// the inverse rotation keeps the plane on screen
		m_dev->SetTransform(D3DTS_VIEW, &view);
		m_dev->SetTransform(D3DTS_WORLD, &world);
		sun(0);
		D3DLIGHT8 l = light(1, D3DLIGHT_POINT, colorValue(0.6f, 0.6f, 0.2f, 1.0f), 1.0f, 2.0f, 2.0f, 0, 0, 0);
		l.Attenuation0 = 0.4f; l.Attenuation1 = 0.1f;
		setLight(1, l);
		RS(D3DRS_SPECULARENABLE, TRUE);
	});
	litCase("light_no_normal", [&]() { sun(0); RS(D3DRS_AMBIENT, 0x00402010); }, 12, 1.0f, false);
	litCase("light_textured_modulate", [&]()
	{
		// lit diffuse times a texture, as the game draws its models
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
		RS(D3DRS_AMBIENT, 0x00303030);
		sun(0);
	});
	// Exact per-vertex probes: one point per pixel (Points3D), each pixel one lighting result
	auto probeCase = [&](const char* name, const std::function<void()>& states, int variant = 0)
	{
		Case(name, 32, 32, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
			RS(D3DRS_LIGHTING, TRUE);
			RS(D3DRS_COLORVERTEX, FALSE);
			defaultMaterial();
			states();
			Points3D(variant);
		});
	};
	// specular only: the lit diffuse is black, so the pixel is the specular add
	auto specularOnly = [&](float power)
	{
		RS(D3DRS_SPECULARENABLE, TRUE);
		setMaterial(colorValue(0, 0, 0, 1.0f), colorValue(0, 0, 0, 1.0f), colorValue(1.0f, 1.0f, 1.0f, 1.0f), colorValue(0, 0, 0, 0), power);
	};
	auto readSpecular = [&](bool alpha)
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_SPECULAR | (alpha ? D3DTA_ALPHAREPLICATE : 0), D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
	};
	probeCase("probe_off", [&]() { RS(D3DRS_LIGHTING, FALSE); });
	probeCase("probe_directional", [&]() { sun(0); });
	probeCase("probe_directional_ambient_colorvertex", [&]()
	{
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
		RS(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_COLOR1);
		RS(D3DRS_AMBIENT, 0x003A352C);
		sun(0);
		setLight(1, light(1, D3DLIGHT_DIRECTIONAL, colorValue(0.3f, 0.3f, 0.4f, 1.0f), 0, 0, 0, -0.6f, 0.5f, 0.4f));
	});
	probeCase("probe_point_atten", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_POINT, colorValue(1.0f, 0.9f, 0.7f, 1.0f), 1.0f, 0.5f, 1.0f, 0, 0, 0);
		l.Attenuation0 = 0.2f;
		l.Attenuation1 = 0.1f;
		l.Attenuation2 = 0.02f;
		setLight(0, l);
	});
	probeCase("probe_point_range", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_POINT, colorValue(1.0f, 1.0f, 1.0f, 1.0f), 0.0f, 0.0f, 1.0f, 0, 0, 0);
		l.Range = 5.0f;
		l.Ambient = colorValue(0.2f, 0.2f, 0.0f, 1.0f);
		setLight(0, l);
	});
	probeCase("probe_spot", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_SPOT, colorValue(1.0f, 1.0f, 0.9f, 1.0f), 0.0f, 0.0f, 0.0f, 0.1f, 0.05f, 1.0f);
		l.Theta = 0.6f;
		l.Phi = 1.2f;
		l.Falloff = 1.0f;
		setLight(0, l);
	});
	probeCase("probe_spot_falloff", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_SPOT, colorValue(1.0f, 0.8f, 1.0f, 1.0f), 0.0f, 0.0f, 0.0f, -0.1f, 0.15f, 1.0f);
		l.Theta = 0.3f;
		l.Phi = 1.4f;
		l.Falloff = 2.5f;
		setLight(0, l);
	});
	probeCase("probe_spot_falloff_half", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_SPOT, colorValue(1.0f, 1.0f, 1.0f, 1.0f), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
		l.Theta = 0.2f;
		l.Phi = 1.6f;
		l.Falloff = 0.5f;
		setLight(0, l);
	});
	probeCase("probe_spec_dir", [&]() { specularOnly(12.0f); sun(0); });
	probeCase("probe_spec_dir_power2", [&]() { specularOnly(2.0f); sun(0); });
	probeCase("probe_spec_dir_power40", [&]() { specularOnly(40.0f); sun(0); });
	probeCase("probe_spec_localviewer", [&]() { specularOnly(12.0f); RS(D3DRS_LOCALVIEWER, TRUE); sun(0); });
	probeCase("probe_spec_point_localviewer", [&]()
	{
		specularOnly(8.0f);
		RS(D3DRS_LOCALVIEWER, TRUE);
		setLight(0, light(0, D3DLIGHT_POINT, colorValue(0.7f, 0.7f, 0.7f, 1.0f), 1.0f, 0.5f, 2.5f, 0, 0, 0));
	});
	probeCase("probe_spec_alpha_on_material", [&]()
	{
		specularOnly(12.0f);
		readSpecular(true);
		D3DLIGHT8 l = light(0, D3DLIGHT_DIRECTIONAL, colorValue(1, 1, 1, 1), 0, 0, 0, 0.4f, -0.3f, 0.85f);
		l.Specular = colorValue(0, 0, 0, 0);
		setLight(0, l);
		setMaterial(colorValue(0, 0, 0, 1.0f), colorValue(0, 0, 0, 1.0f), colorValue(1.0f, 1.0f, 1.0f, 0.6f), colorValue(0, 0, 0, 0), 12.0f);
		RS(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
	});
	probeCase("probe_spec_alpha_on_color2", [&]()
	{
		specularOnly(12.0f);
		readSpecular(true);
		D3DLIGHT8 l = light(0, D3DLIGHT_DIRECTIONAL, colorValue(1, 1, 1, 1), 0, 0, 0, 0.4f, -0.3f, 0.85f);
		l.Specular = colorValue(0, 0, 0, 0);
		setLight(0, l);
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR2);
	});
	probeCase("probe_spec_off_rgb", [&]() { readSpecular(false); sun(0); });
	probeCase("probe_spec_off_alpha", [&]() { readSpecular(true); sun(0); });
	probeCase("probe_spec_off_rgb_no_specular_fvf", [&]() { readSpecular(false); sun(0); }, 1);
	probeCase("probe_spec_off_alpha_no_specular_fvf", [&]() { readSpecular(true); sun(0); }, 1);
	probeCase("probe_spec_on_no_specular_fvf", [&]() { specularOnly(12.0f); sun(0); }, 1);
	probeCase("probe_diffuse_source_no_diffuse_fvf", [&]()
	{
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
		sun(0);
	}, 2);
	probeCase("probe_off_no_diffuse_fvf", [&]() { RS(D3DRS_LIGHTING, FALSE); }, 2);
	probeCase("probe_off_spec_no_specular_fvf", [&]() { RS(D3DRS_LIGHTING, FALSE); readSpecular(false); }, 1);
	probeCase("probe_off_spec_alpha_no_specular_fvf", [&]() { RS(D3DRS_LIGHTING, FALSE); readSpecular(true); }, 1);
	probeCase("probe_off_diffuse_alpha_no_diffuse_fvf", [&]()
	{
		RS(D3DRS_LIGHTING, FALSE);
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE | D3DTA_ALPHAREPLICATE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
	}, 2);
	probeCase("probe_spec_on_alpha_no_specular_fvf", [&]()
	{
		// SPECULARENABLE with the specular source COLOR2 but no vertex specular: the material is used
		specularOnly(12.0f);
		readSpecular(true);
		D3DLIGHT8 l = light(0, D3DLIGHT_DIRECTIONAL, colorValue(1, 1, 1, 1), 0, 0, 0, 0.4f, -0.3f, 0.85f);
		l.Specular = colorValue(0, 0, 0, 0);
		setLight(0, l);
		setMaterial(colorValue(0, 0, 0, 1.0f), colorValue(0, 0, 0, 1.0f), colorValue(1.0f, 1.0f, 1.0f, 0.3f), colorValue(0, 0, 0, 0), 12.0f);
		RS(D3DRS_COLORVERTEX, TRUE);
		RS(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR2);
	}, 1);
	probeCase("probe_ten_lights", [&]()
	{
		// D3DCAPS8.MaxActiveLights is 10 on the oracle device
		for (DWORD i = 0; i < 10; ++i)
		{
			const float a = 0.63f * (float)i;
			setLight(i, light(i, D3DLIGHT_DIRECTIONAL, colorValue(0.07f + 0.01f * i, 0.1f, 0.12f - 0.01f * i, 1.0f), 0, 0, 0, cosf(a) * 0.7f, sinf(a) * 0.7f, 0.7f));
		}
	});
	probeCase("probe_spot_theta_equals_phi", [&]()
	{
		D3DLIGHT8 l = light(0, D3DLIGHT_SPOT, colorValue(1.0f, 1.0f, 1.0f, 1.0f), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
		l.Theta = 0.8f;
		l.Phi = 0.8f;
		setLight(0, l);
	});

	litCase("light_rhw_ignored", [&]()
	{
		// LIGHTING has no effect on pre-transformed vertices
		sun(0);
		RS(D3DRS_AMBIENT, 0x00FF00FF);
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		QuadRhw(32, 32, 0.0f, 0.0f, 1.0f, 1.0f);
	}, 0);

	// --- Cube textures
	if (m_cube)
	{
		auto cubeCase = [&](const char* name, DWORD texgen, DWORD filter, const char* known)
		{
			Case(name, 32, 32, [&]()
			{
				Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
				m_dev->SetTexture(0, m_cube);
				Filter(0, filter, filter, D3DTEXF_NONE);
				TSS(0, D3DTSS_TEXCOORDINDEX, texgen);
				Quad3D();
			}, known);
		};
		cubeCase("cube_reflection", D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR, D3DTEXF_LINEAR, nullptr);
		cubeCase("cube_normal", D3DTSS_TCI_CAMERASPACENORMAL, D3DTEXF_LINEAR, nullptr);
		cubeCase("cube_position_point", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTEXF_POINT, nullptr);
		// The coordinates cross face edges here: D3D11 always filters cube maps across faces (seamless), the D3D8
		// driver within one face, so bilinear samples next to an edge differ (gap G19). Never used by the game.
		cubeCase("cube_position_linear", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTEXF_LINEAR, "seamless cube filtering at face edges, G19");
	}
	else
	{
		Line("draw.cube", "skipped: no cube texture");
	}

	RunM7(caps);
	RunM8(caps);
	RunM9(caps);

	Line("drawtest.cases", std::to_string(m_cases) + (m_haveReference ? ", " + std::to_string(m_matched) + " match D3D8 within 2, " + std::to_string(m_known)
		+ " known differences, " + std::to_string(m_failed) + " differ" : ""), m_failed != 0);
	Release(m_d3d);
}

// ---------------------------------------------------------------------------------------------------
// M7: stencil, ZBIAS, COLORWRITEENABLE, clip planes, point sprites, WRAPn

namespace
{
struct ColorVertexRhw { float x, y, z, rhw; DWORD diffuse; };
const DWORD COLOR_RHW_FVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
struct PointRhw { float x, y, z, rhw; DWORD diffuse; float u, v; };
const DWORD POINT_RHW_FVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
struct ColorVertex3D { float x, y, z; DWORD diffuse; float u, v; };
const DWORD COLOR_3D_FVF = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;
struct PointSize3D { float x, y, z, size; DWORD diffuse; float u, v; };
const DWORD POINT_PSIZE_FVF = D3DFVF_XYZ | D3DFVF_PSIZE | D3DFVF_DIFFUSE | D3DFVF_TEX1;
const double DEPTH_UNIT = 1.0 / 16777216.0;	///< 2^-24, one step of a 24-bit depth buffer

std::string HexName(DWORD v)
{
	char buf[12];
	snprintf(buf, sizeof(buf), "%lX", (unsigned long)v);
	return buf;
}

void MatrixRows(D3DMATRIX& m, const float* rows16)
{
	memcpy(&m, rows16, sizeof(m));
}
}

void DrawTests::PerspectiveProjection()
{
	D3DMATRIX proj;
	memset(&proj, 0, sizeof(proj));
	const float zn = 1.0f, zf = 100.0f;
	proj._11 = 1.0f;
	proj._22 = 1.0f;
	proj._33 = zf / (zf - zn);
	proj._34 = 1.0f;
	proj._43 = -zn * zf / (zf - zn);
	m_dev->SetTransform(D3DTS_PROJECTION, &proj);
}

void DrawTests::DrawRects(const std::vector<ColorRect>& rects)
{
	if (rects.empty())
		return;
	std::vector<ColorVertexRhw> v;
	v.reserve(rects.size() * 6);
	for (const ColorRect& r : rects)
	{
		// D3D9 pixel centres are at integers, so pixel x covers [x - 0.5, x + 0.5)
		const float l = r.x0 - 0.5f, t = r.y0 - 0.5f, rr = r.x1 - 0.5f, b = r.y1 - 0.5f;
		const ColorVertexRhw tl = { l, t, r.zTop, 1.0f, r.color }, tr = { rr, t, r.zTop, 1.0f, r.color };
		const ColorVertexRhw bl = { l, b, r.zBottom, 1.0f, r.color }, br = { rr, b, r.zBottom, 1.0f, r.color };
		v.push_back(tl);
		v.push_back(tr);
		v.push_back(bl);
		v.push_back(bl);
		v.push_back(tr);
		v.push_back(br);
	}
	m_dev->SetVertexShader(COLOR_RHW_FVF);
	m_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)rects.size() * 2, v.data(), sizeof(ColorVertexRhw));
}

void DrawTests::ReadStencil(UINT w, UINT h)
{
	Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
	RS(D3DRS_ZENABLE, D3DZB_FALSE);
	RS(D3DRS_ZWRITEENABLE, FALSE);
	RS(D3DRS_COLORWRITEENABLE, 0xF);
	RS(D3DRS_ALPHABLENDENABLE, TRUE);
	RS(D3DRS_SRCBLEND, D3DBLEND_ONE);
	RS(D3DRS_DESTBLEND, D3DBLEND_ONE);
	RS(D3DRS_BLENDOP, D3DBLENDOP_ADD);
	RS(D3DRS_STENCILENABLE, TRUE);
	RS(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
	RS(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
	RS(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
	RS(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
	RS(D3DRS_STENCILWRITEMASK, 0);
	for (DWORD b = 0; b < 8; ++b)
	{
		RS(D3DRS_STENCILMASK, 1u << b);
		RS(D3DRS_STENCILREF, 1u << b);
		DrawRects({ { 0.0f, 0.0f, (float)w, (float)h, 0.5f, 0.5f, (1u << b) << 16 } });
	}
	RS(D3DRS_STENCILENABLE, FALSE);
	RS(D3DRS_ALPHABLENDENABLE, FALSE);
}

void DrawTests::RunM7(const D3DCAPS8& caps)
{
	const char* edgeMsaa = m_backBufferMsaa ? MSAA_EDGE_NOTE : nullptr;
	auto diffuseOnly = [&]()
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
	};
	auto setTransform = [&](D3DTRANSFORMSTATETYPE t, const float* rows16)
	{
		D3DMATRIX m;
		MatrixRows(m, rows16);
		m_dev->SetTransform(t, &m);
	};

	// --- ZBIAS (G12). D3D8 has only an integer bias (0..16); the game uses 7 and 8 (decals, water tracks, scene
	// passes). Measured on D3D8: a reference rectangle at depth z0 is written, then 1-pixel rectangles at z0 + k * 4^row
	// units of 2^-24 are drawn with the bias and LESSEQUAL; the passing columns of each row give the offset.
	m_depth = true;
	if (!(caps.RasterCaps & D3DPRASTERCAPS_ZBIAS))
	{
		Line("draw.zbias", "skipped: no D3DPRASTERCAPS_ZBIAS");
	}
	else
	{
		auto zbiasCase = [&](DWORD bias, float z0)
		{
			char name[48];
			snprintf(name, sizeof(name), "zbias_%lu_z%02d", (unsigned long)bias, (int)(z0 * 100.0f + 0.5f));
			const std::string caseName = name;
			Case(caseName, 256, 8, [&]()
			{
				diffuseOnly();
				RS(D3DRS_ZENABLE, D3DZB_TRUE);
				RS(D3DRS_ZWRITEENABLE, TRUE);
				RS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
				DrawRects({ { 0.0f, 0.0f, 256.0f, 8.0f, z0, z0, 0xFF202020 } });
				RS(D3DRS_ZWRITEENABLE, FALSE);
				RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
				RS(D3DRS_ZBIAS, bias);
				std::vector<ColorRect> rects;
				for (UINT r = 0; r < 8; ++r)
				{
					const double scale = (double)(1u << (2 * r)) * DEPTH_UNIT;
					for (UINT k = 0; k < 256; ++k)
					{
						const double z = z0 + k * scale;
						if (z > 0.999)
							break;
						rects.push_back({ (float)k, (float)r, (float)(k + 1), (float)(r + 1), (float)z, (float)z, 0xFFFFFFFF });
					}
				}
				DrawRects(rects);
			}, nullptr, [&](const std::vector<DWORD>& px)
			{
				std::string rows;
				std::string estimate;
				for (UINT r = 0; r < 8; ++r)
				{
					UINT n = 0;
					while (n < 256 && (px[r * 256 + n] & 0x00FFFFFF) == 0x00FFFFFF)
						++n;
					rows += " " + std::to_string(n);
					if (estimate.empty() && n < 256)
					{
						const double s = (double)(1u << (2 * r));
						char buf[96];
						if (n == 0)
							snprintf(buf, sizeof(buf), "; offset < 0 (even k = 0 fails)");
						else
							snprintf(buf, sizeof(buf), "; offset in [%.0f, %.0f) units of 2^-24", (n - 1) * s, n * s);
						estimate = buf;
					}
				}
				Line("drawinfo." + caseName, "passing columns per row (row r steps 4^r units):" + rows + estimate);
			});
		};
		zbiasCase(0, 0.5f);
		zbiasCase(1, 0.5f);
		zbiasCase(7, 0.5f);
		zbiasCase(8, 0.5f);
		zbiasCase(16, 0.5f);
		zbiasCase(8, 0.1f);
		zbiasCase(8, 0.9f);

		// Slope: each pixel of a row is a 1x1 rectangle whose depth changes by slope[row] per pixel (in y, in x, or in
		// both), the reference and the biased rectangles alike; columns step geometrically (1.06^k units). A slope-scaled
		// bias moves the boundary on the steep rows.
		auto gradRects = [&](std::vector<ColorVertexRhw>& v, float x, float y, double z, float gx, float gy, DWORD color)
		{
			auto at = [&](float dx, float dy) { return ColorVertexRhw{ x + dx, y + dy, (float)(z + gx * dx + gy * dy), 1.0f, color }; };
			// pixel (x, y) covers [x - 0.5, x + 0.5)
			const ColorVertexRhw tl = at(-0.5f, -0.5f), tr = at(0.5f, -0.5f), bl = at(-0.5f, 0.5f), br = at(0.5f, 0.5f);
			v.push_back(tl); v.push_back(tr); v.push_back(bl);
			v.push_back(bl); v.push_back(tr); v.push_back(br);
		};
		auto zbiasSlopeCase = [&](DWORD bias, int mode)
		{
			static const char* const modes[3] = { "", "_x", "_xy" };
			const std::string caseName = "zbias_slope_" + std::to_string(bias) + modes[mode];
			static const float slopes[8] = { 0.0f, 1e-5f, 1e-4f, 1e-3f, 3e-3f, 1e-2f, 3e-2f, 1e-1f };
			auto delta = [](UINT k) { return k == 0 ? 0.0 : DEPTH_UNIT * pow(1.06, (double)(k - 1)); };
			Case(caseName, 256, 8, [&]()
			{
				diffuseOnly();
				RS(D3DRS_ZENABLE, D3DZB_TRUE);
				RS(D3DRS_ZWRITEENABLE, TRUE);
				RS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
				const double zc = 0.5;
				std::vector<ColorVertexRhw> ref, biased;
				for (UINT r = 0; r < 8; ++r)
				{
					const float gx = mode >= 1 ? slopes[r] : 0.0f, gy = mode != 1 ? slopes[r] : 0.0f;
					for (UINT k = 0; k < 256; ++k)
					{
						gradRects(ref, (float)k, (float)r, zc, gx, gy, 0xFF202020);
						const double z = zc + delta(k);
						if (z + slopes[r] <= 0.999)
							gradRects(biased, (float)k, (float)r, z, gx, gy, 0xFFFFFFFF);
					}
				}
				m_dev->SetVertexShader(COLOR_RHW_FVF);
				m_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)ref.size() / 3, ref.data(), sizeof(ColorVertexRhw));
				RS(D3DRS_ZWRITEENABLE, FALSE);
				RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
				RS(D3DRS_ZBIAS, bias);
				m_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)biased.size() / 3, biased.data(), sizeof(ColorVertexRhw));
			}, edgeMsaa, [&](const std::vector<DWORD>& px)
			{
				std::string rows;
				for (UINT r = 0; r < 8; ++r)
				{
					UINT n = 0;
					while (n < 256 && (px[r * 256 + n] & 0x00FFFFFF) == 0x00FFFFFF)
						++n;
					char buf[64];
					if (n == 0)
						snprintf(buf, sizeof(buf), " [%g: <0]", slopes[r]);
					else
						snprintf(buf, sizeof(buf), " [%g: %.0f..%.0f]", slopes[r], delta(n - 1) / DEPTH_UNIT, delta(n) / DEPTH_UNIT);
					rows += buf;
				}
				Line("drawinfo." + caseName, "per-pixel slope: offset range in units of 2^-24:" + rows);
			});
		};
		zbiasSlopeCase(0, 0);
		zbiasSlopeCase(1, 0);
		zbiasSlopeCase(4, 0);
		zbiasSlopeCase(8, 0);
		zbiasSlopeCase(16, 0);
		zbiasSlopeCase(8, 1);
		zbiasSlopeCase(8, 2);

		// Decals: the same plane drawn twice, the second time with the bias (what the game does for decals and the
		// scene's ZBIAS 7 / 8 passes). With LESS a working bias makes every pixel of the second plane pass.
		auto plane = [&](DWORD color, float zBase, float tilt, float yMin, float yMax, float xHalf)
		{
			const ColorVertex3D q[4] =
			{
				{ -xHalf, yMax, zBase + tilt * yMax, color, 0.0f, 0.0f }, { xHalf, yMax, zBase + tilt * yMax, color, 1.0f, 0.0f },
				{ -xHalf, yMin, zBase + tilt * yMin, color, 0.0f, 1.0f }, { xHalf, yMin, zBase + tilt * yMin, color, 1.0f, 1.0f },
			};
			m_dev->SetVertexShader(COLOR_3D_FVF);
			m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(ColorVertex3D));
		};
		auto decalCase = [&](const char* name, DWORD bias, DWORD zfunc, bool grazing)
		{
			Case(name, 32, 32, [&]()
			{
				diffuseOnly();
				PerspectiveProjection();
				RS(D3DRS_ZENABLE, D3DZB_TRUE);
				RS(D3DRS_ZWRITEENABLE, TRUE);
				RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
				if (grazing)
					plane(0xFF3060A0, 10.0f, 0.8f, -11.0f, 60.0f, 80.0f);
				else
					plane(0xFF3060A0, 6.0f, 0.25f, -11.0f, 11.0f, 12.0f);
				RS(D3DRS_ZWRITEENABLE, FALSE);
				RS(D3DRS_ZFUNC, zfunc);
				RS(D3DRS_ZBIAS, bias);
				if (grazing)
					plane(0xFFE0C040, 10.0f, 0.8f, -11.0f, 60.0f, 80.0f);
				else
					plane(0xFFE0C040, 6.0f, 0.25f, -11.0f, 11.0f, 12.0f);
			});
		};
		decalCase("zbias_decal_0_lessequal", 0, D3DCMP_LESSEQUAL, false);
		decalCase("zbias_decal_8_less", 8, D3DCMP_LESS, false);
		decalCase("zbias_decal_8_less_grazing", 8, D3DCMP_LESS, true);
		decalCase("zbias_decal_7_lessequal_grazing", 7, D3DCMP_LESSEQUAL, true);
		decalCase("zbias_decal_1_less_grazing", 1, D3DCMP_LESS, true);
	}

	// --- Stencil. The shadow volumes use INCR / DECRSAT with GREATEREQUAL and LESSEQUAL tests; the campaign's
	// occlusion passes use REPLACE with references 0x20..0xC0 and 0x80808080 / 0xFFFFFFFF, masks 0xC0, 0xE0,
	// 0xFFFFFF1F, 0xFFFFFF3F, the write mask 0x80, and NEVER / EQUAL / LESS (docs\D3D8_COVERAGE.md). Stencil values are
	// read back as colour with ReadStencil, so every case compares the exact 8-bit values.
	static const DWORD initVals[6] = { 0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF };
	auto setStencilRows = [&](UINT width)
	{
		RS(D3DRS_ZENABLE, D3DZB_FALSE);
		RS(D3DRS_COLORWRITEENABLE, 0);
		RS(D3DRS_STENCILENABLE, TRUE);
		RS(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
		RS(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
		RS(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
		RS(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
		RS(D3DRS_STENCILMASK, 0xFFFFFFFF);
		RS(D3DRS_STENCILWRITEMASK, 0xFFFFFFFF);
		for (UINT i = 0; i < 6; ++i)
		{
			RS(D3DRS_STENCILREF, initVals[i]);
			DrawRects({ { 0.0f, (float)(4 * i), (float)width, (float)(4 * i + 4), 0.5f, 0.5f, 0 } });
		}
	};
	auto opsCase = [&](const char* name, int where, DWORD ref, DWORD writeMask)
	{
		// Columns: the 8 stencil operations; rows: the initial values. where: 0 pass, 1 stencil fail, 2 depth fail
		Case(name, 32, 24, [&]()
		{
			diffuseOnly();
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
			setStencilRows(32);
			RS(D3DRS_STENCILREF, ref);
			RS(D3DRS_STENCILWRITEMASK, writeMask);
			if (where == 2)
			{
				RS(D3DRS_ZENABLE, D3DZB_TRUE);
				RS(D3DRS_ZWRITEENABLE, FALSE);
				RS(D3DRS_ZFUNC, D3DCMP_NEVER);
			}
			for (DWORD op = D3DSTENCILOP_KEEP; op <= D3DSTENCILOP_DECR; ++op)
			{
				RS(D3DRS_STENCILFUNC, where == 1 ? D3DCMP_NEVER : D3DCMP_ALWAYS);
				RS(D3DRS_STENCILFAIL, where == 1 ? op : D3DSTENCILOP_KEEP);
				RS(D3DRS_STENCILZFAIL, where == 2 ? op : D3DSTENCILOP_KEEP);
				RS(D3DRS_STENCILPASS, where == 0 ? op : D3DSTENCILOP_KEEP);
				DrawRects({ { (float)((op - 1) * 4), 0.0f, (float)(op * 4), 24.0f, 0.5f, 0.5f, 0 } });
			}
			RS(D3DRS_ZENABLE, D3DZB_FALSE);
			ReadStencil(32, 24);
		});
	};
	opsCase("stencil_ops_pass", 0, 0x5A, 0xFFFFFFFF);
	opsCase("stencil_ops_fail", 1, 0x5A, 0xFFFFFFFF);
	opsCase("stencil_ops_zfail", 2, 0x5A, 0xFFFFFFFF);
	opsCase("stencil_ops_writemask80", 0, 0xFFFFFFFF, 0x80);
	opsCase("stencil_ops_writemask0F_refC3", 0, 0xC3, 0x0F);
	opsCase("stencil_ops_ref_wide", 0, 0xFFFFFF5A, 0xFFFFFFFF);

	auto funcsCase = [&](const char* name, DWORD ref, DWORD mask)
	{
		// Columns: the 8 compare functions; rows: the initial values. White where the test passes.
		Case(name, 32, 24, [&]()
		{
			diffuseOnly();
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
			setStencilRows(32);
			RS(D3DRS_COLORWRITEENABLE, 0xF);
			RS(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
			RS(D3DRS_STENCILREF, ref);
			RS(D3DRS_STENCILMASK, mask);
			for (DWORD f = D3DCMP_NEVER; f <= D3DCMP_ALWAYS; ++f)
			{
				RS(D3DRS_STENCILFUNC, f);
				DrawRects({ { (float)((f - 1) * 4), 0.0f, (float)(f * 4), 24.0f, 0.5f, 0.5f, 0xFFFFFFFF } });
			}
			RS(D3DRS_STENCILENABLE, FALSE);
		});
	};
	funcsCase("stencil_funcs_ref80", 0x80, 0xFFFFFFFF);
	funcsCase("stencil_funcs_ref80808080_maskC0", 0x80808080, 0xC0);
	funcsCase("stencil_funcs_ref20_maskE0", 0x20, 0xE0);
	funcsCase("stencil_funcs_refFFFFFFFF_maskFFFFFF1F", 0xFFFFFFFF, 0xFFFFFF1F);
	funcsCase("stencil_funcs_refA0_maskFFFFFF3F", 0xA0, 0xFFFFFF3F);
	funcsCase("stencil_funcs_ref40_mask0", 0x40, 0);

	Case("stencil_clear", 16, 16, [&]()
	{
		diffuseOnly();
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
		if (m_native)
		{
			// the native back buffer's depth clear must cover the whole target (G18)
			IDirect3DSurface8* bb = nullptr;
			D3DSURFACE_DESC desc = {};
			if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
			{
				bb->GetDesc(&desc);
				bb->Release();
			}
			const D3DVIEWPORT8 full = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
			m_dev->SetViewport(&full);
			m_dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0x1A5);
			const D3DVIEWPORT8 vp = { 0, 0, 16, 16, 0.0f, 1.0f };
			m_dev->SetViewport(&vp);
		}
		else
		{
			m_dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0x1A5);
		}
		ReadStencil(16, 16);
	});

	// The campaign's occlusion sequence (W3DScene.cpp): player colours REPLACE idx << 3, a NEVER / FAIL REPLACE pass,
	// the occluder MSB (write mask 0x80, reference 0xFFFFFFFF), then the occluded pass (reference 0x80808080, LESS,
	// ZFAIL and PASS REPLACE, FAIL ZERO) on top of depth written by the first passes.
	Case("stencil_occluder_sequence", 32, 32, [&]()
	{
		diffuseOnly();
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
		RS(D3DRS_ZENABLE, D3DZB_TRUE);
		RS(D3DRS_ZWRITEENABLE, TRUE);
		RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		RS(D3DRS_COLORWRITEENABLE, 0);
		RS(D3DRS_STENCILENABLE, TRUE);
		RS(D3DRS_STENCILMASK, 0xFFFFFFFF);
		RS(D3DRS_STENCILWRITEMASK, 0xFFFFFFFF);
		RS(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
		RS(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
		RS(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
		RS(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
		for (DWORD idx = 1; idx <= 3; ++idx)
		{
			RS(D3DRS_STENCILREF, idx << 3);
			DrawRects({ { (float)((idx - 1) * 8), 0.0f, (float)(idx * 8), 32.0f, 0.5f, 0.5f, 0 } });
		}
		RS(D3DRS_STENCILFUNC, D3DCMP_NEVER);
		RS(D3DRS_STENCILFAIL, D3DSTENCILOP_REPLACE);
		RS(D3DRS_STENCILREF, 4u << 3);
		DrawRects({ { 24.0f, 0.0f, 32.0f, 16.0f, 0.5f, 0.5f, 0 } });
		RS(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
		RS(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
		RS(D3DRS_STENCILREF, 0xFFFFFFFF);
		RS(D3DRS_STENCILWRITEMASK, 0x80);
		DrawRects({ { 0.0f, 8.0f, 32.0f, 24.0f, 0.3f, 0.3f, 0 } });
		RS(D3DRS_ZWRITEENABLE, FALSE);
		RS(D3DRS_STENCILREF, 0x80808080);
		RS(D3DRS_STENCILMASK, 0xF8);
		RS(D3DRS_STENCILWRITEMASK, 0xFFFFFFFF);
		RS(D3DRS_STENCILFUNC, D3DCMP_LESS);
		RS(D3DRS_STENCILZFAIL, D3DSTENCILOP_REPLACE);
		RS(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
		RS(D3DRS_STENCILFAIL, D3DSTENCILOP_ZERO);
		DrawRects({ { 4.0f, 4.0f, 28.0f, 28.0f, 0.4f, 0.4f, 0 } });
		ReadStencil(32, 32);
	});

	// A stencil shadow volume as W3DVolumetricShadow draws it: a box crossing a plane, CULL CW pass INCR and CULL CCW
	// pass DECRSAT (GREATEREQUAL 0x80808080 with a mask, colour writes off, LESSEQUAL depth without writes), then a
	// full-screen darkening quad where the stencil is >= 1 (LESSEQUAL 1, DESTCOLOR / ZERO). Edges are diagonal, so
	// with a multisampled back buffer this is a bounded known difference.
	Case("stencil_shadow_volume", 32, 32, [&]()
	{
		diffuseOnly();
		PerspectiveProjection();
		RS(D3DRS_ZENABLE, D3DZB_TRUE);
		RS(D3DRS_ZWRITEENABLE, TRUE);
		RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		const ColorVertex3D ground[4] =
		{
			{ -12.0f, 11.0f, 6.0f + 0.25f * 11.0f, DIFFUSE[0], 0, 0 }, { 12.0f, 11.0f, 6.0f + 0.25f * 11.0f, DIFFUSE[1], 1, 0 },
			{ -12.0f, -11.0f, 6.0f - 0.25f * 11.0f, DIFFUSE[2], 0, 1 }, { 12.0f, -11.0f, 6.0f - 0.25f * 11.0f, DIFFUSE[3], 1, 1 },
		};
		m_dev->SetVertexShader(COLOR_3D_FVF);
		m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, ground, sizeof(ColorVertex3D));

		// The box: half size 1.6, rotated 30 degrees about y and 20 about x, centred on the plane (world matrix)
		std::vector<ColorVertex3D> box;
		const float h = 1.6f;
		const float faces[6][2][3] = // outward normal, up vector
		{
			{ { 0, 0, -1 }, { 0, 1, 0 } }, { { 0, 0, 1 }, { 0, 1, 0 } }, { { -1, 0, 0 }, { 0, 1, 0 } },
			{ { 1, 0, 0 }, { 0, 1, 0 } }, { { 0, -1, 0 }, { 0, 0, 1 } }, { { 0, 1, 0 }, { 0, 0, 1 } },
		};
		for (const auto& f : faces)
		{
			const float* n = f[0];
			const float* v = f[1];
			// u = cross(v, -n)
			const float u[3] = { v[1] * -n[2] - v[2] * -n[1], v[2] * -n[0] - v[0] * -n[2], v[0] * -n[1] - v[1] * -n[0] };
			auto corner = [&](float su, float sv)
			{
				ColorVertex3D c;
				c.x = (n[0] + su * u[0] + sv * v[0]) * h;
				c.y = (n[1] + su * u[1] + sv * v[1]) * h;
				c.z = (n[2] + su * u[2] + sv * v[2]) * h;
				c.diffuse = 0xFFFFFFFF;
				c.u = c.v = 0.0f;
				return c;
			};
			const ColorVertex3D tl = corner(-1, 1), tr = corner(1, 1), bl = corner(-1, -1), br = corner(1, -1);
			box.push_back(tl); box.push_back(tr); box.push_back(bl);
			box.push_back(bl); box.push_back(tr); box.push_back(br);
		}
		const float cy = cosf(0.52f), sy = sinf(0.52f), cx = cosf(0.35f), sx = sinf(0.35f);
		// rows: rotate about y, then about x, then translate to (0.3, -0.2, 6 - 0.05)
		const float world[16] =
		{
			cy, sy * sx, -sy * cx, 0,
			0, cx, sx, 0,
			sy, -cy * sx, cy * cx, 0,
			0.3f, -0.2f, 5.95f, 1,
		};
		setTransform(D3DTS_WORLD, world);
		RS(D3DRS_ZWRITEENABLE, FALSE);
		RS(D3DRS_COLORWRITEENABLE, 0);
		RS(D3DRS_STENCILENABLE, TRUE);
		RS(D3DRS_STENCILFUNC, D3DCMP_GREATEREQUAL);
		RS(D3DRS_STENCILREF, 0x80808080);
		RS(D3DRS_STENCILMASK, 0xC0);
		RS(D3DRS_STENCILWRITEMASK, 0xFFFFFFFF);
		RS(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
		RS(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
		RS(D3DRS_STENCILPASS, D3DSTENCILOP_INCR);
		RS(D3DRS_CULLMODE, D3DCULL_CW);
		m_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)box.size() / 3, box.data(), sizeof(ColorVertex3D));
		RS(D3DRS_STENCILPASS, D3DSTENCILOP_DECRSAT);
		RS(D3DRS_CULLMODE, D3DCULL_CCW);
		m_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)box.size() / 3, box.data(), sizeof(ColorVertex3D));
		RS(D3DRS_CULLMODE, D3DCULL_NONE);
		D3DMATRIX id;
		Identity(id);
		m_dev->SetTransform(D3DTS_WORLD, &id);
		// darken where stencil >= 1
		RS(D3DRS_COLORWRITEENABLE, 0xF);
		RS(D3DRS_ZFUNC, D3DCMP_ALWAYS);
		RS(D3DRS_STENCILFUNC, D3DCMP_LESSEQUAL);
		RS(D3DRS_STENCILREF, 1);
		RS(D3DRS_STENCILMASK, 0x3F);
		RS(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
		RS(D3DRS_ALPHABLENDENABLE, TRUE);
		RS(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
		RS(D3DRS_DESTBLEND, D3DBLEND_ZERO);
		DrawRects({ { 0.0f, 0.0f, 32.0f, 32.0f, 0.5f, 0.5f, 0xFF606878 } });
		RS(D3DRS_ALPHABLENDENABLE, FALSE);
		RS(D3DRS_STENCILENABLE, FALSE);
	}, edgeMsaa);
	m_depth = false;

	// --- COLORWRITEENABLE (0, 7 and 8 in the traces)
	if (!(caps.PrimitiveMiscCaps & D3DPMISCCAPS_COLORWRITEENABLE))
	{
		Line("draw.colorwrite", "skipped: no D3DPMISCCAPS_COLORWRITEENABLE");
	}
	else
	{
		static const DWORD writeMasks[] = { 0x0, 0x1, 0x2, 0x4, 0x7, 0x8, 0xA, 0xF };
		for (DWORD m : writeMasks)
		{
			Case("colorwrite_" + HexName(m), 16, 16, [&]()
			{
				Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
				m_dev->SetTexture(0, m_texA);
				RS(D3DRS_COLORWRITEENABLE, m);
				QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
			});
		}
		for (DWORD m : { 0x7u, 0x8u })
		{
			Case("colorwrite_" + HexName(m) + "_blend", 16, 16, [&]()
			{
				Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
				m_dev->SetTexture(0, m_texA);
				RS(D3DRS_ALPHABLENDENABLE, TRUE);
				RS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
				RS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
				RS(D3DRS_COLORWRITEENABLE, m);
				QuadRhw(16, 16, 0.0f, 0.0f, 1.0f, 1.0f);
			});
		}
	}

	// --- User clip planes (D3D8 fixed function: planes in world space). Vertical / horizontal planes through the eye
	// are placed so the clipped edge falls on a pixel boundary (screen x = 20.5 and y = 12.5), which keeps the result
	// exact on a multisampled back buffer too.
	if (caps.MaxUserClipPlanes == 0)
	{
		Line("draw.clipplane", "skipped: MaxUserClipPlanes = 0");
	}
	else
	{
		const float cv = 20.5f / 16.0f - 1.0f;	// x / z = cv  ->  screen x 20.5 of 32
		const float ch = 1.0f - 12.5f / 16.0f;	// y / z = ch  ->  screen y 12.5 of 32
		auto wall = [&]()
		{
			PerspectiveProjection();
			const ColorVertex3D q[4] =
			{
				{ -8.0f, 8.0f, 5.0f, DIFFUSE[0], 0, 0 }, { 8.0f, 8.0f, 5.0f, DIFFUSE[1], 1, 0 },
				{ -8.0f, -8.0f, 5.0f, DIFFUSE[2], 0, 1 }, { 8.0f, -8.0f, 5.0f, DIFFUSE[3], 1, 1 },
			};
			m_dev->SetVertexShader(COLOR_3D_FVF);
			m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(ColorVertex3D));
		};
		auto clipCase = [&](const char* name, const std::function<void()>& states, const char* known = nullptr)
		{
			Case(name, 32, 32, [&]()
			{
				diffuseOnly();
				states();
				wall();
			}, known);
		};
		const float vertical[4] = { 1.0f, 0.0f, -cv, 0.0f };	// keeps x >= cv z (the right part)
		const float horizontal[4] = { 0.0f, -1.0f, ch, 0.0f };	// keeps y <= ch z (the lower part)
		clipCase("clip_plane_vertical", [&]()
		{
			m_dev->SetClipPlane(0, vertical);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0);
		});
		clipCase("clip_plane_world_space", [&]()
		{
			// world: x - 0.5, view: x + 1. A world-space plane through the same screen line is (1, 0, -cv, 1).
			const float world[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0, 1 };
			const float view[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1.0f, 0, 0, 1 };
			setTransform(D3DTS_WORLD, world);
			setTransform(D3DTS_VIEW, view);
			const float p[4] = { 1.0f, 0.0f, -cv, 1.0f };
			m_dev->SetClipPlane(0, p);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0);
		});
		clipCase("clip_plane_view_rotated", [&]()
		{
			// view: y_view = x_world, x_view = -y_world, so the world plane x >= cv z becomes the screen row boundary
			const float view[16] = { 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
			setTransform(D3DTS_VIEW, view);
			const float p[4] = { 1.0f, 0.0f, -(1.0f - 11.5f / 16.0f), 0.0f };
			m_dev->SetClipPlane(0, p);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0);
		});
		clipCase("clip_plane_two", [&]()
		{
			m_dev->SetClipPlane(0, vertical);
			m_dev->SetClipPlane(3, horizontal);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0 | D3DCLIPPLANE3);
		});
		clipCase("clip_plane_index5", [&]()
		{
			m_dev->SetClipPlane(5, horizontal);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE5);
		});
		clipCase("clip_plane_set_not_enabled", [&]()
		{
			m_dev->SetClipPlane(0, vertical);
			m_dev->SetClipPlane(1, horizontal);
			RS(D3DRS_CLIPPLANEENABLE, 0);
		});
		clipCase("clip_plane_clipping_off", [&]()
		{
			m_dev->SetClipPlane(0, vertical);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0);
			RS(D3DRS_CLIPPING, FALSE);
		});
		clipCase("clip_plane_diagonal", [&]()
		{
			const float p[4] = { 1.0f, 0.7f, -0.1f, 0.0f };
			m_dev->SetClipPlane(2, p);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE2);
		}, edgeMsaa);
		Case("clip_plane_rhw", 32, 32, [&]()
		{
			// Pre-transformed vertices with a plane enabled (D3D8 fixed function: planes are in world space)
			diffuseOnly();
			const float p[4] = { 1.0f, 0.0f, 0.0f, -12.0f };
			m_dev->SetClipPlane(0, p);
			RS(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0);
			QuadRhw(32, 32, 0.0f, 0.0f, 1.0f, 1.0f);
		});
	}

	// --- Point sprites (W3DSnow: POINTSPRITEENABLE, POINTSCALEENABLE with A = B = 0, C = 1, POINTSIZE, MIN, MAX)
	const bool spriteCaps = caps.MaxPointSize > 1.0f;
	if (!spriteCaps)
	{
		Line("draw.pointsprite", "skipped: MaxPointSize <= 1");
	}
	else
	{
		auto rhwPoints = [&](float zDepth)
		{
			std::vector<PointRhw> pts;
			static const float offs[4] = { 0.0f, 0.5f, 0.25f, 0.75f };
			for (UINT j = 0; j < 4; ++j)
				for (UINT i = 0; i < 4; ++i)
				{
					const float fx = (float)i / 3, fy = (float)j / 3;
					PointRhw p;
					p.x = 4.0f + 8.0f * i + offs[i];
					p.y = 4.0f + 8.0f * j + offs[j];
					p.z = zDepth;
					p.rhw = 1.0f;
					p.diffuse = LerpColor(DIFFUSE, fx, fy);
					p.u = 0.1f + 0.05f * i;
					p.v = 0.2f + 0.05f * j;
					pts.push_back(p);
				}
			m_dev->SetVertexShader(POINT_RHW_FVF);
			m_dev->DrawPrimitiveUP(D3DPT_POINTLIST, (UINT)pts.size(), pts.data(), sizeof(PointRhw));
		};
		auto points3D = [&](bool withSize)
		{
			PerspectiveProjection();
			std::vector<PointSize3D> pts;
			for (UINT i = 0; i < 16; ++i)
			{
				const float z = 2.0f + 0.9f * i;
				PointSize3D p;
				p.x = ((float)(i % 4) - 1.5f) * 0.42f * z + 0.013f * i;
				p.y = ((float)(i / 4) - 1.5f) * 0.42f * z - 0.021f * i;
				p.z = z;
				p.size = 2.0f + 0.7f * i;
				p.diffuse = LerpColor(DIFFUSE, (i % 4) / 3.0f, (i / 4) / 3.0f);
				p.u = 0.3f;
				p.v = 0.6f;
				pts.push_back(p);
			}
			if (withSize)
			{
				m_dev->SetVertexShader(POINT_PSIZE_FVF);
				m_dev->DrawPrimitiveUP(D3DPT_POINTLIST, (UINT)pts.size(), pts.data(), sizeof(PointSize3D));
			}
			else
			{
				std::vector<ColorVertex3D> p3;
				for (const PointSize3D& p : pts)
					p3.push_back({ p.x, p.y, p.z, p.diffuse, p.u, p.v });
				m_dev->SetVertexShader(COLOR_3D_FVF);
				m_dev->DrawPrimitiveUP(D3DPT_POINTLIST, (UINT)p3.size(), p3.data(), sizeof(ColorVertex3D));
			}
		};
		auto texStage = [&]()
		{
			Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			m_dev->SetTexture(0, m_texA);
		};
		// Sprites off: a point of size s is an s x s square with the vertex colour and texture coordinates
		struct SizeCase { const char* name; float size; bool partial; };
		const SizeCase sizes[] =
		{
			{ "point_size_2_rhw", 2.0f, false }, { "point_size_3_rhw", 3.0f, false }, { "point_size_4_rhw", 4.0f, false },
			{ "point_size_6_rhw", 6.0f, false }, { "point_size_0_5_rhw", 0.5f, true }, { "point_size_1_5_rhw", 1.5f, true },
			{ "point_size_4_5_rhw", 4.5f, true },
		};
		for (const SizeCase& s : sizes)
		{
			Case(s.name, 32, 32, [&]()
			{
				texStage();
				RS(D3DRS_POINTSIZE, FloatBits(s.size));
				rhwPoints(0.5f);
			}, edgeMsaa);
		}
		Case("point_sprite_8_rhw", 32, 32, [&]()
		{
			texStage();
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSIZE, FloatBits(8.0f));
			rhwPoints(0.5f);
		}, edgeMsaa);
		Case("point_sprite_5_rhw", 32, 32, [&]()
		{
			texStage();
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSIZE, FloatBits(5.0f));
			rhwPoints(0.5f);
		}, edgeMsaa);
		Case("point_sprite_8_rhw_linear_stage1", 32, 32, [&]()
		{
			// sprite coordinates on two stages, bilinear
			texStage();
			Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
			Stage(1, D3DTOP_ADDSIGNED, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_CURRENT);
			m_dev->SetTexture(1, m_texB);
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSIZE, FloatBits(8.0f));
			rhwPoints(0.5f);
		}, edgeMsaa);
		Case("point_scale_rhw", 32, 32, [&]()
		{
			texStage();
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSCALEENABLE, TRUE);
			RS(D3DRS_POINTSCALE_A, FloatBits(0.0f));
			RS(D3DRS_POINTSCALE_B, FloatBits(0.0f));
			RS(D3DRS_POINTSCALE_C, FloatBits(1.0f));
			RS(D3DRS_POINTSIZE, FloatBits(4.0f));
			rhwPoints(0.5f);
		}, edgeMsaa);
		Case("point_sprite_scale_snow", 32, 32, [&]()
		{
			// The snow states: size = viewport height * POINTSIZE / distance
			texStage();
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSCALEENABLE, TRUE);
			RS(D3DRS_POINTSIZE, FloatBits(1.0f));
			RS(D3DRS_POINTSIZE_MIN, FloatBits(0.0f));
			RS(D3DRS_POINTSIZE_MAX, FloatBits(64.0f));
			RS(D3DRS_POINTSCALE_A, FloatBits(0.0f));
			RS(D3DRS_POINTSCALE_B, FloatBits(0.0f));
			RS(D3DRS_POINTSCALE_C, FloatBits(1.0f));
			points3D(false);
		}, edgeMsaa);
		Case("point_sprite_scale_abc_clamped", 32, 32, [&]()
		{
			texStage();
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSCALEENABLE, TRUE);
			RS(D3DRS_POINTSIZE, FloatBits(12.0f));
			RS(D3DRS_POINTSIZE_MIN, FloatBits(2.0f));
			RS(D3DRS_POINTSIZE_MAX, FloatBits(9.0f));
			RS(D3DRS_POINTSCALE_A, FloatBits(0.5f));
			RS(D3DRS_POINTSCALE_B, FloatBits(0.2f));
			RS(D3DRS_POINTSCALE_C, FloatBits(0.05f));
			points3D(false);
		}, edgeMsaa);
		if (caps.FVFCaps & D3DFVFCAPS_PSIZE)
		{
			Case("point_sprite_psize_fvf", 32, 32, [&]()
			{
				texStage();
				RS(D3DRS_POINTSPRITEENABLE, TRUE);
				points3D(true);
			}, edgeMsaa);
			Case("point_psize_fvf_scaled", 32, 32, [&]()
			{
				texStage();
				RS(D3DRS_POINTSPRITEENABLE, TRUE);
				RS(D3DRS_POINTSCALEENABLE, TRUE);
				RS(D3DRS_POINTSCALE_A, FloatBits(0.0f));
				RS(D3DRS_POINTSCALE_B, FloatBits(0.0f));
				RS(D3DRS_POINTSCALE_C, FloatBits(1.0f));
				points3D(true);
			}, edgeMsaa);
		}
		Case("point_sprite_offscreen", 32, 32, [&]()
		{
			// Points whose centre is outside the viewport, or just inside it, and one with z = 1.5: D3D8 draws all of them
			// (the parts inside the viewport). The positions are 0.3 pixel off the grid: with the centre on a pixel edge
			// outside the viewport, D3D8's first sprite row and column sample u = v = 0 as a hair below 0 (texel 15
			// with WRAP addressing), which d3d11native computes exactly (texel 0); measured, not reproduced.
			texStage();
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSIZE, FloatBits(10.0f));
			const PointRhw pts[6] =
			{
				{ -1.7f, 10.3f, 0.5f, 1.0f, DIFFUSE[0], 0, 0 }, { 1.3f, 20.3f, 0.5f, 1.0f, DIFFUSE[1], 0, 0 },
				{ 33.3f, 6.3f, 0.5f, 1.0f, DIFFUSE[2], 0, 0 }, { 16.3f, -2.7f, 0.5f, 1.0f, DIFFUSE[3], 0, 0 },
				{ 30.3f, 30.3f, 0.5f, 1.0f, DIFFUSE[0], 0, 0 }, { 16.3f, 16.3f, 1.5f, 1.0f, DIFFUSE[1], 0, 0 },
			};
			m_dev->SetVertexShader(POINT_RHW_FVF);
			m_dev->DrawPrimitiveUP(D3DPT_POINTLIST, 6, pts, sizeof(PointRhw));
		}, edgeMsaa);
		Case("point_sprite_snow_blend", 32, 32, [&]()
		{
			// The snow pass: alpha blending (the preset alpha shader) over the clear colour
			texStage();
			RS(D3DRS_ALPHABLENDENABLE, TRUE);
			RS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			RS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			RS(D3DRS_POINTSPRITEENABLE, TRUE);
			RS(D3DRS_POINTSCALEENABLE, TRUE);
			RS(D3DRS_POINTSIZE, FloatBits(1.0f));
			RS(D3DRS_POINTSIZE_MAX, FloatBits(64.0f));
			RS(D3DRS_POINTSCALE_A, FloatBits(0.0f));
			RS(D3DRS_POINTSCALE_B, FloatBits(0.0f));
			RS(D3DRS_POINTSCALE_C, FloatBits(1.0f));
			points3D(false);
		}, edgeMsaa);
	}

	// --- WRAPn (W3DWater's bump-mapped water: WRAP0 = U | V). With wrapping, texture coordinates are interpolated the
	// short way round: 0.75 -> 0.25 goes through 1.0. Which coordinate set a WRAPn applies to is measured with
	// TEXCOORDINDEX 1.
	auto quadUV = [&](float uL, float uR, float vT, float vB)
	{
		const float fw = 31.5f, fh = 31.5f;
		const RhwVertex quad[4] =
		{
			{ -0.5f, -0.5f, 0.5f, 1.0f, DIFFUSE[0], SPECULAR[0], uL, vT, uL, vT },
			{ fw, -0.5f, 0.5f, 1.0f, DIFFUSE[1], SPECULAR[1], uR, vT, uR, vT },
			{ -0.5f, fh, 0.5f, 1.0f, DIFFUSE[2], SPECULAR[2], uL, vB, uL, vB },
			{ fw, fh, 0.5f, 1.0f, DIFFUSE[3], SPECULAR[3], uR, vB, uR, vB },
		};
		m_dev->SetVertexShader(RHW_FVF);
		m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(RhwVertex));
	};
	auto wrapCase = [&](const char* name, DWORD wrapState, DWORD wrapValue, DWORD tci, float uL, float uR, float vT, float vB, bool linear)
	{
		Case(name, 32, 32, [&]()
		{
			Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			m_dev->SetTexture(0, m_texA);
			if (linear)
				Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
			TSS(0, D3DTSS_TEXCOORDINDEX, tci);
			if (wrapState)
				RS((D3DRENDERSTATETYPE)wrapState, wrapValue);
			quadUV(uL, uR, vT, vB);
		});
	};
	wrapCase("wrap_none", 0, 0, 0, 0.75f, 0.25f, 0.0f, 1.0f, false);
	wrapCase("wrap0_u", D3DRS_WRAP0, D3DWRAP_U, 0, 0.75f, 0.25f, 0.0f, 1.0f, false);
	wrapCase("wrap0_v", D3DRS_WRAP0, D3DWRAP_V, 0, 0.0f, 1.0f, 0.8f, 0.3f, false);
	wrapCase("wrap0_uv", D3DRS_WRAP0, D3DWRAP_U | D3DWRAP_V, 0, 0.75f, 0.25f, 0.8f, 0.3f, false);
	wrapCase("wrap0_u_short_way_inside", D3DRS_WRAP0, D3DWRAP_U, 0, 0.3f, 0.6f, 0.0f, 1.0f, false);
	wrapCase("wrap0_u_beyond_one", D3DRS_WRAP0, D3DWRAP_U, 0, 1.75f, 0.25f, 0.0f, 1.0f, false);
	wrapCase("wrap1_texcoordindex1", D3DRS_WRAP1, D3DWRAP_U, 1, 0.75f, 0.25f, 0.0f, 1.0f, false);
	wrapCase("wrap0_texcoordindex1", D3DRS_WRAP0, D3DWRAP_U, 1, 0.75f, 0.25f, 0.0f, 1.0f, false);
	wrapCase("wrap0_uv_linear", D3DRS_WRAP0, D3DWRAP_U | D3DWRAP_V, 0, 0.75f, 0.25f, 0.8f, 0.3f, true);
	Case("wrap0_ambiguous", 32, 32, [&]()
	{
		// u = 0.1 / 0.5 / 0.9 on one triangle: no shortest way for all three edges
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		RS(D3DRS_WRAP0, D3DWRAP_U);
		const RhwVertex tri[6] =
		{
			{ -0.5f, -0.5f, 0.5f, 1.0f, DIFFUSE[0], SPECULAR[0], 0.1f, 0.0f, 0, 0 },
			{ 31.5f, -0.5f, 0.5f, 1.0f, DIFFUSE[1], SPECULAR[1], 0.5f, 0.0f, 0, 0 },
			{ -0.5f, 31.5f, 0.5f, 1.0f, DIFFUSE[2], SPECULAR[2], 0.9f, 1.0f, 0, 0 },
			{ -0.5f, 31.5f, 0.5f, 1.0f, DIFFUSE[2], SPECULAR[2], 0.9f, 1.0f, 0, 0 },
			{ 31.5f, -0.5f, 0.5f, 1.0f, DIFFUSE[1], SPECULAR[1], 0.5f, 0.0f, 0, 0 },
			{ 31.5f, 31.5f, 0.5f, 1.0f, DIFFUSE[3], SPECULAR[3], 0.05f, 1.0f, 0, 0 },
		};
		m_dev->SetVertexShader(RHW_FVF);
		m_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, tri, sizeof(RhwVertex));
	}, edgeMsaa);
	Case("wrap0_strip", 32, 32, [&]()
	{
		// A strip of 6 triangles alternating across the wrap (the odd triangles have the other winding)
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		RS(D3DRS_WRAP0, D3DWRAP_U);
		RhwVertex s[8];
		for (UINT i = 0; i < 8; ++i)
		{
			const float x = -0.5f + 32.0f * (float)(i / 2) / 3.0f;
			const float y = (i & 1) ? 31.5f : -0.5f;
			const float u = (i / 2) % 2 ? 0.2f : 0.85f;
			s[i] = { x, y, 0.5f, 1.0f, DIFFUSE[i & 3], SPECULAR[i & 3], u + ((i & 1) ? 0.1f : 0.0f), (i & 1) ? 1.0f : 0.0f, 0, 0 };
		}
		m_dev->SetVertexShader(RHW_FVF);
		m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 6, s, sizeof(RhwVertex));
	}, edgeMsaa);
	Case("wrap0_3d", 32, 32, [&]()
	{
		// Perspective plane with wrapped coordinates (the water is a 3D mesh)
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		m_dev->SetTexture(0, m_texA);
		RS(D3DRS_WRAP0, D3DWRAP_U | D3DWRAP_V);
		PerspectiveProjection();
		const ColorVertex3D q[4] =
		{
			{ -10.0f, 10.0f, 8.5f, DIFFUSE[0], 0.8f, 0.9f }, { 10.0f, 10.0f, 8.5f, DIFFUSE[1], 0.3f, 0.9f },
			{ -10.0f, -10.0f, 3.5f, DIFFUSE[2], 0.8f, 0.15f }, { 10.0f, -10.0f, 3.5f, DIFFUSE[3], 0.3f, 0.15f },
		};
		m_dev->SetVertexShader(COLOR_3D_FVF);
		m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(ColorVertex3D));
	});
}

// ---------------------------------------------------------------------------------------------------
// M8: every D3D8 shader program the game's code can create, from the game's own token streams (the shader files the
// game hands over, and the W3DWater / profiler strings assembled with D3DX8 like the game does), drawn on D3D8 and on
// d3d11native with the same textures, vertices and constants. The ports are selected by the registry, so these cases
// also prove the hashes.

namespace
{
struct ShaderVertex
{
	float x, y, z, rhw;
	DWORD diffuse, specular;
	float uv[4][2];
};
const DWORD SHADER_RHW_FVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX4;

/// u0, v0, u1, v1 of the four coordinate sets over the quad; no pixel centre falls on a texel edge of the stage textures
const float SHADER_UV[4][4] = { { 0.0f, 0.0f, 1.0f, 1.0f }, { 0.1f, 0.05f, 2.1f, 1.55f }, { -0.3f, 0.2f, 1.7f, 2.7f }, { 0.0f, 0.0f, 0.5f, 0.5f } };

// The strings W3DWater.cpp assembles (copied character for character: the continuation lines carry their tabs); the
// cases check that they give the hashes the game creates.
const char* const RIVER_WATER_PS = "ps.1.1\n "
	"\t\t\ttex t0 \n"
	"\t\t\ttex t1\t\n"
	"\t\t\ttex t2\t\n"
	"\t\t\ttex t3\n"
	"\t\t\tmul r0.rgb, v0, t0 ; blend vertex color into t0. \n"
	"\t\t\tmov r0.a, t0 ; keep vertex alpha from fading the base water. \n"
	"\t\t\tmul r1, t1, t2 ; mul\n"
	"\t\t\tadd r1.rgb, r1, t3\n"
	"\t\t\tmul r1.rgb, r1, v0.a\n"
	"\t\t\t+mul r0.a, r0, t3\n"
	"\t\t\tadd r0.rgb, r0, r1\n";
const char* const BUMP_WATER_PS = "ps.1.1\n "
	"\t\t\ttex t0 \n"
	"\t\t\ttex t1\t\n"
	"\t\t\ttexbem t2, t1 ; use t1 as env map adjustment on t2.\n"
	"\t\t\tmul r0,v0,t0 ; blend vertex color into t0. \n"
	"\t\t\tmul r1.rgb,t2,c0 ; reduce t2 (environment mapped reflection) by constant\n"
	"\t\t\tadd r0.rgb, r0, r1";
const char* const TRAPEZOID_WATER_PS = "ps.1.1\n "
	"\t\t\ttex t0 ;get water texture\n"
	"\t\t\ttex t1 ;get white highlights on black background\n"
	"\t\t\ttex t2 ;get white highlights with more tiling\n"
	"\t\t\ttex t3\t; get black shroud \n"
	"\t\t\tmul r0,v0,t0 ; blend vertex color and alpha into base texture. \n"
	"\t\t\tmad r0.rgb, t1, t2, r0\t; blend sparkles and noise \n"
	"\t\t\tmul r0.rgb, r0, t3 ; blend in black shroud \n"
	"\t\t\t;\n";
// W3DProfilerFrameCapture.cpp (PROFILER_ENABLED builds only)
const char* const SWIZZLE_PS =
	"ps.1.4\n"
	"texld r0, t0\n"
	"mov r1.a, r0.r\n"
	"mov r2.a, r0.g\n"
	"mov r3.a, r0.b\n"
	"mul r0.rgb, r3.a, c0\n"
	"mad r0.rgb, r2.a, c1, r0\n"
	"mad r0.rgb, r1.a, c2, r0\n";

struct GameShader
{
	const char* name;	///< case name part
	const char* file;	///< shader file handed over by the game (D3D8on11_SelfTestShaderFile), or nullptr
	const char* source;	///< assembled with D3DXAssembleShader, or nullptr
	bool vertex;
	unsigned long long traced;	///< the hash the game created in the M1-M7 traces (0: never created there)
	DWORD textures;	///< pixel shaders: stages sampled
};

const GameShader GAME_SHADERS[] =
{
	{ "terrain", "terrain.pso", nullptr, false, 0x917FA22BD1875279ull, 2 },
	{ "terrainnoise", "terrainnoise.pso", nullptr, false, 0xFC4B1CC02AE4C67Aull, 3 },
	{ "terrainnoise2", "terrainnoise2.pso", nullptr, false, 0x8486A35F8E380A89ull, 4 },
	{ "roadnoise2", "roadnoise2.pso", nullptr, false, 0xC87A4458147F757Aull, 3 },
	{ "fterrain", "fterrain.pso", nullptr, false, 0xBCCB4C19FEB86699ull, 2 },
	{ "fterrain0", "fterrain0.pso", nullptr, false, 0xDF24BBFCC57B6DCCull, 2 },
	{ "fterrainnoise", "fterrainnoise.pso", nullptr, false, 0xAD3436FB9BBB8A0Aull, 3 },
	{ "fterrainnoise2", "fterrainnoise2.pso", nullptr, false, 0xD5970FCD1836A819ull, 4 },
	{ "trees", "Trees.pso", nullptr, false, 0x6647B04FD7453096ull, 1 },
	{ "monochrome", "monochrome.pso", nullptr, false, 0, 1 },
	{ "wave", "wave.pso", nullptr, false, 0, 2 },
	{ "riverwater", nullptr, RIVER_WATER_PS, false, 0x63222F72D4D2BDFFull, 4 },
	{ "bumpwater", nullptr, BUMP_WATER_PS, false, 0xBD0296462C2BEE74ull, 3 },
	{ "trapezoidwater", nullptr, TRAPEZOID_WATER_PS, false, 0xDFFC98B068DE7A82ull, 4 },
	{ "swizzle", nullptr, SWIZZLE_PS, false, 0, 1 },
	{ "trees_vs", "Trees.vso", nullptr, true, 0xED7AAC208626763Full, 0 },
	{ "wave_vs", "wave.vso", nullptr, true, 0, 0 },
};

// The game's vertex shader declarations (W3DTreeBuffer.cpp, W3DWater.cpp)
const DWORD TREE_DECLARATION[] =
{
	D3DVSD_STREAM(0), D3DVSD_REG(0, D3DVSDT_FLOAT3), D3DVSD_REG(1, D3DVSDT_FLOAT3), D3DVSD_REG(2, D3DVSDT_D3DCOLOR),
	D3DVSD_REG(7, D3DVSDT_FLOAT2), D3DVSD_END()
};
const DWORD WAVE_DECLARATION[] =
{
	D3DVSD_STREAM(0), D3DVSD_REG(0, D3DVSDT_FLOAT3), D3DVSD_REG(1, D3DVSDT_D3DCOLOR), D3DVSD_REG(2, D3DVSDT_FLOAT2), D3DVSD_END()
};
struct TreeVertex { float x, y, z; float sway, scale, baseZ; DWORD diffuse; float u, v; };
struct WaveVertex { float x, y, z; DWORD diffuse; float u, v; };

std::string Hex16(unsigned long long v)
{
	char buf[20];
	snprintf(buf, sizeof(buf), "%016llX", v);
	return buf;
}
}

void DrawTests::ShaderQuad(UINT w, UINT h)
{
	const float fw = (float)w - 0.5f, fh = (float)h - 0.5f;
	const float xs[4] = { -0.5f, fw, -0.5f, fw }, ys[4] = { -0.5f, -0.5f, fh, fh };
	ShaderVertex q[4];
	for (int i = 0; i < 4; ++i)
	{
		q[i].x = xs[i];
		q[i].y = ys[i];
		q[i].z = 0.5f;
		q[i].rhw = 1.0f;
		q[i].diffuse = DIFFUSE[i];
		q[i].specular = SPECULAR[i];
		const bool right = (i & 1) != 0, bottom = i >= 2;
		for (int s = 0; s < 4; ++s)
		{
			q[i].uv[s][0] = right ? SHADER_UV[s][2] : SHADER_UV[s][0];
			q[i].uv[s][1] = bottom ? SHADER_UV[s][3] : SHADER_UV[s][1];
		}
	}
	m_dev->SetVertexShader(SHADER_RHW_FVF);
	m_dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(ShaderVertex));
}

void DrawTests::RunM8(const D3DCAPS8& caps)
{
	// --- Create every program from the game's token stream and check its hash against the registry
	std::map<std::string, DWORD> handles;
	for (const GameShader& g : GAME_SHADERS)
	{
		const std::string key = std::string("drawinfo.shader.") + g.name;
		std::vector<DWORD> tokens;
		if (g.file)
		{
			const std::vector<DWORD>* file = SelfTestShaderFile(g.file);
			if (!file)
			{
				++m_failed;
				Line(key, std::string("FAIL the game did not hand over ") + g.file, true);
				continue;
			}
			tokens = *file;
		}
		else
		{
			ID3DXBuffer* code = nullptr;
			if (FAILED(D3DXAssembleShader(g.source, (UINT)strlen(g.source), 0, nullptr, &code, nullptr)) || !code)
			{
				++m_failed;
				Line(key, "FAIL D3DXAssembleShader failed", true);
				continue;
			}
			tokens.assign(code->GetBufferSize() / 4, 0);
			memcpy(tokens.data(), code->GetBufferPointer(), tokens.size() * 4);
			code->Release();
		}
		tokens.push_back(0x0000FFFF);	// a guard for the hash scan; the stream has its own end token
		unsigned int count = 0;
		const unsigned long long hash = HashShaderTokens(tokens.data(), &count);
		const char* port = LegacyRegistryName(hash, g.vertex);
		std::string info = "hash " + Hex16(hash) + ", " + std::to_string(count) + " tokens, version " + Hex8(tokens[0]);
		bool bad = false;
		if (g.traced && g.traced != hash)
		{
			info += ", the game's traces have " + Hex16(g.traced);
			bad = true;
		}
		info += port ? std::string(", port: ") + port : std::string(", NOT IN THE REGISTRY");
		bad = bad || !port;
		if ((tokens[0] & 0xFFFF) > (g.vertex ? (caps.VertexShaderVersion & 0xFFFF) : (caps.PixelShaderVersion & 0xFFFF)))
		{
			Line(key, info + ", skipped: the device does not support this shader version");
			continue;
		}
		DWORD handle = 0;
		const HRESULT hr = g.vertex
			? m_dev->CreateVertexShader(strcmp(g.name, "trees_vs") == 0 ? TREE_DECLARATION : WAVE_DECLARATION, tokens.data(), &handle, 0)
			: m_dev->CreatePixelShader(tokens.data(), &handle);
		if (FAILED(hr))
		{
			info += ", Create" + std::string(g.vertex ? "Vertex" : "Pixel") + "Shader failed (hr " + Hex8((DWORD)hr) + ")";
			bad = true;
		}
		else
		{
			handles[g.name] = handle;
		}
		if (bad)
			++m_failed;
		Line(key, (bad ? "FAIL " : "") + info, bad);
	}
	auto has = [&](const char* name) { return handles.count(name) != 0; };

	IDirect3DTexture8* stageTex[4] = { m_texA, m_texB, m_texSmall, m_texMip };
	auto bindStages = [&](DWORD n, DWORD filter)
	{
		for (DWORD s = 0; s < n; ++s)
		{
			m_dev->SetTexture(s, stageTex[s]);
			Filter(s, filter, filter, D3DTEXF_NONE);
		}
	};
	auto constants = [&](const float (*c)[4], DWORD count)
	{
		m_dev->SetPixelShaderConstant(0, c, count);
	};
	// The constants the game uses (Trees: 0.5 or 1 overbright; bump water: REFLECTION_FACTOR; monochrome: luminance,
	// filter colour and fade) and some that are not 0..1 (G21).
	const float c0to2[3][4] = { { 0.3f, 0.59f, 0.11f, 1.0f }, { 1.0f, 0.9f, 0.7f, 1.0f }, { 0.6f, 0.45f, 0.8f, 0.7f } };
	const float wide[3][4] = { { 1.75f, -0.5f, 0.6f, 2.0f }, { 2.0f, 1.5f, -1.25f, -1.5f }, { 0.5f, 1.5f, -0.25f, 3.0f } };
	auto bump = [&](DWORD s, float m00, float m01, float m10, float m11)
	{
		TSS(s, D3DTSS_BUMPENVMAT00, FloatBits(m00));
		TSS(s, D3DTSS_BUMPENVMAT01, FloatBits(m01));
		TSS(s, D3DTSS_BUMPENVMAT10, FloatBits(m10));
		TSS(s, D3DTSS_BUMPENVMAT11, FloatBits(m11));
	};

	// --- Pixel shaders on a pre-transformed quad, point and linear sampling
	for (const GameShader& g : GAME_SHADERS)
	{
		if (g.vertex || !has(g.name))
			continue;
		const DWORD ps = handles[g.name];
		const bool waveBump = strcmp(g.name, "wave") == 0, waterBump = strcmp(g.name, "bumpwater") == 0;
		for (DWORD filter : { (DWORD)D3DTEXF_POINT, (DWORD)D3DTEXF_LINEAR })
		{
			Case(std::string("shader_") + g.name + (filter == D3DTEXF_POINT ? "_point" : "_linear"), 32, 32, [&]()
			{
				bindStages(g.textures, filter);
				if (waveBump)
				{
					// tex t0 (bump map) | texbem t1, t0
					m_dev->SetTexture(0, m_texBump);
					m_dev->SetTexture(1, m_texA);
					bump(1, 0.06f, 0.02f, -0.03f, 0.05f);
				}
				else if (waterBump)
				{
					// tex t1 (bump map) | texbem t2, t1
					m_dev->SetTexture(1, m_texBump);
					m_dev->SetTexture(2, m_texB);
					bump(2, 0.06f, 0.02f, -0.03f, 0.05f);
				}
				constants(c0to2, 3);
				m_dev->SetPixelShader(ps);
				ShaderQuad(32, 32);
			});
		}
	}

	// --- Constants outside 0..1 (G21: ps.1.x clamps them to [-1, 1])
	for (const char* name : { "trees", "monochrome", "bumpwater", "swizzle" })
	{
		if (!has(name))
			continue;
		const GameShader* g = nullptr;
		for (const GameShader& s : GAME_SHADERS)
			if (strcmp(s.name, name) == 0)
				g = &s;
		Case(std::string("shader_") + name + "_constrange", 32, 32, [&]()
		{
			bindStages(g->textures, D3DTEXF_POINT);
			if (strcmp(name, "bumpwater") == 0)
			{
				m_dev->SetTexture(1, m_texBump);
				m_dev->SetTexture(2, m_texB);
				bump(2, 0.06f, 0.02f, -0.03f, 0.05f);
			}
			constants(wide, 3);
			m_dev->SetPixelShader(handles[name]);
			ShaderQuad(32, 32);
		});
	}

	// --- A stage the program samples without a texture
	struct Unbound { const char* name; DWORD stage; };
	for (const Unbound& u : { Unbound{ "fterrain0", 1 }, Unbound{ "terrain", 1 }, Unbound{ "trapezoidwater", 3 }, Unbound{ "monochrome", 0 } })
	{
		if (!has(u.name))
			continue;
		const GameShader* g = nullptr;
		for (const GameShader& s : GAME_SHADERS)
			if (strcmp(s.name, u.name) == 0)
				g = &s;
		Case(std::string("shader_") + u.name + "_unbound" + std::to_string(u.stage), 32, 32, [&]()
		{
			bindStages(g->textures, D3DTEXF_POINT);
			m_dev->SetTexture(u.stage, nullptr);
			constants(c0to2, 3);
			m_dev->SetPixelShader(handles[u.name]);
			ShaderQuad(32, 32);
		});
	}

	// --- Alpha test and fog after the program (D3D8 applies both to a ps.1.x result)
	if (has("terrain"))
		Case("shader_terrain_alphatest", 32, 32, [&]()
		{
			bindStages(2, D3DTEXF_POINT);
			RS(D3DRS_ALPHATESTENABLE, TRUE);
			RS(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
			RS(D3DRS_ALPHAREF, 0x60);
			m_dev->SetPixelShader(handles["terrain"]);
			ShaderQuad(32, 32);
		});
	if (has("trapezoidwater"))
		Case("shader_trapezoidwater_fog", 32, 32, [&]()
		{
			// pre-transformed vertices without a fog formula: the fog factor is the specular alpha
			bindStages(4, D3DTEXF_LINEAR);
			RS(D3DRS_FOGENABLE, TRUE);
			m_dev->SetPixelShader(handles["trapezoidwater"]);
			ShaderQuad(32, 32);
		});
	if (has("roadnoise2"))
		Case("shader_roadnoise2_blend", 32, 32, [&]()
		{
			bindStages(3, D3DTEXF_LINEAR);
			RS(D3DRS_ALPHABLENDENABLE, TRUE);
			RS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			RS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			m_dev->SetPixelShader(handles["roadnoise2"]);
			ShaderQuad(32, 32);
		});

	// --- terrainnoise2 as the game draws it: 3D vertices, stage 2 with camera-space position texgen and a COUNT2
	// texture transform (the cloud shadows), stage 3 with coordinate set 1
	if (has("terrainnoise2"))
		Case("shader_terrainnoise2_3d", 32, 32, [&]()
		{
			bindStages(4, D3DTEXF_LINEAR);
			TSS(2, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION | 0);
			TSS(2, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
			D3DMATRIX t;
			Identity(t);
			t._11 = 0.08f;
			t._22 = -0.06f;
			t._41 = 0.3f;
			t._42 = 0.45f;
			m_dev->SetTransform(D3DTS_TEXTURE2, &t);
			TSS(3, D3DTSS_TEXCOORDINDEX, 1);
			m_dev->SetPixelShader(handles["terrainnoise2"]);
			Quad3D();
		});

	// --- Vertex shaders: a grid larger than the view (so no outer edge is drawn), perspective in c4..c7 / c2..c5
	const char* gridMsaa = m_backBufferMsaa ? MSAA_GRID_NOTE : nullptr;
	const UINT n = 6;
	std::vector<WORD> idx;
	for (UINT j = 0; j < n; ++j)
		for (UINT i = 0; i < n; ++i)
		{
			const WORD a = (WORD)(j * (n + 1) + i), b = (WORD)(a + 1), c = (WORD)(a + n + 1), d = (WORD)(c + 1);
			idx.push_back(a); idx.push_back(b); idx.push_back(c);
			idx.push_back(c); idx.push_back(b); idx.push_back(d);
		}
	const float zn = 1.0f, zf = 100.0f;
	// columns of the row-vector projection (x, y, z, 1) * P: clip = (x, y, z * zf / (zf - zn) - zn * zf / (zf - zn), z)
	const float projColumns[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, zf / (zf - zn), -zn * zf / (zf - zn) }, { 0, 0, 1, 0 } };
	auto gridPoint = [&](UINT i, UINT j, float& x, float& y, float& z, float& fx, float& fy)
	{
		fx = (float)i / n;
		fy = (float)j / n;
		x = -9.0f + 18.0f * fx;
		y = 9.0f - 18.0f * fy;
		z = 6.0f + 0.25f * y;
	};
	auto treeGrid = [&]()
	{
		std::vector<TreeVertex> v;
		for (UINT j = 0; j <= n; ++j)
			for (UINT i = 0; i <= n; ++i)
			{
				TreeVertex t;
				float fx, fy;
				gridPoint(i, j, t.x, t.y, t.z, fx, fy);
				t.sway = (float)((i + 2 * j) % 3);	// c8 (no sway), c9, c10
				t.scale = 0.55f + 0.75f * fx;	// colour scale above 1 on the right (oD0 saturates)
				t.baseZ = 4.5f + 0.5f * fy;
				t.diffuse = LerpColor(DIFFUSE, fx, fy);
				t.u = fx * 1.3f + 0.05f;
				t.v = fy * 1.1f + 0.02f;
				v.push_back(t);
			}
		const float sway[3][4] = { { 0, 0, 0, 0 }, { 0.15f, -0.1f, 0.05f, 0 }, { -0.2f, 0.05f, 0, 0 } };
		m_dev->SetVertexShaderConstant(4, projColumns, 4);
		m_dev->SetVertexShaderConstant(8, sway, 3);
		const float shroud[2][4] = { { 2.0f, -1.0f, 0.0f, 0.0f }, { 0.05f, 0.07f, 1.0f, 1.0f } };
		m_dev->SetVertexShaderConstant(32, shroud, 2);
		m_dev->SetVertexShader(handles["trees_vs"]);
		m_dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, (UINT)v.size(), (UINT)idx.size() / 3, idx.data(), D3DFMT_INDEX16, v.data(), sizeof(TreeVertex));
		m_dev->SetVertexShader(D3DFVF_XYZ);
	};
	auto waveGrid = [&]()
	{
		std::vector<WaveVertex> v;
		for (UINT j = 0; j <= n; ++j)
			for (UINT i = 0; i <= n; ++i)
			{
				WaveVertex w;
				float fx, fy;
				gridPoint(i, j, w.x, w.y, w.z, fx, fy);
				w.diffuse = LerpColor(DIFFUSE, fx, 1.0f - fy);
				w.u = 2.0f * fx + 0.03f;
				w.v = 1.5f * fy + 0.01f;
				v.push_back(w);
			}
		m_dev->SetVertexShaderConstant(2, projColumns, 4);
		const float scaleOffset[4] = { 0.5f, -0.5f, 0.5f, 0.5f };	// clip space to the screen as texture coordinates
		m_dev->SetVertexShaderConstant(6, scaleOffset, 1);
		m_dev->SetVertexShader(handles["wave_vs"]);
		m_dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, (UINT)v.size(), (UINT)idx.size() / 3, idx.data(), D3DFMT_INDEX16, v.data(), sizeof(WaveVertex));
		m_dev->SetVertexShader(D3DFVF_XYZ);
	};
	if (has("trees_vs"))
	{
		// As the game draws trees: the vertex shader with the fixed-function stages (texture * diffuse, then the shroud)
		Case("shader_trees_vs_ff", 32, 32, [&]()
		{
			Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			Stage(1, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_CURRENT);
			m_dev->SetTexture(0, m_texA);
			m_dev->SetTexture(1, m_texSmall);
			Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
			Filter(1, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
			treeGrid();
		}, gridMsaa);
		if (has("trees"))
			Case("shader_trees_vs_ps", 32, 32, [&]()
			{
				m_dev->SetTexture(0, m_texA);
				Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
				const float overbright[2][4] = { { 0, 0, 0, 0 }, { 0.5f, 0.5f, 0.5f, 0.5f } };
				m_dev->SetPixelShaderConstant(0, overbright, 2);
				m_dev->SetPixelShader(handles["trees"]);
				treeGrid();
			}, gridMsaa);
	}
	if (has("wave_vs"))
	{
		Case("shader_wave_vs_ff", 32, 32, [&]()
		{
			Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_DIFFUSE);
			Stage(1, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_CURRENT);
			m_dev->SetTexture(0, m_texA);
			m_dev->SetTexture(1, m_texB);
			Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
			Filter(1, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
			waveGrid();
		}, gridMsaa);
		if (has("wave"))
			Case("shader_wave_vs_ps", 32, 32, [&]()
			{
				// As W3DWater's WATER_TYPE_2_PVSHADER draws it: the bump map on stage 0, the reflection on stage 1 at the
				// projected coordinates, perturbed by BUMPENVMAT of stage 1
				m_dev->SetTexture(0, m_texBump);
				m_dev->SetTexture(1, m_texB);
				Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
				Filter(1, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
				bump(1, 0.05f, 0.0f, 0.0f, 0.05f);
				m_dev->SetPixelShader(handles["wave"]);
				waveGrid();
			}, gridMsaa);
	}

	m_dev->SetPixelShader(0);
	m_dev->SetVertexShader(D3DFVF_XYZ);
	for (const GameShader& g : GAME_SHADERS)
	{
		auto it = handles.find(g.name);
		if (it == handles.end())
			continue;
		if (g.vertex)
			m_dev->DeleteVertexShader(it->second);
		else
			m_dev->DeletePixelShader(it->second);
	}
}

// ---------------------------------------------------------------------------------------------------
// M9: render targets. Every case draws into render-target textures or surfaces with the call sequences the game uses
// (W3DShaderManager's screen filters, texproject / W3DProjectedShadow, W3DWater's mirror, W3DSmudge's back buffer copy,
// screenshots) and some it does not, then shows the result in the captured target. drawinfo.rt_* lines print what
// D3D8 returned where the rules are in question (refusals, the viewport after SetRenderTarget).

void DrawTests::RunM9(const D3DCAPS8& caps)
{
	const UINT W = 32, H = 32;
	const bool rtCapture = m_rtCapture;
	m_rtCapture = true;
	IDirect3DSurface8* autoDepth = nullptr;
	IDirect3DSurface8* backBuffer = nullptr;
	if (FAILED(m_dev->GetDepthStencilSurface(&autoDepth)))
		autoDepth = nullptr;
	m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backBuffer);
	D3DSURFACE_DESC bbDesc = {}, adDesc = {};
	if (backBuffer)
		backBuffer->GetDesc(&bbDesc);
	if (autoDepth)
		autoDepth->GetDesc(&adDesc);
	Line("drawinfo.rt_device", "back buffer " + std::to_string(bbDesc.Width) + "x" + std::to_string(bbDesc.Height) + " format " + std::to_string((int)bbDesc.Format)
		+ " msaa " + std::to_string((int)bbDesc.MultiSampleType) + ", automatic depth " + std::to_string(adDesc.Width) + "x" + std::to_string(adDesc.Height)
		+ " format " + std::to_string((int)adDesc.Format) + " msaa " + std::to_string((int)adDesc.MultiSampleType));

	struct Saved { IDirect3DSurface8* rt = nullptr; IDirect3DSurface8* ds = nullptr; };
	auto hrText = [](HRESULT hr) { return SUCCEEDED(hr) ? std::string("ok") : "failed " + Hex8((DWORD)hr); };
	auto rtSupported = [&](D3DFORMAT f)
	{
		return m_d3d && SUCCEEDED(m_d3d->CheckDeviceFormat(m_adapter, D3DDEVTYPE_HAL, m_mode.Format, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, f));
	};
	auto makeRT = [&](UINT w, UINT h, D3DFORMAT f, IDirect3DSurface8** level) -> IDirect3DTexture8*
	{
		IDirect3DTexture8* t = nullptr;
		if (FAILED(m_dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, f, D3DPOOL_DEFAULT, &t)))
			return nullptr;
		if (level && FAILED(t->GetSurfaceLevel(0, level)))
		{
			Release(t);
			return nullptr;
		}
		return t;
	};
	auto save = [&](Saved& s)
	{
		m_dev->GetRenderTarget(&s.rt);
		if (FAILED(m_dev->GetDepthStencilSurface(&s.ds)))
			s.ds = nullptr;
	};
	auto viewport = [&](DWORD x, DWORD y, DWORD w, DWORD h)
	{
		const D3DVIEWPORT8 vp = { x, y, w, h, 0.0f, 1.0f };
		m_dev->SetViewport(&vp);
	};
	auto restore = [&](Saved& s)
	{
		m_dev->SetRenderTarget(s.rt, s.ds);
		Release(s.rt);
		Release(s.ds);
		viewport(0, 0, W, H);
	};
	// A texture over w x h pixels of the current target, point-sampled, colour and alpha unchanged
	auto showTexture = [&](IDirect3DBaseTexture8* tex, UINT w, UINT h)
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Stage(1, D3DTOP_DISABLE, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_DISABLE, D3DTA_TEXTURE, D3DTA_CURRENT);
		Filter(0, D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_NONE);
		RS(D3DRS_ALPHABLENDENABLE, FALSE);
		RS(D3DRS_ZENABLE, D3DZB_FALSE);
		RS(D3DRS_ZWRITEENABLE, FALSE);
		m_dev->SetTexture(0, tex);
		QuadRhw(w, h, 0.0f, 0.0f, 1.0f, 1.0f);
		m_dev->SetTexture(0, nullptr);
	};
	// What is drawn into a target: a textured quad blended over the clear colour, then two rectangles
	auto scene = [&](UINT w, UINT h)
	{
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		RS(D3DRS_ALPHABLENDENABLE, TRUE);
		RS(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		RS(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		m_dev->SetTexture(0, m_texA);
		QuadRhw(w, h, 0.0f, 0.0f, 1.0f, 1.0f);
		m_dev->SetTexture(0, nullptr);
		RS(D3DRS_ALPHABLENDENABLE, FALSE);
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		DrawRects({ { 2, 2, 10, 9, 0.5f, 0.5f, 0xFF20E040 }, { (float)w - 12, (float)h - 10, (float)w - 3, (float)h - 2, 0.5f, 0.5f, 0x80E02060 } });
	};
	// Three rectangles that overlap in depth: the nearer one wins where the depth buffer works
	auto depthScene = [&]()
	{
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		RS(D3DRS_ZENABLE, D3DZB_TRUE);
		RS(D3DRS_ZWRITEENABLE, TRUE);
		RS(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		DrawRects({ { 4, 4, 24, 24, 0.3f, 0.3f, 0xFFE04020 } });
		DrawRects({ { 8, 8, 30, 30, 0.6f, 0.6f, 0xFF2040E0 } });
		DrawRects({ { 0, 14, 32, 18, 0.1f, 0.9f, 0xFF20E020 } });
		RS(D3DRS_ZENABLE, D3DZB_FALSE);
		RS(D3DRS_ZWRITEENABLE, FALSE);
	};

	// --- Render-target textures of every format this device can render into: clear, draw, sample
	struct Fmt { D3DFORMAT format; const char* name; };
	const Fmt formats[] = { { D3DFMT_A8R8G8B8, "A8R8G8B8" }, { D3DFMT_X8R8G8B8, "X8R8G8B8" }, { D3DFMT_R5G6B5, "R5G6B5" },
		{ D3DFMT_A1R5G5B5, "A1R5G5B5" }, { D3DFMT_A4R4G4B4, "A4R4G4B4" }, { D3DFMT_X1R5G5B5, "X1R5G5B5" } };
	for (const Fmt& f : formats)
	{
		const std::string name = std::string("rt_texture_") + f.name;
		if (!rtSupported(f.format))
		{
			Line("draw." + name, "skipped: not a render-target texture format of this device");
			continue;
		}
		const D3DFORMAT format = f.format;
		Case(name, W, H, [&, format]()
		{
			IDirect3DSurface8* level = nullptr;
			IDirect3DTexture8* tex = makeRT(W, H, format, &level);
			if (!tex)
				return;
			Saved saved;
			save(saved);
			m_dev->SetRenderTarget(level, nullptr);
			viewport(0, 0, W, H);
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x80402010, 1.0f, 0);
			scene(W, H);
			restore(saved);
			showTexture(tex, W, H);
			Release(level);
			Release(tex);
		});
	}

	// --- Depth surfaces with a render-target texture: the same size, larger (D3D11 needs a substitute), smaller
	struct DepthCase { const char* name; UINT w, h; };
	const DepthCase depthCases[] = { { "rt_depth_same", 32, 32 }, { "rt_depth_larger", 64, 48 }, { "rt_depth_smaller", 16, 32 } };
	for (const DepthCase& dc : depthCases)
	{
		const DepthCase d = dc;
		Case(d.name, W, H, [&, d]()
		{
			IDirect3DSurface8* level = nullptr;
			IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
			IDirect3DSurface8* ds = nullptr;
			const HRESULT hrDs = m_dev->CreateDepthStencilSurface(d.w, d.h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, &ds);
			if (!tex || FAILED(hrDs))
			{
				Line(std::string("drawinfo.") + d.name, "creation failed: " + hrText(hrDs));
				Release(level);
				Release(tex);
				return;
			}
			Saved saved;
			save(saved);
			const HRESULT hr = m_dev->SetRenderTarget(level, ds);
			Line(std::string("drawinfo.") + d.name, "SetRenderTarget(32x32 texture, " + std::to_string(d.w) + "x" + std::to_string(d.h) + " D24S8): " + hrText(hr));
			viewport(0, 0, W, H);
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET | (SUCCEEDED(hr) ? D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL : 0), 0xFF303030, 1.0f, 0);
			depthScene();
			if (SUCCEEDED(hr))
			{
				restore(saved);
				showTexture(tex, W, H);
			}
			else
			{
				Release(saved.rt);
				Release(saved.ds);
			}
			Release(ds);
			Release(level);
			Release(tex);
		});
	}

	// --- A render-target texture with the device's automatic depth surface, as W3DWater's mirror and texproject (projected
	// shadows) do through DX8Wrapper::Set_Render_Target(surface, true). Without MSAA the depth surface is larger than the
	// texture; with MSAA the two have different multisample types.
	Case("rt_depth_auto", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		if (!tex || !autoDepth)
		{
			Release(level);
			Release(tex);
			return;
		}
		Saved saved;
		save(saved);
		const HRESULT hr = m_dev->SetRenderTarget(level, autoDepth);
		Line("drawinfo.rt_depth_auto", "SetRenderTarget(32x32 texture, automatic depth msaa " + std::to_string((int)adDesc.MultiSampleType) + "): " + hrText(hr));
		viewport(0, 0, W, H);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET | (SUCCEEDED(hr) ? D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL : 0), SUCCEEDED(hr) ? 0xFF303030 : 0xFF00FF00, 1.0f, 0);
		if (SUCCEEDED(hr))
		{
			depthScene();
			restore(saved);
			showTexture(tex, W, H);
		}
		else
		{
			Release(saved.rt);
			Release(saved.ds);
		}
		Release(level);
		Release(tex);
	});

	// --- The viewport after SetRenderTarget: a small viewport is set before each switch, then Clear clears "the viewport"
	Case("rt_viewport_reset", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		if (!tex)
			return;
		Saved saved;
		save(saved);
		viewport(4, 4, 8, 8);
		m_dev->SetRenderTarget(level, nullptr);
		D3DVIEWPORT8 vp = {};
		m_dev->GetViewport(&vp);
		Line("drawinfo.rt_viewport_reset", "after SetRenderTarget(texture): viewport " + std::to_string(vp.X) + "," + std::to_string(vp.Y) + " "
			+ std::to_string(vp.Width) + "x" + std::to_string(vp.Height));
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFC04080, 1.0f, 0);
		viewport(6, 2, 10, 20);
		m_dev->SetRenderTarget(saved.rt, saved.ds);
		Release(saved.rt);
		Release(saved.ds);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF2080C0, 1.0f, 0);
		viewport(0, 0, 16, 32);
		showTexture(tex, 16, 32);
		viewport(0, 0, W, H);
		Release(level);
		Release(tex);
	});

	// --- SetRenderTarget(nullptr, ...) keeps the current target
	Case("rt_null_keeps_target", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		if (!tex)
			return;
		Saved saved;
		save(saved);
		m_dev->SetRenderTarget(level, nullptr);
		viewport(0, 0, W, H);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF102030, 1.0f, 0);
		const HRESULT hr = m_dev->SetRenderTarget(nullptr, nullptr);
		IDirect3DSurface8* current = nullptr;
		m_dev->GetRenderTarget(&current);
		Line("drawinfo.rt_null_keeps_target", "SetRenderTarget(null, null): " + hrText(hr) + ", the target is " + (current == level ? "kept" : "changed"));
		Release(current);
		viewport(0, 0, W, H);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFC08040, 1.0f, 0);
		restore(saved);
		viewport(0, 0, W, H / 2);
		showTexture(tex, W, H / 2);
		viewport(0, 0, W, H);
		Release(level);
		Release(tex);
	});

	// --- Clear with D3DCLEAR_ZBUFFER while no depth surface is bound (does D3D8 still clear the colour?)
	Case("rt_clear_z_without_depth", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		if (!tex)
			return;
		Saved saved;
		save(saved);
		m_dev->SetRenderTarget(level, nullptr);
		viewport(0, 0, W, H);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF102030, 1.0f, 0);
		const HRESULT hr = m_dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF80C040, 1.0f, 0);
		Line("drawinfo.rt_clear_z_without_depth", "Clear(TARGET | ZBUFFER) without a depth surface: " + hrText(hr));
		restore(saved);
		showTexture(tex, W, H);
		Release(level);
		Release(tex);
	});

	// --- Clear of a rectangle list and of a partial viewport in a render-target texture
	Case("rt_clear_rects", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		if (!tex)
			return;
		Saved saved;
		save(saved);
		m_dev->SetRenderTarget(level, nullptr);
		viewport(0, 0, W, H);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF102030, 1.0f, 0);
		const D3DRECT rects[2] = { { 1, 1, 9, 30 }, { 20, 3, 40, 12 } };
		viewport(0, 0, 24, 28);
		m_dev->Clear(2, rects, D3DCLEAR_TARGET, 0x80F0A020, 1.0f, 0);
		viewport(14, 16, 12, 12);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF2020F0, 1.0f, 0);
		restore(saved);
		showTexture(tex, W, H);
		Release(level);
		Release(tex);
	});

	// --- CopyRects from the current render target into a render-target texture (GPU to GPU)
	Case("rt_copyrects_target_to_texture", W, H, [&]()
	{
		scene(W, H);
		IDirect3DSurface8* current = nullptr;
		m_dev->GetRenderTarget(&current);
		D3DSURFACE_DESC cd = {};
		current->GetDesc(&cd);
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, cd.Format, &level);
		if (tex)
		{
			Saved saved;
			save(saved);
			m_dev->SetRenderTarget(level, nullptr);
			viewport(0, 0, W, H);
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000080, 1.0f, 0);
			restore(saved);
			const RECT r = { 4, 4, 20, 22 };
			const POINT p = { 10, 6 };
			const HRESULT hr = m_dev->CopyRects(current, &r, 1, level, &p);
			Line("drawinfo.rt_copyrects_target_to_texture", "CopyRects(render target -> render-target texture): " + hrText(hr));
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF404040, 1.0f, 0);
			showTexture(tex, W, H);
		}
		Release(level);
		Release(tex);
		Release(current);
	});

	// --- The smudge path (W3DSmudge): CopyRects from the back buffer (multisampled with MSAA, resolved) into a
	// render-target texture of the back buffer's format. The back buffer gets a pattern of whole pixels first.
	Case("rt_copyrects_backbuffer_to_texture", W, H, [&]()
	{
		if (!backBuffer)
			return;
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, bbDesc.Format, &level);
		if (!tex)
			return;
		Saved saved;
		save(saved);
		m_dev->SetRenderTarget(backBuffer, autoDepth);
		viewport(0, 0, W, H);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
		showTexture(m_texA, W, H);
		Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
		DrawRects({ { 3, 5, 13, 11, 0.5f, 0.5f, 0xFF40E0C0 }, { 18, 20, 31, 29, 0.5f, 0.5f, 0xFFF04010 } });
		const RECT r = { 0, 0, (LONG)W, (LONG)H };
		const POINT p = { 0, 0 };
		const HRESULT hr = m_dev->CopyRects(backBuffer, &r, 1, level, &p);
		Line("drawinfo.rt_copyrects_backbuffer_to_texture", "CopyRects(back buffer format " + std::to_string((int)bbDesc.Format) + " -> render-target texture): " + hrText(hr));
		restore(saved);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF404040, 1.0f, 0);
		showTexture(tex, W, H);
		Release(level);
		Release(tex);
	});

	// --- CopyRects from a render-target texture into an image surface (GPU to CPU), shown through a managed texture
	Case("rt_copyrects_texture_to_image", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		IDirect3DSurface8* image = nullptr;
		IDirect3DTexture8* shown = nullptr;
		if (tex && SUCCEEDED(m_dev->CreateImageSurface(W, H, D3DFMT_A8R8G8B8, &image))
			&& SUCCEEDED(m_dev->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &shown)))
		{
			Saved saved;
			save(saved);
			m_dev->SetRenderTarget(level, nullptr);
			viewport(0, 0, W, H);
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x80402010, 1.0f, 0);
			scene(W, H);
			restore(saved);
			const HRESULT hr = m_dev->CopyRects(level, nullptr, 0, image, nullptr);
			Line("drawinfo.rt_copyrects_texture_to_image", "CopyRects(render-target texture -> image surface): " + hrText(hr));
			D3DLOCKED_RECT src, dst;
			if (SUCCEEDED(image->LockRect(&src, nullptr, D3DLOCK_READONLY)))
			{
				if (SUCCEEDED(shown->LockRect(0, &dst, nullptr, 0)))
				{
					for (UINT y = 0; y < H; ++y)
						memcpy((unsigned char*)dst.pBits + (size_t)y * dst.Pitch, (const unsigned char*)src.pBits + (size_t)y * src.Pitch, W * 4);
					shown->UnlockRect(0);
				}
				image->UnlockRect();
			}
			showTexture(shown, W, H);
		}
		Release(shown);
		Release(image);
		Release(level);
		Release(tex);
	});

	// --- CopyRects from an image surface into a render-target texture (CPU to GPU), and UpdateTexture into one
	Case("rt_copyrects_image_to_texture", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		IDirect3DSurface8* image = nullptr;
		if (tex && SUCCEEDED(m_dev->CreateImageSurface(W, H, D3DFMT_A8R8G8B8, &image)))
		{
			Saved saved;
			save(saved);
			m_dev->SetRenderTarget(level, nullptr);
			viewport(0, 0, W, H);
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF102030, 1.0f, 0);
			restore(saved);
			D3DLOCKED_RECT lr;
			if (SUCCEEDED(image->LockRect(&lr, nullptr, 0)))
			{
				for (UINT y = 0; y < H; ++y)
					for (UINT x = 0; x < W; ++x)
						((DWORD*)((unsigned char*)lr.pBits + (size_t)y * lr.Pitch))[x] = 0xFF000000 | (x * 8 << 16) | (y * 8 << 8) | ((x ^ y) * 8 & 0xFF);
				image->UnlockRect();
			}
			const RECT r = { 2, 3, 26, 20 };
			const POINT p = { 5, 9 };
			const HRESULT hr = m_dev->CopyRects(image, &r, 1, level, &p);
			Line("drawinfo.rt_copyrects_image_to_texture", "CopyRects(image surface -> render-target texture): " + hrText(hr));
			showTexture(tex, W, H);
		}
		Release(image);
		Release(level);
		Release(tex);
	});
	Case("rt_updatetexture", W, H, [&]()
	{
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, nullptr);
		IDirect3DTexture8* sys = nullptr;
		if (tex && SUCCEEDED(m_dev->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys)))
		{
			D3DLOCKED_RECT lr;
			if (SUCCEEDED(sys->LockRect(0, &lr, nullptr, 0)))
			{
				for (UINT y = 0; y < H; ++y)
					for (UINT x = 0; x < W; ++x)
						((DWORD*)((unsigned char*)lr.pBits + (size_t)y * lr.Pitch))[x] = 0xC0000000 | (((x + y) * 6) << 16) | ((255 - x * 7) << 8) | (y * 7);
				sys->UnlockRect(0);
			}
			const HRESULT hr = m_dev->UpdateTexture(sys, tex);
			Line("drawinfo.rt_updatetexture", "UpdateTexture(system memory -> render-target texture): " + hrText(hr));
			showTexture(tex, W, H);
		}
		Release(sys);
		Release(tex);
	});

	// --- LockRect: a render target created lockable reads back (the capture of every M9 case does that), one created
	// without Lockable must fail
	Case("rt_lock_not_lockable", W, H, [&]()
	{
		IDirect3DSurface8* rt = nullptr;
		HRESULT hr = m_dev->CreateRenderTarget(W, H, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &rt);
		if (SUCCEEDED(hr))
		{
			D3DLOCKED_RECT lr;
			hr = rt->LockRect(&lr, nullptr, D3DLOCK_READONLY);
			if (SUCCEEDED(hr))
				rt->UnlockRect();
		}
		Line("drawinfo.rt_lock_not_lockable", "LockRect of a render target created with Lockable = FALSE: " + hrText(hr));
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, SUCCEEDED(hr) ? 0xFFFF0000 : 0xFF00FF00, 1.0f, 0);
		Release(rt);
	});

	// --- A multisampled render target (with a multisampled depth surface) copied into a texture: the MSAA resolve
	if (m_d3d && SUCCEEDED(m_d3d->CheckDeviceMultiSampleType(m_adapter, D3DDEVTYPE_HAL, D3DFMT_A8R8G8B8, TRUE, D3DMULTISAMPLE_4_SAMPLES)))
	{
		Case("rt_msaa_surface", W, H, [&]()
		{
			IDirect3DSurface8* rt = nullptr;
			IDirect3DSurface8* ds = nullptr;
			IDirect3DSurface8* level = nullptr;
			IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
			const HRESULT hrRt = m_dev->CreateRenderTarget(W, H, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_4_SAMPLES, FALSE, &rt);
			const HRESULT hrDs = m_dev->CreateDepthStencilSurface(W, H, D3DFMT_D24S8, D3DMULTISAMPLE_4_SAMPLES, &ds);
			if (tex && SUCCEEDED(hrRt) && SUCCEEDED(hrDs))
			{
				Saved saved;
				save(saved);
				const HRESULT hrSet = m_dev->SetRenderTarget(rt, ds);
				viewport(0, 0, W, H);
				m_dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF303030, 1.0f, 0);
				depthScene();
				// A triangle whose long edge crosses pixels: partly covered pixels are resolved
				Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
				const ColorVertexRhw tri[3] = { { 1.0f, 30.0f, 0.5f, 1.0f, 0xFFF0F0F0 }, { 30.0f, 2.0f, 0.5f, 1.0f, 0xFFF0F0F0 }, { 30.0f, 30.0f, 0.5f, 1.0f, 0xFFF0F0F0 } };
				m_dev->SetVertexShader(COLOR_RHW_FVF);
				m_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(ColorVertexRhw));
				const HRESULT hrCopy = m_dev->CopyRects(rt, nullptr, 0, level, nullptr);
				Line("drawinfo.rt_msaa_surface", "SetRenderTarget(4-sample surface, 4-sample depth): " + hrText(hrSet) + ", CopyRects(4-sample surface -> texture): " + hrText(hrCopy));
				restore(saved);
				showTexture(tex, W, H);
			}
			else
			{
				Line("drawinfo.rt_msaa_surface", "creation failed: render target " + hrText(hrRt) + ", depth " + hrText(hrDs));
			}
			Release(ds);
			Release(rt);
			Release(level);
			Release(tex);
		});
	}

	// --- W3DShaderManager's screen filters (black and white, motion blur): the scene goes into a texture of the target's
	// size with the target's own depth surface, then the texture is drawn back over the target
	m_depth = true;
	Case("rt_screen_filter", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(W, H, D3DFMT_A8R8G8B8, &level);
		if (!tex)
			return;
		Saved saved;
		save(saved);
		const HRESULT hr = m_dev->SetRenderTarget(level, saved.ds);
		Line("drawinfo.rt_screen_filter", "SetRenderTarget(texture, the target's depth surface): " + hrText(hr));
		viewport(0, 0, W, H);
		m_dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		depthScene();
		scene(W, H);
		restore(saved);
		Stage(0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_TFACTOR, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_TFACTOR);
		Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
		m_dev->SetTexture(0, tex);
		QuadRhw(W, H, 0.0f, 0.0f, 1.0f, 1.0f);
		m_dev->SetTexture(0, nullptr);
		Release(level);
		Release(tex);
	});
	m_depth = false;

	// --- texproject / W3DProjectedShadow: a larger A8R8G8B8 target with the automatic depth surface, cleared white,
	// shapes drawn black, then the texture filtered down and multiplied over a textured background
	Case("rt_projected_shadow", W, H, [&]()
	{
		IDirect3DSurface8* level = nullptr;
		IDirect3DTexture8* tex = makeRT(64, 64, D3DFMT_A8R8G8B8, &level);
		if (!tex)
			return;
		showTexture(m_texB, W, H);
		Saved saved;
		save(saved);
		const HRESULT hr = m_dev->SetRenderTarget(level, autoDepth);
		Line("drawinfo.rt_projected_shadow", "SetRenderTarget(64x64 texture, automatic depth): " + hrText(hr));
		if (SUCCEEDED(hr))
		{
			viewport(0, 0, 64, 64);
			m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFFFFFF, 1.0f, 0);
			Stage(0, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_DIFFUSE);
			DrawRects({ { 8, 10, 40, 30, 0.5f, 0.5f, 0xFF000000 }, { 30, 36, 60, 58, 0.5f, 0.5f, 0xFF404040 } });
			restore(saved);
		}
		else
		{
			Release(saved.rt);
			Release(saved.ds);
		}
		Stage(0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE);
		Filter(0, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE);
		RS(D3DRS_ALPHABLENDENABLE, TRUE);
		RS(D3DRS_SRCBLEND, D3DBLEND_ZERO);
		RS(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
		m_dev->SetTexture(0, tex);
		QuadRhw(W, H, 0.0f, 0.0f, 1.0f, 1.0f);
		m_dev->SetTexture(0, nullptr);
		RS(D3DRS_ALPHABLENDENABLE, FALSE);
		Release(level);
		Release(tex);
	});

	m_rtCapture = rtCapture;
	Release(backBuffer);
	Release(autoDepth);
}

} // namespace

DWORD SelfTestCreateGameWaterPS(IDirect3DDevice8* dev, bool river)
{
	ID3DXBuffer* code = nullptr;
	const char* source = river ? RIVER_WATER_PS : TRAPEZOID_WATER_PS;
	if (!dev || FAILED(D3DXAssembleShader(source, (UINT)strlen(source), 0, nullptr, &code, nullptr)) || !code)
		return 0;
	DWORD handle = 0;
	if (FAILED(dev->CreatePixelShader((const DWORD*)code->GetBufferPointer(), &handle)))
		handle = 0;
	code->Release();
	return handle;
}

void RunDrawTests(IDirect3DDevice8* device, bool native, const std::map<std::string, std::string>& reference, bool haveReference, std::vector<DrawTestLine>& out)
{
	DrawTests tests(device, native, reference, haveReference, out);
	tests.Run();
}

} // namespace d3d8on11
