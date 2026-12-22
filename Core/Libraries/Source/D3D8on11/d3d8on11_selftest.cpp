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

// D3D8on11 resource self-test (-d3d8on11SelfTest <report> [-d3d8on11SelfTestRef <dx8 report>]), milestone M3.
//
// Runs on whatever IDirect3DDevice8 the game created, so the same test runs on the real D3D8 runtime
// (default renderer) and on d3d11native:
//   1. every texture format the device supports: a pattern written into every level with full locks and one
//      partial lock, read back through LockRect (CPU copy);
//   2. d3d11native only: every level of the D3D11 copy read back and compared with what the upload path
//      should have produced (format conversion, dirty rectangles, CopyRects, UpdateTexture, cube faces);
//   3. every colour format point-sampled at its texel centres: on D3D8 with a fixed-function XYZRHW quad into a
//      lockable render target, on d3d11native with Texture2D.Load; with a reference report from a D3D8 run the
//      two are compared texel by texel. This is the DXT2 check of docs\DX11_DESIGN.md (W3DNext's black emblem):
//      D3D8 must sample DXT2/DXT4 exactly as stored;
//   4. vertex and index buffers, static and dynamic, with D3DLOCK_DISCARD / NOOVERWRITE / plain locks;
//   5. d3d11native only: the number of D3D11 debug-layer errors and warnings (with -d3d11debug);
//   6. (W1) the extension interface IRemasterD3D11Ext: refused with E_NOINTERFACE on D3D8; on d3d11native the pass state,
//      the cost of the pass markers, the post settings, and D3D8 drawing after a native draw (ext.* lines);
//   7. (W2) the scene depth: two quads at known view-space depths drawn with the back buffer's depth buffer inside
//      World + Opaque, then the linear depth read back (ext.scenedepth*; also at MSAA 4/8 when the back buffer has it).
//   8. (W3) the world target: one frame around a World pass with every kind of back-buffer reader (the heat haze's
//      CopyRects, a capture read, GetFrontBuffer) and a write inside it, drawn into the back buffer, an LDR world target
//      (must be identical), an HDR one (identical except where colours went above 1) and HDR at exposure 0.5 (rt_world.*).
//   9. (W3c, G53) how a blended draw treats MSAA pixels on the 8-bit back buffer, and the HDR world target's copy of that
//      rule (rt_world.blendrule*); the fix-up's average against the hardware resolve, including averages exactly between two
//      FP16 values (rt_world.blendrule.average*).
// The report is a key = value text file; "result = pass" when every check passed.

#include "D3D8on11.h"
#include "d3d8on11_device.h"
#include "d3d8on11_selftest.h"
#include "d3d8on11_trace.h"

#include "selftest_vs.h"
#include "selftest_ps.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <limits>
#include <map>
#include <sstream>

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

// ---------------------------------------------------------------------------------------------------
// Native side (SelfTestAccess)

bool NativeDevice8::ReadStaging(ID3D11Resource* resource, UINT subresource, UINT rowBytes, UINT rows, std::vector<unsigned char>& out, std::string& error)
{
	D3D11_RESOURCE_DIMENSION dim;
	resource->GetType(&dim);
	ID3D11Resource* staging = nullptr;
	if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
	{
		D3D11_TEXTURE2D_DESC td;
		static_cast<ID3D11Texture2D*>(resource)->GetDesc(&td);
		td.Usage = D3D11_USAGE_STAGING;
		td.BindFlags = 0;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		td.MiscFlags = 0;
		td.SampleDesc.Count = 1;
		td.SampleDesc.Quality = 0;
		ID3D11Texture2D* t = nullptr;
		if (FAILED(m_device->CreateTexture2D(&td, nullptr, &t)))
		{
			error = "staging texture creation failed";
			return false;
		}
		staging = t;
		m_context->CopySubresourceRegion(staging, subresource, 0, 0, 0, resource, subresource, nullptr);
	}
	else if (dim == D3D11_RESOURCE_DIMENSION_BUFFER)
	{
		D3D11_BUFFER_DESC bd;
		static_cast<ID3D11Buffer*>(resource)->GetDesc(&bd);
		bd.Usage = D3D11_USAGE_STAGING;
		bd.BindFlags = 0;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		bd.MiscFlags = 0;
		ID3D11Buffer* b = nullptr;
		if (FAILED(m_device->CreateBuffer(&bd, nullptr, &b)))
		{
			error = "staging buffer creation failed";
			return false;
		}
		staging = b;
		m_context->CopyResource(staging, resource);
	}
	else
	{
		error = "unsupported resource type";
		return false;
	}
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(m_context->Map(staging, subresource, D3D11_MAP_READ, 0, &mapped)))
	{
		staging->Release();
		error = "Map of the staging copy failed";
		return false;
	}
	out.resize((size_t)rowBytes * rows);
	for (UINT r = 0; r < rows; ++r)
		memcpy(out.data() + (size_t)r * rowBytes, (const unsigned char*)mapped.pData + (size_t)r * mapped.RowPitch, rowBytes);
	m_context->Unmap(staging, subresource);
	staging->Release();
	return true;
}

bool NativeDevice8::ReadTextureLevel(IDirect3DBaseTexture8* texture, UINT face, UINT level, std::vector<unsigned char>& gpu,
	std::vector<unsigned char>& expected, std::string& error)
{
	GpuTexture* t = GetGpuTexture(texture);
	Surface8* s = t ? t->Surface(face, level) : nullptr;
	if (!s || !s->Bits())
	{
		error = "not a texture level of this device";
		return false;
	}
	ID3D11Texture2D* tex = t->Texture();
	if (!tex)
	{
		error = "no D3D11 copy";
		return false;
	}
	const GpuFormat& g = t->Gpu();
	const UINT w = s->Desc().Width, h = s->Desc().Height;
	UINT rowBytes, rows;
	if (g.bytesPerBlock)
	{
		rowBytes = ((w + 3) / 4) * g.bytesPerBlock;
		rows = (h + 3) / 4;
	}
	else
	{
		rowBytes = w * g.bytesPerPixel;
		rows = h;
	}
	if (!ReadStaging(tex, s->Subresource(), rowBytes, rows, gpu, error))
		return false;

	if (g.conv == GpuConv::Copy)
	{
		expected.resize((size_t)rowBytes * rows);
		for (UINT r = 0; r < rows; ++r)
			memcpy(expected.data() + (size_t)r * rowBytes, s->Bits() + (size_t)r * s->Pitch(), rowBytes);
		return true;
	}
	unsigned pitch = 0;
	const RECT all = { 0, 0, (LONG)w, (LONG)h };
	if (!ConvertRect(t->Format(), g, s->Bits(), s->Pitch(), w, h, all, expected, pitch) || pitch != rowBytes)
	{
		error = "conversion failed";
		return false;
	}
	return true;
}

bool NativeDevice8::SampleTexture(IDirect3DTexture8* texture, std::vector<DWORD>& argb, std::string& error)
{
	GpuTexture* t = GetGpuTexture(texture);
	Surface8* s = t ? t->Surface(0, 0) : nullptr;
	ID3D11Texture2D* src = t ? t->Texture() : nullptr;
	if (!s || !src)
	{
		error = "no D3D11 copy";
		return false;
	}
	const UINT w = s->Desc().Width, h = s->Desc().Height;

	ID3D11ShaderResourceView* srv = nullptr;
	ID3D11Texture2D* rt = nullptr;
	ID3D11RenderTargetView* rtv = nullptr;
	ID3D11VertexShader* vs = nullptr;
	ID3D11PixelShader* ps = nullptr;
	bool ok = false;
	do
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = t->Gpu().dxgi;
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sd.Texture2D.MostDetailedMip = 0;
		sd.Texture2D.MipLevels = 1;
		if (FAILED(m_device->CreateShaderResourceView(src, &sd, &srv)))
		{
			error = "CreateShaderResourceView failed";
			break;
		}
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w;
		td.Height = h;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET;
		if (FAILED(m_device->CreateTexture2D(&td, nullptr, &rt)) || FAILED(m_device->CreateRenderTargetView(rt, nullptr, &rtv)))
		{
			error = "render target creation failed";
			break;
		}
		if (FAILED(m_device->CreateVertexShader(g_selftest_vs, sizeof(g_selftest_vs), nullptr, &vs))
			|| FAILED(m_device->CreatePixelShader(g_selftest_ps, sizeof(g_selftest_ps), nullptr, &ps)))
		{
			error = "shader creation failed";
			break;
		}
		const float clear[4] = { 1.0f, 0.0f, 1.0f, 1.0f };
		m_context->ClearRenderTargetView(rtv, clear);
		m_context->IASetInputLayout(nullptr);
		m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		m_context->VSSetShader(vs, nullptr, 0);
		m_context->GSSetShader(nullptr, nullptr, 0);	// M7: the draw path may have left a geometry shader bound
		m_context->PSSetShader(ps, nullptr, 0);
		m_context->PSSetShaderResources(0, 1, &srv);
		m_context->RSSetState(nullptr);
		const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
		m_context->RSSetViewports(1, &vp);
		m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		m_context->OMSetDepthStencilState(nullptr, 0);
		m_context->OMSetRenderTargets(1, &rtv, nullptr);
		m_context->Draw(3, 0);

		ID3D11ShaderResourceView* nullSrv = nullptr;
		m_context->PSSetShaderResources(0, 1, &nullSrv);
		m_context->VSSetShader(nullptr, nullptr, 0);
		m_context->PSSetShader(nullptr, nullptr, 0);
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
		InvalidateBoundState();	// the draw path rebinds its state on the next draw

		std::vector<unsigned char> bytes;
		if (!ReadStaging(rt, 0, w * 4, h, bytes, error))
			break;
		argb.resize((size_t)w * h);
		memcpy(argb.data(), bytes.data(), bytes.size());
		ok = true;
	} while (false);
	SafeRelease(ps);
	SafeRelease(vs);
	SafeRelease(rtv);
	SafeRelease(rt);
	SafeRelease(srv);
	return ok;
}

bool NativeDevice8::ReadBuffer(IDirect3DResource8* buffer, std::vector<unsigned char>& gpu, std::vector<unsigned char>& cpu, std::string& error)
{
	GpuBuffer* b = nullptr;
	if (buffer && buffer->GetType() == D3DRTYPE_VERTEXBUFFER)
		b = &static_cast<VertexBuffer8*>(static_cast<IDirect3DVertexBuffer8*>(buffer))->Gpu();
	else if (buffer && buffer->GetType() == D3DRTYPE_INDEXBUFFER)
		b = &static_cast<IndexBuffer8*>(static_cast<IDirect3DIndexBuffer8*>(buffer))->Gpu();
	if (!b || !b->Buffer())
	{
		error = "no D3D11 buffer";
		return false;
	}
	cpu = b->Data();
	return ReadStaging(b->Buffer(), 0, (UINT)cpu.size(), 1, gpu, error);
}

int NativeDevice8::TextureCpuState(IDirect3DBaseTexture8* texture, bool makeGpuCopy)
{
	GpuTexture* t = GetGpuTexture(texture);
	if (!t)
		return -1;
	if (makeGpuCopy)
		t->Texture();
	return t->CpuDropped() ? 1 : t->CpuPinned() ? 2 : 0;
}

std::string NativeDevice8::DescribeTexture(IDirect3DBaseTexture8* texture)
{
	GpuTexture* t = GetGpuTexture(texture);
	if (!t)
		return "?";
	static const char* const convNames[] = { "none", "copy", "setalpha1555", "setalpha4444", "toBGRA8", "toSNORM16" };
	char buf[64];
	snprintf(buf, sizeof(buf), "DXGI %d %s", (int)t->Gpu().dxgi, convNames[(int)t->Gpu().conv]);
	return buf;
}

void NativeDevice8::DebugCounts(unsigned long long& errors, unsigned long long& warnings)
{
	DrainDebugMessages();
	errors = m_debugErrors;
	warnings = m_debugWarnings;
}

// ---------------------------------------------------------------------------------------------------
// The test (any IDirect3DDevice8)

namespace
{

struct Report
{
	std::ostringstream text;
	bool pass = true;
	void Line(const std::string& key, const std::string& value) { text << key << " = " << value << "\n"; }
	void Fail(const std::string& key, const std::string& value)
	{
		pass = false;
		Line(key, "FAIL " + value);
	}
};

void FillPattern(unsigned char* p, size_t n, unsigned seed)
{
	unsigned x = seed * 2654435761u + 12345u;
	for (size_t i = 0; i < n; ++i)
	{
		x = x * 1664525u + 1013904223u;
		p[i] = (unsigned char)(x >> 24);
	}
}

std::string Hex(DWORD v)
{
	char buf[12];
	snprintf(buf, sizeof(buf), "%08lX", (unsigned long)v);
	return buf;
}

// Level images exactly as written (tight rows), to compare with what the device gives back.
struct LevelImage
{
	UINT width = 0, height = 0;
	UINT rowBytes = 0, rows = 0;
	std::vector<unsigned char> bytes;
};

LevelImage MakeLevel(D3DFORMAT format, UINT w, UINT h)
{
	LevelImage img;
	img.width = w;
	img.height = h;
	img.rowBytes = RowPitch(format, w);
	img.rows = RowCount(format, h);
	img.bytes.assign((size_t)img.rowBytes * img.rows, 0);
	return img;
}

// Writes the image into a locked rectangle (rows of the image starting at (x, y) in pixels).
void WriteRows(const D3DLOCKED_RECT& lr, D3DFORMAT format, const LevelImage& img, const RECT& r)
{
	FormatInfo info;
	GetFormatInfo(format, info);
	const bool bc = info.bytesPerBlock != 0;
	const UINT row0 = bc ? r.top / 4 : r.top;
	const UINT rows = bc ? (r.bottom - r.top + 3) / 4 : (r.bottom - r.top);
	const UINT x0 = bc ? (r.left / 4) * info.bytesPerBlock : r.left * info.bytesPerPixel;
	const UINT bytes = bc ? ((r.right - r.left + 3) / 4) * info.bytesPerBlock : (r.right - r.left) * info.bytesPerPixel;
	for (UINT y = 0; y < rows; ++y)
		memcpy((unsigned char*)lr.pBits + (size_t)y * lr.Pitch, img.bytes.data() + (size_t)(row0 + y) * img.rowBytes + x0, bytes);
}

bool ReadBack(IDirect3DSurface8* surface, const LevelImage& img, size_t& differing)
{
	D3DLOCKED_RECT lr;
	if (FAILED(surface->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
		return false;
	differing = 0;
	for (UINT y = 0; y < img.rows; ++y)
	{
		const unsigned char* a = (const unsigned char*)lr.pBits + (size_t)y * lr.Pitch;
		const unsigned char* b = img.bytes.data() + (size_t)y * img.rowBytes;
		for (UINT x = 0; x < img.rowBytes; ++x)
			differing += a[x] != b[x];
	}
	surface->UnlockRect();
	return true;
}

bool IsBumpFormat(D3DFORMAT f)
{
	return f == D3DFMT_V8U8 || f == D3DFMT_L6V5U5 || f == D3DFMT_X8L8V8U8 || f == D3DFMT_Q8W8V8U8 || f == D3DFMT_V16U16 || f == D3DFMT_W11V11U10;
}

// D3D8 fixed-function point sampling of level 0: an XYZRHW quad over a lockable render target of the same size.
bool SampleD3D8(IDirect3DDevice8* dev, IDirect3DTexture8* tex, UINT w, UINT h, std::vector<DWORD>& out, std::string& error)
{
	IDirect3DSurface8* rt = nullptr;
	HRESULT hr = dev->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, TRUE, &rt);
	if (FAILED(hr))
	{
		error = "CreateRenderTarget failed";
		return false;
	}
	IDirect3DSurface8* oldRT = nullptr;
	IDirect3DSurface8* oldDS = nullptr;
	dev->GetRenderTarget(&oldRT);
	if (FAILED(dev->GetDepthStencilSurface(&oldDS)))
		oldDS = nullptr;
	dev->SetRenderTarget(rt, nullptr);
	const D3DVIEWPORT8 vp = { 0, 0, w, h, 0.0f, 1.0f };
	dev->SetViewport(&vp);

	const DWORD rs[][2] =
	{
		{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
		{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
		{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID },
		{ D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE },
	};
	for (const auto& s : rs)
		dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
	const DWORD tss[][2] =
	{
		{ D3DTSS_COLOROP, D3DTOP_SELECTARG1 }, { D3DTSS_COLORARG1, D3DTA_TEXTURE }, { D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 },
		{ D3DTSS_ALPHAARG1, D3DTA_TEXTURE }, { D3DTSS_MINFILTER, D3DTEXF_POINT }, { D3DTSS_MAGFILTER, D3DTEXF_POINT },
		{ D3DTSS_MIPFILTER, D3DTEXF_NONE }, { D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP }, { D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP },
		{ D3DTSS_TEXCOORDINDEX, 0 }, { D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE }, { D3DTSS_MAXMIPLEVEL, 0 },
	};
	for (const auto& s : tss)
		dev->SetTextureStageState(0, (D3DTEXTURESTAGESTATETYPE)s[0], s[1]);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetTexture(0, tex);
	for (DWORD s = 1; s < 8; ++s)
		dev->SetTexture(s, nullptr);
	dev->SetPixelShader(0);
	dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);

	struct Vertex { float x, y, z, rhw, u, v; };
	const float fw = (float)w, fh = (float)h;
	const Vertex quad[4] =
	{
		{ -0.5f, -0.5f, 0.5f, 1.0f, 0.0f, 0.0f },
		{ fw - 0.5f, -0.5f, 0.5f, 1.0f, 1.0f, 0.0f },
		{ -0.5f, fh - 0.5f, 0.5f, 1.0f, 0.0f, 1.0f },
		{ fw - 0.5f, fh - 0.5f, 0.5f, 1.0f, 1.0f, 1.0f },
	};
	dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF00FF, 1.0f, 0);
	dev->BeginScene();
	hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
	dev->EndScene();
	dev->SetTexture(0, nullptr);

	bool ok = false;
	D3DLOCKED_RECT lr;
	if (FAILED(hr))
		error = "DrawPrimitiveUP failed";
	else if (FAILED(rt->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
		error = "LockRect of the render target failed";
	else
	{
		out.resize((size_t)w * h);
		for (UINT y = 0; y < h; ++y)
			memcpy(out.data() + (size_t)y * w, (const unsigned char*)lr.pBits + (size_t)y * lr.Pitch, w * 4);
		rt->UnlockRect();
		ok = true;
	}
	dev->SetRenderTarget(oldRT, oldDS);
	SafeRelease(oldRT);
	SafeRelease(oldDS);
	rt->Release();
	return ok;
}

// W1: what a native draw between BeginNativeDraw and EndNativeDraw may leave behind in the context: its own render target,
// viewport, a blend state that writes nothing, front culling with a 1x1 scissor rectangle, a depth test that always fails,
// a texture and a sampler in slot 0, no shaders, no input layout, a point-list topology, no buffers.
bool NativeJunk(IRemasterD3D11Ext* ext, std::string& error)
{
	ID3D11Device* d = ext->GetDevice();
	ID3D11DeviceContext* c = ext->GetContext();
	if (!d || !c)
	{
		error = "GetDevice / GetContext returned null";
		return false;
	}
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = td.Height = 16;
	td.MipLevels = td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	ID3D11Texture2D* target = nullptr;
	ID3D11Texture2D* source = nullptr;
	ID3D11RenderTargetView* rtv = nullptr;
	ID3D11ShaderResourceView* srv = nullptr;
	ID3D11BlendState* bs = nullptr;
	ID3D11RasterizerState* rs = nullptr;
	ID3D11DepthStencilState* ds = nullptr;
	ID3D11SamplerState* ss = nullptr;
	bool ok = SUCCEEDED(d->CreateTexture2D(&td, nullptr, &target)) && SUCCEEDED(d->CreateTexture2D(&td, nullptr, &source))
		&& SUCCEEDED(d->CreateRenderTargetView(target, nullptr, &rtv)) && SUCCEEDED(d->CreateShaderResourceView(source, nullptr, &srv));
	D3D11_BLEND_DESC bd = {};
	bd.RenderTarget[0].BlendEnable = TRUE;
	bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ZERO;
	bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
	bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
	bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
	bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].RenderTargetWriteMask = 0;
	D3D11_RASTERIZER_DESC rd = {};
	rd.FillMode = D3D11_FILL_WIREFRAME;
	rd.CullMode = D3D11_CULL_FRONT;
	rd.ScissorEnable = TRUE;
	rd.DepthClipEnable = TRUE;
	D3D11_DEPTH_STENCIL_DESC dd = {};
	dd.DepthEnable = TRUE;
	dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	dd.DepthFunc = D3D11_COMPARISON_NEVER;
	D3D11_SAMPLER_DESC sd = {};
	sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_MIRROR;
	sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
	sd.MaxLOD = D3D11_FLOAT32_MAX;
	ok = ok && SUCCEEDED(d->CreateBlendState(&bd, &bs)) && SUCCEEDED(d->CreateRasterizerState(&rd, &rs))
		&& SUCCEEDED(d->CreateDepthStencilState(&dd, &ds)) && SUCCEEDED(d->CreateSamplerState(&sd, &ss));
	if (ok)
	{
		const float green[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
		c->ClearRenderTargetView(rtv, green);
		c->OMSetRenderTargets(1, &rtv, nullptr);
		const D3D11_VIEWPORT vp = { 3.0f, 5.0f, 1.0f, 1.0f, 0.25f, 0.5f };
		c->RSSetViewports(1, &vp);
		const D3D11_RECT scissor = { 0, 0, 1, 1 };
		c->RSSetScissorRects(1, &scissor);
		c->RSSetState(rs);
		const float factor[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
		c->OMSetBlendState(bs, factor, 0x1);
		c->OMSetDepthStencilState(ds, 7);
		c->PSSetShaderResources(0, 1, &srv);
		c->PSSetSamplers(0, 1, &ss);
		c->VSSetShader(nullptr, nullptr, 0);
		c->GSSetShader(nullptr, nullptr, 0);
		c->PSSetShader(nullptr, nullptr, 0);
		c->IASetInputLayout(nullptr);
		c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
		ID3D11Buffer* nullBuffer[2] = {};
		const UINT zeros[2] = {};
		c->IASetVertexBuffers(0, 2, nullBuffer, zeros, zeros);
		c->IASetIndexBuffer(nullptr, DXGI_FORMAT_R32_UINT, 0);
		c->VSSetConstantBuffers(0, 2, nullBuffer);
		c->PSSetConstantBuffers(0, 2, nullBuffer);
		c->GSSetConstantBuffers(0, 1, nullBuffer);
	}
	else
	{
		error = "creating the native objects failed";
	}
	SafeRelease(target);
	SafeRelease(source);
	SafeRelease(rtv);
	SafeRelease(srv);
	SafeRelease(bs);
	SafeRelease(rs);
	SafeRelease(ds);
	SafeRelease(ss);
	return ok;
}

// W1: two D3D8 quads into a lockable render target (a blended colour quad, then a textured quad); with ext, a native draw
// that leaves junk in the context (NativeJunk) runs between them inside BeginNativeDraw / EndNativeDraw. The second quad
// must come out the same either way.
bool DrawAroundNativeDraw(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, std::vector<DWORD>& out, std::string& error)
{
	const UINT w = 64, h = 64;
	IDirect3DSurface8* rt = nullptr;
	IDirect3DTexture8* tex = nullptr;
	if (FAILED(dev->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, TRUE, &rt)))
	{
		error = "CreateRenderTarget failed";
		return false;
	}
	if (FAILED(dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex)))
	{
		rt->Release();
		error = "CreateTexture failed";
		return false;
	}
	D3DLOCKED_RECT lr;
	if (SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)))
	{
		for (UINT y = 0; y < 4; ++y)
			for (UINT x = 0; x < 4; ++x)
				((DWORD*)((unsigned char*)lr.pBits + y * lr.Pitch))[x] = ((x + y) & 1) ? 0xFFF0C020 : 0x8020A0F0;
		tex->UnlockRect(0);
	}
	IDirect3DSurface8* oldRT = nullptr;
	IDirect3DSurface8* oldDS = nullptr;
	dev->GetRenderTarget(&oldRT);
	if (FAILED(dev->GetDepthStencilSurface(&oldDS)))
		oldDS = nullptr;
	dev->SetRenderTarget(rt, nullptr);
	const D3DVIEWPORT8 vp = { 0, 0, w, h, 0.0f, 1.0f };
	dev->SetViewport(&vp);
	const DWORD rs[][2] =
	{
		{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, TRUE },
		{ D3DRS_SRCBLEND, D3DBLEND_SRCALPHA }, { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA }, { D3DRS_ALPHATESTENABLE, FALSE },
		{ D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE }, { D3DRS_SPECULARENABLE, FALSE },
		{ D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_SHADEMODE, D3DSHADE_GOURAUD },
		{ D3DRS_CLIPPING, TRUE }, { D3DRS_WRAP0, 0 }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 }, { D3DRS_POINTSPRITEENABLE, FALSE },
	};
	for (const auto& s : rs)
		dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
	const DWORD tss[][2] =
	{
		{ D3DTSS_COLOROP, D3DTOP_MODULATE }, { D3DTSS_COLORARG1, D3DTA_TEXTURE }, { D3DTSS_COLORARG2, D3DTA_DIFFUSE },
		{ D3DTSS_ALPHAOP, D3DTOP_MODULATE }, { D3DTSS_ALPHAARG1, D3DTA_TEXTURE }, { D3DTSS_ALPHAARG2, D3DTA_DIFFUSE },
		{ D3DTSS_MINFILTER, D3DTEXF_POINT }, { D3DTSS_MAGFILTER, D3DTEXF_POINT }, { D3DTSS_MIPFILTER, D3DTEXF_NONE },
		{ D3DTSS_ADDRESSU, D3DTADDRESS_WRAP }, { D3DTSS_ADDRESSV, D3DTADDRESS_WRAP }, { D3DTSS_TEXCOORDINDEX, 0 },
		{ D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE }, { D3DTSS_MAXMIPLEVEL, 0 },
	};
	for (const auto& s : tss)
		dev->SetTextureStageState(0, (D3DTEXTURESTAGESTATETYPE)s[0], s[1]);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	for (DWORD s = 0; s < 8; ++s)
		dev->SetTexture(s, nullptr);
	dev->SetPixelShader(0);
	dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF203040, 1.0f, 0);
	dev->BeginScene();

	// Quad 1: diffuse only (stage 0 without a texture reads white), blended
	struct ColorVertex { float x, y, z, rhw; DWORD c; };
	const ColorVertex quad1[4] =
	{
		{ 4.0f, 4.0f, 0.5f, 1.0f, 0x80FF4000 }, { 44.0f, 4.0f, 0.5f, 1.0f, 0x80FF4000 },
		{ 4.0f, 44.0f, 0.5f, 1.0f, 0x8040FF00 }, { 44.0f, 44.0f, 0.5f, 1.0f, 0x8040FF00 },
	};
	dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
	HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad1, sizeof(ColorVertex));

	bool ok = SUCCEEDED(hr);
	if (ok && ext)
	{
		if (!ext->BeginNativeDraw())
		{
			error = "BeginNativeDraw refused";
			ok = false;
		}
		else
		{
			ok = NativeJunk(ext, error);
			if (ok && ext->BeginNativeDraw())
			{
				error = "a nested BeginNativeDraw was not refused";
				ok = false;
			}
			ext->EndNativeDraw();
		}
	}

	// Quad 2: textured, modulated with the diffuse colour, blended over quad 1
	struct TexVertex { float x, y, z, rhw; DWORD c; float u, v; };
	const TexVertex quad2[4] =
	{
		{ 20.0f, 20.0f, 0.5f, 1.0f, 0xC0FFFFFF, 0.0f, 0.0f }, { 60.0f, 20.0f, 0.5f, 1.0f, 0xC0FFFFFF, 2.0f, 0.0f },
		{ 20.0f, 60.0f, 0.5f, 1.0f, 0xC0A0A0FF, 0.0f, 2.0f }, { 60.0f, 60.0f, 0.5f, 1.0f, 0xC0A0A0FF, 2.0f, 2.0f },
	};
	if (ok)
	{
		dev->SetTexture(0, tex);
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad2, sizeof(TexVertex));
		ok = SUCCEEDED(hr);
		if (!ok)
			error = "DrawPrimitiveUP failed";
	}
	dev->EndScene();
	dev->SetTexture(0, nullptr);
	if (ok)
	{
		if (FAILED(rt->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
		{
			error = "LockRect of the render target failed";
			ok = false;
		}
		else
		{
			out.resize((size_t)w * h);
			for (UINT y = 0; y < h; ++y)
				memcpy(out.data() + (size_t)y * w, (const unsigned char*)lr.pBits + (size_t)y * lr.Pitch, w * 4);
			rt->UnlockRect();
		}
	}
	dev->SetRenderTarget(oldRT, oldDS);
	SafeRelease(oldRT);
	SafeRelease(oldDS);
	tex->Release();
	rt->Release();
	return ok;
}

class SelfTest
{
public:
	SelfTest(IDirect3DDevice8* device, const char* referenceFile)
		: m_dev(device)
	{
		void* p = nullptr;
		if (SUCCEEDED(device->QueryInterface(IID_D3D8on11SelfTestAccess, &p)))
			m_native = static_cast<SelfTestAccess*>(p);
		device->GetDirect3D(&m_d3d);
		D3DDEVICE_CREATION_PARAMETERS cp = {};
		device->GetCreationParameters(&cp);
		m_adapter = cp.AdapterOrdinal;
		m_d3d->GetAdapterDisplayMode(m_adapter, &m_mode);
		if (referenceFile && *referenceFile)
			LoadReference(referenceFile);
	}
	~SelfTest() { SafeRelease(m_d3d); }

	int Run(const char* reportFile);

private:
	bool Supported(D3DFORMAT f, D3DRESOURCETYPE type)
	{
		return SUCCEEDED(m_d3d->CheckDeviceFormat(m_adapter, D3DDEVTYPE_HAL, m_mode.Format, 0, type, f));
	}
	void LoadReference(const char* file);
	/// Patterns depend only on the test name, so a test the device rejects does not shift the others.
	void Seed(const std::string& name)
	{
		m_seed = 2166136261u;
		for (char c : name)
			m_seed = (m_seed ^ (unsigned char)c) * 16777619u;
	}
	void TestTexture(const std::string& name, D3DFORMAT f, UINT w, UINT h, UINT levels, bool partial, bool expectRejected = false);
	void TestCopyRects(const std::string& name, D3DFORMAT f, D3DPOOL pool);
	void TestUpdateTexture(const std::string& name, D3DFORMAT f);
	void TestCube(const std::string& name, D3DFORMAT f);
	void TestBuffer(const std::string& name, bool index, bool dynamic);
	void CheckGpuLevels(const std::string& name, IDirect3DBaseTexture8* tex, UINT faces, UINT levels);
	void Sample(const std::string& name, IDirect3DTexture8* tex, D3DFORMAT f, UINT w, UINT h);
	void TestExtension();	///< W1: IRemasterD3D11Ext (ext.* lines)
	void TestSceneDepth(IRemasterD3D11Ext* ext);	///< W2: RequestSceneDepth / GetSceneDepth (ext.scenedepth* lines)
	void TestWorldTarget(IRemasterD3D11Ext* ext);	///< W3: SetWorldSettings / GetWorldInfo and the back-buffer readers (rt_world.* lines)
	void TestBlendRule(IRemasterD3D11Ext* ext);	///< W3c (G53): the MSAA blend rule of the 8-bit and the HDR target (rt_world.blendrule* lines)
	void TestTextureDrop(IRemasterD3D11Ext* ext);	///< Phase 6 prerequisite 2: DropTextureCpuCopy (ext.texdrop* lines)
	void TestPostAA(IRemasterD3D11Ext* ext);	///< F1: SetPostSettings.postAA / WorldSceneDone (ext.postaa* lines)
	void TestRenderScale(IRemasterD3D11Ext* ext);	///< W4: RemasterWorldSettings.renderScale (ext.renderscale* lines)
	void TestTonemap(IRemasterD3D11Ext* ext);	///< F3 chunk 2: RemasterWorldSettings.tonemap, SetHdrSettings (ext.hdr.settings, ext.tonemap.* lines)
	void TestBloom(IRemasterD3D11Ext* ext);	///< F3 chunk 3: RemasterHdrSettings.bloom (ext.bloom.* lines)
	void TestShadows(IRemasterD3D11Ext* ext);	///< W5/F5 chunk 2: SetShadowSettings / SetShadowFrame (ext.shadow.* lines)
	void TestShadowsChunk4(IRemasterD3D11Ext* ext, const RemasterShadowSettings& on);	///< W5/F5 chunk 4: darkness, length, terrain, caster modes
	void TestWater(IRemasterD3D11Ext* ext);	///< F8: SetWaterSettings / SetWaterFrame / SetWaterDraw (ext.water.settings)
	/// F8 chunk 3b: ext.water.off / ui / depth / shroud / objects (the game's water pixel shader over a sloped ground)
	void TestWaterDraws(IRemasterD3D11Ext* ext, const RemasterWaterSettings& on, const RemasterWaterSettings& offSettings, const RemasterWaterFrame& frame);
	void TestSoftParticles(IRemasterD3D11Ext* ext);	///< F6: SetSoftParticleSettings / SetSoftParticleFrame / SetSoftParticleClass (ext.soft.* lines)
	void TestAo(IRemasterD3D11Ext* ext);	///< F4 chunk 2: SetAoSettings / SetAoFrame (ext.ao.* lines)
	void TestNormalMaps(IRemasterD3D11Ext* ext);	///< F7 chunk 2: SetNormalMapSettings / SetNormalMapFrame (ext.normalmap.* lines)
	void TestNormalMapTerrain(IRemasterD3D11Ext* ext);	///< F7 chunk 3: the terrain's twin (ext.normalmap.terrain)
	void TestTaa(IRemasterD3D11Ext* ext);	///< F9: SetTaaSettings / SetTaaFrame (ext.taa.* lines)
	void TestFx(IRemasterD3D11Ext* ext);	///< fx track: SetFxSettings / SetFxFrame, lit particles (ext.fx.* lines)
	void TestFog(IRemasterD3D11Ext* ext);	///< fog track: SetFogFrame, distance and low height haze (ext.fog.* lines)
	void TestSmallVis(IRemasterD3D11Ext* ext);	///< small visuals track: SetSmallVisSettings (ext.smallvis.settings)

	IDirect3DDevice8* m_dev;
	IDirect3D8* m_d3d = nullptr;
	SelfTestAccess* m_native = nullptr;
	UINT m_adapter = 0;
	D3DDISPLAYMODE m_mode = {};
	Report m_report;
	std::map<std::string, std::string> m_reference;	///< sample.<name> -> value from a D3D8 report
	bool m_haveReference = false;
	unsigned m_seed = 1;
};

void SelfTest::LoadReference(const char* file)
{
	FILE* f = fopen(file, "r");
	if (!f)
	{
		m_report.Fail("reference", std::string("cannot open ") + file);
		return;
	}
	std::string line;
	char buf[4096];
	while (fgets(buf, sizeof(buf), f))
	{
		line += buf;
		if (line.empty() || line.back() != '\n')
			continue;	// long line, keep reading
		line.pop_back();
		const size_t eq = line.find(" = ");
		if ((line.compare(0, 7, "sample.") == 0 || line.compare(0, 5, "draw.") == 0) && eq != std::string::npos)
			m_reference[line.substr(0, eq)] = line.substr(eq + 3);
		if (line == "renderer = d3d8")
			m_haveReference = true;
		line.clear();
	}
	fclose(f);
	if (!m_haveReference)
		m_report.Fail("reference", std::string(file) + " is not a report from the D3D8 renderer");
}

void SelfTest::CheckGpuLevels(const std::string& name, IDirect3DBaseTexture8* tex, UINT faces, UINT levels)
{
	if (!m_native)
		return;
	m_report.Line("test." + name + ".gpuformat", m_native->DescribeTexture(tex));
	for (UINT f = 0; f < faces; ++f)
		for (UINT l = 0; l < levels; ++l)
		{
			std::vector<unsigned char> gpu, expected;
			std::string error;
			if (!m_native->ReadTextureLevel(tex, f, l, gpu, expected, error))
			{
				m_report.Fail("test." + name + ".gpu", "face " + std::to_string(f) + " level " + std::to_string(l) + ": " + error);
				return;
			}
			size_t diff = 0;
			for (size_t i = 0; i < gpu.size() && i < expected.size(); ++i)
				diff += gpu[i] != expected[i];
			if (diff || gpu.size() != expected.size())
			{
				m_report.Fail("test." + name + ".gpu", "face " + std::to_string(f) + " level " + std::to_string(l) + ": " + std::to_string(diff) + " of "
					+ std::to_string(expected.size()) + " bytes differ");
				return;
			}
		}
	m_report.Line("test." + name + ".gpu", "pass (" + std::to_string(faces * levels) + " subresources)");
}

void SelfTest::Sample(const std::string& name, IDirect3DTexture8* tex, D3DFORMAT f, UINT w, UINT h)
{
	if (IsBumpFormat(f))
		return;	// signed formats are not colours; covered by the GPU byte check
	std::vector<DWORD> texels;
	std::string error;
	const bool ok = m_native ? m_native->SampleTexture(tex, texels, error) : SampleD3D8(m_dev, tex, w, h, texels, error);
	if (!ok)
	{
		m_report.Fail("sample." + name, error);
		return;
	}
	std::string value = std::to_string(w) + "x" + std::to_string(h);
	for (DWORD t : texels)
		value += " " + Hex(t);
	m_report.Line("sample." + name, value);

	if (!m_haveReference)
		return;
	auto it = m_reference.find("sample." + name);
	if (it == m_reference.end())
	{
		m_report.Line("compare." + name, "not in the reference");
		return;
	}
	std::istringstream ref(it->second);
	std::string size;
	ref >> size;
	size_t differing = 0, count = 0;
	int maxDiff = 0;
	std::string first;
	for (size_t i = 0; i < texels.size(); ++i)
	{
		std::string hex;
		if (!(ref >> hex))
			break;
		++count;
		const DWORD r = (DWORD)strtoul(hex.c_str(), nullptr, 16);
		if (r == texels[i])
			continue;
		++differing;
		for (int c = 0; c < 4; ++c)
		{
			const int d = abs((int)((r >> (8 * c)) & 0xFF) - (int)((texels[i] >> (8 * c)) & 0xFF));
			maxDiff = d > maxDiff ? d : maxDiff;
		}
		if (first.empty())
			first = "texel " + std::to_string(i) + " D3D8 " + hex + " D3D11 " + Hex(texels[i]);
	}
	if (count != texels.size() || size != std::to_string(w) + "x" + std::to_string(h))
		m_report.Fail("compare." + name, "size differs from the reference");
	else if (differing)
		m_report.Fail("compare." + name, std::to_string(differing) + " of " + std::to_string(count) + " texels differ, max channel diff "
			+ std::to_string(maxDiff) + " (first: " + first + ")");
	else
		m_report.Line("compare." + name, "identical to D3D8 (" + std::to_string(count) + " texels)");
}

void SelfTest::TestTexture(const std::string& name, D3DFORMAT f, UINT w, UINT h, UINT levels, bool partial, bool expectRejected)
{
	Seed(name);
	if (!Supported(f, D3DRTYPE_TEXTURE))
	{
		m_report.Line("test." + name, "skipped (the device does not support it)");
		return;
	}
	IDirect3DTexture8* tex = nullptr;
	const HRESULT hr = m_dev->CreateTexture(w, h, levels, 0, f, D3DPOOL_MANAGED, &tex);
	if (FAILED(hr) || !tex)
	{
		char buf[32];
		snprintf(buf, sizeof(buf), "hr 0x%08lX", (unsigned long)hr);
		if (expectRejected)
			m_report.Line("test." + name + ".create", std::string("rejected as by D3D8, ") + buf);
		else
			m_report.Fail("test." + name + ".create", buf);
		return;
	}
	if (expectRejected)
	{
		m_report.Fail("test." + name + ".create", "accepted, but D3D8 refuses it");
		tex->Release();
		return;
	}
	const UINT count = tex->GetLevelCount();
	std::vector<LevelImage> images;
	for (UINT l = 0; l < count; ++l)
	{
		D3DSURFACE_DESC d;
		tex->GetLevelDesc(l, &d);
		LevelImage img = MakeLevel(f, d.Width, d.Height);
		FillPattern(img.bytes.data(), img.bytes.size(), ++m_seed);
		D3DLOCKED_RECT lr;
		if (FAILED(tex->LockRect(l, &lr, nullptr, 0)))
		{
			m_report.Fail("test." + name + ".lock", "level " + std::to_string(l));
			tex->Release();
			return;
		}
		WriteRows(lr, f, img, RECT{ 0, 0, (LONG)d.Width, (LONG)d.Height });
		tex->UnlockRect(l);
		images.push_back(img);
	}
	if (partial && w >= 16 && h >= 8)
	{
		// A second write into a block-aligned sub-rectangle of level 0 (dirty-rectangle upload).
		const RECT r = { 4, 4, 12, 8 };
		LevelImage& img = images[0];
		LevelImage patch = img;
		FillPattern(patch.bytes.data(), patch.bytes.size(), ++m_seed);
		FormatInfo info;
		GetFormatInfo(f, info);
		const bool bc = info.bytesPerBlock != 0;
		const UINT row0 = bc ? 1 : 4, rows = bc ? 1 : 4;
		const UINT x0 = bc ? info.bytesPerBlock : 4 * info.bytesPerPixel, bytes = bc ? 2 * info.bytesPerBlock : 8 * info.bytesPerPixel;
		for (UINT y = row0; y < row0 + rows; ++y)
			memcpy(img.bytes.data() + (size_t)y * img.rowBytes + x0, patch.bytes.data() + (size_t)y * img.rowBytes + x0, bytes);
		D3DLOCKED_RECT lr;
		if (SUCCEEDED(tex->LockRect(0, &lr, &r, 0)))
		{
			WriteRows(lr, f, img, r);
			tex->UnlockRect(0);
		}
		else
		{
			m_report.Fail("test." + name + ".lockrect", "partial lock failed");
		}
	}

	size_t differing = 0, total = 0;
	bool readOk = true;
	for (UINT l = 0; l < count; ++l)
	{
		IDirect3DSurface8* s = nullptr;
		size_t d = 0;
		if (FAILED(tex->GetSurfaceLevel(l, &s)) || !ReadBack(s, images[l], d))
			readOk = false;
		SafeRelease(s);
		differing += d;
		total += images[l].bytes.size();
	}
	if (!readOk || differing)
		m_report.Fail("test." + name + ".cpu", std::to_string(differing) + " of " + std::to_string(total) + " bytes differ");
	else
		m_report.Line("test." + name + ".cpu", "pass (" + std::to_string(count) + " levels)");

	CheckGpuLevels(name, tex, 1, count);
	Sample(name, tex, f, w, h);
	tex->Release();
}

void SelfTest::TestCopyRects(const std::string& name, D3DFORMAT f, D3DPOOL pool)
{
	Seed(name);
	// The text renderer and the shroud fill textures from image surfaces with CopyRects.
	if (!Supported(f, D3DRTYPE_TEXTURE))
	{
		m_report.Line("test." + name, "skipped (the device does not support it)");
		return;
	}
	const UINT w = 32, h = 16;
	IDirect3DSurface8* image = nullptr;
	IDirect3DTexture8* tex = nullptr;
	IDirect3DSurface8* level = nullptr;
	if (FAILED(m_dev->CreateImageSurface(w, h, f, &image)) || FAILED(m_dev->CreateTexture(w, h, 1, 0, f, pool, &tex))
		|| FAILED(tex->GetSurfaceLevel(0, &level)))
	{
		m_report.Fail("test." + name + ".create", "image surface or texture");
		SafeRelease(level);
		SafeRelease(tex);
		SafeRelease(image);
		return;
	}
	LevelImage img = MakeLevel(f, w, h);
	FillPattern(img.bytes.data(), img.bytes.size(), ++m_seed);
	D3DLOCKED_RECT lr;
	image->LockRect(&lr, nullptr, 0);
	WriteRows(lr, f, img, RECT{ 0, 0, (LONG)w, (LONG)h });
	image->UnlockRect();
	// Whole surface, then a sub-rectangle moved to another place.
	HRESULT hr = m_dev->CopyRects(image, nullptr, 0, level, nullptr);
	const RECT src = { 2, 3, 10, 9 };
	const POINT dst = { 20, 8 };
	if (SUCCEEDED(hr))
		hr = m_dev->CopyRects(image, &src, 1, level, &dst);
	if (FAILED(hr))
		m_report.Fail("test." + name + ".copyrects", "CopyRects failed");
	FormatInfo info;
	GetFormatInfo(f, info);
	LevelImage expected = img;
	for (LONG y = 0; y < src.bottom - src.top; ++y)
		memcpy(expected.bytes.data() + (size_t)(dst.y + y) * expected.rowBytes + dst.x * info.bytesPerPixel,
			img.bytes.data() + (size_t)(src.top + y) * img.rowBytes + src.left * info.bytesPerPixel, (src.right - src.left) * info.bytesPerPixel);
	size_t differing = 0;
	if (pool == D3DPOOL_DEFAULT)
	{
		// D3D8 cannot lock a DEFAULT-pool texture; d3d11native must refuse it the same way.
		D3DLOCKED_RECT probe;
		if (SUCCEEDED(level->LockRect(&probe, nullptr, D3DLOCK_READONLY)))
		{
			level->UnlockRect();
			m_report.Fail("test." + name + ".lock", "LockRect on a DEFAULT-pool texture succeeded (D3D8 refuses it)");
		}
		else
		{
			m_report.Line("test." + name + ".lock", "refused (DEFAULT pool)");
		}
	}
	else if (!ReadBack(level, expected, differing) || differing)
		m_report.Fail("test." + name + ".cpu", std::to_string(differing) + " bytes differ");
	else
		m_report.Line("test." + name + ".cpu", "pass");
	CheckGpuLevels(name, tex, 1, 1);
	Sample(name, tex, f, w, h);
	SafeRelease(level);
	SafeRelease(tex);
	SafeRelease(image);
}

void SelfTest::TestUpdateTexture(const std::string& name, D3DFORMAT f)
{
	Seed(name);
	if (!Supported(f, D3DRTYPE_TEXTURE))
	{
		m_report.Line("test." + name, "skipped (the device does not support it)");
		return;
	}
	const UINT w = 16, h = 16;
	IDirect3DTexture8* sys = nullptr;
	IDirect3DTexture8* tex = nullptr;
	if (FAILED(m_dev->CreateTexture(w, h, 1, 0, f, D3DPOOL_SYSTEMMEM, &sys)) || FAILED(m_dev->CreateTexture(w, h, 1, 0, f, D3DPOOL_DEFAULT, &tex)))
	{
		m_report.Fail("test." + name + ".create", "textures");
		SafeRelease(tex);
		SafeRelease(sys);
		return;
	}
	LevelImage img = MakeLevel(f, w, h);
	FillPattern(img.bytes.data(), img.bytes.size(), ++m_seed);
	D3DLOCKED_RECT lr;
	sys->LockRect(0, &lr, nullptr, 0);
	WriteRows(lr, f, img, RECT{ 0, 0, (LONG)w, (LONG)h });
	sys->UnlockRect(0);
	if (FAILED(m_dev->UpdateTexture(sys, tex)))
		m_report.Fail("test." + name + ".update", "UpdateTexture failed");
	else
		m_report.Line("test." + name + ".update", "pass");
	CheckGpuLevels(name, tex, 1, 1);
	Sample(name, tex, f, w, h);
	SafeRelease(tex);
	SafeRelease(sys);
}

void SelfTest::TestCube(const std::string& name, D3DFORMAT f)
{
	Seed(name);
	if (!Supported(f, D3DRTYPE_CUBETEXTURE))
	{
		m_report.Line("test." + name, "skipped (the device does not support it)");
		return;
	}
	IDirect3DCubeTexture8* cube = nullptr;
	if (FAILED(m_dev->CreateCubeTexture(8, 0, 0, f, D3DPOOL_MANAGED, &cube)) || !cube)
	{
		m_report.Fail("test." + name + ".create", "CreateCubeTexture failed");
		return;
	}
	const UINT levels = cube->GetLevelCount();
	size_t differing = 0;
	for (UINT face = 0; face < 6; ++face)
		for (UINT l = 0; l < levels; ++l)
		{
			D3DSURFACE_DESC d;
			cube->GetLevelDesc(l, &d);
			LevelImage img = MakeLevel(f, d.Width, d.Height);
			FillPattern(img.bytes.data(), img.bytes.size(), ++m_seed);
			D3DLOCKED_RECT lr;
			if (FAILED(cube->LockRect((D3DCUBEMAP_FACES)face, l, &lr, nullptr, 0)))
			{
				m_report.Fail("test." + name + ".lock", "face " + std::to_string(face));
				cube->Release();
				return;
			}
			WriteRows(lr, f, img, RECT{ 0, 0, (LONG)d.Width, (LONG)d.Height });
			cube->UnlockRect((D3DCUBEMAP_FACES)face, l);
			IDirect3DSurface8* s = nullptr;
			size_t dd = 0;
			if (SUCCEEDED(cube->GetCubeMapSurface((D3DCUBEMAP_FACES)face, l, &s)) && ReadBack(s, img, dd))
				differing += dd;
			else
				++differing;
			SafeRelease(s);
		}
	if (differing)
		m_report.Fail("test." + name + ".cpu", std::to_string(differing) + " bytes differ");
	else
		m_report.Line("test." + name + ".cpu", "pass (6 faces x " + std::to_string(levels) + " levels)");
	CheckGpuLevels(name, cube, 6, levels);
	cube->Release();
}

void SelfTest::TestBuffer(const std::string& name, bool index, bool dynamic)
{
	Seed(name);
	const UINT size = 1024;
	const DWORD usage = dynamic ? (D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC) : 0;
	const D3DPOOL pool = dynamic ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
	IDirect3DVertexBuffer8* vb = nullptr;
	IDirect3DIndexBuffer8* ib = nullptr;
	HRESULT hr = index ? m_dev->CreateIndexBuffer(size, usage, D3DFMT_INDEX16, pool, &ib) : m_dev->CreateVertexBuffer(size, usage, 0, pool, &vb);
	if (FAILED(hr))
	{
		m_report.Fail("buffer." + name + ".create", "failed");
		return;
	}
	auto lock = [&](UINT offset, UINT bytes, DWORD flags, BYTE** p) { return index ? ib->Lock(offset, bytes, p, flags) : vb->Lock(offset, bytes, p, flags); };
	auto unlock = [&]() { return index ? ib->Unlock() : vb->Unlock(); };
	std::vector<unsigned char> expected(size, 0);
	auto write = [&](UINT offset, UINT bytes, DWORD flags)
	{
		std::vector<unsigned char> data(bytes);
		FillPattern(data.data(), bytes, ++m_seed);
		BYTE* p = nullptr;
		if (FAILED(lock(offset, bytes, flags, &p)))
			return false;
		memcpy(p, data.data(), bytes);
		memcpy(expected.data() + offset, data.data(), bytes);
		unlock();
		return true;
	};
	IDirect3DResource8* res = index ? static_cast<IDirect3DResource8*>(ib) : static_cast<IDirect3DResource8*>(vb);
	auto checkGpu = [&](UINT bytes, const char* step)
	{
		if (!m_native)
			return;
		std::vector<unsigned char> gpu, cpu;
		std::string error;
		if (!m_native->ReadBuffer(res, gpu, cpu, error))
		{
			m_report.Fail("buffer." + name + ".gpu." + step, error);
			return;
		}
		size_t diff = 0;
		for (UINT i = 0; i < bytes; ++i)
			diff += gpu[i] != expected[i];
		if (diff)
			m_report.Fail("buffer." + name + ".gpu." + step, std::to_string(diff) + " of " + std::to_string(bytes) + " bytes differ");
		else
			m_report.Line("buffer." + name + ".gpu." + step, "pass (" + std::to_string(bytes) + " bytes)");
	};

	bool ok;
	if (dynamic)
	{
		// The pattern of the dynamic vertex/index buffers in dx8vertexbuffer.cpp: DISCARD at 0, then NOOVERWRITE appends.
		ok = write(0, 256, D3DLOCK_DISCARD) && write(256, 256, D3DLOCK_NOOVERWRITE);
		checkGpu(512, "discard+nooverwrite");
		ok = ok && write(512, 100, 0);	// plain lock keeps the contents
		checkGpu(size, "plain");
		ok = ok && write(0, 128, D3DLOCK_DISCARD);
		checkGpu(128, "rediscard");
	}
	else
	{
		ok = write(0, size, 0) && write(256, 128, 0);
		checkGpu(size, "partial");
		// CPU read-back of a static buffer
		BYTE* p = nullptr;
		size_t diff = 0;
		if (SUCCEEDED(lock(0, 0, D3DLOCK_READONLY, &p)))
		{
			for (UINT i = 0; i < size; ++i)
				diff += p[i] != expected[i];
			unlock();
		}
		else
		{
			diff = size;
		}
		if (diff)
			m_report.Fail("buffer." + name + ".cpu", std::to_string(diff) + " bytes differ");
		else
			m_report.Line("buffer." + name + ".cpu", "pass");
	}
	if (!ok)
		m_report.Fail("buffer." + name + ".lock", "a lock failed");
	SafeRelease(vb);
	SafeRelease(ib);
}

void SelfTest::TestExtension()
{
	// W1: the extension interface is there on the native renderer only. On D3D8 (and the proxy, dgVoodoo, a fallback) the
	// QueryInterface must fail cleanly, so every renderer feature turns itself off there.
	void* p = nullptr;
	const HRESULT hr = m_dev->QueryInterface(IID_IRemasterD3D11Ext, &p);
	char buf[256];
	if (FAILED(hr) || !p)
	{
		snprintf(buf, sizeof(buf), "no (QueryInterface hr 0x%08lX, pointer %s)", (unsigned long)hr, p ? "set" : "null");
		if (m_native)
			m_report.Fail("ext.available", buf);
		else if (hr != E_NOINTERFACE || p)
			m_report.Fail("ext.available", std::string(buf) + ", expected E_NOINTERFACE and null");
		else
			m_report.Line("ext.available", buf);
		return;
	}
	if (!m_native)
	{
		m_report.Fail("ext.available", "yes on a device that is not the native renderer");
		return;
	}
	IRemasterD3D11Ext* ext = static_cast<IRemasterD3D11Ext*>(p);
	snprintf(buf, sizeof(buf), "yes, version %u", ext->Version());
	if (ext->Version() != REMASTER_D3D11_EXT_VERSION)
		m_report.Fail("ext.available", buf);
	else
		m_report.Line("ext.available", buf);
	if (!ext->GetDevice() || !ext->GetContext())
		m_report.Fail("ext.device", "GetDevice or GetContext returned null");
	else
		m_report.Line("ext.device", "device and context");

	// Pass markers: the state follows begin / end and the nesting
	RemasterPassState st = {};
	st.size = sizeof(st);
	ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
	ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
	const BOOL got1 = ext->GetPassState(&st);
	const RemasterPassState inside = st;
	ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
	ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
	const BOOL got2 = ext->GetPassState(&st);
	RemasterPassState wrong = {};
	wrong.size = sizeof(wrong) + 4;
	const BOOL gotWrong = ext->GetPassState(&wrong);
	const UINT expectOpen = (1u << REMASTER_PASS_WORLD) | (1u << REMASTER_PASS_OPAQUE);
	snprintf(buf, sizeof(buf), "inside World+Opaque: open 0x%X innermost %d worldOnBackBuffer %d targetIsBackBuffer %d; after: open 0x%X innermost %d; bad size %s",
		inside.openPasses, inside.innermost, (int)inside.worldOnBackBuffer, (int)inside.targetIsBackBuffer, st.openPasses, st.innermost,
		gotWrong ? "accepted" : "refused");
	if (!got1 || !got2 || gotWrong || inside.openPasses != expectOpen || inside.innermost != REMASTER_PASS_OPAQUE || !inside.worldOnBackBuffer
		|| !inside.targetIsBackBuffer || st.openPasses != 0 || st.innermost != -1)
		m_report.Fail("ext.passstate", buf);
	else
		m_report.Line("ext.passstate", buf);

	// The cost of the markers: one frame of the game has six begin / end pairs (World around five passes) = 12 calls.
	m_native->SetPassLogging(false);
	const int frames = 200000;
	LARGE_INTEGER f, t0, t1;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&t0);
	for (int i = 0; i < frames; ++i)
	{
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		for (int pass = REMASTER_PASS_TERRAIN; pass < REMASTER_PASS_COUNT; ++pass)
		{
			ext->MarkPass((RemasterPass)pass, TRUE);
			ext->MarkPass((RemasterPass)pass, FALSE);
		}
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
	}
	QueryPerformanceCounter(&t1);
	m_native->SetPassLogging(true);
	const double ns = 1e9 * (double)(t1.QuadPart - t0.QuadPart) / (double)f.QuadPart;
	const double perCall = ns / (frames * 12.0);
	snprintf(buf, sizeof(buf), "%.1f ns per call, %.3f us per frame of 12 calls (%d frames timed, log off)", perCall, perCall * 12.0 / 1000.0, frames);
	if (perCall * 12.0 / 1000.0 >= 5.0)
		m_report.Fail("ext.markpass_cost", buf);
	else
		m_report.Line("ext.markpass_cost", buf);

	// Post settings: stored, size checked
	RemasterPostSettings ps = {};
	ps.size = sizeof(ps);
	RemasterPostSettings psWrong = {};
	psWrong.size = 8;
	const BOOL psOk = ext->SetPostSettings(&ps);
	const BOOL psBad = ext->SetPostSettings(&psWrong);
	if (!psOk || psBad)
		m_report.Fail("ext.postsettings", psOk ? "a wrong size was accepted" : "refused");
	else
		m_report.Line("ext.postsettings", "stored (a wrong size is refused)");

	// BeginNativeDraw / EndNativeDraw: D3D8 drawing after a native draw that changed every context state is unchanged
	std::vector<DWORD> plain, around;
	std::string error;
	if (!DrawAroundNativeDraw(m_dev, nullptr, plain, error) || !DrawAroundNativeDraw(m_dev, ext, around, error))
	{
		m_report.Fail("ext.nativedraw", error);
		return;
	}
	size_t differing = 0;
	DWORD maxDiff = 0;
	for (size_t i = 0; i < plain.size() && i < around.size(); ++i)
	{
		if (plain[i] != around[i])
		{
			++differing;
			for (int s = 0; s < 32; s += 8)
			{
				const int a = (int)((plain[i] >> s) & 0xFF), b = (int)((around[i] >> s) & 0xFF);
				maxDiff = (DWORD)std::max<int>((int)maxDiff, abs(a - b));
			}
		}
	}
	// The case must draw something: the textured quad covers (50, 50), the colour quad (10, 10), both over the clear colour.
	const bool drew = plain.size() == 64 * 64 && plain[50 * 64 + 50] != 0xFF203040 && plain[10 * 64 + 10] != 0xFF203040
		&& plain[30 * 64 + 30] != plain[50 * 64 + 50];
	snprintf(buf, sizeof(buf), "%s (%u pixels, %u differ, max %lu; colour quad %08lX, textured quad %08lX, overlap %08lX)",
		differing == 0 && drew ? "identical" : "DIFFERENT", (unsigned)plain.size(), (unsigned)differing, (unsigned long)maxDiff,
		plain.empty() ? 0ul : (unsigned long)plain[10 * 64 + 10], plain.empty() ? 0ul : (unsigned long)plain[50 * 64 + 50],
		plain.empty() ? 0ul : (unsigned long)plain[30 * 64 + 30]);
	if (differing || !drew || plain.size() != around.size())
		m_report.Fail("ext.nativedraw_restore", buf);
	else
		m_report.Line("ext.nativedraw_restore", buf);

	TestSceneDepth(ext);
	TestWorldTarget(ext);
	TestBlendRule(ext);
	TestTextureDrop(ext);
	TestPostAA(ext);
	TestRenderScale(ext);
	if (ext->Version() >= 9)
		TestTonemap(ext);
	if (ext->Version() >= 10)
		TestBloom(ext);
	if (ext->Version() >= 13)
		TestShadows(ext);
	if (ext->Version() >= 16)
		TestSoftParticles(ext);
	if (ext->Version() >= 17)
		TestAo(ext);
	if (ext->Version() >= 18)
		TestNormalMaps(ext);
	if (ext->Version() >= 19)
		TestWater(ext);
	if (ext->Version() >= 20)
		TestTaa(ext);
	if (ext->Version() >= 22)
		TestFx(ext);
	if (ext->Version() >= 23)
		TestFog(ext);
	if (ext->Version() >= 26)
		TestSmallVis(ext);
}

// W2: draws one frame's World + Opaque into the back buffer and its automatic depth buffer: quad A at view-space depth zA
// over the left half of the screen, quad B at zB over x 50..75% and y 25..75%, nothing on the right quarter. Projection:
// perspective, near 10, far 1000, 90 degrees, so x and y in view space at depth z map to x/z and y/z in NDC.
static bool DrawDepthScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, float zA, float zB, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
	{
		SafeRelease(bb);
		SafeRelease(ds);
		error = "no back buffer or automatic depth buffer";
		return false;
	}
	D3DSURFACE_DESC bd;
	bb->GetDesc(&bd);
	dev->SetRenderTarget(bb, ds);
	const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
	dev->SetViewport(&vp);
	D3DMATRIX identity = {};
	identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
	const float zn = 10.0f, zf = 1000.0f;
	D3DMATRIX proj = {};
	proj._11 = 1.0f;
	proj._22 = 1.0f;
	proj._33 = zf / (zf - zn);
	proj._34 = 1.0f;
	proj._43 = -zn * zf / (zf - zn);
	dev->SetTransform(D3DTS_WORLD, &identity);
	dev->SetTransform(D3DTS_VIEW, &identity);
	dev->SetTransform(D3DTS_PROJECTION, &proj);
	const DWORD rs[][2] =
	{
		{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
		{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
		{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
		{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE },
	};
	for (const auto& s : rs)
		dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
	dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	dev->SetTexture(0, nullptr);
	dev->SetPixelShader(0);
	dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
	dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
	struct V { float x, y, z; DWORD c; };
	const V a[4] = { { -zA, -zA, zA, 0xFFFF0000 }, { 0.0f, -zA, zA, 0xFFFF0000 }, { -zA, zA, zA, 0xFFFF0000 }, { 0.0f, zA, zA, 0xFFFF0000 } };
	const float h = 0.5f * zB;
	const V b[4] = { { 0.0f, -h, zB, 0xFF00FF00 }, { h, -h, zB, 0xFF00FF00 }, { 0.0f, h, zB, 0xFF00FF00 }, { h, h, zB, 0xFF00FF00 } };
	dev->BeginScene();
	ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
	ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
	const HRESULT hr1 = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, a, sizeof(V));
	const HRESULT hr2 = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, b, sizeof(V));
	ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
	ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
	dev->EndScene();
	dev->SetTransform(D3DTS_PROJECTION, &identity);
	SafeRelease(bb);
	SafeRelease(ds);
	if (FAILED(hr1) || FAILED(hr2))
	{
		error = "DrawPrimitiveUP failed";
		return false;
	}
	return true;
}

// Phase 6 prerequisite 2: a texture the game can reload gives up its CPU copy once its D3D11 copy exists; a later lock or
// CopyRects reads the D3D11 copy back, byte for byte, and the texture keeps its copy from then on. Textures whose CPU copy
// must stay (a converted format, a dynamic or default-pool texture, a cube texture) are refused.
void SelfTest::TestTextureDrop(IRemasterD3D11Ext* ext)
{
	struct Case
	{
		const char* name;
		D3DFORMAT format;
		UINT width, height, levels;
	};
	const Case cases[] = { { "dxt1", D3DFMT_DXT1, 64, 32, 0 }, { "dxt5", D3DFMT_DXT5, 16, 16, 3 }, { "argb", D3DFMT_A8R8G8B8, 32, 16, 0 },
		{ "r5g6b5", D3DFMT_R5G6B5, 8, 8, 2 } };
	char buf[512];
	for (const Case& c : cases)
	{
		const std::string key = std::string("ext.texdrop.") + c.name;
		IDirect3DTexture8* tex = nullptr;
		if (FAILED(m_dev->CreateTexture(c.width, c.height, c.levels, 0, c.format, D3DPOOL_MANAGED, &tex)) || !tex)
		{
			m_report.Fail(key, "CreateTexture failed");
			continue;
		}
		// Every level gets its own byte pattern; the copies are kept to compare the read-back with.
		const UINT levels = tex->GetLevelCount();
		std::vector<std::vector<unsigned char>> orig(levels);
		std::vector<UINT> pitches(levels), rows(levels);
		bool ok = true;
		for (UINT l = 0; l < levels && ok; ++l)
		{
			D3DSURFACE_DESC d;
			tex->GetLevelDesc(l, &d);
			D3DLOCKED_RECT lr;
			if (FAILED(tex->LockRect(l, &lr, nullptr, 0)))
			{
				ok = false;
				break;
			}
			pitches[l] = (UINT)lr.Pitch;
			rows[l] = RowCount(c.format, d.Height);
			orig[l].resize((size_t)pitches[l] * rows[l]);
			for (size_t i = 0; i < orig[l].size(); ++i)
				orig[l][i] = (unsigned char)((i * 131 + l * 29 + 7) ^ (i >> 5));
			memcpy(lr.pBits, orig[l].data(), orig[l].size());
			tex->UnlockRect(l);
		}
		const BOOL accepted = ok ? ext->DropTextureCpuCopy(tex) : FALSE;
		const int before = m_native->TextureCpuState(tex, false);	// the call made the D3D11 copy and dropped the CPU copy
		const int after = m_native->TextureCpuState(tex, true);	// still dropped when the D3D11 copy is used
		// The D3D11 copy still holds the texels (sampled on the GPU against the original bytes is the upload test's job;
		// here a read-back through a lock must give the original bytes of every level).
		bool same = true;
		for (UINT l = 0; l < levels && ok; ++l)
		{
			D3DLOCKED_RECT lr;
			if (FAILED(tex->LockRect(l, &lr, nullptr, D3DLOCK_READONLY)))
			{
				ok = false;
				break;
			}
			if ((UINT)lr.Pitch != pitches[l] || memcmp(lr.pBits, orig[l].data(), orig[l].size()) != 0)
				same = false;
			tex->UnlockRect(l);
		}
		const int kept = m_native->TextureCpuState(tex, true);	// read back: keeps the copy, even with the D3D11 copy there
		// The upload path still works on the read-back copy: the D3D11 copy equals the CPU copy level by level.
		bool gpuSame = true;
		std::string error;
		for (UINT l = 0; l < levels && ok; ++l)
		{
			std::vector<unsigned char> gpu, expected;
			if (!m_native->ReadTextureLevel(tex, 0, l, gpu, expected, error) || gpu != expected)
				gpuSame = false;
		}
		snprintf(buf, sizeof(buf), "%s %ux%u, %u levels: accepted %d, state after the call %d (1 dropped), after a use %d (1 dropped), "
			"locked again %d (2 read back and kept); read-back %s; D3D11 copy %s",
			FormatName(c.format), c.width, c.height, levels, (int)accepted, before, after, kept, same ? "identical to the bytes written" : "DIFFERS",
			gpuSame ? "equal to the CPU copy" : ("DIFFERS: " + error).c_str());
		if (!ok || !accepted || before != 1 || after != 1 || kept != 2 || !same || !gpuSame)
			m_report.Fail(key, buf);
		else
			m_report.Line(key, buf);
		tex->Release();
	}

	// CopyRects from a dropped texture into a system-memory surface reads the D3D11 copy back too
	{
		IDirect3DTexture8* tex = nullptr;
		IDirect3DSurface8* level = nullptr;
		IDirect3DSurface8* sys = nullptr;
		bool ok = SUCCEEDED(m_dev->CreateTexture(16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex))
			&& SUCCEEDED(m_dev->CreateImageSurface(16, 16, D3DFMT_A8R8G8B8, &sys));
		std::vector<unsigned char> orig(16 * 16 * 4);
		for (size_t i = 0; i < orig.size(); ++i)
			orig[i] = (unsigned char)(i * 7 + 3);
		D3DLOCKED_RECT lr;
		if (ok && SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)))
		{
			for (int r = 0; r < 16; ++r)
				memcpy((unsigned char*)lr.pBits + r * lr.Pitch, orig.data() + r * 64, 64);
			tex->UnlockRect(0);
		}
		else
			ok = false;
		const BOOL accepted = ok ? ext->DropTextureCpuCopy(tex) : FALSE;
		const int after = ok ? m_native->TextureCpuState(tex, true) : -1;
		bool same = false;
		if (ok && SUCCEEDED(tex->GetSurfaceLevel(0, &level)) && SUCCEEDED(m_dev->CopyRects(level, nullptr, 0, sys, nullptr))
			&& SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
		{
			same = true;
			for (int r = 0; r < 16; ++r)
				if (memcmp((unsigned char*)lr.pBits + r * lr.Pitch, orig.data() + r * 64, 64) != 0)
					same = false;
			sys->UnlockRect();
		}
		const int kept = ok ? m_native->TextureCpuState(tex, false) : -1;
		snprintf(buf, sizeof(buf), "accepted %d, then %d (1 dropped), CopyRects to a system-memory surface %s, then %d (2 kept)",
			(int)accepted, after, same ? "identical to the bytes written" : "DIFFERS or failed", kept);
		if (!ok || !accepted || after != 1 || !same || kept != 2)
			m_report.Fail("ext.texdrop.copyrects", buf);
		else
			m_report.Line("ext.texdrop.copyrects", buf);
		SafeRelease(level);
		SafeRelease(sys);
		SafeRelease(tex);
	}

	// Refused: a converted format (A8L8), a dynamic default-pool texture, a cube texture; they keep their CPU copy.
	{
		IDirect3DTexture8* conv = nullptr;
		IDirect3DTexture8* dyn = nullptr;
		IDirect3DCubeTexture8* cube = nullptr;
		const bool made = SUCCEEDED(m_dev->CreateTexture(16, 16, 1, 0, D3DFMT_A8L8, D3DPOOL_MANAGED, &conv))
			&& SUCCEEDED(m_dev->CreateTexture(16, 16, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dyn))
			&& SUCCEEDED(m_dev->CreateCubeTexture(16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube));
		const BOOL a = made ? ext->DropTextureCpuCopy(conv) : TRUE;
		const BOOL b = made ? ext->DropTextureCpuCopy(dyn) : TRUE;
		const BOOL d = made ? ext->DropTextureCpuCopy(cube) : TRUE;
		const BOOL n = ext->DropTextureCpuCopy(nullptr);
		const int sa = made ? m_native->TextureCpuState(conv, true) : -1;
		const int sb = made ? m_native->TextureCpuState(dyn, true) : -1;
		const int sd = made ? m_native->TextureCpuState(cube, true) : -1;
		snprintf(buf, sizeof(buf), "A8L8 %s (state %d), dynamic default pool %s (%d), cube %s (%d), null %s",
			a ? "accepted" : "refused", sa, b ? "accepted" : "refused", sb, d ? "accepted" : "refused", sd, n ? "accepted" : "refused");
		if (!made || a || b || d || n || sa != 0 || sb != 0 || sd != 0)
			m_report.Fail("ext.texdrop.refused", buf);
		else
			m_report.Line("ext.texdrop.refused", buf);
		SafeRelease(conv);
		SafeRelease(dyn);
		SafeRelease(cube);
	}
}

void SelfTest::TestSceneDepth(IRemasterD3D11Ext* ext)
{
	char buf[512];
	// Without a request nothing is made.
	RemasterSceneDepth sd = {};
	sd.size = sizeof(sd);
	std::string error;
	if (!DrawDepthScene(m_dev, ext, 100.0f, 400.0f, error))
	{
		m_report.Fail("ext.scenedepth", error);
		return;
	}
	const BOOL got0 = ext->GetSceneDepth(&sd);
	if (!got0 || sd.valid || sd.linearDepth)
	{
		snprintf(buf, sizeof(buf), "without a request: GetSceneDepth %d, valid %d, linearDepth %s (expected nothing)", (int)got0, (int)sd.valid,
			sd.linearDepth ? "set" : "null");
		m_report.Fail("ext.scenedepth_off", buf);
	}
	else
	{
		m_report.Line("ext.scenedepth_off", "without a request nothing is made (valid 0, no views)");
	}

	// Requested: the linear depth of the two quads and of the empty quarter.
	ext->RequestSceneDepth(TRUE);
	const bool drew = DrawDepthScene(m_dev, ext, 100.0f, 400.0f, error);
	RemasterSceneDepth wrong = {};
	wrong.size = sizeof(wrong) - 4;
	const BOOL gotWrong = ext->GetSceneDepth(&wrong);
	const BOOL got1 = ext->GetSceneDepth(&sd);
	std::vector<float> lin;
	UINT w = 0, h = 0;
	if (!drew || !got1 || !m_native->ReadSceneDepth(lin, w, h, error))
	{
		ext->RequestSceneDepth(FALSE);
		m_report.Fail("ext.scenedepth", drew && got1 ? error : (drew ? "GetSceneDepth refused" : error));
		return;
	}
	auto at = [&](float fx, float fy) { return lin[(size_t)(fy * h) * w + (size_t)(fx * w)]; };
	const float a = at(0.25f, 0.5f), b = at(0.625f, 0.5f), far1 = at(0.875f, 0.5f), far2 = at(0.625f, 0.1f);
	// The quads' interiors, over a grid: the largest error against the exact depth.
	float maxErrA = 0.0f, maxErrB = 0.0f;
	for (int j = 1; j < 8; ++j)
		for (int i = 1; i < 8; ++i)
		{
			maxErrA = (std::max)(maxErrA, fabsf(at(0.02f + 0.46f * i / 8.0f, 0.02f + 0.96f * j / 8.0f) - 100.0f));
			maxErrB = (std::max)(maxErrB, fabsf(at(0.51f + 0.23f * i / 8.0f, 0.26f + 0.48f * j / 8.0f) - 400.0f));
		}
	const bool ok = sd.valid && sd.linearDepth && sd.rawDepth && sd.width == w && sd.height == h && !gotWrong
		&& fabsf(sd.nearZ - 10.0f) < 0.01f && fabsf(sd.farZ - 1000.0f) < 0.5f
		&& maxErrA < 0.05f && maxErrB < 0.2f && fabsf(far1 - 1000.0f) < 0.5f && fabsf(far2 - 1000.0f) < 0.5f;
	snprintf(buf, sizeof(buf), "%s (%ux%u, %u sample(s); A %.4f (100), B %.4f (400), empty %.2f / %.2f (1000); max error A %.4f, B %.4f; "
		"near %.4f far %.2f; valid %d, raw view %s, bad size %s)",
		ok ? "pass" : "FAIL", w, h, sd.samples, a, b, far1, far2, maxErrA, maxErrB, sd.nearZ, sd.farZ, (int)sd.valid,
		sd.rawDepth ? "yes" : "no", gotWrong ? "accepted" : "refused");
	if (ok)
		m_report.Line("ext.scenedepth", buf);
	else
		m_report.Fail("ext.scenedepth", buf);

	// Released: another scene changes nothing any more (the last linear depth stays as it was).
	ext->RequestSceneDepth(FALSE);
	if (!DrawDepthScene(m_dev, ext, 200.0f, 300.0f, error))
	{
		m_report.Fail("ext.scenedepth_release", error);
		return;
	}
	std::vector<float> lin2;
	if (!m_native->ReadSceneDepth(lin2, w, h, error))
	{
		m_report.Fail("ext.scenedepth_release", error);
		return;
	}
	const bool same = lin2 == lin;
	snprintf(buf, sizeof(buf), "%s after the request was released (a scene at 200/300 left the linear depth at %.4f / %.4f)",
		same ? "nothing made" : "MADE", lin2[(size_t)(h / 2) * w + w / 4], lin2[(size_t)(h / 2) * w + (w * 5) / 8]);
	if (same)
		m_report.Line("ext.scenedepth_release", buf);
	else
		m_report.Fail("ext.scenedepth_release", buf);

	// SetDebugView refuses unknown values and accepts off.
	const BOOL dvBad = ext->SetDebugView(99);
	const BOOL dvOff = ext->SetDebugView(REMASTER_DEBUG_VIEW_OFF);
	if (dvBad || !dvOff)
		m_report.Fail("ext.debugview", "SetDebugView accepted an unknown view or refused off");
	else
		m_report.Line("ext.debugview", "unknown view refused, off accepted");
}


// W3: one frame drawn around a World pass with the world target in the given settings, with every kind of back-buffer
// reader and a writer inside it. Region of the back buffer used: x 0..127, y 0..63.
//   before World: clear 0xFF203040, quad P 0xFF806040 at (2,2)-(30,30) (must stay under the world)
//   inside World: a Clear of (40,2)-(60,20) 0xFF10C0E0; quad A 0xFFE08020 at (4,34)-(28,60); two additive quads 0xFFC0C0C0
//     at (34,34)-(62,62) (1.506 in a float target, 1.0 in an 8-bit one), then black at 50% alpha over its left half
//     (34,34)-(48,62); the heat haze's read (CopyRects of (0,0)-(64,64) into a render-target texture), that texture drawn
//     at (64,0)-(128,64); a capture read (CopyRects of (0,0)-(128,64) into an image surface); a write (CopyRects of a
//     16x16 image surface into the back buffer at (8,8); refused into a multisampled back buffer, as before W3); a
//     GetFrontBuffer (the first one of the process reads the scene through the conversion)
//   after World: the back buffer read again, Present, GetFrontBuffer (the presented frame).
struct WorldSceneResult
{
	std::vector<DWORD> haze;	///< the heat haze's copy (64 x 64)
	std::vector<DWORD> capture;	///< the capture read inside World (128 x 64)
	std::vector<DWORD> final;	///< the back buffer after World (128 x 64)
	std::vector<DWORD> front;	///< GetFrontBuffer after the Present (the whole adapter)
	RemasterWorldInfo inside = {};	///< GetWorldInfo inside World
	RemasterWorldInfo after = {};	///< and after it
};

static bool ReadImage(IDirect3DSurface8* s, UINT w, UINT h, std::vector<DWORD>& out)
{
	D3DLOCKED_RECT lr;
	if (FAILED(s->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
		return false;
	out.resize((size_t)w * h);
	for (UINT y = 0; y < h; ++y)
		memcpy(out.data() + (size_t)y * w, (const unsigned char*)lr.pBits + (size_t)y * lr.Pitch, w * 4);
	s->UnlockRect();
	return true;
}

static bool DrawWorldScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, const RemasterWorldSettings& settings, UINT screenW, UINT screenH,
	WorldSceneResult& r, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DTexture8* hazeTex = nullptr;
	IDirect3DSurface8* hazeLevel = nullptr;
	IDirect3DSurface8* hazeImage = nullptr;
	IDirect3DSurface8* capture = nullptr;
	IDirect3DSurface8* finalImage = nullptr;
	IDirect3DSurface8* pattern = nullptr;
	IDirect3DSurface8* front = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			error = "GetBackBuffer failed";
			break;
		}
		if (FAILED(dev->GetDepthStencilSurface(&ds)))
			ds = nullptr;
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (bd.Width < 128 || bd.Height < 64)
		{
			error = "the back buffer is smaller than 128 x 64";
			break;
		}
		if (FAILED(dev->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &hazeTex)) || FAILED(hazeTex->GetSurfaceLevel(0, &hazeLevel))
			|| FAILED(dev->CreateImageSurface(64, 64, bd.Format, &hazeImage)) || FAILED(dev->CreateImageSurface(128, 64, bd.Format, &capture))
			|| FAILED(dev->CreateImageSurface(128, 64, bd.Format, &finalImage)) || FAILED(dev->CreateImageSurface(16, 16, bd.Format, &pattern))
			|| FAILED(dev->CreateImageSurface(screenW, screenH, D3DFMT_A8R8G8B8, &front)))
		{
			error = "creating the surfaces failed";
			break;
		}
		D3DLOCKED_RECT lr;
		if (SUCCEEDED(pattern->LockRect(&lr, nullptr, 0)))
		{
			for (UINT y = 0; y < 16; ++y)
				for (UINT x = 0; x < 16; ++x)
					((DWORD*)((unsigned char*)lr.pBits + y * lr.Pitch))[x] = ((x ^ y) & 4) ? 0xFF30F070 : 0xFFF03070;
			pattern->UnlockRect();
		}
		if (!ext->SetWorldSettings(&settings))
		{
			error = "SetWorldSettings refused";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
			{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID },
			{ D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE }, { D3DRS_WRAP0, 0 }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 },
			{ D3DRS_POINTSPRITEENABLE, FALSE },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		auto colourStage = [&]()
		{
			dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			dev->SetTexture(0, nullptr);
			dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
		};
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetPixelShader(0);
		struct CV { float x, y, z, rhw; DWORD c; };
		auto quad = [&](float x0, float y0, float x1, float y1, DWORD c)
		{
			const CV v[4] = { { x0 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, c }, { x1 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, c },
				{ x0 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, c }, { x1 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, c } };
			return SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(CV)));
		};
		colourStage();
		bool drew = true;
		dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF203040, 1.0f, 0);
		dev->BeginScene();
		drew &= quad(2, 2, 30, 30, 0xFF806040);

		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		r.inside.size = sizeof(r.inside);
		ext->GetWorldInfo(&r.inside);
		const D3DRECT cr = { 40, 2, 60, 20 };
		dev->Clear(1, &cr, D3DCLEAR_TARGET, 0xFF10C0E0, 1.0f, 0);
		drew &= quad(4, 34, 28, 60, 0xFFE08020);
		{
			// A bright triangle with a steep slanted edge over the clear colour (x 31..39, y 2..30): with MSAA its edge pixels
			// are partly covered, so they show how the samples reach the back buffer (RemasterWorldResolve).
			const CV t[3] = { { 30.5f, 1.5f, 0.5f, 1.0f, 0xFFF0F0F0 }, { 38.5f, 1.5f, 0.5f, 1.0f, 0xFFF0F0F0 }, { 30.5f, 29.5f, 0.5f, 1.0f, 0xFFF0F0F0 } };
			drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, t, sizeof(CV)));
		}
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
		drew &= quad(34, 34, 62, 62, 0xFFC0C0C0);
		drew &= quad(34, 34, 62, 62, 0xFFC0C0C0);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		drew &= quad(34, 34, 48, 62, 0x80000000);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		// The heat haze: the back buffer into a texture, which is then drawn into the world
		const RECT hr = { 0, 0, 64, 64 };
		const POINT p0 = { 0, 0 };
		const bool hazeRead = SUCCEEDED(dev->CopyRects(bb, &hr, 1, hazeLevel, &p0));
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
		dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
		dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
		dev->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
		dev->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		dev->SetTexture(0, hazeTex);
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		struct TV { float x, y, z, rhw; DWORD c; float u, v; };
		const TV tq[4] = { { 63.5f, -0.5f, 0.5f, 1.0f, 0xFFFFFFFF, 0.0f, 0.0f }, { 127.5f, -0.5f, 0.5f, 1.0f, 0xFFFFFFFF, 1.0f, 0.0f },
			{ 63.5f, 63.5f, 0.5f, 1.0f, 0xFFFFFFFF, 0.0f, 1.0f }, { 127.5f, 63.5f, 0.5f, 1.0f, 0xFFFFFFFF, 1.0f, 1.0f } };
		drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tq, sizeof(TV)));
		dev->SetTexture(0, nullptr);
		colourStage();
		// A capture read, a write, and GetFrontBuffer
		const RECT cap = { 0, 0, 128, 64 };
		const bool captureRead = SUCCEEDED(dev->CopyRects(bb, &cap, 1, capture, &p0));
		const RECT pr = { 0, 0, 16, 16 };
		const POINT pp = { 8, 8 };
		dev->CopyRects(pattern, &pr, 1, bb, &pp);
		dev->GetFrontBuffer(front);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		r.after.size = sizeof(r.after);
		ext->GetWorldInfo(&r.after);

		const bool finalRead = SUCCEEDED(dev->CopyRects(bb, &cap, 1, finalImage, &p0));
		const bool hazeCopy = SUCCEEDED(dev->CopyRects(hazeLevel, nullptr, 0, hazeImage, nullptr));
		dev->Present(nullptr, nullptr, nullptr, nullptr);
		const bool frontRead = SUCCEEDED(dev->GetFrontBuffer(front));
		if (!drew || !hazeRead || !captureRead || !finalRead || !hazeCopy || !frontRead)
		{
			error = !drew ? "a draw failed" : !hazeRead ? "the heat-haze CopyRects failed" : !captureRead ? "the capture CopyRects failed"
				: !finalRead ? "the final CopyRects failed" : !hazeCopy ? "reading the heat-haze texture failed" : "GetFrontBuffer failed";
			break;
		}
		ok = ReadImage(hazeImage, 64, 64, r.haze) && ReadImage(capture, 128, 64, r.capture) && ReadImage(finalImage, 128, 64, r.final)
			&& ReadImage(front, screenW, screenH, r.front);
		if (!ok)
			error = "LockRect of an image surface failed";
	} while (false);
	RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
	ext->SetWorldSettings(&off);
	SafeRelease(front);
	SafeRelease(pattern);
	SafeRelease(finalImage);
	SafeRelease(capture);
	SafeRelease(hazeImage);
	SafeRelease(hazeLevel);
	SafeRelease(hazeTex);
	SafeRelease(ds);
	SafeRelease(bb);
	return ok;
}

/// Pixels of a and b (w wide) that differ by more than tolerance outside the rectangles in skip, and the largest channel
/// difference (of all pixels outside skip).
static size_t CountDiff(const std::vector<DWORD>& a, const std::vector<DWORD>& b, UINT w, const std::vector<RECT>& skip, DWORD& maxDiff, int tolerance = 0)
{
	maxDiff = 0;
	if (a.size() != b.size())
		return a.size() + b.size();
	size_t n = 0;
	for (size_t i = 0; i < a.size(); ++i)
	{
		const LONG x = (LONG)(i % w), y = (LONG)(i / w);
		bool skipped = false;
		for (const RECT& r : skip)
			skipped = skipped || (x >= r.left && x < r.right && y >= r.top && y < r.bottom);
		if (skipped || a[i] == b[i])
			continue;
		int worst = 0;
		for (int s = 0; s < 32; s += 8)
			worst = std::max<int>(worst, abs((int)((a[i] >> s) & 0xFF) - (int)((b[i] >> s) & 0xFF)));
		maxDiff = (DWORD)std::max<int>((int)maxDiff, worst);
		if (worst > tolerance)
			++n;
	}
	return n;
}

static bool NearRgb(DWORD c, DWORD e, int tolerance)
{
	for (int s = 0; s < 24; s += 8)
		if (abs((int)((c >> s) & 0xFF) - (int)((e >> s) & 0xFF)) > tolerance)
			return false;
	return true;
}

void SelfTest::TestWorldTarget(IRemasterD3D11Ext* ext)
{
	char buf[768];
	RemasterWorldSettings s = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
	// The settings and the info are size-checked; unknown targets and exposures out of range are refused.
	RemasterWorldSettings bad = s;
	bad.size = 8;
	const BOOL badSize = ext->SetWorldSettings(&bad);
	bad = s;
	bad.target = REMASTER_WORLD_TARGET_COUNT;
	const BOOL badTarget = ext->SetWorldSettings(&bad);
	bad = s;
	bad.exposure = 0.0f;
	const BOOL badExposure = ext->SetWorldSettings(&bad);
	bad = s;
	bad.resolve = REMASTER_WORLD_RESOLVE_COUNT;
	const BOOL badResolve = ext->SetWorldSettings(&bad);
	RemasterWorldInfo wi = {};
	wi.size = sizeof(wi) + 4;
	const BOOL badInfo = ext->GetWorldInfo(&wi);
	if (badSize || badTarget || badExposure || badResolve || badInfo)
		m_report.Fail("rt_world.settings", "a wrong size, target, exposure or resolve was accepted");
	else
		m_report.Line("rt_world.settings", "wrong size, unknown target, exposure 0, unknown resolve and a wrong info size refused");

	// The LDR target first, so the first GetFrontBuffer of the process (which reads the scene) is the one inside its World.
	const UINT sw = m_mode.Width, sh = m_mode.Height;
	WorldSceneResult off, ldr, hdr, hdrHalf, hdrAverage, ldrAverage;
	std::string error;
	s.target = REMASTER_WORLD_TARGET_LDR;
	bool ok = DrawWorldScene(m_dev, ext, s, sw, sh, ldr, error);
	s.target = REMASTER_WORLD_TARGET_BACKBUFFER;
	ok = ok && DrawWorldScene(m_dev, ext, s, sw, sh, off, error);
	s.target = REMASTER_WORLD_TARGET_HDR;
	ok = ok && DrawWorldScene(m_dev, ext, s, sw, sh, hdr, error);
	s.exposure = 0.5f;
	ok = ok && DrawWorldScene(m_dev, ext, s, sw, sh, hdrHalf, error);
	s.exposure = 1.0f;
	s.resolve = REMASTER_WORLD_RESOLVE_AVERAGE;
	ok = ok && DrawWorldScene(m_dev, ext, s, sw, sh, hdrAverage, error);
	s.target = REMASTER_WORLD_TARGET_LDR;
	s.resolve = REMASTER_WORLD_RESOLVE_AVERAGE;
	ok = ok && DrawWorldScene(m_dev, ext, s, sw, sh, ldrAverage, error);
	if (!ok)
	{
		m_report.Fail("rt_world", error);
		return;
	}
	auto px = [](const std::vector<DWORD>& img, UINT w, UINT x, UINT y) { return img[(size_t)y * w + x] & 0xFFFFFF; };

	// The back buffer (the default): the case draws what it says, and nothing is made.
	{
		const DWORD pre = px(off.final, 128, 20, 26), clr = px(off.final, 128, 50, 10), a = px(off.final, 128, 16, 50);
		const DWORD add = px(off.final, 128, 55, 50), over = px(off.final, 128, 40, 50), haze = px(off.final, 128, 64 + 16, 50);
		const bool drew = pre == 0x806040 && clr == 0x10C0E0 && a == 0xE08020 && add == 0xFFFFFF && NearRgb(over, 0x7F7F7F, 1) && haze == 0xE08020;
		const bool okOff = drew && off.after.target == REMASTER_WORLD_TARGET_BACKBUFFER && !off.inside.active && !off.after.color
			&& off.after.worldPasses == off.inside.worldPasses;
		snprintf(buf, sizeof(buf), "%s (pre-world %06lX, clear %06lX, quad A %06lX, additive pair %06lX, 50%% black over it %06lX, heat-haze copy %06lX; "
			"info: target %u, active %d, color %s)", okOff ? "pass" : "FAIL", (unsigned long)pre, (unsigned long)clr, (unsigned long)a, (unsigned long)add,
			(unsigned long)over, (unsigned long)haze, off.after.target, (int)off.inside.active, off.after.color ? "set" : "null");
		if (okOff)
			m_report.Line("rt_world.off", buf);
		else
			m_report.Fail("rt_world.off", buf);
	}
	// LDR world target: every reader, the write, the final picture and the front buffer identical to the back buffer's.
	{
		DWORD m1, m2, m3, m4;
		const std::vector<RECT> none;
		const size_t d1 = CountDiff(off.haze, ldr.haze, 64, none, m1), d2 = CountDiff(off.capture, ldr.capture, 128, none, m2);
		const size_t d3 = CountDiff(off.final, ldr.final, 128, none, m3), d4 = CountDiff(off.front, ldr.front, sw, none, m4);
		const unsigned long long reads = ldr.after.backBufferReads - ldr.inside.backBufferReads;
		const bool infoOk = ldr.inside.active && ldr.inside.target == REMASTER_WORLD_TARGET_LDR && ldr.inside.format == (UINT)DXGI_FORMAT_B8G8R8A8_UNORM
			&& !ldr.after.active && reads >= 2 && ldr.after.color && ldr.after.worldPasses == ldr.inside.worldPasses;
		const bool same = d1 + d2 + d3 + d4 == 0;
		snprintf(buf, sizeof(buf), "%s (pixels differing from the back buffer's: heat-haze read %u, capture read %u, final %u, front buffer %u of %ux%u; "
			"max %lu; inside World: active %d, format %u; %llu reads converted)", same && infoOk ? "identical" : "DIFFERENT",
			(unsigned)d1, (unsigned)d2, (unsigned)d3, (unsigned)d4, sw, sh, (unsigned long)(std::max)((std::max)(m1, m2), (std::max)(m3, m4)),
			(int)ldr.inside.active, ldr.inside.format, reads);
		if (same && infoOk)
			m_report.Line("rt_world.ldr", buf);
		else
			m_report.Fail("rt_world.ldr", buf);
	}
	// HDR world target, neutral tonemap, exposure 1: identical except where the additive pair went above 1 and was then
	// blended over (34..47 x 34..61, and its copy through the heat haze at 98..111 x 34..61): the float target keeps
	// (0x20 + 2 * 0xC0) / 255 = 1.631 there (the clear colour's red plus the pair), so 50% black over it gives 0.8125 (207) instead of 0.498 (127).
	{
		const std::vector<RECT> range = { { 34, 34, 48, 62 }, { 98, 34, 112, 62 } };
		const std::vector<RECT> none;
		DWORD m1, m2, m3, m4, m5;
		const size_t d1 = CountDiff(off.haze, hdr.haze, 64, range, m1), d2 = CountDiff(off.capture, hdr.capture, 128, range, m2);
		const size_t d3 = CountDiff(off.final, hdr.final, 128, range, m3);
		const size_t d3all = CountDiff(off.final, hdr.final, 128, none, m5), d4 = CountDiff(off.front, hdr.front, sw, none, m4);
		const int ldrV = (int)(px(off.final, 128, 40, 50) >> 16), hdrV = (int)(px(hdr.final, 128, 40, 50) >> 16);
		const int readV = (int)(px(hdr.capture, 128, 40, 50) >> 16), hazeV = (int)(px(hdr.final, 128, 64 + 40, 50) >> 16);
		const bool rangeOk = abs(hdrV - 207) <= 2 && abs(readV - 207) <= 2 && abs(hazeV - 207) <= 2 && abs(ldrV - 127) <= 1;
		const bool infoOk = hdr.inside.active && hdr.inside.format == (UINT)DXGI_FORMAT_R16G16B16A16_FLOAT && hdr.after.color && !hdr.after.active;
		// The front buffer is the presented final picture: it differs from the back buffer's in the range rectangles only.
		const bool okHdr = d1 + d2 + d3 == 0 && d4 == d3all && rangeOk && infoOk;
		snprintf(buf, sizeof(buf), "%s (outside the range rectangles pixels differing: heat-haze read %u, capture read %u, final %u (max %lu); front buffer %u = the final's %u; "
			"50%% black over the additive pair: back buffer %d, HDR %d (207), read inside World %d, through the heat haze %d; format %u)",
			okHdr ? "pass" : "FAIL", (unsigned)d1, (unsigned)d2, (unsigned)d3, (unsigned long)(std::max)((std::max)(m1, m2), m3), (unsigned)d4, (unsigned)d3all,
			ldrV, hdrV, readV, hazeV, hdr.inside.format);
		if (okHdr)
			m_report.Line("rt_world.hdr", buf);
		else
			m_report.Fail("rt_world.hdr", buf);
	}
	// HDR, exposure 0.5: the readers inside World see the world itself; only the picture written at World's end is halved.
	{
		const std::vector<RECT> none;
		DWORD m2;
		const size_t d2 = CountDiff(hdr.capture, hdrHalf.capture, 128, none, m2);
		const DWORD a = px(hdrHalf.final, 128, 16, 50), pre = px(hdrHalf.final, 128, 20, 26);
		const int sat = (int)(px(hdrHalf.final, 128, 55, 50) >> 16);
		// quad A 0xE08020 -> 0x704010; the pre-world quad 0x806040 -> 0x403020; the clear colour plus the additive pair 1.631 -> 0.816 = 208 (red)
		const bool okHalf = d2 == 0 && NearRgb(a, 0x704010, 1) && NearRgb(pre, 0x403020, 1) && abs(sat - 208) <= 2;
		snprintf(buf, sizeof(buf), "%s (capture read inside World as at exposure 1: %u px differ; written at World's end: quad A %06lX (704010), "
			"pre-world %06lX (403020), additive pair %d (208))", okHalf ? "pass" : "FAIL", (unsigned)d2, (unsigned long)a, (unsigned long)pre, sat);
		if (okHalf)
			m_report.Line("rt_world.exposure", buf);
		else
			m_report.Fail("rt_world.exposure", buf);
	}
	// The slanted edge (x 30..39, y 3..28). Without MSAA every way gives the same pixels. With MSAA the HDR target's samples,
	// written one by one (the default), must give the back buffer's edge within 2 (its gamma-correct resolve sees the same
	// samples); the report also shows them averaged (testing aid) and the LDR target's samples averaged.
	{
		const std::vector<RECT> outside = { { 0, 0, 30, 64 }, { 40, 0, 128, 64 }, { 30, 0, 40, 3 }, { 30, 29, 40, 64 } };
		DWORD mAvg, mSample, mLdrAvg;
		const size_t dSample = CountDiff(off.final, hdr.final, 128, outside, mSample, 2);
		const size_t dAvg = CountDiff(off.final, hdrAverage.final, 128, outside, mAvg, 2);
		const size_t dLdrAvg = CountDiff(off.final, ldrAverage.final, 128, outside, mLdrAvg, 1);
		size_t edge = 0;
		for (UINT y = 3; y < 29; ++y)
			for (UINT x = 30; x < 40; ++x)
			{
				const DWORD c = px(off.final, 128, x, y);
				edge += c != 0xF0F0F0 && c != 0x203040 ? 1 : 0;
			}
		D3DSURFACE_DESC bd = {};
		IDirect3DSurface8* bb = nullptr;
		if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			bb->GetDesc(&bd);
			bb->Release();
		}
		const bool msaa = bd.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES;
		const bool okEdge = dSample == 0 && (msaa || (dAvg == 0 && dLdrAvg == 0 && mAvg == 0)) && hdrAverage.inside.active && ldrAverage.inside.active;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); %u edge pixels in the back buffer's picture; against it: HDR one by one (the default) %u px beyond 2 (max %lu), "
			"HDR averaged %u px beyond 2 (max %lu), LDR averaged %u px beyond 1 (max %lu))", okEdge ? "pass" : "FAIL", msaa ? (int)bd.MultiSampleType : 1,
			(unsigned)edge, (unsigned)dSample, (unsigned long)mSample, (unsigned)dAvg, (unsigned long)mAvg, (unsigned)dLdrAvg, (unsigned long)mLdrAvg);
		if (okEdge)
			m_report.Line("rt_world.msaa_edge", buf);
		else
			m_report.Fail("rt_world.msaa_edge", buf);
	}
}

// W3c (G53, docs\DX11_DESIGN.md section 0.57): how a blended draw treats MSAA pixels, measured on the 8-bit back buffer, and
// the HDR world target's copy of that rule (RemasterWorldSettings.msaaBlend). One frame per case: over the clear colour two
// colour triangles with slanted edges (x 0..63, y 0..63: pixels with mixed samples), for the "stencil" shape a stencil-only
// triangle whose slanted edges cross them (stencil 1 inside), then the case's draw over the whole 64 x 64 square ("stencil":
// a quad with STENCILFUNC EQUAL 1; "full": the quad, no stencil; "edge": a triangle with a slanted edge, no stencil). Every
// sample of the square is read before and after that draw (SelfTestAccess::ReadTargetSamples). The "mask" case (unblended,
// green) shows which samples each shape's draw writes.
namespace
{

struct BlendRuleCase
{
	const char* name;
	DWORD src, dst;	///< 0: unblended
	DWORD color;
};

const BlendRuleCase kBlendRuleCases[] =
{
	{ "mask", 0, 0, 0xFF00FF00 },
	{ "destcolor_zero", D3DBLEND_DESTCOLOR, D3DBLEND_ZERO, 0xFFA0A0A0 },	// the stencil shadows' full-screen multiply
	{ "zero_srccolor", D3DBLEND_ZERO, D3DBLEND_SRCCOLOR, 0xFFA0A0A0 },
	{ "srcalpha_invsrcalpha", D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0x80406080 },
	{ "one_one", D3DBLEND_ONE, D3DBLEND_ONE, 0xFF101010 },
	{ "destcolor_srccolor", D3DBLEND_DESTCOLOR, D3DBLEND_SRCCOLOR, 0xFF606060 },
};
const char* const kBlendRuleShapes[3] = { "stencil", "full", "edge" };
const int kBlendRuleMidpoint = 3;	///< G64 chunk 4: stripes instead of the two triangles, then the "full" quad (rt_world.blendrule.average.midpoint)
const UINT kBlendRuleSize = 64;

/// IEEE half (bits) to float, for the midpoint case
float HalfBitsToFloat(unsigned h)
{
	const unsigned e = (h >> 10) & 0x1F, m = h & 0x3FF;
	const float v = e ? ldexpf((float)(m | 0x400), (int)e - 25) : ldexpf((float)m, -24);
	return (h & 0x8000) ? -v : v;
}

/// the largest non-negative finite half at or below x (x >= 0): its bits
unsigned HalfBitsAtOrBelow(double x)
{
	unsigned lo = 0, hi = 0x7BFF;
	while (lo < hi)
	{
		const unsigned mid = (lo + hi + 1) / 2;
		if ((double)HalfBitsToFloat(mid) <= x)
			lo = mid;
		else
			hi = mid - 1;
	}
	return lo;
}

bool HasStencil(D3DFORMAT f)
{
	return f == D3DFMT_D24S8 || f == D3DFMT_D24X4S4 || f == D3DFMT_D15S1;
}

/// One channel of a D3D8 blend (values 0..1; the alpha of the source is sa)
float BlendRuleChannel(DWORD src, DWORD dst, float s, float sa, float d)
{
	auto factor = [&](DWORD f) -> float
	{
		switch (f)
		{
		case D3DBLEND_ZERO: return 0.0f;
		case D3DBLEND_ONE: return 1.0f;
		case D3DBLEND_SRCCOLOR: return s;
		case D3DBLEND_INVSRCCOLOR: return 1.0f - s;
		case D3DBLEND_SRCALPHA: return sa;
		case D3DBLEND_INVSRCALPHA: return 1.0f - sa;
		case D3DBLEND_DESTCOLOR: return d;
		case D3DBLEND_INVDESTCOLOR: return 1.0f - d;
		default: return 1.0f;
		}
	};
	if (!src)
		return s;
	const float r = s * factor(src) + d * factor(dst);
	return r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r);
}

} // namespace

static bool DrawBlendRuleScene(IDirect3DDevice8* dev, SelfTestAccess* native, IRemasterD3D11Ext* ext, const RemasterWorldSettings* world,
	const BlendRuleCase& c, int shape, std::vector<float>& before, std::vector<float>& after, UINT& samples, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "GetBackBuffer or GetDepthStencilSurface failed";
			break;
		}
		D3DSURFACE_DESC dd;
		ds->GetDesc(&dd);
		const bool stencil = HasStencil(dd.Format);
		if (shape == 0 && !stencil)
		{
			error = "the depth buffer has no stencil";
			break;
		}
		if (world && !ext->SetWorldSettings(world))
		{
			error = "SetWorldSettings refused";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
			{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID },
			{ D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE }, { D3DRS_WRAP0, 0 }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 },
			{ D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD }, { D3DRS_MULTISAMPLEMASK, 0xFFFFFFFF },
			{ D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP }, { D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP }, { D3DRS_STENCILPASS, D3DSTENCILOP_KEEP },
			{ D3DRS_STENCILMASK, 0xFF }, { D3DRS_STENCILWRITEMASK, 0xFF },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
		struct CV { float x, y, z, rhw; DWORD c; };
		auto tri = [&](float x0, float y0, float x1, float y1, float x2, float y2, DWORD col)
		{
			const CV v[3] = { { x0, y0, 0.5f, 1.0f, col }, { x1, y1, 0.5f, 1.0f, col }, { x2, y2, 0.5f, 1.0f, col } };
			return SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, v, sizeof(CV)));
		};
		bool drew = true;
		dev->BeginScene();
		if (world)
			ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | (stencil ? D3DCLEAR_STENCIL : 0), 0xFF203040, 1.0f, 0);
		if (shape == kBlendRuleMidpoint)
		{
			// G64 chunk 4: 16 stripes 2 px wide (period 4) in 8 bands of 8 rows, each stripe and band its own colour; the
			// stripes' vertical edges run through pixel centres (x = 4i and 4i + 2), so their pixels hold two colours in
			// about half of their samples each and many averages fall exactly between two FP16 values
			for (int band = 0; band < 8; ++band)
				for (int i = 0; i < 16; ++i)
				{
					const unsigned h = (unsigned)(band * 16 + i + 1) * 2654435761u;
					const DWORD col = 0xFF000000 | ((h >> 8) & 0xFFFFFF);
					const float x0 = 4.0f * i, x1 = x0 + 2.0f, y0 = 8.0f * band - 0.5f, y1 = y0 + 8.0f;
					drew &= tri(x0, y0, x1, y0, x0, y1, col);
					drew &= tri(x1, y0, x1, y1, x0, y1, col);
				}
		}
		else
		{
			drew &= tri(-1.0f, -1.0f, 40.3f, -1.0f, 17.7f, 65.0f, 0xFFE0B070);
			drew &= tri(30.2f, -1.0f, 66.0f, -1.0f, 66.0f, 45.6f, 0xFF3060E0);
		}
		if (shape == 0)
		{
			dev->SetRenderState(D3DRS_STENCILENABLE, TRUE);
			dev->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
			dev->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
			dev->SetRenderState(D3DRS_STENCILREF, 1);
			dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
			drew &= tri(-1.0f, 6.4f, 66.0f, 21.7f, -1.0f, 59.3f, 0xFFFFFFFF);
			dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
			dev->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
			dev->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
		}
		const bool readBefore = native->ReadTargetSamples(0, 0, kBlendRuleSize, kBlendRuleSize, before, samples, error);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, c.src ? TRUE : FALSE);
		if (c.src)
		{
			dev->SetRenderState(D3DRS_SRCBLEND, c.src);
			dev->SetRenderState(D3DRS_DESTBLEND, c.dst);
		}
		if (shape == 2)
		{
			drew &= tri(-0.5f, -0.5f, 80.0f, -0.5f, -0.5f, 50.3f, c.color);
		}
		else
		{
			const float e = (float)kBlendRuleSize - 0.5f;
			const CV q[4] = { { -0.5f, -0.5f, 0.5f, 1.0f, c.color }, { e, -0.5f, 0.5f, 1.0f, c.color }, { -0.5f, e, 0.5f, 1.0f, c.color },
				{ e, e, 0.5f, 1.0f, c.color } };
			drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(CV)));
		}
		const bool readAfter = readBefore && native->ReadTargetSamples(0, 0, kBlendRuleSize, kBlendRuleSize, after, samples, error);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		if (world)
			ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		dev->Present(nullptr, nullptr, nullptr, nullptr);
		if (!drew)
			error = "a draw failed";
		ok = drew && readBefore && readAfter;
	} while (false);
	RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
	if (world)
		ext->SetWorldSettings(&off);
	SafeRelease(ds);
	SafeRelease(bb);
	return ok;
}

void SelfTest::TestBlendRule(IRemasterD3D11Ext* ext)
{
	if (!m_native)
		return;
	char buf[2048];
	const UINT P = kBlendRuleSize * kBlendRuleSize;
	const int caseCount = (int)(sizeof(kBlendRuleCases) / sizeof(kBlendRuleCases[0]));
	RemasterWorldSettings bad = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_HDR, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
	bad.msaaBlend = REMASTER_WORLD_MSAA_BLEND_COUNT;
	if (ext->SetWorldSettings(&bad))
		m_report.Fail("rt_world.blendrule.settings", "an unknown MSAA blend was accepted");
	size_t hdrPixelBad = 0, hdrAllBad = 0, hdrSampleBad = 0, oddPixels = 0;
	bool any = false, rulePass = true;
	m_native->MsaaAverageCheck(true, nullptr);	// G64 chunk 2: every fix-up below compares its area average with ResolveSubresource's
	UINT samplesSeen = 1;
	for (int shape = 0; shape < 3; ++shape)
	{
		std::vector<float> maskBefore, maskAfter;
		UINT samples = 1;
		std::string error;
		if (!DrawBlendRuleScene(m_dev, m_native, ext, nullptr, kBlendRuleCases[0], shape, maskBefore, maskAfter, samples, error))
		{
			m_report.Line(std::string("rt_world.blendrule.") + kBlendRuleShapes[shape], "not run: " + error);
			continue;
		}
		samplesSeen = samples;
		// pass[p * samples + s]: the shape's draw writes that sample (green)
		std::vector<unsigned char> pass((size_t)P * samples);
		for (size_t i = 0; i < pass.size(); ++i)
			pass[i] = maskAfter[i * 4 + 1] > 0.9f && maskAfter[i * 4 + 0] < 0.1f && maskAfter[i * 4 + 2] < 0.1f ? 1 : 0;
		for (int ci = 1; ci < caseCount; ++ci)
		{
			const BlendRuleCase& c = kBlendRuleCases[ci];
			std::vector<float> before, after, hb, ha, sb, sa, lb, la;
			RemasterWorldSettings hdr = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_HDR, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
			hdr.msaaBlend = REMASTER_WORLD_MSAA_BLEND_PIXEL;
			RemasterWorldSettings hdrSample = hdr;
			hdrSample.msaaBlend = REMASTER_WORLD_MSAA_BLEND_SAMPLE;
			RemasterWorldSettings hdrAll = hdr;
			hdrAll.msaaBlend = REMASTER_WORLD_MSAA_BLEND_ALL;
			UINT s1 = 1, s2 = 1, s3 = 1, s4 = 1;
			const std::string key = std::string("rt_world.blendrule.") + c.name + "." + kBlendRuleShapes[shape];
			if (!DrawBlendRuleScene(m_dev, m_native, ext, nullptr, c, shape, before, after, s1, error)
				|| !DrawBlendRuleScene(m_dev, m_native, ext, &hdr, c, shape, hb, ha, s2, error)
				|| !DrawBlendRuleScene(m_dev, m_native, ext, &hdrSample, c, shape, sb, sa, s3, error)
				|| !DrawBlendRuleScene(m_dev, m_native, ext, &hdrAll, c, shape, lb, la, s4, error) || s1 != samples || s2 != samples || s3 != samples || s4 != samples)
			{
				m_report.Line(key, "not run: " + error);
				continue;
			}
			any = true;
			const float sr = ((c.color >> 16) & 0xFF) / 255.0f, sg = ((c.color >> 8) & 0xFF) / 255.0f, sbl = (c.color & 0xFF) / 255.0f;
			const float salpha = ((c.color >> 24) & 0xFF) / 255.0f;
			const float srcRgb[3] = { sr, sg, sbl };
			// The 8-bit target against three models, by the number k of written samples of the pixel: P each sample by itself,
			// A the pixel's average (of all samples) as the destination, AP the average of the written samples.
			unsigned hist[9][4] = {};
			unsigned agree = 0, examples = 0;
			std::string odd;
			for (UINT p = 0; p < P; ++p)
			{
				UINT k = 0;
				for (UINT s = 0; s < samples; ++s)
					k += pass[(size_t)p * samples + s];
				if (!k)
					continue;
				float avgAll[3] = {}, avgPass[3] = {};
				for (UINT s = 0; s < samples; ++s)
					for (int ch = 0; ch < 3; ++ch)
					{
						const float v = before[((size_t)p * samples + s) * 4 + ch];
						avgAll[ch] += v / samples;
						if (pass[(size_t)p * samples + s])
							avgPass[ch] += v / k;
					}
				float worstPA = 0.0f, errP = 0.0f, errA = 0.0f, errAP = 0.0f;
				for (UINT s = 0; s < samples; ++s)
				{
					const bool w = pass[(size_t)p * samples + s] != 0;
					for (int ch = 0; ch < 3; ++ch)
					{
						const float b = before[((size_t)p * samples + s) * 4 + ch];
						const float a = after[((size_t)p * samples + s) * 4 + ch];
						const float mP = w ? BlendRuleChannel(c.src, c.dst, srcRgb[ch], salpha, b) : b;
						const float mA = w ? BlendRuleChannel(c.src, c.dst, srcRgb[ch], salpha, avgAll[ch]) : b;
						const float mAP = w ? BlendRuleChannel(c.src, c.dst, srcRgb[ch], salpha, avgPass[ch]) : b;
						worstPA = (std::max)(worstPA, fabsf(mP - mA) * 255.0f);
						errP = (std::max)(errP, fabsf(a - mP) * 255.0f);
						errA = (std::max)(errA, fabsf(a - mA) * 255.0f);
						errAP = (std::max)(errAP, fabsf(a - mAP) * 255.0f);
					}
				}
				if (worstPA <= 2.0f)
				{
					++agree;
					continue;
				}
				const bool mp = errP <= 1.5f, ma = errA <= 1.5f, map = errAP <= 1.5f;
				hist[k][0] += mp;
				hist[k][1] += ma;
				hist[k][2] += map;
				hist[k][3] += !mp && !ma && !map;
				// examples: no model fits, or a fully written pixel blended sample by sample
				if (((!mp && !ma && !map) || (k == samples && mp && !ma)) && examples < 3)
				{
					++examples;
					char e[512];
					int n = snprintf(e, sizeof(e), " | %s (%u,%u) k=%u:", mp ? "per sample" : "none", p % kBlendRuleSize, p / kBlendRuleSize, k);
					for (UINT s = 0; s < samples && n < (int)sizeof(e) - 40; ++s)
					{
						const float* b = &before[((size_t)p * samples + s) * 4];
						const float* a = &after[((size_t)p * samples + s) * 4];
						n += snprintf(e + n, sizeof(e) - n, " %s%.0f,%.0f,%.0f>%.0f,%.0f,%.0f", pass[(size_t)p * samples + s] ? "*" : "", b[0] * 255, b[1] * 255,
							b[2] * 255, a[0] * 255, a[1] * 255, a[2] * 255);
					}
					odd += e;
				}
			}
			int n = snprintf(buf, sizeof(buf), "%u sample(s), 8-bit back buffer:", samples);
			for (UINT k = 1; k <= samples && k < 9; ++k)
				if (hist[k][0] + hist[k][1] + hist[k][2] + hist[k][3])
					n += snprintf(buf + n, sizeof(buf) - n, " k=%u: per sample %u, average %u, average of written %u, none %u;", k, hist[k][0], hist[k][1], hist[k][2],
						hist[k][3]);
			n += snprintf(buf + n, sizeof(buf) - n, " %u written pixels where the models agree", agree);
			// The HDR target (the 8-bit rule, and per sample) against the 8-bit target's samples after the draw
			auto compare = [&](const std::vector<float>& x, float& worst, std::string* detail)
			{
				size_t bad = 0;
				worst = 0.0f;
				for (UINT p = 0; p < P; ++p)
				{
					float w = 0.0f;
					UINT k = 0;
					for (UINT s = 0; s < samples; ++s)
					{
						k += pass[(size_t)p * samples + s];
						for (int ch = 0; ch < 3; ++ch)
							w = (std::max)(w, fabsf(x[((size_t)p * samples + s) * 4 + ch] - after[((size_t)p * samples + s) * 4 + ch]) * 255.0f);
					}
					worst = (std::max)(worst, w);
					if (w > 2.0f && detail && bad < 2)
					{
						char e[512];
						int n = snprintf(e, sizeof(e), " | HDR (%u,%u) k=%u 8-bit>HDR:", p % kBlendRuleSize, p / kBlendRuleSize, k);
						for (UINT s = 0; s < samples && n < (int)sizeof(e) - 40; ++s)
						{
							const float* a = &after[((size_t)p * samples + s) * 4];
							const float* h = &x[((size_t)p * samples + s) * 4];
							n += snprintf(e + n, sizeof(e) - n, " %s%.0f,%.0f,%.0f>%.0f,%.0f,%.0f", pass[(size_t)p * samples + s] ? "*" : "", a[0] * 255, a[1] * 255,
								a[2] * 255, h[0] * 255, h[1] * 255, h[2] * 255);
						}
						*detail += e;
					}
					bad += w > 2.0f ? 1 : 0;
				}
				return bad;
			};
			float wPixel = 0.0f, wSample = 0.0f, wAll = 0.0f;
			const size_t bAll = compare(la, wAll, &odd), bPixel = compare(ha, wPixel, nullptr), bSample = compare(sa, wSample, nullptr);
			hdrPixelBad += bPixel;
			hdrAllBad += bAll;
			hdrSampleBad += bSample;
			// The rule holds when the HDR target with it (ALL) differs from the 8-bit target only in the fully written pixels
			// this GPU's 8-bit target blends sample by sample (a few on triangle edges, odd pixels below), and PIXEL (the
			// default AUTO) is ALL for the stencil-tested blends and multiplies and the hardware's per-sample blend otherwise.
			const UINT odds = samples > 1 && samples < 9 ? hist[samples][0] : 0;
			oddPixels += odds;
			const bool multiplies = shape == 0 || c.src == D3DBLEND_DESTCOLOR || c.dst == D3DBLEND_DESTCOLOR || (c.src == D3DBLEND_ZERO && c.dst == D3DBLEND_SRCCOLOR);
			const bool ok = bAll <= odds && (multiplies ? bPixel == bAll : bPixel == bSample);
			rulePass &= ok;
			snprintf(buf + n, sizeof(buf) - n, "; HDR target against it (pixels with a sample beyond 2): 8-bit rule on every blend (ALL) %u (max %.1f), "
				"the default (PIXEL, %s) %u (max %.1f), per sample (SAMPLE) %u (max %.1f): %s%s", (unsigned)bAll, wAll,
				multiplies ? "the rule" : "per sample", (unsigned)bPixel, wPixel, (unsigned)bSample, wSample, ok ? "pass" : "DIFFERENT", odd.c_str());
			if (ok)
				m_report.Line(key, buf);
			else
				m_report.Fail(key, buf);
		}
	}
	// G64 chunk 2: the fix-up's area average (a shader's sum of the FP16 samples, stored as FP16) against the hardware's
	// FP16 resolve, on every pixel a fix-up above wrote: bit-identical, or at most 1 FP16 ULP on a few pixels
	unsigned long long avg[5] = {};
	m_native->MsaaAverageCheck(false, avg);
	if (samplesSeen > 1 && any)
	{
		const bool avgOk = avg[0] > 0 && avg[3] == 0 && avg[2] * 100 <= avg[0];
		snprintf(buf, sizeof(buf), "%s (%u sample(s): %llu fully covered pixels with differing samples written by the fix-ups; against ResolveSubresource's "
			"FP16 average: %llu bit-identical, %llu within 1 FP16 ULP, %llu more (largest %llu ULP); pass: none more than 1 ULP, at most 1%% at 1 ULP)",
			avgOk ? "pass" : "DIFFERENT", samplesSeen, avg[0], avg[1], avg[2], avg[3], avg[4]);
		if (avgOk)
			m_report.Line("rt_world.blendrule.average", buf);
		else
			m_report.Fail("rt_world.blendrule.average", buf);
	}
	else
	{
		m_report.Line("rt_world.blendrule.average", "not run (no MSAA)");
	}
	// G64 chunk 4: averages exactly halfway between two FP16 values. Stripes with edges through pixel centres (two colours
	// in a pixel's samples), then a multiply by white (ZERO/SRCCOLOR, the value unchanged) over the whole square, so every
	// pixel with differing samples is set to its average by the fix-up. Pass: there are such midpoints, including ties where
	// rounding to even and rounding away from zero differ, and on every pixel the fix-up wrote its average is bit-identical
	// to ResolveSubresource's (the hardware's tie rule, whichever it is, is the shader's).
	if (samplesSeen > 1 && any)
	{
		const BlendRuleCase mid = { "midpoint", D3DBLEND_ZERO, D3DBLEND_SRCCOLOR, 0xFFFFFFFF };
		RemasterWorldSettings hdr = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_HDR, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
		hdr.msaaBlend = REMASTER_WORLD_MSAA_BLEND_PIXEL;
		std::vector<float> mb, ma;
		UINT ms = 1;
		std::string error;
		m_native->MsaaAverageCheck(true, nullptr);
		const bool drawn = DrawBlendRuleScene(m_dev, m_native, ext, &hdr, mid, kBlendRuleMidpoint, mb, ma, ms, error);
		unsigned long long mc[5] = {};
		m_native->MsaaAverageCheck(false, mc);
		if (!drawn || ms != samplesSeen)
		{
			m_report.Fail("rt_world.blendrule.average.midpoint", "not run: " + (drawn ? std::string("the sample count changed") : error));
		}
		else
		{
			// per channel of a pixel with differing samples: the exact average (double) of its FP16 samples; a midpoint when
			// it lies exactly between the FP16 values below and above it; "even" ties are those where the lower one has an
			// even mantissa (rounding to even gives it, rounding away from zero the upper one)
			unsigned long long mids = 0, evenTies = 0, evenUp = 0, evenDown = 0, oddUp = 0, oddDown = 0, other = 0, notUniform = 0;
			for (UINT p = 0; p < P; ++p)
			{
				const float* b = &mb[(size_t)p * ms * 4];
				const float* a = &ma[(size_t)p * ms * 4];
				bool differ = false;
				for (UINT s = 1; s < ms; ++s)
					differ = differ || memcmp(b, b + s * 4, sizeof(float) * 4) != 0;
				if (!differ)
					continue;
				for (UINT s = 1; s < ms; ++s)
					notUniform += memcmp(a, a + s * 4, sizeof(float) * 4) != 0 ? 1 : 0;
				for (int ch = 0; ch < 4; ++ch)
				{
					double sum = 0.0;
					for (UINT s = 0; s < ms; ++s)
						sum += b[s * 4 + ch];
					const double avgc = sum / ms;
					if (avgc <= 0.0)
						continue;
					const unsigned lo = HalfBitsAtOrBelow(avgc);
					const double vlo = HalfBitsToFloat(lo), vhi = HalfBitsToFloat(lo + 1);
					if (avgc == vlo || avgc * 2.0 != vlo + vhi)
						continue;
					++mids;
					const bool up = a[ch] == (float)vhi, down = a[ch] == (float)vlo;
					if (!up && !down)
						++other;
					if ((lo & 1) == 0)
					{
						++evenTies;
						evenUp += up;
						evenDown += down;
					}
					else
					{
						oddUp += up;
						oddDown += down;
					}
				}
			}
			const unsigned long long oddTies = mids - evenTies;
			const char* rule = !evenTies || !oddTies ? "unknown (no even or no odd tie)" : evenUp == evenTies && oddUp == oddTies ? "away from zero"
				: evenDown == evenTies && oddUp == oddTies ? "to even" : "mixed";
			const bool ok = evenTies > 0 && oddTies > 0 && other == 0 && notUniform == 0 && mc[0] > 0 && mc[1] == mc[0];
			snprintf(buf, sizeof(buf), "%s (%u sample(s): %llu pixels with differing samples written by the fix-up, %llu bit-identical to ResolveSubresource's "
				"FP16 average, %llu within 1 ULP, %llu more; %llu channel averages exactly between two FP16 values: %llu with an even lower value (%llu "
				"rounded up, %llu down), %llu with an odd one (%llu up, %llu down), %llu neither; ties rounded %s; pixels not uniform after the fix-up %llu; "
				"pass: midpoints with even and odd lower values, all bit-identical)", ok ? "pass" : "DIFFERENT", ms, mc[0], mc[1], mc[2], mc[3], mids, evenTies,
				evenUp, evenDown, oddTies, oddUp, oddDown, other, rule, notUniform);
			if (ok)
				m_report.Line("rt_world.blendrule.average.midpoint", buf);
			else
				m_report.Fail("rt_world.blendrule.average.midpoint", buf);
		}
	}
	else
	{
		m_report.Line("rt_world.blendrule.average.midpoint", "not run (no MSAA)");
	}
	snprintf(buf, sizeof(buf), "%s (%u sample(s); every case and shape, pixels beyond 2 of the 8-bit target: HDR with the 8-bit rule on every blend %u "
		"(the 8-bit target's own odd per-sample pixels %u), the default %u, per sample %u)", !any ? "not run" : rulePass ? "pass" : "DIFFERENT", samplesSeen,
		(unsigned)hdrAllBad, (unsigned)oddPixels, (unsigned)hdrPixelBad, (unsigned)hdrSampleBad);
	if (!any || rulePass)
		m_report.Line("rt_world.blendrule", buf);
	else
		m_report.Fail("rt_world.blendrule", buf);
}

// F1: one frame drawn into the back buffer with post-process anti-aliasing postAA, the top-left 128 x 64 read back:
//   inside World, the scene: the clear colour, a bright triangle with a steep slanted edge (x 31..39, y 2..30), a flat quad
//     (x 4..28, y 4..28), a one-pixel line (x 44..60, y 20) and a quad with a shallow slanted top edge (x 2..62, from y 40 at
//     the left to y 46 at the right, down to y 62): its staircase is what post-AA smooths;
//   then WorldSceneDone (if sceneDone), then still inside World an "overlay" quad (x 70..100, y 4..14; the game's health
//   bars and floating text are drawn here), and after World a "UI" quad with a one-pixel frame (x 70..110, y 30..60).
static bool DrawPostScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, UINT postAA, bool sceneDone, std::vector<DWORD>& out, std::string& error,
	const RemasterWorldSettings* world = nullptr)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			error = "GetBackBuffer failed";
			break;
		}
		if (FAILED(dev->GetDepthStencilSurface(&ds)))
			ds = nullptr;
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (bd.Width < 128 || bd.Height < 64)
		{
			error = "the back buffer is smaller than 128 x 64";
			break;
		}
		if (FAILED(dev->CreateImageSurface(128, 64, bd.Format, &image)))
		{
			error = "creating the image surface failed";
			break;
		}
		RemasterPostSettings ps = {};
		ps.size = sizeof(ps);
		ps.postAA = postAA;
		if (!ext->SetPostSettings(&ps))
		{
			error = "SetPostSettings refused";
			break;
		}
		if (world && !ext->SetWorldSettings(world))
		{
			error = "SetWorldSettings refused";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
			{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID },
			{ D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE }, { D3DRS_WRAP0, 0 }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 },
			{ D3DRS_POINTSPRITEENABLE, FALSE },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
		struct CV { float x, y, z, rhw; DWORD c; };
		auto quad = [&](float x0, float y0, float x1, float y1, DWORD c)
		{
			const CV v[4] = { { x0 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, c }, { x1 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, c },
				{ x0 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, c }, { x1 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, c } };
			return SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(CV)));
		};
		bool drew = true;
		dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF203040, 1.0f, 0);
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		{
			const CV t[3] = { { 30.5f, 1.5f, 0.5f, 1.0f, 0xFFF0F0F0 }, { 38.5f, 1.5f, 0.5f, 1.0f, 0xFFF0F0F0 }, { 30.5f, 29.5f, 0.5f, 1.0f, 0xFFF0F0F0 } };
			drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, t, sizeof(CV)));
		}
		drew &= quad(4, 4, 28, 28, 0xFF806040);
		drew &= quad(44, 20, 60, 21, 0xFFF0E0A0);
		{
			const CV s[4] = { { 1.5f, 39.5f, 0.5f, 1.0f, 0xFFE8C060 }, { 61.5f, 45.5f, 0.5f, 1.0f, 0xFFE8C060 },
				{ 1.5f, 61.5f, 0.5f, 1.0f, 0xFFE8C060 }, { 61.5f, 61.5f, 0.5f, 1.0f, 0xFFE8C060 } };
			drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, s, sizeof(CV)));
		}
		if (sceneDone)
			ext->WorldSceneDone();
		drew &= quad(70, 4, 100, 14, 0xFF20E040);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		drew &= quad(70, 30, 110, 60, 0xFFE0E0E0);
		drew &= quad(71, 31, 109, 59, 0xFF101010);
		drew &= quad(74, 40, 106, 41, 0xFFFFFFFF);
		dev->EndScene();
		const RECT cap = { 0, 0, 128, 64 };
		const POINT p0 = { 0, 0 };
		const bool read = SUCCEEDED(dev->CopyRects(bb, &cap, 1, image, &p0));
		if (!drew || !read)
		{
			error = !drew ? "a draw failed" : "the CopyRects of the back buffer failed";
			break;
		}
		ok = ReadImage(image, 128, 64, out);
		if (!ok)
			error = "LockRect of the image surface failed";
	} while (false);
	RemasterPostSettings off = {};
	off.size = sizeof(off);
	ext->SetPostSettings(&off);
	if (world)
	{
		const RemasterWorldSettings worldOff = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO };
		ext->SetWorldSettings(&worldOff);
	}
	SafeRelease(image);
	SafeRelease(ds);
	SafeRelease(bb);
	return ok;
}

void SelfTest::TestPostAA(IRemasterD3D11Ext* ext)
{
	char buf[768];
	RemasterPostSettings bad = {};
	bad.size = sizeof(bad);
	bad.postAA = REMASTER_POST_AA_COUNT;
	const BOOL badMode = ext->SetPostSettings(&bad);
	if (badMode)
	{
		m_report.Fail("ext.postaa.settings", "an unknown postAA was accepted");
		RemasterPostSettings off = {};
		off.size = sizeof(off);
		ext->SetPostSettings(&off);
	}
	else
	{
		m_report.Line("ext.postaa.settings", "an unknown postAA is refused");
	}

	std::vector<DWORD> plain, off, fxaa, smaa;
	std::string error;
	bool ok = DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, false, plain, error);
	ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, true, off, error);
	ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_FXAA, true, fxaa, error);
	ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_SMAA, true, smaa, error);
	if (!ok)
	{
		m_report.Fail("ext.postaa", error);
		return;
	}
	IDirect3DSurface8* bb = nullptr;
	D3DSURFACE_DESC bd = {};
	if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
	{
		bb->GetDesc(&bd);
		bb->Release();
	}
	const bool msaa = bd.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES;
	const int samples = msaa ? (int)bd.MultiSampleType : 1;

	// Off: WorldSceneDone changes nothing, and the case draws what it says.
	{
		DWORD maxDiff = 0;
		const size_t n = CountDiff(plain, off, 128, std::vector<RECT>(), maxDiff);
		auto px = [&](UINT x, UINT y) { return off[(size_t)y * 128 + x] & 0xFFFFFF; };
		const bool drew = px(16, 16) == 0x806040 && px(31, 4) == 0xF0F0F0 && px(52, 20) == 0xF0E0A0 && px(30, 55) == 0xE8C060 && px(85, 9) == 0x20E040
			&& px(90, 50) == 0x101010 && px(90, 40) == 0xFFFFFF && px(50, 30) == 0x203040;
		snprintf(buf, sizeof(buf), "%s (%d sample(s): %u px differ from a frame without WorldSceneDone, max %lu; the case draws %s)", n == 0 && drew ? "identical" : "DIFFERENT",
			samples, (unsigned)n, (unsigned long)maxDiff, drew ? "what it says" : "something else");
		if (n || !drew)
			m_report.Fail("ext.postaa.off", buf);
		else
			m_report.Line("ext.postaa.off", buf);
	}

	// FXAA and SMAA against off: no pixel of the overlay, the UI or the background around them (x >= 64) changes; every pixel
	// that changes has a neighbour (3 x 3) of another colour in the picture without post-AA (no smearing of flat areas); the
	// shallow edge's staircase is smoothed (without MSAA it must be: its pixels change).
	auto check = [&](const char* key, const std::vector<DWORD>& img)
	{
		size_t changed = 0, changedUi = 0, changedFlat = 0, changedShallow = 0, changedLine = 0;
		int maxDiff = 0, maxLine = 0;
		for (UINT y = 0; y < 64; ++y)
		{
			for (UINT x = 0; x < 128; ++x)
			{
				const DWORD a = off[(size_t)y * 128 + x], b = img[(size_t)y * 128 + x];
				if ((a & 0xFFFFFF) == (b & 0xFFFFFF))
					continue;
				++changed;
				int worst = 0;
				for (int s = 0; s < 24; s += 8)
					worst = std::max<int>(worst, abs((int)((a >> s) & 0xFF) - (int)((b >> s) & 0xFF)));
				maxDiff = std::max<int>(maxDiff, worst);
				if (x >= 64)
					++changedUi;
				bool flat = true;
				for (int dy = -1; dy <= 1 && flat; ++dy)
				{
					for (int dx = -1; dx <= 1 && flat; ++dx)
					{
						const int nx = (int)x + dx, ny = (int)y + dy;
						if (nx < 0 || ny < 0 || nx >= 128 || ny >= 64)
							continue;
						flat = (off[(size_t)ny * 128 + nx] & 0xFFFFFF) == (a & 0xFFFFFF);
					}
				}
				if (flat)
					++changedFlat;
				if (x >= 2 && x < 62 && y >= 38 && y < 48)
					++changedShallow;
				if (x >= 42 && x < 62 && y >= 18 && y < 23)
				{
					++changedLine;
					maxLine = std::max<int>(maxLine, worst);
				}
			}
		}
		const bool pass = changedUi == 0 && changedFlat == 0 && (msaa || changedShallow > 0);
		snprintf(buf, sizeof(buf), "%s (%d sample(s): %u px changed, max %d; overlay and UI region %u px; changed without a differing neighbour %u px; "
			"the shallow edge %u px; the one-pixel line %u px, max %d)", pass ? "pass" : "FAIL", samples, (unsigned)changed, maxDiff, (unsigned)changedUi,
			(unsigned)changedFlat, (unsigned)changedShallow, (unsigned)changedLine, maxLine);
		if (pass)
			m_report.Line(key, buf);
		else
			m_report.Fail(key, buf);
	};
	check("ext.postaa.fxaa", fxaa);
	check("ext.postaa.smaa", smaa);
}

// W4 (G59, G61): one World pass with a textured point sprite and a render-to-texture through a render-target texture of the
// back buffer's size (as the screen filters draw), and the same drawn directly. The 128 x 128 frame:
//   x 0..63, y 0..63: a point sprite of size 32 at (32, 32) (D3D8 pixel centres) with a 2 x 2 texture (point sampling, wrap):
//     its four quadrants 16 x 16 pixels each of one texel;
//   x 64..127, y 0..63: the render-target texture's x 0..63, y 0..63 drawn over the back buffer (point sampling at the texel
//     centres): in the texture, over its clear colour, the steep bright triangle (x 31..38, y 2..29) and a flat quad;
//   x 64..127, y 64..127: the same clear colour, triangle and quad drawn directly into the back buffer.
// texRead: the texture's x 0..63, y 0..63 read back (CopyRects) after the World pass.
struct ScaleTwinSceneResult
{
	std::vector<DWORD> final;	///< 128 x 128 of the back buffer after World (RGB)
	std::vector<DWORD> texRead;	///< 64 x 64 of the render-target texture (RGB)
};

static bool DrawScaleTwinScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, const RemasterWorldSettings& settings, ScaleTwinSceneResult& r,
	std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DTexture8* spriteTex = nullptr;
	IDirect3DTexture8* rtTex = nullptr;
	IDirect3DSurface8* rtLevel = nullptr;
	IDirect3DSurface8* finalImage = nullptr;
	IDirect3DSurface8* texImage = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			error = "GetBackBuffer failed";
			break;
		}
		if (FAILED(dev->GetDepthStencilSurface(&ds)))
			ds = nullptr;
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (bd.Width < 128 || bd.Height < 128)
		{
			error = "the back buffer is smaller than 128 x 128";
			break;
		}
		if (FAILED(dev->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &spriteTex))
			|| FAILED(dev->CreateTexture(bd.Width, bd.Height, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &rtTex))
			|| FAILED(rtTex->GetSurfaceLevel(0, &rtLevel)) || FAILED(dev->CreateImageSurface(128, 128, bd.Format, &finalImage))
			|| FAILED(dev->CreateImageSurface(64, 64, bd.Format, &texImage)))
		{
			error = "creating the textures or surfaces failed";
			break;
		}
		D3DLOCKED_RECT lr;
		if (FAILED(spriteTex->LockRect(0, &lr, nullptr, 0)))
		{
			error = "LockRect of the sprite texture failed";
			break;
		}
		((DWORD*)lr.pBits)[0] = 0xFFE03020;
		((DWORD*)lr.pBits)[1] = 0xFF20E030;
		((DWORD*)((unsigned char*)lr.pBits + lr.Pitch))[0] = 0xFF3020E0;
		((DWORD*)((unsigned char*)lr.pBits + lr.Pitch))[1] = 0xFFE0E0E0;
		spriteTex->UnlockRect(0);
		if (!ext->SetWorldSettings(&settings))
		{
			error = "SetWorldSettings refused";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		const float pointSize = 32.0f, pointMin = 1.0f, pointMax = 64.0f;
		DWORD pointSizeBits, pointMinBits, pointMaxBits;
		memcpy(&pointSizeBits, &pointSize, 4);
		memcpy(&pointMinBits, &pointMin, 4);
		memcpy(&pointMaxBits, &pointMax, 4);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
			{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID },
			{ D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE }, { D3DRS_WRAP0, 0 }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 },
			{ D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_POINTSCALEENABLE, FALSE }, { D3DRS_POINTSIZE, pointSizeBits },
			{ D3DRS_POINTSIZE_MIN, pointMinBits }, { D3DRS_POINTSIZE_MAX, pointMaxBits },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		auto colourStage = [&]()
		{
			dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			dev->SetTexture(0, nullptr);
			dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
		};
		auto textureStage = [&](IDirect3DBaseTexture8* tex, DWORD address)
		{
			dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
			dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
			dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
			dev->SetTextureStageState(0, D3DTSS_ADDRESSU, address);
			dev->SetTextureStageState(0, D3DTSS_ADDRESSV, address);
			dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
			dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
			dev->SetTexture(0, tex);
		};
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetPixelShader(0);
		struct CV { float x, y, z, rhw; DWORD c; };
		auto quad = [&](float x0, float y0, float x1, float y1, DWORD c)
		{
			const CV v[4] = { { x0 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, c }, { x1 - 0.5f, y0 - 0.5f, 0.5f, 1.0f, c },
				{ x0 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, c }, { x1 - 0.5f, y1 - 0.5f, 0.5f, 1.0f, c } };
			return SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(CV)));
		};
		auto picture = [&](float ox, float oy)
		{
			bool drew = quad(ox + 4, oy + 34, ox + 28, oy + 60, 0xFF806040);
			const CV t[3] = { { ox + 30.5f, oy + 1.5f, 0.5f, 1.0f, 0xFFF0F0F0 }, { ox + 38.5f, oy + 1.5f, 0.5f, 1.0f, 0xFFF0F0F0 },
				{ ox + 30.5f, oy + 29.5f, 0.5f, 1.0f, 0xFFF0F0F0 } };
			return drew && SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, t, sizeof(CV)));
		};
		colourStage();
		bool drew = true;
		dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF203040, 1.0f, 0);
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		// The point sprite
		textureStage(spriteTex, D3DTADDRESS_WRAP);
		dev->SetRenderState(D3DRS_POINTSPRITEENABLE, TRUE);
		{
			const CV p = { 32.0f, 32.0f, 0.5f, 1.0f, 0xFFFFFFFF };
			drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &p, sizeof(CV)));
		}
		dev->SetRenderState(D3DRS_POINTSPRITEENABLE, FALSE);
		// Render to the texture (no depth: it has one sample), then the texture over the back buffer
		colourStage();
		dev->SetRenderTarget(rtLevel, nullptr);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF102030, 1.0f, 0);
		drew &= picture(0.0f, 0.0f);
		dev->SetRenderTarget(bb, ds);
		dev->SetViewport(&vp);
		textureStage(rtTex, D3DTADDRESS_CLAMP);
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		struct TV { float x, y, z, rhw; DWORD c; float u, v; };
		const float u1 = 64.0f / (float)bd.Width, v1 = 64.0f / (float)bd.Height;
		const TV tq[4] = { { 63.5f, -0.5f, 0.5f, 1.0f, 0xFFFFFFFF, 0.0f, 0.0f }, { 127.5f, -0.5f, 0.5f, 1.0f, 0xFFFFFFFF, u1, 0.0f },
			{ 63.5f, 63.5f, 0.5f, 1.0f, 0xFFFFFFFF, 0.0f, v1 }, { 127.5f, 63.5f, 0.5f, 1.0f, 0xFFFFFFFF, u1, v1 } };
		drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tq, sizeof(TV)));
		// The same picture drawn directly
		colourStage();
		drew &= quad(64, 64, 128, 128, 0xFF102030);
		drew &= picture(64.0f, 64.0f);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		const RECT cap = { 0, 0, 128, 128 };
		const RECT texCap = { 0, 0, 64, 64 };
		const POINT p0 = { 0, 0 };
		const bool finalRead = SUCCEEDED(dev->CopyRects(bb, &cap, 1, finalImage, &p0));
		const bool texRead = SUCCEEDED(dev->CopyRects(rtLevel, &texCap, 1, texImage, &p0));
		if (!drew || !finalRead || !texRead)
		{
			error = !drew ? "a draw failed" : !finalRead ? "the CopyRects of the back buffer failed" : "the CopyRects of the render-target texture failed";
			break;
		}
		ok = ReadImage(finalImage, 128, 128, r.final) && ReadImage(texImage, 64, 64, r.texRead);
		if (!ok)
			error = "LockRect of an image surface failed";
		for (DWORD& c : r.final)
			c &= 0xFFFFFF;
		for (DWORD& c : r.texRead)
			c &= 0xFFFFFF;
	} while (false);
	dev->SetTexture(0, nullptr);
	RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
	ext->SetWorldSettings(&off);
	if (bb)
		dev->SetRenderTarget(bb, ds);
	SafeRelease(texImage);
	SafeRelease(finalImage);
	SafeRelease(rtLevel);
	SafeRelease(rtTex);
	SafeRelease(spriteTex);
	SafeRelease(ds);
	SafeRelease(bb);
	return ok;
}

/// The w x h block at (x, y) of an image w0 wide
static std::vector<DWORD> Crop(const std::vector<DWORD>& img, UINT w0, UINT x, UINT y, UINT w, UINT h)
{
	std::vector<DWORD> out((size_t)w * h);
	for (UINT j = 0; j < h; ++j)
		for (UINT i = 0; i < w; ++i)
			out[(size_t)j * w + i] = img[(size_t)(y + j) * w0 + x + i];
	return out;
}

// W4: render scale (RemasterWorldSettings.renderScale, docs\DX11_DESIGN.md section 0.50).
//   ext.renderscale.settings: out-of-range scales and biases, and a scale with the HDR target or an exposure, are refused.
//   ext.renderscale.state: inside a scaled World GetViewport returns the D3D8 viewport, GetWorldInfo the scaled size.
//   ext.renderscale.s2 / s15: rt_world's frame (DrawWorldScene: a pre-world quad, a Clear rectangle, quads, additive and
//     alpha blending, the heat haze's back-buffer copy drawn back with point sampling, a capture read, a write, GetFrontBuffer)
//     at s = 2 and 1.5 against the back buffer. At 2 every pixel off the steep triangle's edge must be identical (the 2 x 2
//     box of identical pixels gives the pixel back) in the readers, the final picture and the front buffer; the edge is
//     supersampled. At 1.5 (pixel edges fall inside scaled pixels) the flat areas must be identical.
//   ext.renderscale.sharpen (F2): a sharpen of -0.1, 1.5 or NaN is refused; rt_world's frame at s = 1.5 with sharpen 0.2 (the
//     game's value there): the 14 interior points identical to s = 1 (a flat area stays flat), the edges changed against the
//     plain box.
//   ext.renderscale.ui: ext.postaa's frame at s = 2 with WorldSceneDone: the overlay drawn after it inside World and the UI
//     drawn after World (x >= 64), the flat quad and the one-pixel line identical to s = 1; only the slanted edges change.
void SelfTest::TestRenderScale(IRemasterD3D11Ext* ext)
{
	char buf[768];
	const RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO };
	{
		RemasterWorldSettings bad = off;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		int accepted = 0;
		bad.renderScale = 0.5f;
		accepted += ext->SetWorldSettings(&bad) ? 1 : 0;
		bad.renderScale = 2.5f;
		accepted += ext->SetWorldSettings(&bad) ? 1 : 0;
		bad.renderScale = nan;
		accepted += ext->SetWorldSettings(&bad) ? 1 : 0;
		bad.renderScale = 2.0f;
		bad.lodBias = 5.0f;
		accepted += ext->SetWorldSettings(&bad) ? 1 : 0;
		bad.lodBias = -1.0f;
		bad.target = REMASTER_WORLD_TARGET_HDR;
		accepted += ext->SetWorldSettings(&bad) ? 1 : 0;
		bad.target = REMASTER_WORLD_TARGET_BACKBUFFER;
		bad.exposure = 0.5f;
		accepted += ext->SetWorldSettings(&bad) ? 1 : 0;
		ext->SetWorldSettings(&off);
		if (accepted)
			m_report.Fail("ext.renderscale.settings", std::to_string(accepted) + " of 6 wrong settings accepted");
		else
			m_report.Line("ext.renderscale.settings", "scale 0.5, 2.5, NaN, LOD bias 5, a scale with the HDR target and with exposure 0.5 refused");
	}

	IDirect3DSurface8* bb = nullptr;
	D3DSURFACE_DESC bd = {};
	if (FAILED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
	{
		m_report.Fail("ext.renderscale", "GetBackBuffer failed");
		return;
	}
	bb->GetDesc(&bd);
	const bool msaa = bd.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES;
	const int samples = msaa ? (int)bd.MultiSampleType : 1;
	RemasterWorldSettings s2 = off;
	s2.renderScale = 2.0f;
	s2.lodBias = -1.0f;
	RemasterWorldSettings s15 = off;
	s15.renderScale = 1.5f;
	s15.lodBias = -0.585f;

	// The D3D8 state the game reads back is never scaled; the world target is.
	{
		IDirect3DSurface8* ds = nullptr;
		if (FAILED(m_dev->GetDepthStencilSurface(&ds)))
			ds = nullptr;
		ext->SetWorldSettings(&s2);
		m_dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 10, 20, 100, 50, 0.25f, 0.75f };
		m_dev->SetViewport(&vp);
		m_dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		D3DVIEWPORT8 got = {};
		m_dev->GetViewport(&got);
		RemasterWorldInfo wi = {};
		wi.size = sizeof(wi);
		ext->GetWorldInfo(&wi);
		ext->WorldSceneDone();
		RemasterWorldInfo after = {};
		after.size = sizeof(after);
		ext->GetWorldInfo(&after);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		m_dev->EndScene();
		ext->SetWorldSettings(&off);
		const D3DVIEWPORT8 full = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		m_dev->SetViewport(&full);
		SafeRelease(ds);
		const bool vpOk = memcmp(&got, &vp, sizeof(vp)) == 0;
		const bool infoOk = wi.active && wi.width == bd.Width * 2 && wi.height == bd.Height * 2 && wi.samples == (UINT)samples && !after.active;
		snprintf(buf, sizeof(buf), "%s (inside the scaled World GetViewport %lu,%lu %lux%lu z %g..%g; the world %ux%u, %u sample(s), active %d, after WorldSceneDone active %d)",
			vpOk && infoOk ? "pass" : "FAIL", (unsigned long)got.X, (unsigned long)got.Y, (unsigned long)got.Width, (unsigned long)got.Height, got.MinZ, got.MaxZ,
			wi.width, wi.height, wi.samples, (int)wi.active, (int)after.active);
		if (vpOk && infoOk)
			m_report.Line("ext.renderscale.state", buf);
		else
			m_report.Fail("ext.renderscale.state", buf);
	}
	SafeRelease(bb);

	const UINT sw = m_mode.Width, sh = m_mode.Height;
	WorldSceneResult plain, r2, r15;
	std::string error;
	bool ok = DrawWorldScene(m_dev, ext, off, sw, sh, plain, error);
	ok = ok && DrawWorldScene(m_dev, ext, s2, sw, sh, r2, error);
	ok = ok && DrawWorldScene(m_dev, ext, s15, sw, sh, r15, error);
	if (!ok)
	{
		m_report.Fail("ext.renderscale", error);
		return;
	}
	auto px = [](const std::vector<DWORD>& img, UINT w, UINT x, UINT y) { return img[(size_t)y * w + x] & 0xFFFFFF; };
	// The steep triangle (x 31..38, y 2..29) and its copy through the heat haze (64 px to the right)
	const std::vector<RECT> edge = { { 29, 0, 41, 31 }, { 93, 0, 105, 31 } };
	const std::vector<RECT> none;
	{
		DWORD m1, m2, m3, m4, mEdge;
		const size_t d1 = CountDiff(plain.haze, r2.haze, 64, edge, m1), d2 = CountDiff(plain.capture, r2.capture, 128, edge, m2);
		const size_t d3 = CountDiff(plain.final, r2.final, 128, edge, m3), d4 = CountDiff(plain.front, r2.front, sw, none, m4);
		const size_t d3all = CountDiff(plain.final, r2.final, 128, none, mEdge);
		const bool infoOk = r2.inside.active && r2.inside.width == 2 * bd.Width && r2.inside.height == 2 * bd.Height
			&& r2.after.backBufferReads - r2.inside.backBufferReads >= 2 && !r2.after.active;
		// Without MSAA the supersampled edge must differ from the 1x edge
		const bool pass = d1 + d2 + d3 == 0 && d4 == d3all && infoOk && (msaa || d3all > 0);
		snprintf(buf, sizeof(buf), "%s (%d sample(s); off the triangle's edge pixels differing from s = 1: heat-haze read %u, capture read %u, final %u (max %lu); "
			"the edge %u px (max %lu); front buffer %u = the final's %u; the world %ux%u, %llu reads converted)", pass ? "pass" : "FAIL", samples, (unsigned)d1,
			(unsigned)d2, (unsigned)d3, (unsigned long)(std::max)((std::max)(m1, m2), m3), (unsigned)d3all, (unsigned long)mEdge, (unsigned)d4, (unsigned)d3all,
			r2.inside.width, r2.inside.height, r2.after.backBufferReads - r2.inside.backBufferReads);
		if (pass)
			m_report.Line("ext.renderscale.s2", buf);
		else
			m_report.Fail("ext.renderscale.s2", buf);
	}
	{
		// Interior points: the pre-world quad, the Clear rectangle, quad A, the additive pair, 50% black over it, the heat haze's
		// copy, the written pattern, and the same points in the capture read inside World.
		const UINT pts[][2] = { { 20, 26 }, { 50, 10 }, { 16, 50 }, { 55, 50 }, { 40, 50 }, { 64 + 16, 50 }, { 10, 10 }, { 13, 13 } };
		int bad = 0;
		for (const auto& p : pts)
		{
			bad += px(plain.final, 128, p[0], p[1]) != px(r15.final, 128, p[0], p[1]) ? 1 : 0;
			if (p[0] < 64)
				bad += px(plain.haze, 64, p[0], p[1]) != px(r15.haze, 64, p[0], p[1]) ? 1 : 0;
		}
		DWORD m3;
		const size_t d3 = CountDiff(plain.final, r15.final, 128, none, m3);
		const bool sizeOk = r15.inside.active && r15.inside.width == (UINT)floor(bd.Width * 1.5 + 0.5) && r15.inside.height == (UINT)floor(bd.Height * 1.5 + 0.5);
		const bool pass = bad == 0 && sizeOk;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); %d of 14 interior points differ from s = 1; %u px of the frame differ (max %lu: edges that fall inside scaled pixels); "
			"the world %ux%u)", pass ? "pass" : "FAIL", samples, bad, (unsigned)d3, (unsigned long)m3, r15.inside.width, r15.inside.height);
		if (pass)
			m_report.Line("ext.renderscale.s15", buf);
		else
			m_report.Fail("ext.renderscale.s15", buf);
	}
	{
		// F2: the downsample's sharpen (RemasterWorldSettings.sharpen)
		RemasterWorldSettings wrong = s15;
		int accepted = 0;
		wrong.sharpen = -0.1f;
		accepted += ext->SetWorldSettings(&wrong) ? 1 : 0;
		wrong.sharpen = 1.5f;
		accepted += ext->SetWorldSettings(&wrong) ? 1 : 0;
		wrong.sharpen = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetWorldSettings(&wrong) ? 1 : 0;
		ext->SetWorldSettings(&off);
		RemasterWorldSettings sharp = s15;
		sharp.sharpen = 0.2f;
		WorldSceneResult rs;
		if (!DrawWorldScene(m_dev, ext, sharp, sw, sh, rs, error))
		{
			m_report.Fail("ext.renderscale.sharpen", error);
			return;
		}
		const UINT pts[][2] = { { 20, 26 }, { 50, 10 }, { 16, 50 }, { 55, 50 }, { 40, 50 }, { 64 + 16, 50 }, { 10, 10 }, { 13, 13 } };
		int moved = 0;
		for (const auto& p : pts)
		{
			moved += px(plain.final, 128, p[0], p[1]) != px(rs.final, 128, p[0], p[1]) ? 1 : 0;
			if (p[0] < 64)
				moved += px(plain.haze, 64, p[0], p[1]) != px(rs.haze, 64, p[0], p[1]) ? 1 : 0;
		}
		DWORD mBox, mPlain;
		const size_t vsBox = CountDiff(r15.final, rs.final, 128, none, mBox), vsPlain = CountDiff(plain.final, rs.final, 128, none, mPlain);
		const bool pass = accepted == 0 && moved == 0 && vsBox > 0;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); %d of 3 wrong sharpen values accepted; s = 1.5 with sharpen 0.2: %d of 14 interior points differ from s = 1; "
			"%u px changed against the plain box (max %lu), %u px differ from s = 1 (max %lu))", pass ? "pass" : "FAIL", samples, accepted, moved, (unsigned)vsBox,
			(unsigned long)mBox, (unsigned)vsPlain, (unsigned long)mPlain);
		if (pass)
			m_report.Line("ext.renderscale.sharpen", buf);
		else
			m_report.Fail("ext.renderscale.sharpen", buf);
	}
	{
		std::vector<DWORD> uiOff, uiS2;
		ok = DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, true, uiOff, error);
		ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, true, uiS2, error, &s2);
		if (!ok)
		{
			m_report.Fail("ext.renderscale.ui", error);
			return;
		}
		// The steep triangle (x 31..38, y 2..29) and the shallow edge (y 39..46) are the slanted edges
		const std::vector<RECT> slanted = { { 29, 0, 41, 31 }, { 0, 37, 64, 49 } };
		const std::vector<RECT> world = { { 0, 0, 64, 64 } };
		DWORD mRest, mUi, mAll;
		const size_t rest = CountDiff(uiOff, uiS2, 128, slanted, mRest), ui = CountDiff(uiOff, uiS2, 128, world, mUi);
		const size_t all = CountDiff(uiOff, uiS2, 128, none, mAll);
		const bool pass = rest == 0 && ui == 0 && (msaa || all > 0);
		snprintf(buf, sizeof(buf), "%s (%d sample(s): the overlay after WorldSceneDone and the UI after World (x >= 64) %u px differ; off the slanted edges %u px "
			"(the flat quad, the one-pixel line, the clear colour); the slanted edges %u px changed (max %lu))", pass ? "pass" : "FAIL", samples, (unsigned)ui,
			(unsigned)rest, (unsigned)all, (unsigned long)mAll);
		if (pass)
			m_report.Line("ext.renderscale.ui", buf);
		else
			m_report.Fail("ext.renderscale.ui", buf);
	}
	{
		// G61: a point sprite's texture coordinates in the scaled world (its square in the target's pixels); G59: a render-target
		// texture of the back buffer's size drawn into inside the scaled world has the scaled world's resolution.
		ScaleTwinSceneResult t1, t2, t15;
		ok = DrawScaleTwinScene(m_dev, ext, off, t1, error);
		ok = ok && DrawScaleTwinScene(m_dev, ext, s2, t2, error);
		ok = ok && DrawScaleTwinScene(m_dev, ext, s15, t15, error);
		if (!ok)
		{
			m_report.Fail("ext.renderscale.sprite", error);
			return;
		}
		// The sprite (x, y 0..63): every pixel off its outer edges (16, 48) and the texel boundary (32) the same as at s = 1, where
		// a scaled pixel covers part of a window pixel; at s = 1 the four quadrants are the texture's four texels.
		const std::vector<RECT> spriteSkip = { { 64, 0, 128, 128 }, { 0, 64, 64, 128 }, { 15, 0, 18, 64 }, { 31, 0, 34, 64 }, { 47, 0, 50, 64 },
			{ 0, 15, 64, 18 }, { 0, 31, 64, 34 }, { 0, 47, 64, 50 } };
		DWORD mS2, mS15, mAll;
		const size_t dS2 = CountDiff(t1.final, t2.final, 128, spriteSkip, mS2), dS15 = CountDiff(t1.final, t15.final, 128, spriteSkip, mS15);
		const std::vector<RECT> spriteOnly = { { 64, 0, 128, 128 }, { 0, 64, 64, 128 } };
		const size_t dAll = CountDiff(t1.final, t2.final, 128, spriteOnly, mAll);
		const bool quadrants = px(t1.final, 128, 24, 24) == 0xE03020 && px(t1.final, 128, 40, 24) == 0x20E030 && px(t1.final, 128, 24, 40) == 0x3020E0
			&& px(t1.final, 128, 40, 40) == 0xE0E0E0 && px(t2.final, 128, 40, 24) == 0x20E030 && px(t2.final, 128, 24, 40) == 0x3020E0;
		const bool pass = dS2 == 0 && dS15 == 0 && quadrants;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); a 32-pixel point sprite of a 2 x 2 texture: off its edges and texel boundary %u px differ from s = 1 at "
			"s = 2 (max %lu), %u at s = 1.5 (max %lu); with them %u px at s = 2 (max %lu); quadrants at s = 1 %06lX %06lX %06lX %06lX, at s = 2 %06lX %06lX "
			"%06lX %06lX)", pass ? "pass" : "FAIL", samples, (unsigned)dS2, (unsigned long)mS2, (unsigned)dS15, (unsigned long)mS15, (unsigned)dAll,
			(unsigned long)mAll, (unsigned long)px(t1.final, 128, 24, 24), (unsigned long)px(t1.final, 128, 40, 24), (unsigned long)px(t1.final, 128, 24, 40),
			(unsigned long)px(t1.final, 128, 40, 40), (unsigned long)px(t2.final, 128, 24, 24), (unsigned long)px(t2.final, 128, 40, 24),
			(unsigned long)px(t2.final, 128, 24, 40), (unsigned long)px(t2.final, 128, 40, 40));
		if (pass)
			m_report.Line("ext.renderscale.sprite", buf);
		else
			m_report.Fail("ext.renderscale.sprite", buf);

		// The render-target texture: its picture over the back buffer (x 64..127, y 0..63) against the same drawn directly (y 64..127)
		auto viaTexture = [&](const ScaleTwinSceneResult& r) { return Crop(r.final, 128, 64, 0, 64, 64); };
		auto direct = [&](const ScaleTwinSceneResult& r) { return Crop(r.final, 128, 64, 64, 64, 64); };
		const std::vector<RECT> triEdge = { { 29, 0, 41, 31 } };
		DWORD m1, m2, m15, mE, mR1, mR2, mR15, mF;
		// Without MSAA the texture's picture is the direct one at every scale (the texture is drawn at the scaled world's size);
		// with MSAA the back buffer's edges are multisampled and the texture's are not, so only the flat pixels compare.
		const std::vector<RECT>& cmpSkip = msaa ? triEdge : none;
		const size_t d1 = CountDiff(viaTexture(t1), direct(t1), 64, cmpSkip, m1), d2 = CountDiff(viaTexture(t2), direct(t2), 64, cmpSkip, m2);
		const size_t d15 = CountDiff(viaTexture(t15), direct(t15), 64, cmpSkip, m15);
		// At s = 2 the texture's triangle edge is supersampled: it differs from s = 1's, and the flat pixels do not
		const size_t edge2 = CountDiff(viaTexture(t1), viaTexture(t2), 64, none, mE), flat2 = CountDiff(viaTexture(t1), viaTexture(t2), 64, triEdge, mF);
		// The texture read back after World is the picture it showed (its twin downsampled into it)
		const size_t r1 = CountDiff(t1.texRead, viaTexture(t1), 64, none, mR1, 1), r2 = CountDiff(t2.texRead, viaTexture(t2), 64, none, mR2, 1);
		const size_t r15 = CountDiff(t15.texRead, viaTexture(t15), 64, none, mR15, 1);
		const bool drewRtt = px(t1.final, 128, 64 + 50, 2) == 0x102030 && px(t1.final, 128, 64 + 32, 4) == 0xF0F0F0 && px(t1.final, 128, 64 + 10, 40) == 0x806040;
		const bool passRtt = d1 == 0 && d2 == 0 && d15 == 0 && edge2 > 0 && flat2 == 0 && r1 == 0 && r2 == 0 && r15 == 0 && drewRtt;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); the texture's picture against the same drawn directly, %s: %u / %u / %u px differ at s = 1 / 2 / 1.5 "
			"(max %lu / %lu / %lu); at s = 2 against s = 1: the triangle's edge %u px changed (max %lu), elsewhere %u px; the texture read back after World "
			"against its picture: %u / %u / %u px differ by more than 1 (max %lu / %lu / %lu); drawn %d)", passRtt ? "pass" : "FAIL", samples,
			msaa ? "off the triangle's edge" : "everywhere", (unsigned)d1, (unsigned)d2, (unsigned)d15, (unsigned long)m1, (unsigned long)m2, (unsigned long)m15,
			(unsigned)edge2, (unsigned long)mE, (unsigned)flat2, (unsigned)r1, (unsigned)r2, (unsigned)r15, (unsigned long)mR1, (unsigned long)mR2,
			(unsigned long)mR15, (int)drewRtt);
		if (passRtt)
			m_report.Line("ext.renderscale.rtt", buf);
		else
			m_report.Fail("ext.renderscale.rtt", buf);
	}
}

// F3 chunk 2 (docs\DX11_DESIGN.md sections 0.64 and 0.65): one frame of grey ramps drawn into the world (the HDR world target
// with a curve), read back after the frame (128 x 24, RGB). Six rows of 4 pixels: row r runs from L = 0.5 + 0.5 r on the left to
// L + 0.5 on the right (0.5 / 128 = 1 / 256 per pixel, less than one 8-bit level), made of n = ceil(L + 0.5) additive draws of
// a horizontal gradient (each at most 1), so the float target holds 0.5 .. 3.5 over the six rows. WorldSceneDone ends the
// scene; nothing is drawn after it.
static bool DrawRampScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, const RemasterWorldSettings& world, const RemasterHdrSettings& hdr,
	std::vector<DWORD>& out, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			error = "GetBackBuffer failed";
			break;
		}
		if (FAILED(dev->GetDepthStencilSurface(&ds)))
			ds = nullptr;
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (bd.Width < 128 || bd.Height < 64 || FAILED(dev->CreateImageSurface(128, 24, bd.Format, &image)))
		{
			error = "the back buffer is smaller than 128 x 64, or creating the image surface failed";
			break;
		}
		if (!ext->SetHdrSettings(&hdr) || !ext->SetWorldSettings(&world))
		{
			error = "SetHdrSettings or SetWorldSettings refused";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
			{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID },
			{ D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE }, { D3DRS_WRAP0, 0 }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 },
			{ D3DRS_POINTSPRITEENABLE, FALSE },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
		struct CV { float x, y, z, rhw; DWORD c; };
		auto grey = [](double v) { const DWORD g = (DWORD)floor(v * 255.0 + 0.5); return 0xFF000000u | (g << 16) | (g << 8) | g; };
		bool drew = true;
		dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		for (int r = 0; r < 6; ++r)
		{
			const double lo = 0.5 + 0.5 * r, hi = lo + 0.5;
			const int n = (int)ceil(hi);
			const float y0 = (float)(r * 4) - 0.5f, y1 = y0 + 4.0f;
			const CV v[4] = { { -0.5f, y0, 0.5f, 1.0f, grey(lo / n) }, { 127.5f, y0, 0.5f, 1.0f, grey(hi / n) },
				{ -0.5f, y1, 0.5f, 1.0f, grey(lo / n) }, { 127.5f, y1, 0.5f, 1.0f, grey(hi / n) } };
			for (int i = 0; i < n; ++i)
			{
				dev->SetRenderState(D3DRS_ALPHABLENDENABLE, i > 0 ? TRUE : FALSE);
				dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
				dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
				drew &= SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(CV)));
			}
		}
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		ext->WorldSceneDone();
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		const RECT cap = { 0, 0, 128, 24 };
		const POINT p0 = { 0, 0 };
		const bool read = SUCCEEDED(dev->CopyRects(bb, &cap, 1, image, &p0));
		if (!drew || !read)
		{
			error = !drew ? "a draw failed" : "the CopyRects of the back buffer failed";
			break;
		}
		ok = ReadImage(image, 128, 24, out);
		if (!ok)
			error = "LockRect of the image surface failed";
		for (DWORD& c : out)
			c &= 0xFFFFFF;
	} while (false);
	const RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO };
	ext->SetWorldSettings(&off);
	const RemasterHdrSettings hdrDefault = { sizeof(RemasterHdrSettings), 1.0f, 0.85f, 2.5f };
	ext->SetHdrSettings(&hdrDefault);
	SafeRelease(image);
	SafeRelease(ds);
	SafeRelease(bb);
	return ok;
}

// F3 chunk 2: tone mapping (RemasterWorldSettings.tonemap, RemasterHdrSettings; extension version 9).
//   ext.hdr.settings: a wrong size, a strength, knee or white point out of range, NaN, a bloom and a colour grade out of 0..1 are refused;
//     a curve with the 8-bit target and HDR with a render scale and no curve too; the frame drawn after them uses the defaults.
//   ext.tonemap.off: ext.postaa's frame with the HDR target and the neutral tonemap: WorldSceneDone changes nothing (0 px against
//     the same frame without it, i.e. rt_world.hdr's write-back at World's end).
//   ext.tonemap.aces: the ramp frame (DrawRampScene) through ACES (K 0.85, W 2.5) against the plain clamp at WorldSceneDone:
//     every pixel the clamp shows below K identical; along the ramp monotone, no step above 1 level, below 255 up to
//     W - 0.3 and 255 above W, C1 at K (the 8 pixels after K gain within 2 levels of the 8 before); strength 0 identical to the clamp everywhere.
//   ext.tonemap.ui: ext.postaa's frame with ACES (and with the clamp) and WorldSceneDone: the overlay drawn after it inside World
//     and the UI drawn after World (x >= 64) identical to the frame without the HDR target (0 px).
void SelfTest::TestTonemap(IRemasterD3D11Ext* ext)
{
	char buf[768];
	const RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO };
	RemasterWorldSettings hdrNeutral = off;
	hdrNeutral.target = REMASTER_WORLD_TARGET_HDR;
	RemasterWorldSettings clamp = hdrNeutral;
	clamp.tonemap = REMASTER_TONEMAP_CLAMP;
	RemasterWorldSettings aces = hdrNeutral;
	aces.tonemap = REMASTER_TONEMAP_ACES;
	const RemasterHdrSettings hdrDefault = { sizeof(RemasterHdrSettings), 1.0f, 0.85f, 2.5f };
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		int accepted = 0;
		RemasterHdrSettings bad = hdrDefault;
		bad.size = 8;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = hdrDefault;
		bad.tonemapStrength = 1.5f;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = hdrDefault;
		bad.tonemapStrength = nan;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = hdrDefault;
		bad.knee = 0.3f;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = hdrDefault;
		bad.whitePoint = 1.0f;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = hdrDefault;
		bad.bloom = 1;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = hdrDefault;
		bad.grade = 7.0f;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		RemasterWorldSettings wrong = aces;
		wrong.target = REMASTER_WORLD_TARGET_LDR;
		accepted += ext->SetWorldSettings(&wrong) ? 1 : 0;
		wrong = hdrNeutral;
		wrong.renderScale = 2.0f;
		wrong.lodBias = -1.0f;
		accepted += ext->SetWorldSettings(&wrong) ? 1 : 0;
		wrong.tonemap = REMASTER_TONEMAP_COUNT;
		accepted += ext->SetWorldSettings(&wrong) ? 1 : 0;
		const BOOL goodOk = ext->SetHdrSettings(&hdrDefault);
		ext->SetWorldSettings(&off);
		if (accepted || !goodOk)
			m_report.Fail("ext.hdr.settings", std::to_string(accepted) + " of 10 wrong settings accepted" + (goodOk ? "" : "; the defaults refused"));
		else
			m_report.Line("ext.hdr.settings", "wrong size, strength 1.5 and NaN, knee 0.3, white point 1, a bloom, a colour grade of 7, a curve with the LDR target, "
				"HDR with a render scale and no curve and an unknown tonemap refused; the defaults accepted");
	}

	IDirect3DSurface8* bb = nullptr;
	D3DSURFACE_DESC bd = {};
	if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
	{
		bb->GetDesc(&bd);
		bb->Release();
	}
	const bool msaa = bd.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES;
	const int samples = msaa ? (int)bd.MultiSampleType : 1;
	std::string error;
	const std::vector<RECT> none;
	{
		std::vector<DWORD> plain, done;
		bool ok = DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, false, plain, error, &hdrNeutral);
		ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, true, done, error, &hdrNeutral);
		if (!ok)
		{
			m_report.Fail("ext.tonemap.off", error);
			return;
		}
		DWORD m = 0;
		const size_t n = CountDiff(plain, done, 128, none, m);
		snprintf(buf, sizeof(buf), "%s (%d sample(s): the HDR target with the neutral tonemap, WorldSceneDone against none: %u px differ, max %lu)",
			n == 0 ? "identical" : "DIFFERENT", samples, (unsigned)n, (unsigned long)m);
		if (n == 0)
			m_report.Line("ext.tonemap.off", buf);
		else
			m_report.Fail("ext.tonemap.off", buf);
	}
	{
		std::vector<DWORD> rc, ra, r0;
		RemasterHdrSettings zero = hdrDefault;
		zero.tonemapStrength = 0.0f;
		bool ok = DrawRampScene(m_dev, ext, clamp, hdrDefault, rc, error);
		ok = ok && DrawRampScene(m_dev, ext, aces, hdrDefault, ra, error);
		ok = ok && DrawRampScene(m_dev, ext, aces, zero, r0, error);
		if (!ok)
		{
			m_report.Fail("ext.tonemap.aces", error);
			return;
		}
		const double k = 0.85, w = 2.5;
		const int kLevel = (int)floor(k * 255.0);	// 216
		size_t belowKDiff = 0, nonMono = 0, bigSteps = 0, whiteEarly = 0, notWhiteLate = 0, notGrey = 0;
		int prevLast = -1, kIndex = -1;
		std::vector<int> seq;	// the ramp's output (red) in order of the input
		for (int r = 0; r < 6; ++r)
		{
			const int y = r * 4 + 2;
			for (int x = 0; x < 128; ++x)
			{
				const DWORD c = rc[(size_t)y * 128 + x], a = ra[(size_t)y * 128 + x];
				const int cl = (int)(c & 0xFF), av = (int)(a & 0xFF);
				if (((a >> 16) & 0xFF) != (a & 0xFF) || ((a >> 8) & 0xFF) != (a & 0xFF))
					++notGrey;
				if (cl < kLevel && a != c)
					++belowKDiff;
				const double v = 0.5 + 0.5 * r + 0.5 * (x + 0.5) / 128.0;	// the input, within the vertex colours' 8-bit rounding
				if (v < w - 0.3 && av >= 255)
					++whiteEarly;
				if (v > w + 0.03 && av != 255)
					++notWhiteLate;
				if (kIndex < 0 && cl >= kLevel)
					kIndex = (int)seq.size();
				if (x > 0)
				{
					const int prev = seq.back();
					nonMono += av < prev ? 1 : 0;
					bigSteps += av - prev > 1 ? 1 : 0;
				}
				else if (prevLast >= 0 && av < prevLast - 1)
				{
					++nonMono;	// across rows the vertex colours' rounding allows one level
				}
				seq.push_back(av);
			}
			prevLast = seq.back();
		}
		int gainBefore = 0, gainAfter = 0;
		if (kIndex >= 8 && kIndex + 8 < (int)seq.size())
		{
			gainBefore = seq[kIndex] - seq[kIndex - 8];
			gainAfter = seq[kIndex + 8] - seq[kIndex];
		}
		DWORD m0 = 0;
		const size_t zeroDiff = CountDiff(rc, r0, 128, none, m0);
		const bool c1 = kIndex >= 8 && gainAfter >= gainBefore - 2 && gainAfter > 0;
		const bool pass = belowKDiff == 0 && nonMono == 0 && bigSteps == 0 && whiteEarly == 0 && notWhiteLate == 0 && notGrey == 0 && c1 && zeroDiff == 0;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); ramp 0.5..3.5, K 0.85, W 2.5: below K %u px differ from the clamp; along the ramp %u decreases, %u steps "
			"above 1 level, %u px white below W - 0.3, %u not white above W, %u not grey; at K (%d) 8 px gain %d before, %d after; at 1.0 %d, 1.5 %d, 2.0 %d; "
			"strength 0 against the clamp %u px)", pass ? "pass" : "FAIL", samples, (unsigned)belowKDiff, (unsigned)nonMono, (unsigned)bigSteps,
			(unsigned)whiteEarly, (unsigned)notWhiteLate, (unsigned)notGrey, kIndex >= 0 && kIndex < (int)seq.size() ? seq[kIndex] : -1, gainBefore, gainAfter,
			seq.size() > 127 ? seq[127] : -1, seq.size() > 255 ? seq[255] : -1, seq.size() > 383 ? seq[383] : -1, (unsigned)zeroDiff);
		if (pass)
			m_report.Line("ext.tonemap.aces", buf);
		else
			m_report.Fail("ext.tonemap.aces", buf);
	}
	{
		// Look track (version 21): the colour grade after the curve. The clamp's ramp (grade 0) against the same ramp with grade 0.5
		// and 1: every pixel must be the CPU's grade of the grade-0 pixel (within 2 levels), the ramp stays monotonic, the grade
		// warms (red above blue in the mid-tones and highlights) and darkens the darkest tones; a grade of 0 changes nothing.
		std::vector<DWORD> g0, gh, g1;
		RemasterHdrSettings half = hdrDefault, full = hdrDefault;
		half.grade = 0.5f;
		full.grade = 1.0f;
		bool ok = DrawRampScene(m_dev, ext, clamp, hdrDefault, g0, error);
		ok = ok && DrawRampScene(m_dev, ext, clamp, half, gh, error);
		ok = ok && DrawRampScene(m_dev, ext, clamp, full, g1, error);
		ext->SetHdrSettings(&hdrDefault);
		if (!ok)
		{
			m_report.Fail("ext.grade.ramp", error);
			return;
		}
		auto gradeCpu = [](float c[3], float s)
		{
			for (int i = 0; i < 3; ++i)
				c[i] = (std::min)((std::max)(c[i], 0.0f), 1.0f);
			const float k = 0.55f * s;
			for (int i = 0; i < 3; ++i)
				c[i] = c[i] + k * c[i] * (1.0f - c[i]) * (2.0f * c[i] - 1.0f);
			const float y0 = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
			const float dark = (std::min)((std::max)(1.0f - y0 / 0.45f, 0.0f), 1.0f);
			for (int i = 0; i < 3; ++i)
				c[i] *= 1.0f - 0.22f * s * dark * dark;
			const float y1 = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
			float t = (std::min)((std::max)((y1 - 0.1f) / 0.6f, 0.0f), 1.0f);
			const float warmW = t * t * (3.0f - 2.0f * t);
			c[0] *= 1.0f + 0.07f * s * warmW;
			c[1] *= 1.0f + 0.015f * s * warmW;
			c[2] *= 1.0f - 0.09f * s * warmW + 0.02f * s * dark;
			const float y2 = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
			for (int i = 0; i < 3; ++i)
				c[i] = (std::min)((std::max)(y2 + (c[i] - y2) * (1.0f + 0.18f * s), 0.0f), 1.0f);
		};
		size_t off = 0, nonMono = 0, notWarm = 0, notDarker = 0, mids = 0;
		int maxOff = 0;
		const std::vector<DWORD>* graded[2] = { &gh, &g1 };
		const float strengths[2] = { 0.5f, 1.0f };
		for (int gi = 0; gi < 2; ++gi)
		{
			int prev = -1;
			for (int x = 0; x < 128; ++x)
			{
				for (int r = 0; r < 6; ++r)
				{
					const size_t i = (size_t)(r * 4 + 2) * 128 + x;
					const DWORD a = g0[i], b = (*graded[gi])[i];
					float c[3] = { ((a >> 16) & 0xFF) / 255.0f, ((a >> 8) & 0xFF) / 255.0f, (a & 0xFF) / 255.0f };
					gradeCpu(c, strengths[gi]);
					const int got[3] = { (int)((b >> 16) & 0xFF), (int)((b >> 8) & 0xFF), (int)(b & 0xFF) };
					for (int ch = 0; ch < 3; ++ch)
					{
						const int d = abs(got[ch] - (int)floorf(c[ch] * 255.0f + 0.5f));
						maxOff = (std::max)(maxOff, d);
						off += d > 2 ? 1 : 0;
					}
					if (r == 0)
					{
						nonMono += got[1] < prev - 1 ? 1 : 0;	// the first row (0.5..1.0) in order of the input
						prev = got[1];
						const int in = (int)(a & 0xFF);
						if (gi == 1 && in >= 140 && in <= 250)
						{
							++mids;
							notWarm += got[0] <= got[2] ? 1 : 0;
						}
					}
				}
			}
		}
		// the darkest tones: a CPU check that the grade lowers a dark grey (the ramp starts at 0.5, above the shadows)
		{
			float c[3] = { 0.2f, 0.2f, 0.2f };
			gradeCpu(c, 1.0f);
			notDarker = (c[0] + c[1] + c[2]) / 3.0f < 0.2f ? 0 : 1;
		}
		const bool pass = off == 0 && nonMono == 0 && notWarm == 0 && mids > 0 && notDarker == 0;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); the clamp's ramp graded at 0.5 and 1 against the CPU's grade of the ungraded pixel: %u channels off by "
			"more than 2 levels (max %d); %u decreases along 0.5..1.0; %u of %u mid-tone pixels not warm (red <= blue) at 1; a dark grey 0.2 %s)",
			pass ? "pass" : "FAIL", samples, (unsigned)off, maxOff, (unsigned)nonMono, (unsigned)notWarm, (unsigned)mids,
			notDarker ? "NOT darkened" : "darkened");
		if (pass)
			m_report.Line("ext.grade.ramp", buf);
		else
			m_report.Fail("ext.grade.ramp", buf);
	}
	{
		std::vector<DWORD> plain, withAces, withClamp, fallback;
		bool ok = DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, true, plain, error);
		ok = ok && ext->SetHdrSettings(&hdrDefault);
		ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, true, withAces, error, &aces);
		ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, true, withClamp, error, &clamp);
		ok = ok && DrawPostScene(m_dev, ext, REMASTER_POST_AA_OFF, false, fallback, error, &aces);
		if (!ok)
		{
			m_report.Fail("ext.tonemap.ui", error.empty() ? std::string("SetHdrSettings refused") : error);
			return;
		}
		const std::vector<RECT> world = { { 0, 0, 64, 64 } };
		DWORD mA, mC, mSA, mF;
		const size_t uiA = CountDiff(plain, withAces, 128, world, mA), uiC = CountDiff(plain, withClamp, 128, world, mC);
		const size_t sceneA = CountDiff(plain, withAces, 128, none, mSA), overlayF = CountDiff(plain, fallback, 128, world, mF);
		const bool pass = uiA == 0 && uiC == 0;
		snprintf(buf, sizeof(buf), "%s (%d sample(s): the overlay after WorldSceneDone and the UI after World (x >= 64) differ from the frame without the HDR "
			"target by %u px with ACES, %u px with the clamp; the scene %u px changed by ACES (max %lu); without WorldSceneDone (World's end) the overlay %u px)",
			pass ? "pass" : "FAIL", samples, (unsigned)uiA, (unsigned)uiC, (unsigned)sceneA, (unsigned long)mSA, (unsigned)overlayF);
		if (pass)
			m_report.Line("ext.tonemap.ui", buf);
		else
			m_report.Fail("ext.tonemap.ui", buf);
	}
}

// F3 chunk 3 (docs\DX11_DESIGN.md section 0.66): one frame for the bloom, read back after the frame (256 x 256, RGB). Cleared to
// dark grey; in World: a quad at 0.9 (8..40 x 8..40, below the threshold 1) and a quad at 3.0 (three additive white draws;
// 160..192 x 160..192); WorldSceneDone; an opaque overlay inside World after it (196..228 x 168..184); World ends; an opaque UI
// quad after it (130..156 x 200..230).
static const RECT kBloomHot = { 160, 160, 192, 192 };
static const RECT kBloomOverlay = { 196, 168, 228, 184 };
static const RECT kBloomUi = { 130, 200, 156, 230 };
static bool DrawBloomScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, const RemasterWorldSettings& world, const RemasterHdrSettings& hdr,
	std::vector<DWORD>& out, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
		{
			error = "GetBackBuffer failed";
			break;
		}
		if (FAILED(dev->GetDepthStencilSurface(&ds)))
			ds = nullptr;
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (bd.Width < 256 || bd.Height < 256 || FAILED(dev->CreateImageSurface(256, 256, bd.Format, &image)))
		{
			error = "the back buffer is smaller than 256 x 256, or creating the image surface failed";
			break;
		}
		if (!ext->SetHdrSettings(&hdr) || !ext->SetWorldSettings(&world))
		{
			error = "SetHdrSettings or SetWorldSettings refused";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
			{ D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_DITHERENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_FILLMODE, D3DFILL_SOLID },
			{ D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CLIPPING, TRUE }, { D3DRS_WRAP0, 0 }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 },
			{ D3DRS_POINTSPRITEENABLE, FALSE },
		};
		for (const auto& r : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)r[0], r[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
		struct CV { float x, y, z, rhw; DWORD c; };
		auto quad = [&](const RECT& r, DWORD c)
		{
			const float x0 = (float)r.left - 0.5f, y0 = (float)r.top - 0.5f, x1 = (float)r.right - 0.5f, y1 = (float)r.bottom - 0.5f;
			const CV v[4] = { { x0, y0, 0.5f, 1.0f, c }, { x1, y0, 0.5f, 1.0f, c }, { x0, y1, 0.5f, 1.0f, c }, { x1, y1, 0.5f, 1.0f, c } };
			return SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(CV)));
		};
		bool drew = true;
		dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF202020, 1.0f, 0);
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		const RECT dim = { 8, 8, 40, 40 };
		drew &= quad(dim, 0xFFE6E6E6);	// 0.9
		for (int i = 0; i < 3; ++i)
		{
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, i > 0 ? TRUE : FALSE);
			dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
			drew &= quad(kBloomHot, 0xFFFFFFFF);
		}
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		ext->WorldSceneDone();
		drew &= quad(kBloomOverlay, 0xFF20E040);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		drew &= quad(kBloomUi, 0xFF808080);
		dev->EndScene();
		const RECT cap = { 0, 0, 256, 256 };
		const POINT p0 = { 0, 0 };
		const bool read = SUCCEEDED(dev->CopyRects(bb, &cap, 1, image, &p0));
		if (!drew || !read)
		{
			error = !drew ? "a draw failed" : "the CopyRects of the back buffer failed";
			break;
		}
		ok = ReadImage(image, 256, 256, out);
		if (!ok)
			error = "LockRect of the image surface failed";
		for (DWORD& c : out)
			c &= 0xFFFFFF;
	} while (false);
	const RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO };
	ext->SetWorldSettings(&off);
	const RemasterHdrSettings hdrDefault = { sizeof(RemasterHdrSettings), 1.0f, 0.85f, 2.5f };
	ext->SetHdrSettings(&hdrDefault);
	SafeRelease(image);
	SafeRelease(ds);
	SafeRelease(bb);
	return ok;
}

// F3 chunk 3: the bloom (RemasterHdrSettings.bloom; extension version 10).
//   ext.bloom.settings: bloom 2, a strength 2.5 or NaN, a threshold 0.05, a knee 1.5, 2 and 8 levels refused; bloom 0 with any
//     bloom fields and a bloom in range accepted.
//   ext.bloom.off: DrawBloomScene with the clamp: bloom 1 at strength 0 against bloom 0 (0 px); the neutral write-back (World's
//     end) with bloom 1 at strength 1 against bloom 0 (0 px: the bloom runs only with a curve).
//   ext.bloom.on: the clamp with bloom 1 (strength 1, threshold 1, knee 0.5, 3 levels) against bloom 0: a halo around the 3.0
//     quad (changed px within 16 px of it), 0 px changed farther than the 3-level pyramid's reach (48 px: prefilter and
//     composite 4, the downsamples 4 + 8, the upsamples 8 + 16, 8 spare; the 0.9 quad lies beyond it), the overlay after
//     WorldSceneDone and the UI after World 0 px; with 6 levels the halo reaches farther; ACES with the bloom: the overlay and
//     the UI 0 px too.
// W5/F5 chunk 2 (docs\DX11_DESIGN.md section 0.70): the sun shadow map. A camera 1000 units above the ground (world z up) looks
// straight down (near 10, far 2000, 90 degrees); the ground (world z 0, grey 200) fills the screen and a caster quad 500 units
// above it covers NDC -0.2..0.2. With the sun at 45 degrees from +x the caster's shadow lies on the ground at NDC x -0.6..-0.4,
// y -0.1..0.1. Optionally the caster is alpha-tested with a texture whose left half is transparent. Returns the red channel of
// the back buffer at the probes (NDC).
// W5/F5 chunk 4: options draw the ground and the caster inside a TERRAIN pass (armed at its begin) instead of the OPAQUE one,
// draw the caster in a caster mode (SetShadowCasterMode), and give the frame's ambient and diffuse light (the physical model).
struct ShadowSceneOptions
{
	bool terrainPass = false;
	UINT casterMode = REMASTER_SHADOW_CAST;
	UINT ambient = 0, diffuse = 0;
	BOOL modeAccepted = FALSE;	///< out: SetShadowCasterMode's answer
	const RemasterShadowLight* lights = nullptr;	///< W5/F5 chunk 5: SetShadowLights after the frame (lightCount of them)
	UINT lightCount = 0;
	BOOL lightsAccepted = FALSE;	///< out: SetShadowLights's answer
	bool glow = false;	///< W5/F5 chunk 5 gates: an additive quad (ONE / ONE, +32 grey, no depth write) 0.5 above the ground at x -700..-300, y -200..200
	bool additiveCaster = false;	///< the caster drawn additive (ONE / ONE) and alpha-tested (with alphaCaster)
};

static bool DrawShadowScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, bool alphaCaster, BOOL& armed, const float (*probes)[2], int probeCount,
	int* red, std::string& error, std::vector<DWORD>* image0 = nullptr, ShadowSceneOptions* options = nullptr)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	IDirect3DTexture8* tex = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "no back buffer or automatic depth buffer";
			break;
		}
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (FAILED(dev->CreateImageSurface(bd.Width, bd.Height, bd.Format, &image)))
		{
			error = "CreateImageSurface failed";
			break;
		}
		if (alphaCaster)
		{
			if (FAILED(dev->CreateTexture(2, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex)))
			{
				error = "CreateTexture failed";
				break;
			}
			D3DLOCKED_RECT lr;
			if (FAILED(tex->LockRect(0, &lr, nullptr, 0)))
			{
				error = "LockRect failed";
				break;
			}
			((DWORD*)lr.pBits)[0] = 0x00FFFFFF;	// left: transparent
			((DWORD*)lr.pBits)[1] = 0xFFFFFFFF;	// right: opaque
			tex->UnlockRect(0);
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		D3DMATRIX identity = {};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		D3DMATRIX view = identity;	// view = (x, y, 1000 - z)
		view._33 = -1.0f;
		view._43 = 1000.0f;
		const float zn = 10.0f, zf = 2000.0f;
		D3DMATRIX proj = {};
		proj._11 = 1.0f;
		proj._22 = 1.0f;
		proj._33 = zf / (zf - zn);
		proj._34 = 1.0f;
		proj._43 = -zn * zf / (zf - zn);
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetTransform(D3DTS_VIEW, &view);
		dev->SetTransform(D3DTS_PROJECTION, &proj);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
			{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
		dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
		dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		struct V { float x, y, z; DWORD c; float u, v; };
		const V ground[4] = { { -1000.0f, -1000.0f, 0.0f, 0xFFC8C8C8, 0.0f, 0.0f }, { 1000.0f, -1000.0f, 0.0f, 0xFFC8C8C8, 1.0f, 0.0f },
			{ -1000.0f, 1000.0f, 0.0f, 0xFFC8C8C8, 0.0f, 1.0f }, { 1000.0f, 1000.0f, 0.0f, 0xFFC8C8C8, 1.0f, 1.0f } };
		const V caster[4] = { { -100.0f, -100.0f, 500.0f, 0xFF4060FF, 0.0f, 0.0f }, { 100.0f, -100.0f, 500.0f, 0xFF4060FF, 1.0f, 0.0f },
			{ -100.0f, 100.0f, 500.0f, 0xFF4060FF, 0.0f, 1.0f }, { 100.0f, 100.0f, 500.0f, 0xFF4060FF, 1.0f, 1.0f } };
		RemasterShadowFrame frame = {};
		frame.size = sizeof(frame);
		frame.sunDirection[0] = 0.70710678f;
		frame.sunDirection[2] = 0.70710678f;
		frame.shadowColor[0] = frame.shadowColor[1] = frame.shadowColor[2] = 160.0f / 255.0f;
		frame.groundMinZ = -1.0f;
		frame.groundMaxZ = 0.0f;
		frame.casterHeight = 600.0f;
		const bool terrainPass = options && options->terrainPass;
		if (options)
		{
			frame.ambient = options->ambient;
			frame.diffuse = options->diffuse;
		}
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		ext->MarkPass(terrainPass ? REMASTER_PASS_TERRAIN : REMASTER_PASS_OPAQUE, TRUE);
		armed = ext->SetShadowFrame(&frame);
		if (options && options->lights)
			options->lightsAccepted = ext->SetShadowLights(options->lights, options->lightCount);
		HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, ground, sizeof(V));
		if (alphaCaster)
		{
			dev->SetTexture(0, tex);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
			dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
			dev->SetRenderState(D3DRS_ALPHAREF, 128);
		}
		if (options && options->casterMode != REMASTER_SHADOW_CAST)
			options->modeAccepted = ext->SetShadowCasterMode(options->casterMode);
		if (options && options->additiveCaster)
		{
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
		}
		if (SUCCEEDED(hr))
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, caster, sizeof(V));
		if (options && options->casterMode != REMASTER_SHADOW_CAST)
			ext->SetShadowCasterMode(REMASTER_SHADOW_CAST);
		if (options && options->glow && SUCCEEDED(hr))
		{
			const V glow[4] = { { -700.0f, -200.0f, 0.5f, 0xFF202020, 0.0f, 0.0f }, { -300.0f, -200.0f, 0.5f, 0xFF202020, 1.0f, 0.0f },
				{ -700.0f, 200.0f, 0.5f, 0xFF202020, 0.0f, 1.0f }, { -300.0f, 200.0f, 0.5f, 0xFF202020, 1.0f, 1.0f } };
			dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
			dev->SetTexture(0, nullptr);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, glow, sizeof(V));
			dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		}
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
		if (terrainPass)
		{
			ext->MarkPass(REMASTER_PASS_TERRAIN, FALSE);
			ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
		}
		ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		dev->SetTexture(0, nullptr);
		dev->SetTransform(D3DTS_VIEW, &identity);
		dev->SetTransform(D3DTS_PROJECTION, &identity);
		if (FAILED(hr))
		{
			error = "DrawPrimitiveUP failed";
			break;
		}
		std::vector<DWORD> pixels;
		if (FAILED(dev->CopyRects(bb, nullptr, 0, image, nullptr)) || !ReadImage(image, bd.Width, bd.Height, pixels))
		{
			error = "reading the back buffer failed";
			break;
		}
		for (int i = 0; i < probeCount; ++i)
		{
			const UINT px = (UINT)((probes[i][0] + 1.0f) * 0.5f * bd.Width), py = (UINT)((1.0f - probes[i][1]) * 0.5f * bd.Height);
			red[i] = (int)((pixels[(size_t)py * bd.Width + px] >> 16) & 0xFF);
		}
		if (image0)
			image0->swap(pixels);
		ok = true;
	} while (false);
	SafeRelease(tex);
	SafeRelease(image);
	SafeRelease(bb);
	SafeRelease(ds);
	return ok;
}

void SelfTest::TestShadows(IRemasterD3D11Ext* ext)
{
	char buf[768];
	RemasterShadowSettings on = {};
	on.size = sizeof(on);
	on.enabled = 1;
	on.mapSize = 2048;
	on.darkness = 1.0f;
	on.softness = 1.0f;	// version 13: the soft filter (0) at the game's default softness
	{
		int accepted = 0;
		RemasterShadowSettings bad = on;
		bad.size -= 4;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.enabled = 2;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.mapSize = 3000;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.darkness = 2.0f;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.darkness = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.filter = 3;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.reserved[0] = 1;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.softness = 2.5f;	// version 13
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.fit = 2;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.fitOffset[1] = 100.0f;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.model = 2;	// version 14
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.length = 0.3f;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.length = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		bad = on;
		bad.terrain = 2;
		accepted += ext->SetShadowSettings(&bad) ? 1 : 0;
		RemasterShadowFrame wrong = {};
		wrong.size = sizeof(wrong) + 4;
		const BOOL frameOutside = ext->SetShadowFrame(&wrong);	// off, and outside any pass
		snprintf(buf, sizeof(buf), "%d of 14 bad settings accepted, a frame while off %s", accepted, frameOutside ? "accepted" : "refused");
		if (accepted || frameOutside)
			m_report.Fail("ext.shadow.settings", buf);
		else
			m_report.Line("ext.shadow.settings", buf);
	}
	// probes: shadowed ground, lit ground (four sides), the caster's centre; alpha: the transparent half's shadow, the opaque half's
	const float probes[8][2] = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, { -0.5f, 0.5f }, { -0.75f, 0.0f }, { -0.3f, 0.0f }, { 0.0f, 0.0f }, { -0.55f, 0.0f }, { -0.45f, 0.0f } };
	int off[8] = {}, shadowed[8] = {}, alpha[8] = {};
	std::string error;
	BOOL armedOff = FALSE, armedOn = FALSE, armedAlpha = FALSE;
	bool ok = DrawShadowScene(m_dev, ext, false, armedOff, probes, 8, off, error);
	if (ok && ext->SetShadowSettings(&on))
	{
		ok = DrawShadowScene(m_dev, ext, false, armedOn, probes, 8, shadowed, error);
		ok = ok && DrawShadowScene(m_dev, ext, true, armedAlpha, probes, 8, alpha, error);
	}
	else if (ok)
	{
		ok = false;
		error = "SetShadowSettings refused valid settings";
	}
	RemasterShadowSettings offSettings = {};
	offSettings.size = sizeof(offSettings);
	ext->SetShadowSettings(&offSettings);
	if (!ok)
	{
		m_report.Fail("ext.shadow.caster", error);
		return;
	}
	// Off: nothing armed, the picture is the plain one
	const bool offOk = !armedOff && off[0] == 200 && off[1] == 200 && off[5] == 0x40;
	snprintf(buf, sizeof(buf), "%s (armed %d; ground %d / %d, caster %d; expected 200 / 200, 64)", offOk ? "pass" : "FAIL", (int)armedOff, off[0], off[1], off[5]);
	if (offOk)
		m_report.Line("ext.shadow.off", buf);
	else
		m_report.Fail("ext.shadow.off", buf);
	// On: the shadow where the 45-degree sun throws it (200 x 160 / 255 = 125.5), everything else exactly unchanged
	const bool casterOk = armedOn && abs(shadowed[0] - 125) <= 3 && shadowed[1] == 200 && shadowed[2] == 200 && shadowed[3] == 200 && shadowed[4] == 200
		&& shadowed[5] == 0x40;
	snprintf(buf, sizeof(buf), "%s (armed %d; shadow %d (125 +-3); lit ground %d %d %d %d (200); caster %d (64))", casterOk ? "pass" : "FAIL", (int)armedOn,
		shadowed[0], shadowed[1], shadowed[2], shadowed[3], shadowed[4], shadowed[5]);
	if (casterOk)
		m_report.Line("ext.shadow.caster", buf);
	else
		m_report.Fail("ext.shadow.caster", buf);
	// Alpha-tested: only the opaque half casts
	const bool alphaOk = armedAlpha && alpha[6] == 200 && abs(alpha[7] - 125) <= 3 && alpha[1] == 200;
	snprintf(buf, sizeof(buf), "%s (armed %d; under the transparent half %d (200), under the opaque half %d (125 +-3), lit %d (200))", alphaOk ? "pass" : "FAIL",
		(int)armedAlpha, alpha[6], alpha[7], alpha[1]);
	if (alphaOk)
		m_report.Line("ext.shadow.alpha", buf);
	else
		m_report.Fail("ext.shadow.alpha", buf);

	// W5/F5 chunk 3. Soft: across the shadow's right edge (x -0.42 .. -0.38 in steps of 0.0025, about one pixel at 800 wide)
	// the soft filter gives at least 2 values between shadow and light (130..195) and the hard one at most 1; 30 units on
	// either side of the edge both are fully shadowed / lit (at softness 2 the penumbra of a caster 500 units up reaches 5
	// units either side of the edge).
	const int edgeCount = 19;
	float edgeProbes[edgeCount][2] = {};
	for (int i = 0; i < 17; ++i)
	{
		edgeProbes[i][0] = -0.42f + 0.0025f * i;
		edgeProbes[i][1] = 0.0f;
	}
	edgeProbes[17][0] = -0.43f;
	edgeProbes[18][0] = -0.37f;
	int soft[edgeCount] = {}, hard[edgeCount] = {};
	BOOL armedSoft = FALSE, armedHard = FALSE;
	RemasterShadowSettings softSettings = on;
	softSettings.softness = 2.0f;
	RemasterShadowSettings hardSettings = on;
	hardSettings.filter = 2;
	bool softOk = ext->SetShadowSettings(&softSettings) && DrawShadowScene(m_dev, ext, false, armedSoft, edgeProbes, edgeCount, soft, error)
		&& ext->SetShadowSettings(&hardSettings) && DrawShadowScene(m_dev, ext, false, armedHard, edgeProbes, edgeCount, hard, error);
	int softMid = 0, hardMid = 0;
	std::string profile;
	for (int i = 0; i < 17; ++i)
	{
		softMid += soft[i] >= 130 && soft[i] <= 195 ? 1 : 0;
		hardMid += hard[i] >= 130 && hard[i] <= 195 ? 1 : 0;
		char item[24];
		snprintf(item, sizeof(item), "%s%d/%d", i ? " " : "", soft[i], hard[i]);
		profile += item;
	}
	const bool softPass = softOk && armedSoft && armedHard && softMid >= 2 && hardMid <= 1 && abs(soft[17] - 125) <= 3 && abs(hard[17] - 125) <= 3
		&& soft[18] == 200 && hard[18] == 200;
	snprintf(buf, sizeof(buf), "%s (across the edge, soft/hard: %s; between shadow and light: soft %d (>= 2), hard %d (<= 1); 30 inside: %d / %d (125 +-3); "
		"30 outside: %d / %d (200))%s%s", softPass ? "pass" : "FAIL", profile.c_str(), softMid, hardMid, soft[17], hard[17], soft[18], hard[18],
		softOk ? "" : "; ", softOk ? "" : error.c_str());
	if (softPass)
		m_report.Line("ext.shadow.soft", buf);
	else
		m_report.Fail("ext.shadow.soft", buf);

	// Stable: moving the fit by a few units (not whole texels) moves the stable box by whole texels only, so the picture stays
	// (at most 2 levels on a few pixels from float rounding); chunk 2's fit, refitted without snapping, changes the edges.
	std::vector<DWORD> base, moved, base2, moved2;
	int unused[1] = {};
	const float centre[1][2] = { { 0.0f, 0.0f } };
	BOOL a1 = FALSE, a2 = FALSE, a3 = FALSE, a4 = FALSE;
	RemasterShadowSettings shifted = on;
	shifted.fitOffset[0] = 3.3f;
	shifted.fitOffset[1] = -2.7f;
	RemasterShadowSettings chunk2 = on;
	chunk2.fit = 1;
	RemasterShadowSettings chunk2Shifted = chunk2;
	chunk2Shifted.fitOffset[0] = 1.65f;	// 0.33, -0.27 changed nothing at MSAA 8 (section 0.74, known issue 5.)
	chunk2Shifted.fitOffset[1] = -1.35f;
	bool stableOk = ext->SetShadowSettings(&on) && DrawShadowScene(m_dev, ext, false, a1, centre, 1, unused, error, &base)
		&& ext->SetShadowSettings(&shifted) && DrawShadowScene(m_dev, ext, false, a2, centre, 1, unused, error, &moved)
		&& ext->SetShadowSettings(&chunk2) && DrawShadowScene(m_dev, ext, false, a3, centre, 1, unused, error, &base2)
		&& ext->SetShadowSettings(&chunk2Shifted) && DrawShadowScene(m_dev, ext, false, a4, centre, 1, unused, error, &moved2);
	ext->SetShadowSettings(&offSettings);
	int changed = 0, maxDiff = 0, changed2 = 0;
	if (stableOk && base.size() == moved.size() && base2.size() == moved2.size() && base.size() == base2.size())
	{
		for (size_t i = 0; i < base.size(); ++i)
		{
			int d = 0;
			for (int c = 0; c < 24; c += 8)
			{
				const int e = abs((int)((base[i] >> c) & 0xFF) - (int)((moved[i] >> c) & 0xFF));
				d = e > d ? e : d;
			}
			changed += d > 2 ? 1 : 0;
			maxDiff = d > maxDiff ? d : maxDiff;
			changed2 += (base2[i] & 0xFFFFFF) != (moved2[i] & 0xFFFFFF) ? 1 : 0;
		}
	}
	else
	{
		stableOk = false;
	}
	const bool stablePass = stableOk && a1 && a2 && a3 && a4 && changed == 0 && changed2 > 0;
	snprintf(buf, sizeof(buf), "%s (fit moved 3.3, -2.7 units: %d px changed by more than 2 levels, max %d (0 expected); chunk 2's fit moved 1.65, -1.35: %d px changed (> 0))%s%s",
		stablePass ? "pass" : "FAIL", changed, maxDiff, changed2, stableOk ? "" : "; ", stableOk ? "" : error.c_str());
	if (stablePass)
		m_report.Line("ext.shadow.stable", buf);
	else
		m_report.Fail("ext.shadow.stable", buf);

	TestShadowsChunk4(ext, on);
}

// W5/F5 chunk 4 (docs\DX11_DESIGN.md section 0.72): darkness, the physical model, length, terrain casting and the caster modes,
// on chunk 2's scene (probes: 0 = the shadow's centre -0.5, 1 = lit 0.5, 5 = the caster's centre).
void SelfTest::TestShadowsChunk4(IRemasterD3D11Ext* ext, const RemasterShadowSettings& on)
{
	char buf[768];
	std::string error;
	RemasterShadowSettings offSettings = {};
	offSettings.size = sizeof(offSettings);
	const float probes[8][2] = { { -0.5f, 0.0f }, { 0.5f, 0.0f }, { -0.3f, 0.0f }, { -0.75f, 0.0f }, { -0.25f, 0.0f }, { 0.0f, 0.0f }, { -0.55f, 0.0f }, { -0.45f, 0.0f } };

	// Darkness: 200 x (1 - d (1 - 160/255)): 0.75 -> 144, 1.25 -> 107; physical (ambient 0.2, sun 1, 45 degrees): 200 x 0.2 / (0.2 +
	// 0.707) = 44, the same on an object (its N.L from the depth) and on the terrain (the flat N.L)
	{
		int d75[8] = {}, d125[8] = {}, physObj[8] = {}, physTer[8] = {};
		BOOL a1 = FALSE, a2 = FALSE, a3 = FALSE, a4 = FALSE;
		RemasterShadowSettings s75 = on, s125 = on, phys = on;
		s75.darkness = 0.75f;
		s125.darkness = 1.25f;
		phys.model = 1;
		phys.terrain = 1;
		ShadowSceneOptions light;
		light.ambient = 0x333333;
		light.diffuse = 0xFFFFFF;
		ShadowSceneOptions lightTerrain = light;
		lightTerrain.terrainPass = true;
		const bool ok = ext->SetShadowSettings(&s75) && DrawShadowScene(m_dev, ext, false, a1, probes, 8, d75, error)
			&& ext->SetShadowSettings(&s125) && DrawShadowScene(m_dev, ext, false, a2, probes, 8, d125, error)
			&& ext->SetShadowSettings(&phys) && DrawShadowScene(m_dev, ext, false, a3, probes, 8, physObj, error, nullptr, &light)
			&& DrawShadowScene(m_dev, ext, false, a4, probes, 8, physTer, error, nullptr, &lightTerrain);
		ext->SetShadowSettings(&offSettings);
		const bool pass = ok && a1 && a2 && a3 && a4 && abs(d75[0] - 144) <= 3 && abs(d125[0] - 107) <= 3 && abs(physObj[0] - 44) <= 4
			&& abs(physTer[0] - 44) <= 4 && d75[1] == 200 && d125[1] == 200 && physObj[1] == 200 && physTer[1] == 200 && physObj[5] == 0x40;
		snprintf(buf, sizeof(buf), "%s (shadow at darkness 0.75: %d (144 +-3), 1.25: %d (107 +-3); physical on an object %d, on the terrain %d (44 +-4); "
			"lit %d %d %d %d (200))%s%s", pass ? "pass" : "FAIL", d75[0], d125[0], physObj[0], physTer[0], d75[1], d125[1], physObj[1], physTer[1],
			ok ? "" : "; ", ok ? "" : error.c_str());
		if (pass)
			m_report.Line("ext.shadow.darkness", buf);
		else
			m_report.Fail("ext.shadow.darkness", buf);
	}

	// Length: the shadow lies length x 500 units from the caster: at 0.5 over -0.35..-0.15 (probe -0.3 dark, -0.5 lit), at 1.5
	// over -0.85..-0.65 (probe -0.75 dark, -0.5 lit); the caster unchanged
	{
		int half[8] = {}, longer[8] = {};
		BOOL a1 = FALSE, a2 = FALSE;
		RemasterShadowSettings shortS = on, longS = on;
		shortS.length = 0.5f;
		longS.length = 1.5f;
		const bool ok = ext->SetShadowSettings(&shortS) && DrawShadowScene(m_dev, ext, false, a1, probes, 8, half, error)
			&& ext->SetShadowSettings(&longS) && DrawShadowScene(m_dev, ext, false, a2, probes, 8, longer, error);
		ext->SetShadowSettings(&offSettings);
		const bool pass = ok && a1 && a2 && abs(half[2] - 125) <= 3 && half[0] == 200 && abs(longer[3] - 125) <= 3 && longer[0] == 200
			&& half[5] == 0x40 && longer[5] == 0x40;
		snprintf(buf, sizeof(buf), "%s (length 0.5: at -0.3 %d (125 +-3), at -0.5 %d (200); length 1.5: at -0.75 %d (125 +-3), at -0.5 %d (200); "
			"caster %d %d (64))%s%s", pass ? "pass" : "FAIL", half[2], half[0], longer[3], longer[0], half[5], longer[5], ok ? "" : "; ", ok ? "" : error.c_str());
		if (pass)
			m_report.Line("ext.shadow.length", buf);
		else
			m_report.Fail("ext.shadow.length", buf);
	}

	// Look track (version 21): SetLookSettings, the evening colour and the cloud shadows in the receivers' pass.
	//   ext.look.settings: a wrong size, evening 1.5, NaN clouds, a size of 100, a speed of 300, a time of 200000 and a reserved value
	//     refused; settings in range accepted.
	//   ext.look.off: all 0 against before any look call (0 px).
	//   ext.sun.evening: evening 1: the lit ground (grey 200) golden (red 200, green 180, blue 140, +-3; the 8-bit target clips
	//     the red's 1.04), the shadow (125) cooler (red 93, blue 120, +-4).
	//   ext.cloud.shadows: clouds 1 (size 200, a fixed time): part of the lit ground darker (between 2 % and 98 % of it), the same
	//     time again identical (0 px), another time a different picture.
	if (ext->Version() >= 21u)
	{
		RemasterLookSettings none = {};
		none.size = sizeof(none);
		none.cloudTime = -1.0f;
		{
			const float nan = std::numeric_limits<float>::quiet_NaN();
			int accepted = 0;
			RemasterLookSettings bad = none;
			bad.size -= 4;
			accepted += ext->SetLookSettings(&bad) ? 1 : 0;
			bad = none;
			bad.evening = 1.5f;
			accepted += ext->SetLookSettings(&bad) ? 1 : 0;
			bad = none;
			bad.cloudStrength = nan;
			accepted += ext->SetLookSettings(&bad) ? 1 : 0;
			bad = none;
			bad.cloudSize = 100.0f;
			accepted += ext->SetLookSettings(&bad) ? 1 : 0;
			bad = none;
			bad.cloudSpeed = 300.0f;
			accepted += ext->SetLookSettings(&bad) ? 1 : 0;
			bad = none;
			bad.cloudTime = 200000.0f;
			accepted += ext->SetLookSettings(&bad) ? 1 : 0;
			bad = none;
			bad.reserved[1] = 1;
			accepted += ext->SetLookSettings(&bad) ? 1 : 0;
			RemasterLookSettings good = none;
			good.evening = 0.5f;
			good.cloudStrength = 0.5f;
			good.cloudSize = 1200.0f;
			good.cloudSpeed = 40.0f;
			good.cloudTime = 12.5f;
			const BOOL goodOk = ext->SetLookSettings(&good);
			ext->SetLookSettings(&none);
			if (accepted || !goodOk)
				m_report.Fail("ext.look.settings", std::to_string(accepted) + " of 7 wrong look settings accepted" + (goodOk ? "" : "; settings in range refused"));
			else
				m_report.Line("ext.look.settings", "wrong size, evening 1.5, NaN clouds, size 100, speed 300, time 200000 and a reserved value refused; settings in "
					"range accepted");
		}
		IDirect3DSurface8* lbb = nullptr;
		D3DSURFACE_DESC ld = {};
		if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &lbb)))
		{
			lbb->GetDesc(&ld);
			lbb->Release();
		}
		auto at = [&](const std::vector<DWORD>& img, float x, float y) -> DWORD
		{
			const UINT px = (UINT)((x + 1.0f) * 0.5f * ld.Width), py = (UINT)((1.0f - y) * 0.5f * ld.Height);
			return img.empty() || !ld.Width ? 0u : img[(size_t)py * ld.Width + px];
		};
		const float lprobes[2][2] = { { 0.6f, 0.5f }, { -0.5f, 0.0f } };
		int lred[2] = {};
		std::vector<DWORD> plain, off0, evening, cloudA, cloudA2, cloudB;
		BOOL l1 = FALSE, l2 = FALSE, l3 = FALSE, l4 = FALSE, l5 = FALSE, l6 = FALSE;
		RemasterLookSettings eve = none;
		eve.evening = 1.0f;
		RemasterLookSettings clouds = none;
		clouds.cloudStrength = 1.0f;
		clouds.cloudSize = 200.0f;
		clouds.cloudSpeed = 50.0f;
		clouds.cloudTime = 0.0f;
		RemasterLookSettings clouds2 = clouds;
		clouds2.cloudTime = 3.0f;	// 150 units of drift
		bool ok = ext->SetShadowSettings(&on) && DrawShadowScene(m_dev, ext, false, l1, lprobes, 2, lred, error, &plain)
			&& ext->SetLookSettings(&none) && DrawShadowScene(m_dev, ext, false, l2, lprobes, 2, lred, error, &off0)
			&& ext->SetLookSettings(&eve) && DrawShadowScene(m_dev, ext, false, l3, lprobes, 2, lred, error, &evening)
			&& ext->SetLookSettings(&clouds) && DrawShadowScene(m_dev, ext, false, l4, lprobes, 2, lred, error, &cloudA)
			&& DrawShadowScene(m_dev, ext, false, l5, lprobes, 2, lred, error, &cloudA2)
			&& ext->SetLookSettings(&clouds2) && DrawShadowScene(m_dev, ext, false, l6, lprobes, 2, lred, error, &cloudB);
		ext->SetLookSettings(&none);
		RemasterShadowSettings lookOff = on;
		lookOff.enabled = 0;
		ext->SetShadowSettings(&lookOff);
		const bool armedAll = l1 && l2 && l3 && l4 && l5 && l6;
		{
			DWORD m = 0;
			const size_t n = ok ? CountDiff(plain, off0, ld.Width, std::vector<RECT>(), m) : 1;
			snprintf(buf, sizeof(buf), "%s (all 0 against before any look call: %u px differ)%s%s", ok && armedAll && n == 0 ? "pass" : "FAIL", (unsigned)n,
				ok ? "" : "; ", ok ? "" : error.c_str());
			if (ok && armedAll && n == 0)
				m_report.Line("ext.look.off", buf);
			else
				m_report.Fail("ext.look.off", buf);
		}
		{
			const DWORD lit = at(evening, 0.6f, 0.5f), sh = at(evening, -0.5f, 0.0f);
			const int lr = (int)((lit >> 16) & 0xFF), lg = (int)((lit >> 8) & 0xFF), lb = (int)(lit & 0xFF);
			const int sr = (int)((sh >> 16) & 0xFF), sg = (int)((sh >> 8) & 0xFF), sb = (int)(sh & 0xFF);
			const bool pass = ok && armedAll && abs(lr - 200) <= 3 && abs(lg - 180) <= 3 && abs(lb - 140) <= 3 && abs(sr - 93) <= 4 && abs(sb - 120) <= 4;
			snprintf(buf, sizeof(buf), "%s (evening 1: lit ground %d %d %d (200 180 140 +-3), shadow %d %d %d (93 _ 120 +-4))", pass ? "pass" : "FAIL", lr, lg, lb,
				sr, sg, sb);
			if (pass)
				m_report.Line("ext.sun.evening", buf);
			else
				m_report.Fail("ext.sun.evening", buf);
		}
		{
			// the lit ground right of the caster and its shadow (x 0.3..0.95), where the plain picture is 200
			size_t ground = 0, darker = 0;
			for (UINT y = ld.Height / 10; ok && y < ld.Height * 9 / 10; y += 2)
				for (UINT x = (UINT)(0.65f * ld.Width); x < (UINT)(0.97f * ld.Width); x += 2)
				{
					const size_t i = (size_t)y * ld.Width + x;
					if (((plain[i] >> 16) & 0xFF) != 200)
						continue;
					++ground;
					darker += ((cloudA[i] >> 16) & 0xFF) < 190 ? 1 : 0;
				}
			DWORD m1 = 0, m2 = 0;
			const size_t same = ok ? CountDiff(cloudA, cloudA2, ld.Width, std::vector<RECT>(), m1) : 1;
			const size_t moved = ok ? CountDiff(cloudA, cloudB, ld.Width, std::vector<RECT>(), m2) : 0;
			const double share = ground ? (double)darker / (double)ground : 0.0;
			const bool pass = ok && armedAll && ground > 100 && share >= 0.02 && share <= 0.98 && same == 0 && moved > 0;
			snprintf(buf, sizeof(buf), "%s (clouds 1, size 200: %.1f %% of %u lit ground px darker; the same time again %u px differ; 3 s later %u px differ)",
				pass ? "pass" : "FAIL", 100.0 * share, (unsigned)ground, (unsigned)same, (unsigned)moved);
			if (pass)
				m_report.Line("ext.cloud.shadows", buf);
			else
				m_report.Fail("ext.cloud.shadows", buf);
		}
	}

	// Terrain: the caster drawn in the TERRAIN pass casts only with terrain 1; the frame is armed at the TERRAIN pass's begin
	{
		int noTerrain[8] = {}, withTerrain[8] = {};
		BOOL a1 = FALSE, a2 = FALSE;
		RemasterShadowSettings terrainOn = on;
		terrainOn.terrain = 1;
		ShadowSceneOptions inTerrain;
		inTerrain.terrainPass = true;
		const bool ok = ext->SetShadowSettings(&on) && DrawShadowScene(m_dev, ext, false, a1, probes, 8, noTerrain, error, nullptr, &inTerrain)
			&& ext->SetShadowSettings(&terrainOn) && DrawShadowScene(m_dev, ext, false, a2, probes, 8, withTerrain, error, nullptr, &inTerrain);
		ext->SetShadowSettings(&offSettings);
		const bool pass = ok && a1 && a2 && noTerrain[0] == 200 && abs(withTerrain[0] - 125) <= 3 && withTerrain[1] == 200 && noTerrain[5] == 0x40
			&& withTerrain[5] == 0x40;
		snprintf(buf, sizeof(buf), "%s (armed in the terrain pass %d %d; the terrain caster's shadow with terrain 0: %d (200), with terrain 1: %d (125 +-3); "
			"lit %d (200); caster %d %d (64))%s%s", pass ? "pass" : "FAIL", (int)a1, (int)a2, noTerrain[0], withTerrain[0], withTerrain[1], noTerrain[5],
			withTerrain[5], ok ? "" : "; ", ok ? "" : error.c_str());
		if (pass)
			m_report.Line("ext.shadow.terrain", buf);
		else
			m_report.Fail("ext.shadow.terrain", buf);
	}

	// Caster modes: no-cast draws the caster without its shadow; cast-only casts without drawing it (the ground under it shows);
	// an unknown mode (4) is refused
	{
		int noCast[8] = {}, castOnly[8] = {};
		BOOL a1 = FALSE, a2 = FALSE;
		ShadowSceneOptions m1, m2;
		m1.casterMode = REMASTER_SHADOW_NO_CAST;
		m2.casterMode = REMASTER_SHADOW_CAST_ONLY;
		const bool ok = ext->SetShadowSettings(&on) && DrawShadowScene(m_dev, ext, false, a1, probes, 8, noCast, error, nullptr, &m1)
			&& DrawShadowScene(m_dev, ext, false, a2, probes, 8, castOnly, error, nullptr, &m2);
		const BOOL unknown = ext->SetShadowCasterMode(4);	// version 33: mode 3 is REMASTER_SHADOW_TERRAIN_MESH
		ext->SetShadowCasterMode(REMASTER_SHADOW_CAST);
		ext->SetShadowSettings(&offSettings);
		const bool pass = ok && a1 && a2 && m1.modeAccepted && m2.modeAccepted && !unknown && noCast[0] == 200 && noCast[5] == 0x40
			&& abs(castOnly[0] - 125) <= 3 && castOnly[5] == 200 && castOnly[1] == 200;
		snprintf(buf, sizeof(buf), "%s (no-cast: shadow %d (200), caster %d (64); cast-only: shadow %d (125 +-3), under the caster %d (200, not drawn), "
			"lit %d (200); mode 4 %s)%s%s", pass ? "pass" : "FAIL", noCast[0], noCast[5], castOnly[0], castOnly[5], castOnly[1],
			unknown ? "accepted" : "refused", ok ? "" : "; ", ok ? "" : error.c_str());
		if (pass)
			m_report.Line("ext.shadow.castermode", buf);
		else
			m_report.Fail("ext.shadow.castermode", buf);
	}

	// W5/F5 chunk 5 (docs\DX11_DESIGN.md section 0.73): a dynamic light over the shadow (ambient 1, full within 100 units of
	// (-500, 0, 50)) keeps its light there: the sun's share of the light is (0.2 + 0.707) / (1.2 + 0.707) = 0.476. Physical
	// (ambient 0.2, sun 1): 200 x (0.2 + 1) / 1.907 = 126; classic: 200 x (1 - 0.476 x (1 - 160/255)) = 165; the lit side
	// unchanged. Refused: lights without an armed frame, 17 lights, a NaN range.
	{
		RemasterShadowLight fire = {};
		fire.position[0] = -500.0f;
		fire.position[2] = 50.0f;
		fire.innerRange = 100.0f;
		fire.outerRange = 200.0f;
		fire.ambient[0] = fire.ambient[1] = fire.ambient[2] = 1.0f;
		int physLit[8] = {}, classicLit[8] = {};
		BOOL a1 = FALSE, a2 = FALSE;
		RemasterShadowSettings phys = on;
		phys.model = 1;
		ShadowSceneOptions o1, o2;
		o1.ambient = 0x333333;
		o1.diffuse = 0xFFFFFF;
		o1.lights = &fire;
		o1.lightCount = 1;
		o2 = o1;
		const BOOL unarmed = ext->SetShadowLights(&fire, 1);
		const bool ok = ext->SetShadowSettings(&phys) && DrawShadowScene(m_dev, ext, false, a1, probes, 8, physLit, error, nullptr, &o1)
			&& ext->SetShadowSettings(&on) && DrawShadowScene(m_dev, ext, false, a2, probes, 8, classicLit, error, nullptr, &o2);
		RemasterShadowLight many[REMASTER_SHADOW_MAX_LIGHTS + 1] = {};
		for (RemasterShadowLight& l : many)
			l = fire;
		RemasterShadowLight nan = fire;
		volatile float zero = 0.0f;
		nan.outerRange = zero / zero;
		ShadowSceneOptions o3, o4;
		o3.lights = many;
		o3.lightCount = REMASTER_SHADOW_MAX_LIGHTS + 1;
		o4.lights = &nan;
		o4.lightCount = 1;
		int scratch[8] = {};
		BOOL a3 = FALSE, a4 = FALSE;
		const bool ok2 = DrawShadowScene(m_dev, ext, false, a3, probes, 8, scratch, error, nullptr, &o3)
			&& DrawShadowScene(m_dev, ext, false, a4, probes, 8, scratch, error, nullptr, &o4);
		ext->SetShadowSettings(&offSettings);
		const bool pass = ok && ok2 && a1 && a2 && a3 && a4 && o1.lightsAccepted && o2.lightsAccepted && !unarmed && !o3.lightsAccepted
			&& !o4.lightsAccepted && abs(physLit[0] - 126) <= 4 && abs(classicLit[0] - 165) <= 3 && physLit[1] == 200 && classicLit[1] == 200;
		snprintf(buf, sizeof(buf), "%s (a light over the shadow: physical %d (126 +-4), classic %d (165 +-3); lit %d %d (200); unarmed %s, 17 lights %s, "
			"a NaN range %s)%s%s", pass ? "pass" : "FAIL", physLit[0], classicLit[0], physLit[1], classicLit[1], unarmed ? "accepted" : "refused",
			o3.lightsAccepted ? "accepted" : "refused", o4.lightsAccepted ? "accepted" : "refused", (ok && ok2) ? "" : "; ", (ok && ok2) ? "" : error.c_str());
		if (pass)
			m_report.Line("ext.shadow.lights", buf);
		else
			m_report.Fail("ext.shadow.lights", buf);
	}

	// W5/F5 chunk 5 gates (docs\DX11_DESIGN.md section 0.74): an additive glow (+32) drawn over the shadow in OPAQUE keeps its light:
	// (200 + 32) x lerp(160/255, 1, 32/255) = 156 (exactly 125.5 + 32 = 157.5; without the mask 146); lit ground outside the glow 200.
	// An additive, alpha-tested caster casts nothing.
	{
		int glowLit[8] = {}, addLit[8] = {};
		BOOL a1 = FALSE, a2 = FALSE;
		ShadowSceneOptions og, oa;
		og.glow = true;
		oa.additiveCaster = true;
		const bool ok = ext->SetShadowSettings(&on) && DrawShadowScene(m_dev, ext, false, a1, probes, 8, glowLit, error, nullptr, &og)
			&& DrawShadowScene(m_dev, ext, true, a2, probes, 8, addLit, error, nullptr, &oa);
		ext->SetShadowSettings(&offSettings);
		const bool pass = ok && a1 && a2 && abs(glowLit[0] - 156) <= 3 && glowLit[1] == 200 && glowLit[3] == 200 && addLit[0] == 200 && addLit[6] == 200
			&& addLit[7] == 200;
		snprintf(buf, sizeof(buf), "%s (a glow over the shadow: %d (156 +-3; 146 without the mask), lit %d %d (200); under an additive caster: %d %d %d "
			"(200, no shadow))%s%s", pass ? "pass" : "FAIL", glowLit[0], glowLit[1], glowLit[3], addLit[0], addLit[6], addLit[7], ok ? "" : "; ", ok ? "" : error.c_str());
		if (pass)
			m_report.Line("ext.shadow.glow", buf);
		else
			m_report.Fail("ext.shadow.glow", buf);
	}
	// rscale: inside the scaled world (render scale 1.5 and 2) the shadow is armed and lands where it does at scale 1 (the
	// downsampled picture: the shadow 125 +-3, the lit ground 200 +-1, the caster 64 +-1)
	{
		const RemasterWorldSettings worldOff = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f,
			REMASTER_WORLD_RESOLVE_AUTO };
		const float scales[2] = { 1.5f, 2.0f };
		bool pass = true;
		std::string detail;
		for (int k = 0; k < 2; ++k)
		{
			RemasterWorldSettings ws = worldOff;
			ws.renderScale = scales[k];
			ws.lodBias = -(float)(log((double)scales[k]) / log(2.0));
			int got[8] = {};
			BOOL armed = FALSE;
			const bool drawn = ext->SetWorldSettings(&ws) && ext->SetShadowSettings(&on) && DrawShadowScene(m_dev, ext, false, armed, probes, 8, got, error);
			ext->SetShadowSettings(&offSettings);
			ext->SetWorldSettings(&worldOff);
			const bool okScale = drawn && armed && abs(got[0] - 125) <= 3 && abs(got[1] - 200) <= 1 && abs(got[2] - 200) <= 1 && abs(got[3] - 200) <= 1
				&& abs(got[4] - 200) <= 1 && abs(got[5] - 0x40) <= 1;
			pass = pass && okScale;
			char part[192];
			snprintf(part, sizeof(part), "%sscale %.1f: armed %d, shadow %d, lit %d %d %d %d, caster %d%s", k ? "; " : "", scales[k], (int)armed, got[0], got[1], got[2],
				got[3], got[4], got[5], drawn ? "" : " (not drawn)");
			detail += part;
		}
		snprintf(buf, sizeof(buf), "%s (%s)", pass ? "pass" : "FAIL", detail.c_str());
		if (pass)
			m_report.Line("ext.shadow.scaled", buf);
		else
			m_report.Fail("ext.shadow.scaled", buf);
	}
}

// F6 (version 16): one frame with a sloped opaque ground (z = 0.1 x, view depth 1000 / (1 + 0.1 x_ndc) along the screen's
// x) and a particle quad at view depth 1000 over x -1000..0, y -500..500 (the screen's left half, its middle half in y),
// texture coordinates 0..1 (size 1000), drawn in the PARTICLES pass with the given blend. Where the ground is behind the
// particle (the left half) it is (1000 / (1 + 0.1 x) - 1000) units behind it. Returns the red channel at the probes (ndc x
// at y = 0) and, optionally, the whole picture.
struct SoftSceneOptions
{
	bool arm = false;	///< SetSoftParticleFrame(TRUE) in the PARTICLES pass
	UINT cls = REMASTER_SOFT_BILLBOARD;	///< SetSoftParticleClass for the particle
	DWORD src = D3DBLEND_ONE, dst = D3DBLEND_ONE;
	DWORD color = 0xFF808080;
	BOOL armed = FALSE;	///< out
	int spriteAlpha = 0;	///< smokefix: 1 = the particle is a 256 x 256 sprite whose alpha rises 0x10..0xF0 to the right (as a smoke puff has it: in its
				///< texture, with mips), 2 = the same in steps of 4 / 255 at full size, as 8-bit and BC3 textures have; color's alpha is not used
	DWORD colorRight = 0;	///< fx track: if not 0, the colour of the particle's right edge (x 0; the left edge, x -1000, has color)
	const RemasterFxFrame* fx = nullptr;	///< fx track: SetFxFrame after arming (nullptr = not called)
	BOOL fxArmed = FALSE;	///< out
	const RemasterFxFrame* fxScene = nullptr;	///< fx track: SetFxFrame inside OPAQUE after the ground (the scene lights)
	BOOL fxSceneArmed = FALSE;	///< out
	bool occluder = false;	///< fx track: an opaque grey quad at z -75 over x -1010..-968, y 20..45 (above the probe row, off its line of sight)
	const RemasterFogFrame* fog = nullptr;	///< fog track: SetFogFrame inside OPAQUE after the ground, and WorldSceneDone before WORLD ends
	BOOL fogArmed = FALSE;	///< out
};

/// smokefix: the sprite of SoftSceneOptions::spriteAlpha, grey 0x80
static IDirect3DTexture8* MakeSpriteAlpha(IDirect3DDevice8* dev, bool stepped)
{
	IDirect3DTexture8* tex = nullptr;
	if (FAILED(dev->CreateTexture(256, 256, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex)))
		return nullptr;
	for (UINT level = 0; level < tex->GetLevelCount(); ++level)
	{
		const UINT size = 256u >> level;
		D3DLOCKED_RECT lr;
		if (FAILED(tex->LockRect(level, &lr, nullptr, 0)))
		{
			tex->Release();
			return nullptr;
		}
		for (UINT y = 0; y < size; ++y)
		{
			DWORD* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lr.pBits) + (size_t)y * lr.Pitch);
			for (UINT x = 0; x < size; ++x)
			{
				DWORD a = (DWORD)(16.0f + 224.0f * ((float)x + 0.5f) / (float)size + 0.5f);
				if (stepped && level == 0)
					a &= ~3u;
				row[x] = (a << 24) | 0x808080u;
			}
		}
		tex->UnlockRect(level);
	}
	return tex;
}

static bool DrawSoftScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, SoftSceneOptions& o, const float* probes, int probeCount, int* red,
	float* probeNdc, std::string& error, std::vector<DWORD>* image0 = nullptr)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	IDirect3DTexture8* sprite = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "no back buffer or automatic depth buffer";
			break;
		}
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (FAILED(dev->CreateImageSurface(bd.Width, bd.Height, bd.Format, &image)))
		{
			error = "CreateImageSurface failed";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		D3DMATRIX identity = {};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		D3DMATRIX view = identity;	// view = (x, y, 1000 - z)
		view._33 = -1.0f;
		view._43 = 1000.0f;
		const float zn = 10.0f, zf = 4000.0f;
		D3DMATRIX proj = {};
		proj._11 = 1.0f;
		proj._22 = 1.0f;
		proj._33 = zf / (zf - zn);
		proj._34 = 1.0f;
		proj._43 = -zn * zf / (zf - zn);
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetTransform(D3DTS_VIEW, &view);
		dev->SetTransform(D3DTS_PROJECTION, &proj);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
			{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		struct V { float x, y, z; DWORD c; float u, v; };
		const V ground[4] = { { -2000.0f, -2000.0f, -200.0f, 0xFF404040, 0.0f, 0.0f }, { 2000.0f, -2000.0f, 200.0f, 0xFF404040, 1.0f, 0.0f },
			{ -2000.0f, 2000.0f, -200.0f, 0xFF404040, 0.0f, 1.0f }, { 2000.0f, 2000.0f, 200.0f, 0xFF404040, 1.0f, 1.0f } };
		const DWORD c = o.color;
		const DWORD cr = o.colorRight ? o.colorRight : c;
		const V particle[4] = { { -1000.0f, -500.0f, 0.0f, c, 0.0f, 1.0f }, { 0.0f, -500.0f, 0.0f, cr, 1.0f, 1.0f },
			{ -1000.0f, 500.0f, 0.0f, c, 0.0f, 0.0f }, { 0.0f, 500.0f, 0.0f, cr, 1.0f, 0.0f } };
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
		HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, ground, sizeof(V));
		if (o.occluder && SUCCEEDED(hr))
		{
			const V block[4] = { { -1010.0f, 20.0f, -75.0f, 0xFF404040, 0.0f, 0.0f }, { -968.0f, 20.0f, -75.0f, 0xFF404040, 1.0f, 0.0f },
				{ -1010.0f, 45.0f, -75.0f, 0xFF404040, 0.0f, 1.0f }, { -968.0f, 45.0f, -75.0f, 0xFF404040, 1.0f, 1.0f } };
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, block, sizeof(V));
		}
		o.fxSceneArmed = o.fxScene ? ext->SetFxFrame(o.fxScene) : FALSE;
		o.fogArmed = o.fog ? ext->SetFogFrame(o.fog) : FALSE;
		ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
		ext->MarkPass(REMASTER_PASS_PARTICLES, TRUE);
		o.armed = o.arm ? ext->SetSoftParticleFrame(TRUE) : FALSE;
		o.fxArmed = o.fx ? ext->SetFxFrame(o.fx) : FALSE;
		ext->SetSoftParticleClass(o.cls);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		dev->SetRenderState(D3DRS_SRCBLEND, o.src);
		dev->SetRenderState(D3DRS_DESTBLEND, o.dst);
		const DWORD samplerStates[5] = { D3DTSS_MAGFILTER, D3DTSS_MINFILTER, D3DTSS_MIPFILTER, D3DTSS_ADDRESSU, D3DTSS_ADDRESSV };
		DWORD samplerSaved[5] = {};
		if (o.spriteAlpha)
		{
			sprite = MakeSpriteAlpha(dev, o.spriteAlpha == 2);
			if (!sprite)
				hr = E_FAIL;
			const DWORD wanted[5] = { D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTADDRESS_CLAMP, D3DTADDRESS_CLAMP };
			for (int i = 0; i < 5; ++i)
			{
				dev->GetTextureStageState(0, (D3DTEXTURESTAGESTATETYPE)samplerStates[i], &samplerSaved[i]);
				dev->SetTextureStageState(0, (D3DTEXTURESTAGESTATETYPE)samplerStates[i], wanted[i]);
			}
			dev->SetTexture(0, sprite);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		}
		if (SUCCEEDED(hr))
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, particle, sizeof(V));
		if (o.spriteAlpha)
		{
			dev->SetTexture(0, nullptr);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			for (int i = 0; i < 5; ++i)
				dev->SetTextureStageState(0, (D3DTEXTURESTAGESTATETYPE)samplerStates[i], samplerSaved[i]);
		}
		ext->SetSoftParticleClass(REMASTER_SOFT_NONE);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		ext->MarkPass(REMASTER_PASS_PARTICLES, FALSE);
		if (o.fog)
			ext->WorldSceneDone();
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		dev->SetTransform(D3DTS_VIEW, &identity);
		dev->SetTransform(D3DTS_PROJECTION, &identity);
		if (FAILED(hr))
		{
			error = "DrawPrimitiveUP failed";
			break;
		}
		std::vector<DWORD> pixels;
		if (FAILED(dev->CopyRects(bb, nullptr, 0, image, nullptr)) || !ReadImage(image, bd.Width, bd.Height, pixels))
		{
			error = "reading the back buffer failed";
			break;
		}
		for (int i = 0; i < probeCount; ++i)
		{
			const UINT px = (UINT)((probes[i] + 1.0f) * 0.5f * bd.Width), py = bd.Height / 2;
			red[i] = (int)((pixels[(size_t)py * bd.Width + px] >> 16) & 0xFF);
			if (probeNdc)
				probeNdc[i] = ((float)px + 0.5f) / (float)bd.Width * 2.0f - 1.0f;
		}
		if (image0)
			image0->swap(pixels);
		ok = true;
	} while (false);
	SafeRelease(sprite);
	SafeRelease(image);
	SafeRelease(bb);
	SafeRelease(ds);
	return ok;
}

void SelfTest::TestSoftParticles(IRemasterD3D11Ext* ext)
{
	char buf[1024];
	RemasterSoftParticleSettings on = {};
	on.size = sizeof(on);
	on.enabled = 1;
	on.fade = 0.5f;
	on.minDistance = 1.0f;
	on.maxDistance = 40.0f;
	on.constDistance = 50.0f;
	on.streakDistance = 4.0f;
	on.curve = REMASTER_SOFT_CURVE_LINEAR;
	on.depthRule = REMASTER_SOFT_DEPTH_MINMAX;
	on.classes = (1u << REMASTER_SOFT_BILLBOARD) | (1u << REMASTER_SOFT_STREAK) | (1u << REMASTER_SOFT_VOLUME);
	RemasterSoftParticleSettings offSettings = {};
	offSettings.size = sizeof(offSettings);
	offSettings.fade = 0.5f;
	offSettings.minDistance = 1.0f;
	offSettings.maxDistance = 40.0f;
	offSettings.streakDistance = 4.0f;
	{
		int accepted = 0;
		RemasterSoftParticleSettings bad = on;
		bad.size -= 4;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.enabled = 3;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.fade = 5.0f;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.fade = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.maxDistance = 0.5f;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.constDistance = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.curve = 3;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.depthRule = 3;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.classes = 1;	// class 0 is not a class
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.reserved[2] = 1;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		bad = on;
		bad.glowFloor = 1.5f;
		accepted += ext->SetSoftParticleSettings(&bad) ? 1 : 0;
		const BOOL frameOff = ext->SetSoftParticleFrame(TRUE);	// off, and outside any pass
		const BOOL classBad = ext->SetSoftParticleClass(4);
		snprintf(buf, sizeof(buf), "%d of 11 bad settings accepted, a frame while off %s, class 4 %s", accepted, frameOff ? "accepted" : "refused",
			classBad ? "accepted" : "refused");
		if (accepted || frameOff || classBad)
			m_report.Fail("ext.soft.settings", buf);
		else
			m_report.Line("ext.soft.settings", buf);
	}
	const float probes[6] = { -0.9f, -0.6f, -0.3f, -0.1f, -0.02f, 0.5f };
	float ndc[6] = {};
	std::string error;
	// Classic pictures (the settings off) of every blend, then the same with the settings on
	struct BlendCase { const char* name; DWORD src, dst, color; };
	const BlendCase cases[5] = { { "additive", D3DBLEND_ONE, D3DBLEND_ONE, 0xFF808080 }, { "alpha", D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0x80FFFFFF },
		{ "addalpha", D3DBLEND_SRCALPHA, D3DBLEND_ONE, 0x80808080 }, { "multiply", D3DBLEND_ZERO, D3DBLEND_SRCCOLOR, 0xFF202020 },
		{ "modulate2x", D3DBLEND_DESTCOLOR, D3DBLEND_SRCCOLOR, 0xFFC0C0C0 } };
	std::vector<DWORD> classic[5];
	int classicRed[5][6] = {};
	bool ok = ext->SetSoftParticleSettings(&offSettings) ? true : (error = "SetSoftParticleSettings refused off", false);
	for (int k = 0; ok && k < 5; ++k)
	{
		SoftSceneOptions o;
		o.arm = true;
		o.src = cases[k].src;
		o.dst = cases[k].dst;
		o.color = cases[k].color;
		ok = DrawSoftScene(m_dev, ext, o, probes, 6, classicRed[k], ndc, error, &classic[k]);
		if (ok && o.armed)
		{
			ok = false;
			error = "a frame was armed with the settings off";
		}
	}
	// ext.soft.off: on, but the pass not armed / the draw not marked: the classic picture
	if (ok)
	{
		bool same = ext->SetSoftParticleSettings(&on) ? true : false;
		std::vector<DWORD> notArmed, notMarked;
		int r[6];
		SoftSceneOptions o1;
		o1.arm = false;
		SoftSceneOptions o2;
		o2.arm = true;
		o2.cls = REMASTER_SOFT_NONE;
		ok = same && DrawSoftScene(m_dev, ext, o1, probes, 6, r, nullptr, error, &notArmed) && DrawSoftScene(m_dev, ext, o2, probes, 6, r, nullptr, error, &notMarked);
		same = ok && notArmed == classic[0] && notMarked == classic[0] && o2.armed;
		snprintf(buf, sizeof(buf), "%s (on, pass not armed: %s; armed %d, draw not marked: %s)", same ? "pass" : "FAIL", ok && notArmed == classic[0] ? "classic" : "differs",
			(int)o2.armed, ok && notMarked == classic[0] ? "classic" : "differs");
		if (same)
			m_report.Line("ext.soft.off", buf);
		else
			m_report.Fail("ext.soft.off", buf);
	}
	// ext.soft.fade / ext.soft.blend: linear fade over 50 units; expected = the classic blend lerped towards the ground by f
	if (ok)
	{
		for (int k = 0; ok && k < 5; ++k)
		{
			SoftSceneOptions o;
			o.arm = true;
			o.src = cases[k].src;
			o.dst = cases[k].dst;
			o.color = cases[k].color;
			int soft[6] = {};
			ok = DrawSoftScene(m_dev, ext, o, probes, 6, soft, nullptr, error);
			if (!ok)
				break;
			bool pass = o.armed != FALSE;
			std::string detail;
			for (int i = 0; i < 6; ++i)
			{
				const double behind = 1000.0 / (1.0 + 0.1 * ndc[i]) - 1000.0;
				const double f = ndc[i] >= 0.0 ? 1.0 : (behind <= 0.0 ? 0.0 : (behind >= 50.0 ? 1.0 : behind / 50.0));
				const int expect = (int)floor(64.0 + (classicRed[k][i] - 64.0) * f + 0.5);
				const bool within = abs(soft[i] - expect) <= 2;
				pass = pass && within;
				char part[64];
				snprintf(part, sizeof(part), "%s%d/%d", i ? " " : "", soft[i], expect);
				detail += part;
			}
			snprintf(buf, sizeof(buf), "%s (%s, armed %d; probes x %.2f..%.2f got/expected: %s; classic %d %d)", pass ? "pass" : "FAIL", cases[k].name, (int)o.armed,
				ndc[0], ndc[5], detail.c_str(), classicRed[k][0], classicRed[k][4]);
			const char* key = k == 0 ? "ext.soft.fade" : "ext.soft.blend";
			if (pass)
				m_report.Line(key, buf);
			else
				m_report.Fail(key, buf);
		}
	}
	// ext.soft.glow: a glow floor of 0.5 is accepted; glowfix: a big additive sprite (this quad) gets no floor, so it fades as before; the alpha draw is
	// not additive and fades as before
	if (ok)
	{
		RemasterSoftParticleSettings glow = on;
		glow.glowFloor = 0.5f;
		ok = ext->SetSoftParticleSettings(&glow) ? true : (error = "SetSoftParticleSettings refused a glow floor of 0.5", false);
		bool pass = ok;
		std::string detail;
		for (int k = 0; ok && k < 2; ++k)
		{
			SoftSceneOptions o;
			o.arm = true;
			o.src = cases[k].src;
			o.dst = cases[k].dst;
			o.color = cases[k].color;
			int soft[6] = {};
			ok = DrawSoftScene(m_dev, ext, o, probes, 6, soft, nullptr, error);
			if (!ok)
				break;
			pass = pass && o.armed != FALSE;
			detail += k ? "; alpha " : "additive ";
			for (int i = 0; i < 6; ++i)
			{
				const double behind = 1000.0 / (1.0 + 0.1 * ndc[i]) - 1000.0;
				double f = ndc[i] >= 0.0 ? 1.0 : (behind <= 0.0 ? 0.0 : (behind >= 50.0 ? 1.0 : behind / 50.0));
				// glowfix: the floor is kept only for small glow sprites (under 10..25 world units) in front of wall-like
				// surfaces; this quad is 1000 units wide, so it fades like any other draw (the floor setting is still accepted)
				(void)k;
				const int expect = (int)floor(64.0 + (classicRed[k][i] - 64.0) * f + 0.5);
				pass = pass && abs(soft[i] - expect) <= 2;
				char part[64];
				snprintf(part, sizeof(part), "%s%d/%d", i ? " " : "", soft[i], expect);
				detail += part;
			}
		}
		pass = pass && ok;
		if (ok)
			ok = ext->SetSoftParticleSettings(&on) ? true : (error = "SetSoftParticleSettings refused on", false);
		snprintf(buf, sizeof(buf), "%s (glow floor 0.5, got/expected: %s)", pass ? "pass" : "FAIL", detail.c_str());
		if (pass)
			m_report.Line("ext.soft.glow", buf);
		else
			m_report.Fail("ext.soft.glow", buf);
	}
	// ext.soft.size: the size-aware length (fade 0.05 of the quad's size 1000 = 50 units) gives the constant 50's picture
	if (ok)
	{
		RemasterSoftParticleSettings sized = on;
		sized.constDistance = 0.0f;
		sized.fade = 0.05f;
		sized.maxDistance = 200.0f;
		SoftSceneOptions a, b;
		a.arm = b.arm = true;
		std::vector<DWORD> constant, aware;
		int ra[6], rb[6];
		ok = DrawSoftScene(m_dev, ext, a, probes, 6, ra, nullptr, error, &constant) && ext->SetSoftParticleSettings(&sized)
			&& DrawSoftScene(m_dev, ext, b, probes, 6, rb, nullptr, error, &aware);
		bool pass = ok;
		for (int i = 0; i < 6 && ok; ++i)
			pass = pass && abs(ra[i] - rb[i]) <= 1;
		snprintf(buf, sizeof(buf), "%s (size-aware %d %d %d %d %d against constant %d %d %d %d %d)", pass ? "pass" : "FAIL", rb[0], rb[1], rb[2], rb[3], rb[4],
			ra[0], ra[1], ra[2], ra[3], ra[4]);
		if (pass)
			m_report.Line("ext.soft.size", buf);
		else
			m_report.Fail("ext.soft.size", buf);
	}
	// rscale: inside the scaled world (render scale 1.5 and 2) the additive particle is softened as at scale 1, with the
	// constant length and with the size-aware one (whose world units per pixel follow the scaled world's pixels), each against
	// its own scale-1 picture: +-2
	if (ok)
	{
		const RemasterWorldSettings worldOff = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f,
			REMASTER_WORLD_RESOLVE_AUTO };
		RemasterSoftParticleSettings sized = on;
		sized.constDistance = 0.0f;
		sized.fade = 0.05f;
		sized.maxDistance = 200.0f;
		SoftSceneOptions base, baseSized;
		base.arm = baseSized.arm = true;
		int r1[6] = {}, r1s[6] = {};
		ok = ext->SetSoftParticleSettings(&on) && DrawSoftScene(m_dev, ext, base, probes, 6, r1, nullptr, error) && ext->SetSoftParticleSettings(&sized)
			&& DrawSoftScene(m_dev, ext, baseSized, probes, 6, r1s, nullptr, error);
		bool pass = ok && base.armed && baseSized.armed;
		std::string detail;
		const float scales[2] = { 1.5f, 2.0f };
		for (int k = 0; ok && k < 2; ++k)
		{
			RemasterWorldSettings ws = worldOff;
			ws.renderScale = scales[k];
			ws.lodBias = -(float)(log((double)scales[k]) / log(2.0));
			SoftSceneOptions a, b;
			a.arm = b.arm = true;
			int rc[6] = {}, rs[6] = {};
			ok = ext->SetWorldSettings(&ws) && ext->SetSoftParticleSettings(&on) && DrawSoftScene(m_dev, ext, a, probes, 6, rc, nullptr, error)
				&& ext->SetSoftParticleSettings(&sized) && DrawSoftScene(m_dev, ext, b, probes, 6, rs, nullptr, error);
			ext->SetWorldSettings(&worldOff);
			pass = pass && ok && a.armed && b.armed;
			for (int i = 0; i < 6 && ok; ++i)
				pass = pass && abs(rc[i] - r1[i]) <= 2 && abs(rs[i] - r1s[i]) <= 2;
			char part[192];
			snprintf(part, sizeof(part), "; scale %.1f: constant %d %d %d %d %d, size-aware %d %d %d %d %d", scales[k], rc[0], rc[1], rc[2], rc[3], rc[4], rs[0], rs[1],
				rs[2], rs[3], rs[4]);
			detail += part;
		}
		snprintf(buf, sizeof(buf), "%s (scale 1: constant %d %d %d %d %d, size-aware %d %d %d %d %d; classic %d %d%s)", pass ? "pass" : "FAIL", r1[0], r1[1], r1[2],
			r1[3], r1[4], r1s[0], r1s[1], r1s[2], r1s[3], r1s[4], classicRed[0][3], classicRed[0][4], detail.c_str());
		if (pass)
			m_report.Line("ext.soft.scaled", buf);
		else
			m_report.Fail("ext.soft.scaled", buf);
	}
	ext->SetSoftParticleSettings(&offSettings);
	if (!ok)
		m_report.Fail("ext.soft", error);
}

// F7 chunk 2: one frame of World + Opaque with a lit, textured quad facing the camera (view space: x right, y up, the quad at
// depth 1000 over x, y in -800..800, u = (x + 800) / 1600 or mirrored, v = (800 - y) / 1600), lit by a directional light from +x
// and the front (and, with `pointLight`, a point light and a spot light in front of it). Stage 0 modulates the texture with
// the diffuse colour; with `twoStages` stage 1 modulates by TFACTOR (white). The normal maps are armed in OPAQUE if `arm`.
struct NmSceneOptions
{
	bool arm = true;
	bool mirrorU = false;
	bool pointLight = false;
	bool twoStages = false;
	BOOL armed = FALSE;	///< out: SetNormalMapFrame's answer
};

static bool DrawNmScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, IDirect3DTexture8* tex, NmSceneOptions& o, std::vector<DWORD>& pixels, UINT& w, UINT& h,
	std::string& error)
{
	bool ok = false;
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "no back buffer or automatic depth buffer";
			break;
		}
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		w = bd.Width;
		h = bd.Height;
		if (FAILED(dev->CreateImageSurface(bd.Width, bd.Height, bd.Format, &image)))
		{
			error = "CreateImageSurface failed";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		D3DMATRIX identity = {};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		const float zn = 10.0f, zf = 4000.0f;
		D3DMATRIX proj = {};
		proj._11 = 1.0f;
		proj._22 = 1.0f;
		proj._33 = zf / (zf - zn);
		proj._34 = 1.0f;
		proj._43 = -zn * zf / (zf - zn);
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetTransform(D3DTS_VIEW, &identity);
		dev->SetTransform(D3DTS_PROJECTION, &proj);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, TRUE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
			{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD }, { D3DRS_AMBIENT, 0xFF202020 },
			{ D3DRS_COLORVERTEX, TRUE }, { D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1 }, { D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL },
			{ D3DRS_NORMALIZENORMALS, TRUE }, { D3DRS_TEXTUREFACTOR, 0xFFFFFFFF }, { D3DRS_WRAP0, 0 },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		D3DMATERIAL8 m = {};
		m.Diffuse.r = m.Diffuse.g = m.Diffuse.b = m.Diffuse.a = 1.0f;
		m.Ambient.r = m.Ambient.g = m.Ambient.b = m.Ambient.a = 1.0f;
		dev->SetMaterial(&m);
		D3DLIGHT8 sun = {};
		sun.Type = D3DLIGHT_DIRECTIONAL;
		sun.Diffuse.r = sun.Diffuse.g = sun.Diffuse.b = sun.Diffuse.a = 1.0f;
		sun.Direction.x = -0.70710678f;	// travels towards -x and +z (into the screen): lights the quad from +x and the front
		sun.Direction.z = 0.70710678f;
		dev->SetLight(0, &sun);
		dev->LightEnable(0, TRUE);
		D3DLIGHT8 point = {};
		point.Type = D3DLIGHT_POINT;
		point.Diffuse.r = point.Diffuse.g = 0.3f;
		point.Diffuse.b = 0.2f;
		point.Position.x = -300.0f;
		point.Position.z = 700.0f;
		point.Range = 2000.0f;
		point.Attenuation0 = 1.0f;
		point.Attenuation1 = 0.0005f;
		dev->SetLight(1, &point);
		D3DLIGHT8 spot = point;
		spot.Type = D3DLIGHT_SPOT;
		spot.Position.x = 300.0f;
		spot.Direction.z = 1.0f;
		spot.Theta = 0.6f;
		spot.Phi = 1.2f;
		spot.Falloff = 1.0f;
		dev->SetLight(2, &spot);
		dev->LightEnable(1, o.pointLight ? TRUE : FALSE);
		dev->LightEnable(2, o.pointLight ? TRUE : FALSE);
		dev->SetTexture(0, tex);
		dev->SetTexture(1, nullptr);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
		dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
		dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
		dev->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
		dev->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, o.twoStages ? D3DTOP_MODULATE : D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
		dev->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_TFACTOR);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, o.twoStages ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		struct V { float x, y, z, nx, ny, nz; DWORD c; float u, v; };
		const float u0 = o.mirrorU ? 1.0f : 0.0f, u1 = o.mirrorU ? 0.0f : 1.0f;
		const DWORD c = 0xFF909090;
		const V quad[4] = { { -800.0f, 800.0f, 1000.0f, 0.0f, 0.0f, -1.0f, c, u0, 0.0f }, { 800.0f, 800.0f, 1000.0f, 0.0f, 0.0f, -1.0f, c, u1, 0.0f },
			{ -800.0f, -800.0f, 1000.0f, 0.0f, 0.0f, -1.0f, c, u0, 1.0f }, { 800.0f, -800.0f, 1000.0f, 0.0f, 0.0f, -1.0f, c, u1, 1.0f } };
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
		o.armed = o.arm ? ext->SetNormalMapFrame(TRUE) : FALSE;
		HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
		ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		dev->SetTransform(D3DTS_PROJECTION, &identity);
		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetRenderState(D3DRS_AMBIENT, 0);
		dev->SetRenderState(D3DRS_NORMALIZENORMALS, FALSE);
		for (DWORD l = 0; l < 3; ++l)
			dev->LightEnable(l, FALSE);
		dev->SetTexture(0, nullptr);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_CURRENT);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		if (FAILED(hr))
		{
			error = "DrawPrimitiveUP failed";
			break;
		}
		if (FAILED(dev->CopyRects(bb, nullptr, 0, image, nullptr)) || !ReadImage(image, bd.Width, bd.Height, pixels))
		{
			error = "reading the back buffer failed";
			break;
		}
		ok = true;
	} while (false);
	SafeRelease(image);
	SafeRelease(bb);
	SafeRelease(ds);
	return ok;
}

static size_t NmDiffering(const std::vector<DWORD>& a, const std::vector<DWORD>& b)
{
	if (a.size() != b.size())
		return (size_t)-1;
	size_t n = 0;
	for (size_t i = 0; i < a.size(); ++i)
		n += (a[i] & 0xFFFFFF) != (b[i] & 0xFFFFFF) ? 1 : 0;
	return n;
}

void SelfTest::TestNormalMaps(IRemasterD3D11Ext* ext)
{
	char buf[1024];
	RemasterNormalMapSettings on = {};
	on.size = sizeof(on);
	on.enabled = 1;
	on.source = REMASTER_NM_SOURCE_FLAT;
	on.strength = 1.0f;
	on.derivedScale = 8.0f;
	RemasterNormalMapSettings offSettings = on;
	offSettings.enabled = 0;
	{
		int accepted = 0;
		RemasterNormalMapSettings bad = on;
		bad.size -= 4;
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.enabled = 2;
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.source = REMASTER_NM_SOURCE_COUNT;
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.strength = 5.0f;
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.strength = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.derivedScale = 100.0f;
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.flipY = 2;
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.reserved[0] = 1;
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.specular = 1.5f;	// F7 chunk 4
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		bad = on;
		bad.terrain = 2;	// F7 chunk 3
		accepted += ext->SetNormalMapSettings(&bad) ? 1 : 0;
		const BOOL frameOff = ext->SetNormalMapFrame(TRUE);	// off, and outside any pass
		snprintf(buf, sizeof(buf), "%d of 10 bad settings accepted, a frame while off %s", accepted, frameOff ? "accepted" : "refused");
		if (accepted || frameOff)
			m_report.Fail("ext.normalmap.settings", buf);
		else
			m_report.Line("ext.normalmap.settings", buf);
	}
	// A 64 x 64 texture: white on the left half, vertical stripes of 4 texels (white / grey) on the right half (the derived source)
	IDirect3DTexture8* tex = nullptr;
	std::string error;
	bool ok = SUCCEEDED(m_dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex)) && tex;
	if (!ok)
		error = "CreateTexture failed";
	D3DLOCKED_RECT lr;
	if (ok && SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)))
	{
		for (int y = 0; y < 64; ++y)
		{
			DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
			for (int x = 0; x < 64; ++x)
				row[x] = (x < 32 || ((x / 4) & 1) == 0) ? 0xFFFFFFFF : 0xFF808080;
		}
		tex->UnlockRect(0);
	}
	else if (ok)
	{
		ok = false;
		error = "LockRect failed";
	}
	UINT w = 0, h = 0;
	// Classic pictures (the settings off): one stage with the sun, two stages with the sun, point and spot lights; and mirrored
	std::vector<DWORD> classic1, classic2, classicMirror;
	NmSceneOptions c1, c2, cm;
	c2.pointLight = true;
	c2.twoStages = true;
	cm.mirrorU = true;
	if (ok)
		ok = ext->SetNormalMapSettings(&offSettings) ? true : (error = "SetNormalMapSettings refused off", false);
	if (ok)
		ok = DrawNmScene(m_dev, ext, tex, c1, classic1, w, h, error) && DrawNmScene(m_dev, ext, tex, c2, classic2, w, h, error)
			&& DrawNmScene(m_dev, ext, tex, cm, classicMirror, w, h, error);
	if (ok && (c1.armed || c2.armed || cm.armed))
	{
		ok = false;
		error = "a frame was armed with the settings off";
	}
	// ext.normalmap.unarmed: on (bumps), the pass not armed: the classic picture
	if (ok)
	{
		RemasterNormalMapSettings bumps = on;
		bumps.source = REMASTER_NM_SOURCE_BUMPS;
		std::vector<DWORD> img;
		NmSceneOptions o;
		o.arm = false;
		ok = ext->SetNormalMapSettings(&bumps) && DrawNmScene(m_dev, ext, tex, o, img, w, h, error);
		const size_t diff = ok ? NmDiffering(img, classic1) : 0;
		snprintf(buf, sizeof(buf), "%s (on, bumps, pass not armed: %zu px differ from the classic picture)", ok && diff == 0 ? "pass" : "FAIL", diff);
		if (ok && diff == 0)
			m_report.Line("ext.normalmap.unarmed", buf);
		else
			m_report.Fail("ext.normalmap.unarmed", buf);
	}
	// ext.normalmap.flat: the flat source (nothing linked: the draws keep the classic shaders) and the twins with a flat normal
	// (bumps at strength 0: the slope is exactly 0) both give 0 px against the classic picture (one stage, the sun; two stages, the
	// sun, a point and a spot light)
	if (ok)
	{
		std::vector<DWORD> img1, img2, img3, img4;
		NmSceneOptions o1, o2, o3, o4;
		o2.pointLight = true;
		o2.twoStages = true;
		o4.pointLight = true;
		o4.twoStages = true;
		RemasterNormalMapSettings zero = on;
		zero.source = REMASTER_NM_SOURCE_BUMPS;
		zero.strength = 0.0f;
		ok = ext->SetNormalMapSettings(&on) && DrawNmScene(m_dev, ext, tex, o1, img1, w, h, error) && DrawNmScene(m_dev, ext, tex, o2, img2, w, h, error)
			&& ext->SetNormalMapSettings(&zero) && DrawNmScene(m_dev, ext, tex, o3, img3, w, h, error) && DrawNmScene(m_dev, ext, tex, o4, img4, w, h, error);
		const size_t d1 = ok ? NmDiffering(img1, classic1) : 0, d2 = ok ? NmDiffering(img2, classic2) : 0;
		const size_t d3 = ok ? NmDiffering(img3, classic1) : 0, d4 = ok ? NmDiffering(img4, classic2) : 0;
		const bool pass = ok && o1.armed && o2.armed && o3.armed && o4.armed && d1 == 0 && d2 == 0 && d3 == 0 && d4 == 0;
		snprintf(buf, sizeof(buf), "%s (flat source, armed %d %d: %zu px and %zu px (two stages, point and spot lights) differ from the classic pictures; "
			"twins with a flat normal (bumps, strength 0): %zu px and %zu px)", pass ? "pass" : "FAIL", (int)o1.armed, (int)o2.armed, d1, d2, d3, d4);
		if (pass)
			m_report.Line("ext.normalmap.flat", buf);
		else
			m_report.Fail("ext.normalmap.flat", buf);
	}
	// ext.normalmap.orient: bumps (8 x 8 domes per texture), the sun from +x: the right side of each dome is brighter than the
	// classic picture, the left side darker; the same with the texture coordinates mirrored (the frame's handedness)
	if (ok)
	{
		RemasterNormalMapSettings bumps = on;
		bumps.source = REMASTER_NM_SOURCE_BUMPS;
		ok = ext->SetNormalMapSettings(&bumps) ? true : (error = "SetNormalMapSettings refused bumps", false);
		bool pass = ok;
		std::string detail;
		for (int k = 0; ok && k < 2; ++k)
		{
			NmSceneOptions o;
			o.mirrorU = k == 1;
			std::vector<DWORD> img;
			ok = DrawNmScene(m_dev, ext, tex, o, img, w, h, error);
			if (!ok)
				break;
			const std::vector<DWORD>& ref = k == 0 ? classic1 : classicMirror;
			// Dome 2 (counted from the left, on the white half) of row 4: centre x = -800 + 1600 * 2.5 / 8 = -300, y = 800 - 1600 * 4.5 / 8 = -100
			// (view depth 1000, so ndc = world / 1000); the probes 0.25 of a dome (50 units) left and right of the centre
			const int py = (int)((1.0 - (-0.1)) * 0.5 * h);
			const int pl = (int)((-0.35 + 1.0) * 0.5 * w), pr = (int)((-0.25 + 1.0) * 0.5 * w);
			const int gl = (int)(img[(size_t)py * w + pl] >> 8 & 0xFF), gr = (int)(img[(size_t)py * w + pr] >> 8 & 0xFF);
			const int cl = (int)(ref[(size_t)py * w + pl] >> 8 & 0xFF), cr = (int)(ref[(size_t)py * w + pr] >> 8 & 0xFF);
			const bool good = o.armed && gr > cr + 4 && gl < cl - 4;
			pass = pass && good;
			char part[160];
			snprintf(part, sizeof(part), "%s%s: left %d (classic %d), right %d (classic %d)", k ? "; " : "", k ? "mirrored" : "plain", gl, cl, gr, cr);
			detail += part;
		}
		pass = pass && ok;
		snprintf(buf, sizeof(buf), "%s (bumps, sun from +x, green: %s)", pass ? "pass" : "FAIL", detail.c_str());
		if (pass)
			m_report.Line("ext.normalmap.orient", buf);
		else
			m_report.Fail("ext.normalmap.orient", buf);
	}
	// ext.normalmap.derived: the luminance as a height: the plain white half is unchanged, the striped half gains relief
	if (ok)
	{
		RemasterNormalMapSettings derived = on;
		derived.source = REMASTER_NM_SOURCE_DERIVED;
		std::vector<DWORD> img;
		NmSceneOptions o;
		ok = ext->SetNormalMapSettings(&derived) && DrawNmScene(m_dev, ext, tex, o, img, w, h, error);
		size_t left = 0, right = 0;
		for (UINT y = h / 8; ok && y < h * 7 / 8; ++y)
			for (UINT x = w / 8; x < w * 7 / 8; ++x)
			{
				const size_t i = (size_t)y * w + x;
				if ((img[i] & 0xFFFFFF) == (classic1[i] & 0xFFFFFF))
					continue;
				// the quad's x = 0 (u = 0.5) is the screen's centre; one texel's slack around it
				if (x + w / 64 < w / 2)
					++left;
				else if (x > w / 2 + w / 64)
					++right;
			}
		const bool pass = ok && o.armed && left == 0 && right > 0;
		snprintf(buf, sizeof(buf), "%s (derived: %zu px differ on the plain half, %zu px on the striped half)", pass ? "pass" : "FAIL", left, right);
		if (pass)
			m_report.Line("ext.normalmap.derived", buf);
		else
			m_report.Fail("ext.normalmap.derived", buf);
	}
	// ext.normalmap.companion: a linked flat normal map (128, 128) gives the classic picture; one tilted towards +u (red 224) lit
	// from +x is brighter at the quad's centre; unlinked, the source (flat) again: classic
	if (ok)
	{
		IDirect3DTexture8* flatMap = nullptr;
		IDirect3DTexture8* tiltMap = nullptr;
		ok = SUCCEEDED(m_dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &flatMap)) && SUCCEEDED(m_dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8,
			D3DPOOL_MANAGED, &tiltMap)) && flatMap && tiltMap;
		for (int k = 0; ok && k < 2; ++k)
		{
			IDirect3DTexture8* t = k ? tiltMap : flatMap;
			D3DLOCKED_RECT r;
			ok = SUCCEEDED(t->LockRect(0, &r, nullptr, 0));
			if (!ok)
				break;
			for (int y = 0; y < 4; ++y)
				for (int x = 0; x < 4; ++x)
					((DWORD*)((BYTE*)r.pBits + y * r.Pitch))[x] = k ? 0xFFE080FF : 0xFF8080FF;
			t->UnlockRect(0);
		}
		if (!ok)
			error = "creating the test normal maps failed";
		RemasterNormalMapSettings linked = on;
		linked.companions = 1;
		std::vector<DWORD> imgFlat, imgTilt, imgUnlinked;
		NmSceneOptions a, b, c;
		bool badRefused = false;
		if (ok)
		{
			badRefused = !ext->SetCompanionTextures(tex, tex) && !ext->SetCompanionTextures(nullptr, flatMap);
			ok = ext->SetNormalMapSettings(&linked) && ext->SetCompanionTextures(tex, flatMap) && DrawNmScene(m_dev, ext, tex, a, imgFlat, w, h, error)
				&& ext->SetCompanionTextures(tex, tiltMap) && DrawNmScene(m_dev, ext, tex, b, imgTilt, w, h, error)
				&& ext->SetCompanionTextures(tex, nullptr) && DrawNmScene(m_dev, ext, tex, c, imgUnlinked, w, h, error);
			if (!ok && error.empty())
				error = "SetNormalMapSettings or SetCompanionTextures refused";
		}
		const size_t dFlat = ok ? NmDiffering(imgFlat, classic1) : 0, dUnlinked = ok ? NmDiffering(imgUnlinked, classic1) : 0;
		const size_t centre = (size_t)(h / 2) * w + w / 2 - w / 8;	// x = -0.25 (white half), y = 0
		const int gTilt = ok ? (int)(imgTilt[centre] >> 8 & 0xFF) : 0, gClassic = ok ? (int)(classic1[centre] >> 8 & 0xFF) : 0;
		const bool pass = ok && badRefused && a.armed && b.armed && dFlat == 0 && dUnlinked == 0 && gTilt > gClassic + 4;
		snprintf(buf, sizeof(buf), "%s (flat map %zu px differ; tilted map green %d against classic %d; unlinked %zu px differ; self-link and null diffuse %s)",
			pass ? "pass" : "FAIL", dFlat, gTilt, gClassic, dUnlinked, badRefused ? "refused" : "ACCEPTED");
		if (pass)
			m_report.Line("ext.normalmap.companion", buf);
		else
			m_report.Fail("ext.normalmap.companion", buf);
		SafeRelease(flatMap);
		SafeRelease(tiltMap);
	}
	// F7 chunk 4 (ext.normalmap.specular): a linked roughness map (roughness 0.6, metallic 1) and specular 1: the white half's
	// centre gains the sun's highlight; specular 0, or no roughness map: 0 px against the classic picture
	if (ok)
	{
		IDirect3DTexture8* rough = nullptr;
		bool okS = SUCCEEDED(m_dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &rough)) && rough;
		D3DLOCKED_RECT r;
		if (okS && SUCCEEDED(rough->LockRect(0, &r, nullptr, 0)))
		{
			for (int y = 0; y < 4; ++y)
				for (int x = 0; x < 4; ++x)
					((DWORD*)((BYTE*)r.pBits + y * r.Pitch))[x] = 0xFF99FF00;
			rough->UnlockRect(0);
		}
		else
			okS = false;
		RemasterNormalMapSettings spec = on;
		spec.companions = 1;
		spec.specular = 1.0f;
		RemasterNormalMapSettings spec0 = spec;
		spec0.specular = 0.0f;
		std::vector<DWORD> imgSpec, imgSpec0, imgNoMap;
		NmSceneOptions a, b, c;
		const bool badRefused = okS && !ext->SetCompanionRoughness(tex, tex) && !ext->SetCompanionRoughness(nullptr, rough);
		okS = okS && ext->SetNormalMapSettings(&spec) && ext->SetCompanionRoughness(tex, rough) && DrawNmScene(m_dev, ext, tex, a, imgSpec, w, h, error)
			&& ext->SetNormalMapSettings(&spec0) && DrawNmScene(m_dev, ext, tex, b, imgSpec0, w, h, error)
			&& ext->SetNormalMapSettings(&spec) && ext->SetCompanionRoughness(tex, nullptr) && DrawNmScene(m_dev, ext, tex, c, imgNoMap, w, h, error);
		ext->SetCompanionRoughness(tex, nullptr);
		const size_t centre = (size_t)(h / 2) * w + w / 2 - w / 8;	// x = -0.25 (white half), y = 0
		const size_t d0 = okS ? NmDiffering(imgSpec0, classic1) : 0, dN = okS ? NmDiffering(imgNoMap, classic1) : 0;
		const int gs = okS ? (int)(imgSpec[centre] >> 8 & 0xFF) : 0, gc = okS ? (int)(classic1[centre] >> 8 & 0xFF) : 0;
		const bool pass = okS && badRefused && a.armed && d0 == 0 && dN == 0 && gs > gc + 4;
		snprintf(buf, sizeof(buf), "%s (roughness 0.6, metallic 1, specular 1: green %d against classic %d; specular 0 %zu px, no roughness map %zu px differ; "
			"self-link and null diffuse %s)", pass ? "pass" : "FAIL", gs, gc, d0, dN, badRefused ? "refused" : "ACCEPTED");
		if (pass)
			m_report.Line("ext.normalmap.specular", buf);
		else
			m_report.Fail("ext.normalmap.specular", okS ? buf : (error.empty() ? "creating or linking the roughness map failed" : error.c_str()));
		SafeRelease(rough);
	}
	ext->SetNormalMapSettings(&offSettings);
	SafeRelease(tex);
	if (!ok)
		m_report.Fail("ext.normalmap", error);
	TestNormalMapTerrain(ext);
}

// F7 chunk 3: one frame of World + Terrain with a quad drawn like the base terrain (the game's terrain.pso, untransformed
// vertices with a colour and two coordinate sets, lighting off), facing the camera at depth 1000 over x, y in -800..800, the
// same texture on both stages, v0 = (0.5, 0.5, 0.5) with alpha 0 (the first tile only). The pass is armed if `arm`.
// F7 chunk 3b: with ps 0 the quad is drawn through the fixed-function stages instead (stage 0 = texture x diffuse, alpha from
// the texture, blended by its alpha) in the terrain class `cls` (1: terrain detail, like the roads and the 3-way blend tiles).
static bool DrawNmTerrainScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, IDirect3DTexture8* tex, DWORD ps, bool arm, BOOL& armed,
	std::vector<DWORD>& pixels, UINT& w, UINT& h, std::string& error, UINT cls = 0)
{
	bool ok = false;
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	armed = FALSE;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "no back buffer or automatic depth buffer";
			break;
		}
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		w = bd.Width;
		h = bd.Height;
		if (FAILED(dev->CreateImageSurface(bd.Width, bd.Height, bd.Format, &image)))
		{
			error = "CreateImageSurface failed";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		D3DMATRIX identity = {};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		const float zn = 10.0f, zf = 4000.0f;
		D3DMATRIX proj = {};
		proj._11 = 1.0f;
		proj._22 = 1.0f;
		proj._33 = zf / (zf - zn);
		proj._34 = 1.0f;
		proj._43 = -zn * zf / (zf - zn);
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetTransform(D3DTS_VIEW, &identity);
		dev->SetTransform(D3DTS_PROJECTION, &proj);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
			{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_WRAP0, 0 }, { D3DRS_WRAP1, 0 },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		for (DWORD st = 0; st < 2; ++st)
		{
			dev->SetTexture(st, tex);
			dev->SetTextureStageState(st, D3DTSS_TEXCOORDINDEX, st);
			dev->SetTextureStageState(st, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
			dev->SetTextureStageState(st, D3DTSS_MINFILTER, D3DTEXF_POINT);
			dev->SetTextureStageState(st, D3DTSS_MAGFILTER, D3DTEXF_POINT);
			dev->SetTextureStageState(st, D3DTSS_MIPFILTER, D3DTEXF_NONE);
			dev->SetTextureStageState(st, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
			dev->SetTextureStageState(st, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		}
		dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2);
		dev->SetPixelShader(ps);
		if (!ps)
		{
			dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		}
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		struct V { float x, y, z; DWORD c; float u0, v0, u1, v1; };
		const DWORD c = 0x00808080;
		const V quad[4] = { { -800.0f, 800.0f, 1000.0f, c, 0.0f, 0.0f, 0.0f, 0.0f }, { 800.0f, 800.0f, 1000.0f, c, 1.0f, 0.0f, 1.0f, 0.0f },
			{ -800.0f, -800.0f, 1000.0f, c, 0.0f, 1.0f, 0.0f, 1.0f }, { 800.0f, -800.0f, 1000.0f, c, 1.0f, 1.0f, 1.0f, 1.0f } };
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		ext->MarkPass(REMASTER_PASS_TERRAIN, TRUE);
		armed = arm ? ext->SetNormalMapFrame(TRUE) : FALSE;
		ext->SetNormalMapTerrainClass(cls);
		HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
		ext->SetNormalMapTerrainClass(0);
		ext->MarkPass(REMASTER_PASS_TERRAIN, FALSE);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		dev->SetPixelShader(0);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
		dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_CURRENT);
		dev->SetTransform(D3DTS_PROJECTION, &identity);
		dev->SetTexture(0, nullptr);
		dev->SetTexture(1, nullptr);
		dev->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
		if (FAILED(hr))
		{
			error = "DrawPrimitiveUP failed";
			break;
		}
		if (FAILED(dev->CopyRects(bb, nullptr, 0, image, nullptr)) || !ReadImage(image, bd.Width, bd.Height, pixels))
		{
			error = "reading the back buffer failed";
			break;
		}
		ok = true;
	} while (false);
	SafeRelease(image);
	SafeRelease(bb);
	SafeRelease(ds);
	return ok;
}

// F7 chunk 3 (ext.normalmap.terrain): the base terrain's twin. A texture whose luminance rises with u (a ramp: the height rises
// towards +x), the terrain light from +x and the front. Off, terrain 0 and the flat source: 0 px against the classic port; derived:
// the ramp's normal leans towards -x, away from the light, so the centre is darker; the light from -x: brighter.
void SelfTest::TestNormalMapTerrain(IRemasterD3D11Ext* ext)
{
	char buf[768];
	const std::vector<DWORD>* tokens = SelfTestShaderFile("terrain.pso");
	if (!tokens || tokens->empty())
	{
		m_report.Line("ext.normalmap.terrain", "skipped (terrain.pso was not handed over by the game)");
		return;
	}
	std::string error;
	DWORD ps = 0;
	IDirect3DTexture8* tex = nullptr;
	bool ok = SUCCEEDED(m_dev->CreatePixelShader(tokens->data(), &ps)) && ps != 0;
	if (!ok)
		error = "CreatePixelShader(terrain.pso) failed";
	if (ok)
		ok = SUCCEEDED(m_dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex)) && tex ? true : (error = "CreateTexture failed", false);
	D3DLOCKED_RECT lr;
	if (ok && SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)))
	{
		for (int y = 0; y < 64; ++y)
		{
			DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
			for (int x = 0; x < 64; ++x)
			{
				const DWORD g = (DWORD)(x * 4);
				row[x] = 0xFF000000 | (g << 16) | (g << 8) | g;
			}
		}
		tex->UnlockRect(0);
	}
	else if (ok)
	{
		ok = false;
		error = "LockRect failed";
	}
	RemasterNormalMapSettings on = {};
	on.size = sizeof(on);
	on.enabled = 1;
	on.source = REMASTER_NM_SOURCE_FLAT;
	on.strength = 1.0f;
	on.derivedScale = 8.0f;
	on.terrain = 1;
	RemasterNormalMapSettings offSettings = on;
	offSettings.enabled = 0;
	RemasterNormalMapTerrainLights lights = {};
	lights.size = sizeof(lights);
	lights.count = 1;
	lights.toLight[0][0] = 0.70710678f;	// towards +x and the camera (view = world here)
	lights.toLight[0][2] = -0.70710678f;
	lights.diffuse[0][0] = lights.diffuse[0][1] = lights.diffuse[0][2] = 1.0f;
	lights.texelWorld = 100.0f;	// one luminance step of 4/255 over a 25-unit texel: a slope of 0.5 at derived scale 8
	int badAccepted = 0;
	{
		RemasterNormalMapTerrainLights bad = lights;
		bad.count = 4;
		badAccepted += ext->SetNormalMapTerrainLights(&bad) ? 1 : 0;
		bad = lights;
		bad.texelWorld = 0.0f;
		badAccepted += ext->SetNormalMapTerrainLights(&bad) ? 1 : 0;
		bad = lights;
		bad.toLight[0][0] = bad.toLight[0][2] = 0.0f;
		badAccepted += ext->SetNormalMapTerrainLights(&bad) ? 1 : 0;
		bad = lights;
		bad.size = 0;
		badAccepted += ext->SetNormalMapTerrainLights(&bad) ? 1 : 0;
	}
	UINT w = 0, h = 0;
	std::vector<DWORD> classic, imgOff, imgNoTerrain, imgFlat, imgDerived, imgOpposite;
	BOOL aClassic = FALSE, aOff = FALSE, aNoTerrain = FALSE, aFlat = FALSE, aDerived = FALSE, aOpposite = FALSE;
	if (ok)
		ok = ext->SetNormalMapSettings(&offSettings) && DrawNmTerrainScene(m_dev, ext, tex, ps, false, aClassic, classic, w, h, error)
			&& ext->SetNormalMapTerrainLights(&lights) && DrawNmTerrainScene(m_dev, ext, tex, ps, true, aOff, imgOff, w, h, error);
	if (ok)
	{
		RemasterNormalMapSettings noTerrain = on;
		noTerrain.terrain = 0;
		noTerrain.source = REMASTER_NM_SOURCE_DERIVED;
		ok = ext->SetNormalMapSettings(&noTerrain) && DrawNmTerrainScene(m_dev, ext, tex, ps, true, aNoTerrain, imgNoTerrain, w, h, error)
			&& ext->SetNormalMapSettings(&on) && DrawNmTerrainScene(m_dev, ext, tex, ps, true, aFlat, imgFlat, w, h, error);
	}
	if (ok)
	{
		RemasterNormalMapSettings derived = on;
		derived.source = REMASTER_NM_SOURCE_DERIVED;
		RemasterNormalMapTerrainLights opposite = lights;
		opposite.toLight[0][0] = -opposite.toLight[0][0];
		ok = ext->SetNormalMapSettings(&derived) && DrawNmTerrainScene(m_dev, ext, tex, ps, true, aDerived, imgDerived, w, h, error)
			&& ext->SetNormalMapTerrainLights(&opposite) && DrawNmTerrainScene(m_dev, ext, tex, ps, true, aOpposite, imgOpposite, w, h, error);
		if (!ok && error.empty())
			error = "SetNormalMapSettings or SetNormalMapTerrainLights refused";
	}
	const size_t dOff = ok ? NmDiffering(imgOff, classic) : 0, dNoTerrain = ok ? NmDiffering(imgNoTerrain, classic) : 0, dFlat = ok ? NmDiffering(imgFlat, classic) : 0;
	const size_t centre = (size_t)(h / 2) * w + w / 2 + w / 16;
	const int gClassic = ok ? (int)(classic[centre] >> 8 & 0xFF) : 0, gDerived = ok ? (int)(imgDerived[centre] >> 8 & 0xFF) : 0;
	const int gOpposite = ok ? (int)(imgOpposite[centre] >> 8 & 0xFF) : 0;
	const bool pass = ok && badAccepted == 0 && !aClassic && !aOff && !aNoTerrain && aFlat && aDerived && aOpposite && dOff == 0 && dNoTerrain == 0
		&& dFlat == 0 && gDerived < gClassic - 4 && gOpposite > gClassic + 4;
	snprintf(buf, sizeof(buf), "%s (off %zu px, terrain 0 %zu px (armed %d), flat %zu px (armed %d) differ from the terrain port; derived ramp lit from +x: "
		"green %d, from -x: %d, classic %d; %d of 4 bad light sets accepted)", pass ? "pass" : "FAIL", dOff, dNoTerrain, (int)aNoTerrain, dFlat, (int)aFlat,
		gDerived, gOpposite, gClassic, badAccepted);
	if (ok && pass)
		m_report.Line("ext.normalmap.terrain", buf);
	else
		m_report.Fail("ext.normalmap.terrain", ok ? buf : error.c_str());
	// F7 chunk 3b (ext.normalmap.terraindetail): the same quad through the fixed-function stages, blended by its alpha. Class 0
	// (not terrain detail) and the flat source: 0 px against the classic draw; class 1 derived lit from +x: darker; an unknown
	// class refused.
	if (ok)
	{
		std::vector<DWORD> ffClassic, ffClass0, ffFlat, ffDerived;
		BOOL a0 = FALSE, a1 = FALSE, a2 = FALSE, a3 = FALSE;
		RemasterNormalMapSettings derived = on;
		derived.source = REMASTER_NM_SOURCE_DERIVED;
		const bool badClass = ext->SetNormalMapTerrainClass(2) != FALSE;
		bool okFF = ext->SetNormalMapSettings(&offSettings) && ext->SetNormalMapTerrainLights(&lights)
			&& DrawNmTerrainScene(m_dev, ext, tex, 0, false, a0, ffClassic, w, h, error, 1)
			&& ext->SetNormalMapSettings(&derived) && DrawNmTerrainScene(m_dev, ext, tex, 0, true, a1, ffClass0, w, h, error, 0)
			&& DrawNmTerrainScene(m_dev, ext, tex, 0, true, a3, ffDerived, w, h, error, 1)
			&& ext->SetNormalMapSettings(&on) && DrawNmTerrainScene(m_dev, ext, tex, 0, true, a2, ffFlat, w, h, error, 1);
		const size_t d0 = okFF ? NmDiffering(ffClass0, ffClassic) : 0, dF = okFF ? NmDiffering(ffFlat, ffClassic) : 0;
		const int gc = okFF ? (int)(ffClassic[centre] >> 8 & 0xFF) : 0, gd = okFF ? (int)(ffDerived[centre] >> 8 & 0xFF) : 0;
		const bool passFF = okFF && !badClass && a1 && a2 && a3 && d0 == 0 && dF == 0 && gd < gc - 4;
		snprintf(buf, sizeof(buf), "%s (fixed-function, blended: class 0 %zu px, flat %zu px differ from the classic draw; derived ramp lit from +x: green %d, "
			"classic %d; class 2 %s)", passFF ? "pass" : "FAIL", d0, dF, gd, gc, badClass ? "ACCEPTED" : "refused");
		if (passFF)
			m_report.Line("ext.normalmap.terraindetail", buf);
		else
			m_report.Fail("ext.normalmap.terraindetail", okFF ? buf : error.c_str());
	}
	// F7 chunk 3c (ext.normalmap.terrainatlas): a normal map linked to the terrain's atlas (the game's normal atlas): flat (128, 128)
	// gives the port's picture whatever the source; tilted towards +u (red 224) and lit from +x: brighter at the centre
	if (ok)
	{
		IDirect3DTexture8* flatMap = nullptr;
		IDirect3DTexture8* tiltMap = nullptr;
		bool okA = SUCCEEDED(m_dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &flatMap)) && SUCCEEDED(m_dev->CreateTexture(4, 4, 1, 0,
			D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tiltMap)) && flatMap && tiltMap;
		for (int k = 0; okA && k < 2; ++k)
		{
			IDirect3DTexture8* t = k ? tiltMap : flatMap;
			D3DLOCKED_RECT r;
			okA = SUCCEEDED(t->LockRect(0, &r, nullptr, 0));
			if (!okA)
				break;
			for (int y = 0; y < 4; ++y)
				for (int x = 0; x < 4; ++x)
					((DWORD*)((BYTE*)r.pBits + y * r.Pitch))[x] = k ? 0xFFE080FF : 0xFF8080FF;
			t->UnlockRect(0);
		}
		RemasterNormalMapSettings linked = on;
		linked.source = REMASTER_NM_SOURCE_DERIVED;
		linked.companions = 1;
		std::vector<DWORD> imgFlat, imgTilt;
		BOOL af = FALSE, at = FALSE;
		okA = okA && ext->SetNormalMapSettings(&linked) && ext->SetNormalMapTerrainLights(&lights) && ext->SetCompanionTextures(tex, flatMap)
			&& DrawNmTerrainScene(m_dev, ext, tex, ps, true, af, imgFlat, w, h, error) && ext->SetCompanionTextures(tex, tiltMap)
			&& DrawNmTerrainScene(m_dev, ext, tex, ps, true, at, imgTilt, w, h, error);
		ext->SetCompanionTextures(tex, nullptr);
		const size_t dA = okA ? NmDiffering(imgFlat, classic) : 0;
		const int gt = okA ? (int)(imgTilt[centre] >> 8 & 0xFF) : 0;
		const bool passA = okA && af && at && dA == 0 && gt > gClassic + 4;
		snprintf(buf, sizeof(buf), "%s (linked flat atlas %zu px differ from the terrain port; tilted towards +u lit from +x: green %d, classic %d)",
			passA ? "pass" : "FAIL", dA, gt, gClassic);
		if (passA)
			m_report.Line("ext.normalmap.terrainatlas", buf);
		else
			m_report.Fail("ext.normalmap.terrainatlas", okA ? buf : (error.empty() ? "creating or linking the test maps failed" : error.c_str()));
		SafeRelease(flatMap);
		SafeRelease(tiltMap);
	}
	ext->SetNormalMapSettings(&offSettings);
	SafeRelease(tex);
	if (ps)
		m_dev->DeletePixelShader(ps);
}

// F8 (chunk 2): bad water settings and frames are refused and change nothing; the settings end off.
void SelfTest::TestWater(IRemasterD3D11Ext* ext)
{
	char buf[512];
	RemasterWaterSettings on = {};
	on.size = sizeof(on);
	on.enabled = 1;
	on.reflectionStrength = 1.0f;
	on.clarity = 1.0f;
	on.waves = 1.0f;
	on.parts = REMASTER_WATER_PART_ALL;
	on.foam = 1.0f;
	on.reflection = REMASTER_WATER_REFLECTION_SCREEN;
	on.quality = 1;
	RemasterWaterSettings offSettings = on;
	offSettings.enabled = 0;
	int accepted = 0;
	RemasterWaterSettings bad = on;
	bad.size -= 4;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.enabled = 2;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.clarity = 2.5f;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.waves = std::numeric_limits<float>::quiet_NaN();
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.reflectionStrength = -0.1f;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.parts = 0x8000;	// an unknown part (0x80 is RemasterShoreWaves)
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.reserved[0] = 1;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.foam = 2.5f;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.reflection = 3;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	bad = on;
	bad.quality = 2;
	accepted += ext->SetWaterSettings(&bad) ? 1 : 0;
	RemasterWaterFrame frame = {};
	frame.size = sizeof(frame);
	frame.sunDirection[2] = -1.0f;
	frame.sunColor[0] = frame.sunColor[1] = frame.sunColor[2] = 1.0f;
	frame.ambient[0] = frame.ambient[1] = frame.ambient[2] = 0.3f;
	frame.shoreDepth = 3.0f;
	frame.minOpacity = 1.0f;
	const BOOL offFrame = ext->SetWaterFrame(&frame);	// the settings are off
	const BOOL onOk = ext->SetWaterSettings(&on);
	const BOOL outsideFrame = ext->SetWaterFrame(&frame);	// on, but outside any pass
	const BOOL nullFrame = ext->SetWaterFrame(nullptr);
	const BOOL kindBad = ext->SetWaterDraw(3, 0.0f, 0);
	const BOOL kindOk = ext->SetWaterDraw(REMASTER_WATER_DRAW_NONE, 0.0f, 0);
	const BOOL skyUnarmed = ext->SetWaterSky(nullptr);	// chunk 3b: no armed frame
	const BOOL offOk = ext->SetWaterSettings(&offSettings);
	snprintf(buf, sizeof(buf), "%d of 10 bad settings accepted, a frame while off %s, on %s, a frame outside Terrain %s, a null frame %s, kind 3 %s, kind 0 %s, a sky without a frame %s, off %s",
		accepted, offFrame ? "accepted" : "refused", onOk ? "accepted" : "refused", outsideFrame ? "accepted" : "refused", nullFrame ? "accepted" : "refused",
		kindBad ? "accepted" : "refused", kindOk ? "accepted" : "refused", skyUnarmed ? "accepted" : "refused", offOk ? "accepted" : "refused");
	if (accepted || offFrame || !onOk || outsideFrame || nullFrame || kindBad || !kindOk || skyUnarmed || !offOk)
		m_report.Fail("ext.water.settings", buf);
	else
		m_report.Line("ext.water.settings", buf);
	TestWaterDraws(ext, on, offSettings, frame);
}

// F8 chunk 3b: the water drawing scene. The camera looks down the z axis from z = 1000 (view = (x, y, 1000 - z)), as in
// DrawSoftScene. The ground slopes up along x (z = 0.1 x), so the water quad at z = 0 (x -1000..1000, y -500..500, the game's
// standing-water pixel shader DFFC98B0 with its four stages) lies over ground on the screen's left half (up to 100 units deep at
// the left edge) and is hidden by the ground on the right half; the shoreline is the middle column.
struct WaterSceneOptions
{
	bool arm = true;	///< SetWaterFrame at TERRAIN's begin
	UINT kind = REMASTER_WATER_DRAW_TRAPEZOID;	///< SetWaterDraw for the water quad
	UINT where = 0;	///< the water quad is drawn in 0: WATER, 1: OPAQUE, 2: after WORLD's end (where the UI is)
	DWORD ground = 0xFF808080;
	DWORD water = 0xFF2060A0;	///< the water's vertex colour (alpha: the classic opacity)
	DWORD shroud = 0xFFFFFFFF;	///< stage 3's texture (the shroud)
	DWORD sparkles = 0xFF000000;	///< stage 1's and 2's texture (the sparkles)
	bool object = false;	///< a red quad under the water at z -50 (x -900..-600, y -200..200), drawn in OPAQUE
	bool rh = false;	///< W3D's right-handed camera (view z = z - 1000, projection _34 = -1): the same picture
	bool tilt = false;	///< a right-handed camera at (0, -1200, 600) looking at the origin (WaterTiltView; needs rh), a flat bed at z -100, the water to y 1500
	bool wall = false;	///< tilt: a green wall (x -200..200, z 0..300) standing on the water at y 300, drawn in OPAQUE
	BOOL armed = FALSE;	///< out
};

/// F8: the tilted water scene's right-handed view (W3D's convention: the camera looks down its -z), eye (0, -1200, 600), target
/// the origin, world z up. Row vectors: view = world V.
static D3DMATRIX WaterTiltView()
{
	const double ex = 0.0, ey = -1200.0, ez = 600.0;
	double f[3] = { -ex, -ey, -ez };
	const double fl = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
	for (double& c : f)
		c /= fl;
	const double zx = -f[0], zy = -f[1], zz = -f[2];	// view z = backwards
	// x = up x z (up = world z), normalised; y = z x x
	double xx = -zy, xy = zx, xz = 0.0;
	const double xl = sqrt(xx * xx + xy * xy);
	xx /= xl;
	xy /= xl;
	const double yx = zy * xz - zz * xy, yy = zz * xx - zx * xz, yz = zx * xy - zy * xx;
	D3DMATRIX v = {};
	v._11 = (float)xx; v._21 = (float)xy; v._31 = (float)xz;
	v._12 = (float)yx; v._22 = (float)yy; v._32 = (float)yz;
	v._13 = (float)zx; v._23 = (float)zy; v._33 = (float)zz;
	v._41 = (float)-(xx * ex + xy * ey + xz * ez);
	v._42 = (float)-(yx * ex + yy * ey + yz * ez);
	v._43 = (float)-(zx * ex + zy * ey + zz * ez);
	v._44 = 1.0f;
	return v;
}

/// F8: the pixel of a world point in the tilted scene (projection _11 = _22 = 1, right-handed)
static void WaterTiltPixel(double x, double y, double z, UINT w, UINT h, double& px, double& py)
{
	const D3DMATRIX v = WaterTiltView();
	const double vx = x * v._11 + y * v._21 + z * v._31 + v._41;
	const double vy = x * v._12 + y * v._22 + z * v._32 + v._42;
	const double vz = x * v._13 + y * v._23 + z * v._33 + v._43;
	const double d = -vz;
	px = (vx / d + 1.0) * 0.5 * w;
	py = (1.0 - vy / d) * 0.5 * h;
}

static bool DrawWaterScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, DWORD waterPS, const RemasterWaterFrame& frame, WaterSceneOptions& o,
	std::vector<DWORD>& out, UINT& width, UINT& height, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	IDirect3DTexture8* tex[3] = {};
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "no back buffer or automatic depth buffer";
			break;
		}
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		if (FAILED(dev->CreateImageSurface(bd.Width, bd.Height, bd.Format, &image)))
		{
			error = "CreateImageSurface failed";
			break;
		}
		const DWORD colours[3] = { 0xFFFFFFFF, o.sparkles, o.shroud };
		bool made = true;
		for (int i = 0; i < 3 && made; ++i)
		{
			D3DLOCKED_RECT lr;
			made = SUCCEEDED(dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex[i])) && tex[i] && SUCCEEDED(tex[i]->LockRect(0, &lr, nullptr, 0));
			if (made)
			{
				*(DWORD*)lr.pBits = colours[i];
				tex[i]->UnlockRect(0);
			}
		}
		if (!made)
		{
			error = "the water scene's textures could not be made";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		D3DMATRIX identity = {};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		D3DMATRIX view = identity;	// view = (x, y, 1000 - z); right-handed: (x, y, z - 1000), visible z negative
		view._33 = o.rh ? 1.0f : -1.0f;
		view._43 = o.rh ? -1000.0f : 1000.0f;
		const float zn = 10.0f, zf = 4000.0f;
		D3DMATRIX proj = {};
		proj._11 = 1.0f;
		proj._22 = 1.0f;
		proj._33 = (o.rh ? -zf : zf) / (zf - zn);
		proj._34 = o.rh ? -1.0f : 1.0f;
		proj._43 = -zn * zf / (zf - zn);
		if (o.tilt)
			view = WaterTiltView();
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetTransform(D3DTS_VIEW, &view);
		dev->SetTransform(D3DTS_PROJECTION, &proj);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
			{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD },
			{ D3DRS_SRCBLEND, D3DBLEND_ONE }, { D3DRS_DESTBLEND, D3DBLEND_ZERO },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		for (DWORD s = 0; s < 4; ++s)
			dev->SetTextureStageState(s, D3DTSS_TEXCOORDINDEX, 0);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		struct V { float x, y, z; DWORD c; float u, v; };
		const DWORD g = o.ground;
		const float gz = o.tilt ? -100.0f : 200.0f, gz0 = o.tilt ? -100.0f : -200.0f;	// tilt: a flat bed 100 under the water
		const V ground[4] = { { -2000.0f, -2000.0f, gz0, g, 0.0f, 0.0f }, { 2000.0f, -2000.0f, gz, g, 1.0f, 0.0f },
			{ -2000.0f, 2000.0f, gz0, g, 0.0f, 1.0f }, { 2000.0f, 2000.0f, gz, g, 1.0f, 1.0f } };
		const DWORD gw = 0xFF00FF00;	// tilt: a green wall standing on the water at y 300
		const V wall[4] = { { -200.0f, 300.0f, 0.0f, gw, 0.0f, 0.0f }, { 200.0f, 300.0f, 0.0f, gw, 1.0f, 0.0f },
			{ -200.0f, 300.0f, 300.0f, gw, 0.0f, 1.0f }, { 200.0f, 300.0f, 300.0f, gw, 1.0f, 1.0f } };
		const DWORD r = 0xFFFF0000;
		const V object[4] = { { -900.0f, -200.0f, -50.0f, r, 0.0f, 0.0f }, { -600.0f, -200.0f, -50.0f, r, 1.0f, 0.0f },
			{ -900.0f, 200.0f, -50.0f, r, 0.0f, 1.0f }, { -600.0f, 200.0f, -50.0f, r, 1.0f, 1.0f } };
		const DWORD w = o.water;
		const float wy1 = o.tilt ? 1500.0f : 500.0f;
		const V water[4] = { { -1000.0f, -500.0f, 0.0f, w, 0.0f, 0.0f }, { 1000.0f, -500.0f, 0.0f, w, 1.0f, 0.0f },
			{ -1000.0f, wy1, 0.0f, w, 0.0f, 1.0f }, { 1000.0f, wy1, 0.0f, w, 1.0f, 1.0f } };
		HRESULT hr = S_OK;
		auto drawWater = [&]()
		{
			ext->SetWaterDraw(o.kind, 0.25f, o.water);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			dev->SetTexture(0, tex[0]);
			dev->SetTexture(1, tex[1]);
			dev->SetTexture(2, tex[1]);
			dev->SetTexture(3, tex[2]);
			dev->SetPixelShader(waterPS);
			if (SUCCEEDED(hr))
				hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, water, sizeof(V));
			dev->SetPixelShader(0);
			for (DWORD s = 0; s < 4; ++s)
				dev->SetTexture(s, nullptr);
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
			ext->SetWaterDraw(REMASTER_WATER_DRAW_NONE, 0.0f, 0);
		};
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		ext->MarkPass(REMASTER_PASS_TERRAIN, TRUE);
		o.armed = o.arm ? ext->SetWaterFrame(&frame) : FALSE;
		hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, ground, sizeof(V));
		ext->MarkPass(REMASTER_PASS_TERRAIN, FALSE);
		ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
		if (o.object && SUCCEEDED(hr))
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, object, sizeof(V));
		if (o.wall && SUCCEEDED(hr))
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, wall, sizeof(V));
		if (o.where == 1)
			drawWater();
		ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
		if (o.where == 0)
		{
			ext->MarkPass(REMASTER_PASS_WATER, TRUE);
			drawWater();
			ext->MarkPass(REMASTER_PASS_WATER, FALSE);
		}
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		if (o.where == 2)
			drawWater();
		dev->EndScene();
		dev->SetTransform(D3DTS_VIEW, &identity);
		dev->SetTransform(D3DTS_PROJECTION, &identity);
		if (FAILED(hr))
		{
			error = "DrawPrimitiveUP failed";
			break;
		}
		if (FAILED(dev->CopyRects(bb, nullptr, 0, image, nullptr)) || !ReadImage(image, bd.Width, bd.Height, out))
		{
			error = "reading the back buffer failed";
			break;
		}
		width = bd.Width;
		height = bd.Height;
		ok = true;
	} while (false);
	for (IDirect3DTexture8*& t : tex)
		SafeRelease(t);
	SafeRelease(image);
	SafeRelease(bb);
	SafeRelease(ds);
	return ok;
}

static int Channel(DWORD c, int i)
{
	return (int)((c >> (16 - 8 * i)) & 0xFF);	// 0 red, 1 green, 2 blue
}

// F8 chunk 3b: the drawing lines (docs\plans\F8-water.md section 6): ext.water.off, ext.water.ui, ext.water.depth,
// ext.water.shroud and ext.water.objects.
void SelfTest::TestWaterDraws(IRemasterD3D11Ext* ext, const RemasterWaterSettings& on, const RemasterWaterSettings& offSettings, const RemasterWaterFrame& frame)
{
	char buf[1024];
	std::string error;
	const DWORD ps = SelfTestCreateGameWaterPS(m_dev, false);
	if (!ps)
	{
		m_report.Fail("ext.water.draw", "the game's standing-water pixel shader (DFFC98B0) could not be assembled or created");
		return;
	}
	UINT w = 0, h = 0;
	// The classic pictures (the settings off) with the water drawn in WATER, in OPAQUE and after WORLD
	std::vector<DWORD> classic[3];
	bool ok = ext->SetWaterSettings(&offSettings) ? true : (error = "SetWaterSettings refused off", false);
	for (UINT where = 0; ok && where < 3; ++where)
	{
		WaterSceneOptions o;
		o.where = where;
		ok = DrawWaterScene(m_dev, ext, ps, frame, o, classic[where], w, h, error);
		if (ok && o.armed)
		{
			ok = false;
			error = "a frame was armed with the settings off";
		}
	}
	// ext.water.off: on, but the frame not armed / the draw not marked: the classic picture
	if (ok)
	{
		ok = ext->SetWaterSettings(&on) ? true : (error = "SetWaterSettings refused on", false);
		std::vector<DWORD> notArmed, notMarked;
		WaterSceneOptions o1, o2;
		o1.arm = false;
		o2.kind = REMASTER_WATER_DRAW_NONE;
		const UINT shadedBefore = ext->WaterDrawsShaded();
		ok = ok && DrawWaterScene(m_dev, ext, ps, frame, o1, notArmed, w, h, error) && DrawWaterScene(m_dev, ext, ps, frame, o2, notMarked, w, h, error);
		const UINT shadedOff = ext->WaterDrawsShaded() - shadedBefore;	// chunk 3c: neither draw was shaded
		const bool pass = ok && notArmed == classic[0] && notMarked == classic[0] && o2.armed && shadedOff == 0;
		snprintf(buf, sizeof(buf), "%s (on, frame not armed: %s; armed %d, draw not marked: %s; shaded draws counted %u (0))", pass ? "pass" : "FAIL",
			ok && notArmed == classic[0] ? "classic" : "differs", (int)o2.armed, ok && notMarked == classic[0] ? "classic" : "differs", shadedOff);
		if (pass)
			m_report.Line("ext.water.off", buf);
		else
			m_report.Fail("ext.water.off", buf);
	}
	// ext.water.ui: armed and marked, but drawn outside WATER (in OPAQUE, and after WORLD's end where the UI is): the classic picture
	if (ok)
	{
		std::vector<DWORD> inOpaque, afterWorld;
		WaterSceneOptions o1, o2;
		o1.where = 1;
		o2.where = 2;
		ok = DrawWaterScene(m_dev, ext, ps, frame, o1, inOpaque, w, h, error) && DrawWaterScene(m_dev, ext, ps, frame, o2, afterWorld, w, h, error);
		const bool pass = ok && o1.armed && o2.armed && inOpaque == classic[1] && afterWorld == classic[2];
		snprintf(buf, sizeof(buf), "%s (armed %d %d; a marked draw in Opaque: %s, after World: %s)", pass ? "pass" : "FAIL", (int)o1.armed, (int)o2.armed,
			ok && inOpaque == classic[1] ? "classic" : "differs", ok && afterWorld == classic[2] ? "classic" : "differs");
		if (pass)
			m_report.Line("ext.water.ui", buf);
		else
			m_report.Fail("ext.water.ui", buf);
	}
	// ext.water.depth: only the depth part; at the probes (the middle row) the colour is the formula's within 2 levels: the bed
	// (128) absorbed along the view ray towards the water's colour, faded to the bed in the last 1.5 units at the shore
	const float probes[7] = { -0.9f, -0.6f, -0.3f, -0.1f, -0.03f, -0.006f, 0.3f };
	if (ok)
	{
		RemasterWaterSettings depthOnly = on;
		depthOnly.parts = REMASTER_WATER_PART_DEPTH;
		std::vector<DWORD> img;
		WaterSceneOptions o;
		o.water = 0x402060A0;	// chunk 3f: classic opacity 64/255, so the shallow probes check the 0.75 x classic floor
		const UINT shadedBefore = ext->WaterDrawsShaded();
		ok = ext->SetWaterSettings(&depthOnly) && DrawWaterScene(m_dev, ext, ps, frame, o, img, w, h, error);
		const UINT shaded = ext->WaterDrawsShaded() - shadedBefore;	// chunk 3c: the one marked draw
		bool pass = ok && o.armed && shaded == 1;
		std::string detail;
		int previousRed = -1;
		bool monotone = true;
		// Merge fix (2026-12-09): the probes use D3D8's pixel centres (integer screen positions: D3D8on11 moves every draw half a
		// pixel, d3d8on11_draw.cpp), not D3D11's (+0.5): before, the expected colour was half a pixel too shallow, which only the
		// MSAA runs hid. With MSAA the water reads the closest of the pixel's samples (waterresolve.hlsl), and this bed rises to
		// the right, so there the bed of any point up to half a pixel right of the centre is right; without MSAA only the centre.
		D3DSURFACE_DESC probeDesc = {};
		{
			IDirect3DSurface8* probeBB = nullptr;
			if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &probeBB)) && probeBB)
			{
				probeBB->GetDesc(&probeDesc);
				probeBB->Release();
			}
		}
		const bool probeMSAA = probeDesc.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES;
		auto expectAt = [](double n, double ny, int out[3])
		{
			if (n >= 0.0)
			{
				out[0] = out[1] = out[2] = 128;	// the ground in front of the water
				return;
			}
			const double d = 1000.0 / (1.0 + 0.1 * n);	// the bed's view depth (the surface's is 1000)
			const double depthUnder = -0.1 * n * d;
			const double path = (d - 1000.0) * sqrt(1.0 + n * n + ny * ny);
			const double deep[3] = { 0x20 / 255.0, 0x60 / 255.0, 0xA0 / 255.0 };
			const double peak = deep[2];
			const double bed = 128.0 / 255.0;
			const double edge = depthUnder / 1.5 < 1.0 ? depthUnder / 1.5 : 1.0;
			for (int c = 0; c < 3; ++c)
			{
				const double sigma = (1.25 - 0.75 * deep[c] / peak) * 2.0 / 3.0;	// chunk 3d: clarity 1, the frame's shore depth 3
				const double absorbed = 1.0 - exp(-sigma * path);
				const double floorOpacity = 0.75 * (64.0 / 255.0);	// chunk 3f: 0.75 x the classic opacity (1 layer)
				const double opacity = absorbed > floorOpacity ? absorbed : floorOpacity;
				const double colour = bed + (deep[c] - bed) * opacity;
				out[c] = (int)floor((bed + (colour - bed) * edge) * 255.0 + 0.5);
			}
		};
		for (int i = 0; ok && i < 7; ++i)
		{
			const UINT px = (UINT)((probes[i] + 1.0f) * 0.5f * w), py = h / 2;
			const double n = (double)px / w * 2.0 - 1.0, ny = 1.0 - (double)py / h * 2.0;
			const DWORD got = img[(size_t)py * w + px];
			int expect[3], lo[3], hi[3];
			expectAt(n, ny, expect);
			for (int c = 0; c < 3; ++c)
				lo[c] = hi[c] = expect[c];
			if (probeMSAA)
			{
				for (int k = 1; k <= 4; ++k)
				{
					int e[3];
					expectAt(((double)px + 0.125 * k) / w * 2.0 - 1.0, ny, e);
					for (int c = 0; c < 3; ++c)
					{
						lo[c] = e[c] < lo[c] ? e[c] : lo[c];
						hi[c] = e[c] > hi[c] ? e[c] : hi[c];
					}
				}
			}
			bool within = true;
			for (int c = 0; c < 3; ++c)
				within = within && Channel(got, c) >= lo[c] - 2 && Channel(got, c) <= hi[c] + 2;
			pass = pass && within;
			if (n < 0.0)
			{
				// deeper (further left) is redder-less: red falls from the bed's 128 towards the water's 32 with depth
				if (previousRed >= 0 && Channel(got, 0) < previousRed - 1)
					monotone = false;
				previousRed = Channel(got, 0);
			}
			char part[96];
			snprintf(part, sizeof(part), "%s%.3f: %d %d %d / %d %d %d", i ? "; " : "", n, Channel(got, 0), Channel(got, 1), Channel(got, 2), expect[0], expect[1], expect[2]);
			detail += part;
		}
		pass = pass && monotone;
		snprintf(buf, sizeof(buf), "%s (armed %d, shaded draws counted %u (1), monotone %s; ndc x: got / expected rgb: %s)", pass ? "pass" : "FAIL", (int)o.armed, shaded, monotone ? "yes" : "no", detail.c_str());
		if (pass)
			m_report.Line("ext.water.depth", buf);
		else
			m_report.Fail("ext.water.depth", buf);
		if (ok)
			ok = ext->SetWaterSettings(&on) ? true : (error = "SetWaterSettings refused on", false);
	}
	// ext.water.shroud: every part on (screen reflection, foam, sparkles, glint) over a black (shrouded) ground with the shroud
	// texture black: the water stays black; with the shroud white the same scene shows water (the new shader did draw)
	if (ok)
	{
		std::vector<DWORD> shrouded, open;
		WaterSceneOptions o1, o2;
		o1.ground = o2.ground = 0xFF000000;
		o1.shroud = 0xFF000000;
		o1.sparkles = o2.sparkles = 0xFFFFFFFF;
		ok = DrawWaterScene(m_dev, ext, ps, frame, o1, shrouded, w, h, error) && DrawWaterScene(m_dev, ext, ps, frame, o2, open, w, h, error);
		int brightest = 0, openBrightest = 0;
		for (size_t i = 0; ok && i < shrouded.size(); ++i)
		{
			for (int c = 0; c < 3; ++c)
			{
				brightest = (std::max)(brightest, Channel(shrouded[i], c));
				openBrightest = (std::max)(openBrightest, Channel(open[i], c));
			}
		}
		const bool pass = ok && o1.armed && o2.armed && brightest <= 1 && openBrightest >= 16;
		snprintf(buf, sizeof(buf), "%s (armed %d %d; brightest channel shrouded %d (<= 1), open %d (>= 16))", pass ? "pass" : "FAIL", (int)o1.armed, (int)o2.armed,
			brightest, openBrightest);
		if (pass)
			m_report.Line("ext.water.shroud", buf);
		else
			m_report.Fail("ext.water.shroud", buf);
	}
	// ext.water.rain (RemasterWaterRainRipples): a frame with rain 1 is armed and, over a black (shrouded) ground with the shroud
	// texture black, the water stays black (rings, splash dots and the rougher mirror are all shrouded); a rain value outside
	// 0..1 (1.5, NaN) is refused (classic water); rain 0 gives exactly the picture without the field. The count of pixels the
	// rain changes in the open scene is reported only (this scene is 2.5 world units a pixel: the rings are faded out there).
	if (ok)
	{
		std::vector<DWORD> shrouded, open, dry, refusedImg;
		WaterSceneOptions o1, o2, o3, o4, o5;
		o1.ground = 0xFF000000;
		o1.shroud = 0xFF000000;
		o1.sparkles = o2.sparkles = o3.sparkles = 0xFFFFFFFF;
		RemasterWaterFrame wet = frame, tooWet = frame, nanWet = frame, dryFrame = frame;
		wet.rain = 1.0f;
		tooWet.rain = 1.5f;
		nanWet.rain = std::numeric_limits<float>::quiet_NaN();
		dryFrame.rain = 0.0f;
		ok = DrawWaterScene(m_dev, ext, ps, wet, o1, shrouded, w, h, error) && DrawWaterScene(m_dev, ext, ps, wet, o2, open, w, h, error)
			&& DrawWaterScene(m_dev, ext, ps, dryFrame, o3, dry, w, h, error) && DrawWaterScene(m_dev, ext, ps, tooWet, o4, refusedImg, w, h, error)
			&& DrawWaterScene(m_dev, ext, ps, nanWet, o5, refusedImg, w, h, error);
		int brightest = 0, largest = 0;
		size_t changed = 0;
		for (size_t i = 0; ok && i < shrouded.size(); ++i)
		{
			bool differs = false;
			for (int c = 0; c < 3; ++c)
			{
				brightest = (std::max)(brightest, Channel(shrouded[i], c));
				const int d = abs(Channel(open[i], c) - Channel(dry[i], c));
				largest = (std::max)(largest, d);
				differs = differs || d != 0;
			}
			changed += differs ? 1u : 0u;
		}
		const bool pass = ok && o1.armed && o2.armed && o3.armed && !o4.armed && !o5.armed && brightest <= 1;
		snprintf(buf, sizeof(buf), "%s (rain 1 armed %d %d, rain 0 armed %d; rain 1.5 armed %d (0), NaN armed %d (0); brightest channel shrouded in rain %d (<= 1); "
			"told only: rain changes %u pixels of the open scene, by at most %d levels)", pass ? "pass" : "FAIL", (int)o1.armed, (int)o2.armed, (int)o3.armed,
			(int)o4.armed, (int)o5.armed, brightest, (unsigned)changed, largest);
		if (pass)
			m_report.Line("ext.water.rain", buf);
		else
			m_report.Fail("ext.water.rain", buf);
	}
	// ext.water.caustics (RemasterWaterCaustics): a frame with caustics 1 is armed and, over a black (shrouded) ground with the
	// shroud texture black, the water stays black (the patterns are light on the bed's own picture: no bed, no light); a
	// value outside 0..1 (1.5, NaN) is refused (classic water); with the sun below the horizon caustics 1 changes nothing.
	// How many pixels the patterns change in the open scene is reported only (this scene is 2.5 world units a pixel).
	if (ok)
	{
		std::vector<DWORD> shrouded, open, plain, nightOn, nightOff, refusedImg;
		WaterSceneOptions o1, o2, o3, o4, o5, o6, o7;
		o1.ground = 0xFF000000;
		o1.shroud = 0xFF000000;
		RemasterWaterFrame lit = frame, tooLit = frame, nanLit = frame, plainFrame = frame;
		lit.caustics = 1.0f;
		tooLit.caustics = 1.5f;
		nanLit.caustics = std::numeric_limits<float>::quiet_NaN();
		plainFrame.caustics = 0.0f;
		RemasterWaterFrame sunDownOn = lit, sunDownOff = plainFrame;	// the light travels upwards: the sun is under the horizon
		sunDownOn.sunDirection[0] = sunDownOff.sunDirection[0] = 0.6f;
		sunDownOn.sunDirection[1] = sunDownOff.sunDirection[1] = 0.0f;
		sunDownOn.sunDirection[2] = sunDownOff.sunDirection[2] = 0.8f;
		ok = DrawWaterScene(m_dev, ext, ps, lit, o1, shrouded, w, h, error) && DrawWaterScene(m_dev, ext, ps, lit, o2, open, w, h, error)
			&& DrawWaterScene(m_dev, ext, ps, plainFrame, o3, plain, w, h, error) && DrawWaterScene(m_dev, ext, ps, tooLit, o4, refusedImg, w, h, error)
			&& DrawWaterScene(m_dev, ext, ps, nanLit, o5, refusedImg, w, h, error) && DrawWaterScene(m_dev, ext, ps, sunDownOn, o6, nightOn, w, h, error)
			&& DrawWaterScene(m_dev, ext, ps, sunDownOff, o7, nightOff, w, h, error);
		int brightest = 0, largest = 0, nightLargest = 0;
		size_t changed = 0;
		for (size_t i = 0; ok && i < shrouded.size(); ++i)
		{
			bool differs = false;
			for (int c = 0; c < 3; ++c)
			{
				brightest = (std::max)(brightest, Channel(shrouded[i], c));
				const int d = abs(Channel(open[i], c) - Channel(plain[i], c));
				largest = (std::max)(largest, d);
				differs = differs || d != 0;
				nightLargest = (std::max)(nightLargest, abs(Channel(nightOn[i], c) - Channel(nightOff[i], c)));
			}
			changed += differs ? 1u : 0u;
		}
		const bool pass = ok && o1.armed && o2.armed && o3.armed && !o4.armed && !o5.armed && o6.armed && o7.armed && brightest <= 1 && nightLargest == 0;
		snprintf(buf, sizeof(buf), "%s (caustics 1 armed %d %d, 0 armed %d; 1.5 armed %d (0), NaN armed %d (0); brightest channel shrouded %d (<= 1); sun under the "
			"horizon: largest change %d (0); told only: the patterns change %u pixels of the open scene, by at most %d levels)", pass ? "pass" : "FAIL", (int)o1.armed,
			(int)o2.armed, (int)o3.armed, (int)o4.armed, (int)o5.armed, brightest, nightLargest, (unsigned)changed, largest);
		if (pass)
			m_report.Line("ext.water.caustics", buf);
		else
			m_report.Fail("ext.water.caustics", buf);
	}
	// ext.water.objects: a red object under half-opaque water (vertex alpha 0x80) is at least as visible as with the classic draw
	if (ok)
	{
		RemasterWaterSettings depthOnly = on;
		depthOnly.parts = REMASTER_WATER_PART_DEPTH;
		std::vector<DWORD> classicImg, newImg;
		WaterSceneOptions oc, on2;
		oc.object = on2.object = true;
		oc.water = on2.water = 0x802060A0;
		ok = ext->SetWaterSettings(&offSettings) && DrawWaterScene(m_dev, ext, ps, frame, oc, classicImg, w, h, error) && ext->SetWaterSettings(&depthOnly)
			&& DrawWaterScene(m_dev, ext, ps, frame, on2, newImg, w, h, error);
		bool pass = ok && on2.armed;
		std::string detail;
		const float objectProbes[3] = { -0.84f, -0.75f, -0.66f };
		for (int i = 0; ok && i < 3; ++i)
		{
			const UINT px = (UINT)((objectProbes[i] + 1.0f) * 0.5f * w), py = h / 2;
			const DWORD c0 = classicImg[(size_t)py * w + px], c1 = newImg[(size_t)py * w + px];
			const int red[3] = { 255, 0, 0 };
			for (int c = 0; c < 3; ++c)
				pass = pass && abs(Channel(c1, c) - red[c]) <= abs(Channel(c0, c) - red[c]) + 2;
			pass = pass && Channel(c0, 0) > Channel(c0, 2);	// the object is there in the classic picture
			char part[96];
			snprintf(part, sizeof(part), "%s%.2f: new %d %d %d, classic %d %d %d", i ? "; " : "", objectProbes[i], Channel(c1, 0), Channel(c1, 1), Channel(c1, 2),
				Channel(c0, 0), Channel(c0, 1), Channel(c0, 2));
			detail += part;
		}
		snprintf(buf, sizeof(buf), "%s (armed %d; %s)", pass ? "pass" : "FAIL", (int)on2.armed, detail.c_str());
		if (pass)
			m_report.Line("ext.water.objects", buf);
		else
			m_report.Fail("ext.water.objects", buf);
	}
	// ext.water.rh: W3D's camera is right-handed (projection _34 = -1). The same scene seen through a right-handed view and
	// projection is the same picture, so with every part on (depth, refraction, reflection, foam, glint, an object under the
	// water) the water must come out the same as with the left-handed camera (reviewer pass 2: positions were mirrored).
	if (ok)
	{
		std::vector<DWORD> lhImg, rhImg, classicImg;
		WaterSceneOptions ol, orh, oc;
		ol.object = orh.object = oc.object = true;
		ol.sparkles = orh.sparkles = oc.sparkles = 0xFFFFFFFF;
		orh.rh = oc.rh = true;
		ok = ext->SetWaterSettings(&offSettings) && DrawWaterScene(m_dev, ext, ps, frame, oc, classicImg, w, h, error) && ext->SetWaterSettings(&on)
			&& DrawWaterScene(m_dev, ext, ps, frame, ol, lhImg, w, h, error) && DrawWaterScene(m_dev, ext, ps, frame, orh, rhImg, w, h, error);
		int maxDiff = 0, maxFromClassic = 0;
		for (size_t i = 0; ok && i < lhImg.size(); ++i)
		{
			for (int c = 0; c < 3; ++c)
			{
				maxDiff = (std::max)(maxDiff, abs(Channel(lhImg[i], c) - Channel(rhImg[i], c)));
				maxFromClassic = (std::max)(maxFromClassic, abs(Channel(rhImg[i], c) - Channel(classicImg[i], c)));
			}
		}
		const bool pass = ok && ol.armed && orh.armed && maxDiff <= 2 && maxFromClassic >= 8;
		snprintf(buf, sizeof(buf), "%s (armed %d %d; largest left- vs right-handed difference %d (<= 2), right-handed vs classic %d (>= 8: the new water drew))",
			pass ? "pass" : "FAIL", (int)ol.armed, (int)orh.armed, maxDiff, maxFromClassic);
		if (pass)
			m_report.Line("ext.water.rh", buf);
		else
			m_report.Fail("ext.water.rh", buf);
	}
	// ext.water.reflect: a right-handed camera looking down at 27 degrees over flat water with a green wall standing on it
	// (y 300, x -200..200, up to z 300). With only the reflection part, no waves, and the debug view waterreflect (the screen
	// reflection times its confidence; dark magenta where the sky is used): the wall's mirror image below the water line (the
	// pixel of (0, 300, -100)) is green; beside it (the pixel of (600, 300, -100)) the sky; and without the wall the mirror pixel is the sky too.
	if (ok)
	{
		RemasterWaterSettings reflectOnly = on;
		reflectOnly.parts = REMASTER_WATER_PART_REFLECTION;
		reflectOnly.reflection = REMASTER_WATER_REFLECTION_SCREEN;
		reflectOnly.waves = 0.0f;
		std::vector<DWORD> withWall, noWall;
		WaterSceneOptions ow, on0;
		ow.rh = on0.rh = true;
		ow.tilt = on0.tilt = true;
		ow.wall = true;
		ok = ext->SetWaterSettings(&reflectOnly) ? true : (error = "SetWaterSettings refused the reflection-only settings", false);
		const BOOL viewOk = ok ? ext->SetDebugView(REMASTER_DEBUG_VIEW_WATER_REFLECT) : FALSE;
		ok = ok && DrawWaterScene(m_dev, ext, ps, frame, ow, withWall, w, h, error) && DrawWaterScene(m_dev, ext, ps, frame, on0, noWall, w, h, error);
		ext->SetDebugView(REMASTER_DEBUG_VIEW_OFF);
		bool pass = ok && viewOk && ow.armed && on0.armed;
		std::string detail;
		if (ok)
		{
			double mx, my, sx, sy;
			WaterTiltPixel(0.0, 300.0, -100.0, w, h, mx, my);
			WaterTiltPixel(600.0, 300.0, -100.0, w, h, sx, sy);
			const bool onScreen = mx >= 0.0 && my >= 0.0 && sx >= 0.0 && sy >= 0.0 && mx < (double)w && my < (double)h && sx < (double)w && sy < (double)h;
			if (!onScreen)	// reviewer pass 6: never read outside the picture
			{
				mx = my = sx = sy = 0.0;
				pass = false;
			}
			const DWORD mirror = withWall[(size_t)my * w + (size_t)mx], beside = withWall[(size_t)sy * w + (size_t)sx];
			const int greenNoWall = Channel(noWall[(size_t)my * w + (size_t)mx], 1);	// the same pixel without the wall: the sky
			pass = pass && Channel(mirror, 1) >= 128 && Channel(mirror, 0) <= 40 && Channel(beside, 1) <= 8 && greenNoWall <= 8;
			char part[320];
			snprintf(part, sizeof(part), "mirror pixel (%d, %d): %d %d %d (green >= 128); beside (%d, %d): %d %d %d (green <= 8); the mirror pixel without the wall: green %d (<= 8)",
				(int)mx, (int)my, Channel(mirror, 0), Channel(mirror, 1), Channel(mirror, 2), (int)sx, (int)sy, Channel(beside, 0), Channel(beside, 1), Channel(beside, 2), greenNoWall);
			detail = part;
		}
		snprintf(buf, sizeof(buf), "%s (debug view %d, armed %d %d; %s)", pass ? "pass" : "FAIL", (int)viewOk, (int)ow.armed, (int)on0.armed, detail.c_str());
		if (pass)
			m_report.Line("ext.water.reflect", buf);
		else
			m_report.Fail("ext.water.reflect", buf);
	}
	// ext.water.foam: only the foam part (foam 2 with a shore depth of 6: a band 0.5 x 6 x 2 = 6 units deep) with the debug view
	// waterfoam (black outside the band, dark blue to white inside it) on the sloped scene: along the middle row every water
	// pixel more than 0.4 units deeper than the band is black, every one 0.4 units shallower is inside it, and some foam shows
	ext->SetDebugView(REMASTER_DEBUG_VIEW_OFF);
	if (ok)
	{
		RemasterWaterSettings foamOnly = on;
		foamOnly.parts = REMASTER_WATER_PART_FOAM;
		foamOnly.foam = 2.0f;
		std::vector<DWORD> img;
		WaterSceneOptions o;
		ok = ext->SetWaterSettings(&foamOnly) ? true : (error = "SetWaterSettings refused the foam-only settings", false);
		const BOOL viewOk = ok ? ext->SetDebugView(REMASTER_DEBUG_VIEW_WATER_FOAM) : FALSE;
		RemasterWaterFrame foamFrame = frame;	// chunk 3d: the band is half the shore depth x the foam setting
		foamFrame.shoreDepth = 6.0f;
		ok = ok && DrawWaterScene(m_dev, ext, ps, foamFrame, o, img, w, h, error);
		ext->SetDebugView(REMASTER_DEBUG_VIEW_OFF);
		const double band = 6.0;
		int outsideWrong = 0, insideWrong = 0, inside = 0, outside = 0, foamy = 0;
		int firstWrongX = -1;
		DWORD firstWrong = 0;
		const UINT py = h / 2;
		// chunk 3d: from the third column (3c's run had one wrong pixel, at x 0 only: the screen's edge column is not the foam's
		// rule; the colour of any wrong pixel is reported)
		for (UINT px = 2; ok && px < w; ++px)
		{
			const double n = ((double)px + 0.5) / w * 2.0 - 1.0;
			if (n > -3.0 / w)
				break;	// the shore column and the ground in front of the water
			const double d = 1000.0 / (1.0 + 0.1 * n);
			const double under = -0.1 * n * d;
			const DWORD c = img[(size_t)py * w + px];
			if (under > band + 0.4)
			{
				++outside;
				if (Channel(c, 0) > 2 || Channel(c, 1) > 2 || Channel(c, 2) > 2)
				{
					++outsideWrong;
					if (firstWrongX < 0) { firstWrongX = (int)px; firstWrong = c; }
				}
			}
			else if (under < band - 0.4)
			{
				++inside;
				if (Channel(c, 2) < 60)
				{
					++insideWrong;
					if (firstWrongX < 0) { firstWrongX = (int)px; firstWrong = c; }
				}
				if (Channel(c, 1) >= 128)
					++foamy;
			}
		}
		const bool pass = ok && viewOk && o.armed && outside > 0 && inside > 0 && outsideWrong == 0 && insideWrong == 0 && foamy > 0;
		snprintf(buf, sizeof(buf), "%s (debug view %d, armed %d; middle row: %d pixels deeper than the band, %d not black; %d inside it, %d not blue; %d with foam (> 0); first wrong x %d: %d %d %d)",
			pass ? "pass" : "FAIL", (int)viewOk, (int)o.armed, outside, outsideWrong, inside, insideWrong, foamy, firstWrongX,
			Channel(firstWrong, 0), Channel(firstWrong, 1), Channel(firstWrong, 2));
		if (pass)
			m_report.Line("ext.water.foam", buf);
		else
			m_report.Fail("ext.water.foam", buf);
	}
	// G60: ext.water.scaled: inside the scaled world (render scale 1.5 and 2) the water is armed and shaded (not classic), the
	// depth-only scene's colours at the middle row's probes match scale 1's (the downsampled picture, within 3 levels), and the
	// tilted scene's screen reflection of the green wall lands on the same mirror pixel (no offset: green >= 128 there, the sky beside it)
	if (ok)
	{
		const RemasterWorldSettings worldOff = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f,
			REMASTER_WORLD_RESOLVE_AUTO };
		RemasterWaterSettings depthOnly = on;
		depthOnly.parts = REMASTER_WATER_PART_DEPTH;
		RemasterWaterSettings reflectOnly = on;
		reflectOnly.parts = REMASTER_WATER_PART_REFLECTION;
		reflectOnly.reflection = REMASTER_WATER_REFLECTION_SCREEN;
		reflectOnly.waves = 0.0f;
		const float scaledProbes[5] = { -0.9f, -0.6f, -0.3f, -0.1f, 0.3f };
		std::vector<DWORD> ref;
		WaterSceneOptions o1;
		o1.water = 0x402060A0;
		ext->SetWorldSettings(&worldOff);
		ok = ext->SetWaterSettings(&depthOnly) && DrawWaterScene(m_dev, ext, ps, frame, o1, ref, w, h, error);
		bool pass = ok && o1.armed;
		std::string detail;
		const float scales[2] = { 1.5f, 2.0f };
		for (int k = 0; ok && k < 2; ++k)
		{
			RemasterWorldSettings ws = worldOff;
			ws.renderScale = scales[k];
			ws.lodBias = -(float)(log((double)scales[k]) / log(2.0));
			std::vector<DWORD> img, refl;
			WaterSceneOptions od, ow;
			od.water = 0x402060A0;
			ow.rh = ow.tilt = ow.wall = true;
			UINT sw = 0, sh = 0;
			const UINT shadedBefore = ext->WaterDrawsShaded();
			bool drawn = ext->SetWorldSettings(&ws) && ext->SetWaterSettings(&depthOnly) && DrawWaterScene(m_dev, ext, ps, frame, od, img, sw, sh, error);
			const UINT shaded = ext->WaterDrawsShaded() - shadedBefore;
			BOOL viewOk = FALSE;
			if (drawn)
			{
				drawn = ext->SetWaterSettings(&reflectOnly);
				viewOk = drawn ? ext->SetDebugView(REMASTER_DEBUG_VIEW_WATER_REFLECT) : FALSE;
				drawn = drawn && DrawWaterScene(m_dev, ext, ps, frame, ow, refl, sw, sh, error);
				ext->SetDebugView(REMASTER_DEBUG_VIEW_OFF);
			}
			ext->SetWorldSettings(&worldOff);
			bool okScale = drawn && viewOk && od.armed && ow.armed && shaded == 1 && sw == w && sh == h;
			int worst = 0;
			char part[512];
			snprintf(part, sizeof(part), "%sscale %.1f: armed %d %d, shaded draws %u (1)", k ? "; " : "", scales[k], (int)od.armed, (int)ow.armed, shaded);
			detail += part;
			if (okScale)
			{
				for (int i = 0; i < 5; ++i)
				{
					const UINT px = (UINT)((scaledProbes[i] + 1.0f) * 0.5f * w), py = h / 2;
					const DWORD a = ref[(size_t)py * w + px], b = img[(size_t)py * w + px];
					for (int c = 0; c < 3; ++c)
						{ const int diff = abs(Channel(a, c) - Channel(b, c)); worst = diff > worst ? diff : worst; }
				}
				double mx, my, bx, by;
				WaterTiltPixel(0.0, 300.0, -100.0, w, h, mx, my);
				WaterTiltPixel(600.0, 300.0, -100.0, w, h, bx, by);
				const bool onScreen = mx >= 0.0 && my >= 0.0 && bx >= 0.0 && by >= 0.0 && mx < (double)w && my < (double)h && bx < (double)w && by < (double)h;
				DWORD mirror = 0, beside = 0;
				if (onScreen)
				{
					mirror = refl[(size_t)my * w + (size_t)mx];
					beside = refl[(size_t)by * w + (size_t)bx];
				}
				okScale = onScreen && worst <= 3 && Channel(mirror, 1) >= 128 && Channel(mirror, 0) <= 40 && Channel(beside, 1) <= 8;
				snprintf(part, sizeof(part), ", depth colours vs scale 1 worst %d (<= 3), mirror pixel %d %d %d (green >= 128), beside green %d (<= 8)", worst,
					Channel(mirror, 0), Channel(mirror, 1), Channel(mirror, 2), Channel(beside, 1));
				detail += part;
			}
			else if (!drawn)
				detail += " (not drawn)";
			pass = pass && okScale;
			ok = ok && drawn;
		}
		ext->SetDebugView(REMASTER_DEBUG_VIEW_OFF);
		ext->SetWorldSettings(&worldOff);
		snprintf(buf, sizeof(buf), "%s (%s)", pass ? "pass" : "FAIL", detail.c_str());
		if (pass)
			m_report.Line("ext.water.scaled", buf);
		else
			m_report.Fail("ext.water.scaled", buf);
	}
	ext->SetWaterSettings(&offSettings);
	m_dev->DeletePixelShader(ps);
	if (!ok)
		m_report.Fail("ext.water.draw", error);
}

// F9 (version 20): one frame of a static scene: a dark ground at view depth 1000 over the whole view, a bright quad on it from
// the left edge to ndc x = edgeNdc (a vertical edge inside one pixel column), drawn in TERRAIN (where TAA arms) with the
// perspective camera; an XYZRHW quad (a screen quad, never jittered) drawn inside TERRAIN too; empty OPAQUE, TRANSLUCENT and
// PARTICLES passes (TAA runs at TRANSLUCENT's begin); and an XYZRHW overlay after WORLD (the UI). Returns the picture.
struct TaaSceneOptions
{
	bool arm = false;	///< SetTaaFrame in TERRAIN
	bool cut = false;	///< its cut flag
	bool still = false;	///< its still flag
	float edgeNdc = 0.0f;
	bool object = false;	///< chunk 3: a two-tone quad at view depth 900 in OPAQUE, moved by its world matrix
	float objectX = 0.0f;	///< its world translation (x)
	bool objectId = true;	///< it is named with SetTaaObject (false: it moves with the camera only)
	bool skin = false;	///< chunk 3b: drawn as a skin (world-space vertices moved by objectX, identity world, indexed from base vertex 4)
	DWORD water = 0;	///< chunk 3f: non-zero: a "water" quad of this colour at view depth 950 (no z write), in the WATER pass
	bool waterInOpaque = false;	///< chunk 3f: the same quad drawn at OPAQUE's end instead (not reactive: the control)
	bool waterBlend = false;	///< chunk 3h: the water quad blended by its alpha (SRCALPHA, INVSRCALPHA; the alpha is the colour's)
	DWORD decal = 0;	///< chunk 3g: non-zero: a blended "decal" quad of this colour in OPAQUE (no z write, from a vertex buffer)
	bool decalByFactor = false;	///< chunk 3g: its colour from the texture factor, its vertices the same every frame (the control)
	float viewX = 0.0f;	///< ext.taa.camera: the camera's x position (world units; the picture moves left as it grows)
	DWORD groundAlpha = 0xFF;	///< ext.taa.alpha: the ground's vertex alpha (written to the target's alpha)
	DWORD effect = 0;	///< ext.taa.point: non-zero: the water quad's place drawn in the TRANSLUCENT pass in this colour (no z write)
	bool sceneDone = false;	///< ext.taa.point: WorldSceneDone after PARTICLES
	BOOL armed = FALSE;	///< out
};

static bool DrawTaaScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, TaaSceneOptions& o, std::vector<DWORD>& out, UINT& w, UINT& h, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "no back buffer or automatic depth buffer";
			break;
		}
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		w = bd.Width;
		h = bd.Height;
		if (FAILED(dev->CreateImageSurface(bd.Width, bd.Height, bd.Format, &image)))
		{
			error = "CreateImageSurface failed";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		D3DMATRIX identity = {};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		D3DMATRIX view = identity;	// view = (x, y, 1000 - z)
		view._33 = -1.0f;
		view._43 = 1000.0f;
		view._41 = -o.viewX;
		const float zn = 10.0f, zf = 4000.0f;
		D3DMATRIX proj = {};
		proj._11 = 1.0f;
		proj._22 = 1.0f;
		proj._33 = zf / (zf - zn);
		proj._34 = 1.0f;
		proj._43 = -zn * zf / (zf - zn);
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetTransform(D3DTS_VIEW, &view);
		dev->SetTransform(D3DTS_PROJECTION, &proj);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
			{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		struct V { float x, y, z; DWORD c; };
		struct T { float x, y, z, rhw; DWORD c; };
		// The view spans x, y in -1000..1000 at depth 1000 (P11 = P22 = 1)
		// The ground reaches past the view on both sides so a camera pan (ext.taa.camera) never shows its end
		const DWORD gc = (o.groundAlpha << 24) | 0x202020u;
		const V ground[4] = { { -2000.0f, -1000.0f, 0.0f, gc }, { 2000.0f, -1000.0f, 0.0f, gc },
			{ -2000.0f, 1000.0f, 0.0f, gc }, { 2000.0f, 1000.0f, 0.0f, gc } };
		const float ex = o.edgeNdc * 1000.0f;
		const V bright[4] = { { -1000.0f, -500.0f, 1.0f, 0xFFE0E0E0 }, { ex, -500.0f, 1.0f, 0xFFE0E0E0 },
			{ -1000.0f, 500.0f, 1.0f, 0xFFE0E0E0 }, { ex, 500.0f, 1.0f, 0xFFE0E0E0 } };
		// A screen quad in the right half (pixels 3/4 w .. 3/4 w + 16, rows h/2 .. h/2 + 16) and the overlay below it
		const float sx = (float)(bd.Width * 3 / 4), sy = (float)(bd.Height / 2);
		const T screen[4] = { { sx, sy, 0.0f, 1.0f, 0xFF30C030 }, { sx + 16.0f, sy, 0.0f, 1.0f, 0xFF30C030 },
			{ sx, sy + 16.0f, 0.0f, 1.0f, 0xFF30C030 }, { sx + 16.0f, sy + 16.0f, 0.0f, 1.0f, 0xFF30C030 } };
		const T overlay[4] = { { sx, sy + 32.0f, 0.0f, 1.0f, 0xFFC03030 }, { sx + 16.0f, sy + 32.0f, 0.0f, 1.0f, 0xFFC03030 },
			{ sx, sy + 48.0f, 0.0f, 1.0f, 0xFFC03030 }, { sx + 16.0f, sy + 48.0f, 0.0f, 1.0f, 0xFFC03030 } };
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		ext->MarkPass(REMASTER_PASS_TERRAIN, TRUE);
		o.armed = o.arm ? ext->SetTaaFrame((o.cut ? (UINT)REMASTER_TAA_FRAME_CUT : 0u) | (o.still ? (UINT)REMASTER_TAA_FRAME_STILL : 0u)) : FALSE;
		dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
		HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, ground, sizeof(V));
		dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
		if (SUCCEEDED(hr))
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, bright, sizeof(V));
		dev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
		if (SUCCEEDED(hr))
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, screen, sizeof(T));
		dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		ext->MarkPass(REMASTER_PASS_TERRAIN, FALSE);
		ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
		if (SUCCEEDED(hr) && o.object)
		{
			// Chunk 3: the object, x -200..0 bright and 0..200 grey, y -200..200, at z = 100 (view depth 900)
			const V obj[12] = {
				{ -200.0f, -200.0f, 100.0f, 0xFFE0E0E0 }, { 0.0f, -200.0f, 100.0f, 0xFFE0E0E0 }, { -200.0f, 200.0f, 100.0f, 0xFFE0E0E0 },
				{ 0.0f, -200.0f, 100.0f, 0xFFE0E0E0 }, { 0.0f, 200.0f, 100.0f, 0xFFE0E0E0 }, { -200.0f, 200.0f, 100.0f, 0xFFE0E0E0 },
				{ 0.0f, -200.0f, 100.0f, 0xFF808080 }, { 200.0f, -200.0f, 100.0f, 0xFF808080 }, { 0.0f, 200.0f, 100.0f, 0xFF808080 },
				{ 200.0f, -200.0f, 100.0f, 0xFF808080 }, { 200.0f, 200.0f, 100.0f, 0xFF808080 }, { 0.0f, 200.0f, 100.0f, 0xFF808080 } };
			D3DMATRIX world = identity;
			world._41 = o.objectX;
			dev->SetTransform(D3DTS_WORLD, o.skin ? &identity : &world);
			dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
			RemasterTaaObject id = {};
			id.size = sizeof(id);
			id.kind = o.skin ? REMASTER_TAA_OBJECT_SKIN : REMASTER_TAA_OBJECT_RIGID;
			id.id = o.skin ? 0x7A410011ull : 0x7A410001ull;
			id.model = 0x7A410002ull;
			id.vertexCount = 12;
			id.baseVertex = o.skin ? 4u : 0u;
			if (o.objectId)
				ext->SetTaaObject(&id);
			if (!o.skin)
				hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 4, obj, sizeof(V));
			else
			{
				// A skin: 4 other vertices, then the object's 12 in world space (moved by objectX), drawn from base vertex 4
				IDirect3DVertexBuffer8* vb = nullptr;
				IDirect3DIndexBuffer8* ib = nullptr;
				hr = dev->CreateVertexBuffer(16 * sizeof(V), D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, D3DFVF_XYZ | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &vb);
				if (SUCCEEDED(hr))
					hr = dev->CreateIndexBuffer(12 * sizeof(WORD), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib);
				BYTE* data = nullptr;
				if (SUCCEEDED(hr) && SUCCEEDED(hr = vb->Lock(0, 0, &data, D3DLOCK_DISCARD)))
				{
					V* v = reinterpret_cast<V*>(data);
					for (int i = 0; i < 4; ++i)
						v[i] = { 5000.0f, 5000.0f, 0.0f, 0xFF0000FF };
					for (int i = 0; i < 12; ++i)
					{
						v[4 + i] = obj[i];
						v[4 + i].x += o.objectX;
					}
					vb->Unlock();
				}
				if (SUCCEEDED(hr) && SUCCEEDED(hr = ib->Lock(0, 0, &data, 0)))
				{
					WORD* idx = reinterpret_cast<WORD*>(data);
					for (WORD i = 0; i < 12; ++i)
						idx[i] = i;
					ib->Unlock();
				}
				if (SUCCEEDED(hr))
				{
					dev->SetStreamSource(0, vb, sizeof(V));
					dev->SetIndices(ib, 4);
					hr = dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 12, 0, 4);
					dev->SetStreamSource(0, nullptr, 0);
					dev->SetIndices(nullptr, 0);
				}
				SafeRelease(ib);
				SafeRelease(vb);
			}
			ext->SetTaaObject(nullptr);
			dev->SetTransform(D3DTS_WORLD, &identity);
		}
		// Chunk 3f: the water quad, x -600..-300, y -200..200 at z = 50 (view depth 950), depth tested without a write
		const V water[4] = { { -600.0f, -200.0f, 50.0f, o.water }, { -300.0f, -200.0f, 50.0f, o.water },
			{ -600.0f, 200.0f, 50.0f, o.water }, { -300.0f, 200.0f, 50.0f, o.water } };
		auto drawWater = [&]()
		{
			dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			if (o.waterBlend)
			{
				dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
				dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
				dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			}
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, water, sizeof(V));
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		};
		if (SUCCEEDED(hr) && o.water && o.waterInOpaque)
			drawWater();
		if (SUCCEEDED(hr) && o.decal)
		{
			// Chunk 3g: the decal, the water quad's place, blended (ONE, ZERO) without a depth write, from a dynamic vertex buffer
			IDirect3DVertexBuffer8* vb = nullptr;
			hr = dev->CreateVertexBuffer(4 * sizeof(V), D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC, D3DFVF_XYZ | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &vb);
			BYTE* data = nullptr;
			if (SUCCEEDED(hr) && SUCCEEDED(hr = vb->Lock(0, 0, &data, D3DLOCK_DISCARD)))
			{
				V* v = reinterpret_cast<V*>(data);
				for (int i = 0; i < 4; ++i)
				{
					v[i] = water[i];
					v[i].c = o.decalByFactor ? 0xFFFFFFFF : o.decal;
				}
				vb->Unlock();
			}
			if (SUCCEEDED(hr))
			{
				dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
				dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
				dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
				dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
				dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
				if (o.decalByFactor)
				{
					dev->SetRenderState(D3DRS_TEXTUREFACTOR, o.decal);
					dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
				}
				dev->SetStreamSource(0, vb, sizeof(V));
				hr = dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
				dev->SetStreamSource(0, nullptr, 0);
				dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
				dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
				dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
			}
			SafeRelease(vb);
		}
		ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
		if (o.water && !o.waterInOpaque)
		{
			ext->MarkPass(REMASTER_PASS_WATER, TRUE);
			if (SUCCEEDED(hr))
				drawWater();
			ext->MarkPass(REMASTER_PASS_WATER, FALSE);
		}
		ext->MarkPass(REMASTER_PASS_TRANSLUCENT, TRUE);
		if (SUCCEEDED(hr) && o.effect)
		{
			// ext.taa.point: an "effect" at the water quad's place, depth tested without a write
			V effect[4];
			for (int i = 0; i < 4; ++i)
			{
				effect[i] = water[i];
				effect[i].c = o.effect;
			}
			dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, effect, sizeof(V));
			dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		}
		ext->MarkPass(REMASTER_PASS_TRANSLUCENT, FALSE);
		ext->MarkPass(REMASTER_PASS_PARTICLES, TRUE);
		ext->MarkPass(REMASTER_PASS_PARTICLES, FALSE);
		if (o.sceneDone)
			ext->WorldSceneDone();
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
		if (SUCCEEDED(hr))
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, overlay, sizeof(T));
		dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		dev->EndScene();
		dev->SetTransform(D3DTS_VIEW, &identity);
		dev->SetTransform(D3DTS_PROJECTION, &identity);
		if (FAILED(hr))
		{
			error = "DrawPrimitiveUP failed";
			break;
		}
		if (FAILED(dev->CopyRects(bb, nullptr, 0, image, nullptr)) || !ReadImage(image, bd.Width, bd.Height, out))
		{
			error = "reading the back buffer failed";
			break;
		}
		ok = true;
	} while (false);
	SafeRelease(image);
	SafeRelease(bb);
	SafeRelease(ds);
	return ok;
}

/// The number of pixels whose channels differ by more than tol between a and b (rows y0..y1 only when y1 > y0)
static size_t TaaDiff(const std::vector<DWORD>& a, const std::vector<DWORD>& b, int tol, UINT w = 0, UINT y0 = 0, UINT y1 = 0)
{
	if (a.size() != b.size())
		return a.size() > b.size() ? a.size() : b.size();
	size_t n = 0;
	const size_t from = y1 > y0 ? (size_t)y0 * w : 0, to = y1 > y0 ? (size_t)y1 * w : a.size();
	for (size_t i = from; i < to && i < a.size(); ++i)
	{
		for (int s = 0; s < 24; s += 8)
		{
			if (abs((int)((a[i] >> s) & 0xFF) - (int)((b[i] >> s) & 0xFF)) > tol)
			{
				++n;
				break;
			}
		}
	}
	return n;
}

// fx track (lit particles): the soft scene above (an alpha-blended particle quad over x -1000..0 at view depth 1000, the ground
// slanting behind it, a constant 50-unit fade: probe x -0.9 is at full strength, f = 1) drawn with SetFxFrame. Flat sprites keep
// their classic colour; a sprite whose alpha rises to the right is brighter with the sun on its left; the density thickens it;
// a point light at the probe's world point lights it there and nowhere else.
void SelfTest::TestFx(IRemasterD3D11Ext* ext)
{
	char buf[1024];
	RemasterFxSettings on = {};
	on.size = sizeof(on);
	on.litParticles = 1;
	on.litStrength = 1.0f;
	on.bend = 1.0f;
	RemasterFxSettings offSettings = {};
	offSettings.size = sizeof(offSettings);
	{
		int accepted = 0;
		RemasterFxSettings bad = on;
		bad.size -= 4;
		accepted += ext->SetFxSettings(&bad) ? 1 : 0;
		bad = on;
		bad.litParticles = 2;
		accepted += ext->SetFxSettings(&bad) ? 1 : 0;
		bad = on;
		bad.litStrength = 1.5f;
		accepted += ext->SetFxSettings(&bad) ? 1 : 0;
		bad = on;
		bad.density = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetFxSettings(&bad) ? 1 : 0;
		bad = on;
		bad.fireLight = 5.0f;
		accepted += ext->SetFxSettings(&bad) ? 1 : 0;
		bad = on;
		bad.bend = 0.05f;
		accepted += ext->SetFxSettings(&bad) ? 1 : 0;
		bad = on;
		bad.reserved[0] = 1;
		accepted += ext->SetFxSettings(&bad) ? 1 : 0;
		const BOOL nullFrame = ext->SetFxFrame(nullptr);
		RemasterFxFrame frame = {};
		frame.size = sizeof(frame);
		frame.sunDirection[2] = 1.0f;
		const BOOL offFrame = ext->SetFxFrame(&frame);	// off, and outside any pass
		snprintf(buf, sizeof(buf), "%d of 7 bad settings accepted, a null frame %s, a frame while off %s", accepted, nullFrame ? "accepted" : "refused",
			offFrame ? "accepted" : "refused");
		if (accepted || nullFrame || offFrame)
			m_report.Fail("ext.fx.settings", buf);
		else
			m_report.Line("ext.fx.settings", buf);
	}
	RemasterSoftParticleSettings soft = {};
	soft.size = sizeof(soft);
	soft.enabled = 1;
	soft.fade = 0.5f;
	soft.minDistance = 1.0f;
	soft.maxDistance = 40.0f;
	soft.constDistance = 50.0f;
	soft.streakDistance = 4.0f;
	soft.curve = REMASTER_SOFT_CURVE_LINEAR;
	soft.depthRule = REMASTER_SOFT_DEPTH_MINMAX;
	soft.classes = (1u << REMASTER_SOFT_BILLBOARD) | (1u << REMASTER_SOFT_STREAK) | (1u << REMASTER_SOFT_VOLUME);
	RemasterSoftParticleSettings softOff = soft;
	softOff.enabled = 0;
	softOff.constDistance = 0.0f;
	const float probes[4] = { -0.9f, -0.5f, -0.3f, 0.5f };
	std::string error;
	RemasterFxFrame frame = {};
	frame.size = sizeof(frame);
	frame.sunDirection[0] = -1.0f;	// world = view x here: the sun on the left
	frame.sunColor[0] = frame.sunColor[1] = frame.sunColor[2] = 0.8f;
	frame.ambient[0] = frame.ambient[1] = frame.ambient[2] = 0.4f;
	SoftSceneOptions flatSoft;
	flatSoft.arm = true;
	flatSoft.src = D3DBLEND_SRCALPHA;
	flatSoft.dst = D3DBLEND_INVSRCALPHA;
	flatSoft.color = 0x80808080;
	int rSoft[4] = {};
	std::vector<DWORD> softImage;
	bool ok = ext->SetSoftParticleSettings(&soft) && ext->SetFxSettings(&offSettings);
	if (!ok)
		error = "the soft particle or fx settings were refused";
	ok = ok && DrawSoftScene(m_dev, ext, flatSoft, probes, 4, rSoft, nullptr, error, &softImage);
	// ext.fx.off: on, but no frame given: the soft picture
	if (ok)
	{
		SoftSceneOptions o = flatSoft;
		int r[4] = {};
		std::vector<DWORD> image;
		ok = ext->SetFxSettings(&on) && DrawSoftScene(m_dev, ext, o, probes, 4, r, nullptr, error, &image);
		const bool pass = ok && image == softImage && o.armed;
		snprintf(buf, sizeof(buf), "%s (on, no frame: %s; soft probes %d %d %d %d)", pass ? "pass" : "FAIL", ok && image == softImage ? "the soft picture" : "differs",
			rSoft[0], rSoft[1], rSoft[2], rSoft[3]);
		if (pass)
			m_report.Line("ext.fx.off", buf);
		else
			m_report.Fail("ext.fx.off", buf);
	}
	// ext.fx.flat: a sprite of one alpha has no slope: its normal faces the camera and it keeps the soft colour (+-1)
	if (ok)
	{
		SoftSceneOptions o = flatSoft;
		o.fx = &frame;
		int r[4] = {};
		ok = DrawSoftScene(m_dev, ext, o, probes, 4, r, nullptr, error);
		bool pass = ok && o.armed && o.fxArmed;
		for (int i = 0; i < 4; ++i)
			pass = pass && abs(r[i] - rSoft[i]) <= 1;
		snprintf(buf, sizeof(buf), "%s (frame %s; flat lit %d %d %d %d against soft %d %d %d %d)", pass ? "pass" : "FAIL", o.fxArmed ? "armed" : "refused", r[0], r[1], r[2],
			r[3], rSoft[0], rSoft[1], rSoft[2], rSoft[3]);
		if (pass)
			m_report.Line("ext.fx.flat", buf);
		else
			m_report.Fail("ext.fx.flat", buf);
	}
	// ext.fx.sun: alpha rising to the right (its outward normal leans left): brighter with the sun on the left than on the right,
	// and strength 0 gives the soft picture
	if (ok)
	{
		SoftSceneOptions base = flatSoft;
		base.spriteAlpha = 1;
		int r0[4] = {}, rl[4] = {}, rr[4] = {}, rz[4] = {};
		SoftSceneOptions a = base, b = base, c = base, z = base;
		// The sun high up on the left / right (world z = towards the camera here): a sideways sun (z 0) leaves a flat sprite in
		// the ambient only, so its far side could not get darker than the flat middle
		RemasterFxFrame left = frame;
		left.sunDirection[0] = -0.6f;
		left.sunDirection[2] = 0.8f;
		RemasterFxFrame right = left;
		right.sunDirection[0] = 0.6f;
		b.fx = &left;
		c.fx = &right;
		RemasterFxSettings zero = on;
		zero.litStrength = 0.0f;
		z.fx = &left;
		ok = ext->SetFxSettings(&offSettings) && DrawSoftScene(m_dev, ext, a, probes, 4, r0, nullptr, error) && ext->SetFxSettings(&on)
			&& DrawSoftScene(m_dev, ext, b, probes, 4, rl, nullptr, error) && DrawSoftScene(m_dev, ext, c, probes, 4, rr, nullptr, error)
			&& ext->SetFxSettings(&zero) && DrawSoftScene(m_dev, ext, z, probes, 4, rz, nullptr, error) && ext->SetFxSettings(&on);
		bool pass = ok && b.fxArmed && c.fxArmed && z.fxArmed;
		// At x -0.9 (the faint edge, alpha ~0.1) the slope is steepest and the normal bends past the sun, which then lights it
		// about as much as the flat middle (the high sun already lights a camera-facing sprite at ~0.8): there it only has to be
		// no darker than the soft picture; x -0.5 must be clearly brighter
		for (int i = 0; i < 2; ++i)
			pass = pass && rl[i] >= rr[i] + 3 && (i == 0 ? rl[i] >= r0[i] : rl[i] > r0[i]) && rr[i] < r0[i] && abs(rz[i] - r0[i]) <= 1;
		snprintf(buf, sizeof(buf), "%s (probes x -0.9 / -0.5: sun left %d %d, soft %d %d, sun right %d %d, strength 0 %d %d)", pass ? "pass" : "FAIL", rl[0], rl[1], r0[0],
			r0[1], rr[0], rr[1], rz[0], rz[1]);
		if (pass)
			m_report.Line("ext.fx.sun", buf);
		else
			m_report.Fail("ext.fx.sun", buf);
	}
	// ext.fx.steps (smokefix): the same sprite with its alpha in small steps, as compressed textures have: the light must follow
	// the puff's shape, not the steps. Along the probe row (x -0.95..-0.55, where the fade is 1) the light added to the soft
	// picture may swing by at most 8 levels within 16 pixels (each step was lit as a ridge)
	if (ok)
	{
		SoftSceneOptions a = flatSoft, b = flatSoft;
		a.spriteAlpha = b.spriteAlpha = 2;
		// the sun on the right: a ridge leaning left turns dark (with the sun on the left it gets the same light as a flat sprite)
		RemasterFxFrame right = frame;
		right.sunDirection[0] = 0.6f;
		right.sunDirection[2] = 0.8f;
		b.fx = &right;
		int rs[4] = {}, rl[4] = {};
		std::vector<DWORD> softSteps, litSteps;
		ok = ext->SetFxSettings(&offSettings) && DrawSoftScene(m_dev, ext, a, probes, 4, rs, nullptr, error, &softSteps) && ext->SetFxSettings(&on)
			&& DrawSoftScene(m_dev, ext, b, probes, 4, rl, nullptr, error, &litSteps);
		int worst = 0;
		IDirect3DSurface8* bb = nullptr;
		D3DSURFACE_DESC bd = {};
		if (ok && SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
			bb->GetDesc(&bd);
		SafeRelease(bb);
		const size_t row = (size_t)(bd.Height / 2) * bd.Width;
		const bool sized = ok && bd.Width > 0 && softSteps.size() == (size_t)bd.Width * bd.Height && litSteps.size() == softSteps.size();
		if (sized)
		{
			// how much the light added to the soft picture swings within 16 pixels (some steps wide)
			auto added = [&](UINT x) { return (int)((litSteps[row + x] >> 16) & 0xFF) - (int)((softSteps[row + x] >> 16) & 0xFF); };
			const UINT end = (UINT)(0.225f * bd.Width);
			for (UINT x = (UINT)(0.025f * bd.Width); x + 16 < end; ++x)
			{
				int lo = 255, hi = -255;
				for (UINT k = 0; k < 16; ++k)
				{
					const int d = added(x + k);
					lo = d < lo ? d : lo;
					hi = d > hi ? d : hi;
				}
				worst = hi - lo > worst ? hi - lo : worst;
			}
		}
		const bool pass = sized && b.fxArmed && worst <= 8;
		snprintf(buf, sizeof(buf), "%s (the added light swings by %d levels within 16 px at worst (<= 8; 36 with the old per-pixel slope); lit %d %d, soft %d %d)", pass ? "pass" : "FAIL", worst, rl[0], rl[1], rs[0], rs[1]);
		if (pass)
			m_report.Line("ext.fx.steps", buf);
		else
			m_report.Fail("ext.fx.steps", buf);
	}
	// ext.fx.density: density 1 doubles the alpha (0.5 -> 1): the probe at full strength shows the particle's own grey (128 +-2)
	if (ok)
	{
		RemasterFxSettings thick = on;
		thick.density = 1.0f;
		SoftSceneOptions o = flatSoft;
		o.fx = &frame;
		int r[4] = {};
		ok = ext->SetFxSettings(&thick) && DrawSoftScene(m_dev, ext, o, probes, 4, r, nullptr, error) && ext->SetFxSettings(&on);
		const bool pass = ok && o.fxArmed && abs(r[0] - 128) <= 2 && r[0] > rSoft[0] + 20;
		snprintf(buf, sizeof(buf), "%s (density 1: probe x -0.9 %d, expected 128, soft %d)", pass ? "pass" : "FAIL", r[0], rSoft[0]);
		if (pass)
			m_report.Line("ext.fx.density", buf);
		else
			m_report.Fail("ext.fx.density", buf);
	}
	// ext.fx.light: a point light (0.5 grey, full within 40 units, none beyond 60) at the world point under probe x -0.9 (view x -900
	// at depth 1000): there the particle's grey 128 becomes 192 (blended over the ground's 64 at alpha 0.5: 128 +-3); probe -0.5
	// (400 units away) keeps the soft colour
	if (ok)
	{
		RemasterFxFrame lit = frame;
		lit.lightCount = 1;
		lit.lights[0].position[0] = -900.0f;
		lit.lights[0].position[1] = 0.0f;
		lit.lights[0].position[2] = 0.0f;
		lit.lights[0].innerRange = 40.0f;
		lit.lights[0].outerRange = 60.0f;
		lit.lights[0].color[0] = lit.lights[0].color[1] = lit.lights[0].color[2] = 0.5f;
		RemasterFxSettings fire = on;
		fire.fireLight = 1.0f;
		SoftSceneOptions o = flatSoft;
		o.fx = &lit;
		int r[4] = {};
		ok = ext->SetFxSettings(&fire) && DrawSoftScene(m_dev, ext, o, probes, 4, r, nullptr, error);
		const bool pass = ok && o.fxArmed && abs(r[0] - 128) <= 3 && abs(r[1] - rSoft[1]) <= 1;
		snprintf(buf, sizeof(buf), "%s (light at x -900: probe -0.9 %d expected 128, probe -0.5 %d soft %d)", pass ? "pass" : "FAIL", r[0], r[1], rSoft[1]);
		if (pass)
			m_report.Line("ext.fx.light", buf);
		else
			m_report.Fail("ext.fx.light", buf);
	}
	// ext.fx.scene: the scene lights. An invisible particle (alpha 0); a light (0.5 grey, full within 40 units, none beyond 80)
	// 30 units above the ground's point under probe x -0.9 (world x -989, z -98.9): there the ground's 64 becomes 64 x (1 + 0.5 x
	// N.L ~1) = 96 +-3; probe -0.3 (about 700 units away) keeps 64; with the scene lights off nothing changes
	if (ok)
	{
		RemasterFxFrame lit = frame;
		lit.lightCount = 1;
		lit.lights[0].position[0] = -989.0f;
		lit.lights[0].position[1] = 0.0f;
		lit.lights[0].position[2] = -68.9f;
		lit.lights[0].innerRange = 40.0f;
		lit.lights[0].outerRange = 80.0f;
		lit.lights[0].color[0] = lit.lights[0].color[1] = lit.lights[0].color[2] = 0.5f;
		RemasterFxSettings scene = offSettings;
		scene.sceneLights = 1;
		scene.sceneStrength = 1.0f;
		SoftSceneOptions o = flatSoft, plain = flatSoft;
		o.color = plain.color = 0x00000000;
		o.fxScene = &lit;
		plain.fxScene = &lit;
		int r[4] = {}, rp[4] = {};
		ok = ext->SetFxSettings(&offSettings) && DrawSoftScene(m_dev, ext, plain, probes, 4, rp, nullptr, error) && ext->SetFxSettings(&scene)
			&& DrawSoftScene(m_dev, ext, o, probes, 4, r, nullptr, error);
		const bool pass = ok && o.fxSceneArmed && !plain.fxSceneArmed && abs(r[0] - 96) <= 3 && abs(r[2] - rp[2]) <= 1 && abs(rp[0] - 64) <= 1;
		snprintf(buf, sizeof(buf), "%s (frame %s, off %s; probe -0.9 %d expected 96 (off %d), probe -0.3 %d (off %d))", pass ? "pass" : "FAIL",
			o.fxSceneArmed ? "armed" : "refused", plain.fxSceneArmed ? "armed" : "refused", r[0], rp[0], r[2], rp[2]);
		if (pass)
			m_report.Line("ext.fx.scene", buf);
		else
			m_report.Fail("ext.fx.scene", buf);
	}
	// ext.fx.shadow: the scene lights' screen-space shadows. A light (0.5 grey, full within 80 units) 60 units to the side of and 30
	// above the ground's point under probe x -0.9; between them (off the camera's line to the probe) an opaque quad. Without
	// shadows the ground there gets the light (64 x (1 + 0.5 x wrapped N.L ~0.54) ~ 81); with shadows on the quad blocks it (64);
	// with shadows on and no quad it is lit as without
	if (ok)
	{
		RemasterFxFrame lit = frame;
		lit.lightCount = 1;
		lit.lights[0].position[0] = -989.0f;
		lit.lights[0].position[1] = 60.0f;
		lit.lights[0].position[2] = -68.9f;
		lit.lights[0].innerRange = 80.0f;
		lit.lights[0].outerRange = 120.0f;
		lit.lights[0].color[0] = lit.lights[0].color[1] = lit.lights[0].color[2] = 0.5f;
		RemasterFxSettings scene = offSettings;
		scene.sceneLights = 1;
		scene.sceneStrength = 1.0f;
		RemasterFxSettings shadows = scene;
		shadows.sceneShadows = 1;
		SoftSceneOptions noShadow = flatSoft, shadowed = flatSoft, open = flatSoft;
		noShadow.color = shadowed.color = open.color = 0x00000000;
		noShadow.fxScene = shadowed.fxScene = open.fxScene = &lit;
		noShadow.occluder = shadowed.occluder = true;
		int rn[4] = {}, rs[4] = {}, ro[4] = {};
		ok = ext->SetFxSettings(&scene) && DrawSoftScene(m_dev, ext, noShadow, probes, 4, rn, nullptr, error) && ext->SetFxSettings(&shadows)
			&& DrawSoftScene(m_dev, ext, shadowed, probes, 4, rs, nullptr, error) && DrawSoftScene(m_dev, ext, open, probes, 4, ro, nullptr, error);
		const bool pass = ok && noShadow.fxSceneArmed && shadowed.fxSceneArmed && open.fxSceneArmed && rn[0] >= 74 && rs[0] <= 68 && abs(ro[0] - rn[0]) <= 2;
		snprintf(buf, sizeof(buf), "%s (probe -0.9: no shadows %d expected ~81, shadowed %d expected 64, shadows on with nothing in the way %d)",
			pass ? "pass" : "FAIL", rn[0], rs[0], ro[0]);
		if (pass)
			m_report.Line("ext.fx.shadow", buf);
		else
			m_report.Fail("ext.fx.shadow", buf);
	}
	ext->SetFxSettings(&offSettings);
	ext->SetSoftParticleSettings(&softOff);
	if (!ok)
		m_report.Fail("ext.fx", error);
}

void SelfTest::TestTaa(IRemasterD3D11Ext* ext)
{
	char buf[1024];
	RemasterTaaSettings on = {};
	on.size = sizeof(on);
	on.enabled = 1;
	on.stability = 0.5f;
	on.sharpen = 0.0f;
	on.jitter = 8;
	on.clip = REMASTER_TAA_CLIP_VARIANCE;
	on.history = REMASTER_TAA_HISTORY_CATMULL;
	on.clipWidth = 1.25f;
	RemasterTaaSettings offSettings = on;
	offSettings.enabled = 0;
	// ext.taa.settings
	{
		int accepted = 0;
		RemasterTaaSettings bad = on;
		bad.size -= 4;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.enabled = 2;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.stability = 1.5f;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.sharpen = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.jitter = 5;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.clip = (UINT)REMASTER_TAA_CLIP_COUNT;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.history = (UINT)REMASTER_TAA_HISTORY_COUNT;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.clipWidth = 0.25f;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.withPostAA = 2;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.point = (UINT)REMASTER_TAA_POINT_COUNT;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.motion = (UINT)REMASTER_TAA_MOTION_COUNT;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.reference = 1;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		bad = on;
		bad.reference = 257;
		accepted += ext->SetTaaSettings(&bad) ? 1 : 0;
		const BOOL offOk = ext->SetTaaSettings(&offSettings);
		const BOOL frameOff = ext->SetTaaFrame(0);	// off, and outside any pass
		snprintf(buf, sizeof(buf), "%d of 13 bad settings accepted, off %s, a frame while off %s", accepted, offOk ? "accepted" : "refused", frameOff ? "accepted" : "refused");
		if (accepted || !offOk || frameOff)
			m_report.Fail("ext.taa.settings", buf);
		else
			m_report.Line("ext.taa.settings", buf);
	}
	std::string error;
	UINT w = 0, h = 0;
	std::vector<DWORD> classic;
	TaaSceneOptions base;
	base.arm = true;	// refused while off
	bool ok = DrawTaaScene(m_dev, ext, base, classic, w, h, error);
	const float edgePixel = (float)(w / 4) + 0.3f;	// the bright quad's edge, 0.3 into pixel column w / 4
	base.edgeNdc = edgePixel / (float)w * 2.0f - 1.0f;
	if (ok)
		ok = DrawTaaScene(m_dev, ext, base, classic, w, h, error);
	if (ok && base.armed)
	{
		ok = false;
		error = "a frame was armed with TAA off";
	}
	// ext.taa.off: on, but not armed: the classic picture; armed with a cut (no jitter, no history): the classic picture too
	if (ok)
	{
		std::vector<DWORD> notArmed, first;
		TaaSceneOptions o1 = base;
		o1.arm = false;
		TaaSceneOptions o2 = base;
		o2.cut = true;
		ok = ext->SetTaaSettings(&on) ? true : (error = "SetTaaSettings refused on", false);
		ok = ok && DrawTaaScene(m_dev, ext, o1, notArmed, w, h, error) && DrawTaaScene(m_dev, ext, o2, first, w, h, error);
		const size_t d1 = ok ? TaaDiff(notArmed, classic, 0) : 0, d2 = ok ? TaaDiff(first, classic, 1) : 0;
		const bool pass = ok && d1 == 0 && d2 == 0 && o2.armed;
		snprintf(buf, sizeof(buf), "%s (on, not armed: %zu px differ; armed %d, first frame after a cut: %zu px over 1 level)", pass ? "pass" : "FAIL", d1, (int)o2.armed, d2);
		if (pass)
			m_report.Line("ext.taa.off", buf);
		else if (ok)
			m_report.Fail("ext.taa.off", buf);
	}
	// ext.taa.static: 24 armed frames of the still scene: the edge column converges to a coverage between the two colours, the
	// columns two pixels away stay as they are, and the screen quad (drawn inside the jitter window) and the overlay after WORLD
	// keep their pixels (ext.taa.ui)
	if (ok)
	{
		std::vector<DWORD> img;
		BOOL allArmed = TRUE;
		for (int f = 0; ok && f < 24; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			allArmed = allArmed && o.armed;
		}
		if (ok)
		{
			const UINT y = h / 2, x = w / 4;
			auto red = [&](const std::vector<DWORD>& v, UINT px) { return (int)((v[(size_t)y * w + px] >> 16) & 0xFF); };
			const int edge = red(img, x), edgeClassic = red(classic, x);
			const int left = red(img, x - 2), right = red(img, x + 2), leftC = red(classic, x - 2), rightC = red(classic, x + 2);
			// 0x20 dark, 0xE0 bright: the edge pixel is between them, well away from both
			const bool between = edge > 0x20 + 24 && edge < 0xE0 - 24;
			const bool sides = abs(left - leftC) <= 1 && abs(right - rightC) <= 1;
			const bool pass = allArmed && between && sides;
			snprintf(buf, sizeof(buf), "%s (edge column %u: %d after 24 frames, classic %d; 2 px left %d (classic %d), 2 px right %d (classic %d))", pass ? "pass" : "FAIL",
				x, edge, edgeClassic, left, leftC, right, rightC);
			if (pass)
				m_report.Line("ext.taa.static", buf);
			else
				m_report.Fail("ext.taa.static", buf);
			const UINT sy = h / 2, sx = w * 3 / 4;
			size_t uiDiff = 0;
			for (UINT yy = sy - 2; yy < sy + 52 && yy < h; ++yy)
				for (UINT xx = sx - 2; xx < sx + 18 && xx < w; ++xx)
					for (int s = 0; s < 24; s += 8)
						if (abs((int)((img[(size_t)yy * w + xx] >> s) & 0xFF) - (int)((classic[(size_t)yy * w + xx] >> s) & 0xFF)) > 1)
						{
							++uiDiff;
							break;
						}
			snprintf(buf, sizeof(buf), "%s (the screen quad inside the jitter window and the overlay after World: %zu px over 1 level against TAA off)",
				uiDiff == 0 ? "pass" : "FAIL", uiDiff);
			if (uiDiff == 0)
				m_report.Line("ext.taa.ui", buf);
			else
				m_report.Fail("ext.taa.ui", buf);
		}
	}
	// ext.taa.object (chunk 3): the clip off (so a wrong history shows), a two-tone object still for 12 frames, then moved 8 pixels
	// right by its world matrix. Named (SetTaaObject), the pixels left of its new boundary take the bright half's history from
	// where they were; unnamed (the camera's reprojection only) they keep the grey history of the place. Its trailing strip
	// (ground again, the object was in front there) is thrown away by the depth test: ground.
	if (ok)
	{
		RemasterTaaSettings noClip = on;
		noClip.clip = REMASTER_TAA_CLIP_OFF;
		ok = ext->SetTaaSettings(&noClip) ? true : (error = "SetTaaSettings refused the clip off", false);
		const float shift = 8.0f / (float)w * 2.0f * 900.0f;	// 8 pixels at view depth 900
		int named[3] = {}, unnamed[3] = {}, skinned[3] = {};
		std::string probe[3];	// diagnostics: the moving-mesh counters and the kept motion left of the new boundary
		for (int run = 0; ok && run < 3; ++run)
		{
			std::vector<DWORD> img;
			for (int f = 0; ok && f < 13; ++f)
			{
				TaaSceneOptions o = base;
				o.cut = f == 0;
				o.object = true;
				o.objectId = run != 1;
				o.skin = run == 2;	// chunk 3b: the same motion from a skin's vertices (ext.taa.skin)
				o.objectX = f < 12 ? 0.0f : shift;
				ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			}
			if (!ok)
				break;
			const UINT y = h / 2 + h / 16;	// inside the object (rows h/2 +- 0.11 h), below the bright bar's edge test row
			const UINT boundary = w / 2 + 8;	// the new boundary between the halves
			const UINT leftEdge = (UINT)((-200.0f / 900.0f + 1.0f) * 0.5f * (float)w);	// the old left edge
			auto red = [&](UINT px) { return (int)((img[(size_t)y * w + px] >> 16) & 0xFF); };
			int* r = run == 0 ? named : (run == 1 ? unnamed : skinned);
			r[0] = red(boundary - 4);	// was grey, now bright
			r[1] = red(leftEdge + 4);	// the trailing strip: ground again
			r[2] = red(boundary + 4);	// grey before and after
			if (m_native)
				m_native->TaaProbe(boundary - 4, y, probe[run]);
		}
		if (ok)
		{
			const bool pass = named[0] >= 0xE0 - 12 && named[1] <= 0x20 + 8 && abs(named[2] - 0x80) <= 8 && unnamed[0] < 0xC0;
			snprintf(buf, sizeof(buf), "%s (clip off, moved 8 px: named left of the new boundary %d (bright 224), trailing strip %d (ground 32), right %d (grey 128); "
				"unnamed (camera only) left of the boundary %d, trailing %d)", pass ? "pass" : "FAIL", named[0], named[1], named[2], unnamed[0], unnamed[1]);
			const std::string objectText = std::string(buf) + " [probe named: " + probe[0] + "]";
			if (pass)
				m_report.Line("ext.taa.object", objectText);
			else
				m_report.Fail("ext.taa.object", objectText);
			const bool skinPass = skinned[0] >= 0xE0 - 12 && skinned[1] <= 0x20 + 8 && abs(skinned[2] - 0x80) <= 8;
			snprintf(buf, sizeof(buf), "%s (a skin drawn from base vertex 4, its vertices moved 8 px: left of the new boundary %d (bright 224), trailing strip %d "
				"(ground 32), right %d (grey 128))", skinPass ? "pass" : "FAIL", skinned[0], skinned[1], skinned[2]);
			const std::string skinText = std::string(buf) + " [probe: " + probe[2] + "]";
			if (skinPass)
				m_report.Line("ext.taa.skin", skinText);
			else
				m_report.Fail("ext.taa.skin", skinText);
		}
	}
	// ext.taa.reactive (chunk 3f): the clip off, a quad that flickers between two greys every frame (64 / 192) for 24 frames. Drawn
	// in the WATER pass (reactive, weight 0.5) the last frame (192) settles near 149; drawn at OPAQUE's end (not reactive, weight
	// 0.125) near 132. The ground beside it is untouched by the mask.
	if (ok)
	{
		RemasterTaaSettings noClip = on;
		noClip.clip = REMASTER_TAA_CLIP_OFF;
		ok = ext->SetTaaSettings(&noClip) ? true : (error = "SetTaaSettings refused the clip off", false);
		int value[2] = {}, ground[2] = {};
		for (int run = 0; ok && run < 2; ++run)
		{
			std::vector<DWORD> img;
			for (int f = 0; ok && f < 24; ++f)
			{
				TaaSceneOptions o = base;
				o.cut = f == 0;
				o.water = (f & 1) ? 0xFFC0C0C0 : 0xFF404040;
				o.waterInOpaque = run == 1;
				ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			}
			if (!ok)
				break;
			const UINT y = h / 2 + h / 16;
			const UINT x = (UINT)((-450.0f / 950.0f + 1.0f) * 0.5f * (float)w);	// the quad's centre column
			const UINT gx = (UINT)((-750.0f / 1000.0f + 1.0f) * 0.5f * (float)w);	// the ground left of it (the bright bar's rows end above)
			value[run] = (int)((img[(size_t)y * w + x] >> 16) & 0xFF);
			ground[run] = (int)((img[(size_t)(h / 2 + h / 3) * w + gx] >> 16) & 0xFF);
		}
		if (ok)
		{
			const bool pass = value[0] >= 140 && value[0] <= 165 && value[1] <= 138 && value[0] - value[1] >= 8 && abs(ground[0] - 0x20) <= 2 && abs(ground[1] - 0x20) <= 2;
			snprintf(buf, sizeof(buf), "%s (clip off, a quad flickering 64/192, last frame 192: in the Water pass (reactive) %d (expected about 149), at Opaque's end "
				"%d (about 132); ground %d / %d (32))", pass ? "pass" : "FAIL", value[0], value[1], ground[0], ground[1]);
			if (pass)
				m_report.Line("ext.taa.reactive", buf);
			else
				m_report.Fail("ext.taa.reactive", buf);
		}
	}
	// ext.taa.decal (chunk 3g): the same flicker drawn as an OPAQUE decal (blended, no z write, from a vertex buffer). With the
	// colour in its vertices they change every frame: reactive, about 149. With the colour from the texture factor (the vertices
	// the same every frame) it keeps the normal history: about 132.
	if (ok)
	{
		RemasterTaaSettings noClip = on;
		noClip.clip = REMASTER_TAA_CLIP_OFF;
		ok = ext->SetTaaSettings(&noClip) ? true : (error = "SetTaaSettings refused the clip off", false);
		int value[2] = {};
		for (int run = 0; ok && run < 2; ++run)
		{
			std::vector<DWORD> img;
			for (int f = 0; ok && f < 24; ++f)
			{
				TaaSceneOptions o = base;
				o.cut = f == 0;
				o.decal = (f & 1) ? 0xFFC0C0C0 : 0xFF404040;
				o.decalByFactor = run == 1;
				ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			}
			if (!ok)
				break;
			const UINT y = h / 2 + h / 16;
			const UINT x = (UINT)((-450.0f / 950.0f + 1.0f) * 0.5f * (float)w);
			value[run] = (int)((img[(size_t)y * w + x] >> 16) & 0xFF);
		}
		if (ok)
		{
			const bool pass = value[0] >= 140 && value[0] <= 165 && value[1] <= 138 && value[0] - value[1] >= 8;
			snprintf(buf, sizeof(buf), "%s (clip off, a decal flickering 64/192, last frame 192: its vertices changing (reactive) %d (expected about 149), "
				"the same vertices with the colour from the texture factor %d (about 132))", pass ? "pass" : "FAIL", value[0], value[1]);
			if (pass)
				m_report.Line("ext.taa.decal", buf);
			else
				m_report.Fail("ext.taa.decal", buf);
		}
	}
	// ext.taa.reactivealpha (chunk 3h): the water quad blended by its alpha (SRCALPHA, INVSRCALPHA), seen in the reactive debug
	// view (blue 0.4 + 0.6 x weight where marked, the world x 0.25 elsewhere). Alpha 255: marked 0.5 (blue about 178); alpha 0
	// (invisible): not marked (the ground's 32 x 0.25 = 8), so a wake quad's transparent parts keep the normal history.
	if (ok)
	{
		RemasterTaaSettings view = on;
		view.debugView = REMASTER_TAA_DEBUG_REACTIVE;
		ok = ext->SetTaaSettings(&view) ? true : (error = "SetTaaSettings refused the reactive view", false);
		int blue[2] = {};
		for (int run = 0; ok && run < 2; ++run)
		{
			std::vector<DWORD> img;
			for (int f = 0; ok && f < 4; ++f)
			{
				TaaSceneOptions o = base;
				o.cut = f == 0;
				o.water = run == 0 ? 0xFF808080 : 0x00808080;
				o.waterBlend = true;
				ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			}
			if (!ok)
				break;
			const UINT y = h / 2 + h / 16;
			const UINT x = (UINT)((-450.0f / 950.0f + 1.0f) * 0.5f * (float)w);
			blue[run] = (int)(img[(size_t)y * w + x] & 0xFF);
		}
		if (ok)
		{
			const bool pass = abs(blue[0] - 178) <= 6 && blue[1] <= 16;
			snprintf(buf, sizeof(buf), "%s (reactive view, the water quad blended by its alpha: alpha 255 blue %d (marked 0.5: about 178), alpha 0 blue %d "
				"(not marked: about 8))", pass ? "pass" : "FAIL", blue[0], blue[1]);
			if (pass)
				m_report.Line("ext.taa.reactivealpha", buf);
			else
				m_report.Fail("ext.taa.reactivealpha", buf);
		}
	}
	// ext.taa.vanish (chunk 3): the clip off, the named object still for 12 frames, then not drawn. Its old place is ground in that
	// same frame (the depth test throws the history away): 0 px over 2 levels against TAA off inside it (3 px in from its edges)
	if (ok)
	{
		RemasterTaaSettings noClip = on;
		noClip.clip = REMASTER_TAA_CLIP_OFF;
		ok = ext->SetTaaSettings(&noClip) ? true : (error = "SetTaaSettings refused the clip off", false);
		std::vector<DWORD> img;
		for (int f = 0; ok && f < 13; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			o.object = f < 12;
			ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
		}
		if (ok)
		{
			const float half = 200.0f / 900.0f;	// the object's half size in NDC
			const UINT x0 = (UINT)((1.0f - half) * 0.5f * (float)w) + 3, x1 = (UINT)((1.0f + half) * 0.5f * (float)w) - 3;
			const UINT y0 = (UINT)((1.0f - half) * 0.5f * (float)h) + 3, y1 = (UINT)((1.0f + half) * 0.5f * (float)h) - 3;
			size_t n = 0, area = 0;
			for (UINT yy = y0; yy < y1 && yy < h; ++yy)
				for (UINT xx = x0; xx < x1 && xx < w; ++xx)
				{
					++area;
					for (int s = 0; s < 24; s += 8)
						if (abs((int)((img[(size_t)yy * w + xx] >> s) & 0xFF) - (int)((classic[(size_t)yy * w + xx] >> s) & 0xFF)) > 2)
						{
							++n;
							break;
						}
				}
			const bool pass = n == 0 && area > 0;
			snprintf(buf, sizeof(buf), "%s (clip off, the object drawn 12 frames then gone: %zu of %zu px of its old place over 2 levels against TAA off)",
				pass ? "pass" : "FAIL", n, area);
			if (pass)
				m_report.Line("ext.taa.vanish", buf);
			else
				m_report.Fail("ext.taa.vanish", buf);
		}
	}
	// ext.taa.camera (chunk 3): the default clip, the camera panned 3.3 px a frame for 16 frames. The bright bar's edge (row h / 2)
	// sits within 0.25 px of where it settles when the camera then stays still for 24 frames, and nothing trails: the pixels more
	// than 1.5 px from the settled edge are within 8 levels of the bar (224) or the ground (32)
	if (ok)
	{
		ok = ext->SetTaaSettings(&on) ? true : (error = "SetTaaSettings refused on", false);
		const float step = 3.3f / (float)w * 2.0f * 1000.0f;	// 3.3 pixels at view depth 1000 (the bar is at 999)
		const UINT y = h / 2;
		// The edge's position in pixels: the first column darker than the middle grey, then the coverage summed around it
		auto edgeOf = [&](const std::vector<DWORD>& v, float& pos) -> bool
		{
			auto red = [&](UINT px) { return (int)((v[(size_t)y * w + px] >> 16) & 0xFF); };
			UINT xe = 0;
			for (UINT x = w / 16; x < w / 2; ++x)
				if (red(x) < (0x20 + 0xE0) / 2)
				{
					xe = x;
					break;
				}
			if (xe < 10)
				return false;
			float sum = 0.0f;
			for (UINT x = xe - 8; x < xe + 8; ++x)
			{
				float c = (float)(red(x) - 0x20) / (float)(0xE0 - 0x20);
				sum += c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
			}
			pos = (float)(xe - 8) + sum;
			return true;
		};
		std::vector<DWORD> moving, settled, still;
		const int panFrames = 16;
		for (int f = 0; ok && f <= panFrames; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			o.viewX = step * (float)f;
			ok = DrawTaaScene(m_dev, ext, o, moving, w, h, error);
		}
		for (int f = 0; ok && f < 24; ++f)
		{
			TaaSceneOptions o = base;
			o.viewX = step * (float)panFrames;
			ok = DrawTaaScene(m_dev, ext, o, settled, w, h, error);
		}
		if (ok)
		{
			TaaSceneOptions o = base;
			o.arm = false;
			o.viewX = step * (float)panFrames;
			ok = DrawTaaScene(m_dev, ext, o, still, w, h, error);
		}
		float pm = 0.0f, ps = 0.0f, pc = 0.0f;
		if (ok && (!edgeOf(moving, pm) || !edgeOf(settled, ps) || !edgeOf(still, pc)))
		{
			ok = false;
			error = "ext.taa.camera: the bar's edge was not found";
		}
		if (ok)
		{
			int trail = 0;
			for (int k = 2; k <= 6; ++k)
			{
				const int xd = (int)(ps + 1.5f) + (k - 2), xb = (int)(ps - 1.5f) - (k - 1);
				if (xd < 0 || xd >= (int)w || xb < 0 || xb >= (int)w)
				{
					trail += 2;	// outside the image: counted as a trail, so a bad edge fails
					continue;
				}
				const int dark = (int)((moving[(size_t)y * w + (UINT)xd] >> 16) & 0xFF);
				const int bright = (int)((moving[(size_t)y * w + (UINT)xb] >> 16) & 0xFF);
				trail += abs(dark - 0x20) > 8 ? 1 : 0;
				trail += abs(bright - 0xE0) > 8 ? 1 : 0;
			}
			const float err = fabsf(pm - ps);
			const bool pass = err <= 0.25f && trail == 0;
			snprintf(buf, sizeof(buf), "%s (a pan of 3.3 px a frame for %d frames: the edge at %.2f px moving, %.2f settled (off by %.2f px), TAA off %.2f; "
				"%d of 10 px beyond 1.5 px of it off by more than 8 levels)", pass ? "pass" : "FAIL", panFrames, pm, ps, err, pc, trail);
			if (pass)
				m_report.Line("ext.taa.camera", buf);
			else
				m_report.Fail("ext.taa.camera", buf);
		}
	}
	// ext.taa.alpha: the ground's alpha 0x60. After 24 armed frames the target's alpha is the same as with TAA off (the write-back
	// writes RGB only) everywhere inside a surface. On a geometry edge (a pixel whose 3x3 neighbourhood has another alpha with TAA
	// off) the last frame's jitter moved the edge by up to half a pixel, so its alpha may differ there (counted, not a failure).
	// If the back buffer keeps no alpha the line says so (the test still compares)
	if (ok)
	{
		ok = ext->SetTaaSettings(&on) ? true : (error = "SetTaaSettings refused on", false);
		std::vector<DWORD> img, off;
		TaaSceneOptions o0 = base;
		o0.arm = false;
		o0.groundAlpha = 0x60;
		ok = ok && DrawTaaScene(m_dev, ext, o0, off, w, h, error);
		for (int f = 0; ok && f < 24; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			o.groundAlpha = 0x60;
			ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
		}
		if (ok)
		{
			size_t n = 0, edge = 0;
			for (size_t i = 0; i < img.size() && i < off.size(); ++i)
			{
				if ((img[i] >> 24) == (off[i] >> 24))
					continue;
				const int px = (int)(i % w), py = (int)(i / w);
				// The frame's border counts as an edge: the bright bar starts at the view's left edge, and the jitter (up to half a
				// pixel) shows the ground's alpha in column 0 there
				bool onEdge = px == 0 || py == 0 || px == (int)w - 1 || py == (int)h - 1;
				for (int dy = -1; dy <= 1 && !onEdge; ++dy)
					for (int dx = -1; dx <= 1 && !onEdge; ++dx)
					{
						const int qx = px + dx, qy = py + dy;
						if (qx >= 0 && qy >= 0 && qx < (int)w && qy < (int)h && (off[(size_t)qy * w + qx] >> 24) != (off[i] >> 24))
							onEdge = true;
					}
				++(onEdge ? edge : n);
			}
			const UINT groundAlpha = off[(size_t)(h / 2 + h / 3) * w + w / 8] >> 24;
			const bool pass = n == 0 && img.size() == off.size();
			snprintf(buf, sizeof(buf), "%s (ground alpha 0x60: %zu px of alpha differ from TAA off inside surfaces, %zu on geometry edges (the jitter); the ground's alpha read back 0x%02X%s)",
				pass ? "pass" : "FAIL", n, edge, groundAlpha, groundAlpha == 0x60 ? "" : " (the back buffer keeps no alpha here)");
			if (pass)
				m_report.Line("ext.taa.alpha", buf);
			else
				m_report.Fail("ext.taa.alpha", buf);
		}
	}
	// ext.taa.aids (chunk 4 board aids): (1) the aabb clip on the still scene: the edge column converges between the colours as with
	// the variance clip; (2) the reference (16) in still frames: after a cut and 15 still frames the edge is between the colours,
	// the columns 2 px away unchanged, and the next frame moves it by at most 1/17 of the colour step; (3) motion "camera": the
	// named object moved 8 px with the clip off keeps the grey history of the place (as an unnamed one)
	if (ok)
	{
		const UINT y = h / 2, x = w / 4;
		auto red = [&](const std::vector<DWORD>& v, UINT px, UINT row) { return (int)((v[(size_t)row * w + px] >> 16) & 0xFF); };
		int aabbEdge = 0, refEdge = 0, refNext = 0, refLeft = 0, refRight = 0, cameraLeft = 0;
		std::vector<DWORD> img;
		RemasterTaaSettings s1 = on;
		s1.clip = REMASTER_TAA_CLIP_AABB;
		ok = ext->SetTaaSettings(&s1) ? true : (error = "SetTaaSettings refused the aabb clip", false);
		for (int f = 0; ok && f < 24; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
		}
		if (ok)
			aabbEdge = red(img, x, y);
		RemasterTaaSettings s2 = on;
		s2.reference = 16;
		ok = ok && (ext->SetTaaSettings(&s2) ? true : (error = "SetTaaSettings refused the reference", false));
		for (int f = 0; ok && f < 17; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			o.still = true;
			ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			if (ok && f == 15)
			{
				refEdge = red(img, x, y);
				refLeft = red(img, x - 2, y);
				refRight = red(img, x + 2, y);
			}
		}
		if (ok)
			refNext = red(img, x, y);
		RemasterTaaSettings s3 = on;
		s3.clip = REMASTER_TAA_CLIP_OFF;
		s3.motion = REMASTER_TAA_MOTION_CAMERA;
		ok = ok && (ext->SetTaaSettings(&s3) ? true : (error = "SetTaaSettings refused motion camera", false));
		const float shift = 8.0f / (float)w * 2.0f * 900.0f;
		for (int f = 0; ok && f < 13; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			o.object = true;
			o.objectX = f < 12 ? 0.0f : shift;
			ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
		}
		if (ok)
			cameraLeft = red(img, w / 2 + 8 - 4, h / 2 + h / 16);
		if (ok)
		{
			const int leftC = red(classic, x - 2, y), rightC = red(classic, x + 2, y);
			const bool aabbPass = aabbEdge > 0x20 + 24 && aabbEdge < 0xE0 - 24;
			const bool refPass = refEdge > 0x20 + 24 && refEdge < 0xE0 - 24 && abs(refLeft - leftC) <= 1 && abs(refRight - rightC) <= 1
				&& abs(refNext - refEdge) <= (0xE0 - 0x20) / 17 + 2;
			const bool cameraPass = cameraLeft < 0xC0;
			const bool pass = aabbPass && refPass && cameraPass;
			snprintf(buf, sizeof(buf), "%s (aabb clip: edge column %d after 24 frames; reference 16: edge %d after 16 still frames, next frame %d, 2 px left %d "
				"(classic %d), right %d (classic %d); motion camera: the named object moved 8 px, left of the new boundary %d (as unnamed: below 192))",
				pass ? "pass" : "FAIL", aabbEdge, refEdge, refNext, refLeft, leftC, refRight, rightC, cameraLeft);
			if (pass)
				m_report.Line("ext.taa.aids", buf);
			else
				m_report.Fail("ext.taa.aids", buf);
		}
	}
	// ext.taa.point (chunk 4 board aid, approach B): the clip off, an effect quad in the TRANSLUCENT pass flickering 64/192 for 24
	// frames. Point scene with WorldSceneDone: it is jittered, marked reactive (0.5) and blended at WorldSceneDone, the last frame
	// (192) near 149 as ext.taa.reactive's water; point opaque (A): drawn after TAA, exactly 192; point scene without WorldSceneDone:
	// the World pass ends unblended (skipped, classic), exactly 192. The ground beside it is unchanged in all three.
	if (ok)
	{
		int value[3] = {}, ground[3] = {};
		for (int run = 0; ok && run < 3; ++run)
		{
			RemasterTaaSettings sp = on;
			sp.clip = REMASTER_TAA_CLIP_OFF;
			sp.point = run == 1 ? REMASTER_TAA_POINT_OPAQUE : REMASTER_TAA_POINT_SCENE;
			ok = ext->SetTaaSettings(&sp) ? true : (error = "SetTaaSettings refused point", false);
			std::vector<DWORD> img;
			for (int f = 0; ok && f < 24; ++f)
			{
				TaaSceneOptions o = base;
				o.cut = f == 0;
				o.effect = (f & 1) ? 0xFFC0C0C0 : 0xFF404040;
				o.sceneDone = run != 2;
				ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			}
			if (!ok)
				break;
			const UINT y = h / 2 + h / 16;
			const UINT x = (UINT)((-450.0f / 950.0f + 1.0f) * 0.5f * (float)w);
			const UINT gx = (UINT)((-750.0f / 1000.0f + 1.0f) * 0.5f * (float)w);
			value[run] = (int)((img[(size_t)y * w + x] >> 16) & 0xFF);
			ground[run] = (int)((img[(size_t)(h / 2 + h / 3) * w + gx] >> 16) & 0xFF);
		}
		if (ok)
		{
			bool groundOk = true;
			for (int g : ground)
				groundOk = groundOk && abs(g - 0x20) <= 2;
			const bool pass = value[0] >= 140 && value[0] <= 165 && abs(value[1] - 0xC0) <= 1 && abs(value[2] - 0xC0) <= 1 && groundOk;
			snprintf(buf, sizeof(buf), "%s (clip off, a Translucent-pass quad flickering 64/192, last frame 192: point scene %d (expected about 149), point opaque %d "
				"(192), point scene without WorldSceneDone %d (192, unblended); ground %d / %d / %d (32))", pass ? "pass" : "FAIL", value[0], value[1], value[2],
				ground[0], ground[1], ground[2]);
			if (pass)
				m_report.Line("ext.taa.point", buf);
			else
				m_report.Fail("ext.taa.point", buf);
		}
	}
	// ext.taa.scale (chunk 4: TAA with a render scale): render scale 1.5 (the scaled 8-bit world). Classic (TAA off) once, then 24
	// armed still frames with TAA: every frame armed, the columns 2 px beside the bar's edge within 2 levels of the classic scaled
	// picture, the screen quad and the overlay within 1; then 24 frames with the age debug view: the ground shows the age's grey
	// (about 150, TAA ran on the scaled world), not the ground's 32.
	if (ok)
	{
		const RemasterWorldSettings worldOff = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO };
		RemasterWorldSettings world15 = worldOff;
		world15.renderScale = 1.5f;
		world15.lodBias = -0.585f;
		std::vector<DWORD> classicS, img;
		ok = ext->SetTaaSettings(&offSettings) ? true : (error = "SetTaaSettings refused off", false);
		ok = ok && (ext->SetWorldSettings(&world15) ? true : (error = "SetWorldSettings refused render scale 1.5", false));
		if (ok)
		{
			TaaSceneOptions o = base;
			o.cut = true;
			o.sceneDone = true;
			ok = DrawTaaScene(m_dev, ext, o, classicS, w, h, error);
		}
		ok = ok && (ext->SetTaaSettings(&on) ? true : (error = "SetTaaSettings refused on", false));
		BOOL allArmed = TRUE;
		for (int f = 0; ok && f < 24; ++f)
		{
			TaaSceneOptions o = base;
			o.cut = f == 0;
			o.still = true;
			o.sceneDone = true;
			ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			allArmed = allArmed && o.armed;
		}
		int edge = 0, left = 0, right = 0, leftC = 0, rightC = 0, edgeC = 0, ageGround = 0, groundC = 0;
		size_t uiDiff = 0;
		if (ok)
		{
			const UINT y = h / 2, x = w / 4;
			auto red = [&](const std::vector<DWORD>& v, UINT px, UINT row) { return (int)((v[(size_t)row * w + px] >> 16) & 0xFF); };
			edge = red(img, x, y);
			edgeC = red(classicS, x, y);
			left = red(img, x - 2, y);
			right = red(img, x + 2, y);
			leftC = red(classicS, x - 2, y);
			rightC = red(classicS, x + 2, y);
			const UINT sy = h / 2, sx = w * 3 / 4;
			for (UINT yy = sy - 2; yy < sy + 52 && yy < h; ++yy)
				for (UINT xx = sx - 2; xx < sx + 18 && xx < w; ++xx)
					for (int c = 0; c < 24; c += 8)
						if (abs((int)((img[(size_t)yy * w + xx] >> c) & 0xFF) - (int)((classicS[(size_t)yy * w + xx] >> c) & 0xFF)) > 1)
						{
							++uiDiff;
							break;
						}
			RemasterTaaSettings age = on;
			age.debugView = REMASTER_TAA_DEBUG_AGE;
			ok = ext->SetTaaSettings(&age) ? true : (error = "SetTaaSettings refused the age view", false);
			for (int f = 0; ok && f < 24; ++f)
			{
				TaaSceneOptions o = base;
				o.cut = f == 0;
				o.sceneDone = true;
				ok = DrawTaaScene(m_dev, ext, o, img, w, h, error);
			}
			const UINT gx = (UINT)((-750.0f / 1000.0f + 1.0f) * 0.5f * (float)w), gy = h / 2 + h / 3;
			if (ok)
			{
				ageGround = red(img, gx, gy);
				groundC = red(classicS, gx, gy);
			}
		}
		ext->SetWorldSettings(&worldOff);
		if (ok)
		{
			const bool pass = allArmed && abs(left - leftC) <= 2 && abs(right - rightC) <= 2 && uiDiff == 0 && abs(ageGround - groundC) > 24;
			snprintf(buf, sizeof(buf), "%s (render scale 1.5: %s; edge column %d (classic scaled %d), 2 px left %d (%d), right %d (%d); screen quad and overlay %u px "
				"off by more than 1; age view ground %d against %d (TAA ran on the scaled world))", pass ? "pass" : "FAIL", allArmed ? "every frame armed" : "NOT ARMED",
				edge, edgeC, left, leftC, right, rightC, (unsigned)uiDiff, ageGround, groundC);
			if (pass)
				m_report.Line("ext.taa.scale", buf);
			else
				m_report.Fail("ext.taa.scale", buf);
		}
	}
	ext->SetTaaSettings(&offSettings);
	if (!ok)
		m_report.Fail("ext.taa", error);
}

void SelfTest::TestBloom(IRemasterD3D11Ext* ext)
{
	char buf[768];
	const RemasterHdrSettings hdrDefault = { sizeof(RemasterHdrSettings), 1.0f, 0.85f, 2.5f };
	RemasterHdrSettings bloomOn = hdrDefault;
	bloomOn.bloom = 1;
	bloomOn.bloomStrength = 1.0f;
	bloomOn.bloomThreshold = 1.0f;
	bloomOn.bloomKnee = 0.5f;
	bloomOn.bloomLevels = 3;
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		int accepted = 0;
		RemasterHdrSettings bad = bloomOn;
		bad.bloom = 2;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = bloomOn;
		bad.bloomStrength = 2.5f;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = bloomOn;
		bad.bloomStrength = nan;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = bloomOn;
		bad.bloomThreshold = 0.05f;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = bloomOn;
		bad.bloomKnee = 1.5f;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = bloomOn;
		bad.bloomLevels = 2;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		bad = bloomOn;
		bad.bloomLevels = 8;
		accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		RemasterHdrSettings offAny = hdrDefault;
		offAny.bloomStrength = 9.0f;
		offAny.bloomLevels = 99;
		const BOOL offOk = ext->SetHdrSettings(&offAny);
		const BOOL onOk = ext->SetHdrSettings(&bloomOn);
		ext->SetHdrSettings(&hdrDefault);
		if (accepted || !offOk || !onOk)
			m_report.Fail("ext.bloom.settings", std::to_string(accepted) + " of 7 wrong bloom settings accepted" + (offOk ? "" : "; bloom 0 with other fields refused")
				+ (onOk ? "" : "; a bloom in range refused"));
		else
			m_report.Line("ext.bloom.settings", "bloom 2, strength 2.5 and NaN, threshold 0.05, knee 1.5, 2 and 8 levels refused; bloom 0 with any bloom fields and "
				"a bloom in range accepted");
	}
	{
		// F3 chunk 4 (version 11): the film controls and the bloom's scatter
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float wrong[8][3] = { { 2.5f, 0.0f, 0.0f }, { -3.0f, 0.0f, 0.0f }, { nan, 0.0f, 0.0f }, { 0.0f, 1.5f, 0.0f }, { 0.0f, -0.1f, 0.0f },
			{ 0.0f, 0.0f, 0.3f }, { 0.0f, 0.0f, 2.5f }, { 0.0f, 0.0f, nan } };
		int accepted = 0;
		for (const auto& w : wrong)
		{
			RemasterHdrSettings bad = bloomOn;
			bad.filmExposure = w[0];
			bad.filmToe = w[1];
			bad.bloomScatter = w[2];
			accepted += ext->SetHdrSettings(&bad) ? 1 : 0;
		}
		RemasterHdrSettings tuned = bloomOn;
		tuned.filmExposure = 0.25f;
		tuned.filmToe = 0.5f;
		tuned.bloomScatter = 1.5f;
		const BOOL tunedOk = ext->SetHdrSettings(&tuned);
		ext->SetHdrSettings(&hdrDefault);
		if (accepted || !tunedOk)
			m_report.Fail("ext.hdr.tuning", std::to_string(accepted) + " of 8 wrong tuning settings accepted" + (tunedOk ? "" : "; settings in range refused"));
		else
			m_report.Line("ext.hdr.tuning", "film exposure 2.5, -3 and NaN, film toe 1.5 and -0.1, bloom scatter 0.3, 2.5 and NaN refused; exposure 0.25, toe 0.5 "
				"and scatter 1.5 accepted");
	}

	IDirect3DSurface8* bb = nullptr;
	D3DSURFACE_DESC bd = {};
	if (SUCCEEDED(m_dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)))
	{
		bb->GetDesc(&bd);
		bb->Release();
	}
	const int samples = bd.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES ? (int)bd.MultiSampleType : 1;
	const RemasterWorldSettings off = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO };
	RemasterWorldSettings hdrNeutral = off;
	hdrNeutral.target = REMASTER_WORLD_TARGET_HDR;
	RemasterWorldSettings clamp = hdrNeutral;
	clamp.tonemap = REMASTER_TONEMAP_CLAMP;
	RemasterWorldSettings aces = hdrNeutral;
	aces.tonemap = REMASTER_TONEMAP_ACES;
	std::string error;
	const std::vector<RECT> none;
	std::vector<DWORD> clampOff;
	{
		std::vector<DWORD> zero, neutralOff, neutralOn;
		RemasterHdrSettings strength0 = bloomOn;
		strength0.bloomStrength = 0.0f;
		bool ok = DrawBloomScene(m_dev, ext, clamp, hdrDefault, clampOff, error);
		ok = ok && DrawBloomScene(m_dev, ext, clamp, strength0, zero, error);
		ok = ok && DrawBloomScene(m_dev, ext, hdrNeutral, hdrDefault, neutralOff, error);
		ok = ok && DrawBloomScene(m_dev, ext, hdrNeutral, bloomOn, neutralOn, error);
		if (!ok)
		{
			m_report.Fail("ext.bloom.off", error);
			return;
		}
		DWORD m0 = 0, m1 = 0;
		const size_t n0 = CountDiff(clampOff, zero, 256, none, m0), n1 = CountDiff(neutralOff, neutralOn, 256, none, m1);
		snprintf(buf, sizeof(buf), "%s (%d sample(s): the clamp with the bloom at strength 0 against no bloom %u px, the neutral write-back with the bloom on "
			"against no bloom %u px)", n0 == 0 && n1 == 0 ? "identical" : "DIFFERENT", samples, (unsigned)n0, (unsigned)n1);
		if (n0 == 0 && n1 == 0)
			m_report.Line("ext.bloom.off", buf);
		else
			m_report.Fail("ext.bloom.off", buf);
	}
	{
		std::vector<DWORD> on, wide, acesOff, acesOn;
		RemasterHdrSettings six = bloomOn;
		six.bloomLevels = 6;
		bool ok = DrawBloomScene(m_dev, ext, clamp, bloomOn, on, error);
		ok = ok && DrawBloomScene(m_dev, ext, clamp, six, wide, error);
		ok = ok && DrawBloomScene(m_dev, ext, aces, hdrDefault, acesOff, error);
		ok = ok && DrawBloomScene(m_dev, ext, aces, bloomOn, acesOn, error);
		if (!ok)
		{
			m_report.Fail("ext.bloom.on", error);
			return;
		}
		// Chebyshev distance of a pixel from the hot quad (0 inside it)
		auto dist = [](int x, int y)
		{
			const int dx = x < kBloomHot.left ? kBloomHot.left - x : x >= kBloomHot.right ? x - kBloomHot.right + 1 : 0;
			const int dy = y < kBloomHot.top ? kBloomHot.top - y : y >= kBloomHot.bottom ? y - kBloomHot.bottom + 1 : 0;
			return std::max<int>(dx, dy);
		};
		auto inside = [](const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
		const int reach = 48;
		size_t near16 = 0, beyond = 0, overlay = 0, ui = 0, wideBeyond = 0, acesOverlayUi = 0;
		int farthest = 0, wideFarthest = 0, maxNear = 0;
		for (int y = 0; y < 256; ++y)
		{
			for (int x = 0; x < 256; ++x)
			{
				const size_t i = (size_t)y * 256 + x;
				const bool ov = inside(kBloomOverlay, x, y), u = inside(kBloomUi, x, y);
				const int d = dist(x, y);
				if (acesOn[i] != acesOff[i] && (ov || u))
					++acesOverlayUi;
				if (wide[i] != clampOff[i] && !ov && !u)
				{
					wideFarthest = std::max<int>(wideFarthest, d);
					wideBeyond += d > reach ? 1 : 0;
				}
				if (on[i] == clampOff[i])
					continue;
				if (ov)
				{
					++overlay;
					continue;
				}
				if (u)
				{
					++ui;
					continue;
				}
				farthest = std::max<int>(farthest, d);
				if (d > reach)
					++beyond;
				if (d > 0 && d <= 16)
				{
					++near16;
					maxNear = std::max<int>(maxNear, (int)(on[i] & 0xFF) - (int)(clampOff[i] & 0xFF));
				}
			}
		}
		const bool pass = near16 > 0 && beyond == 0 && overlay == 0 && ui == 0 && acesOverlayUi == 0 && wideFarthest > farthest;
		snprintf(buf, sizeof(buf), "%s (%d sample(s); the clamp, a 3.0 quad, strength 1, threshold 1, 3 levels: %u px changed within 16 px of it (up to +%d "
			"levels), the farthest change %d px away, %u px beyond %d px (the 0.9 quad among them); the overlay after WorldSceneDone %u px, the UI after World "
			"%u px; 6 levels: the farthest change %d px (%u px beyond %d); ACES with the bloom: the overlay and the UI %u px)", pass ? "pass" : "FAIL", samples,
			(unsigned)near16, maxNear, farthest, (unsigned)beyond, reach, (unsigned)overlay, (unsigned)ui, wideFarthest, (unsigned)wideBeyond, reach,
			(unsigned)acesOverlayUi);
		if (pass)
			m_report.Line("ext.bloom.on", buf);
		else
			m_report.Fail("ext.bloom.on", buf);
	}
}

int SelfTest::Run(const char* reportFile)
{
	m_report.Line("renderer", m_native ? "d3d11native" : "d3d8");
	if (m_haveReference)
		m_report.Line("reference", "loaded (" + std::to_string(m_reference.size()) + " samples)");

	// Every format the game creates or can create (docs\DX11_DESIGN.md 3.5, docs\D3D8_COVERAGE.md); full mip chains
	// of 16x16 plus one partial lock.
	const D3DFORMAT formats[] =
	{
		D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_R5G6B5, D3DFMT_X1R5G5B5, D3DFMT_A1R5G5B5, D3DFMT_A4R4G4B4, D3DFMT_X4R4G4B4,
		D3DFMT_R8G8B8, D3DFMT_R3G3B2, D3DFMT_A8R3G3B2, D3DFMT_A8, D3DFMT_L8, D3DFMT_A8L8, D3DFMT_A4L4,
		D3DFMT_V8U8, D3DFMT_L6V5U5, D3DFMT_X8L8V8U8, D3DFMT_Q8W8V8U8, D3DFMT_V16U16,
		D3DFMT_DXT1, D3DFMT_DXT2, D3DFMT_DXT3, D3DFMT_DXT4, D3DFMT_DXT5,
	};
	for (D3DFORMAT f : formats)
		TestTexture(FormatName(f), f, 16, 16, 0, true);
	// Non-square, and block-compressed textures smaller than a block (decoded on upload by d3d11native).
	TestTexture("A4R4G4B4_64x8", D3DFMT_A4R4G4B4, 64, 8, 1, false);
	TestTexture("DXT1_2x2", D3DFMT_DXT1, 2, 2, 1, false, true);
	TestTexture("DXT2_8x4", D3DFMT_DXT2, 8, 4, 0, false);
	TestTexture("DXT5_4x4", D3DFMT_DXT5, 4, 4, 0, false);
	TestCopyRects("copyrects_A4R4G4B4_managed", D3DFMT_A4R4G4B4, D3DPOOL_MANAGED);
	TestCopyRects("copyrects_R5G6B5_default", D3DFMT_R5G6B5, D3DPOOL_DEFAULT);
	TestUpdateTexture("updatetexture_A8R8G8B8", D3DFMT_A8R8G8B8);
	TestUpdateTexture("updatetexture_R5G6B5", D3DFMT_R5G6B5);
	TestCube("cube_A8R8G8B8", D3DFMT_A8R8G8B8);
	TestCube("cube_DXT5", D3DFMT_DXT5);
	TestBuffer("vb_static", false, false);
	TestBuffer("vb_dynamic", false, true);
	TestBuffer("ib_static", true, false);
	TestBuffer("ib_dynamic", true, true);

	// Fixed-function draws compared with D3D8 (milestone M5, d3d8on11_selftest_draw.cpp)
	std::vector<DrawTestLine> drawLines;
	RunDrawTests(m_dev, m_native != nullptr, m_reference, m_haveReference, drawLines);
	for (const DrawTestLine& l : drawLines)
	{
		if (l.fail)
		{
			m_report.pass = false;
			m_report.Line(l.key, l.value.compare(0, 4, "FAIL") == 0 ? l.value : "FAIL " + l.value);
		}
		else
		{
			m_report.Line(l.key, l.value);
		}
	}

	TestExtension();

	if (m_native)
	{
		unsigned long long errors = 0, warnings = 0;
		m_native->DebugCounts(errors, warnings);
		if (errors)
			m_report.Fail("debug.errors", std::to_string(errors));
		else
			m_report.Line("debug.errors", "0");
		m_report.Line("debug.warnings", std::to_string(warnings));
		m_report.Line("stats", m_native->StatsLine());
	}
	m_report.Line("result", m_report.pass ? "pass" : "fail");

	FILE* f = fopen(reportFile, "w");
	if (f)
	{
		fputs("# D3D8on11 resource self-test (-d3d8on11SelfTest), docs\\DX11_DESIGN.md milestone M3\n", f);
		fputs(m_report.text.str().c_str(), f);
		fclose(f);
	}
	Log("D3D8on11: self-test %s, report %s", m_report.pass ? "passed" : "FAILED", reportFile);
	return m_report.pass ? 0 : 1;
}

} // namespace

// F4 chunk 2 (the F4 plan): screen-space ambient occlusion. The shadows' camera (1000 units above the ground, looking straight down,
// near 10, far 2000, 90 degrees); the ground (world z 0, grey 200) fills the screen. Optionally a platform (grey 64, x and y -100..100)
// at the given height (0 = none) and a depth-less overlay (grey 128, no depth test or write: the player-colour fill's kind) over
// NDC x 0.106..0.13, y -0.05..0.05, drawn after it. Returns the whole picture (the back buffer, resolved).
static bool DrawAoScene(IDirect3DDevice8* dev, IRemasterD3D11Ext* ext, float platformHeight, int overlay, BOOL& armed, std::vector<DWORD>& pixels,
	UINT& width, UINT& height, std::string& error)
{
	IDirect3DSurface8* bb = nullptr;
	IDirect3DSurface8* ds = nullptr;
	IDirect3DSurface8* image = nullptr;
	bool ok = false;
	do
	{
		if (FAILED(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(dev->GetDepthStencilSurface(&ds)) || !ds)
		{
			error = "no back buffer or automatic depth buffer";
			break;
		}
		D3DSURFACE_DESC bd;
		bb->GetDesc(&bd);
		width = bd.Width;
		height = bd.Height;
		if (FAILED(dev->CreateImageSurface(bd.Width, bd.Height, bd.Format, &image)))
		{
			error = "CreateImageSurface failed";
			break;
		}
		dev->SetRenderTarget(bb, ds);
		const D3DVIEWPORT8 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
		dev->SetViewport(&vp);
		D3DMATRIX identity = {};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		D3DMATRIX view = identity;	// view = (x, y, 1000 - z)
		view._33 = -1.0f;
		view._43 = 1000.0f;
		const float zn = 10.0f, zf = 2000.0f;
		D3DMATRIX proj = {};
		proj._11 = 1.0f;
		proj._22 = 1.0f;
		proj._33 = zf / (zf - zn);
		proj._34 = 1.0f;
		proj._43 = -zn * zf / (zf - zn);
		dev->SetTransform(D3DTS_WORLD, &identity);
		dev->SetTransform(D3DTS_VIEW, &view);
		dev->SetTransform(D3DTS_PROJECTION, &proj);
		const DWORD rs[][2] =
		{
			{ D3DRS_LIGHTING, FALSE }, { D3DRS_ZENABLE, D3DZB_TRUE }, { D3DRS_ZWRITEENABLE, TRUE }, { D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHABLENDENABLE, FALSE }, { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE },
			{ D3DRS_STENCILENABLE, FALSE }, { D3DRS_COLORWRITEENABLE, 0xF }, { D3DRS_ZBIAS, 0 }, { D3DRS_CLIPPLANEENABLE, 0 },
			{ D3DRS_SPECULARENABLE, FALSE }, { D3DRS_POINTSPRITEENABLE, FALSE },
		};
		for (const auto& s : rs)
			dev->SetRenderState((D3DRENDERSTATETYPE)s[0], s[1]);
		dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
		dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		dev->SetTexture(0, nullptr);
		dev->SetPixelShader(0);
		dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
		struct V { float x, y, z; DWORD c; };
		const V ground[4] = { { -1000.0f, -1000.0f, 0.0f, 0xFFC8C8C8 }, { 1000.0f, -1000.0f, 0.0f, 0xFFC8C8C8 }, { -1000.0f, 1000.0f, 0.0f, 0xFFC8C8C8 },
			{ 1000.0f, 1000.0f, 0.0f, 0xFFC8C8C8 } };
		const float h = platformHeight;
		const V platform[4] = { { -100.0f, -100.0f, h, 0xFF404040 }, { 100.0f, -100.0f, h, 0xFF404040 }, { -100.0f, 100.0f, h, 0xFF404040 },
			{ 100.0f, 100.0f, h, 0xFF404040 } };
		// the overlay in screen space at the ground's depth (NDC x 0.106..0.13 = world x 106..130 at view depth 1000)
		// overlay 1: opaque; 2: alpha-blended with alpha 0 (fully transparent: the occlusion under it must stay)
		const DWORD fc = overlay == 2 ? 0x00808080 : 0xFF808080;
		const V fill[4] = { { 106.0f, -50.0f, 0.0f, fc }, { 130.0f, -50.0f, 0.0f, fc }, { 106.0f, 50.0f, 0.0f, fc }, { 130.0f, 50.0f, 0.0f, fc } };
		RemasterAoFrame frame = {};
		frame.size = sizeof(frame);
		frame.sunDirection[0] = 0.70710678f;
		frame.sunDirection[2] = 0.70710678f;
		frame.ambient = 0x00606060;
		frame.diffuse = 0x00A0A0A0;
		dev->BeginScene();
		ext->MarkPass(REMASTER_PASS_WORLD, TRUE);
		ext->MarkPass(REMASTER_PASS_OPAQUE, TRUE);
		armed = ext->SetAoFrame(&frame);
		HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, ground, sizeof(V));
		if (SUCCEEDED(hr) && h > 0.0f)
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, platform, sizeof(V));
		if (SUCCEEDED(hr) && overlay)
		{
			dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			if (overlay == 2)
			{
				dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
				dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
				dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			}
			hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, fill, sizeof(V));
			dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
			dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		}
		ext->MarkPass(REMASTER_PASS_OPAQUE, FALSE);
		ext->MarkPass(REMASTER_PASS_WORLD, FALSE);
		dev->EndScene();
		dev->SetTransform(D3DTS_VIEW, &identity);
		dev->SetTransform(D3DTS_PROJECTION, &identity);
		if (FAILED(hr))
		{
			error = "DrawPrimitiveUP failed";
			break;
		}
		if (FAILED(dev->CopyRects(bb, nullptr, 0, image, nullptr)) || !ReadImage(image, bd.Width, bd.Height, pixels))
		{
			error = "reading the back buffer failed";
			break;
		}
		ok = true;
	} while (false);
	SafeRelease(image);
	SafeRelease(bb);
	SafeRelease(ds);
	return ok;
}

/// The red channel at NDC (x, y)
static int RedAt(const std::vector<DWORD>& pixels, UINT width, UINT height, float x, float y)
{
	UINT px = (UINT)((x + 1.0f) * 0.5f * width), py = (UINT)((1.0f - y) * 0.5f * height);
	px = px < width ? px : width - 1;
	py = py < height ? py : height - 1;
	return pixels.empty() ? -1 : (int)((pixels[(size_t)py * width + px] >> 16) & 0xFF);
}

/// Pixels whose colour differs (RGB)
static int ChangedPixels(const std::vector<DWORD>& a, const std::vector<DWORD>& b)
{
	if (a.size() != b.size())
		return -1;
	int n = 0;
	for (size_t i = 0; i < a.size(); ++i)
		n += (a[i] & 0xFFFFFF) != (b[i] & 0xFFFFFF) ? 1 : 0;
	return n;
}

void SelfTest::TestAo(IRemasterD3D11Ext* ext)
{
	char buf[768];
	RemasterAoSettings on = {};
	on.size = sizeof(on);
	on.enabled = 1;
	on.quality = REMASTER_AO_HIGH;
	on.strength = 1.0f;
	on.radius = 64.0f;
	on.falloff = 0.4f;
	on.denoise = 1;
	{
		int accepted = 0;
		RemasterAoSettings bad = on;
		bad.size -= 4;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.enabled = 2;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.quality = 2;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.strength = 2.5f;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.strength = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.radius = 1.0f;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.radius = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.falloff = 1.5f;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.thickness = 0.5f;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.model = 2;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.slices = 9;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.steps = 17;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.denoise = 3;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.flags = 8;	// chunk 3: 4 is multi-bounce
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.reserved[2] = 1;
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.edgeFade = 0.3f;	// chunk 3
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		bad = on;
		bad.edgeFade = std::numeric_limits<float>::quiet_NaN();
		accepted += ext->SetAoSettings(&bad) ? 1 : 0;
		RemasterAoFrame frame = {};
		frame.size = sizeof(frame);
		frame.sunDirection[2] = 1.0f;
		const BOOL frameOff = ext->SetAoFrame(&frame);	// off (never turned on yet)
		snprintf(buf, sizeof(buf), "%d of 17 bad settings accepted, a frame while off %s", accepted, frameOff ? "accepted" : "refused");
		if (accepted || frameOff)
			m_report.Fail("ext.ao.settings", buf);
		else
			m_report.Line("ext.ao.settings", buf);
	}
	RemasterAoSettings offSettings = {};
	offSettings.size = sizeof(offSettings);
	std::string error;
	std::vector<DWORD> offFlat, offStep, offHalo, offOverlay, onFlat, onStep, onHalo, onOverlay, onAlphaOverlay, lowStep, ambStep, bounceStep, ambFlat;
	UINT w = 0, h = 0;
	BOOL aOff = TRUE, a1 = FALSE, a2 = FALSE, a3 = FALSE, a4 = FALSE, a4b = FALSE, a5 = FALSE, a6 = FALSE, a7 = FALSE, a8 = FALSE, unused = FALSE;
	bool ok = DrawAoScene(m_dev, ext, 0.0f, false, aOff, offFlat, w, h, error) && DrawAoScene(m_dev, ext, 30.0f, false, unused, offStep, w, h, error)
		&& DrawAoScene(m_dev, ext, 300.0f, false, unused, offHalo, w, h, error) && DrawAoScene(m_dev, ext, 30.0f, true, unused, offOverlay, w, h, error);
	if (ok && ext->SetAoSettings(&on))
	{
		ok = DrawAoScene(m_dev, ext, 0.0f, false, a1, onFlat, w, h, error) && DrawAoScene(m_dev, ext, 30.0f, false, a2, onStep, w, h, error)
			&& DrawAoScene(m_dev, ext, 300.0f, false, a3, onHalo, w, h, error) && DrawAoScene(m_dev, ext, 30.0f, true, a4, onOverlay, w, h, error)
			&& DrawAoScene(m_dev, ext, 30.0f, 2, a4b, onAlphaOverlay, w, h, error);
		RemasterAoSettings low = on;
		low.quality = REMASTER_AO_LOW;
		ok = ok && ext->SetAoSettings(&low) && DrawAoScene(m_dev, ext, 30.0f, false, a5, lowStep, w, h, error);
		// chunk 3: the ambient model (only the ambient share of the light: the sun 45 degrees up adds D sin 45 on the ground), then with
		// multi-bounce and the edge fade
		RemasterAoSettings amb = on;
		amb.model = REMASTER_AO_AMBIENT;
		ok = ok && ext->SetAoSettings(&amb) && DrawAoScene(m_dev, ext, 30.0f, false, a6, ambStep, w, h, error);
		amb.flags = REMASTER_AO_FLAG_MULTI_BOUNCE;
		amb.edgeFade = 0.02f;
		ok = ok && ext->SetAoSettings(&amb) && DrawAoScene(m_dev, ext, 30.0f, false, a7, bounceStep, w, h, error)
			&& DrawAoScene(m_dev, ext, 0.0f, false, a8, ambFlat, w, h, error);
	}
	else if (ok)
	{
		ok = false;
		error = "SetAoSettings refused valid settings";
	}
	ext->SetAoSettings(&offSettings);
	if (!ok)
	{
		m_report.Fail("ext.ao.off", error);
		return;
	}
	// Off: nothing armed; the picture is the plain one
	const int offGround = RedAt(offFlat, w, h, 0.5f, 0.0f);
	const bool offOk = !aOff && offGround == 200;
	snprintf(buf, sizeof(buf), "%s (armed %d; ground %d, expected 200)", offOk ? "pass" : "FAIL", (int)aOff, offGround);
	if (offOk)
		m_report.Line("ext.ao.off", buf);
	else
		m_report.Fail("ext.ao.off", buf);
	// Flat ground alone: the multiplier is exactly 1 everywhere
	const int flatChanged = ChangedPixels(offFlat, onFlat);
	snprintf(buf, sizeof(buf), "%s (armed %d; %d px changed, 0 expected)", a1 && flatChanged == 0 ? "pass" : "FAIL", (int)a1, flatChanged);
	if (a1 && flatChanged == 0)
		m_report.Line("ext.ao.flat", buf);
	else
		m_report.Fail("ext.ao.flat", buf);
	// A platform 30 units up: the ground next to its edge darkens, less further out, none beyond the radius; its flat top unchanged
	const int nearV = RedAt(onStep, w, h, 0.115f, 0.0f), midV = RedAt(onStep, w, h, 0.16f, 0.0f), farV = RedAt(onStep, w, h, 0.5f, 0.0f);
	const int top = RedAt(onStep, w, h, 0.0f, 0.0f), lowNear = RedAt(lowStep, w, h, 0.115f, 0.0f), lowFar = RedAt(lowStep, w, h, 0.5f, 0.0f);
	const bool contactOk = a2 && a5 && nearV <= 196 && nearV <= midV && midV <= 200 && farV == 200 && top == 64 && lowNear <= 196 && lowFar == 200;
	snprintf(buf, sizeof(buf), "%s (armed %d; ground 15 units from the edge %d (<= 196), 60 units %d (between), 400 units %d (200); the top %d (64); "
		"low: 15 units %d (<= 196), 400 units %d (200))", contactOk ? "pass" : "FAIL", (int)a2, nearV, midV, farV, top, lowNear, lowFar);
	if (contactOk)
		m_report.Line("ext.ao.contact", buf);
	else
		m_report.Fail("ext.ao.contact", buf);
	// A platform 300 units up (far beyond the radius): nothing changes, no dark halo around its outline
	const int haloChanged = ChangedPixels(offHalo, onHalo);
	snprintf(buf, sizeof(buf), "%s (armed %d; %d px changed, 0 expected)", a3 && haloChanged == 0 ? "pass" : "FAIL", (int)a3, haloChanged);
	if (a3 && haloChanged == 0)
		m_report.Line("ext.ao.halo", buf);
	else
		m_report.Fail("ext.ao.halo", buf);
	// A depth-less overlay over the darkened ground keeps its colour
	const int fillOff = RedAt(offOverlay, w, h, 0.115f, 0.0f), fillOn = RedAt(onOverlay, w, h, 0.115f, 0.0f);
	const int stepOn = RedAt(onStep, w, h, 0.115f, 0.0f);
	// chunk 4: a fully transparent alpha-blended overlay keeps the occlusion under it (the keep mask follows its alpha)
	const int alphaFill = RedAt(onAlphaOverlay, w, h, 0.115f, 0.0f);
	const bool overlayOk = a4 && a4b && fillOff == 128 && fillOn == 128 && stepOn <= 196 && alphaFill == stepOn;
	snprintf(buf, sizeof(buf), "%s (armed %d; the overlay %d with the occlusion, %d without (128); the ground under it without the overlay %d (<= 196); "
		"under a transparent alpha-blended overlay %d (= %d))",
		overlayOk ? "pass" : "FAIL", (int)a4, fillOn, fillOff, stepOn, alphaFill, stepOn);
	if (overlayOk)
		m_report.Line("ext.ao.overlay", buf);
	else
		m_report.Fail("ext.ao.overlay", buf);
	// chunk 3: the ambient model darkens the same contact less than the multiply (the sun's share is kept), multi-bounce lifts it a
	// little more on the bright ground (never darker), and flat ground stays exactly unchanged with both and the edge fade
	const int ambNear = RedAt(ambStep, w, h, 0.115f, 0.0f), ambFar = RedAt(ambStep, w, h, 0.5f, 0.0f);
	const int bounceNear = RedAt(bounceStep, w, h, 0.115f, 0.0f), bounceTop = RedAt(bounceStep, w, h, 0.0f, 0.0f);
	const int ambFlatChanged = ChangedPixels(offFlat, ambFlat);
	const bool modelOk = a6 && a7 && a8 && ambNear > nearV && ambNear < 200 && ambFar == 200 && bounceNear >= ambNear && bounceNear < 200 && bounceTop == 64
		&& ambFlatChanged == 0;
	snprintf(buf, sizeof(buf), "%s (armed %d %d %d; 15 units from the edge: multiply %d, ambient %d (between it and 200), ambient + multi-bounce %d "
		"(>= ambient, < 200); 400 units %d (200); the top %d (64); flat ground %d px changed (0))", modelOk ? "pass" : "FAIL", (int)a6, (int)a7, (int)a8,
		nearV, ambNear, bounceNear, ambFar, bounceTop, ambFlatChanged);
	if (modelOk)
		m_report.Line("ext.ao.model", buf);
	else
		m_report.Fail("ext.ao.model", buf);
	// ext.ao.scaled: inside the scaled world (render scale 1.5 and 2) the occlusion reaches the whole view, not only its top-left
	// 1/scale: the ground on the platform's right and bottom side (NDC 0.115 = 0.56 of the screen, past the half of scale 2) darkens
	// as on the left and top side, and as at scale 1
	{
		const RemasterWorldSettings worldOff = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f,
			REMASTER_WORLD_RESOLVE_AUTO };
		const float at[4][2] = { { 0.115f, 0.0f }, { 0.0f, -0.115f }, { -0.115f, 0.0f }, { 0.0f, 0.115f } };	// right, bottom, left, top
		const float scales[2] = { 1.5f, 2.0f };
		bool pass = true;
		std::string detail;
		for (int k = 0; k < 2; ++k)
		{
			RemasterWorldSettings ws = worldOff;
			ws.renderScale = scales[k];
			ws.lodBias = -(float)(log((double)scales[k]) / log(2.0));
			std::vector<DWORD> img;
			UINT sw = 0, sh = 0;
			BOOL armed = FALSE;
			error.clear();
			const bool drawn = ext->SetWorldSettings(&ws) && ext->SetAoSettings(&on) && DrawAoScene(m_dev, ext, 30.0f, false, armed, img, sw, sh, error);
			ext->SetAoSettings(&offSettings);
			ext->SetWorldSettings(&worldOff);
			int v[4] = { -1, -1, -1, -1 };
			bool good = drawn && armed && sw == w && sh == h;
			for (int i = 0; good && i < 4; ++i)
				v[i] = RedAt(img, sw, sh, at[i][0], at[i][1]);
			for (int i = 0; i < 4; ++i)
				good = good && v[i] >= 0 && v[i] <= 196 && abs(v[i] - RedAt(onStep, w, h, at[i][0], at[i][1])) <= 20;
			snprintf(buf, sizeof(buf), "%sscale %.1f: armed %d, right %d, bottom %d, left %d, top %d%s%s", k ? "; " : "", scales[k], (int)armed, v[0], v[1],
				v[2], v[3], drawn ? "" : ", not drawn ", error.c_str());
			detail += buf;
			pass = pass && good;
		}
		snprintf(buf, sizeof(buf), "%s (%s; each <= 196 and within 20 of scale 1's %d %d %d %d)", pass ? "pass" : "FAIL", detail.c_str(),
			RedAt(onStep, w, h, at[0][0], at[0][1]), RedAt(onStep, w, h, at[1][0], at[1][1]), RedAt(onStep, w, h, at[2][0], at[2][1]),
			RedAt(onStep, w, h, at[3][0], at[3][1]));
		if (pass)
			m_report.Line("ext.ao.scaled", buf);
		else
			m_report.Fail("ext.ao.scaled", buf);
	}
}

static std::map<std::string, std::vector<DWORD>>& ShaderFiles()
{
	static std::map<std::string, std::vector<DWORD>> files;
	return files;
}

const std::vector<DWORD>* SelfTestShaderFile(const std::string& name)
{
	auto it = ShaderFiles().find(name);
	return it == ShaderFiles().end() ? nullptr : &it->second;
}

// fog track (version 23): the soft scene's ground (grey 0x40, view depth 1000 / (1 + 0.1 x_ndc)) with a red haze (1, 0, 0) looking at
// the world origin (view depth 1000): the screen's middle (distance 1000) is inside the clear area and keeps its grey; x -0.9
// (distance about 1480, beyond fullScale 1.4 x 1000) gets the distance haze's most, 0.5: red 64 x 0.5 + 255 x 0.5 = 160. Without a
// frame nothing changes. Bad frames and a frame outside WORLD are refused.
// small visuals track: the settings call takes only whole, in-range settings, and ends switched off again (all zero), so the
// lines after it are the classic ones.
void SelfTest::TestSmallVis(IRemasterD3D11Ext* ext)
{
	char buf[512];
	RemasterSmallVisSettings good = {};
	good.size = sizeof(good);
	good.skyAmbient = 1;
	good.alphaToCoverage = 1;
	for (int i = 0; i < 3; ++i)
	{
		good.skyScale[i] = 1.2f;
		good.groundScale[i] = 0.8f;
	}
	int accepted = 0;
	RemasterSmallVisSettings bad = good;
	bad.size = sizeof(bad) - 4;
	accepted += ext->SetSmallVisSettings(&bad) ? 1 : 0;
	bad = good;
	bad.skyAmbient = 2;
	accepted += ext->SetSmallVisSettings(&bad) ? 1 : 0;
	bad = good;
	bad.alphaToCoverage = 7;
	accepted += ext->SetSmallVisSettings(&bad) ? 1 : 0;
	bad = good;
	bad.skyScale[1] = sqrtf(-1.0f);
	accepted += ext->SetSmallVisSettings(&bad) ? 1 : 0;
	bad = good;
	bad.groundScale[2] = 4.5f;
	accepted += ext->SetSmallVisSettings(&bad) ? 1 : 0;
	bad = good;
	bad.reserved[1] = 1;
	accepted += ext->SetSmallVisSettings(&bad) ? 1 : 0;
	const BOOL nullSettings = ext->SetSmallVisSettings(nullptr);
	const BOOL goodTaken = ext->SetSmallVisSettings(&good);
	RemasterSmallVisSettings off = {};
	off.size = sizeof(off);
	const BOOL offTaken = ext->SetSmallVisSettings(&off);
	snprintf(buf, sizeof(buf), "%d of 6 bad settings accepted, null %s, good settings %s, all-off settings %s", accepted, nullSettings ? "accepted" : "refused",
		goodTaken ? "accepted" : "refused", offTaken ? "accepted" : "refused");
	if (accepted || nullSettings || !goodTaken || !offTaken)
		m_report.Fail("ext.smallvis.settings", buf);
	else
		m_report.Line("ext.smallvis.settings", buf);

	// team colour glow maps (SetCompanionTeamGlow): a same-size A8R8G8B8 map links and unlinks; null, the same texture and
	// another size are refused
	IDirect3DTexture8 *tex = nullptr, *glow = nullptr, *smallTex = nullptr;
	const bool made = SUCCEEDED(m_dev->CreateTexture(16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex))
		&& SUCCEEDED(m_dev->CreateTexture(16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &glow))
		&& SUCCEEDED(m_dev->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &smallTex));
	if (!made)
		m_report.Fail("ext.smallvis.glow", "the test textures could not be made");
	else
	{
		const int badTaken = (ext->SetCompanionTeamGlow(nullptr, glow) ? 1 : 0) + (ext->SetCompanionTeamGlow(tex, tex) ? 1 : 0)
			+ (ext->SetCompanionTeamGlow(tex, smallTex) ? 1 : 0);
		const BOOL linked = ext->SetCompanionTeamGlow(tex, glow);
		const BOOL unlinked = ext->SetCompanionTeamGlow(tex, nullptr);
		snprintf(buf, sizeof(buf), "%d of 3 bad links accepted, link %s, unlink %s", badTaken, linked ? "accepted" : "refused", unlinked ? "accepted" : "refused");
		if (badTaken || !linked || !unlinked)
			m_report.Fail("ext.smallvis.glow", buf);
		else
			m_report.Line("ext.smallvis.glow", buf);
	}
	if (smallTex)
		smallTex->Release();
	if (glow)
		glow->Release();
	if (tex)
		tex->Release();
}

void SelfTest::TestFog(IRemasterD3D11Ext* ext)
{
	char buf[1024];
	RemasterFogFrame good = {};
	good.size = sizeof(good);
	good.color[0] = 1.0f;
	good.clearScale = 1.05f;
	good.fullScale = 1.4f;
	good.distanceMax = 0.5f;
	good.heightMax = 0.0f;
	good.heightRange = 50.0f;
	good.skyAmount = 0.5f;
	{
		int accepted = 0;
		RemasterFogFrame bad = good;
		bad.size = sizeof(bad) - 4;
		accepted += ext->SetFogFrame(&bad) ? 1 : 0;
		bad = good;
		bad.fullScale = bad.clearScale;
		accepted += ext->SetFogFrame(&bad) ? 1 : 0;
		bad = good;
		bad.distanceMax = 0.95f;
		accepted += ext->SetFogFrame(&bad) ? 1 : 0;
		bad = good;
		bad.color[1] = sqrtf(-1.0f);
		accepted += ext->SetFogFrame(&bad) ? 1 : 0;
		bad = good;
		bad.reserved[2] = 1;
		accepted += ext->SetFogFrame(&bad) ? 1 : 0;
		bad = good;
		bad.heightRange = 0.0f;
		accepted += ext->SetFogFrame(&bad) ? 1 : 0;
		const BOOL outside = ext->SetFogFrame(&good);	// outside any pass
		const BOOL nullFrame = ext->SetFogFrame(nullptr);
		snprintf(buf, sizeof(buf), "%d of 6 bad frames accepted, a frame outside World %s, a null frame %s", accepted, outside ? "accepted" : "refused",
			nullFrame ? "accepted" : "refused");
		if (accepted || outside || nullFrame)
			m_report.Fail("ext.fog.frame", buf);
		else
			m_report.Line("ext.fog.frame", buf);
	}
	const float probes[2] = { -0.9f, 0.0f };
	int off[2] = {}, on[2] = {};
	std::string error;
	SoftSceneOptions plain;
	plain.color = 0x00000000;	// the particle adds nothing (ONE / ONE with black)
	SoftSceneOptions fogged = plain;
	fogged.fog = &good;
	if (!DrawSoftScene(m_dev, ext, plain, probes, 2, off, nullptr, error) || !DrawSoftScene(m_dev, ext, fogged, probes, 2, on, nullptr, error))
	{
		m_report.Fail("ext.fog.draw", error.c_str());
		return;
	}
	snprintf(buf, sizeof(buf), "frame %s; red without the haze %d (far) / %d (middle), with it %d (far, want 160 +-8) / %d (middle, want %d +-3)",
		fogged.fogArmed ? "armed" : "refused", off[0], off[1], on[0], on[1], off[1]);
	const bool ok = fogged.fogArmed && off[0] >= 56 && off[0] <= 72 && on[0] >= 152 && on[0] <= 168 && on[1] >= off[1] - 3 && on[1] <= off[1] + 3;
	if (ok)
		m_report.Line("ext.fog.draw", buf);
	else
		m_report.Fail("ext.fog.draw", buf);
}


} // namespace d3d8on11

void D3D8on11_SelfTestShaderFile(const char* name, const void* data, unsigned bytes)
{
	if (!name || !data || bytes < 4)
		return;
	std::vector<DWORD>& tokens = d3d8on11::ShaderFiles()[name];
	tokens.assign(bytes / 4, 0);
	memcpy(tokens.data(), data, (bytes / 4) * 4);
}

int D3D8on11_SelfTest(IDirect3DDevice8* device, const char* reportFile, const char* referenceFile)
{
	if (!device || !reportFile)
		return 2;
	d3d8on11::SelfTest test(device, referenceFile);
	return test.Run(reportFile);
}
