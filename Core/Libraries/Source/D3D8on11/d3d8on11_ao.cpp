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

// D3D8on11 native renderer, F4 chunk 2 (PLAN.md F4, the F4 plan in docs\plans\F4-SSAO.md): screen-space ambient occlusion
// (IRemasterD3D11Ext version 17: SetAoSettings, SetAoFrame). Our own code after Jimenez et al. 2016 (shaders/ao.hlsl).
//
// Off (the default, RemasterAoSettings.enabled 0) nothing here runs: SetAoFrame refuses, the markers and draws do one more flag
// test each, so the picture is the classic one by construction.
//
// On, the game calls SetAoFrame at the TERRAIN pass's begin of each tactical WORLD pass (where it arms the shadow map) with the
// sun and the objects' lights. The renderer then
//   1. takes the camera at OPAQUE's begin (the camera is applied inside WORLD, as W2 found);
//   2. repeats each additive OPAQUE draw into the shadows' light mask (ShadowMaskAfterDraw; when the shadow map is armed it does
//      this itself) and each depth-less, non-multiplying OPAQUE draw (the player-colour outline of units behind buildings) into
//      the keep mask, so their light is never darkened;
//   3. at OPAQUE's end, right after the shadows' multiply and before water, translucent meshes and particles, runs the prefilter,
//      the horizon search, the denoise and the multiply into the world drawn so far (per sample on MSAA edges). The UI, health
//      bars and text are drawn after WorldSceneDone, long after it, and are never touched.
//
// F4 chunk 3: the ambient model with the shadow map's sun visibility (ShadowApply's lit variant writes it into m_aoLit while the
// occlusion is armed) and the frame's dynamic point lights (SetShadowLights is accepted while either frame is armed), terrain
// normals from a plane fit, multi-bounce from the world's colour so far, a fade towards the screen's edges, the scaled world
// (render scale: its own depth buffer; no masks, terrain copy or shadows there), GPU timestamps (-d3d11Profile) and WriteAoDepth.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "ao_vs.h"
#include "ao_depth_ps.h"
#include "ao_depth_ms_ps.h"
#include "ao_main_ps.h"
#include "ao_denoise_ps.h"
#include "ao_apply_ps.h"
#include "ao_apply_px_ms_ps.h"
#include "ao_apply_ms_ps.h"
#include "shadow_apply_lit_ps.h"
#include "shadow_apply_px_ms_lit_ps.h"
#include "shadow_apply_ms_lit_ps.h"
#include "shadow_apply_px_ms_all_lit_ps.h"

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

const float kAngleBias = 0.1f;	///< a sample occludes only above this sine of elevation over the pixel's tangent plane (about 6 degrees)
const float kEdgeStep = 0.005f;	///< MSAA: the shadows' relative depth step between a pixel's samples that makes an edge
const UINT kLowSlices = 2, kLowSteps = 4, kHighSlices = 3, kHighSteps = 6;

struct AoConstants
{
	float proj[4];
	float proj2[4];
	float lin[4];
	float vp[4];
	float depthMap[4];
	float rect[4];
	float ao0[4];
	float ao1[4];
	float ao2[4];
	float ao3[4];
	float sun[4];
	float ambient[4];
	float diffuse[4];
	float edge[4];
	float size[4];
	float ao4[4];	// F4 chunk 3: lit, terrain normals, multi-bounce, the edge fade in pixels
	float ao5[4];	// x: the dynamic lights' count
	float lightA[REMASTER_SHADOW_MAX_LIGHTS][4];
	float lightB[REMASTER_SHADOW_MAX_LIGHTS][4];
	float lightC[REMASTER_SHADOW_MAX_LIGHTS][4];
};
static_assert(REMASTER_SHADOW_MAX_LIGHTS == 16, "shaders/ao.hlsl holds 16 lights");

bool Finite(float v)
{
	return v == v && v > -1.0e30f && v < 1.0e30f;
}

