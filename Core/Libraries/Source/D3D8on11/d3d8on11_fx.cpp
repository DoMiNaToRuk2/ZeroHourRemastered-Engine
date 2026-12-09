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
		&& (s.bend == 0.0f || InRange(s.bend, 0.1f, 4.0f)) && InRange(s.wrap, 0.0f, 1.0f) && reservedZero;
	if (!ok)
	{
		LogOnce("fx.settings.invalid", "SetFxSettings: refused (lit particles %u, strength %g, density %g, fire light %g, bend %g, wrap %g); the settings are unchanged",
			s.litParticles, (double)s.litStrength, (double)s.density, (double)s.fireLight, (double)s.bend, (double)s.wrap);
		return FALSE;
	}
	if (memcmp(&s, &m_fxSettings, sizeof(s)) != 0)
	{
		Log("D3D8on11: lit particles: %s, sun strength %g, density +%g, fire light %g, bend %g, wrap %g", s.litParticles ? "on" : "off", (double)s.litStrength,
			(double)s.density, (double)s.fireLight, (double)(s.bend > 0.0f ? s.bend : 1.0f), (double)s.wrap);
		m_fxSettings = s;
		m_fxUploadedValid = false;
	}
	if (!s.litParticles)
		m_fxArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetFxFrame(const RemasterFxFrame* frame)
{
	m_fxArmed = false;
	if (!frame)
		return FALSE;
	if (!m_fxSettings.litParticles || m_fxFailed)
	{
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
		++m_fxFramesRefused;
		LogOnce("fx.frame.invalid", "SetFxFrame: refused (size %u, %u lights, or a value out of range or NaN); nothing is lit in that pass", f.size, f.lightCount);
		return FALSE;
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
	m_fxUploadedValid = false;
	m_fxArmed = false;
	m_fxFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogFxSummary()
{
	if (!m_fxSettings.litParticles && !m_fxFrames && !m_fxFramesRefused)
		return;
	char buf[256];
	snprintf(buf, sizeof(buf), "%llu lit passes (%llu refused), %llu lit draws, %llu point lights given", m_fxFrames, m_fxFramesRefused, m_fxDraws, m_fxLightsSeen);
	Log("D3D8on11: lit particles: %s", buf);
	TraceNote("device", "litparticles", buf);
}

} // namespace d3d8on11
