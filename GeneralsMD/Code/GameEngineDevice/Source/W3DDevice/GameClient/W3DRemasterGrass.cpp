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

// 0 Hour Remastered (grasscore track): ground cover. See W3DRemasterGrass.h and tracks\grass-api.md.
//
// Placement (once per map, and again when the density changes): every 10 x 10 cell of the height map gets a set (lush grass,
// field, dry scrub, frozen tufts or none) from its terrain type's class (W3DRemasterGrassMath.h table); N candidate tufts per
// cell (by the density) are kept by a stable hash against the set's density x a patchiness noise. None on cliffs, steep
// slopes, under water, on roads (the map's road segments) or next to bare classes (concrete, asphalt, rock). The tuft's tint is
// the ground texture's own average colour there, so it blends.
// Drawing (each frame of the tactical view, at OPAQUE's begin: after the terrain, before the objects): one instanced draw per
// run of visible 16 x 16 cell patches (frustum-culled), into the world's own target and depth buffer as the renderer left them
// bound (its TAA jitter, render scale and MSAA included), depth tested and written, alpha tested (alpha to coverage with MSAA).
// The shadow map, the ambient occlusion and TAA all run later on the world: the grass is shadowed by tanks and trees like the
// ground. Vertex shader: wind sway (the shared client wind), flattening round units and clearing under structures (up to 32
// circles from the drawables near the camera; only drawables the player can see), the distance thinning and shrink (no
// popping), the shroud (the grass is as dark as the ground under the shroud; none in black shroud).
// DRAWING ONLY: reads client state (terrain, drawables, shroud); writes nothing back; no random generator.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <vector>
#include <algorithm>
#include <windows.h>

#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "Common/TerrainTypes.h"
#include "Common/MapObject.h"
#include "Common/ThingTemplate.h"
#include "GameClient/GameClient.h"
#include "GameClient/Drawable.h"
#include "GameClient/Shell.h"
#include "GameClient/View.h"
#include "GameClient/TerrainRoads.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "WW3D2/camera.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/shader.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "W3DDevice/GameClient/W3DShroud.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"
#include "W3DDevice/GameClient/W3DRemasterWind.h"
#include "W3DDevice/GameClient/W3DRemasterGrass.h"
#include "W3DDevice/GameClient/W3DRemasterGrassMath.h"
#include "W3DDevice/GameClient/W3DRemasterGrassArt.h"
#include "Common/FileSystem.h"
#include "Common/file.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

#if RTS_REMASTER_D3D11
#include <d3d11.h>
#include <d3dcompiler.h>
#include "D3D8on11Ext.h"
#endif

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	int s_density = 2;	///< chosen density 0..3
	bool s_log = false;

	bool commandLineValue(const char* name, char* out, size_t outSize)
	{
		const char* cl = GetCommandLineA();
		if (cl == nullptr)
			return false;
		const size_t n = strlen(name);
		for (const char* p = cl; *p != 0; ++p)
		{
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t'))
			{
				p += n;
				while (*p == ' ' || *p == '\t')
					++p;
				size_t i = 0;
				for (; *p != 0 && *p != ' ' && *p != '\t' && i + 1 < outSize; ++p)
					out[i++] = *p;
				out[i] = 0;
				return i > 0;
			}
		}
		return false;
	}
	bool isOnWord(const char* s) { return _stricmp(s, "on") == 0 || _stricmp(s, "1") == 0 || _stricmp(s, "yes") == 0 || _stricmp(s, "log") == 0; }
	bool isOffWord(const char* s) { return _stricmp(s, "off") == 0 || _stricmp(s, "0") == 0 || _stricmp(s, "no") == 0; }

	void resolve()
	{
		int mode = 0;
		int density = 2;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterGrass");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
			it = pref.find("RemasterGrassDensity");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				density = ZhrGrass::parseDensity(v.str(), 2);
			}
		}
		char word[32];
		if (commandLineValue("-remasterGrass", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: unknown -remasterGrass '%s' (known: on, off, log); the Options.ini value is used", word);
			s_log = _stricmp(word, "log") == 0;
		}
		if (commandLineValue("-remasterGrassDensity", word, sizeof(word)))
			density = ZhrGrass::parseDensity(word, density);
		if (TheGlobalData != nullptr && TheGlobalData->m_headless)
			mode = 0;
		s_mode = mode;
		s_density = density;
	}

#if RTS_REMASTER_D3D11
	template <typename T>
	void SafeRelease(T*& p)
	{
		if (p)
		{
			p->Release();
			p = nullptr;
		}
	}

	IRemasterD3D11Ext* s_ext = nullptr;
	ID3D11Device* s_device = nullptr;	///< not owned (the renderer's)
	bool s_failed = false;
	ID3D11VertexShader* s_vs = nullptr;
	ID3D11PixelShader* s_ps = nullptr;
	ID3D11InputLayout* s_layout = nullptr;
	ID3D11Buffer* s_indices = nullptr;
	ID3D11Buffer* s_constants = nullptr;
	ID3D11Buffer* s_instances = nullptr;
	UINT s_instanceCapacity = 0;
	ID3D11Texture2D* s_atlas = nullptr;
	ID3D11ShaderResourceView* s_atlasSRV = nullptr;
	ID3D11Texture2D* s_atlasN = nullptr;
	ID3D11ShaderResourceView* s_atlasNSRV = nullptr;
	ID3D11Texture2D* s_shroud = nullptr;
	ID3D11ShaderResourceView* s_shroudSRV = nullptr;
	int s_shroudW = 0, s_shroudH = 0;
	std::vector<unsigned char> s_shroudData;
	unsigned int s_shroudTick = 0;
	DWORD s_shroudCopiedAt = 0;	///< timeGetTime of the last shroud copy
	// burnt ground (scorch marks): 2 texels per 10 x 10 cell over the whole height map, 0 = untouched, 255 = burnt
	ID3D11Texture2D* s_burn = nullptr;
	ID3D11ShaderResourceView* s_burnSRV = nullptr;
	std::vector<unsigned char> s_burnData;
	int s_burnW = 0, s_burnH = 0, s_burnBorder = 0;
	bool s_burnDirty = false;
	int s_burnDirtyX0 = 0, s_burnDirtyY0 = 0, s_burnDirtyX1 = -1, s_burnDirtyY1 = -1;	///< texels changed since the last upload (inclusive); empty when x1 < x0
	unsigned int s_burnMarks = 0;
	ID3D11SamplerState* s_sampler = nullptr;
	ID3D11SamplerState* s_pointClamp = nullptr;
	ID3D11BlendState* s_blend = nullptr;
	ID3D11BlendState* s_blendA2C = nullptr;
	ID3D11DepthStencilState* s_depth = nullptr;
	ID3D11RasterizerState* s_raster = nullptr;

	// the field
	struct Patch
	{
		UINT start, count;	///< the patch's tufts, sorted by seed (the distance thinning keeps a prefix)
		float cx, cy, cz, radius;
	};
	std::vector<ZhrGrass::Instance> s_inst;
	std::vector<Patch> s_patches;
	const void* s_builtMap = nullptr;
	const char* s_builtMapName = nullptr;
	int s_builtDensity = -1;
	bool s_uploaded = false;
	unsigned int s_framesDrawn = 0, s_lastLoggedFrame = 0;
	double s_tuftsDrawnSum = 0.0;
	DWORD s_lastTick = 0;
	double s_clock = 0.0;

	const int kPatchCells = 16;
	const int kMaxCircles = 32;

	struct Constants
	{
		float viewProj[16];	// row-major, row vector: clip = float4(world, 1) x viewProj
		float camPos[4];	// xyz, fade end
		float fade[4];	// x = full density up to, y = thinning end, z = keep fraction at the far end, w = shrink start
		float wind[4];	// dirX, dirY, strength x weight, time
		float wind2[4];	// gust phase speed, gust wave number, 0, 0
		float lightDir[3][4];	// to the light, w unused
		float lightCol[3][4];	// diffuse rgb
		float ambient[4];	// rgb, keep fraction (density trim)
		float shroud[4];	// origin x, y, 1 / (cell w x cells), 1 / (cell h x cells)
		float misc[4];	// x = shroud on, y = MSAA a2c, z = zoom fade 0..1, w = 0
		float circles[kMaxCircles][4];	// x, y, radius, kind (0 = flatten, 1 = clear, 2 = infantry: pressed flat)
		float circleCount[4];
		float cardRect[ZhrGrassArt::kCardCount][4];	// u0, u1 (atlas), v top (atlas), v bottom (atlas)
		float cardSize[ZhrGrassArt::kCardCount][4];	// the cell's width, height x y1 / cell, sway, x0 / cell
		float burnMap[4];	// world to burn uv: (x + [0], y + [1]) x ([2], [3]); [2] 0 = no burn map
	};
	static_assert(sizeof(Constants) % 16 == 0, "constant buffer size");

	const char* const kShader = R"HLSL(
