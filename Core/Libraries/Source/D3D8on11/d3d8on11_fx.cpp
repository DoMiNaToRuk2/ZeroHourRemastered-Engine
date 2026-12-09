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


// D3D8on11 native renderer, fx track (lit particles): smoke and dust lit by the sun, the ambient and the fires and explosions near
// them, and optionally thicker.
//
// It rides on F6's soft particles (d3d8on11_soft.cpp): inside a PARTICLES pass armed for them, the game also gives the frame's
// lights (SetFxFrame). A soft draw of blend kind 2 (SRCALPHA / INVSRCALPHA: smoke, dust) of the billboard or volume class then gets
// the lit variant of the soft pixel shader (ps_main_lit*, shaders\ff.hlsl) with the lights in view space (b13). Everything else of
// the draw is the soft one: blend, depth, vertex buffers, draw order. Additive draws (fire, glows, sparks) and streaks keep the
// soft shader. The game makes no particle more: the thicker smoke is the same particles drawn more opaque.
//
// With the settings off (the default) SetFxFrame refuses every pass, so PrepareDraw's whole cost is one test of m_fxArmed.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "ff_ps_lit.h"
#include "ff_ps_lit1.h"
#include "ff_ps_lit2.h"
#include "fxlight_vs.h"
#include "fxlight_ps.h"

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

/// b13 is free in the fixed-function pixel shader (b0 its constants, b5 W3c's fix-up, b6 the shadow caster, b7 F6, b10 / b11 F7).
const UINT FX_CONSTANT_SLOT = 13;

bool InRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

bool AllInRange(const float* v, int n, float lo, float hi)
{
	for (int i = 0; i < n; ++i)
		if (!InRange(v[i], lo, hi))
			return false;
	return true;
}

