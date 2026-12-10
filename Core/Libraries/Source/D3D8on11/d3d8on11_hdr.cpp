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
//
// F3 chunk 3 (docs\DX11_DESIGN.md section 0.66; extension version 10): the bloom. With RemasterHdrSettings.bloom 1 and a strength
// above 0 the write-back first builds a pyramid from the world (scaled: from the 1x intermediate): a half-size R11G11B10_FLOAT
// prefilter (thresholded, Karis-weighted, every sample of 2 x 2 pixels), a 13-tap downsample per further level, then a tent
// upsample of each level added into the one above; level 0 is then added to every sample before the curve. Bloom off or a
// strength of 0: none of it runs (the write-back is chunk 2's, byte for byte). Objects that cannot be made: logged once, no
// bloom until the next Reset, the curve goes on.
//
// F3 chunk 4 (docs\DX11_DESIGN.md section 0.67; extension version 11): tuning controls, each 0 = version 10's picture.
// filmExposure (stops) and filmToe shape the filmic fit (ACES_FULL) so a partial filmic look can keep the classic average
// brightness and shadow detail; bloomScatter weights each coarser level of the bloom against the one above it (a wider glow).

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "hdrpost_tonemap_ps.h"
#include "hdrpost_tonemap_ms_ps.h"
#include "hdrpost_resolve_ms_ps.h"
#include "hdrpost_down_ps.h"
#include "hdrpost_bloom_prefilter_ps.h"
#include "hdrpost_bloom_prefilter_ms_ps.h"
#include "hdrpost_bloom_down_ps.h"
#include "hdrpost_bloom_up_ps.h"
#include "hdrpost_bloom_tonemap_ps.h"
#include "hdrpost_bloom_tonemap_ms_ps.h"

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