void Unpack(UINT c, float out[3])
{
	out[0] = (float)((c >> 16) & 0xFF) / 255.0f;
	out[1] = (float)((c >> 8) & 0xFF) / 255.0f;
	out[2] = (float)(c & 0xFF) / 255.0f;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 17

BOOL NativeDevice8::SetAoSettings(const RemasterAoSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterAoSettings))
	{
		++m_aoSettingsRefused;
		LogOnce("ao.settings.size", "SetAoSettings: a wrong size was refused; the settings are unchanged");
		return FALSE;
	}
	const RemasterAoSettings& s = *settings;
	const char* why = nullptr;
	if (s.enabled > 1u)
		why = "enabled";
	else if (s.quality >= (UINT)REMASTER_AO_QUALITY_COUNT)
		why = "quality";
	else if (!Finite(s.strength) || s.strength < 0.0f || s.strength > 2.0f)
		why = "strength (0..2)";
	else if (!Finite(s.radius) || s.radius < 2.0f || s.radius > 64.0f)
		why = "radius (2..64)";
	else if (!Finite(s.falloff) || s.falloff < 0.0f || s.falloff > 1.0f)
		why = "falloff (0..1)";
	else if (!Finite(s.thickness) || (s.thickness != 0.0f && (s.thickness < 1.0f || s.thickness > 1000.0f)))
		why = "thickness (0 or 1..1000)";
	else if (s.model >= (UINT)REMASTER_AO_MODEL_COUNT)
		why = "model";
	else if (s.slices > 8u)
		why = "slices (0..8)";
	else if (s.steps > 16u)
		why = "steps (0..16)";
	else if (s.denoise > 2u)
		why = "denoise (0..2)";
	else if (s.flags & ~(REMASTER_AO_FLAG_NO_TERRAIN | REMASTER_AO_FLAG_PIXEL_EDGES | REMASTER_AO_FLAG_MULTI_BOUNCE))
		why = "flags";
	else if (!Finite(s.edgeFade) || s.edgeFade < 0.0f || s.edgeFade > 0.25f)
		why = "edgeFade (0..0.25)";
	else if (s.reserved[0] || s.reserved[1] || s.reserved[2])
		why = "reserved fields";
	if (why)
	{
		++m_aoSettingsRefused;
		LogOnce("ao.settings.refused", "SetAoSettings: refused (%s out of range or NaN); the settings are unchanged", why);
		return FALSE;
	}
	if (memcmp(&s, &m_aoSettings, sizeof(s)) != 0)
		Log("D3D8on11: ambient occlusion %s: %s, strength %g, radius %g, falloff %g, thickness %g, model %s, slices %u, steps %u, denoise %u, flags 0x%X, "
			"edge fade %g", s.enabled ? "on" : "off", s.quality ? "high" : "low", (double)s.strength, (double)s.radius, (double)s.falloff,
			(double)s.thickness, s.model ? "ambient" : "multiply", s.slices, s.steps, s.denoise, s.flags, (double)s.edgeFade);
	m_aoSettings = s;
	if (!s.enabled)
		m_aoArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetAoFrame(const RemasterAoFrame* frame)
{
	m_aoArmed = false;
	if (!m_aoSettings.enabled)
		return FALSE;
	if (!frame || frame->size != sizeof(RemasterAoFrame))
	{
		++m_aoRefused;
		LogOnce("ao.frame.size", "SetAoFrame: a wrong size was refused; no ambient occlusion for that pass");
		return FALSE;
	}
	const int top = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	const char* why = nullptr;
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
		why = "the device is not ready";
	else if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || (top != (int)REMASTER_PASS_OPAQUE && top != (int)REMASTER_PASS_TERRAIN))
		why = "not inside a Terrain or Opaque pass of the World pass";
	else if (!m_sceneDepth || (m_targetDepthResource != (ID3D11Resource*)m_sceneDepth
		&& !(m_targetScaled && m_worldDepth && m_targetDepthResource == (ID3D11Resource*)m_worldDepth)))
		why = "the depth target is not the scene's depth buffer (or the scaled world's)";
	else if (!Finite(frame->sunDirection[0]) || !Finite(frame->sunDirection[1]) || !Finite(frame->sunDirection[2]))
		why = "a sun direction that is not a finite number";
	else if (frame->reserved[0] || frame->reserved[1] || frame->reserved[2] || frame->reserved[3])
		why = "reserved fields not zero";
	if (why)
	{
		++m_aoRefused;
		LogOnce("ao.frame.refused", "SetAoFrame refused at present %llu: %s; no ambient occlusion for that pass (counted)", m_presents, why);
		return FALSE;
	}
	if (!EnsureAoObjects())
	{
		++m_aoRefused;
		return FALSE;
	}
	const double sx = frame->sunDirection[0], sy = frame->sunDirection[1], sz = frame->sunDirection[2];
	const double len = sqrt(sx * sx + sy * sy + sz * sz);
	m_aoSun[0] = len > 1e-9 ? (float)(sx / len) : 0.0f;
	m_aoSun[1] = len > 1e-9 ? (float)(sy / len) : 0.0f;
	m_aoSun[2] = len > 1e-9 ? (float)(sz / len) : 0.0f;
	Unpack(frame->ambient, m_aoAmbient);
	Unpack(frame->diffuse, m_aoDiffuse);
	m_aoCaptured = false;
	if (top == (int)REMASTER_PASS_OPAQUE)
	{
		// armed inside OPAQUE: its begin has passed, so the camera is taken now
		m_aoProj = Transform(D3DTS_PROJECTION);
		m_aoView = Transform(D3DTS_VIEW);
		m_aoViewport = m_viewport;
		m_aoCaptured = true;
	}
	if (!m_shadowArmed)
	{
		m_shadowMaskUsed = false;	// the first additive draw of this frame clears the light mask (the shadow map does this when armed)
		m_shadowTerrainValid = false;
		m_shadowLightCount = 0;	// chunk 3: SetShadowLights gives this frame's (SetShadowFrame clears them when the shadows are armed)
	}
	m_aoScaled = m_targetScaled;	// chunk 3: the scaled world (W4)
	m_aoLitWritten = false;
	m_aoKeepUsed = false;
	m_aoArmed = true;
	++m_aoFrames;
	NotePassEvent("ao-frame");
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::AoAtMarker(RemasterPass pass, BOOL begin, bool maskUsed, bool terrainValid)
{
	if (!m_aoArmed)
		return;
	if (pass == REMASTER_PASS_OPAQUE && begin)
	{
		m_aoProj = Transform(D3DTS_PROJECTION);
		m_aoView = Transform(D3DTS_VIEW);
		m_aoViewport = m_viewport;
		m_aoCaptured = true;
		return;
	}
	if (pass == REMASTER_PASS_TERRAIN && !begin)
	{
		// the terrain's depth (chunk 3: the terrain's plane-fit normals; the testing aid where the terrain receives none); the
		// shadow map, when armed, has copied it already; the scaled world has no copy
		if (!m_shadowArmed && !m_aoScaled)
			ShadowTerrainAtMarker();
		return;
	}
	if (pass == REMASTER_PASS_OPAQUE && !begin)
	{
		AoApply(maskUsed, terrainValid);
		m_aoArmed = false;
		return;
	}
	if (!begin)
		m_aoArmed = false;	// another pass ended first (a mismatch): nothing is applied
}

void NativeDevice8::AoAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex)
{
	const int top = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	if (top != (int)REMASTER_PASS_OPAQUE)
		return;
	if (!m_shadowArmed)
		ShadowMaskAfterDraw(indexed, count, start, baseVertex);	// the shadow map's own caster hook does this while it is armed
	AoOverlayAfterDraw(indexed, count, start, baseVertex);
}

