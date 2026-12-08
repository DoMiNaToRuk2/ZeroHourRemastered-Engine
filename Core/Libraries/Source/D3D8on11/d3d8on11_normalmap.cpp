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
//
// F7 chunk 3 (the terrain): with settings.terrain the game also arms each TERRAIN pass after giving the terrain's global lights
// (SetNormalMapTerrainLights). There the base terrain draws (the terrain.pso, terrainnoise.pso and terrainnoise2.pso ports, which
// draw lerp(tile, blend tile, v0.a) x v0 (x clouds x light map) with the lighting baked into v0 by the game) get a twin
// (ps_terrain*_nm, shaders\legacy.hlsl) that adds the same kind of delta to v0.rgb for the terrain lights. The geometric normal is
// the triangle's own (from the derivatives of the position), the detail normal comes from the blended tile colour's luminance
// as a height field in screen space (surface gradient: no tangents, so flipped and rotated tiles and the blend tile all work).

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "ff_vs_nm.h"
#include "ff_ps_nm.h"
#include "ff_ps_nm1.h"
#include "ff_ps_nm2.h"
#include "legacy_ps_terrain_nm.h"
#include "legacy_ps_terrainnoise_nm.h"
#include "legacy_ps_terrainnoise2_nm.h"
#include "legacy_ps_roadnoise2_nm.h"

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
/// F7 chunk 4: t26, the draw's linked roughness map (review pass 10: t25 is F8's sky plane, WATER_SKY_SLOT, on f8-water)
const UINT NM_ROUGH_SLOT = 26;
/// b11's size: params, mode; F7 chunk 3: three terrain light directions, three diffuse colours, (count, height per luminance)
const UINT NM_CONSTANT_FLOATS = 36;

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
		&& s.flipY <= 1u && s.companions <= 1u && s.terrain <= 1u && InRange(s.specular, 0.0f, 1.0f) && reservedZero;
	if (!ok)
	{
		LogOnce("nm.settings.invalid", "SetNormalMapSettings: refused (enabled %u, source %u, strength %g, derived scale %g, flip %u); the settings are unchanged",
			s.enabled, s.source, (double)s.strength, (double)s.derivedScale, s.flipY);
		return FALSE;
	}
	if (memcmp(&s, &m_nmSettings, sizeof(s)) != 0)
	{
		Log("D3D8on11: normal maps: %s, source %s%s, strength %g, derived height scale %g%s%s, specular %g", s.enabled ? "on" : "off", s_nmSourceNames[s.source],
			s.companions ? " (linked normal maps first)" : "", (double)s.strength, (double)s.derivedScale, s.flipY ? ", green flipped (testing aid)" : "",
			s.terrain ? ", the terrain too" : "", (double)s.specular);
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
	const int inner = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || (inner != (int)REMASTER_PASS_OPAQUE && inner != (int)REMASTER_PASS_TERRAIN))
	{
		++m_nmFramesRefused;
		LogOnce("nm.frame.pass", "SetNormalMapFrame outside an Opaque or Terrain pass inside World (present %llu); nothing is normal-mapped in it", m_presents);
		return FALSE;
	}
	if (inner == (int)REMASTER_PASS_TERRAIN && (!m_nmSettings.terrain || m_nmTerrainLights.size == 0))
	{
		// F7 chunk 3: the terrain only with settings.terrain and its lights
		++m_nmFramesRefused;
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive || !NmEnsureObjects())
	{
		++m_nmFramesRefused;
		return FALSE;
	}
	m_nmArmed = true;
	m_nmTerrainPass = inner == (int)REMASTER_PASS_TERRAIN;
	++m_nmFrames;
	return TRUE;
}