cbuffer C : register(b0)
{
	row_major float4x4 viewProj;
	float4 camPos;
	float4 fade;
	float4 wind;
	float4 wind2;
	float4 lightDir[3];
	float4 lightCol[3];
	float4 ambient;
	float4 shroudMap;
	float4 misc;
	float4 circles[32];
	float4 circleCount;
	float4 cardRect[32];
	float4 cardSize[32];
	float4 burnMap;	// world to burn uv: (x + xy) * zw
};
Texture2D atlas : register(t0);
Texture2D<float> shroudTex : register(t1);
Texture2D atlasN : register(t2);
Texture2D<float> burnTex : register(t3);
SamplerState linearClamp : register(s0);
SamplerState shroudSampler : register(s1);

struct VsIn
{
	float3 pos : POSITION;
	float yaw : TEXCOORD0;
	float4 tint : COLOR0;
	uint card : TEXCOORD1;
	float scale : TEXCOORD2;
	float seed : TEXCOORD3;
	uint vid : SV_VertexID;
};
struct VsOut
{
	float4 pos : SV_Position;
	float2 uv : TEXCOORD0;
	float4 tint : TEXCOORD1;	// rgb = ground / mean ratio, a = tint strength
	float4 side : TEXCOORD2;	// xy = the card's right in the world, z = height on the card 0..1, w = shroud 0..1
};

VsOut vs_main(VsIn i)
{
	VsOut o;
	uint quad = i.vid / 4u;
	uint corner = i.vid & 3u;
	float u = (corner & 1u) ? 1.0 : 0.0;
	float v = (corner & 2u) ? 1.0 : 0.0;
	uint card = i.card & 0xFFu;
	bool mirrored = (i.card & 0x100u) != 0u;
	float4 rect = cardRect[card];
	float4 size = cardSize[card];

	float dist = length(camPos.xy - i.pos.xy);
	// distance thinning (the tufts above the keep fraction shrink away, never pop), then the last ones shrink at the fade end
	float keepAt = lerp(1.0, fade.z, saturate((dist - fade.x) / max(fade.y - fade.x, 1.0)));
	keepAt *= ambient.w;	// the trim's density
	float thin = saturate((keepAt - i.seed) * 12.0);
	float far = 1.0 - saturate((dist - fade.w) / max(camPos.w - fade.w, 1.0));
	float grow = lerp(1.0, 1.3, saturate((dist - fade.x) / max(fade.y - fade.x, 1.0)));	// fewer but larger far away
	float s = thin * far * misc.z;

	// the shroud: none in black shroud, as dark as the ground in the grey
	float2 suv = (i.pos.xy - shroudMap.xy) * shroudMap.zw;
	float sh = misc.x > 0.5 ? shroudTex.SampleLevel(shroudSampler, suv, 0) : 1.0;
	s *= saturate(sh * 6.0);

	// burnt ground (scorch marks, craters, wrecks): low, sparse and dark
	float burn = burnMap.z > 0.0 ? burnTex.SampleLevel(shroudSampler, (i.pos.xy + burnMap.xy) * burnMap.zw, 0) : 0.0;
	s *= 1.0 - burn * (i.seed > 0.35 ? 1.0 : 0.6);

	// flattening round units, clearing under structures
	float flat = 1.0;
	float2 push = 0;
	int n = (int)circleCount.x;
	for (int c = 0; c < n; ++c)
	{
		float4 ci = circles[c];
		float2 d = i.pos.xy - ci.xy;
		float reach = 2.1 * max(ci.z, 4.0) + 6.0;	// past this none of the three kinds below changes anything
		if (dot(d, d) >= reach * reach)
			continue;
		float dl = length(d);
		if (ci.w > 0.5 && ci.w < 1.5)
			s *= saturate((dl - ci.z) / 6.0);
		else if (ci.w > 1.5)
		{
			// infantry: pressed almost flat in a wider ring, so the soldier and the selection ring stay readable in tall grass
			float rr = max(ci.z, 4.0) * 1.3;
			float k = 1.0 - saturate((dl - rr) / (rr * 0.6 + 5.0));
			flat = min(flat, 1.0 - 0.85 * k);
			push += (dl > 0.01 ? d / dl : float2(0, 0)) * k * 0.6;
		}
		else
		{
			float k = 1.0 - saturate((dl - ci.z * 0.6) / (ci.z * 0.9 + 4.0));
			flat = min(flat, 1.0 - 0.7 * k);
			push += (dl > 0.01 ? d / dl : float2(0, 0)) * k;
		}
	}

	float yaw = i.yaw + (float)quad * 2.0944;
	float2 side = float2(cos(yaw), sin(yaw)) * (mirrored ? -1.0 : 1.0);
	float w = size.x * i.scale * grow * s * misc.w;
	float h = size.y * i.scale * grow * s * flat * misc.w * 1.25;	// grasstune: taller than wide (+43 % height, +15 % width vs r19)
	float3 p = i.pos;
	// the tight quad: only the drawn part of the cell (x0..x1), the root stays at the cell's bottom centre
	float fx = lerp(size.w, size.w + (rect.y - rect.x) * 8.0, u);
	p.xy += side * (fx - 0.5) * w;
	p.z += v * h;
	// wind: a slow sway plus gusts rolling downwind; tops only, by the card's sway
	float2 wd = wind.xy;
	float along = dot(i.pos.xy, wd);
	float gust = 0.5 + 0.5 * sin(along * wind2.y - wind.w * wind2.x);
	float sway = wind.z * size.z * (0.35 + 0.65 * gust) * (0.6 + 0.4 * sin(wind.w * 2.3 + i.seed * 40.0));
	float bend = v * v;
	p.xy += (wd * sway * 1.6 + push * 2.2) * bend * h;
	p.z -= (sway * 0.25 + length(push) * 0.4) * bend * h * 0.5;

	o.pos = mul(float4(p, 1.0), viewProj);
	o.uv = float2(lerp(rect.x, rect.y, u), lerp(rect.w, rect.z, v));
	o.tint = i.tint;
	o.tint.rgb *= 1.6 * (0.94 + 0.12 * frac(i.seed * 7.31));	// +-6 % brightness jitter
	o.tint.rgb *= lerp(float3(1, 1, 1), float3(0.32, 0.27, 0.22), burn);	// scorched stubble
	o.tint.a = lerp(o.tint.a, 1.0, burn);
	o.side = float4(side, v, saturate(sh));
	return o;
}

