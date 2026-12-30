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


// D3D8on11 native renderer, cloudcore track: volumetric clouds (a nuke's mushroom, toxin and anthrax fog, gas puffs).
//
// The game gives each WORLD pass a frame (SetCloudFrame: up to 128 clouds in world space, the sun, sky and ground light, a clock,
// a quality). At WorldSceneDone (the view's 3D scene complete; the heat haze, the distance haze, tone mapping, bloom, the post
// chain and the icon UI come after) every cloud on the screen is drawn over its screen rectangle, back to front, in one draw
// (shaders\clouds.hlsl: a ray march through our own 3D noise, ZHR_CloudNoise, lit by the sun with self-shadowing). The CPU half
// is d3d8on11_cloudsetup.h (shared with the offline picture harness). Without a frame nothing is made or drawn: the cost is one
// test of m_cloudArmed.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"
#include "d3d8on11_cloudsetup.h"

#include "clouds_vs.h"
#include "clouds_ps.h"
#include "clouds_fog_ps.h"
#include "clouds_blast_ps.h"
#include "clouds_fuelair_ps.h"
#include "clouds_napalm_ps.h"
#include "clouds_alpha_ps.h"
#include "clouds_lowdepth_ps.h"
#include "clouds_upsample_ps.h"
#include "clouds_fogrect_vs.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>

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

} // namespace

BOOL NativeDevice8::SetCloudFrame(const RemasterCloudFrame* frame)
{
	m_cloudArmed = false;
	if (!frame)
		return FALSE;
	const RemasterCloudFrame& f = *frame;
	if (!ZhrClouds::checkFrame(f))
	{
		++m_cloudRefused;
		LogOnce("clouds.frame.invalid", "SetCloudFrame: refused (size %u, count %u, quality %u, or a value out of range or NaN, or a reserved field not 0); "
			"no clouds in that pass", f.size, f.count, f.quality);
		return FALSE;
	}
	if ((f.flags & REMASTER_CLOUD_FRAME_PREPARE) && f.count == 0)
		return (!m_lost && m_drawReady && m_context && CloudEnsureObjects()) ? TRUE : FALSE;
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_cloudRefused;
		LogOnce("clouds.frame.pass", "SetCloudFrame outside a World pass (present %llu); no clouds", m_presents);
		return FALSE;
	}
	if (f.count == 0)
		return FALSE;
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !CloudEnsureObjects())
	{
		++m_cloudRefused;
		return FALSE;
	}
	m_cloudFrame = f;
	m_cloudArmed = true;
	++m_cloudFrames;
	return TRUE;
}

void NativeDevice8::CloudAtMarker(RemasterPass pass, BOOL begin)
{
	if (begin || pass != REMASTER_PASS_WORLD)
		return;
	++m_cloudSkipped;	// the view's scene never reported complete (WorldSceneDone): drawing now would cover the UI drawn since
	m_cloudArmed = false;
}

