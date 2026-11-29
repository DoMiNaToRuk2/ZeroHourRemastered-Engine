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

// D3D8on11 native renderer, W3 (PLAN.md "Next phase", docs\DX11_DESIGN.md section 5.6): the world target of
// IRemasterD3D11Ext (D3D8on11Ext.h, SetWorldSettings / GetWorldInfo).
//
// With the default settings (REMASTER_WORLD_TARGET_BACKBUFFER) nothing here runs: the world is drawn into the back buffer as
// before. With a separate target (LDR: B8G8R8A8, a testing aid that must give the same picture; HDR: R16G16B16A16_FLOAT,
// RemasterHDR), when WORLD begins on the back buffer:
//   - the back buffer is copied into the world target (what was drawn before the world stays under it),
//   - BindTargets binds the world target wherever D3D8 binds the back buffer, so every draw and Clear of the back buffer
//     inside WORLD goes into it (also when a screen filter switches to its texture and back),
//   - a D3D8 read of the back buffer (SingleSampled: the heat haze's CopyRects, the capture and screenshot reads, the first
//     GetFrontBuffer) first gets the world target's 8-bit picture through the conversion blit, so it reads what it would
//     have read; a D3D8 write into the back buffer is copied into the world target afterwards,
//   - when WORLD ends the world target is written to the back buffer through the exposure and the tonemap, and the UI is
//     drawn over it at its exact original pixels.
// The conversion blit (shaders/worldtarget.hlsl) runs per sample with MSAA, so the Present resolve is unchanged. Like the
// W2 passes it binds what it needs, then puts the D3D8 targets back and invalidates the bound-state cache (m_bound).

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "worldtarget_vs.h"
#include "worldtarget_ps.h"
#include "worldtarget_ms_ps.h"
#include "worldtarget_avg_ps.h"

#include <stdio.h>
#include <string.h>

