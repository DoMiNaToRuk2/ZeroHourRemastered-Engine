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

// D3D8on11 native renderer, F3 chunk 2 (PLAN.md F3, docs\DX11_DESIGN.md sections 0.64 and 0.65): tone mapping of the HDR world
// target (IRemasterD3D11Ext version 9: the RemasterTonemap curves, RemasterHdrSettings).
//
// With RemasterWorldSettings.tonemap NEUTRAL (the default, and RemasterHDR alone) nothing here runs: W3 writes the HDR world
// back at WORLD's end as before. With a curve (CLAMP, ACES, ACES_FULL, HUE) the HDR world is written back where the game
// reports its 3D scene complete (WorldSceneDone, d3d8on11_post.cpp), through the exposure and the curve
// (shaders/hdrpost.hlsl), sample by sample with MSAA, so Present's resolve is unchanged; the drawables' icon UI, floating
// text, the 2D scene, the UI and the mouse are then drawn into the 8-bit back buffer at their original pixels and are not
// touched by the curve. F1's post-AA runs after it on the curve's 8-bit picture. If no WorldSceneDone came, WORLD's end (or a
// Present / Reset with WORLD open) writes it back the same way (counted, logged once). With a render scale the world is an
// R16G16B16A16_FLOAT target of s x the back buffer: it is resolved (with MSAA, in linear light), downsampled (W4's box, F2's
// sharpen limited to the neighbourhood) into a 1x float intermediate, and that is written back through the curve into every
// sample. A reader of the back buffer inside WORLD gets the same downsample clamped to 8 bits (no curve), as with W3.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "hdrpost_tonemap_ps.h"
#include "hdrpost_tonemap_ms_ps.h"
#include "hdrpost_resolve_ms_ps.h"
#include "hdrpost_down_ps.h"

#include <math.h>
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

/// The filmic fit's exposure: ACES_fit(0.18 x this) = 0.18 (mid-grey kept), solved once for Narkowicz's five constants
const float kAcesFullExposure = 0.72317f;

/// shaders/hdrpost.hlsl's variant numbers (g_hdr0.y) for RemasterTonemap; 5 = the hdr debug view
float VariantOf(UINT tonemap)
{
	switch (tonemap)
	{
	case REMASTER_TONEMAP_ACES: return 2.0f;
	case REMASTER_TONEMAP_ACES_FULL: return 3.0f;
	case REMASTER_TONEMAP_HUE: return 4.0f;
	default: return 1.0f;	// CLAMP (and NEUTRAL, which never gets here)
	}
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 9

BOOL NativeDevice8::SetHdrSettings(const RemasterHdrSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterHdrSettings))
	{
		++m_hdrSettingsRefused;
		LogOnce("hdr.settings.size", "SetHdrSettings: a wrong size was refused; the settings are unchanged");
		return FALSE;
	}
	const bool reservedZero = !settings->reserved[0] && !settings->reserved[1] && !settings->reserved[2] && !settings->reserved[3];
	if (!(settings->tonemapStrength >= 0.0f && settings->tonemapStrength <= 1.0f) || !(settings->knee >= 0.5f && settings->knee <= 0.99f)
		|| !(settings->whitePoint > 1.0f && settings->whitePoint <= 64.0f) || settings->bloom != 0 || !reservedZero)
	{
		++m_hdrSettingsRefused;
		LogOnce("hdr.settings.invalid", "SetHdrSettings: strength %g, knee %g, white point %g, bloom %u refused (out of range: strength 0..1, knee 0.5..0.99, "
			"white point above 1 up to 64; bloom comes with F3 chunk 3); the settings are unchanged", settings->tonemapStrength, settings->knee,
			settings->whitePoint, settings->bloom);
		return FALSE;
	}
	if (settings->tonemapStrength != m_hdrSettings.tonemapStrength || settings->knee != m_hdrSettings.knee || settings->whitePoint != m_hdrSettings.whitePoint)
		Log("D3D8on11: HDR settings: curve strength %g, knee %g, white point %g (from the next write-back)", settings->tonemapStrength, settings->knee,
			settings->whitePoint);
	m_hdrSettings = *settings;
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

