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

// D3D8on11 native renderer: render targets (milestone M9, docs\DX11_DESIGN.md).
//
// - Render-target textures (D3DUSAGE_RENDERTARGET), stand-alone render targets (CreateRenderTarget, also MSAA and
//   lockable), depth textures (D3DUSAGE_DEPTHSTENCIL, gap G2) and depth surfaces (CreateDepthStencilSurface) keep their
//   contents on the GPU only, like D3D8's DEFAULT pool. Each D3D8 surface gets its D3D11 views on first use.
// - SetRenderTarget / GetRenderTarget / GetDepthStencilSurface with D3D8's rules, measured with the self-test on this
//   PC's D3D8 runtime (RunM9 in d3d8on11_selftest_draw.cpp): a null render target keeps the current one; the depth
//   surface must not be smaller than the target; the viewport becomes the whole target.
// - D3D11 binds a depth buffer only with a target of the same size and sample count. D3D8 also accepts a larger depth
//   surface (it uses its top-left part); then a substitute depth buffer of the target's size is bound (its contents are
//   separate from the D3D8 surface's; the game clears depth in every pass that does this, see section 0.12).
// - Clear on any target; CopyRects between any two surfaces of one format (CPU to CPU, GPU to CPU with an MSAA
//   resolve, CPU to GPU, GPU to GPU with CopySubresourceRegion or a point-exact draw); UpdateTexture into
//   render-target textures; LockRect of lockable render targets; GetFrontBuffer.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "blit_vs.h"
#include "blit_ps.h"

#include <d3d11_1.h>
#include <stdio.h>
#include <string.h>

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

static DXGI_FORMAT ViewFormat(DXGI_FORMAT f)
{
	switch (f)
	{
	case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
	case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
	case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
	default: return f;
	}
}

static int CopyFamily(DXGI_FORMAT f)
{
	switch (f)
	{
	case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return 1;
	case DXGI_FORMAT_B8G8R8X8_TYPELESS: case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: return 2;
	default: return 100 + (int)f;
	}
}

// ---------------------------------------------------------------------------------------------------
// Surface8: GPU views

bool Surface8::IsDepth() const
{
	FormatInfo info;
	return GetFormatInfo(m_desc.Format, info) && info.depth;
}

ID3D11Texture2D* Surface8::GpuTexture2D()
{
	if (m_owner)
		return m_owner->Texture();
	CheckGeneration();
	return m_texture;
}

// Device loss (NativeDevice8::RecreateDevice): a stand-alone render target or depth surface still alive makes its D3D11
// texture again, empty, as D3D8's DEFAULT pool loses its contents. Levels of textures are handled by their GpuTexture.
void Surface8::CheckGeneration()
{
	if (m_external || m_owner || m_gpuGeneration == m_device->Generation())
		return;
	m_gpuGeneration = m_device->Generation();
	if (m_texture)
	{
		ReleaseGpu();
		CreateStandalone(m_samples, m_lockable);
	}
}

ID3D11RenderTargetView* Surface8::RTV()
{
	if (m_owner)
		m_owner->Texture();	// device loss: makes the texture again and drops this level's stale views
	else
		CheckGeneration();
	if (m_rtv || m_external)
		return m_rtv;
	if (!(m_desc.Usage & D3DUSAGE_RENDERTARGET) || IsDepth())
		return nullptr;
	ID3D11Texture2D* tex = GpuTexture2D();
	if (!tex)
		return nullptr;
	D3D11_RENDER_TARGET_VIEW_DESC d = {};
	if (m_owner)
	{
		d.Format = m_owner->Gpu().dxgi;
		const UINT levels = m_owner->Levels() ? m_owner->Levels() : 1;
		const UINT level = m_subresource % levels, face = m_subresource / levels;
		if (m_owner->Faces() > 1)
		{
			d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
			d.Texture2DArray.MipSlice = level;
			d.Texture2DArray.FirstArraySlice = face;
			d.Texture2DArray.ArraySize = 1;
		}
		else
		{
			d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
			d.Texture2D.MipSlice = level;
		}
	}
	else
	{
		D3D11_TEXTURE2D_DESC td;
		tex->GetDesc(&td);
		d.Format = ViewFormat(td.Format);
		d.ViewDimension = m_samples > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
	}
	if (FAILED(m_device->D3D11Device()->CreateRenderTargetView(tex, &d, &m_rtv)))
	{
		char key[64];
		snprintf(key, sizeof(key), "rtv.%s", FormatName(m_desc.Format));
		LogOnce(key, "CreateRenderTargetView for a %ux%u %s render target failed; draws into it are skipped", m_desc.Width, m_desc.Height, FormatName(m_desc.Format));
		m_rtv = nullptr;
	}
	return m_rtv;
}

ID3D11DepthStencilView* Surface8::DSV()
{
	if (m_owner)
		m_owner->Texture();	// device loss, see RTV
	else
		CheckGeneration();
	if (m_dsv || m_external)
		return m_dsv;
	DXGI_FORMAT typeless, dsv, srv;
	if (!DepthFormats(m_desc.Format, typeless, dsv, srv))
		return nullptr;
	ID3D11Texture2D* tex = GpuTexture2D();
	if (!tex)
		return nullptr;
	D3D11_DEPTH_STENCIL_VIEW_DESC d = {};
	d.Format = dsv;
	if (m_owner)
	{
		const UINT levels = m_owner->Levels() ? m_owner->Levels() : 1;
		d.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
		d.Texture2D.MipSlice = m_subresource % levels;
	}
	else
	{
		d.ViewDimension = m_samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
	}
	if (FAILED(m_device->D3D11Device()->CreateDepthStencilView(tex, &d, &m_dsv)))
	{
		LogOnce("dsv.create", "CreateDepthStencilView for a %ux%u %s surface failed; it is bound as no depth", m_desc.Width, m_desc.Height, FormatName(m_desc.Format));
		m_dsv = nullptr;
	}
	return m_dsv;
}

void Surface8::SetExternal(ID3D11Texture2D* texture, ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, UINT samples)
{
	m_external = true;
	m_texture = texture;
	m_rtv = rtv;
	m_dsv = dsv;
	m_samples = samples ? samples : 1;
}

void Surface8::ReleaseGpu()
{
	if (m_external)
	{
		m_texture = nullptr;
		m_rtv = nullptr;
		m_dsv = nullptr;
		return;
	}
	SafeRelease(m_rtv);
	SafeRelease(m_dsv);
	if (!m_owner)
		SafeRelease(m_texture);
}

