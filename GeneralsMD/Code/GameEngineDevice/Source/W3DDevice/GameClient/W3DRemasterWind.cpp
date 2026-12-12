// Zero Hour Remastered (wind, switches RemasterWind / RemasterWindStrength): the shared client wind. See W3DRemasterWind.h
// and W3DRemasterWindMath.h. DRAWING ONLY: reads the map name, the game's frame-time step and the trim level; writes nothing
// the game logic reads; no random numbers.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "Common/FramePacer.h"
#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "GameClient/GameClient.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"
#include "W3DDevice/GameClient/W3DRemasterWind.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	int s_percent = 50;
	ZhrWind::Params s_params = ZhrWind::makeParams("", 50);
	uint32_t s_mapHash = 0;
	bool s_mapKnown = false;
	const char* s_mapPtr = nullptr;	///< TheGlobalData->m_mapName's text when last looked at
	float s_time = 0.0f;
	UnsignedInt s_lastFrame = 0xffffffffu;
	float s_weight = 1.0f;
	const int kTrimLevelOff = 3;	///< RemasterAutoTrim level from which the wind look is left out

	/// "-name value" from the process command line (so the switch needs no entry in the game's own argument table).
	bool commandLineValue(const char* name, char* out, size_t outSize)
	{
		const char* cl = GetCommandLineA();
		if (cl == nullptr)
			return false;
		const size_t n = strlen(name);
		for (const char* p = cl; *p != 0; ++p)
		{
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t'))
			{
				p += n;
				while (*p == ' ' || *p == '\t')
					++p;
				size_t i = 0;
				for (; *p != 0 && *p != ' ' && *p != '\t' && i + 1 < outSize; ++p)
					out[i++] = *p;
				out[i] = 0;
				return i > 0;
			}
		}
		return false;
	}

	bool isOnWord(const char* s) { return _stricmp(s, "on") == 0 || _stricmp(s, "1") == 0 || _stricmp(s, "yes") == 0; }
	bool isOffWord(const char* s) { return _stricmp(s, "off") == 0 || _stricmp(s, "0") == 0 || _stricmp(s, "no") == 0; }

	int parsePercent(const char* s, int fallback)
	{
		if (s == nullptr || *s == 0)
			return fallback;
		char* end = nullptr;
		const long v = strtol(s, &end, 10);
		if (end == s)
			return fallback;
		return v < 0 ? 0 : (v > 100 ? 100 : (int)v);
	}

	void resolve()
	{
		int mode = 0;
		int percent = 50;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterWind");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
			it = pref.find("RemasterWindStrength");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				percent = parsePercent(v.str(), 50);
			}
		}
		char word[32];
		if (commandLineValue("-remasterWind", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWind: unknown -remasterWind '%s' (known: on, off); the Options.ini value is used", word);
		}
		if (commandLineValue("-remasterWindStrength", word, sizeof(word)))
			percent = parsePercent(word, percent);
		if (TheGlobalData->m_headless)
			mode = 0;
		s_mode = mode;
		s_percent = percent;
		if (mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWind: on, strength %d%% (one client wind per map: trees lean and flutter in rolling gusts; drawing only)", percent);
	}

	/// Once per drawn frame: follow the map, advance the clock, glide the trim weight.
	void refresh()
	{
		if (TheGameClient == nullptr || TheGlobalData == nullptr)
			return;
		const UnsignedInt frame = TheGameClient->getFrame();
		const char* mapName = TheGlobalData->m_mapName.str();
		if (frame == s_lastFrame && mapName == s_mapPtr)
			return;
		s_mapPtr = mapName;
		const uint32_t h = ZhrWind::nameHash(mapName);
		if (!s_mapKnown || h != s_mapHash)
		{
			s_mapKnown = true;
			s_mapHash = h;
			s_params = ZhrWind::makeParams(mapName, s_percent);
			if (mapName != nullptr && *mapName != 0)
			{
				float deg = atan2f(s_params.dirY, s_params.dirX) * 57.29578f;
				if (deg < 0.0f)
					deg += 360.0f;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWind: map '%s': the wind blows toward %.0f degrees, map strength %.2f x slider %d%% = %.2f",
					mapName, deg, s_params.mapBase, s_percent, s_params.strength);
			}
		}

		if (frame == s_lastFrame)
			return;	// only the map name was looked at again (a new map loads within one client frame)
		const bool first = s_lastFrame == 0xffffffffu;
		s_lastFrame = frame;

		const float dt = (TheFramePacer != nullptr && !first) ? (float)TheFramePacer->getLogicTimeStepSeconds() : 0.0f;
		if (dt > 0.0f && dt < 1.0f)
		{
			s_time += dt;
			if (s_time > 100000.0f)
				s_time -= 100000.0f;	// keep float precision (the look has no long period worth keeping)
		}

		const float target = W3DRemaster_AutoTrimLevel() >= kTrimLevelOff ? 0.0f : 1.0f;
		const float step = (dt > 0.0f ? dt : 1.0f / 60.0f) * 0.5f;	// ~2 s from one end to the other
		if (s_weight < target)
			s_weight = (s_weight + step > target) ? target : s_weight + step;
		else if (s_weight > target)
			s_weight = (s_weight - step < target) ? target : s_weight - step;
	}
}

bool W3DRemasterWind_On()
{
	if (s_mode < 0)
	{
		if (TheGlobalData == nullptr)
			return false;
		resolve();
	}
	return s_mode == 1;
}

int W3DRemasterWind_StrengthPercent()
{
	W3DRemasterWind_On();
	return s_percent;
}

float W3DRemasterWind_Weight()
{
	if (!W3DRemasterWind_On())
		return 0.0f;
	refresh();
	return s_weight;
}

float W3DRemasterWind_Time()
{
	W3DRemasterWind_On();
	refresh();
	return s_time;
}

const ZhrWind::Params& W3DRemasterWind_Params()
{
	W3DRemasterWind_On();
	refresh();
	return s_params;
}

ZhrWind::Sample W3DRemasterWind_Sample(float x, float y)
{
	W3DRemasterWind_On();
	refresh();
	return ZhrWind::sample(s_params, x, y, s_time);
}
