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

// dncore track (RemasterDayNight): the day and night cycle's render-side clock and switches. See W3DRemasterDayNight.h,
// W3DRemasterDayNightShape.h (the pure shape) and tracks\daynight-api.md.
// DRAWING ONLY: reads TheGlobalData's map time of day and map name once per game (read only), the pause state; writes nothing back;
// no random generator.

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <mmsystem.h>

#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "GameClient/Shell.h"
#include "GameLogic/GameLogic.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/W3DRemasterDayNight.h"
#include "W3DDevice/GameClient/W3DRemasterDayNightShape.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	bool s_log = false;
	int s_lengthMin = 40;
	int s_darkness = 0;
	double s_speed = 1.0;	///< testing aid -remasterDayNightSpeed (1..1000)
	float s_fixedPhase = -1.0f;	///< testing aid -remasterDayNightPhase 0..1 (below 0 = the clock runs)
	float s_offset = 0.0f;	///< testing aid -remasterDayNightOffset: added to the start phase
	double s_framesPerCycle = 0.0;	///< testing aid -remasterDayNightFrames: a full cycle every N logic frames (repeatable pictures; read only)

	double s_elapsed = 0.0;	///< seconds of drawn, unpaused game since the start (times the speed)
	DWORD s_lastTick = 0;
	bool s_haveTick = false;
	UnsignedInt s_lastLogicFrame = 0;
	AsciiString s_lastMap;	///< the map the clock runs for (the shell map and the match's map are told apart by name, not only by frame)
	bool s_lastShellGame = false;
	float s_start = 0.52f;
	bool s_active = false;
	int s_logBucket = -1;
	int s_gameLogged = 0;

	bool commandLineValue(const char* name, char* out, size_t outSize)
	{
		const char* cl = GetCommandLineA();
		if (cl == nullptr)
			return false;
		const size_t n = strlen(name);
		for (const char* p = cl; *p != 0; ++p)
		{
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t' || p[-1] == '"') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t'))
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
	bool isOnWord(const char* s) { return _stricmp(s, "on") == 0 || _stricmp(s, "1") == 0 || _stricmp(s, "yes") == 0 || _stricmp(s, "log") == 0; }
	bool isOffWord(const char* s) { return _stricmp(s, "off") == 0 || _stricmp(s, "0") == 0 || _stricmp(s, "no") == 0; }
	int parseDarkness(const char* s, int fallback)
	{
		if (_stricmp(s, "light") == 0)
			return 0;
		if (_stricmp(s, "normal") == 0)
			return 1;
		return fallback;
	}

	void resolve()
	{
		int mode = 0;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterDayNight");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
			it = pref.find("RemasterDayNightLength");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				s_lengthMin = W3DRemaster_DayNightLengthMinutes(atoi(v.str()));
			}
			it = pref.find("RemasterNightDarkness");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				s_darkness = parseDarkness(v.str(), 0);
			}
		}
		char word[32];
		if (commandLineValue("-remasterDayNight", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDayNight: unknown -remasterDayNight '%s' (known: on, off, log); the Options.ini value is used", word);
			s_log = _stricmp(word, "log") == 0;
		}
		if (commandLineValue("-remasterDayNightLength", word, sizeof(word)))
			s_lengthMin = W3DRemaster_DayNightLengthMinutes(atoi(word));
		if (commandLineValue("-remasterNightDarkness", word, sizeof(word)))
			s_darkness = parseDarkness(word, s_darkness);
		if (commandLineValue("-remasterDayNightSpeed", word, sizeof(word)))
		{
			const double v = atof(word);
			s_speed = v >= 1.0 && v <= 1000.0 ? v : 1.0;
		}
		if (commandLineValue("-remasterDayNightPhase", word, sizeof(word)))
		{
			const double v = atof(word);
			s_fixedPhase = v >= 0.0 && v <= 1.0 ? (float)v : -1.0f;
		}
		if (commandLineValue("-remasterDayNightFrames", word, sizeof(word)))
		{
			const double v = atof(word);
			s_framesPerCycle = v >= 300.0 && v <= 1.0e7 ? v : 0.0;
		}
		if (commandLineValue("-remasterDayNightOffset", word, sizeof(word)))
		{
			const double v = atof(word);
			s_offset = v >= -1.0 && v <= 1.0 ? (float)v : 0.0f;
		}
		if (TheGlobalData != nullptr && TheGlobalData->m_headless)
			mode = 0;
		s_mode = mode;
		if (mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDayNight: on (full cycle %d min, night %s%s; drawing only, its own clock)", s_lengthMin,
				s_darkness ? "Normal" : "Light", s_log ? ", log" : "");
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDayNight: off");
	}
} // namespace

