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

// D3D8on11 native renderer, sky track: a sky and far land where nothing of the map is drawn (RemasterSkyFrame / SetSkyFrame).
//
// The game gives each WORLD pass a frame (the sky's colours from the map's own light and time of day, the sun's direction, the
// clouds, the play area). Two draws (shaders\sky.hlsl):
//  - at OPAQUE's end one full-screen triangle on the far plane, depth-tested (LESS_EQUAL, no depth write): only pixels nothing was
//    drawn on get the sky / far land. The water, translucent meshes and particles are drawn over it afterwards, as over any backdrop.
//  - at WorldSceneDone (after distance fog, before cloud volumes) what was drawn outside the play area (the map's border strip) is blended into the
//    same far land from the scene's depth, so the map does not end in a hard line. Skipped when the frame's edge fade is 0.
// Without a frame (the default) nothing is made and a marker's whole cost is one test of m_skyArmed.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "sky_far_vs.h"
#include "sky_vs.h"
#include "sky_ps.h"
#include "sky_edge_ps.h"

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

bool SkyInRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

struct SkyConstants
{
	float lin[4];
	float depthMap[4];
	float pixel[4];
	float axisX[4];
	float axisY[4];
	float axisZ[4];
	float zenith[4];
	float horizon[4];
	float haze[4];
	float ground[4];
	float cloudLit[4];
	float cloudDark[4];
	float glow[4];
	float sun[4];
	float play[4];
};

} // namespace

BOOL NativeDevice8::SetSkyFrame(const RemasterSkyFrame* frame)
{
	m_skyArmed = false;
	m_skyEdgeArmed = false;
	if (!frame)
		return FALSE;
	const RemasterSkyFrame& f = *frame;
	bool ok = f.size == sizeof(RemasterSkyFrame) && SkyInRange(f.cloudCover, 0.0f, 1.0f) && SkyInRange(f.cloudOpacity, 0.0f, 1.0f)
		&& SkyInRange(f.stars, 0.0f, 1.0f) && SkyInRange(f.hazeAmount, 0.0f, 1.0f) && SkyInRange(f.hills, 0.0f, 1.0f)
		&& SkyInRange(f.time, 0.0f, 1.0e6f) && SkyInRange(f.groundHeight, -1.0e6f, 1.0e6f) && SkyInRange(f.landHazeDistance, 100.0f, 1.0e6f)
		&& SkyInRange(f.edgeWidth, 0.0f, 1.0e5f) && SkyInRange(f.edgeMax, 0.0f, 1.0f);
	for (int k = 0; ok && k < 3; ++k)
		ok = SkyInRange(f.zenith[k], 0.0f, 2.0f) && SkyInRange(f.horizon[k], 0.0f, 2.0f) && SkyInRange(f.haze[k], 0.0f, 2.0f)
			&& SkyInRange(f.ground[k], 0.0f, 2.0f) && SkyInRange(f.cloudLit[k], 0.0f, 2.0f) && SkyInRange(f.cloudDark[k], 0.0f, 2.0f)
			&& SkyInRange(f.glow[k], 0.0f, 4.0f) && SkyInRange(f.sunDirection[k], -1.0f, 1.0f);
	for (int k = 0; ok && k < 2; ++k)
		ok = SkyInRange(f.playMin[k], -1.0e7f, 1.0e7f) && SkyInRange(f.playMax[k], f.playMin[k], 1.0e7f);
	if (ok)
	{
		const float len = f.sunDirection[0] * f.sunDirection[0] + f.sunDirection[1] * f.sunDirection[1] + f.sunDirection[2] * f.sunDirection[2];
		ok = SkyInRange(len, 0.98f, 1.02f);
	}
	for (UINT r : f.reserved)
		ok = ok && r == 0;
	if (!ok)
	{
		++m_skyRefused;
		LogOnce("sky.frame.invalid", "SetSkyFrame: refused (size %u, or a value out of range or NaN, a sun direction that is not a unit vector, or a reserved "
			"field not 0); no sky in that pass", f.size);
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_skyRefused;
		LogOnce("sky.frame.pass", "SetSkyFrame outside a World pass (present %llu); no sky", m_presents);
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !SkyEnsureObjects())
	{
		++m_skyRefused;
		return FALSE;
	}
	m_skyFrame = f;
	m_skyArmed = true;
	m_skyCamValid = false;
	if (m_passDepth > 0 && m_passStack[m_passDepth - 1] == (int)REMASTER_PASS_OPAQUE)
		SkyTakeCamera();	// armed inside OPAQUE: its begin has passed, so the camera is taken now
	++m_skyFrames;
	return TRUE;
}

