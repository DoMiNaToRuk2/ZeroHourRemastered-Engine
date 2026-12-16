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

// D3D8on11 native renderer, F1 (PLAN.md "Next phase", docs\DX11_DESIGN.md section 0.49): the post chain host and the
// post-process anti-aliasing of the world (IRemasterD3D11Ext version 5: RemasterPostSettings.postAA, WorldSceneDone).
//
// With postAA off (the default) nothing here runs and nothing is made. With FXAA or SMAA, when the game reports the
// view's 3D scene complete (W3DView::draw, inside WORLD, before the drawables' icon UI, floating text and the UI):
//   1. the world's picture is taken from the texture the back buffer is (or from the 8-bit world twin while it is bound in
//      the back buffer's place): resolved exactly as Present resolves it with MSAA (ResolveFormat, gamma-correct on
//      NVIDIA), copied without MSAA, into a single-sample input texture;
//   2. FXAA (shaders/post.hlsl, one pass) or SMAA 1x (shaders/smaa.hlsl: edges, blending weights, neighbourhood
//      blending) writes the anti-aliased pixels over the back buffer (with MSAA every sample of such a pixel gets its
//      value, so the Present resolve gives that value back); a pixel without an edge next to it is discarded, so it is not
//      written at all and stays bit for bit what it was (with MSAA all of its samples);
//   3. the D3D8 targets are bound again and the bound-state cache is invalidated (as EndNativeDraw does), so what the game
//      draws next (health bars, text, the control bar, the mouse) is drawn exactly as before, at its original pixels.
// The readers of the back buffer inside WORLD (the heat haze, a screen filter) read before this point and are unchanged;
// the screenshot key and -remasterCaptureFrames read the finished frame and so see the anti-aliased world.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "post_vs.h"
#include "post_fxaa_ps.h"
#include "smaa_edges_ps.h"
#include "smaa_edges_masked_ps.h"
#include "smaa_weights_ps.h"
#include "smaa_blend_ps.h"
#include "d3d8on11_smaa_tables.h"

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

const char* const s_postAANames[REMASTER_POST_AA_COUNT] = { "off", "FXAA", "SMAA" };

// FXAA's settings (shaders/post.hlsl g_fxaa): the edge threshold relative to the local maximum luma and the absolute
// minimum (dark areas below it are left alone), FXAA's usual "quality" values; and the sub-pixel amount, 0.25 (FXAA's
// usual range is 0.25 sharp .. 1.0 soft), so fine detail such as infantry and the writing on buildings is not softened:
// the staircases of edges are smoothed by the search along the edge, which does not depend on it.
const float kFxaaEdgeThreshold = 0.166f;
const float kFxaaEdgeThresholdMin = 0.0833f;
const float kFxaaSubpixel = 0.25f;

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 5