/// F3 chunk 4: Narkowicz's fit x (2.51 x + b) / (x (2.43 x + 0.59) + 0.14) with its linear term b (0.03 in the fit)
float AcesFitOf(float x, float b)
{
	const float v = x * (2.51f * x + b) / (x * (2.43f * x + 0.59f) + 0.14f);
	return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

/// F3 chunk 4: the exposure m with AcesFitOf(0.18 m, b) = 0.18 (mid-grey kept), by bisection (the fit is increasing)
float AcesMidGreyExposure(float b)
{
	float lo = 0.01f, hi = 10.0f;
	for (int i = 0; i < 60; ++i)
	{
		const float m = 0.5f * (lo + hi);
		if (AcesFitOf(0.18f * m, b) < 0.18f)
			lo = m;
		else
			hi = m;
	}
	return 0.5f * (lo + hi);
}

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
	const bool gradeOk = settings->grade >= 0.0f && settings->grade <= 1.0f;	// version 21 (look track): the last reserved field
	// F3 chunk 3 (version 10): bloom 0 or 1; its fields are checked only when it is 1
	const bool bloomOk = settings->bloom == 0 || (settings->bloom == 1 && settings->bloomStrength >= 0.0f && settings->bloomStrength <= 2.0f
		&& settings->bloomThreshold >= 0.1f && settings->bloomThreshold <= 16.0f && settings->bloomKnee >= 0.0f && settings->bloomKnee <= 1.0f
		&& (settings->bloomLevels == 0 || (settings->bloomLevels >= 3 && settings->bloomLevels <= kBloomMaxLevels)));
	// F3 chunk 4 (version 11): the film controls and the bloom's scatter, 0 = version 10's picture; checked whatever bloom is
	const bool tuningOk = settings->filmExposure >= -2.0f && settings->filmExposure <= 2.0f && settings->filmToe >= 0.0f && settings->filmToe <= 1.0f
		&& (settings->bloomScatter == 0.0f || (settings->bloomScatter >= 0.5f && settings->bloomScatter <= 2.0f));
	if (!(settings->tonemapStrength >= 0.0f && settings->tonemapStrength <= 1.0f) || !(settings->knee >= 0.5f && settings->knee <= 0.99f)
		|| !(settings->whitePoint > 1.0f && settings->whitePoint <= 64.0f) || !bloomOk || !tuningOk || !gradeOk)
	{
		++m_hdrSettingsRefused;
		LogOnce("hdr.settings.invalid", "SetHdrSettings: strength %g, knee %g, white point %g, bloom %u (strength %g, threshold %g, knee %g, %u levels) refused "
			"(out of range: strength 0..1, knee 0.5..0.99, white point above 1 up to 64; bloom 0 or 1 with a strength 0..2, a threshold 0.1..16, a knee 0..1 "
			"and 0 or 3..7 levels); the settings are unchanged", settings->tonemapStrength, settings->knee, settings->whitePoint, settings->bloom,
			settings->bloomStrength, settings->bloomThreshold, settings->bloomKnee, settings->bloomLevels);
		if (!tuningOk)
			LogOnce("hdr.settings.tuning", "SetHdrSettings: film exposure %g, film toe %g, bloom scatter %g refused (out of range: exposure -2..2 stops, "
				"toe 0..1, scatter 0 or 0.5..2); the settings are unchanged", settings->filmExposure, settings->filmToe, settings->bloomScatter);
		if (!gradeOk)
			LogOnce("hdr.settings.grade", "SetHdrSettings: colour grade %g refused (out of range: 0..1); the settings are unchanged", settings->grade);
		return FALSE;
	}
	if (settings->tonemapStrength != m_hdrSettings.tonemapStrength || settings->knee != m_hdrSettings.knee || settings->whitePoint != m_hdrSettings.whitePoint)
		Log("D3D8on11: HDR settings: curve strength %g, knee %g, white point %g (from the next write-back)", settings->tonemapStrength, settings->knee,
			settings->whitePoint);
	const bool bloomWas = m_hdrSettings.bloom == 1;
	if (settings->bloom == 1 && (!bloomWas || settings->bloomStrength != m_hdrSettings.bloomStrength || settings->bloomThreshold != m_hdrSettings.bloomThreshold
		|| settings->bloomKnee != m_hdrSettings.bloomKnee || settings->bloomLevels != m_hdrSettings.bloomLevels))
		Log("D3D8on11: HDR settings: bloom on, strength %g, threshold %g, knee %g, %u levels%s (from the next write-back)", settings->bloomStrength,
			settings->bloomThreshold, settings->bloomKnee, settings->bloomLevels ? settings->bloomLevels : 6u,
			settings->bloomStrength > 0.0f ? "" : " (strength 0: its passes are not run)");
	else if (settings->bloom != 1 && bloomWas)
		Log("D3D8on11: HDR settings: bloom off (from the next write-back)");
	if (settings->filmExposure != m_hdrSettings.filmExposure || settings->filmToe != m_hdrSettings.filmToe || settings->bloomScatter != m_hdrSettings.bloomScatter)
		Log("D3D8on11: HDR settings: film exposure %+g stops, film toe %g, bloom scatter %g (from the next write-back)", settings->filmExposure,
			settings->filmToe, settings->bloomScatter > 0.0f ? settings->bloomScatter : 1.0f);
	if (settings->grade != m_hdrSettings.grade)
		Log("D3D8on11: HDR settings: colour grade %g (from the next write-back)", settings->grade);
	m_hdrSettings = *settings;
	// F3 chunk 4: the filmic fit's constants (both 0 = the shader keeps version 10's fit and exposure)
	m_filmToeLinear = m_hdrSettings.filmToe > 0.0f ? 0.03f + m_hdrSettings.filmToe * (0.14f - 0.03f) : 0.0f;
	m_filmFitExposure = 0.0f;
	if (m_hdrSettings.filmToe > 0.0f || m_hdrSettings.filmExposure != 0.0f)
		m_filmFitExposure = (m_hdrSettings.filmToe > 0.0f ? AcesMidGreyExposure(m_filmToeLinear) : kAcesFullExposure) * powf(2.0f, m_hdrSettings.filmExposure);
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
	const float constants[16], ID3D11ShaderResourceView* bloom, ID3D11BlendState* blend, bool linear)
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
	if (bloom)
		m_context->PSSetShaderResources(2, 1, &bloom);	// F3 chunk 3: the bloom for the write-back
	if (linear || bloom)
		m_context->PSSetSamplers(0, 1, &m_bloomSampler);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(blend, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(slot, 1, nulls);
	if (bloom)
		m_context->PSSetShaderResources(2, 1, nulls);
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
		const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
		const float filmExposure = m_filmFitExposure > 0.0f ? m_filmFitExposure : kAcesFullExposure;	// F3 chunk 4
		// F3 chunk 3: the bloom (not with the hdr debug view; its failure leaves the curve alone)
		const bool sourceView = m_debugView == REMASTER_DEBUG_VIEW_BLOOM_SOURCE;
		ID3D11ShaderResourceView* bloom = !range && BloomActive() ? BuildBloom(src, ms, sourceView) : nullptr;
		if (bloom)
		{
			const float view = sourceView ? 2.0f : m_debugView == REMASTER_DEBUG_VIEW_BLOOM ? 1.0f : 0.0f;
			const float c[16] = { m_worldSettings.exposure, VariantOf(m_worldSettings.tonemap), m_hdrSettings.tonemapStrength, m_hdrSettings.knee,
				m_hdrSettings.whitePoint, filmExposure, sourceView ? 1.0f : m_hdrSettings.bloomStrength / BloomWeightSum(), view,
				0.5f / (float)m_bloomWidth[0], 0.5f / (float)m_bloomHeight[0], 0.0f, 0.0f, m_filmToeLinear, range ? 0.0f : m_hdrSettings.grade, 0.0f, 0.0f };
			HdrPass(ms ? m_bloomTonemapMSPS : m_bloomTonemapPS, src, ms ? 1 : 0, m_sceneRTV, vp, c, bloom, nullptr, true);
			++m_bloomBuilds;
			if (view > 0.0f)
				++m_bloomViews;
		}
		else
		{
			const float c[16] = { m_worldSettings.exposure, range ? 5.0f : VariantOf(m_worldSettings.tonemap), m_hdrSettings.tonemapStrength, m_hdrSettings.knee,
				m_hdrSettings.whitePoint, filmExposure, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, m_filmToeLinear, range ? 0.0f : m_hdrSettings.grade, 0.0f, 0.0f };
			HdrPass(ms ? m_hdrTonemapMSPS : m_hdrTonemapPS, src, ms ? 1 : 0, m_sceneRTV, vp, c);
		}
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

// ---------------------------------------------------------------------------------------------------
// F3 chunk 3: the bloom

bool NativeDevice8::EnsureBloomObjects()
{
	if (m_bloomFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_bloomPrefilterPS)
	{
		what = "shaders";
		hr = m_device->CreatePixelShader(g_hdrpost_bloom_prefilter_ps, sizeof(g_hdrpost_bloom_prefilter_ps), nullptr, &m_bloomPrefilterPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_bloom_prefilter_ms_ps, sizeof(g_hdrpost_bloom_prefilter_ms_ps), nullptr, &m_bloomPrefilterMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_bloom_down_ps, sizeof(g_hdrpost_bloom_down_ps), nullptr, &m_bloomDownPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_bloom_up_ps, sizeof(g_hdrpost_bloom_up_ps), nullptr, &m_bloomUpPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_bloom_tonemap_ps, sizeof(g_hdrpost_bloom_tonemap_ps), nullptr, &m_bloomTonemapPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_hdrpost_bloom_tonemap_ms_ps, sizeof(g_hdrpost_bloom_tonemap_ms_ps), nullptr, &m_bloomTonemapMSPS);
		if (SUCCEEDED(hr))
		{
			what = "sampler and blend states";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_bloomSampler);
			if (SUCCEEDED(hr))
			{
				D3D11_BLEND_DESC bd = {};
				bd.RenderTarget[0].BlendEnable = TRUE;
				bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
				bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
				bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
				bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
				bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = m_device->CreateBlendState(&bd, &m_bloomAdd);
			}
		}
	}
	const UINT w0 = (m_pp.BackBufferWidth + 1) / 2, h0 = (m_pp.BackBufferHeight + 1) / 2;
	if (SUCCEEDED(hr) && m_bloomTex[0] && (m_bloomWidth[0] != w0 || m_bloomHeight[0] != h0))
		ReleaseBloom(false);	// another size
	if (SUCCEEDED(hr) && !m_bloomTex[0])
	{
		what = "R11G11B10_FLOAT pyramid";
		UINT w = w0, h = h0;
		double bytes = 0.0;
		for (UINT i = 0; i < kBloomMaxLevels && SUCCEEDED(hr); ++i)
		{
			D3D11_TEXTURE2D_DESC td = {};
			td.Width = w;
			td.Height = h;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R11G11B10_FLOAT;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			hr = m_device->CreateTexture2D(&td, nullptr, &m_bloomTex[i]);
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_bloomTex[i], nullptr, &m_bloomRTV[i]);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_bloomTex[i], nullptr, &m_bloomSRV[i]);
			m_bloomWidth[i] = w;
			m_bloomHeight[i] = h;
			bytes += (double)w * h * 4.0;
			w = (w + 1) / 2;
			h = (h + 1) / 2;
		}
		if (SUCCEEDED(hr))
			Log("D3D8on11: HDR: the bloom's pyramid made: %u levels from %ux%u to %ux%u R11G11B10_FLOAT, %.2f MB", kBloomMaxLevels, w0, h0,
				m_bloomWidth[kBloomMaxLevels - 1], m_bloomHeight[kBloomMaxLevels - 1], bytes / (1024.0 * 1024.0));
	}
	if (FAILED(hr))
	{
		LogOnce("hdr.bloom.create", "HDR: the bloom's %s could not be created (hr 0x%08lX); no bloom until the next Reset, the tone curve continues",
			what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "hdr.bloom.create", what ? what : "objects");
		ReleaseBloom(true);
		m_bloomFailed = true;
		return false;
	}
	return true;
}

