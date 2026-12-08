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

// D3D8on11 native renderer, W2 (PLAN.md "Next phase", docs\DX11_DESIGN.md section 5.6): the readable scene depth and the
// debug views of IRemasterD3D11Ext (D3D8on11Ext.h).
//
// Nothing here runs unless something wants the scene depth: a RequestSceneDepth from a feature (or the testing aid
// -remasterSceneDepth) or the depth debug view. Then, at the end of each OPAQUE pass inside WORLD whose depth target is the
// scene's depth buffer, one full-screen triangle converts the D24S8 depth (R24_UNORM_X8_TYPELESS view; with MSAA the
// closest sample of each pixel, Texture2DMS) into a single-sample R32_FLOAT texture of view-space depth, using the D3D8
// projection and viewport that were current when OPAQUE began. The depth debug view draws that texture over the world at
// the end of WORLD, so the UI is drawn over it as usual.
//
// Both passes save nothing: they bind what they need, draw, unbind their views, put the D3D8 render target and depth view
// back and invalidate the bound-state cache (m_bound), so the next D3D8 draw binds its whole state again, the way the
// shim's own blits and EndNativeDraw do. The D3D8 state shadow (render states, transforms, viewport) is never touched.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "scenedepth_vs.h"
#include "scenedepth_resolve_ps.h"
#include "scenedepth_resolve_ms_ps.h"
#include "scenedepth_debug_ps.h"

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

/// Depth lines of the debug view, in world units, and its contrast around the depth at the screen centre
const float DEBUG_BAND_SPACING = 50.0f;
const float DEBUG_CONTRAST = 3.0f;

struct DepthConstants
{
	float proj[4];	///< _33, _34, _43, _44
	float viewport[4];	///< MinZ, 1 / (MaxZ - MinZ), samples, 0
	float range[4];	///< near, far, debug-view contrast, band spacing
	float centre[4];	///< the debug view's reference pixel (the screen centre)
};

