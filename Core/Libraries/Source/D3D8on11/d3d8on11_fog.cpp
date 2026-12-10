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


// D3D8on11 native renderer, fog track: a natural distance haze and a low height haze over the world.
//
// The game gives each WORLD pass a frame (SetFogFrame: the haze colour from the map's own light, the camera's look-at point and
// the haze's shape). At WorldSceneDone (the view's 3D scene complete; tone mapping, bloom, the post chain and the icon UI come after),
// one full-screen pass reads the scene's depth and blends the picture towards the haze colour (shaders\fog.hlsl). It is one term
// for everything that was drawn: terrain, water, units, buildings, trees, translucent meshes, particles (which take the depth of
// what is behind them) and the sky / the void beyond the map. The play area round the look-at point stays clear and the haze
// never reaches 1. Without a frame (the default) nothing is made and MarkPass's whole cost is one test of m_fogArmed.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "fog_vs.h"
#include "fog_ps.h"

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

bool FogInRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

void FogTransformRow(const D3DMATRIX& m, const float v[3], bool point, float out[3])
{
	const float w = point ? 1.0f : 0.0f;
	out[0] = v[0] * m._11 + v[1] * m._21 + v[2] * m._31 + w * m._41;
	out[1] = v[0] * m._12 + v[1] * m._22 + v[2] * m._32 + w * m._42;
	out[2] = v[0] * m._13 + v[1] * m._23 + v[2] * m._33 + w * m._43;
}

struct FogConstants
{
	float lin[4];
	float depthMap[4];
	float pixel[4];
	float color[4];
	float look[4];
	float up[4];
	float range[4];
};

} // namespace

BOOL NativeDevice8::SetFogFrame(const RemasterFogFrame* frame)
{
	m_fogArmed = false;
	if (!frame)
		return FALSE;
	const RemasterFogFrame& f = *frame;
	bool ok = f.size == sizeof(RemasterFogFrame) && FogInRange(f.clearScale, 0.5f, 8.0f) && FogInRange(f.fullScale, f.clearScale, 16.0f)
		&& f.fullScale > f.clearScale && FogInRange(f.distanceMax, 0.0f, 0.9f) && FogInRange(f.heightMax, 0.0f, 0.9f)
		&& FogInRange(f.heightRange, 1.0f, 5000.0f) && FogInRange(f.skyAmount, 0.0f, 0.95f);
	for (int k = 0; ok && k < 3; ++k)
		ok = FogInRange(f.color[k], 0.0f, 2.0f) && FogInRange(f.lookAt[k], -1e7f, 1e7f);
	for (UINT r : f.reserved)
		ok = ok && r == 0;
	if (!ok)
	{
		++m_fogRefused;
		LogOnce("fog.frame.invalid", "SetFogFrame: refused (size %u, or a value out of range or NaN, or a reserved field not 0); no haze in that pass", f.size);
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_fogRefused;
		LogOnce("fog.frame.pass", "SetFogFrame outside a World pass (present %llu); no haze", m_presents);
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !FogEnsureObjects())
	{
		++m_fogRefused;
		return FALSE;
	}
	m_fogFrame = f;
	m_fogArmed = true;
	++m_fogFrames;
	return TRUE;
}

void NativeDevice8::FogAtMarker(RemasterPass pass, BOOL begin)
{
	if (begin || pass != REMASTER_PASS_WORLD)
		return;
	++m_fogSkipped;	// the view's scene never reported complete (WorldSceneDone): drawing now would haze the UI drawn since
	LogOnce("fog.nodone", "fog: World ended without WorldSceneDone (present %llu); not drawn (counted)", m_presents);
	m_fogArmed = false;
}