namespace d3d8on11
{

namespace
{

template <typename T>
void SafeRelease(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

enum WorldBlitMode
{
	WORLD_BLIT_COPY = 0,
	WORLD_BLIT_TONEMAP = 1,
	WORLD_BLIT_RANGE = 2,
};

const char* const s_targetNames[REMASTER_WORLD_TARGET_COUNT] = { "back buffer", "LDR (B8G8R8A8)", "HDR (R16G16B16A16_FLOAT)" };
const char* const s_resolveNames[REMASTER_WORLD_RESOLVE_COUNT] = { "auto", "per sample", "average" };

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 3

BOOL NativeDevice8::SetWorldSettings(const RemasterWorldSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterWorldSettings))
		return FALSE;
	if (settings->target >= (UINT)REMASTER_WORLD_TARGET_COUNT || settings->tonemap >= (UINT)REMASTER_TONEMAP_COUNT
		|| !(settings->exposure > 0.0f && settings->exposure < 1000.0f) || settings->resolve >= (UINT)REMASTER_WORLD_RESOLVE_COUNT)
	{
		LogOnce("world.settings.invalid", "SetWorldSettings: target %u, tonemap %u, exposure %g, resolve %u refused (unknown or out of range); the settings are unchanged",
			settings->target, settings->tonemap, settings->exposure, settings->resolve);
		return FALSE;
	}
	if (settings->target != m_worldSettings.target || settings->tonemap != m_worldSettings.tonemap || settings->exposure != m_worldSettings.exposure
		|| settings->resolve != m_worldSettings.resolve)
	{
		Log("D3D8on11: world target: %s, tonemap neutral, exposure %g, MSAA resolve %s (from the next World pass)", s_targetNames[settings->target],
			settings->exposure, s_resolveNames[settings->resolve]);
		m_worldSettings = *settings;
		memset(m_worldSettings.reserved, 0, sizeof(m_worldSettings.reserved));
		if (m_worldSettings.target != REMASTER_WORLD_TARGET_BACKBUFFER)
			m_worldFailed = false;	// try again with the new target
		else if (!m_worldActive)
			ReleaseWorldColor();	// back to the back buffer: the target's memory is given back (inside WORLD: at its end)
	}
	return TRUE;
}

BOOL NativeDevice8::GetWorldInfo(RemasterWorldInfo* info)
{
	if (!info || info->size != sizeof(RemasterWorldInfo))
		return FALSE;
	memset(info, 0, sizeof(*info));
	info->size = sizeof(RemasterWorldInfo);
	const bool separate = m_worldColor && (m_worldActive || m_worldSettings.target != REMASTER_WORLD_TARGET_BACKBUFFER);
	info->target = separate ? m_worldTargetInUse : REMASTER_WORLD_TARGET_BACKBUFFER;
	info->active = m_worldActive ? TRUE : FALSE;
	// W3b: the 8-bit twin changes places with the back buffer when WORLD ends, so outside WORLD the world's picture is the
	// back buffer's (m_sceneColorSRV); inside WORLD it is the twin's.
	info->color = separate ? ((m_worldTwin && !m_worldActive && m_sceneColorSRV) ? m_sceneColorSRV : m_worldSRV) : nullptr;
	info->format = separate ? (UINT)m_worldFormat : 0;
	info->width = m_pp.BackBufferWidth;
	info->height = m_pp.BackBufferHeight;
	info->samples = m_sampleCount;
	info->worldPasses = m_worldPasses;
	info->backBufferReads = m_worldBackBufferReads;
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::WorldTargetAtMarker(BOOL begin)
{
	if (begin)
	{
		if (m_worldSettings.target != REMASTER_WORLD_TARGET_BACKBUFFER)
			BeginWorldTarget();
	}
	else if (m_worldActive)
	{
		EndWorldTarget(nullptr);
	}
}

bool NativeDevice8::EnsureWorldObjects()
{
	if (m_worldFailed)
		return false;
	const DXGI_FORMAT want = m_worldSettings.target == REMASTER_WORLD_TARGET_HDR ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
	if (m_worldColor && m_worldFormat != want)
		ReleaseWorldColor();	// the settings changed between two frames: a target of the new format is made below
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_worldVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_worldtarget_vs, sizeof(g_worldtarget_vs), nullptr, &m_worldVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_worldtarget_ps, sizeof(g_worldtarget_ps), nullptr, &m_worldPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_worldtarget_ms_ps, sizeof(g_worldtarget_ms_ps), nullptr, &m_worldPSMS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_worldtarget_avg_ps, sizeof(g_worldtarget_avg_ps), nullptr, &m_worldPSAvg);
		if (SUCCEEDED(hr))
		{
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = 16;
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			what = "constant buffer";
			hr = m_device->CreateBuffer(&bd, nullptr, &m_worldConstants);
			for (float& f : m_worldConstantsShadow)
				f = -1.0f;
		}
	}
	if (SUCCEEDED(hr) && !m_sceneColorSRV && m_sceneColor)
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		if (m_sampleCount > 1)
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		}
		else
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
		}
		what = "back buffer view";
		hr = m_device->CreateShaderResourceView(m_sceneColor, &sd, &m_sceneColorSRV);
	}
	if (SUCCEEDED(hr) && !m_worldColor && m_sceneColor)
	{
		// The scene's size, sample count and quality, so the scene's depth buffer can be bound with it.
		D3D11_TEXTURE2D_DESC sceneDesc;
		m_sceneColor->GetDesc(&sceneDesc);
		// W3a: the 8-bit target is the back buffer's twin (the same description, typeless with MSAA, and the same views), so
		// it is filled and written back with CopyResource: every sample, bit for bit, with no shader in between.
		const bool twin = want == DXGI_FORMAT_B8G8R8A8_UNORM;
		D3D11_TEXTURE2D_DESC td = sceneDesc;
		if (!twin)
		{
			td.Format = want;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			td.CPUAccessFlags = 0;
			td.MiscFlags = 0;
		}
		what = want == DXGI_FORMAT_R16G16B16A16_FLOAT ? "R16G16B16A16_FLOAT world target" : "B8G8R8A8 world target";
		hr = m_device->CreateTexture2D(&td, nullptr, &m_worldColor);
		if (twin)
		{
			D3D11_RENDER_TARGET_VIEW_DESC rvd = {};
			rvd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			rvd.ViewDimension = td.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
			D3D11_SHADER_RESOURCE_VIEW_DESC svd = {};
			svd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			if (td.SampleDesc.Count > 1)
			{
				svd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
			}
			else
			{
				svd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				svd.Texture2D.MipLevels = 1;
			}
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_worldColor, &rvd, &m_worldRTV);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_worldColor, &svd, &m_worldSRV);
		}
		else
		{
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_worldColor, nullptr, &m_worldRTV);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_worldColor, nullptr, &m_worldSRV);
		}
		if (SUCCEEDED(hr))
		{
			m_worldFormat = want;
			m_worldTwin = twin;
			m_worldTargetInUse = m_worldSettings.target;
			const double mb = (double)td.Width * td.Height * td.SampleDesc.Count * (want == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4) / (1024.0 * 1024.0);
			Log("D3D8on11: world target made: %ux%u %s, %u sample(s), %.1f MB", td.Width, td.Height,
				want == DXGI_FORMAT_R16G16B16A16_FLOAT ? "R16G16B16A16_FLOAT" : "B8G8R8A8_UNORM", td.SampleDesc.Count, mb);
		}
	}
	if (FAILED(hr) || !m_sceneColorSRV || !m_worldColor)
	{
		Log("D3D8on11: world target: the %s could not be created (hr 0x%08lX); the world is drawn into the back buffer",
			what ? what : "world target", (unsigned long)hr);
		TraceNote("unsupported", "worldtarget.create", what ? what : "world target");
		ReleaseWorldTarget();
		m_worldFailed = true;
		return false;
	}
	return true;
}

