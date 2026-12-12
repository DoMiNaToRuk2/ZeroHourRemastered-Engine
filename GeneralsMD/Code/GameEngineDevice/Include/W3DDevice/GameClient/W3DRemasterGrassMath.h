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

// 0 Hour Remastered (grasscore track): ground cover - the pure maths (no game headers, offline-testable): the stable hashes,
// the density levels, the terrain class -> ground-cover set table, the trim, the placement noise and the placeholder atlas.
// Everything here is hashes of map cells: no GameLogicRandom, no GameClientRandom, no clock.

#pragma once

#include <math.h>
#include <string.h>

namespace ZhrGrass
{
	/// The ground-cover sets (which cards of the atlas a cell gets). Art: tracks\grass-api.md.
	enum Set
	{
		SET_NONE = 0,
		SET_LUSH,	///< green grass tufts, some flowers, weeds and low shrubs
		SET_FIELD,	///< dirt / field / transition: sparse grass and weeds
		SET_DRY,	///< desert: sparse dry scrub and dry tufts
		SET_FROZEN,	///< snow: very sparse frozen tufts
		SET_COUNT
	};

	/// The atlas: 4 x 2 cells. Index = row * 4 + column (row 0 at the top).
	enum Card
	{
		CARD_GRASS_A = 0,	///< dense green grass tuft
		CARD_GRASS_B,	///< thinner / taller grass tuft
		CARD_FLOWERS,	///< grass with small flowers
		CARD_WEEDS,	///< broad-leaf weeds
		CARD_SHRUB,	///< low shrub (still low: never hides infantry)
		CARD_DRY_A,	///< dry desert scrub
		CARD_DRY_B,	///< dry grass tuft / tumbleweed-like twigs
		CARD_FROZEN,	///< frozen grass tuft (snow)
		CARD_COUNT
	};
	const int kAtlasCols = 4;
	const int kAtlasRows = 2;

	/// The density switch: Low / Medium / High / Ultra = 0..3
	inline int parseDensity(const char* s, int fallback)
	{
		if (s == nullptr)
			return fallback;
		if (_stricmp(s, "low") == 0 || strcmp(s, "0") == 0)
			return 0;
		if (_stricmp(s, "medium") == 0 || strcmp(s, "1") == 0)
			return 1;
		if (_stricmp(s, "high") == 0 || strcmp(s, "2") == 0)
			return 2;
		if (_stricmp(s, "ultra") == 0 || strcmp(s, "3") == 0)
			return 3;
		return fallback;
	}
	inline const char* densityName(int d) { return d >= 3 ? "Ultra" : (d == 2 ? "High" : (d == 1 ? "Medium" : "Low")); }

	/// Candidate tufts per 10 x 10 cell at full density (each kept with the cell's density x the noise)
	inline int candidatesPerCell(int density)
	{
		static const int n[4] = { 2, 5, 9, 14 };
		return n[density < 0 ? 0 : (density > 3 ? 3 : density)];
	}

	/// RemasterAutoTrim: level 1 = one density lower, 2 = Low, 3+ = off (-1)
	inline int trimmedDensity(int density, int trimLevel)
	{
		if (trimLevel >= 3)
			return -1;
		if (trimLevel == 2)
			return 0;
		if (trimLevel == 1)
			return density > 0 ? density - 1 : 0;
		return density;
	}

	/// Stable integer hash (lowbias32)
	inline unsigned int hash(unsigned int x)
	{
		x ^= x >> 16;
		x *= 0x7feb352dU;
		x ^= x >> 15;
		x *= 0x846ca68bU;
		x ^= x >> 16;
		return x;
	}
	inline unsigned int hash3(unsigned int a, unsigned int b, unsigned int c) { return hash(a * 0x9E3779B1U ^ hash(b * 0x85EBCA77U ^ hash(c + 0x165667B1U))); }
	inline float h01(unsigned int h) { return (float)(h & 0xFFFFFFu) / 16777216.0f; }

	inline unsigned int nameHash(const char* s)
	{
		unsigned int h = 2166136261u;
		if (s != nullptr)
			for (; *s; ++s)
				h = (h ^ (unsigned char)(*s | 0x20)) * 16777619u;
		return h;
	}