ID3D11ShaderResourceView* NativeDevice8::BuildBloom(ID3D11ShaderResourceView* src, bool ms, bool sourceOnly)
{
	if (!src || !EnsureBloomObjects())
		return nullptr;
	const UINT levels = BloomLevels();
	const float exposure = m_worldSettings.exposure, threshold = m_hdrSettings.bloomThreshold, knee = m_hdrSettings.bloomKnee * threshold;
	auto viewport = [&](UINT i) { const D3D11_VIEWPORT v = { 0.0f, 0.0f, (float)m_bloomWidth[i], (float)m_bloomHeight[i], 0.0f, 1.0f }; return v; };
	{
		// the prefilter: level 0 from the world's 2 x 2 pixels x every sample
		const float c[16] = { exposure, threshold, knee, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, (float)m_pp.BackBufferWidth,
			(float)m_pp.BackBufferHeight, 0.0f, 0.0f };
		HdrPass(ms ? m_bloomPrefilterMSPS : m_bloomPrefilterPS, src, ms ? 1 : 0, m_bloomRTV[0], viewport(0), c);
	}
	if (sourceOnly)
		return m_bloomSRV[0];
	for (UINT i = 1; i < levels; ++i)
	{
		// the 13-tap downsample of level i - 1
		const float c[16] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f / (float)m_bloomWidth[i - 1], 1.0f / (float)m_bloomHeight[i - 1], 0.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 0.0f };
		HdrPass(m_bloomDownPS, m_bloomSRV[i - 1], 0, m_bloomRTV[i], viewport(i), c, nullptr, nullptr, true);
	}
	for (UINT i = levels - 1; i-- > 0;)
	{
		// the tent of level i + 1 (already the sum of the levels below it) added into level i, weighted by the scatter (F3 chunk 4)
		const float c[16] = { BloomScatter(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f / (float)m_bloomWidth[i + 1], 1.0f / (float)m_bloomHeight[i + 1], 0.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 0.0f };
		HdrPass(m_bloomUpPS, m_bloomSRV[i + 1], 0, m_bloomRTV[i], viewport(i), c, nullptr, m_bloomAdd, true);
	}
	if (!m_bloomLoggedFirst)
	{
		m_bloomLoggedFirst = true;
		Log("D3D8on11: HDR: first bloom at present %llu (strength %g, threshold %g, knee %g, %u levels, exposure %g; from %s%ux%u, %u sample(s))", m_presents,
			m_hdrSettings.bloomStrength, threshold, m_hdrSettings.bloomKnee, levels, exposure, ms ? "the world target " : "a single-sample world ",
			m_pp.BackBufferWidth, m_pp.BackBufferHeight, ms ? m_sampleCount : 1u);
	}
	return m_bloomSRV[0];
}