/// View-space depth of the depth-buffer value d (0..1 of the viewport range) for a projection with these z and w columns
/// (the same formula as Linearise in shaders/scenedepth.hlsl).
float LineariseDepth(const D3DMATRIX& p, float ndc)
{
	const float den = ndc * p._34 - p._33;
	if (den == 0.0f)
		return 0.0f;
	return fabsf((p._43 - ndc * p._44) / den);
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 2

void NativeDevice8::RequestSceneDepth(BOOL on)
{
	if (on)
	{
		if (m_depthRequests++ == 0)
			Log("D3D8on11: scene depth requested (made at the end of every Opaque pass from now on)");
	}
	else if (m_depthRequests == 0)
	{
		LogOnce("scenedepth.release", "RequestSceneDepth(FALSE) without a request (ignored)");
	}
	else if (--m_depthRequests == 0)
	{
		Log("D3D8on11: scene depth no longer requested");
	}
}

BOOL NativeDevice8::GetSceneDepth(RemasterSceneDepth* depth)
{
	if (!depth || depth->size != sizeof(RemasterSceneDepth))
		return FALSE;
	memset(depth, 0, sizeof(*depth));
	depth->size = sizeof(RemasterSceneDepth);
	depth->valid = m_linearDepthSRV && m_depthFrame == m_presents && !m_lost ? TRUE : FALSE;
	depth->frame = m_depthFrame == ~0ull ? 0 : m_depthFrame;
	depth->linearDepth = m_linearDepthSRV;
	depth->rawDepth = m_sceneDepthSRV;
	depth->width = m_pp.BackBufferWidth;
	depth->height = m_pp.BackBufferHeight;
	depth->samples = m_sampleCount;
	depth->nearZ = m_depthNear;
	depth->farZ = m_depthFar;
	memcpy(depth->projection, &m_depthProjection, sizeof(depth->projection));
	depth->viewportMinZ = m_depthViewport.MinZ;
	depth->viewportMaxZ = m_depthViewport.MaxZ;
	return TRUE;
}

BOOL NativeDevice8::SetDebugView(UINT view)
{
	MsaaRunClose();	// G64 chunk 3
	static const char* const names[REMASTER_DEBUG_VIEW_COUNT] = { "off", "depth", "hdr", "bloom", "bloomsource", "shadow", "softdepth", "softfade",
		"ao", "aoraw", "normals", "nmcoverage", "waterdepth (F8)", "waterreflect (F8)", "waterfoam (F8)", "nmspecular" };
		// 12-14: F8's (version 19, branch f8-water), no effect without it
	if (view >= (UINT)REMASTER_DEBUG_VIEW_COUNT)
	{
		LogOnce("debugview.unknown", "SetDebugView(%u): unknown view; the debug view is off", view);
		m_debugView = REMASTER_DEBUG_VIEW_OFF;
		return FALSE;
	}
	if (view != m_debugView)
		Log("D3D8on11: debug view %s%s", names[view], view == REMASTER_DEBUG_VIEW_HDR ? " (shown only while the world is drawn into the HDR world target)"
			: view == REMASTER_DEBUG_VIEW_SHADOW ? " (shown only while the shadow map is applied)"
			: view == REMASTER_DEBUG_VIEW_SOFT_DEPTH ? " (shown only in frames with a soft particle draw)"
			: view == REMASTER_DEBUG_VIEW_SOFT_FADE ? " (soft particle draws show their fade)"
			: view == REMASTER_DEBUG_VIEW_AO || view == REMASTER_DEBUG_VIEW_AO_RAW ? " (shown only while the ambient occlusion is applied)"
			: view == REMASTER_DEBUG_VIEW_NORMALS ? " (normal-mapped draws show their view-space normal)"
			: view == REMASTER_DEBUG_VIEW_NM_COVERAGE ? " (normal-mapped draws tinted green)"
			: view == REMASTER_DEBUG_VIEW_NM_SPECULAR ? " (normal-mapped draws show only their sun specular)"
			: view >= 12u && view <= 14u ? " (F8's water view: not in this build)"
			: view >= REMASTER_DEBUG_VIEW_BLOOM ? " (shown only while the bloom runs)" : "");
	m_debugView = view;
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::SceneDepthAtMarker(RemasterPass pass, BOOL begin)
{
	if (pass == REMASTER_PASS_WORLD && begin)
	{
		m_depthWorldProjection = Transform(D3DTS_PROJECTION);
		return;
	}
	if (pass == REMASTER_PASS_OPAQUE && begin)
	{
		// The camera of this frame is applied inside the world pass (W3DView::draw, CameraClass::Apply), after WORLD has
		// begun, and the terrain before OPAQUE has drawn with it; OPAQUE's begin is the first marker that sees it.
		m_depthProjection = Transform(D3DTS_PROJECTION);
		m_depthViewport = m_viewport;
		m_depthCaptured = true;
		if (memcmp(&m_depthProjection, &m_depthWorldProjection, sizeof(D3DMATRIX)) != 0)
			++m_depthProjectionWorldDiffers;
		return;
	}
	if (pass == REMASTER_PASS_OPAQUE && !begin)
	{
		ProfileScope prof(m_profile, PROF_SCENE_DEPTH);
		ResolveSceneDepth();
		m_depthCaptured = false;
		return;
	}
	if (pass == REMASTER_PASS_WORLD && !begin && m_debugView == REMASTER_DEBUG_VIEW_DEPTH)
	{
		ProfileScope prof(m_profile, PROF_SCENE_DEPTH);
		DrawDebugView();
	}
}

bool NativeDevice8::EnsureSceneDepthObjects()
{
	if (m_depthFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_depthVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_scenedepth_vs, sizeof(g_scenedepth_vs), nullptr, &m_depthVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_scenedepth_resolve_ps, sizeof(g_scenedepth_resolve_ps), nullptr, &m_depthResolvePS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_scenedepth_resolve_ms_ps, sizeof(g_scenedepth_resolve_ms_ps), nullptr, &m_depthResolveMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_scenedepth_debug_ps, sizeof(g_scenedepth_debug_ps), nullptr, &m_debugDepthPS);
		if (SUCCEEDED(hr))
		{
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(DepthConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			what = "constant buffer";
			hr = m_device->CreateBuffer(&bd, nullptr, &m_depthConstants);
		}
	}
	if (SUCCEEDED(hr) && !m_sceneDepthSRV && m_sceneDepth)
	{
		// W2: the scene depth (R24G8_TYPELESS since M2) read as R24_UNORM_X8_TYPELESS: the depth in .r, 0..1.
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		if (m_sampleCount > 1)
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		}
		else
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
		}
		what = "depth view";
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_sceneDepthSRV);
	}
	if (SUCCEEDED(hr) && !m_linearDepth)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_pp.BackBufferWidth;
		td.Height = m_pp.BackBufferHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		what = "linear depth texture";
		hr = m_device->CreateTexture2D(&td, nullptr, &m_linearDepth);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_linearDepth, nullptr, &m_linearDepthRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_linearDepth, nullptr, &m_linearDepthSRV);
	}
	if (FAILED(hr) || !m_sceneDepthSRV)
	{
		m_depthFailed = true;
		Log("D3D8on11: scene depth: the %s could not be created (hr 0x%08lX%s); the scene depth and the depth debug view stay off",
			what ? what : "depth view", (unsigned long)hr, m_sceneDepth ? "" : ", no automatic depth buffer");
		TraceNote("unsupported", "scenedepth.create", what ? what : "depth view");
		ReleaseSceneDepth();
		m_depthFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::BindDepthPass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv, UINT srvSlot, ID3D11RenderTargetView* rtv)
{
	// The target first: the depth buffer may be read below only once it is no longer bound as the depth target.
	m_context->OMSetRenderTargets(1, &rtv, nullptr);
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_depthVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ps, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_depthConstants);
	m_context->PSSetShaderResources(srvSlot, 1, &srv);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
}