bool NativeDevice8::WorldCopiesExactly(UINT mode, bool average) const
{
	// W3a: between the back buffer and its 8-bit twin a copy, and a write-back at exposure 1 (the neutral tonemap is then
	// the copy), are CopyResource; the HDR target, another exposure, the averaging aid and the hdr view use the shader.
	return m_worldTwin && !average && (mode == WORLD_BLIT_COPY || (mode == WORLD_BLIT_TONEMAP && m_worldSettings.exposure == 1.0f));
}

void NativeDevice8::WorldCopy(ID3D11Texture2D* dst, ID3D11Texture2D* src)
{
	m_context->CopyResource(dst, src);	// the same description: every sample, bit for bit; nothing bound changes
	++m_worldExactCopies;
}

bool NativeDevice8::WorldAverages() const
{
	if (m_sampleCount <= 1)
		return false;
	return m_worldSettings.resolve == REMASTER_WORLD_RESOLVE_AVERAGE;	// AUTO = each sample by itself
}

void NativeDevice8::WorldBlit(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, UINT mode, const RECT* rect, bool average)
{
	const float c[4] = { m_worldSettings.exposure, (float)mode, (float)m_sampleCount, 0.0f };
	if (memcmp(c, m_worldConstantsShadow, sizeof(c)) != 0)
	{
		m_context->UpdateSubresource(m_worldConstants, 0, nullptr, c, 0, 0);
		memcpy(m_worldConstantsShadow, c, sizeof(c));
	}
	const bool ms = m_sampleCount > 1;
	const UINT slot = ms ? 1 : 0;
	ID3D11ShaderResourceView* nulls[16] = {};
	m_context->PSSetShaderResources(0, 16, nulls);	// the destination may be bound as a texture of a stage
	m_context->OMSetRenderTargets(1, &dst, nullptr);
	D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
	if (rect)
	{
		vp.TopLeftX = (float)rect->left;
		vp.TopLeftY = (float)rect->top;
		vp.Width = (float)(rect->right - rect->left);
		vp.Height = (float)(rect->bottom - rect->top);
	}
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_worldVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ms ? (average ? m_worldPSAvg : m_worldPSMS) : m_worldPS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_worldConstants);
	m_context->PSSetShaderResources(slot, 1, &src);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(slot, 1, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
}

void NativeDevice8::BeginWorldTarget()
{
	if (m_worldActive)
		return;
	if (m_renderTarget != m_backBuffer)
	{
		// The world began in a texture (a scene drawn outside W3DDisplay::draw's views): it stays there.
		++m_worldSkipNotBackBuffer;
		LogOnce("world.notbackbuffer", "world target: a World pass began on a render target other than the back buffer (present %llu); it is drawn there",
			m_presents);
		return;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !m_sceneColor || !EnsureWorldObjects())
	{
		++m_worldSkipNotReady;
		return;
	}
	// What was drawn into the back buffer before the world stays under it. In the game the frame's first call
	// (WW3D::Begin_Render) clears the back buffer and nothing else writes it before WORLD: then the world target is cleared
	// with the same colour (the same values as the copy would give, without reading the back buffer).
	if (m_bbClearValid && BackBufferWriteSignature() == m_bbClearSignature)
	{
		m_context->ClearRenderTargetView(m_worldRTV, m_bbClearColor);
		++m_worldClearedBegins;
	}
	else if (WorldCopiesExactly(WORLD_BLIT_COPY, false))
	{
		WorldCopy(m_worldColor, m_sceneColor);
	}
	else
	{
		WorldBlit(m_sceneColorSRV, m_worldRTV, WORLD_BLIT_COPY, nullptr);
	}
	m_worldActive = true;
	++m_worldPasses;
	BindTargets();	// the back buffer is the target: the world target is bound in its place
	NotePassEvent("world-target");
	if (!m_worldLoggedFirst)
	{
		m_worldLoggedFirst = true;
		Log("D3D8on11: world target: first World pass drawn into the %s target at present %llu (%ux%u, %u sample(s), exposure %g, samples written back %s)",
			s_targetNames[m_worldTargetInUse], m_presents, m_pp.BackBufferWidth, m_pp.BackBufferHeight, m_sampleCount, m_worldSettings.exposure,
			m_sampleCount <= 1 ? "-" : WorldAverages() ? "averaged" : "one by one");
	}
}

