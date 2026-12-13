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

// D3D8on11 native renderer, dnlights track: night lights (extension version 29).
//
// The game gives a WORLD pass a frame (SetNightLightFrame: up to 192 lights in world space). At OPAQUE's end (after the sun's
// shadows, the ambient occlusion and the explosion light; before the water and everything translucent) each light on the screen is
// drawn as one instanced quad over its screen rectangle (shaders\nightlights.hlsl): the pixel's position and normal come from the
// scene's depth; a POOL multiplies what it falls on by 1 + its light, a WINDOWS box adds lit windows on the vertical walls inside it,
// a GLOW adds a small halo round a lamp's bulb. Two passes: pools (DEST_COLOR / ONE: dest x (1 + light)), then windows and glows (ONE / ONE: dest + added).
// Without a frame nothing is made or drawn: the cost is one test of m_nlArmed.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "nightlights_vs.h"
#include "nightlights_ps.h"
#include "nightlights_pool_ps.h"
#include "nightlights_pool_vs.h"

#include <math.h>
#include <stddef.h>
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

bool InRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

/// The shader's constants (shaders\nightlights.hlsl NightLightConstants: keep the two in step)
struct NightLightConstants
{
	float lin[4];	// the projection's _33, _34, _43, _44
	float depthMap[4];	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: strength
	float pixel[4];	// pixel -> view space (as fxlight.hlsl)
	float misc[4];	// x: count, y: -, z: the target's width, w: height
	float item[REMASTER_NIGHT_LIGHT_MAX][6][4];	// per light: rect (NDC x0 y0 x1 y1); pos (view xyz, radius); color (rgb, kind);
	                                            // axisX (view xyz, half x); axisY (view xyz, half y); up (view xyz, height)
	float extra[REMASTER_NIGHT_LIGHT_MAX][4];	// x: seed, y: lit share, z: the view depth of the centre, w: -
};

void Mul3(const D3DMATRIX& m, const float v[3], bool point, float out[3])
{
	out[0] = v[0] * m._11 + v[1] * m._21 + v[2] * m._31 + (point ? m._41 : 0.0f);
	out[1] = v[0] * m._12 + v[1] * m._22 + v[2] * m._32 + (point ? m._42 : 0.0f);
	out[2] = v[0] * m._13 + v[1] * m._23 + v[2] * m._33 + (point ? m._43 : 0.0f);
}

} // namespace

BOOL NativeDevice8::SetNightLightFrame(const RemasterNightLightFrame* frame)
{
	m_nlArmed = false;
	if (!frame)
		return FALSE;
	const RemasterNightLightFrame& f = *frame;
	bool ok = f.size == sizeof(RemasterNightLightFrame) && f.count <= (UINT)REMASTER_NIGHT_LIGHT_MAX && InRange(f.strength, 0.0f, 4.0f);
	for (int k = 0; k < 4; ++k)
		ok = ok && f.reserved[k] == 0u;
	for (UINT i = 0; ok && i < f.count; ++i)
	{
		const RemasterNightLight& l = f.lights[i];
		ok = l.kind < (UINT)REMASTER_NIGHT_LIGHT_KIND_COUNT && InRange(l.position[0], -1e6f, 1e6f) && InRange(l.position[1], -1e6f, 1e6f)
			&& InRange(l.position[2], -1e6f, 1e6f) && InRange(l.color[0], 0.0f, 8.0f) && InRange(l.color[1], 0.0f, 8.0f) && InRange(l.color[2], 0.0f, 8.0f);
		if (ok && l.kind == (UINT)REMASTER_NIGHT_LIGHT_WINDOWS)
			ok = InRange(l.axisX[0], -2.0f, 2.0f) && InRange(l.axisX[1], -2.0f, 2.0f) && l.axisX[0] * l.axisX[0] + l.axisX[1] * l.axisX[1] > 1e-6f
				&& InRange(l.half[0], 1.0f, 2000.0f) && InRange(l.half[1], 1.0f, 2000.0f) && InRange(l.half[2], 1.0f, 2000.0f) && InRange(l.seed, 0.0f, 1000.0f)
				&& InRange(l.lit, 0.0f, 1.0f);
		else if (ok)
			ok = InRange(l.radius, 0.5f, 5000.0f);
	}
	if (!ok)
	{
		++m_nlRefused;
		LogOnce("nightlights.frame.invalid", "SetNightLightFrame: refused (size %u, count %u, strength %g, or a value out of range or NaN, or a reserved field "
			"not 0); no night lights in that pass", f.size, f.count, (double)f.strength);
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_nlRefused;
		LogOnce("nightlights.frame.pass", "SetNightLightFrame outside a World pass (present %llu); no night lights", m_presents);
		return FALSE;
	}
	if (f.count == 0 || f.strength <= 0.0f)
		return FALSE;
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !NightLightEnsureObjects())
	{
		++m_nlRefused;
		return FALSE;
	}
	// dntune: only the header and the lights given (the whole frame is 15 KB)
	memcpy(&m_nlFrame, &f, offsetof(RemasterNightLightFrame, lights) + (size_t)f.count * sizeof(RemasterNightLight));
	m_nlArmed = true;
	++m_nlFrames;
	m_nlSeen += f.count;
	return TRUE;
}

