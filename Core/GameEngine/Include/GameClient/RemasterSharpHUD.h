// Zero Hour Remastered (RemasterSharpHUD): the sums behind the sharp on-unit markers - health bars, rank chevrons,
// passenger pips and ammo pips. Drawing only; game logic never includes this file.
//
//   Options.ini  RemasterSharpHUD = On | Off   (Off when missing)            -remasterSharpHUD on|off overrides
//                RemasterHUDScale = 50..300    (percent, 100 when missing)   -remasterHUDScale <percent> overrides
//
// The classic game draws these markers at a fixed size in screen pixels (a health bar is 3 pixels tall, a rank chevron
// 5 pixels wide), so at 1440p and 4K they become tiny. With the switch on, every marker grows with the screen height
// (1080 lines = the classic size) times RemasterHUDScale, and is drawn exactly for that size:
//   - health bars as clean whole-pixel rectangles (same colours, same border + fill);
//   - chevrons and pips from our own redraw of the classic shapes, painted by the code below for the exact pixel size
//     (same shapes and colours, smooth edges), so nothing is stretched or blurred.
// At a marker scale of exactly 1 (1080p at 100%) the classic drawing is used as it is.
//
// Everything here is plain C++ with no engine types, so the offline self-test can build it on its own.
#pragma once

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace RemasterSharpHUD
{

const int SCALE_MIN_PERCENT = 50;
const int SCALE_MAX_PERCENT = 300;
const int SCALE_DEFAULT_PERCENT = 100;
const int BASELINE_LINES = 1080;	// the screen height where the classic marker sizes are kept

/// "On"/"Off" (any case, also 1/0, yes/no). Returns fallback for anything else.
inline bool parseOnOff(const char* text, bool fallback)
{
	if (text == nullptr)
		return fallback;
	while (*text == ' ' || *text == '\t')
		++text;
	char word[8];
	size_t n = 0;
	while (text[n] != 0 && text[n] != ' ' && text[n] != '\t' && text[n] != '\r' && text[n] != '\n' && n < sizeof(word) - 1)
	{
		char c = text[n];
		word[n] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
		++n;
	}
	word[n] = 0;
	if (strcmp(word, "on") == 0 || strcmp(word, "1") == 0 || strcmp(word, "yes") == 0)
		return true;
	if (strcmp(word, "off") == 0 || strcmp(word, "0") == 0 || strcmp(word, "no") == 0)
		return false;
	return fallback;
}

/// RemasterHUDScale as written -> percent. Missing or unreadable = fallback; too small / too large = the nearest limit.
inline int parseScalePercent(const char* text, int fallback = SCALE_DEFAULT_PERCENT)
{
	if (text == nullptr)
		return fallback;
	while (*text == ' ' || *text == '\t')
		++text;
	if (*text < '0' || *text > '9')
		return fallback;
	long value = 0;
	int digits = 0;
	while (*text >= '0' && *text <= '9' && digits < 6)
	{
		value = value * 10 + (*text - '0');
		++text;
		++digits;
	}
	if (*text == '%')
		++text;
	while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n')
		++text;
	if (*text != 0)
		return fallback;
	if (value < SCALE_MIN_PERCENT)
		return SCALE_MIN_PERCENT;
	if (value > SCALE_MAX_PERCENT)
		return SCALE_MAX_PERCENT;
	return (int)value;
}

/// How much larger than classic the on-unit markers are drawn. 1 = classic. The screen part never goes below 1
/// (a small window keeps the classic size); the percent then scales that freely.
inline float markerScale(bool on, int displayLines, int percent)
{
	if (!on)
		return 1.0f;
	float fromScreen = (float)displayLines / (float)BASELINE_LINES;
	if (fromScreen < 1.0f)
		fromScreen = 1.0f;
	if (percent < SCALE_MIN_PERCENT)
		percent = SCALE_MIN_PERCENT;
	if (percent > SCALE_MAX_PERCENT)
		percent = SCALE_MAX_PERCENT;
	float s = fromScreen * (float)percent / 100.0f;
	if (s < 0.5f)
		s = 0.5f;
	if (s > 8.0f)
		s = 8.0f;
	return s;
}

/// True when the sharp drawing replaces the classic one (the scale is not 1).
inline bool isActive(float scale)
{
	return fabsf(scale - 1.0f) > 0.01f;
}

/// A classic pixel length at the marker scale, in whole pixels (never 0 for a positive length).
inline int px(float classicPixels, float scale)
{
	int v = (int)floorf(classicPixels * scale + 0.5f);
	if (classicPixels > 0.0f && v < 1)
		v = 1;
	return v;
}

/// The health bar: outer box, border thickness and the filled part. All whole pixels.
struct BarLayout
{
	int x, y, width, height;	// outer box
	int border;					// border thickness
	int fillX, fillY, fillWidth, fillHeight;	// the coloured health part (fillWidth may be 0)
};

/// classicWidth = the classic bar width in pixels (already divided by the zoom). The classic bar is 3 pixels tall: a
/// 1 pixel border round a 1 pixel fill, its left edge at centre - 0.45 width, vertically centred. Same proportions here.
inline BarLayout barInBox(int x, int y, int width, int height, float scale, float healthRatio)
{
	BarLayout b;
	b.x = x;
	b.y = y;
	b.width = width;
	b.height = height;
	b.border = (int)floorf(scale + 0.25f);
	if (b.border < 1)
		b.border = 1;
	while (b.border > 1 && b.height - 2 * b.border < 1)
		--b.border;
	if (healthRatio < 0.0f)
		healthRatio = 0.0f;
	if (healthRatio > 1.0f)
		healthRatio = 1.0f;
	const int inner = b.width - 2 * b.border;
	b.fillX = b.x + b.border;
	b.fillY = b.y + b.border;
	b.fillWidth = inner > 0 ? (int)((float)inner * healthRatio) : 0;	// truncates like the classic bar
	b.fillHeight = b.height - 2 * b.border;
	if (b.fillHeight < 0)
		b.fillHeight = 0;
	return b;
}

inline BarLayout barLayout(int centreX, int centreY, float classicWidth, float scale, float healthRatio)
{
	const int width = px(classicWidth, scale);
	int height = px(3.0f, scale);
	if (height < 3)
		height = 3;
	const int x = (int)floorf((float)centreX - (float)width * 0.45f + 0.5f);
	const int y = (int)floorf((float)centreY - (float)height * 0.5f + 0.5f);
	return barInBox(x, y, width, height, scale, healthRatio);
}

/// An open box (the drag-select rectangle) as four whole-pixel strips that never overlap, so a see-through colour is
/// not doubled in the corners. The line is centred on the box edge like the classic line; thickness in pixels.
struct FrameRects
{
	int count;				// 1 (the box is too small to be hollow) or 4
	int x[4], y[4], width[4], height[4];	// top, bottom, left, right
};

inline FrameRects frameRects(int x0, int y0, int x1, int y1, int thickness)
{
	if (x1 < x0) { const int t = x0; x0 = x1; x1 = t; }
	if (y1 < y0) { const int t = y0; y0 = y1; y1 = t; }
	if (thickness < 1)
		thickness = 1;
	const int before = thickness / 2;
	const int ox0 = x0 - before, oy0 = y0 - before;
	const int ox1 = x1 - before + thickness, oy1 = y1 - before + thickness;
	FrameRects f;
	if (ox1 - ox0 <= 2 * thickness || oy1 - oy0 <= 2 * thickness)
	{
		f.count = 1;
		f.x[0] = ox0; f.y[0] = oy0; f.width[0] = ox1 - ox0; f.height[0] = oy1 - oy0;
		for (int i = 1; i < 4; ++i) { f.x[i] = f.y[i] = f.width[i] = f.height[i] = 0; }
		return f;
	}
	f.count = 4;
	f.x[0] = ox0; f.y[0] = oy0; f.width[0] = ox1 - ox0; f.height[0] = thickness;
	f.x[1] = ox0; f.y[1] = oy1 - thickness; f.width[1] = ox1 - ox0; f.height[1] = thickness;
	f.x[2] = ox0; f.y[2] = oy0 + thickness; f.width[2] = thickness; f.height[2] = oy1 - oy0 - 2 * thickness;
	f.x[3] = ox1 - thickness; f.y[3] = oy0 + thickness; f.width[3] = thickness; f.height[3] = oy1 - oy0 - 2 * thickness;
	return f;
}

// ------------------------------------------------------------------------------------------------------------------
// Our redraw of the classic marker pictures. Each one is described as a shape in "classic pixels" (the size the
// classic picture has), then painted for any pixel size with smooth edges.
// ------------------------------------------------------------------------------------------------------------------
enum Marker
{
	MARKER_VETERAN = 0,		// one chevron   (classic SCVeter1, 5 x 5)
	MARKER_ELITE,			// two chevrons  (classic SCVeter2, 5 x 8)
	MARKER_HEROIC,			// three chevrons (classic SCVeter3, 5 x 11)
	MARKER_PIP_FULL,		// passenger pip, white so the game can tint it green / blue (classic SCPPipFull, 5 x 12)
	MARKER_PIP_EMPTY,		// empty passenger slot (classic SCPPipEmpty, 5 x 12)
	MARKER_AMMO_FULL,		// loaded ammo pip (classic SCPAmmoFull, 5 x 10)
	MARKER_AMMO_EMPTY,		// spent ammo pip (classic SCPAmmoEmpty, 5 x 10)
	MARKER_COUNT
};

inline int markerClassicWidth(int /*marker*/) { return 5; }
inline int markerClassicHeight(int marker)
{
	switch (marker)
	{
		case MARKER_VETERAN: return 5;
		case MARKER_ELITE: return 8;
		case MARKER_HEROIC: return 11;
		case MARKER_PIP_FULL: return 12;
		case MARKER_PIP_EMPTY: return 12;
		case MARKER_AMMO_FULL: return 10;
		case MARKER_AMMO_EMPTY: return 10;
		default: return 1;
	}
}

struct Rgba { float r, g, b, a; };

inline Rgba rgb(int r, int g, int b) { Rgba c = { r / 255.0f, g / 255.0f, b / 255.0f, 1.0f }; return c; }
inline Rgba clearColour() { Rgba c = { 0.0f, 0.0f, 0.0f, 0.0f }; return c; }
inline Rgba mix(const Rgba& a, const Rgba& b, float t)
{
	Rgba c = { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
	return c;
}

/// Inside a box whose corners are cut off at 45 degrees (cut = 0: square corner).
inline bool insideCutBox(float u, float v, float x0, float y0, float x1, float y1, float cutTop, float cutBottom)
{
	if (u < x0 || u >= x1 || v < y0 || v >= y1)
		return false;
	if (cutTop > 0.0f && ((u - x0) + (v - y0) < cutTop || (x1 - u) + (v - y0) < cutTop))
		return false;
	if (cutBottom > 0.0f && ((u - x0) + (y1 - v) < cutBottom || (x1 - u) + (y1 - v) < cutBottom))
		return false;
	return true;
}

/// A side colour and a centre colour per classic row; the colour runs smoothly from the side to the centre line.
struct ShadeRow { int sideR, sideG, sideB, centreR, centreG, centreB; };

inline Rgba shade(const ShadeRow* rows, int rowCount, float u, float v)
{
	int row = (int)floorf(v) - 1;	// the inside starts at classic row 1
	if (row < 0)
		row = 0;
	if (row >= rowCount)
		row = rowCount - 1;
	float t = 1.0f - fabsf(u - 2.5f);	// 1 on the centre line, 0 at the centre of the side columns
	if (t < 0.0f)
		t = 0.0f;
	const ShadeRow& s = rows[row];
	return mix(rgb(s.sideR, s.sideG, s.sideB), rgb(s.centreR, s.centreG, s.centreB), t);
}

/// The colour of a marker at the point (u, v), in classic pixels from its top left corner.
inline Rgba sampleMarker(int marker, float u, float v)
{
	switch (marker)
	{
		case MARKER_VETERAN:
		case MARKER_ELITE:
		case MARKER_HEROIC:
		{
			// stacked "^" stripes, each one classic pixel of yellow, of orange and of black
			const int stripes = marker - MARKER_VETERAN + 1;
			if (u < 0.0f || u >= 5.0f)
				return clearColour();
			const float d = v - fabsf(u - 2.5f);
			if (d < 0.0f || d >= 3.0f * (float)stripes)
				return clearColour();
			const float inStripe = d - 3.0f * floorf(d / 3.0f);
			if (inStripe < 1.0f)
				return rgb(0xF9, 0xF4, 0x00);
			if (inStripe < 2.0f)
				return rgb(0xEE, 0x89, 0x00);
			return rgb(0, 0, 0);
		}
		case MARKER_PIP_EMPTY:
		{
			if (insideCutBox(u, v, 1.0f, 1.0f, 4.0f, 11.0f, 1.5f, 1.5f))
				return rgb(0x73, 0x63, 0x57);
			if (insideCutBox(u, v, 0.0f, 0.0f, 5.0f, 12.0f, 1.5f, 1.5f))
				return rgb(0, 0, 0);
			return clearColour();
		}
		case MARKER_PIP_FULL:
		{
			// a small round-nosed slug, light in the middle, with a dark notch and a dark foot
			static const ShadeRow rows[10] =
			{
				{ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
				{ 0xCD, 0xCD, 0xCD, 0xFF, 0xFF, 0xFF },
				{ 0xCD, 0xCD, 0xCD, 0xFF, 0xFF, 0xFF },
				{ 0x81, 0x81, 0x81, 0xCD, 0xCD, 0xCD },
				{ 0xCD, 0xCD, 0xCD, 0x81, 0x81, 0x81 },
				{ 0xCD, 0xCD, 0xCD, 0xFF, 0xFF, 0xFF },
				{ 0xCD, 0xCD, 0xCD, 0xFF, 0xFF, 0xFF },
				{ 0xCD, 0xCD, 0xCD, 0xFF, 0xFF, 0xFF },
				{ 0x81, 0x81, 0x81, 0xCD, 0xCD, 0xCD },
				{ 0x81, 0x81, 0x81, 0x81, 0x81, 0x81 },
			};
			if (insideCutBox(u, v, 1.0f, 1.0f, 4.0f, 11.0f, 1.5f, 1.5f))
				return shade(rows, 10, u, v);
			return clearColour();
		}
		case MARKER_AMMO_EMPTY:
		{
			if (insideCutBox(u, v, 1.0f, 1.0f, 4.0f, 9.0f, 1.5f, 0.0f))
				return rgb(0x73, 0x62, 0x58);
			if (insideCutBox(u, v, 0.0f, 0.0f, 5.0f, 10.0f, 1.5f, 0.0f))
				return rgb(0, 0, 0);
			return clearColour();
		}
		case MARKER_AMMO_FULL:
		{
			// a shell: orange with a yellow shine down the middle, a black ring below the nose
			static const ShadeRow rows[8] =
			{
				{ 0xF7, 0x94, 0x1D, 0xF7, 0x94, 0x1D },
				{ 0xA3, 0x62, 0x09, 0xFF, 0xF2, 0x00 },
				{ 0xF7, 0x94, 0x1D, 0xFF, 0xF2, 0x00 },
				{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
				{ 0xF7, 0x94, 0x1D, 0xFF, 0xF2, 0x00 },
				{ 0xF7, 0x94, 0x1D, 0xFF, 0xF2, 0x00 },
				{ 0xF7, 0x94, 0x1D, 0xFF, 0xF2, 0x00 },
				{ 0xFB, 0xAF, 0x5D, 0xFF, 0xF2, 0x00 },
			};
			if (insideCutBox(u, v, 1.0f, 1.0f, 4.0f, 9.0f, 1.5f, 0.0f))
				return shade(rows, 8, u, v);
			if (insideCutBox(u, v, 0.0f, 0.0f, 5.0f, 10.0f, 1.5f, 0.0f))
				return rgb(0, 0, 0);
			return clearColour();
		}
		default:
			return clearColour();
	}
}

/// Paints one marker into pixelWidth x pixelHeight pixels (0xAARRGGBB, not premultiplied; rowPixels = pixels per row
/// of the target). Every pixel is the average of 6 x 6 points, so slanted edges come out smooth.
inline void paintMarker(int marker, int pixelWidth, int pixelHeight, unsigned int* out, int rowPixels)
{
	const int SUB = 6;
	const float classicW = (float)markerClassicWidth(marker);
	const float classicH = (float)markerClassicHeight(marker);
	for (int y = 0; y < pixelHeight; ++y)
	{
		for (int x = 0; x < pixelWidth; ++x)
		{
			float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
			for (int sy = 0; sy < SUB; ++sy)
			{
				const float v = ((float)y + ((float)sy + 0.5f) / (float)SUB) * classicH / (float)pixelHeight;
				for (int sx = 0; sx < SUB; ++sx)
				{
					const float u = ((float)x + ((float)sx + 0.5f) / (float)SUB) * classicW / (float)pixelWidth;
					const Rgba c = sampleMarker(marker, u, v);
					r += c.r * c.a;
					g += c.g * c.a;
					b += c.b * c.a;
					a += c.a;
				}
			}
			unsigned int pixel = 0;
			if (a > 0.0f)
			{
				const float inv = 1.0f / a;
				int ir = (int)(r * inv * 255.0f + 0.5f);
				int ig = (int)(g * inv * 255.0f + 0.5f);
				int ib = (int)(b * inv * 255.0f + 0.5f);
				int ia = (int)(a / (float)(SUB * SUB) * 255.0f + 0.5f);
				if (ir > 255) ir = 255;
				if (ig > 255) ig = 255;
				if (ib > 255) ib = 255;
				if (ia > 255) ia = 255;
				pixel = ((unsigned int)ia << 24) | ((unsigned int)ir << 16) | ((unsigned int)ig << 8) | (unsigned int)ib;
			}
			out[(size_t)y * (size_t)rowPixels + (size_t)x] = pixel;
		}
	}
}

/// Where each marker sits in the shared picture: all seven side by side, one clear pixel round each.
struct AtlasLayout
{
	int size;						// the picture is size x size pixels (a power of two)
	int x[MARKER_COUNT], y[MARKER_COUNT];
	int width[MARKER_COUNT], height[MARKER_COUNT];
};

inline AtlasLayout atlasLayout(float scale)
{
	AtlasLayout a;
	int cursor = 1;
	int tallest = 1;
	for (int m = 0; m < MARKER_COUNT; ++m)
	{
		a.width[m] = px((float)markerClassicWidth(m), scale);
		a.height[m] = px((float)markerClassicHeight(m), scale);
		a.x[m] = cursor;
		a.y[m] = 1;
		cursor += a.width[m] + 2;
		if (a.height[m] > tallest)
			tallest = a.height[m];
	}
	int need = cursor > tallest + 2 ? cursor : tallest + 2;
	a.size = 16;
	while (a.size < need)
		a.size *= 2;
	return a;
}

/// Paints the whole shared picture (layout.size x layout.size pixels, clear where there is no marker).
inline void paintAtlas(const AtlasLayout& layout, unsigned int* out)
{
	memset(out, 0, (size_t)layout.size * (size_t)layout.size * sizeof(unsigned int));
	for (int m = 0; m < MARKER_COUNT; ++m)
		paintMarker(m, layout.width[m], layout.height[m], out + (size_t)layout.y[m] * layout.size + layout.x[m], layout.size);
}

}	// namespace RemasterSharpHUD