bool NativeDevice8::CloudEnsureObjects()
{
	if (m_cloudFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_cloudVS)
	{
		what = "cloud shaders";
		hr = m_device->CreateVertexShader(g_clouds_vs, sizeof(g_clouds_vs), nullptr, &m_cloudVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_ps, sizeof(g_clouds_ps), nullptr, &m_cloudPS);
		// gas2: the fog's small picture passes
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_fog_ps, sizeof(g_clouds_fog_ps), nullptr, &m_cloudFogPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_blast_ps, sizeof(g_clouds_blast_ps), nullptr, &m_cloudBlastPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_fuelair_ps, sizeof(g_clouds_fuelair_ps), nullptr, &m_cloudFuelAirPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_napalm_ps, sizeof(g_clouds_napalm_ps), nullptr, &m_cloudNapalmPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_alpha_ps, sizeof(g_clouds_alpha_ps), nullptr, &m_cloudAlphaPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_lowdepth_ps, sizeof(g_clouds_lowdepth_ps), nullptr, &m_cloudLowDepthPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_clouds_upsample_ps, sizeof(g_clouds_upsample_ps), nullptr, &m_cloudUpPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_clouds_fogrect_vs, sizeof(g_clouds_fogrect_vs), nullptr, &m_cloudFullVS);
		if (SUCCEEDED(hr))
		{
			what = "cloud constants";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(ZhrClouds::Constants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_cloudConstants);
			bd.ByteWidth = 16;
			if (SUCCEEDED(hr))
				hr = m_device->CreateBuffer(&bd, nullptr, &m_cloudRun);
		}
		if (SUCCEEDED(hr))
		{
			what = "cloud blend state";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = TRUE;
			t.SrcBlend = D3D11_BLEND_ONE;
			t.DestBlend = D3D11_BLEND_SRC1_COLOR;	// (1 - coverage) x the ground shadow
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ZERO;
			t.DestBlendAlpha = D3D11_BLEND_ONE;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_cloudBlend);
		}
		if (SUCCEEDED(hr))
		{
			// gas2: back to front in the small picture: colour = cloud + what was there x what stays, alpha = what of the scene stays
			what = "cloud blend state (small picture)";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = TRUE;
			t.SrcBlend = D3D11_BLEND_ONE;
			t.DestBlend = D3D11_BLEND_SRC1_COLOR;
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ZERO;
			t.DestBlendAlpha = D3D11_BLEND_SRC1_ALPHA;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			hr = m_device->CreateBlendState(&bd, &m_cloudLowBlend);
		}
		if (SUCCEEDED(hr))
		{
			// gas2: the small picture over the scene: colour + scene x what stays
			what = "cloud blend state (scale-up)";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = TRUE;
			t.SrcBlend = D3D11_BLEND_ONE;
			t.DestBlend = D3D11_BLEND_SRC_ALPHA;
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ZERO;
			t.DestBlendAlpha = D3D11_BLEND_ONE;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_cloudUpBlend);
		}
		if (SUCCEEDED(hr))
		{
			what = "cloud sampler";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_cloudSampler);
		}
		if (SUCCEEDED(hr))
		{
			what = "cloud rasterizer state";
			D3D11_RASTERIZER_DESC rd = {};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = FALSE;
			hr = m_device->CreateRasterizerState(&rd, &m_cloudRaster);
		}
		if (SUCCEEDED(hr))
		{
			what = "cloud noise (ZHR_CloudNoise)";
			const int n = ZhrClouds::kNoiseSize;
			std::vector<unsigned char> texels((size_t)n * n * n * 4);
			const unsigned long long t0 = GetTickCount64();
			ZhrClouds::makeNoise(texels.data(), n);
			D3D11_TEXTURE3D_DESC td = {};
			td.Width = td.Height = td.Depth = (UINT)n;
			td.MipLevels = 1;
			td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			td.Usage = D3D11_USAGE_IMMUTABLE;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			D3D11_SUBRESOURCE_DATA init = {};
			init.pSysMem = texels.data();
			init.SysMemPitch = (UINT)n * 4;
			init.SysMemSlicePitch = (UINT)(n * n * 4);
			hr = m_device->CreateTexture3D(&td, &init, &m_cloudNoise);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_cloudNoise, nullptr, &m_cloudNoiseSRV);
			if (SUCCEEDED(hr))
				Log("D3D8on11: clouds: ZHR_CloudNoise %dx%dx%d made in %llu ms", n, n, n, GetTickCount64() - t0);
		}
	}
	if (SUCCEEDED(hr) && !m_cloudDepthSRV && m_sceneDepth)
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
		what = "cloud depth view";
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_cloudDepthSRV);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: clouds: the %s could not be created (hr 0x%08lX); no clouds until the next Reset", what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "clouds.create", what ? what : "objects");
		ReleaseClouds();
		m_cloudFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::CloudApply()
{
	MsaaRunClose();
	ID3D11Texture2D* const depth = BoundSceneDepth();
	ID3D11ShaderResourceView* const depthSRV = m_targetScaled ? m_worldDepthSRV : m_cloudDepthSRV;
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	if (!depth || !depthSRV || !m_targetRTV || m_lost || !m_context || m_nativeDrawActive || proj._34 == 0.0f || proj._11 == 0.0f || proj._22 == 0.0f)
	{
		++m_cloudSkipped;
		LogOnce("clouds.skipped", "clouds: World ended without the scene's depth buffer, with another target or without a perspective camera (present %llu); "
			"not drawn (counted)", m_presents);
		return;
	}
	ID3D11Resource* resource = nullptr;
	m_targetRTV->GetResource(&resource);
	ID3D11Texture2D* target = nullptr;
	if (resource)
	{
		resource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&target);
		resource->Release();
	}
	if (!target)
	{
		++m_cloudSkipped;
		return;
	}
	D3D11_TEXTURE2D_DESC sd = {};
	target->GetDesc(&sd);
	target->Release();
	const UINT width = sd.Width, height = sd.Height;
	const UINT refWidth = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, refHeight = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	if (width != refWidth || height != refHeight)
	{
		++m_cloudSkipped;
		LogOnce("clouds.size", "clouds: the bound picture is %ux%u, the world %ux%u (present %llu); not drawn (counted)", width, height, refWidth, refHeight, m_presents);
		return;
	}
	ZhrClouds::View v = {};
	v.proj33 = proj._33;
	v.proj34 = proj._34;
	v.proj43 = proj._43;
	v.proj44 = proj._44;
	v.proj11 = proj._11;
	v.proj22 = proj._22;
	v.proj31 = proj._31;
	v.proj32 = proj._32;
	v.minZ = m_viewport.MinZ;
	v.maxZ = m_viewport.MaxZ;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	v.vx = m_viewport.X * sx;
	v.vy = m_viewport.Y * sy;
	v.vw = (m_viewport.Width ? m_viewport.Width : width) * sx;
	v.vh = (m_viewport.Height ? m_viewport.Height : height) * sy;
	v.width = width;
	v.height = height;
	v.samples = sd.SampleDesc.Count;
	static ZhrClouds::Constants c;
	int rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0;
	// gas2: the fog clouds in a smaller picture (testing aid -remasterCloudFast off: the old full-size march for every cloud)
	if (m_cloudFast < 0)
	{
		m_cloudFast = 1;
		const char* cl = GetCommandLineA();
		const char* k = cl ? strstr(cl, "-remasterCloudFast") : nullptr;
		if (k)
		{
			k += strlen("-remasterCloudFast");
			while (*k == ' ' || *k == '\t')
				++k;
			if (_strnicmp(k, "off", 3) == 0 || *k == '0')
				m_cloudFast = 0;
		}
		Log("D3D8on11: clouds: fog drawn %s", m_cloudFast ? "in a smaller picture (gas2)" : "at full size (-remasterCloudFast off)");
	}
	ZhrClouds::FogFast fast = {};
	bool useFast = m_cloudFast > 0;
	if (useFast)
	{
		const float k = ZhrClouds::fogScale(m_cloudFrame.quality);
		UINT lw = (UINT)((double)m_pp.BackBufferWidth * k + 0.5), lh = (UINT)((double)m_pp.BackBufferHeight * k + 0.5);
		lw = lw < 16 ? 16 : (lw > width ? width : lw);
		lh = lh < 16 ? 16 : (lh > height ? height : lh);
		fast.lowW = lw;
		fast.lowH = lh;
	}
	int nFog = 0;
	const int n = ZhrClouds::build(m_cloudFrame, v, c, rx0, ry0, rx1, ry1, useFast ? &fast : nullptr, &nFog);
	m_cloudsSeen += m_cloudFrame.count;
	if (n == 0)
	{
		++m_cloudEmpty;
		return;
	}
	if (useFast && nFog > 0 && !CloudEnsureLowTargets(fast.lowW, fast.lowH))
	{
		useFast = false;	// (logged once) the old way this frame
		nFog = 0;
		ZhrClouds::build(m_cloudFrame, v, c, rx0, ry0, rx1, ry1);
	}
	if (!useFast)
		nFog = 0;
	CloudGpuTimer(true, (unsigned)n);
	m_context->UpdateSubresource(m_cloudConstants, 0, nullptr, &c, 0, 0);
	ID3D11ShaderResourceView* nulls[5] = {};
	m_context->PSSetShaderResources(0, 5, nulls);
	const bool ms = sd.SampleDesc.Count > 1;
	// the rectangles are in the whole target's clip space (ZhrClouds::build divides by the target's size, already clamped to the
	// world's viewport), so draw over the whole target: with the world's viewport (the game's is 1600x720 on a 1600x900 screen)
	// every rectangle was squeezed into it and the clouds were cut off by a straight line low on the screen
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->VSSetConstantBuffers(0, 1, &m_cloudConstants);
	m_context->PSSetConstantBuffers(0, 1, &m_cloudConstants);
	m_context->VSSetConstantBuffers(5, 1, &m_cloudRun);
	// clouds first .. end - 1. The vertex shader is told the first one: the start vertex of a draw does not reach SV_VertexID, so with
	// two kinds at once every later run drew the first clouds again, with the wrong shader
	const auto drawRun = [this](int first, int end)
	{
		const unsigned run[4] = { (unsigned)first, 0u, 0u, 0u };
		m_context->UpdateSubresource(m_cloudRun, 0, nullptr, run, 0, 0);
		m_context->Draw(6 * (UINT)(end - first), 0);
	};
	// the depth buffer is read: unbind it as the output first (else D3D11 nulls the depth view: debug layer warning #7)
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);
	m_context->PSSetShaderResources(ms ? 0 : 1, 1, &depthSRV);
	m_context->PSSetShaderResources(2, 1, &m_cloudNoiseSRV);
	m_context->PSSetSamplers(0, 1, &m_cloudSampler);
	m_context->RSSetState(m_cloudRaster);
	m_context->OMSetDepthStencilState(nullptr, 0);
	if (nFog > 0)
	{
		// gas2: 1) the small picture's depth over the fog's rectangle, 2) every fog cloud marched there back to front,
		// 3) the small picture scaled up over the scene with the depth
		const D3D11_VIEWPORT lvp = { 0.0f, 0.0f, (float)fast.lowW, (float)fast.lowH, 0.0f, 1.0f };
		const float clearCloud[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		const float clearDepth[4] = { 1e9f, 1e9f, 1e9f, 1e9f };
		m_context->ClearRenderTargetView(m_cloudLowRTV, clearCloud);
		m_context->ClearRenderTargetView(m_cloudLowDepthRTV, clearDepth);
		m_context->RSSetViewports(1, &lvp);
		m_context->OMSetRenderTargets(1, &m_cloudLowDepthRTV, nullptr);
		m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		m_context->VSSetShader(m_cloudFullVS, nullptr, 0);
		m_context->PSSetShader(m_cloudLowDepthPS, nullptr, 0);
		m_context->Draw(6, 0);
		m_context->OMSetRenderTargets(1, &m_cloudLowRTV, nullptr);
		m_context->PSSetShaderResources(3, 1, &m_cloudLowDepthSRV);
		m_context->OMSetBlendState(m_cloudLowBlend, nullptr, 0xFFFFFFFF);
		m_context->VSSetShader(m_cloudVS, nullptr, 0);
		// back to front, in runs of the same kind: fog, blasts (their own short shader)
		for (int a = 0; a < nFog;)
		{
			const float shape = c.c1[a][1];
			int b = a + 1;
			while (b < nFog && c.c1[b][1] == shape)
				++b;
			m_context->PSSetShader(shape == (float)REMASTER_CLOUD_SHAPE_BLAST ? m_cloudBlastPS : shape == (float)REMASTER_CLOUD_SHAPE_FUELAIR ? m_cloudFuelAirPS : shape == (float)REMASTER_CLOUD_SHAPE_NAPALM ? m_cloudNapalmPS : shape == (float)REMASTER_CLOUD_SHAPE_ALPHA ? m_cloudAlphaPS : m_cloudFogPS, nullptr, 0);
			drawRun(a, b);
			a = b;
		}
		m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read
		m_context->PSSetShaderResources(4, 1, &m_cloudLowSRV);
		m_context->RSSetViewports(1, &vp);
		m_context->OMSetBlendState(m_cloudUpBlend, nullptr, 0xFFFFFFFF);
		m_context->VSSetShader(m_cloudFullVS, nullptr, 0);
		m_context->PSSetShader(m_cloudUpPS, nullptr, 0);
		m_context->Draw(6, 0);
		m_context->PSSetShaderResources(3, 2, nulls);
	}
	if (n > nFog)
	{
		m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read
		m_context->RSSetViewports(1, &vp);
		m_context->VSSetShader(m_cloudVS, nullptr, 0);
		m_context->PSSetShader(m_cloudPS, nullptr, 0);
		m_context->OMSetBlendState(m_cloudBlend, nullptr, 0xFFFFFFFF);
		drawRun(nFog, n);
	}
	CloudGpuTimer(false, (unsigned)n);
	m_context->PSSetShaderResources(0, 5, nulls);
	m_context->RSSetState(nullptr);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_cloudApplies;
	m_cloudsDrawn += (unsigned long long)n;
	m_cloudArea += (unsigned long long)(rx1 - rx0) * (unsigned long long)(ry1 - ry0);
	NotePassEvent("clouds");
	if (m_cloudApplies == 1)
		Log("D3D8on11: clouds: first frame at present %llu: %ux%u, %u sample(s)%s, %d of %u clouds on the screen, rectangle %dx%d, quality %u "
			"(%d steps, %d towards the sun)", m_presents, width, height, sd.SampleDesc.Count, m_targetScaled ? " (the scaled world)" : "", n, m_cloudFrame.count,
			rx1 - rx0, ry1 - ry0, m_cloudFrame.quality, ZhrClouds::marchSteps(m_cloudFrame.quality), ZhrClouds::lightSteps(m_cloudFrame.quality));
}