void NativeDevice8::EndDepthPass(UINT srvSlot)
{
	ID3D11ShaderResourceView* none = nullptr;
	m_context->PSSetShaderResources(srvSlot, 1, &none);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
}

void NativeDevice8::ResolveSceneDepth()
{
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		// Only the world's opaque pass is the scene (a scene rendered outside W3DDisplay::draw's views, such as the water
		// mirror with WaterType 2, is not).
		++m_depthSkipNoWorld;
		return;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !m_depthCaptured)
	{
		++m_depthSkipNotReady;
		return;
	}
	if (!m_sceneDepth || m_targetDepthResource != (ID3D11Resource*)m_sceneDepth)
	{
		// A pass drawn with another depth buffer (a render target with its own or a substitute depth surface): not the scene.
		++m_depthSkipOtherTarget;
		LogOnce("scenedepth.othertarget", "scene depth: an Opaque pass ended with a depth target that is not the scene's depth buffer (present %llu); not resolved",
			m_presents);
		return;
	}
	if (!EnsureSceneDepthObjects())
	{
		++m_depthSkipNotReady;
		return;
	}

	const D3DMATRIX& p = m_depthProjection;
	if (p._13 != 0.0f || p._23 != 0.0f)
		LogOnce("scenedepth.projection.xy", "scene depth: the projection's z column depends on x or y (_13 %g, _23 %g); the linear depth ignores that", p._13, p._23);
	const D3DMATRIX& now = Transform(D3DTS_PROJECTION);
	if (memcmp(&now, &p, sizeof(D3DMATRIX)) != 0)
		++m_depthProjectionChangedInOpaque;

	DepthConstants c = {};
	c.proj[0] = p._33;
	c.proj[1] = p._34;
	c.proj[2] = p._43;
	c.proj[3] = p._44;
	const float minZ = m_depthViewport.MinZ, maxZ = m_depthViewport.MaxZ;
	c.viewport[0] = minZ;
	c.viewport[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.viewport[2] = (float)m_sampleCount;
	m_depthNear = LineariseDepth(p, 0.0f);
	m_depthFar = LineariseDepth(p, 1.0f);
	const float nearZ = m_depthNear > 1e-4f ? m_depthNear : 1e-4f;
	c.range[0] = nearZ;
	c.range[1] = m_depthFar > nearZ ? m_depthFar : nearZ;
	c.range[2] = DEBUG_CONTRAST;
	c.range[3] = DEBUG_BAND_SPACING;
	c.centre[0] = (float)(m_pp.BackBufferWidth / 2);
	c.centre[1] = (float)(m_pp.BackBufferHeight / 2);
	m_context->UpdateSubresource(m_depthConstants, 0, nullptr, &c, 0, 0);

	const bool ms = m_sampleCount > 1;
	if (ms && m_sampleCount > 8)
		LogOnce("scenedepth.samples", "scene depth: %u samples; the closest of the first 8 is used", m_sampleCount);
	const UINT slot = ms ? 0 : 1;
	BindDepthPass(ms ? m_depthResolveMSPS : m_depthResolvePS, m_sceneDepthSRV, slot, m_linearDepthRTV);
	m_context->Draw(3, 0);
	EndDepthPass(slot);

	m_depthFrame = m_presents;
	++m_depthResolves;
	NotePassEvent("depth-resolve");
	if (!m_depthLoggedFirst)
	{
		m_depthLoggedFirst = true;
		Log("D3D8on11: scene depth: first resolve at present %llu: %ux%u, %u sample(s)%s, near %.4g, far %.4g (projection _33 %g _34 %g _43 %g _44 %g, viewport depth %g..%g)",
			m_presents, m_pp.BackBufferWidth, m_pp.BackBufferHeight, m_sampleCount, ms ? " (closest sample)" : "", m_depthNear, m_depthFar,
			p._33, p._34, p._43, p._44, minZ, maxZ);
	}
}