void NativeDevice8::WorldSceneDone()
{
	MsaaRunClose();	// G64 chunk 3
	if (m_taaArmed)
		TaaAtSceneDone();	// F9 chunk 4 boards (-remasterTaaPoint scene): TAA here, before the curve, bloom and a render scale's end
	// Border fade and distance fog read opaque depth. Composite both before the
	// volume so the map outline cannot be painted across foreground clouds.
	// fog track: the haze over the complete 3D scene, before the curve, bloom, a render scale's end and the drawables' icon UI
	if (m_fogArmed)
	{
		FogApply();
		m_fogArmed = false;
	}
	// sky track: the map's border strip fades into the far land (after fog, matching the already hazed sky beyond the terrain)
	if (m_skyEdgeArmed)
	{
		SkyEdgeApply();
		m_skyEdgeArmed = false;
	}
	// cloudcore track: the volumetric clouds over the complete 3D scene, before the heat haze (which then shimmers over them)
	if (m_cloudArmed)
	{
		CloudApply();
		m_cloudArmed = false;
	}
	// heat haze track: the shimmering air over heat sources, after the fog, border fade and cloud volume
	if (m_hazeArmed)
	{
		HazeApply();
		m_hazeArmed = false;
	}
	// W4: the view's 3D scene is complete. A scaled world (render scale) ends here: it is downsampled into the back buffer,
	// so the drawables' icon UI, the floating text, the 2D scene and the UI that follow are drawn at the back buffer's size
	// and pixels, and the post chain below works on the downsampled picture.
	// F3 chunk 2: so does an HDR world written back through a curve (d3d8on11_hdr.cpp): the curve applies to the 3D scene only.
	if (m_worldActive && (m_worldScaled || HdrCurveActive()))
	{
		ProfileScope prof(m_profile, PROF_WORLD_TARGET);
		if (m_worldScaled)
			++m_worldScaleSceneEnds;
		m_hdrEndAtSceneDone = true;
		EndWorldTarget(nullptr);
		m_hdrEndAtSceneDone = false;
	}
	else if (!m_worldActive && m_hdrEndedPass == m_passBegins[REMASTER_PASS_WORLD] && (m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_hdrRepeat;	// a second view in the same World pass: its scene was drawn into the back buffer (8-bit, no curve)
		LogOnce("hdr.repeat", "HDR: a second WorldSceneDone in one World pass at present %llu (the HDR world had ended; that view was drawn into the back buffer)",
			m_presents);
	}
	const UINT aa = m_postSettings.postAA;
	if (aa == REMASTER_POST_AA_OFF || aa >= (UINT)REMASTER_POST_AA_COUNT)
		return;
	// F9: TAA ran in this World pass; the post-process anti-aliasing is skipped (testing aid withPostAA keeps it)
	if (m_taaRanWorldPass == m_passBegins[REMASTER_PASS_WORLD] && !m_taaSettings.withPostAA)
	{
		LogOnce("post.taa", "post chain: TAA ran in this World pass (present %llu); post-process anti-aliasing is skipped while TAA is on", m_presents);
		return;
	}
	ProfileScope prof(m_profile, PROF_WORLD_TARGET);	// timed with the world target's passes ("worldtarget")
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
	{
		++m_postSkipOutsideWorld;
		LogOnce("post.outsideworld", "post chain: WorldSceneDone outside the World pass at present %llu (skipped)", m_presents);
		return;
	}
	if (m_postWorldPass == m_passBegins[REMASTER_PASS_WORLD])
	{
		++m_postSkipRepeat;	// a second view in the same WORLD pass: its scene is drawn over the anti-aliased one
		LogOnce("post.repeat", "post chain: a second WorldSceneDone in one World pass at present %llu (the chain runs once per pass)", m_presents);
		return;
	}
	m_postWorldPass = m_passBegins[REMASTER_PASS_WORLD];
	if (m_renderTarget != m_backBuffer)
	{
		++m_postSkipNotBackBuffer;
		LogOnce("post.notbackbuffer", "post chain: the render target was a texture at the end of the scene (present %llu); skipped", m_presents);
		return;
	}
	if (m_worldActive && !m_worldTwin)
	{
		++m_postSkipHdr;
		LogOnce("post.hdr", "post chain: the HDR world target is written back at the World pass's end (tonemap neutral, present %llu); post-process "
			"anti-aliasing needs a curve (F3: RemasterTonemap, or the clamp the game sets with post-AA), skipped",
			m_presents);
		return;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !m_sceneColor || !m_sceneRTV || !EnsurePostObjects(aa))
	{
		++m_postSkipNotReady;
		return;
	}
	// The texture the back buffer is, or the 8-bit twin bound in its place inside WORLD (W3b), and its render-target view.
	ID3D11Texture2D* const source = m_worldActive ? m_worldColor : m_sceneColor;
	ID3D11RenderTargetView* const target = m_worldActive ? m_worldRTV : m_sceneRTV;
	if (!source || !target)
	{
		++m_postSkipNotReady;
		return;
	}

	const float c[8] = { 1.0f / (float)m_pp.BackBufferWidth, 1.0f / (float)m_pp.BackBufferHeight, (float)m_pp.BackBufferWidth,
		(float)m_pp.BackBufferHeight, kFxaaEdgeThreshold, kFxaaEdgeThresholdMin, kFxaaSubpixel, 0.0f };
	if (memcmp(c, m_postConstantsShadow, sizeof(c)) != 0)
	{
		m_context->UpdateSubresource(m_postConstants, 0, nullptr, c, 0, 0);
		memcpy(m_postConstantsShadow, c, sizeof(c));
	}

	// 1. The input: what Present would show of the world (the resolve Present uses with MSAA, a copy without).
	if (m_sampleCount > 1)
		m_context->ResolveSubresource(m_postInput, 0, source, 0, ResolveFormat());
	else
		m_context->CopyResource(m_postInput, source);

	// 2. The passes. Their common state; each pass binds its views and its target.
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
	ID3D11SamplerState* samplers[2] = { m_postLinear, m_postPoint };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_postVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_postConstants);
	m_context->PSSetSamplers(0, 2, samplers);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	if (aa == REMASTER_POST_AA_FXAA)
	{
		ID3D11ShaderResourceView* const views[1] = { m_postInputSRV };
		PostPass(m_postFxaaPS, views, 1, target);
	}
	else if (EnsureSmaaStencil())
	{
		// perf P2: the edge pass writes only the pixels with an edge and marks them in the stencil; the weights pass runs only
		// there. Both targets start at 0, which is what the full passes write everywhere else (the blend pass is unchanged).
		const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		m_context->ClearRenderTargetView(m_smaaEdgesRTV, zero);
		m_context->ClearRenderTargetView(m_smaaBlendRTV, zero);
		m_context->ClearDepthStencilView(m_smaaStencilDSV, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
		ID3D11ShaderResourceView* const edgeViews[1] = { m_postInputSRV };
		m_context->OMSetDepthStencilState(m_smaaMarkDS, 1);
		PostPass(m_smaaEdgesMaskedPS, edgeViews, 1, m_smaaEdgesRTV, m_smaaStencilDSV);
		ID3D11ShaderResourceView* const weightViews[4] = { nullptr, m_smaaEdgesSRV, m_smaaAreaSRV, m_smaaSearchSRV };
		m_context->OMSetDepthStencilState(m_smaaTestDS, 1);
		PostPass(m_smaaWeightsPS, weightViews, 4, m_smaaBlendRTV, m_smaaStencilDSV);
		m_context->OMSetDepthStencilState(nullptr, 0);
		ID3D11ShaderResourceView* const blendViews[5] = { m_postInputSRV, nullptr, nullptr, nullptr, m_smaaBlendSRV };
		PostPass(m_smaaBlendPS, blendViews, 5, target);
		++m_smaaStencilRuns;
	}
	else
	{
		ID3D11ShaderResourceView* const edgeViews[1] = { m_postInputSRV };
		PostPass(m_smaaEdgesPS, edgeViews, 1, m_smaaEdgesRTV);
		ID3D11ShaderResourceView* const weightViews[4] = { nullptr, m_smaaEdgesSRV, m_smaaAreaSRV, m_smaaSearchSRV };
		PostPass(m_smaaWeightsPS, weightViews, 4, m_smaaBlendRTV);
		ID3D11ShaderResourceView* const blendViews[5] = { m_postInputSRV, nullptr, nullptr, nullptr, m_smaaBlendSRV };
		PostPass(m_smaaBlendPS, blendViews, 5, target);
	}

	// 3. The D3D8 state again (EndNativeDraw's rule): no view of the chain stays bound, the D3D8 targets are bound, and the
	// next D3D8 draw binds its whole state (shaders, constant buffers, samplers, textures, states, viewport) again.
	ID3D11ShaderResourceView* nulls[5] = {};
	m_context->PSSetShaderResources(0, 5, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_postRuns[aa];
	++m_postWrites;
	NotePassEvent(aa == REMASTER_POST_AA_FXAA ? "post-aa(fxaa)" : "post-aa(smaa)");
	if (!m_postLoggedFirst)
	{
		m_postLoggedFirst = true;
		Log("D3D8on11: post chain: first %s pass at present %llu (%ux%u, %u sample(s), the input %s; into the %s)", s_postAANames[aa], m_presents,
			m_pp.BackBufferWidth, m_pp.BackBufferHeight, m_sampleCount, m_sampleCount > 1 ? "resolved" : "copied",
			m_worldActive ? "8-bit world twin" : "back buffer");
	}
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::PostPass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* const* srvs, UINT count, ID3D11RenderTargetView* rtv,
	ID3D11DepthStencilView* dsv)
{
	// The previous pass's target may be one of this pass's inputs: no view is bound while the target changes.
	ID3D11ShaderResourceView* nulls[5] = {};
	m_context->PSSetShaderResources(0, 5, nulls);
	m_context->OMSetRenderTargets(1, &rtv, dsv);
	m_context->PSSetShader(ps, nullptr, 0);
	m_context->PSSetShaderResources(0, count, srvs);
	m_context->Draw(3, 0);
}

bool NativeDevice8::EnsurePostObjects(UINT postAA)
{
	if (m_postFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_postVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_post_vs, sizeof(g_post_vs), nullptr, &m_postVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_post_fxaa_ps, sizeof(g_post_fxaa_ps), nullptr, &m_postFxaaPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_smaa_edges_ps, sizeof(g_smaa_edges_ps), nullptr, &m_smaaEdgesPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_smaa_weights_ps, sizeof(g_smaa_weights_ps), nullptr, &m_smaaWeightsPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_smaa_blend_ps, sizeof(g_smaa_blend_ps), nullptr, &m_smaaBlendPS);
		if (SUCCEEDED(hr))
		{
			what = "constant buffer";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = 32;
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_postConstants);
			for (float& f : m_postConstantsShadow)
				f = -1.0f;
		}
		if (SUCCEEDED(hr))
		{
			what = "samplers";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.MaxAnisotropy = 1;
			sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sd.MinLOD = 0.0f;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_postLinear);
			if (SUCCEEDED(hr))
			{
				sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
				hr = m_device->CreateSamplerState(&sd, &m_postPoint);
			}
		}
	}
	if (SUCCEEDED(hr) && postAA == REMASTER_POST_AA_SMAA && !m_smaaArea)
	{
		what = "SMAA lookup textures";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = D3D8ON11_SMAA_AREATEX_WIDTH;
		td.Height = D3D8ON11_SMAA_AREATEX_HEIGHT;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_IMMUTABLE;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA data = { g_smaaAreaTex, D3D8ON11_SMAA_AREATEX_WIDTH * 2, 0 };
		hr = m_device->CreateTexture2D(&td, &data, &m_smaaArea);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_smaaArea, nullptr, &m_smaaAreaSRV);
		if (SUCCEEDED(hr))
		{
			td.Width = D3D8ON11_SMAA_SEARCHTEX_WIDTH;
			td.Height = D3D8ON11_SMAA_SEARCHTEX_HEIGHT;
			td.Format = DXGI_FORMAT_R8_UNORM;
			const D3D11_SUBRESOURCE_DATA sdata = { g_smaaSearchTex, D3D8ON11_SMAA_SEARCHTEX_WIDTH, 0 };
			hr = m_device->CreateTexture2D(&td, &sdata, &m_smaaSearch);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_smaaSearch, nullptr, &m_smaaSearchSRV);
		}
	}
	if (SUCCEEDED(hr) && !m_postInput)
	{
		what = "input texture";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_pp.BackBufferWidth;
		td.Height = m_pp.BackBufferHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;	// the resolve may go through an sRGB view (ResolveFormat), a copy through UNORM
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_postInput);
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
			vd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			vd.Texture2D.MipLevels = 1;
			hr = m_device->CreateShaderResourceView(m_postInput, &vd, &m_postInputSRV);
		}
	}
	if (SUCCEEDED(hr) && postAA == REMASTER_POST_AA_SMAA && !m_smaaEdges)
	{
		what = "SMAA targets";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_pp.BackBufferWidth;
		td.Height = m_pp.BackBufferHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_smaaEdges);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_smaaEdges, nullptr, &m_smaaEdgesRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_smaaEdges, nullptr, &m_smaaEdgesSRV);
		if (SUCCEEDED(hr))
		{
			td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			hr = m_device->CreateTexture2D(&td, nullptr, &m_smaaBlend);
		}
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_smaaBlend, nullptr, &m_smaaBlendRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_smaaBlend, nullptr, &m_smaaBlendSRV);
		if (SUCCEEDED(hr))
			Log("D3D8on11: post chain: SMAA targets made: %ux%u (edges R8G8, weights R8G8B8A8)", td.Width, td.Height);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: post chain: the %s could not be created (hr 0x%08lX); post-process anti-aliasing is off until the next Reset",
			what ? what : "objects", (unsigned long)hr);
		TraceNote("unsupported", "post.create", what ? what : "objects");
		ReleasePostChain();
		m_postFailed = true;
		return false;
	}
	return true;
}

