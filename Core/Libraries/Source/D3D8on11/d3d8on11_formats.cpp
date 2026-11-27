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

// D3D8on11 native renderer (milestone M3): D3DFORMAT -> DXGI_FORMAT mapping and the CPU converters used
// when a D3D8 format has no bit-identical DXGI format (docs\DX11_DESIGN.md section 5.5).
//
// Bit-identical formats are uploaded as they are: A8R8G8B8 = B8G8R8A8, X8R8G8B8 = B8G8R8X8, A8 = A8,
// R5G6B5 = B5G6R5, A1R5G5B5 = B5G5R5A1, A4R4G4B4 = B4G4R4A4 (the three 16-bit DXGI formats only when the
// GPU can sample them), DXT1 = BC1, DXT2/DXT3 = BC2 and DXT4/DXT5 = BC3 with the same bytes (D3D8 samples
// DXT2/DXT4 without un-premultiplying, which -d3d8on11SelfTest checks against the real D3D8 runtime).
// Everything else is converted on upload. The expansions use bit replication, which is what the hardware
// does for the 16-bit formats.

#include "d3d8on11_native.h"
#include "d3d8on11_trace.h"

#include <stdio.h>
#include <string.h>

namespace d3d8on11
{

static inline unsigned Expand4(unsigned v) { return (v << 4) | v; }
static inline unsigned Expand5(unsigned v) { return (v << 3) | (v >> 2); }
static inline unsigned Expand6(unsigned v) { return (v << 2) | (v >> 4); }
static inline unsigned Expand3(unsigned v) { return (v << 5) | (v << 2) | (v >> 1); }
static inline unsigned Expand2(unsigned v) { return (v << 6) | (v << 4) | (v << 2) | v; }

static inline DWORD ARGB(unsigned a, unsigned r, unsigned g, unsigned b)
{
	return (DWORD)((a << 24) | (r << 16) | (g << 8) | b);
}

GpuFormat ChooseGpuFormat(D3DFORMAT format, const GpuFormatCaps& caps, UINT width, UINT height)
{
	GpuFormat g;
	auto set = [&](DXGI_FORMAT dxgi, GpuConv conv, unsigned bpp, unsigned bpb = 0)
	{
		g.dxgi = dxgi;
		g.conv = conv;
		g.bytesPerPixel = bpp;
		g.bytesPerBlock = bpb;
	};
	switch (format)
	{
	case D3DFMT_A8R8G8B8: set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::Copy, 4); break;
	case D3DFMT_X8R8G8B8: set(DXGI_FORMAT_B8G8R8X8_UNORM, GpuConv::Copy, 4); break;
	case D3DFMT_R5G6B5:
		if (caps.b5g6r5) set(DXGI_FORMAT_B5G6R5_UNORM, GpuConv::Copy, 2);
		else set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::ToBGRA8, 4);
		break;
	case D3DFMT_A1R5G5B5:
		if (caps.b5g5r5a1) set(DXGI_FORMAT_B5G5R5A1_UNORM, GpuConv::Copy, 2);
		else set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::ToBGRA8, 4);
		break;
	case D3DFMT_X1R5G5B5:
		if (caps.b5g5r5a1) set(DXGI_FORMAT_B5G5R5A1_UNORM, GpuConv::SetAlpha1555, 2);
		else set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::ToBGRA8, 4);
		break;
	case D3DFMT_A4R4G4B4:
		if (caps.b4g4r4a4) set(DXGI_FORMAT_B4G4R4A4_UNORM, GpuConv::Copy, 2);
		else set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::ToBGRA8, 4);
		break;
	case D3DFMT_X4R4G4B4:
		if (caps.b4g4r4a4) set(DXGI_FORMAT_B4G4R4A4_UNORM, GpuConv::SetAlpha4444, 2);
		else set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::ToBGRA8, 4);
		break;
	case D3DFMT_A8:
		// DXGI A8 samples as (0, 0, 0, a), which -d3d8on11SelfTest compares with the D3D8 runtime.
		if (caps.a8) set(DXGI_FORMAT_A8_UNORM, GpuConv::Copy, 1);
		else set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::ToBGRA8, 4);
		break;
	case D3DFMT_R8G8B8: case D3DFMT_R3G3B2: case D3DFMT_A8R3G3B2: case D3DFMT_L8: case D3DFMT_A8L8: case D3DFMT_A4L4:
		set(DXGI_FORMAT_B8G8R8A8_UNORM, GpuConv::ToBGRA8, 4);
		break;
	case D3DFMT_V8U8: set(DXGI_FORMAT_R8G8_SNORM, GpuConv::Copy, 2); break;
	case D3DFMT_Q8W8V8U8: set(DXGI_FORMAT_R8G8B8A8_SNORM, GpuConv::Copy, 4); break;
	case D3DFMT_V16U16: set(DXGI_FORMAT_R16G16_SNORM, GpuConv::Copy, 4); break;
	case D3DFMT_L6V5U5: case D3DFMT_X8L8V8U8: set(DXGI_FORMAT_R16G16B16A16_SNORM, GpuConv::ToSNORM16, 8); break;
	case D3DFMT_DXT1: case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5:
		// The top level is a whole number of 4x4 blocks: D3D8 refuses anything else (CreateTexture checks it, as
		// -d3d8on11SelfTest showed on the real runtime), and D3D11 requires it.
		if ((width % 4) == 0 && (height % 4) == 0)
		{
			if (format == D3DFMT_DXT1) set(DXGI_FORMAT_BC1_UNORM, GpuConv::Copy, 0, 8);
			else if (format == D3DFMT_DXT2 || format == D3DFMT_DXT3) set(DXGI_FORMAT_BC2_UNORM, GpuConv::Copy, 0, 16);
			else set(DXGI_FORMAT_BC3_UNORM, GpuConv::Copy, 0, 16);
		}
		break;
	default:
	{
		// M9: depth textures (D3DUSAGE_DEPTHSTENCIL) get a typeless D3D11 texture with a depth-stencil view.
		DXGI_FORMAT typeless, dsv, srv;
		if (DepthFormats(format, typeless, dsv, srv))
			set(typeless, GpuConv::Depth, 0);
		break;	// P8, A8P8, W11V11U10 ...: no GPU copy (logged by the caller)
	}
	}
	return g;
}

