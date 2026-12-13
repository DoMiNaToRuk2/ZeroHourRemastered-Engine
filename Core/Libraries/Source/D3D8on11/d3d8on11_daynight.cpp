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

#include <math.h>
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
	ok = ok && DnInRange(f.balance, 0.0f, 1.0f);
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
	DayNightMeasure();
	DayNightConstants c = {};
	DayNightBalanced(c.multiply);
	for (int k = 0; k < 3; ++k)
		c.add[k] = f.add[k];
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
		Log("D3D8on11: day / night: first frame at present %llu: %ux%u%s, multiply %.2f %.2f %.2f, add %.3f %.3f %.3f, balance %.2f", m_presents, width, height,
			m_targetScaled ? " (the scaled world)" : "", (double)f.multiply[0], (double)f.multiply[1], (double)f.multiply[2], (double)f.add[0], (double)f.add[1],
			(double)f.add[2], (double)f.balance);
}

// dntune: the scene's average colour. Every 48th apply 16 boxes of 8 x 8 (a 4 x 4 grid over the middle of the view) are copied
// into a small read-back texture (2 in turn); a later apply maps it without waiting (DO_NOT_WAIT: not ready = try next time).
// An MSAA target is resolved whole into a texture of its own first (a box of an MSAA texture cannot be copied; D3D11 copies MSAA
// subresources whole only). 8-bit and 16-bit float targets (anything else: no balance, logged once). The cost: 16 tiny copies (and
// with MSAA one resolve) every 48th frame.
namespace
{
float DnHalf(unsigned short h)
{
	const unsigned e = (h >> 10) & 31u, m = h & 1023u;
	float v = e == 0 ? ldexpf((float)m, -24) : (e == 31 ? 65504.0f : ldexpf((float)(m | 1024u), (int)e - 25));
	return (h & 0x8000u) ? -v : v;
}
}

