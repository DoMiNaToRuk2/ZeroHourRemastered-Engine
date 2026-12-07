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


// D3D8on11 native renderer, F9 (temporal anti-aliasing, docs\plans\F9-TAA.md, approach A "opaque TAA"): the opaque world is
// drawn each frame from a slightly different sub-pixel position and blended with the previous frames, each moved to where it
// belongs now, so alpha-tested leaves and fences, thin poles, shadow edges and sparkle on metal stop crawling.
//
// The game arms each World pass at TERRAIN's begin (SetTaaFrame). From then until TRANSLUCENT begins, PrepareDraw moves every
// projected draw into the world's target with the scene's depth buffer by this frame's jitter through the D3D11 viewport only.
// At TRANSLUCENT's begin (TaaRun):
//   1. the world's colour is resolved as Present resolves it (or copied without MSAA) into a single-sample input;
//   2. the closest device depth of each pixel is kept (R32_FLOAT, ping-pong with the previous frame's);
//   3. one full-screen pass reprojects each pixel from its depth with the previous frame's view-projection (camera motion),
//      throws away history that was off screen or behind another surface (the previous depth), clips the rest to the current
//      3x3 neighbourhood's colours and blends (shaders\taa.hlsl ps_blend) into the new history;
//   4. the history is written back into the world's target, colour only, inside the 3D view's viewport, with the sharpen.
// Translucent meshes, particles, smoke and fire, the health bars, text and the UI are drawn afterwards on the result without
// jitter, so they never enter the history and never smear.
//
// Chunk 2 scope (this file's first version): camera motion only. Moving objects get no motion vectors yet (chunk 3): their
// history is clipped to the neighbourhood, and where it falls behind another surface it is thrown away.
//
// With the settings off (the default) SetTaaFrame refuses every frame, so the whole cost is one test in MarkPass and one in
// PrepareDraw, and the picture is the classic one by construction.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "taa_vs.h"
#include "taa_depth_ps.h"
#include "taa_depth_ms_ps.h"
#include "taa_blend_ps.h"
#include "taa_write_ps.h"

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

bool InRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

/// The radical inverse of i in base b (the Halton sequence), in [0, 1)
double Halton(UINT i, UINT b)
{
	double f = 1.0, r = 0.0;
	while (i > 0)
	{
		f /= (double)b;
		r += f * (double)(i % b);
		i /= b;
	}
	return r;
}

void ToDouble(const D3DMATRIX& m, double* d)
{
	const float* f = &m._11;
	for (int i = 0; i < 16; ++i)
		d[i] = (double)f[i];
}

/// r = a x b (row-major, row vectors: v' = v a b)
void Mul(const double* a, const double* b, double* r)
{
	for (int i = 0; i < 4; ++i)
	{
		for (int j = 0; j < 4; ++j)
		{
			double s = 0.0;
			for (int k = 0; k < 4; ++k)
				s += a[i * 4 + k] * b[k * 4 + j];
			r[i * 4 + j] = s;
		}
	}
}

/// Gauss-Jordan with partial pivoting; false for a singular matrix
bool Invert(const double* m, double* inv)
{
	double a[4][8];
	for (int i = 0; i < 4; ++i)
	{
		for (int j = 0; j < 4; ++j)
		{
			a[i][j] = m[i * 4 + j];
			a[i][j + 4] = i == j ? 1.0 : 0.0;
		}
	}
	for (int c = 0; c < 4; ++c)
	{
		int pivot = c;
		for (int r = c + 1; r < 4; ++r)
			if (fabs(a[r][c]) > fabs(a[pivot][c]))
				pivot = r;
		if (fabs(a[pivot][c]) < 1e-300)
			return false;
		if (pivot != c)
			for (int j = 0; j < 8; ++j)
			{
				const double t = a[c][j];
				a[c][j] = a[pivot][j];
				a[pivot][j] = t;
			}
		const double d = a[c][c];
		for (int j = 0; j < 8; ++j)
			a[c][j] /= d;
		for (int r = 0; r < 4; ++r)
		{
			if (r == c)
				continue;
			const double f = a[r][c];
			if (f != 0.0)
				for (int j = 0; j < 8; ++j)
					a[r][j] -= f * a[c][j];
		}
	}
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			inv[i * 4 + j] = a[i][j + 4];
	return true;
}

