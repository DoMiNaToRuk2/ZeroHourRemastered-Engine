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
#include "worldtarget_msaablend_ps.h"
#include "worldtarget_msaacover_ps.h"
#include "worldtarget_msaaaverage_ps.h"
#include "worldtarget_msaacovercount_ps.h"
#include "worldtarget_msaaoverlap_ps.h"
#include "renderscale_down_ps.h"
#include "renderscale_up_ps.h"
#include "renderscale_up_ms_ps.h"

#include <math.h>
#include <stdlib.h>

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
const char* const s_msaaBlendNames[REMASTER_WORLD_MSAA_BLEND_COUNT] = { "auto", "pixel", "sample", "all" };
const char* const s_tonemapNames[REMASTER_TONEMAP_COUNT] = { "neutral", "clamp", "ACES", "ACES full (filmic)", "hue" };

/// W3c (G53): -d3d11MsaaBlend auto|pixel|sample|all (testing aid, read from the command line like -d3d11DeviceOffset): replaces
/// RemasterWorldSettings.msaaBlend AUTO; -2 when not given, -3 when not understood.
int MsaaBlendOverride()
{
	const char* cl = GetCommandLineA();
	const char* k = cl ? strstr(cl, "-d3d11MsaaBlend ") : nullptr;
	if (!k)
		return -2;
	k += 16;
	for (int i = 0; i < (int)REMASTER_WORLD_MSAA_BLEND_COUNT; ++i)
	{
		const size_t n = strlen(s_msaaBlendNames[i]);
		if (_strnicmp(k, s_msaaBlendNames[i], n) == 0 && (k[n] == 0 || k[n] == ' ' || k[n] == '"'))
			return i;
	}
	return -3;
}