	/// Smooth value noise on a lattice of `scale` world units, 0..1
	inline float valueNoise(float x, float y, float scale, unsigned int seed)
	{
		const float fx = x / scale, fy = y / scale;
		const float ix = floorf(fx), iy = floorf(fy);
		float tx = fx - ix, ty = fy - iy;
		tx = tx * tx * (3.0f - 2.0f * tx);
		ty = ty * ty * (3.0f - 2.0f * ty);
		const int x0 = (int)ix, y0 = (int)iy;
		const float a = h01(hash3((unsigned int)x0, (unsigned int)y0, seed));
		const float b = h01(hash3((unsigned int)(x0 + 1), (unsigned int)y0, seed));
		const float c = h01(hash3((unsigned int)x0, (unsigned int)(y0 + 1), seed));
		const float d = h01(hash3((unsigned int)(x0 + 1), (unsigned int)(y0 + 1), seed));
		return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
	}

	/// The patchiness: 0..~1.3 (meadows and bare patches), a few hundred world units across, plus finer clumps
	inline float patchiness(float x, float y, unsigned int seed)
	{
		const float big = valueNoise(x, y, 260.0f, seed);
		const float mid = valueNoise(x, y, 90.0f, seed + 17u);
		const float fine = valueNoise(x, y, 28.0f, seed + 41u);
		float n = 0.5f * big + 0.33f * mid + 0.17f * fine;	// 0..1, mean 0.5
		n = (n - 0.22f) * 1.9f;	// bare ground where the noise is low, lush where high
		return n < 0.0f ? 0.0f : (n > 1.3f ? 1.3f : n);
	}

	/// The game's TerrainClass values (Common/TerrainTypes.h) -> set and density 0..1. Placeholder table; grassart owns the
	/// final table (tracks\grass-api.md). Unknown classes: by the terrain type's name (see setFromName).
	struct ClassEntry
	{
		int set;
		float density;
	};
	inline ClassEntry fromTerrainClass(int terrainClass)
	{
		// order = TerrainClass in Common/TerrainTypes.h
		static const ClassEntry table[] = {
			{ SET_NONE, 0.0f },	// NONE (decided by name)
			{ SET_DRY, 0.12f }, { SET_DRY, 0.12f }, { SET_DRY, 0.10f },	// DESERT_1..3
			{ SET_LUSH, 0.75f }, { SET_LUSH, 0.75f }, { SET_FIELD, 0.55f },	// EASTERN_EUROPE_1..3
			{ SET_LUSH, 0.85f }, { SET_LUSH, 0.85f }, { SET_LUSH, 0.7f },	// SWISS_1..3
			{ SET_FROZEN, 0.06f }, { SET_FROZEN, 0.05f }, { SET_FROZEN, 0.04f },	// SNOW_1..3
			{ SET_FIELD, 0.35f },	// DIRT
			{ SET_LUSH, 1.0f },	// GRASS
			{ SET_FIELD, 0.3f },	// TRANSITION
			{ SET_NONE, 0.0f },	// ROCK
			{ SET_NONE, 0.0f },	// SAND
			{ SET_NONE, 0.0f },	// CLIFF
			{ SET_NONE, 0.0f },	// WOOD
			{ SET_NONE, 0.0f },	// BLEND_EDGES
			{ SET_DRY, 0.3f },	// LIVE_DESERT
			{ SET_DRY, 0.08f },	// DRY_DESERT
			{ SET_NONE, 0.0f },	// ACCENT_SAND
			{ SET_NONE, 0.0f },	// TROPICAL_BEACH
			{ SET_LUSH, 0.6f },	// BEACH_PARK
			{ SET_NONE, 0.0f },	// RUGGED_MOUNTAIN
			{ SET_LUSH, 0.25f },	// COBBLESTONE_GRASS
			{ SET_LUSH, 0.8f },	// ACCENT_GRASS
			{ SET_LUSH, 0.15f },	// RESIDENTIAL
			{ SET_NONE, 0.0f },	// RUGGED_SNOW
			{ SET_FROZEN, 0.05f },	// FLAT_SNOW
			{ SET_FIELD, 0.8f },	// FIELD
			{ SET_NONE, 0.0f },	// ASPHALT
			{ SET_NONE, 0.0f },	// CONCRETE
			{ SET_FIELD, 0.3f },	// CHINA
			{ SET_NONE, 0.0f },	// ACCENT_ROCK
			{ SET_NONE, 0.0f },	// URBAN
		};
		const int n = (int)(sizeof(table) / sizeof(table[0]));
		if (terrainClass <= 0 || terrainClass >= n)
			return table[0];
		return table[terrainClass];
	}

	inline bool contains(const char* s, const char* word)
	{
		if (s == nullptr)
			return false;
		const size_t n = strlen(word);
		for (; *s; ++s)
			if (_strnicmp(s, word, n) == 0)
				return true;
		return false;
	}

