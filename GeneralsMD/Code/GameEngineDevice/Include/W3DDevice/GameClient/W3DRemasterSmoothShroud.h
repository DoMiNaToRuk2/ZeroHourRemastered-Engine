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

	inline int clampiS(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

	/// RemasterSmoothShroudStrength: 0 = Low (the first smooth edge, about one cell wide), 1 = Medium, 2 = High (default).
	/// Returns -1 for an unknown word.
	inline int parseStrength(const char* s)
	{
		if (s == 0)
			return -1;
		char w[16];
		int n = 0;
		for (; s[n] != 0 && n < 15; ++n)
			w[n] = (char)((s[n] >= 'A' && s[n] <= 'Z') ? s[n] - 'A' + 'a' : s[n]);
		w[n] = 0;
		const char* names[3] = { "low", "medium", "high" };
		for (int i = 0; i < 3; ++i)
		{
			const char* a = names[i];
			int j = 0;
			while (a[j] != 0 && a[j] == w[j]) ++j;
			if (a[j] == 0 && w[j] == 0)
				return i;
		}
		if (w[0] >= '0' && w[0] <= '2' && w[1] == 0)
			return w[0] - '0';
		return -1;
	}

	/// The extra softening on the small picture before it is enlarged: a binomial blur (weights summing to a power of two, so
	/// a flat area - fully seen, fog or black - keeps exactly its value). Medium = 5 taps (about 1 cell), High = 9 taps (about
	/// 1.4 cells). Together with the enlarging curve the edge is then about 2x (Medium) or 2.6x (High) as wide as at Low.
	/// tmp needs texW*texH u16. Low (0) does nothing.
	inline void soften(u8* low, int texW, int texH, int strength, u16* tmp)
	{
		static const int k5[5] = { 1, 4, 6, 4, 1 };							// sum 16
		static const int k9[9] = { 1, 8, 28, 56, 70, 56, 28, 8, 1 };		// sum 256
		if (strength <= 0 || texW <= 0 || texH <= 0)
			return;
		const int* k = strength == 1 ? k5 : k9;
		const int r = strength == 1 ? 2 : 4;
		const int shift = strength == 1 ? 4 : 8;
		for (int y = 0; y < texH; ++y)			// across: low -> tmp (sum << shift, fits in u16: 255 * 256 = 65280)
		{
			const u8* row = low + y * texW;
			u16* dst = tmp + y * texW;
			for (int x = 0; x < texW; ++x)
			{
				int s = 0;
				for (int i = -r; i <= r; ++i)
					s += k[i + r] * row[clampiS(x + i, 0, texW - 1)];
				dst[x] = (u16)s;
			}
		}
		const unsigned half = 1u << (2 * shift - 1);
		for (int y = 0; y < texH; ++y)			// down: tmp -> low, rounded back to 0..255
		{
			for (int x = 0; x < texW; ++x)
			{
				unsigned s = 0;
				for (int i = -r; i <= r; ++i)
					s += (unsigned)k[i + r] * tmp[x + clampiS(y + i, 0, texH - 1) * texW];
				low[x + y * texW] = (u8)((s + half) >> (2 * shift));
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