bool W3DRemaster_DayNightOn()
{
	if (s_mode < 0)
		resolve();
	return s_mode == 1;
}

void W3DRemaster_DayNightTick()
{
	s_active = false;
	if (!W3DRemaster_DayNightOn())
		return;
	// the shell map behind the menus runs the cycle like every map (user 2026-12-16); nothing while no map is loaded
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || TheGlobalData == nullptr || TheTerrainRenderObject == nullptr)
	{
		s_haveTick = false;
		return;
	}
	const DWORD now = timeGetTime();
	const UnsignedInt frame = TheGameLogic->getFrame();	// read only: a smaller frame than last time = a new game
	const bool shellGame = TheGameLogic->isInShellGame();
	const bool otherMap = shellGame != s_lastShellGame || TheGlobalData->m_mapName != s_lastMap;	// shell map <-> match: a new game
	s_lastShellGame = shellGame;
	s_lastMap = TheGlobalData->m_mapName;
	if (!s_haveTick || frame < s_lastLogicFrame || s_gameLogged == 0 || otherMap)
	{
		if (!s_haveTick && frame >= s_lastLogicFrame && s_gameLogged != 0 && !otherMap)
		{
			// back from the menus in the same game (a pause menu or a shell trip): keep the clock
		}
		else
		{
			s_elapsed = 0.0;
			s_start = W3DRemaster_DayNightWrap(W3DRemaster_DayNightStartPhase((int)TheGlobalData->m_timeOfDay) + s_offset);
			s_logBucket = -1;
			++s_gameLogged;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDayNight: game start: map time of day %d -> start phase %.3f%s, speed x%.0f", (int)TheGlobalData->m_timeOfDay,
				(double)s_start, s_fixedPhase >= 0.0f ? " (fixed phase for testing)" : "", s_speed);
		}
		s_lastTick = now;
		s_haveTick = true;
	}
	s_lastLogicFrame = frame;
	double dt = (double)(DWORD)(now - s_lastTick) * 0.001;
	s_lastTick = now;
	if (dt > 0.25)
		dt = 0.25;	// a hitch or a long load: the light never jumps
	if (!TheGameLogic->isGamePaused())
		s_elapsed += dt * s_speed;
	s_active = true;
	if (s_log)
	{
		const int bucket = (int)(W3DRemaster_DayNightPhase() * 20.0f);
		if (bucket != s_logBucket)
		{
			s_logBucket = bucket;
			float m[3];
			W3DRemaster_DayNightMultiply(m);
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDayNight: phase %.3f night %.2f multiply %.2f %.2f %.2f (elapsed %.0f s)", (double)W3DRemaster_DayNightPhase(),
				(double)W3DRemaster_DayNightNight(), (double)m[0], (double)m[1], (double)m[2], s_elapsed);
		}
	}
}

bool W3DRemaster_DayNightActive()
{
	return s_active;
}

float W3DRemaster_DayNightPhase()
{
	if (s_fixedPhase >= 0.0f)
		return s_fixedPhase;
	if (s_framesPerCycle > 0.0)
		return W3DRemaster_DayNightWrap(s_start + (float)fmod((double)s_lastLogicFrame / s_framesPerCycle, 1.0));
	const double cycle = (double)s_lengthMin * 60.0;
	return W3DRemaster_DayNightWrap(s_start + (float)fmod(s_elapsed / cycle, 1.0));
}

float W3DRemaster_DayNightStartPhase()
{
	return s_start;
}

float W3DRemaster_DayNightNight()
{
	return s_active ? W3DRemaster_DayNightNightFactor(W3DRemaster_DayNightPhase()) : 0.0f;
}

int W3DRemaster_DayNightDarkness()
{
	return s_darkness;
}

void W3DRemaster_DayNightMultiply(float out[3])
{
	if (!s_active)
	{
		out[0] = out[1] = out[2] = 1.0f;
		return;
	}
	W3DRemaster_DayNightMultiply(W3DRemaster_DayNightPhase(), s_start, s_darkness, out);
}

float W3DRemaster_DayNightBalance()
{
	return s_active ? W3DRemaster_DayNightBalance(W3DRemaster_DayNightPhase(), s_start, s_darkness) : 0.0f;
}

void W3DRemaster_DayNightSunTowards(const float classic[3], float out[3])
{
	if (!s_active)
	{
		out[0] = classic[0];
		out[1] = classic[1];
		out[2] = classic[2];
		return;
	}
	W3DRemaster_DayNightSunTowards(W3DRemaster_DayNightPhase(), s_start, classic, out);
}