bool DepthFormats(D3DFORMAT format, DXGI_FORMAT& typeless, DXGI_FORMAT& dsv, DXGI_FORMAT& srv)
{
	switch (format)
	{
	case D3DFMT_D24S8: case D3DFMT_D24X8: case D3DFMT_D24X4S4: case D3DFMT_D15S1:
		// D15S1 and D24X4S4 keep their stencil bits in the 8-bit stencil of D24S8 (logged by the caller where it matters)
		typeless = DXGI_FORMAT_R24G8_TYPELESS;
		dsv = DXGI_FORMAT_D24_UNORM_S8_UINT;
		srv = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		return true;
	case D3DFMT_D16: case D3DFMT_D16_LOCKABLE:
		typeless = DXGI_FORMAT_R16_TYPELESS;
		dsv = DXGI_FORMAT_D16_UNORM;
		srv = DXGI_FORMAT_R16_UNORM;
		return true;
	case D3DFMT_D32:
		// D3D11 has no 32-bit integer depth; a float depth buffer has at least 24 bits of precision over 0..1
		typeless = DXGI_FORMAT_R32_TYPELESS;
		dsv = DXGI_FORMAT_D32_FLOAT;
		srv = DXGI_FORMAT_R32_FLOAT;
		return true;
	default:
		return false;
	}
}

// ---------------------------------------------------------------------------------------------------
// Pixel converters

static DWORD ToBGRA8(D3DFORMAT format, const unsigned char* p)
{
	switch (format)
	{
	case D3DFMT_R5G6B5: { const unsigned v = p[0] | (p[1] << 8); return ARGB(255, Expand5(v >> 11), Expand6((v >> 5) & 63), Expand5(v & 31)); }
	case D3DFMT_A1R5G5B5: { const unsigned v = p[0] | (p[1] << 8); return ARGB((v & 0x8000) ? 255 : 0, Expand5((v >> 10) & 31), Expand5((v >> 5) & 31), Expand5(v & 31)); }
	case D3DFMT_X1R5G5B5: { const unsigned v = p[0] | (p[1] << 8); return ARGB(255, Expand5((v >> 10) & 31), Expand5((v >> 5) & 31), Expand5(v & 31)); }
	case D3DFMT_A4R4G4B4: { const unsigned v = p[0] | (p[1] << 8); return ARGB(Expand4(v >> 12), Expand4((v >> 8) & 15), Expand4((v >> 4) & 15), Expand4(v & 15)); }
	case D3DFMT_X4R4G4B4: { const unsigned v = p[0] | (p[1] << 8); return ARGB(255, Expand4((v >> 8) & 15), Expand4((v >> 4) & 15), Expand4(v & 15)); }
	case D3DFMT_R8G8B8: return ARGB(255, p[2], p[1], p[0]);
	case D3DFMT_R3G3B2: return ARGB(255, Expand3(p[0] >> 5), Expand3((p[0] >> 2) & 7), Expand2(p[0] & 3));
	case D3DFMT_A8R3G3B2: return ARGB(p[1], Expand3(p[0] >> 5), Expand3((p[0] >> 2) & 7), Expand2(p[0] & 3));
	case D3DFMT_A8: return ARGB(p[0], 0, 0, 0);
	case D3DFMT_L8: return ARGB(255, p[0], p[0], p[0]);
	case D3DFMT_A8L8: return ARGB(p[1], p[0], p[0], p[0]);
	case D3DFMT_A4L4: { const unsigned l = Expand4(p[0] & 15); return ARGB(Expand4(p[0] >> 4), l, l, l); }
	default: return 0;
	}
}