float4 ps_main(VsOut i, bool front : SV_IsFrontFace) : SV_Target
{
	float4 t = atlas.Sample(linearClamp, i.uv);
	if (misc.y < 0.5)
		clip(t.a - 0.5);
	else
		clip(t.a - 0.1);
	float4 nm = atlasN.Sample(linearClamp, i.uv);
	// colour: the card's own colour pulled towards the ground's (grassart's rule)
	float wgt = i.tint.a * nm.a * 0.85;	// grasstune: closer to the ground's own colour (was 0.7)
	float3 full = t.rgb * i.tint.rgb;
	float3 col = lerp(t.rgb, full, wgt);
	// grasstune: as bright as the ground under it (the hue keeps some of the card's own green; flower heads keep their colour)
	float lumK = clamp(dot(full, float3(0.3, 0.59, 0.11)) / max(dot(col, float3(0.3, 0.59, 0.11)), 0.001), 0.8, 1.5);
	col *= lerp(1.0, lumK, saturate(i.tint.a * nm.a * 1.5));
	// normal: card space (x right, y up, z towards the viewer) to the world, half way to straight up (like the ground's light)
	float3 nc = nm.rgb * 2.0 - 1.0;
	float3 right = float3(i.side.xy, 0);
	float3 facing = float3(-i.side.y, i.side.x, 0) * (front ? 1.0 : -1.0);
	float3 nw = normalize(right * nc.x + float3(0, 0, 1) * nc.y + facing * nc.z);
	nw = normalize(lerp(float3(0, 0, 1), nw, 0.35));
	float3 L = ambient.rgb;
	[unroll] for (int k = 0; k < 3; ++k)
		L += lightCol[k].rgb * saturate(dot(nw, lightDir[k].xyz));
	L *= lerp(0.86, 1.24, i.side.z) * lerp(0.35, 1.0, i.side.w);	// darker roots, sunlit tips: the tufts read against the ground
	L *= 1.31;	// grasstune: a green field as bright as (a touch brighter than) the bare ground it stands on (measured in game)
	float a = misc.y > 0.5 ? saturate((t.a - 0.5) / max(fwidth(t.a), 0.0001) + 0.5) : 1.0;
	return float4(col * L, a);
}
)HLSL";

	typedef HRESULT(WINAPI* CompileFn)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

	void releaseObjects()
	{
		SafeRelease(s_vs);
		SafeRelease(s_ps);
		SafeRelease(s_layout);
		SafeRelease(s_indices);
		SafeRelease(s_constants);
		SafeRelease(s_instances);
		s_instanceCapacity = 0;
		SafeRelease(s_atlasSRV);
		SafeRelease(s_atlas);
		SafeRelease(s_atlasNSRV);
		SafeRelease(s_atlasN);
		SafeRelease(s_shroudSRV);
		SafeRelease(s_shroud);
		s_shroudW = s_shroudH = 0;
		SafeRelease(s_burnSRV);
		SafeRelease(s_burn);
		s_burnDirty = !s_burnData.empty();
		s_burnDirtyX0 = s_burnDirtyY0 = 0;
		s_burnDirtyX1 = s_burnW - 1;
		s_burnDirtyY1 = s_burnH - 1;
		SafeRelease(s_sampler);
		SafeRelease(s_pointClamp);
		SafeRelease(s_blend);
		SafeRelease(s_blendA2C);
		SafeRelease(s_depth);
		SafeRelease(s_raster);
		s_uploaded = false;
	}

	/// A DDS (DXT5 / DXT1 / A8R8G8B8, legacy header, with mips) from the game's file system (packs and loose files) or, for tests,
	/// GameData\RemasterGrass\<file>. Returns false when it is not there or not understood.
	bool loadDds(const char* file, ID3D11Texture2D** tex, ID3D11ShaderResourceView** srv, AsciiString& from)
	{
		const char* const dirs[] = { "Art\\Textures\\", "RemasterGrass\\" };
		char* data = nullptr;
		Int bytes = 0;
		for (int d = 0; d < 2 && data == nullptr; ++d)
		{
			AsciiString path;
			path.format("%s%s", dirs[d], file);
			File* f = TheFileSystem != nullptr ? TheFileSystem->openFile(path.str(), File::READ | File::BINARY) : nullptr;
			if (f == nullptr)
				continue;
			bytes = f->size();
			data = f->readEntireAndClose();
			from = path;
		}
		if (data == nullptr)
			return false;
		bool ok = false;
		const unsigned char* u = (const unsigned char*)data;
		auto rd = [&](int at) -> unsigned int { return at + 4 <= bytes ? (unsigned int)u[at] | ((unsigned int)u[at + 1] << 8) | ((unsigned int)u[at + 2] << 16) | ((unsigned int)u[at + 3] << 24) : 0u; };
		if (bytes > 128 && memcmp(data, "DDS ", 4) == 0)
		{
			const UINT height = rd(12), width = rd(16);
			UINT mips = rd(28);
			mips = mips == 0 ? 1 : mips;
			const unsigned int pfFlags = rd(80), fourCC = rd(84), rgbBits = rd(88);
			DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
			int blockBytes = 0;
			if ((pfFlags & 4u) && fourCC == 0x35545844u)	// DXT5
			{
				fmt = DXGI_FORMAT_BC3_UNORM;
				blockBytes = 16;
			}
			else if ((pfFlags & 4u) && fourCC == 0x31545844u)	// DXT1
			{
				fmt = DXGI_FORMAT_BC1_UNORM;
				blockBytes = 8;
			}
			else if ((pfFlags & 0x40u) && rgbBits == 32u && rd(92) == 0x00FF0000u)	// A8R8G8B8
				fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
			if (fmt != DXGI_FORMAT_UNKNOWN && width > 0 && height > 0 && width <= 8192 && height <= 8192 && mips <= 14)
			{
				std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
				size_t at = 128;
				UINT w = width, h = height;
				ok = true;
				for (UINT m = 0; m < mips && ok; ++m)
				{
					const size_t pitch = blockBytes ? (size_t)((w + 3) / 4) * blockBytes : (size_t)w * 4;
					const size_t rows = blockBytes ? (size_t)((h + 3) / 4) : (size_t)h;
					if (at + pitch * rows > (size_t)bytes)
						ok = false;
					else
					{
						init[m].pSysMem = u + at;
						init[m].SysMemPitch = (UINT)pitch;
						at += pitch * rows;
					}
					w = w > 1 ? w / 2 : 1;
					h = h > 1 ? h / 2 : 1;
				}
				if (ok)
				{
					D3D11_TEXTURE2D_DESC td = {};
					td.Width = width;
					td.Height = height;
					td.MipLevels = mips;
					td.ArraySize = 1;
					td.Format = fmt;
					td.SampleDesc.Count = 1;
					td.Usage = D3D11_USAGE_IMMUTABLE;
					td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
					ok = SUCCEEDED(s_device->CreateTexture2D(&td, init.data(), tex)) && SUCCEEDED(s_device->CreateShaderResourceView(*tex, nullptr, srv));
				}
			}
			if (ok)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: %s %ux%u, %u mips", from.str(), width, height, mips);
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: %s is not a DDS this loader knows (DXT5 / DXT1 / A8R8G8B8 with a legacy header) or is cut short", from.str());
		}
		delete[] data;
		return ok;
	}

	bool loadArt()
	{
		AsciiString a, n;
		if (!loadDds("ZHR_GrassAtlas.dds", &s_atlas, &s_atlasSRV, a))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: ZHR_GrassAtlas.dds not found (Art\\Textures in a pack, or GameData\\RemasterGrass)");
			return false;
		}
		if (!loadDds("ZHR_GrassAtlas_N.dds", &s_atlasN, &s_atlasNSRV, n))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: ZHR_GrassAtlas_N.dds not found; flat lighting, full ground tint");
			// a 1x1 stand-in: normal straight out of the card, tint weight 1
			const unsigned char px[4] = { 128, 128, 255, 255 };
			D3D11_TEXTURE2D_DESC td = {};
			td.Width = td.Height = 1;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_IMMUTABLE;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			D3D11_SUBRESOURCE_DATA init = { px, 4, 0 };
			if (FAILED(s_device->CreateTexture2D(&td, &init, &s_atlasN)) || FAILED(s_device->CreateShaderResourceView(s_atlasN, nullptr, &s_atlasNSRV)))
				return false;
		}
		return true;
	}

	bool ensureObjects()
	{
		if (s_failed || s_ext == nullptr)
			return false;
		ID3D11Device* dev = s_ext->GetDevice();
		if (dev == nullptr)
			return false;
		if (dev != s_device)
		{
			releaseObjects();
			s_device = dev;
		}
		if (s_vs != nullptr)
			return true;
		const char* what = "shader compiler (d3dcompiler_47.dll)";
		HMODULE lib = LoadLibraryA("d3dcompiler_47.dll");
		CompileFn compile = lib ? (CompileFn)GetProcAddress(lib, "D3DCompile") : nullptr;
		HRESULT hr = compile ? S_OK : E_FAIL;
		ID3DBlob* vsb = nullptr;
		ID3DBlob* psb = nullptr;
		ID3DBlob* err = nullptr;
		if (SUCCEEDED(hr))
		{
			what = "vertex shader";
			hr = compile(kShader, strlen(kShader), "grass", nullptr, nullptr, "vs_main", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &err);
			if (FAILED(hr) && err)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: %s", (const char*)err->GetBufferPointer());
			SafeRelease(err);
		}
		if (SUCCEEDED(hr))
		{
			what = "pixel shader";
			hr = compile(kShader, strlen(kShader), "grass", nullptr, nullptr, "ps_main", "ps_4_1", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err);
			if (FAILED(hr) && err)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: %s", (const char*)err->GetBufferPointer());
			SafeRelease(err);
		}
		if (SUCCEEDED(hr))
			hr = s_device->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &s_vs);
		if (SUCCEEDED(hr))
			hr = s_device->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &s_ps);
		if (SUCCEEDED(hr))
		{
			what = "input layout";
			const D3D11_INPUT_ELEMENT_DESC el[] = {
				{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
				{ "TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 12, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
				{ "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
				{ "TEXCOORD", 1, DXGI_FORMAT_R32_UINT, 0, 20, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
				{ "TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
				{ "TEXCOORD", 3, DXGI_FORMAT_R32_FLOAT, 0, 28, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
			};
			hr = s_device->CreateInputLayout(el, 6, vsb->GetBufferPointer(), vsb->GetBufferSize(), &s_layout);
		}
		SafeRelease(vsb);
		SafeRelease(psb);
		if (SUCCEEDED(hr))
		{
			what = "index buffer";
			unsigned short idx[18];
			for (int q = 0; q < 3; ++q)
			{
				const unsigned short b = (unsigned short)(q * 4);
				const unsigned short t[6] = { 0, 2, 1, 1, 2, 3 };
				for (int k = 0; k < 6; ++k)
					idx[q * 6 + k] = (unsigned short)(b + t[k]);
			}
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(idx);
			bd.Usage = D3D11_USAGE_IMMUTABLE;
			bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
			D3D11_SUBRESOURCE_DATA init = { idx, 0, 0 };
			hr = s_device->CreateBuffer(&bd, &init, &s_indices);
		}
		if (SUCCEEDED(hr))
		{
			what = "constants";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(Constants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = s_device->CreateBuffer(&bd, nullptr, &s_constants);
		}
		if (SUCCEEDED(hr))
		{
			what = "states";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_ANISOTROPIC;
			sd.MaxAnisotropy = 4;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = s_device->CreateSamplerState(&sd, &s_sampler);
			if (SUCCEEDED(hr))
			{
				sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
				sd.MaxAnisotropy = 1;
				hr = s_device->CreateSamplerState(&sd, &s_pointClamp);
			}
			D3D11_BLEND_DESC bd = {};
			bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			if (SUCCEEDED(hr))
				hr = s_device->CreateBlendState(&bd, &s_blend);
			bd.AlphaToCoverageEnable = TRUE;
			if (SUCCEEDED(hr))
				hr = s_device->CreateBlendState(&bd, &s_blendA2C);
			D3D11_DEPTH_STENCIL_DESC dd = {};
			dd.DepthEnable = TRUE;
			dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			if (SUCCEEDED(hr))
				hr = s_device->CreateDepthStencilState(&dd, &s_depth);
			D3D11_RASTERIZER_DESC rd = {};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = TRUE;
			if (SUCCEEDED(hr))
				hr = s_device->CreateRasterizerState(&rd, &s_raster);
		}
		if (SUCCEEDED(hr))
		{
			what = "art (ZHR_GrassAtlas.dds)";
			hr = loadArt() ? S_OK : E_FAIL;
		}
		if (FAILED(hr))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: the %s could not be made (hr 0x%08lX); no ground cover", what, (unsigned long)hr);
			releaseObjects();
			s_failed = true;
			return false;
		}
		return true;
	}

	/// The map's road segments into a cell mask (1 = road or its shoulder)
	void markRoads(std::vector<unsigned char>& mask, int W, int H, int border)
	{
		int segments = 0;
		for (MapObject* a = MapObject::getFirstMapObject(); a != nullptr; a = a->getNext())
		{
			if (!a->getFlag(FLAG_ROAD_POINT1))
				continue;
			MapObject* b = a->getNext();
			if (b == nullptr || !b->getFlag(FLAG_ROAD_POINT2))
				continue;
			float width = 30.0f;
			if (TheTerrainRoads != nullptr)
			{
				TerrainRoadType* road = TheTerrainRoads->findRoad(a->getName());
				if (road != nullptr)
					width = road->getRoadWidth() * road->getRoadWidthInTexture();
			}
			const float half = width * 0.5f + 4.0f;
			const float ax = a->getLocation()->x, ay = a->getLocation()->y, bx = b->getLocation()->x, by = b->getLocation()->y;
			const float minX = std::min(ax, bx) - half, maxX = std::max(ax, bx) + half, minY = std::min(ay, by) - half, maxY = std::max(ay, by) + half;
			const float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
			for (int cy = (int)floorf(minY / MAP_XY_FACTOR) + border; cy <= (int)floorf(maxY / MAP_XY_FACTOR) + border; ++cy)
				for (int cx = (int)floorf(minX / MAP_XY_FACTOR) + border; cx <= (int)floorf(maxX / MAP_XY_FACTOR) + border; ++cx)
				{
					if (cx < 0 || cy < 0 || cx >= W || cy >= H)
						continue;
					const float px = ((float)(cx - border) + 0.5f) * MAP_XY_FACTOR, py = ((float)(cy - border) + 0.5f) * MAP_XY_FACTOR;
					float t = len2 > 0.0f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
					t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
					const float ex = ax + dx * t - px, ey = ay + dy * t - py;
					if (ex * ex + ey * ey <= (half + MAP_XY_FACTOR * 0.71f) * (half + MAP_XY_FACTOR * 0.71f))
						mask[(size_t)cy * W + cx] = 1;
				}
			++segments;
		}
		if (s_log)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: %d road segments kept clear", segments);
	}

	void buildField(WorldHeightMap* hm, int density, bool newMap)
	{
		const DWORD t0 = timeGetTime();
		s_inst.clear();
		s_patches.clear();
		s_uploaded = false;
		const int W = hm->getXExtent(), H = hm->getYExtent(), border = hm->getBorderSizeInline();
		const unsigned int mapSeed = ZhrGrass::nameHash(TheGlobalData != nullptr ? TheGlobalData->m_mapName.str() : "");
		// per texture class: grassart's fine set (1 GREEN 2 MEADOW 3 STEPPE 4 SCRUB 5 DIRT 6 FROZEN) + density, by the terrain type's
		// name (kZhrGrassTerrain, all 247 Terrain.ini types); custom names fall back to the class table / name words
		// (getTextureClass returns TXTextureClass.globalTextureClass, which is -1 in the game (set by the editor only), so each
		// cell's class is found by its name, getTerrainNameAt)
		std::vector<ZhrGrass::ClassEntry> classes;
		std::vector<AsciiString> classNames;
		std::vector<unsigned char> classGreenMask;	// grassart's greenMask rows: grass only where the ground itself is green
		for (int i = 0; i < NUM_TEXTURE_CLASSES; ++i)
		{
			TXTextureClass tc = hm->getTextureFromIndex(i);
			if (tc.name.isEmpty())
				continue;
			ZhrGrass::ClassEntry e = { 0, 0.0f };
			if (!tc.name.isEmpty())
			{
				int row = -1;
				for (int r = 0; r < (int)(sizeof(kZhrGrassTerrain) / sizeof(kZhrGrassTerrain[0])); ++r)
					if (_stricmp(kZhrGrassTerrain[r].name, tc.name.str()) == 0)
					{
						row = r;
						break;
					}
				int cls = -1;
				if (row >= 0)
				{
					e.set = kZhrGrassTerrain[row].fineSet;
					e.density = kZhrGrassTerrain[row].density;
				}
				else
				{
					TerrainType* tt = TheTerrainTypes != nullptr ? TheTerrainTypes->findTerrain(tc.name) : nullptr;
					cls = tt != nullptr ? (int)tt->getClass() : 0;
					ZhrGrass::ClassEntry c = cls != 0 ? ZhrGrass::fromTerrainClass(cls) : ZhrGrass::fromName(tc.name.str());
					e.set = ZhrGrass::fineFromCoarse(c.set);
					e.density = c.density;
				}
				if (e.set < 0 || e.set > ZhrGrassArt::kSetCount)
					e.set = 0;
				e.density *= ZhrGrass::fineSetFactor(e.set);
				if (s_log && tc.numTiles > 0)
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: terrain '%s' %s -> set %s density %.2f", tc.name.str(), row >= 0 ? "(table)" : "(not in the table: by class / name)",
						e.set > 0 ? ZhrGrassArt::kSets[e.set - 1].name : "none", (double)e.density);
			}
			classes.push_back(e);
			classNames.push_back(tc.name);
			{
				bool gm = false;
				for (int r = 0; r < (int)(sizeof(kZhrGrassTerrain) / sizeof(kZhrGrassTerrain[0])) && !tc.name.isEmpty(); ++r)
					if (_stricmp(kZhrGrassTerrain[r].name, tc.name.str()) == 0)
					{
						gm = kZhrGrassTerrain[r].greenMask != 0;
						break;
					}
				classGreenMask.push_back(gm ? 1 : 0);
			}
		}
		int namedCells = 0;
		std::vector<unsigned char> cellSet((size_t)W * H, 0);
		std::vector<float> cellDensity((size_t)W * H, 0.0f);
		for (int cy = 0; cy < H - 1; ++cy)
			for (int cx = 0; cx < W - 1; ++cx)
			{
				if (cx < border || cy < border || cx >= W - 1 - border || cy >= H - 1 - border)
					continue;	// grasstune: nothing in the map's border (drawn black past the playable edge; tufts showed there)
				const AsciiString name = hm->getTerrainNameAt(((float)(cx - border) + 0.5f) * MAP_XY_FACTOR, ((float)(cy - border) + 0.5f) * MAP_XY_FACTOR);
				if (name.isEmpty())
					continue;
				int c = -1;
				for (int k = 0; k < (int)classNames.size() && c < 0; ++k)
					if (classNames[k].str() == name.str() || _stricmp(classNames[k].str(), name.str()) == 0)
						c = k;
				if (c < 0)
					continue;
				float cd = classes[c].density;
				if (classGreenMask[c])
				{
					// sand / snow / dirt tiles with grass patches painted in: keep the tufts on the green parts only (the cell's own
					// texture colour: greenness g - (r + b) / 2, fading in from 0.02 to 0.06)
					RGBColor gc;
					hm->getTerrainColorAt(((float)(cx - border) + 0.5f) * MAP_XY_FACTOR, ((float)(cy - border) + 0.5f) * MAP_XY_FACTOR, &gc);
					const float gn = gc.green - 0.5f * (gc.red + gc.blue);
					cd = (gc.green > gc.red * 0.95f) ? cd * ZhrGrass::sat((gn - 0.02f) / 0.04f) : 0.0f;
				}
				cellSet[(size_t)cy * W + cx] = cd > 0.0f ? (unsigned char)classes[c].set : 0;
				cellDensity[(size_t)cy * W + cx] = cd;
				++namedCells;
			}
		std::vector<unsigned char> road((size_t)W * H, 0);
		markRoads(road, W, H, border);
		if (newMap || s_burnW != W * 2 || s_burnH != H * 2 || s_burnBorder != border)
		{	// a new map starts unburnt (the old map's burns stayed on a same-size map before)
			s_burnW = W * 2;
			s_burnH = H * 2;
			s_burnBorder = border;
			s_burnData.assign((size_t)s_burnW * s_burnH, 0);
			s_burnMarks = 0;
			s_burnDirty = false;
			s_burnDirtyX0 = s_burnDirtyY0 = 0;
			s_burnDirtyX1 = s_burnDirtyY1 = -1;
			SafeRelease(s_burnSRV);
			SafeRelease(s_burn);
		}
		const int candidates = ZhrGrass::candidatesPerCell(density);
		const int patchesX = (W + kPatchCells - 1) / kPatchCells, patchesY = (H + kPatchCells - 1) / kPatchCells;
		std::vector<std::vector<ZhrGrass::Instance> > byPatch((size_t)patchesX * patchesY);
		for (int cy = 1; cy < H - 2; ++cy)
			for (int cx = 1; cx < W - 2; ++cx)
			{
				const size_t ci = (size_t)cy * W + cx;
				const int set = cellSet[ci];
				float d = cellDensity[ci];
				if (set <= 0 || set > ZhrGrassArt::kSetCount || !(d > 0.0f) || road[ci])
					continue;
				if (hm->getCliffState(cx, cy))
					continue;
				// next to a bare class (concrete, asphalt, rock): a thin edge
				int bare = 0;
				bare += cellSet[ci - 1] == 0 ? 1 : 0;
				bare += cellSet[ci + 1] == 0 ? 1 : 0;
				bare += cellSet[ci - W] == 0 ? 1 : 0;
				bare += cellSet[ci + W] == 0 ? 1 : 0;
				bare += road[ci - 1] + road[ci + 1] + road[ci - W] + road[ci + W];
				if (bare > 0)
					d *= 0.3f;
				const float x0 = (float)(cx - border) * MAP_XY_FACTOR, y0 = (float)(cy - border) * MAP_XY_FACTOR;
				RGBColor ground;
				hm->getTerrainColorAt(x0 + 5.0f, y0 + 5.0f, &ground);
				for (int k = 0; k < candidates; ++k)
				{
					const unsigned int h = ZhrGrass::hash3((unsigned int)cx, (unsigned int)cy, (unsigned int)k ^ mapSeed);
					const float px = x0 + ZhrGrass::h01(ZhrGrass::hash(h + 1u)) * MAP_XY_FACTOR;
					const float py = y0 + ZhrGrass::h01(ZhrGrass::hash(h + 2u)) * MAP_XY_FACTOR;
					if (ZhrGrass::h01(h) >= d * ZhrGrass::patchiness(px, py, mapSeed))
						continue;
					Coord3D n;
					const float pz = TheTerrainRenderObject->getHeightMapHeight(px, py, &n);
					if (n.z < 0.82f)
						continue;	// steep
					if (TheTerrainLogic != nullptr && TheTerrainLogic->isUnderwater(px, py))
						continue;
					ZhrGrass::Instance in;
					const ZhrGrassArt::SetDef& sd = ZhrGrassArt::kSets[set - 1];
					const int card = sd.card[ZhrGrass::pickWeighted(sd.weight, sd.count, ZhrGrass::h01(ZhrGrass::hash(h + 3u)))];
					const ZhrGrassArt::Card& cd = ZhrGrassArt::kCards[card];
					in.x = px;
					in.y = py;
					in.z = pz - 0.1f;
					in.yaw = ZhrGrass::h01(ZhrGrass::hash(h + 5u)) * 6.2831853f;
					in.scale = 0.78f + 0.37f * ZhrGrass::h01(ZhrGrass::hash(h + 4u));
					in.card = (unsigned int)card | ((ZhrGrass::hash(h + 7u) & 1u) << 8);
					in.tint = ZhrGrass::packColor(ZhrGrass::tintRatio(ground.red, cd.mean[0] / 255.0f) / 1.6f, ZhrGrass::tintRatio(ground.green, cd.mean[1] / 255.0f) / 1.6f,
						ZhrGrass::tintRatio(ground.blue, cd.mean[2] / 255.0f) / 1.6f, 0) | ((unsigned int)(ZhrGrass::sat(sd.tintStrength) * 255.0f + 0.5f) << 24);
					in.seed = ZhrGrass::h01(ZhrGrass::hash(h + 6u));
					byPatch[(size_t)(cy / kPatchCells) * patchesX + (cx / kPatchCells)].push_back(in);
				}
			}
		for (int py = 0; py < patchesY; ++py)
			for (int px = 0; px < patchesX; ++px)
			{
				std::vector<ZhrGrass::Instance>& v = byPatch[(size_t)py * patchesX + px];
				if (v.empty())
					continue;
				// by seed: the vertex shader shrinks the tufts with seed >= the distance keep fraction to nothing, so a patch draws
				// only the prefix that can show (W3DRemasterGrass_Draw)
				std::stable_sort(v.begin(), v.end(), [](const ZhrGrass::Instance& a, const ZhrGrass::Instance& b) { return a.seed < b.seed; });
				Patch p;
				p.start = (UINT)s_inst.size();
				p.count = (UINT)v.size();
				float minZ = 1e9f, maxZ = -1e9f;
				for (size_t i = 0; i < v.size(); ++i)
				{
					minZ = std::min(minZ, v[i].z);
					maxZ = std::max(maxZ, v[i].z);
				}
				p.cx = ((float)(px * kPatchCells - border) + kPatchCells * 0.5f) * MAP_XY_FACTOR;
				p.cy = ((float)(py * kPatchCells - border) + kPatchCells * 0.5f) * MAP_XY_FACTOR;
				p.cz = 0.5f * (minZ + maxZ) + 3.0f;
				const float half = kPatchCells * 0.5f * MAP_XY_FACTOR + 8.0f;
				p.radius = sqrtf(2.0f * half * half + (0.5f * (maxZ - minZ) + 6.0f) * (0.5f * (maxZ - minZ) + 6.0f));
				s_inst.insert(s_inst.end(), v.begin(), v.end());
				s_patches.push_back(p);
			}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: map '%s': %u tufts in %u patches at %s (%lu ms; %d x %d cells, %d named, %u terrain types)", TheGlobalData != nullptr ? TheGlobalData->m_mapName.str() : "?",
			(unsigned)s_inst.size(), (unsigned)s_patches.size(), ZhrGrass::densityName(density), (unsigned long)(timeGetTime() - t0), W, H, namedCells, (unsigned)classes.size());
	}

	bool upload()
	{
		if (s_uploaded)
			return true;
		if (s_inst.empty())
		{
			s_uploaded = true;
			return true;
		}
		SafeRelease(s_instances);
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = (UINT)(s_inst.size() * sizeof(ZhrGrass::Instance));
		bd.Usage = D3D11_USAGE_IMMUTABLE;
		bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		D3D11_SUBRESOURCE_DATA init = { s_inst.data(), 0, 0 };
		if (FAILED(s_device->CreateBuffer(&bd, &init, &s_instances)))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: the instance buffer (%u tufts) could not be made; no ground cover on this map", (unsigned)s_inst.size());
			s_inst.clear();
			s_patches.clear();
		}
		s_uploaded = true;
		return true;
	}

	/// The shroud into a small R8 texture (at most every 4th drawn frame and at most ~15 times a second)
	bool updateShroud(ID3D11DeviceContext* ctx, float* shroudConst)
	{
		W3DShroud* shroud = TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->getShroud() : nullptr;
		if (shroud == nullptr || !shroud->hasShroudData() || shroud->getNumShroudCellsX() <= 0 || shroud->getNumShroudCellsY() <= 0)	// no cells between a map's reset and the next init
			return false;
		const int w = shroud->getNumShroudCellsX(), h = shroud->getNumShroudCellsY();
		if (w != s_shroudW || h != s_shroudH || s_shroud == nullptr)
		{
			SafeRelease(s_shroudSRV);
			SafeRelease(s_shroud);
			D3D11_TEXTURE2D_DESC td = {};
			td.Width = (UINT)w;
			td.Height = (UINT)h;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8_UNORM;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(s_device->CreateTexture2D(&td, nullptr, &s_shroud)) || FAILED(s_device->CreateShaderResourceView(s_shroud, nullptr, &s_shroudSRV)))
			{
				SafeRelease(s_shroud);
				return false;
			}
			s_shroudW = w;
			s_shroudH = h;
			s_shroudData.assign((size_t)w * h, 255);
			s_shroudTick = 0;
		}
		const DWORD now = timeGetTime();
		if (s_shroudTick == 0u || (s_shroudTick >= 4u && now - s_shroudCopiedAt >= 66u))
		{
			s_shroudTick = 0;
			s_shroudCopiedAt = now;
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
					s_shroudData[(size_t)y * w + x] = shroud->getShroudLevel(x, y);
			ctx->UpdateSubresource(s_shroud, 0, nullptr, s_shroudData.data(), (UINT)w, 0);
		}
		++s_shroudTick;
		shroudConst[0] = shroud->getDrawOriginX();
		shroudConst[1] = shroud->getDrawOriginY();
		shroudConst[2] = 1.0f / (shroud->getCellWidth() * (float)w);
		shroudConst[3] = 1.0f / (shroud->getCellHeight() * (float)h);
		return true;
	}

	/// The burn map into its texture when a mark was added (or the device was made again)
	bool updateBurn(ID3D11DeviceContext* ctx, float* burnConst)
	{
		if (s_burnMarks == 0 || s_burnData.empty())
			return false;
		if (s_burn == nullptr)
		{
			D3D11_TEXTURE2D_DESC td = {};
			td.Width = (UINT)s_burnW;
			td.Height = (UINT)s_burnH;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8_UNORM;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(s_device->CreateTexture2D(&td, nullptr, &s_burn)) || FAILED(s_device->CreateShaderResourceView(s_burn, nullptr, &s_burnSRV)))
			{
				SafeRelease(s_burn);
				return false;
			}
			s_burnDirty = true;
			s_burnDirtyX0 = s_burnDirtyY0 = 0;
			s_burnDirtyX1 = s_burnW - 1;
			s_burnDirtyY1 = s_burnH - 1;
		}
		if (s_burnDirty)
		{
			// only the box the new marks touched (a whole-map upload is 0.6-1.6 MB)
			if (s_burnDirtyX1 >= s_burnDirtyX0 && s_burnDirtyY1 >= s_burnDirtyY0)
			{
				D3D11_BOX box = { (UINT)s_burnDirtyX0, (UINT)s_burnDirtyY0, 0, (UINT)s_burnDirtyX1 + 1, (UINT)s_burnDirtyY1 + 1, 1 };
				ctx->UpdateSubresource(s_burn, 0, &box, s_burnData.data() + (size_t)s_burnDirtyY0 * s_burnW + s_burnDirtyX0, (UINT)s_burnW, 0);
			}
			s_burnDirty = false;
			s_burnDirtyX0 = s_burnDirtyY0 = 0;
			s_burnDirtyX1 = s_burnDirtyY1 = -1;
		}
		burnConst[0] = (float)s_burnBorder * MAP_XY_FACTOR;
		burnConst[1] = (float)s_burnBorder * MAP_XY_FACTOR;
		burnConst[2] = 1.0f / ((float)s_burnW * MAP_XY_FACTOR * 0.5f);
		burnConst[3] = 1.0f / ((float)s_burnH * MAP_XY_FACTOR * 0.5f);
		return true;
	}

	/// Up to kMaxCircles drawables near the camera's look-at: units flatten the grass, structures clear it. Only drawables the
	/// player sees (not hidden, not under the shroud), so the grass never gives anything away.
	/// The drawables that can touch the grass (units and structures), in drawable-list order, with their template's
	/// circle. Only the template decides who is in it, so it stays right until a drawable joins or leaves the list.
	struct CircleSource
	{
		Drawable* d;
		float r, kind;
	};
	std::vector<CircleSource> s_circleSources;
	UnsignedInt s_circleSourcesVersion = 0;
	bool s_circleSourcesValid = false;

	void refreshCircleSources()
	{
		if (s_circleSourcesValid && s_circleSourcesVersion == TheRemasterDrawableListVersion)
			return;
		s_circleSources.clear();
		s_circleSourcesVersion = TheRemasterDrawableListVersion;
		s_circleSourcesValid = true;
		for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr; d = d->getNextDrawable())
		{
			const ThingTemplate* t = d->getTemplate();
			if (t == nullptr)
				continue;
			const bool structure = t->isKindOf(KINDOF_STRUCTURE);
			const bool unit = t->isKindOf(KINDOF_VEHICLE) || t->isKindOf(KINDOF_INFANTRY) || t->isKindOf(KINDOF_MINE);
			if (!structure && !unit)
				continue;
			float r = t->getTemplateGeometryInfo().getBoundingCircleRadius();
			if (structure)
				r = t->getTemplateGeometryInfo().getMajorRadius() > 0.0f ? std::max(t->getTemplateGeometryInfo().getMajorRadius(), t->getTemplateGeometryInfo().getMinorRadius()) * 1.05f : r;
			r = std::min(std::max(r, 3.0f), 160.0f);
			const CircleSource c = { d, r, structure ? 1.0f : (t->isKindOf(KINDOF_INFANTRY) ? 2.0f : 0.0f) };
			s_circleSources.push_back(c);
		}
	}

	int gatherCircles(float (*out)[4], float lookX, float lookY, float reach)
	{
		struct Cand
		{
			float d2, x, y, r, kind;
		};
		Cand cands[256];
		int n = 0;
		if (TheGameClient == nullptr)
			return 0;
		refreshCircleSources();
		for (const CircleSource& src : s_circleSources)
		{
			Drawable* d = src.d;
			if (d->isDrawableEffectivelyHidden() || d->getFullyObscuredByShroud())
				continue;
			const Coord3D* p = d->getPosition();
			const float dx = p->x - lookX, dy = p->y - lookY, d2 = dx * dx + dy * dy;
			if (d2 > reach * reach)
				continue;
			Cand c = { d2, p->x, p->y, src.r, src.kind };
			if (n < 256)
				cands[n++] = c;
			else
			{
				int worst = 0;
				for (int i = 1; i < n; ++i)
					if (cands[i].d2 > cands[worst].d2)
						worst = i;
				if (c.d2 < cands[worst].d2)
					cands[worst] = c;
			}
		}
		std::sort(cands, cands + n, [](const Cand& a, const Cand& b) { return a.d2 < b.d2; });
		const int m = std::min(n, kMaxCircles);
		for (int i = 0; i < m; ++i)
		{
			out[i][0] = cands[i].x;
			out[i][1] = cands[i].y;
			out[i][2] = cands[i].r;
			out[i][3] = cands[i].kind;
		}
		return m;
	}