// A draw inside OPAQUE that reads and writes no depth and does not multiply (the player-colour fill of units seen through
// buildings, RTS3DScene::flushOccludedObjectsIntoStencil: a full-screen strip, stencil-tested) is an overlay, not a surface: the
// occlusion of the building under it must not darken it. It is drawn again, with its own shaders, coverage and stencil test, into
// the keep mask (cleared to 1, written 0). Only draws whose stencil operations all keep are repeated (the repeat must not change
// the stencil); the depth test and writes are off by the rule.
void NativeDevice8::AoOverlayAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex)
{
	const DWORD* rs = m_renderStates;
	if (!(rs[D3DRS_COLORWRITEENABLE] & 0x7) || rs[D3DRS_ZWRITEENABLE])
		return;
	const bool zTest = m_targetDSV != nullptr && rs[D3DRS_ZENABLE] != D3DZB_FALSE && rs[D3DRS_ZFUNC] != D3DCMP_ALWAYS;
	if (zTest)
		return;
	if (rs[D3DRS_ALPHABLENDENABLE])
	{
		const DWORD src = rs[D3DRS_SRCBLEND], dst = rs[D3DRS_DESTBLEND];
		if (src == D3DBLEND_ZERO || src == D3DBLEND_DESTCOLOR || src == D3DBLEND_INVDESTCOLOR || dst == D3DBLEND_SRCCOLOR || dst == D3DBLEND_INVSRCCOLOR
			|| dst == D3DBLEND_ONE)
			return;	// a multiply (the stencil volumes' darkening: AO after it commutes) or an additive draw (the light mask keeps it)
	}
	if (rs[D3DRS_STENCILENABLE]
		&& (rs[D3DRS_STENCILFAIL] != D3DSTENCILOP_KEEP || rs[D3DRS_STENCILZFAIL] != D3DSTENCILOP_KEEP || rs[D3DRS_STENCILPASS] != D3DSTENCILOP_KEEP))
	{
		++m_aoKeepSkipped;
		return;
	}
	if (m_aoKeepFailed || m_targetDepthResource != (ID3D11Resource*)m_sceneDepth || m_targetScaled || !m_targetRTV || !m_sceneDepth || !m_bound.valid)
		return;
	D3D11_TEXTURE2D_DESC dd = {};
	m_sceneDepth->GetDesc(&dd);
	if (m_aoKeep)
	{
		D3D11_TEXTURE2D_DESC kd = {};
		m_aoKeep->GetDesc(&kd);
		if (kd.Width != dd.Width || kd.Height != dd.Height || kd.SampleDesc.Count != dd.SampleDesc.Count)
		{
			SafeRelease(m_aoKeepSRV);
			SafeRelease(m_aoKeepRTV);
			SafeRelease(m_aoKeep);
		}
	}
	if (!m_aoKeep)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = dd.Width;
		td.Height = dd.Height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8_UNORM;
		td.SampleDesc = dd.SampleDesc;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_aoKeep);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_aoKeep, nullptr, &m_aoKeepRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_aoKeep, nullptr, &m_aoKeepSRV);
		if (FAILED(hr))
		{
			LogOnce("ao.keep", "ambient occlusion: the overlays' keep mask could not be made (hr 0x%08lX); overlays get the occlusion of what is under them",
				(unsigned long)hr);
			SafeRelease(m_aoKeepSRV);
			SafeRelease(m_aoKeepRTV);
			SafeRelease(m_aoKeep);
			m_aoKeepFailed = true;
			return;
		}
	}
	if (!m_aoKeepUsed)
	{
		const float one[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		m_context->ClearRenderTargetView(m_aoKeepRTV, one);
		m_aoKeepUsed = true;
	}
	m_context->OMSetRenderTargets(1, &m_aoKeepRTV, m_targetDSV);
	// an alpha-blended overlay drops the occlusion under it only as far as it covers it (its alpha), not over its transparent parts
	const bool alphaKeep = rs[D3DRS_ALPHABLENDENABLE] && rs[D3DRS_DESTBLEND] == D3DBLEND_INVSRCALPHA;
	m_context->OMSetBlendState(alphaKeep ? m_aoKeepBlendAlpha : m_aoKeepBlend, nullptr, m_bound.sampleMask);
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	m_context->OMSetBlendState(m_bound.blend, nullptr, m_bound.sampleMask);
	++m_aoKeepDraws;
}

bool NativeDevice8::EnsureAoObjects()
{
	if (m_aoFailed)
		return false;
	if (m_aoVS)
		return true;
	const char* what = "shaders";
	HRESULT hr = m_device->CreateVertexShader(g_ao_vs, sizeof(g_ao_vs), nullptr, &m_aoVS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ao_depth_ps, sizeof(g_ao_depth_ps), nullptr, &m_aoDepthPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ao_depth_ms_ps, sizeof(g_ao_depth_ms_ps), nullptr, &m_aoDepthMSPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ao_main_ps, sizeof(g_ao_main_ps), nullptr, &m_aoMainPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ao_denoise_ps, sizeof(g_ao_denoise_ps), nullptr, &m_aoDenoisePS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ao_apply_ps, sizeof(g_ao_apply_ps), nullptr, &m_aoApplyPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ao_apply_px_ms_ps, sizeof(g_ao_apply_px_ms_ps), nullptr, &m_aoApplyPxMSPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ao_apply_ms_ps, sizeof(g_ao_apply_ms_ps), nullptr, &m_aoApplyMSPS);
	if (SUCCEEDED(hr))
	{
		what = "constant buffer";
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = (sizeof(AoConstants) + 15) / 16 * 16;
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		hr = m_device->CreateBuffer(&bd, nullptr, &m_aoCB);
	}
	if (SUCCEEDED(hr))
	{
		what = "blend states";
		D3D11_BLEND_DESC bd = {};
		D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
		t.BlendEnable = TRUE;
		t.SrcBlend = D3D11_BLEND_DEST_COLOR;
		t.DestBlend = D3D11_BLEND_ZERO;
		t.BlendOp = D3D11_BLEND_OP_ADD;
		t.SrcBlendAlpha = D3D11_BLEND_ZERO;
		t.DestBlendAlpha = D3D11_BLEND_ONE;
		t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		hr = m_device->CreateBlendState(&bd, &m_aoMultiply);
		if (SUCCEEDED(hr))
		{
			t.SrcBlend = D3D11_BLEND_ZERO;
			t.DestBlend = D3D11_BLEND_ZERO;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
			hr = m_device->CreateBlendState(&bd, &m_aoKeepBlend);
		}
		if (SUCCEEDED(hr))
		{
			t.SrcBlend = D3D11_BLEND_ZERO;
			t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
			hr = m_device->CreateBlendState(&bd, &m_aoKeepBlendAlpha);
		}
	}
	if (FAILED(hr))
	{
		LogOnce("ao.create", "ambient occlusion: the %s could not be created (hr 0x%08lX); it is off until the next Reset", what, (unsigned long)hr);
		TraceNote("unsupported", "ao.create", what);
		ReleaseAo();
		m_aoFailed = true;
		return false;
	}
	return true;
}

// fpsnight item 4: the occlusion's scale (target pixels per occlusion texel; shaders/ao.hlsl SourcePixel: texel q at target pixel
// floor(q x scale)). Low runs at half the target's resolution; High at the full one, except on the scaled world (render scale above
// 1), where the full one is the render scale squared times the display's pixels (1.5: 2.25x): there it runs at the display's
// resolution (scale = the render scale), with the same depth-aware denoise and upsample (drawing only)
static float AoOcclusionScale(UINT quality, bool scaled, UINT scaledWidth, UINT backWidth)
{
	if (quality != (UINT)REMASTER_AO_HIGH)
		return 2.0f;
	if (scaled && backWidth && scaledWidth > backWidth)
		return (float)scaledWidth / (float)backWidth;
	return 1.0f;
}