void NativeDevice8::NightLightAtMarker(RemasterPass pass, BOOL begin)
{
	if (!begin && pass == REMASTER_PASS_OPAQUE && m_nlArmed)
	{
		NightLightApply();
		m_nlArmed = false;
	}
	if (!begin && pass == REMASTER_PASS_WORLD && m_nlArmed)
	{
		++m_nlSkipped;	// OPAQUE never ended inside this WORLD pass
		m_nlArmed = false;
	}
}

bool NativeDevice8::NightLightEnsureObjects()
{
	if (m_nlFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_nlVS)
	{
		what = "night light shaders";
		hr = m_device->CreateVertexShader(g_nightlights_vs, sizeof(g_nightlights_vs), nullptr, &m_nlVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_nightlights_ps, sizeof(g_nightlights_ps), nullptr, &m_nlPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_nightlights_pool_ps, sizeof(g_nightlights_pool_ps), nullptr, &m_nlPoolPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_nightlights_pool_vs, sizeof(g_nightlights_pool_vs), nullptr, &m_nlPoolVS);
		if (SUCCEEDED(hr))
		{
			what = "night light constants";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = (UINT)((sizeof(NightLightConstants) + 15u) & ~15u);
			bd.Usage = D3D11_USAGE_DYNAMIC;	// dntune: mapped and only the lights on the screen written (was 22 KB uploaded every frame)
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_nlConstants);
		}
		if (SUCCEEDED(hr))
		{
			what = "night light blend";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = TRUE;
			t.SrcBlend = D3D11_BLEND_ONE;
			t.DestBlend = D3D11_BLEND_ONE;	// windows and glows: the pixel + added light
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ZERO;
			t.DestBlendAlpha = D3D11_BLEND_ONE;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_nlBlend);
			if (SUCCEEDED(hr))
			{
				// pools: light x pixel + pixel (the scene target is UNORM, so a dual-source factor above 1 would be clamped to 1)
				t.SrcBlend = D3D11_BLEND_DEST_COLOR;
				t.DestBlend = D3D11_BLEND_ONE;
				hr = m_device->CreateBlendState(&bd, &m_nlPoolBlend);
			}
		}
	}
	if (SUCCEEDED(hr) && !m_nlDepthSRV && m_sceneDepth)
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
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_nlDepthSRV);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: night lights: the %s could not be created (hr 0x%08lX); nothing is lit until the next Reset", what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "nightlights.create", what ? what : "objects");
		ReleaseNightLights();
		m_nlFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::NightLightApply()
{
	MsaaRunClose();
	ID3D11Texture2D* const depth = BoundSceneDepth();
	if (!m_nlDepthSRV)
		NightLightEnsureObjects();
	ID3D11ShaderResourceView* const depthSRV = m_targetScaled ? m_worldDepthSRV : m_nlDepthSRV;
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	if (!depth || !depthSRV || !m_targetRTV || m_lost || !m_context || m_nativeDrawActive || !m_nlVS || proj._34 == 0.0f || proj._11 == 0.0f || proj._22 == 0.0f)
	{
		++m_nlSkipped;
		LogOnce("nightlights.skipped", "night lights: Opaque ended without the scene's depth buffer, with another target or without a perspective camera (present %llu); "
			"not drawn (counted)", m_presents);
		return;
	}
	const D3DMATRIX& view = Transform(D3DTS_VIEW);
	const float flip = proj._34 < 0.0f ? -1.0f : 1.0f;
	static NightLightConstants c;	// 22 KB: kept off the stack
	memset(&c, 0, offsetof(NightLightConstants, item));	// dntune: the header only; each light's rows are all written below
	c.lin[0] = proj._33;
	c.lin[1] = proj._34;
	c.lin[2] = proj._43;
	c.lin[3] = proj._44;
	const float minZ = m_viewport.MinZ, maxZ = m_viewport.MaxZ;
	c.depthMap[0] = minZ;
	c.depthMap[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.depthMap[2] = (float)m_sampleCount;
	c.depthMap[3] = m_nlFrame.strength;
	const UINT width = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, height = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = m_viewport.X * sx, vy = m_viewport.Y * sy, vw = (m_viewport.Width ? m_viewport.Width : width) * sx, vh = (m_viewport.Height ? m_viewport.Height : height) * sy;
	c.pixel[0] = (float)(2.0 / (vw * proj._11));
	c.pixel[1] = (float)((-2.0 * vx / vw - 1.0 - flip * proj._31) / proj._11);
	c.pixel[2] = (float)(-2.0 / (vh * proj._22));
	c.pixel[3] = (float)((2.0 * vy / vh + 1.0 - flip * proj._32) / proj._22);
	c.misc[2] = (float)width;
	c.misc[3] = (float)height;
	// The near plane in view depth (the shaders' space: positive depth): what reaches in front of it gets the whole screen
	const float nearZ = 1.0f;
	UINT n = 0, others = 0;
	const RemasterNightLightFrame& f = m_nlFrame;
	// merge24 fix: windows and glows first (lights 0 .. others - 1), then the pools, so the windows pass draws instances 0 .. others - 1
	// only, with no start offset (dntune drew the second pass from a vertex offset and the windows and glows never showed)
	for (UINT pass = 0; pass < 2; ++pass)
	for (UINT i = 0; i < f.count; ++i)
	{
		const RemasterNightLight& l = f.lights[i];
		if ((l.kind == (UINT)REMASTER_NIGHT_LIGHT_POOL) != (pass == 1))
			continue;
		float centre[3], ax[3] = { 0.0f, 0.0f, 0.0f }, ay[3] = { 0.0f, 0.0f, 0.0f }, up[3] = { 0.0f, 0.0f, 0.0f };
		float reach = l.radius;
		float mid[3] = { l.position[0], l.position[1], l.position[2] };
		if (l.kind == (UINT)REMASTER_NIGHT_LIGHT_WINDOWS)
		{
			const float len = sqrtf(l.axisX[0] * l.axisX[0] + l.axisX[1] * l.axisX[1]);
			const float wx[3] = { l.axisX[0] / len, l.axisX[1] / len, 0.0f }, wy[3] = { -wx[1], wx[0], 0.0f }, wz[3] = { 0.0f, 0.0f, 1.0f };
			Mul3(view, wx, false, ax);
			Mul3(view, wy, false, ay);
			Mul3(view, wz, false, up);
			ax[2] *= flip;
			ay[2] *= flip;
			up[2] *= flip;
			mid[2] += l.half[2] * 0.5f;
			reach = sqrtf(l.half[0] * l.half[0] + l.half[1] * l.half[1] + 0.25f * l.half[2] * l.half[2]) * 1.1f + 2.0f;
		}
		else if (l.kind == (UINT)REMASTER_NIGHT_LIGHT_GLOW)
			reach = l.radius * 2.5f;
		float p[3];
		Mul3(view, mid, true, p);
		p[2] *= flip;
		if (p[2] + reach < nearZ)
			continue;	// behind the camera
		// The screen rectangle (NDC) of the bounding sphere: conservative, from its nearest depth
		float x0 = -1.0f, y0 = -1.0f, x1 = 1.0f, y1 = 1.0f;
		const float zn = p[2] - reach;
		if (zn > nearZ)
		{
			// view x right, y up (the shaders' space); NDC = proj._11 * x / z, proj._22 * y / z (the camera's offset terms are small)
			const float sx0 = (p[0] - reach) / (p[0] - reach < 0.0f ? zn : p[2] + reach), sx1 = (p[0] + reach) / (p[0] + reach > 0.0f ? zn : p[2] + reach);
			const float sy0 = (p[1] - reach) / (p[1] - reach < 0.0f ? zn : p[2] + reach), sy1 = (p[1] + reach) / (p[1] + reach > 0.0f ? zn : p[2] + reach);
			const float ox = flip * proj._31, oy = flip * proj._32;
			x0 = sx0 * proj._11 + ox;
			x1 = sx1 * proj._11 + ox;
			y0 = sy0 * proj._22 + oy;
			y1 = sy1 * proj._22 + oy;
			if (x1 < -1.0f || x0 > 1.0f || y1 < -1.0f || y0 > 1.0f)
				continue;	// off the screen
			x0 = x0 < -1.0f ? -1.0f : x0;
			y0 = y0 < -1.0f ? -1.0f : y0;
			x1 = x1 > 1.0f ? 1.0f : x1;
			y1 = y1 > 1.0f ? 1.0f : y1;
		}
		float (&it)[6][4] = c.item[n];
		it[0][0] = x0;
		it[0][1] = y0;
		it[0][2] = x1;
		it[0][3] = y1;
		float lp[3];
		Mul3(view, l.position, true, lp);
		lp[2] *= flip;
		it[1][0] = lp[0];
		it[1][1] = lp[1];
		it[1][2] = lp[2];
		it[1][3] = l.radius;
		it[2][0] = l.color[0];
		it[2][1] = l.color[1];
		it[2][2] = l.color[2];
		it[2][3] = (float)l.kind;
		it[3][0] = ax[0];
		it[3][1] = ax[1];
		it[3][2] = ax[2];
		it[3][3] = l.half[0];
		it[4][0] = ay[0];
		it[4][1] = ay[1];
		it[4][2] = ay[2];
		it[4][3] = l.half[1];
		it[5][0] = up[0];
		it[5][1] = up[1];
		it[5][2] = up[2];
		it[5][3] = l.half[2];
		c.extra[n][0] = l.seed;
		c.extra[n][1] = l.lit;
		c.extra[n][2] = p[2];
		c.extra[n][3] = 0.0f;
		++n;
		others += pass == 0 ? 1u : 0u;
	}
	if (n == 0)
		return;
	c.misc[0] = (float)n;
	c.misc[1] = (float)others;	// merge24: the first pool (vs_pool)
	{
		// dntune: map (discard) and write the header, the n lights' rows and their extras only
		D3D11_MAPPED_SUBRESOURCE map = {};
		if (FAILED(m_context->Map(m_nlConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &map)) || !map.pData)
		{
			++m_nlSkipped;
			return;
		}
		unsigned char* const dst = (unsigned char*)map.pData;
		memcpy(dst, &c, offsetof(NightLightConstants, item));
		memcpy(dst + offsetof(NightLightConstants, item), c.item, (size_t)n * sizeof(c.item[0]));
		memcpy(dst + offsetof(NightLightConstants, extra), c.extra, (size_t)n * sizeof(c.extra[0]));
		m_context->Unmap(m_nlConstants, 0);
	}
	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* nulls[2] = {};
	m_context->PSSetShaderResources(0, 2, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read
	const D3D11_VIEWPORT vp = { (float)vx, (float)vy, (float)vw, (float)vh, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_nlVS, nullptr, 0);	// 6 vertices per instance, SV_InstanceID = the light
	m_context->VSSetConstantBuffers(0, 1, &m_nlConstants);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_nlPS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_nlConstants);
	m_context->PSSetShaderResources(ms ? 0 : 1, 1, &depthSRV);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetDepthStencilState(nullptr, 0);
	// pass 1: the pools only (vs_pool: lights others .. n - 1); pass 2: windows and glows on top (vs_main: lights 0 .. others - 1)
	if (n > others)
	{
		m_context->VSSetShader(m_nlPoolVS, nullptr, 0);
		m_context->PSSetShader(m_nlPoolPS, nullptr, 0);
		m_context->OMSetBlendState(m_nlPoolBlend, nullptr, 0xFFFFFFFF);
		m_context->DrawInstanced(6, n - others, 0, 0);
	}
	if (others > 0)
	{
		m_context->VSSetShader(m_nlVS, nullptr, 0);
		m_context->PSSetShader(m_nlPS, nullptr, 0);
		m_context->OMSetBlendState(m_nlBlend, nullptr, 0xFFFFFFFF);
		m_context->DrawInstanced(6, others, 0, 0);
	}
	m_context->PSSetShaderResources(0, 2, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_nlApplies;
	m_nlDrawn += n;
	NotePassEvent("night-lights");
	if (m_nlApplies == 1)
		Log("D3D8on11: night lights: first frame at present %llu: %ux%u, %u sample(s)%s, %u of %u light(s) on the screen, strength %g", m_presents, width, height,
			m_sampleCount, m_targetScaled ? " (the scaled world)" : "", n, f.count, (double)f.strength);
}

void NativeDevice8::ReleaseNightLights()
{
	SafeRelease(m_nlVS);
	SafeRelease(m_nlPS);
	SafeRelease(m_nlPoolPS);
	SafeRelease(m_nlPoolVS);
	SafeRelease(m_nlConstants);
	SafeRelease(m_nlBlend);
	SafeRelease(m_nlPoolBlend);
	SafeRelease(m_nlDepthSRV);
	m_nlArmed = false;
	m_nlFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogNightLightSummary()
{
	if (!m_nlFrames && !m_nlRefused)
		return;
	char buf[256];
	snprintf(buf, sizeof(buf), "%llu frames (%llu refused), %llu drawn (%llu skipped), %llu lights given, %llu on the screen", m_nlFrames, m_nlRefused, m_nlApplies,
		m_nlSkipped, m_nlSeen, m_nlDrawn);
	Log("D3D8on11: night lights: %s", buf);
	TraceNote("device", "nightlights", buf);
}

} // namespace d3d8on11
