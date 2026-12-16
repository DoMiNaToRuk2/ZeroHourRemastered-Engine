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


// D3D8on11 native renderer, F8 (water, docs\plans\F8-water.md, chunk 2): the game's own water draws are shaded with depth
// colour, ripples, refraction, a Fresnel sky reflection, a sun glint and a soft shore edge.
//
// The game arms a frame at the TERRAIN pass's begin (SetWaterFrame) when its map has water, and marks its standing-water and
// river draws (SetWaterDraw). At TERRAIN's end the depth buffer (the terrain alone) is copied. At the first marked draw of the
// WATER pass that qualifies (WaterDrawKind), the scene's depth and that copy become one R32G32 view-depth texture, and the
// target drawn so far is copied (resolved with MSAA). The draw then gets ps_water_trapezoid or ps_water_river
// (shaders\water.hlsl) and a blend state that writes the shader's final colour (rgb; the target's alpha, the classic soft-edge
// opacity, is kept). Everything else of the draw is the game's own: vertices, the fixed-function vertex shader, textures,
// depth test, culling and the shroud.
//
// With the settings off (the default) SetWaterFrame refuses every frame, so MarkPass and PrepareDraw each test one flag and the
// picture is the classic one by construction.
//
// G60 (render scale): with a render scale above 1 the world is drawn into the scaled world (W4: m_worldColor and its own depth
// buffer m_worldDepth, renderScale x the back buffer). The water then works there as the shadows and soft particles do (rscale):
// BoundSceneDepth() is the scaled world's depth, the terrain copy, the view-depth texture and the colour copy have the scaled
// size, and the pixel constants (viewport, pixels per unit, copy size) are the scaled pixels', as PrepareDraw scales the D3D11
// viewport. At render scale 1 every size and constant is the one before (the same path).

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "water_vs.h"
#include "water_resolve_ps.h"
#include "water_resolve_ms_ps.h"
#include "water_trapezoid_ps.h"
#include "water_river_ps.h"

#include <math.h>
#include <stdlib.h>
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

/// t21, t22, t23, s8 and b8 are free in the water pixel shaders (t0-t15 the stages, t16-t19 W3c's fix-up, t20 and b7 F6's soft particles).
const UINT WATER_DEPTH_SLOT = 21;
const UINT WATER_COLOR_SLOT = 22;
const UINT WATER_CONSTANT_SLOT = 8;
const UINT WATER_SHADOW_SLOT = 23;	///< chunk 3: F5's shadow map (t23) and its comparison sampler (s8)
const UINT WATER_SAMPLER_SLOT = 8;
// Two independent periodic wind-wave slope fields. Integer harmonics wrap without
// seams, even in the low mip levels. This is built once per device, never on a
// game update or with the simulation RNG. RG and BA carry the two gradients.
static HRESULT CreateWindSlopes(ID3D11Device* device, ID3D11ShaderResourceView** result)
{
    const int side = 256, levels = 9;
    const int count = (side * side * 4 - 1) / 3;
    unsigned char* bytes = static_cast<unsigned char*>(malloc(count * 4));
    if (!bytes) return E_OUTOFMEMORY;
    float cs[side];
    for (int i = 0; i < side; ++i)
        cs[i] = cosf(i * (6.28318531f / side));
    unsigned seed = 0x34d91c07u;
    for (int band = 0; band < 2; ++band)
    {
        const int harmonics = 112;
        struct Mode { int k, l, phase; float dx, dy; } mode[harmonics];
        for (int i = 0; i < harmonics; ++i)
        {
            seed = 1664525u * seed + 1013904223u;
            // Log-spaced wavelengths, with an oblique secondary wind direction.
            float theta = (int(seed >> 16) - 32768) * (1.34f / 32768.0f) + (band ? -0.46f : 0.38f);
            float radius = 5.5f * expf(2.28f * (i + 0.5f) / harmonics);
            int k = int(floorf(radius * cosf(theta) + 0.5f));
            int l = int(floorf(radius * sinf(theta) + 0.5f));
            seed = 1664525u * seed + 1013904223u;
            float amp = (7.85f - 2.15f * i / harmonics) / sqrtf(float(k*k + l*l));
            mode[i] = {k, l, int(seed >> 24), amp * k, amp * l};
        }
        for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x)
        {
            float dx = 128.f, dy = 128.f;
            for (int i = 0; i < harmonics; ++i)
            {
                const Mode& m = mode[i];
                float a = cs[(x*m.k + y*m.l + m.phase) & (side-1)];
                dx += a*m.dx;
                dy += a*m.dy;
            }
            unsigned char* dest = bytes + 4*(y*side+x) + 2*band;
            dest[0] = (unsigned char)(dx < 0.f ? 0.f : dx > 255.f ? 255.f : dx);
            dest[1] = (unsigned char)(dy < 0.f ? 0.f : dy > 255.f ? 255.f : dy);
        }
    }
    D3D11_SUBRESOURCE_DATA images[levels] = {};
    unsigned char* level = bytes;
    for (int i = 0; i < levels; ++i)
    {
        int w = side >> i;
        images[i].pSysMem = level;
        images[i].SysMemPitch = UINT(4*w);
        unsigned char* next = level + 4*w*w;
        for (int y = 0; y < w/2; ++y)
        for (int x = 0; x < w/2; ++x)
        for (int c = 0; c < 4; ++c)
        {
            unsigned char* src = level + 8*(y*w+x) + c;
            next[4*(y*(w/2)+x)+c] = (unsigned char)((src[0] + src[4] + src[4*w] + src[4*w+4] + 2) >> 2);
        }
        level = next;
    }
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = desc.Height = side;
    desc.MipLevels = levels;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* tex = nullptr;
    HRESULT hr = device->CreateTexture2D(&desc, images, &tex);
    free(bytes);
    if (SUCCEEDED(hr))
    {
        hr = device->CreateShaderResourceView(tex, nullptr, result);
        tex->Release();
    }
    return hr;
}

const UINT WATER_WIND_SLOT = 31;
const UINT WATER_SKY_SLOT = 25;	///< chunk 3b: the sky plane's texture (t25; t24 is F7's) and its sampler (s9)
const UINT WATER_SKY_SAMPLER_SLOT = 9;
const UINT WATER_BED_SLOT = 28;	///< version 31: the map's water bed (t28; t26 / t27 are the fixed-function shaders')

