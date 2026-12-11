// Zero Hour Remastered (sharp interface): crisp mouse cursors on big screens.
//
// The game's mouse cursors are 32 x 32 pixel, 16-colour Windows cursor files (Data\Cursors\*.ANI). On a 1440p or 4K
// screen they stay 32 pixels, so they look tiny. With Options.ini RemasterSharpHUD = On (default Off, also when the
// line is missing; test switch -remasterSharpHUD <on|off>) the game REDRAWS every cursor frame at a size that fits the
// screen (32 pixels per 1080 lines: 43 at 1440p, 64 at 4K) when it loads them:
//   - the shapes are traced from the original frame (same shapes, same 16 colours), with smooth edges instead of
//     pixel stairs, and a soft (anti-aliased) outline;
//   - the hot spot (the pixel that "clicks") is the same point of the picture, scaled;
//   - the animation (frame order and timing) is copied byte for byte from the original file.
// Nothing is shipped: the art is made from the cursor files the game already has, so modded cursors work too.
// Draw only: Windows draws the cursor; nothing here is read by game logic and no random numbers are used.
//
// Everything in this file is plain C++ (no engine types, no Windows calls) so an offline self-test can compile it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

/// Cursor size in pixels for a screen (client area) this many pixels high. 32 = "leave the original cursors alone".
inline int RemasterSharpCursor_SizeForHeight(int screenHeight)
{
	if (screenHeight <= 1080)
		return 32;
	int size = (screenHeight * 32 + 540) / 1080;	// 32 px per 1080 lines, rounded
	if (size > 128)
		size = 128;
	return size;
}

/// Looks for "<name> on|off|yes|no|1|0" in a command line (name compared without case, e.g. "-remasterSharpHUD").
/// Returns 1 (on), 0 (off) or -1 (switch not there / no usable word after it). The last one on the line wins.
inline int RemasterSharpCursor_FindSwitch(const char* cmdLine, const char* name)
{
	if (cmdLine == nullptr || name == nullptr)
		return -1;
	auto lower = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; };
	const size_t nameLen = std::strlen(name);
	int result = -1;
	const char* p = cmdLine;
	while (*p)
	{
		// skip separators (spaces and quotes, the same separators the game's own command line reader uses)
		while (*p == ' ' || *p == '\t' || *p == '"')
			++p;
		const char* word = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '"')
			++p;
		const size_t wordLen = (size_t)(p - word);
		if (wordLen != nameLen)
			continue;
		bool same = true;
		for (size_t i = 0; i < nameLen && same; ++i)
			same = lower(word[i]) == lower(name[i]);
		if (!same)
			continue;
		// the next word is the value
		const char* q = p;
		while (*q == ' ' || *q == '\t' || *q == '"')
			++q;
		char value[8] = { 0 };
		size_t n = 0;
		while (q[n] && q[n] != ' ' && q[n] != '\t' && q[n] != '"' && n < sizeof(value) - 1)
		{
			value[n] = lower(q[n]);
			++n;
		}
		if (q[n] && q[n] != ' ' && q[n] != '\t' && q[n] != '"')
			continue;	// word too long to be on/off
		if (!std::strcmp(value, "on") || !std::strcmp(value, "yes") || !std::strcmp(value, "1"))
			result = 1;
		else if (!std::strcmp(value, "off") || !std::strcmp(value, "no") || !std::strcmp(value, "0"))
			result = 0;
	}
	return result;
}