bool NativeDevice8::EnsureAoTargets()
{
	// chunk 3: the depth buffer the armed pass drew into, the scene's or the scaled world's
	ID3D11Texture2D* depth = m_aoScaled ? m_worldDepth : m_sceneDepth;
	if (!depth)
		return false;
	D3D11_TEXTURE2D_DESC dd = {};
	depth->GetDesc(&dd);
	if (m_aoDepthSRV && m_aoDepthSource != (ID3D11Resource*)depth)
		SafeRelease(m_aoDepthSRV);
	const UINT quality = m_aoSettings.quality;
	const float scale = AoOcclusionScale(quality, m_aoScaled, m_worldScaledWidth, m_pp.BackBufferWidth);
	const UINT w = (UINT)ceilf((float)dd.Width / scale - 1e-3f), h = (UINT)ceilf((float)dd.Height / scale - 1e-3f);
	if (m_aoLinear && (m_aoFullWidth != dd.Width || m_aoFullHeight != dd.Height || m_aoSamples != dd.SampleDesc.Count))
	{
		SafeRelease(m_aoDepthSRV);
		SafeRelease(m_aoLinearSRV);
		SafeRelease(m_aoLinearRTV);
		SafeRelease(m_aoLinear);
	}
	if (m_aoTex[0] && (m_aoWidth != w || m_aoHeight != h))
	{
		for (int i = 0; i < 3; ++i)
		{
			SafeRelease(m_aoSRV[i]);
			SafeRelease(m_aoRTV[i]);
			SafeRelease(m_aoTex[i]);
		}
	}
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_aoDepthSRV)
	{
		what = "scene depth view";
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		if (dd.SampleDesc.Count > 1)
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		else
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
		}
		hr = m_device->CreateShaderResourceView(depth, &sd, &m_aoDepthSRV);
		m_aoDepthSource = SUCCEEDED(hr) ? (ID3D11Resource*)depth : nullptr;
	}
	if (SUCCEEDED(hr) && !m_aoLinear)
	{
		what = "linear depth";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = dd.Width;
		td.Height = dd.Height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_aoLinear);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_aoLinear, nullptr, &m_aoLinearRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_aoLinear, nullptr, &m_aoLinearSRV);
	}
	for (int i = 0; i < 3 && SUCCEEDED(hr); ++i)
	{
		if (m_aoTex[i])
			continue;
		what = "occlusion targets";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = w;
		td.Height = h;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_aoTex[i]);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_aoTex[i], nullptr, &m_aoRTV[i]);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_aoTex[i], nullptr, &m_aoSRV[i]);
	}
	if (FAILED(hr))
	{
		LogOnce("ao.targets", "ambient occlusion: the %s could not be created (hr 0x%08lX); it is off until the next Reset", what ? what : "targets",
			(unsigned long)hr);
		TraceNote("unsupported", "ao.targets", what ? what : "targets");
		ReleaseAo();
		m_aoFailed = true;
		return false;
	}
	if (m_aoQuality != quality || m_aoWidth != w || m_aoHeight != h || m_aoFullWidth != dd.Width || m_aoFullHeight != dd.Height || m_aoSamples != dd.SampleDesc.Count)
		Log("D3D8on11: ambient occlusion targets: %ux%u (%u sample(s)), occlusion at %ux%u (1/%.3g, back buffer %ux%u), %.1f MB", dd.Width, dd.Height,
			dd.SampleDesc.Count, w, h, (double)scale, m_pp.BackBufferWidth, m_pp.BackBufferHeight,
			((double)dd.Width * dd.Height * 4.0 + 3.0 * w * h) / (1024.0 * 1024.0));
	m_aoWidth = w;
	m_aoHeight = h;
	m_aoFullWidth = dd.Width;
	m_aoFullHeight = dd.Height;
	m_aoSamples = dd.SampleDesc.Count;
	m_aoQuality = quality;
	return true;
}