/// The classic pixel shaders of the marked draws (d3d8on11_legacy.cpp's registry)
const unsigned long long WATER_PS_TRAPEZOID = 0xDFFC98B068DE7A82ull;
const unsigned long long WATER_PS_RIVER = 0x63222F72D4D2BDFFull;

/// Reasons a marked draw keeps the classic shading (summary line)
enum WaterRefusal
{
	WATER_REFUSE_PASS = 0,	///< not drawn inside WATER (the innermost pass)
	WATER_REFUSE_SHADER,	///< not the classic water pixel shader of its kind (or a ported vertex shader)
	WATER_REFUSE_TARGET,	///< another depth buffer or render target, or the scaled world
	WATER_REFUSE_TERRAIN,	///< no terrain-only depth for this frame
	WATER_REFUSE_PREPARE,	///< the depth or colour copy could not be made
	WATER_REFUSE_COUNT
};
const char* const s_waterRefusalNames[WATER_REFUSE_COUNT] = { "outside Water", "shader", "other target", "no terrain depth", "no copies" };

struct WaterResolveConstants
{
	float proj[4];	///< _33, _34, _43, _44
	float viewport[4];	///< MinZ, 1 / (MaxZ - MinZ), samples, 0
	float play[4];	///< WaterPassConstants b9: playable world bounds
	float edge[4];	///< inverse fade width, fade amount, clear view depth, unused
};

bool InRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 19

BOOL NativeDevice8::SetWaterSettings(const RemasterWaterSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterWaterSettings))
	{
		LogOnce("water.settings.size", "SetWaterSettings: wrong size %u (expected %u); the settings are unchanged", settings ? settings->size : 0u,
			(unsigned)sizeof(RemasterWaterSettings));
		return FALSE;
	}
	const RemasterWaterSettings& s = *settings;
	bool reservedZero = true;
	for (UINT r : s.reserved)
		reservedZero = reservedZero && r == 0;
	const bool ok = s.enabled <= 1u && InRange(s.reflectionStrength, 0.0f, 2.0f) && InRange(s.clarity, 0.0f, 2.0f) && InRange(s.waves, 0.0f, 2.0f)
		&& (s.parts & ~(UINT)(REMASTER_WATER_PART_ALL | REMASTER_WATER_PART_EXTRAS)) == 0 && InRange(s.foam, 0.0f, 2.0f) && s.reflection <= (UINT)REMASTER_WATER_REFLECTION_PLANAR
		&& s.quality <= 1u && reservedZero;
	if (!ok)
	{
		LogOnce("water.settings.invalid", "SetWaterSettings: refused (enabled %u, reflection %g, clarity %g, waves %g, foam %g, mode %u, quality %u, parts 0x%X); "
			"the settings are unchanged", s.enabled, (double)s.reflectionStrength, (double)s.clarity, (double)s.waves, (double)s.foam, s.reflection, s.quality, s.parts);
		return FALSE;
	}
	if (memcmp(&s, &m_waterSettings, sizeof(s)) != 0)
	{
		Log("D3D8on11: water: %s, reflection %g (%s), clarity %g, waves %g, foam %g, quality %s, parts%s%s%s%s%s%s%s%s%s", s.enabled ? "on" : "off",
			(double)s.reflectionStrength, s.reflection == REMASTER_WATER_REFLECTION_SKY ? "sky" : (s.reflection == REMASTER_WATER_REFLECTION_PLANAR ? "planar = screen" : "screen"),
			(double)s.clarity, (double)s.waves, (double)s.foam, s.quality ? "high" : "medium",
			(s.parts & REMASTER_WATER_PART_DEPTH) ? " depth" : "", (s.parts & REMASTER_WATER_PART_REFRACTION) ? " refraction" : "",
			(s.parts & REMASTER_WATER_PART_REFLECTION) ? " reflection" : "", (s.parts & REMASTER_WATER_PART_SPECULAR) ? " specular" : "",
			(s.parts & REMASTER_WATER_PART_SPARKLES) ? " sparkles" : "", (s.parts & REMASTER_WATER_PART_FOAM) ? " foam" : "",
			(s.parts & REMASTER_WATER_PART_SHADOW) ? " shadow" : "", (s.parts & REMASTER_WATER_PART_SHOREWAVES) ? " shorewaves" : "",
			(s.parts & REMASTER_WATER_PART_REFRACT2) ? " refract2" : "");
		m_waterSettings = s;
		m_waterUploadedValid = false;
	}
	if (!s.enabled)
		m_waterArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetWaterFrame(const RemasterWaterFrame* frame)
{
	m_waterArmed = false;
	m_waterTerrainValid = false;
	SafeRelease(m_waterTerrainShared);
	m_waterPrepared = false;
	m_waterSky.texture = nullptr;	// chunk 3b: SetWaterSky follows an accepted frame
	if (!frame)
		return FALSE;
	if (!m_waterSettings.enabled || m_waterFailed)
	{
		++m_waterFramesRefused;
		return FALSE;
	}
	if (frame->size != sizeof(RemasterWaterFrame))
	{
		++m_waterFramesRefused;
		LogOnce("water.frame.size", "SetWaterFrame: wrong size %u (expected %u); classic water", frame->size, (unsigned)sizeof(RemasterWaterFrame));
		return FALSE;
	}
	const RemasterWaterFrame& f = *frame;
	bool ok = InRange(f.shoreDepth, 0.0f, 1000.0f) && InRange(f.minOpacity, 0.0f, 1.0f) && f.additive <= 1u && f.featherLayers <= 5u
		&& InRange(f.rain, 0.0f, 1.0f)	// RemasterWaterRainRipples (NaN refused)
		&& InRange(f.caustics, 0.0f, 1.0f);	// RemasterWaterCaustics (NaN refused)
	float sunLength = 0.0f;
	for (int i = 0; i < 3; ++i)
	{
		ok = ok && InRange(f.sunDirection[i], -1.01f, 1.01f) && InRange(f.sunColor[i], 0.0f, 2.0f) && InRange(f.ambient[i], 0.0f, 2.0f);
		sunLength += f.sunDirection[i] * f.sunDirection[i];
	}
	for (UINT r : f.reserved)
		ok = ok && r == 0;
	ok = ok && InRange(sunLength, 0.81f, 1.21f);
	if (!ok)
	{
		++m_waterFramesRefused;
		LogOnce("water.frame.invalid", "SetWaterFrame: a value out of range (present %llu: sun %g %g %g, shore depth %g, min opacity %g, feather %u); classic water",
			m_presents, (double)f.sunDirection[0], (double)f.sunDirection[1], (double)f.sunDirection[2], (double)f.shoreDepth, (double)f.minOpacity, f.featherLayers);
		return FALSE;
	}
	if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_TERRAIN)
	{
		++m_waterFramesRefused;
		LogOnce("water.frame.pass", "SetWaterFrame outside a Terrain pass inside World (present %llu); classic water in it", m_presents);
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
	{
		++m_waterFramesRefused;
		return FALSE;
	}
	if (m_targetScaled && !m_worldDepthSRV)
	{
		// G60: the scaled world is supported when shaders can read its depth buffer (rscale's view; not made on devices that
		// cannot read a multisampled depth buffer)
		++m_waterFramesRefused;
		LogOnce("water.frame.scaled", "water: the scaled world's depth buffer cannot be read on this device; classic water while the render scale is on");
		return FALSE;
	}
	m_waterFrame = f;
	m_waterShadowAppliesAtArm = m_shadowApplies;	// chunk 3: the shadow map is this frame's if OPAQUE's end applied it
	m_waterArmed = true;
	++m_waterFrames;
	return TRUE;
}