void NativeDevice8::EndWorldTarget(const char* why)
{
	m_worldActive = false;
	if (why)
	{
		++m_worldEndedEarly;
		LogOnce("world.endedearly", "world target: ended by %s while the World pass was open (present %llu)", why, m_presents);
	}
	if (!m_lost && m_context && m_worldSRV && m_sceneRTV)
	{
		const bool range = m_debugView == REMASTER_DEBUG_VIEW_HDR && m_worldFormat == DXGI_FORMAT_R16G16B16A16_FLOAT;
		const UINT mode = range ? WORLD_BLIT_RANGE : WORLD_BLIT_TONEMAP;
		const bool average = !range && WorldAverages();
		if (WorldCopiesExactly(mode, average))
			SwapBackBufferWithTwin();	// W3b: no copy; the twin, drawn into like the back buffer, becomes the back buffer
		else
			WorldBlit(m_worldSRV, m_sceneRTV, mode, nullptr, average);
		++m_worldBlitWrites;
		if (range)
			++m_worldRangeViews;
		NotePassEvent(range ? "world-resolve(hdr-view)" : "world-resolve");
	}
	if (m_context && m_renderTarget)
		BindTargets();	// the back buffer itself again
	if (m_worldSettings.target == REMASTER_WORLD_TARGET_BACKBUFFER)
		ReleaseWorldColor();	// the settings went back to the back buffer inside WORLD
}

void NativeDevice8::ReleaseWorldColor()
{
	SafeRelease(m_worldSRV);
	SafeRelease(m_worldRTV);
	SafeRelease(m_worldColor);
	m_worldFormat = DXGI_FORMAT_UNKNOWN;
	m_worldTwin = false;
}

void NativeDevice8::SyncBackBufferFromWorld()
{
	if (!m_worldActive || m_lost || !m_context)
		return;
	if (WorldCopiesExactly(WORLD_BLIT_COPY, WorldAverages()))
		WorldCopy(m_sceneColor, m_worldColor);
	else
		WorldBlit(m_worldSRV, m_sceneRTV, WORLD_BLIT_COPY, nullptr, WorldAverages());
	++m_worldBlitWrites;
	++m_worldBackBufferReads;
	NotePassEvent("world-read");
	LogOnce("world.read", "world target: the back buffer was read inside the World pass (present %llu); it got the world target's 8-bit picture first",
		m_presents);
}

// W3b (docs\DX11_DESIGN.md section 0.47): with MSAA, NVIDIA's resolve of a target written by CopyResource can differ by one
// level from the resolve of the same samples drawn into the target (the gamma-correct resolve of a pixel whose samples
// are bit for bit the same: lake x 452 y 512, samples 21/33/21/21, resolves to 24 drawn and to 25 copied). So the twin is
// never copied back and never read through the back buffer: a read inside WORLD resolves (or, without MSAA, copies from)
// the twin itself, and at WORLD's end the twin and the back buffer change places (the textures, their views and the D3D8
// back buffer's external texture), so the rest of the frame is drawn into, and Present resolves, the texture the world
// was drawn into, exactly as the default draws and resolves its back buffer.
ID3D11Texture2D* NativeDevice8::WorldTwinForRead()
{
	if (!m_worldActive || m_lost || !m_context || !WorldCopiesExactly(WORLD_BLIT_COPY, WorldAverages()))
		return nullptr;
	++m_worldBackBufferReads;
	++m_worldTwinReads;
	NotePassEvent("world-read");
	LogOnce("world.read", "world target: the back buffer was read inside the World pass (present %llu); it was read from the 8-bit twin",
		m_presents);
	return m_worldColor;
}