/// Looks for "<name> <whole number>" in a command line (name compared without case). Returns the number, or -1 when
/// the switch is not there or no whole number follows it. The last one on the line wins. Used by the test-only
/// switch -remasterSharpCursorSize <pixels>.
inline int RemasterSharpCursor_FindNumber(const char* cmdLine, const char* name)
{
	if (cmdLine == nullptr || name == nullptr)
		return -1;
	auto lower = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; };
	const size_t nameLen = std::strlen(name);
	int result = -1;
	const char* p = cmdLine;
	while (*p)
	{
		while (*p == ' ' || *p == '\t' || *p == '"')
			++p;
		const char* word = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '"')
			++p;
		if ((size_t)(p - word) != nameLen)
			continue;
		bool same = true;
		for (size_t i = 0; i < nameLen && same; ++i)
			same = lower(word[i]) == lower(name[i]);
		if (!same)
			continue;
		const char* q = p;
		while (*q == ' ' || *q == '\t' || *q == '"')
			++q;
		int value = 0, digits = 0;
		while (*q >= '0' && *q <= '9' && digits < 6)
		{
			value = value * 10 + (*q - '0');
			++q;
			++digits;
		}
		if (digits > 0 && (*q == 0 || *q == ' ' || *q == '\t' || *q == '"'))
			result = value;
	}
	return result;
}

/// Options.ini word -> 1 (On / Yes, any case, spaces around it fine) or 0 (anything else, also nullptr).
inline int RemasterSharpCursor_ParseOnOff(const char* text)
{
	if (text == nullptr)
		return 0;
	while (*text == ' ' || *text == '\t')
		++text;
	size_t len = std::strlen(text);
	while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t' || text[len - 1] == '\r' || text[len - 1] == '\n'))
		--len;
	auto is = [&](const char* word) -> bool
	{
		if (std::strlen(word) != len)
			return false;
		for (size_t i = 0; i < len; ++i)
		{
			char c = text[i];
			if (c >= 'A' && c <= 'Z')
				c = (char)(c - 'A' + 'a');
			if (c != word[i])
				return false;
		}
		return true;
	};
	return (is("on") || is("yes")) ? 1 : 0;
}

namespace RemasterSharpCursorDetail
{
	inline uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
	inline uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
	inline void wr16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
	inline void wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

	const int kClear = 255;	///< label of a see-through pixel
	const int kMaxSource = 64;	///< biggest source frame we redraw (the game's are 32)

	/// One "EPX" doubling step on a label picture (w x h -> 2w x 2h): keeps one-pixel lines joined and turns
	/// pixel stairs into 45 degree edges. Works on labels (palette numbers), never mixes them.
	inline void epx(const std::vector<uint8_t>& in, int w, int h, std::vector<uint8_t>& out)
	{
		out.assign((size_t)w * 2 * h * 2, 0);
		for (int y = 0; y < h; ++y)
		{
			const int yu = y > 0 ? y - 1 : y, yd = y < h - 1 ? y + 1 : y;
			for (int x = 0; x < w; ++x)
			{
				const int xl = x > 0 ? x - 1 : x, xr = x < w - 1 ? x + 1 : x;
				const uint8_t P = in[(size_t)y * w + x];
				const uint8_t A = in[(size_t)yu * w + x], B = in[(size_t)y * w + xr];
				const uint8_t C = in[(size_t)y * w + xl], D = in[(size_t)yd * w + x];
				uint8_t* o0 = &out[(size_t)(y * 2) * (w * 2) + x * 2];
				uint8_t* o1 = o0 + w * 2;
				o0[0] = (C == A && C != D && A != B) ? A : P;
				o0[1] = (A == B && A != C && B != D) ? B : P;
				o1[0] = (D == C && D != B && C != A) ? C : P;
				o1[1] = (B == D && B != A && D != C) ? D : P;
			}
		}
	}

	/// Box blur (width 2r+1) of a w x h picture of small whole numbers, edges repeat. In place, both directions.
	inline void boxBlur(std::vector<uint16_t>& img, int w, int h, int r, std::vector<uint16_t>& tmp)
	{
		tmp.resize(img.size());
		for (int y = 0; y < h; ++y)	// along x
		{
			const uint16_t* s = &img[(size_t)y * w];
			uint16_t* d = &tmp[(size_t)y * w];
			int sum = 0;
			for (int k = -r; k <= r; ++k)
				sum += s[k < 0 ? 0 : (k >= w ? w - 1 : k)];
			for (int x = 0; x < w; ++x)
			{
				d[x] = (uint16_t)sum;
				const int add = x + r + 1, sub = x - r;
				sum += s[add >= w ? w - 1 : add] - s[sub < 0 ? 0 : sub];
			}
		}
		for (int x = 0; x < w; ++x)	// along y
		{
			int sum = 0;
			for (int k = -r; k <= r; ++k)
				sum += tmp[(size_t)(k < 0 ? 0 : (k >= h ? h - 1 : k)) * w + x];
			for (int y = 0; y < h; ++y)
			{
				img[(size_t)y * w + x] = (uint16_t)sum;
				const int add = y + r + 1, sub = y - r;
				sum += tmp[(size_t)(add >= h ? h - 1 : add) * w + x] - tmp[(size_t)(sub < 0 ? 0 : sub) * w + x];
			}
		}
	}
}