/// G64 chunk 3: -d3d11MsaaMerge on|off (testing aid; default on): 1 on, 0 off, -2 not given, -3 not understood.
int MsaaMergeOverride()
{
	const char* cl = GetCommandLineA();
	const char* k = cl ? strstr(cl, "-d3d11MsaaMerge ") : nullptr;
	if (!k)
		return -2;
	k += 16;
	if (_strnicmp(k, "on", 2) == 0 && (k[2] == 0 || k[2] == ' ' || k[2] == '"'))
		return 1;
	if (_strnicmp(k, "off", 3) == 0 && (k[3] == 0 || k[3] == ' ' || k[3] == '"'))
		return 0;
	return -3;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 3

BOOL NativeDevice8::SetWorldSettings(const RemasterWorldSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterWorldSettings))
		return FALSE;
	// W4: the render scale is off (0 or 1) or 1..2; with it the world is an 8-bit target written at exposure 1. F3 chunk 2: or,
	// with a curve (tonemap not NEUTRAL), a float target (HDR); HDR with a render scale and the neutral write-back at WORLD's
	// end stays refused. A curve needs the HDR target.
	const float scale = settings->renderScale;
	const bool scaleKnown = scale == 0.0f || (scale >= 1.0f && scale <= 2.0f);
	const bool scaled = scaleKnown && scale > 1.0f;
	const bool curve = settings->tonemap != REMASTER_TONEMAP_NEUTRAL;
	if (settings->target >= (UINT)REMASTER_WORLD_TARGET_COUNT || settings->tonemap >= (UINT)REMASTER_TONEMAP_COUNT
		|| !(settings->exposure > 0.0f && settings->exposure < 1000.0f) || settings->resolve >= (UINT)REMASTER_WORLD_RESOLVE_COUNT
		|| !scaleKnown || !(settings->lodBias >= -4.0f && settings->lodBias <= 4.0f) || !(settings->sharpen >= 0.0f && settings->sharpen <= 1.0f)
		|| settings->msaaBlend >= (UINT)REMASTER_WORLD_MSAA_BLEND_COUNT || (curve && settings->target != REMASTER_WORLD_TARGET_HDR)
		|| (scaled && ((settings->target == REMASTER_WORLD_TARGET_HDR && !curve) || settings->exposure != 1.0f)))
	{
		LogOnce("world.settings.invalid", "SetWorldSettings: target %u, tonemap %u, exposure %g, resolve %u, render scale %g, LOD bias %g, sharpen %g, MSAA blend %u "
			"refused (unknown, out of range, a curve without the HDR target, or a render scale with an exposure or with the HDR target and no curve); the "
			"settings are unchanged",
			settings->target, settings->tonemap, settings->exposure, settings->resolve, settings->renderScale, settings->lodBias, settings->sharpen,
			settings->msaaBlend);
		return FALSE;
	}
	const float renderScale = scaled ? scale : 0.0f;
	const float lodBias = scaled ? settings->lodBias : 0.0f;
	const float sharpen = scaled ? settings->sharpen : 0.0f;	// F2
	if (m_msaaBlendOverride == -1)
	{
		m_msaaBlendOverride = MsaaBlendOverride();	// W3c: read once
		if (m_msaaBlendOverride >= 0)
			Log("D3D8on11: -d3d11MsaaBlend %s (testing aid): with MSAA the HDR world target's blends %s", s_msaaBlendNames[m_msaaBlendOverride],
				m_msaaBlendOverride == REMASTER_WORLD_MSAA_BLEND_SAMPLE ? "are left to the hardware, sample by sample" : "follow the 8-bit target's rule");
		else if (m_msaaBlendOverride == -3)
			Log("D3D8on11: -d3d11MsaaBlend not understood (auto, pixel, sample or all); ignored");
	}
	if (m_msaaMerge == -1)
	{
		// G64 chunk 3 (testing aids, read once): merging the Terrain pass's fix-ups (default on), and the overlap count
		const int merge = MsaaMergeOverride();
		m_msaaMerge = merge == 0 ? 0 : 1;
		if (merge >= 0)
			Log("D3D8on11: -d3d11MsaaMerge %s (testing aid): the Terrain pass's MSAA blend fix-ups are %s", merge ? "on" : "off", merge ? "merged into runs" : "drawn one by one");
		else if (merge == -3)
			Log("D3D8on11: -d3d11MsaaMerge not understood (on or off); ignored");
		const char* cl = GetCommandLineA();
		m_msaaOverlapCheck = cl && strstr(cl, "-d3d11MsaaOverlap") != nullptr;
		if (m_msaaOverlapCheck)
			Log("D3D8on11: -d3d11MsaaOverlap (testing aid): every merged run of MSAA blend fix-ups counts the samples two of its draws wrote (reads back and waits)");
	}
	MsaaRunClose();	// G64 chunk 3: the blend mode or the target may change
	if (settings->target != m_worldSettings.target || settings->tonemap != m_worldSettings.tonemap || settings->exposure != m_worldSettings.exposure
		|| settings->resolve != m_worldSettings.resolve || renderScale != m_worldSettings.renderScale || lodBias != m_worldSettings.lodBias
		|| sharpen != m_worldSettings.sharpen || settings->msaaBlend != m_worldSettings.msaaBlend)
	{
		Log("D3D8on11: world target: %s, tonemap %s, exposure %g, MSAA resolve %s, MSAA blend %s, render scale %s%g (mip LOD bias %g, downsample sharpen %g) "
			"(from the next World pass)", s_targetNames[settings->target], s_tonemapNames[settings->tonemap], settings->exposure, s_resolveNames[settings->resolve],
			s_msaaBlendNames[settings->msaaBlend],
			scaled ? "" : "off, ", scaled ? renderScale : 1.0f, lodBias, sharpen);
		m_worldSettings = *settings;
		m_worldSettings.renderScale = renderScale;
		m_worldSettings.lodBias = lodBias;
		m_worldSettings.sharpen = sharpen;
		if (WorldTargetWanted())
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
	const bool separate = m_worldColor && (m_worldActive || WorldTargetWanted());
	info->target = separate ? m_worldTargetInUse : REMASTER_WORLD_TARGET_BACKBUFFER;
	info->active = m_worldActive ? TRUE : FALSE;
	// W3b: the 8-bit twin changes places with the back buffer when WORLD ends, so outside WORLD the world's picture is the
	// back buffer's (m_sceneColorSRV); inside WORLD it is the twin's.
	info->color = separate ? ((m_worldTwin && !m_worldActive && m_sceneColorSRV) ? m_sceneColorSRV : m_worldSRV) : nullptr;
	info->format = separate ? (UINT)m_worldFormat : 0;
	info->width = separate && m_worldScaled ? m_worldScaledWidth : m_pp.BackBufferWidth;	// W4: the scaled world's size
	info->height = separate && m_worldScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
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
		if (WorldTargetWanted())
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
	// W4: with a render scale the world is a target of renderScale x the back buffer (8-bit; F3 chunk 2: float with a curve, which
	// SetWorldSettings requires for HDR with a render scale)
	const bool scaled = m_worldSettings.renderScale > 1.0f && (want == DXGI_FORMAT_B8G8R8A8_UNORM || m_worldSettings.tonemap != REMASTER_TONEMAP_NEUTRAL);
	UINT scaledWidth = 0, scaledHeight = 0;
	if (scaled)
	{
		scaledWidth = (UINT)floor((double)m_pp.BackBufferWidth * m_worldSettings.renderScale + 0.5);
		scaledHeight = (UINT)floor((double)m_pp.BackBufferHeight * m_worldSettings.renderScale + 0.5);
	}
	if (m_worldColor && (m_worldFormat != want || m_worldScaled != scaled || (scaled && (m_worldScaledWidth != scaledWidth || m_worldScaledHeight != scaledHeight))))
		ReleaseWorldColor();	// the settings changed between two frames: a target of the new format or size is made below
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
	if (SUCCEEDED(hr) && scaled && !m_rsDownPS)
	{
		what = "render-scale shaders";
		hr = m_device->CreatePixelShader(g_renderscale_down_ps, sizeof(g_renderscale_down_ps), nullptr, &m_rsDownPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_renderscale_up_ps, sizeof(g_renderscale_up_ps), nullptr, &m_rsUpPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_renderscale_up_ms_ps, sizeof(g_renderscale_up_ms_ps), nullptr, &m_rsUpMSPS);
		if (SUCCEEDED(hr))
		{
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = 32;
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			what = "render-scale constant buffer";
			hr = m_device->CreateBuffer(&bd, nullptr, &m_rsConstants);
			for (float& f : m_rsConstantsShadow)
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
	if (SUCCEEDED(hr) && !m_worldColor && m_sceneColor && scaled)
	{
		hr = CreateScaledWorld(scaledWidth, scaledHeight, want, what);
	}
	else if (SUCCEEDED(hr) && !m_worldColor && m_sceneColor)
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
			if (SUCCEEDED(hr) && td.SampleDesc.Count > 1 && want == DXGI_FORMAT_R16G16B16A16_FLOAT)
			{
				// W3c (G53) / G64 chunk 2: the MSAA blend fix-up's targets (HDR only; WorldMsaaBlendWanted needs them): the
				// single-sample scratch of averages, the coverage stamps (R8_UINT, the world's samples) and the "valid" stamps
				D3D11_TEXTURE2D_DESC ad = td;
				ad.SampleDesc.Count = 1;
				ad.SampleDesc.Quality = 0;
				ad.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
				what = "world target's average texture";
				hr = m_device->CreateTexture2D(&ad, nullptr, &m_worldAverage);
				if (SUCCEEDED(hr))
					hr = m_device->CreateShaderResourceView(m_worldAverage, nullptr, &m_worldAverageSRV);
				if (SUCCEEDED(hr))
					hr = m_device->CreateRenderTargetView(m_worldAverage, nullptr, &m_worldAverageRTV);
				if (SUCCEEDED(hr))
				{
					D3D11_TEXTURE2D_DESC cd = td;
					cd.Format = DXGI_FORMAT_R8_UINT;
					cd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
					what = "world target's coverage texture";
					hr = m_device->CreateTexture2D(&cd, nullptr, &m_msaaCover);
					if (SUCCEEDED(hr))
						hr = m_device->CreateRenderTargetView(m_msaaCover, nullptr, &m_msaaCoverRTV);
					if (SUCCEEDED(hr))
						hr = m_device->CreateShaderResourceView(m_msaaCover, nullptr, &m_msaaCoverSRV);
					cd.SampleDesc.Count = 1;
					cd.SampleDesc.Quality = 0;
					if (SUCCEEDED(hr))
					{
						what = "world target's valid texture";
						hr = m_device->CreateTexture2D(&cd, nullptr, &m_msaaValid);
					}
					if (SUCCEEDED(hr))
						hr = m_device->CreateRenderTargetView(m_msaaValid, nullptr, &m_msaaValidRTV);
					if (SUCCEEDED(hr))
						hr = m_device->CreateShaderResourceView(m_msaaValid, nullptr, &m_msaaValidSRV);
					m_msaaStampId = 0;	// new stamps: cleared before the first fix-up
					// G64 chunk 3: one immutable constant buffer per ID (id, sample count, id, id), so a fix-up binds its ID
					// instead of writing it (no Map per fix-up)
					for (UINT id = 1; id < 256 && SUCCEEDED(hr); ++id)
					{
						const UINT c[4] = { id, td.SampleDesc.Count, id, id };
						D3D11_BUFFER_DESC bd = {};
						bd.ByteWidth = sizeof(c);
						bd.Usage = D3D11_USAGE_IMMUTABLE;
						bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
						D3D11_SUBRESOURCE_DATA init = { c, 0, 0 };
						what = "MSAA blend ID constants";
						hr = m_device->CreateBuffer(&bd, &init, &m_msaaIdConstants[id]);
					}
					m_msaaIdsReady = SUCCEEDED(hr);
				}
				if (SUCCEEDED(hr) && !m_msaaBlendPS)
				{
					what = "MSAA blend shaders";
					hr = m_device->CreatePixelShader(g_worldtarget_msaablend_ps, sizeof(g_worldtarget_msaablend_ps), nullptr, &m_msaaBlendPS);
					if (SUCCEEDED(hr))
						hr = m_device->CreatePixelShader(g_worldtarget_msaacover_ps, sizeof(g_worldtarget_msaacover_ps), nullptr, &m_msaaCoverPS);
					if (SUCCEEDED(hr))
						hr = m_device->CreatePixelShader(g_worldtarget_msaaaverage_ps, sizeof(g_worldtarget_msaaaverage_ps), nullptr, &m_msaaAveragePS);
					if (SUCCEEDED(hr))
					{
						D3D11_BUFFER_DESC bd = {};
						bd.ByteWidth = 16;
						bd.Usage = D3D11_USAGE_DYNAMIC;
						bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
						bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
						what = "MSAA blend constant buffer";
						hr = m_device->CreateBuffer(&bd, nullptr, &m_msaaStampConstants);
					}
				}
				if (SUCCEEDED(hr) && !m_msaaStatesReady)
				{
					// unblended, one per colour write mask: 0x1 for the stamps, 0xF for pass 2, the draw's mask for pass 3
					what = "MSAA blend states";
					for (UINT mask = 0; mask < 16 && SUCCEEDED(hr); ++mask)
					{
						if (m_msaaBlendStates[mask])
							continue;
						D3D11_BLEND_DESC bd = {};
						bd.RenderTarget[0].BlendEnable = FALSE;
						bd.RenderTarget[0].RenderTargetWriteMask = (UINT8)mask;
						hr = m_device->CreateBlendState(&bd, &m_msaaBlendStates[mask]);
					}
					m_msaaStatesReady = SUCCEEDED(hr);
				}
			}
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
	MsaaRunClose();	// G64 chunk 3 (none is open outside World)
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
	else if (m_worldScaled)
	{
		RenderScaleUp(nullptr);	// W4: what was drawn before the world, each back-buffer pixel over the scaled pixels it covers
	}
	else if (WorldCopiesExactly(WORLD_BLIT_COPY, false))
	{
		WorldCopy(m_worldColor, m_sceneColor);
	}
	else
	{
		WorldBlit(m_sceneColorSRV, m_worldRTV, WORLD_BLIT_COPY, nullptr);
	}
	if (m_worldScaled)
	{
		// W4: the scaled world has its own depth/stencil buffer. In the game the frame's first call (WW3D::Begin_Render) clears
		// the automatic depth buffer and nothing draws before WORLD, so it starts with that Clear's values (counted when draws
		// came after the Clear: their depth is not carried over).
		m_context->ClearDepthStencilView(m_worldDSV, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, m_adClearZ, (UINT8)m_adClearStencil);
		if (BackBufferWriteSignature() != m_adClearSignature)
		{
			++m_worldScaleDepthAfterDraws;
			LogOnce("world.scaled.depth", "render scale: draws came between the last Clear of the depth buffer and the World pass (present %llu); the scaled "
				"world's depth starts with that Clear's values", m_presents);
		}
		++m_worldScaledPasses;
	}
	m_worldActive = true;
	m_msaaStampId = 0;	// G64 chunk 2: the stamps are cleared before this World pass's first MSAA blend fix-up
	++m_worldPasses;
	BindTargets();	// the back buffer is the target: the world target is bound in its place
	NotePassEvent(m_worldScaled ? "world-target(scaled)" : "world-target");
	if (!m_worldLoggedFirst)
	{
		m_worldLoggedFirst = true;
		Log("D3D8on11: world target: first World pass drawn into the %s target at present %llu (%ux%u, %u sample(s), exposure %g, samples written back %s)",
			m_worldScaled ? (m_worldFormat == DXGI_FORMAT_R16G16B16A16_FLOAT ? "scaled HDR (R16G16B16A16_FLOAT, render scale)" : "scaled 8-bit (render scale)")
				: s_targetNames[m_worldTargetInUse], m_presents, m_worldScaled ? m_worldScaledWidth : m_pp.BackBufferWidth,
			m_worldScaled ? m_worldScaledHeight : m_pp.BackBufferHeight, m_sampleCount, m_worldSettings.exposure,
			m_worldScaled ? "downsampled" : m_sampleCount <= 1 ? "-" : WorldAverages() ? "averaged" : "one by one");
	}
}

void NativeDevice8::EndWorldTarget(const char* why)
{
	MsaaRunClose();	// G64 chunk 3: the run's passes 2 and 3 before the world is written back
	m_worldActive = false;
	if (why)
	{
		++m_worldEndedEarly;
		LogOnce("world.endedearly", "world target: ended by %s while the World pass was open (present %llu)", why, m_presents);
	}
	if (!m_lost && m_context && m_worldSRV && m_sceneRTV && HdrCurveActive())
	{
		HdrWriteBack();	// F3 chunk 2: the HDR world (scaled or not) through the curve into the back buffer (d3d8on11_hdr.cpp)
		++m_worldBlitWrites;
		NotePassEvent(m_hdrEndAtSceneDone ? "hdr-resolve(scene-done)" : "hdr-resolve(world-end)");
	}
	else if (!m_lost && m_context && m_worldSRV && m_sceneRTV && m_worldScaled)
	{
		RenderScaleDown();	// W4: the scaled world into the back buffer
		++m_worldBlitWrites;
		NotePassEvent("world-downsample");
	}
	else if (!m_lost && m_context && m_worldSRV && m_sceneRTV)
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
	if (!WorldTargetWanted())
		ReleaseWorldColor();	// the settings went back to the back buffer inside WORLD
}

// ---------------------------------------------------------------------------------------------------
// W3c (G53, docs\DX11_DESIGN.md section 0.57): with MSAA the 8-bit target (the back buffer, the LDR twin and NVIDIA's D3D8
// driver) blends a pixel that a draw covers fully (every sample inside the primitive and passing the depth and stencil tests)
// once, with the average of its samples as the destination, and writes that one result into all of them; a partly covered
// pixel is blended sample by sample (the self-test's rt_world.blendrule measures it; in game the stencil shadows'
// full-screen multiply makes every object edge under a shadow one mixed colour). The float target blends each sample by
// itself. For a blend that is linear in the destination the average of the per-sample results is the result of the
// average, so the HDR target gets the 8-bit rule by drawing the same primitives twice more right after the draw: first
// into a cleared R8 target of the same samples with the draw's depth and stencil tests (its resolve is 1 where every sample
// of a pixel passed; SV_Coverage does not see the stencil test on every driver), then into the world target, unblended,
// with a shader that sets each such pixel to its own average (the linear resolve of the target) and leaves the others.

bool NativeDevice8::WorldMsaaBlendWanted(bool blend, DWORD src, DWORD dst, DWORD op, bool stencilTest, bool depthWrites, bool stencilWrites, bool points)
{
	if (!blend || m_targetRTV != m_worldRTV || m_worldFormat != DXGI_FORMAT_R16G16B16A16_FLOAT || m_sampleCount <= 1 || !m_worldAverageRTV || !m_msaaBlendPS
		|| !m_msaaCoverPS || !m_msaaAveragePS || !m_msaaCoverSRV || !m_msaaValidSRV || !m_msaaStampConstants || !m_msaaStatesReady || !m_msaaIdsReady)
		return false;
	UINT mode = m_worldSettings.msaaBlend;
	if (mode == REMASTER_WORLD_MSAA_BLEND_AUTO && m_msaaBlendOverride >= 0)
		mode = (UINT)m_msaaBlendOverride;
	if (mode == REMASTER_WORLD_MSAA_BLEND_SAMPLE)
		return false;
	// AUTO / PIXEL: the stencil-tested blends and the multiplies (the stencil shadows' full-screen quad, the shroud and projected
	// shadows), few per frame and large, where the 8-bit rule changes every object edge under them; the many small blends
	// (particles, alpha) keep the hardware's per-sample blend for speed. ALL (testing aid): every linear blend.
	const bool multiplies = stencilTest || src == D3DBLEND_DESTCOLOR || src == D3DBLEND_INVDESTCOLOR || dst == D3DBLEND_DESTCOLOR
		|| dst == D3DBLEND_INVDESTCOLOR || (src == D3DBLEND_ZERO && (dst == D3DBLEND_SRCCOLOR || dst == D3DBLEND_INVSRCCOLOR));
	if (mode != REMASTER_WORLD_MSAA_BLEND_ALL && !multiplies)
		return false;
	auto readsDest = [](DWORD f) { return f == D3DBLEND_DESTCOLOR || f == D3DBLEND_INVDESTCOLOR || f == D3DBLEND_DESTALPHA || f == D3DBLEND_INVDESTALPHA
		|| f == D3DBLEND_SRCALPHASAT; };
	const bool linear = op != D3DBLENDOP_MIN && op != D3DBLENDOP_MAX && !(readsDest(src) && readsDest(dst)) && dst != D3DBLEND_SRCALPHASAT;
	if (!linear || depthWrites || stencilWrites || points)
	{
		++m_msaaBlendSkipped;
		LogOnce("world.msaablend.skipped", "world target: a blend into the HDR target with MSAA (src %lu, dest %lu, op %lu, depth writes %d, stencil writes %d, "
			"points %d) is left to the hardware, sample by sample", (unsigned long)src, (unsigned long)dst, (unsigned long)op, (int)depthWrites,
			(int)stencilWrites, (int)points);
		return false;
	}
	return true;
}

void NativeDevice8::WorldMsaaBlendAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex)
{
	// G64 chunk 2 (docs\DX11_DESIGN.md section 0.60): the input, vertex and geometry shaders, viewport and rasteriser stay the
	// draw's in all three passes, so each costs about the draw's own area (shaders/worldtarget.hlsl).
	// G64 chunk 3 (section 0.61): inside the Terrain pass only pass 1 runs here; the draw joins the open run or opens one,
	// whose passes 2 and 3 run once when it is closed (MsaaRunFlush).
	const bool merge = MsaaMergeHere();
	// This fix-up's ID; the stamps are cleared when the IDs wrap (and at World begin, when made), so an ID is unique among
	// the stamps since their last clear. A run is never open here with ID 255 (MsaaRunBeforeDraw closed it).
	if (m_msaaStampId == 0 || m_msaaStampId >= 255)
	{
		MsaaRunClose();
		const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		m_context->ClearRenderTargetView(m_msaaCoverRTV, zero);
		m_context->ClearRenderTargetView(m_msaaValidRTV, zero);
		m_msaaStampId = 0;
		++m_msaaStampClears;
	}
	const UINT id = ++m_msaaStampId;
	m_context->PSSetConstantBuffers(5, 1, &m_msaaIdConstants[id]);	// (id, samples, id, id)
	// 1. The ID into every sample the draw covers and passes (its depth/stencil state and reference; it writes neither).
	if (merge && m_msaaOverlapCheck && EnsureMsaaOverlapObjects())
	{
		// testing aid: and 1/255 more into the run's per-sample write count
		if (!m_msaaRun.open)
		{
			const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			m_context->ClearRenderTargetView(m_msaaCountRTV, zero);
		}
		ID3D11RenderTargetView* targets[2] = { m_msaaCoverRTV, m_msaaCountRTV };
		m_context->OMSetRenderTargets(2, targets, m_targetDSV);
		m_context->OMSetBlendState(m_msaaCountBlend, nullptr, m_bound.sampleMask);
		m_context->PSSetShader(m_msaaCoverCountPS, nullptr, 0);
	}
	else
	{
		m_context->OMSetRenderTargets(1, &m_msaaCoverRTV, m_targetDSV);
		m_context->OMSetBlendState(m_msaaBlendStates[0x1], nullptr, m_bound.sampleMask);
		m_context->PSSetShader(m_msaaCoverPS, nullptr, 0);
	}
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	if (merge)
	{
		if (!m_msaaRun.open)
		{
			m_msaaRun.open = true;
			m_msaaRun.first = id;
			m_msaaRun.writeMask = m_outMsaaWriteMask & 0xF;
			m_msaaRun.viewport = m_bound.viewport;
		}
		m_msaaRun.last = id;
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	}
	else
	{
		// 2. Single sample, no depth buffer (the stamps hold the tests' result): where every stamp is the ID and the samples
		//    differ, their average into the scratch and the ID into "valid".
		ID3D11RenderTargetView* scratch[2] = { m_worldAverageRTV, m_msaaValidRTV };
		m_context->OMSetRenderTargets(2, scratch, nullptr);
		ID3D11ShaderResourceView* reads[2] = { m_msaaCoverSRV, m_worldSRV };
		m_context->PSSetShaderResources(16, 2, reads);
		m_context->OMSetBlendState(m_msaaBlendStates[0xF], nullptr, m_bound.sampleMask);
		m_context->PSSetShader(m_msaaAveragePS, nullptr, 0);
		if (indexed)
			m_context->DrawIndexed(count, start, baseVertex);
		else
			m_context->Draw(count, start);
		if (m_msaaAverageCheck)
			MsaaAverageCheckAfterPass2(id, id);	// self-test only
		// 3. Unblended into the world target with the draw's tests and write mask: the scratch where "valid" is the ID.
		ID3D11ShaderResourceView* none[2] = {};
		m_context->PSSetShaderResources(16, 2, none);	// the world target and the stamps, before they are bound as targets again
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
		ID3D11ShaderResourceView* results[2] = { m_worldAverageSRV, m_msaaValidSRV };
		m_context->PSSetShaderResources(18, 2, results);
		m_context->PSSetShader(m_msaaBlendPS, nullptr, 0);
		m_context->OMSetBlendState(m_msaaBlendStates[m_outMsaaWriteMask & 0xF], nullptr, m_bound.sampleMask);
		if (indexed)
			m_context->DrawIndexed(count, start, baseVertex);
		else
			m_context->Draw(count, start);
		m_context->PSSetShaderResources(18, 2, none);	// the scratch and "valid", before the next fix-up's pass 2 binds them as targets
	}
	m_context->PSSetShader(m_bound.ps, nullptr, 0);
	m_context->OMSetBlendState(m_bound.blend, nullptr, m_bound.sampleMask);
	++m_msaaBlendDraws;
	NotePassEvent("world-msaablend");
	if (!m_msaaBlendLogged)
	{
		m_msaaBlendLogged = true;
		Log("D3D8on11: world target: first blended draw into the HDR target with the 8-bit target's MSAA rule (fully covered pixels from their average) "
			"at present %llu", m_presents);
	}
}

bool NativeDevice8::MsaaMergeHere() const
{
	if (m_msaaMerge == 0 || m_phEnabled || m_passDepth <= 0 || !(m_passOpen & (1u << REMASTER_PASS_WORLD)))
		return false;
	return m_passStack[m_passDepth - 1] == (int)REMASTER_PASS_TERRAIN;
}

void NativeDevice8::MsaaRunBeforeDrawSlow(bool fan)
{
	// The draw joins the open run only as one more fix-up of the Terrain pass with the run's write mask and viewport, and
	// while an ID is left (the stamps are never cleared inside a run). Any other draw closes the run first: the run's
	// passes 2 and 3 must see the world target as its draws left it.
	const bool joins = !fan && m_outMsaaBlend && m_bound.valid && MsaaMergeHere() && m_msaaStampId < 255 && m_targetRTV == m_worldRTV
		&& (m_outMsaaWriteMask & 0xF) == m_msaaRun.writeMask && memcmp(&m_bound.viewport, &m_msaaRun.viewport, sizeof(D3D11_VIEWPORT)) == 0;
	if (!joins)
		MsaaRunFlush();
}

void NativeDevice8::MsaaRunFlush()
{
	// G64 chunk 3: passes 2 and 3 of the run, once, over the run's viewport (a full-screen triangle, no depth buffer: the
	// stamps carry every draw's coverage and depth/stencil result). Exact against one pass 2/3 per draw while no two draws of
	// the run share a sample (each pixel is then fully stamped by at most one draw and its samples are as that draw left
	// them); the testing aid -d3d11MsaaOverlap counts the shared samples.
	const MsaaRun run = m_msaaRun;
	m_msaaRun.open = false;
	if (!run.open || m_lost || !m_context || !m_worldAverageRTV || !m_worldRTV || !m_worldSRV || !m_msaaStampConstants || !m_worldVS)
		return;
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(m_context->Map(m_msaaStampConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		LogOnce("world.msaablend.map", "world target: the MSAA blend fix-up's constants could not be written; that run stays per sample");
		return;
	}
	const UINT range[4] = { run.first, m_sampleCount, run.first, run.last };
	memcpy(mapped.pData, range, sizeof(range));
	m_context->Unmap(m_msaaStampConstants, 0);
	m_context->PSSetConstantBuffers(5, 1, &m_msaaStampConstants);
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_worldVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &run.viewport);
	if (m_msaaOverlapCheck && m_msaaCountSRV)
		MsaaOverlapCount(run.first, run.last);	// testing aid
	// 2. Where every stamp is the same ID of the run and the samples differ: their average into the scratch, the ID into valid.
	ID3D11RenderTargetView* scratch[2] = { m_worldAverageRTV, m_msaaValidRTV };
	m_context->OMSetRenderTargets(2, scratch, nullptr);
	ID3D11ShaderResourceView* reads[2] = { m_msaaCoverSRV, m_worldSRV };
	m_context->PSSetShaderResources(16, 2, reads);
	m_context->OMSetBlendState(m_msaaBlendStates[0xF], nullptr, 0xFFFFFFFF);
	m_context->PSSetShader(m_msaaAveragePS, nullptr, 0);
	m_context->Draw(3, 0);
	if (m_msaaAverageCheck)
		MsaaAverageCheckAfterPass2(run.first, run.last);	// self-test only
	// 3. The scratch into every sample of the pixels valid marks with an ID of the run, with the draws' write mask.
	ID3D11ShaderResourceView* none[2] = {};
	m_context->PSSetShaderResources(16, 2, none);
	m_context->OMSetRenderTargets(1, &m_worldRTV, nullptr);
	ID3D11ShaderResourceView* results[2] = { m_worldAverageSRV, m_msaaValidSRV };
	m_context->PSSetShaderResources(18, 2, results);
	m_context->PSSetShader(m_msaaBlendPS, nullptr, 0);
	m_context->OMSetBlendState(m_msaaBlendStates[run.writeMask], nullptr, 0xFFFFFFFF);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(18, 2, none);
	const unsigned long long draws = run.last - run.first + 1;
	++m_msaaRuns;
	m_msaaRunDraws += draws;
	if (draws > m_msaaRunLongest)
		m_msaaRunLongest = draws;
	if (draws == 1)
		++m_msaaRunSingles;
	NotePassEvent("world-msaablend-run");
	// What the D3D8 path bound (m_bound) goes back, so a draw call that closed the run draws with its own state.
	if (m_bound.valid)
	{
		m_context->OMSetRenderTargets(1, &m_bound.rtv, m_bound.dsv);
		m_context->RSSetViewports(1, &m_bound.viewport);
		m_context->IASetInputLayout(m_bound.layout);
		m_context->IASetPrimitiveTopology(m_bound.topology);
		m_context->VSSetShader(m_bound.vs, nullptr, 0);
		m_context->GSSetShader(m_bound.gs, nullptr, 0);
		m_context->RSSetState(m_bound.raster);
		m_context->PSSetShader(m_bound.ps, nullptr, 0);
		m_context->OMSetBlendState(m_bound.blend, nullptr, m_bound.sampleMask);
	}
	else
	{
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	}
}

bool NativeDevice8::EnsureMsaaOverlapObjects()
{
	if (m_msaaCountRTV && m_msaaOverlapStaging)
		return true;
	if (!m_msaaCover || !m_worldAverage)
		return false;
	HRESULT hr = S_OK;
	if (!m_msaaCoverCountPS)
		hr = m_device->CreatePixelShader(g_worldtarget_msaacovercount_ps, sizeof(g_worldtarget_msaacovercount_ps), nullptr, &m_msaaCoverCountPS);
	if (SUCCEEDED(hr) && !m_msaaOverlapPS)
		hr = m_device->CreatePixelShader(g_worldtarget_msaaoverlap_ps, sizeof(g_worldtarget_msaaoverlap_ps), nullptr, &m_msaaOverlapPS);
	if (SUCCEEDED(hr) && !m_msaaCountBlend)
	{
		D3D11_BLEND_DESC bd = {};
		bd.IndependentBlendEnable = TRUE;
		bd.RenderTarget[0].BlendEnable = FALSE;
		bd.RenderTarget[0].RenderTargetWriteMask = 0x1;
		D3D11_RENDER_TARGET_BLEND_DESC& c = bd.RenderTarget[1];
		c.BlendEnable = TRUE;
		c.SrcBlend = D3D11_BLEND_ONE;
		c.DestBlend = D3D11_BLEND_ONE;
		c.BlendOp = D3D11_BLEND_OP_ADD;
		c.SrcBlendAlpha = D3D11_BLEND_ONE;
		c.DestBlendAlpha = D3D11_BLEND_ONE;
		c.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		c.RenderTargetWriteMask = 0x1;
		hr = m_device->CreateBlendState(&bd, &m_msaaCountBlend);
	}
	D3D11_TEXTURE2D_DESC cd;
	m_msaaCover->GetDesc(&cd);
	cd.Format = DXGI_FORMAT_R8_UNORM;
	if (SUCCEEDED(hr) && !m_msaaCount)
		hr = m_device->CreateTexture2D(&cd, nullptr, &m_msaaCount);
	if (SUCCEEDED(hr) && !m_msaaCountRTV)
		hr = m_device->CreateRenderTargetView(m_msaaCount, nullptr, &m_msaaCountRTV);
	if (SUCCEEDED(hr) && !m_msaaCountSRV)
		hr = m_device->CreateShaderResourceView(m_msaaCount, nullptr, &m_msaaCountSRV);
	cd.Format = DXGI_FORMAT_R8_UINT;
	cd.SampleDesc.Count = 1;
	cd.SampleDesc.Quality = 0;
	cd.BindFlags = D3D11_BIND_RENDER_TARGET;
	if (SUCCEEDED(hr) && !m_msaaOverlap)
		hr = m_device->CreateTexture2D(&cd, nullptr, &m_msaaOverlap);
	if (SUCCEEDED(hr) && !m_msaaOverlapRTV)
		hr = m_device->CreateRenderTargetView(m_msaaOverlap, nullptr, &m_msaaOverlapRTV);
	cd.BindFlags = 0;
	cd.Usage = D3D11_USAGE_STAGING;
	cd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (SUCCEEDED(hr) && !m_msaaOverlapStaging)
		hr = m_device->CreateTexture2D(&cd, nullptr, &m_msaaOverlapStaging);
	if (FAILED(hr))
	{
		LogOnce("world.msaaoverlap.create", "world target: the -d3d11MsaaOverlap objects could not be created (hr 0x%08lX); not counted", (unsigned long)hr);
		m_msaaOverlapCheck = false;
		return false;
	}
	return true;
}

void NativeDevice8::MsaaOverlapCount(UINT first, UINT last)
{
	// Testing aid: per pixel of the run's viewport the samples whose pass-1 write count is 2 or more, read back (waits).
	const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	m_context->ClearRenderTargetView(m_msaaOverlapRTV, zero);
	m_context->OMSetRenderTargets(1, &m_msaaOverlapRTV, nullptr);
	m_context->PSSetShaderResources(20, 1, &m_msaaCountSRV);
	m_context->OMSetBlendState(m_msaaBlendStates[0xF], nullptr, 0xFFFFFFFF);
	m_context->PSSetShader(m_msaaOverlapPS, nullptr, 0);
	m_context->Draw(3, 0);
	ID3D11ShaderResourceView* none = nullptr;
	m_context->PSSetShaderResources(20, 1, &none);
	m_context->OMSetRenderTargets(0, nullptr, nullptr);
	m_context->CopyResource(m_msaaOverlapStaging, m_msaaOverlap);
	D3D11_MAPPED_SUBRESOURCE m;
	if (FAILED(m_context->Map(m_msaaOverlapStaging, 0, D3D11_MAP_READ, 0, &m)))
		return;
	D3D11_TEXTURE2D_DESC d;
	m_msaaOverlapStaging->GetDesc(&d);
	unsigned long long pixels = 0, samples = 0;
	for (UINT y = 0; y < d.Height; ++y)
	{
		const unsigned char* r = (const unsigned char*)m.pData + (size_t)y * m.RowPitch;
		for (UINT x = 0; x < d.Width; ++x)
		{
			pixels += r[x] ? 1 : 0;
			samples += r[x];
		}
	}
	m_context->Unmap(m_msaaOverlapStaging, 0);
	++m_msaaOverlapRuns;
	if (samples)
	{
		++m_msaaOverlapBadRuns;
		LogOnce("world.msaaoverlap.found", "world target: -d3d11MsaaOverlap: a merged run of MSAA blend fix-ups (IDs %u..%u) has %llu samples in %llu pixels written by "
			"two of its draws (present %llu)", first, last, samples, pixels, m_presents);
	}
	m_msaaOverlapPixels += pixels;
	m_msaaOverlapSamples += samples;
	if (m_presents >= m_msaaOverlapNextLog)
	{
		// the totals so far, about once a minute at 60 FPS (a run that is killed never writes the release summary)
		m_msaaOverlapNextLog = m_presents + 3600;
		Log("D3D8on11: -d3d11MsaaOverlap at present %llu: %llu runs (%llu fix-ups, longest %llu, %llu of one) checked, %llu with shared samples (%llu samples "
			"in %llu pixels)", m_presents, m_msaaOverlapRuns, m_msaaRunDraws, m_msaaRunLongest, m_msaaRunSingles, m_msaaOverlapBadRuns, m_msaaOverlapSamples,
			m_msaaOverlapPixels);
	}
}

// Self-test (rt_world.blendrule.average): pass 2's scratch against ResolveSubresource's FP16 average of the world target
// (unchanged by pass 2), on the pixels "valid" marks with this fix-up's ID. Reads back and waits: testing only.
void NativeDevice8::MsaaAverageCheckAfterPass2(UINT first, UINT last)
{
	D3D11_TEXTURE2D_DESC ad;
	m_worldAverage->GetDesc(&ad);
	if (!m_msaaCheckResolved)
	{
		D3D11_TEXTURE2D_DESC d = ad;
		d.BindFlags = 0;
		if (FAILED(m_device->CreateTexture2D(&d, nullptr, &m_msaaCheckResolved)))
			return;
		d.Usage = D3D11_USAGE_STAGING;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		for (int i = 0; i < 3; ++i)
		{
			d.Format = i == 2 ? DXGI_FORMAT_R8_UINT : ad.Format;
			if (FAILED(m_device->CreateTexture2D(&d, nullptr, &m_msaaCheckStaging[i])))
				return;
		}
	}
	m_context->ResolveSubresource(m_msaaCheckResolved, 0, m_worldColor, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
	m_context->CopyResource(m_msaaCheckStaging[0], m_msaaCheckResolved);
	m_context->CopyResource(m_msaaCheckStaging[1], m_worldAverage);
	m_context->CopyResource(m_msaaCheckStaging[2], m_msaaValid);
	D3D11_MAPPED_SUBRESOURCE m[3];
	int mapped = 0;
	for (; mapped < 3; ++mapped)
		if (FAILED(m_context->Map(m_msaaCheckStaging[mapped], 0, D3D11_MAP_READ, 0, &m[mapped])))
			break;
	if (mapped == 3)
	{
		auto ordered = [](unsigned short h) { return (h & 0x8000) ? -(int)(h & 0x7FFF) : (int)h; };
		for (UINT y = 0; y < ad.Height; ++y)
		{
			const unsigned short* r = (const unsigned short*)((const unsigned char*)m[0].pData + (size_t)y * m[0].RowPitch);
			const unsigned short* a = (const unsigned short*)((const unsigned char*)m[1].pData + (size_t)y * m[1].RowPitch);
			const unsigned char* v = (const unsigned char*)m[2].pData + (size_t)y * m[2].RowPitch;
			for (UINT x = 0; x < ad.Width; ++x)
			{
				if (v[x] < first || v[x] > last)
					continue;
				int worst = 0;
				for (int c = 0; c < 4; ++c)
				{
					const int d = abs(ordered(r[x * 4 + c]) - ordered(a[x * 4 + c]));
					worst = d > worst ? d : worst;
				}
				++m_msaaAverageCounts[0];
				++m_msaaAverageCounts[worst == 0 ? 1 : worst == 1 ? 2 : 3];
				if ((unsigned long long)worst > m_msaaAverageCounts[4])
					m_msaaAverageCounts[4] = (unsigned long long)worst;
			}
		}
	}
	for (int i = 0; i < mapped; ++i)
		m_context->Unmap(m_msaaCheckStaging[i], 0);
}

void NativeDevice8::MsaaAverageCheck(bool on, unsigned long long counts[5])
{
	if (counts)
		memcpy(counts, m_msaaAverageCounts, sizeof(m_msaaAverageCounts));
	if (on)
		memset(m_msaaAverageCounts, 0, sizeof(m_msaaAverageCounts));
	m_msaaAverageCheck = on;
}

void NativeDevice8::ReleaseWorldColor()
{
	SafeRelease(m_worldAverageSRV);	// W3c, G64 chunk 2
	SafeRelease(m_worldAverageRTV);
	SafeRelease(m_worldAverage);
	SafeRelease(m_msaaCoverSRV);
	SafeRelease(m_msaaCoverRTV);
	SafeRelease(m_msaaCover);
	SafeRelease(m_msaaValidSRV);
	SafeRelease(m_msaaValidRTV);
	SafeRelease(m_msaaValid);
	m_msaaStampId = 0;
	m_msaaRun.open = false;	// G64 chunk 3: its targets are gone (a resize, device loss or new settings)
	for (ID3D11Buffer*& b : m_msaaIdConstants)
		SafeRelease(b);
	m_msaaIdsReady = false;
	SafeRelease(m_msaaCountSRV);	// testing aid -d3d11MsaaOverlap
	SafeRelease(m_msaaCountRTV);
	SafeRelease(m_msaaCount);
	SafeRelease(m_msaaOverlapRTV);
	SafeRelease(m_msaaOverlap);
	SafeRelease(m_msaaOverlapStaging);
	SafeRelease(m_msaaCheckResolved);	// self-test
	for (ID3D11Texture2D*& t : m_msaaCheckStaging)
		SafeRelease(t);
	SafeRelease(m_worldSRV);
	SafeRelease(m_worldRTV);
	SafeRelease(m_worldColor);
	m_worldFormat = DXGI_FORMAT_UNKNOWN;
	m_worldTwin = false;
	// W4: the scaled world's own objects
	SafeRelease(m_worldDownSRV);
	SafeRelease(m_worldResolvedRTV);	// F3 chunk 2: the scaled HDR world's
	ReleaseBloom(false);	// F3 chunk 3: the bloom's pyramid (size-dependent)
	SafeRelease(m_hdrInterSRV);
	SafeRelease(m_hdrInterRTV);
	SafeRelease(m_hdrInter);
	SafeRelease(m_worldResolved);
	SafeRelease(m_worldDepthSRV);
	SafeRelease(m_worldDSV);
	SafeRelease(m_worldDepth);
	m_worldScaled = false;
	m_worldScaledWidth = m_worldScaledHeight = 0;
}

void NativeDevice8::SyncBackBufferFromWorld()
{
	MsaaRunClose();	// G64 chunk 3: a read of the world (or a write into it after this) sees the run finished
	if (!m_worldActive || m_lost || !m_context)
		return;
	if (m_worldScaled)
		RenderScaleDown();	// W4: the reader gets the picture the scene's end would give
	else if (WorldCopiesExactly(WORLD_BLIT_COPY, WorldAverages()))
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
	MsaaRunClose();	// G64 chunk 3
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
	MsaaRunClose();	// G64 chunk 3
	if (!m_worldActive || m_lost || !m_context)
		return;
	if (m_worldScaled)
		RenderScaleUp(&rect);	// W4: the written rectangle, each back-buffer pixel over the scaled pixels it covers
	else if (WorldCopiesExactly(WORLD_BLIT_COPY, false))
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
	SafeRelease(m_msaaBlendPS);	// W3c
	SafeRelease(m_msaaCoverPS);
	SafeRelease(m_msaaAveragePS);	// G64 chunk 2
	SafeRelease(m_msaaStampConstants);
	SafeRelease(m_msaaCoverCountPS);	// G64 chunk 3, testing aid
	SafeRelease(m_msaaOverlapPS);
	SafeRelease(m_msaaCountBlend);
	for (ID3D11BlendState*& b : m_msaaBlendStates)
		SafeRelease(b);
	m_msaaStatesReady = false;
	m_outMsaaBlend = false;
	SafeRelease(m_rsDownPS);	// W4
	SafeRelease(m_rsUpPS);
	SafeRelease(m_rsUpMSPS);
	SafeRelease(m_rsConstants);
	ReleaseHdr();	// F3 chunk 2
	m_targetScaled = false;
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
	if (m_worldSettings.target == REMASTER_WORLD_TARGET_HDR || m_msaaBlendDraws || m_msaaBlendSkipped)
	{
		snprintf(buf, sizeof(buf), "MSAA blend %s%s: %llu blended draws into the HDR target followed by the fix-up pass (fully covered pixels set to their "
			"average, as the 8-bit target blends them), %llu output states left per sample (not linear in the destination, writing depth or stencil, "
			"a point list or a fan), %llu clears of the coverage stamps", s_msaaBlendNames[m_worldSettings.msaaBlend < (UINT)REMASTER_WORLD_MSAA_BLEND_COUNT ? m_worldSettings.msaaBlend : 0],
			m_msaaBlendOverride >= 0 ? " (-d3d11MsaaBlend)" : "", m_msaaBlendDraws, m_msaaBlendSkipped, m_msaaStampClears);
		Log("D3D8on11: world target: %s", buf);
		TraceNote("device", "msaablend", buf);
		snprintf(buf, sizeof(buf), "MSAA blend runs (G64 chunk 3, merging %s): %llu runs of the Terrain pass's fix-ups with one pass 2/3 each, %llu fix-ups in "
			"them (longest %llu, %llu runs of one); overlap check %s: %llu runs checked, %llu with samples written by two of their draws (%llu samples in "
			"%llu pixels)", m_msaaMerge == 0 ? "off (-d3d11MsaaMerge)" : "on", m_msaaRuns, m_msaaRunDraws, m_msaaRunLongest, m_msaaRunSingles,
			m_msaaOverlapCheck ? "on (-d3d11MsaaOverlap)" : "off", m_msaaOverlapRuns, m_msaaOverlapBadRuns, m_msaaOverlapSamples, m_msaaOverlapPixels);
		Log("D3D8on11: world target: %s", buf);
		TraceNote("device", "msaarun", buf);
	}
	if (m_worldSettings.renderScale > 1.0f || m_worldScaledPasses)
	{
		snprintf(buf, sizeof(buf), "render scale %g (mip LOD bias %g): %llu World passes drawn into the scaled world, %llu downsamples into the back buffer "
			"(%llu scaled worlds ended at the scene's end, the others at the World pass's end or a Present), %llu upsamples of the back buffer into it; "
			"%llu began with the depth Clear's values after draws; render-target textures of the back buffer's size: %llu twins made, %llu bound, %llu "
			"copies of the scaled world into them, %llu downsampled, %llu upsampled, %llu pixel states sampling them", m_worldSettings.renderScale,
			m_worldSettings.lodBias, m_worldScaledPasses, m_worldScaleDowns, m_worldScaleSceneEnds, m_worldScaleUps, m_worldScaleDepthAfterDraws,
			m_scaleTwinMade, m_scaleTwinBinds, m_scaleTwinFromWorld, m_scaleTwinDowns, m_scaleTwinUps, m_scaleTwinSamples);
		Log("D3D8on11: world target: %s", buf);
		TraceNote("device", "renderscale", buf);
	}
}

// ---------------------------------------------------------------------------------------------------
// W4: render scale (PLAN.md "Next phase" W4, docs\DX11_DESIGN.md section 0.50)
//
// With RemasterWorldSettings.renderScale s above 1 the world target is an 8-bit target of s x the back buffer (rounded to
// whole pixels) with the back buffer's sample count and MSAA quality and its own depth/stencil buffer. BindTargets binds it
// (and its depth buffer for the automatic depth surface) wherever D3D8 binds the back buffer inside WORLD and sets
// m_targetScaled; while that is set PrepareDraw scales the D3D11 viewport, Clear scales its rectangles and ApplyPixelState
// adds lodBias to every stage's mip LOD bias. The vertex constants keep the D3D8 viewport: XYZRHW positions, point sizes and
// the D3D8 half-pixel offset are converted to clip space with it, so at the scaled viewport a D3D8 position u lands on
// s * (u + 0.5) of the scaled target, which is the centre of the same picture position (the scaled pixels of back-buffer
// pixel i are those whose centres lie in [i, i + 1) x s). GetViewport and every surface keep their D3D8 values. Only a point
// sprite's texture coordinates, which the pixel shader computes from its pixel position, need the scale itself (G61,
// section 0.52: gs_point gives the sprite's square in the target's pixels, FFVSConstants pointScale.w / pointFlags.w).

LONG NativeDevice8::ScaledEdgeX(LONG v) const
{
	return (LONG)ceil((double)v * m_worldScaledWidth / m_pp.BackBufferWidth - 0.5);
}

LONG NativeDevice8::ScaledEdgeY(LONG v) const
{
	return (LONG)ceil((double)v * m_worldScaledHeight / m_pp.BackBufferHeight - 0.5);
}

HRESULT NativeDevice8::CreateScaledWorld(UINT width, UINT height, DXGI_FORMAT format, const char*& what)
{
	// F3 chunk 2: R16G16B16A16_FLOAT with the HDR target and a curve (its resolve and downsample: shaders/hdrpost.hlsl)
	const bool hdr = format == DXGI_FORMAT_R16G16B16A16_FLOAT;
	D3D11_TEXTURE2D_DESC sceneDesc;
	m_sceneColor->GetDesc(&sceneDesc);
	if (width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || width < 1 || height < 1)
	{
		what = "scaled world target (larger than 16384 pixels)";
		return E_INVALIDARG;
	}
	const bool ms = sceneDesc.SampleDesc.Count > 1;
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = width;
	td.Height = height;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = hdr ? format : DXGI_FORMAT_B8G8R8A8_TYPELESS;	// UNORM views; with MSAA the resolve goes through the Present resolve's view (ResolveFormat)
	td.SampleDesc = sceneDesc.SampleDesc;	// the back buffer's sample count and quality (its sample pattern)
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	what = "scaled world target";
	HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_worldColor);
	D3D11_RENDER_TARGET_VIEW_DESC rvd = {};
	rvd.Format = hdr ? format : DXGI_FORMAT_B8G8R8A8_UNORM;
	rvd.ViewDimension = ms ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
	D3D11_SHADER_RESOURCE_VIEW_DESC svd = {};
	svd.Format = rvd.Format;
	if (ms)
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
	if (SUCCEEDED(hr))
	{
		// The downsample reads one sample per pixel: with MSAA the resolved copy (the same resolve as Present's), else the
		// scaled world itself.
		D3D11_SHADER_RESOURCE_VIEW_DESC dvd = {};
		dvd.Format = rvd.Format;
		dvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		dvd.Texture2D.MipLevels = 1;
		if (ms)
		{
			D3D11_TEXTURE2D_DESC rd = td;
			rd.SampleDesc.Count = 1;
			rd.SampleDesc.Quality = 0;
			rd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (hdr ? D3D11_BIND_RENDER_TARGET : 0);	// HDR: written by hdrpost.hlsl ps_resolve_ms
			what = "scaled world's resolve target";
			hr = m_device->CreateTexture2D(&rd, nullptr, &m_worldResolved);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_worldResolved, &dvd, &m_worldDownSRV);
			if (SUCCEEDED(hr) && hdr)
				hr = m_device->CreateRenderTargetView(m_worldResolved, nullptr, &m_worldResolvedRTV);
		}
		else
		{
			hr = m_device->CreateShaderResourceView(m_worldColor, &dvd, &m_worldDownSRV);
		}
	}
	if (SUCCEEDED(hr))
	{
		D3D11_TEXTURE2D_DESC dd = td;
		dd.Format = DXGI_FORMAT_R24G8_TYPELESS;
		// F4 chunk 3: the ambient occlusion reads it (lossless: the depths are the same); rscale: the shadow map and soft particles
		// read it too (a shader-resource view); where the device cannot make a readable depth buffer (a multisampled one below
		// feature level 10.1) the scaled world is made without it, and both refuse it; F9: TAA reads it too
		// (the closest depth at the scaled size)
		dd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
		what = "scaled world's depth buffer";
		hr = m_device->CreateTexture2D(&dd, nullptr, &m_worldDepth);
		const bool readable = SUCCEEDED(hr);
		if (!readable)
		{
			// the typeless format is not allowed below feature level 10.0: retry with the plain depth format (the view format is the same)
			dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
			dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
			hr = m_device->CreateTexture2D(&dd, nullptr, &m_worldDepth);
		}
		if (SUCCEEDED(hr))
		{
			D3D11_DEPTH_STENCIL_VIEW_DESC dsv = {};
			dsv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
			dsv.ViewDimension = ms ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
			hr = m_device->CreateDepthStencilView(m_worldDepth, &dsv, &m_worldDSV);
			D3D11_SHADER_RESOURCE_VIEW_DESC dsrv = {};
			dsrv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			if (ms)
			{
				dsrv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
			}
			else
			{
				dsrv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				dsrv.Texture2D.MipLevels = 1;
			}
			if (SUCCEEDED(hr) && (!readable || FAILED(m_device->CreateShaderResourceView(m_worldDepth, &dsrv, &m_worldDepthSRV))))
			{
				SafeRelease(m_worldDepthSRV);
				LogOnce("world.depth.srv", "the scaled world's depth buffer could not be made readable by shaders; the shadow map and soft particles "
					"stay classic at a render scale");
			}
		}
	}
	if (FAILED(hr))
		return hr;
	m_worldFormat = hdr ? format : DXGI_FORMAT_B8G8R8A8_UNORM;
	m_worldTwin = false;
	m_worldScaled = true;
	m_worldScaledWidth = width;
	m_worldScaledHeight = height;
	m_worldTargetInUse = m_worldSettings.target;
	const double px = hdr ? 8.0 : 4.0;
	const double mb = (double)width * height * td.SampleDesc.Count * (px + 4.0) / (1024.0 * 1024.0) + (ms ? (double)width * height * px / (1024.0 * 1024.0) : 0.0);
	Log("D3D8on11: world target made: %ux%u %s + D24S8, %u sample(s), render scale %g of %ux%u, mip LOD bias %g, %.1f MB", width, height,
		hdr ? "R16G16B16A16_FLOAT" : "B8G8R8A8_UNORM", td.SampleDesc.Count, m_worldSettings.renderScale, m_pp.BackBufferWidth, m_pp.BackBufferHeight, m_worldSettings.lodBias, mb);
	return S_OK;
}

