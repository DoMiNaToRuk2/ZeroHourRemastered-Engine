// 0 Hour Remastered (Phase 5, x64): the D3DX8 texture functions the game uses.
//
//   D3DXCreateTexture            dx8wrapper.cpp (all run-time textures)
//   D3DXCreateTextureFromFileExA dx8wrapper.cpp (textures loaded straight from a DDS or TGA file)
//   D3DXLoadSurfaceFromSurface   dx8wrapper.cpp, missingtexture.cpp, surfaceclass.cpp (copy, convert, scale)
//   D3DXFilterTexture            TerrainTex.cpp, W3DTreeBuffer.cpp, dx8wrapper.cpp (mipmap generation)
//
// Everything goes through the IDirect3D8 interfaces, exactly like the 32-bit d3dx8.lib, so it works on the
// D3D8on11 renderer (the only renderer on x64). Every load and filter the game does goes through the exact
// blitter (namespace blt below), which gives the same bytes as the 32-bit d3dx8.lib; the rest keeps a simpler,
// approximate path. Only built for x64 (cmake/x64-deps.cmake).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3dx8.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace
{

struct Pixel
{
	float r, g, b, a;
};

bool IsDxt(D3DFORMAT f)
{
	return f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5;
}

UINT BytesPerPixel(D3DFORMAT f)
{
	switch (f)
	{
	case D3DFMT_A8R8G8B8:
	case D3DFMT_X8R8G8B8:
	case D3DFMT_X8L8V8U8:
	case D3DFMT_Q8W8V8U8:
		return 4;
	case D3DFMT_R8G8B8:
		return 3;
	case D3DFMT_R5G6B5:
	case D3DFMT_X1R5G5B5:
	case D3DFMT_A1R5G5B5:
	case D3DFMT_A4R4G4B4:
	case D3DFMT_X4R4G4B4:
	case D3DFMT_A8R3G3B2:
	case D3DFMT_A8L8:
	case D3DFMT_V8U8:
	case D3DFMT_A8P8:
		return 2;
	case D3DFMT_R3G3B2:
	case D3DFMT_A8:
	case D3DFMT_L8:
	case D3DFMT_A4L4:
	case D3DFMT_P8:
		return 1;
	default:
		return 0;
	}
}

bool IsSupportedFormat(D3DFORMAT f)
{
	return IsDxt(f) || BytesPerPixel(f) != 0;
}

inline float Unorm(UINT v, UINT bits)
{
	return (float)v / (float)((1u << bits) - 1u);
}

inline UINT ToUnorm(float v, UINT bits)
{
	const float maxv = (float)((1u << bits) - 1u);
	v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
	return (UINT)(v * maxv + 0.5f);
}

inline float Snorm8(unsigned char v)
{
	const float f = (float)(signed char)v / 127.0f;
	return f < -1.0f ? -1.0f : f;
}

inline unsigned char ToSnorm8(float v)
{
	v = v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v);
	const int i = (int)floorf(v * 127.0f + 0.5f);
	return (unsigned char)(signed char)i;
}

// One decoded image (straight alpha, 0-1; signed formats keep -1..1 in r/g/b).
struct Image
{
	UINT w = 0, h = 0;
	std::vector<Pixel> px;
	Pixel& At(UINT x, UINT y) { return px[(size_t)y * w + x]; }
	const Pixel& At(UINT x, UINT y) const { return px[(size_t)y * w + x]; }
};

Pixel DecodePixel(D3DFORMAT f, const unsigned char* p, const PALETTEENTRY* pal)
{
	Pixel o = { 0.0f, 0.0f, 0.0f, 1.0f };
	switch (f)
	{
	case D3DFMT_A8R8G8B8:
	case D3DFMT_X8R8G8B8:
	{
		const DWORD v = *(const DWORD*)p;
		o.r = Unorm((v >> 16) & 0xFF, 8);
		o.g = Unorm((v >> 8) & 0xFF, 8);
		o.b = Unorm(v & 0xFF, 8);
		o.a = f == D3DFMT_A8R8G8B8 ? Unorm(v >> 24, 8) : 1.0f;
		break;
	}
	case D3DFMT_R8G8B8:
		o.b = Unorm(p[0], 8);
		o.g = Unorm(p[1], 8);
		o.r = Unorm(p[2], 8);
		break;
	case D3DFMT_R5G6B5:
	{
		const WORD v = *(const WORD*)p;
		o.r = Unorm((v >> 11) & 31, 5);
		o.g = Unorm((v >> 5) & 63, 6);
		o.b = Unorm(v & 31, 5);
		break;
	}
	case D3DFMT_X1R5G5B5:
	case D3DFMT_A1R5G5B5:
	{
		const WORD v = *(const WORD*)p;
		o.r = Unorm((v >> 10) & 31, 5);
		o.g = Unorm((v >> 5) & 31, 5);
		o.b = Unorm(v & 31, 5);
		o.a = f == D3DFMT_A1R5G5B5 ? (float)(v >> 15) : 1.0f;
		break;
	}
	case D3DFMT_A4R4G4B4:
	case D3DFMT_X4R4G4B4:
	{
		const WORD v = *(const WORD*)p;
		o.r = Unorm((v >> 8) & 15, 4);
		o.g = Unorm((v >> 4) & 15, 4);
		o.b = Unorm(v & 15, 4);
		o.a = f == D3DFMT_A4R4G4B4 ? Unorm(v >> 12, 4) : 1.0f;
		break;
	}
	case D3DFMT_R3G3B2:
	case D3DFMT_A8R3G3B2:
	{
		const WORD v = f == D3DFMT_R3G3B2 ? p[0] : *(const WORD*)p;
		o.r = Unorm((v >> 5) & 7, 3);
		o.g = Unorm((v >> 2) & 7, 3);
		o.b = Unorm(v & 3, 2);
		o.a = f == D3DFMT_A8R3G3B2 ? Unorm(v >> 8, 8) : 1.0f;
		break;
	}
	case D3DFMT_A8:
		o.r = o.g = o.b = 0.0f;
		o.a = Unorm(p[0], 8);
		break;
	case D3DFMT_L8:
		o.r = o.g = o.b = Unorm(p[0], 8);
		break;
	case D3DFMT_A8L8:
		o.r = o.g = o.b = Unorm(p[0], 8);
		o.a = Unorm(p[1], 8);
		break;
	case D3DFMT_A4L4:
		o.r = o.g = o.b = Unorm(p[0] & 15, 4);
		o.a = Unorm(p[0] >> 4, 4);
		break;
	case D3DFMT_P8:
	case D3DFMT_A8P8:
		if (pal)
		{
			const PALETTEENTRY& e = pal[p[0]];
			o.r = Unorm(e.peRed, 8);
			o.g = Unorm(e.peGreen, 8);
			o.b = Unorm(e.peBlue, 8);
			o.a = Unorm(e.peFlags, 8);
		}
		if (f == D3DFMT_A8P8)
			o.a = Unorm(p[1], 8);
		break;
	case D3DFMT_V8U8:
		o.r = Snorm8(p[0]);
		o.g = Snorm8(p[1]);
		o.b = 0.0f;
		break;
	case D3DFMT_X8L8V8U8:
		o.r = Snorm8(p[0]);
		o.g = Snorm8(p[1]);
		o.b = Unorm(p[2], 8);
		break;
	case D3DFMT_Q8W8V8U8:
		o.r = Snorm8(p[0]);
		o.g = Snorm8(p[1]);
		o.b = Snorm8(p[2]);
		o.a = Snorm8(p[3]);
		break;
	default:
		break;
	}
	return o;
}

void EncodePixel(D3DFORMAT f, unsigned char* p, const Pixel& c)
{
	switch (f)
	{
	case D3DFMT_A8R8G8B8:
	case D3DFMT_X8R8G8B8:
	{
		const UINT a = f == D3DFMT_A8R8G8B8 ? ToUnorm(c.a, 8) : 0xFFu;
		*(DWORD*)p = (a << 24) | (ToUnorm(c.r, 8) << 16) | (ToUnorm(c.g, 8) << 8) | ToUnorm(c.b, 8);
		break;
	}
	case D3DFMT_R8G8B8:
		p[0] = (unsigned char)ToUnorm(c.b, 8);
		p[1] = (unsigned char)ToUnorm(c.g, 8);
		p[2] = (unsigned char)ToUnorm(c.r, 8);
		break;
	case D3DFMT_R5G6B5:
		*(WORD*)p = (WORD)((ToUnorm(c.r, 5) << 11) | (ToUnorm(c.g, 6) << 5) | ToUnorm(c.b, 5));
		break;
	case D3DFMT_X1R5G5B5:
	case D3DFMT_A1R5G5B5:
	{
		const UINT a = f == D3DFMT_A1R5G5B5 ? (c.a >= 0.5f ? 1u : 0u) : 1u;
		*(WORD*)p = (WORD)((a << 15) | (ToUnorm(c.r, 5) << 10) | (ToUnorm(c.g, 5) << 5) | ToUnorm(c.b, 5));
		break;
	}
	case D3DFMT_A4R4G4B4:
	case D3DFMT_X4R4G4B4:
	{
		const UINT a = f == D3DFMT_A4R4G4B4 ? ToUnorm(c.a, 4) : 15u;
		*(WORD*)p = (WORD)((a << 12) | (ToUnorm(c.r, 4) << 8) | (ToUnorm(c.g, 4) << 4) | ToUnorm(c.b, 4));
		break;
	}
	case D3DFMT_R3G3B2:
		p[0] = (unsigned char)((ToUnorm(c.r, 3) << 5) | (ToUnorm(c.g, 3) << 2) | ToUnorm(c.b, 2));
		break;
	case D3DFMT_A8R3G3B2:
		*(WORD*)p = (WORD)((ToUnorm(c.a, 8) << 8) | (ToUnorm(c.r, 3) << 5) | (ToUnorm(c.g, 3) << 2) | ToUnorm(c.b, 2));
		break;
	case D3DFMT_A8:
		p[0] = (unsigned char)ToUnorm(c.a, 8);
		break;
	case D3DFMT_L8:
		p[0] = (unsigned char)ToUnorm(0.2125f * c.r + 0.7154f * c.g + 0.0721f * c.b, 8);
		break;
	case D3DFMT_A8L8:
		p[0] = (unsigned char)ToUnorm(0.2125f * c.r + 0.7154f * c.g + 0.0721f * c.b, 8);
		p[1] = (unsigned char)ToUnorm(c.a, 8);
		break;
	case D3DFMT_A4L4:
		p[0] = (unsigned char)((ToUnorm(c.a, 4) << 4) | ToUnorm(0.2125f * c.r + 0.7154f * c.g + 0.0721f * c.b, 4));
		break;
	case D3DFMT_V8U8:
		p[0] = ToSnorm8(c.r);
		p[1] = ToSnorm8(c.g);
		break;
	case D3DFMT_X8L8V8U8:
		p[0] = ToSnorm8(c.r);
		p[1] = ToSnorm8(c.g);
		p[2] = (unsigned char)ToUnorm(c.b, 8);
		p[3] = 0xFF;
		break;
	case D3DFMT_Q8W8V8U8:
		p[0] = ToSnorm8(c.r);
		p[1] = ToSnorm8(c.g);
		p[2] = ToSnorm8(c.b);
		p[3] = ToSnorm8(c.a);
		break;
	default:
		break;
	}
}