/// A decoded cursor frame: palette numbers (255 = see-through) plus the colours and the hot spot.
struct RemasterSharpCursorFrame
{
	int width = 0, height = 0;
	int hotX = 0, hotY = 0;
	std::vector<uint8_t> labels;	///< width*height, top row first; 0..254 = colour number, 255 = see-through
	uint8_t paletteBGR[256][3] = {};
};

/// Reads the first picture of a Windows .CUR blob (the "icon" chunk of an .ANI file). Only what the game ships is
/// accepted: one plain (uncompressed) picture with a palette (1, 4 or 8 bits per pixel), no "inverted" pixels, at
/// most 64 x 64. Anything else returns false and the caller keeps the original cursor.
inline bool RemasterSharpCursor_DecodeFrame(const uint8_t* cur, size_t len, RemasterSharpCursorFrame& out)
{
	using namespace RemasterSharpCursorDetail;
	if (cur == nullptr || len < 22 + 40)
		return false;
	if (rd16(cur) != 0 || rd16(cur + 2) != 2 || rd16(cur + 4) < 1)
		return false;	// not a cursor
	out.hotX = rd16(cur + 10);
	out.hotY = rd16(cur + 12);
	const uint32_t size = rd32(cur + 14), off = rd32(cur + 18);
	if (off > len || size > len - off || size < 40)
		return false;
	const uint8_t* bi = cur + off;
	if (rd32(bi) != 40)
		return false;
	const int w = (int)rd32(bi + 4), h2 = (int)rd32(bi + 8);
	const int bpp = rd16(bi + 14);
	if (rd16(bi + 12) != 1 || rd32(bi + 16) != 0)
		return false;	// compressed
	if (bpp != 1 && bpp != 4 && bpp != 8)
		return false;
	const int h = h2 / 2;
	if (w < 8 || h < 8 || w > kMaxSource || h > kMaxSource || h2 != h * 2 || w != h)
		return false;
	if (out.hotX >= w || out.hotY >= h)
		return false;
	uint32_t colours = rd32(bi + 32);
	if (colours == 0 || colours > (1u << bpp))
		colours = 1u << bpp;
	const size_t stride = (size_t)((w * bpp + 31) / 32) * 4, maskStride = (size_t)((w + 31) / 32) * 4;
	const size_t need = 40 + (size_t)colours * 4 + stride * h + maskStride * h;
	if (need > size)
		return false;
	const uint8_t* pal = bi + 40;
	for (uint32_t i = 0; i < colours; ++i)
	{
		out.paletteBGR[i][0] = pal[i * 4 + 0];
		out.paletteBGR[i][1] = pal[i * 4 + 1];
		out.paletteBGR[i][2] = pal[i * 4 + 2];
	}
	const uint8_t* bits = pal + colours * 4;
	const uint8_t* mask = bits + stride * h;
	out.width = w;
	out.height = h;
	out.labels.assign((size_t)w * h, (uint8_t)kClear);
	bool anyPixel = false;
	for (int y = 0; y < h; ++y)
	{
		const uint8_t* row = bits + stride * (size_t)(h - 1 - y);	// stored bottom row first
		const uint8_t* mrow = mask + maskStride * (size_t)(h - 1 - y);
		for (int x = 0; x < w; ++x)
		{
			int index;
			if (bpp == 8)
				index = row[x];
			else if (bpp == 4)
				index = (x & 1) ? (row[x >> 1] & 15) : (row[x >> 1] >> 4);
			else
				index = (row[x >> 3] >> (7 - (x & 7))) & 1;
			const bool clear = ((mrow[x >> 3] >> (7 - (x & 7))) & 1) != 0;
			if ((uint32_t)index >= colours || index >= kClear)
				return false;
			if (clear)
			{
				// a see-through pixel with a colour = "invert the screen": cannot be drawn with soft edges
				if (out.paletteBGR[index][0] | out.paletteBGR[index][1] | out.paletteBGR[index][2])
					return false;
				continue;
			}
			out.labels[(size_t)y * w + x] = (uint8_t)index;
			anyPixel = true;
		}
	}
	return anyPixel;
}

