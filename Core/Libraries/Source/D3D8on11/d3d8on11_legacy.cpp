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

// D3D8on11 native renderer: the legacy shader registry (docs\DX11_DESIGN.md 5.4, milestone M8).
//
// The game creates 12 ps.1.1 and 1 vs.1.1 programs (docs\D3D8_COVERAGE.md). Each is identified by the FNV-1a 64 hash of
// its token stream and drawn with a hand-written HLSL port (shaders/legacy.hlsl, compiled at build time). A shader the
// registry does not know is logged once with its disassembly; its pixel shader draws fall back to the fixed-function
// stages and its vertex shader draws are skipped (both counted).
// Vertex shader declarations (D3DVSD_*) become D3D11 input layouts: register vN is the input semantic V<N>.

#include "d3d8on11_device.h"
#include "d3d8on11_shaderdis.h"
#include "d3d8on11_trace.h"

#include <stdio.h>

#include "legacy_ps_terrain.h"
#include "legacy_ps_terrainnoise.h"
#include "legacy_ps_terrainnoise2.h"
#include "legacy_ps_roadnoise2.h"
#include "legacy_ps_fterrain.h"
#include "legacy_ps_fterrain0.h"
#include "legacy_ps_fterrainnoise.h"
#include "legacy_ps_fterrainnoise2.h"
#include "legacy_ps_trees.h"
#include "legacy_ps_water_63222F72.h"
#include "legacy_ps_water_BD029646.h"
#include "legacy_ps_water_DFFC98B0.h"
#include "legacy_vs_trees.h"
#include "legacy_ps_monochrome.h"
#include "legacy_ps_wave.h"
#include "legacy_ps_swizzle.h"
#include "legacy_vs_wave.h"