void NativeDevice8::DayNightMeasure()
{
	for (int i = 0; i < 2; ++i)
	{
		if (!m_dnMeasurePending[i] || !m_dnMeasure[i])
			continue;
		D3D11_MAPPED_SUBRESOURCE map = {};
		if (m_context->Map(m_dnMeasure[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map) != S_OK)
			continue;
		m_dnMeasurePending[i] = false;
		const DXGI_FORMAT mf = m_dnMeasureFormat;
		const bool half = mf == DXGI_FORMAT_R16G16B16A16_FLOAT;
		const bool bgr = mf == DXGI_FORMAT_B8G8R8A8_UNORM || mf == DXGI_FORMAT_B8G8R8X8_UNORM || mf == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
		double sum[3] = { 0.0, 0.0, 0.0 };
		for (UINT y = 0; y < 32; ++y)
		{
			const unsigned char* row = (const unsigned char*)map.pData + (size_t)y * map.RowPitch;
			for (UINT x = 0; x < 32; ++x)
			{
				float c[3];
				if (half)
				{
					const unsigned short* px = (const unsigned short*)(row + x * 8u);
					for (int k = 0; k < 3; ++k)
					{
						const float v = DnHalf(px[k]);
						c[k] = v > 0.0f ? (v < 4.0f ? v : 4.0f) : 0.0f;	// NaN / negative 0, a very bright spot held to 4
					}
				}
				else
				{
					const unsigned char* px = row + x * 4u;
					c[0] = (bgr ? px[2] : px[0]) / 255.0f;
					c[1] = px[1] / 255.0f;
					c[2] = (bgr ? px[0] : px[2]) / 255.0f;
				}
				for (int k = 0; k < 3; ++k)
					sum[k] += c[k];
			}
		}
		m_context->Unmap(m_dnMeasure[i], 0);
		if ((sum[0] * 0.30 + sum[1] * 0.59 + sum[2] * 0.11) / 1024.0 < 0.03)
			continue;	// a black (fading in, loading) or nearly black view says nothing about the map's colour
		for (int k = 0; k < 3; ++k)
		{
			const float v = (float)(sum[k] / 1024.0);
			m_dnAverage[k] = m_dnMeasured == 0 ? v : m_dnAverage[k] + (v - m_dnAverage[k]) * 0.25f;	// slow: a passing explosion does not swing it
		}
		if (++m_dnMeasured == 1 || m_dnMeasured % 64u == 0u)
			Log("D3D8on11: day / night: colour measure %llu: average %.3f %.3f %.3f", m_dnMeasured, (double)m_dnAverage[0], (double)m_dnAverage[1], (double)m_dnAverage[2]);
	}
	if (m_dnApplies % 48u != 0u || m_dnMeasureFailed)
		return;
	ID3D11Resource* res = nullptr;
	m_targetRTV->GetResource(&res);
	ID3D11Texture2D* src = nullptr;
	if (res)
	{
		res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src);
		res->Release();
	}
	if (!src)
		return;
	D3D11_TEXTURE2D_DESC sd = {};
	src->GetDesc(&sd);
	D3D11_RENDER_TARGET_VIEW_DESC rd = {};
	m_targetRTV->GetDesc(&rd);
	const DXGI_FORMAT format = rd.Format;	// typed (the world target may be typeless)
	const bool known = format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8X8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM
		|| format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || format == DXGI_FORMAT_R16G16B16A16_FLOAT;
	const bool ms = sd.SampleDesc.Count > 1;
	const bool viewOk = rd.ViewDimension == (ms ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D) && (ms || rd.Texture2D.MipSlice == 0);
	if (!known || !viewOk || sd.MipLevels > 1 || sd.ArraySize > 1 || sd.Width < 64 || sd.Height < 64)
	{
		LogOnce("daynight.measure", "day / night: the scene's colour cannot be measured on this target (samples %u, format %u, view %u); no colour balance",
			sd.SampleDesc.Count, (unsigned)format, (unsigned)rd.ViewDimension);
		src->Release();
		m_dnMeasureFailed = true;
		return;
	}
	if (m_dnMeasureFormat != format || m_dnMeasureSamples != sd.SampleDesc.Count)
	{
		for (int i = 0; i < 2; ++i)
		{
			SafeRelease(m_dnMeasure[i]);
			m_dnMeasurePending[i] = false;
		}
		SafeRelease(m_dnMeasureResolved);
	}
	const int k = m_dnMeasureNext;
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = 32;
	td.Height = 32;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = sd.Format;
	td.SampleDesc.Count = 1;
	HRESULT hr = S_OK;
	if (!m_dnMeasure[k])
	{
		td.Usage = D3D11_USAGE_STAGING;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_dnMeasure[k]);
		td.Usage = D3D11_USAGE_DEFAULT;
		td.CPUAccessFlags = 0;
	}
	if (m_dnMeasureResolved)
	{
		D3D11_TEXTURE2D_DESC cd = {};
		m_dnMeasureResolved->GetDesc(&cd);
		if (cd.Width != sd.Width || cd.Height != sd.Height)
			SafeRelease(m_dnMeasureResolved);
	}
	if (SUCCEEDED(hr) && ms && !m_dnMeasureResolved)
	{
		td.Width = sd.Width;
		td.Height = sd.Height;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_dnMeasureResolved);
	}
	if (FAILED(hr))
	{
		src->Release();
		LogOnce("daynight.measure.staging", "day / night: the colour read-back textures could not be made (hr 0x%08lX); no colour balance", (unsigned long)hr);
		m_dnMeasureFailed = true;
		return;
	}
	m_dnMeasureFormat = format;
	m_dnMeasureSamples = sd.SampleDesc.Count;
	// the view's rectangle in the target's pixels; the boxes sit at 15 %, 38 %, 62 %, 85 % across and down
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = m_viewport.X * sx, vy = m_viewport.Y * sy;
	const double vw = (m_viewport.Width ? m_viewport.Width : sd.Width) * sx, vh = (m_viewport.Height ? m_viewport.Height : sd.Height) * sy;
	static const double at[4] = { 0.15, 0.38, 0.62, 0.85 };
	ID3D11Texture2D* const from = ms ? m_dnMeasureResolved : src;
	if (ms)
		m_context->ResolveSubresource(m_dnMeasureResolved, 0, src, 0, format);
	for (int by = 0; by < 4; ++by)
		for (int bx = 0; bx < 4; ++bx)
		{
			int x = (int)(vx + vw * at[bx]) - 4, y = (int)(vy + vh * at[by]) - 4;
			x = x < 0 ? 0 : (x > (int)sd.Width - 8 ? (int)sd.Width - 8 : x);
			y = y < 0 ? 0 : (y > (int)sd.Height - 8 ? (int)sd.Height - 8 : y);
			const D3D11_BOX box = { (UINT)x, (UINT)y, 0, (UINT)x + 8u, (UINT)y + 8u, 1 };
			m_context->CopySubresourceRegion(m_dnMeasure[k], 0, (UINT)bx * 8u, (UINT)by * 8u, 0, from, 0, &box);
		}
	src->Release();
	m_dnMeasurePending[k] = true;
	m_dnMeasureNext = 1 - k;
}