	/// Terrain types whose class is NONE (or a class the table leaves bare) decided by their name
	inline ClassEntry fromName(const char* name)
	{
		ClassEntry e = { SET_NONE, 0.0f };
		if (contains(name, "road") || contains(name, "asphalt") || contains(name, "concrete") || contains(name, "pave") || contains(name, "cobble")
			|| contains(name, "rock") || contains(name, "cliff") || contains(name, "stone") || contains(name, "brick") || contains(name, "tile")
			|| contains(name, "urban") || contains(name, "sidewalk") || contains(name, "water") || contains(name, "beach") || contains(name, "rubble"))
			return e;
		if (contains(name, "grass") || contains(name, "meadow") || contains(name, "lawn") || contains(name, "park"))
		{
			e.set = SET_LUSH;
			e.density = 0.8f;
		}
		else if (contains(name, "field") || contains(name, "farm") || contains(name, "crop") || contains(name, "dirt") || contains(name, "mud"))
		{
			e.set = SET_FIELD;
			e.density = 0.4f;
		}
		else if (contains(name, "desert") || contains(name, "scrub"))
		{
			e.set = SET_DRY;
			e.density = 0.1f;
		}
		else if (contains(name, "snow"))
		{
			e.set = SET_FROZEN;
			e.density = 0.04f;
		}
		return e;
	}

	/// Which card of a set a tuft uses (r = 0..1 from the tuft's hash)
	inline int pickCard(int set, float r)
	{
		switch (set)
		{
		case SET_LUSH:
			return r < 0.42f ? CARD_GRASS_A : (r < 0.80f ? CARD_GRASS_B : (r < 0.88f ? CARD_FLOWERS : (r < 0.96f ? CARD_WEEDS : CARD_SHRUB)));
		case SET_FIELD:
			return r < 0.45f ? CARD_GRASS_B : (r < 0.75f ? CARD_WEEDS : (r < 0.9f ? CARD_GRASS_A : CARD_DRY_B));
		case SET_DRY:
			return r < 0.55f ? CARD_DRY_A : CARD_DRY_B;
		case SET_FROZEN:
			return CARD_FROZEN;
		default:
			return CARD_GRASS_A;
		}
	}

	/// A card's size in world units (height, width); r = 0..1. Low: never hides infantry (about 10 units tall) or rings.
	inline void cardSize(int card, float r, float& height, float& width)
	{
		switch (card)
		{
		case CARD_SHRUB: height = 3.6f + 1.2f * r; width = 5.0f + 1.5f * r; break;
		case CARD_WEEDS: height = 2.4f + 1.0f * r; width = 3.6f + 1.2f * r; break;
		case CARD_FLOWERS: height = 2.8f + 1.0f * r; width = 3.8f + 1.0f * r; break;
		case CARD_DRY_A: height = 2.6f + 1.4f * r; width = 4.4f + 1.6f * r; break;
		case CARD_DRY_B: height = 2.0f + 1.2f * r; width = 3.6f + 1.4f * r; break;
		case CARD_FROZEN: height = 1.8f + 0.8f * r; width = 3.2f + 1.0f * r; break;
		case CARD_GRASS_B: height = 3.0f + 1.2f * r; width = 3.4f + 1.0f * r; break;
		default: height = 2.4f + 1.0f * r; width = 3.8f + 1.2f * r; break;
		}
	}

	/// The GPU instance (32 bytes; keep in step with the shader's input layout)
	struct Instance
	{
		float x, y, z;	///< the tuft's foot on the ground
		float yaw;	///< radians
		unsigned int tint;	///< 0xAABBGGRR: rgb = (the ground's colour / the card's mean colour) / 1.6, a = the set's tint strength
		unsigned int card;	///< bits 0-7 = card index (ZhrGrassArt::kCards), bit 8 = mirrored
		float scale;	///< 0.75..1.15 x the card's size
		float seed;	///< 0..1: per-tuft variation and the distance thinning
	};

	/// The ground colour over the card's mean colour, clamped 0.5..1.6 (grassart's tint rule), per channel
	inline float tintRatio(float ground, float mean)
	{
		const float r = ground / (mean > 0.02f ? mean : 0.02f);
		return r < 0.5f ? 0.5f : (r > 1.6f ? 1.6f : r);
	}