void NativeDevice8::RenderScalePass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* src, UINT slot, ID3D11RenderTargetView* dst, const D3D11_VIEWPORT& vp,
	const float constants[8])
{
	if (memcmp(constants, m_rsConstantsShadow, sizeof(m_rsConstantsShadow)) != 0)
	{
		m_context->UpdateSubresource(m_rsConstants, 0, nullptr, constants, 0, 0);
		memcpy(m_rsConstantsShadow, constants, sizeof(m_rsConstantsShadow));
	}
	ID3D11ShaderResourceView* nulls[16] = {};
	m_context->PSSetShaderResources(0, 16, nulls);	// the destination may be bound as a texture of a stage
	m_context->OMSetRenderTargets(1, &dst, nullptr);
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_worldVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ps, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_rsConstants);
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

void NativeDevice8::RenderScaleDown()
{
	if (m_worldScaled && m_worldFormat == DXGI_FORMAT_R16G16B16A16_FLOAT)
	{
		HdrScaleDown(m_sceneRTV);	// F3 chunk 2: the float scaled world into the 8-bit back buffer (a reader inside World: no curve, clamped)
		return;
	}
	if (!m_worldScaled || !m_worldDownSRV || !m_sceneRTV || !m_rsDownPS)
		return;
	if (m_sampleCount > 1)
		m_context->ResolveSubresource(m_worldResolved, 0, m_worldColor, 0, ResolveFormat());
	const float sx = (float)m_worldScaledWidth / (float)m_pp.BackBufferWidth, sy = (float)m_worldScaledHeight / (float)m_pp.BackBufferHeight;
	// Averaged in linear light when the MSAA resolve is gamma-correct (G15), so supersampled edges look like MSAA's. F2: at a
	// fractional scale the game asks for a contrast-adaptive sharpen after the average (RemasterWorldSettings.sharpen; 0 = none).
	const float c[8] = { sx, sy, 1.0f / sx, 1.0f / sy, (float)m_worldScaledWidth, (float)m_worldScaledHeight, m_parent->SrgbResolve() ? 1.0f : 0.0f,
		m_worldSettings.sharpen };
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
	RenderScalePass(m_rsDownPS, m_worldDownSRV, 0, m_sceneRTV, vp, c);
	++m_worldScaleDowns;
}

