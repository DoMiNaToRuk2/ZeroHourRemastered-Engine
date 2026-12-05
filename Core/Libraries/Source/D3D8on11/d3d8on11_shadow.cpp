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

// D3D8on11 native renderer, W5/F5 chunk 2 (PLAN.md W5 and F5, docs\DX11_DESIGN.md sections 0.69 and 0.70): the sun shadow
// map (IRemasterD3D11Ext version 12: SetShadowSettings, SetShadowFrame).
//
// Off (the default, RemasterShadowSettings.enabled 0) nothing here runs: SetShadowFrame refuses, no draw is repeated, the
// markers do nothing more, so the picture is the classic one by construction.
//
// On, the game calls SetShadowFrame at the start of each OPAQUE pass of the tactical view with the sun's direction, the map's
// classic shadow colour and the terrain's height range. The renderer then
//   1. fits an orthographic light box around the part of the camera's frustum between the terrain's lowest point and its
//      highest plus the casters' height (every receiver the camera sees and every caster that is drawn lie in it), and
//      clears the shadow map (R32, 4096 x 4096 by default);
//   2. repeats every caster draw of the pass right after it, depth-only, into the map (shaders/shadow.hlsl vs_caster /
//      vs_caster_trees): a triangle draw into the scene with depth test and depth write on, colour written, not blended
//      (alpha-tested draws keep only the texels that pass, from stage 0's texture), the fixed-function vertex path or the
//      ported Trees.vso, and the camera's view (so other cameras' scenes are left out). The vertex data are the draw's own,
//      still bound, so dynamic buffers and the DrawPrimitiveUP ring cannot have changed. The draw's state is put back
//      exactly afterwards (targets, viewport, shaders, rasteriser and depth state);
//   3. at OPAQUE's end multiplies the world drawn so far by the shadow term, sample by sample with MSAA (ps_apply_ms), from the
//      scene depth: water, translucent meshes, particles, the drawables' icon UI and the UI come later and are never darkened.
// The game leaves out the classic shadows the map replaces (the stencil volumes and the shadow decals of units and trees) only
// when SetShadowFrame returned TRUE.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "shadow_caster_vs.h"
#include "shadow_caster_trees_vs.h"
#include "shadow_caster_alpha_ps.h"
#include "shadow_full_vs.h"
#include "shadow_apply_ps.h"
#include "shadow_apply_ms_ps.h"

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

const float kDefaultDepthBias = 0.6f;	///< world units along the light
const float kDefaultNormalBias = 1.5f;	///< shadow-map texels along the receiver's normal
const float kDefaultSlopeBias = 2.0f;	///< the casters' slope-scaled depth bias
const float kDefaultCasterHeight = 200.0f;
const unsigned long long kTreesVsoHash = 0xED7AAC208626763Full;	///< Trees.vso (d3d8on11_legacy.cpp)

struct CasterConstants
{
	float worldLight[16];
	float alpha[4];	///< reference (0..1), D3DCMPFUNC, texture coordinate set, unused
};

struct ApplyConstants
{
	float invViewProj[16];
	float light[16];
	float vp[4];
	float depthMap[4];
	float camera[4];
	float sun[4];
	float shade[4];
	float flags[4];	// x: 1 = the terrain's depth was copied (t3 / t4): the terrain is not shadowed where it faces away from the sun
};

void Mul(const double a[16], const double b[16], double out[16])
{
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
		{
			double v = 0.0;
			for (int k = 0; k < 4; ++k)
				v += a[r * 4 + k] * b[k * 4 + c];
			out[r * 4 + c] = v;
		}
}

/// 4 x 4 inverse (Gauss-Jordan with partial pivoting); false when singular
bool Invert(const double m[16], double out[16])
{
	double a[4][8];
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 8; ++c)
			a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
	for (int c = 0; c < 4; ++c)
	{
		int pivot = c;
		for (int r = c + 1; r < 4; ++r)
			if (fabs(a[r][c]) > fabs(a[pivot][c]))
				pivot = r;
		if (fabs(a[pivot][c]) < 1e-30)
			return false;
		if (pivot != c)
			for (int k = 0; k < 8; ++k)
			{
				const double t = a[c][k];
				a[c][k] = a[pivot][k];
				a[pivot][k] = t;
			}
		const double inv = 1.0 / a[c][c];
		for (int k = 0; k < 8; ++k)
			a[c][k] *= inv;
		for (int r = 0; r < 4; ++r)
			if (r != c && a[r][c] != 0.0)
			{
				const double f = a[r][c];
				for (int k = 0; k < 8; ++k)
					a[r][k] -= f * a[c][k];
			}
	}
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			out[r * 4 + c] = a[r][c + 4];
	return true;
}