// ---- DXT (BC1-BC3) ---------------------------------------------------------------------------------------

UINT DxtBlockBytes(D3DFORMAT f)
{
	return f == D3DFMT_DXT1 ? 8u : 16u;
}

Pixel Rgb565(WORD v)
{
	Pixel p;
	p.r = Unorm((v >> 11) & 31, 5);
	p.g = Unorm((v >> 5) & 63, 6);
	p.b = Unorm(v & 31, 5);
	p.a = 1.0f;
	return p;
}

void DecodeDxtBlock(D3DFORMAT f, const unsigned char* block, Pixel out[16])
{
	const unsigned char* colorBlock = f == D3DFMT_DXT1 ? block : block + 8;
	const WORD c0 = *(const WORD*)colorBlock;
	const WORD c1 = *(const WORD*)(colorBlock + 2);
	const DWORD indices = *(const DWORD*)(colorBlock + 4);
	Pixel pal[4];
	pal[0] = Rgb565(c0);
	pal[1] = Rgb565(c1);
	if (f != D3DFMT_DXT1 || c0 > c1)
	{
		pal[2] = { (2 * pal[0].r + pal[1].r) / 3, (2 * pal[0].g + pal[1].g) / 3, (2 * pal[0].b + pal[1].b) / 3, 1.0f };
		pal[3] = { (pal[0].r + 2 * pal[1].r) / 3, (pal[0].g + 2 * pal[1].g) / 3, (pal[0].b + 2 * pal[1].b) / 3, 1.0f };
	}
	else
	{
		pal[2] = { (pal[0].r + pal[1].r) / 2, (pal[0].g + pal[1].g) / 2, (pal[0].b + pal[1].b) / 2, 1.0f };
		pal[3] = { 0.0f, 0.0f, 0.0f, 0.0f };
	}
	for (int i = 0; i < 16; ++i)
		out[i] = pal[(indices >> (2 * i)) & 3];

	if (f == D3DFMT_DXT2 || f == D3DFMT_DXT3)
	{
		for (int i = 0; i < 16; ++i)
			out[i].a = Unorm((block[i / 2] >> ((i & 1) * 4)) & 15, 4);
	}
	else if (f == D3DFMT_DXT4 || f == D3DFMT_DXT5)
	{
		const float a0 = Unorm(block[0], 8), a1 = Unorm(block[1], 8);
		float apal[8];
		apal[0] = a0;
		apal[1] = a1;
		if (block[0] > block[1])
		{
			for (int i = 1; i < 7; ++i)
				apal[i + 1] = ((7 - i) * a0 + i * a1) / 7.0f;
		}
		else
		{
			for (int i = 1; i < 5; ++i)
				apal[i + 1] = ((5 - i) * a0 + i * a1) / 5.0f;
			apal[6] = 0.0f;
			apal[7] = 1.0f;
		}
		unsigned long long bits = 0;
		for (int i = 0; i < 6; ++i)
			bits |= (unsigned long long)block[2 + i] << (8 * i);
		for (int i = 0; i < 16; ++i)
			out[i].a = apal[(bits >> (3 * i)) & 7];
	}
	// DXT2/DXT4 store premultiplied colour; return straight colour like the others.
	if (f == D3DFMT_DXT2 || f == D3DFMT_DXT4)
	{
		for (int i = 0; i < 16; ++i)
		{
			if (out[i].a > 0.0f)
			{
				out[i].r = std::min(1.0f, out[i].r / out[i].a);
				out[i].g = std::min(1.0f, out[i].g / out[i].a);
				out[i].b = std::min(1.0f, out[i].b / out[i].a);
			}
		}
	}
}

WORD To565(const Pixel& p)
{
	return (WORD)((ToUnorm(p.r, 5) << 11) | (ToUnorm(p.g, 6) << 5) | ToUnorm(p.b, 5));
}

float ColorDistance(const Pixel& a, const Pixel& b)
{
	const float dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
	return dr * dr + dg * dg + db * db;
}

// A plain range-fit encoder: endpoints from the block's per-channel minimum and maximum, nearest palette entry.
void EncodeDxtBlock(D3DFORMAT f, const Pixel in[16], unsigned char* block)
{
	Pixel src[16];
	for (int i = 0; i < 16; ++i)
	{
		src[i] = in[i];
		if (f == D3DFMT_DXT2 || f == D3DFMT_DXT4)
		{
			src[i].r *= src[i].a;
			src[i].g *= src[i].a;
			src[i].b *= src[i].a;
		}
	}

	bool anyTransparent = false;
	Pixel lo = { 1.0f, 1.0f, 1.0f, 1.0f }, hi = { 0.0f, 0.0f, 0.0f, 0.0f };
	for (int i = 0; i < 16; ++i)
	{
		if (f == D3DFMT_DXT1 && src[i].a < 0.5f)
		{
			anyTransparent = true;
			continue;
		}
		lo.r = std::min(lo.r, src[i].r);
		lo.g = std::min(lo.g, src[i].g);
		lo.b = std::min(lo.b, src[i].b);
		hi.r = std::max(hi.r, src[i].r);
		hi.g = std::max(hi.g, src[i].g);
		hi.b = std::max(hi.b, src[i].b);
	}
	if (lo.r > hi.r)
		lo = hi = Pixel{ 0.0f, 0.0f, 0.0f, 1.0f };

	WORD c0 = To565(hi), c1 = To565(lo);
	unsigned char* colorBlock = f == D3DFMT_DXT1 ? block : block + 8;
	const bool threeColor = (f == D3DFMT_DXT1 && anyTransparent);
	if (threeColor ? c0 > c1 : c0 < c1)
		std::swap(c0, c1);
	if (!threeColor && c0 == c1)
	{
		// Four-colour mode needs c0 > c1; a flat block uses index 0 everywhere, so c1 only has to be smaller.
		if (c1 > 0)
			--c1;
		else
			++c0;
	}
	*(WORD*)colorBlock = c0;
	*(WORD*)(colorBlock + 2) = c1;

	Pixel pal[4];
	pal[0] = Rgb565(c0);
	pal[1] = Rgb565(c1);
	if (!threeColor)
	{
		pal[2] = { (2 * pal[0].r + pal[1].r) / 3, (2 * pal[0].g + pal[1].g) / 3, (2 * pal[0].b + pal[1].b) / 3, 1.0f };
		pal[3] = { (pal[0].r + 2 * pal[1].r) / 3, (pal[0].g + 2 * pal[1].g) / 3, (pal[0].b + 2 * pal[1].b) / 3, 1.0f };
	}
	else
	{
		pal[2] = { (pal[0].r + pal[1].r) / 2, (pal[0].g + pal[1].g) / 2, (pal[0].b + pal[1].b) / 2, 1.0f };
		pal[3] = { 0.0f, 0.0f, 0.0f, 0.0f };
	}
	DWORD indices = 0;
	for (int i = 0; i < 16; ++i)
	{
		DWORD best = 0;
		if (threeColor && src[i].a < 0.5f)
			best = 3;
		else
		{
			float bestDist = ColorDistance(src[i], pal[0]);
			const int count = threeColor ? 3 : 4;
			for (int k = 1; k < count; ++k)
			{
				const float d = ColorDistance(src[i], pal[k]);
				if (d < bestDist)
				{
					bestDist = d;
					best = (DWORD)k;
				}
			}
		}
		indices |= best << (2 * i);
	}
	*(DWORD*)(colorBlock + 4) = indices;

	if (f == D3DFMT_DXT2 || f == D3DFMT_DXT3)
	{
		memset(block, 0, 8);
		for (int i = 0; i < 16; ++i)
			block[i / 2] |= (unsigned char)(ToUnorm(in[i].a, 4) << ((i & 1) * 4));
	}
	else if (f == D3DFMT_DXT4 || f == D3DFMT_DXT5)
	{
		float amin = 1.0f, amax = 0.0f;
		for (int i = 0; i < 16; ++i)
		{
			amin = std::min(amin, in[i].a);
			amax = std::max(amax, in[i].a);
		}
		unsigned char a0 = (unsigned char)ToUnorm(amax, 8), a1 = (unsigned char)ToUnorm(amin, 8);
		if (a0 == a1)
		{
			if (a1 > 0)
				--a1;
			else
				++a0;
		}
		block[0] = a0;
		block[1] = a1;
		float apal[8];
		apal[0] = Unorm(a0, 8);
		apal[1] = Unorm(a1, 8);
		for (int i = 1; i < 7; ++i)
			apal[i + 1] = ((7 - i) * apal[0] + i * apal[1]) / 7.0f;
		unsigned long long bits = 0;
		for (int i = 0; i < 16; ++i)
		{
			unsigned long long best = 0;
			float bestDist = fabsf(in[i].a - apal[0]);
			for (int k = 1; k < 8; ++k)
			{
				const float d = fabsf(in[i].a - apal[k]);
				if (d < bestDist)
				{
					bestDist = d;
					best = (unsigned long long)k;
				}
			}
			bits |= best << (3 * i);
		}
		for (int i = 0; i < 6; ++i)
			block[2 + i] = (unsigned char)(bits >> (8 * i));
	}
}

// ---- Reading and writing locked memory ---------------------------------------------------------------------

// Decodes the rectangle rc of a locked image into img.
bool ReadImage(D3DFORMAT f, const unsigned char* bits, INT pitch, const PALETTEENTRY* pal, const RECT& rc, Image& img)
{
	if (!IsSupportedFormat(f))
		return false;
	img.w = (UINT)(rc.right - rc.left);
	img.h = (UINT)(rc.bottom - rc.top);
	img.px.assign((size_t)img.w * img.h, Pixel{ 0.0f, 0.0f, 0.0f, 0.0f });
	if (IsDxt(f))
	{
		const UINT bb = DxtBlockBytes(f);
		for (LONG by = rc.top / 4; by * 4 < rc.bottom; ++by)
		{
			for (LONG bx = rc.left / 4; bx * 4 < rc.right; ++bx)
			{
				Pixel block[16];
				DecodeDxtBlock(f, bits + (size_t)by * pitch + (size_t)bx * bb, block);
				for (int i = 0; i < 16; ++i)
				{
					const LONG x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
					if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom)
						img.At((UINT)(x - rc.left), (UINT)(y - rc.top)) = block[i];
				}
			}
		}
		return true;
	}
	const UINT bpp = BytesPerPixel(f);
	for (UINT y = 0; y < img.h; ++y)
	{
		const unsigned char* row = bits + (size_t)(rc.top + (LONG)y) * pitch + (size_t)rc.left * bpp;
		for (UINT x = 0; x < img.w; ++x)
			img.At(x, y) = DecodePixel(f, row + (size_t)x * bpp, pal);
	}
	return true;
}

