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


// D3D8on11 native renderer, F7 chunk 2 (normal maps on units and buildings, docs\plans\F7-normalmaps.md): bricks, panels,
// rivets and tracks catch the light per pixel instead of only per vertex.
//
// The game arms each OPAQUE pass of the world (SetNormalMapFrame). There, every draw that qualifies (NmDrawWanted: the
// fixed-function vertex path, untransformed lit vertices with a normal, a 2D texture on stage 0 with its coordinates from the
// vertex, no blending, triangles, no geometry shader, drawn into the world) gets a twin of the fixed-function shaders
// (vs_main_nm, ps_main_nm*, shaders\ff.hlsl). The twin computes the classic colour exactly as before and adds a lighting delta
// to the vertex-lit diffuse colour: for each light, diffuse x attenuation x (sat(Np.L) - sat(Ng.L)) x the material's diffuse.
// With a flat normal (Np = Ng) the delta is exactly 0. The normal is derived per pixel from the stage-0 texture's luminance as a
// height field (nothing is loaded; companion normal-map files are the next chunk), or a testing aid (flat, bumps).
//
// With the settings off (the default) SetNormalMapFrame refuses every pass, so PrepareDraw's whole cost is one test of m_nmArmed
// and the picture is the classic one by construction.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "ff_vs_nm.h"
#include "ff_ps_nm.h"
#include "ff_ps_nm1.h"
#include "ff_ps_nm2.h"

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

/// b10 and b11 are free in the fixed-function pixel shader (b0 its constants, b5 W3c's fix-up, b6 the shadow caster, b7 F6, b8 F8's water).
const UINT NM_VS_CONSTANT_SLOT = 10;
const UINT NM_CONSTANT_SLOT = 11;
/// t24 is free (t0-t15 stages, t16-t19 W3c's fix-up, t20 F6, t21-t23 F8's water): the draw's linked normal map
const UINT NM_COMPANION_SLOT = 24;

/// Reasons an OPAQUE draw of an armed pass is not normal-mapped (summary line)
enum NmRefusal
{
	NM_REFUSE_PASS = 0,	///< not drawn inside OPAQUE (the innermost pass)
	NM_REFUSE_TARGET,	///< not drawn into the world (another render target)
	NM_REFUSE_SHADER,	///< a ported D3D8 vertex or pixel shader, pre-transformed vertices or no normal in the vertex
	NM_REFUSE_UNLIT,	///< lighting off (prelit vertex colours)
	NM_REFUSE_TEXTURE,	///< no 2D texture on stage 0, or its coordinates are generated or projected
	NM_REFUSE_STATE,	///< blended, not triangles, or a geometry shader (D3DRS_WRAPn)
	NM_REFUSE_COUNT
};
const char* const s_nmRefusalNames[NM_REFUSE_COUNT] = { "outside Opaque", "other target", "shader or vertex type", "unlit", "texture", "render state" };
const char* const s_nmSourceNames[REMASTER_NM_SOURCE_COUNT] = { "flat (testing aid)", "derived", "bumps (testing aid)" };

bool InRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 18

BOOL NativeDevice8::SetNormalMapSettings(const RemasterNormalMapSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterNormalMapSettings))
	{
		LogOnce("nm.settings.size", "SetNormalMapSettings: wrong size %u (expected %u); the settings are unchanged", settings ? settings->size : 0u,
			(unsigned)sizeof(RemasterNormalMapSettings));
		return FALSE;
	}
	const RemasterNormalMapSettings& s = *settings;
	bool reservedZero = true;
	for (UINT r : s.reserved)
		reservedZero = reservedZero && r == 0;
	const bool ok = s.enabled <= 1u && s.source < (UINT)REMASTER_NM_SOURCE_COUNT && InRange(s.strength, 0.0f, 4.0f) && InRange(s.derivedScale, 0.0f, 64.0f)
		&& s.flipY <= 1u && s.companions <= 1u && reservedZero;
	if (!ok)
	{
		LogOnce("nm.settings.invalid", "SetNormalMapSettings: refused (enabled %u, source %u, strength %g, derived scale %g, flip %u); the settings are unchanged",
			s.enabled, s.source, (double)s.strength, (double)s.derivedScale, s.flipY);
		return FALSE;
	}
	if (memcmp(&s, &m_nmSettings, sizeof(s)) != 0)
	{
		Log("D3D8on11: normal maps: %s, source %s%s, strength %g, derived height scale %g%s", s.enabled ? "on" : "off", s_nmSourceNames[s.source],
			s.companions ? " (linked normal maps first)" : "", (double)s.strength, (double)s.derivedScale, s.flipY ? ", green flipped (testing aid)" : "");
		m_nmSettings = s;
		m_nmUploadedValid = false;
	}
	if (!s.enabled)
		m_nmArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetNormalMapFrame(BOOL armed)
{
	m_nmArmed = false;
	if (!armed)
		return FALSE;
	if (!m_nmSettings.enabled || m_nmFailed)
	{
		++m_nmFramesRefused;
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_OPAQUE)
	{
		++m_nmFramesRefused;
		LogOnce("nm.frame.pass", "SetNormalMapFrame outside an Opaque pass inside World (present %llu); nothing is normal-mapped in it", m_presents);
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !NmEnsureObjects())
	{
		++m_nmFramesRefused;
		return FALSE;
	}
	m_nmArmed = true;
	++m_nmFrames;
	return TRUE;
}