void NativeDevice8::RenderScaleUp(const RECT* rect)
{
	if (!m_worldScaled || !m_sceneColorSRV || !m_worldRTV || !m_rsUpPS)
		return;
	const bool ms = m_sampleCount > 1;
	const float sx = (float)m_worldScaledWidth / (float)m_pp.BackBufferWidth, sy = (float)m_worldScaledHeight / (float)m_pp.BackBufferHeight;
	const float c[8] = { sx, sy, 1.0f / sx, 1.0f / sy, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 0.0f };
	D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_worldScaledWidth, (float)m_worldScaledHeight, 0.0f, 1.0f };
	if (rect)
	{
		// The scaled pixels whose centres lie in the rectangle (the ones the nearest lookup maps into it)
		const LONG l = ScaledEdgeX(rect->left), t = ScaledEdgeY(rect->top), r = ScaledEdgeX(rect->right), b = ScaledEdgeY(rect->bottom);
		if (r <= l || b <= t)
			return;
		vp.TopLeftX = (float)l;
		vp.TopLeftY = (float)t;
		vp.Width = (float)(r - l);
		vp.Height = (float)(b - t);
	}
	RenderScalePass(ms ? m_rsUpMSPS : m_rsUpPS, m_sceneColorSRV, ms ? 1 : 0, m_worldRTV, vp, c);
	++m_worldScaleUps;
}