/// v (a row vector) times the 3 x 3 part of m, plus m's translation when point
void TransformRow(const D3DMATRIX& m, const float v[3], bool point, float out[3])
{
	out[0] = v[0] * m._11 + v[1] * m._21 + v[2] * m._31 + (point ? m._41 : 0.0f);
	out[1] = v[0] * m._12 + v[1] * m._22 + v[2] * m._32 + (point ? m._42 : 0.0f);
	out[2] = v[0] * m._13 + v[1] * m._23 + v[2] * m._33 + (point ? m._43 : 0.0f);
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 22

BOOL NativeDevice8::SetFxSettings(const RemasterFxSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterFxSettings))
	{
		LogOnce("fx.settings.size", "SetFxSettings: wrong size %u (expected %u); the settings are unchanged", settings ? settings->size : 0u,
			(unsigned)sizeof(RemasterFxSettings));
		return FALSE;
	}
	const RemasterFxSettings& s = *settings;
	bool reservedZero = true;
	for (UINT r : s.reserved)
		reservedZero = reservedZero && r == 0;
	const bool ok = s.litParticles <= 1u && InRange(s.litStrength, 0.0f, 1.0f) && InRange(s.density, 0.0f, 2.0f) && InRange(s.fireLight, 0.0f, 4.0f)
		&& (s.bend == 0.0f || InRange(s.bend, 0.1f, 4.0f)) && InRange(s.wrap, 0.0f, 1.0f) && s.sceneLights <= 1u && InRange(s.sceneStrength, 0.0f, 4.0f)
		&& s.maxLights <= (UINT)REMASTER_FX_MAX_LIGHTS && s.sceneShadows <= 1u && reservedZero;
	if (!ok)
	{
		LogOnce("fx.settings.invalid", "SetFxSettings: refused (lit particles %u, strength %g, density %g, fire light %g, bend %g, wrap %g, scene lights %u, "
			"strength %g, max %u, shadows %u); the settings are unchanged", s.litParticles, (double)s.litStrength, (double)s.density, (double)s.fireLight, (double)s.bend,
			(double)s.wrap, s.sceneLights, (double)s.sceneStrength, s.maxLights, s.sceneShadows);
		return FALSE;
	}
	if (memcmp(&s, &m_fxSettings, sizeof(s)) != 0)
	{
		Log("D3D8on11: lit particles: %s, sun strength %g, density +%g, fire light %g, bend %g, wrap %g; scene lights: %s, strength %g, at most %u, shadows %s",
			s.litParticles ? "on" : "off", (double)s.litStrength, (double)s.density, (double)s.fireLight, (double)(s.bend > 0.0f ? s.bend : 1.0f), (double)s.wrap,
			s.sceneLights ? "on" : "off", (double)s.sceneStrength, s.maxLights ? s.maxLights : (UINT)REMASTER_FX_MAX_LIGHTS, s.sceneShadows ? "on" : "off");
		m_fxSettings = s;
		m_fxUploadedValid = false;
	}
	if (!s.litParticles)
		m_fxArmed = false;
	if (!s.sceneLights)
		m_fxSceneArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetFxFrame(const RemasterFxFrame* frame)
{
	const int top = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	const bool scenePass = (m_passOpen & (1u << REMASTER_PASS_WORLD)) && (top == (int)REMASTER_PASS_TERRAIN || top == (int)REMASTER_PASS_OPAQUE);
	if (scenePass)
		m_fxSceneArmed = false;
	else
		m_fxArmed = false;
	if (!frame)
		return FALSE;
	if ((scenePass ? !m_fxSettings.sceneLights : !m_fxSettings.litParticles) || m_fxFailed)
	{
		if (scenePass)
			++m_fxSceneRefused;
		else
			++m_fxFramesRefused;
		return FALSE;
	}
	const RemasterFxFrame& f = *frame;
	bool ok = f.size == sizeof(RemasterFxFrame) && f.lightCount <= REMASTER_FX_MAX_LIGHTS && AllInRange(f.sunDirection, 3, -1e6f, 1e6f)
		&& AllInRange(f.sunColor, 3, 0.0f, 2.0f) && AllInRange(f.ambient, 3, 0.0f, 2.0f);
	if (ok)
	{
		const float len2 = f.sunDirection[0] * f.sunDirection[0] + f.sunDirection[1] * f.sunDirection[1] + f.sunDirection[2] * f.sunDirection[2];
		ok = len2 > 1e-12f;
		for (UINT r : f.reserved)
			ok = ok && r == 0;
		for (UINT i = 0; ok && i < f.lightCount; ++i)
		{
			const RemasterFxLight& l = f.lights[i];
			ok = AllInRange(l.position, 3, -1e7f, 1e7f) && InRange(l.innerRange, 0.0f, 1e5f) && InRange(l.outerRange, l.innerRange, 1e5f)
				&& l.outerRange > l.innerRange && AllInRange(l.color, 3, 0.0f, 8.0f);
		}
	}
	if (!ok)
	{
		if (scenePass)
			++m_fxSceneRefused;
		else
			++m_fxFramesRefused;
		LogOnce("fx.frame.invalid", "SetFxFrame: refused (size %u, %u lights, or a value out of range or NaN); nothing is lit in that pass", f.size, f.lightCount);
		return FALSE;
	}
	if (scenePass)
	{
		if (f.lightCount == 0 || !BoundSceneDepth() || m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !FxSceneEnsureObjects())
		{
			++m_fxSceneRefused;
			return FALSE;
		}
		m_fxSceneFrame = f;
		m_fxSceneArmed = true;
		++m_fxSceneFrames;
		return TRUE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_PARTICLES)
	{
		++m_fxFramesRefused;
		LogOnce("fx.frame.pass", "SetFxFrame outside a Particles pass inside World (present %llu); nothing is lit in it", m_presents);
		return FALSE;
	}
	if (!m_softArmed)
	{
		++m_fxFramesRefused;
		LogOnce("fx.frame.soft", "SetFxFrame: the Particles pass is not armed for the soft particles (present %llu); nothing is lit in it (lit particles need "
			"the soft particles on)", m_presents);
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !FxEnsureObjects())
	{
		++m_fxFramesRefused;
		return FALSE;
	}
	m_fxFrame = f;
	m_fxArmed = true;
	++m_fxFrames;
	m_fxLightsSeen += f.lightCount;
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes and the draws

void NativeDevice8::FxAtMarker(RemasterPass pass, BOOL begin)
{
	if (!begin && (pass == REMASTER_PASS_PARTICLES || pass == REMASTER_PASS_WORLD))
		m_fxArmed = false;
	if (!begin && pass == REMASTER_PASS_OPAQUE && m_fxSceneArmed)
	{
		FxSceneApply();
		m_fxSceneArmed = false;
	}
	if (!begin && pass == REMASTER_PASS_WORLD)
		m_fxSceneArmed = false;
}

namespace
{
struct FxLightConstants
{
	float lin[4];
	float depthMap[4];
	float pixel[4];
	float misc[4];
	float shadow[4];	// x: steps (0 = no shadows), y: the longest march (world units), z: the thickness of what blocks, w: the bias per unit
	float lightPos[REMASTER_FX_MAX_LIGHTS][4];
	float lightColor[REMASTER_FX_MAX_LIGHTS][4];
};
}

bool NativeDevice8::FxSceneEnsureObjects()
{
	if (m_fxFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_fxLightVS)
	{
		what = "scene light shaders";
		hr = m_device->CreateVertexShader(g_fxlight_vs, sizeof(g_fxlight_vs), nullptr, &m_fxLightVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_fxlight_ps, sizeof(g_fxlight_ps), nullptr, &m_fxLightPS);
		if (SUCCEEDED(hr))
		{
			what = "scene light constants";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(FxLightConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_fxLightConstants);
		}
		if (SUCCEEDED(hr))
		{
			what = "scene light blend";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = TRUE;
			t.SrcBlend = D3D11_BLEND_DEST_COLOR;
			t.DestBlend = D3D11_BLEND_ONE;
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ZERO;
			t.DestBlendAlpha = D3D11_BLEND_ONE;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_fxLightBlend);
		}
	}
	if (SUCCEEDED(hr) && !m_fxSceneSRV && m_sceneDepth)
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		if (m_sampleCount > 1)
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		else
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
		}
		what = "depth view";
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_fxSceneSRV);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: scene lights: the %s could not be created (hr 0x%08lX); nothing is lit until the next Reset", what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "fx.scene.create", what ? what : "objects");
		ReleaseFx();
		m_fxFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::FxSceneApply()
{
	MsaaRunClose();
	ID3D11Texture2D* const depth = BoundSceneDepth();
	ID3D11ShaderResourceView* const depthSRV = m_targetScaled ? m_worldDepthSRV : m_fxSceneSRV;
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	if (!depth || !depthSRV || !m_targetRTV || m_lost || !m_context || m_nativeDrawActive || proj._34 == 0.0f || proj._11 == 0.0f || proj._22 == 0.0f)
	{
		++m_fxSceneSkipped;
		LogOnce("fx.scene.skipped", "scene lights: Opaque ended without the scene's depth buffer, with another target or without a perspective camera (present %llu); "
			"not applied (counted)", m_presents);
		return;
	}
	const D3DMATRIX& view = Transform(D3DTS_VIEW);
	const float flip = proj._34 < 0.0f ? -1.0f : 1.0f;
	FxLightConstants c = {};
	c.lin[0] = proj._33;
	c.lin[1] = proj._34;
	c.lin[2] = proj._43;
	c.lin[3] = proj._44;
	const float minZ = m_viewport.MinZ, maxZ = m_viewport.MaxZ;
	c.depthMap[0] = minZ;
	c.depthMap[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.depthMap[2] = (float)m_sampleCount;
	c.depthMap[3] = m_fxSettings.sceneStrength;
	const UINT width = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, height = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = m_viewport.X * sx, vy = m_viewport.Y * sy, vw = (m_viewport.Width ? m_viewport.Width : width) * sx, vh = (m_viewport.Height ? m_viewport.Height : height) * sy;
	c.pixel[0] = (float)(2.0 / (vw * proj._11));
	c.pixel[1] = (float)((-2.0 * vx / vw - 1.0 - flip * proj._31) / proj._11);
	c.pixel[2] = (float)(-2.0 / (vh * proj._22));
	c.pixel[3] = (float)((2.0 * vy / vh + 1.0 - flip * proj._32) / proj._22);
	const RemasterFxFrame& f = m_fxSceneFrame;
	const UINT cap = m_fxSettings.maxLights ? m_fxSettings.maxLights : (UINT)REMASTER_FX_MAX_LIGHTS;
	UINT n = 0;
	for (UINT i = 0; i < f.lightCount && n < cap; ++i)
	{
		const RemasterFxLight& l = f.lights[i];
		float p[3];
		TransformRow(view, l.position, true, p);
		p[2] *= flip;
		c.lightPos[n][0] = p[0];
		c.lightPos[n][1] = p[1];
		c.lightPos[n][2] = p[2];
		c.lightPos[n][3] = l.innerRange;
		c.lightColor[n][0] = l.color[0];
		c.lightColor[n][1] = l.color[1];
		c.lightColor[n][2] = l.color[2];
		c.lightColor[n][3] = 1.0f / (l.outerRange - l.innerRange);
		++n;
	}
	c.misc[0] = (float)n;
	c.misc[1] = 0.2f;	// a little wrap: the side of a tank turned away from a blast still catches some of it
	c.misc[2] = (float)width;
	c.misc[3] = (float)height;
	if (m_fxSettings.sceneShadows)
	{
		c.shadow[0] = 12.0f;	// steps along the march (jittered per pixel; TAA smooths what is left)
		c.shadow[1] = 90.0f;	// a tank or an infantryman's shadow, not a whole building's: the march stops this far from the pixel
		c.shadow[2] = 30.0f;	// what is in front of the march by more than this is a separate thing further up (no shadow)
		c.shadow[3] = 0.02f;	// the ground's own slope does not block: bias 1 unit + this per unit marched
	}
	m_context->UpdateSubresource(m_fxLightConstants, 0, nullptr, &c, 0, 0);
	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* nulls[2] = {};
	m_context->PSSetShaderResources(0, 2, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read
	const D3D11_VIEWPORT vp = { (float)vx, (float)vy, (float)vw, (float)vh, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_fxLightVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_fxLightPS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_fxLightConstants);
	m_context->PSSetShaderResources(ms ? 0 : 1, 1, &depthSRV);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(m_fxLightBlend, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 2, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_fxSceneApplies;
	m_fxSceneLightsUsed += n;
	NotePassEvent("fx-scene-lights");
	if (m_fxSceneApplies == 1)
		Log("D3D8on11: scene lights: first frame at present %llu: %ux%u, %u sample(s)%s, %u light(s), strength %g, shadows %s", m_presents, width, height,
			m_sampleCount, m_targetScaled ? " (the scaled world)" : "", n, (double)m_fxSettings.sceneStrength, m_fxSettings.sceneShadows ? "on" : "off");
}

ID3D11PixelShader* NativeDevice8::FxDrawShader(UINT softKind)
{
	if (softKind != 2u || m_debugView == REMASTER_DEBUG_VIEW_SOFT_FADE || (m_softClass != (UINT)REMASTER_SOFT_BILLBOARD && m_softClass != (UINT)REMASTER_SOFT_VOLUME) || !m_ffPSLit)
		return nullptr;
	++m_fxDraws;
	return m_psStages <= 1 ? m_ffPSLit1 : (m_psStages == 2 ? m_ffPSLit2 : m_ffPSLit);
}

void NativeDevice8::FxBind()
{
	float c[4 * (6 + 2 * REMASTER_FX_MAX_LIGHTS)] = {};
	const D3DMATRIX& view = Transform(D3DTS_VIEW);
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	const RemasterFxSettings& s = m_fxSettings;
	const RemasterFxFrame& f = m_fxFrame;
	// The shaders' space: the D3D8 view space with z made the positive depth (W3D's right-handed camera, projection _34 = -1, looks
	// down -z: z changes sign; a reflection, so every dot product stays the same): x right, y up, the camera looking along +z
	const float flip = proj._34 < 0.0f ? -1.0f : 1.0f;
	// The sun in that space (a direction: the view's rotation only)
	float sun[3];
	TransformRow(view, f.sunDirection, false, sun);
	sun[2] *= flip;
	const float len = sqrtf(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
	for (int k = 0; k < 3; ++k)
		c[k] = len > 1e-12f ? sun[k] / len : (k == 2 ? -1.0f : 0.0f);
	c[3] = s.litStrength;
	for (int k = 0; k < 3; ++k)
	{
		c[4 + k] = f.sunColor[k];
		c[8 + k] = f.ambient[k];
	}
	c[7] = s.density;
	c[11] = s.bend > 0.0f ? s.bend : 1.0f;
	c[12] = s.wrap;
	c[13] = s.fireLight;
	c[14] = (float)f.lightCount;
	// A pixel's x and y in that space from its position and depth d: ndc = (pixel - origin) / size x 2 - 1 (y flipped), x = (ndc -
	// flip x P3x) x d / Pxx. rscale: inside the scaled world the pixels are the scaled world's.
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = m_viewport.X * sx, vy = m_viewport.Y * sy, vw = m_viewport.Width * sx, vh = m_viewport.Height * sy;
	if (vw > 0.0 && vh > 0.0 && proj._11 != 0.0f && proj._22 != 0.0f)
	{
		c[16] = (float)(2.0 / (vw * proj._11));
		c[17] = (float)((-2.0 * vx / vw - 1.0 - flip * proj._31) / proj._11);
		c[18] = (float)(-2.0 / (vh * proj._22));
		c[19] = (float)((2.0 * vy / vh + 1.0 - flip * proj._32) / proj._22);
	}
	for (UINT i = 0; i < f.lightCount && i < REMASTER_FX_MAX_LIGHTS; ++i)
	{
		const RemasterFxLight& l = f.lights[i];
		float p[3];
		TransformRow(view, l.position, true, p);
		p[2] *= flip;
		float* pos = &c[24 + 4 * i];
		float* col = &c[24 + 4 * REMASTER_FX_MAX_LIGHTS + 4 * i];
		pos[0] = p[0];
		pos[1] = p[1];
		pos[2] = p[2];
		pos[3] = l.innerRange;
		col[0] = l.color[0];
		col[1] = l.color[1];
		col[2] = l.color[2];
		col[3] = 1.0f / (l.outerRange - l.innerRange);
	}
	if (!m_fxUploadedValid || memcmp(c, m_fxUploaded, sizeof(c)) != 0)
	{
		m_context->UpdateSubresource(m_fxConstants, 0, nullptr, c, 0, 0);
		memcpy(m_fxUploaded, c, sizeof(c));
		m_fxUploadedValid = true;
	}
	m_context->PSSetConstantBuffers(FX_CONSTANT_SLOT, 1, &m_fxConstants);
}

bool NativeDevice8::FxEnsureObjects()
{
	if (m_fxFailed)
		return false;
	if (m_ffPSLit && m_fxConstants)
		return true;
	const char* what = "shaders";
	HRESULT hr = m_device->CreatePixelShader(g_ff_ps_lit, sizeof(g_ff_ps_lit), nullptr, &m_ffPSLit);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ff_ps_lit1, sizeof(g_ff_ps_lit1), nullptr, &m_ffPSLit1);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ff_ps_lit2, sizeof(g_ff_ps_lit2), nullptr, &m_ffPSLit2);
	if (SUCCEEDED(hr))
	{
		what = "constant buffer";
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = sizeof(m_fxUploaded);
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		hr = m_device->CreateBuffer(&bd, nullptr, &m_fxConstants);
		m_fxUploadedValid = false;
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: lit particles: the %s could not be created (hr 0x%08lX); nothing is lit until the next Reset", what, (unsigned long)hr);
		TraceNote("unsupported", "fx.create", what);
		ReleaseFx();
		m_fxFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ReleaseFx()
{
	SafeRelease(m_ffPSLit);
	SafeRelease(m_ffPSLit1);
	SafeRelease(m_ffPSLit2);
	SafeRelease(m_fxConstants);
	SafeRelease(m_fxLightVS);
	SafeRelease(m_fxLightPS);
	SafeRelease(m_fxLightConstants);
	SafeRelease(m_fxLightBlend);
	SafeRelease(m_fxSceneSRV);
	m_fxUploadedValid = false;
	m_fxArmed = false;
	m_fxSceneArmed = false;
	m_fxFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogFxSummary()
{
	if (!m_fxSettings.litParticles && !m_fxSettings.sceneLights && !m_fxFrames && !m_fxFramesRefused && !m_fxSceneFrames && !m_fxSceneRefused)
		return;
	char buf[384];
	snprintf(buf, sizeof(buf), "%llu lit passes (%llu refused), %llu lit draws, %llu point lights given; scene lights: %llu frames (%llu refused), %llu applied "
		"(%llu skipped), %llu lights used", m_fxFrames, m_fxFramesRefused, m_fxDraws, m_fxLightsSeen, m_fxSceneFrames, m_fxSceneRefused, m_fxSceneApplies,
		m_fxSceneSkipped, m_fxSceneLightsUsed);
	Log("D3D8on11: lit particles: %s", buf);
	TraceNote("device", "litparticles", buf);
}

} // namespace d3d8on11
