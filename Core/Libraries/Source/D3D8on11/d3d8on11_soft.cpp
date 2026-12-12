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


// D3D8on11 native renderer, F6 (soft particles, docs\DX11_DESIGN.md section 0.76): smoke, dust, fire and other particles fade
// out where they meet the terrain and models, instead of being cut by a hard line.
//
// The game marks its particle draws (SetSoftParticleClass) and arms each PARTICLES pass (SetSoftParticleFrame). At the first
// marked draw that qualifies (SoftDrawKind), the scene's depth buffer as it is at that moment (terrain, opaque models, the
// alpha-tested particles already drawn) is turned into a single-sample R32G32_FLOAT texture of view-space depth: the closest
// and the farthest of the pixel's samples (SoftResolve, shaders\softparticle.hlsl). The draw then gets a variant of the
// fixed-function pixel shader (ps_main_soft*, shaders\ff.hlsl) that fades its output by the distance between the particle
// and the scene behind it, in a way that suits its blend, so the blend leaves the pixel unchanged where the fade is 0 and
// gives exactly the classic result where it is 1. Nothing else of the draw changes: blend, depth and stencil state, vertex
// buffers, topology and draw order are the classic ones.
//
// With the settings off (the default) SetSoftParticleFrame refuses every pass, so PrepareDraw's whole cost is one test of
// m_softArmed and the picture is the classic one by construction.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "softparticle_vs.h"
#include "softparticle_resolve_ps.h"
#include "softparticle_resolve_ms_ps.h"
#include "softparticle_debug_ps.h"
#include "ff_ps_soft.h"
#include "ff_ps_soft1.h"
#include "ff_ps_soft2.h"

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

/// t20 and b7 are free in the fixed-function pixel shader (t0-t15 stages, t16-t19 and b5 W3c's fix-up, b6 the shadow caster).
const UINT SOFT_DEPTH_SLOT = 20;
const UINT SOFT_CONSTANT_SLOT = 7;

/// Reasons a marked draw is not softened (summary line)
enum SoftRefusal
{
	SOFT_REFUSE_CLASS = 0,	///< its class is not in the settings' classes
	SOFT_REFUSE_PASS,	///< not drawn inside PARTICLES (the innermost pass)
	SOFT_REFUSE_SHADER,	///< a ported D3D8 vertex or pixel shader, pre-transformed vertices or a point list
	SOFT_REFUSE_TARGET,	///< the depth target is not the scene's depth buffer (another render target, the scaled world)
	SOFT_REFUSE_STATE,	///< not blended, no depth test, depth writes on, alpha test on, or a blend operation other than ADD
	SOFT_REFUSE_BLEND,	///< blend factors no fade can scale exactly
	SOFT_REFUSE_DEPTH,	///< the depth could not be made
	SOFT_REFUSE_RESOLVEONLY,	///< testing aid resolveonly: the depth is made, nothing is softened
	SOFT_REFUSE_COUNT
};
const char* const s_softRefusalNames[SOFT_REFUSE_COUNT] = { "class off", "outside Particles", "shader or vertex type", "other depth target",
	"render state", "blend", "no depth", "resolveonly" };

struct SoftResolveConstants
{
	float proj[4];	///< _33, _34, _43, _44
	float viewport[4];	///< MinZ, 1 / (MaxZ - MinZ), samples, 0
	float range[4];	///< near, far, debug-view contrast, band spacing
	float centre[4];	///< the debug view's reference pixel (the screen centre)
};

float SoftLinearise(const D3DMATRIX& p, float ndc)
{
	const float den = ndc * p._34 - p._33;
	if (den == 0.0f)
		return 0.0f;
	return fabsf((p._43 - ndc * p._44) / den);
}

bool InRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 16