// ---------------------------------------------------------------------------------------------------
// W4 (G59, docs\DX11_DESIGN.md section 0.52): scale twins of render-target textures of the back buffer's size
//
// The screen filters (W3DShaderManager: the black-and-white and motion-blur filters) draw the world into a render-target
// texture of the back buffer's size and then draw that texture over the back buffer; the heat haze (W3DSmudge) copies the
// back buffer into such a texture and draws parts of it back. Inside the scaled world those textures would hold a 1x picture
// that the scaled world then upsamples, softer than the world around it. So while the scaled world is in effect such a
// texture gets a twin of the scaled world's size (GpuTexture::ScaleTwin): BindTargets binds the twin in its place (scaled
// like the world: viewport, Clear rectangles, LOD bias, ZBIAS, point sprites; its depth the scaled world's), the heat
// haze's CopyRects of the back buffer gives the twin the scaled world's own pixels, and every draw samples the twin in the
// texture's place. The texture's own D3D11 copy gets the twin's picture (the world's area-weighted downsample) before it is
// read (CopyRects, UpdateTexture) or drawn into at its own size; a write into it goes into the twin as well (nearest). With
// the render scale off nothing here runs: ScaleTwinCandidate is null and no texture has a twin.

GpuTexture* NativeDevice8::ScaleTwinCandidate(Surface8* s) const
{
	if (!m_worldScaled || !m_worldActive || !m_worldRTV || !s || s == m_backBuffer)
		return nullptr;
	GpuTexture* g = s->Owner();
	if (!g || g->Faces() != 1 || g->Levels() != 1 || !(g->Usage() & D3DUSAGE_RENDERTARGET) || g->Gpu().conv == GpuConv::Depth || s->Samples() > 1
		|| s->Desc().Width != m_pp.BackBufferWidth || s->Desc().Height != m_pp.BackBufferHeight)
		return nullptr;
	return g;
}