static inline short Snorm8To16(signed char v)
{
	const int s = v < -127 ? -127 : v;
	return (short)((s * 32767 + (s < 0 ? -63 : 63)) / 127);
}

static inline short Unorm8To16(unsigned v)
{
	return (short)((v * 32767 + 127) / 255);
}

static void ToSNORM16(D3DFORMAT format, const unsigned char* p, short out[4])
{
	if (format == D3DFMT_X8L8V8U8)
	{
		out[0] = Snorm8To16((signed char)p[0]);
		out[1] = Snorm8To16((signed char)p[1]);
		out[2] = Unorm8To16(p[2]);
		out[3] = 32767;
	}
	else	// L6V5U5: U in bits 0-4 (signed), V in bits 5-9 (signed), L in bits 10-15 (unsigned)
	{
		const unsigned v = p[0] | (p[1] << 8);
		int u5 = v & 31; if (u5 & 16) u5 -= 32;
		int v5 = (v >> 5) & 31; if (v5 & 16) v5 -= 32;
		const unsigned l6 = (v >> 10) & 63;
		out[0] = (short)((u5 < -15 ? -15 : u5) * 32767 / 15);
		out[1] = (short)((v5 < -15 ? -15 : v5) * 32767 / 15);
		out[2] = (short)(l6 * 32767 / 63);
		out[3] = 32767;
	}
}

bool ConvertRect(D3DFORMAT format, const GpuFormat& gpu, const unsigned char* srcLevel, unsigned srcPitch, UINT levelWidth, UINT levelHeight,
	const RECT& rect, std::vector<unsigned char>& out, unsigned& outPitch)
{
	FormatInfo info;
	if (!GetFormatInfo(format, info))
		return false;
	const UINT w = (UINT)(rect.right - rect.left);
	const UINT h = (UINT)(rect.bottom - rect.top);

	switch (gpu.conv)
	{
	case GpuConv::SetAlpha1555:
	case GpuConv::SetAlpha4444:
	{
		const unsigned short mask = gpu.conv == GpuConv::SetAlpha1555 ? 0x8000 : 0xF000;
		outPitch = w * 2;
		out.resize((size_t)outPitch * h);
		for (UINT y = 0; y < h; ++y)
		{
			const unsigned char* s = srcLevel + (size_t)(rect.top + y) * srcPitch + rect.left * 2;
			unsigned short* d = reinterpret_cast<unsigned short*>(out.data() + (size_t)y * outPitch);
			for (UINT x = 0; x < w; ++x)
				d[x] = (unsigned short)((s[2 * x] | (s[2 * x + 1] << 8)) | mask);
		}
		return true;
	}
	case GpuConv::ToBGRA8:
	{
		outPitch = w * 4;
		out.resize((size_t)outPitch * h);
		for (UINT y = 0; y < h; ++y)
		{
			const unsigned char* s = srcLevel + (size_t)(rect.top + y) * srcPitch + rect.left * info.bytesPerPixel;
			DWORD* d = reinterpret_cast<DWORD*>(out.data() + (size_t)y * outPitch);
			for (UINT x = 0; x < w; ++x)
				d[x] = ToBGRA8(format, s + x * info.bytesPerPixel);
		}
		return true;
	}
	case GpuConv::ToSNORM16:
	{
		outPitch = w * 8;
		out.resize((size_t)outPitch * h);
		for (UINT y = 0; y < h; ++y)
		{
			const unsigned char* s = srcLevel + (size_t)(rect.top + y) * srcPitch + rect.left * info.bytesPerPixel;
			short* d = reinterpret_cast<short*>(out.data() + (size_t)y * outPitch);
			for (UINT x = 0; x < w; ++x)
				ToSNORM16(format, s + x * info.bytesPerPixel, d + 4 * x);
		}
		return true;
	}
	default:
		return false;
	}
}