BOOL NativeDevice8::SetWaterDraw(UINT kind, float clock, DWORD shade)
{
	if (kind >= (UINT)REMASTER_WATER_DRAW_KIND_COUNT)
	{
		LogOnce("water.kind", "SetWaterDraw(%u): unknown kind (ignored)", kind);
		return FALSE;
	}
	m_waterDrawKind = kind;
	m_waterClock = (clock == clock) ? clock : 0.0f;	// NaN: 0
	m_waterShade = shade;
	return TRUE;
}

UINT NativeDevice8::WaterDrawsShaded()
{
	return (UINT)m_waterDraws;	// the summary's count of shaded marked draws
}

BOOL NativeDevice8::SetWaterSky(const RemasterWaterSky* sky)
{
	m_waterSky.texture = nullptr;
	if (!m_waterArmed)
		return FALSE;
	if (!sky)
		return TRUE;
	if (sky->size != sizeof(RemasterWaterSky))
	{
		LogOnce("water.sky.size", "SetWaterSky: wrong size %u (expected %u); the sky gradient", sky->size, (unsigned)sizeof(RemasterWaterSky));
		return FALSE;
	}
	const RemasterWaterSky& s = *sky;
	bool ok = s.texture != nullptr && s.texelsPerUnit > 0.0f && s.texelsPerUnit <= 1.0f && InRange(s.scroll[0], -10.0f, 10.0f)
		&& InRange(s.scroll[1], -10.0f, 10.0f) && InRange(s.height, 10.0f, 10000.0f) && s.reserved[0] == 0 && s.reserved[1] == 0;
	for (int i = 0; i < 3; ++i)
		ok = ok && InRange(s.tint[i], 0.0f, 1.0f);
	if (ok && s.texture->GetType() != D3DRTYPE_TEXTURE)
		ok = false;
	GpuTexture* gpu = ok ? GetGpuTexture(s.texture) : nullptr;
	if (!gpu || gpu->Faces() != 1)
	{
		LogOnce("water.sky.invalid", "SetWaterSky: refused (texture %p, density %g, scroll %g %g, height %g); the sky gradient", (void*)s.texture,
			(double)s.texelsPerUnit, (double)s.scroll[0], (double)s.scroll[1], (double)s.height);
		return FALSE;
	}
	m_waterSky = s;
	return TRUE;
}