void ToDouble(const D3DMATRIX& m, double out[16])
{
	const float* f = &m._11;
	for (int i = 0; i < 16; ++i)
		out[i] = f[i];
}

struct V3
{
	double x, y, z;
};

V3 Sub(const V3& a, const V3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
V3 Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
double Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Normalised(const V3& a)
{
	const double l = sqrt(Dot(a, a));
	return l > 0.0 ? V3{ a.x / l, a.y / l, a.z / l } : V3{ 0.0, 0.0, 1.0 };
}

/// NDC (x, y, z) through the inverse view-projection to world space
V3 Unproject(const double inv[16], double x, double y, double z)
{
	const double in[4] = { x, y, z, 1.0 };
	double o[4] = {};
	for (int c = 0; c < 4; ++c)
		for (int k = 0; k < 4; ++k)
			o[c] += in[k] * inv[k * 4 + c];
	const double w = fabs(o[3]) > 1e-30 ? o[3] : 1e-30;
	return { o[0] / w, o[1] / w, o[2] / w };
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 12

BOOL NativeDevice8::SetShadowSettings(const RemasterShadowSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterShadowSettings))
	{
		++m_shadowSettingsRefused;
		LogOnce("shadow.settings.size", "SetShadowSettings: a wrong size was refused; the settings are unchanged");
		return FALSE;
	}
	bool reservedZero = true;
	for (UINT r : settings->reserved)
		reservedZero = reservedZero && r == 0;
	const UINT size = settings->mapSize;
	const bool sizeOk = size == 0 || size == 1024 || size == 2048 || size == 4096 || size == 8192;
	if (settings->enabled > 1 || !sizeOk || !(settings->darkness >= 0.0f && settings->darkness <= 1.5f) || !(settings->depthBias >= 0.0f && settings->depthBias <= 16.0f)
		|| !(settings->normalBias >= 0.0f && settings->normalBias <= 8.0f) || !(settings->slopeBias >= 0.0f && settings->slopeBias <= 16.0f) || settings->filter != 0
		|| !reservedZero)
	{
		++m_shadowSettingsRefused;
		LogOnce("shadow.settings.invalid", "SetShadowSettings: enabled %u, map %u, darkness %g, bias %g / %g / %g, filter %u refused (out of range: enabled 0 or 1, "
			"map 0 / 1024 / 2048 / 4096 / 8192, darkness 0..1.5, depth bias 0..16, normal bias 0..8, slope bias 0..16, filter 0, reserved 0); the settings are unchanged",
			settings->enabled, settings->mapSize, settings->darkness, settings->depthBias, settings->normalBias, settings->slopeBias, settings->filter);
		return FALSE;
	}
	if (settings->enabled != m_shadowSettings.enabled || settings->mapSize != m_shadowSettings.mapSize || settings->darkness != m_shadowSettings.darkness
		|| settings->depthBias != m_shadowSettings.depthBias || settings->normalBias != m_shadowSettings.normalBias || settings->slopeBias != m_shadowSettings.slopeBias)
		Log("D3D8on11: shadow settings: %s, map %u, darkness %g, depth bias %g, normal bias %g texels, slope bias %g", settings->enabled ? "on" : "off",
			size ? size : 4096u, settings->darkness, settings->depthBias > 0.0f ? settings->depthBias : kDefaultDepthBias,
			settings->normalBias > 0.0f ? settings->normalBias : kDefaultNormalBias, settings->slopeBias > 0.0f ? settings->slopeBias : kDefaultSlopeBias);
	const bool rasterChanged = settings->slopeBias != m_shadowSettings.slopeBias;
	m_shadowSettings = *settings;
	if (rasterChanged)
		SafeRelease(m_shadowCasterRS);	// made again with the new bias
	if (!m_shadowSettings.enabled)
		m_shadowArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetShadowFrame(const RemasterShadowFrame* frame)
{
	m_shadowArmed = false;
	if (!m_shadowSettings.enabled)
		return FALSE;
	if (!frame || frame->size != sizeof(RemasterShadowFrame))
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.size", "SetShadowFrame: a wrong size was refused; the classic shadows stay");
		return FALSE;
	}
	const char* why = nullptr;
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
		why = "the device is not ready";
	else if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth <= 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_OPAQUE)
		why = "not inside an Opaque pass of the World pass";
	else if (!m_sceneDepth || m_targetDepthResource != (ID3D11Resource*)m_sceneDepth)
		why = "the depth target is not the scene's depth buffer";
	else if (m_targetScaled)
		why = "a render scale (not supported yet)";
	else if (!(frame->sunDirection[2] > 0.0f) || !(frame->groundMaxZ >= frame->groundMinZ))
		why = "the sun is below the horizon or the height range is empty";
	if (why)
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.refused", "SetShadowFrame refused at present %llu: %s; the classic shadows stay for that pass (counted)", m_presents, why);
		return FALSE;
	}
	if (!EnsureShadowObjects())
	{
		++m_shadowRefused;
		return FALSE;
	}

	// The camera of this pass (applied inside WORLD before OPAQUE, as W2 found)
	const D3DMATRIX& view = Transform(D3DTS_VIEW);
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	double dv[16], dp[16], vp[16], inv[16], invView[16];
	ToDouble(view, dv);
	ToDouble(proj, dp);
	Mul(dv, dp, vp);
	if (!Invert(vp, inv) || !Invert(dv, invView))
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.singular", "SetShadowFrame: the camera's view-projection cannot be inverted (present %llu); the classic shadows stay", m_presents);
		return FALSE;
	}
	const V3 camera = { invView[12], invView[13], invView[14] };

	// The part of the frustum between the terrain's lowest point and the casters' top: its 12 edges clipped to that slab
	const double zLo = (double)frame->groundMinZ - 2.0;
	const double zHi = (double)frame->groundMaxZ + (frame->casterHeight > 0.0f ? (double)frame->casterHeight : (double)kDefaultCasterHeight);
	V3 corner[8];
	for (int i = 0; i < 8; ++i)
		corner[i] = Unproject(inv, (i & 1) ? 1.0 : -1.0, (i & 2) ? 1.0 : -1.0, (i & 4) ? 1.0 : 0.0);
	static const int edges[12][2] = { { 0, 1 }, { 2, 3 }, { 0, 2 }, { 1, 3 }, { 4, 5 }, { 6, 7 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
	V3 points[24];
	int count = 0;
	for (const auto& e : edges)
	{
		const V3 a = corner[e[0]], b = corner[e[1]];
		double t0 = 0.0, t1 = 1.0;
		const double dz = b.z - a.z;
		if (fabs(dz) < 1e-9)
		{
			if (a.z < zLo || a.z > zHi)
				continue;
		}
		else
		{
			double ta = (zLo - a.z) / dz, tb = (zHi - a.z) / dz;
			if (ta > tb)
			{
				const double t = ta;
				ta = tb;
				tb = t;
			}
			t0 = ta > t0 ? ta : t0;
			t1 = tb < t1 ? tb : t1;
			if (t0 > t1)
				continue;
		}
		points[count++] = { a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0, a.z + dz * t0 };
		points[count++] = { a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1, a.z + dz * t1 };
	}
	if (count < 3)
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.empty", "SetShadowFrame: the camera sees nothing between heights %g and %g (present %llu); the classic shadows stay", zLo, zHi, m_presents);
		return FALSE;
	}

	// The light's basis: f from the sun towards the ground, r and u across it
	const V3 sun = Normalised({ frame->sunDirection[0], frame->sunDirection[1], frame->sunDirection[2] });
	const V3 f = { -sun.x, -sun.y, -sun.z };
	const V3 upRef = fabs(f.z) > 0.99 ? V3{ 1.0, 0.0, 0.0 } : V3{ 0.0, 0.0, 1.0 };
	const V3 r = Normalised(Cross(upRef, f));
	const V3 u = Cross(f, r);
	double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30, z0 = 1e30, z1 = -1e30;
	for (int i = 0; i < count; ++i)
	{
		const double x = Dot(points[i], r), y = Dot(points[i], u), z = Dot(points[i], f);
		x0 = x < x0 ? x : x0;
		x1 = x > x1 ? x : x1;
		y0 = y < y0 ? y : y0;
		y1 = y > y1 ? y : y1;
		z0 = z < z0 ? z : z0;
		z1 = z > z1 ? z : z1;
	}
	x0 -= 2.0;
	x1 += 2.0;
	y0 -= 2.0;
	y1 += 2.0;
	z0 -= 10.0;
	z1 += 10.0;
	const double sx = 2.0 / (x1 - x0), sy = 2.0 / (y1 - y0), sz = 1.0 / (z1 - z0);
	const double light[16] =
	{
		sx * r.x, sy * u.x, sz * f.x, 0.0,
		sx * r.y, sy * u.y, sz * f.y, 0.0,
		sx * r.z, sy * u.z, sz * f.z, 0.0,
		-sx * x0 - 1.0, -sy * y0 - 1.0, -sz * z0, 1.0,
	};
	for (int i = 0; i < 16; ++i)
	{
		m_shadowLight[i] = (float)light[i];
		m_shadowInvViewProj[i] = (float)inv[i];
	}
	m_shadowCamera[0] = (float)camera.x;
	m_shadowCamera[1] = (float)camera.y;
	m_shadowCamera[2] = (float)camera.z;
	m_shadowSun[0] = (float)sun.x;
	m_shadowSun[1] = (float)sun.y;
	m_shadowSun[2] = (float)sun.z;
	const float darkness = m_shadowSettings.darkness;
	for (int c = 0; c < 3; ++c)
	{
		const float col = frame->shadowColor[c] < 0.0f ? 0.0f : frame->shadowColor[c] > 1.0f ? 1.0f : frame->shadowColor[c];
		float shade = darkness * (1.0f - col);
		m_shadowShade[c] = shade > 1.0f ? 1.0f : shade;
	}
	m_shadowZScale = (float)sz;
	const double wx = x1 - x0, wy = y1 - y0;
	m_shadowTexelWorld = (float)((wx > wy ? wx : wy) / (double)m_shadowMapSize);
	m_shadowView = view;
	m_shadowViewport = m_viewport;
	m_shadowCasterWorldSerial = ~0ull;
	m_shadowCasterKey = ~0ull;

	m_context->ClearDepthStencilView(m_shadowDSV, D3D11_CLEAR_DEPTH, 1.0f, 0);
	m_shadowArmed = true;
	++m_shadowFrames;
	NotePassEvent("shadow-frame");
	if (!m_shadowLoggedFirst)
	{
		m_shadowLoggedFirst = true;
		Log("D3D8on11: shadow map: first frame at present %llu: %ux%u, light box %.1f x %.1f x %.1f units (%.3f units per texel), sun (%.3f, %.3f, %.3f), "
			"heights %.1f..%.1f, camera (%.1f, %.1f, %.1f), %u sample(s)", m_presents, m_shadowMapSize, m_shadowMapSize, wx, wy, z1 - z0, m_shadowTexelWorld,
			sun.x, sun.y, sun.z, zLo, zHi, camera.x, camera.y, camera.z, m_sampleCount);
	}
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::ShadowAtMarker(RemasterPass pass, BOOL begin)
{
	if (!m_shadowArmed)
		return;
	if (pass == REMASTER_PASS_OPAQUE && !begin)
	{
		ShadowApply();
		m_shadowArmed = false;
		return;
	}
	if (!begin)
		m_shadowArmed = false;	// another pass ended first (a mismatch): nothing is applied
}

bool NativeDevice8::EnsureShadowObjects()
{
	if (m_shadowFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_shadowCasterVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_shadow_caster_vs, sizeof(g_shadow_caster_vs), nullptr, &m_shadowCasterVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_shadow_caster_trees_vs, sizeof(g_shadow_caster_trees_vs), nullptr, &m_shadowTreeVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_caster_alpha_ps, sizeof(g_shadow_caster_alpha_ps), nullptr, &m_shadowAlphaPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_shadow_full_vs, sizeof(g_shadow_full_vs), nullptr, &m_shadowFullVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_apply_ps, sizeof(g_shadow_apply_ps), nullptr, &m_shadowApplyPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_apply_ms_ps, sizeof(g_shadow_apply_ms_ps), nullptr, &m_shadowApplyMSPS);
		if (SUCCEEDED(hr))
		{
			what = "constant buffers";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(CasterConstants);
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_shadowCasterCB);
			if (SUCCEEDED(hr))
			{
				bd.ByteWidth = (sizeof(ApplyConstants) + 15) / 16 * 16;
				bd.Usage = D3D11_USAGE_DEFAULT;
				bd.CPUAccessFlags = 0;
				hr = m_device->CreateBuffer(&bd, nullptr, &m_shadowApplyCB);
			}
		}
		if (SUCCEEDED(hr))
		{
			what = "states";
			D3D11_DEPTH_STENCIL_DESC dd = {};
			dd.DepthEnable = TRUE;
			dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			hr = m_device->CreateDepthStencilState(&dd, &m_shadowCasterDS);
			if (SUCCEEDED(hr))
			{
				D3D11_SAMPLER_DESC sd = {};
				sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
				sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
				sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
				sd.MaxLOD = D3D11_FLOAT32_MAX;
				hr = m_device->CreateSamplerState(&sd, &m_shadowCmpSampler);
			}
			if (SUCCEEDED(hr))
			{
				D3D11_BLEND_DESC bd = {};
				bd.RenderTarget[0].BlendEnable = TRUE;
				bd.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR;
				bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
				bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
				bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
				bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = m_device->CreateBlendState(&bd, &m_shadowMultiply);
			}
		}
	}
	if (SUCCEEDED(hr) && !m_shadowCasterRS)
	{
		what = "rasteriser state";
		D3D11_RASTERIZER_DESC rd = {};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		rd.DepthBias = 0;
		rd.SlopeScaledDepthBias = m_shadowSettings.slopeBias > 0.0f ? m_shadowSettings.slopeBias : kDefaultSlopeBias;
		rd.DepthBiasClamp = 0.0f;
		rd.DepthClipEnable = FALSE;	// casters beyond the box's near side are flattened onto it, not lost
		hr = m_device->CreateRasterizerState(&rd, &m_shadowCasterRS);
	}
	const UINT size = m_shadowSettings.mapSize ? m_shadowSettings.mapSize : 4096u;
	if (SUCCEEDED(hr) && m_shadowMap && m_shadowMapSize != size)
	{
		SafeRelease(m_shadowSRV);
		SafeRelease(m_shadowDSV);
		SafeRelease(m_shadowMap);
	}
	if (SUCCEEDED(hr) && !m_shadowMap)
	{
		what = "shadow map";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = td.Height = size;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32_TYPELESS;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_shadowMap);
		if (SUCCEEDED(hr))
		{
			D3D11_DEPTH_STENCIL_VIEW_DESC dsd = {};
			dsd.Format = DXGI_FORMAT_D32_FLOAT;
			dsd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
			hr = m_device->CreateDepthStencilView(m_shadowMap, &dsd, &m_shadowDSV);
		}
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
			sd.Format = DXGI_FORMAT_R32_FLOAT;
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
			hr = m_device->CreateShaderResourceView(m_shadowMap, &sd, &m_shadowSRV);
		}
		if (SUCCEEDED(hr))
		{
			m_shadowMapSize = size;
			Log("D3D8on11: shadow map made: %ux%u R32, %.1f MB", size, size, (double)size * size * 4.0 / (1024.0 * 1024.0));
		}
	}
	if (SUCCEEDED(hr) && !m_shadowDepthSRV && m_sceneDepth)
	{
		what = "scene depth view";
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
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_shadowDepthSRV);
	}
	if (FAILED(hr) || !m_shadowDepthSRV)
	{
		LogOnce("shadow.create", "shadow map: the %s could not be created (hr 0x%08lX); the shadow map is off until the next Reset, the classic shadows stay",
			what ? what : "scene depth view", (unsigned long)hr);
		TraceNote("unsupported", "shadow.create", what ? what : "objects");
		ReleaseShadow();
		m_shadowFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ShadowCasterAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex)
{
	if (type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP)
	{
		++m_shadowSkipType;
		return;
	}
	const DWORD* rs = m_renderStates;
	const DWORD zfunc = rs[D3DRS_ZFUNC];
	if (!rs[D3DRS_ZENABLE] || !rs[D3DRS_ZWRITEENABLE] || !(rs[D3DRS_COLORWRITEENABLE] & 0xF) || (zfunc != D3DCMP_LESS && zfunc != D3DCMP_LESSEQUAL))
	{
		++m_shadowSkipState;
		return;
	}
	const bool alphaTest = rs[D3DRS_ALPHATESTENABLE] != 0 && m_bound.srv[0] != nullptr && (m_textureStageStates[0][D3DTSS_TEXCOORDINDEX] & 0xFFFF0000u) == 0
		&& rs[D3DRS_ALPHAFUNC] != D3DCMP_ALWAYS;
	if (rs[D3DRS_ALPHABLENDENABLE] && !alphaTest)
	{
		++m_shadowSkipBlend;
		return;
	}
	if (m_targetDepthResource != (ID3D11Resource*)m_sceneDepth || m_targetScaled)
	{
		++m_shadowSkipTarget;
		return;
	}
	bool tree = false;
	if (m_drawLegacyVS)
	{
		if (!m_drawLegacyVS->entry || m_drawLegacyVS->entry->hash != kTreesVsoHash)
		{
			++m_shadowSkipShader;
			return;
		}
		tree = true;
	}
	else if ((m_vertexShader & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW)
	{
		++m_shadowSkipShader;
		return;
	}
	if (memcmp(&Transform(D3DTS_VIEW), &m_shadowView, sizeof(D3DMATRIX)) != 0)
	{
		++m_shadowSkipView;
		return;
	}

	// The constants: world x light, the alpha test
	const UINT tcSet = m_textureStageStates[0][D3DTSS_TEXCOORDINDEX] & 7u;
	const unsigned long long key = alphaTest ? (1ull << 40) | ((unsigned long long)(rs[D3DRS_ALPHAREF] & 0xFF) << 16) | ((rs[D3DRS_ALPHAFUNC] & 0xF) << 4) | tcSet : 0ull;
	if (m_shadowCasterWorldSerial != m_worldSerial || m_shadowCasterKey != key)
	{
		double w[16], l[16], wl[16];
		ToDouble(Transform(D3DTS_WORLD), w);
		for (int i = 0; i < 16; ++i)
			l[i] = m_shadowLight[i];
		Mul(w, l, wl);
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (FAILED(m_context->Map(m_shadowCasterCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			LogOnce("shadow.cb.map", "shadow map: Map of the caster constants failed; that caster is left out");
			return;
		}
		CasterConstants* c = static_cast<CasterConstants*>(mapped.pData);
		for (int i = 0; i < 16; ++i)
			c->worldLight[i] = (float)wl[i];
		c->alpha[0] = (float)(rs[D3DRS_ALPHAREF] & 0xFF) / 255.0f;
		c->alpha[1] = (float)rs[D3DRS_ALPHAFUNC];
		c->alpha[2] = (float)tcSet;
		c->alpha[3] = 0.0f;
		m_context->Unmap(m_shadowCasterCB, 0);
		m_shadowCasterWorldSerial = m_worldSerial;
		m_shadowCasterKey = key;
	}

	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_shadowMapSize, (float)m_shadowMapSize, 0.0f, 1.0f };
	m_context->OMSetRenderTargets(0, nullptr, m_shadowDSV);
	m_context->RSSetViewports(1, &vp);
	m_context->RSSetState(m_shadowCasterRS);
	m_context->OMSetDepthStencilState(m_shadowCasterDS, 0);
	m_context->VSSetShader(tree ? m_shadowTreeVS : m_shadowCasterVS, nullptr, 0);
	m_context->VSSetConstantBuffers(6, 1, &m_shadowCasterCB);
	if (m_bound.gs)
		m_context->GSSetShader(nullptr, nullptr, 0);
	if (alphaTest)
	{
		m_context->PSSetShader(m_shadowAlphaPS, nullptr, 0);
		m_context->PSSetConstantBuffers(6, 1, &m_shadowCasterCB);
	}
	else
	{
		m_context->PSSetShader(nullptr, nullptr, 0);
	}
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	// The draw's own state back
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	m_context->RSSetViewports(1, &m_bound.viewport);
	m_context->RSSetState(m_bound.raster);
	m_context->OMSetDepthStencilState(m_bound.depth, m_bound.stencilRef);
	m_context->VSSetShader(m_bound.vs, nullptr, 0);
	if (m_bound.gs)
		m_context->GSSetShader(m_bound.gs, nullptr, 0);
	m_context->PSSetShader(m_bound.ps, nullptr, 0);
	++m_shadowCasters;
	if (alphaTest)
		++m_shadowAlphaCasters;
	if (tree)
		++m_shadowTreeCasters;
}

// TERRAIN's end (only with the shadows on): the depth buffer then holds the terrain alone. The receivers compare it with
// the depth at OPAQUE's end: where nothing was drawn over the terrain the pixel is terrain, whose faces turned away from
// the sun are left to its own (smooth, per vertex) lighting; buildings and units are shadowed there as the classic
// volumes shadow them. A failure leaves every pixel shadowed by the one rule (logged once).
void NativeDevice8::ShadowTerrainAtMarker()
{
	m_shadowTerrainValid = false;
	if (m_shadowTerrainFailed || m_lost || !m_context || m_nativeDrawActive || !m_sceneDepth || m_targetDepthResource != (ID3D11Resource*)m_sceneDepth
		|| m_targetScaled)
		return;
	if (!m_shadowTerrainDepth)
	{
		D3D11_TEXTURE2D_DESC td = {};
		m_sceneDepth->GetDesc(&td);
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.CPUAccessFlags = 0;
		td.MiscFlags = 0;
		HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_shadowTerrainDepth);
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
			sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			if (td.SampleDesc.Count > 1)
				sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
			else
			{
				sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				sd.Texture2D.MipLevels = 1;
			}
			hr = m_device->CreateShaderResourceView(m_shadowTerrainDepth, &sd, &m_shadowTerrainSRV);
		}
		if (FAILED(hr) || !m_shadowTerrainSRV)
		{
			LogOnce("shadow.terrain", "shadow map: the terrain depth copy could not be made (hr 0x%08lX); terrain facing away from the sun is shadowed too",
				(unsigned long)hr);
			SafeRelease(m_shadowTerrainSRV);
			SafeRelease(m_shadowTerrainDepth);
			m_shadowTerrainFailed = true;
			return;
		}
	}
	m_context->CopyResource(m_shadowTerrainDepth, m_sceneDepth);
	m_shadowTerrainValid = true;
	++m_shadowTerrainCopies;
}