void NativeDevice8::SkyTakeCamera()
{
	m_skyProj = Transform(D3DTS_PROJECTION);
	m_skyView = Transform(D3DTS_VIEW);
	m_skyViewport = m_viewport;
	m_skyCamValid = true;
}

void NativeDevice8::SkyAtMarker(RemasterPass pass, BOOL begin)
{
	if (begin)
	{
		// the scene camera, as the ambient occlusion takes it: later draws in the pass (projected shadows, reflections, overlays) may
		// leave other transforms set by the time the sky and the edge fade are drawn
		// Border depth belongs to terrain. Finish it before transparent beams and dust.
		// WorldSceneDone remains the fallback for scenes without this marker.
		if (pass == REMASTER_PASS_TRANSLUCENT && m_skyEdgeArmed)
		{
			if (m_fogArmed)
			{
				FogApply();
				m_fogArmed = false;
			}
			SkyEdgeApply();
			m_skyEdgeArmed = false;
		}
		if (pass == REMASTER_PASS_OPAQUE && m_skyArmed)
			SkyTakeCamera();
		return;
	}
	if (pass == REMASTER_PASS_OPAQUE)
	{
		if (SkyDraw(false))
			m_skyEdgeArmed = m_skyFrame.edgeWidth > 0.0f && m_skyFrame.edgeMax > 0.0f;
		m_skyArmed = false;
	}
	else if (pass == REMASTER_PASS_WORLD)
	{
		m_skyArmed = false;	// a WORLD without an OPAQUE pass: nothing drawn
		m_skyEdgeArmed = false;
		m_skyCamValid = false;
	}
}

bool NativeDevice8::SkyEnsureObjects()
{
	if (m_skyFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_skyFarVS)
	{
		what = "sky shaders";
		hr = m_device->CreateVertexShader(g_sky_far_vs, sizeof(g_sky_far_vs), nullptr, &m_skyFarVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_sky_vs, sizeof(g_sky_vs), nullptr, &m_skyVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_sky_ps, sizeof(g_sky_ps), nullptr, &m_skyPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_sky_edge_ps, sizeof(g_sky_edge_ps), nullptr, &m_skyEdgePS);
		if (SUCCEEDED(hr))
		{
			what = "sky constants";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(SkyConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_skyConstants);
		}
		if (SUCCEEDED(hr))
		{
			what = "sky blend";
			D3D11_BLEND_DESC bd = {};
			D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
			t.BlendEnable = FALSE;
			t.SrcBlend = D3D11_BLEND_ONE;
			t.DestBlend = D3D11_BLEND_ZERO;
			t.BlendOp = D3D11_BLEND_OP_ADD;
			t.SrcBlendAlpha = D3D11_BLEND_ONE;
			t.DestBlendAlpha = D3D11_BLEND_ZERO;
			t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
			t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_skyOpaqueBlend);
			if (SUCCEEDED(hr))
			{
				t.BlendEnable = TRUE;
				t.SrcBlend = D3D11_BLEND_SRC_ALPHA;
				t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				t.SrcBlendAlpha = D3D11_BLEND_ZERO;
				t.DestBlendAlpha = D3D11_BLEND_ONE;
				hr = m_device->CreateBlendState(&bd, &m_skyEdgeBlend);
			}
		}
		if (SUCCEEDED(hr))
		{
			what = "sky depth test";
			D3D11_DEPTH_STENCIL_DESC dd = {};
			dd.DepthEnable = TRUE;
			dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			hr = m_device->CreateDepthStencilState(&dd, &m_skyDepthState);
		}
		if (SUCCEEDED(hr))
		{
			what = "sky rasterizer";
			D3D11_RASTERIZER_DESC rd = {};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = FALSE;	// the triangle lies on the far plane
			rd.MultisampleEnable = TRUE;
			hr = m_device->CreateRasterizerState(&rd, &m_skyRaster);
		}
	}
	if (SUCCEEDED(hr) && !m_skySRV && m_sceneDepth)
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
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_skySRV);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: sky: the %s could not be created (hr 0x%08lX); no sky until the next Reset", what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "sky.create", what ? what : "objects");
		ReleaseSky();
		m_skyFailed = true;
		return false;
	}
	return true;
}