bool Surface8::CreateStandalone(UINT samples, bool lockable)
{
	ID3D11Device* device = m_device->D3D11Device();
	m_gpuGeneration = m_device->Generation();
	m_lockable = lockable;
	m_samples = samples > 1 ? samples : 1;
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = m_desc.Width;
	td.Height = m_desc.Height;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	DXGI_FORMAT typeless, dsv, srv;
	if (DepthFormats(m_desc.Format, typeless, dsv, srv))
	{
		td.Format = typeless;
		td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	}
	else
	{
		const GpuFormat g = ChooseGpuFormat(m_desc.Format, m_device->FormatCaps(), m_desc.Width, m_desc.Height);
		if (g.conv == GpuConv::None || g.bytesPerBlock)
			return false;
		// MSAA colour targets are typeless, so a read can resolve them gamma-correctly like the back buffer (M4).
		td.Format = (m_samples > 1 && g.dxgi == DXGI_FORMAT_B8G8R8A8_UNORM) ? DXGI_FORMAT_B8G8R8A8_TYPELESS : g.dxgi;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	}
	UINT quality = 0;
	if (m_samples > 1 && (FAILED(device->CheckMultisampleQualityLevels(ViewFormat(td.Format) == DXGI_FORMAT_B8G8R8A8_UNORM ? DXGI_FORMAT_B8G8R8A8_UNORM : td.Format,
		m_samples, &quality)) || quality == 0))
	{
		LogOnce("standalone.msaa", "%u samples are not supported for a %s surface; it is single-sampled", m_samples, FormatName(m_desc.Format));
		m_samples = 1;
	}
	td.SampleDesc.Count = m_samples;
	td.SampleDesc.Quality = MsaaQuality(device, m_samples);
	if (FAILED(device->CreateTexture2D(&td, nullptr, &m_texture)))
	{
		Log("D3D8on11: CreateTexture2D for a %ux%u %s surface (%u samples) failed", m_desc.Width, m_desc.Height, FormatName(m_desc.Format), m_samples);
		m_texture = nullptr;
		return false;
	}
	if (td.BindFlags & D3D11_BIND_DEPTH_STENCIL)
	{
		// Like a fresh D3D8 depth surface, start at the far plane
		if (ID3D11DepthStencilView* view = DSV())
			m_device->Context()->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
	}
	return true;
}

// ---------------------------------------------------------------------------------------------------
// Creation

HRESULT NativeDevice8::CreateRenderTarget(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, BOOL Lockable, IDirect3DSurface8** ppSurface)
{
	TraceCall(M_Dev_CreateRenderTarget);
	TraceResource("RenderTargetSurface", Format, (DWORD)MultiSample, D3DPOOL_DEFAULT, Width, Height, 1);
	FormatInfo info;
	if (!ppSurface || Width == 0 || Height == 0 || !GetFormatInfo(Format, info) || info.depth || info.bytesPerBlock)
		return D3DERR_INVALIDCALL;
	// D3D8 has no lockable multisampled surfaces
	if (Lockable && MultiSample >= D3DMULTISAMPLE_2_SAMPLES)
		return D3DERR_INVALIDCALL;
	Surface8* s = new Surface8(this, nullptr, Width, Height, Format, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT, MultiSample, false);
	if (!s->CreateStandalone((UINT)MultiSample, Lockable != FALSE))
	{
		s->Release();
		*ppSurface = nullptr;
		return D3DERR_NOTAVAILABLE;
	}
	*ppSurface = s;
	return D3D_OK;
}