void NativeDevice8::DrawDebugView()
{
	if (m_depthFrame != m_presents || !m_linearDepthSRV || m_lost || !m_drawReady || m_nativeDrawActive || m_renderTarget != m_backBuffer || !m_targetRTV)
	{
		// No scene depth in this frame (the loading screen, a menu without the shell map), or the world ended in a texture.
		++m_depthDebugSkips;
		return;
	}
	BindDepthPass(m_debugDepthPS, m_linearDepthSRV, 2, m_targetRTV);
	m_context->Draw(3, 0);
	EndDepthPass(2);
	++m_depthDebugDraws;
	NotePassEvent("debug-view");
}

void NativeDevice8::ReleaseSceneDepth()
{
	SafeRelease(m_sceneDepthSRV);
	SafeRelease(m_linearDepthSRV);
	SafeRelease(m_linearDepthRTV);
	SafeRelease(m_linearDepth);
	SafeRelease(m_depthVS);
	SafeRelease(m_depthResolvePS);
	SafeRelease(m_depthResolveMSPS);
	SafeRelease(m_debugDepthPS);
	SafeRelease(m_depthConstants);
	m_depthFrame = ~0ull;
	m_depthFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogSceneDepthSummary()
{
	if (!m_depthRequests && m_debugView == REMASTER_DEBUG_VIEW_OFF && !m_depthResolves)
		return;
	char buf[512];
	snprintf(buf, sizeof(buf), "%llu resolves, %llu debug-view draws; skipped: %llu outside World, %llu other depth target, %llu not ready, "
		"%llu debug views without this frame's depth; projection changed inside Opaque in %llu passes, differed between World and Opaque begin in %llu; "
		"requests %u, debug view %u, last near %.4g far %.4g",
		m_depthResolves, m_depthDebugDraws, m_depthSkipNoWorld, m_depthSkipOtherTarget, m_depthSkipNotReady, m_depthDebugSkips,
		m_depthProjectionChangedInOpaque, m_depthProjectionWorldDiffers, m_depthRequests, m_debugView, m_depthNear, m_depthFar);
	Log("D3D8on11: scene depth: %s", buf);
	TraceNote("device", "scenedepth", buf);
}

// ---------------------------------------------------------------------------------------------------
// SelfTestAccess

bool NativeDevice8::ReadSceneDepth(std::vector<float>& linear, UINT& width, UINT& height, std::string& error)
{
	if (!m_linearDepth)
	{
		error = "no scene depth has been made";
		return false;
	}
	width = m_pp.BackBufferWidth;
	height = m_pp.BackBufferHeight;
	std::vector<unsigned char> bytes;
	if (!ReadStaging(m_linearDepth, 0, width * 4, height, bytes, error))
		return false;
	linear.resize((size_t)width * height);
	memcpy(linear.data(), bytes.data(), linear.size() * 4);
	return true;
}

} // namespace d3d8on11