/// shaders\taa.hlsl TaaConstants
struct TaaConstants
{
	float reproj[4][4];
	float worldW[4];
	float viewport[4];
	float jitter[4];
	float projPrev[4];
	float params[4];
	float params2[4];
	float size[4];
	float params3[4];
};

const char* const s_taaClipNames[REMASTER_TAA_CLIP_COUNT] = { "variance", "off (testing aid)" };
const char* const s_taaHistoryNames[REMASTER_TAA_HISTORY_COUNT] = { "Catmull-Rom", "bilinear (testing aid)" };

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 20

BOOL NativeDevice8::SetTaaSettings(const RemasterTaaSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterTaaSettings))
	{
		LogOnce("taa.settings.size", "SetTaaSettings: wrong size %u (expected %u); the settings are unchanged", settings ? settings->size : 0u,
			(unsigned)sizeof(RemasterTaaSettings));
		return FALSE;
	}
	const RemasterTaaSettings& s = *settings;
	bool reservedZero = true;
	for (UINT r : s.reserved)
		reservedZero = reservedZero && r == 0;
	const bool ok = s.enabled <= 1u && InRange(s.stability, 0.0f, 1.0f) && InRange(s.sharpen, 0.0f, 1.0f) && (s.jitter == 0 || s.jitter == 8 || s.jitter == 16)
		&& s.clip < (UINT)REMASTER_TAA_CLIP_COUNT && s.history < (UINT)REMASTER_TAA_HISTORY_COUNT && InRange(s.clipWidth, 0.5f, 4.0f) && s.withPostAA <= 1u
		&& reservedZero;
	if (!ok)
	{
		LogOnce("taa.settings.invalid", "SetTaaSettings: refused (enabled %u, stability %g, sharpen %g, jitter %u, clip %u, history %u, clip width %g, post-AA %u); "
			"the settings are unchanged", s.enabled, (double)s.stability, (double)s.sharpen, s.jitter, s.clip, s.history, (double)s.clipWidth, s.withPostAA);
		return FALSE;
	}
	if (memcmp(&s, &m_taaSettings, sizeof(s)) != 0)
	{
		Log("D3D8on11: TAA: %s, stability %g (new frame weight %g), sharpen %g, jitter %s%u, clip %s (%g sigma), history %s%s", s.enabled ? "on" : "off",
			(double)s.stability, (double)(0.2f - 0.15f * s.stability), (double)s.sharpen, s.jitter ? "Halton(2,3) x" : "off (testing aid) ", s.jitter,
			s_taaClipNames[s.clip], (double)s.clipWidth, s_taaHistoryNames[s.history], s.withPostAA ? ", post-AA kept after TAA (testing aid)" : "");
		const bool wasOn = m_taaSettings.enabled != 0;
		m_taaSettings = s;
		if (!s.enabled && wasOn)
			ReleaseTaa();	// gives the memory back
		m_taaHistoryValid = false;
		m_taaIndex = 0;
	}
	if (!s.enabled)
	{
		m_taaArmed = false;
		m_taaJitterActive = false;
	}
	return TRUE;
}