void NativeDevice8::ShadowApply()
{
	if (m_lost || !m_context || m_nativeDrawActive || !m_targetRTV || m_targetDepthResource != (ID3D11Resource*)m_sceneDepth || m_targetScaled || !m_shadowDepthSRV)
	{
		++m_shadowApplySkipped;
		LogOnce("shadow.apply.skipped", "shadow map: Opaque ended with another target or depth buffer than it began with (present %llu); not applied (counted)",
			m_presents);
		return;
	}
	ApplyConstants c = {};
	memcpy(c.invViewProj, m_shadowInvViewProj, sizeof(c.invViewProj));
	memcpy(c.light, m_shadowLight, sizeof(c.light));
	const D3DVIEWPORT8& v = m_shadowViewport;
	const float vw = v.Width ? (float)v.Width : 1.0f, vh = v.Height ? (float)v.Height : 1.0f;
	c.vp[0] = (float)v.X;
	c.vp[1] = (float)v.Y;
	c.vp[2] = 2.0f / vw;
	c.vp[3] = 2.0f / vh;
	c.depthMap[0] = v.MinZ;
	c.depthMap[1] = v.MaxZ > v.MinZ ? 1.0f / (v.MaxZ - v.MinZ) : 1.0f;
	c.depthMap[2] = 1.0f / vw;	// the vertex stage's D3D9 half-pixel offset (shaders/ff.hlsl g_pixelOffset)
	c.depthMap[3] = -1.0f / vh;
	c.camera[0] = m_shadowCamera[0];
	c.camera[1] = m_shadowCamera[1];
	c.camera[2] = m_shadowCamera[2];
	const bool debugView = m_debugView == REMASTER_DEBUG_VIEW_SHADOW;
	c.camera[3] = debugView ? 1.0f : 0.0f;
	c.sun[0] = m_shadowSun[0];
	c.sun[1] = m_shadowSun[1];
	c.sun[2] = m_shadowSun[2];
	c.sun[3] = (m_shadowSettings.normalBias > 0.0f ? m_shadowSettings.normalBias : kDefaultNormalBias) * m_shadowTexelWorld;
	c.shade[0] = m_shadowShade[0];
	c.shade[1] = m_shadowShade[1];
	c.shade[2] = m_shadowShade[2];
	c.flags[0] = m_shadowTerrainValid && m_shadowTerrainSRV ? 1.0f : 0.0f;
	c.shade[3] = (m_shadowSettings.depthBias > 0.0f ? m_shadowSettings.depthBias : kDefaultDepthBias) * m_shadowZScale;
	m_context->UpdateSubresource(m_shadowApplyCB, 0, nullptr, &c, 0, 0);

	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* nulls[16] = {};
	m_context->PSSetShaderResources(0, 16, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read below
	const D3D11_VIEWPORT vp = { (float)v.X, (float)v.Y, vw, vh, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_shadowFullVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ms ? m_shadowApplyMSPS : m_shadowApplyPS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_shadowApplyCB);
	ID3D11ShaderResourceView* terrain = c.flags[0] > 0.5f ? m_shadowTerrainSRV : nullptr;
	ID3D11ShaderResourceView* srvs[5] = { m_shadowSRV, ms ? m_shadowDepthSRV : nullptr, ms ? nullptr : m_shadowDepthSRV,
		ms ? terrain : nullptr, ms ? nullptr : terrain };
	m_context->PSSetShaderResources(0, 5, srvs);
	m_context->PSSetSamplers(0, 1, &m_shadowCmpSampler);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(debugView ? nullptr : m_shadowMultiply, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 5, nulls);
	m_shadowTerrainValid = false;
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_shadowApplies;
	NotePassEvent("shadow-apply");
}

void NativeDevice8::ReleaseShadow()
{
	m_shadowArmed = false;
	SafeRelease(m_shadowDepthSRV);
	SafeRelease(m_shadowTerrainSRV);
	SafeRelease(m_shadowTerrainDepth);
	m_shadowTerrainValid = false;
	m_shadowTerrainFailed = false;
	SafeRelease(m_shadowSRV);
	SafeRelease(m_shadowDSV);
	SafeRelease(m_shadowMap);
	m_shadowMapSize = 0;
	SafeRelease(m_shadowCasterVS);
	SafeRelease(m_shadowTreeVS);
	SafeRelease(m_shadowAlphaPS);
	SafeRelease(m_shadowFullVS);
	SafeRelease(m_shadowApplyPS);
	SafeRelease(m_shadowApplyMSPS);
	SafeRelease(m_shadowCasterCB);
	SafeRelease(m_shadowApplyCB);
	SafeRelease(m_shadowCasterRS);
	SafeRelease(m_shadowCasterDS);
	SafeRelease(m_shadowCmpSampler);
	SafeRelease(m_shadowMultiply);
	m_shadowFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogShadowSummary()
{
	if (!m_shadowSettings.enabled && !m_shadowFrames && !m_shadowSettingsRefused)
		return;
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s, map %u: %llu frames armed, %llu applied (%llu skipped), %llu refused; %llu caster draws (%llu alpha-tested, %llu trees); "
		"left out: %llu by depth/colour state, %llu blended, %llu other vertex shaders or XYZRHW, %llu other views, %llu not triangles, %llu other targets; "
		"%llu terrain depth copies; %llu settings refused%s", m_shadowSettings.enabled ? "on" : "off", m_shadowMapSize, m_shadowFrames, m_shadowApplies, m_shadowApplySkipped,
		m_shadowRefused, m_shadowCasters, m_shadowAlphaCasters, m_shadowTreeCasters, m_shadowSkipState, m_shadowSkipBlend, m_shadowSkipShader,
		m_shadowSkipView, m_shadowSkipType, m_shadowSkipTarget, m_shadowTerrainCopies, m_shadowSettingsRefused, m_shadowFailed ? ", its objects failed" : "");
	Log("D3D8on11: shadow map: %s", buf);
	TraceNote("device", "shadow", buf);
}

} // namespace d3d8on11