void NativeDevice8::AoApply(bool maskUsed, bool terrainValid)
{
	ShadowCasterTargetRestore();
	ID3D11Resource* const depthTarget = m_aoScaled ? (ID3D11Resource*)m_worldDepth : (ID3D11Resource*)m_sceneDepth;
	if (m_lost || !m_context || m_nativeDrawActive || !m_targetRTV || !depthTarget || m_targetDepthResource != depthTarget || m_targetScaled != m_aoScaled
		|| !m_aoCaptured)
	{
		++m_aoApplySkipped;
		LogOnce("ao.apply.skipped", "ambient occlusion: Opaque ended with another target or depth buffer than it began with, or without its camera "
			"(present %llu); not applied (counted)", m_presents);
		return;
	}
	if (!EnsureAoObjects() || !EnsureAoTargets())
	{
		++m_aoApplySkipped;
		return;
	}
	const D3DMATRIX& p = m_aoProj;
	if (p._12 != 0.0f || p._21 != 0.0f || p._13 != 0.0f || p._23 != 0.0f || p._11 == 0.0f || p._22 == 0.0f)
	{
		++m_aoApplySkipped;
		LogOnce("ao.projection", "ambient occlusion: a projection that is not a plain perspective or orthographic one (present %llu); not applied (counted)",
			m_presents);
		return;
	}
	const D3DVIEWPORT8& v = m_aoViewport;
	const float vw = v.Width ? (float)v.Width : 1.0f, vh = v.Height ? (float)v.Height : 1.0f;
	// chunk 3: the viewport in the target's pixels (the scaled world's are renderScale x the D3D8 ones, as PrepareDraw scales it);
	// the D3D8 half-pixel offset stays the D3D8 viewport's (the vertex constants keep it)
	double sx = 1.0, sy = 1.0;
	if (m_aoScaled && m_pp.BackBufferWidth && m_pp.BackBufferHeight)
	{
		sx = (double)m_worldScaledWidth / m_pp.BackBufferWidth;
		sy = (double)m_worldScaledHeight / m_pp.BackBufferHeight;
	}
	const float tx = (float)(v.X * sx), ty = (float)(v.Y * sy), tw = (float)(vw * sx), th = (float)(vh * sy);
	const UINT slices = m_aoSettings.slices ? m_aoSettings.slices : (m_aoSettings.quality ? kHighSlices : kLowSlices);
	const UINT steps = m_aoSettings.steps ? m_aoSettings.steps : (m_aoSettings.quality ? kHighSteps : kLowSteps);
	const float scale = AoOcclusionScale(m_aoSettings.quality, m_aoScaled, m_worldScaledWidth, m_pp.BackBufferWidth);
	const bool debugView = m_debugView == REMASTER_DEBUG_VIEW_AO || m_debugView == REMASTER_DEBUG_VIEW_AO_RAW;

	AoConstants c = {};
	c.proj[0] = p._11;
	c.proj[1] = p._22;
	c.proj[2] = p._31;
	c.proj[3] = p._32;
	c.proj2[0] = p._41;
	c.proj2[1] = p._42;
	c.proj2[2] = p._34;
	c.proj2[3] = p._44;
	c.lin[0] = p._33;
	c.lin[1] = p._34;
	c.lin[2] = p._43;
	c.lin[3] = p._44;
	c.vp[0] = tx;
	c.vp[1] = ty;
	c.vp[2] = 2.0f / tw;
	c.vp[3] = 2.0f / th;
	c.depthMap[0] = v.MinZ;
	c.depthMap[1] = v.MaxZ > v.MinZ ? 1.0f / (v.MaxZ - v.MinZ) : 1.0f;
	c.depthMap[2] = 1.0f / vw;	// the vertex stage's D3D9 half-pixel offset (shaders/ff.hlsl g_pixelOffset)
	c.depthMap[3] = -1.0f / vh;
	const float x1 = tx + tw < (float)m_aoFullWidth ? floorf(tx + tw + 0.5f) : (float)m_aoFullWidth;
	const float y1 = ty + th < (float)m_aoFullHeight ? floorf(ty + th + 0.5f) : (float)m_aoFullHeight;
	c.rect[0] = floorf(tx + 0.5f);
	c.rect[1] = floorf(ty + 0.5f);
	c.rect[2] = x1;
	c.rect[3] = y1;
	const float radius = m_aoSettings.radius;
	c.ao0[0] = radius;
	c.ao0[1] = m_aoSettings.falloff > 0.0f ? 1.0f / (radius * m_aoSettings.falloff) : 0.0f;
	c.ao0[2] = m_aoSettings.strength;
	c.ao0[3] = kAngleBias;
	c.ao1[0] = fabsf(p._11) * tw * 0.5f;	// the focal length in pixels (perspective: x_pixels = x / z x this)
	c.ao1[1] = tw * 0.25f;
	c.ao1[2] = (float)slices;
	c.ao1[3] = (float)steps;
	c.ao2[0] = m_aoSettings.thickness;
	c.ao2[1] = m_aoSettings.thickness > 0.0f ? 1.0f / m_aoSettings.thickness : 0.0f;
	c.ao2[2] = scale;
	c.ao2[3] = debugView ? 1.0f : 0.0f;
	const bool terrainCopy = !m_aoScaled && terrainValid && m_shadowTerrainSRV;
	const bool terrainOff = (m_aoSettings.flags & REMASTER_AO_FLAG_NO_TERRAIN) && terrainCopy;
	const bool mask = !m_aoScaled && maskUsed && m_shadowMaskSRV != nullptr && m_shadowMaskSamples == m_sampleCount;
	const bool keep = !m_aoScaled && m_aoKeepUsed && m_aoKeepSRV != nullptr && m_aoSamples == m_sampleCount;
	const bool ambientModel = m_aoSettings.model == (UINT)REMASTER_AO_AMBIENT;
	const bool lit = ambientModel && m_aoLitWritten && m_aoLitSRV != nullptr && !m_aoScaled;
	c.ao3[0] = m_aoSettings.model == (UINT)REMASTER_AO_AMBIENT ? 1.0f : 0.0f;
	c.ao3[1] = terrainOff ? 1.0f : 0.0f;
	c.ao3[2] = mask ? 1.0f : 0.0f;
	c.ao3[3] = keep ? 1.0f : 0.0f;
	// the sun in view space (row vectors: v_view = v_world x View, the rotation part). Chunk 3: the shaders' view space (ViewPos, a
	// positive depth) is the D3D8 view space mirrored through the camera when the projection looks down -z (W3D's right-handed
	// camera, _34 = -1): x, y and z all change sign, so directions and positions given to the shaders do too.
	const D3DMATRIX& vm = m_aoView;
	const float flip = p._34 < 0.0f ? -1.0f : 1.0f;
	const float* s = m_aoSun;
	float sv[3] = { flip * (s[0] * vm._11 + s[1] * vm._21 + s[2] * vm._31), flip * (s[0] * vm._12 + s[1] * vm._22 + s[2] * vm._32),
		flip * (s[0] * vm._13 + s[1] * vm._23 + s[2] * vm._33) };
	const float sl = sqrtf(sv[0] * sv[0] + sv[1] * sv[1] + sv[2] * sv[2]);
	for (int k = 0; k < 3; ++k)
	{
		c.sun[k] = sl > 1e-6f ? sv[k] / sl : 0.0f;
		c.ambient[k] = m_aoAmbient[k];
		c.diffuse[k] = m_aoDiffuse[k];
	}
	const float edgeInfinity = p._34 != 0.0f ? v.MinZ + p._33 * (v.MaxZ - v.MinZ) : 0.0f;
	c.edge[0] = edgeInfinity;
	c.edge[1] = edgeInfinity != 0.0f ? kEdgeStep : 0.0f;
	const bool pixelEdges = (m_aoSettings.flags & REMASTER_AO_FLAG_PIXEL_EDGES) != 0;
	c.edge[2] = m_sampleCount > 1 ? 1.0f : 0.0f;
	c.edge[3] = pixelEdges ? 1.0f : 0.0f;
	c.size[0] = (float)m_aoWidth;
	c.size[1] = (float)m_aoHeight;
	c.size[2] = (float)m_aoFullWidth;
	c.size[3] = (float)m_aoFullHeight;
	// chunk 3: the world's colour so far for multi-bounce (one sample per pixel: a copy, or the MSAA resolve), made only while on
	const bool bounce = (m_aoSettings.flags & REMASTER_AO_FLAG_MULTI_BOUNCE) && !debugView && AoCopyColour();
	c.ao4[0] = lit ? 1.0f : 0.0f;
	c.ao4[1] = terrainCopy ? 1.0f : 0.0f;
	c.ao4[2] = bounce ? 1.0f : 0.0f;
	c.ao4[3] = m_aoSettings.edgeFade * (tw < th ? tw : th);
	// chunk 3: the frame's dynamic point lights in the shaders' view space (the ambient model; fires keep their light)
	UINT lights = 0;
	if (ambientModel)
	{
		for (UINT i = 0; i < m_shadowLightCount && i < (UINT)REMASTER_SHADOW_MAX_LIGHTS; ++i)
		{
			const RemasterShadowLight& l = m_shadowLights[i];
			const float* q = l.position;
			c.lightA[lights][0] = flip * (q[0] * vm._11 + q[1] * vm._21 + q[2] * vm._31 + vm._41);
			c.lightA[lights][1] = flip * (q[0] * vm._12 + q[1] * vm._22 + q[2] * vm._32 + vm._42);
			c.lightA[lights][2] = flip * (q[0] * vm._13 + q[1] * vm._23 + q[2] * vm._33 + vm._43);
			c.lightA[lights][3] = l.innerRange;
			for (int k = 0; k < 3; ++k)
			{
				c.lightB[lights][k] = l.diffuse[k];
				c.lightC[lights][k] = l.ambient[k];
			}
			c.lightB[lights][3] = l.outerRange;
			++lights;
		}
	}
	c.ao5[0] = (float)lights;
	m_context->UpdateSubresource(m_aoCB, 0, nullptr, &c, 0, 0);
	AoGpuTimer(true);

	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* nulls[13] = {};
	m_context->PSSetShaderResources(0, 13, nulls);
	m_context->OMSetRenderTargets(0, nullptr, nullptr);	// the depth buffer is read below
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_aoVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_aoCB);
	m_context->RSSetState(nullptr);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

	// 1. the prefilter: view-space depth, full size
	const D3D11_VIEWPORT full = { 0.0f, 0.0f, (float)m_aoFullWidth, (float)m_aoFullHeight, 0.0f, 1.0f };
	m_context->OMSetRenderTargets(1, &m_aoLinearRTV, nullptr);
	m_context->RSSetViewports(1, &full);
	m_context->PSSetShader(ms ? m_aoDepthMSPS : m_aoDepthPS, nullptr, 0);
	m_context->PSSetShaderResources(ms ? 0 : 1, 1, &m_aoDepthSRV);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 2, nulls);

	// 2. the horizon search, at the occlusion's resolution (chunk 3: with the depth and the terrain's copy for the plane fit, and
	// the sun's visibility)
	ID3D11ShaderResourceView* terrain = terrainCopy ? m_shadowTerrainSRV : nullptr;
	const D3D11_VIEWPORT aoVp = { 0.0f, 0.0f, (float)m_aoWidth, (float)m_aoHeight, 0.0f, 1.0f };
	m_context->OMSetRenderTargets(1, &m_aoRTV[0], nullptr);
	m_context->RSSetViewports(1, &aoVp);
	m_context->PSSetShader(m_aoMainPS, nullptr, 0);
	{
		ID3D11ShaderResourceView* mainSrvs[12] = { ms ? m_aoDepthSRV : nullptr, ms ? nullptr : m_aoDepthSRV, m_aoLinearSRV, nullptr, ms ? terrain : nullptr,
			ms ? nullptr : terrain, nullptr, nullptr, nullptr, nullptr, lit && ms ? m_aoLitSRV : nullptr, lit && !ms ? m_aoLitSRV : nullptr };
		m_context->PSSetShaderResources(0, 12, mainSrvs);
	}
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 13, nulls);
	m_context->PSSetShaderResources(2, 1, &m_aoLinearSRV);

	// 3. the denoise
	int result = 0;
	const UINT passes = m_debugView == REMASTER_DEBUG_VIEW_AO_RAW ? 0u : m_aoSettings.denoise;
	for (UINT i = 0; i < passes; ++i)
	{
		const int next = result == 1 ? 2 : 1;
		m_context->OMSetRenderTargets(1, &m_aoRTV[next], nullptr);
		m_context->PSSetShader(m_aoDenoisePS, nullptr, 0);
		m_context->PSSetShaderResources(3, 1, &m_aoSRV[result]);
		m_context->Draw(3, 0);
		m_context->PSSetShaderResources(3, 1, nulls);
		result = next;
	}

	// 4. the multiply into the world drawn so far
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);
	// in the target's pixels like the constants: the D3D8 viewport's would cover only the top-left 1/renderScale of the scaled world
	const D3D11_VIEWPORT vp = { tx, ty, tw, th, 0.0f, 1.0f };
	m_context->RSSetViewports(1, &vp);
	ID3D11ShaderResourceView* maskSRV = mask ? m_shadowMaskSRV : nullptr;
	ID3D11ShaderResourceView* keepSRV = keep ? m_aoKeepSRV : nullptr;
	ID3D11ShaderResourceView* srvs[13] = { ms ? m_aoDepthSRV : nullptr, ms ? nullptr : m_aoDepthSRV, m_aoLinearSRV, m_aoSRV[result], ms ? terrain : nullptr,
		ms ? nullptr : terrain, ms ? maskSRV : nullptr, ms ? nullptr : maskSRV, ms ? keepSRV : nullptr, ms ? nullptr : keepSRV, nullptr, nullptr,
		bounce ? m_aoColorSRV : nullptr };
	m_context->PSSetShaderResources(0, 13, srvs);
	m_context->OMSetBlendState(debugView ? nullptr : m_aoMultiply, nullptr, 0xFFFFFFFF);
	m_context->PSSetShader(ms ? m_aoApplyPxMSPS : m_aoApplyPS, nullptr, 0);
	m_context->Draw(3, 0);
	if (ms && !pixelEdges)
	{
		m_context->PSSetShader(m_aoApplyMSPS, nullptr, 0);	// the pixels whose samples lie on more than one surface, per sample
		m_context->Draw(3, 0);
	}
	AoGpuTimer(false);
	m_context->PSSetShaderResources(0, 13, nulls);
	if (!m_shadowArmed)
		m_shadowMaskUsed = false;
	m_shadowTerrainValid = false;
	m_aoKeepUsed = false;
	m_aoLitWritten = false;
	m_aoDepthValid = true;
	m_aoLitFrames += lit ? 1 : 0;
	m_aoBounceFrames += bounce ? 1 : 0;
	m_aoScaledFrames += m_aoScaled ? 1 : 0;
	m_aoLightFrames += lights ? 1 : 0;
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_aoApplies;
	m_aoMaskFrames += mask ? 1 : 0;
	m_aoTerrainFrames += terrainCopy ? 1 : 0;
	NotePassEvent("ao-apply");
	if (!m_aoLoggedFirst)
	{
		m_aoLoggedFirst = true;
		Log("D3D8on11: ambient occlusion: first frame at present %llu: %ux%u (%u sample(s))%s, occlusion %ux%u, %u slices x %u steps, radius %g (%.1f px "
			"at view depth 300), focal %.1f px; sun visibility %s, terrain plane fit %s, multi-bounce %s, %u dynamic light(s), edge fade %.1f px",
			m_presents, m_aoFullWidth, m_aoFullHeight, m_sampleCount, m_aoScaled ? " (the scaled world)" : "", m_aoWidth, m_aoHeight, slices, steps,
			(double)radius, (double)(radius * c.ao1[0] / 300.0f), (double)c.ao1[0], lit ? "from the shadow map" : "none (1)", terrainCopy ? "on" : "off",
			bounce ? "on" : "off", lights, (double)c.ao4[3]);
	}
}