const char* FormatName(D3DFORMAT format)
{
	switch (format)
	{
	case D3DFMT_A8R8G8B8: return "A8R8G8B8";
	case D3DFMT_X8R8G8B8: return "X8R8G8B8";
	case D3DFMT_R8G8B8: return "R8G8B8";
	case D3DFMT_R5G6B5: return "R5G6B5";
	case D3DFMT_X1R5G5B5: return "X1R5G5B5";
	case D3DFMT_A1R5G5B5: return "A1R5G5B5";
	case D3DFMT_A4R4G4B4: return "A4R4G4B4";
	case D3DFMT_X4R4G4B4: return "X4R4G4B4";
	case D3DFMT_R3G3B2: return "R3G3B2";
	case D3DFMT_A8R3G3B2: return "A8R3G3B2";
	case D3DFMT_A8: return "A8";
	case D3DFMT_L8: return "L8";
	case D3DFMT_A8L8: return "A8L8";
	case D3DFMT_A4L4: return "A4L4";
	case D3DFMT_P8: return "P8";
	case D3DFMT_A8P8: return "A8P8";
	case D3DFMT_V8U8: return "V8U8";
	case D3DFMT_L6V5U5: return "L6V5U5";
	case D3DFMT_X8L8V8U8: return "X8L8V8U8";
	case D3DFMT_Q8W8V8U8: return "Q8W8V8U8";
	case D3DFMT_V16U16: return "V16U16";
	case D3DFMT_W11V11U10: return "W11V11U10";
	case D3DFMT_DXT1: return "DXT1";
	case D3DFMT_DXT2: return "DXT2";
	case D3DFMT_DXT3: return "DXT3";
	case D3DFMT_DXT4: return "DXT4";
	case D3DFMT_DXT5: return "DXT5";
	case D3DFMT_D16_LOCKABLE: return "D16_LOCKABLE";
	case D3DFMT_D32: return "D32";
	case D3DFMT_D15S1: return "D15S1";
	case D3DFMT_D24S8: return "D24S8";
	case D3DFMT_D16: return "D16";
	case D3DFMT_D24X8: return "D24X8";
	case D3DFMT_D24X4S4: return "D24X4S4";
	case D3DFMT_INDEX16: return "INDEX16";
	case D3DFMT_INDEX32: return "INDEX32";
	default: return "unknown";
	}
}

// Phase 6 prerequisite 1: the slots of TexCpuMemory (d3d8on11_native.h)
static const D3DFORMAT s_texCpuFormats[TEXCPU_FORMATS - 1] = { D3DFMT_DXT1, D3DFMT_DXT2, D3DFMT_DXT3, D3DFMT_DXT4, D3DFMT_DXT5,
	D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8, D3DFMT_R8G8B8, D3DFMT_R5G6B5, D3DFMT_A1R5G5B5, D3DFMT_X1R5G5B5, D3DFMT_A4R4G4B4,
	D3DFMT_X4R4G4B4, D3DFMT_A8, D3DFMT_L8, D3DFMT_A8L8, D3DFMT_P8 };

unsigned TexCpuFormatSlot(D3DFORMAT format)
{
	for (unsigned i = 0; i < TEXCPU_FORMATS - 1; ++i)
		if (s_texCpuFormats[i] == format)
			return i;
	return TEXCPU_FORMATS - 1;
}

const char* TexCpuFormatSlotName(unsigned slot)
{
	return slot < TEXCPU_FORMATS - 1 ? FormatName(s_texCpuFormats[slot]) : "other";
}

unsigned TexCpuSizeSlot(UINT width, UINT height)
{
	const UINT side = width > height ? width : height;
	unsigned slot = 0;
	for (UINT limit = 32; slot < TEXCPU_SIZES - 1 && side > limit; limit *= 2)
		++slot;
	return slot;
}

const char* TexCpuSizeSlotName(unsigned slot)
{
	static const char* const names[TEXCPU_SIZES] = { "<=32", "64", "128", "256", "512", "1024", ">=2048" };
	return slot < TEXCPU_SIZES ? names[slot] : "?";
}

} // namespace d3d8on11