/// Redraws a decoded frame at size x size pixels. Result: size*size*4 bytes, B G R A, top row first, straight
/// (not premultiplied) alpha. How: the picture is doubled twice or three times with the EPX rule (one-pixel lines
/// stay joined), every colour area is then softened and each fine pixel goes to the colour that is strongest
/// there (round, stair-free outlines, still only the original colours), and the fine picture is averaged down to
/// the wanted size (soft edges).
inline bool RemasterSharpCursor_Redraw(const RemasterSharpCursorFrame& frame, int size, std::vector<uint8_t>& bgra)
{
	using namespace RemasterSharpCursorDetail;
	const int w = frame.width, h = frame.height;
	if (w <= 0 || h <= 0 || size < w || size > 256 || frame.labels.size() != (size_t)w * h)
		return false;

	// 1. one clear pixel all round, then double: 2 times (x4) up to twice the source size, else 3 times (x8)
	const int passes = (size <= w * 2) ? 2 : 3;
	const int factor = 1 << passes;
	int cw = w + 2, ch = h + 2;
	std::vector<uint8_t> cur((size_t)cw * ch, (uint8_t)kClear), next;
	for (int y = 0; y < h; ++y)
		std::memcpy(&cur[(size_t)(y + 1) * cw + 1], &frame.labels[(size_t)y * w], (size_t)w);
	for (int p = 0; p < passes; ++p)
	{
		epx(cur, cw, ch, next);
		cur.swap(next);
		cw *= 2;
		ch *= 2;
	}

	// 2. soften every colour area (two box blurs) and give each fine pixel to the strongest colour
	bool present[256] = {};
	for (size_t i = 0; i < cur.size(); ++i)
		present[cur[i]] = true;
	const int radius = (passes == 2) ? 1 : 2;
	std::vector<uint16_t> area, tmp, best(cur.size(), 0);
	std::vector<uint8_t> smooth(cur);
	// the pixel's own colour goes first so that it wins a tie
	for (int pass = 0; pass < 2; ++pass)
	{
		for (int label = 0; label < 256; ++label)
		{
			if (!present[label])
				continue;
			area.assign(cur.size(), 0);
			for (size_t i = 0; i < cur.size(); ++i)
				area[i] = (cur[i] == label) ? 1 : 0;
			boxBlur(area, cw, ch, radius, tmp);
			boxBlur(area, cw, ch, radius, tmp);
			if (pass == 0)
			{
				for (size_t i = 0; i < cur.size(); ++i)
					if (cur[i] == label)
						best[i] = area[i];
			}
			else
			{
				for (size_t i = 0; i < cur.size(); ++i)
					if (area[i] > best[i])
					{
						best[i] = area[i];
						smooth[i] = (uint8_t)label;
					}
			}
		}
	}

	// 3. average the fine picture (without the clear border) down to size x size
	const int fineW = w * factor, fineH = h * factor;
	bgra.assign((size_t)size * size * 4, 0);
	std::vector<double> x0((size_t)size + 1), y0((size_t)size + 1);
	for (int i = 0; i <= size; ++i)
	{
		x0[i] = (double)i * fineW / size;
		y0[i] = (double)i * fineH / size;
	}
	for (int y = 0; y < size; ++y)
	{
		const int fy0 = (int)y0[y];
		int fy1 = (int)y0[y + 1];
		if ((double)fy1 < y0[y + 1])
			++fy1;
		for (int x = 0; x < size; ++x)
		{
			const int fx0 = (int)x0[x];
			int fx1 = (int)x0[x + 1];
			if ((double)fx1 < x0[x + 1])
				++fx1;
			double sumB = 0, sumG = 0, sumR = 0, sumA = 0, sumW = 0;
			for (int fy = fy0; fy < fy1 && fy < fineH; ++fy)
			{
				double wy = 1.0;
				if (fy < y0[y])
					wy -= y0[y] - fy;
				if (fy + 1 > y0[y + 1])
					wy -= (fy + 1) - y0[y + 1];
				const uint8_t* row = &smooth[(size_t)(fy + factor) * cw + factor];
				for (int fx = fx0; fx < fx1 && fx < fineW; ++fx)
				{
					double wx = 1.0;
					if (fx < x0[x])
						wx -= x0[x] - fx;
					if (fx + 1 > x0[x + 1])
						wx -= (fx + 1) - x0[x + 1];
					const double wgt = wx * wy;
					sumW += wgt;
					const int label = row[fx];
					if (label != kClear)
					{
						sumA += wgt;
						sumB += wgt * frame.paletteBGR[label][0];
						sumG += wgt * frame.paletteBGR[label][1];
						sumR += wgt * frame.paletteBGR[label][2];
					}
				}
			}
			uint8_t* o = &bgra[((size_t)y * size + x) * 4];
			if (sumA > 0 && sumW > 0)
			{
				o[0] = (uint8_t)(sumB / sumA + 0.5);
				o[1] = (uint8_t)(sumG / sumA + 0.5);
				o[2] = (uint8_t)(sumR / sumA + 0.5);
				int a = (int)(sumA / sumW * 255.0 + 0.5);
				o[3] = (uint8_t)(a > 255 ? 255 : a);
			}
		}
	}
	return true;
}