bool NativeDevice8::ScaleTwinEnsure(GpuTexture* g, Surface8* level)
{
	if (!m_rsDownPS || !m_rsUpPS || !m_worldVS || !g->Texture())	// Texture(): a twin of a lost device is released here
		return false;
	GpuTexture::ScaleTwin& t = g->Twin();
	if (t.texture && (t.width != m_worldScaledWidth || t.height != m_worldScaledHeight))
	{
		// The render scale or the size changed: the old twin's picture goes into the texture first
		if (t.current)
			ScaleTwinRetire(level);
		g->ReleaseTwin();
	}
	if (t.texture)
		return true;
	D3D11_TEXTURE2D_DESC td;
	g->Texture()->GetDesc(&td);
	td.Width = m_worldScaledWidth;
	td.Height = m_worldScaledHeight;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.SampleDesc.Count = 1;
	td.SampleDesc.Quality = 0;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	td.CPUAccessFlags = 0;
	td.MiscFlags = 0;
	D3D11_RENDER_TARGET_VIEW_DESC rvd = {};
	rvd.Format = g->Gpu().dxgi;
	rvd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
	D3D11_SHADER_RESOURCE_VIEW_DESC svd = {};
	svd.Format = g->Gpu().dxgi;
	svd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	svd.Texture2D.MipLevels = 1;
	HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &t.texture);
	if (SUCCEEDED(hr))
		hr = m_device->CreateRenderTargetView(t.texture, &rvd, &t.rtv);
	if (SUCCEEDED(hr))
		hr = m_device->CreateShaderResourceView(t.texture, &svd, &t.srv);
	if (FAILED(hr))
	{
		g->ReleaseTwin();
		LogOnce("renderscale.twin.failed", "render scale: making a %ux%u %s twin of a render-target texture failed (0x%08lX); it is drawn at its own size",
			m_worldScaledWidth, m_worldScaledHeight, FormatName(g->Format()), (unsigned long)hr);
		return false;
	}
	t.width = m_worldScaledWidth;
	t.height = m_worldScaledHeight;
	++m_scaleTwinMade;
	LogOnce("renderscale.twin", "render scale: a render-target texture of the back buffer's size (%s; the screen filter's or the heat haze's) is drawn "
		"and sampled at %ux%u inside the scaled world (present %llu)", FormatName(g->Format()), t.width, t.height, m_presents);
	return true;
}

