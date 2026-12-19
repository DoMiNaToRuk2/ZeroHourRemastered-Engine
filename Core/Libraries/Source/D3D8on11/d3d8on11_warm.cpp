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
// D3D8on11 native renderer: shader pre-warm (prewarm 2, part of IRemasterD3D11Ext::PrepareFeatures, version 30).
//
// A D3D11 driver finishes a shader's compile for the pipeline it is drawn with (input layout, render target format, sample
// count) at that pipeline's first draw, and the D3D8 ports of the game's own shaders are only created at their first draw.
// Mid-match that is a hitch: the first explosion's lit smoke, the first soft particle, the first water or road with a ported
// shader. While the map loads, PrepareFeatures now makes the ports and draws every shader variant the renderer can use with
// the current settings (features that are off are skipped) once, into its own 1x1 targets, with the formats and sample
// counts the real passes use, then waits for the GPU so the driver's compiles are done before the match starts. Nothing the
// game sees changes: the targets are this file's own (a few bytes of video memory, released at the end), the scene's targets
// and the draw state are rebound afterwards. -d3d11NoPrewarm (testing aid) skips it.
//
// -d3d11Profile also writes <file>.firstuse.txt: each draw that binds a shader / input layout combination for the first time
// in the session and takes 2 ms or more, and each other draw of 4 ms or more (the first-use stalls this file removes).

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "blit_vs.h"
#include "blit_ps.h"
#include "gamma_vs.h"
#include "gamma_ps.h"
#include "scenedepth_vs.h"
#include "scenedepth_resolve_ps.h"
#include "scenedepth_resolve_ms_ps.h"
#include "worldtarget_vs.h"
#include "worldtarget_ps.h"
#include "worldtarget_ms_ps.h"
#include "worldtarget_avg_ps.h"
#include "worldtarget_msaacover_ps.h"
#include "worldtarget_msaaaverage_ps.h"
#include "worldtarget_msaablend_ps.h"
#include "worldtarget_msaacovercount_ps.h"
#include "post_vs.h"
#include "post_fxaa_ps.h"
#include "smaa_edges_ps.h"
#include "smaa_weights_ps.h"
#include "smaa_blend_ps.h"
#include "renderscale_down_ps.h"
#include "renderscale_up_ps.h"
#include "renderscale_up_ms_ps.h"
#include "hdrpost_tonemap_ps.h"
#include "hdrpost_tonemap_ms_ps.h"
#include "hdrpost_resolve_ms_ps.h"
#include "hdrpost_down_ps.h"
#include "hdrpost_bloom_prefilter_ps.h"
#include "hdrpost_bloom_prefilter_ms_ps.h"
#include "hdrpost_bloom_down_ps.h"
#include "hdrpost_bloom_up_ps.h"
#include "hdrpost_bloom_tonemap_ps.h"
#include "hdrpost_bloom_tonemap_ms_ps.h"
#include "shadow_caster_vs.h"
#include "shadow_caster_alpha_ps.h"
#include "shadow_full_vs.h"
#include "shadow_apply_ps.h"
#include "shadow_apply_ms_ps.h"
#include "shadow_apply_px_ms_ps.h"
#include "shadow_apply_px_ms_all_ps.h"
#include "shadow_apply_px_ms_all_lit_ps.h"
#include "shadow_min_ps.h"
#include "shadow_apply_lit_ps.h"
#include "shadow_apply_px_ms_lit_ps.h"
#include "shadow_apply_ms_lit_ps.h"
#include "softparticle_vs.h"
#include "softparticle_resolve_ps.h"
#include "softparticle_resolve_ms_ps.h"
#include "ff_ps_soft.h"
#include "ff_ps_soft1.h"
#include "ff_ps_soft2.h"
#include "ff_ps_lit.h"
#include "ff_ps_lit1.h"
#include "ff_ps_lit2.h"
#include "fxlight_vs.h"
#include "fxlight_ps.h"
#include "fog_vs.h"
#include "fog_ps.h"
#include "haze_mask_vs.h"
#include "haze_mask_ps.h"
#include "haze_full_vs.h"
#include "haze_composite_ps.h"
#include "clouds_vs.h"
#include "clouds_ps.h"
#include "nightlights_vs.h"
#include "nightlights_pool_vs.h"
#include "nightlights_ps.h"
#include "nightlights_pool_ps.h"
#include "sky_far_vs.h"
#include "sky_vs.h"
#include "sky_ps.h"
#include "sky_edge_ps.h"
#include "daynight_vs.h"
#include "daynight_ps.h"
#include "ao_vs.h"
#include "ao_depth_ps.h"
#include "ao_depth_ms_ps.h"
#include "ao_main_ps.h"
#include "ao_denoise_ps.h"
#include "ao_apply_ps.h"
#include "ao_apply_px_ms_ps.h"
#include "ao_apply_ms_ps.h"
#include "ff_vs_nm.h"
#include "ff_ps_nm.h"
#include "ff_ps_nm1.h"
#include "ff_ps_nm2.h"
#include "water_vs.h"
#include "water_resolve_ps.h"
#include "water_resolve_ms_ps.h"
#include "water_trapezoid_ps.h"
#include "water_river_ps.h"
#include "taa_vs.h"
#include "taa_depth_ps.h"
#include "taa_depth_ms_ps.h"
#include "taa_blend_ps.h"
#include "taa_write_ps.h"
#include "taa_velocity_vs.h"
#include "taa_velocity_ps.h"
#include "taa_reactive_ps.h"
#include "taa_reactive_full_ps.h"
#include "ff_ps_reactive.h"
#include "ff_ps_reactive1.h"
#include "ff_ps_reactive2.h"