#endif
}

bool W3DRemasterGrass_On()
{
	if (s_mode < 0)
		resolve();
	return s_mode > 0;
}

void W3DRemasterGrass_DeviceReady(IRemasterD3D11Ext* ext)
{
#if RTS_REMASTER_D3D11
	s_ext = nullptr;
	if (!W3DRemasterGrass_On())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: off");
		return;
	}
	if (ext == nullptr)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: needs the native renderer; off");
		return;
	}
	s_ext = ext;
	s_failed = false;
	const bool ok = ensureObjects();
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: %s (density %s; GPU-instanced ground cover from the terrain's textures, sways in the wind, flattens round units, "
		"clear under structures and roads; RemasterAutoTrim level 1 = one density lower, 2 = Low, 3+ = off; drawing only)",
		ok ? "on" : "off (could not make its shaders)", ZhrGrass::densityName(s_density));
#else
	(void)ext;
	if (W3DRemasterGrass_On())
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: this build has no native renderer; off");
#endif
}

void W3DRemasterGrass_AddScorch(float x, float y, float radius)
{
#if RTS_REMASTER_D3D11
	if (s_mode <= 0 || s_burnData.empty() || !(radius > 0.0f) || !(radius < 2000.0f) || x != x || y != y)
		return;
	// the burn: full inside 0.75 x the radius, fading to nothing at 1.05 x (texels of 5 world units)
	const float texel = MAP_XY_FACTOR * 0.5f;
	const float cx = x / texel + (float)s_burnBorder * 2.0f, cy = y / texel + (float)s_burnBorder * 2.0f;
	const float r0 = radius * 0.75f / texel, r1 = radius * 1.05f / texel + 0.5f;
	const int x0 = std::max(0, (int)floorf(cx - r1)), x1 = std::min(s_burnW - 1, (int)ceilf(cx + r1));
	const int y0 = std::max(0, (int)floorf(cy - r1)), y1 = std::min(s_burnH - 1, (int)ceilf(cy + r1));
	if (x1 < x0 || y1 < y0)
		return;
	for (int ty = y0; ty <= y1; ++ty)
		for (int tx = x0; tx <= x1; ++tx)
		{
			const float dx = (float)tx + 0.5f - cx, dy = (float)ty + 0.5f - cy;
			const float d = sqrtf(dx * dx + dy * dy);
			const float k = d <= r0 ? 1.0f : (d >= r1 ? 0.0f : 1.0f - (d - r0) / (r1 - r0));
			unsigned char& b = s_burnData[(size_t)ty * s_burnW + tx];
			const unsigned char v = (unsigned char)(k * 255.0f + 0.5f);
			if (v > b)
				b = v;
		}
	++s_burnMarks;
	if (s_burnDirtyX1 < s_burnDirtyX0 || s_burnDirtyY1 < s_burnDirtyY0)
	{
		s_burnDirtyX0 = x0;
		s_burnDirtyY0 = y0;
		s_burnDirtyX1 = x1;
		s_burnDirtyY1 = y1;
	}
	else
	{
		s_burnDirtyX0 = std::min(s_burnDirtyX0, x0);
		s_burnDirtyY0 = std::min(s_burnDirtyY0, y0);
		s_burnDirtyX1 = std::max(s_burnDirtyX1, x1);
		s_burnDirtyY1 = std::max(s_burnDirtyY1, y1);
	}
	s_burnDirty = true;
#else
	(void)x;
	(void)y;
	(void)radius;
#endif
}