void NativeDevice8::ReleaseAo()
{
	m_aoArmed = false;
	m_aoCaptured = false;
	SafeRelease(m_aoVS);
	SafeRelease(m_aoDepthPS);
	SafeRelease(m_aoDepthMSPS);
	SafeRelease(m_aoMainPS);
	SafeRelease(m_aoDenoisePS);
	SafeRelease(m_aoApplyPS);
	SafeRelease(m_aoApplyPxMSPS);
	SafeRelease(m_aoApplyMSPS);
	SafeRelease(m_aoCB);
	SafeRelease(m_aoMultiply);
	SafeRelease(m_aoKeepBlend);
	SafeRelease(m_aoKeepBlendAlpha);
	SafeRelease(m_aoDepthSRV);
	SafeRelease(m_aoLinearSRV);
	SafeRelease(m_aoLinearRTV);
	SafeRelease(m_aoLinear);
	for (int i = 0; i < 3; ++i)
	{
		SafeRelease(m_aoSRV[i]);
		SafeRelease(m_aoRTV[i]);
		SafeRelease(m_aoTex[i]);
	}
	SafeRelease(m_aoKeepSRV);
	SafeRelease(m_aoKeepRTV);
	SafeRelease(m_aoKeep);
	m_aoKeepUsed = false;
	m_aoKeepFailed = false;
	// chunk 3
	SafeRelease(m_aoLitSRV);
	SafeRelease(m_aoLitRTV);
	SafeRelease(m_aoLit);
	m_aoLitWritten = false;
	m_aoLitFailed = false;
	SafeRelease(m_aoShadowPS);
	SafeRelease(m_aoShadowPxMSPS);
	SafeRelease(m_aoShadowMSPS);
	SafeRelease(m_aoShadowPxMSAllPS);
	SafeRelease(m_aoShadowBlend);
	SafeRelease(m_aoColorSRV);
	SafeRelease(m_aoColor);
	m_aoColorFailed = false;
	m_aoDepthSource = nullptr;
	m_aoScaled = false;
	m_aoDepthValid = false;
	ReleaseAoGpuTimers();
	m_aoWidth = m_aoHeight = m_aoFullWidth = m_aoFullHeight = m_aoSamples = 0;
	m_aoQuality = ~0u;
	m_aoFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogAoSummary()
{
	if (!m_aoSettings.enabled && !m_aoFrames && !m_aoSettingsRefused)
		return;
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s, %s, strength %g, radius %g, model %s: %llu frames armed, %llu applied (%llu skipped), %llu refused, %llu settings refused; "
		"%llu with the additive draws' mask, %llu with the terrain's depth; overlays: %llu draws into the keep mask, %llu left out (stencil writes); "
		"%llu with the sun's visibility, %llu with dynamic lights, %llu with multi-bounce, %llu in the scaled world; GPU %.3f ms per apply (%llu timed)%s",
		m_aoSettings.enabled ? "on" : "off", m_aoSettings.quality ? "high" : "low", (double)m_aoSettings.strength, (double)m_aoSettings.radius,
		m_aoSettings.model ? "ambient" : "multiply", m_aoFrames, m_aoApplies, m_aoApplySkipped, m_aoRefused, m_aoSettingsRefused, m_aoMaskFrames,
		m_aoTerrainFrames, m_aoKeepDraws, m_aoKeepSkipped, m_aoLitFrames, m_aoLightFrames, m_aoBounceFrames, m_aoScaledFrames,
		m_aoGpuSamples ? m_aoGpuMs / (double)m_aoGpuSamples : 0.0, m_aoGpuSamples, m_aoFailed ? ", its objects failed" : "");
	Log("D3D8on11: ambient occlusion: %s", buf);
	TraceNote("device", "ao", buf);
}