// Encodes img into the rectangle rc of a locked image (rc has img's size; for DXT, rc is block aligned).
bool WriteImage(D3DFORMAT f, unsigned char* bits, INT pitch, const RECT& rc, const Image& img)
{
	if (!IsSupportedFormat(f) || f == D3DFMT_P8 || f == D3DFMT_A8P8)
		return false;
	if (IsDxt(f))
	{
		const UINT bb = DxtBlockBytes(f);
		for (LONG by = rc.top / 4; by * 4 < rc.bottom; ++by)
		{
			for (LONG bx = rc.left / 4; bx * 4 < rc.right; ++bx)
			{
				Pixel block[16];
				for (int i = 0; i < 16; ++i)
				{
					// Clamp to the image so partial edge blocks repeat their last row and column.
					LONG x = bx * 4 + (i & 3) - rc.left, y = by * 4 + (i >> 2) - rc.top;
					x = std::max<LONG>(0, std::min<LONG>(x, (LONG)img.w - 1));
					y = std::max<LONG>(0, std::min<LONG>(y, (LONG)img.h - 1));
					block[i] = img.At((UINT)x, (UINT)y);
				}
				EncodeDxtBlock(f, block, bits + (size_t)by * pitch + (size_t)bx * bb);
			}
		}
		return true;
	}
	const UINT bpp = BytesPerPixel(f);
	for (UINT y = 0; y < img.h; ++y)
	{
		unsigned char* row = bits + (size_t)(rc.top + (LONG)y) * pitch + (size_t)rc.left * bpp;
		for (UINT x = 0; x < img.w; ++x)
			EncodePixel(f, row + (size_t)x * bpp, img.At(x, y));
	}
	return true;
}

void ApplyColorKey(Image& img, D3DCOLOR key)
{
	if (key == 0)
		return;
	for (Pixel& p : img.px)
	{
		const D3DCOLOR c = (ToUnorm(p.a, 8) << 24) | (ToUnorm(p.r, 8) << 16) | (ToUnorm(p.g, 8) << 8) | ToUnorm(p.b, 8);
		if (c == key)
			p = Pixel{ 0.0f, 0.0f, 0.0f, 0.0f };
	}
}

// ---- Resampling --------------------------------------------------------------------------------------------

Image Resample(const Image& src, UINT w, UINT h, DWORD filter)
{
	Image dst;
	dst.w = w;
	dst.h = h;
	dst.px.assign((size_t)w * h, Pixel{ 0.0f, 0.0f, 0.0f, 0.0f });
	if (src.w == 0 || src.h == 0 || w == 0 || h == 0)
		return dst;

	const DWORD kind = filter & 0xFFFF;
	if (kind == D3DX_FILTER_NONE)
	{
		// No scaling: the overlapping part is copied, the rest stays transparent black.
		for (UINT y = 0; y < std::min(h, src.h); ++y)
			for (UINT x = 0; x < std::min(w, src.w); ++x)
				dst.At(x, y) = src.At(x, y);
		return dst;
	}
	if (src.w == w && src.h == h)
	{
		dst.px = src.px;
		return dst;
	}

	const float sx = (float)src.w / (float)w, sy = (float)src.h / (float)h;
	if (kind == D3DX_FILTER_POINT)
	{
		for (UINT y = 0; y < h; ++y)
		{
			const UINT yy = std::min(src.h - 1, (UINT)((y + 0.5f) * sy));
			for (UINT x = 0; x < w; ++x)
				dst.At(x, y) = src.At(std::min(src.w - 1, (UINT)((x + 0.5f) * sx)), yy);
		}
		return dst;
	}
	if (kind == D3DX_FILTER_LINEAR)
	{
		for (UINT y = 0; y < h; ++y)
		{
			float fy = (y + 0.5f) * sy - 0.5f;
			fy = std::max(0.0f, std::min(fy, (float)(src.h - 1)));
			const UINT y0 = (UINT)fy, y1 = std::min(src.h - 1, y0 + 1);
			const float ty = fy - (float)y0;
			for (UINT x = 0; x < w; ++x)
			{
				float fx = (x + 0.5f) * sx - 0.5f;
				fx = std::max(0.0f, std::min(fx, (float)(src.w - 1)));
				const UINT x0 = (UINT)fx, x1 = std::min(src.w - 1, x0 + 1);
				const float tx = fx - (float)x0;
				const Pixel &a = src.At(x0, y0), &b = src.At(x1, y0), &c = src.At(x0, y1), &d = src.At(x1, y1);
				Pixel& o = dst.At(x, y);
				o.r = (a.r * (1 - tx) + b.r * tx) * (1 - ty) + (c.r * (1 - tx) + d.r * tx) * ty;
				o.g = (a.g * (1 - tx) + b.g * tx) * (1 - ty) + (c.g * (1 - tx) + d.g * tx) * ty;
				o.b = (a.b * (1 - tx) + b.b * tx) * (1 - ty) + (c.b * (1 - tx) + d.b * tx) * ty;
				o.a = (a.a * (1 - tx) + b.a * tx) * (1 - ty) + (c.a * (1 - tx) + d.a * tx) * ty;
			}
		}
		return dst;
	}

	// BOX and TRIANGLE (and D3DX_DEFAULT): area average over each destination pixel's footprint. For the 2:1
	// reductions that mipmaps use this is the plain 2x2 (or 2x1) box average.
	for (UINT y = 0; y < h; ++y)
	{
		const float y0 = y * sy, y1 = (y + 1) * sy;
		for (UINT x = 0; x < w; ++x)
		{
			const float x0 = x * sx, x1 = (x + 1) * sx;
			Pixel acc = { 0.0f, 0.0f, 0.0f, 0.0f };
			float total = 0.0f;
			for (UINT yy = (UINT)y0; yy < src.h && (float)yy < y1; ++yy)
			{
				const float wy = std::min(y1, (float)(yy + 1)) - std::max(y0, (float)yy);
				if (wy <= 0.0f)
					continue;
				for (UINT xx = (UINT)x0; xx < src.w && (float)xx < x1; ++xx)
				{
					const float wx = std::min(x1, (float)(xx + 1)) - std::max(x0, (float)xx);
					if (wx <= 0.0f)
						continue;
					const float wgt = wx * wy;
					const Pixel& p = src.At(xx, yy);
					acc.r += p.r * wgt;
					acc.g += p.g * wgt;
					acc.b += p.b * wgt;
					acc.a += p.a * wgt;
					total += wgt;
				}
			}
			if (total > 0.0f)
			{
				const float inv = 1.0f / total;
				dst.At(x, y) = Pixel{ acc.r * inv, acc.g * inv, acc.b * inv, acc.a * inv };
			}
		}
	}
	return dst;
}

// ---- Surfaces ----------------------------------------------------------------------------------------------

RECT FullRect(UINT w, UINT h)
{
	RECT rc = { 0, 0, (LONG)w, (LONG)h };
	return rc;
}

bool ValidRect(const RECT& rc, UINT w, UINT h)
{
	return rc.left >= 0 && rc.top >= 0 && rc.right > rc.left && rc.bottom > rc.top && (UINT)rc.right <= w && (UINT)rc.bottom <= h;
}

HRESULT LoadSurfaceFromImage(IDirect3DSurface8* dest, const PALETTEENTRY* destPalette, const RECT* destRect, const Image& srcImage, DWORD filter)
{
	(void)destPalette;
	D3DSURFACE_DESC desc;
	HRESULT hr = dest->GetDesc(&desc);
	if (FAILED(hr))
		return hr;
	const RECT drc = destRect ? *destRect : FullRect(desc.Width, desc.Height);
	if (!ValidRect(drc, desc.Width, desc.Height) || !IsSupportedFormat(desc.Format))
		return D3DERR_INVALIDCALL;

	if (filter == D3DX_DEFAULT)
		filter = D3DX_FILTER_TRIANGLE | D3DX_FILTER_DITHER;
	const Image scaled = Resample(srcImage, (UINT)(drc.right - drc.left), (UINT)(drc.bottom - drc.top), filter);

	// DXT destinations are written in whole blocks, so lock the block-aligned rectangle and fill the rest from
	// the current contents.
	RECT lockRc = drc;
	Image toWrite = scaled;
	if (IsDxt(desc.Format))
	{
		lockRc.left &= ~3;
		lockRc.top &= ~3;
		lockRc.right = std::min<LONG>((LONG)desc.Width, (lockRc.right + 3) & ~3);
		lockRc.bottom = std::min<LONG>((LONG)desc.Height, (lockRc.bottom + 3) & ~3);
	}

	D3DLOCKED_RECT lr;
	hr = dest->LockRect(&lr, IsDxt(desc.Format) ? nullptr : &drc, 0);
	if (FAILED(hr))
		return hr;
	unsigned char* bits = static_cast<unsigned char*>(lr.pBits);
	bool ok;
	if (IsDxt(desc.Format))
	{
		if (lockRc.left != drc.left || lockRc.top != drc.top || lockRc.right != drc.right || lockRc.bottom != drc.bottom)
		{
			Image merged;
			ReadImage(desc.Format, bits, lr.Pitch, nullptr, lockRc, merged);
			for (UINT y = 0; y < scaled.h; ++y)
				for (UINT x = 0; x < scaled.w; ++x)
					merged.At(x + (UINT)(drc.left - lockRc.left), y + (UINT)(drc.top - lockRc.top)) = scaled.At(x, y);
			toWrite = merged;
		}
		ok = WriteImage(desc.Format, bits, lr.Pitch, lockRc, toWrite);
	}
	else
	{
		// The lock was of drc itself, so write at the origin of the locked memory.
		ok = WriteImage(desc.Format, bits, lr.Pitch, FullRect(scaled.w, scaled.h), scaled);
	}
	dest->UnlockRect();
	return ok ? D3D_OK : D3DERR_INVALIDCALL;
}

HRESULT ReadSurface(IDirect3DSurface8* src, const PALETTEENTRY* srcPalette, const RECT* srcRect, Image& img)
{
	D3DSURFACE_DESC desc;
	HRESULT hr = src->GetDesc(&desc);
	if (FAILED(hr))
		return hr;
	const RECT rc = srcRect ? *srcRect : FullRect(desc.Width, desc.Height);
	if (!ValidRect(rc, desc.Width, desc.Height) || !IsSupportedFormat(desc.Format))
		return D3DERR_INVALIDCALL;
	D3DLOCKED_RECT lr;
	hr = src->LockRect(&lr, nullptr, D3DLOCK_READONLY);
	if (FAILED(hr))
		return hr;
	const bool ok = ReadImage(desc.Format, static_cast<const unsigned char*>(lr.pBits), lr.Pitch, srcPalette, rc, img);
	src->UnlockRect();
	return ok ? D3D_OK : D3DERR_INVALIDCALL;
}