/// edge false: the sky / far land on untouched pixels (OPAQUE's end); true: the border strip's fade (WorldSceneDone)
bool NativeDevice8::SkyDraw(bool edge)
{
	MsaaRunClose();
	ID3D11Texture2D* const depth = BoundSceneDepth();
	ID3D11ShaderResourceView* const depthSRV = m_targetScaled ? m_worldDepthSRV : m_skySRV;
	const D3DMATRIX& proj = m_skyCamValid ? m_skyProj : Transform(D3DTS_PROJECTION);
	if (!depth || !m_targetDSV || (edge && !depthSRV) || !m_targetRTV || m_lost || !m_context || m_nativeDrawActive || proj._34 == 0.0f || proj._11 == 0.0f
		|| proj._22 == 0.0f)
	{
		++m_skySkipped;
		LogOnce("sky.skipped", "sky: no scene depth buffer bound, another target or no perspective camera (present %llu); not drawn (counted)", m_presents);
		return false;
	}
	const D3DMATRIX& view = m_skyCamValid ? m_skyView : Transform(D3DTS_VIEW);
	const D3DVIEWPORT8& viewport = m_skyCamValid ? m_skyViewport : m_viewport;
	if (m_skyCamValid && (memcmp(&view, &Transform(D3DTS_VIEW), sizeof(D3DMATRIX)) != 0 || memcmp(&proj, &Transform(D3DTS_PROJECTION), sizeof(D3DMATRIX)) != 0))
	{
		++m_skyCamMoved;
		LogOnce("sky.camera.moved", "sky: the transforms changed after OPAQUE began (present %llu, %s); the scene camera taken then is used (counted)", m_presents,
			edge ? "edge fade" : "sky");
	}
	const float flip = proj._34 < 0.0f ? -1.0f : 1.0f;
	const RemasterSkyFrame& f = m_skyFrame;
	SkyConstants c = {};
	c.lin[0] = proj._33;
	c.lin[1] = proj._34;
	c.lin[2] = proj._43;
	c.lin[3] = proj._44;
	const float minZ = viewport.MinZ, maxZ = viewport.MaxZ;
	c.depthMap[0] = minZ;
	c.depthMap[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.depthMap[2] = (float)m_sampleCount;
	c.depthMap[3] = f.time;
	const UINT width = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, height = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	const double vx = viewport.X * sx, vy = viewport.Y * sy, vw = (viewport.Width ? viewport.Width : width) * sx, vh = (viewport.Height ? viewport.Height : height) * sy;
	c.pixel[0] = (float)(2.0 / (vw * proj._11));
	c.pixel[1] = (float)((-2.0 * vx / vw - 1.0 - flip * proj._31) / proj._11);
	c.pixel[2] = (float)(-2.0 / (vh * proj._22));
	c.pixel[3] = (float)((2.0 * vy / vh + 1.0 - flip * proj._32) / proj._22);
	// the world's axes in the shaders' space (the view matrix's rows; z flipped for a right-handed projection) and the camera's place
	// (the view matrix is a rotation and a move: camera = -move x rotation transposed)
	const float rows[3][3] = { { view._11, view._12, view._13 }, { view._21, view._22, view._23 }, { view._31, view._32, view._33 } };
	float cam[3];
	for (int k = 0; k < 3; ++k)
		cam[k] = -(view._41 * rows[k][0] + view._42 * rows[k][1] + view._43 * rows[k][2]);
	float* const axes[3] = { c.axisX, c.axisY, c.axisZ };
	for (int k = 0; k < 3; ++k)
	{
		axes[k][0] = rows[k][0];
		axes[k][1] = rows[k][1];
		axes[k][2] = rows[k][2] * flip;
	}
	c.axisX[3] = cam[0];
	c.axisY[3] = cam[1];
	const float above = cam[2] - f.groundHeight;
	c.axisZ[3] = above > 10.0f ? above : 10.0f;
	for (int k = 0; k < 3; ++k)
	{
		c.zenith[k] = f.zenith[k];
		c.horizon[k] = f.horizon[k];
		c.haze[k] = f.haze[k];
		c.ground[k] = f.ground[k];
		c.cloudLit[k] = f.cloudLit[k];
		c.cloudDark[k] = f.cloudDark[k];
		c.glow[k] = f.glow[k];
		c.sun[k] = f.sunDirection[k];
	}
	c.zenith[3] = f.cloudCover;
	c.horizon[3] = f.cloudOpacity;
	c.haze[3] = f.hazeAmount;
	c.ground[3] = f.stars;
	c.cloudLit[3] = f.edgeMax;
	c.cloudDark[3] = f.edgeWidth > 0.0f ? 1.0f / f.edgeWidth : 0.0f;
	c.glow[3] = f.landHazeDistance;
	c.sun[3] = f.hills;
	c.play[0] = f.playMin[0];
	c.play[1] = f.playMin[1];
	c.play[2] = f.playMax[0];
	c.play[3] = f.playMax[1];
	m_context->UpdateSubresource(m_skyConstants, 0, nullptr, &c, 0, 0);
	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* nulls[2] = {};
	m_context->PSSetShaderResources(0, 2, nulls);
	const D3D11_VIEWPORT vp = { (float)vx, (float)vy, (float)vw, (float)vh, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_skyConstants);
	m_context->RSSetViewports(1, &vp);
	if (!edge)
	{
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);	// the depth buffer tests: untouched pixels only
		m_context->VSSetShader(m_skyFarVS, nullptr, 0);
		m_context->PSSetShader(m_skyPS, nullptr, 0);
		m_context->RSSetState(m_skyRaster);
		m_context->OMSetBlendState(m_skyOpaqueBlend, nullptr, 0xFFFFFFFF);
		m_context->OMSetDepthStencilState(m_skyDepthState, 0);
		m_context->Draw(3, 0);
		++m_skyDraws;
		NotePassEvent("sky");
	}
	else
	{
		m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read
		m_context->VSSetShader(m_skyVS, nullptr, 0);
		m_context->PSSetShader(m_skyEdgePS, nullptr, 0);
		m_context->PSSetShaderResources(ms ? 0 : 1, 1, &depthSRV);
		m_context->RSSetState(nullptr);
		m_context->OMSetBlendState(m_skyEdgeBlend, nullptr, 0xFFFFFFFF);
		m_context->OMSetDepthStencilState(nullptr, 0);
		m_context->Draw(3, 0);
		m_context->PSSetShaderResources(0, 2, nulls);
		++m_skyEdgeDraws;
		NotePassEvent("sky.edge");
	}
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	if (!edge && m_skyDraws == 1)
		Log("D3D8on11: sky: first frame at present %llu: %ux%u, %u sample(s)%s, camera %.0f %.0f %.0f (%.0f above the far land), zenith %.2f %.2f %.2f, "
			"horizon %.2f %.2f %.2f, haze %.2f %.2f %.2f, clouds %.2f, stars %.2f, edge fade %.2f over %.0f", m_presents, width, height, m_sampleCount,
			m_targetScaled ? " (the scaled world)" : "", (double)cam[0], (double)cam[1], (double)cam[2], (double)c.axisZ[3], (double)f.zenith[0],
			(double)f.zenith[1], (double)f.zenith[2], (double)f.horizon[0], (double)f.horizon[1], (double)f.horizon[2], (double)f.haze[0], (double)f.haze[1],
			(double)f.haze[2], (double)f.cloudCover, (double)f.stars, (double)f.edgeMax, (double)f.edgeWidth);
	return true;
}

void NativeDevice8::SkyEdgeApply()
{
	SkyDraw(true);
}

void NativeDevice8::ReleaseSky()
{
	SafeRelease(m_skyFarVS);
	SafeRelease(m_skyVS);
	SafeRelease(m_skyPS);
	SafeRelease(m_skyEdgePS);
	SafeRelease(m_skyConstants);
	SafeRelease(m_skyOpaqueBlend);
	SafeRelease(m_skyEdgeBlend);
	SafeRelease(m_skyDepthState);
	SafeRelease(m_skyRaster);
	SafeRelease(m_skySRV);
	m_skyArmed = false;
	m_skyEdgeArmed = false;
	m_skyCamValid = false;
	m_skyFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogSkySummary()
{
	if (!m_skyFrames && !m_skyRefused)
		return;
	char buf[256];
	snprintf(buf, sizeof(buf), "%llu frames (%llu refused), %llu drawn, %llu edge fades (%llu skipped), camera moved after OPAQUE began %llu", m_skyFrames,
		m_skyRefused, m_skyDraws, m_skyEdgeDraws, m_skySkipped, m_skyCamMoved);
	Log("D3D8on11: sky: %s", buf);
	TraceNote("device", "sky", buf);
}

} // namespace d3d8on11