BOOL NativeDevice8::SetNormalMapTerrainLights(const RemasterNormalMapTerrainLights* lights)
{
	if (!lights || lights->size != sizeof(RemasterNormalMapTerrainLights))
	{
		LogOnce("nm.terrain.size", "SetNormalMapTerrainLights: wrong size %u (expected %u); the lights are unchanged", lights ? lights->size : 0u,
			(unsigned)sizeof(RemasterNormalMapTerrainLights));
		return FALSE;
	}
	const RemasterNormalMapTerrainLights& l = *lights;
	bool ok = l.count <= 3u && InRange(l.texelWorld, 0.001f, 100.0f) && l.reserved[0] == 0 && l.reserved[1] == 0 && l.reserved[2] == 0;
	for (UINT i = 0; ok && i < l.count; ++i)
	{
		const float len2 = l.toLight[i][0] * l.toLight[i][0] + l.toLight[i][1] * l.toLight[i][1] + l.toLight[i][2] * l.toLight[i][2];
		ok = InRange(len2, 1e-6f, 1e6f) && InRange(l.diffuse[i][0], 0.0f, 2.0f) && InRange(l.diffuse[i][1], 0.0f, 2.0f) && InRange(l.diffuse[i][2], 0.0f, 2.0f);
	}
	if (!ok)
	{
		LogOnce("nm.terrain.invalid", "SetNormalMapTerrainLights: refused (count %u, texel %g); the lights are unchanged", l.count, (double)l.texelWorld);
		return FALSE;
	}
	m_nmTerrainLights = l;
	m_nmUploadedValid = false;
	return TRUE;
}

BOOL NativeDevice8::SetCompanionRoughness(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* rough)
{
	GpuTexture* d = (diffuse && diffuse->GetType() == D3DRTYPE_TEXTURE) ? GetGpuTexture(diffuse) : nullptr;
	if (!d)
	{
		LogOnce("nm.rough.diffuse", "SetCompanionRoughness: the diffuse texture is not a 2D texture of this device; nothing linked");
		return FALSE;
	}
	if (rough)
	{
		GpuTexture* r = rough->GetType() == D3DRTYPE_TEXTURE ? GetGpuTexture(rough) : nullptr;
		const D3DFORMAT f = r ? r->Format() : D3DFMT_UNKNOWN;
		if (!r || r == d || (f != D3DFMT_A8R8G8B8 && f != D3DFMT_X8R8G8B8 && f != D3DFMT_DXT1 && f != D3DFMT_DXT5))
		{
			LogOnce("nm.rough.format", "SetCompanionRoughness: the roughness map is not a 2D DXT1, DXT5, A8R8G8B8 or X8R8G8B8 texture of this device (format %d); "
				"nothing linked", (int)f);
			return FALSE;
		}
		++m_nmRoughLinks;
	}
	d->SetRoughCompanion(rough);
	return TRUE;
}

BOOL NativeDevice8::SetNormalMapTerrainClass(UINT cls)
{
	if (cls > 1u)
		return FALSE;
	m_nmTerrainClass = cls;
	return TRUE;
}