// ---- Exact blitter: the same results as d3dx8.lib, bit for bit --------------------------------------------
//
// d3dx8.lib's CD3DXBlt decodes each row to four floats per pixel, filters, and encodes the row again. The rules
// below were measured against the 32-bit d3dx8.lib (docs/X64_PLAN.md, chunk 5) and are written as our own code:
//   - decode: channel value n times a float constant (1/255, 1/31, 1/63, 1/15, 1/7, 1/3; 1/128 for signed);
//     a 1-bit alpha is 0 or 1; missing channels are 1 (alpha) or 0; L8 puts L in r, g and b; X8L8V8U8 puts L in
//     alpha. Signed formats are not clamped (-128 gives -1).
//   - encode: n = (int)(c * max + 0.5) in float arithmetic, truncated toward zero, packed without masking; X
//     bits are written as 0; luminance is ((b * 0.0721 + g * 0.7154) + r * 0.2125). With D3DX_FILTER_DITHER the
//     0.5 is replaced by a 4x4 ordered-dither table.
//   - formats of different kinds (unsigned [0,1], signed [-1,1], signed colour with unsigned alpha) are mapped
//     with x * 2 - 1 and (x + 1) * 0.5 before encoding.
//   - the filters are tried in D3DX's order: same format and size (row copy), same size (decode and encode),
//     FILTER_NONE (copy of the overlap, the rest transparent black), BOX at exactly 2:1 (odd source sizes drop
//     the last row or column). The BOX 2:1 step between two surfaces of the same format, without dithering,
//     works on the packed integers: each field is (a + b + c + d + 2) >> 2 (X8R8G8B8 averages its X byte too,
//     the 16- and 8-bit X fields become 0); otherwise the float average ((p0 + p1) + q0) + q1, times 0.25.
// The 32-bit build runs D3DX with the x87 FPU in 24-bit precision (D3D8 sets it at device creation and the game
// sets it again in setFPMode), which rounds every step to float exactly as the SSE code below does.
// Not covered (the game never uses them): POINT, LINEAR, TRIANGLE, BOX at other ratios, colour keys, DXT
// encoding and palettised destinations; those keep the approximate path further down.