// dntune: the multiply with the colour balance: on a warm scene (red well above blue: sand, desert) each channel is scaled
// towards the average's grey (luminance / channel) by balance x warmth, so moonlight reads blue-grey instead of brown and a low
// sun is not an extra strong orange. A neutral, green or snowy scene (red / blue below 1.15, or red not above green) is not touched.
void NativeDevice8::DayNightBalanced(float m[3]) const
{
	const RemasterDayNightFrame& f = m_dnFrame;
	for (int k = 0; k < 3; ++k)
		m[k] = f.multiply[k];
	const float* a = m_dnAverage;
	if (f.balance <= 0.0f || m_dnMeasured == 0 || a[0] < 0.02f || a[1] < 0.02f || a[2] < 0.02f)
		return;
	float warmth = (a[0] / a[2] - 1.15f) / 0.45f;
	warmth = warmth > 0.0f ? (warmth < 1.0f ? warmth : 1.0f) : 0.0f;
	// sand, not grass: red must also be above green (a green map's grass is warm against blue too: r/g 0.95 on Alpine Assault,
	// 1.17 on Golden Oasis)
	float sandy = (a[0] / a[1] - 1.0f) / 0.12f;
	sandy = sandy > 0.0f ? (sandy < 1.0f ? sandy : 1.0f) : 0.0f;
	warmth *= sandy;
	const float e = f.balance * warmth;
	if (e <= 0.0f)
		return;
	const float lum = 0.30f * a[0] + 0.59f * a[1] + 0.11f * a[2];
	for (int k = 0; k < 3; ++k)
	{
		float w = lum / a[k];
		w = w < 0.7f ? 0.7f : (w > 1.6f ? 1.6f : w);
		const float v = m[k] * powf(w, e);
		m[k] = v < 2.0f ? v : 2.0f;
	}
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
	for (int i = 0; i < 2; ++i)
	{
		SafeRelease(m_dnMeasure[i]);
		m_dnMeasurePending[i] = false;
	}
	SafeRelease(m_dnMeasureResolved);
	m_dnMeasureFormat = DXGI_FORMAT_UNKNOWN;
	m_dnMeasureSamples = 0;
	m_dnMeasureFailed = false;
	m_dnArmed = false;
	m_dnFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogDayNightSummary()
{
	if (!m_dnFrames && !m_dnRefused)
		return;
	char buf[256];
	snprintf(buf, sizeof(buf), "%llu frames (%llu refused), %llu drawn (%llu skipped), %llu colour measures (average %.3f %.3f %.3f)", m_dnFrames, m_dnRefused,
		m_dnApplies, m_dnSkipped, m_dnMeasured, (double)m_dnAverage[0], (double)m_dnAverage[1], (double)m_dnAverage[2]);
	Log("D3D8on11: day / night: %s", buf);
	TraceNote("device", "daynight", buf);
}

} // namespace d3d8on11