// ---------------------------------------------------------------------------------------------------
// F4 chunk 3

// The R8 target the shadow map's receivers' pass writes the sun's visibility into while the occlusion is armed with its ambient
// model (ShadowApply uses its lit variant only then). Null (the occlusion then takes the sun as unblocked) in the scaled world, on
// a failure, or when the lit variant cannot be made.
ID3D11RenderTargetView* NativeDevice8::AoLitTarget()
{
	if (!m_aoArmed || m_aoScaled || m_aoSettings.model != (UINT)REMASTER_AO_AMBIENT || m_aoLitFailed || !m_sceneDepth || !EnsureAoShadowVariant())
		return nullptr;
	D3D11_TEXTURE2D_DESC dd = {};
	m_sceneDepth->GetDesc(&dd);
	if (m_aoLit)
	{
		D3D11_TEXTURE2D_DESC ld = {};
		m_aoLit->GetDesc(&ld);
		if (ld.Width != dd.Width || ld.Height != dd.Height || ld.SampleDesc.Count != dd.SampleDesc.Count || ld.SampleDesc.Quality != dd.SampleDesc.Quality)
		{
			SafeRelease(m_aoLitSRV);
			SafeRelease(m_aoLitRTV);
			SafeRelease(m_aoLit);
		}
	}
	if (!m_aoLit)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = dd.Width;
		td.Height = dd.Height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8_UNORM;
		td.SampleDesc = dd.SampleDesc;	// the receivers' pass writes it per sample on MSAA edges, with the world target
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_aoLit);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_aoLit, nullptr, &m_aoLitRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_aoLit, nullptr, &m_aoLitSRV);
		if (FAILED(hr))
		{
			LogOnce("ao.lit", "ambient occlusion: the sun's visibility target could not be made (hr 0x%08lX); the ambient model takes the sun as unblocked",
				(unsigned long)hr);
			SafeRelease(m_aoLitSRV);
			SafeRelease(m_aoLitRTV);
			SafeRelease(m_aoLit);
			m_aoLitFailed = true;
			return nullptr;
		}
	}
	m_aoLitWritten = true;
	return m_aoLitRTV;
}

bool NativeDevice8::EnsureAoShadowVariant()
{
	if (m_aoShadowBlend)
		return true;
	if (m_aoLitFailed || !m_shadowMultiply)
		return false;
	HRESULT hr = m_device->CreatePixelShader(g_shadow_apply_lit_ps, sizeof(g_shadow_apply_lit_ps), nullptr, &m_aoShadowPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_shadow_apply_px_ms_lit_ps, sizeof(g_shadow_apply_px_ms_lit_ps), nullptr, &m_aoShadowPxMSPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_shadow_apply_ms_lit_ps, sizeof(g_shadow_apply_ms_lit_ps), nullptr, &m_aoShadowMSPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_shadow_apply_px_ms_all_lit_ps, sizeof(g_shadow_apply_px_ms_all_lit_ps), nullptr, &m_aoShadowPxMSAllPS);
	if (SUCCEEDED(hr))
	{
		D3D11_BLEND_DESC bd = {};
		m_shadowMultiply->GetDesc(&bd);	// target 0 exactly the shadows' multiply
		bd.IndependentBlendEnable = TRUE;
		D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[1];
		t = D3D11_RENDER_TARGET_BLEND_DESC();
		t.BlendEnable = FALSE;
		t.SrcBlend = D3D11_BLEND_ONE;
		t.DestBlend = D3D11_BLEND_ZERO;
		t.BlendOp = D3D11_BLEND_OP_ADD;
		t.SrcBlendAlpha = D3D11_BLEND_ONE;
		t.DestBlendAlpha = D3D11_BLEND_ZERO;
		t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		hr = m_device->CreateBlendState(&bd, &m_aoShadowBlend);
	}
	if (FAILED(hr))
	{
		LogOnce("ao.shadowvariant", "ambient occlusion: the shadow map's lit variant could not be made (hr 0x%08lX); the ambient model takes the sun as unblocked",
			(unsigned long)hr);
		SafeRelease(m_aoShadowPS);
		SafeRelease(m_aoShadowPxMSPS);
		SafeRelease(m_aoShadowMSPS);
		SafeRelease(m_aoShadowPxMSAllPS);
		SafeRelease(m_aoShadowBlend);
		m_aoLitFailed = true;
		return false;
	}
	return true;
}