ID3D11PixelShader* NativeDevice8::NmTerrainShader(D3DPRIMITIVETYPE type, DWORD fvf, const LegacyShader* legacyVS, const LegacyShader* legacyPS, bool wrap,
	bool* ff)
{
	// Only called while armed in TERRAIN. The base terrain: one of the three terrain ports over the fixed-function vertex path
	// (untransformed vertices), opaque triangles into the world. 3b: terrain detail (class 1: roads, 3-way blend tiles) through
	// the roadnoise2.pso port or the fixed-function stages, opaque or alpha-blended.
	*ff = false;
	m_nmDrawDetailFF = false;
	m_nmDrawCompanion = 0;
	m_nmDrawCompanionSRV = nullptr;
	m_nmDrawRoughSRV = nullptr;
	int k = -1;
	if (legacyPS && legacyPS->entry)
	{
		const unsigned long long h = legacyPS->entry->hash;
		k = h == 0x917FA22BD1875279ull ? 0 : h == 0xFC4B1CC02AE4C67Aull ? 1 : h == 0x8486A35F8E380A89ull ? 2 : -1;
		if (k < 0 && m_nmTerrainClass == 1u && h == 0xC87A4458147F757Aull)
			k = 3;	// roadnoise2.pso
	}
	const bool common = !legacyVS && (fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW && m_renderTarget == m_backBuffer && !m_nativeDrawActive
		&& type >= D3DPT_TRIANGLELIST && !wrap && m_passDepth > 0 && m_passStack[m_passDepth - 1] == (int)REMASTER_PASS_TERRAIN;
	if (k >= 0 && k < 3)
	{
		if (!common || m_renderStates[D3DRS_ALPHABLENDENABLE] || !m_nmTerrainPS[k])
		{
			++m_nmTerrainRefused;
			return nullptr;
		}
		NmPickCompanion();	// 3c: the normal atlas linked to the colour atlas
		if (NmDrawChangesNothing())
		{
			++m_nmFlatDraws;
			return nullptr;	// the classic terrain port
		}
		++m_nmTerrainDraws;
		return m_nmTerrainPS[k];
	}
	if (m_nmTerrainClass != 1u)
		return nullptr;	// not terrain (not counted: the shroud, scorch marks, tracks and props stay classic)
	// Terrain detail: lighting off (the terrain's baked colours), stage 0 a 2D texture at the vertex's coordinates, opaque or
	// blended by its alpha (never a multiply: nothing like the shroud)
	const DWORD* rs = m_renderStates;
	const DWORD* t0 = m_textureStageStates[0];
	const bool blendOk = !rs[D3DRS_ALPHABLENDENABLE] || (rs[D3DRS_SRCBLEND] == D3DBLEND_SRCALPHA && rs[D3DRS_DESTBLEND] == D3DBLEND_INVSRCALPHA);
	const bool textureOk = m_textures[0] && m_textures[0]->GetType() == D3DRTYPE_TEXTURE && (t0[D3DTSS_TEXCOORDINDEX] & 0xFFFF0000) == 0
		&& (t0[D3DTSS_TEXTURETRANSFORMFLAGS] & D3DTTFF_PROJECTED) == 0;
	const bool ok = common && blendOk && textureOk && !rs[D3DRS_LIGHTING] && (k == 3 ? m_nmTerrainPS[3] != nullptr : (!legacyPS && t0[D3DTSS_COLOROP] != D3DTOP_DISABLE));
	if (!ok)
	{
		++m_nmDetailRefused;
		return nullptr;
	}
	NmPickCompanion();	// 3c: a road texture's own normal map
	if (NmDrawChangesNothing())
	{
		++m_nmFlatDraws;
		return nullptr;	// the classic draw
	}
	++m_nmDetailDraws;
	if (k == 3)
		return m_nmTerrainPS[3];
	*ff = true;
	m_nmDrawDetailFF = true;
	return nullptr;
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
	if (!begin && (pass == REMASTER_PASS_OPAQUE || pass == REMASTER_PASS_TERRAIN || pass == REMASTER_PASS_WORLD))
		m_nmArmed = false;
}

bool NativeDevice8::NmDrawWanted(D3DPRIMITIVETYPE type, DWORD fvf, bool legacy, bool geometryShader)
{
	// Only called while armed (PrepareDraw tests that first).
	UINT reason = NM_REFUSE_COUNT;
	const DWORD* rs = m_renderStates;
	const DWORD* t0 = m_textureStageStates[0];
	if (m_nmTerrainPass || m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_OPAQUE || m_nativeDrawActive)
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
	NmPickCompanion();
	if (NmDrawChangesNothing())
	{
		++m_nmFlatDraws;
		return false;
	}
	++m_nmDraws;
	return true;
}

bool NativeDevice8::NmDrawChangesNothing() const
{
	// The twins are not bit-exact with the classic shaders in every case (different shader models and compiler output: 1-4 levels
	// on some pixels), so a draw where the normal cannot change keeps the classic shaders
	const bool nmView = m_debugView == REMASTER_DEBUG_VIEW_NORMALS || m_debugView == REMASTER_DEBUG_VIEW_NM_COVERAGE
		|| m_debugView == REMASTER_DEBUG_VIEW_NM_SPECULAR;
	return m_nmSettings.source == (UINT)REMASTER_NM_SOURCE_FLAT && !m_nmDrawCompanionSRV && !m_nmDrawRoughSRV && !nmView;
}

void NativeDevice8::NmPickCompanion()
{
	// The linked normal map of stage 0's texture (with companions on): its D3D11 view, and how its channels hold X and Y
	m_nmDrawCompanion = 0;
	m_nmDrawCompanionSRV = nullptr;
	m_nmDrawRoughSRV = nullptr;
	if (!m_nmSettings.companions || !m_textures[0] || m_textures[0]->GetType() != D3DRTYPE_TEXTURE)
		return;
	GpuTexture* d = GetGpuTexture(m_textures[0]);
	if (d && m_nmSettings.specular > 0.0f && !m_nmTerrainPass)
	{
		// F7 chunk 4: the roughness map (meshes only)
		IDirect3DBaseTexture8* rough = d->RoughCompanion();
		GpuTexture* r = rough ? GetGpuTexture(rough) : nullptr;
		m_nmDrawRoughSRV = r ? r->SRV() : nullptr;
		if (m_nmDrawRoughSRV)
			++m_nmSpecularDraws;
	}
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

void NativeDevice8::NmBind()
{
	static_assert(sizeof(m_nmUploaded) == NM_CONSTANT_FLOATS * sizeof(float), "b11's size");
	float c[NM_CONSTANT_FLOATS] = {};
	c[0] = m_nmSettings.strength;
	c[1] = m_nmSettings.derivedScale;
	c[2] = m_nmSettings.flipY ? -1.0f : 1.0f;
	c[3] = m_nmSettings.specular;	// F7 chunk 4
	UINT mode[4] = { m_nmSettings.source,
		m_debugView == REMASTER_DEBUG_VIEW_NORMALS ? 1u : m_debugView == REMASTER_DEBUG_VIEW_NM_COVERAGE ? 2u
		: m_debugView == REMASTER_DEBUG_VIEW_NM_SPECULAR ? 3u : 0u, m_nmDrawCompanion, 0u };
	if (m_nmTerrainPass)
	{
		// F7 chunk 3: the terrain lights in view space (towards the light, normalised; the view matrix is row-vector D3D style),
		// their diffuse colours, the count and the height of one unit of luminance in world units
		const D3DMATRIX& v = Transform(D3DTS_VIEW);
		const RemasterNormalMapTerrainLights& l = m_nmTerrainLights;
		for (UINT i = 0; i < l.count && i < 3u; ++i)
		{
			const float x = l.toLight[i][0], y = l.toLight[i][1], z = l.toLight[i][2];
			float d[3] = { x * v._11 + y * v._21 + z * v._31, x * v._12 + y * v._22 + z * v._32, x * v._13 + y * v._23 + z * v._33 };
			const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
			for (int a = 0; a < 3; ++a)
			{
				c[8 + i * 4 + a] = len > 0.0f ? d[a] / len : 0.0f;
				c[20 + i * 4 + a] = l.diffuse[i][a];
			}
		}
		c[32] = (float)l.count;
		c[33] = l.texelWorld;
		mode[3] = m_nmDrawDetailFF ? 1u : 0u;	// PixelMainNM's terrain mode
	}
	c[35] = m_nmDrawRoughSRV ? 1.0f : 0.0f;	// F7 chunk 4: a roughness map at t26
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
	if (m_nmDrawRoughSRV)
		m_context->PSSetShaderResources(NM_ROUGH_SLOT, 1, &m_nmDrawRoughSRV);	// F7 chunk 4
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
		hr = m_device->CreatePixelShader(g_legacy_ps_terrain_nm, sizeof(g_legacy_ps_terrain_nm), nullptr, &m_nmTerrainPS[0]);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_legacy_ps_terrainnoise_nm, sizeof(g_legacy_ps_terrainnoise_nm), nullptr, &m_nmTerrainPS[1]);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_legacy_ps_terrainnoise2_nm, sizeof(g_legacy_ps_terrainnoise2_nm), nullptr, &m_nmTerrainPS[2]);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_legacy_ps_roadnoise2_nm, sizeof(g_legacy_ps_roadnoise2_nm), nullptr, &m_nmTerrainPS[3]);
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
	for (ID3D11PixelShader*& p : m_nmTerrainPS)
		SafeRelease(p);
	SafeRelease(m_nmConstants);
	m_nmUploadedValid = false;
	m_nmArmed = false;
	m_nmTerrainPass = false;
	m_nmTerrainClass = 0;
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
	char buf[1024];
	snprintf(buf, sizeof(buf), "%llu armed passes (%llu refused), %llu normal-mapped draws (%llu primitives, %llu with a linked normal map; %llu links); "
		"draws of armed passes not normal-mapped: %s; terrain: %llu normal-mapped draws (%llu primitives), %llu terrain port draws refused; "
		"terrain detail (roads, blend tiles): %llu normal-mapped draws, %llu refused; specular: %llu draws with a roughness map (%llu links); "
		"%llu draws kept classic (flat source, nothing linked)",
		m_nmFrames, m_nmFramesRefused, m_nmDraws, m_nmPrimitives, m_nmCompanionDraws, m_nmLinks, refused[0] ? refused : "none", m_nmTerrainDraws,
		m_nmTerrainPrimitives, m_nmTerrainRefused, m_nmDetailDraws, m_nmDetailRefused, m_nmSpecularDraws, m_nmRoughLinks, m_nmFlatDraws);
	Log("D3D8on11: normal maps: %s", buf);
	TraceNote("device", "normalmaps", buf);
}

} // namespace d3d8on11