namespace blt
{

struct Col
{
	float r, g, b, a;
};

inline float Bits(unsigned int u)
{
	float f;
	memcpy(&f, &u, 4);
	return f;
}

const float K8 = Bits(0x3b808081u); // 1/255
const float K6 = Bits(0x3c820821u); // 1/63
const float K5 = Bits(0x3d042108u); // 1/31
const float K4 = Bits(0x3d888889u); // 1/15
const float K3 = Bits(0x3e124925u); // 1/7
const float K2 = Bits(0x3eaaaaabu); // 1/3
const float KS = Bits(0x3c000000u); // 1/128
const float LUM_R = Bits(0x3e59999au); // 0.2125
const float LUM_G = Bits(0x3f372474u); // 0.7154
const float LUM_B = Bits(0x3d93a92au); // 0.0721

// D3DX's ordered-dither table, row (y & 3), column (x & 3).
const float DITHER_ON[4][4] = {
	{ 0.96875f, 0.46875f, 0.84375f, 0.34375f },
	{ 0.21875f, 0.71875f, 0.09375f, 0.59375f },
	{ 0.78125f, 0.28125f, 0.90625f, 0.40625f },
	{ 0.03125f, 0.53125f, 0.15625f, 0.65625f },
};

// 1 = unsigned [0,1], 2 = signed [-1,1], 3 = signed colour with unsigned alpha (D3DX's own grouping).
int Kind(D3DFORMAT f)
{
	switch (f)
	{
	case D3DFMT_V8U8:
	case D3DFMT_X8L8V8U8:
		return 2;
	case D3DFMT_Q8W8V8U8:
		return 3;
	default:
		return 1;
	}
}

bool IsPaletted(D3DFORMAT f)
{
	return f == D3DFMT_P8 || f == D3DFMT_A8P8;
}

bool CanDecode(D3DFORMAT f)
{
	return IsDxt(f) || BytesPerPixel(f) != 0;
}

bool CanEncode(D3DFORMAT f)
{
	return !IsDxt(f) && BytesPerPixel(f) != 0 && !IsPaletted(f);
}

// Palette as D3DX holds it: each entry times 1/255, alpha from peFlags; all ones without a palette.
void PaletteTable(const PALETTEENTRY* pal, Col table[256])
{
	for (int i = 0; i < 256; ++i)
	{
		if (pal)
			table[i] = Col{ (float)pal[i].peRed * K8, (float)pal[i].peGreen * K8, (float)pal[i].peBlue * K8, (float)pal[i].peFlags * K8 };
		else
			table[i] = Col{ 1.0f, 1.0f, 1.0f, 1.0f };
	}
}

inline float S8(unsigned char v)
{
	return (float)(signed char)v * KS;
}

void DecodeRow(D3DFORMAT f, const unsigned char* p, UINT n, const Col* palTable, Col* out)
{
	for (UINT x = 0; x < n; ++x)
	{
		Col& o = out[x];
		switch (f)
		{
		case D3DFMT_A8R8G8B8:
			o = Col{ (float)p[2] * K8, (float)p[1] * K8, (float)p[0] * K8, (float)p[3] * K8 };
			p += 4;
			break;
		case D3DFMT_X8R8G8B8:
			o = Col{ (float)p[2] * K8, (float)p[1] * K8, (float)p[0] * K8, 1.0f };
			p += 4;
			break;
		case D3DFMT_R8G8B8:
			o = Col{ (float)p[2] * K8, (float)p[1] * K8, (float)p[0] * K8, 1.0f };
			p += 3;
			break;
		case D3DFMT_R5G6B5:
		{
			const WORD v = (WORD)(p[0] | (p[1] << 8));
			o = Col{ (float)(v >> 11) * K5, (float)((v >> 5) & 63) * K6, (float)(v & 31) * K5, 1.0f };
			p += 2;
			break;
		}
		case D3DFMT_X1R5G5B5:
		case D3DFMT_A1R5G5B5:
		{
			const WORD v = (WORD)(p[0] | (p[1] << 8));
			o = Col{ (float)((v >> 10) & 31) * K5, (float)((v >> 5) & 31) * K5, (float)(v & 31) * K5,
				f == D3DFMT_A1R5G5B5 ? (float)(v >> 15) : 1.0f };
			p += 2;
			break;
		}
		case D3DFMT_A4R4G4B4:
		case D3DFMT_X4R4G4B4:
			o = Col{ (float)(p[1] & 15) * K4, (float)(p[0] >> 4) * K4, (float)(p[0] & 15) * K4,
				f == D3DFMT_A4R4G4B4 ? (float)(p[1] >> 4) * K4 : 1.0f };
			p += 2;
			break;
		case D3DFMT_R3G3B2:
			o = Col{ (float)(p[0] >> 5) * K3, (float)((p[0] >> 2) & 7) * K3, (float)(p[0] & 3) * K2, 1.0f };
			p += 1;
			break;
		case D3DFMT_A8R3G3B2:
			o = Col{ (float)(p[0] >> 5) * K3, (float)((p[0] >> 2) & 7) * K3, (float)(p[0] & 3) * K2, (float)p[1] * K8 };
			p += 2;
			break;
		case D3DFMT_A8:
			o = Col{ 0.0f, 0.0f, 0.0f, (float)p[0] * K8 };
			p += 1;
			break;
		case D3DFMT_L8:
		{
			const float l = (float)p[0] * K8;
			o = Col{ l, l, l, 1.0f };
			p += 1;
			break;
		}
		case D3DFMT_A8L8:
		{
			const float l = (float)p[0] * K8;
			o = Col{ l, l, l, (float)p[1] * K8 };
			p += 2;
			break;
		}
		case D3DFMT_A4L4:
		{
			const float l = (float)(p[0] & 15) * K4;
			o = Col{ l, l, l, (float)(p[0] >> 4) * K4 };
			p += 1;
			break;
		}
		case D3DFMT_P8:
			o = palTable[p[0]];
			p += 1;
			break;
		case D3DFMT_A8P8:
			o = palTable[p[0]];
			o.a = (float)p[1] * K8;
			p += 2;
			break;
		case D3DFMT_V8U8:
			o = Col{ S8(p[0]), S8(p[1]), 0.0f, 1.0f };
			p += 2;
			break;
		case D3DFMT_X8L8V8U8:
			o = Col{ S8(p[0]), S8(p[1]), 0.0f, (float)p[2] * K8 };
			p += 4;
			break;
		case D3DFMT_Q8W8V8U8:
			o = Col{ S8(p[0]), S8(p[1]), S8(p[2]), S8(p[3]) };
			p += 4;
			break;
		default:
			o = Col{ 0.0f, 0.0f, 0.0f, 0.0f };
			break;
		}
	}
}

// D3DX's mapping between the unsigned and signed kinds (no clamping).
void Convert(int dstKind, int srcKind, Col* c, UINT n)
{
	if (dstKind == srcKind)
		return;
	for (UINT i = 0; i < n; ++i)
	{
		// Kind 2 (V8U8, X8L8V8U8) has signed colour and unsigned alpha; kind 3 (Q8W8V8U8) is signed throughout.
		Col& v = c[i];
		const bool signedRgbIn = srcKind != 1, signedRgbOut = dstKind != 1;
		const bool signedAIn = srcKind == 3, signedAOut = dstKind == 3;
		if (signedRgbIn && !signedRgbOut)
		{
			v.r = (v.r + 1.0f) * 0.5f;
			v.g = (v.g + 1.0f) * 0.5f;
			v.b = (v.b + 1.0f) * 0.5f;
		}
		else if (!signedRgbIn && signedRgbOut)
		{
			v.r = v.r * 2.0f - 1.0f;
			v.g = v.g * 2.0f - 1.0f;
			v.b = v.b * 2.0f - 1.0f;
		}
		if (signedAIn && !signedAOut)
			v.a = (v.a + 1.0f) * 0.5f;
		else if (!signedAIn && signedAOut)
			v.a = v.a * 2.0f - 1.0f;
	}
}

// D3DX's encoders switch the x87 rounding mode to chop for their fistp (F2IBegin), so every multiply and add in
// them also rounds toward zero; the game runs the FPU at 24-bit precision, so each step is a float rounded toward
// zero. The product or sum of two floats is exact in double here, and is then cut to a float.
inline float ChopToFloat(double x)
{
	float r = (float)x;
	if (std::fabs((double)r) > std::fabs(x))
		r = std::nextafter(r, 0.0f);
	return r;
}
inline float ChopMul(float a, float b) { return ChopToFloat((double)a * (double)b); }
inline float ChopAdd(float a, float b) { return ChopToFloat((double)a + (double)b); }

// (int)(c * scale + d), every step rounded toward zero, like D3DX's encoders.
inline int Q(float c, float scale, float d)
{
	return (int)ChopAdd(ChopMul(c, scale), d);
}

inline float Lum(const Col& c)
{
	const float b = ChopMul(c.b, LUM_B);
	const float g = ChopMul(c.g, LUM_G);
	const float r = ChopMul(c.r, LUM_R);
	return ChopAdd(ChopAdd(b, g), r);
}

// Encodes n pixels of row y (a kind conversion goes to a copy, as in D3DX).
void EncodeRow(D3DFORMAT f, unsigned char* p, UINT n, const Col* in, UINT y, bool dither, int srcKind)
{
	std::vector<Col> converted;
	if (Kind(f) != srcKind)
	{
		converted.assign(in, in + n);
		Convert(Kind(f), srcKind, converted.data(), n);
		in = converted.data();
	}
	for (UINT x = 0; x < n; ++x)
	{
		const float d = dither ? DITHER_ON[y & 3][x & 3] : 0.5f;
		const Col& c = in[x];
		switch (f)
		{
		case D3DFMT_A8R8G8B8:
		{
			const unsigned int v = ((((unsigned)Q(c.a, 255.0f, d) << 8 | (unsigned)Q(c.r, 255.0f, d)) << 8) | (unsigned)Q(c.g, 255.0f, d)) << 8 | (unsigned)Q(c.b, 255.0f, d);
			memcpy(p, &v, 4);
			p += 4;
			break;
		}
		case D3DFMT_X8R8G8B8:
		{
			const unsigned int v = (((unsigned)Q(c.r, 255.0f, d) << 8) | (unsigned)Q(c.g, 255.0f, d)) << 8 | (unsigned)Q(c.b, 255.0f, d);
			memcpy(p, &v, 4);
			p += 4;
			break;
		}
		case D3DFMT_R8G8B8:
			p[0] = (unsigned char)Q(c.b, 255.0f, d);
			p[1] = (unsigned char)Q(c.g, 255.0f, d);
			p[2] = (unsigned char)Q(c.r, 255.0f, d);
			p += 3;
			break;
		case D3DFMT_R5G6B5:
		{
			const WORD v = (WORD)(((((unsigned)Q(c.r, 31.0f, d) << 6) | (unsigned)Q(c.g, 63.0f, d)) << 5) | (unsigned)Q(c.b, 31.0f, d));
			memcpy(p, &v, 2);
			p += 2;
			break;
		}
		case D3DFMT_X1R5G5B5:
		{
			const WORD v = (WORD)(((((unsigned)Q(c.r, 31.0f, d) << 5) | (unsigned)Q(c.g, 31.0f, d)) << 5) | (unsigned)Q(c.b, 31.0f, d));
			memcpy(p, &v, 2);
			p += 2;
			break;
		}
		case D3DFMT_A1R5G5B5:
		{
			const unsigned a = (unsigned)(int)(d + c.a);
			const WORD v = (WORD)(((((a << 5 | (unsigned)Q(c.r, 31.0f, d)) << 5) | (unsigned)Q(c.g, 31.0f, d)) << 5) | (unsigned)Q(c.b, 31.0f, d));
			memcpy(p, &v, 2);
			p += 2;
			break;
		}
		case D3DFMT_A4R4G4B4:
		{
			const WORD v = (WORD)(((((unsigned)Q(c.a, 15.0f, d) << 4 | (unsigned)Q(c.r, 15.0f, d)) << 4 | (unsigned)Q(c.g, 15.0f, d)) << 4) | (unsigned)Q(c.b, 15.0f, d));
			memcpy(p, &v, 2);
			p += 2;
			break;
		}
		case D3DFMT_X4R4G4B4:
		{
			const WORD v = (WORD)(((((unsigned)Q(c.r, 15.0f, d) << 4) | (unsigned)Q(c.g, 15.0f, d)) << 4) | (unsigned)Q(c.b, 15.0f, d));
			memcpy(p, &v, 2);
			p += 2;
			break;
		}
		case D3DFMT_R3G3B2:
		{
			unsigned char v = (unsigned char)Q(c.r, 7.0f, d);
			v = (unsigned char)(v << 3) | (unsigned char)Q(c.g, 7.0f, d);
			v = (unsigned char)(v << 2) | (unsigned char)Q(c.b, 3.0f, d);
			p[0] = v;
			p += 1;
			break;
		}
		case D3DFMT_A8R3G3B2:
		{
			const WORD v = (WORD)((((((unsigned)Q(c.a, 255.0f, d) << 3) | (unsigned)Q(c.r, 7.0f, d)) << 3 | (unsigned)Q(c.g, 7.0f, d)) << 2) | (unsigned)Q(c.b, 3.0f, d));
			memcpy(p, &v, 2);
			p += 2;
			break;
		}
		case D3DFMT_A8:
			p[0] = (unsigned char)Q(c.a, 255.0f, d);
			p += 1;
			break;
		case D3DFMT_L8:
			p[0] = (unsigned char)Q(Lum(c), 255.0f, d);
			p += 1;
			break;
		case D3DFMT_A8L8:
		{
			const unsigned l = (unsigned)Q(Lum(c), 255.0f, d);
			const unsigned a = (unsigned)Q(c.a, 255.0f, d);
			const WORD v = (WORD)(((a & 0xFF) << 8) | l);
			memcpy(p, &v, 2);
			p += 2;
			break;
		}
		case D3DFMT_A4L4:
		{
			const unsigned char l = (unsigned char)Q(Lum(c), 15.0f, d);
			const unsigned char a = (unsigned char)Q(c.a, 15.0f, d);
			p[0] = (unsigned char)(a << 4) | l;
			p += 1;
			break;
		}
		case D3DFMT_V8U8:
		{
			const unsigned u = (unsigned)Q(c.r, 128.0f, d), v = (unsigned)Q(c.g, 128.0f, d);
			p[0] = (unsigned char)u;
			p[1] = (unsigned char)v;
			p += 2;
			break;
		}
		case D3DFMT_X8L8V8U8:
		{
			const unsigned u = (unsigned)Q(c.r, 128.0f, d), v = (unsigned)Q(c.g, 128.0f, d), l = (unsigned)Q(c.a, 255.0f, d);
			const unsigned int w = ((((l & 0xFF) << 8) | (v & 0xFF)) << 8) | (u & 0xFF);
			memcpy(p, &w, 4);
			p += 4;
			break;
		}
		case D3DFMT_Q8W8V8U8:
		{
			const unsigned u = (unsigned)Q(c.r, 128.0f, d), v = (unsigned)Q(c.g, 128.0f, d), w = (unsigned)Q(c.b, 128.0f, d), q = (unsigned)Q(c.a, 128.0f, d);
			const unsigned int o = ((((((q & 0xFF) << 8) | (w & 0xFF)) << 8) | (v & 0xFF)) << 8) | (u & 0xFF);
			memcpy(p, &o, 4);
			p += 4;
			break;
		}
		default:
			break;
		}
	}
}

// D3DX's DXTn block decoders (D3DXDecodeDXT1 to DXT5): the 16 colours of a block, row by row.
void Decode565(unsigned int c, Col& o)
{
	o.r = (float)(c >> 11) * K5;
	o.g = (float)((c >> 5) & 63) * K6;
	o.b = (float)(c & 31) * K5;
	o.a = 1.0f;
}

inline unsigned int Le16(const unsigned char* p) { return (unsigned int)p[0] | ((unsigned int)p[1] << 8); }
inline unsigned int Le32(const unsigned char* p) { return Le16(p) | (Le16(p + 2) << 16); }

void DecodeDxtColours(const unsigned char* b, Col out[16])
{
	const unsigned int c0 = Le16(b), c1 = Le16(b + 2);
	Col p[4];
	Decode565(c0, p[0]);
	Decode565(c1, p[1]);
	if (c0 <= c1)
	{
		// Three colours and transparent black (also inside DXT2 to DXT5 blocks).
		p[2].r = (p[1].r - p[0].r) * 0.5f + p[0].r;
		p[2].g = (p[1].g - p[0].g) * 0.5f + p[0].g;
		p[2].b = (p[1].b - p[0].b) * 0.5f + p[0].b;
		p[2].a = (p[1].a - p[0].a) * 0.5f + p[0].a;
		p[3] = Col{ 0.0f, 0.0f, 0.0f, 0.0f };
	}
	else
	{
		const float K23 = Bits(0x3f2aaaabu); // 2/3
		const Col d = { p[1].r - p[0].r, p[1].g - p[0].g, p[1].b - p[0].b, p[1].a - p[0].a };
		p[2] = Col{ d.r * K2 + p[0].r, d.g * K2 + p[0].g, d.b * K2 + p[0].b, d.a * K2 + p[0].a };
		p[3] = Col{ d.r * K23 + p[0].r, d.g * K23 + p[0].g, d.b * K23 + p[0].b, d.a * K23 + p[0].a };
	}
	unsigned int idx = Le32(b + 4);
	for (int i = 0; i < 16; ++i, idx >>= 2)
		out[i] = p[idx & 3];
}

// DXT2 and DXT4 store premultiplied colour; D3DX divides it back out.
void DecodePremultiplied(Col out[16])
{
	for (int i = 0; i < 16; ++i)
	{
		Col& c = out[i];
		if (c.a == 0.0f)
		{
			c.r = c.g = c.b = 0.0f;
			continue;
		}
		if (!(c.a < 1.0f))
			continue;
		const float inv = 1.0f / c.a;
		c.r = c.r < c.a ? inv * c.r : 1.0f;
		c.g = c.g < c.a ? inv * c.g : 1.0f;
		c.b = c.b < c.a ? inv * c.b : 1.0f;
	}
}

void DecodeDxtBlock(D3DFORMAT f, const unsigned char* b, Col out[16])
{
	if (f == D3DFMT_DXT1)
	{
		DecodeDxtColours(b, out);
		return;
	}
	DecodeDxtColours(b + 8, out);
	if (f == D3DFMT_DXT2 || f == D3DFMT_DXT3)
	{
		for (int half = 0; half < 2; ++half)
		{
			unsigned int a = Le32(b + 4 * half);
			for (int i = 0; i < 8; ++i, a >>= 4)
				out[8 * half + i].a = (float)(a & 15) * K4;
		}
	}
	else
	{
		float table[8];
		table[0] = (float)b[0] * K8;
		table[1] = (float)b[1] * K8;
		if (b[0] > b[1])
		{
			for (int i = 1; i < 7; ++i)
				table[i + 1] = ((float)(7 - i) * table[0] + (float)i * table[1]) * K3;
		}
		else
		{
			const float K02 = Bits(0x3e4ccccdu); // 1/5
			for (int i = 1; i < 5; ++i)
				table[i + 1] = ((float)(5 - i) * table[0] + (float)i * table[1]) * K02;
			table[6] = 0.0f;
			table[7] = 1.0f;
		}
		for (int half = 0; half < 2; ++half)
		{
			unsigned int a = (unsigned int)b[2 + 3 * half] | ((unsigned int)b[3 + 3 * half] << 8) | ((unsigned int)b[4 + 3 * half] << 16);
			for (int i = 0; i < 8; ++i, a >>= 3)
				out[8 * half + i].a = table[a & 7];
		}
	}
	if (f == D3DFMT_DXT2 || f == D3DFMT_DXT4)
		DecodePremultiplied(out);
}

// One side of a blit: the locked memory at the region's top-left corner, and the region's size. For a DXTn
// surface its is the surface's first block and (x0, y0) the region's corner in pixels.
struct Side
{
	unsigned char* bits;
	D3DFORMAT fmt;
	INT pitch;
	UINT w, h;
	const PALETTEENTRY* pal;
	UINT x0 = 0, y0 = 0;
};

// Row y of the source region, n pixels, as D3DX decodes it.
void SourceRow(const Side& s, UINT y, const Col* palTable, Col* out, UINT n)
{
	if (!IsDxt(s.fmt))
	{
		DecodeRow(s.fmt, s.bits + (size_t)y * s.pitch, n, palTable, out);
		return;
	}
	const UINT py = s.y0 + y;
	const UINT bb = DxtBlockBytes(s.fmt);
	const unsigned char* blockRow = s.bits + (size_t)(py / 4) * s.pitch;
	Col block[16];
	UINT decoded = ~0u;
	for (UINT x = 0; x < n; ++x)
	{
		const UINT px = s.x0 + x;
		if (px / 4 != decoded)
		{
			decoded = px / 4;
			DecodeDxtBlock(s.fmt, blockRow + (size_t)decoded * bb, block);
		}
		out[x] = block[(py & 3) * 4 + (px & 3)];
	}
}

// Bit fields of the same-format integer BOX 2:1 path: {shift, width}; a width of 0 ends the list.
struct Field
{
	unsigned char shift, bits;
};

const Field* BoxFields(D3DFORMAT f)
{
	static const Field F8888[] = { { 0, 8 }, { 8, 8 }, { 16, 8 }, { 24, 8 }, { 0, 0 } };
	static const Field F565[] = { { 0, 5 }, { 5, 6 }, { 11, 5 }, { 0, 0 } };
	static const Field F555[] = { { 0, 5 }, { 5, 5 }, { 10, 5 }, { 0, 0 } };
	static const Field F1555[] = { { 0, 5 }, { 5, 5 }, { 10, 5 }, { 15, 1 }, { 0, 0 } };
	static const Field F4444[] = { { 0, 4 }, { 4, 4 }, { 8, 4 }, { 12, 4 }, { 0, 0 } };
	static const Field F444[] = { { 0, 4 }, { 4, 4 }, { 8, 4 }, { 0, 0 } };
	static const Field F332[] = { { 0, 2 }, { 2, 3 }, { 5, 3 }, { 0, 0 } };
	static const Field F8332[] = { { 0, 2 }, { 2, 3 }, { 5, 3 }, { 8, 8 }, { 0, 0 } };
	static const Field F8[] = { { 0, 8 }, { 0, 0 } };
	static const Field F88[] = { { 0, 8 }, { 8, 8 }, { 0, 0 } };
	static const Field F44[] = { { 0, 4 }, { 4, 4 }, { 0, 0 } };
	switch (f)
	{
	case D3DFMT_A8R8G8B8:
	case D3DFMT_X8R8G8B8: return F8888;
	case D3DFMT_R5G6B5: return F565;
	case D3DFMT_X1R5G5B5: return F555;
	case D3DFMT_A1R5G5B5: return F1555;
	case D3DFMT_A4R4G4B4: return F4444;
	case D3DFMT_X4R4G4B4: return F444;
	case D3DFMT_R3G3B2: return F332;
	case D3DFMT_A8R3G3B2: return F8332;
	case D3DFMT_A8:
	case D3DFMT_L8: return F8;
	case D3DFMT_A8L8: return F88;
	case D3DFMT_A4L4: return F44;
	default: return nullptr;
	}
}

inline unsigned int LoadPixel(const unsigned char* p, UINT bpp)
{
	unsigned int v = 0;
	memcpy(&v, p, bpp);
	return v;
}

// Returns false when D3DX would hand this blit to a filter we do not reproduce (POINT, LINEAR, TRIANGLE, BOX at
// another ratio) or the formats are not covered; `hr` is the result otherwise.
bool Blt(const Side& dst, const Side& src, DWORD filter, HRESULT& hr)
{
	const DWORD kind = filter & 0xFFFF;
	if (kind == 0 || kind > D3DX_FILTER_BOX || (filter & 0xFFF00000))
	{
		hr = D3DERR_INVALIDCALL;
		return true;
	}
	const bool dither = (filter & D3DX_FILTER_DITHER) != 0;

	// BltSame: the same non-compressed format and size, so the rows are copied byte for byte (X bits included).
	if (dst.fmt == src.fmt && !IsDxt(dst.fmt) && dst.w == src.w && dst.h == src.h)
	{
		const bool palOk = !IsPaletted(dst.fmt) || dst.pal == src.pal || (dst.pal && src.pal && memcmp(dst.pal, src.pal, 256 * sizeof(PALETTEENTRY)) == 0);
		if (palOk)
		{
			const size_t rowBytes = (size_t)dst.w * BytesPerPixel(dst.fmt);
			for (UINT y = 0; y < dst.h; ++y)
				memmove(dst.bits + (size_t)y * dst.pitch, src.bits + (size_t)y * src.pitch, rowBytes);
			hr = D3D_OK;
			return true;
		}
	}
	if (!CanDecode(src.fmt) || !CanEncode(dst.fmt))
		return false;

	Col pal[256];
	if (IsPaletted(src.fmt))
		PaletteTable(src.pal, pal);
	const int srcKind = Kind(src.fmt);

	// BltCopy: same size, decode and encode each row.
	if (dst.w == src.w && dst.h == src.h)
	{
		std::vector<Col> row(dst.w);
		for (UINT y = 0; y < dst.h; ++y)
		{
			SourceRow(src, y, pal, row.data(), src.w);
			EncodeRow(dst.fmt, dst.bits + (size_t)y * dst.pitch, dst.w, row.data(), y, dither, srcKind);
		}
		hr = D3D_OK;
		return true;
	}

	// BltNone: the overlapping part, the rest of the destination transparent black.
	if (kind == D3DX_FILTER_NONE)
	{
		const UINT h = std::min(dst.h, src.h);
		std::vector<Col> a(std::max(dst.w, src.w), Col{ 0.0f, 0.0f, 0.0f, 0.0f });
		std::vector<Col> b(dst.w, Col{ 0.0f, 0.0f, 0.0f, 0.0f });
		for (UINT y = 0; y < h; ++y)
		{
			SourceRow(src, y, pal, a.data(), src.w);
			EncodeRow(dst.fmt, dst.bits + (size_t)y * dst.pitch, dst.w, a.data(), y, dither, srcKind);
		}
		for (UINT y = h; y < dst.h; ++y)
			EncodeRow(dst.fmt, dst.bits + (size_t)y * dst.pitch, dst.w, b.data(), y, dither, srcKind);
		hr = D3D_OK;
		return true;
	}
	if (kind != D3DX_FILTER_BOX)
		return false;

	// BltBox2D: only an exact 2:1 step (or 1 to 1 in an axis that is already 1).
	UINT sw = src.w, sh = src.h;
	const bool okW = dst.w == sw / 2 || (dst.w == 1 && sw == 1);
	const bool okH = dst.h == sh / 2 || (dst.h == 1 && sh == 1);
	if (!okW || !okH)
		return false;
	if (sw > 1)
		sw &= ~1u;
	if (sh > 1)
		sh &= ~1u;

	const Field* fields = BoxFields(src.fmt);
	if (!dither && src.fmt == dst.fmt && sw >= 2 && sh >= 2 && fields)
	{
		const UINT bpp = BytesPerPixel(src.fmt);
		for (UINT y = 0; y < sh / 2; ++y)
		{
			const unsigned char* r0 = src.bits + (size_t)(2 * y) * src.pitch;
			const unsigned char* r1 = r0 + src.pitch;
			unsigned char* o = dst.bits + (size_t)y * dst.pitch;
			for (UINT x = 0; x < sw / 2; ++x)
			{
				const unsigned int a = LoadPixel(r0 + (size_t)(2 * x) * bpp, bpp), b = LoadPixel(r0 + (size_t)(2 * x + 1) * bpp, bpp);
				const unsigned int c = LoadPixel(r1 + (size_t)(2 * x) * bpp, bpp), d = LoadPixel(r1 + (size_t)(2 * x + 1) * bpp, bpp);
				unsigned int v = 0;
				for (const Field* fl = fields; fl->bits; ++fl)
				{
					const unsigned int m = (1u << fl->bits) - 1u;
					const unsigned int s = ((a >> fl->shift) & m) + ((b >> fl->shift) & m) + ((c >> fl->shift) & m) + ((d >> fl->shift) & m);
					v |= ((s + 2u) >> 2) << fl->shift;
				}
				memcpy(o + (size_t)x * bpp, &v, bpp);
			}
		}
		hr = D3D_OK;
		return true;
	}

	std::vector<Col> rowA(sw), rowB(sh == 1 ? 0 : sw), out(dst.w);
	for (UINT y = 0; y < dst.h; ++y)
	{
		SourceRow(src, 2 * y, pal, rowA.data(), sw);
		const Col* A = rowA.data();
		const Col* B = A;
		if (sh != 1)
		{
			SourceRow(src, 2 * y + 1, pal, rowB.data(), sw);
			B = rowB.data();
		}
		for (UINT x = 0; x < dst.w; ++x)
		{
			const Col& p0 = A[2 * x];
			const Col& p1 = sw == 1 ? A[0] : A[2 * x + 1];
			const Col& q0 = B[2 * x];
			const Col& q1 = sw == 1 ? B[0] : B[2 * x + 1];
			Col s;
			s.r = ((p1.r + p0.r) + q0.r) + q1.r;
			s.g = ((p1.g + p0.g) + q0.g) + q1.g;
			s.b = ((p1.b + p0.b) + q0.b) + q1.b;
			s.a = ((p1.a + p0.a) + q0.a) + q1.a;
			out[x] = Col{ s.r * 0.25f, s.g * 0.25f, s.b * 0.25f, s.a * 0.25f };
		}
		EncodeRow(dst.fmt, dst.bits + (size_t)y * dst.pitch, dst.w, out.data(), y, dither, srcKind);
	}
	hr = D3D_OK;
	return true;
}

// D3DX's rectangle check when it locks a surface: inside the surface; empty rectangles are allowed.
bool LockRectOk(const RECT& rc, UINT w, UINT h)
{
	return rc.left >= 0 && (UINT)rc.right <= w && rc.left <= rc.right && rc.top >= 0 && (UINT)rc.bottom <= h && rc.top <= rc.bottom;
}

} // namespace blt