/// Where the hot spot lands in the redrawn frame: the middle of the original hot-spot pixel, scaled.
inline int RemasterSharpCursor_ScaleHotSpot(int hot, int sourceSize, int size)
{
	int v = ((2 * hot + 1) * size) / (2 * sourceSize);	// floor((hot + 0.5) * size / source)
	if (v > size - 1)
		v = size - 1;
	return v < 0 ? 0 : v;
}

/// Makes a new .CUR blob (one 32-bit picture with alpha, size x size) from an original one. False = leave it.
inline bool RemasterSharpCursor_UpscaleCur(const uint8_t* cur, size_t len, int size, std::vector<uint8_t>& out)
{
	using namespace RemasterSharpCursorDetail;
	RemasterSharpCursorFrame frame;
	if (!RemasterSharpCursor_DecodeFrame(cur, len, frame))
		return false;
	std::vector<uint8_t> bgra;
	if (!RemasterSharpCursor_Redraw(frame, size, bgra))
		return false;
	const size_t maskStride = (size_t)((size + 31) / 32) * 4;
	const size_t imageBytes = 40 + (size_t)size * size * 4 + maskStride * size;
	out.assign(22 + imageBytes, 0);
	uint8_t* p = out.data();
	wr16(p + 0, 0);
	wr16(p + 2, 2);	// cursor
	wr16(p + 4, 1);	// one picture
	p[6] = (uint8_t)(size >= 256 ? 0 : size);
	p[7] = (uint8_t)(size >= 256 ? 0 : size);
	wr16(p + 10, (uint32_t)RemasterSharpCursor_ScaleHotSpot(frame.hotX, frame.width, size));
	wr16(p + 12, (uint32_t)RemasterSharpCursor_ScaleHotSpot(frame.hotY, frame.height, size));
	wr32(p + 14, (uint32_t)imageBytes);
	wr32(p + 18, 22);
	uint8_t* bi = p + 22;
	wr32(bi + 0, 40);
	wr32(bi + 4, (uint32_t)size);
	wr32(bi + 8, (uint32_t)size * 2);	// picture + mask
	wr16(bi + 12, 1);
	wr16(bi + 14, 32);
	wr32(bi + 20, (uint32_t)((size_t)size * size * 4 + maskStride * size));
	uint8_t* bits = bi + 40;
	uint8_t* mask = bits + (size_t)size * size * 4;
	for (int y = 0; y < size; ++y)
	{
		const uint8_t* src = &bgra[(size_t)y * size * 4];
		uint8_t* dst = bits + (size_t)(size - 1 - y) * size * 4;	// bottom row first
		uint8_t* mrow = mask + (size_t)(size - 1 - y) * maskStride;
		std::memcpy(dst, src, (size_t)size * 4);
		for (int x = 0; x < size; ++x)
			if (src[x * 4 + 3] == 0)
				mrow[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
	}
	return true;
}

/// Makes a new animated-cursor (.ANI) file image in memory from an original one: every frame redrawn at
/// size x size, everything else (frame order, timing, names) copied byte for byte. False = leave the original
/// (not an .ANI file, damaged, or a frame type we do not redraw). framesOut (optional) = number of frames redrawn.
inline bool RemasterSharpCursor_UpscaleAni(const uint8_t* ani, size_t len, int size, std::vector<uint8_t>& out, int* framesOut = nullptr)
{
	using namespace RemasterSharpCursorDetail;
	if (ani == nullptr || len < 12 || std::memcmp(ani, "RIFF", 4) != 0 || std::memcmp(ani + 8, "ACON", 4) != 0)
		return false;
	size_t end = (size_t)rd32(ani + 4) + 8;
	if (end > len)
		end = len;
	out.clear();
	out.reserve(len * 4);
	out.insert(out.end(), ani, ani + 12);
	int frames = 0;
	std::vector<uint8_t> newCur;
	size_t pos = 12;
	while (pos + 8 <= end)
	{
		const uint32_t chunkSize = rd32(ani + pos + 4);
		if (chunkSize > end - pos - 8)
			return false;
		const uint8_t* data = ani + pos + 8;
		const size_t padded = (size_t)chunkSize + (chunkSize & 1);
		if (std::memcmp(ani + pos, "LIST", 4) == 0 && chunkSize >= 4 && std::memcmp(data, "fram", 4) == 0)
		{
			const size_t listStart = out.size();
			out.insert(out.end(), ani + pos, ani + pos + 12);	// "LIST" size "fram"
			size_t p2 = 4;
			while (p2 + 8 <= chunkSize)
			{
				const uint32_t subSize = rd32(data + p2 + 4);
				if (subSize > chunkSize - p2 - 8)
					return false;
				const uint8_t* sub = data + p2 + 8;
				if (std::memcmp(data + p2, "icon", 4) == 0)
				{
					if (!RemasterSharpCursor_UpscaleCur(sub, subSize, size, newCur))
						return false;
					uint8_t head[8] = { 'i', 'c', 'o', 'n' };
					wr32(head + 4, (uint32_t)newCur.size());
					out.insert(out.end(), head, head + 8);
					out.insert(out.end(), newCur.begin(), newCur.end());
					if (newCur.size() & 1)
						out.push_back(0);
					++frames;
				}
				else
				{
					out.insert(out.end(), data + p2, data + p2 + 8 + subSize);
					if (subSize & 1)
						out.push_back(0);
				}
				p2 += 8 + (size_t)subSize + (subSize & 1);
			}
			wr32(&out[listStart + 4], (uint32_t)(out.size() - listStart - 8));
		}
		else
		{
			const size_t take = (pos + 8 + padded <= end) ? 8 + padded : 8 + (size_t)chunkSize;
			out.insert(out.end(), ani + pos, ani + pos + take);
			if (take & 1)
				out.push_back(0);
		}
		pos += 8 + padded;
	}
	if (frames == 0)
		return false;
	wr32(&out[4], (uint32_t)(out.size() - 8));
	if (framesOut)
		*framesOut = frames;
	return true;
}