BOOL NativeDevice8::SetWaterBed(const RemasterWaterBed* bed)
{
	m_waterBedTexels.clear();
	m_waterBedTexels.shrink_to_fit();
	m_waterBedSize[0] = m_waterBedSize[1] = 0;
	m_waterBedFailed = false;
	SafeRelease(m_waterBedSRV);
	m_waterUploadedValid = false;
	if (!bed)
		return TRUE;
	if (bed->size != sizeof(RemasterWaterBed))
	{
		LogOnce("water.bed.size", "SetWaterBed: wrong size %u (expected %u); no water bed", bed->size, (unsigned)sizeof(RemasterWaterBed));
		return FALSE;
	}
	const RemasterWaterBed& b = *bed;
	bool ok = b.texels != nullptr && b.width >= 1 && b.width <= 2048 && b.height >= 1 && b.height <= 2048 && b.texelsPerUnit > 0.0f && b.texelsPerUnit <= 1.0f
		&& InRange(b.origin[0], -100000.0f, 100000.0f) && InRange(b.origin[1], -100000.0f, 100000.0f) && b.reserved[0] == 0 && b.reserved[1] == 0;
	const size_t count = ok ? (size_t)b.width * b.height * 2 : 0;
	for (size_t i = 0; ok && i < count; ++i)
		ok = InRange(b.texels[i], 0.0f, 100000.0f);
	if (!ok)
	{
		LogOnce("water.bed.invalid", "SetWaterBed: refused (%ux%u, %g texels per unit, origin %g %g); no water bed", b.width, b.height, (double)b.texelsPerUnit,
			(double)b.origin[0], (double)b.origin[1]);
		return FALSE;
	}
	m_waterBedTexels.assign(b.texels, b.texels + count);
	m_waterBedSize[0] = b.width;
	m_waterBedSize[1] = b.height;
	m_waterBedOrigin[0] = b.origin[0];
	m_waterBedOrigin[1] = b.origin[1];
	m_waterBedTexelsPerUnit = b.texelsPerUnit;
	Log("D3D8on11: water: bed %ux%u (%g world units per texel) for the standing water's colour", b.width, b.height, 1.0 / (double)b.texelsPerUnit);
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes and the draws

void NativeDevice8::WaterAtMarker(RemasterPass pass, BOOL begin)
{
	// Only called while armed.
	if (begin)
	{
		if (pass == REMASTER_PASS_WATER)
			m_waterPrepared = false;
		return;
	}
	if (pass == REMASTER_PASS_TERRAIN)
	{
		// The depth buffer holds the terrain alone: kept for the visibility clamp (objects under the water).
		m_waterTerrainValid = false;
		ID3D11Texture2D* depth = BoundSceneDepth();	// G60: the automatic depth buffer, or the scaled world's own
		if (m_lost || !m_context || m_nativeDrawActive || !depth)
		{
			m_waterArmed = false;
			return;
		}
		D3D11_TEXTURE2D_DESC dd = {};
		depth->GetDesc(&dd);
		SafeRelease(m_waterTerrainShared);
		// perf (A7): the shadows (or the AO) copied this same depth buffer earlier in this marker call, with no draw in between,
		// into a texture of the same description and view format: the same bytes, so that copy is read instead of making a second
		if (m_shadowTerrainCopies != m_waterShadowCopiesAtMarker && m_shadowTerrainValid && m_shadowTerrainSRV && m_shadowTerrainDepth)
		{
			D3D11_TEXTURE2D_DESC sd = {};
			m_shadowTerrainDepth->GetDesc(&sd);
			if (sd.Width == dd.Width && sd.Height == dd.Height && sd.SampleDesc.Count == dd.SampleDesc.Count
				&& sd.SampleDesc.Quality == dd.SampleDesc.Quality && sd.Format == dd.Format && sd.MipLevels == dd.MipLevels && sd.ArraySize == dd.ArraySize)
			{
				ID3D11ShaderResourceView* none[3] = { nullptr, nullptr, nullptr };
				m_context->PSSetShaderResources(WATER_DEPTH_SLOT, 3, none);
				m_waterTerrainShared = m_shadowTerrainSRV;
				m_waterTerrainShared->AddRef();
				m_waterTerrainValid = true;
				++m_waterTerrainShares;
				return;
			}
		}
		if (m_waterTerrainDepth)
		{
			// G60: made again when the bound depth's size changes (the render scale switched on or off)
			D3D11_TEXTURE2D_DESC cd = {};
			m_waterTerrainDepth->GetDesc(&cd);
			if (cd.Width != dd.Width || cd.Height != dd.Height || cd.SampleDesc.Count != dd.SampleDesc.Count || cd.SampleDesc.Quality != dd.SampleDesc.Quality
				|| cd.Format != dd.Format)
			{
				ID3D11ShaderResourceView* none[3] = { nullptr, nullptr, nullptr };
				m_context->PSSetShaderResources(WATER_DEPTH_SLOT, 3, none);
				SafeRelease(m_waterTerrainSRV);
				SafeRelease(m_waterTerrainDepth);
			}
		}
		if (!m_waterTerrainDepth)
		{
			D3D11_TEXTURE2D_DESC td = dd;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.CPUAccessFlags = 0;
			td.MiscFlags = 0;
			HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_waterTerrainDepth);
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
				hr = m_device->CreateShaderResourceView(m_waterTerrainDepth, &sd, &m_waterTerrainSRV);
			}
			if (FAILED(hr) || !m_waterTerrainSRV)
			{
				Log("D3D8on11: water: the terrain depth copy could not be made (hr 0x%08lX); classic water until the next Reset", (unsigned long)hr);
				TraceNote("unsupported", "water.create", "terrain depth");
				SafeRelease(m_waterTerrainSRV);
				SafeRelease(m_waterTerrainDepth);
				m_waterFailed = true;
				m_waterArmed = false;
				return;
			}
		}
		ID3D11ShaderResourceView* none[3] = { nullptr, nullptr, nullptr };
		m_context->PSSetShaderResources(WATER_DEPTH_SLOT, 3, none);
		m_context->CopyResource(m_waterTerrainDepth, depth);
		m_waterTerrainValid = true;
		++m_waterTerrainCopies;
		return;
	}
	if (pass == REMASTER_PASS_WATER || pass == REMASTER_PASS_WORLD)
	{
		if (m_waterPrepared && m_context)
		{
			ID3D11ShaderResourceView* none[3] = { nullptr, nullptr, nullptr };
			m_context->PSSetShaderResources(WATER_DEPTH_SLOT, 3, none);
		}
		m_waterArmed = false;
		m_waterPrepared = false;
		m_waterTerrainValid = false;
		SafeRelease(m_waterTerrainShared);
		m_waterSky.texture = nullptr;
	}
}

UINT NativeDevice8::WaterDrawKind(const LegacyShader* legacyPS)
{
	// Only called while armed with a kind set (PrepareDraw tests both first).
	UINT reason = WATER_REFUSE_COUNT;
	const UINT kind = m_waterDrawKind;
	if (m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_WATER || m_nativeDrawActive)
		reason = WATER_REFUSE_PASS;
	else if (!legacyPS || !legacyPS->entry || legacyPS->entry->hash != (kind == REMASTER_WATER_DRAW_RIVER ? WATER_PS_RIVER : WATER_PS_TRAPEZOID))
		reason = WATER_REFUSE_SHADER;
	else if (!BoundSceneDepth() || !m_targetDSV || !m_targetRTV)	// G60: the automatic depth buffer, or the scaled world's own
		reason = WATER_REFUSE_TARGET;
	else if (!m_waterTerrainValid)
		reason = WATER_REFUSE_TERRAIN;
	else if (!m_waterPrepared && !WaterPrepare())
		reason = WATER_REFUSE_PREPARE;
	if (reason != WATER_REFUSE_COUNT)
	{
		++m_waterRefused[reason];
		return 0;
	}
	++m_waterDraws;
	return kind;
}