bool NativeDevice8::ScaleTwinBind(GpuTexture* g, Surface8* level)
{
	if (!ScaleTwinEnsure(g, level))
		return false;
	GpuTexture::ScaleTwin& t = g->Twin();
	if (!t.current)
	{
		ScaleTwinUp(g, nullptr);	// what the texture holds (the motion-blur filter draws over the last frame)
		t.current = true;
	}
	t.levelStale = true;	// drawn into from now on
	++m_scaleTwinBinds;
	return true;
}

void NativeDevice8::ScaleTwinRead(Surface8* s)
{
	GpuTexture* g = s ? s->Owner() : nullptr;
	if (!g || !g->Twin().current || !g->Twin().levelStale)
		return;
	ScaleTwinDown(g, s);
	// While the twin is the target, later draws make the texture's copy older again
	g->Twin().levelStale = m_targetResource == g->Twin().texture;
}

void NativeDevice8::ScaleTwinAfterWrite(Surface8* s, const std::vector<RECT>& rects, const std::vector<POINT>& points)
{
	GpuTexture* g = s ? s->Owner() : nullptr;
	if (!g || !g->Twin().current)
		return;
	for (size_t i = 0; i < rects.size(); ++i)
	{
		const RECT written = { points[i].x, points[i].y, points[i].x + rects[i].right - rects[i].left, points[i].y + rects[i].bottom - rects[i].top };
		ScaleTwinUp(g, &written);
	}
}