void NativeDevice8::SwapBackBufferWithTwin()
{
	ID3D11Texture2D* color = m_sceneColor;
	ID3D11RenderTargetView* rtv = m_sceneRTV;
	ID3D11ShaderResourceView* srv = m_sceneColorSRV;
	m_sceneColor = m_worldColor;
	m_sceneRTV = m_worldRTV;
	m_sceneColorSRV = m_worldSRV;
	m_worldColor = color;
	m_worldRTV = rtv;
	m_worldSRV = srv;
	m_backBuffer->SetExternal(m_sceneColor, m_sceneRTV, nullptr, m_sampleCount);
	if (m_sampleCount <= 1)
		SafeRelease(m_gammaSourceSRV);	// a view of the frame Present copies (the back buffer itself without MSAA): made again
	PixelHistorySceneChanged();	// testing aid -d3d11PixelHistory: its view of the back buffer
	++m_worldSwaps;
}

void NativeDevice8::BeforeBackBufferWrite()
{
	if (m_worldActive)
		SyncBackBufferFromWorld();
}

void NativeDevice8::AfterBackBufferWrite(const RECT& rect)
{
	if (!m_worldActive || m_lost || !m_context)
		return;
	if (WorldCopiesExactly(WORLD_BLIT_COPY, false))
		WorldCopy(m_worldColor, m_sceneColor);	// the whole target: the rest of the back buffer is the world's picture (synced before the write)
	else
		WorldBlit(m_sceneColorSRV, m_worldRTV, WORLD_BLIT_COPY, &rect);
	++m_worldBackBufferWrites;
	NotePassEvent("world-write");
	LogOnce("world.write", "world target: the back buffer was written inside the World pass (present %llu); the rectangle was copied into the world target",
		m_presents);
}

void NativeDevice8::NoteBackBufferClear(bool full, const float color[4])
{
	// Only the default path's cost: a few stores per Clear of the back buffer.
	m_bbClearValid = full;
	if (full)
	{
		memcpy(m_bbClearColor, color, sizeof(m_bbClearColor));
		m_bbClearSignature = BackBufferWriteSignature();
	}
}

void NativeDevice8::ReleaseWorldTarget()
{
	if (m_worldActive)
	{
		// A Reset or a device loss inside WORLD: the rest of the world goes into the back buffer.
		m_worldActive = false;
		++m_worldEndedEarly;
		LogOnce("world.released", "world target: released while the World pass was open (Reset or device loss)");
	}
	SafeRelease(m_sceneColorSRV);
	ReleaseWorldColor();
	SafeRelease(m_worldVS);
	SafeRelease(m_worldPS);
	SafeRelease(m_worldPSMS);
	SafeRelease(m_worldPSAvg);
	SafeRelease(m_worldConstants);
	m_worldFailed = false;
	m_bbClearValid = false;	// a new back buffer holds nothing known	// a new size or device tries again
}

void NativeDevice8::LogWorldTargetSummary()
{
	if (m_worldSettings.target == REMASTER_WORLD_TARGET_BACKBUFFER && !m_worldPasses)
		return;
	char buf[768];
	snprintf(buf, sizeof(buf), "%s, exposure %g: %llu World passes drawn into it (%llu began with a clear of the world target, the others with a copy "
		"of the back buffer), %llu back-buffer reads and %llu writes converted, %llu hdr debug views, %llu exact copies, %llu reads from and %llu swaps "
		"with the back buffer (8-bit twin); skipped: %llu World passes begun on another target, %llu not ready; %llu ended early",
		s_targetNames[m_worldSettings.target < (UINT)REMASTER_WORLD_TARGET_COUNT ? m_worldSettings.target : 0], m_worldSettings.exposure,
		m_worldPasses, m_worldClearedBegins, m_worldBackBufferReads, m_worldBackBufferWrites, m_worldRangeViews, m_worldExactCopies, m_worldTwinReads,
		m_worldSwaps, m_worldSkipNotBackBuffer, m_worldSkipNotReady, m_worldEndedEarly);
	Log("D3D8on11: world target: %s", buf);
	TraceNote("device", "worldtarget", buf);
}

} // namespace d3d8on11
