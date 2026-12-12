// RemasterPreviewUpscale.h
// Zero Hour Remastered (uifix): a sharper larger map preview. The map's own preview picture (usually 128 x 128) is enlarged
// 4x with a bicubic (Catmull-Rom) filter and then sharpened (unsharp mask), once per map, for the larger preview shown on
// hover in map select. Pure functions on BGRA pixels (no game types): offline self-test in scratchpad\uifix.

#pragma once

#include <stdint.h>
#include <vector>

namespace ZhrPreviewUpscale
{
	inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

	/// Catmull-Rom weight for distance t (|t| < 2).
	inline float cubicWeight(float t)
	{
		t = t < 0.0f ? -t : t;
		if (t < 1.0f)
			return 1.5f * t * t * t - 2.5f * t * t + 1.0f;
		if (t < 2.0f)
			return -0.5f * t * t * t + 2.5f * t * t - 4.0f * t + 2.0f;
		return 0.0f;
	}

	/// src: w*h BGRA bytes; returns (w*scale)*(h*scale) BGRA bytes: bicubic enlargement + unsharp mask (amount, 0 = none).
	inline std::vector<uint8_t> upscale(const std::vector<uint8_t>& src, int w, int h, int scale, float amount)
	{
		const int W = w * scale, H = h * scale;
		std::vector<float> tmp((size_t)W * h * 4), big((size_t)W * H * 4);
		// horizontal pass
		for (int y = 0; y < h; ++y)
			for (int X = 0; X < W; ++X)
			{
				const float sx = (X + 0.5f) / scale - 0.5f;
				const int x0 = (int)(sx < 0.0f ? sx - 1.0f : sx);
				float acc[4] = { 0, 0, 0, 0 }, wsum = 0.0f;
				for (int k = -1; k <= 2; ++k)
				{
					const int xi = x0 + k;
					const float wgt = cubicWeight(sx - (float)xi);
					const int xc = xi < 0 ? 0 : (xi >= w ? w - 1 : xi);
					const uint8_t* p = &src[((size_t)y * w + xc) * 4];
					for (int c = 0; c < 4; ++c)
						acc[c] += wgt * p[c];
					wsum += wgt;
				}
				float* o = &tmp[((size_t)y * W + X) * 4];
				for (int c = 0; c < 4; ++c)
					o[c] = acc[c] / wsum;
			}
		// vertical pass
		for (int Y = 0; Y < H; ++Y)
		{
			const float sy = (Y + 0.5f) / scale - 0.5f;
			const int y0 = (int)(sy < 0.0f ? sy - 1.0f : sy);
			for (int X = 0; X < W; ++X)
			{
				float acc[4] = { 0, 0, 0, 0 }, wsum = 0.0f;
				for (int k = -1; k <= 2; ++k)
				{
					const int yi = y0 + k;
					const float wgt = cubicWeight(sy - (float)yi);
					const int yc = yi < 0 ? 0 : (yi >= h ? h - 1 : yi);
					const float* p = &tmp[((size_t)yc * W + X) * 4];
					for (int c = 0; c < 4; ++c)
						acc[c] += wgt * p[c];
					wsum += wgt;
				}
				float* o = &big[((size_t)Y * W + X) * 4];
				for (int c = 0; c < 4; ++c)
					o[c] = acc[c] / wsum;
			}
		}
		// unsharp mask: subtract a [1 4 6 4 1]/16 blur (both ways, taps scale/2 apart = about half a source pixel), colour only
		const int step = scale >= 2 ? scale / 2 : 1;
		std::vector<uint8_t> out((size_t)W * H * 4);
		std::vector<float> bx((size_t)W * H * 3);
		static const float kB[5] = { 1.0f / 16, 4.0f / 16, 6.0f / 16, 4.0f / 16, 1.0f / 16 };
		for (int Y = 0; Y < H; ++Y)
			for (int X = 0; X < W; ++X)
				for (int c = 0; c < 3; ++c)
				{
					float a = 0.0f;
					for (int k = -2; k <= 2; ++k)
					{
						const int xs = X + k * step; const int xc = xs < 0 ? 0 : (xs >= W ? W - 1 : xs);
						a += kB[k + 2] * big[((size_t)Y * W + xc) * 4 + c];
					}
					bx[((size_t)Y * W + X) * 3 + c] = a;
				}
		for (int Y = 0; Y < H; ++Y)
			for (int X = 0; X < W; ++X)
			{
				const float* p = &big[((size_t)Y * W + X) * 4];
				uint8_t* o = &out[((size_t)Y * W + X) * 4];
				for (int c = 0; c < 3; ++c)
				{
					float blur = 0.0f;
					for (int k = -2; k <= 2; ++k)
					{
						const int ys = Y + k * step; const int yc = ys < 0 ? 0 : (ys >= H ? H - 1 : ys);
						blur += kB[k + 2] * bx[((size_t)yc * W + X) * 3 + c];
					}
					const float v = p[c] + amount * (p[c] - blur);
					o[c] = (uint8_t)(clamp01(v / 255.0f) * 255.0f + 0.5f);
				}
				o[3] = (uint8_t)(clamp01(p[3] / 255.0f) * 255.0f + 0.5f);
			}
		return out;
	}