BOOL NativeDevice8::SetTaaFrame(UINT flags)
{
	m_taaArmed = false;
	m_taaStill = false;
	m_taaJitterActive = false;
	m_taaCaptured = false;
	if (!m_taaSettings.enabled)
		return FALSE;
	if ((m_passOpen & (1u << REMASTER_PASS_WORLD)) && m_taaRanWorldPass == m_passBegins[REMASTER_PASS_WORLD])
	{
		// A second view in the same World pass: it is drawn classic, and the first view's history is kept
		++m_taaRefused;
		LogOnce("taa.frame.secondview", "TAA: a second Terrain pass in one World pass at present %llu (a second view); it is drawn classic (counted)", m_presents);
		return FALSE;
	}
	const char* why = nullptr;
	if (flags & ~(UINT)REMASTER_TAA_FRAME_ALL)
		why = "unknown flags";
	else if (m_taaFailed)
		why = "the objects could not be created";
	else if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
		why = "the device is not ready";
	else if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_TERRAIN)
		why = "not inside a Terrain pass of the World pass";
	else if (m_renderTarget != m_backBuffer)
		why = "the world is drawn into a texture (a screen filter)";
	else if (!m_sceneDepth || m_targetDepthResource != (ID3D11Resource*)m_sceneDepth)
		why = "the depth target is not the scene's depth buffer";
	else if (m_targetScaled || m_worldScaled)
		why = "a render scale (TAA and the scaled world are not combined yet)";
	if (why)
	{
		++m_taaRefused;
		char key[64];
		snprintf(key, sizeof(key), "taa.frame.refused.%s", why);
		LogOnce(key, "TAA: SetTaaFrame refused at present %llu: %s; that frame is classic and the history starts again (counted)", m_presents, why);
		TaaReset(nullptr);
		return FALSE;
	}
	if (flags & REMASTER_TAA_FRAME_CUT)
	{
		++m_taaCuts;
		TaaReset(nullptr);
	}
	// The jitter: none in the first frame after a reset (so it equals the classic frame), then the Halton(2,3) sequence.
	m_taaJitter[0] = m_taaJitter[1] = 0.0f;
	if (m_taaSettings.jitter && m_taaIndex > 0)
	{
		const UINT k = (m_taaIndex - 1) % m_taaSettings.jitter + 1;
		m_taaJitter[0] = (float)(Halton(k, 2) - 0.5);
		m_taaJitter[1] = (float)(Halton(k, 3) - 0.5);
	}
	m_taaArmed = true;
	m_taaJitterActive = true;
	m_taaStill = (flags & REMASTER_TAA_FRAME_STILL) != 0;
	++m_taaFrames;
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::TaaAtMarker(RemasterPass pass, BOOL begin)
{
	// Only called while armed.
	if (pass == REMASTER_PASS_OPAQUE && begin)
	{
		// The camera is applied inside WORLD before the terrain; OPAQUE's begin is the first marker that sees it (W2's rule).
		m_taaView = Transform(D3DTS_VIEW);
		m_taaProj = Transform(D3DTS_PROJECTION);
		m_taaViewport = m_viewport;
		m_taaCaptured = true;
		return;
	}
	if (pass == REMASTER_PASS_TRANSLUCENT && begin)
	{
		m_taaJitterActive = false;
		{
			ProfileScope prof(m_profile, PROF_WORLD_TARGET);
			TaaRun();
		}
		m_taaArmed = false;
		return;
	}
	if (pass == REMASTER_PASS_WORLD && !begin)
	{
		// The World pass ended without a Translucent pass: nothing was blended, and the history no longer matches.
		++m_taaSkipped;
		LogOnce("taa.notranslucent", "TAA: a World pass ended without a Translucent pass at present %llu; the history starts again (counted)", m_presents);
		TaaReset(nullptr);
		m_taaArmed = false;
		m_taaJitterActive = false;
	}
}

void NativeDevice8::TaaReset(const char* why)
{
	if (m_taaHistoryValid)
		++m_taaResets;
	m_taaHistoryValid = false;
	m_taaIndex = 0;
	if (why)
		LogOnce(why, "TAA: the history starts again (%s) at present %llu", why, m_presents);
}