// ---- Texture requirements (what D3DXCheckTextureRequirements does) -----------------------------------------

UINT RoundUpPow2(UINT v)
{
	UINT p = 1;
	while (p < v)
		p <<= 1;
	return p;
}

UINT FullMipCount(UINT w, UINT h)
{
	UINT levels = 1;
	UINT m = std::max(w, h);
	while (m > 1)
	{
		m >>= 1;
		++levels;
	}
	return levels;
}

bool FormatHasAlpha(D3DFORMAT f)
{
	switch (f)
	{
	case D3DFMT_A8R8G8B8:
	case D3DFMT_A1R5G5B5:
	case D3DFMT_A4R4G4B4:
	case D3DFMT_A8:
	case D3DFMT_A8R3G3B2:
	case D3DFMT_A8L8:
	case D3DFMT_A4L4:
	case D3DFMT_A8P8:
	case D3DFMT_DXT2:
	case D3DFMT_DXT3:
	case D3DFMT_DXT4:
	case D3DFMT_DXT5:
		return true;
	default:
		return false;
	}
}

bool DeviceSupportsTextureFormat(IDirect3DDevice8* device, DWORD usage, D3DFORMAT f)
{
	IDirect3D8* d3d = nullptr;
	if (FAILED(device->GetDirect3D(&d3d)) || !d3d)
		return true; // cannot ask: let CreateTexture decide
	D3DDEVICE_CREATION_PARAMETERS cp;
	D3DDISPLAYMODE mode;
	bool supported = true;
	if (SUCCEEDED(device->GetCreationParameters(&cp)) && SUCCEEDED(device->GetDisplayMode(&mode)))
		supported = SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, usage, D3DRTYPE_TEXTURE, f));
	d3d->Release();
	return supported;
}

