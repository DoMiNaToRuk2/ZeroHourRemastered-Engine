/*
**	0 Hour Remastered: rain (RemasterRain = 0 off / 1 some maps / 2 always). Which maps get rain - a pure function of the
**	map's NAME (no game state, no random numbers), so the same map always gets the same weather, on every PC and every run.
**	Header-only so the offline self-test (scratchpad rain_selftest.cpp) checks exactly the code the game runs.
**	Drawing only: nothing here is read by the game logic.
*/
#pragma once

#include <string.h>
#include <ctype.h>

namespace ZHRRain
{
	/// The map's base name in lower case: "Maps\Tournament Desert\Tournament Desert.map" -> "tournament desert".
	inline void baseName(const char* path, char* out, size_t outSize)
	{
		if (outSize == 0)
			return;
		out[0] = 0;
		if (path == nullptr)
			return;
		const char* start = path;
		for (const char* p = path; *p; ++p)
			if (*p == '\\' || *p == '/')
				start = p + 1;
		size_t n = 0;
		for (const char* p = start; *p && n + 1 < outSize; ++p)
			out[n++] = (char)tolower((unsigned char)*p);
		out[n] = 0;
		if (n >= 4 && strcmp(out + n - 4, ".map") == 0)
			out[n - 4] = 0;
	}

	/// FNV-1a 32-bit of the lower-case base name.
	inline unsigned int nameHash(const char* lowerBase)
	{
		unsigned int h = 2166136261u;
		for (const char* p = lowerBase; *p; ++p)
		{
			h ^= (unsigned char)*p;
			h *= 16777619u;
		}
		return h;
	}

	inline bool containsAny(const char* s, const char* const* words)
	{
		for (int i = 0; words[i]; ++i)
			if (strstr(s, words[i]))
				return true;
		return false;
	}

	/// Snow / winter maps by name (the game's own snow switch, TheWeatherSetting's SnowEnabled, is checked as well in the game).
	inline bool looksWintry(const char* lowerBase)
	{
		static const char* const words[] = { "winter", "snow", "frost", "frozen", "arctic", "tundra", "alpine", "avalanche",
			"whiteout", "blizzard", "glacier", "polar", "cold", "bear town", "lights out", "everglades", "floodedplains", "rocky rampage",
			"winding river", "md_usa03", "md_chi05", "gc_chinaboss", "gc_laser", nullptr };
		return containsAny(lowerBase, words);
	}

	/// Desert-looking maps by name: rain there would look wrong.
	inline bool looksDesert(const char* lowerBase)
	{
		static const char* const words[] = { "desert", "oasis", "sand", "dune", "dust", "scorch", "cairo", "badland", "barren",
			"death valley", "red rock", "wasteland", "sahara", "arid", "mesa", "canyon", "egypt", "fallen empire", "final crusade",
			"twilight flame", "killing fields", "dogsofwar", "flash fire", "hostile dawn", "md_gla", "gc_demolition", "gc_stealth",
			"gc_tank", "gc_chem", "gc_superweapons", "gc_air", "gc_nuke", "usa05_endsconflict", "md_usa05", "md_usa06", "md_chi02",
			"md_chi04", "md_usa01", nullptr };
		return containsAny(lowerBase, words);
	}

	/// Test maps never get rain. (The shell map behind the menus is a map like any other since 2026-12-16 - user: every map
	/// including the shell map gets everything set by the launcher - so it is no longer on this list.)
	inline bool isShellOrTest(const char* lowerBase)
	{
		static const char* const words[] = { "unittest", "bug_", "_art review", nullptr };
		return lowerBase[0] == 0 || containsAny(lowerBase, words);
	}

	enum Why { RAIN_OFF_SWITCH = 0, RAIN_OFF_SHELL, RAIN_OFF_SNOW, RAIN_OFF_DESERT, RAIN_OFF_HASH, RAIN_ON_SOME, RAIN_ON_ALWAYS };