float NativeDevice8::BloomWeightSum() const
{
	const float s = BloomScatter();
	float sum = 0.0f, w = 1.0f;
	for (UINT i = 0, n = BloomLevels(); i < n; ++i)
	{
		sum += w;
		w *= s;
	}
	return sum;
}

void NativeDevice8::ReleaseBloom(bool device)
{
	for (UINT i = 0; i < kBloomMaxLevels; ++i)
	{
		SafeRelease(m_bloomSRV[i]);
		SafeRelease(m_bloomRTV[i]);
		SafeRelease(m_bloomTex[i]);
		m_bloomWidth[i] = m_bloomHeight[i] = 0;
	}
	if (!device)
		return;
	SafeRelease(m_bloomAdd);
	SafeRelease(m_bloomSampler);
	SafeRelease(m_bloomTonemapMSPS);
	SafeRelease(m_bloomTonemapPS);
	SafeRelease(m_bloomUpPS);
	SafeRelease(m_bloomDownPS);
	SafeRelease(m_bloomPrefilterMSPS);
	SafeRelease(m_bloomPrefilterPS);
	m_bloomFailed = false;	// a new size or device tries again
}

void NativeDevice8::ReleaseHdr()
{
	ReleaseBloom(true);	// F3 chunk 3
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
	char buf[1024];
	snprintf(buf, sizeof(buf), "tonemap %u, strength %g, knee %g, white point %g, film exposure %+g stops, film toe %g: %llu HDR worlds written back "
		"through the curve, colour grade %g (%llu at the scene's end, %llu at the World pass's end or a Present, %llu from a scaled world, %llu as the hdr debug view); "
		"%llu WorldSceneDone after the world had ended (a second view); %llu settings refused; bloom %u (strength %g, threshold %g, knee %g, %u levels, "
		"scatter %g): %llu write-backs with the bloom (%llu as its debug views)%s", m_worldSettings.tonemap, m_hdrSettings.tonemapStrength,
		m_hdrSettings.knee, m_hdrSettings.whitePoint, m_hdrSettings.filmExposure, m_hdrSettings.filmToe, m_hdrWriteBacks, m_hdrSettings.grade, m_hdrAtSceneDone,
		m_hdrFallbacks, m_hdrScaled, m_hdrRangeViews, m_hdrRepeat, m_hdrSettingsRefused, m_hdrSettings.bloom, m_hdrSettings.bloomStrength,
		m_hdrSettings.bloomThreshold, m_hdrSettings.bloomKnee, BloomLevels(), BloomScatter(), m_bloomBuilds, m_bloomViews,
		m_bloomFailed ? ", its objects failed" : "");	// F3 chunk 5: the tuning fields too
	Log("D3D8on11: HDR: %s", buf);
	TraceNote("device", "hdr", buf);
}

} // namespace d3d8on11