bool NativeDevice8::CloudEnsureLowTargets(UINT w, UINT h)
{
	if (m_cloudLowRTV && m_cloudLowW == w && m_cloudLowH == h)
		return true;
	ReleaseCloudLowTargets();
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = w;
	td.Height = h;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_cloudLowTex);
	if (SUCCEEDED(hr))
		hr = m_device->CreateRenderTargetView(m_cloudLowTex, nullptr, &m_cloudLowRTV);
	if (SUCCEEDED(hr))
		hr = m_device->CreateShaderResourceView(m_cloudLowTex, nullptr, &m_cloudLowSRV);
	td.Format = DXGI_FORMAT_R32_FLOAT;
	if (SUCCEEDED(hr))
		hr = m_device->CreateTexture2D(&td, nullptr, &m_cloudLowDepthTex);
	if (SUCCEEDED(hr))
		hr = m_device->CreateRenderTargetView(m_cloudLowDepthTex, nullptr, &m_cloudLowDepthRTV);
	if (SUCCEEDED(hr))
		hr = m_device->CreateShaderResourceView(m_cloudLowDepthTex, nullptr, &m_cloudLowDepthSRV);
	if (FAILED(hr))
	{
		LogOnce("clouds.low", "clouds: the fog's small picture (%ux%u) could not be made (hr 0x%08lX); the fog is drawn at full size", w, h, (unsigned long)hr);
		ReleaseCloudLowTargets();
		return false;
	}
	m_cloudLowW = w;
	m_cloudLowH = h;
	Log("D3D8on11: clouds: the fog's small picture is %ux%u", w, h);
	return true;
}

