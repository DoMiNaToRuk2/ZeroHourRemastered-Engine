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


// D3D8on11 native renderer, heat haze track: shimmering air over fires, burning wrecks, flame weapons, beams and exhausts.
//
// The game gives each WORLD pass a frame (SetHazeFrame: up to 64 heat sources in world space, a clock and a strength). At
// WorldSceneDone (the view's 3D scene complete; the distance haze, tone mapping, bloom, the post chain and the icon UI come
// after), every source that is on the screen, not too small and not hidden becomes one soft ellipse in a half-size mask
// (shaders\haze.hlsl, pass 1); then the sources' screen rectangle of the world's picture is copied and drawn back with each
// masked pixel read a little to the side through our own moving noise (pass 2). Pixels outside the mask are never written.
// Without a frame, or with no source on the screen, nothing is made and nothing is drawn: the cost is one test of m_hazeArmed.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "haze_mask_vs.h"
#include "haze_mask_ps.h"
#include "haze_full_vs.h"
#include "haze_composite_ps.h"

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

bool HazeInRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

/// The frame's own world-to-view matrix (three rows of four) applied to a point or a direction
void HazeTransformRow(const float m[12], const float v[3], bool point, float out[3])
{
	const float w = point ? 1.0f : 0.0f;
	out[0] = v[0] * m[0] + v[1] * m[1] + v[2] * m[2] + w * m[3];
	out[1] = v[0] * m[4] + v[1] * m[5] + v[2] * m[6] + w * m[7];
	out[2] = v[0] * m[8] + v[1] * m[9] + v[2] * m[10] + w * m[11];
}

struct HazeConstants
{
	float lin[4];
	float depthMap[4];
	float size[4];
	float amp[4];
	float centre[REMASTER_HAZE_MAX_SOURCES][4];
	float axes[REMASTER_HAZE_MAX_SOURCES][4];
	float extra[REMASTER_HAZE_MAX_SOURCES][4];
};

/// A source smaller than this on the screen (its radius in pixels of a 1080-line picture) adds nothing; at kHazeFullPx it is at full strength
const float kHazeMinPx = 5.0f, kHazeFullPx = 16.0f;
/// The most a pixel is read aside, in pixels of a 1080-line picture, at strength 1
const float kHazeShiftPx = 2.5f;
/// The fine noise cell's width in pixels of a 1080-line picture
const float kHazeCellPx = 7.0f;
/// The composite's weight is 1 from mask 1 / kHazeEdge on
const float kHazeEdge = 6.0f;

} // namespace

BOOL NativeDevice8::SetHazeFrame(const RemasterHazeFrame* frame)
{
	m_hazeArmed = false;
	if (!frame)
		return FALSE;
	const RemasterHazeFrame& f = *frame;
	bool ok = f.size == sizeof(RemasterHazeFrame) && f.count <= REMASTER_HAZE_MAX_SOURCES && HazeInRange(f.strength, 0.0f, 8.0f) && HazeInRange(f.time, 0.0f, 1e7f);
	for (UINT r : f.reserved)
		ok = ok && r == 0;
	for (float v : f.view)
		ok = ok && HazeInRange(v, -1e7f, 1e7f);
	for (UINT i = 0; ok && i < f.count; ++i)
	{
		const RemasterHazeSource& s = f.sources[i];
		ok = HazeInRange(s.position[0], -1e7f, 1e7f) && HazeInRange(s.position[1], -1e7f, 1e7f) && HazeInRange(s.position[2], -1e7f, 1e7f)
			&& HazeInRange(s.radius, 0.5f, 500.0f) && HazeInRange(s.strength, 0.0f, 4.0f) && HazeInRange(s.rise, 0.0f, 2.0f) && s.reserved[0] == 0.0f && s.reserved[1] == 0.0f;
	}
	if (!ok)
	{
		++m_hazeRefused;
		LogOnce("haze.frame.invalid", "SetHazeFrame: refused (size %u, count %u, or a value out of range or NaN, or a reserved field not 0); no heat haze in that pass",
			f.size, f.count);
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_hazeRefused;
		LogOnce("haze.frame.pass", "SetHazeFrame outside a World pass (present %llu); no heat haze", m_presents);
		return FALSE;
	}
	if (f.count == 0 || !(f.strength > 0.0f))
		return FALSE;	// nothing to draw: not armed, nothing counted
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !HazeEnsureObjects())
	{
		++m_hazeRefused;
		return FALSE;
	}
	m_hazeFrame = f;
	m_hazeArmed = true;
	++m_hazeFrames;
	return TRUE;
}