namespace d3d8on11
{

// ps.1.x constants: D3D8 clamps c0..c7 to [-1, 1] where the shader reads them (measured in the M8 self-test,
// shader_*_constrange cases), so the ports get them clamped when they are uploaded.
#define LEGACY_PS(hash, name, symbol, textures) { hash, name, false, symbol, sizeof(symbol), textures, true }
#define LEGACY_VS(hash, name, symbol) { hash, name, true, symbol, sizeof(symbol), 0, false }

// Every D3D8 shader program the game's code can create (docs\DX11_DESIGN.md 3.4): the shader files loaded by
// W3DShaderManager::LoadAndCreateD3DShader, the strings W3DWater and W3DProfilerFrameCapture assemble with
// D3DXAssembleShader, and the vertex shaders with their D3DVSD declarations. The data also has invmonochrome.pso,
// motionblur.pso and MotionBlur.vso, which no code loads.
static const LegacyEntry s_registry[] =
{
	LEGACY_PS(0x917FA22BD1875279ull, "terrain.pso", g_legacy_ps_terrain, 2),
	LEGACY_PS(0xFC4B1CC02AE4C67Aull, "terrainnoise.pso", g_legacy_ps_terrainnoise, 3),
	LEGACY_PS(0x8486A35F8E380A89ull, "terrainnoise2.pso", g_legacy_ps_terrainnoise2, 4),
	LEGACY_PS(0xC87A4458147F757Aull, "roadnoise2.pso", g_legacy_ps_roadnoise2, 3),
	LEGACY_PS(0xBCCB4C19FEB86699ull, "fterrain.pso", g_legacy_ps_fterrain, 2),
	LEGACY_PS(0xDF24BBFCC57B6DCCull, "fterrain0.pso", g_legacy_ps_fterrain0, 2),
	LEGACY_PS(0xAD3436FB9BBB8A0Aull, "fterrainnoise.pso", g_legacy_ps_fterrainnoise, 3),
	LEGACY_PS(0xD5970FCD1836A819ull, "fterrainnoise2.pso", g_legacy_ps_fterrainnoise2, 4),
	LEGACY_PS(0x6647B04FD7453096ull, "Trees.pso", g_legacy_ps_trees, 1),
	LEGACY_PS(0x63222F72D4D2BDFFull, "W3DWater ps 63222F72", g_legacy_ps_water_63222F72, 4),
	LEGACY_PS(0xBD0296462C2BEE74ull, "W3DWater ps BD029646 (texbem)", g_legacy_ps_water_BD029646, 3),
	LEGACY_PS(0xDFFC98B068DE7A82ull, "W3DWater ps DFFC98B0", g_legacy_ps_water_DFFC98B0, 4),
	LEGACY_VS(0xED7AAC208626763Full, "Trees.vso", g_legacy_vs_trees),
	// M8
	LEGACY_PS(0x65083492B92C2DFFull, "monochrome.pso", g_legacy_ps_monochrome, 1),
	LEGACY_PS(0x0E701EF314493A7Aull, "wave.pso", g_legacy_ps_wave, 2),
	LEGACY_VS(0x6BCD228644A4BD8Eull, "wave.vso", g_legacy_vs_wave),
	LEGACY_PS(0xC839D73D72705429ull, "W3DProfilerFrameCapture swizzle (ps.1.4)", g_legacy_ps_swizzle, 1),
};

#undef LEGACY_PS
#undef LEGACY_VS

template <typename T>
static void SafeRelease(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

static const LegacyEntry* FindEntry(unsigned long long hash, bool vertex)
{
	for (const LegacyEntry& e : s_registry)
		if (e.hash == hash && e.vertex == vertex)
			return &e;
	return nullptr;
}

void NativeDevice8::NoteShaderCreated(bool pixel, DWORD handle)
{
	const auto& functions = pixel ? m_pixelShaderFunctions : m_vertexShaderFunctions;
	auto it = functions.find(handle);
	if (it == functions.end() || it->second.empty())
		return;
	unsigned long long hash = HashShaderTokens(it->second.data(), nullptr);
	const LegacyEntry* entry = FindEntry(hash, !pixel);
	if (!entry && pixel)
	{
		// merge27: Generals Online 2026.12.4 creates the game's four built-in pixel shaders (W3DWater x3, W3DProfilerFrameCapture)
		// from hand-written token arrays instead of D3DXAssembleShader. Those are the same instructions without the comment block
		// d3dx8 puts after the version token, so the registry hashes (taken from the assembler's output) did not match and the water
		// fell back to the fixed-function stages. The stream is hashed again with that comment inserted: identical programs find
		// their port under the hash they always had (the water draws keep WATER_PS_TRAPEZOID / WATER_PS_RIVER).
		static const DWORD kD3DXComment[] = { 0x0009FFFE, 0x58443344, 0x68532038, 0x72656461, 0x73734120, 0x6C626D65, 0x56207265,
			0x69737265, 0x30206E6F, 0x0031392E };
		const std::vector<DWORD>& t = it->second;
		if (t.size() >= 2 && (t[1] & 0xFFFF) != 0xFFFE)
		{
			std::vector<DWORD> withComment;
			withComment.reserve(t.size() + sizeof(kD3DXComment) / sizeof(kD3DXComment[0]));
			withComment.push_back(t[0]);
			withComment.insert(withComment.end(), kD3DXComment, kD3DXComment + sizeof(kD3DXComment) / sizeof(kD3DXComment[0]));
			withComment.insert(withComment.end(), t.begin() + 1, t.end());
			const unsigned long long assembled = HashShaderTokens(withComment.data(), nullptr);
			if (const LegacyEntry* e = FindEntry(assembled, false))
			{
				entry = e;
				hash = assembled;
			}
		}
	}
	auto& map = pixel ? m_legacyPS : m_legacyVS;
	if (entry)
	{
		LegacyShader& s = map[handle];
		s = LegacyShader();
		s.entry = entry;
		char buf[96];
		snprintf(buf, sizeof(buf), "%016llX %s", hash, entry->name);
		TraceNote("legacy", pixel ? "ps" : "vs", buf);
		return;
	}
	char key[48];
	snprintf(key, sizeof(key), "shader.%016llX", hash);
	std::string text = DisassembleShader(it->second.data(), (unsigned)it->second.size());
	if (!pixel)
	{
		auto d = m_vertexShaderDeclarations.find(handle);
		if (d != m_vertexShaderDeclarations.end())
			text += " | declaration: " + DescribeDeclaration(d->second.data(), (unsigned)d->second.size());
	}
	LogOnce(key, "%s shader %016llX (%u tokens) is not in the legacy shader registry (%s): %s", pixel ? "pixel" : "vertex", hash,
		(unsigned)it->second.size(), pixel ? "its draws use the fixed-function stages" : "its draws are skipped", text.c_str());
}

ID3D11InputLayout* NativeDevice8::DeclarationLayout(DWORD handle, const BYTE* code, SIZE_T size)
{
	auto it = m_vertexShaderDeclarations.find(handle);
	if (it == m_vertexShaderDeclarations.end())
		return nullptr;
	const std::vector<DWORD>& decl = it->second;
	std::vector<D3D11_INPUT_ELEMENT_DESC> el;
	UINT stream = 0, offset = 0;
	for (size_t i = 0; i < decl.size(); ++i)
	{
		const DWORD t = decl[i];
		if (t == 0xFFFFFFFF)	// D3DVSD_END
			break;
		const DWORD type = (t >> 29) & 7;
		switch (type)
		{
		case 0:	// D3DVSD_TOKEN_NOP
			break;
		case 1:	// D3DVSD_TOKEN_STREAM
			if (t & (1u << 28))
			{
				LogOnce("vsd.tess", "vertex shader declarations with tessellator streams are not supported; the shader's draws are skipped");
				return nullptr;
			}
			stream = t & 0xF;
			offset = 0;
			if (stream != 0)
			{
				LogOnce("vsd.stream", "vertex shader declarations with streams other than 0 are not supported yet; the shader's draws are skipped");
				return nullptr;
			}
			break;
		case 2:	// D3DVSD_TOKEN_STREAMDATA
		{
			if (t & (1u << 28))	// D3DVSD_SKIP(count DWORDs)
			{
				offset += ((t >> 16) & 0xF) * 4;
				break;
			}
			const UINT reg = t & 0x1F;
			const DWORD dataType = (t >> 16) & 0xF;
			DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
			UINT bytes = 0;
			switch (dataType)
			{
			case 0: format = DXGI_FORMAT_R32_FLOAT; bytes = 4; break;	// D3DVSDT_FLOAT1
			case 1: format = DXGI_FORMAT_R32G32_FLOAT; bytes = 8; break;	// FLOAT2
			case 2: format = DXGI_FORMAT_R32G32B32_FLOAT; bytes = 12; break;	// FLOAT3
			case 3: format = DXGI_FORMAT_R32G32B32A32_FLOAT; bytes = 16; break;	// FLOAT4
			case 4: format = DXGI_FORMAT_B8G8R8A8_UNORM; bytes = 4; break;	// D3DCOLOR (r, g, b, a like D3D8)
			default:
			{
				// UBYTE4 / SHORT2 / SHORT4 are integers read as floats in D3D8; D3D11 has no such conversion format.
				char key[32];
				snprintf(key, sizeof(key), "vsd.type.%lu", (unsigned long)dataType);
				LogOnce(key, "vertex shader declaration type %lu is not supported yet; the shader's draws are skipped", (unsigned long)dataType);
				return nullptr;
			}
			}
			D3D11_INPUT_ELEMENT_DESC d = {};
			d.SemanticName = "V";
			d.SemanticIndex = reg;
			d.Format = format;
			d.InputSlot = 0;
			d.AlignedByteOffset = offset;
			d.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
			el.push_back(d);
			offset += bytes;
			break;
		}
		case 4:	// D3DVSD_TOKEN_CONSTMEM: constants loaded with the shader
		{
			LogOnce("vsd.constmem", "constants inside a vertex shader declaration are not loaded yet");
			i += ((t >> 25) & 0xF) * 4;
			break;
		}
		case 5:	// D3DVSD_TOKEN_EXT
			i += (t >> 24) & 0x1F;
			break;
		default:
			LogOnce("vsd.token", "unknown vertex shader declaration token 0x%08lX; the shader's draws are skipped", (unsigned long)t);
			return nullptr;
		}
	}
	ID3D11InputLayout* layout = nullptr;
	const HRESULT hr = m_device->CreateInputLayout(el.data(), (UINT)el.size(), code, size, &layout);
	if (FAILED(hr))
	{
		Log("D3D8on11: CreateInputLayout for vertex shader handle %lu failed (hr 0x%08lX)", (unsigned long)handle, (unsigned long)hr);
		return nullptr;
	}
	return layout;
}

NativeDevice8::LegacyShader* NativeDevice8::FindLegacyShader(bool pixel, DWORD handle)
{
	auto& map = pixel ? m_legacyPS : m_legacyVS;
	auto it = map.find(handle);
	if (it == map.end() || !it->second.entry || it->second.failed)
		return nullptr;
	LegacyShader& s = it->second;
	if (pixel && !s.ps)
	{
		if (FAILED(m_device->CreatePixelShader(s.entry->code, s.entry->size, nullptr, &s.ps)))
		{
			Log("D3D8on11: creating the port of %s failed", s.entry->name);
			s.failed = true;
			return nullptr;
		}
	}
	if (!pixel && !s.vs)
	{
		if (FAILED(m_device->CreateVertexShader(s.entry->code, s.entry->size, nullptr, &s.vs)))
		{
			Log("D3D8on11: creating the port of %s failed", s.entry->name);
			s.failed = true;
			return nullptr;
		}
		s.layout = DeclarationLayout(handle, s.entry->code, s.entry->size);
		if (!s.layout)
		{
			s.failed = true;
			SafeRelease(s.vs);
			return nullptr;
		}
	}
	return &s;
}

void NativeDevice8::ForgetLegacyShader(bool pixel, DWORD handle)
{
	auto& map = pixel ? m_legacyPS : m_legacyVS;
	auto it = map.find(handle);
	if (it == map.end())
		return;
	if (m_bound.vs && m_bound.vs == it->second.vs)
		m_bound.valid = false;
	if (m_bound.ps && m_bound.ps == it->second.ps)
		m_bound.valid = false;
	if (m_bound.layout && m_bound.layout == it->second.layout)
		m_bound.valid = false;
	SafeRelease(it->second.vs);
	SafeRelease(it->second.ps);
	SafeRelease(it->second.layout);
	map.erase(it);
}

void NativeDevice8::ReleaseLegacyShaders()
{
	for (auto* map : { &m_legacyVS, &m_legacyPS })
		for (auto& it : *map)
		{
			SafeRelease(it.second.vs);
			SafeRelease(it.second.ps);
			SafeRelease(it.second.layout);
			it.second.failed = false;
		}
}

const char* LegacyRegistryName(unsigned long long hash, bool vertex)
{
	const LegacyEntry* e = FindEntry(hash, vertex);
	return e ? e->name : nullptr;
}

void NativeDevice8::NoteUnboundStages(LegacyShader& shader)
{
	// M8: a port samples every stage its D3D8 program reads; a stage without a texture reads UNBOUND_STAGE
	// (shaders/legacy.hlsl, the value D3D8 gives). The game never does this in the traces, so log it once per stage.
	bool any = false;
	for (UINT s = 0; s < shader.entry->textures && s < 8; ++s)
	{
		if (m_textures[s])
			continue;
		any = true;
		if (!(shader.unboundLogged & (1u << s)))
		{
			shader.unboundLogged |= 1u << s;
			char key[96];
			snprintf(key, sizeof(key), "legacy.unbound.%s.%u", shader.entry->name, s);
			LogOnce(key, "pixel shader port %s samples stage %u, which has no texture (it reads what D3D8 reads there)", shader.entry->name, s);
		}
	}
	if (any)
		++m_legacyUnboundDraws;
}

void NativeDevice8::UploadLegacyConstants(bool vertex, bool clampPixelConstants)
{
	bool& dirty = vertex ? m_vsConstantsDirty : m_psConstantsDirty;
	if (!vertex && m_psConstantsClamped != clampPixelConstants)
		dirty = true;
	if (!dirty)
		return;
	ID3D11Buffer* buffer = vertex ? m_vsLegacyConstants11 : m_psLegacyConstants11;
	const void* data = vertex ? (const void*)m_vsConstants : (const void*)m_psConstants;
	const size_t bytes = vertex ? sizeof(m_vsConstants) : sizeof(m_psConstants);
	float clamped[8][4];
	if (!vertex && clampPixelConstants)
	{
		// ps.1.x: constants are clamped to [-1, 1] when the shader reads them (G21, measured on D3D8)
		for (int r = 0; r < 8; ++r)
			for (int i = 0; i < 4; ++i)
			{
				const float v = m_psConstants[r][i];
				clamped[r][i] = v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v);
			}
		data = clamped;
	}
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (buffer && SUCCEEDED(m_context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		memcpy(mapped.pData, data, bytes);
		m_context->Unmap(buffer, 0);
		dirty = false;
		if (!vertex)
			m_psConstantsClamped = clampPixelConstants;
	}
	else
	{
		LogOnce(vertex ? "cb.vslegacy.map" : "cb.pslegacy.map", "Map of the %s shader constant buffer failed; draws use stale constants until it succeeds",
			vertex ? "vertex" : "pixel");
	}
}

} // namespace d3d8on11