void NativeDevice8::ReleaseCloudLowTargets()
{
	SafeRelease(m_cloudLowSRV);
	SafeRelease(m_cloudLowRTV);
	SafeRelease(m_cloudLowTex);
	SafeRelease(m_cloudLowDepthSRV);
	SafeRelease(m_cloudLowDepthRTV);
	SafeRelease(m_cloudLowDepthTex);
	m_cloudLowW = m_cloudLowH = 0;
}

// -d3d11Profile (gas2): two timestamps around the whole cloud pass, read back a few passes later without waiting (the shadows' way)
void NativeDevice8::CloudGpuTimer(bool begin, unsigned clouds)
{
	if (!m_profile.enabled || !m_device || !m_context)
		return;
	if (begin)
	{
		for (int i = 0; i < CLOUD_GPU_TIMERS; ++i)
		{
			if (!m_cloudGpuPending[i])
				continue;
			UINT64 t0 = 0, t1 = 0;
			if (m_context->GetData(m_cloudGpuBegin[i], &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
				|| m_context->GetData(m_cloudGpuEnd[i], &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
				continue;
			m_cloudGpuPending[i] = false;
			if (m_gpuFrequency && t1 >= t0)
			{
				const double ms = (double)(t1 - t0) * 1000.0 / (double)m_gpuFrequency;
				m_cloudGpuMs += ms;
				if (ms > m_cloudGpuMaxMs)
					m_cloudGpuMaxMs = ms;
				++m_cloudGpuSamples;
				m_cloudGpuClouds += m_cloudGpuCount[i];
			}
		}
		const int k = m_cloudGpuNext;
		if (!m_cloudGpuBegin[k])
		{
			D3D11_QUERY_DESC qd = {};
			qd.Query = D3D11_QUERY_TIMESTAMP;
			m_device->CreateQuery(&qd, &m_cloudGpuBegin[k]);
			m_device->CreateQuery(&qd, &m_cloudGpuEnd[k]);
		}
		if (!m_cloudGpuBegin[k] || !m_cloudGpuEnd[k])
			return;
		m_cloudGpuPending[k] = false;	// not back after CLOUD_GPU_TIMERS passes: dropped
		m_context->End(m_cloudGpuBegin[k]);
		m_cloudGpuOpen = true;
		return;
	}
	if (!m_cloudGpuOpen)
		return;
	const int k = m_cloudGpuNext;
	m_context->End(m_cloudGpuEnd[k]);
	m_cloudGpuPending[k] = true;
	m_cloudGpuCount[k] = clouds;
	m_cloudGpuOpen = false;
	m_cloudGpuNext = (k + 1) % CLOUD_GPU_TIMERS;
}

void NativeDevice8::ReleaseCloudGpuTimers()
{
	for (int i = 0; i < CLOUD_GPU_TIMERS; ++i)
	{
		SafeRelease(m_cloudGpuBegin[i]);
		SafeRelease(m_cloudGpuEnd[i]);
		m_cloudGpuPending[i] = false;
	}
	m_cloudGpuOpen = false;
}

void NativeDevice8::ReleaseClouds()
{
	ReleaseCloudLowTargets();
	ReleaseCloudGpuTimers();
	SafeRelease(m_cloudFogPS);
	SafeRelease(m_cloudBlastPS);
	SafeRelease(m_cloudFuelAirPS);
	SafeRelease(m_cloudNapalmPS);
	SafeRelease(m_cloudAlphaPS);
	SafeRelease(m_cloudLowDepthPS);
	SafeRelease(m_cloudUpPS);
	SafeRelease(m_cloudFullVS);
	SafeRelease(m_cloudLowBlend);
	SafeRelease(m_cloudUpBlend);
	SafeRelease(m_cloudVS);
	SafeRelease(m_cloudPS);
	SafeRelease(m_cloudConstants);
	SafeRelease(m_cloudRun);
	SafeRelease(m_cloudBlend);
	SafeRelease(m_cloudSampler);
	SafeRelease(m_cloudRaster);
	SafeRelease(m_cloudNoiseSRV);
	SafeRelease(m_cloudNoise);
	SafeRelease(m_cloudDepthSRV);
	m_cloudArmed = false;
	m_cloudFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogCloudSummary()
{
	if (!m_cloudFrames && !m_cloudRefused)
		return;
	char buf[320];
	const unsigned long long pixels = (unsigned long long)m_pp.BackBufferWidth * m_pp.BackBufferHeight;
	snprintf(buf, sizeof(buf), "%llu frames with clouds (%llu refused), %llu drawn (%llu with none on the screen, %llu skipped), %llu clouds given, %llu drawn, "
		"mean rectangle %.1f%% of the screen", m_cloudFrames, m_cloudRefused, m_cloudApplies, m_cloudEmpty, m_cloudSkipped, m_cloudsSeen, m_cloudsDrawn,
		m_cloudApplies && pixels ? 100.0 * (double)m_cloudArea / ((double)m_cloudApplies * (double)pixels) : 0.0);
	Log("D3D8on11: clouds: %s", buf);
	if (m_cloudGpuSamples)
		Log("D3D8on11: clouds: GPU %.3f ms a pass on average (%llu passes, %.1f clouds a pass), slowest %.3f ms", m_cloudGpuMs / (double)m_cloudGpuSamples,
			m_cloudGpuSamples, (double)m_cloudGpuClouds / (double)m_cloudGpuSamples, m_cloudGpuMaxMs);
	TraceNote("device", "clouds", buf);
}

} // namespace d3d8on11