void NativeDevice8::ScaleTwinRetire(Surface8* s)
{
	GpuTexture* g = s ? s->Owner() : nullptr;
	if (!g || !g->Twin().current)
		return;
	if (g->Twin().levelStale)
		ScaleTwinDown(g, s);
	g->Twin().current = false;
	g->Twin().levelStale = false;
	TouchAllState();	// the stages sample the texture's own copy again
}

void NativeDevice8::ScaleTwinDown(GpuTexture* g, Surface8* level)
{
	GpuTexture::ScaleTwin& t = g->Twin();
	ID3D11RenderTargetView* dst = level->RTV();
	if (!dst || !t.srv || !m_rsDownPS || !m_worldVS || m_lost || !m_context)
	{
		LogOnce("renderscale.twin.down", "render scale: a render-target texture's twin could not be downsampled into it; it keeps its older picture");
		t.levelStale = false;
		return;
	}
	const float w = (float)level->Desc().Width, h = (float)level->Desc().Height;
	const float sx = (float)t.width / w, sy = (float)t.height / h;
	const float c[8] = { sx, sy, 1.0f / sx, 1.0f / sy, (float)t.width, (float)t.height, m_parent->SrgbResolve() ? 1.0f : 0.0f, 0.0f };
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, w, h, 0.0f, 1.0f };
	RenderScalePass(m_rsDownPS, t.srv, 0, dst, vp, c);
	t.levelStale = false;
	++m_scaleTwinDowns;
}

void NativeDevice8::ScaleTwinUp(GpuTexture* g, const RECT* rect)
{
	GpuTexture::ScaleTwin& t = g->Twin();
	ID3D11ShaderResourceView* src = g->SRV();
	if (!src || !t.rtv || !m_rsUpPS || !m_worldVS || m_lost || !m_context)
		return;
	const UINT w = g->Surface(0, 0)->Desc().Width, h = g->Surface(0, 0)->Desc().Height;
	const float sx = (float)t.width / (float)w, sy = (float)t.height / (float)h;
	const float c[8] = { sx, sy, 1.0f / sx, 1.0f / sy, (float)w, (float)h, 0.0f, 0.0f };
	D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)t.width, (float)t.height, 0.0f, 1.0f };
	if (rect)
	{
		// The twin's pixels whose centres lie in the rectangle (the ones the nearest lookup maps into it)
		const LONG l = (LONG)ceil((double)rect->left * t.width / w - 0.5), r = (LONG)ceil((double)rect->right * t.width / w - 0.5);
		const LONG tp = (LONG)ceil((double)rect->top * t.height / h - 0.5), b = (LONG)ceil((double)rect->bottom * t.height / h - 0.5);
		if (r <= l || b <= tp)
			return;
		vp.TopLeftX = (float)l;
		vp.TopLeftY = (float)tp;
		vp.Width = (float)(r - l);
		vp.Height = (float)(b - tp);
	}
	RenderScalePass(m_rsUpPS, src, 0, t.rtv, vp, c);
	++m_scaleTwinUps;
}

} // namespace d3d8on11