HRESULT CheckTextureRequirements(IDirect3DDevice8* device, UINT* width, UINT* height, UINT* mipLevels, DWORD usage, D3DFORMAT* format)
{
	D3DCAPS8 caps;
	HRESULT hr = device->GetDeviceCaps(&caps);
	if (FAILED(hr))
		return hr;

	UINT w = (width && *width != 0 && *width != D3DX_DEFAULT) ? *width : 0;
	UINT h = (height && *height != 0 && *height != D3DX_DEFAULT) ? *height : 0;
	if (w == 0 && h == 0)
		w = h = 256;
	else if (w == 0)
		w = h;
	else if (h == 0)
		h = w;

	if (caps.TextureCaps & D3DPTEXTURECAPS_POW2)
	{
		w = RoundUpPow2(w);
		h = RoundUpPow2(h);
	}
	if (caps.TextureCaps & D3DPTEXTURECAPS_SQUAREONLY)
		w = h = std::max(w, h);
	if (caps.MaxTextureWidth)
		w = std::min(w, (UINT)caps.MaxTextureWidth);
	if (caps.MaxTextureHeight)
		h = std::min(h, (UINT)caps.MaxTextureHeight);

	D3DFORMAT f = (format && *format != D3DFMT_UNKNOWN) ? *format : D3DFMT_A8R8G8B8;
	if (!DeviceSupportsTextureFormat(device, usage, f))
	{
		static const D3DFORMAT ALPHA_FALLBACK[] = { D3DFMT_A8R8G8B8, D3DFMT_A4R4G4B4, D3DFMT_A1R5G5B5 };
		static const D3DFORMAT OPAQUE_FALLBACK[] = { D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_R5G6B5, D3DFMT_X1R5G5B5 };
		const bool alpha = FormatHasAlpha(f);
		const D3DFORMAT* list = alpha ? ALPHA_FALLBACK : OPAQUE_FALLBACK;
		const size_t count = alpha ? 3 : 4;
		for (size_t i = 0; i < count; ++i)
		{
			if (DeviceSupportsTextureFormat(device, usage, list[i]))
			{
				f = list[i];
				break;
			}
		}
	}
	if (IsDxt(f))
	{
		// Compressed textures are made of 4x4 blocks.
		w = (w + 3) & ~3u;
		h = (h + 3) & ~3u;
	}

	UINT levels = (mipLevels && *mipLevels != 0 && *mipLevels != D3DX_DEFAULT) ? *mipLevels : 0;
	const UINT maxLevels = FullMipCount(w, h);
	if (!(caps.TextureCaps & D3DPTEXTURECAPS_MIPMAP))
		levels = 1;
	else if (levels == 0 || levels > maxLevels)
		levels = maxLevels;

	if (width)
		*width = w;
	if (height)
		*height = h;
	if (mipLevels)
		*mipLevels = levels;
	if (format)
		*format = f;
	return D3D_OK;
}

// ---- Image files (DDS and TGA, the formats the game ships) -------------------------------------------------

struct FileImage
{
	D3DFORMAT format = D3DFMT_UNKNOWN; // format of the data below
	UINT width = 0, height = 0;
	UINT mipLevels = 1;
	std::vector<unsigned char> data; // level 0 only, tightly packed rows (or blocks)
	INT pitch = 0;
	D3DXIMAGE_FILEFORMAT fileFormat = D3DXIFF_DDS;
};

bool ReadWholeFile(const char* path, std::vector<unsigned char>& out)
{
	FILE* f = nullptr;
	if (fopen_s(&f, path, "rb") != 0 || !f)
		return false;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size <= 0)
	{
		fclose(f);
		return false;
	}
	out.resize((size_t)size);
	const size_t got = fread(out.data(), 1, out.size(), f);
	fclose(f);
	return got == out.size();
}

bool ParseDds(const std::vector<unsigned char>& file, FileImage& img)
{
	if (file.size() < 128 || memcmp(file.data(), "DDS ", 4) != 0)
		return false;
	const DWORD* h = reinterpret_cast<const DWORD*>(file.data() + 4);
	// DDS_HEADER: size, flags, height, width, pitch, depth, mipcount, reserved[11], pixelformat (32 bytes), caps...
	img.height = h[2];
	img.width = h[3];
	img.mipLevels = std::max<DWORD>(1, h[6]);
	const DWORD* pf = h + 18;
	const DWORD pfFlags = pf[1], fourCC = pf[2], bitCount = pf[3];
	const DWORD rMask = pf[4], gMask = pf[5], bMask = pf[6], aMask = pf[7];
	if (pfFlags & 0x4) // DDPF_FOURCC
		img.format = (D3DFORMAT)fourCC;
	else if (bitCount == 32 && rMask == 0xFF0000 && gMask == 0xFF00 && bMask == 0xFF)
		img.format = (aMask && (pfFlags & 0x1)) ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8;
	else if (bitCount == 24)
		img.format = D3DFMT_R8G8B8;
	else if (bitCount == 16 && rMask == 0xF800)
		img.format = D3DFMT_R5G6B5;
	else if (bitCount == 16 && rMask == 0x7C00)
		img.format = (aMask && (pfFlags & 0x1)) ? D3DFMT_A1R5G5B5 : D3DFMT_X1R5G5B5;
	else if (bitCount == 16 && rMask == 0x0F00)
		img.format = (aMask && (pfFlags & 0x1)) ? D3DFMT_A4R4G4B4 : D3DFMT_X4R4G4B4;
	else if (bitCount == 8 && aMask == 0xFF && !rMask)
		img.format = D3DFMT_A8;
	else if (bitCount == 8)
		img.format = D3DFMT_L8;
	if (!IsSupportedFormat(img.format) || img.width == 0 || img.height == 0)
		return false;

	size_t bytes;
	if (IsDxt(img.format))
	{
		img.pitch = (INT)(((img.width + 3) / 4) * DxtBlockBytes(img.format));
		bytes = (size_t)img.pitch * ((img.height + 3) / 4);
	}
	else
	{
		img.pitch = (INT)(img.width * BytesPerPixel(img.format));
		bytes = (size_t)img.pitch * img.height;
	}
	if (file.size() < 128 + bytes)
		return false;
	img.data.assign(file.begin() + 128, file.begin() + 128 + (ptrdiff_t)bytes);
	img.fileFormat = D3DXIFF_DDS;
	return true;
}

bool ParseTga(const std::vector<unsigned char>& file, FileImage& img)
{
	if (file.size() < 18)
		return false;
	const unsigned char* h = file.data();
	const UINT idLength = h[0], colorMapType = h[1], imageType = h[2];
	const UINT width = h[12] | (h[13] << 8), height = h[14] | (h[15] << 8), bpp = h[16], desc = h[17];
	if (colorMapType != 0 || (imageType != 2 && imageType != 10) || (bpp != 24 && bpp != 32) || !width || !height)
		return false;
	const UINT srcBpp = bpp / 8;
	img.width = width;
	img.height = height;
	img.format = bpp == 32 ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8;
	img.pitch = (INT)(width * 4);
	img.data.assign((size_t)img.pitch * height, 0);
	img.fileFormat = D3DXIFF_TGA;

	size_t pos = 18 + idLength;
	const bool topDown = (desc & 0x20) != 0;
	const size_t total = (size_t)width * height;
	size_t written = 0;
	auto put = [&](const unsigned char* p)
	{
		const size_t x = written % width, row = written / width;
		const size_t y = topDown ? row : (height - 1 - row);
		unsigned char* d = img.data.data() + y * (size_t)img.pitch + x * 4;
		d[0] = p[0];
		d[1] = p[1];
		d[2] = p[2];
		d[3] = srcBpp == 4 ? p[3] : 0xFF;
		++written;
	};
	while (written < total)
	{
		if (imageType == 2)
		{
			if (pos + srcBpp > file.size())
				return false;
			put(&file[pos]);
			pos += srcBpp;
			continue;
		}
		if (pos >= file.size())
			return false;
		const unsigned char header = file[pos++];
		const size_t count = (header & 0x7F) + 1u;
		if (header & 0x80)
		{
			if (pos + srcBpp > file.size())
				return false;
			for (size_t i = 0; i < count && written < total; ++i)
				put(&file[pos]);
			pos += srcBpp;
		}
		else
		{
			for (size_t i = 0; i < count && written < total; ++i)
			{
				if (pos + srcBpp > file.size())
					return false;
				put(&file[pos]);
				pos += srcBpp;
			}
		}
	}
	return true;
}

} // namespace