void W3DRemasterGrass_Shutdown()
{
#if RTS_REMASTER_D3D11
	releaseObjects();
	s_inst.clear();
	s_patches.clear();
	s_builtMap = nullptr;
	s_ext = nullptr;
#endif
}

#if RTS_REMASTER_D3D11
/// Places the grass of the current map unless that is done; false when there is no map or nothing to draw it with
static bool prepareField()
{
	WorldHeightMap* hm = TheTerrainRenderObject->getMap();
	if (hm == nullptr || !ensureObjects())
		return false;
	const char* mapName = TheGlobalData != nullptr ? TheGlobalData->m_mapName.str() : nullptr;
	if (hm != s_builtMap || mapName != s_builtMapName || s_builtDensity != s_density)
	{
		buildField(hm, s_density, hm != s_builtMap || mapName != s_builtMapName);
		s_builtMap = hm;
		s_builtMapName = mapName;
		s_builtDensity = s_density;
	}
	return true;
}
#endif

void W3DRemasterGrass_Prepare()
{
#if RTS_REMASTER_D3D11
	if (s_ext != nullptr && !s_failed && TheTerrainRenderObject != nullptr && prepareField())
		upload();
#endif
}

void W3DRemasterGrass_Draw(CameraClass& camera)
{
#if RTS_REMASTER_D3D11
	if (s_ext == nullptr || s_failed || TheTerrainRenderObject == nullptr || TheGameLogic == nullptr || !TheGameLogic->isInGame())
		return;
	if (ShaderClass::Is_Backface_Culling_Inverted())	// not the water's mirrored pass
		return;
	const int drawDensity = ZhrGrass::trimmedDensity(s_density, W3DRemaster_AutoTrimLevel());
	if (drawDensity < 0)
		return;
	if (!prepareField() || !upload() || s_inst.empty() || s_instances == nullptr)
		return;

	// the clock (real time, stands still while paused)
	const DWORD now = timeGetTime();
	const bool paused = TheGameLogic->isGamePaused();
	if (s_lastTick != 0 && !paused)
		s_clock += std::min((double)(now - s_lastTick) / 1000.0, 0.1);
	s_lastTick = now;

	static Constants c;
	D3DMATRIX view, proj;
	DX8Wrapper::_Get_DX8_Transform(D3DTS_VIEW, view);
	DX8Wrapper::_Get_DX8_Transform(D3DTS_PROJECTION, proj);
	if (proj._34 == 0.0f)
		return;	// not a perspective camera
	const float* V = &view._11;
	const float* P = &proj._11;
	for (int r = 0; r < 4; ++r)
		for (int k = 0; k < 4; ++k)
		{
			float s = 0.0f;
			for (int j = 0; j < 4; ++j)
				s += V[r * 4 + j] * P[j * 4 + k];
			c.viewProj[r * 4 + k] = s;
		}
	const Vector3 cam = camera.Get_Position();
	const float groundUnder = TheTerrainRenderObject->getHeightMapHeight(cam.X, cam.Y, nullptr);
	const float camHeight = cam.Z - groundUnder;
	// the fade distances follow the camera's height (zoomed out = looking from further away)
	const float hRef = std::max(camHeight, 120.0f);
	const float fadeEnd = std::min(hRef * 3.2f, 1800.0f);
	c.camPos[0] = cam.X;
	c.camPos[1] = cam.Y;
	c.camPos[2] = cam.Z;
	c.camPos[3] = fadeEnd;
	c.fade[0] = fadeEnd * 0.35f;
	c.fade[1] = fadeEnd * 0.8f;
	c.fade[2] = 0.45f;
	c.fade[3] = fadeEnd * 0.82f;
	// the trim: draw the field built at the chosen density thinner (no rebuild)
	const float keep = (float)ZhrGrass::candidatesPerCell(drawDensity) / (float)ZhrGrass::candidatesPerCell(s_density);
	// zoomed far out (above ~2.4 x the default height) the grass fades away
	const float zoomFade = 1.0f - ZhrGrass::sat((camHeight - 650.0f) / 250.0f);
	if (!(zoomFade > 0.0f))
		return;

	// frustum planes (row vectors: clip = p x M; left = col3 + col0, ...)
	float planes[6][4];
	const float* M = c.viewProj;
	for (int k = 0; k < 4; ++k)
	{
		const float c0 = M[k * 4 + 0], c1 = M[k * 4 + 1], c2 = M[k * 4 + 2], c3 = M[k * 4 + 3];
		planes[0][k] = c3 + c0;
		planes[1][k] = c3 - c0;
		planes[2][k] = c3 + c1;
		planes[3][k] = c3 - c1;
		planes[4][k] = c2;
		planes[5][k] = c3 - c2;
	}
	for (int p = 0; p < 6; ++p)
	{
		const float l = sqrtf(planes[p][0] * planes[p][0] + planes[p][1] * planes[p][1] + planes[p][2] * planes[p][2]);
		if (l > 0.0f)
			for (int k = 0; k < 4; ++k)
				planes[p][k] /= l;
	}
	struct Run
	{
		UINT start, count;
	};
	static std::vector<Run> runs;
	runs.clear();
	UINT tufts = 0, tuftsInView = 0;
	// the vertex shader's distance thinning: a tuft shows only while seed < keepAt(its distance), and keepAt falls with the
	// distance, so the patch's nearest point gives the largest keepAt and only the seed-sorted prefix below it is drawn
	const float patchHalfDiag = kPatchCells * 0.5f * MAP_XY_FACTOR * 1.41421356f + 1.0f;
	const float thinSpan = std::max(c.fade[1] - c.fade[0], 1.0f);
	for (size_t i = 0; i < s_patches.size(); ++i)
	{
		const Patch& p = s_patches[i];
		const float dx = p.cx - cam.X, dy = p.cy - cam.Y;
		const float d2 = dx * dx + dy * dy;
		if (d2 > (fadeEnd + p.radius) * (fadeEnd + p.radius))
			continue;
		bool inside = true;
		for (int k = 0; k < 6 && inside; ++k)
			inside = planes[k][0] * p.cx + planes[k][1] * p.cy + planes[k][2] * p.cz + planes[k][3] >= -p.radius;
		if (!inside)
			continue;
		tuftsInView += p.count;
		const float nearest = std::max(sqrtf(d2) - patchHalfDiag, 0.0f);
		const float t = ZhrGrass::sat((nearest - c.fade[0]) / thinSpan);
		const float keepAt = (1.0f + (c.fade[2] - 1.0f) * t) * keep + 1e-3f;
		UINT count = p.count;
		if (keepAt < 1.0f)
		{
			const ZhrGrass::Instance* first = s_inst.data() + p.start;
			const ZhrGrass::Instance* end = std::lower_bound(first, first + p.count, keepAt, [](const ZhrGrass::Instance& a, float k) { return a.seed < k; });
			count = (UINT)(end - first);
		}
		if (count == 0)
			continue;
		if (!runs.empty() && runs.back().start + runs.back().count == p.start)
			runs.back().count += count;
		else
		{
			Run r = { p.start, count };
			runs.push_back(r);
		}
		tufts += count;
	}
	if (runs.empty())
		return;

	// wind
	c.wind[0] = 1.0f;
	c.wind[1] = 0.0f;
	c.wind[2] = 0.0f;
	c.wind[3] = (float)fmod(s_clock, 10000.0);
	if (W3DRemasterWind_On())
	{
		const ZhrWind::Sample w = W3DRemasterWind_Sample(cam.X, cam.Y);
		const ZhrWind::Params& wp = W3DRemasterWind_Params();
		c.wind[0] = wp.dirX;
		c.wind[1] = wp.dirY;
		c.wind[2] = std::min(w.strength, 2.0f) * 0.22f * W3DRemasterWind_Weight();
		c.wind[3] = (float)fmod((double)W3DRemasterWind_Time(), 10000.0);
	}
	else
		c.wind[2] = 0.05f;	// a breath of air even without the wind switch
	c.wind2[0] = 85.0f * 6.2831853f / 448.0f;
	c.wind2[1] = 6.2831853f / 448.0f;
	c.wind2[2] = c.wind2[3] = 0.0f;

	// lights: the terrain's (ambient + up to 3 directional lights)
	const Int nl = std::min<Int>(std::max<Int>(TheGlobalData->m_numGlobalLights, 1), 3);
	for (int k = 0; k < 3; ++k)
	{
		for (int j = 0; j < 4; ++j)
			c.lightDir[k][j] = c.lightCol[k][j] = 0.0f;
		c.lightDir[k][2] = 1.0f;
		if (k < nl)
		{
			const Coord3D& lp = TheGlobalData->m_terrainLightPos[k];
			const float l = sqrtf(lp.x * lp.x + lp.y * lp.y + lp.z * lp.z);
			if (l > 1e-4f)
			{
				c.lightDir[k][0] = -lp.x / l;
				c.lightDir[k][1] = -lp.y / l;
				c.lightDir[k][2] = -lp.z / l;
				const RGBColor& d = TheGlobalData->m_terrainDiffuse[k];
				c.lightCol[k][0] = d.red;
				c.lightCol[k][1] = d.green;
				c.lightCol[k][2] = d.blue;
			}
		}
	}
	const RGBColor& a = TheGlobalData->m_terrainAmbient[0];
	c.ambient[0] = a.red;
	c.ambient[1] = a.green;
	c.ambient[2] = a.blue;
	c.ambient[3] = keep;

	const Coord3D look = TheTacticalView != nullptr ? TheTacticalView->getPosition() : Coord3D();
	const int circles = gatherCircles(c.circles, look.x, look.y, fadeEnd);
	c.circleCount[0] = (float)circles;
	c.circleCount[1] = c.circleCount[2] = c.circleCount[3] = 0.0f;
	// the cards (grassart's table): the drawn part of each cell in the atlas, its size and sway
	for (int k = 0; k < ZhrGrassArt::kCardCount; ++k)
	{
		const ZhrGrassArt::Card& cd = ZhrGrassArt::kCards[k];
		const float cw = 1.0f / (float)ZhrGrassArt::kCols, ch = 1.0f / (float)ZhrGrassArt::kRows, px = 1.0f / (float)ZhrGrassArt::kCellPx;
		const float x0 = (float)cd.x0, x1 = (float)std::max<int>(cd.x1, cd.x0 + 1), y1 = (float)std::max<int>(cd.y1, 8);
		c.cardRect[k][0] = (cd.col + x0 * px) * cw;
		c.cardRect[k][1] = (cd.col + x1 * px) * cw;
		c.cardRect[k][2] = (cd.row + 1.0f - y1 * px) * ch;	// top of the drawn part (atlas v grows downwards; y from the cell's bottom)
		c.cardRect[k][3] = (cd.row + 1.0f) * ch - 0.5f / 1024.0f;	// the cell's bottom row
		c.cardSize[k][0] = cd.width;	// the whole cell's width (the quad spans x0..x1 of it)
		c.cardSize[k][1] = cd.height * y1 * px;
		c.cardSize[k][2] = cd.sway;
		c.cardSize[k][3] = x0 * px;
	}

	if (!s_ext->BeginNativeDraw())
		return;
	ID3D11DeviceContext* ctx = s_ext->GetContext();
	ID3D11RenderTargetView* rtv = nullptr;
	ID3D11DepthStencilView* dsv = nullptr;
	if (ctx != nullptr)
		ctx->OMGetRenderTargets(1, &rtv, &dsv);
	UINT samples = 1;
	if (rtv != nullptr && dsv != nullptr)
	{
		ID3D11Resource* res = nullptr;
		rtv->GetResource(&res);
		ID3D11Texture2D* tex = nullptr;
		if (res != nullptr)
		{
			res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex);
			res->Release();
		}
		if (tex != nullptr)
		{
			D3D11_TEXTURE2D_DESC td;
			tex->GetDesc(&td);
			samples = td.SampleDesc.Count;
			tex->Release();
		}
		c.misc[0] = updateShroud(ctx, c.shroud) ? 1.0f : 0.0f;
		c.misc[1] = samples > 1 ? 1.0f : 0.0f;
		c.misc[2] = zoomFade;
		c.misc[3] = 1.95f;	// the cards' sizes x 1.95 wide, x 2.44 high (shader): grass ~5-11 units, shrubs up to ~13 (infantry ~10: pressed flat round infantry, low round vehicles)
		const UINT stride = sizeof(ZhrGrass::Instance), offset = 0;
		ctx->IASetInputLayout(s_layout);
		ctx->IASetVertexBuffers(0, 1, &s_instances, &stride, &offset);
		ctx->IASetIndexBuffer(s_indices, DXGI_FORMAT_R16_UINT, 0);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(s_vs, nullptr, 0);
		ctx->GSSetShader(nullptr, nullptr, 0);
		ctx->PSSetShader(s_ps, nullptr, 0);
		ctx->VSSetConstantBuffers(0, 1, &s_constants);
		ctx->PSSetConstantBuffers(0, 1, &s_constants);
		const bool burnOn = updateBurn(ctx, c.burnMap);
		if (!burnOn)
			c.burnMap[0] = c.burnMap[1] = c.burnMap[2] = c.burnMap[3] = 0.0f;
		ctx->UpdateSubresource(s_constants, 0, nullptr, &c, 0, 0);
		ID3D11ShaderResourceView* vsViews[4] = { nullptr, c.misc[0] > 0.5f ? s_shroudSRV : nullptr, nullptr, burnOn ? s_burnSRV : nullptr };
		ctx->VSSetShaderResources(0, 4, vsViews);
		ID3D11SamplerState* samplers[2] = { s_sampler, s_pointClamp };
		ctx->VSSetSamplers(0, 2, samplers);
		ID3D11ShaderResourceView* psViews[3] = { s_atlasSRV, nullptr, s_atlasNSRV };
		ctx->PSSetShaderResources(0, 3, psViews);
		ctx->PSSetSamplers(0, 2, samplers);
		ctx->RSSetState(s_raster);
		ctx->OMSetBlendState(samples > 1 ? s_blendA2C : s_blend, nullptr, 0xFFFFFFFF);
		ctx->OMSetDepthStencilState(s_depth, 0);
		// targets and viewport stay as the renderer bound them for the terrain (TAA jitter, render scale, MSAA)
		for (size_t i = 0; i < runs.size(); ++i)
			ctx->DrawIndexedInstanced(18, runs[i].count, 0, 0, runs[i].start);
		++s_framesDrawn;
		s_tuftsDrawnSum += (double)tufts;
		if (s_framesDrawn == 1 || (s_framesDrawn % (s_log ? 600u : 7200u)) == 0u)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: drawn frame %u: %u tufts (%u in view) in %u draws (mean %.0f), %d unit/structure circles, %u sample(s), drawing at %s, camera height %.0f",
				s_framesDrawn, tufts, tuftsInView, (unsigned)runs.size(), s_tuftsDrawnSum / (double)s_framesDrawn, circles, samples, ZhrGrass::densityName(drawDensity), (double)camHeight);
	}
	else if (s_framesDrawn == 0)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGrass: no target / depth buffer bound at the Opaque pass's begin; not drawn");
	if (rtv != nullptr)
		rtv->Release();
	if (dsv != nullptr)
		dsv->Release();
	s_ext->EndNativeDraw();
#else
	(void)camera;
#endif
}
