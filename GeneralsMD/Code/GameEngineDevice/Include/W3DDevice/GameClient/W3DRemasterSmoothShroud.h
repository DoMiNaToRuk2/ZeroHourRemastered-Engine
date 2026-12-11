// 0 Hour Remastered (RemasterSmoothShroud): the sums behind the smooth fog-of-war edge. Drawing only.
// The game keeps one brightness value per shroud cell (0 = black shroud, about half = fog, 255 = seen). The classic look
// stretches that small picture over the map, which shows the cell squares as stair steps. Here the same values are enlarged
// 4x (2x on very large maps) with a smooth curve (cubic B-spline), after nudging the cells along an edge a little with a
// fixed pattern so the edge is not ruler-straight. Nothing here is read by the game rules; it has no engine includes so the
// offline self-test can build it on its own.
#pragma once

namespace RemasterSmoothShroud
{
	typedef unsigned char u8;
	typedef unsigned short u16;

	/// how much to enlarge the shroud picture: 4x up to 128 cells, 2x up to 256, 1 (= keep classic) beyond that
	inline int pickScale(int texW, int texH)
	{
		const int m = texW > texH ? texW : texH;
		return m <= 128 ? 4 : (m <= 256 ? 2 : 1);
	}

	/// fixed pattern value 0..255 for a cell (same on every PC and every run; no random numbers)
	inline unsigned cellNoise(int x, int y)
	{
		unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u;
		h = (h ^ (h >> 13)) * 1274126177u;
		return (h ^ (h >> 16)) & 0xffu;
	}

	/// Builds the small picture (texW x texH, cells start at 1,1, the rest is the border value). Cells on an edge are nudged
	/// by up to noisePercent % of the local step, never past the darkest / brightest neighbour. Flat areas stay exactly as they are.
	inline void buildLow(const u8* levels, int cellsX, int cellsY, u8 border, u8* low, int texW, int texH, int noisePercent)
	{
		for (int i = 0; i < texW * texH; ++i)
			low[i] = border;
		for (int y = 0; y < cellsY && y + 1 < texH; ++y)
		{
			for (int x = 0; x < cellsX && x + 1 < texW; ++x)
			{
				int v = levels[x + y * cellsX];
				if (noisePercent > 0)
				{
					int lo = v, hi = v;
					for (int dy = -1; dy <= 1; ++dy)
					{
						const int yy = y + dy;
						if (yy < 0 || yy >= cellsY) continue;
						for (int dx = -1; dx <= 1; ++dx)
						{
							const int xx = x + dx;
							if (xx < 0 || xx >= cellsX) continue;
							const int n = levels[xx + yy * cellsX];
							if (n < lo) lo = n;
							if (n > hi) hi = n;
						}
					}
					if (hi != lo)
					{
						v += ((int)cellNoise(x, y) - 128) * (hi - lo) * noisePercent / (128 * 100);
						if (v < lo) v = lo;
						if (v > hi) v = hi;
					}
				}
				low[(x + 1) + (y + 1) * texW] = (u8)v;
			}
		}
	}

	/// the four cubic B-spline weights (sum 256) and the first of the four cells for sub-position s of k
	inline void phase(int s, int k, int w[4], int& firstOffset)
	{
		float t = ((float)s + 0.5f) / (float)k - 0.5f;	// position of this fine texel, in cells, from the cell centre
		firstOffset = -1;
		if (t < 0.0f) { t += 1.0f; firstOffset = -2; }
		const float a = (1.0f - t) * (1.0f - t) * (1.0f - t) / 6.0f;
		const float b = (3.0f * t * t * t - 6.0f * t * t + 4.0f) / 6.0f;
		const float d = t * t * t / 6.0f;
		w[0] = (int)(a * 256.0f + 0.5f);
		w[1] = (int)(b * 256.0f + 0.5f);
		w[3] = (int)(d * 256.0f + 0.5f);
		w[2] = 256 - w[0] - w[1] - w[3];
	}

	inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

	/// Enlarges low (texW x texH) k times into out (texW*k x texH*k), smooth in both directions. tmp needs texW*k*texH u16.
	inline void upsample(const u8* low, int texW, int texH, int k, u16* tmp, u8* out)
	{
		const int W = texW * k, H = texH * k;
		int w[8][4], off[8];
		for (int s = 0; s < k && s < 8; ++s)
			phase(s, k, w[s], off[s]);
		for (int y = 0; y < texH; ++y)
		{
			const u8* row = low + y * texW;
			u16* dst = tmp + y * W;
			for (int j = 0; j < texW; ++j)
			{
				for (int s = 0; s < k; ++s)
				{
					const int b = j + off[s];
					const int* ww = w[s];
					*dst++ = (u16)(ww[0] * row[clampi(b, 0, texW - 1)] + ww[1] * row[clampi(b + 1, 0, texW - 1)]
						+ ww[2] * row[clampi(b + 2, 0, texW - 1)] + ww[3] * row[clampi(b + 3, 0, texW - 1)]);
				}
			}
		}
		for (int Y = 0; Y < H; ++Y)
		{
			const int j = Y / k, s = Y % k;
			const int b = j + off[s];
			const u16* r0 = tmp + clampi(b, 0, texH - 1) * W;
			const u16* r1 = tmp + clampi(b + 1, 0, texH - 1) * W;
			const u16* r2 = tmp + clampi(b + 2, 0, texH - 1) * W;
			const u16* r3 = tmp + clampi(b + 3, 0, texH - 1) * W;
			const unsigned w0 = (unsigned)w[s][0], w1 = (unsigned)w[s][1], w2 = (unsigned)w[s][2], w3 = (unsigned)w[s][3];
			u8* dst = out + Y * W;
			for (int X = 0; X < W; ++X)
				dst[X] = (u8)((w0 * r0[X] + w1 * r1[X] + w2 * r2[X] + w3 * r3[X] + 32768u) >> 16);
		}
	}
}