HRESULT NativeDevice8::CreateDepthStencilSurface(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, IDirect3DSurface8** ppSurface)
{
	TraceCall(M_Dev_CreateDepthStencilSurface);
	TraceResource("DepthStencilSurface", Format, (DWORD)MultiSample, D3DPOOL_DEFAULT, Width, Height, 1);
	FormatInfo info;
	if (!ppSurface || Width == 0 || Height == 0 || !GetFormatInfo(Format, info) || !info.depth)
		return D3DERR_INVALIDCALL;
	Surface8* s = new Surface8(this, nullptr, Width, Height, Format, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT, MultiSample, false);
	if (!s->CreateStandalone((UINT)MultiSample, false))
	{
		s->Release();
		*ppSurface = nullptr;
		return D3DERR_NOTAVAILABLE;
	}
	*ppSurface = s;
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// Targets

ID3D11DepthStencilView* NativeDevice8::SubstituteDepth(Surface8* depth, UINT width, UINT height, UINT samples)
{
	DXGI_FORMAT typeless, dsvFormat, srv;
	if (!DepthFormats(depth->Desc().Format, typeless, dsvFormat, srv))
	{
		typeless = DXGI_FORMAT_R24G8_TYPELESS;
		dsvFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
	}
	for (const SubstituteDepthBuffer& s : m_substitutes)
		if (s.width == width && s.height == height && s.samples == samples && s.typeless == typeless)
			return s.dsv;
	SubstituteDepthBuffer s = { width, height, samples, typeless, dsvFormat, nullptr, nullptr };
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = width;
	td.Height = height;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = typeless;
	td.SampleDesc.Count = samples;
	td.SampleDesc.Quality = MsaaQuality(m_device, samples);
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
	dd.Format = dsvFormat;
	dd.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
	if (FAILED(m_device->CreateTexture2D(&td, nullptr, &s.texture)) || FAILED(m_device->CreateDepthStencilView(s.texture, &dd, &s.dsv)))
	{
		SafeRelease(s.texture);
		LogOnce("depth.substitute.failed", "creating a %ux%u substitute depth buffer failed; the target is drawn without depth", width, height);
		return nullptr;
	}
	m_context->ClearDepthStencilView(s.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
	m_substitutes.push_back(s);
	char buf[160];
	snprintf(buf, sizeof(buf), "%ux%u %u samples for a %ux%u %u-sample %s surface", width, height, samples, depth->Desc().Width, depth->Desc().Height,
		depth->Samples(), FormatName(depth->Desc().Format));
	Log("D3D8on11: substitute depth buffer %s", buf);
	TraceNote("targets", "substitute", buf);
	return s.dsv;
}

void NativeDevice8::BindTargets()
{
	MsaaRunClose();	// G64 chunk 3
	if (m_phEnabled && m_context)
		PixelHistoryEvent(m_worldActive ? "BindTargets (World open)" : "BindTargets");	// testing aid -d3d11PixelHistory
	Surface8* rt = m_renderTarget;
	Surface8* ds = m_depthStencil;
	// W4 (G59): inside the scaled world a render-target texture of the back buffer's size is drawn into its twin of the scaled
	// world's size; drawn into at its own size, it gets the twin's picture first (d3d8on11_world.cpp)
	GpuTexture* twinOf = ScaleTwinCandidate(rt);
	if (twinOf && !ScaleTwinBind(twinOf, rt))
		twinOf = nullptr;
	if (!twinOf && rt && rt->Owner() && rt->Owner()->Twin().current)
		ScaleTwinRetire(rt);
	m_targetRTV = twinOf ? twinOf->Twin().rtv : rt ? rt->RTV() : nullptr;
	m_targetResource = twinOf ? twinOf->Twin().texture : rt ? rt->GpuTexture2D() : nullptr;
	bool scaled = twinOf != nullptr;
	if (rt == m_backBuffer && m_worldActive && m_worldRTV)
	{
		// W3: inside WORLD the back buffer is the world target (d3d8on11_world.cpp)
		m_targetRTV = m_worldRTV;
		m_targetResource = m_worldColor;
		scaled = m_worldScaled;	// W4: the scaled world (its own depth buffer; viewports, Clear rectangles and the LOD bias scaled)
	}
	m_targetScaled = scaled;
	m_targetWidth = rt ? rt->Desc().Width : 0;	// the D3D8 sizes (Clear clips to them; W4 scales the result)
	m_targetHeight = rt ? rt->Desc().Height : 0;
	m_targetNoAlpha = rt == m_backBuffer && m_pp.BackBufferFormat == D3DFMT_X8R8G8B8;
	// small visuals track: is the colour target multisampled? (inside WORLD the back buffer is the world target, m_sampleCount samples)
	m_targetMsaa = rt != nullptr && !twinOf && ((rt == m_backBuffer && m_worldActive && m_worldRTV) ? m_sampleCount > 1 : rt->Samples() > 1);
	m_targetDSV = nullptr;
	m_targetDepthResource = nullptr;
	if (ds && rt && scaled)
	{
		// W4: the automatic depth surface is the scaled world's depth buffer; any other depth surface gets a substitute of
		// the scaled size (D3D11 binds only targets of one size)
		if (ds == m_autoDepth && m_worldDSV && rt->Samples() == m_sampleCount)	// a twin has one sample
		{
			m_targetDSV = m_worldDSV;
			m_targetDepthResource = m_worldDepth;
		}
		else
		{
			m_targetDSV = SubstituteDepth(ds, m_worldScaledWidth, m_worldScaledHeight, rt->Samples());
			++m_depthSubstitutions;
		}
	}
	else if (ds && rt)
	{
		const UINT samples = rt->Samples();
		if (ds->Desc().Width == m_targetWidth && ds->Desc().Height == m_targetHeight && ds->Samples() == samples)
		{
			m_targetDSV = ds->DSV();
			m_targetDepthResource = ds->GpuTexture2D();
		}
		else
		{
			m_targetDSV = SubstituteDepth(ds, m_targetWidth, m_targetHeight, samples);
			++m_depthSubstitutions;
		}
	}
	// A texture that becomes the target may still be bound to a stage: unbind all of them first (D3D11 would do it with
	// a debug-layer warning), and let the draw path rebind what it needs.
	if (m_context)
	{
		ID3D11ShaderResourceView* nulls[16] = {};
		m_context->PSSetShaderResources(0, 16, nulls);
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	}
	InvalidateBoundState();
	TouchAllState();	// M10b: the target decides alpha writes, the depth state and which texture counts as missing
}

void NativeDevice8::ReleaseTargets()
{
	for (SubstituteDepthBuffer& s : m_substitutes)
	{
		if (m_targetDSV == s.dsv)
			m_targetDSV = nullptr;
		SafeRelease(s.dsv);
		SafeRelease(s.texture);
	}
	m_substitutes.clear();
	SafeRelease(m_resolveScratch);
	SafeRelease(m_blitVS);
	SafeRelease(m_blitPS);
	SafeRelease(m_blitConstants);
	SafeRelease(m_frontCopy);
}

HRESULT NativeDevice8::SetRenderTarget(IDirect3DSurface8* pRenderTarget, IDirect3DSurface8* pNewZStencil)
{
	ProfileScope prof(m_profile, PROF_TARGETS);
	TraceCall(M_Dev_SetRenderTarget);
	// D3D8: a null render target keeps the current one; a null depth surface binds no depth.
	Surface8* rt = pRenderTarget ? static_cast<Surface8*>(pRenderTarget) : m_renderTarget;
	Surface8* ds = static_cast<Surface8*>(pNewZStencil);
	if (!rt)
		return D3DERR_INVALIDCALL;

	// Refused like D3D8 refuses them (each rule measured with the self-test, RunM9): a target that is not a render target,
	// a depth surface that is not one, a depth surface smaller than the target, different multisample types.
	const char* refusal = nullptr;
	if (!(rt->Desc().Usage & D3DUSAGE_RENDERTARGET) || rt->IsDepth())
		refusal = "the target is not a render target";
	else if (ds && (!ds->IsDepth() || !(ds->Desc().Usage & D3DUSAGE_DEPTHSTENCIL)))
		refusal = "the depth surface is not a depth-stencil surface";
	else if (ds && (ds->Desc().Width < rt->Desc().Width || ds->Desc().Height < rt->Desc().Height))
		refusal = "the depth surface is smaller than the target";
	else if (ds && ds->Desc().MultiSampleType != rt->Desc().MultiSampleType)
		refusal = "the depth surface and the target have different multisample types";
	if (refusal)
	{
		++m_targetFailures;
		char key[96];
		snprintf(key, sizeof(key), "SetRenderTarget.refused.%s", refusal);
		LogOnce(key, "SetRenderTarget is refused (%s), as D3D8 refuses it; the targets are unchanged", refusal);
		return D3DERR_INVALIDCALL;
	}

	auto deviceOwned = [&](Surface8* s) { return s == m_backBuffer || s == m_autoDepth; };
	if (rt != m_renderTarget)
	{
		++m_targetChanges;
		if (rt != m_backBuffer)
			LogOnce("targets.first", "first render target other than the back buffer (%ux%u %s) at present %llu", rt->Desc().Width, rt->Desc().Height, FormatName(rt->Desc().Format), m_presents);
		if (!deviceOwned(rt))
			rt->AddRef();
		if (m_renderTarget && !deviceOwned(m_renderTarget))
			m_renderTarget->Release();
		m_renderTarget = rt;
		NotePassTargetChange();	// W1
	}
	if (ds != m_depthStencil)
	{
		if (ds && !deviceOwned(ds))
			ds->AddRef();
		if (m_depthStencil && !deviceOwned(m_depthStencil))
			m_depthStencil->Release();
		m_depthStencil = ds;
	}
	// D3D8 sets the viewport to the whole render target (measured: rt_viewport_reset).
	m_viewport.X = 0;
	m_viewport.Y = 0;
	m_viewport.Width = rt->Desc().Width;
	m_viewport.Height = rt->Desc().Height;
	m_viewport.MinZ = 0.0f;
	m_viewport.MaxZ = 1.0f;
	BindTargets();
	return D3D_OK;
}

HRESULT NativeDevice8::GetRenderTarget(IDirect3DSurface8** ppRenderTarget)
{
	TraceCall(M_Dev_GetRenderTarget);
	if (!ppRenderTarget || !m_renderTarget)
		return D3DERR_INVALIDCALL;
	m_renderTarget->AddRef();
	*ppRenderTarget = m_renderTarget;
	return D3D_OK;
}

HRESULT NativeDevice8::GetDepthStencilSurface(IDirect3DSurface8** ppZStencilSurface)
{
	TraceCall(M_Dev_GetDepthStencilSurface);
	if (!ppZStencilSurface)
		return D3DERR_INVALIDCALL;
	*ppZStencilSurface = m_depthStencil;
	if (!m_depthStencil)
		return D3DERR_NOTFOUND;
	m_depthStencil->AddRef();
	return D3D_OK;
}

HRESULT NativeDevice8::Clear(DWORD Count, CONST D3DRECT* pRects, DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil)
{
	MsaaRunClose();	// G64 chunk 3
	ProfileScope prof(m_profile, PROF_TARGETS);
	TraceCall(M_Dev_Clear);
	if (m_lost)
		return D3D_OK;	// device loss: nothing is drawn until Reset (see TestCooperativeLevel)
	// D3D8 refuses a depth or stencil clear without a depth surface (and a stencil clear of a format without stencil),
	// and then clears nothing, not even the colour (measured: rt_clear_z_without_depth).
	if (Flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL))
	{
		const D3DFORMAT f = m_depthStencil ? m_depthStencil->Desc().Format : D3DFMT_UNKNOWN;
		const bool hasStencil = f == D3DFMT_D24S8 || f == D3DFMT_D15S1 || f == D3DFMT_D24X4S4;
		if (!m_depthStencil || ((Flags & D3DCLEAR_STENCIL) && !hasStencil))
		{
			LogOnce("Clear.nodepth", "Clear of depth or stencil without a depth surface (or stencil) fails, as in D3D8; nothing is cleared");
			return D3DERR_INVALIDCALL;
		}
	}
	// D3D8 clears the viewport (or the given rectangles inside it) of the current render target and depth surface.
	const LONG tw = (LONG)m_targetWidth, th = (LONG)m_targetHeight;
	D3D11_RECT vp = { (LONG)m_viewport.X, (LONG)m_viewport.Y, (LONG)(m_viewport.X + m_viewport.Width), (LONG)(m_viewport.Y + m_viewport.Height) };
	vp.right = vp.right < tw ? vp.right : tw;
	vp.bottom = vp.bottom < th ? vp.bottom : th;
	const bool fullViewport = vp.left <= 0 && vp.top <= 0 && vp.right >= tw && vp.bottom >= th;
	// W4: in the scaled world a rectangle covers the scaled pixels whose centres lie in it
	auto scaleRect = [&](D3D11_RECT& r)
	{
		if (m_targetScaled)
		{
			r.left = ScaledEdgeX(r.left);
			r.top = ScaledEdgeY(r.top);
			r.right = ScaledEdgeX(r.right);
			r.bottom = ScaledEdgeY(r.bottom);
		}
	};
	if (m_phEnabled)
	{
		char label[96];
		snprintf(label, sizeof(label), "Clear flags %lX colour %08lX rects %lu", (unsigned long)Flags, (unsigned long)Color, (unsigned long)Count);
		PixelHistoryEvent(label);	// testing aid -d3d11PixelHistory
	}
	if ((Flags & D3DCLEAR_TARGET) && m_targetRTV)
	{
		const float c[4] = { ((Color >> 16) & 0xFF) / 255.0f, ((Color >> 8) & 0xFF) / 255.0f, (Color & 0xFF) / 255.0f, ((Color >> 24) & 0xFF) / 255.0f };
		if (fullViewport && (Count == 0 || !pRects))
		{
			m_context->ClearRenderTargetView(m_targetRTV, c);
			if (m_renderTarget == m_backBuffer && m_targetRTV == m_sceneRTV)
				NoteBackBufferClear(true, c);	// W3
		}
		else
		{
			if (m_renderTarget == m_backBuffer && m_targetRTV == m_sceneRTV)
				NoteBackBufferClear(false, c);	// W3
			ID3D11DeviceContext1* ctx1 = nullptr;
			if (SUCCEEDED(m_context->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&ctx1)))
			{
				if (Count == 0 || !pRects)
				{
					D3D11_RECT r = vp;
					scaleRect(r);
					if (r.right > r.left && r.bottom > r.top)
						ctx1->ClearView(m_targetRTV, c, &r, 1);
				}
				else
				{
					std::vector<D3D11_RECT> rects;
					for (DWORD i = 0; i < Count; ++i)
					{
						D3D11_RECT r = { pRects[i].x1, pRects[i].y1, pRects[i].x2, pRects[i].y2 };
						r.left = r.left > vp.left ? r.left : vp.left;
						r.top = r.top > vp.top ? r.top : vp.top;
						r.right = r.right < vp.right ? r.right : vp.right;
						r.bottom = r.bottom < vp.bottom ? r.bottom : vp.bottom;
						scaleRect(r);
						if (r.right > r.left && r.bottom > r.top)
							rects.push_back(r);
					}
					if (!rects.empty())
						ctx1->ClearView(m_targetRTV, c, rects.data(), (UINT)rects.size());
				}
				ctx1->Release();
			}
		}
	}
	if ((Flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && m_targetDSV)
	{
		if (!fullViewport || (Count != 0 && pRects))
			Unimplemented(M_Dev_Clear);	// partial depth clears need a draw; clear all for now (logged, never seen, G18)
		UINT f = 0;
		if (Flags & D3DCLEAR_ZBUFFER)
			f |= D3D11_CLEAR_DEPTH;
		if (Flags & D3DCLEAR_STENCIL)
			f |= D3D11_CLEAR_STENCIL;
		m_context->ClearDepthStencilView(m_targetDSV, f, Z, (UINT8)Stencil);
		if (m_targetDSV == m_sceneDSV)
		{
			// W4: the values the scaled world's depth buffer starts with (a few stores per Clear of the depth buffer)
			if (Flags & D3DCLEAR_ZBUFFER)
				m_adClearZ = Z;
			if (Flags & D3DCLEAR_STENCIL)
				m_adClearStencil = Stencil;
			m_adClearSignature = BackBufferWriteSignature();
		}
	}
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// Reads, copies and writes of GPU surfaces

ID3D11Texture2D* NativeDevice8::SingleSampled(Surface8* s, UINT& subresource)
{
	subresource = 0;
	if (s == m_backBuffer)
	{
		// W3: inside WORLD with a world target, the back buffer gets the world's 8-bit picture first (the one conversion
		// blit every back-buffer read goes through: CopyRects, LockRect, the first GetFrontBuffer).
		if (m_worldActive)
		{
			// W3b: the 8-bit twin is read itself (resolved like the back buffer), never through a copy into the back buffer
			if (ID3D11Texture2D* twin = WorldTwinForRead())
			{
				if (m_sampleCount > 1)
				{
					m_context->ResolveSubresource(m_sceneResolved, 0, twin, 0, ResolveFormat());
					return m_sceneResolved;
				}
				return twin;
			}
			SyncBackBufferFromWorld();
		}
		if (m_sampleCount > 1)
		{
			ResolveScene();
			return m_sceneResolved;
		}
		return m_sceneColor;
	}
	ScaleTwinRead(s);	// W4 (G59): a texture whose twin holds a newer picture gets it first
	ID3D11Texture2D* tex = s->GpuTexture2D();
	if (!tex)
		return nullptr;
	if (s->Samples() <= 1)
	{
		subresource = s->GpuSubresource();
		return tex;
	}
	D3D11_TEXTURE2D_DESC td;
	tex->GetDesc(&td);
	if (m_resolveScratch)
	{
		D3D11_TEXTURE2D_DESC sd;
		m_resolveScratch->GetDesc(&sd);
		if (sd.Width != td.Width || sd.Height != td.Height || sd.Format != td.Format)
			SafeRelease(m_resolveScratch);
	}
	if (!m_resolveScratch)
	{
		D3D11_TEXTURE2D_DESC rd = td;
		rd.SampleDesc.Count = 1;
		rd.SampleDesc.Quality = 0;
		rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		if (FAILED(m_device->CreateTexture2D(&rd, nullptr, &m_resolveScratch)))
			return nullptr;
	}
	// The same gamma-correct resolve as the back buffer's (NVIDIA's D3D8 driver default, M4)
	m_context->ResolveSubresource(m_resolveScratch, 0, tex, 0, td.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ? ResolveFormat() : td.Format);
	return m_resolveScratch;
}

bool NativeDevice8::ReadSurface(Surface8* s, std::vector<unsigned char>& bytes, std::string& error)
{
	FormatInfo info;
	if (!GetFormatInfo(s->Desc().Format, info) || info.depth || info.bytesPerBlock)
	{
		error = "format cannot be read";
		return false;
	}
	if (s == m_backBuffer && info.bytesPerPixel != 4)
	{
		error = "a 16-bit back buffer cannot be read (the scene target is 32-bit)";
		return false;
	}
	UINT sub = 0;
	ID3D11Texture2D* tex = SingleSampled(s, sub);
	if (!tex)
	{
		error = "no GPU contents";
		return false;
	}
	++m_gpuReads;
	const bool ok = ReadStaging(tex, sub, s->Desc().Width * info.bytesPerPixel, s->Desc().Height, bytes, error);
	InvalidateBoundState();
	return ok;
}

bool NativeDevice8::BlitRect(ID3D11Texture2D* src, UINT srcSub, const RECT& rect, ID3D11RenderTargetView* dst, POINT point)
{
	if (!m_blitVS)
	{
		D3D11_BUFFER_DESC bd = {};
		bd.Usage = D3D11_USAGE_DYNAMIC;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		bd.ByteWidth = 16;
		if (FAILED(m_device->CreateVertexShader(g_blit_vs, sizeof(g_blit_vs), nullptr, &m_blitVS))
			|| FAILED(m_device->CreatePixelShader(g_blit_ps, sizeof(g_blit_ps), nullptr, &m_blitPS))
			|| FAILED(m_device->CreateBuffer(&bd, nullptr, &m_blitConstants)))
		{
			SafeRelease(m_blitVS);
			SafeRelease(m_blitPS);
			SafeRelease(m_blitConstants);
			LogOnce("blit.init", "creating the copy shaders failed; copies between different DXGI formats are dropped");
			return false;
		}
	}
	D3D11_TEXTURE2D_DESC td;
	src->GetDesc(&td);
	const UINT levels = td.MipLevels ? td.MipLevels : 1;
	D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
	sd.Format = ViewFormat(td.Format);
	sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
	sd.Texture2DArray.MostDetailedMip = srcSub % levels;
	sd.Texture2DArray.MipLevels = 1;
	sd.Texture2DArray.FirstArraySlice = srcSub / levels;
	sd.Texture2DArray.ArraySize = 1;
	ID3D11ShaderResourceView* srv = nullptr;
	if (FAILED(m_device->CreateShaderResourceView(src, &sd, &srv)))
	{
		LogOnce("blit.srv", "a shader view of a copy source could not be created; the copy is dropped");
		return false;
	}
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (SUCCEEDED(m_context->Map(m_blitConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		const int c[4] = { rect.left - point.x, rect.top - point.y, 0, 0 };
		memcpy(mapped.pData, c, sizeof(c));
		m_context->Unmap(m_blitConstants, 0);
	}
	ID3D11ShaderResourceView* nulls[16] = {};
	m_context->PSSetShaderResources(0, 16, nulls);	// the destination may be bound as a texture
	m_context->OMSetRenderTargets(1, &dst, nullptr);
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_blitVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_blitPS, nullptr, 0);
	m_context->PSSetShaderResources(0, 1, &srv);
	m_context->PSSetConstantBuffers(0, 1, &m_blitConstants);
	m_context->RSSetState(nullptr);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	const D3D11_VIEWPORT vp = { (float)point.x, (float)point.y, (float)(rect.right - rect.left), (float)(rect.bottom - rect.top), 0.0f, 1.0f };
	m_context->RSSetViewports(1, &vp);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 1, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	srv->Release();
	return true;
}

HRESULT NativeDevice8::CopyGpuRect(ID3D11Texture2D* src, UINT srcSub, const RECT& rect, Surface8* dst, POINT point)
{
	BeforeGpuResourceWrite();	// Phase 7 perf (P3)
	ID3D11Texture2D* dstTex = dst->GpuTexture2D();
	const UINT dstSub = dst->GpuSubresource();
	if (!dstTex)
		return D3DERR_INVALIDCALL;
	if (dst->Samples() > 1)
	{
		LogOnce("CopyRects.msaa.dst", "CopyRects into a multisampled surface is not implemented; the copy is dropped");
		return D3D_OK;
	}
	++m_gpuCopies;
	LogOnce("gpucopy.first", "first GPU-to-GPU copy (%ldx%ld into %s) at present %llu", rect.right - rect.left, rect.bottom - rect.top, FormatName(dst->Desc().Format), m_presents);
	// W3: a copy into the back buffer inside WORLD with a world target goes into the back buffer, then into the world target.
	const bool worldWrite = dst == m_backBuffer && m_worldActive;
	if (worldWrite)
		BeforeBackBufferWrite();
	const RECT written = { point.x, point.y, point.x + rect.right - rect.left, point.y + rect.bottom - rect.top };
	D3D11_TEXTURE2D_DESC sd, dd;
	src->GetDesc(&sd);
	dstTex->GetDesc(&dd);
	if (CopyFamily(sd.Format) == CopyFamily(dd.Format))
	{
		const D3D11_BOX box = { (UINT)rect.left, (UINT)rect.top, 0, (UINT)rect.right, (UINT)rect.bottom, 1 };
		m_context->CopySubresourceRegion(dstTex, dstSub, (UINT)point.x, (UINT)point.y, 0, src, srcSub, &box);
		if (worldWrite)
			AfterBackBufferWrite(written);
		return D3D_OK;
	}
	// The same D3D8 format in two DXGI formats (the X8R8G8B8 back buffer is B8G8R8A8, an X8R8G8B8 texture B8G8R8X8)
	ID3D11RenderTargetView* rtv = dst->RTV();
	if (!rtv || !BlitRect(src, srcSub, rect, rtv, point))
	{
		LogOnce("CopyRects.blit", "CopyRects between surfaces of different DXGI formats into a surface without a render-target view is dropped");
		return D3D_OK;
	}
	if (worldWrite)
		AfterBackBufferWrite(written);
	return D3D_OK;
}

HRESULT NativeDevice8::WriteGpuRect(const unsigned char* bits, UINT pitch, const RECT& rect, Surface8* dst, POINT point)
{
	BeforeGpuResourceWrite();	// Phase 7 perf (P3)
	ID3D11Texture2D* dstTex = dst->GpuTexture2D();
	if (!dstTex || !bits)
		return D3DERR_INVALIDCALL;
	if (dst->Samples() > 1)
	{
		LogOnce("write.msaa.dst", "a CPU write into a multisampled surface is not implemented; it is dropped");
		return D3D_OK;
	}
	const D3DSURFACE_DESC& d = dst->Desc();
	GpuFormat g;
	if (dst == m_backBuffer)
	{
		if (d.Format != D3DFMT_A8R8G8B8 && d.Format != D3DFMT_X8R8G8B8)
			return D3DERR_INVALIDCALL;
		g.dxgi = DXGI_FORMAT_B8G8R8A8_UNORM;
		g.conv = GpuConv::Copy;
		g.bytesPerPixel = 4;
	}
	else
	{
		g = dst->Owner() ? dst->Owner()->Gpu() : ChooseGpuFormat(d.Format, m_formatCaps, d.Width, d.Height);
	}
	if (g.conv == GpuConv::None || g.conv == GpuConv::Depth || g.bytesPerBlock)
		return D3DERR_INVALIDCALL;
	++m_gpuWrites;
	const D3D11_BOX box = { (UINT)point.x, (UINT)point.y, 0, (UINT)(point.x + rect.right - rect.left), (UINT)(point.y + rect.bottom - rect.top), 1 };
	// W3: a write into the back buffer inside WORLD with a world target goes into the back buffer, then into the world target.
	const bool worldWrite = dst == m_backBuffer && m_worldActive;
	const RECT written = { (LONG)box.left, (LONG)box.top, (LONG)box.right, (LONG)box.bottom };
	if (worldWrite)
		BeforeBackBufferWrite();
	if (g.conv == GpuConv::Copy)
	{
		FormatInfo info;
		GetFormatInfo(d.Format, info);
		m_context->UpdateSubresource(dstTex, dst->GpuSubresource(), &box, bits + rect.top * pitch + rect.left * info.bytesPerPixel, pitch, 0);
		if (worldWrite)
			AfterBackBufferWrite(written);
		return D3D_OK;
	}
	std::vector<unsigned char> converted;
	unsigned outPitch = 0;
	// ConvertRect reads the rectangle at its place in the source rows; the level size only bounds it
	if (!ConvertRect(d.Format, g, bits, pitch, (UINT)rect.right, (UINT)rect.bottom, rect, converted, outPitch))
		return D3DERR_INVALIDCALL;
	m_context->UpdateSubresource(dstTex, dst->GpuSubresource(), &box, converted.data(), outPitch, 0);
	if (worldWrite)
		AfterBackBufferWrite(written);
	return D3D_OK;
}

static bool RectFits(const D3DSURFACE_DESC& sd, const D3DSURFACE_DESC& dd, const RECT& r, POINT p)
{
	const LONG w = r.right - r.left, h = r.bottom - r.top;
	return w > 0 && h > 0 && r.left >= 0 && r.top >= 0 && (UINT)r.right <= sd.Width && (UINT)r.bottom <= sd.Height
		&& p.x >= 0 && p.y >= 0 && (UINT)(p.x + w) <= dd.Width && (UINT)(p.y + h) <= dd.Height;
}

/// CPU rows to a CPU surface (both in the same D3D8 format)
static HRESULT CopyBitsRect(const D3DSURFACE_DESC& sd, const unsigned char* srcBits, UINT srcPitch, const RECT& srcRect, Surface8* dst, POINT dstPoint)
{
	const D3DSURFACE_DESC& dd = dst->Desc();
	if (sd.Format != dd.Format || !srcBits || !dst->Bits() || !RectFits(sd, dd, srcRect, dstPoint))
		return D3DERR_INVALIDCALL;
	FormatInfo info;
	GetFormatInfo(sd.Format, info);
	const LONG w = srcRect.right - srcRect.left;
	const LONG h = srcRect.bottom - srcRect.top;
	if (info.bytesPerBlock)
	{
		const UINT rows = (h + 3) / 4;
		const UINT bytes = ((w + 3) / 4) * info.bytesPerBlock;
		for (UINT r = 0; r < rows; ++r)
			memcpy(dst->Bits() + (dstPoint.y / 4 + r) * dst->Pitch() + (dstPoint.x / 4) * info.bytesPerBlock,
				srcBits + (srcRect.top / 4 + r) * srcPitch + (srcRect.left / 4) * info.bytesPerBlock, bytes);
	}
	else
	{
		const UINT bytes = w * info.bytesPerPixel;
		for (LONG r = 0; r < h; ++r)
			memcpy(dst->Bits() + (dstPoint.y + r) * dst->Pitch() + dstPoint.x * info.bytesPerPixel,
				srcBits + (srcRect.top + r) * srcPitch + srcRect.left * info.bytesPerPixel, bytes);
	}
	// A texture level uploads the copied rectangle to its D3D11 copy.
	const RECT changed = { dstPoint.x, dstPoint.y, dstPoint.x + w, dstPoint.y + h };
	dst->Changed(&changed);
	return D3D_OK;
}

HRESULT NativeDevice8::CopyRectsImpl(Surface8* src, CONST RECT* rects, UINT count, Surface8* dst, CONST POINT* points)
{
	MsaaRunClose();	// G64 chunk 3: a read or write of the world target sees the run finished
	const D3DSURFACE_DESC& sd = src->Desc();
	const D3DSURFACE_DESC& dd = dst->Desc();
	if (sd.Format != dd.Format)
		return D3DERR_INVALIDCALL;
	if (src->IsDepth() || dst->IsDepth())
	{
		LogOnce("CopyRects.depth", "CopyRects with a depth surface fails, as in D3D8");
		return D3DERR_INVALIDCALL;
	}
	std::vector<RECT> rs;
	std::vector<POINT> ps;
	if (count == 0 || !rects)
	{
		rs.push_back(RECT{ 0, 0, (LONG)sd.Width, (LONG)sd.Height });
		ps.push_back(POINT{ 0, 0 });
	}
	else
	{
		for (UINT i = 0; i < count; ++i)
		{
			rs.push_back(rects[i]);
			ps.push_back(points ? points[i] : POINT{ rects[i].left, rects[i].top });
		}
	}
	for (size_t i = 0; i < rs.size(); ++i)
		if (!RectFits(sd, dd, rs[i], ps[i]))
			return D3DERR_INVALIDCALL;
	// Phase 6 prerequisite 2: a texture level whose CPU copy was dropped gets it back first (read, or partly written)
	if (!src->IsGpu())
		src->EnsureCpu();
	if (!dst->IsGpu())
		dst->EnsureCpu();

	if (!src->IsGpu() && !dst->IsGpu())
	{
		for (size_t i = 0; i < rs.size(); ++i)
		{
			const HRESULT hr = CopyBitsRect(sd, src->Bits(), src->Pitch(), rs[i], dst, ps[i]);
			if (FAILED(hr))
				return hr;
		}
		return D3D_OK;
	}
	if (src->IsGpu() && !dst->IsGpu())
	{
		// Back buffer and render-target reads (screenshots, frame captures, the smudge test): resolved and read back once.
		std::vector<unsigned char> bytes;
		std::string error;
		if (!ReadSurface(src, bytes, error))
		{
			LogOnce("CopyRects.read", "CopyRects from a GPU surface failed: %s", error.c_str());
			return D3DERR_INVALIDCALL;
		}
		FormatInfo info;
		GetFormatInfo(sd.Format, info);
		for (size_t i = 0; i < rs.size(); ++i)
		{
			const HRESULT hr = CopyBitsRect(sd, bytes.data(), sd.Width * info.bytesPerPixel, rs[i], dst, ps[i]);
			if (FAILED(hr))
				return hr;
		}
		return D3D_OK;
	}
	if (!src->IsGpu() && dst->IsGpu())
	{
		ScaleTwinRead(dst);	// W4 (G59): a partial write keeps the rest of the twin's newer picture
		for (size_t i = 0; i < rs.size(); ++i)
		{
			const HRESULT hr = WriteGpuRect(src->Bits(), src->Pitch(), rs[i], dst, ps[i]);
			if (FAILED(hr))
				return hr;
		}
		ScaleTwinAfterWrite(dst, rs, ps);
		return D3D_OK;
	}
	// GPU to GPU (the smudge background copy of the back buffer, render target to render target)
	UINT sub = 0;
	ID3D11Texture2D* tex = SingleSampled(src, sub);
	if (!tex)
		return D3DERR_INVALIDCALL;
	ScaleTwinRead(dst);	// W4 (G59)
	for (size_t i = 0; i < rs.size(); ++i)
	{
		const HRESULT hr = CopyGpuRect(tex, sub, rs[i], dst, ps[i]);
		if (FAILED(hr))
			return hr;
	}
	// W4 (G59): the heat haze's copy of the back buffer inside the scaled world: the texture's twin gets the scaled world's own
	// pixels (SingleSampled above made the scaled world's single-sample picture); another write goes into a twin nearest
	if (src == m_backBuffer && m_worldActive && m_worldScaled)
	{
		if (GpuTexture* g = ScaleTwinCandidate(dst))
		{
			ScaleTwinFromWorld(g, dst, rs, ps);
			return D3D_OK;
		}
	}
	ScaleTwinAfterWrite(dst, rs, ps);
	return D3D_OK;
}

void NativeDevice8::ScaleTwinFromWorld(GpuTexture* g, Surface8* level, const std::vector<RECT>& rects, const std::vector<POINT>& points)
{
	BeforeGpuResourceWrite();	// Phase 7 perf (P3)
	ID3D11Texture2D* world = m_sampleCount > 1 ? m_worldResolved : m_worldColor;	// resolved by the downsample of the read
	if (!world || !ScaleTwinEnsure(g, level))
	{
		ScaleTwinAfterWrite(level, rects, points);
		return;
	}
	GpuTexture::ScaleTwin& t = g->Twin();
	const bool wasCurrent = t.current;
	if (!wasCurrent)
	{
		// Copied rectangles that leave parts of the texture out: those parts from the texture's own copy (nearest)
		const RECT& r0 = rects[0];
		const bool all = rects.size() == 1 && points[0].x == 0 && points[0].y == 0 && r0.left == 0 && r0.top == 0
			&& r0.right == (LONG)level->Desc().Width && r0.bottom == (LONG)level->Desc().Height;
		if (!all)
			ScaleTwinUp(g, nullptr);
	}
	D3D11_TEXTURE2D_DESC wd, td;
	world->GetDesc(&wd);
	t.texture->GetDesc(&td);
	const bool sameFamily = CopyFamily(wd.Format) == CopyFamily(td.Format);
	for (size_t i = 0; i < rects.size(); ++i)
	{
		// The scaled pixels whose centres lie in the rectangle, at the scaled pixels of the destination point
		const RECT sr = { ScaledEdgeX(rects[i].left), ScaledEdgeY(rects[i].top), ScaledEdgeX(rects[i].right), ScaledEdgeY(rects[i].bottom) };
		const POINT dp = { ScaledEdgeX(points[i].x), ScaledEdgeY(points[i].y) };
		if (sr.right <= sr.left || sr.bottom <= sr.top || dp.x + (sr.right - sr.left) > (LONG)t.width || dp.y + (sr.bottom - sr.top) > (LONG)t.height)
			continue;
		if (sameFamily)
		{
			const D3D11_BOX box = { (UINT)sr.left, (UINT)sr.top, 0, (UINT)sr.right, (UINT)sr.bottom, 1 };
			m_context->CopySubresourceRegion(t.texture, 0, (UINT)dp.x, (UINT)dp.y, 0, world, 0, &box);
		}
		else
		{
			BlitRect(world, 0, sr, t.rtv, dp);	// the same picture in another DXGI format (an X8R8G8B8 texture)
		}
	}
	if (!wasCurrent)
		TouchAllState();	// the stages sample the twin from now on
	t.current = true;
	t.levelStale = false;	// the texture's own copy got the downsampled picture above
	++m_scaleTwinFromWorld;
}

HRESULT NativeDevice8::CopyRects(IDirect3DSurface8* pSourceSurface, CONST RECT* pSourceRectsArray, UINT cRects, IDirect3DSurface8* pDestinationSurface, CONST POINT* pDestPointsArray)
{
	ProfileScope prof(m_profile, PROF_TARGETS);
	TraceCall(M_Dev_CopyRects);
	Surface8* src = static_cast<Surface8*>(pSourceSurface);
	Surface8* dst = static_cast<Surface8*>(pDestinationSurface);
	if (!src || !dst)
		return D3DERR_INVALIDCALL;
	if (src == m_backBuffer)
		NotePassBackBufferRead();	// W1: the heat haze's copy, the screenshot and capture reads
	return CopyRectsImpl(src, pSourceRectsArray, cRects, dst, pDestPointsArray);
}

HRESULT NativeDevice8::UpdateTexture(IDirect3DBaseTexture8* pSourceTexture, IDirect3DBaseTexture8* pDestinationTexture)
{
	ProfileScope prof(m_profile, PROF_TARGETS);
	TraceCall(M_Dev_UpdateTexture);
	GpuTexture* src = GetGpuTexture(pSourceTexture);
	GpuTexture* dst = GetGpuTexture(pDestinationTexture);
	if (!src || !dst || pSourceTexture->GetType() != pDestinationTexture->GetType() || src->Format() != dst->Format())
	{
		LogOnce("UpdateTexture.invalid", "UpdateTexture between different texture types or formats fails");
		return D3DERR_INVALIDCALL;
	}
	// D3D8 copies the source's dirty regions; copying every level is a superset with the same result (gap G4).
	// A source with more levels than the destination starts at the level of the destination's size.
	UINT first = 0;
	while (first < src->Levels() && src->Surface(0, first)->Desc().Width > dst->Surface(0, 0)->Desc().Width)
		++first;
	for (UINT f = 0; f < src->Faces(); ++f)
		for (UINT l = 0; l < dst->Levels() && first + l < src->Levels(); ++l)
		{
			Surface8* s = src->Surface(f, first + l);
			Surface8* d = dst->Surface(f, l);
			if (s->Desc().Width != d->Desc().Width || s->Desc().Height != d->Desc().Height)
				continue;
			CopyRectsImpl(s, nullptr, 0, d, nullptr);
		}
	return D3D_OK;
}

HRESULT NativeDevice8::GetFrontBuffer(IDirect3DSurface8* pDestSurface)
{
	MsaaRunClose();	// G64 chunk 3
	ProfileScope prof(m_profile, PROF_TARGETS);
	TraceCall(M_Dev_GetFrontBuffer);
	Surface8* dst = static_cast<Surface8*>(pDestSurface);
	if (!dst || dst->IsGpu() || dst->Desc().Format != D3DFMT_A8R8G8B8 || !dst->EnsureCpu())	// EnsureCpu: Phase 6 prerequisite 2
		return D3DERR_INVALIDCALL;
	if (!m_frontCopy)
	{
		// From now on every Present keeps a copy of the frame it shows. This first call reads the scene as it is now.
		LogOnce("GetFrontBuffer.first", "GetFrontBuffer: the first call reads the current scene; later calls the last presented frame. "
			"Pixels outside the game window are black (D3D8 returns the desktop there).");
		D3D11_TEXTURE2D_DESC td;
		m_swapBuffer->GetDesc(&td);
		td.BindFlags = 0;
		td.MiscFlags = 0;
		td.CPUAccessFlags = 0;
		td.Usage = D3D11_USAGE_DEFAULT;
		if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_frontCopy)))
			return D3DERR_INVALIDCALL;
		UINT sub = 0;
		ID3D11Texture2D* scene = SingleSampled(m_backBuffer, sub);
		if (scene)
			m_context->CopySubresourceRegion(m_frontCopy, 0, 0, 0, 0, scene, 0, nullptr);
	}
	std::vector<unsigned char> bytes;
	std::string error;
	D3D11_TEXTURE2D_DESC fd;
	m_frontCopy->GetDesc(&fd);
	if (!ReadStaging(m_frontCopy, 0, fd.Width * 4, fd.Height, bytes, error))
	{
		LogOnce("GetFrontBuffer.read", "GetFrontBuffer failed: %s", error.c_str());
		return D3DERR_INVALIDCALL;
	}
	++m_gpuReads;
	InvalidateBoundState();
	// D3D8 returns the adapter's whole screen: put the client area at its place on the monitor.
	const D3DSURFACE_DESC& d = dst->Desc();
	for (UINT y = 0; y < d.Height; ++y)
	{
		DWORD* row = reinterpret_cast<DWORD*>(dst->Bits() + (size_t)y * dst->Pitch());
		for (UINT x = 0; x < d.Width; ++x)
			row[x] = 0xFF000000;
	}
	POINT origin = { 0, 0 };
	if (m_pp.Windowed)
	{
		ClientToScreen(m_deviceWindow, &origin);
		if (const AdapterOutput* a = m_parent->Adapter(m_adapter))
		{
			origin.x -= a->outputDesc.DesktopCoordinates.left;
			origin.y -= a->outputDesc.DesktopCoordinates.top;
		}
	}
	for (UINT y = 0; y < fd.Height; ++y)
	{
		const LONG ty = origin.y + (LONG)y;
		if (ty < 0 || ty >= (LONG)d.Height)
			continue;
		const DWORD* srcRow = reinterpret_cast<const DWORD*>(bytes.data() + (size_t)y * fd.Width * 4);
		DWORD* dstRow = reinterpret_cast<DWORD*>(dst->Bits() + (size_t)ty * dst->Pitch());
		for (UINT x = 0; x < fd.Width; ++x)
		{
			const LONG tx = origin.x + (LONG)x;
			if (tx >= 0 && tx < (LONG)d.Width)
				dstRow[tx] = srcRow[x] | 0xFF000000;
		}
	}
	dst->Changed(nullptr);
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// LockRect of GPU surfaces

HRESULT NativeDevice8::LockGpuSurface(Surface8* s, std::vector<unsigned char>& bits, D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags, int& locks, DWORD& lockFlags)
{
	MsaaRunClose();	// G64 chunk 3
	ProfileScope prof(m_profile, PROF_TARGETS);
	const bool lockableBackBuffer = s == m_backBuffer && (m_pp.Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER) != 0;
	if (locks > 0 || (!s->Lockable() && !lockableBackBuffer) || s->Samples() > 1 || s->IsDepth())
	{
		LogOnce("lock.gpu.refused", "LockRect of a render target that is not lockable (or multisampled, or depth) fails, as in D3D8");
		return D3DERR_INVALIDCALL;
	}
	FormatInfo info;
	GetFormatInfo(s->Desc().Format, info);
	const UINT pitch = s->Desc().Width * info.bytesPerPixel;
	if (rect && (rect->left < 0 || rect->top < 0 || rect->right <= rect->left || rect->bottom <= rect->top
		|| (UINT)rect->right > s->Desc().Width || (UINT)rect->bottom > s->Desc().Height))
		return D3DERR_INVALIDCALL;
	std::string error;
	if (!ReadSurface(s, bits, error))
	{
		LogOnce("lock.gpu.read", "LockRect of a render target failed: %s", error.c_str());
		return D3DERR_INVALIDCALL;
	}
	locked->Pitch = (INT)pitch;
	locked->pBits = bits.data() + (rect ? rect->top * pitch + rect->left * info.bytesPerPixel : 0);
	++locks;
	lockFlags = flags;
	if (s == m_backBuffer)
		NotePassBackBufferRead();	// W1
	return D3D_OK;
}

HRESULT NativeDevice8::UnlockGpuSurface(Surface8* s, std::vector<unsigned char>& bits, int& locks, DWORD lockFlags)
{
	MsaaRunClose();	// G64 chunk 3
	ProfileScope prof(m_profile, PROF_TARGETS);
	if (locks <= 0)
		return D3DERR_INVALIDCALL;
	--locks;
	if (!(lockFlags & D3DLOCK_READONLY) && !bits.empty())
	{
		FormatInfo info;
		GetFormatInfo(s->Desc().Format, info);
		const RECT all = { 0, 0, (LONG)s->Desc().Width, (LONG)s->Desc().Height };
		WriteGpuRect(bits.data(), s->Desc().Width * info.bytesPerPixel, all, s, POINT{ 0, 0 });
	}
	std::vector<unsigned char>().swap(bits);
	return D3D_OK;
}

} // namespace d3d8on11