#include <stdarg.h>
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

struct Blob
{
	const void* code;
	SIZE_T size;
};
#define WARM_BLOB(name) Blob{ g_##name, sizeof(g_##name) }

/// The vertex layouts the fixed-function and ported shaders are warmed with (the game's common FVFs). The first one also
/// carries every pixel shader of the fixed-function family.
const DWORD s_warmFvfs[] = {
	D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1,
	D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1,
	D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX2,
	D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX2,
	D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1,
	D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2,
	D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1,
	D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
};

/// One 1x1 target the warm draws go into
struct WarmTarget
{
	ID3D11Texture2D* color = nullptr;
	ID3D11RenderTargetView* rtv = nullptr;
	ID3D11Texture2D* depth = nullptr;
	ID3D11DepthStencilView* dsv = nullptr;
	void Release()
	{
		SafeRelease(dsv);
		SafeRelease(depth);
		SafeRelease(rtv);
		SafeRelease(color);
	}
};

bool MakeWarmTarget(ID3D11Device* device, DXGI_FORMAT format, UINT samples, bool withDepth, WarmTarget& t)
{
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = 1;
	td.Height = 1;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = format;
	td.SampleDesc.Count = samples;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET;
	if (FAILED(device->CreateTexture2D(&td, nullptr, &t.color)) || FAILED(device->CreateRenderTargetView(t.color, nullptr, &t.rtv)))
	{
		t.Release();
		return false;
	}
	if (withDepth)
	{
		td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		if (FAILED(device->CreateTexture2D(&td, nullptr, &t.depth)) || FAILED(device->CreateDepthStencilView(t.depth, nullptr, &t.dsv)))
			SafeRelease(t.depth);	// colour only then
	}
	return true;
}