	/// Pick an index from weights by r = 0..1
	inline int pickWeighted(const float* w, int n, float r)
	{
		float total = 0.0f;
		for (int i = 0; i < n; ++i)
			total += w[i];
		float t = r * total;
		for (int i = 0; i < n; ++i)
		{
			if (t < w[i])
				return i;
			t -= w[i];
		}
		return n - 1;
	}

	/// grassart's fine sets (1 GREEN 2 MEADOW 3 STEPPE 4 SCRUB 5 DIRT 6 FROZEN) from the coarse set (class / name fallback)
	inline int fineFromCoarse(int coarse)
	{
		switch (coarse)
		{
		case SET_LUSH: return 1;
		case SET_FIELD: return 5;
		case SET_DRY: return 4;
		case SET_FROZEN: return 6;
		default: return 0;
		}
	}
	/// The look's density factor per fine set on top of the table (snow very sparse, desert sparse)
	inline float fineSetFactor(int fine)
	{
		switch (fine)
		{
		case 4: return 0.55f;
		case 6: return 0.35f;
		default: return 1.0f;
		}
	}

	inline unsigned int packColor(float r, float g, float b, int card)
	{
		const auto q = [](float v) -> unsigned int { v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); return (unsigned int)(v * 255.0f + 0.5f); };
		return q(r) | (q(g) << 8) | (q(b) << 16) | ((unsigned int)(card & 0xFF) << 24);
	}

	/// Placeholder atlas (until grassart's ZHR_GrassAtlas.dds arrives): kAtlasCols x kAtlasRows cells of `cell` pixels, RGBA8
	/// (rgb = albedo around 0.8 to be multiplied by the ground tint, a = coverage). Our own procedural blades.
	inline float sat(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
	inline void makePlaceholderAtlas(unsigned char* rgba, int cell)
	{
		const int W = cell * kAtlasCols, H = cell * kAtlasRows;
		memset(rgba, 0, (size_t)W * H * 4);
		for (int card = 0; card < CARD_COUNT; ++card)
		{
			const int ox = (card % kAtlasCols) * cell, oy = (card / kAtlasCols) * cell;
			int blades = 22;
			float bend = 0.18f, baseW = 0.035f, minH = 0.55f;
			float br = 0.85f, bg = 1.0f, bb = 0.70f;	// albedo multiplier (tint does the colour)
			if (card == CARD_GRASS_B) { blades = 14; baseW = 0.028f; minH = 0.7f; }
			if (card == CARD_WEEDS) { blades = 9; baseW = 0.09f; bend = 0.3f; minH = 0.4f; }
			if (card == CARD_SHRUB) { blades = 30; baseW = 0.06f; bend = 0.35f; minH = 0.5f; br = 0.75f; bg = 0.9f; bb = 0.65f; }
			if (card == CARD_DRY_A || card == CARD_DRY_B) { blades = card == CARD_DRY_A ? 26 : 16; baseW = 0.02f; bend = 0.45f; minH = 0.35f; br = 1.05f; bg = 0.95f; bb = 0.75f; }
			if (card == CARD_FROZEN) { blades = 12; baseW = 0.025f; minH = 0.4f; br = 0.95f; bg = 1.0f; bb = 1.05f; }
			for (int b = 0; b < blades; ++b)
			{
				const unsigned int hb = hash3((unsigned int)card, (unsigned int)b, 77u);
				const float rootX = 0.2f + 0.6f * h01(hb);
				const float lean = (h01(hash(hb + 1u)) - 0.5f) * 2.0f * bend;
				const float top = minH + (1.0f - minH) * h01(hash(hb + 2u));
				const float w0 = baseW * (0.7f + 0.6f * h01(hash(hb + 3u)));
				const float shade = 0.75f + 0.3f * h01(hash(hb + 4u));
				for (int py = 0; py < cell; ++py)
				{
					const float v = 1.0f - ((float)py + 0.5f) / (float)cell;	// 0 at the bottom, 1 at the top
					if (v > top)
						continue;
					const float t = v / top;
					const float cx = rootX + lean * t * t;
					const float hw = w0 * (1.0f - t) + 0.004f;
					const int x0 = (int)((cx - hw) * cell), x1 = (int)((cx + hw) * cell) + 1;
					for (int px = x0; px <= x1; ++px)
					{
						if (px < 0 || px >= cell)
							continue;
						const float u = ((float)px + 0.5f) / (float)cell;
						const float d = fabsf(u - cx) / hw;
						if (d > 1.0f)
							continue;
						unsigned char* p = rgba + ((size_t)(oy + py) * W + (ox + px)) * 4;
						const float lum = shade * (0.55f + 0.45f * t);
						p[0] = (unsigned char)(sat(lum * br) * 255.0f);
						p[1] = (unsigned char)(sat(lum * bg) * 255.0f);
						p[2] = (unsigned char)(sat(lum * bb) * 255.0f);
						p[3] = 255;
					}
				}
			}
			if (card == CARD_FLOWERS)
			{
				// small flower heads (white / yellow / violet) on top of some blades
				for (int f = 0; f < 7; ++f)
				{
					const unsigned int hf = hash3(9u, (unsigned int)f, 5u);
					const float fx = 0.22f + 0.56f * h01(hf), fy = 0.35f + 0.4f * h01(hash(hf + 1u));
					const float rr = 0.035f;
					const int kind = (int)(h01(hash(hf + 2u)) * 3.0f);
					const float col[3][3] = { { 1.0f, 1.0f, 0.95f }, { 1.0f, 0.85f, 0.2f }, { 0.75f, 0.5f, 0.95f } };
					for (int py = 0; py < cell; ++py)
						for (int px = 0; px < cell; ++px)
						{
							const float u = ((float)px + 0.5f) / cell, v = 1.0f - ((float)py + 0.5f) / cell;
							if ((u - fx) * (u - fx) + (v - fy) * (v - fy) > rr * rr)
								continue;
							unsigned char* p = rgba + ((size_t)(oy + py) * W + (ox + px)) * 4;
							// flowers keep their own colour: alpha 254 marks "untinted" for the shader
							p[0] = (unsigned char)(col[kind][0] * 255.0f);
							p[1] = (unsigned char)(col[kind][1] * 255.0f);
							p[2] = (unsigned char)(col[kind][2] * 255.0f);
							p[3] = 254;
						}
				}
			}
		}
	}

	/// The next mip level with the alpha scaled so the alpha-tested coverage (alpha >= 0.5) stays about the same as the level
	/// above (thin blades do not vanish in the distance)
	inline void downsampleCoverage(const unsigned char* src, int sw, int sh, unsigned char* dst, float coverageAbove)
	{
		const int dw = sw > 1 ? sw / 2 : 1, dh = sh > 1 ? sh / 2 : 1;
		for (int y = 0; y < dh; ++y)
			for (int x = 0; x < dw; ++x)
			{
				float acc[4] = { 0, 0, 0, 0 };
				float wsum = 0.0f;
				for (int k = 0; k < 4; ++k)
				{
					const int sx = (x * 2 + (k & 1)) < sw ? x * 2 + (k & 1) : sw - 1;
					const int sy = (y * 2 + (k >> 1)) < sh ? y * 2 + (k >> 1) : sh - 1;
					const unsigned char* p = src + ((size_t)sy * sw + sx) * 4;
					const float a = p[3] / 255.0f;
					acc[0] += p[0] * a;
					acc[1] += p[1] * a;
					acc[2] += p[2] * a;
					acc[3] += a;
					wsum += a;
				}
				unsigned char* d = dst + ((size_t)y * dw + x) * 4;
				d[0] = (unsigned char)(wsum > 0.0f ? acc[0] / wsum : 0.0f);
				d[1] = (unsigned char)(wsum > 0.0f ? acc[1] / wsum : 0.0f);
				d[2] = (unsigned char)(wsum > 0.0f ? acc[2] / wsum : 0.0f);
				d[3] = (unsigned char)(sat(acc[3] / 4.0f) * 255.0f);
			}
		// scale alpha to keep coverage
		const size_t n = (size_t)dw * dh;
		float lo = 0.5f, hi = 8.0f;
		for (int it = 0; it < 14; ++it)
		{
			const float s = 0.5f * (lo + hi);
			size_t c = 0;
			for (size_t i = 0; i < n; ++i)
				if (dst[i * 4 + 3] * s >= 127.5f)
					++c;
			if ((float)c / (float)n < coverageAbove)
				lo = s;
			else
				hi = s;
		}
		const float s = 0.5f * (lo + hi);
		for (size_t i = 0; i < n; ++i)
		{
			const float a = dst[i * 4 + 3] * s;
			dst[i * 4 + 3] = (unsigned char)(a > 255.0f ? 255.0f : a);
		}
	}
	inline float coverage(const unsigned char* rgba, int w, int h)
	{
		size_t c = 0;
		const size_t n = (size_t)w * h;
		for (size_t i = 0; i < n; ++i)
			if (rgba[i * 4 + 3] >= 128)
				++c;
		return n ? (float)c / (float)n : 0.0f;
	}
}