bool NativeDevice8::EnsureHdrObjects(bool scaled)
{
	if (m_hdrFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_hdrTonemapPS)
	{
		what = "shaders";
		hr = m_device->CreatePixelShader(g_hdrpost_tonemap_ps, sizeof(g_hdrpost_tonemap_ps), nullptr, &m_hdrTonemapPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_tonemap_ms_ps, sizeof(g_hdrpost_tonemap_ms_ps), nullptr, &m_hdrTonemapMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_resolve_ms_ps, sizeof(g_hdrpost_resolve_ms_ps), nullptr, &m_hdrResolvePS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_down_ps, sizeof(g_hdrpost_down_ps), nullptr, &m_hdrDownPS);
		if (SUCCEEDED(hr))
		{
			what = "constant buffer";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = 64;
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_hdrConstants);
			for (float& f : m_hdrConstantsShadow)
				f = -1.0f;
		}
	}
	if (SUCCEEDED(hr) && scaled && !m_hdrInter)
	{
		what = "1x float intermediate";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_pp.BackBufferWidth;
		td.Height = m_pp.BackBufferHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_hdrInter);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_hdrInter, nullptr, &m_hdrInterRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_hdrInter, nullptr, &m_hdrInterSRV);
		if (SUCCEEDED(hr))
			Log("D3D8on11: HDR: the scaled world's 1x float intermediate made: %ux%u R16G16B16A16_FLOAT, %.1f MB", td.Width, td.Height,
				(double)td.Width * td.Height * 8 / (1024.0 * 1024.0));
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: HDR: the %s could not be created (hr 0x%08lX); the HDR world is written back with the plain clamp until the next Reset",
			what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "hdr.create", what ? what : "objects");
		ReleaseHdr();
		m_hdrFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::HdrPass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* src, UINT slot, ID3D11RenderTargetView* dst, const D3D11_VIEWPORT& vp,
	const float constants[16])
{
	if (memcmp(constants, m_hdrConstantsShadow, sizeof(m_hdrConstantsShadow)) != 0)
	{
		m_context->UpdateSubresource(m_hdrConstants, 0, nullptr, constants, 0, 0);
		memcpy(m_hdrConstantsShadow, constants, sizeof(m_hdrConstantsShadow));
	}
	ID3D11ShaderResourceView* nulls[16] = {};
	m_context->PSSetShaderResources(0, 16, nulls);	// the destination may be bound as a texture of a stage
	m_context->OMSetRenderTargets(1, &dst, nullptr);
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_worldVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ps, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_hdrConstants);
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

void NativeDevice8::HdrScaleDown(ID3D11RenderTargetView* dst)
{
	if (!m_worldScaled || !m_worldDownSRV || !dst || !EnsureHdrObjects(false))
		return;
	const bool srgb = m_parent->SrgbResolve();
	const float sx = (float)m_worldScaledWidth / (float)m_pp.BackBufferWidth, sy = (float)m_worldScaledHeight / (float)m_pp.BackBufferHeight;
	float c[16] = { 1.0f, 1.0f, 1.0f, 0.85f, 2.5f, kAcesFullExposure, 0.0f, 0.0f, sx, sy, 1.0f / sx, 1.0f / sy, (float)m_worldScaledWidth,
		(float)m_worldScaledHeight, srgb ? 1.0f : 0.0f, m_worldSettings.sharpen };
	if (m_sampleCount > 1 && m_worldResolvedRTV)
	{
		// One pixel's samples averaged (gamma-correctly when Present's resolve is), the same picture the 8-bit scaled world's
		// ResolveSubresource gives, unclamped; it is also what the heat haze's copy reads (ScaleTwinFromWorld)
		const D3D11_VIEWPORT rvp = { 0.0f, 0.0f, (float)m_worldScaledWidth, (float)m_worldScaledHeight, 0.0f, 1.0f };
		HdrPass(m_hdrResolvePS, m_worldSRV, 1, m_worldResolvedRTV, rvp, c);
	}
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
	HdrPass(m_hdrDownPS, m_worldDownSRV, 0, dst, vp, c);
	++m_worldScaleDowns;
}