bool NativeDevice8::WaterEnsureObjects(UINT width, UINT height)
{
	if (m_waterFailed)
		return false;
	if (m_waterDepth)
	{
		// G60: the view-depth texture has the bound depth's size; made again when that changes (the render scale)
		D3D11_TEXTURE2D_DESC cd = {};
		m_waterDepth->GetDesc(&cd);
		if (cd.Width != width || cd.Height != height)
		{
			SafeRelease(m_waterDepthSRV);
			SafeRelease(m_waterDepthRTV);
			SafeRelease(m_waterDepth);
		}
	}
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_waterVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_water_vs, sizeof(g_water_vs), nullptr, &m_waterVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_water_resolve_ps, sizeof(g_water_resolve_ps), nullptr, &m_waterResolvePS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_water_resolve_ms_ps, sizeof(g_water_resolve_ms_ps), nullptr, &m_waterResolveMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_water_trapezoid_ps, sizeof(g_water_trapezoid_ps), nullptr, &m_waterPS[0]);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_water_river_ps, sizeof(g_water_river_ps), nullptr, &m_waterPS[1]);
		if (SUCCEEDED(hr))
		{
			what = "wind-wave slopes";
			hr = CreateWindSlopes(m_device, &m_waterWindSRV);
		}
		if (SUCCEEDED(hr))
		{
			what = "constant buffers";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(WaterResolveConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_waterResolveConstants);
			if (SUCCEEDED(hr))
			{
				bd.ByteWidth = sizeof(m_waterUploaded);
				hr = m_device->CreateBuffer(&bd, nullptr, &m_waterConstants);
			}
			m_waterUploadedValid = false;
		}
		if (SUCCEEDED(hr))
		{
			what = "blend state";
			D3D11_BLEND_DESC bd = {};
			bd.RenderTarget[0].BlendEnable = FALSE;
			bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
			bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
			bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
			bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
			bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
			bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
			bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_waterBlend);
		}
		if (SUCCEEDED(hr))
		{
			what = "sampler";	// chunk 3b: the sky plane (linear, wrapped, mipmapped)
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
			sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_waterSampler);
		}
		if (SUCCEEDED(hr))
		{
			// chunk 3d: a comparison sampler kept at s8 while F5's map is not bound (the shader declares s8 as a comparison
			// sampler; with nothing there the debug layer reports D3D11 #390 at every draw)
			what = "comparison sampler";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_waterCmpSampler);
		}
	}
	if (SUCCEEDED(hr) && !m_waterSceneSRV && m_sceneDepth)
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
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_waterSceneSRV);
	}
	if (SUCCEEDED(hr) && !m_waterDepth)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = width;
		td.Height = height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32G32_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		what = "depth texture";
		hr = m_device->CreateTexture2D(&td, nullptr, &m_waterDepth);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_waterDepth, nullptr, &m_waterDepthRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_waterDepth, nullptr, &m_waterDepthSRV);
	}
	if (FAILED(hr) || !m_waterSceneSRV)
	{
		Log("D3D8on11: water: the %s could not be created (hr 0x%08lX%s); classic water until the next Reset", what ? what : "depth view", (unsigned long)hr,
			m_sceneDepth ? "" : ", no automatic depth buffer");
		TraceNote("unsupported", "water.create", what ? what : "depth view");
		ReleaseWater();
		m_waterFailed = true;
		return false;
	}
	return true;
}

bool NativeDevice8::WaterPrepare()
{
	// G60: the copies have the bound depth's size: the back buffer's, or the scaled world's with a render scale
	const UINT width = m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth;
	const UINT height = m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight;
	// perf (A7): the copy read is the shadows' when shared this frame, else water's own
	ID3D11Texture2D* terrainCopy = m_waterTerrainDepth;
	ID3D11Resource* sharedRes = nullptr;
	if (m_waterTerrainShared)
	{
		m_waterTerrainShared->GetResource(&sharedRes);
		terrainCopy = static_cast<ID3D11Texture2D*>(sharedRes);
	}
	D3D11_TEXTURE2D_DESC cd = {};
	if (terrainCopy)
		terrainCopy->GetDesc(&cd);
	SafeRelease(sharedRes);
	if (terrainCopy)
	{
		if (cd.Width != width || cd.Height != height)
		{
			LogOnce("water.size", "water: the terrain depth copy (%ux%u) is not the target's size (%ux%u) at the first water draw (present %llu); classic water in that pass",
				cd.Width, cd.Height, width, height, m_presents);
			return false;
		}
	}
	if (!WaterEnsureObjects(width, height))
		return false;
	MsaaRunClose();
	const D3DMATRIX& p = Transform(D3DTS_PROJECTION);
	if (p._34 == 0.0f || p._11 == 0.0f || p._22 == 0.0f)
	{
		LogOnce("water.projection", "water: the projection is not a perspective one at the first water draw (present %llu); classic water in that pass", m_presents);
		return false;
	}

	// 1. The colour drawn so far: the target's texture, single sample (resolved as Present resolves it with MSAA).
	ID3D11Resource* resource = nullptr;
	m_targetRTV->GetResource(&resource);
	ID3D11Texture2D* target = nullptr;
	if (resource)
	{
		resource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&target);
		resource->Release();
	}
	if (!target)
	{
		LogOnce("water.target", "water: the render target is not a 2D texture (present %llu); classic water in that pass", m_presents);
		return false;
	}
	D3D11_TEXTURE2D_DESC td = {};
	target->GetDesc(&td);
	DXGI_FORMAT viewFormat = td.Format;
	DXGI_FORMAT resolveFormat = td.Format;
	if (td.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS)
	{
		viewFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
		resolveFormat = ResolveFormat();
	}
	else if (td.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS)
	{
		viewFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
		resolveFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	}
	else if (td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS)
	{
		viewFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		resolveFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	}
	ID3D11ShaderResourceView* none[3] = { nullptr, nullptr, nullptr };
	m_context->PSSetShaderResources(WATER_DEPTH_SLOT, 3, none);
	if (m_waterColor)
	{
		D3D11_TEXTURE2D_DESC cd = {};
		m_waterColor->GetDesc(&cd);
		if (cd.Width != td.Width || cd.Height != td.Height || cd.Format != td.Format)
		{
			SafeRelease(m_waterColorSRV);
			SafeRelease(m_waterColor);
		}
	}
	if (!m_waterColor)
	{
		D3D11_TEXTURE2D_DESC cd = td;
		cd.MipLevels = 1;
		cd.ArraySize = 1;
		cd.SampleDesc.Count = 1;
		cd.SampleDesc.Quality = 0;
		cd.Usage = D3D11_USAGE_DEFAULT;
		cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		cd.CPUAccessFlags = 0;
		cd.MiscFlags = 0;
		HRESULT hr = m_device->CreateTexture2D(&cd, nullptr, &m_waterColor);
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
			sd.Format = viewFormat;
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
			hr = m_device->CreateShaderResourceView(m_waterColor, &sd, &m_waterColorSRV);
		}
		if (FAILED(hr) || !m_waterColorSRV)
		{
			LogOnce("water.color", "water: the colour copy (%ux%u, format %u) could not be made (hr 0x%08lX); classic water while it fails", td.Width, td.Height,
				(unsigned)td.Format, (unsigned long)hr);
			SafeRelease(m_waterColorSRV);
			SafeRelease(m_waterColor);
			target->Release();
			return false;
		}
		m_waterColorFormat = viewFormat;
	}
	if (td.SampleDesc.Count > 1)
		m_context->ResolveSubresource(m_waterColor, 0, target, 0, resolveFormat);
	else
		m_context->CopyResource(m_waterColor, target);
	target->Release();

	// 2. The scene's and the terrain's closest view depth.
	WaterResolveConstants c = {};
	c.proj[0] = p._33;
	c.proj[1] = p._34;
	c.proj[2] = p._43;
	c.proj[3] = p._44;
	m_waterProj[0] = p._33;
	m_waterProj[1] = p._34;
	m_waterProj[2] = p._43;
	m_waterProj[3] = p._44;
	const float minZ = m_viewport.MinZ, maxZ = m_viewport.MaxZ;
	c.viewport[0] = minZ;
	c.viewport[1] = maxZ > minZ ? 1.0f / (maxZ - minZ) : 1.0f;
	c.viewport[2] = (float)m_sampleCount;
	// The sky edge pass can fade the bed, but not the strip of raised water
	// visible beyond its silhouette. Pass the same bounds to the surface shader.
	if (m_skyEdgeArmed)
	{
		const float ndc = (1.0f - minZ) * c.viewport[1];
		const float denom = ndc * p._34 - p._33;
		if (denom != 0.0f)
		{
			c.play[0] = m_skyFrame.playMin[0];
			c.play[1] = m_skyFrame.playMin[1];
			c.play[2] = m_skyFrame.playMax[0];
			c.play[3] = m_skyFrame.playMax[1];
			c.edge[0] = 1.0f / m_skyFrame.edgeWidth;
			c.edge[1] = m_skyFrame.edgeMax;
			// Linearise(1) as in waterresolve.hlsl, allowing for GPU reciprocal rounding.
			c.edge[2] = fabsf((p._43 - ndc * p._44) / denom) * 0.99999f;
		}
	}
	m_context->UpdateSubresource(m_waterResolveConstants, 0, nullptr, &c, 0, 0);
	m_context->OMSetRenderTargets(1, &m_waterDepthRTV, nullptr);
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* depths[2] = { m_targetScaled ? m_worldDepthSRV : m_waterSceneSRV, m_waterTerrainShared ? m_waterTerrainShared : m_waterTerrainSRV };	// G60: the scaled world's own depth
	const UINT slot = ms ? 0 : 2;
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_waterVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ms ? m_waterResolveMSPS : m_waterResolvePS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_waterResolveConstants);
	m_context->PSSetShaderResources(slot, 2, depths);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(slot, 2, none);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();

	m_waterPrepared = true;
	++m_waterPreps;
	NotePassEvent("water-prepare");
	if (m_waterPreps == 1)
		Log("D3D8on11: water: first copies at present %llu: %ux%u, %u sample(s), colour format %u", m_presents, td.Width, td.Height, m_sampleCount,
			(unsigned)td.Format);
	return true;
}