bool NativeDevice8::FogEnsureObjects()
{
	if (m_fogFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_fogVS)
	{
		what = "fog shaders";
		hr = m_device->CreateVertexShader(g_fog_vs, sizeof(g_fog_vs), nullptr, &m_fogVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_fog_ps, sizeof(g_fog_ps), nullptr, &m_fogPS);
		if (SUCCEEDED(hr))
		{
			what = "fog constants";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(FogConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_fogConstants);
		}
		if (SUCCEEDED(hr))
		{
			what = "fog blend";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = TRUE;
			t.SrcBlend = D3D11_BLEND_SRC_ALPHA;
			t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ZERO;
			t.DestBlendAlpha = D3D11_BLEND_ONE;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_fogBlend);
		}
	}
	if (SUCCEEDED(hr) && !m_fogSRV && m_sceneDepth)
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
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_fogSRV);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: fog: the %s could not be created (hr 0x%08lX); no haze until the next Reset", what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "fog.create", what ? what : "objects");
		ReleaseFog();
		m_fogFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::FogApply()
{
	MsaaRunClose();
	ID3D11Texture2D* const depth = BoundSceneDepth();
	ID3D11ShaderResourceView* const depthSRV = m_targetScaled ? m_worldDepthSRV : m_fogSRV;
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	if (!depth || !depthSRV || !m_targetRTV || m_lost || !m_context || m_nativeDrawActive || proj._34 == 0.0f || proj._11 == 0.0f || proj._22 == 0.0f)
	{
		++m_fogSkipped;
		LogOnce("fog.skipped", "fog: World ended without the scene's depth buffer, with another target or without a perspective camera (present %llu); "
			"not drawn (counted)", m_presents);
		return;
	}
	const D3DMATRIX& view = Transform(D3DTS_VIEW);
	const float flip = proj._34 < 0.0f ? -1.0f : 1.0f;
	const RemasterFogFrame& f = m_fogFrame;
	FogConstants c = {};
	c.lin[0] = proj._33;
	c.lin[1] = proj._34;
	c.lin[2] = proj._43;
	c.lin[3] = proj._44;
	const float minZ = m_viewport.MinZ, maxZ = m_viewport.MaxZ;
	c.depthMap[0] = minZ;
	c.depthMap[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.depthMap[2] = (float)m_sampleCount;
	c.depthMap[3] = f.skyAmount;
	const UINT width = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, height = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = m_viewport.X * sx, vy = m_viewport.Y * sy, vw = (m_viewport.Width ? m_viewport.Width : width) * sx, vh = (m_viewport.Height ? m_viewport.Height : height) * sy;
	c.pixel[0] = (float)(2.0 / (vw * proj._11));
	c.pixel[1] = (float)((-2.0 * vx / vw - 1.0 - flip * proj._31) / proj._11);
	c.pixel[2] = (float)(-2.0 / (vh * proj._22));
	c.pixel[3] = (float)((2.0 * vy / vh + 1.0 - flip * proj._32) / proj._22);
	c.color[0] = f.color[0];
	c.color[1] = f.color[1];
	c.color[2] = f.color[2];
	c.color[3] = f.distanceMax;
	float look[3], up[3];
	const float worldUp[3] = { 0.0f, 0.0f, 1.0f };
	FogTransformRow(view, f.lookAt, true, look);
	FogTransformRow(view, worldUp, false, up);
	look[2] *= flip;
	up[2] *= flip;
	const float lookDist = sqrtf(look[0] * look[0] + look[1] * look[1] + look[2] * look[2]);
	const float base = lookDist > 1.0f ? lookDist : 1.0f;
	c.look[0] = look[0];
	c.look[1] = look[1];
	c.look[2] = look[2];
	c.look[3] = f.heightMax;
	c.up[0] = up[0];
	c.up[1] = up[1];
	c.up[2] = up[2];
	c.up[3] = 1.0f / f.heightRange;
	c.range[0] = base * f.clearScale;
	c.range[1] = 1.0f / (base * (f.fullScale - f.clearScale));
	c.range[2] = base * f.clearScale;
	m_context->UpdateSubresource(m_fogConstants, 0, nullptr, &c, 0, 0);
	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* nulls[2] = {};
	m_context->PSSetShaderResources(0, 2, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read
	const D3D11_VIEWPORT vp = { (float)vx, (float)vy, (float)vw, (float)vh, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_fogVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_fogPS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_fogConstants);
	m_context->PSSetShaderResources(ms ? 0 : 1, 1, &depthSRV);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(m_fogBlend, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 2, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_fogApplies;
	NotePassEvent("fog");
	if (m_fogApplies == 1)
		Log("D3D8on11: fog: first frame at present %llu: %ux%u, %u sample(s)%s, colour %.2f %.2f %.2f, look-at distance %.0f, clear %.2f full %.2f, "
			"distance %.2f, low %.2f over %.0f, sky %.2f", m_presents, width, height, m_sampleCount, m_targetScaled ? " (the scaled world)" : "",
			(double)f.color[0], (double)f.color[1], (double)f.color[2], (double)lookDist, (double)f.clearScale, (double)f.fullScale, (double)f.distanceMax,
			(double)f.heightMax, (double)f.heightRange, (double)f.skyAmount);
}

void NativeDevice8::ReleaseFog()
{
	SafeRelease(m_fogVS);
	SafeRelease(m_fogPS);
	SafeRelease(m_fogConstants);
	SafeRelease(m_fogBlend);
	SafeRelease(m_fogSRV);
	m_fogArmed = false;
	m_fogFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogFogSummary()
{
	if (!m_fogFrames && !m_fogRefused)
		return;
	char buf[256];
	snprintf(buf, sizeof(buf), "%llu frames (%llu refused), %llu drawn (%llu skipped)", m_fogFrames, m_fogRefused, m_fogApplies, m_fogSkipped);
	Log("D3D8on11: fog: %s", buf);
	TraceNote("device", "fog", buf);
}

} // namespace d3d8on11