	/// Reads an uncompressed (type 2) or RLE (type 10) 24 / 32-bit TGA into BGRA; keeps the file's row order. False if not one.
	inline bool readTga(const std::vector<uint8_t>& f, std::vector<uint8_t>& px, int& w, int& h, uint8_t& descriptor)
	{
		if (f.size() < 18)
			return false;
		const int idLen = f[0], cmapType = f[1], type = f[2], bpp = f[16];
		w = f[12] | (f[13] << 8);
		h = f[14] | (f[15] << 8);
		descriptor = f[17];
		if (cmapType != 0 || (type != 2 && type != 10) || (bpp != 24 && bpp != 32) || w <= 0 || h <= 0 || w > 1024 || h > 1024)
			return false;
		const int bp = bpp / 8;
		size_t pos = 18 + idLen;
		px.assign((size_t)w * h * 4, 255);
		const size_t n = (size_t)w * h;
		size_t i = 0;
		auto put = [&](size_t at) {
			uint8_t* o = &px[i * 4];
			o[0] = f[at]; o[1] = f[at + 1]; o[2] = f[at + 2]; o[3] = bp == 4 ? f[at + 3] : 255;
			++i;
		};
		if (type == 2)
		{
			if (pos + n * bp > f.size())
				return false;
			for (; i < n;)
				put(pos + i * bp);
			return true;
		}
		while (i < n)
		{
			if (pos >= f.size())
				return false;
			const uint8_t hdr = f[pos++];
			const size_t count = (hdr & 0x7f) + 1;
			if (hdr & 0x80)
			{
				if (pos + bp > f.size())
					return false;
				for (size_t k = 0; k < count && i < n; ++k)
					put(pos);
				pos += bp;
			}
			else
			{
				if (pos + count * bp > f.size())
					return false;
				for (size_t k = 0; k < count && i < n; ++k)
				{
					put(pos);
					pos += bp;
				}
			}
		}
		return true;
	}

	/// An uncompressed 32-bit TGA of BGRA pixels (rows in the order given; descriptor's top/bottom bit kept, 8 alpha bits).
	inline std::vector<uint8_t> writeTga(const std::vector<uint8_t>& px, int w, int h, uint8_t descriptor)
	{
		std::vector<uint8_t> f(18, 0);
		f[2] = 2;
		f[12] = (uint8_t)(w & 0xff); f[13] = (uint8_t)(w >> 8);
		f[14] = (uint8_t)(h & 0xff); f[15] = (uint8_t)(h >> 8);
		f[16] = 32;
		f[17] = (uint8_t)((descriptor & 0x30) | 8);
		f.insert(f.end(), px.begin(), px.end());
		return f;
	}
}