void NativeDevice8::HazeAtMarker(RemasterPass pass, BOOL begin)
{
	if (begin || pass != REMASTER_PASS_WORLD)
		return;
	++m_hazeSkipped;	// the view's scene never reported complete (WorldSceneDone): drawing now would bend the UI drawn since
	m_hazeArmed = false;
}

bool NativeDevice8::HazeEnsureObjects()
{
	if (m_hazeFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_hazeMaskVS)
	{
		what = "heat haze shaders";
		hr = m_device->CreateVertexShader(g_haze_mask_vs, sizeof(g_haze_mask_vs), nullptr, &m_hazeMaskVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_haze_mask_ps, sizeof(g_haze_mask_ps), nullptr, &m_hazeMaskPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_haze_full_vs, sizeof(g_haze_full_vs), nullptr, &m_hazeFullVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_haze_composite_ps, sizeof(g_haze_composite_ps), nullptr, &m_hazeCompositePS);
		if (SUCCEEDED(hr))
		{
			what = "heat haze constants";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(HazeConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_hazeConstants);
		}
		if (SUCCEEDED(hr))
		{
			what = "heat haze blend states";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = TRUE;
			t.SrcBlend = D3D11_BLEND_ONE;
			t.DestBlend = D3D11_BLEND_ONE;
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ONE;
			t.DestBlendAlpha = D3D11_BLEND_ONE;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			hr = m_device->CreateBlendState(&bd, &m_hazeAddBlend);
			if (SUCCEEDED(hr))
			{
				t.SrcBlend = D3D11_BLEND_SRC_ALPHA;
				t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				t.SrcBlendAlpha = D3D11_BLEND_ZERO;
				t.DestBlendAlpha = D3D11_BLEND_ONE;
				t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
				hr = m_device->CreateBlendState(&bd, &m_hazeBlend);
			}
		}
		if (SUCCEEDED(hr))
		{
			what = "heat haze sampler";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_hazeSampler);
		}
		if (SUCCEEDED(hr))
		{
			what = "heat haze rasterizer state";
			D3D11_RASTERIZER_DESC rd = {};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = FALSE;
			hr = m_device->CreateRasterizerState(&rd, &m_hazeRaster);
		}
	}
	if (SUCCEEDED(hr) && !m_hazeDepthSRV && m_sceneDepth)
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
		what = "heat haze depth view";
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_hazeDepthSRV);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: heat haze: the %s could not be created (hr 0x%08lX); no heat haze until the next Reset", what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "haze.create", what ? what : "objects");
		ReleaseHaze();
		m_hazeFailed = true;
		return false;
	}
	return true;
}

/// The picture's single-sample copy and the half-size mask, made again when the world's size or format changes
bool NativeDevice8::HazeEnsureTargets(UINT width, UINT height, DXGI_FORMAT format)
{
	if (m_hazeCopy && m_hazeWidth == width && m_hazeHeight == height && m_hazeFormat == format)
		return true;
	SafeRelease(m_hazeCopySRV);
	SafeRelease(m_hazeCopy);
	SafeRelease(m_hazeMaskSRV);
	SafeRelease(m_hazeMaskRTV);
	SafeRelease(m_hazeMask);
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = width;
	td.Height = height;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = format;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_hazeCopy);
	if (SUCCEEDED(hr))
		hr = m_device->CreateShaderResourceView(m_hazeCopy, nullptr, &m_hazeCopySRV);
	if (SUCCEEDED(hr))
	{
		td.Width = width / 2 ? width / 2 : 1;
		td.Height = height / 2 ? height / 2 : 1;
		td.Format = DXGI_FORMAT_R16_FLOAT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_hazeMask);
	}
	if (SUCCEEDED(hr))
		hr = m_device->CreateRenderTargetView(m_hazeMask, nullptr, &m_hazeMaskRTV);
	if (SUCCEEDED(hr))
		hr = m_device->CreateShaderResourceView(m_hazeMask, nullptr, &m_hazeMaskSRV);
	if (FAILED(hr))
	{
		Log("D3D8on11: heat haze: the picture's copy or the mask (%ux%u, format %u) could not be created (hr 0x%08lX); no heat haze until the next Reset",
			width, height, (unsigned)format, (unsigned long)hr);
		ReleaseHaze();
		m_hazeFailed = true;
		return false;
	}
	m_hazeWidth = width;
	m_hazeHeight = height;
	m_hazeFormat = format;
	return true;
}