extern "C" {

HRESULT WINAPI D3DXCreateTexture(LPDIRECT3DDEVICE8 pDevice, UINT Width, UINT Height, UINT MipLevels, DWORD Usage,
	D3DFORMAT Format, D3DPOOL Pool, LPDIRECT3DTEXTURE8* ppTexture)
{
	if (!pDevice || !ppTexture)
		return D3DERR_INVALIDCALL;
	*ppTexture = nullptr;
	HRESULT hr = CheckTextureRequirements(pDevice, &Width, &Height, &MipLevels, Usage, &Format);
	if (FAILED(hr))
		return hr;
	return pDevice->CreateTexture(Width, Height, MipLevels, Usage, Format, Pool, ppTexture);
}

HRESULT WINAPI D3DXCreateCubeTexture(LPDIRECT3DDEVICE8 pDevice, UINT Size, UINT MipLevels, DWORD Usage, D3DFORMAT Format,
	D3DPOOL Pool, LPDIRECT3DCUBETEXTURE8* ppCubeTexture)
{
	if (!pDevice || !ppCubeTexture)
		return D3DERR_INVALIDCALL;
	*ppCubeTexture = nullptr;
	UINT width = Size, height = Size;
	HRESULT hr = CheckTextureRequirements(pDevice, &width, &height, &MipLevels, Usage, &Format);
	if (FAILED(hr))
		return hr;
	return pDevice->CreateCubeTexture(std::max(width, height), MipLevels, Usage, Format, Pool, ppCubeTexture);
}

HRESULT WINAPI D3DXCreateVolumeTexture(LPDIRECT3DDEVICE8 pDevice, UINT Width, UINT Height, UINT Depth, UINT MipLevels, DWORD Usage,
	D3DFORMAT Format, D3DPOOL Pool, LPDIRECT3DVOLUMETEXTURE8* ppVolumeTexture)
{
	if (!pDevice || !ppVolumeTexture)
		return D3DERR_INVALIDCALL;
	*ppVolumeTexture = nullptr;
	if (Depth == 0 || Depth == D3DX_DEFAULT)
		Depth = 1;
	HRESULT hr = CheckTextureRequirements(pDevice, &Width, &Height, &MipLevels, Usage, &Format);
	if (FAILED(hr))
		return hr;
	// The 2D check limits the mip count by width and height; a volume's chain also counts the depth.
	const UINT maxLevels = FullMipCount(std::max(Width, Depth), Height);
	if (MipLevels > maxLevels)
		MipLevels = maxLevels;
	return pDevice->CreateVolumeTexture(Width, Height, Depth, MipLevels, Usage, Format, Pool, ppVolumeTexture);
}

// Counts blits that took the approximate path (read by the offline comparison harness in tools/x64).
int g_d3dx8CompatApproxBlits = 0;

HRESULT WINAPI D3DXLoadSurfaceFromSurface(LPDIRECT3DSURFACE8 pDestSurface, CONST PALETTEENTRY* pDestPalette, CONST RECT* pDestRect,
	LPDIRECT3DSURFACE8 pSrcSurface, CONST PALETTEENTRY* pSrcPalette, CONST RECT* pSrcRect, DWORD Filter, D3DCOLOR ColorKey)
{
	if (!pDestSurface || !pSrcSurface)
		return D3DERR_INVALIDCALL;

	D3DSURFACE_DESC sd, dd;
	HRESULT hr = pSrcSurface->GetDesc(&sd);
	if (SUCCEEDED(hr))
		hr = pDestSurface->GetDesc(&dd);
	if (FAILED(hr))
		return hr;
	const RECT srcRc = pSrcRect ? *pSrcRect : FullRect(sd.Width, sd.Height);
	const RECT dstRc = pDestRect ? *pDestRect : FullRect(dd.Width, dd.Height);

	// Like D3DX: any filter but BOX, no colour key and the same palettes, with rectangles of one size, first try
	// the device's CopyRects (it succeeds when the formats match, and also works for surfaces that cannot be locked).
	const bool samePalettes = pDestPalette == pSrcPalette
		|| (pDestPalette && pSrcPalette && memcmp(pDestPalette, pSrcPalette, 256 * sizeof(PALETTEENTRY)) == 0);
	if ((Filter & 0xFFFF) != D3DX_FILTER_BOX && ColorKey == 0 && samePalettes
		&& srcRc.right - srcRc.left == dstRc.right - dstRc.left && srcRc.bottom - srcRc.top == dstRc.bottom - dstRc.top)
	{
		IDirect3DDevice8* device = nullptr;
		if (SUCCEEDED(pSrcSurface->GetDevice(&device)) && device)
		{
			const POINT pt = { dstRc.left, dstRc.top };
			const HRESULT copied = device->CopyRects(pSrcSurface, &srcRc, 1, pDestSurface, &pt);
			device->Release();
			if (SUCCEEDED(copied))
				return D3D_OK;
		}
	}

	if (!blt::LockRectOk(srcRc, sd.Width, sd.Height) || !blt::LockRectOk(dstRc, dd.Width, dd.Height))
		return D3DERR_INVALIDCALL;
	if (Filter == D3DX_DEFAULT)
		Filter = D3DX_FILTER_TRIANGLE | D3DX_FILTER_DITHER;

	// The exact path (every case the game uses): an uncompressed destination, no colour key.
	if (ColorKey == 0 && !IsDxt(dd.Format) && IsSupportedFormat(sd.Format) && IsSupportedFormat(dd.Format)
		&& pSrcSurface != pDestSurface)
	{
		D3DLOCKED_RECT sl, dl;
		hr = pSrcSurface->LockRect(&sl, nullptr, D3DLOCK_READONLY);
		if (FAILED(hr))
			return hr;
		hr = pDestSurface->LockRect(&dl, nullptr, 0);
		if (FAILED(hr))
		{
			pSrcSurface->UnlockRect();
			return hr;
		}
		blt::Side s, d;
		s.fmt = sd.Format;
		s.pitch = sl.Pitch;
		if (IsDxt(sd.Format))
		{
			s.bits = static_cast<unsigned char*>(sl.pBits);
			s.x0 = (UINT)srcRc.left;
			s.y0 = (UINT)srcRc.top;
		}
		else
			s.bits = static_cast<unsigned char*>(sl.pBits) + (size_t)srcRc.top * sl.Pitch + (size_t)srcRc.left * BytesPerPixel(sd.Format);
		s.w = (UINT)(srcRc.right - srcRc.left);
		s.h = (UINT)(srcRc.bottom - srcRc.top);
		s.pal = pSrcPalette;
		d.fmt = dd.Format;
		d.pitch = dl.Pitch;
		d.bits = static_cast<unsigned char*>(dl.pBits) + (size_t)dstRc.top * dl.Pitch + (size_t)dstRc.left * BytesPerPixel(dd.Format);
		d.w = (UINT)(dstRc.right - dstRc.left);
		d.h = (UINT)(dstRc.bottom - dstRc.top);
		d.pal = pDestPalette;
		const bool handled = blt::Blt(d, s, Filter, hr);
		pDestSurface->UnlockRect();
		pSrcSurface->UnlockRect();
		if (handled)
			return hr;
	}

	// The same DXTn format and size, whole surfaces: D3DX's BltSame copies the blocks.
	if (sd.Format == dd.Format && ColorKey == 0 && IsDxt(sd.Format) && sd.Width == dd.Width && sd.Height == dd.Height && !pSrcRect && !pDestRect)
	{
		// A whole compressed surface of the same size: copy the blocks.
		D3DLOCKED_RECT sl, dl;
		hr = pSrcSurface->LockRect(&sl, nullptr, D3DLOCK_READONLY);
		if (FAILED(hr))
			return hr;
		hr = pDestSurface->LockRect(&dl, nullptr, 0);
		if (SUCCEEDED(hr))
		{
			const UINT rows = (sd.Height + 3) / 4;
			const UINT rowBytes = ((sd.Width + 3) / 4) * DxtBlockBytes(sd.Format);
			for (UINT y = 0; y < rows; ++y)
				memcpy(static_cast<unsigned char*>(dl.pBits) + (size_t)y * dl.Pitch, static_cast<const unsigned char*>(sl.pBits) + (size_t)y * sl.Pitch, rowBytes);
			pDestSurface->UnlockRect();
		}
		pSrcSurface->UnlockRect();
		return hr;
	}

	// Approximate path for what the game never does: DXTn destinations, TRIANGLE/LINEAR/POINT filters, BOX at other
	// ratios than 2:1, colour keys.
	++g_d3dx8CompatApproxBlits;
	Image img;
	hr = ReadSurface(pSrcSurface, pSrcPalette, &srcRc, img);
	if (FAILED(hr))
		return hr;
	ApplyColorKey(img, ColorKey);
	return LoadSurfaceFromImage(pDestSurface, pDestPalette, &dstRc, img, Filter);
}

HRESULT WINAPI D3DXFilterTexture(LPDIRECT3DBASETEXTURE8 pBaseTexture, CONST PALETTEENTRY* pPalette, UINT SrcLevel, DWORD Filter)
{
	if (!pBaseTexture)
		return D3DERR_INVALIDCALL;
	if (pBaseTexture->GetType() != D3DRTYPE_TEXTURE)
		return D3DERR_INVALIDCALL; // the game only filters 2D textures
	IDirect3DTexture8* tex = static_cast<IDirect3DTexture8*>(pBaseTexture);
	if (Filter == D3DX_DEFAULT)
	{
		// D3DX: BOX for power-of-two sizes, TRIANGLE otherwise, both dithered.
		D3DSURFACE_DESC desc;
		const bool pow2 = SUCCEEDED(tex->GetLevelDesc(0, &desc)) && (desc.Width & (desc.Width - 1)) == 0 && (desc.Height & (desc.Height - 1)) == 0;
		Filter = (pow2 ? D3DX_FILTER_BOX : D3DX_FILTER_TRIANGLE) | D3DX_FILTER_DITHER;
	}
	const UINT levels = tex->GetLevelCount();
	if (SrcLevel == D3DX_DEFAULT)
		SrcLevel = 0;
	if (SrcLevel >= levels)
		return D3DERR_INVALIDCALL;

	// Each level from the one before it, as D3DX does.
	for (UINT level = SrcLevel + 1; level < levels; ++level)
	{
		IDirect3DSurface8* src = nullptr;
		IDirect3DSurface8* dst = nullptr;
		HRESULT hr = tex->GetSurfaceLevel(level - 1, &src);
		if (SUCCEEDED(hr))
			hr = tex->GetSurfaceLevel(level, &dst);
		if (SUCCEEDED(hr))
			hr = D3DXLoadSurfaceFromSurface(dst, pPalette, nullptr, src, pPalette, nullptr, Filter, 0);
		if (dst)
			dst->Release();
		if (src)
			src->Release();
		if (FAILED(hr))
			return hr;
	}
	return D3D_OK;
}
HRESULT WINAPI D3DXCreateTextureFromFileExA(LPDIRECT3DDEVICE8 pDevice, LPCSTR pSrcFile, UINT Width, UINT Height, UINT MipLevels,
	DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, DWORD Filter, DWORD MipFilter, D3DCOLOR ColorKey, D3DXIMAGE_INFO* pSrcInfo,
	PALETTEENTRY* pPalette, LPDIRECT3DTEXTURE8* ppTexture)
{
	(void)pPalette;
	if (!pDevice || !pSrcFile || !ppTexture)
		return D3DERR_INVALIDCALL;
	*ppTexture = nullptr;

	std::vector<unsigned char> file;
	if (!ReadWholeFile(pSrcFile, file))
		return D3DXERR_INVALIDDATA;
	FileImage fi;
	if (!ParseDds(file, fi) && !ParseTga(file, fi))
		return D3DXERR_INVALIDDATA;

	if (pSrcInfo)
	{
		pSrcInfo->Width = fi.width;
		pSrcInfo->Height = fi.height;
		pSrcInfo->Depth = 1;
		pSrcInfo->MipLevels = fi.mipLevels;
		pSrcInfo->Format = fi.format;
		pSrcInfo->ResourceType = D3DRTYPE_TEXTURE;
		pSrcInfo->ImageFileFormat = fi.fileFormat;
	}

	if (Width == 0 || Width == D3DX_DEFAULT)
		Width = fi.width;
	if (Height == 0 || Height == D3DX_DEFAULT)
		Height = fi.height;
	if (Format == D3DFMT_UNKNOWN)
		Format = fi.format == D3DFMT_R8G8B8 ? D3DFMT_X8R8G8B8 : fi.format;

	HRESULT hr = D3DXCreateTexture(pDevice, Width, Height, MipLevels, Usage, Format, Pool, ppTexture);
	if (FAILED(hr))
		return hr;

	Image img;
	ReadImage(fi.format, fi.data.data(), fi.pitch, nullptr, FullRect(fi.width, fi.height), img);
	ApplyColorKey(img, ColorKey);

	IDirect3DSurface8* top = nullptr;
	hr = (*ppTexture)->GetSurfaceLevel(0, &top);
	if (SUCCEEDED(hr))
	{
		hr = LoadSurfaceFromImage(top, nullptr, nullptr, img, Filter);
		top->Release();
	}
	if (SUCCEEDED(hr) && (*ppTexture)->GetLevelCount() > 1)
		hr = D3DXFilterTexture(*ppTexture, nullptr, 0, MipFilter);
	if (FAILED(hr))
	{
		(*ppTexture)->Release();
		*ppTexture = nullptr;
	}
	return hr;
}

} // extern "C"