void NativeDevice8::HdrWriteBack()
{
	const bool range = m_debugView == REMASTER_DEBUG_VIEW_HDR;
	const bool scaled = m_worldScaled;
	ID3D11ShaderResourceView* src = m_worldSRV;
	bool ms = m_sampleCount > 1;
	if (EnsureHdrObjects(scaled) && (!scaled || m_hdrInterRTV))
	{
		if (scaled)
		{
			HdrScaleDown(m_hdrInterRTV);
			src = m_hdrInterSRV;
			ms = false;
			++m_hdrScaled;
		}
		const float c[16] = { m_worldSettings.exposure, range ? 5.0f : VariantOf(m_worldSettings.tonemap), m_hdrSettings.tonemapStrength, m_hdrSettings.knee,
			m_hdrSettings.whitePoint, kAcesFullExposure, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
		const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
		HdrPass(ms ? m_hdrTonemapMSPS : m_hdrTonemapPS, src, ms ? 1 : 0, m_sceneRTV, vp, c);
	}
	else if (scaled)
	{
		RenderScaleDown();	// no intermediate: W4's 8-bit downsample of the float world (clamped)
	}
	else
	{
		WorldBlit(m_worldSRV, m_sceneRTV, 1 /* WORLD_BLIT_TONEMAP: the plain clamp */, nullptr, false);
	}
	++m_hdrWriteBacks;
	if (range)
		++m_hdrRangeViews;
	if (m_hdrEndAtSceneDone)
	{
		++m_hdrAtSceneDone;
		m_hdrEndedPass = m_passBegins[REMASTER_PASS_WORLD];
	}
	else
	{
		++m_hdrFallbacks;
		LogOnce("hdr.fallback", "HDR: the world was written back through the curve at the end of the World pass, a Present or a Reset (present %llu): "
			"no WorldSceneDone came, so what the game drew after its 3D scene inside World went through the curve too", m_presents);
	}
	if (!m_hdrLoggedFirst)
	{
		m_hdrLoggedFirst = true;
		static const char* const names[REMASTER_TONEMAP_COUNT] = { "neutral", "clamp", "ACES", "ACES full (filmic)", "hue" };
		Log("D3D8on11: HDR: first write-back through the %s curve at present %llu (%s; strength %g, knee %g, white point %g, exposure %g; %ux%u, %u sample(s)%s)",
			names[m_worldSettings.tonemap < (UINT)REMASTER_TONEMAP_COUNT ? m_worldSettings.tonemap : 0], m_presents,
			m_hdrEndAtSceneDone ? "at the scene's end" : "at the World pass's end", m_hdrSettings.tonemapStrength, m_hdrSettings.knee, m_hdrSettings.whitePoint,
			m_worldSettings.exposure, m_pp.BackBufferWidth, m_pp.BackBufferHeight, m_sampleCount, scaled ? ", from the scaled world" : "");
	}
}

void NativeDevice8::ReleaseHdr()
{
	SafeRelease(m_hdrInterSRV);
	SafeRelease(m_hdrInterRTV);
	SafeRelease(m_hdrInter);
	SafeRelease(m_hdrConstants);
	SafeRelease(m_hdrDownPS);
	SafeRelease(m_hdrResolvePS);
	SafeRelease(m_hdrTonemapMSPS);
	SafeRelease(m_hdrTonemapPS);
	m_hdrFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogHdrSummary()
{
	if (m_worldSettings.tonemap == REMASTER_TONEMAP_NEUTRAL && !m_hdrWriteBacks && !m_hdrSettingsRefused)
		return;
	char buf[640];
	snprintf(buf, sizeof(buf), "tonemap %u, strength %g, knee %g, white point %g: %llu HDR worlds written back through the curve (%llu at the scene's end, "
		"%llu at the World pass's end or a Present, %llu from a scaled world, %llu as the hdr debug view); %llu WorldSceneDone after the world had "
		"ended (a second view); %llu settings refused", m_worldSettings.tonemap, m_hdrSettings.tonemapStrength, m_hdrSettings.knee, m_hdrSettings.whitePoint,
		m_hdrWriteBacks, m_hdrAtSceneDone, m_hdrFallbacks, m_hdrScaled, m_hdrRangeViews, m_hdrRepeat, m_hdrSettingsRefused);
	Log("D3D8on11: HDR: %s", buf);
	TraceNote("device", "hdr", buf);
}

} // namespace d3d8on11