// Multi-bounce's albedo: the world drawn so far (the current target), one sample per pixel. False (no multi-bounce this frame,
// logged once) when it cannot be made.
bool NativeDevice8::AoCopyColour()
{
	if (m_aoColorFailed || !m_targetRTV)
		return false;
	ID3D11Resource* res = nullptr;
	m_targetRTV->GetResource(&res);
	ID3D11Texture2D* src = nullptr;
	if (res)
	{
		res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src);
		res->Release();
	}
	if (!src)
		return false;
	D3D11_TEXTURE2D_DESC sd = {};
	src->GetDesc(&sd);
	D3D11_RENDER_TARGET_VIEW_DESC rd = {};
	m_targetRTV->GetDesc(&rd);
	const DXGI_FORMAT format = rd.Format;	// typed (the world target may be typeless)
	if (m_aoColor)
	{
		D3D11_TEXTURE2D_DESC cd = {};
		m_aoColor->GetDesc(&cd);
		if (cd.Width != sd.Width || cd.Height != sd.Height || cd.Format != format)
		{
			SafeRelease(m_aoColorSRV);
			SafeRelease(m_aoColor);
		}
	}
	HRESULT hr = S_OK;
	if (!m_aoColor)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = sd.Width;
		td.Height = sd.Height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = format;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_aoColor);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_aoColor, nullptr, &m_aoColorSRV);
	}
	if (FAILED(hr) || rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY || rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY
		|| (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && rd.Texture2D.MipSlice != 0) || sd.MipLevels > 1 || sd.ArraySize > 1)
	{
		LogOnce("ao.colour", "ambient occlusion: the world's colour for multi-bounce could not be %s (hr 0x%08lX); no multi-bounce",
			FAILED(hr) ? "made" : "read from this target", (unsigned long)hr);
		SafeRelease(m_aoColorSRV);
		SafeRelease(m_aoColor);
		m_aoColorFailed = FAILED(hr);
		src->Release();
		return false;
	}
	if (sd.SampleDesc.Count > 1)
		m_context->ResolveSubresource(m_aoColor, 0, src, 0, format);
	else
		m_context->CopySubresourceRegion(m_aoColor, 0, 0, 0, 0, src, 0, nullptr);
	src->Release();
	return true;
}

// -d3d11Profile: two timestamps around the occlusion's passes, read back a few applies later without waiting (the shadows' way)
void NativeDevice8::AoGpuTimer(bool begin)
{
	if (!m_profile.enabled || !m_device || !m_context)
		return;
	const int n = (int)(sizeof(m_aoGpuBegin) / sizeof(m_aoGpuBegin[0]));
	if (begin)
	{
		for (int i = 0; i < n; ++i)
		{
			if (!m_aoGpuPending[i])
				continue;
			UINT64 t0 = 0, t1 = 0;
			if (m_context->GetData(m_aoGpuBegin[i], &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
				|| m_context->GetData(m_aoGpuEnd[i], &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
				continue;
			m_aoGpuPending[i] = false;
			if (m_gpuFrequency && t1 >= t0)
			{
				m_aoGpuMs += (double)(t1 - t0) * 1000.0 / (double)m_gpuFrequency;
				++m_aoGpuSamples;
			}
		}
		const int k = m_aoGpuNext;
		if (!m_aoGpuBegin[k])
		{
			D3D11_QUERY_DESC qd = {};
			qd.Query = D3D11_QUERY_TIMESTAMP;
			m_device->CreateQuery(&qd, &m_aoGpuBegin[k]);
			m_device->CreateQuery(&qd, &m_aoGpuEnd[k]);
		}
		if (!m_aoGpuBegin[k] || !m_aoGpuEnd[k])
			return;
		m_aoGpuPending[k] = false;	// not back after n applies: dropped
		m_context->End(m_aoGpuBegin[k]);
		m_aoGpuOpen = true;
		return;
	}
	if (!m_aoGpuOpen)
		return;
	const int k = m_aoGpuNext;
	m_context->End(m_aoGpuEnd[k]);
	m_aoGpuPending[k] = true;
	m_aoGpuOpen = false;
	m_aoGpuNext = (k + 1) % n;
}

void NativeDevice8::ReleaseAoGpuTimers()
{
	const int n = (int)(sizeof(m_aoGpuBegin) / sizeof(m_aoGpuBegin[0]));
	for (int i = 0; i < n; ++i)
	{
		SafeRelease(m_aoGpuBegin[i]);
		SafeRelease(m_aoGpuEnd[i]);
		m_aoGpuPending[i] = false;
	}
	m_aoGpuOpen = false;
}

// -remasterCaptureDepth (testing aid): the last applied frame's view-space depth as a .pfm ("Pf", width height, -1.0 for little
// endian, then the rows bottom to top)
BOOL NativeDevice8::WriteAoDepth(const char* path)
{
	if (!path || !*path || !m_aoDepthValid || !m_aoLinear || !m_device || !m_context || m_lost)
	{
		LogOnce("ao.depthdump", "WriteAoDepth: no ambient occlusion has been applied since the last Reset (RemasterSSAO off?); nothing written");
		return FALSE;
	}
	MsaaRunClose();
	D3D11_TEXTURE2D_DESC td = {};
	m_aoLinear->GetDesc(&td);
	td.Usage = D3D11_USAGE_STAGING;
	td.BindFlags = 0;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	td.MiscFlags = 0;
	ID3D11Texture2D* staging = nullptr;
	if (FAILED(m_device->CreateTexture2D(&td, nullptr, &staging)) || !staging)
	{
		LogOnce("ao.depthdump.staging", "WriteAoDepth: the read-back texture could not be made; nothing written");
		return FALSE;
	}
	m_context->CopyResource(staging, m_aoLinear);
	D3D11_MAPPED_SUBRESOURCE map = {};
	BOOL ok = FALSE;
	if (SUCCEEDED(m_context->Map(staging, 0, D3D11_MAP_READ, 0, &map)))
	{
		FILE* f = nullptr;
		if (fopen_s(&f, path, "wb") == 0 && f)
		{
			fprintf(f, "Pf\n%u %u\n-1.0\n", td.Width, td.Height);
			ok = TRUE;
			for (UINT y = td.Height; y-- > 0 && ok;)
				ok = fwrite((const char*)map.pData + (size_t)y * map.RowPitch, sizeof(float), td.Width, f) == td.Width;
			ok = fclose(f) == 0 && ok;
		}
		m_context->Unmap(staging, 0);
	}
	staging->Release();
	if (ok)
		Log("D3D8on11: ambient occlusion: the view-space depth (%ux%u) written to %s", td.Width, td.Height, path);
	else
		LogOnce("ao.depthdump.write", "WriteAoDepth: %s could not be written", path);
	return ok;
}

} // namespace d3d8on11