// perf P2: the edge pass's shader variant, the 1x stencil and its two states
bool NativeDevice8::EnsureSmaaStencil()
{
	if (m_smaaStencilFailed || !m_smaaEdgesRTV || !m_smaaBlendRTV)
		return false;
	if (m_smaaStencilDSV && m_smaaMarkDS && m_smaaTestDS && m_smaaEdgesMaskedPS)
		return true;
	HRESULT hr = S_OK;
	if (!m_smaaEdgesMaskedPS)
		hr = m_device->CreatePixelShader(g_smaa_edges_masked_ps, sizeof(g_smaa_edges_masked_ps), nullptr, &m_smaaEdgesMaskedPS);
	if (SUCCEEDED(hr) && !m_smaaStencil)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_pp.BackBufferWidth;
		td.Height = m_pp.BackBufferHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_smaaStencil);
		if (SUCCEEDED(hr))
			hr = m_device->CreateDepthStencilView(m_smaaStencil, nullptr, &m_smaaStencilDSV);
	}
	if (SUCCEEDED(hr) && !m_smaaMarkDS)
	{
		D3D11_DEPTH_STENCIL_DESC d = {};
		d.DepthEnable = FALSE;
		d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		d.DepthFunc = D3D11_COMPARISON_ALWAYS;
		d.StencilEnable = TRUE;
		d.StencilReadMask = 0xFF;
		d.StencilWriteMask = 0xFF;
		d.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
		d.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
		d.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
		d.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
		d.BackFace = d.FrontFace;
		hr = m_device->CreateDepthStencilState(&d, &m_smaaMarkDS);
		if (SUCCEEDED(hr))
		{
			d.StencilWriteMask = 0;
			d.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
			d.FrontFace.StencilFunc = D3D11_COMPARISON_EQUAL;
			d.BackFace = d.FrontFace;
			hr = m_device->CreateDepthStencilState(&d, &m_smaaTestDS);
		}
	}
	if (FAILED(hr) || !m_smaaStencilDSV || !m_smaaMarkDS || !m_smaaTestDS || !m_smaaEdgesMaskedPS)
	{
		LogOnce("post.smaa.stencil", "post chain: the SMAA stencil could not be made (hr 0x%08lX); the weights pass runs on every pixel",
			(unsigned long)hr);
		SafeRelease(m_smaaTestDS);
		SafeRelease(m_smaaMarkDS);
		SafeRelease(m_smaaStencilDSV);
		SafeRelease(m_smaaStencil);
		SafeRelease(m_smaaEdgesMaskedPS);
		m_smaaStencilFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ReleasePostChain()
{
	SafeRelease(m_smaaTestDS);	// perf P2
	SafeRelease(m_smaaMarkDS);
	SafeRelease(m_smaaStencilDSV);
	SafeRelease(m_smaaStencil);
	SafeRelease(m_smaaEdgesMaskedPS);
	m_smaaStencilFailed = false;
	SafeRelease(m_smaaBlendSRV);
	SafeRelease(m_smaaBlendRTV);
	SafeRelease(m_smaaBlend);
	SafeRelease(m_smaaEdgesSRV);
	SafeRelease(m_smaaEdgesRTV);
	SafeRelease(m_smaaEdges);
	SafeRelease(m_postInputSRV);
	SafeRelease(m_postInput);
	SafeRelease(m_smaaSearchSRV);
	SafeRelease(m_smaaSearch);
	SafeRelease(m_smaaAreaSRV);
	SafeRelease(m_smaaArea);
	SafeRelease(m_postPoint);
	SafeRelease(m_postLinear);
	SafeRelease(m_postConstants);
	SafeRelease(m_smaaBlendPS);
	SafeRelease(m_smaaWeightsPS);
	SafeRelease(m_smaaEdgesPS);
	SafeRelease(m_postFxaaPS);
	SafeRelease(m_postVS);
	m_postFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogPostSummary()
{
	if (m_postSettings.postAA == REMASTER_POST_AA_OFF && !m_postRuns[REMASTER_POST_AA_FXAA] && !m_postRuns[REMASTER_POST_AA_SMAA])
		return;
	char buf[512];
	snprintf(buf, sizeof(buf), "post-process anti-aliasing %s: %llu FXAA and %llu SMAA chains run; skipped: %llu outside World, %llu repeated in one World pass, "
		"%llu on a texture target, %llu with the HDR world target, %llu not ready",
		s_postAANames[m_postSettings.postAA < (UINT)REMASTER_POST_AA_COUNT ? m_postSettings.postAA : 0], m_postRuns[REMASTER_POST_AA_FXAA],
		m_postRuns[REMASTER_POST_AA_SMAA], m_postSkipOutsideWorld, m_postSkipRepeat, m_postSkipNotBackBuffer, m_postSkipHdr, m_postSkipNotReady);
	Log("D3D8on11: post chain: %s", buf);
	TraceNote("device", "postchain", buf);
	if (m_smaaStencilRuns || m_smaaStencilFailed)
		Log("D3D8on11: post chain: %llu SMAA chains with the edge stencil (weights pass on edge pixels only)%s", m_smaaStencilRuns,
			m_smaaStencilFailed ? ", the stencil failed" : "");
}

} // namespace d3d8on11