void NativeDevice8::WaterBind(UINT kind)
{
	const D3DMATRIX& p = Transform(D3DTS_PROJECTION);
	const D3DMATRIX& v = Transform(D3DTS_VIEW);
	const DWORD* rs = m_renderStates;
	float c[88] = {};
	static_assert(sizeof(c) == sizeof(m_waterUploaded), "the water constants' size");
	// g_wProj, g_wViewport, g_wPixels. The shader works in a "forward" view space: x and y as the view's, z the distance in
	// front of the camera (the depths it reads are positive). W3D's camera is right-handed (_34 = -1: visible points have
	// negative view z), the self-tests' is left-handed (_34 = +1): zSign is the view z of a point 1 in front, and the inverse
	// view's z column below is multiplied by it, so forward -> world is one matrix either way. P31 / P32 get the same sign.
	const float zSign = p._34 < 0.0f ? -1.0f : 1.0f;
	const float wScale = fabsf(p._34);	// clip w = wScale x the distance (_44 = 0 for a perspective projection)
	c[0] = p._11 / wScale;
	c[1] = p._22 / wScale;
	c[2] = zSign * p._31 / wScale;
	c[3] = zSign * p._32 / wScale;
	float vw = m_viewport.Width ? (float)m_viewport.Width : 1.0f, vh = m_viewport.Height ? (float)m_viewport.Height : 1.0f;
	c[4] = (float)m_viewport.X;
	c[5] = (float)m_viewport.Y;
	if (m_targetScaled)
	{
		// G60: the shader's pixels (SV_Position, the copies) are the scaled world's; the D3D11 viewport as PrepareDraw scales it
		const double sx = (double)m_worldScaledWidth / m_pp.BackBufferWidth, sy = (double)m_worldScaledHeight / m_pp.BackBufferHeight;
		c[4] = (float)(m_viewport.X * sx);
		c[5] = (float)(m_viewport.Y * sy);
		vw = m_viewport.Width ? (float)(m_viewport.Width * sx) : 1.0f;
		vh = m_viewport.Height ? (float)(m_viewport.Height * sy) : 1.0f;
	}
	c[6] = 1.0f / vw;
	c[7] = 1.0f / vh;
	c[8] = c[1] * vh * 0.5f;
	c[9] = (float)(m_targetScaled ? m_worldScaledWidth : m_pp.BackBufferWidth);
	c[10] = (float)(m_targetScaled ? m_worldScaledHeight : m_pp.BackBufferHeight);
	const bool hdr = m_waterColorFormat == DXGI_FORMAT_R16G16B16A16_FLOAT || m_waterColorFormat == DXGI_FORMAT_R32G32B32A32_FLOAT
		|| m_waterColorFormat == DXGI_FORMAT_R11G11B10_FLOAT;
	c[11] = hdr ? 4.0f : 1.0f;
	// g_wInvView0..2: the view is a rotation and a translation (row vectors: view = world R + T), so world = (view - T) R^T;
	// the z column takes zSign (the shader's z is the forward distance)
	for (int j = 0; j < 3; ++j)
	{
		c[12 + j * 4 + 0] = v.m[j][0];
		c[12 + j * 4 + 1] = v.m[j][1];
		c[12 + j * 4 + 2] = v.m[j][2] * zSign;
		c[12 + j * 4 + 3] = -(v.m[3][0] * v.m[j][0] + v.m[3][1] * v.m[j][1] + v.m[3][2] * v.m[j][2]);
	}
	// g_wSun: towards the sun
	const float* d = m_waterFrame.sunDirection;
	const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	const float inv = len > 0.0f ? 1.0f / len : 0.0f;
	c[24] = -d[0] * inv;
	c[25] = -d[1] * inv;
	c[26] = -d[2] * inv;
	c[27] = c[26] > 0.0f ? 1.0f : 0.0f;
	c[28] = m_waterFrame.sunColor[0];
	c[29] = m_waterFrame.sunColor[1];
	c[30] = m_waterFrame.sunColor[2];
	c[31] = m_waterSettings.reflectionStrength;
	c[32] = m_waterFrame.ambient[0];
	c[33] = m_waterFrame.ambient[1];
	c[34] = m_waterFrame.ambient[2];
	c[35] = m_waterSettings.clarity;
	c[36] = m_waterSettings.waves;
	c[37] = (float)fmod((double)m_waterClock * 16.0, 4096.0);	// the clock in about seconds (0.002 per logic frame at 30 frames a second)
	c[38] = (float)(m_waterFrame.featherLayers ? m_waterFrame.featherLayers : 1u);
	// chunk 3d: the map's TransparentWaterDepth (at least 2), the depth where the classic water is fully opaque: the scale of
	// the absorption (g_wShadow.w) and of the foam band. Many maps' lakes are only 2-3 units deep, so a fixed absorption length
	// showed their beds as if through glass and a band of a whole TransparentWaterDepth put foam over the whole lake.
	const float shoreRef = m_waterFrame.shoreDepth > 2.0f ? m_waterFrame.shoreDepth : 2.0f;
	// the foam band's depth (world units): half of it times the foam setting (1: the outer half of the classic soft edge)
	c[39] = (m_waterSettings.parts & REMASTER_WATER_PART_FOAM) ? 0.5f * shoreRef * m_waterSettings.foam : 0.0f;
	// chunk 3: the screen reflection's steps (0 = the sky only)
	const UINT steps = (m_waterSettings.parts & REMASTER_WATER_PART_REFLECTION) && m_waterSettings.reflection != REMASTER_WATER_REFLECTION_SKY
		? (m_waterSettings.quality ? 32u : 16u) : 0u;
	// chunk 3: F5's shadow map at the surface, when it was applied in this frame's OPAQUE pass
	m_waterShadowBound = (m_waterSettings.parts & REMASTER_WATER_PART_SHADOW) && m_shadowSettings.enabled && m_shadowSRV && m_shadowCmpSampler
		&& m_shadowMapSize > 0 && m_shadowApplies > m_waterShadowAppliesAtArm;
	if (m_waterShadowBound)
	{
		memcpy(&c[48], m_shadowLight, sizeof(m_shadowLight));
		c[64] = 1.0f;
		c[65] = 1.5f * m_shadowTexelWorld + 0.5f;	// the bias towards the sun (world units)
		c[66] = 1.0f / (float)m_shadowMapSize;
		c[68] = m_shadowShade[0];
		c[69] = m_shadowShade[1];
		c[70] = m_shadowShade[2];
	}
	c[67] = shoreRef;	// chunk 3d: g_wShadow.w
	c[71] = m_waterFrame.rain;	// RemasterWaterRainRipples: g_wShadowShade.w (0 = no rain: the shader's rain lines add nothing)
	// chunk 3b: g_wSpare.x, the water debug view (1 depth, 2 reflection, 3 foam; 0 = the picture)
	c[72] = m_debugView >= REMASTER_DEBUG_VIEW_WATER_DEPTH && m_debugView <= REMASTER_DEBUG_VIEW_WATER_FOAM
		? (float)(m_debugView - REMASTER_DEBUG_VIEW_WATER_DEPTH + 1) : 0.0f;
	// chunk 3b: the sky plane (g_wSpare.yzw its tint, g_wSky: density (0 = the gradient), scroll offset (0..1), height)
	ID3D11ShaderResourceView* skySRV = nullptr;
	if (m_waterSky.texture && (m_waterSettings.parts & REMASTER_WATER_PART_REFLECTION))
	{
		GpuTexture* gpu = GetGpuTexture(m_waterSky.texture);
		skySRV = gpu ? gpu->SRV() : nullptr;
	}
	if (skySRV)
	{
		c[73] = m_waterSky.tint[0];
		c[74] = m_waterSky.tint[1];
		c[75] = m_waterSky.tint[2];
		c[76] = m_waterSky.texelsPerUnit;
		// reviewer pass 4: the scroll offset (scroll per second x the unwrapped clock) wrapped here in double precision, so the
		// shader's texture coordinates stay small and the cloud scroll never steps after a long match
		const double skySeconds = (double)m_waterClock * 16.0;
		const double off0 = (double)m_waterSky.scroll[0] * skySeconds, off1 = (double)m_waterSky.scroll[1] * skySeconds;
		c[77] = (float)(off0 - floor(off0));
		c[78] = (float)(off1 - floor(off1));
		c[79] = m_waterSky.height;
	}
	// version 31: the map's water bed (g_wBed: origin, texels per unit, 1 when bound); made from the copy at its first bind
	if (!m_waterBedSRV && !m_waterBedFailed && !m_waterBedTexels.empty() && m_device)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_waterBedSize[0];
		td.Height = m_waterBedSize[1];
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32G32_FLOAT;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_IMMUTABLE;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA init = {};
		init.pSysMem = m_waterBedTexels.data();
		init.SysMemPitch = m_waterBedSize[0] * 2 * sizeof(float);
		ID3D11Texture2D* tex = nullptr;
		HRESULT hr = m_device->CreateTexture2D(&td, &init, &tex);
		if (SUCCEEDED(hr))
		{
			hr = m_device->CreateShaderResourceView(tex, nullptr, &m_waterBedSRV);
			tex->Release();
		}
		if (FAILED(hr) || !m_waterBedSRV)
		{
			LogOnce("water.bed.create", "water: the bed texture could not be made (hr 0x%08lX); the colour uses the depth around each pixel", (unsigned long)hr);
			SafeRelease(m_waterBedSRV);
			m_waterBedFailed = true;
		}
	}
	if (m_waterBedSRV)
	{
		c[80] = m_waterBedOrigin[0];
		c[81] = m_waterBedOrigin[1];
		c[82] = m_waterBedTexelsPerUnit;
		c[83] = 1.0f;
		c[84] = m_waterFrame.minOpacity;
		c[85] = m_waterFrame.shoreDepth;
	}
	// g_wMode: the classic blend of this draw
	UINT mode = 0;
	const DWORD src = rs[D3DRS_SRCBLEND], dst = rs[D3DRS_DESTBLEND];
	if (rs[D3DRS_ALPHABLENDENABLE])
	{
		if (src == D3DBLEND_DESTALPHA)
			mode = dst == D3DBLEND_ONE ? 3u : 1u;
		else if (dst == D3DBLEND_ONE)
			mode = 2u;
	}
	// RemasterWaterCaustics: the strength travels in the top 8 bits of the parts word (the constants have no free float; the
	// parts use the low bits only: SetWaterSettings refuses anything above ALL | EXTRAS). 0 = none: the shader adds nothing.
	static_assert(((UINT)(REMASTER_WATER_PART_ALL | REMASTER_WATER_PART_EXTRAS) & 0xFF000000u) == 0u, "the caustics' strength shares the parts word");
	const UINT causticLevel = (UINT)(m_waterFrame.caustics * 255.0f + 0.5f) & 0xFFu;
	const UINT modeWords[4] = { mode, m_waterSettings.parts | (causticLevel << 24), kind, steps };
	memcpy(&c[40], modeWords, sizeof(modeWords));
	// g_wShade (A8R8G8B8)
	c[44] = (float)((m_waterShade >> 16) & 0xFF) / 255.0f;
	c[45] = (float)((m_waterShade >> 8) & 0xFF) / 255.0f;
	c[46] = (float)(m_waterShade & 0xFF) / 255.0f;
	c[47] = (float)((m_waterShade >> 24) & 0xFF) / 255.0f;
	if (!m_waterUploadedValid || memcmp(c, m_waterUploaded, sizeof(c)) != 0)
	{
		m_context->UpdateSubresource(m_waterConstants, 0, nullptr, c, 0, 0);
		memcpy(m_waterUploaded, c, sizeof(c));
		m_waterUploadedValid = true;
	}
	ID3D11Buffer* constants[2] = { m_waterConstants, m_waterResolveConstants };
	m_context->PSSetConstantBuffers(WATER_CONSTANT_SLOT, 2, constants);
	ID3D11ShaderResourceView* views[3] = { m_waterDepthSRV, m_waterColorSRV, m_waterShadowBound ? m_shadowSRV : nullptr };
	m_context->PSSetShaderResources(WATER_DEPTH_SLOT, 3, views);
	// chunk 3d: s8 always holds a comparison sampler and s9 the sky's sampler (the shader declares both; an empty or wrong-type
	// slot is D3D11 #390 in the debug layer even where the branch that samples it is not taken)
	m_context->PSSetSamplers(WATER_SAMPLER_SLOT, 1, m_waterShadowBound ? &m_shadowCmpSampler : &m_waterCmpSampler);
	m_context->PSSetShaderResources(WATER_WIND_SLOT, 1, &m_waterWindSRV);
	m_context->PSSetSamplers(WATER_SKY_SAMPLER_SLOT, 1, &m_waterSampler);
	if (skySRV)
		m_context->PSSetShaderResources(WATER_SKY_SLOT, 1, &skySRV);
	if (m_waterBedSRV)
		m_context->PSSetShaderResources(WATER_BED_SLOT, 1, &m_waterBedSRV);
	// The shader writes the final colour: no blend, rgb only (the alpha, the classic soft edge's opacity, is kept)
	const UINT sampleMask = rs[D3DRS_MULTISAMPLEMASK];
	m_context->OMSetBlendState(m_waterBlend, nullptr, sampleMask);
	m_bound.blend = m_waterBlend;
	m_bound.sampleMask = sampleMask;
}