	/// mode: 0 off, 1 some maps (about 1 in 3 of the maps that are neither snowy nor desert, by the name's hash), 2 always
	/// (except snow maps). gameSnow = the map's own SnowEnabled. Returns true when the map gets rain; why says the reason.
	inline bool pick(int mode, const char* mapPath, bool gameSnow, Why* why = nullptr)
	{
		char b[260];
		baseName(mapPath, b, sizeof(b));
		Why w;
		if (mode <= 0)
			w = RAIN_OFF_SWITCH;
		else if (isShellOrTest(b))
			w = RAIN_OFF_SHELL;
		else if (gameSnow || looksWintry(b))
			w = RAIN_OFF_SNOW;
		else if (mode >= 2)
			w = RAIN_ON_ALWAYS;
		else if (looksDesert(b))
			w = RAIN_OFF_DESERT;
		else
			w = ((nameHash(b) >> 7) % 3u) == 0u ? RAIN_ON_SOME : RAIN_OFF_HASH;
		if (why)
			*why = w;
		return w == RAIN_ON_SOME || w == RAIN_ON_ALWAYS;
	}

	inline const char* whyText(Why w)
	{
		switch (w)
		{
			case RAIN_OFF_SWITCH: return "off (RemasterRain = 0)";
			case RAIN_OFF_SHELL: return "off (test map)";
			case RAIN_OFF_SNOW: return "off (snow / winter map)";
			case RAIN_OFF_DESERT: return "off (desert-looking map)";
			case RAIN_OFF_HASH: return "off (not picked: the map name's hash)";
			case RAIN_ON_SOME: return "RAIN (picked by the map name's hash)";
			case RAIN_ON_ALWAYS: return "RAIN (RemasterRain = 2, always)";
		}
		return "?";
	}

	/// Small integer hash for the drops (Wang-style mix): no random number generator is touched.
	inline unsigned int mix(unsigned int x)
	{
		x ^= x >> 16; x *= 0x7feb352dU;
		x ^= x >> 15; x *= 0x846ca68bU;
		x ^= x >> 16;
		return x;
	}
	inline float unit(unsigned int x) { return (float)(mix(x) & 0xFFFFFFu) / 16777216.0f; }

	/// Positive wrap of v into [lo, lo + size): drops stay fixed in the world while the box follows the camera.
	inline float wrapInto(float v, float lo, float size)
	{
		float r = (v - lo) / size;
		r = r - (float)(long long)r;
		if (r < 0.0f)
			r += 1.0f;
		return lo + r * size;
	}

	/// The overcast look for the map's light: night maps are darkened much less (they are dark already) so the game stays
	/// readable. brightness = the luminance of the sun's diffuse + ambient (0..~2). Outputs the multiply colour of the
	/// whole world (the overcast) and of the ground (wet ground, near / far = bottom / top of the screen).
	struct Look
	{
		float overcast[3];	///< multiply of the 3D world (darker, cooler)
		float lift;			///< a tiny lift added after it (softer contrast; shadows less hard)
		float wetNear[3];	///< multiply of the ground at the bottom of the screen (wet ground: darker)
		float wetFar[3];	///< towards the top of the screen: lighter and cooler, the sky's sheen on wet ground (x2 modulate: 0.5 = unchanged)
		float streak[3];	///< the rain streaks' colour (lit by the map's light)
		float streakAlpha;	///< the near layer's alpha (others less)
	};

	inline void look(float brightness, bool night, Look& out)
	{
		float k = night ? 0.35f : 1.0f;	// how much of the day-time grade a night map gets
		if (brightness < 0.6f)
			k *= 0.6f + 0.4f * (brightness / 0.6f);
		const float base[3] = { 0.84f, 0.87f, 0.93f };
		for (int i = 0; i < 3; ++i)
			out.overcast[i] = 1.0f - (1.0f - base[i]) * k;
		out.lift = 0.018f * k;
		const float wn[3] = { 0.86f, 0.87f, 0.89f };
		const float wf[3] = { 0.97f, 1.00f, 1.07f };
		for (int i = 0; i < 3; ++i)
		{
			out.wetNear[i] = 0.5f * (1.0f - (1.0f - wn[i]) * k);
			out.wetFar[i] = 0.5f * (1.0f + (wf[i] - 1.0f) * k);
		}
		float s = 0.35f + 0.45f * (brightness > 1.2f ? 1.2f : brightness);
		if (night)
			s *= 0.75f;
		out.streak[0] = s * 0.86f;
		out.streak[1] = s * 0.90f;
		out.streak[2] = s * 0.98f;
		out.streakAlpha = night ? 0.30f : 0.36f;
	}
}