BOOL NativeDevice8::SetCompanionTextures(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* normal)
{
	GpuTexture* d = (diffuse && diffuse->GetType() == D3DRTYPE_TEXTURE) ? GetGpuTexture(diffuse) : nullptr;
	if (!d)
	{
		LogOnce("nm.link.diffuse", "SetCompanionTextures: the diffuse texture is not a 2D texture of this device; nothing linked");
		return FALSE;
	}
	if (normal)
	{
		GpuTexture* n = normal->GetType() == D3DRTYPE_TEXTURE ? GetGpuTexture(normal) : nullptr;
		const D3DFORMAT f = n ? n->Format() : D3DFMT_UNKNOWN;
		if (!n || n == d || (f != D3DFMT_A8R8G8B8 && f != D3DFMT_X8R8G8B8 && f != D3DFMT_DXT5))
		{
			LogOnce("nm.link.normal", "SetCompanionTextures: the normal map is not a 2D A8R8G8B8, X8R8G8B8 or DXT5 texture of this device (format %d); nothing linked",
				(int)f);
			return FALSE;
		}
		++m_nmLinks;
	}
	d->SetNormalCompanion(normal);
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes and the draws

void NativeDevice8::NmAtMarker(RemasterPass pass, BOOL begin)
{
	if (!begin && (pass == REMASTER_PASS_OPAQUE || pass == REMASTER_PASS_WORLD))
		m_nmArmed = false;
}

bool NativeDevice8::NmDrawWanted(D3DPRIMITIVETYPE type, DWORD fvf, bool legacy, bool geometryShader)
{
	// Only called while armed (PrepareDraw tests that first).
	UINT reason = NM_REFUSE_COUNT;
	const DWORD* rs = m_renderStates;
	const DWORD* t0 = m_textureStageStates[0];
	if (m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_OPAQUE || m_nativeDrawActive)
		reason = NM_REFUSE_PASS;
	else if (m_renderTarget != m_backBuffer)
		reason = NM_REFUSE_TARGET;
	else if (legacy || (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW || !(fvf & D3DFVF_NORMAL))
		reason = NM_REFUSE_SHADER;
	else if (!rs[D3DRS_LIGHTING])
		reason = NM_REFUSE_UNLIT;
	else if (!m_textures[0] || m_textures[0]->GetType() != D3DRTYPE_TEXTURE || (t0[D3DTSS_TEXCOORDINDEX] & 0xFFFF0000) != 0
		|| (t0[D3DTSS_TEXTURETRANSFORMFLAGS] & D3DTTFF_PROJECTED) != 0 || t0[D3DTSS_COLOROP] == D3DTOP_DISABLE)
		reason = NM_REFUSE_TEXTURE;
	else if (rs[D3DRS_ALPHABLENDENABLE] || type < D3DPT_TRIANGLELIST || geometryShader)
		reason = NM_REFUSE_STATE;
	if (reason != NM_REFUSE_COUNT)
	{
		++m_nmRefused[reason];
		return false;
	}
	// The linked normal map (with companions on): its D3D11 view, and how its channels hold X and Y
	m_nmDrawCompanion = 0;
	m_nmDrawCompanionSRV = nullptr;
	if (m_nmSettings.companions)
	{
		GpuTexture* d = GetGpuTexture(m_textures[0]);
		IDirect3DBaseTexture8* normal = d ? d->NormalCompanion() : nullptr;
		GpuTexture* n = normal ? GetGpuTexture(normal) : nullptr;
		ID3D11ShaderResourceView* srv = n ? n->SRV() : nullptr;
		if (srv)
		{
			m_nmDrawCompanion = n->Format() == D3DFMT_DXT5 ? 2u : 1u;
			m_nmDrawCompanionSRV = srv;
			++m_nmCompanionDraws;
		}
	}
	++m_nmDraws;
	return true;
}

void NativeDevice8::NmBind()
{
	float c[8];
	c[0] = m_nmSettings.strength;
	c[1] = m_nmSettings.derivedScale;
	c[2] = m_nmSettings.flipY ? -1.0f : 1.0f;
	c[3] = 0.0f;
	const UINT mode[4] = { m_nmSettings.source,
		m_debugView == REMASTER_DEBUG_VIEW_NORMALS ? 1u : (m_debugView == REMASTER_DEBUG_VIEW_NM_COVERAGE ? 2u : 0u), m_nmDrawCompanion, 0u };
	memcpy(&c[4], mode, sizeof(mode));
	if (!m_nmUploadedValid || memcmp(c, m_nmUploaded, sizeof(c)) != 0)
	{
		m_context->UpdateSubresource(m_nmConstants, 0, nullptr, c, 0, 0);
		memcpy(m_nmUploaded, c, sizeof(c));
		m_nmUploadedValid = true;
	}
	// Rebound on every twin draw (never trusted from a cache: other passes bind their own constant buffers)
	m_context->PSSetConstantBuffers(NM_VS_CONSTANT_SLOT, 1, &m_vsConstants11);
	m_context->PSSetConstantBuffers(NM_CONSTANT_SLOT, 1, &m_nmConstants);
	if (m_nmDrawCompanionSRV)
		m_context->PSSetShaderResources(NM_COMPANION_SLOT, 1, &m_nmDrawCompanionSRV);
}

bool NativeDevice8::NmEnsureObjects()
{
	if (m_nmFailed)
		return false;
	if (m_nmVS)
		return true;
	HRESULT hr = m_device->CreateVertexShader(g_ff_vs_nm, sizeof(g_ff_vs_nm), nullptr, &m_nmVS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ff_ps_nm, sizeof(g_ff_ps_nm), nullptr, &m_nmPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ff_ps_nm1, sizeof(g_ff_ps_nm1), nullptr, &m_nmPS1);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ff_ps_nm2, sizeof(g_ff_ps_nm2), nullptr, &m_nmPS2);
	if (SUCCEEDED(hr))
	{
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = sizeof(m_nmUploaded);
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		hr = m_device->CreateBuffer(&bd, nullptr, &m_nmConstants);
		m_nmUploadedValid = false;
	}
	if (FAILED(hr))
	{
		LogOnce("nm.create", "normal maps: creating the shaders or constants failed (0x%08lX); off until the next Reset", (unsigned long)hr);
		ReleaseNormalMaps();
		m_nmFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ReleaseNormalMaps()
{
	SafeRelease(m_nmVS);
	SafeRelease(m_nmPS);
	SafeRelease(m_nmPS1);
	SafeRelease(m_nmPS2);
	SafeRelease(m_nmConstants);
	m_nmUploadedValid = false;
	m_nmArmed = false;
	m_nmFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogNormalMapSummary()
{
	if (!m_nmSettings.enabled && !m_nmFrames && !m_nmFramesRefused)
		return;
	char refused[512] = "";
	for (int i = 0; i < NM_REFUSE_COUNT; ++i)
	{
		if (!m_nmRefused[i])
			continue;
		char part[64];
		snprintf(part, sizeof(part), "%s%s %llu", refused[0] ? ", " : "", s_nmRefusalNames[i], m_nmRefused[i]);
		strncat(refused, part, sizeof(refused) - strlen(refused) - 1);
	}
	char buf[768];
	snprintf(buf, sizeof(buf), "%llu armed passes (%llu refused), %llu normal-mapped draws (%llu primitives, %llu with a linked normal map; %llu links); "
		"draws of armed passes not normal-mapped: %s", m_nmFrames, m_nmFramesRefused, m_nmDraws, m_nmPrimitives, m_nmCompanionDraws, m_nmLinks,
		refused[0] ? refused : "none");
	Log("D3D8on11: normal maps: %s", buf);
	TraceNote("device", "normalmaps", buf);
}

} // namespace d3d8on11
