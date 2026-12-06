// 0 Hour Remastered (Phase 5, x64): the D3DX8 texture functions the game uses.
//
//   D3DXCreateTexture            dx8wrapper.cpp (all run-time textures)
//   D3DXCreateTextureFromFileExA dx8wrapper.cpp (textures loaded straight from a DDS or TGA file)
//   D3DXLoadSurfaceFromSurface   dx8wrapper.cpp, missingtexture.cpp, surfaceclass.cpp (copy, convert, scale)
//   D3DXFilterTexture            TerrainTex.cpp, W3DTreeBuffer.cpp, dx8wrapper.cpp (mipmap generation)
//
// Everything goes through the IDirect3D8 interfaces, exactly like the 32-bit d3dx8.lib, so it works on the
// D3D8on11 renderer (the only renderer on x64). Pixels are decoded to floats, resampled, and encoded.
// Picture parity with the 32-bit D3DX (rounding of the box filter, the triangle filter's weights) is
// checked at tolerance 0 in Phase 5 chunk 5; this file is the chunk 1 version that makes x64 link and
// produce correct textures. Only built for x64 (cmake/x64-deps.cmake).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3dx8.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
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

HRESULT WINAPI D3DXLoadSurfaceFromSurface(LPDIRECT3DSURFACE8 pDestSurface, CONST PALETTEENTRY* pDestPalette, CONST RECT* pDestRect,
	LPDIRECT3DSURFACE8 pSrcSurface, CONST PALETTEENTRY* pSrcPalette, CONST RECT* pSrcRect, DWORD Filter, D3DCOLOR ColorKey)
{
	if (!pDestSurface || !pSrcSurface)
		return D3DERR_INVALIDCALL;

	// The same format, size and rectangles with no filter needed: a straight copy keeps compressed data intact.
	D3DSURFACE_DESC sd, dd;
	if (SUCCEEDED(pSrcSurface->GetDesc(&sd)) && SUCCEEDED(pDestSurface->GetDesc(&dd)) && sd.Format == dd.Format && ColorKey == 0
		&& sd.Width == dd.Width && sd.Height == dd.Height && !pSrcRect && !pDestRect && IsSupportedFormat(sd.Format)
		&& sd.Format != D3DFMT_P8 && sd.Format != D3DFMT_A8P8)
	{
		D3DLOCKED_RECT sl, dl;
		if (SUCCEEDED(pSrcSurface->LockRect(&sl, nullptr, D3DLOCK_READONLY)))
		{
			HRESULT hr = pDestSurface->LockRect(&dl, nullptr, 0);
			if (SUCCEEDED(hr))
			{
				const UINT rows = IsDxt(sd.Format) ? (sd.Height + 3) / 4 : sd.Height;
				const UINT rowBytes = IsDxt(sd.Format) ? ((sd.Width + 3) / 4) * DxtBlockBytes(sd.Format) : sd.Width * BytesPerPixel(sd.Format);
				for (UINT y = 0; y < rows; ++y)
					memcpy(static_cast<unsigned char*>(dl.pBits) + (size_t)y * dl.Pitch,
						static_cast<const unsigned char*>(sl.pBits) + (size_t)y * sl.Pitch, rowBytes);
				pDestSurface->UnlockRect();
			}
			pSrcSurface->UnlockRect();
			return hr;
		}
	}

	Image img;
	HRESULT hr = ReadSurface(pSrcSurface, pSrcPalette, pSrcRect, img);
	if (FAILED(hr))
		return hr;
	ApplyColorKey(img, ColorKey);
	return LoadSurfaceFromImage(pDestSurface, pDestPalette, pDestRect, img, Filter);
}

HRESULT WINAPI D3DXFilterTexture(LPDIRECT3DBASETEXTURE8 pBaseTexture, CONST PALETTEENTRY* pPalette, UINT SrcLevel, DWORD Filter)
{
	if (!pBaseTexture)
		return D3DERR_INVALIDCALL;
	if (pBaseTexture->GetType() != D3DRTYPE_TEXTURE)
		return D3DERR_INVALIDCALL; // the game only filters 2D textures
	IDirect3DTexture8* tex = static_cast<IDirect3DTexture8*>(pBaseTexture);
	if (SrcLevel == D3DX_DEFAULT)
		SrcLevel = 0;
	const UINT levels = tex->GetLevelCount();
	if (Filter == D3DX_DEFAULT)
		Filter = D3DX_FILTER_BOX | D3DX_FILTER_DITHER;

	for (UINT level = SrcLevel + 1; level < levels; ++level)
	{
		IDirect3DSurface8* src = nullptr;
		IDirect3DSurface8* dst = nullptr;
		HRESULT hr = tex->GetSurfaceLevel(level - 1, &src);
		if (SUCCEEDED(hr))
			hr = tex->GetSurfaceLevel(level, &dst);
		if (SUCCEEDED(hr))
		{
			Image img;
			hr = ReadSurface(src, pPalette, nullptr, img);
			if (SUCCEEDED(hr))
				hr = LoadSurfaceFromImage(dst, pPalette, nullptr, img, Filter);
		}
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
