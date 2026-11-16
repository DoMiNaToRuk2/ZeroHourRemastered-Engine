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
//   - BUMPENVMAP and BUMPENVMAPLUMINANCE, cube textures.
// Lighting is milestone M6 and not covered here.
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
	if (pass)
	{
		++m_matched;
		Line("drawcmp." + name, std::string("match ") + buf);
	}
	else if (knownDifference)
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
		// An X8 back buffer has no alpha to compare
		if (desc.Format != D3DFMT_A8R8G8B8)
			m_compareMask = 0x00FFFFFF;
		Line("drawtest.backbuffer", desc.Format == D3DFMT_A8R8G8B8 ? "A8R8G8B8" : "no alpha (alpha not compared)");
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
