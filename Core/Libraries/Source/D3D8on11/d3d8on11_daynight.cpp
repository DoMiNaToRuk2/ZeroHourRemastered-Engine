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


// D3D8on11 native renderer, dncore track: the day and night cycle's light.
//
// The game gives each WORLD pass a frame (SetDayNightFrame: a multiply and a lift worked out from its own render-side clock; nothing
// the logic reads). At OPAQUE's end (the terrain, units, buildings and trees drawn, with the shadows, the ambient occlusion and the
// scene lights already applied) one full-screen pass makes every pixel pixel x multiply + add (shaders\daynight.hlsl, dual-source
// blending, nothing read). The sky, water, translucent meshes, particles (fires, glows, explosions), the icon UI and the UI come after
// and keep their own colours. Without a frame (the default) nothing is made and MarkPass's whole cost is one test of m_dnArmed.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "daynight_vs.h"
#include "daynight_ps.h"

#include <stdio.h>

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

bool DnInRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

struct DayNightConstants
{
	float multiply[4];
	float add[4];
};

} // namespace

BOOL NativeDevice8::SetDayNightFrame(const RemasterDayNightFrame* frame)
{
	m_dnArmed = false;
	if (!frame)
		return FALSE;
	const RemasterDayNightFrame& f = *frame;
	bool ok = f.size == sizeof(RemasterDayNightFrame);
	for (int k = 0; ok && k < 3; ++k)
		ok = DnInRange(f.multiply[k], 0.0f, 2.0f) && DnInRange(f.add[k], 0.0f, 0.25f);
	for (UINT r : f.reserved)
		ok = ok && r == 0;
	if (!ok)
	{
		++m_dnRefused;
		LogOnce("daynight.frame.invalid", "SetDayNightFrame: refused (size %u, or a value out of range or NaN, or a reserved field not 0); no day / night light in that pass", f.size);
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_dnRefused;
		LogOnce("daynight.frame.pass", "SetDayNightFrame outside a World pass (present %llu); no day / night light", m_presents);
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !DayNightEnsureObjects())
	{
		++m_dnRefused;
		return FALSE;
	}
	m_dnFrame = f;
	m_dnArmed = true;
	++m_dnFrames;
	return TRUE;
}

void NativeDevice8::DayNightAtMarker(RemasterPass pass, BOOL begin)
{
	if (begin)
		return;
	if (pass == REMASTER_PASS_WORLD)
	{
		m_dnArmed = false;	// a WORLD without an OPAQUE pass: nothing drawn
		return;
	}
	if (pass != REMASTER_PASS_OPAQUE)
		return;
	m_dnArmed = false;
	MsaaRunClose();
	if (!m_targetRTV || m_lost || !m_context || m_nativeDrawActive)
	{
		++m_dnSkipped;
		LogOnce("daynight.skipped", "day / night: no target at OPAQUE's end (present %llu); not drawn (counted)", m_presents);
		return;
	}
	const RemasterDayNightFrame& f = m_dnFrame;
	DayNightConstants c = {};
	for (int k = 0; k < 3; ++k)
	{
		c.multiply[k] = f.multiply[k];
		c.add[k] = f.add[k];
	}
	c.multiply[3] = 1.0f;
	m_context->UpdateSubresource(m_dnConstants, 0, nullptr, &c, 0, 0);
	const UINT width = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, height = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = m_viewport.X * sx, vy = m_viewport.Y * sy, vw = (m_viewport.Width ? m_viewport.Width : width) * sx, vh = (m_viewport.Height ? m_viewport.Height : height) * sy;
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);
	const D3D11_VIEWPORT vp = { (float)vx, (float)vy, (float)vw, (float)vh, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_dnVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_dnPS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_dnConstants);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(m_dnBlend, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_dnApplies;
	NotePassEvent("daynight");
	if (m_dnApplies == 1)
		Log("D3D8on11: day / night: first frame at present %llu: %ux%u%s, multiply %.2f %.2f %.2f, add %.3f %.3f %.3f", m_presents, width, height,
			m_targetScaled ? " (the scaled world)" : "", (double)f.multiply[0], (double)f.multiply[1], (double)f.multiply[2], (double)f.add[0], (double)f.add[1],
			(double)f.add[2]);
}

bool NativeDevice8::DayNightEnsureObjects()
{
	if (m_dnFailed)
		return false;
	if (m_dnVS)
		return true;
	const char* what = "day / night shaders";
	HRESULT hr = m_device->CreateVertexShader(g_daynight_vs, sizeof(g_daynight_vs), nullptr, &m_dnVS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_daynight_ps, sizeof(g_daynight_ps), nullptr, &m_dnPS);
	if (SUCCEEDED(hr))
	{
		what = "day / night constants";
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = sizeof(DayNightConstants);
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		hr = m_device->CreateBuffer(&bd, nullptr, &m_dnConstants);
	}
	if (SUCCEEDED(hr))
	{
		what = "day / night blend";
		D3D11_BLEND_DESC bd = {};
		D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
		t.BlendEnable = TRUE;
		t.SrcBlend = D3D11_BLEND_ONE;
		t.DestBlend = D3D11_BLEND_SRC1_COLOR;
		t.BlendOp = D3D11_BLEND_OP_ADD;
		t.SrcBlendAlpha = D3D11_BLEND_ZERO;
		t.DestBlendAlpha = D3D11_BLEND_ONE;
		t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
		hr = m_device->CreateBlendState(&bd, &m_dnBlend);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: day / night: the %s could not be created (hr 0x%08lX); no day / night light until the next Reset", what, (unsigned long)hr);
		TraceNote("unsupported", "daynight.create", what);
		ReleaseDayNight();
		m_dnFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ReleaseDayNight()
{
	SafeRelease(m_dnVS);
	SafeRelease(m_dnPS);
	SafeRelease(m_dnConstants);
	SafeRelease(m_dnBlend);
	m_dnArmed = false;
	m_dnFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogDayNightSummary()
{
	if (!m_dnFrames && !m_dnRefused)
		return;
	char buf[192];
	snprintf(buf, sizeof(buf), "%llu frames (%llu refused), %llu drawn (%llu skipped)", m_dnFrames, m_dnRefused, m_dnApplies, m_dnSkipped);
	Log("D3D8on11: day / night: %s", buf);
	TraceNote("device", "daynight", buf);
}

} // namespace d3d8on11