BOOL NativeDevice8::SetSoftParticleSettings(const RemasterSoftParticleSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterSoftParticleSettings))
	{
		LogOnce("soft.settings.size", "SetSoftParticleSettings: wrong size %u (expected %u); the settings are unchanged", settings ? settings->size : 0u,
			(unsigned)sizeof(RemasterSoftParticleSettings));
		return FALSE;
	}
	const RemasterSoftParticleSettings& s = *settings;
	bool reservedZero = true;
	for (UINT r : s.reserved)
		reservedZero = reservedZero && r == 0;
	const bool ok = s.enabled <= 2u && InRange(s.fade, 0.05f, 4.0f) && InRange(s.minDistance, 0.1f, 100.0f) && InRange(s.maxDistance, s.minDistance, 400.0f)
		&& (s.constDistance == 0.0f || InRange(s.constDistance, 0.1f, 400.0f)) && InRange(s.streakDistance, 0.1f, 400.0f)
		&& s.curve < (UINT)REMASTER_SOFT_CURVE_COUNT && s.depthRule < (UINT)REMASTER_SOFT_DEPTH_RULE_COUNT
		&& (s.classes & ~((1u << REMASTER_SOFT_BILLBOARD) | (1u << REMASTER_SOFT_STREAK) | (1u << REMASTER_SOFT_VOLUME))) == 0 && InRange(s.glowFloor, 0.0f, 1.0f)
		&& reservedZero;
	if (!ok)
	{
		LogOnce("soft.settings.invalid", "SetSoftParticleSettings: refused (enabled %u, fade %g, distance %g..%g, constant %g, streaks %g, curve %u, depth rule %u, "
			"classes 0x%X, glow floor %g); the settings are unchanged", s.enabled, (double)s.fade, (double)s.minDistance, (double)s.maxDistance,
			(double)s.constDistance, (double)s.streakDistance, s.curve, s.depthRule, s.classes, (double)s.glowFloor);
		return FALSE;
	}
	if (memcmp(&s, &m_softSettings, sizeof(s)) != 0)
	{
		static const char* const curves[REMASTER_SOFT_CURVE_COUNT] = { "linear", "smooth", "contrast" };
		static const char* const rules[REMASTER_SOFT_DEPTH_RULE_COUNT] = { "min/max", "closest", "farthest" };
		Log("D3D8on11: soft particles: %s, fade %g of the size (%g..%g units)%s, streaks %g units, curve %s, MSAA depth %s, classes%s%s%s",
			s.enabled == 0 ? "off" : s.enabled == 2 ? "resolveonly (testing aid: the depth is made, nothing is softened)" : "on", (double)s.fade,
			(double)s.minDistance, (double)s.maxDistance, s.constDistance > 0.0f ? ", constant length (testing aid)" : "", (double)s.streakDistance,
			curves[s.curve], rules[s.depthRule], (s.classes & (1u << REMASTER_SOFT_BILLBOARD)) ? " billboards" : "",
			(s.classes & (1u << REMASTER_SOFT_STREAK)) ? " streaks" : "", (s.classes & (1u << REMASTER_SOFT_VOLUME)) ? " volumes" : "");
		if (s.constDistance > 0.0f)
			Log("D3D8on11: soft particles: constant fade length %g units (testing aid)", (double)s.constDistance);
		m_softSettings = s;
		m_softUploadedValid = false;
	}
	if (!s.enabled)
		m_softArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetSoftParticleFrame(BOOL armed)
{
	m_softArmed = false;
	m_softResolved = false;
	if (!armed)
		return FALSE;
	if (!m_softSettings.enabled || m_softFailed)
	{
		++m_softFramesRefused;
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_PARTICLES)
	{
		++m_softFramesRefused;
		LogOnce("soft.frame.pass", "SetSoftParticleFrame outside a Particles pass inside World (present %llu); nothing is softened in it", m_presents);
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
	{
		++m_softFramesRefused;
		return FALSE;
	}
	m_softArmed = true;
	++m_softFrames;
	return TRUE;
}

BOOL NativeDevice8::SetSoftParticleClass(UINT cls)
{
	if (cls >= (UINT)REMASTER_SOFT_CLASS_COUNT)
	{
		LogOnce("soft.class", "SetSoftParticleClass(%u): unknown class (ignored)", cls);
		return FALSE;
	}
	m_softClass = cls;
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes and the draws

void NativeDevice8::SoftAtMarker(RemasterPass pass, BOOL begin)
{
	if (begin)
		return;
	if (pass == REMASTER_PASS_PARTICLES || pass == REMASTER_PASS_WORLD)
	{
		if (m_softArmed && m_softResolved && m_context)
		{
			ID3D11ShaderResourceView* none = nullptr;
			m_context->PSSetShaderResources(SOFT_DEPTH_SLOT, 1, &none);
		}
		m_softArmed = false;
		m_softResolved = false;
	}
	if (pass == REMASTER_PASS_WORLD && m_debugView == REMASTER_DEBUG_VIEW_SOFT_DEPTH)
	{
		if (m_softDepthFrame != m_presents || !m_softDepthSRV || !m_softDebugPS || m_lost || !m_drawReady || m_nativeDrawActive || m_renderTarget != m_backBuffer
			|| !m_targetRTV || m_targetScaled)
			return;
		MsaaRunClose();
		m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);
		const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
		m_context->IASetInputLayout(nullptr);
		m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		m_context->VSSetShader(m_softVS, nullptr, 0);
		m_context->GSSetShader(nullptr, nullptr, 0);
		m_context->PSSetShader(m_softDebugPS, nullptr, 0);
		m_context->PSSetConstantBuffers(0, 1, &m_softResolveConstants);
		m_context->PSSetShaderResources(2, 1, &m_softDepthSRV);
		m_context->RSSetState(nullptr);
		m_context->RSSetViewports(1, &vp);
		m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		m_context->OMSetDepthStencilState(nullptr, 0);
		m_context->Draw(3, 0);
		ID3D11ShaderResourceView* none = nullptr;
		m_context->PSSetShaderResources(2, 1, &none);
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
		InvalidateBoundState();
		++m_softDebugDraws;
		NotePassEvent("soft-debug-view");
	}
}

UINT NativeDevice8::SoftDrawKind(D3DPRIMITIVETYPE type, DWORD fvf, bool legacy)
{
	// Only called while armed with a class set (PrepareDraw tests both first).
	UINT reason = SOFT_REFUSE_COUNT;
	UINT kind = 0;
	const DWORD* rs = m_renderStates;
	if (!(m_softSettings.classes & (1u << m_softClass)))
		reason = SOFT_REFUSE_CLASS;
	else if (m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_PARTICLES || m_nativeDrawActive)
		reason = SOFT_REFUSE_PASS;
	else if (legacy || (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW || type == D3DPT_POINTLIST)
		reason = SOFT_REFUSE_SHADER;
	else if (!BoundSceneDepth() || !m_targetDSV)	// rscale: the automatic depth buffer, or the scaled world's own
		reason = SOFT_REFUSE_TARGET;
	else if (!rs[D3DRS_ALPHABLENDENABLE] || rs[D3DRS_ZENABLE] == D3DZB_FALSE || rs[D3DRS_ZWRITEENABLE] || rs[D3DRS_ALPHATESTENABLE]
		|| (rs[D3DRS_BLENDOP] != D3DBLENDOP_ADD && rs[D3DRS_BLENDOP] != 0))
		reason = SOFT_REFUSE_STATE;
	else
	{
		const DWORD src = rs[D3DRS_SRCBLEND], dst = rs[D3DRS_DESTBLEND];
		if (src == D3DBLEND_ONE && (dst == D3DBLEND_ONE || dst == D3DBLEND_INVSRCCOLOR || dst == D3DBLEND_INVSRCALPHA))
			kind = 1;	// additive, screen, glow plus cover (premultiplied; new fire): rgba x f
		else if (src == D3DBLEND_SRCALPHA && dst == D3DBLEND_INVSRCALPHA)
			kind = 2;	// alpha: alpha x f
		else if (src == D3DBLEND_SRCALPHA && dst == D3DBLEND_ONE)
			kind = 3;	// additive alpha: alpha x f
		else if ((src == D3DBLEND_ZERO && dst == D3DBLEND_SRCCOLOR) || (src == D3DBLEND_DESTCOLOR && dst == D3DBLEND_ZERO))
			kind = 4;	// multiply: towards 1
		else if (src == D3DBLEND_DESTCOLOR && dst == D3DBLEND_SRCCOLOR)
			kind = 5;	// 2x modulate: towards 0.5
		if (!kind)
		{
			reason = SOFT_REFUSE_BLEND;
			char key[48];
			snprintf(key, sizeof(key), "soft.blend.%lu.%lu", (unsigned long)src, (unsigned long)dst);
			LogOnce(key, "soft particles: a marked draw with SRCBLEND %lu, DESTBLEND %lu is not softened (no exact fade for that blend)", (unsigned long)src,
				(unsigned long)dst);
		}
		else if (!m_softResolved)
		{
			SoftResolve();
			if (!m_softResolved)
			{
				reason = SOFT_REFUSE_DEPTH;
				kind = 0;
			}
		}
		if (kind && m_softSettings.enabled == 2u)
		{
			reason = SOFT_REFUSE_RESOLVEONLY;
			kind = 0;
		}
	}
	if (!kind)
	{
		++m_softRefused[reason < SOFT_REFUSE_COUNT ? reason : SOFT_REFUSE_STATE];
		return 0;
	}
	++m_softDraws;
	return kind;
}

void NativeDevice8::SoftBind(UINT kind)
{
	float c[12];
	c[0] = m_softSettings.fade;
	c[1] = m_softSettings.minDistance;
	c[2] = m_softSettings.maxDistance;
	c[3] = m_softSettings.constDistance;
	c[4] = m_softViewScale;
	c[5] = m_softSettings.streakDistance;
	c[6] = m_softSettings.glowFloor;
	c[7] = 0.0f;
	const UINT mode[4] = { kind, m_softSettings.curve, m_softSettings.depthRule,
		m_softClass | (m_debugView == REMASTER_DEBUG_VIEW_SOFT_FADE ? 0x100u : 0u) };
	memcpy(&c[8], mode, sizeof(mode));
	if (!m_softUploadedValid || memcmp(c, m_softUploaded, sizeof(c)) != 0)
	{
		m_context->UpdateSubresource(m_softConstants, 0, nullptr, c, 0, 0);
		memcpy(m_softUploaded, c, sizeof(c));
		m_softUploadedValid = true;
	}
	m_context->PSSetConstantBuffers(SOFT_CONSTANT_SLOT, 1, &m_softConstants);
	m_context->PSSetShaderResources(SOFT_DEPTH_SLOT, 1, &m_softDepthSRV);
}

bool NativeDevice8::SoftEnsureObjects()
{
	if (m_softFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_softVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_softparticle_vs, sizeof(g_softparticle_vs), nullptr, &m_softVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_softparticle_resolve_ps, sizeof(g_softparticle_resolve_ps), nullptr, &m_softResolvePS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_softparticle_resolve_ms_ps, sizeof(g_softparticle_resolve_ms_ps), nullptr, &m_softResolveMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_softparticle_debug_ps, sizeof(g_softparticle_debug_ps), nullptr, &m_softDebugPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_ff_ps_soft, sizeof(g_ff_ps_soft), nullptr, &m_ffPSSoft);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_ff_ps_soft1, sizeof(g_ff_ps_soft1), nullptr, &m_ffPSSoft1);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_ff_ps_soft2, sizeof(g_ff_ps_soft2), nullptr, &m_ffPSSoft2);
		if (SUCCEEDED(hr))
		{
			what = "constant buffers";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(SoftResolveConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_softResolveConstants);
			if (SUCCEEDED(hr))
			{
				bd.ByteWidth = sizeof(m_softUploaded);
				hr = m_device->CreateBuffer(&bd, nullptr, &m_softConstants);
			}
			m_softUploadedValid = false;
		}
	}
	if (SUCCEEDED(hr) && !m_softSceneSRV && m_sceneDepth)
	{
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
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_softSceneSRV);
	}
	// rscale: the view-space depth has the size of the target the particles are drawn into (the scaled world's with a render
	// scale); made again when that changes
	const UINT depthWidth = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth;
	const UINT depthHeight = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	if (SUCCEEDED(hr) && m_softDepth)
	{
		D3D11_TEXTURE2D_DESC have = {};
		m_softDepth->GetDesc(&have);
		if (have.Width != depthWidth || have.Height != depthHeight)
		{
			SafeRelease(m_softDepthSRV);
			SafeRelease(m_softDepthRTV);
			SafeRelease(m_softDepth);
		}
	}
	if (SUCCEEDED(hr) && !m_softDepth)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = depthWidth;
		td.Height = depthHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32G32_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		what = "depth texture";
		hr = m_device->CreateTexture2D(&td, nullptr, &m_softDepth);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_softDepth, nullptr, &m_softDepthRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_softDepth, nullptr, &m_softDepthSRV);
	}
	if (FAILED(hr) || !m_softSceneSRV)
	{
		Log("D3D8on11: soft particles: the %s could not be created (hr 0x%08lX%s); nothing is softened until the next Reset", what ? what : "depth view",
			(unsigned long)hr, m_sceneDepth ? "" : ", no automatic depth buffer");
		TraceNote("unsupported", "soft.create", what ? what : "depth view");
		ReleaseSoft();
		m_softFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::SoftResolve()
{
	if (!SoftEnsureObjects())
		return;
	MsaaRunClose();
	const D3DMATRIX& p = Transform(D3DTS_PROJECTION);
	if (p._34 == 0.0f)
	{
		LogOnce("soft.projection", "soft particles: the projection is not a perspective one (_34 0) at the first soft draw (present %llu); nothing is softened in that pass",
			m_presents);
		return;
	}
	SoftResolveConstants c = {};
	c.proj[0] = p._33;
	c.proj[1] = p._34;
	c.proj[2] = p._43;
	c.proj[3] = p._44;
	const float minZ = m_viewport.MinZ, maxZ = m_viewport.MaxZ;
	c.viewport[0] = minZ;
	c.viewport[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.viewport[2] = (float)m_sampleCount;
	m_softNear = SoftLinearise(p, 0.0f);
	m_softFar = SoftLinearise(p, 1.0f);
	const float nearZ = m_softNear > 1e-4f ? m_softNear : 1e-4f;
	c.range[0] = nearZ;
	c.range[1] = m_softFar > nearZ ? m_softFar : nearZ;
	c.range[2] = 3.0f;
	c.range[3] = 50.0f;
	// rscale: inside the scaled world the depth and the particles' pixels are the scaled world's
	const UINT width = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth, height = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	const double sx = m_targetScaled ? (double)m_worldScaledWidth / m_pp.BackBufferWidth : 1.0, sy = m_targetScaled ? (double)m_worldScaledHeight / m_pp.BackBufferHeight : 1.0;
	c.centre[0] = (float)(width / 2);
	c.centre[1] = (float)(height / 2);
	m_context->UpdateSubresource(m_softResolveConstants, 0, nullptr, &c, 0, 0);
	// World units per pixel per unit of depth: a pixel at view depth z covers 2z / (P11 W) by 2z / (P22 H) units.
	const double area = (double)p._11 * (double)p._22 * (double)m_viewport.Width * (double)m_viewport.Height * sx * sy;
	m_softViewScale = area > 0.0 ? (float)(2.0 / sqrt(area)) : 0.0f;
	if (area <= 0.0)
		LogOnce("soft.viewscale", "soft particles: projection _11 %g _22 %g gives no pixel size; the size-aware fade uses the shortest length", p._11, p._22);

	ID3D11ShaderResourceView* none = nullptr;
	m_context->PSSetShaderResources(SOFT_DEPTH_SLOT, 1, &none);
	m_context->OMSetRenderTargets(1, &m_softDepthRTV, nullptr);
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
	const bool ms = m_sampleCount > 1;
	const UINT slot = ms ? 0 : 1;
	ID3D11ShaderResourceView* sceneSRV = m_targetScaled ? m_worldDepthSRV : m_softSceneSRV;
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_softVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ms ? m_softResolveMSPS : m_softResolvePS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_softResolveConstants);
	m_context->PSSetShaderResources(slot, 1, &sceneSRV);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(slot, 1, &none);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();

	m_softResolved = true;
	m_softDepthFrame = m_presents;
	++m_softResolves;
	NotePassEvent("soft-resolve");
	if (m_softResolves == 1)
		Log("D3D8on11: soft particles: first depth at present %llu: %ux%u, %u sample(s)%s, near %.4g, far %.4g, %.4g units per pixel per unit of depth",
			m_presents, width, height, m_sampleCount, ms ? " (closest and farthest)" : "", m_softNear, m_softFar,
			(double)m_softViewScale);
}

void NativeDevice8::ReleaseSoft()
{
	SafeRelease(m_softSceneSRV);
	SafeRelease(m_softDepthSRV);
	SafeRelease(m_softDepthRTV);
	SafeRelease(m_softDepth);
	SafeRelease(m_softVS);
	SafeRelease(m_softResolvePS);
	SafeRelease(m_softResolveMSPS);
	SafeRelease(m_softDebugPS);
	SafeRelease(m_ffPSSoft);
	SafeRelease(m_ffPSSoft1);
	SafeRelease(m_ffPSSoft2);
	SafeRelease(m_softResolveConstants);
	SafeRelease(m_softConstants);
	m_softUploadedValid = false;
	m_softArmed = false;
	m_softResolved = false;
	m_softDepthFrame = ~0ull;
	m_softFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogSoftSummary()
{
	if (!m_softSettings.enabled && !m_softFrames && !m_softFramesRefused)
		return;
	char refused[512] = "";
	for (int i = 0; i < SOFT_REFUSE_COUNT; ++i)
	{
		if (!m_softRefused[i])
			continue;
		char part[64];
		snprintf(part, sizeof(part), "%s%s %llu", refused[0] ? ", " : "", s_softRefusalNames[i], m_softRefused[i]);
		strncat(refused, part, sizeof(refused) - strlen(refused) - 1);
	}
	char buf[768];
	snprintf(buf, sizeof(buf), "%llu armed passes (%llu refused), %llu depth resolves, %llu soft draws; marked draws not softened: %s; %llu debug-view draws",
		m_softFrames, m_softFramesRefused, m_softResolves, m_softDraws, refused[0] ? refused : "none", m_softDebugDraws);
	Log("D3D8on11: soft particles: %s", buf);
	TraceNote("device", "softparticles", buf);
}

} // namespace d3d8on11