void NativeDevice8::TaaRun()
{
	const char* why = nullptr;
	if (!m_taaCaptured)
		why = "no Opaque pass before Translucent";
	else if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
		why = "the device is not ready";
	else if (m_renderTarget != m_backBuffer || !m_sceneDepth || m_targetDepthResource != (ID3D11Resource*)m_sceneDepth || m_targetScaled)
		why = "another target at Translucent's begin";
	const D3DMATRIX& p = m_taaProj;
	if (!why && p._34 == 0.0f)
		why = "the projection is not a perspective one";
	const bool hdr = m_worldActive && !m_worldTwin;
	ID3D11Texture2D* const source = m_worldActive ? m_worldColor : m_sceneColor;
	ID3D11RenderTargetView* const target = m_worldActive ? m_worldRTV : m_sceneRTV;
	if (!why && (!source || !target || target != m_targetRTV))
		why = "the world's target is not bound";
	const DXGI_FORMAT inputFormat = hdr ? m_worldFormat : DXGI_FORMAT_B8G8R8A8_TYPELESS;
	if (!why && !TaaEnsureObjects(inputFormat))
		why = "the objects could not be created";
	double view[16], proj[16], vp[16], inv[16];
	if (!why)
	{
		ToDouble(m_taaView, view);
		ToDouble(p, proj);
		Mul(view, proj, vp);
		if (!Invert(vp, inv))
			why = "the view-projection cannot be inverted";
	}
	if (why)
	{
		++m_taaSkipped;
		char key[80];
		snprintf(key, sizeof(key), "taa.run.skipped.%s", why);
		LogOnce(key, "TAA: skipped at present %llu: %s; that frame is classic and the history starts again (counted)", m_presents, why);
		TaaReset(nullptr);
		return;
	}
	const D3DVIEWPORT8& v = m_taaViewport;
	if (m_taaHistoryValid && memcmp(&v, &m_taaPrevViewport, sizeof(v)) != 0)
		TaaReset(nullptr);	// the 3D view's viewport changed (a resize of the view): no history

	// The constants
	TaaConstants c = {};
	double m[16];
	if (m_taaHistoryValid)
		Mul(inv, m_taaPrevViewProj, m);	// current NDC -> world (homogeneous) -> previous clip
	else
		memcpy(m, inv, sizeof(m));
	for (int j = 0; j < 4; ++j)
	{
		for (int i = 0; i < 4; ++i)
			c.reproj[j][i] = (float)m[i * 4 + j];
		c.worldW[j] = (float)inv[j * 4 + 3];
	}
	c.viewport[0] = (float)v.X;
	c.viewport[1] = (float)v.Y;
	c.viewport[2] = (float)(v.Width ? v.Width : 1);
	c.viewport[3] = (float)(v.Height ? v.Height : 1);
	c.jitter[0] = m_taaJitter[0];
	c.jitter[1] = m_taaJitter[1];
	c.jitter[2] = v.MinZ;
	c.jitter[3] = v.MaxZ > v.MinZ ? 1.0f / (v.MaxZ - v.MinZ) : 1.0f;
	const D3DMATRIX& pp = m_taaPrevProj;
	c.projPrev[0] = pp._33;
	c.projPrev[1] = pp._34;
	c.projPrev[2] = pp._43;
	c.projPrev[3] = pp._44;
	c.params[0] = 0.2f - 0.15f * m_taaSettings.stability;
	c.params[1] = m_taaHistoryValid ? 1.0f : 0.0f;
	c.params[2] = hdr ? 1.0f : 0.0f;
	c.params[3] = (float)m_sampleCount;
	c.params2[0] = m_taaSettings.sharpen;
	c.params2[1] = m_taaSettings.clipWidth;
	c.params2[2] = m_taaSettings.clip == REMASTER_TAA_CLIP_OFF ? 1.0f : 0.0f;
	c.params2[3] = m_taaSettings.history == REMASTER_TAA_HISTORY_BILINEAR ? 1.0f : 0.0f;
	c.size[0] = (float)m_pp.BackBufferWidth;
	c.size[1] = (float)m_pp.BackBufferHeight;
	c.size[2] = 1.0f / (float)m_pp.BackBufferWidth;
	c.size[3] = 1.0f / (float)m_pp.BackBufferHeight;
	// A still frame: the game paused and the camera exactly where it was (any camera move returns to the normal blend)
	const bool still = m_taaStill && m_taaHistoryValid && memcmp(vp, m_taaPrevViewProj, sizeof(vp)) == 0;
	if (still)
		++m_taaStillFrames;
	c.params3[0] = 1.0f / 32.0f;
	c.params3[1] = still ? 1.0f : 0.0f;
	c.params3[2] = 0.04f;
	c.params3[3] = 32.0f;
	m_context->UpdateSubresource(m_taaConstants, 0, nullptr, &c, 0, 0);

	const UINT cur = m_taaCur, prev = cur ^ 1u;
	const bool ms = m_sampleCount > 1;

	// 1. The input: the world as Present would resolve it
	if (ms)
		m_context->ResolveSubresource(m_taaInput, 0, source, 0, hdr ? m_worldFormat : ResolveFormat());
	else
		m_context->CopyResource(m_taaInput, source);

	// The passes' common state
	ID3D11ShaderResourceView* nulls[6] = {};
	m_context->PSSetShaderResources(0, 6, nulls);
	const D3D11_VIEWPORT full = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_taaVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_taaConstants);
	m_context->PSSetSamplers(0, 1, &m_taaLinear);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &full);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);

	// 2. The closest depth (the depth buffer is unbound first, so it can be read)
	m_context->OMSetRenderTargets(1, &m_taaDepthRTV[cur], nullptr);
	m_context->PSSetShader(ms ? m_taaDepthMSPS : m_taaDepthPS, nullptr, 0);
	m_context->PSSetShaderResources(ms ? 4 : 5, 1, &m_taaSceneDepthSRV);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 6, nulls);

	// 3. The blend into the new history
	m_context->OMSetRenderTargets(1, &m_taaHistoryRTV[cur], nullptr);
	ID3D11ShaderResourceView* const blendViews[4] = { m_taaInputSRV, m_taaDepthSRV[cur], m_taaDepthSRV[prev], m_taaHistorySRV[prev] };
	m_context->PSSetShader(m_taaBlendPS, nullptr, 0);
	m_context->PSSetShaderResources(0, 4, blendViews);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 6, nulls);

	// 4. The write-back into the world's target: colour only, inside the 3D view's viewport, every sample of each pixel
	const D3D11_VIEWPORT view3d = { (float)v.X, (float)v.Y, c.viewport[2], c.viewport[3], 0.0f, 1.0f };
	m_context->OMSetRenderTargets(1, &target, nullptr);
	m_context->OMSetBlendState(m_taaWriteRGB, nullptr, 0xFFFFFFFF);
	m_context->RSSetViewports(1, &view3d);
	m_context->PSSetShader(m_taaWritePS, nullptr, 0);
	m_context->PSSetShaderResources(3, 1, &m_taaHistorySRV[cur]);
	m_context->Draw(3, 0);

	// The D3D8 state again (EndNativeDraw's rule)
	m_context->PSSetShaderResources(0, 6, nulls);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();

	// Kept for the next frame
	memcpy(m_taaPrevViewProj, vp, sizeof(vp));
	m_taaPrevProj = p;
	m_taaPrevViewport = v;
	const bool first = m_taaRuns == 0;
	m_taaCur = prev;
	m_taaHistoryValid = true;
	++m_taaIndex;
	m_taaRanWorldPass = m_passBegins[REMASTER_PASS_WORLD];
	++m_taaRuns;
	NotePassEvent("taa");
	if (first)
		Log("D3D8on11: TAA: first pass at present %llu (%ux%u, %u sample(s), the %s world, view %lux%lu at %lu,%lu)", m_presents, m_pp.BackBufferWidth,
			m_pp.BackBufferHeight, m_sampleCount, hdr ? "HDR" : "8-bit", (unsigned long)v.Width, (unsigned long)v.Height, (unsigned long)v.X, (unsigned long)v.Y);
}