void NativeDevice8::HazeApply()
{
	MsaaRunClose();
	ID3D11Texture2D* const depth = BoundSceneDepth();
	ID3D11ShaderResourceView* const depthSRV = m_targetScaled ? m_worldDepthSRV : m_hazeDepthSRV;
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	if (!depth || !depthSRV || !m_targetRTV || m_lost || !m_context || m_nativeDrawActive || proj._34 == 0.0f || proj._11 == 0.0f || proj._22 == 0.0f)
	{
		++m_hazeSkipped;
		LogOnce("haze.skipped", "heat haze: World ended without the scene's depth buffer, with another target or without a perspective camera (present %llu); "
			"not drawn (counted)", m_presents);
		return;
	}
	// the world's picture as it is bound now: the back buffer, its 8-bit twin, the float world or the scaled world
	ID3D11Resource* resource = nullptr;
	m_targetRTV->GetResource(&resource);
	ID3D11Texture2D* source = nullptr;
	if (resource)
	{
		resource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&source);
		resource->Release();
	}
	if (!source)
	{
		++m_hazeSkipped;
		return;
	}
	D3D11_TEXTURE2D_DESC sd = {};
	source->GetDesc(&sd);
	D3D11_RENDER_TARGET_VIEW_DESC rd = {};
	m_targetRTV->GetDesc(&rd);
	const DXGI_FORMAT format = rd.Format != DXGI_FORMAT_UNKNOWN ? rd.Format : sd.Format;
	const UINT width = sd.Width, height = sd.Height;
	const UINT refWidth = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, refHeight = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	if (width != refWidth || height != refHeight || !HazeEnsureTargets(width, height, format))
	{
		source->Release();
		++m_hazeSkipped;
		LogOnce("haze.size", "heat haze: the bound picture is %ux%u, the world %ux%u (present %llu), or its copy could not be made; not drawn (counted)",
			width, height, refWidth, refHeight, m_presents);
		return;
	}

	const RemasterHazeFrame& f = m_hazeFrame;
	// the camera comes with the frame: the device's view matrix is an identity here whenever particles were drawn last (they are
	// drawn ready-transformed and the engine restores its view lazily, at the next draw), which is exactly when there is heat
	const float* const view = f.view;
	const float flip = proj._34 < 0.0f ? -1.0f : 1.0f;
	HazeConstants c = {};
	c.lin[0] = proj._33;
	c.lin[1] = proj._34;
	c.lin[2] = proj._43;
	c.lin[3] = proj._44;
	const float minZ = m_viewport.MinZ, maxZ = m_viewport.MaxZ;
	c.depthMap[0] = minZ;
	c.depthMap[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.depthMap[2] = (float)sd.SampleDesc.Count;
	c.depthMap[3] = 2.0f;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = m_viewport.X * sx, vy = m_viewport.Y * sy, vw = (m_viewport.Width ? m_viewport.Width : width) * sx, vh = (m_viewport.Height ? m_viewport.Height : height) * sy;
	// view space (x right, y up, d the positive depth) to the picture's pixels: px = (x / d - k1) / k0, py = (y / d - k3) / k2 (the fog's map, turned round)
	const double k0 = 2.0 / (vw * proj._11), k1 = (-2.0 * vx / vw - 1.0 - flip * proj._31) / proj._11;
	const double k2 = -2.0 / (vh * proj._22), k3 = (2.0 * vy / vh + 1.0 - flip * proj._32) / proj._22;
	const float lines = (float)(vh / 1080.0);	// the picture's scale against a 1080-line one
	const float shiftPx = kHazeShiftPx * lines * f.strength;
	c.size[0] = 1.0f / (float)width;
	c.size[1] = 1.0f / (float)height;
	c.size[2] = (float)width;
	c.size[3] = (float)height;
	c.amp[0] = shiftPx;
	c.amp[1] = f.time;
	c.amp[2] = kHazeCellPx * lines > 3.0f ? kHazeCellPx * lines : 3.0f;
	c.amp[3] = kHazeEdge;
	float up[3];
	const float worldUp[3] = { 0.0f, 0.0f, 1.0f };
	HazeTransformRow(view, worldUp, false, up);
	// the screen's "up" for a rising column: world up laid into the view plane (straight down views have none: a round blob)
	const float upLen = sqrtf(up[0] * up[0] + up[1] * up[1]);
	const float bx = upLen > 1e-4f ? up[0] / upLen : 0.0f, by = upLen > 1e-4f ? up[1] / upLen : 1.0f;
	UINT n = 0;
	double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
	for (UINT i = 0; i < f.count; ++i)
	{
		const RemasterHazeSource& s = f.sources[i];
		float p[3];
		HazeTransformRow(view, s.position, true, p);
		p[2] *= flip;
		const float d = p[2];
		if (!(d > s.radius + 1.0f))
			continue;	// behind or at the camera
		const float r = s.radius;
		const float lift = s.rise * r * upLen;	// the column's middle sits above the source
		const float stretch = 1.0f + s.rise * upLen;
		const double cxv = p[0] + bx * lift, cyv = p[1] + by * lift;
		const double cx = (cxv / d - k1) / k0, cy = (cyv / d - k3) / k2;
		// axis a: across the column; axis b: along the screen's up
		const double ax = (by * r / d) / k0, ay = (-bx * r / d) / k2;
		const double bxp = (bx * r * stretch / d) / k0, byp = (by * r * stretch / d) / k2;
		const double rpx = sqrt(ax * ax + ay * ay) / (lines > 0.01f ? lines : 0.01f);
		float fade = (float)((rpx - kHazeMinPx) / (kHazeFullPx - kHazeMinPx));
		if (!(fade > 0.0f))
			continue;	// too far away / too small on the screen
		if (fade > 1.0f)
			fade = 1.0f;
		fade = fade * fade * (3.0f - 2.0f * fade);
		const double ex = fabs(ax) + fabs(bxp), ey = fabs(ay) + fabs(byp);
		if (cx + ex < vx || cx - ex > vx + vw || cy + ey < vy || cy - ey > vy + vh)
			continue;	// off the screen
		if (cx - ex < x0) x0 = cx - ex;
		if (cy - ey < y0) y0 = cy - ey;
		if (cx + ex > x1) x1 = cx + ex;
		if (cy + ey > y1) y1 = cy + ey;
		c.centre[n][0] = (float)(cx / width * 2.0 - 1.0);
		c.centre[n][1] = (float)(1.0 - cy / height * 2.0);
		c.centre[n][2] = d;
		c.centre[n][3] = s.strength * fade;
		c.axes[n][0] = (float)(ax / width * 2.0);
		c.axes[n][1] = (float)(-ay / height * 2.0);
		c.axes[n][2] = (float)(bxp / width * 2.0);
		c.axes[n][3] = (float)(-byp / height * 2.0);
		c.extra[n][0] = r;
		++n;
	}
	m_hazeSourcesSeen += f.count;
	if (n == 0)
	{
		source->Release();
		++m_hazeEmpty;
		LogOnce("haze.empty", "heat haze: first frame whose %u sources are all off the screen, behind the camera or too small (present %llu); "
			"not drawn (counted)", f.count, m_presents);
		return;
	}
	// the rectangle the composite covers (the sources' ellipses), and the one the copy holds (a shifted read stays inside it)
	const double margin = ceil(shiftPx * 2.0) + 2.0;
	const double lx = vx > 0.0 ? vx : 0.0, ly = vy > 0.0 ? vy : 0.0, hx = vx + vw < width ? vx + vw : width, hy = vy + vh < height ? vy + vh : height;
	LONG rx0 = (LONG)floor(x0 > lx ? x0 : lx), ry0 = (LONG)floor(y0 > ly ? y0 : ly), rx1 = (LONG)ceil(x1 < hx ? x1 : hx), ry1 = (LONG)ceil(y1 < hy ? y1 : hy);
	if (rx1 <= rx0 || ry1 <= ry0)
	{
		source->Release();
		++m_hazeEmpty;
		return;
	}
	m_context->UpdateSubresource(m_hazeConstants, 0, nullptr, &c, 0, 0);

	ID3D11ShaderResourceView* nulls[4] = {};
	m_context->PSSetShaderResources(0, 4, nulls);
	// 1. the picture's copy
	if (sd.SampleDesc.Count > 1)
		m_context->ResolveSubresource(m_hazeCopy, 0, source, 0, format);
	else
	{
		D3D11_BOX box;
		box.left = (UINT)((double)rx0 - margin > 0.0 ? (double)rx0 - margin : 0.0);
		box.top = (UINT)((double)ry0 - margin > 0.0 ? (double)ry0 - margin : 0.0);
		box.right = (UINT)((double)rx1 + margin < width ? (double)rx1 + margin : width);
		box.bottom = (UINT)((double)ry1 + margin < height ? (double)ry1 + margin : height);
		box.front = 0;
		box.back = 1;
		m_context->CopySubresourceRegion(m_hazeCopy, 0, box.left, box.top, 0, source, 0, &box);
	}
	source->Release();

	// 2. the mask: every source's soft ellipse, added up, hidden where the solid scene is in front
	const bool ms = sd.SampleDesc.Count > 1;
	const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	m_context->OMSetRenderTargets(1, &m_hazeMaskRTV, nullptr);	// the depth buffer is read
	m_context->ClearRenderTargetView(m_hazeMaskRTV, zero);
	const D3D11_VIEWPORT mvp = { 0.0f, 0.0f, (float)(width / 2 ? width / 2 : 1), (float)(height / 2 ? height / 2 : 1), 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_hazeMaskVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_hazeMaskPS, nullptr, 0);
	m_context->VSSetConstantBuffers(0, 1, &m_hazeConstants);
	m_context->PSSetConstantBuffers(0, 1, &m_hazeConstants);
	m_context->PSSetShaderResources(ms ? 0 : 1, 1, &depthSRV);
	m_context->PSSetSamplers(0, 1, &m_hazeSampler);
	m_context->RSSetState(m_hazeRaster);
	m_context->RSSetViewports(1, &mvp);
	m_context->OMSetBlendState(m_hazeAddBlend, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(6 * n, 0);
	m_context->PSSetShaderResources(0, 2, nulls);

	// 3. the composite, over the sources' rectangle only
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);
	const D3D11_VIEWPORT cvp = { (float)rx0, (float)ry0, (float)(rx1 - rx0), (float)(ry1 - ry0), 0.0f, 1.0f };
	m_context->RSSetViewports(1, &cvp);
	m_context->VSSetShader(m_hazeFullVS, nullptr, 0);
	m_context->PSSetShader(m_hazeCompositePS, nullptr, 0);
	ID3D11ShaderResourceView* views[2] = { m_hazeMaskSRV, m_hazeCopySRV };
	m_context->PSSetShaderResources(2, 2, views);
	m_context->OMSetBlendState(m_hazeBlend, nullptr, 0xFFFFFFFF);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 4, nulls);
	m_context->RSSetState(nullptr);
	const D3D11_VIEWPORT vp = { (float)vx, (float)vy, (float)vw, (float)vh, 0.0f, 1.0f };
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_hazeApplies;
	m_hazeSourcesDrawn += n;
	const unsigned long long area = (unsigned long long)(rx1 - rx0) * (unsigned long long)(ry1 - ry0);
	m_hazeArea += area;
	NotePassEvent("haze");
	if (m_hazeApplies == 1)
		Log("D3D8on11: heat haze: first frame at present %llu: %ux%u, %u sample(s)%s, format %u, %u of %u sources on the screen, rectangle %ldx%ld, "
			"shift at most %.2f px, strength %.2f", m_presents, width, height, sd.SampleDesc.Count, m_targetScaled ? " (the scaled world)" : "", (unsigned)format,
			n, f.count, (long)(rx1 - rx0), (long)(ry1 - ry0), (double)shiftPx, (double)f.strength);
}

