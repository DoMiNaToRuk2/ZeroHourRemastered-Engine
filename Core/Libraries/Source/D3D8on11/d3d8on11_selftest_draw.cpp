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
// D3D8 draws into a lockable render target; d3d11native into the back buffer (render targets are milestone M9) and
// reads it with CopyRects. Every case covers whole pixels, so MSAA on the back buffer does not change the result.

#include "d3d8on11_selftest.h"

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
	void Case(const std::string& name, UINT w, UINT h, const std::function<void()>& setup, const char* knownDifference = nullptr);
	bool Capture(UINT w, UINT h, const std::function<void()>& setup, std::vector<DWORD>& pixels, std::string& error);
	void Compare(const std::string& name, UINT w, UINT h, const std::vector<DWORD>& pixels, const char* knownDifference);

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
	IDirect3DSurface8* oldRT = nullptr;
	IDirect3DSurface8* oldDS = nullptr;
	if (!m_native)
	{
		if (FAILED(m_dev->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, TRUE, &rt)))
		{
			error = "CreateRenderTarget failed";
			return false;
		}
		m_dev->GetRenderTarget(&oldRT);
		if (FAILED(m_dev->GetDepthStencilSurface(&oldDS)))
			oldDS = nullptr;
		m_dev->SetRenderTarget(rt, nullptr);
	}
	const D3DVIEWPORT8 vp = { 0, 0, w, h, 0.0f, 1.0f };
	m_dev->SetViewport(&vp);
	Reset();
	m_dev->Clear(0, nullptr, D3DCLEAR_TARGET, CLEAR_COLOR, 1.0f, 0);
	m_dev->BeginScene();
	setup();
	m_dev->EndScene();
	Reset();

	bool ok = false;
	pixels.assign((size_t)w * h, 0);
	if (!m_native)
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
		&& (knownDifference != MSAA_GRID_NOTE || (maxDiff <= MSAA_GRID_MAX_DIFF && 100.0 * within2 >= MSAA_GRID_MIN_WITHIN2_PCT * count));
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

void DrawTests::Case(const std::string& name, UINT w, UINT h, const std::function<void()>& setup, const char* knownDifference)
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
		m_backBufferMsaa = desc.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES;
		// An X8 back buffer has no alpha to compare
		if (desc.Format != D3DFMT_A8R8G8B8)
			m_compareMask = 0x00FFFFFF;
		Line("drawtest.backbuffer", std::string(desc.Format == D3DFMT_A8R8G8B8 ? "A8R8G8B8" : "no alpha (alpha not compared)")
			+ (m_backBufferMsaa ? ", multisampled (grid cases with interior edges are only compared strictly with AntiAliasing = 0)" : ", single-sampled"));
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

	Line("drawtest.cases", std::to_string(m_cases) + (m_haveReference ? ", " + std::to_string(m_matched) + " match D3D8 within 2, " + std::to_string(m_known)
		+ " known differences, " + std::to_string(m_failed) + " differ" : ""), m_failed != 0);
	Release(m_d3d);
}

} // namespace

void RunDrawTests(IDirect3DDevice8* device, bool native, const std::map<std::string, std::string>& reference, bool haveReference, std::vector<DrawTestLine>& out)
{
	DrawTests tests(device, native, reference, haveReference, out);
	tests.Run();
}

} // namespace d3d8on11