bool NativeDevice8::TaaEnsureObjects(DXGI_FORMAT inputFormat)
{
	if (m_taaFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_taaVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_taa_vs, sizeof(g_taa_vs), nullptr, &m_taaVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_depth_ps, sizeof(g_taa_depth_ps), nullptr, &m_taaDepthPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_depth_ms_ps, sizeof(g_taa_depth_ms_ps), nullptr, &m_taaDepthMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_blend_ps, sizeof(g_taa_blend_ps), nullptr, &m_taaBlendPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_write_ps, sizeof(g_taa_write_ps), nullptr, &m_taaWritePS);
		if (SUCCEEDED(hr))
		{
			what = "constant buffer";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(TaaConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_taaConstants);
		}
		if (SUCCEEDED(hr))
		{
			what = "sampler";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.MaxAnisotropy = 1;
			sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_taaLinear);
		}
		if (SUCCEEDED(hr))
		{
			what = "blend state";
			D3D11_BLEND_DESC bd = {};
			bd.RenderTarget[0].BlendEnable = FALSE;
			bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_taaWriteRGB);
		}
	}
	if (SUCCEEDED(hr) && !m_taaSceneDepthSRV)
	{
		what = "depth view";
		if (!m_sceneDepth)
			hr = E_FAIL;
		else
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
			hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_taaSceneDepthSRV);
		}
	}
	if (SUCCEEDED(hr) && !m_taaHistory[0])
	{
		what = "history and depth textures";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_pp.BackBufferWidth;
		td.Height = m_pp.BackBufferHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		for (int i = 0; i < 2 && SUCCEEDED(hr); ++i)
		{
			td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
			hr = m_device->CreateTexture2D(&td, nullptr, &m_taaHistory[i]);
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_taaHistory[i], nullptr, &m_taaHistoryRTV[i]);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_taaHistory[i], nullptr, &m_taaHistorySRV[i]);
			if (SUCCEEDED(hr))
			{
				td.Format = DXGI_FORMAT_R32_FLOAT;
				hr = m_device->CreateTexture2D(&td, nullptr, &m_taaDepth[i]);
			}
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_taaDepth[i], nullptr, &m_taaDepthRTV[i]);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_taaDepth[i], nullptr, &m_taaDepthSRV[i]);
		}
		m_taaHistoryValid = false;
		if (SUCCEEDED(hr))
			Log("D3D8on11: TAA: targets made: %ux%u, history 2 x R16G16B16A16_FLOAT, depth 2 x R32_FLOAT", td.Width, td.Height);
	}
	if (SUCCEEDED(hr) && m_taaInputFormat != inputFormat)
	{
		// The input follows the world's target: 8-bit (read through a UNORM view; the MSAA resolve goes through Present's view)
		// or the HDR world's own format. A change (the HDR world turned on or off) starts the history again.
		SafeRelease(m_taaInputSRV);
		SafeRelease(m_taaInput);
		m_taaInputFormat = DXGI_FORMAT_UNKNOWN;
		m_taaHistoryValid = false;
		what = "input texture";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_pp.BackBufferWidth;
		td.Height = m_pp.BackBufferHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = inputFormat;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_taaInput);
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
			vd.Format = inputFormat == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : inputFormat;
			vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			vd.Texture2D.MipLevels = 1;
			hr = m_device->CreateShaderResourceView(m_taaInput, &vd, &m_taaInputSRV);
		}
		if (SUCCEEDED(hr))
			m_taaInputFormat = inputFormat;
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: TAA: the %s could not be created (hr 0x%08lX%s); TAA is off until the next Reset", what ? what : "objects", (unsigned long)hr,
			m_sceneDepth ? "" : ", no automatic depth buffer");
		TraceNote("unsupported", "taa.create", what ? what : "objects");
		ReleaseTaa();
		m_taaFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ReleaseTaa()
{
	SafeRelease(m_taaInputSRV);
	SafeRelease(m_taaInput);
	for (int i = 0; i < 2; ++i)
	{
		SafeRelease(m_taaHistorySRV[i]);
		SafeRelease(m_taaHistoryRTV[i]);
		SafeRelease(m_taaHistory[i]);
		SafeRelease(m_taaDepthSRV[i]);
		SafeRelease(m_taaDepthRTV[i]);
		SafeRelease(m_taaDepth[i]);
	}
	SafeRelease(m_taaSceneDepthSRV);
	SafeRelease(m_taaVS);
	SafeRelease(m_taaDepthPS);
	SafeRelease(m_taaDepthMSPS);
	SafeRelease(m_taaBlendPS);
	SafeRelease(m_taaWritePS);
	SafeRelease(m_taaConstants);
	SafeRelease(m_taaLinear);
	SafeRelease(m_taaWriteRGB);
	m_taaInputFormat = DXGI_FORMAT_UNKNOWN;
	m_taaHistoryValid = false;
	m_taaIndex = 0;
	m_taaArmed = false;
	m_taaJitterActive = false;
	m_taaFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogTaaSummary()
{
	if (!m_taaSettings.enabled && !m_taaFrames && !m_taaRefused)
		return;
	char buf[512];
	snprintf(buf, sizeof(buf), "%llu armed frames (%llu refused), %llu TAA passes, %llu skipped, %llu history resets, %llu cuts from the game, %llu still frames, %llu jittered draws",
		m_taaFrames, m_taaRefused, m_taaRuns, m_taaSkipped, m_taaResets, m_taaCuts, m_taaStillFrames, m_taaJitteredDraws);
	Log("D3D8on11: TAA: %s", buf);
	TraceNote("device", "taa", buf);
}

} // namespace d3d8on11