void NativeDevice8::ReleaseHaze()
{
	SafeRelease(m_hazeMaskVS);
	SafeRelease(m_hazeMaskPS);
	SafeRelease(m_hazeFullVS);
	SafeRelease(m_hazeCompositePS);
	SafeRelease(m_hazeConstants);
	SafeRelease(m_hazeAddBlend);
	SafeRelease(m_hazeBlend);
	SafeRelease(m_hazeSampler);
	SafeRelease(m_hazeRaster);
	SafeRelease(m_hazeDepthSRV);
	SafeRelease(m_hazeCopySRV);
	SafeRelease(m_hazeCopy);
	SafeRelease(m_hazeMaskSRV);
	SafeRelease(m_hazeMaskRTV);
	SafeRelease(m_hazeMask);
	m_hazeWidth = m_hazeHeight = 0;
	m_hazeFormat = DXGI_FORMAT_UNKNOWN;
	m_hazeArmed = false;
	m_hazeFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogHazeSummary()
{
	if (!m_hazeFrames && !m_hazeRefused)
		return;
	char buf[320];
	const unsigned long long pixels = (unsigned long long)m_pp.BackBufferWidth * m_pp.BackBufferHeight;
	snprintf(buf, sizeof(buf), "%llu frames with sources (%llu refused), %llu drawn (%llu with none on the screen, %llu skipped), %llu sources given, %llu drawn, "
		"mean rectangle %.1f%% of the screen", m_hazeFrames, m_hazeRefused, m_hazeApplies, m_hazeEmpty, m_hazeSkipped, m_hazeSourcesSeen, m_hazeSourcesDrawn,
		m_hazeApplies && pixels ? 100.0 * (double)m_hazeArea / ((double)m_hazeApplies * (double)pixels) : 0.0);
	Log("D3D8on11: heat haze: %s", buf);
	TraceNote("device", "haze", buf);
}

} // namespace d3d8on11