void NativeDevice8::ReleaseWater()
{
	SafeRelease(m_waterTerrainShared);
	SafeRelease(m_waterTerrainSRV);
	SafeRelease(m_waterTerrainDepth);
	SafeRelease(m_waterSceneSRV);
	SafeRelease(m_waterDepthSRV);
	SafeRelease(m_waterDepthRTV);
	SafeRelease(m_waterDepth);
	SafeRelease(m_waterColorSRV);
	SafeRelease(m_waterColor);
	SafeRelease(m_waterVS);
	SafeRelease(m_waterResolvePS);
	SafeRelease(m_waterResolveMSPS);
	SafeRelease(m_waterPS[0]);
	SafeRelease(m_waterPS[1]);
	SafeRelease(m_waterBlend);
	SafeRelease(m_waterWindSRV);
	SafeRelease(m_waterSampler);
	SafeRelease(m_waterCmpSampler);
	SafeRelease(m_waterResolveConstants);
	SafeRelease(m_waterConstants);
	SafeRelease(m_waterBedSRV);	// version 31: made again from the kept copy at the next bind
	m_waterBedFailed = false;
	m_waterColorFormat = DXGI_FORMAT_UNKNOWN;
	m_waterUploadedValid = false;
	m_waterArmed = false;
	m_waterPrepared = false;
	m_waterTerrainValid = false;
	m_waterFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogWaterSummary()
{
	if (!m_waterSettings.enabled && !m_waterFrames && !m_waterFramesRefused)
		return;
	char refused[512] = "";
	for (int i = 0; i < WATER_REFUSE_COUNT; ++i)
	{
		if (!m_waterRefused[i])
			continue;
		char part[64];
		snprintf(part, sizeof(part), "%s%s %llu", refused[0] ? ", " : "", s_waterRefusalNames[i], m_waterRefused[i]);
		strncat(refused, part, sizeof(refused) - strlen(refused) - 1);
	}
	char buf[768];
	snprintf(buf, sizeof(buf), "%llu armed frames (%llu refused), %llu terrain depth copies (%llu more read the shadows' copy), %llu preparations, %llu water draws; marked draws kept classic: %s",
		m_waterFrames, m_waterFramesRefused, m_waterTerrainCopies, m_waterTerrainShares, m_waterPreps, m_waterDraws, refused[0] ? refused : "none");
	Log("D3D8on11: water: %s", buf);
	TraceNote("device", "water", buf);
}

} // namespace d3d8on11