bool CommandLineHas(const char* name)
{
	const char* cl = GetCommandLineA();
	return cl && strstr(cl, name) != nullptr;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// The warm pass

bool NativeDevice8::WarmPipelines()
{
	if (m_warmDone)
		return true;	// once per device: a Reset or a device loss makes it run again (ReleaseWarm)
	if (CommandLineHas("-d3d11NoPrewarm"))
	{
		if (!m_warmSkippedLogged)
			Log("D3D8on11: prewarm: skipped (-d3d11NoPrewarm)");
		m_warmSkippedLogged = true;
		return true;
	}
	LARGE_INTEGER t0, t1, t2, freq;
	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&t0);

	// The settings as they stand decide which variants can be drawn (features that are off are not warmed)
	const bool shadows = m_shadowSettings.enabled != 0 && !m_shadowFailed;
	const bool ao = m_aoSettings.enabled != 0 && !m_aoFailed;
	const bool soft = m_softSettings.enabled != 0 && !m_softFailed;
	const bool lit = (m_fxSettings.litParticles != 0 || m_fxSettings.sceneLights != 0) && !m_fxFailed;
	const bool nm = m_nmSettings.enabled != 0 && !m_nmFailed;
	const bool water = m_waterSettings.enabled != 0 && !m_waterFailed;
	const bool taa = m_taaSettings.enabled != 0 && !m_taaFailed;
	const bool hdr = m_worldSettings.target == REMASTER_WORLD_TARGET_HDR;
	const bool bloom = hdr && m_hdrSettings.bloom != 0 && !m_bloomFailed;
	const bool scaled = m_worldSettings.renderScale > 0.0f && m_worldSettings.renderScale != 1.0f;
	const UINT postAA = m_postSettings.postAA;
	const bool ms = m_sampleCount > 1;

	// 1. The objects their features would make at their first use (only those whose size does not depend on the frame: the
	// shadow map has the settings' size; the world, TAA, water and AO targets are still made at the first frame)
	if (shadows)
		EnsureShadowObjects();
	if (ao)
	{
		EnsureAoObjects();
		if (shadows && m_aoSettings.model == (UINT)REMASTER_AO_AMBIENT && !m_aoLitFailed && !m_shadowFailed)
			EnsureAoShadowVariant();
	}
	if (taa)
		TaaEnsureArena();
	if (soft)
		SoftEnsureObjects();
	if (nm)
		NmEnsureObjects();
	if (postAA != REMASTER_POST_AA_OFF && !m_postFailed)
		EnsurePostObjects(postAA);
	if (bloom)
		EnsureBloomObjects();
	if (!m_fogFailed)
		FogEnsureObjects();
	if (!m_skyFailed)
		SkyEnsureObjects();
	if (!m_cloudFailed)
		CloudEnsureObjects();
	if (!m_dnFailed)
		DayNightEnsureObjects();
	if (!m_depthFailed)
		EnsureSceneDepthObjects();
	// The ports of the game's own shaders (made at their first draw otherwise)
	std::vector<LegacyShader*> legacyVS, legacyPS;
	for (auto& it : m_legacyVS)
		if (LegacyShader* s = FindLegacyShader(false, it.first))
			legacyVS.push_back(s);
	for (auto& it : m_legacyPS)
		if (LegacyShader* s = FindLegacyShader(true, it.first))
			legacyPS.push_back(s);

	// 2. The targets: the scene's (B8G8R8A8 with the game's samples, depth/stencil), the HDR world's, and the single-sample
	// formats of the full-screen passes (resolves, post, the effects' own targets)
	std::vector<WarmTarget> sceneTargets, passTargets;
	auto addTarget = [&](std::vector<WarmTarget>& list, DXGI_FORMAT format, UINT samples, bool depth) {
		WarmTarget t;
		if (MakeWarmTarget(m_device, format, samples, depth, t))
			list.push_back(t);
	};
	addTarget(sceneTargets, DXGI_FORMAT_B8G8R8A8_UNORM, m_sampleCount, true);
	if (hdr)
		addTarget(sceneTargets, DXGI_FORMAT_R16G16B16A16_FLOAT, m_sampleCount, true);
	if (ms)
		addTarget(passTargets, DXGI_FORMAT_B8G8R8A8_UNORM, m_sampleCount, false);
	addTarget(passTargets, DXGI_FORMAT_B8G8R8A8_UNORM, 1, false);
	if (hdr)
	{
		if (ms)
			addTarget(passTargets, DXGI_FORMAT_R16G16B16A16_FLOAT, m_sampleCount, false);
		addTarget(passTargets, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, false);
	}
	addTarget(passTargets, DXGI_FORMAT_R8_UNORM, 1, false);
	addTarget(passTargets, DXGI_FORMAT_R16_FLOAT, 1, false);
	addTarget(passTargets, DXGI_FORMAT_R16G16_FLOAT, 1, false);
	addTarget(passTargets, DXGI_FORMAT_R32_FLOAT, 1, false);
	if (sceneTargets.empty() || passTargets.empty())
	{
		for (auto& t : sceneTargets)
			t.Release();
		for (auto& t : passTargets)
			t.Release();
		Log("D3D8on11: prewarm: the 1x1 targets could not be made; nothing warmed");
		m_warmDone = true;
		return false;
	}

	// A zero vertex buffer for the layouts and a rasterizer state without culling (every warm draw reaches the driver whole)
	ID3D11Buffer* zeroVB = nullptr;
	{
		static const unsigned char zeros[512] = {};
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = sizeof(zeros);
		bd.Usage = D3D11_USAGE_IMMUTABLE;
		bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		D3D11_SUBRESOURCE_DATA init = { zeros, 0, 0 };
		m_device->CreateBuffer(&bd, &init, &zeroVB);
	}
	ID3D11RasterizerState* noCull = nullptr;
	{
		D3D11_RASTERIZER_DESC rd = {};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		rd.DepthClipEnable = TRUE;
		m_device->CreateRasterizerState(&rd, &noCull);
	}

	// Temporary shader objects from the compiled blobs (the driver keeps what it compiles for the same code; the feature's
	// own objects are made at their first use as before, so nothing size-dependent is made here)
	std::vector<IUnknown*> temps;
	auto tempVS = [&](const Blob& b) -> ID3D11VertexShader* {
		ID3D11VertexShader* s = nullptr;
		if (SUCCEEDED(m_device->CreateVertexShader(b.code, b.size, nullptr, &s)))
			temps.push_back(s);
		return s;
	};
	auto tempPS = [&](const Blob& b) -> ID3D11PixelShader* {
		ID3D11PixelShader* s = nullptr;
		if (SUCCEEDED(m_device->CreatePixelShader(b.code, b.size, nullptr, &s)))
			temps.push_back(s);
		return s;
	};

	UINT draws = 0;
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f };
	ID3D11ShaderResourceView* nullSRVs[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
	m_context->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRVs);
	m_context->VSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullSRVs);
	m_context->RSSetState(noCull);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);

	// Full-screen passes: SV_VertexID vertex shaders, no input layout
	auto fullscreen = [&](ID3D11VertexShader* vs, ID3D11PixelShader* ps, UINT vertices, bool instanced) {
		if (!vs || !ps)
			return;
		m_context->IASetInputLayout(nullptr);
		m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		m_context->VSSetShader(vs, nullptr, 0);
		m_context->PSSetShader(ps, nullptr, 0);
		for (auto& t : passTargets)
		{
			m_context->OMSetRenderTargets(1, &t.rtv, nullptr);
			if (instanced)
				m_context->DrawInstanced(vertices, 1, 0, 0);
			else
				m_context->Draw(vertices, 0);
			++draws;
		}
	};
	auto fsGroup = [&](const Blob& vsBlob, std::initializer_list<Blob> ps, UINT vertices = 3, bool instanced = false) {
		ID3D11VertexShader* vs = tempVS(vsBlob);
		for (const Blob& b : ps)
			fullscreen(vs, tempPS(b), vertices, instanced);
	};
	fsGroup(WARM_BLOB(blit_vs), { WARM_BLOB(blit_ps) });
	fsGroup(WARM_BLOB(gamma_vs), { WARM_BLOB(gamma_ps) });
	fsGroup(WARM_BLOB(scenedepth_vs), { WARM_BLOB(scenedepth_resolve_ps), WARM_BLOB(scenedepth_resolve_ms_ps) });
	fsGroup(WARM_BLOB(worldtarget_vs), { WARM_BLOB(worldtarget_ps), WARM_BLOB(worldtarget_ms_ps), WARM_BLOB(worldtarget_avg_ps) });
	if (scaled)
		fsGroup(WARM_BLOB(worldtarget_vs), { WARM_BLOB(renderscale_down_ps), WARM_BLOB(renderscale_up_ps), WARM_BLOB(renderscale_up_ms_ps) });
	if (hdr)
		fsGroup(WARM_BLOB(worldtarget_vs), { WARM_BLOB(hdrpost_tonemap_ps), WARM_BLOB(hdrpost_tonemap_ms_ps), WARM_BLOB(hdrpost_resolve_ms_ps),
			WARM_BLOB(hdrpost_down_ps) });
	if (bloom)
		fsGroup(WARM_BLOB(worldtarget_vs), { WARM_BLOB(hdrpost_bloom_prefilter_ps), WARM_BLOB(hdrpost_bloom_prefilter_ms_ps),
			WARM_BLOB(hdrpost_bloom_down_ps), WARM_BLOB(hdrpost_bloom_up_ps), WARM_BLOB(hdrpost_bloom_tonemap_ps),
			WARM_BLOB(hdrpost_bloom_tonemap_ms_ps) });
	if (postAA == REMASTER_POST_AA_FXAA)
		fsGroup(WARM_BLOB(post_vs), { WARM_BLOB(post_fxaa_ps) });
	else if (postAA == REMASTER_POST_AA_SMAA)
		fsGroup(WARM_BLOB(post_vs), { WARM_BLOB(smaa_edges_ps), WARM_BLOB(smaa_weights_ps), WARM_BLOB(smaa_blend_ps) });
	if (shadows)
		fsGroup(WARM_BLOB(shadow_full_vs), { WARM_BLOB(shadow_min_ps), WARM_BLOB(shadow_apply_ps), WARM_BLOB(shadow_apply_ms_ps),
			WARM_BLOB(shadow_apply_px_ms_ps), WARM_BLOB(shadow_apply_px_ms_all_ps) });
	if (shadows && ao)
		fsGroup(WARM_BLOB(shadow_full_vs), { WARM_BLOB(shadow_apply_lit_ps), WARM_BLOB(shadow_apply_px_ms_lit_ps),
			WARM_BLOB(shadow_apply_ms_lit_ps), WARM_BLOB(shadow_apply_px_ms_all_lit_ps) });
	if (ao)
		fsGroup(WARM_BLOB(ao_vs), { WARM_BLOB(ao_depth_ps), WARM_BLOB(ao_depth_ms_ps), WARM_BLOB(ao_main_ps), WARM_BLOB(ao_denoise_ps),
			WARM_BLOB(ao_apply_ps), WARM_BLOB(ao_apply_px_ms_ps), WARM_BLOB(ao_apply_ms_ps) });
	if (soft)
		fsGroup(WARM_BLOB(softparticle_vs), { WARM_BLOB(softparticle_resolve_ps), WARM_BLOB(softparticle_resolve_ms_ps) });
	if (lit)
		fsGroup(WARM_BLOB(fxlight_vs), { WARM_BLOB(fxlight_ps) });
	if (water)
		fsGroup(WARM_BLOB(water_vs), { WARM_BLOB(water_resolve_ps), WARM_BLOB(water_resolve_ms_ps) });
	if (taa)
		fsGroup(WARM_BLOB(taa_vs), { WARM_BLOB(taa_depth_ps), WARM_BLOB(taa_depth_ms_ps), WARM_BLOB(taa_blend_ps), WARM_BLOB(taa_write_ps),
			WARM_BLOB(taa_reactive_full_ps) });
	fsGroup(WARM_BLOB(fog_vs), { WARM_BLOB(fog_ps) });
	fsGroup(WARM_BLOB(haze_mask_vs), { WARM_BLOB(haze_mask_ps) });
	fsGroup(WARM_BLOB(haze_full_vs), { WARM_BLOB(haze_composite_ps) });
	fsGroup(WARM_BLOB(clouds_vs), { WARM_BLOB(clouds_ps) });
	fsGroup(WARM_BLOB(sky_far_vs), { WARM_BLOB(sky_ps) });
	fsGroup(WARM_BLOB(sky_vs), { WARM_BLOB(sky_edge_ps) });
	fsGroup(WARM_BLOB(daynight_vs), { WARM_BLOB(daynight_ps) });
	fsGroup(WARM_BLOB(nightlights_vs), { WARM_BLOB(nightlights_ps) }, 6, true);
	fsGroup(WARM_BLOB(nightlights_pool_vs), { WARM_BLOB(nightlights_pool_ps) }, 6, true);

	// Mesh draws: the fixed-function vertex shader (and the normal-mapped twin, the shadow caster, TAA's velocity) with the
	// game's layouts and every pixel shader that is drawn with them, into the scene's targets (with its depth buffer)
	auto mesh = [&](ID3D11VertexShader* vs, ID3D11InputLayout* layout, UINT stride, ID3D11GeometryShader* gs, ID3D11PixelShader* ps,
		D3D11_PRIMITIVE_TOPOLOGY topology) {
		if (!vs || !layout || !zeroVB)
			return;
		const UINT offset = 0, defaultsStride = 48;	// DEFAULTS_SIZE (d3d8on11_draw.cpp): stream 1 is the defaults of the absent parts
		ID3D11Buffer* vbs[2] = { zeroVB, m_vertexDefaults };
		const UINT strides[2] = { stride, defaultsStride }, offsets[2] = { offset, offset };
		m_context->IASetVertexBuffers(0, m_vertexDefaults ? 2 : 1, vbs, strides, offsets);
		m_context->IASetInputLayout(layout);
		m_context->IASetPrimitiveTopology(topology);
		m_context->VSSetShader(vs, nullptr, 0);
		m_context->GSSetShader(gs, nullptr, 0);
		m_context->PSSetShader(ps, nullptr, 0);
		for (auto& t : sceneTargets)
		{
			m_context->OMSetRenderTargets(1, &t.rtv, t.dsv);
			m_context->Draw(topology == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST ? 1 : 3, 0);
			++draws;
		}
	};
	const DWORD mainFvf = s_warmFvfs[0];
	const UINT mainStride = 36;	// XYZ, NORMAL, DIFFUSE, TEX1
	ID3D11InputLayout* mainLayout = InputLayout(mainFvf);
	const D3D11_PRIMITIVE_TOPOLOGY tri = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
	for (DWORD fvf : s_warmFvfs)
	{
		UINT stride = (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW ? 16 : 12;
		if (fvf & D3DFVF_NORMAL)
			stride += 12;
		if (fvf & D3DFVF_DIFFUSE)
			stride += 4;
		if (fvf & D3DFVF_SPECULAR)
			stride += 4;
		stride += 8 * ((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
		ID3D11InputLayout* layout = InputLayout(fvf);
		mesh(m_ffVS, layout, stride, nullptr, m_ffPS1, tri);
		mesh(m_ffVS, layout, stride, nullptr, m_ffPS2, tri);
	}
	std::vector<ID3D11PixelShader*> ffFamily = { m_ffPS, m_ffPS1, m_ffPS2 };
	if (soft)
		for (const Blob& b : { WARM_BLOB(ff_ps_soft), WARM_BLOB(ff_ps_soft1), WARM_BLOB(ff_ps_soft2) })
			ffFamily.push_back(tempPS(b));
	if (lit)
		for (const Blob& b : { WARM_BLOB(ff_ps_lit), WARM_BLOB(ff_ps_lit1), WARM_BLOB(ff_ps_lit2) })
			ffFamily.push_back(tempPS(b));
	if (taa)
		for (const Blob& b : { WARM_BLOB(taa_reactive_ps), WARM_BLOB(ff_ps_reactive), WARM_BLOB(ff_ps_reactive1), WARM_BLOB(ff_ps_reactive2) })
			ffFamily.push_back(tempPS(b));
	if (water)
		for (const Blob& b : { WARM_BLOB(water_trapezoid_ps), WARM_BLOB(water_river_ps) })
			ffFamily.push_back(tempPS(b));
	if (ms && m_worldSettings.msaaBlend != 0)
		for (const Blob& b : { WARM_BLOB(worldtarget_msaacover_ps), WARM_BLOB(worldtarget_msaaaverage_ps), WARM_BLOB(worldtarget_msaablend_ps),
				WARM_BLOB(worldtarget_msaacovercount_ps) })
			ffFamily.push_back(tempPS(b));
	for (LegacyShader* s : legacyPS)
		ffFamily.push_back(s->ps);
	for (ID3D11PixelShader* ps : ffFamily)
	{
		if (!ps)
			continue;
		mesh(m_ffVS, mainLayout, mainStride, nullptr, ps, tri);
		if (m_ffGSWrap)
			mesh(m_ffVS, mainLayout, mainStride, m_ffGSWrap, ps, tri);
		if (m_ffGSPoint)
			mesh(m_ffVS, mainLayout, mainStride, m_ffGSPoint, ps, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
	}
	if (nm)
	{
		ID3D11VertexShader* nmVS = m_nmVS ? m_nmVS : tempVS(WARM_BLOB(ff_vs_nm));
		ID3D11PixelShader* nmPS[7] = { m_nmPS, m_nmPS1, m_nmPS2, m_nmTerrainPS[0], m_nmTerrainPS[1], m_nmTerrainPS[2], m_nmTerrainPS[3] };
		for (ID3D11PixelShader* ps : nmPS)
			mesh(nmVS, mainLayout, mainStride, nullptr, ps, tri);
	}
	if (shadows)
	{
		ID3D11VertexShader* caster = tempVS(WARM_BLOB(shadow_caster_vs));
		mesh(caster, mainLayout, mainStride, nullptr, nullptr, tri);
		mesh(caster, mainLayout, mainStride, nullptr, tempPS(WARM_BLOB(shadow_caster_alpha_ps)), tri);
	}
	if (taa)
		mesh(tempVS(WARM_BLOB(taa_velocity_vs)), mainLayout, mainStride, nullptr, tempPS(WARM_BLOB(taa_velocity_ps)), tri);
	// The ports' own vertex shaders with their declarations' layouts (vertex part only: no pixel shader)
	for (LegacyShader* s : legacyVS)
	{
		if (!s->vs || !s->layout || !zeroVB)
			continue;
		const UINT stride = 64, offset = 0;	// any stride: the vertices are zeros
		ID3D11Buffer* vbs[4] = { zeroVB, zeroVB, zeroVB, zeroVB };
		const UINT strides[4] = { stride, stride, stride, stride }, offsets[4] = { offset, offset, offset, offset };
		m_context->IASetVertexBuffers(0, 4, vbs, strides, offsets);
		m_context->IASetInputLayout(s->layout);
		m_context->IASetPrimitiveTopology(tri);
		m_context->VSSetShader(s->vs, nullptr, 0);
		m_context->GSSetShader(nullptr, nullptr, 0);
		m_context->PSSetShader(nullptr, nullptr, 0);
		for (auto& t : sceneTargets)
		{
			m_context->OMSetRenderTargets(1, &t.rtv, t.dsv);
			m_context->Draw(3, 0);
			++draws;
		}
	}
	QueryPerformanceCounter(&t1);

	// 3. Wait until the GPU ran them all: the driver's compiles are done before the match starts (at most 3 s)
	bool waited = false;
	{
		ID3D11Query* q = nullptr;
		D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 };
		if (SUCCEEDED(m_device->CreateQuery(&qd, &q)))
		{
			m_context->End(q);
			m_context->Flush();
			BOOL done = FALSE;
			LARGE_INTEGER now;
			for (;;)
			{
				const HRESULT hr = m_context->GetData(q, &done, sizeof(done), 0);
				if (hr == S_OK && done)
				{
					waited = true;
					break;
				}
				if (FAILED(hr))
					break;
				QueryPerformanceCounter(&now);
				if ((double)(now.QuadPart - t0.QuadPart) / freq.QuadPart > 3.0)
					break;
				Sleep(0);
			}
			q->Release();
		}
	}

	// 4. Everything the game's draws rely on is bound again at their next draw
	m_context->IASetInputLayout(nullptr);
	m_context->VSSetShader(nullptr, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(nullptr, nullptr, 0);
	m_context->RSSetState(nullptr);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	for (IUnknown* u : temps)
		u->Release();
	for (auto& t : sceneTargets)
		t.Release();
	for (auto& t : passTargets)
		t.Release();
	SafeRelease(zeroVB);
	SafeRelease(noCull);
	QueryPerformanceCounter(&t2);
	m_warmDone = true;
	m_warmMs = (double)(t2.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
	Log("D3D8on11: prewarm: %u draws (%zu ported pixel / %zu vertex shaders, %u sample(s)%s%s%s%s%s%s%s%s) in %.1f ms (%.1f ms submitting, GPU %s)",
		draws, legacyPS.size(), legacyVS.size(), m_sampleCount, hdr ? ", HDR" : "", shadows ? ", shadows" : "", ao ? ", AO" : "", soft ? ", soft" : "",
		lit ? ", lit fx" : "", nm ? ", normal maps" : "", water ? ", water" : "", taa ? ", TAA" : "", m_warmMs,
		(double)(t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart, waited ? "done" : "not waited for");
	if (m_profile.enabled)
		WarmProbeLine("prewarm: %u draws in %.1f ms (%.1f submitting, GPU %s)", draws, m_warmMs,
			(double)(t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart, waited ? "done" : "not waited for");
	return true;
}

void NativeDevice8::WarmProbeSummary()
{
	if (m_warmProbeFile)
		WarmProbeLine("summary: %llu draws bound a new combination, %.1f ms in all (longest %.2f ms, %llu of 1 ms or more, %llu of 2 ms or more); prewarm %s",
			m_warmNewCombos, m_warmNewMs, m_warmNewMaxMs, m_warmNewOver1, m_warmStalls, m_warmDone ? "ran" : "did not run");
}

void NativeDevice8::ReleaseWarm()
{
	m_warmDone = false;	// new device objects: warmed again at the next PrepareFeatures
	m_warmSeen.clear();
}

// ---------------------------------------------------------------------------------------------------
// -d3d11Profile: first-use stalls (<profile>.firstuse.txt)

void NativeDevice8::WarmProbeLine(const char* format, ...)
{
	if (!m_warmProbeFile)
	{
		if (m_warmProbeFailed || GetConfig().profileFile.empty())
			return;
		const std::string path = GetConfig().profileFile + ".firstuse.txt";
		m_warmProbeFile = fopen(path.c_str(), "wb");
		if (!m_warmProbeFile)
		{
			m_warmProbeFailed = true;
			return;
		}
		fprintf(m_warmProbeFile, "# present, ms, what (draws of 1 ms or more that bound a new shader/layout combination, other draws of 4 ms or more; a summary every 6000 presents)\n");
	}
	char buf[512];
	va_list args;
	va_start(args, format);
	vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);
	fprintf(m_warmProbeFile, "%llu %s\n", m_presents, buf);
	fflush(m_warmProbeFile);
}

void NativeDevice8::WarmNoteBound(const void* vs, const void* gs, const void* ps, const void* layout)
{
	if (m_warmSeen.insert(std::make_tuple(vs, gs, ps, layout)).second)
		m_warmProbeNew = true;
}

void NativeDevice8::WarmProbeEnd(const LARGE_INTEGER& t0, unsigned long long created0)
{
	LARGE_INTEGER t1, freq;
	QueryPerformanceCounter(&t1);
	QueryPerformanceFrequency(&freq);
	const double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
	// of which textures, buffers and states made inside this draw (not a shader's compile)
	const double createdMs = (double)(m_profile.ticks[PROF_TEXTURE_CREATE] + m_profile.ticks[PROF_BUFFER_CREATE] + m_profile.ticks[PROF_STATE_CREATE] -
		created0) * 1000.0 / freq.QuadPart;
	if (m_warmProbeNew)
	{
		++m_warmNewCombos;
		m_warmNewMs += ms;
		if (ms > m_warmNewMaxMs)
			m_warmNewMaxMs = ms;
		if (ms >= 1.0)
			++m_warmNewOver1;
		if (ms >= 2.0)
			++m_warmStalls;
		if (ms >= 1.0)
			WarmProbeLine("%.2f first use (combination %llu, stall %llu; %.2f ms of it making textures/buffers/states)", ms, m_warmNewCombos, m_warmStalls, createdMs);
	}
	else if (ms >= 4.0)
	{
		WarmProbeLine("%.2f slow draw (no new combination; %.2f ms of it making textures/buffers/states)", ms, createdMs);
	}
	m_warmProbeNew = false;
}

} // namespace d3d8on11
