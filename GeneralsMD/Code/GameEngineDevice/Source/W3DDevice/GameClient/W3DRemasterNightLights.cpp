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

// 0 Hour Remastered (dnlights track): night lights - see W3DRemasterNightLights.h.
// DRAWING ONLY: read from client state; nothing is written back to the game; no GameLogicRandom (or any random generator).

#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <windows.h>

#include "Common/GlobalData.h"
#include "Common/ThingTemplate.h"
#include "Common/ObjectStatusTypes.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/Shell.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"
#include "W3DDevice/GameClient/W3DRemasterNightLights.h"
#include "W3DDevice/GameClient/W3DRemasterDayNight.h"	// dncore: the render-side clock's night amount (read only)
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

#if RTS_REMASTER_D3D11
#include "D3D8on11Ext.h"
#endif

namespace
{
	int s_test = -1;	///< -1 not read; 0 off; 1 from the map's time of day; 2 forced amount
	float s_testNight = 0.0f;
	bool s_log = false;
	bool s_off = false;	///< -remasterNightLights off: no night lights at all, also while the day and night cycle runs (testing aid: before / after)
	bool s_cycleGiven = false;	///< the day / night cycle called SetNight at least once
	float s_cycleNight = 0.0f;
	bool s_rendererOk = false;
	unsigned s_frames = 0, s_framesArmed = 0, s_mostLights = 0;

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

	void resolve()
	{
		s_test = 0;
		char word[64];
		if (commandLineValue("-remasterNightLights", word, sizeof(word)))
		{
			if (_stricmp(word, "on") == 0 || _stricmp(word, "log") == 0)
				s_test = 1;
			else if (_stricmp(word, "off") == 0)
			{
				s_test = 0;
				s_off = true;
			}
			else
			{
				char* end = nullptr;
				const double v = strtod(word, &end);
				if (end != word && v >= 0.0 && v <= 1.0)
				{
					s_test = 2;
					s_testNight = (float)v;
				}
				else
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNightLights: unknown -remasterNightLights '%s' (known: on, off, log, 0..1)", word);
			}
			s_log = _stricmp(word, "log") == 0;
		}
		if (TheGlobalData != nullptr && TheGlobalData->m_headless)
			s_test = 0;
		if (s_off)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNightLights: testing aid off (no night lights, also with the day and night cycle)");
		if (s_test != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNightLights: testing aid %s", s_test == 1 ? "on (the map's time of day)" : word);
	}

	float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
	float smooth(float a, float b, float x)
	{
		const float t = clamp01((x - a) / (b - a));
		return t * t * (3.0f - 2.0f * t);
	}

	/// A fixed hash of a world position (the same building gets the same value every frame and every game)
	float hashPos(float x, float y, unsigned salt)
	{
		unsigned h = (unsigned)(int)floorf(x * 0.5f) * 73856093u ^ (unsigned)(int)floorf(y * 0.5f) * 19349663u ^ salt * 83492791u;
		h ^= h >> 13;
		h *= 0x5bd1e995u;
		h ^= h >> 15;
		return (float)(h & 0xFFFFFFu) / 16777216.0f;
	}

	/// The night amount this frame (0 = none)
	float nightNow()
	{
		if (s_test < 0)
			resolve();
		if (W3DRemaster_DayNightActive())
			return W3DRemaster_DayNightNight();	// the day and night cycle (RemasterDayNight) owns the lights
		if (s_cycleGiven)
			return s_cycleNight;
		if (s_test == 2)
			return s_testNight;
		if (s_test == 1 && TheGlobalData != nullptr)
		{
			switch (TheGlobalData->m_timeOfDay)	// read only: the map's own time of day
			{
				case TIME_OF_DAY_NIGHT: return 1.0f;
				case TIME_OF_DAY_EVENING: return 0.6f;
				case TIME_OF_DAY_MORNING: return 0.25f;
				default: return 0.0f;
			}
		}
		return 0.0f;
	}

	bool nameHas(const char* name, const char* part)
	{
		const size_t n = strlen(part);
		for (const char* p = name; *p != 0; ++p)
			if (_strnicmp(p, part, n) == 0)
				return true;
		return false;
	}

	/// Street lamps and stadium lights (civilian props; the classic models only)
	bool isLamp(const char* name)
	{
		return nameHas(name, "StreetLamp") || nameHas(name, "StreetLight") || nameHas(name, "Lamppost") || nameHas(name, "StadiumLight");
	}

#if RTS_REMASTER_D3D11
	struct Cand
	{
		float dist2;
		int kind;	///< 0 civilian building (windows + pool), 1 base building (floodlight pool), 2 lamp (pool + glow)
		float x, y, z, angle, major, minor, height, on, damaged;
	};
	Cand s_cands[1024];

	/// dntune: what each template is, worked out once (the name tests and the kind-of checks were done for every drawable every
	/// frame). Keyed by the template's address; templates live for the whole run.
	enum { CLASS_NONE = 0, CLASS_STRUCTURE = 1, CLASS_LAMP = 2 };
	struct TemplateClass
	{
		const ThingTemplate* t;
		unsigned char cls, civilian, tech;
	};
	TemplateClass s_classes[2048];
	int s_classCount = 0;

	const TemplateClass* classOf(const ThingTemplate* t)
	{
		const unsigned mask = (unsigned)(sizeof(s_classes) / sizeof(s_classes[0])) - 1u;
		unsigned h = (unsigned)(((uintptr_t)t >> 4) * 2654435761u) & mask;
		for (unsigned probe = 0; probe <= mask; ++probe, h = (h + 1u) & mask)
		{
			TemplateClass& e = s_classes[h];
			if (e.t == t)
				return &e;
			if (e.t != nullptr)
				continue;
			if (s_classCount >= (int)mask)
				return nullptr;	// full (never in practice): treated as nothing to light
			const char* name = t->getName().str();
			const bool lamp = isLamp(name);
			e.t = t;
			e.cls = CLASS_NONE;
			if (lamp)
				e.cls = CLASS_LAMP;
			else if (t->isKindOf(KINDOF_STRUCTURE) && !t->isKindOf(KINDOF_BRIDGE) && !t->isKindOf(KINDOF_BRIDGE_TOWER) && !t->isKindOf(KINDOF_WALK_ON_TOP_OF_WALL)
				&& !t->isKindOf(KINDOF_LINEBUILD) && !t->isKindOf(KINDOF_PROP))
				e.cls = CLASS_STRUCTURE;
			e.civilian = (t->getDefaultOwningSide().compareNoCase("Civilian") == 0 || nameHas(name, "Civilian")) ? 1 : 0;
			e.tech = t->isKindOf(KINDOF_TECH_BUILDING) ? 1 : 0;
			++s_classCount;
			return &e;
		}
		return nullptr;
	}
#endif
}

void W3DRemasterNightLights_SetNight(float night)
{
	s_cycleGiven = true;
	s_cycleNight = clamp01(night != night ? 0.0f : night);
}

bool W3DRemasterNightLights_Active()
{
	if (s_test < 0)
		resolve();
	return !s_off && (W3DRemaster_DayNightActive() || s_cycleGiven || s_test != 0) && s_rendererOk;
}

void W3DRemasterNightLights_SceneBegin(IRemasterD3D11Ext* ext)
{
#if RTS_REMASTER_D3D11
	if (s_test < 0)
		resolve();
	if (ext == nullptr || s_off || (!s_cycleGiven && s_test == 0 && !W3DRemaster_DayNightActive()))
		return;
	s_rendererOk = ext->Version() >= 29u;
	if (!s_rendererOk || TheGameClient == nullptr || TheGameLogic == nullptr || !TheGameLogic->isInGame() || (TheShell != nullptr && TheShell->isShellActive())
		|| TheTacticalView == nullptr)
		return;
	const float night = nightNow();
	++s_frames;
	if (night <= 0.02f)
		return;

	// Candidates round the camera's look-at point (the renderer drops what is off the screen)
	const Coord3D& look = TheTacticalView->getPosition();
	const int cap = (int)(sizeof(s_cands) / sizeof(s_cands[0]));
	// dntune: RemasterAutoTrim steps the night lights down when the frame rate is low (level 1: no base floodlight pools;
	// 2: at most 96 lights; 3 and up: at most 48)
	const int trim = W3DRemaster_AutoTrimLevel();
	// dntune: the drawables are walked every 4th frame only (or at once when the camera moved 60+, the trim level changed; a new
	// game's map is at most 3 frames late); in between the last list (positions and values, no pointers) is reused - buildings do not move
	static int s_count = 0, s_age = 1000, s_trimSeen = -1;
	static float s_lookX = 0.0f, s_lookY = 0.0f;
	const float mx = look.x - s_lookX, my = look.y - s_lookY;
	const bool collect = ++s_age >= 4 || mx * mx + my * my > 60.0f * 60.0f || trim != s_trimSeen;
	int count = collect ? 0 : s_count;
	if (collect)
	{
	s_age = 0;
	s_trimSeen = trim;
	s_lookX = look.x;
	s_lookY = look.y;
	for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr && count < cap; d = d->getNextDrawable())
	{
		const ThingTemplate* t = d->getTemplate();
		if (t == nullptr)
			continue;
		// dntune: the cheap tests first (the template's class from the cache, the distance), the drawable's state after
		const TemplateClass* tc = classOf(t);
		if (tc == nullptr || tc->cls == CLASS_NONE)
			continue;
		const bool lamp = tc->cls == CLASS_LAMP;
		const Coord3D* p = d->getPosition();
		const float dx = p->x - look.x, dy = p->y - look.y;
		const float dist2 = dx * dx + dy * dy;
		if (dist2 > 1400.0f * 1400.0f)
			continue;
		if (d->isDrawableEffectivelyHidden() || d->getFullyObscuredByShroud())
			continue;
		const ModelConditionFlags& mc = d->getModelConditionFlags();
		if (mc.test(MODELCONDITION_RUBBLE) || mc.test(MODELCONDITION_POST_COLLAPSE))
			continue;
		const Object* o = d->getObject();
		if (o != nullptr && (o->isEffectivelyDead() || o->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION) || o->testStatus(OBJECT_STATUS_SOLD)))
			continue;
		const GeometryInfo& g = o != nullptr ? o->getGeometryInfo() : t->getTemplateGeometryInfo();
		Cand& c = s_cands[count];
		c.dist2 = dist2;
		c.x = p->x;
		c.y = p->y;
		c.z = p->z;
		c.angle = d->getOrientation();
		c.major = std::max(g.getMajorRadius(), 1.0f);
		c.minor = g.getGeomType() == GEOMETRY_BOX ? std::max(g.getMinorRadius(), 1.0f) : c.major;
		c.height = std::max(g.getMaxHeightAbovePosition(), 2.0f);
		const bool civilian = tc->civilian != 0;
		if (lamp)
			c.kind = 2;
		else if (civilian && !tc->tech && c.height >= 16.0f && c.major >= 8.0f)
			c.kind = 0;
		else if (!civilian && c.height >= 10.0f)
		{
			if (trim >= 1)
				continue;	// RemasterAutoTrim: no base floodlight pools
			c.kind = 1;
		}
		else if (civilian && c.height >= 10.0f && c.major >= 8.0f)
			c.kind = 1;	// tech buildings: a pool only
		else
			continue;
		// each building switches on at its own moment of the dusk (lamps first, all of them by night 0.7)
		// (dntune: the moment is kept as c.on's threshold and applied each frame below, so a reused list follows the dusk)
		c.on = (lamp ? 0.10f : 0.18f) + (lamp ? 0.15f : 0.40f) * hashPos(c.x, c.y, 1u);
		c.damaged = mc.test(MODELCONDITION_REALLY_DAMAGED) ? 0.35f : (mc.test(MODELCONDITION_DAMAGED) ? 0.75f : 1.0f);
		++count;
	}
	std::sort(s_cands, s_cands + count, [](const Cand& a, const Cand& b) { return a.dist2 < b.dist2; });
	s_count = count;
	}

	static RemasterNightLightFrame f;
	memset(&f, 0, offsetof(RemasterNightLightFrame, lights));	// dntune: the header; each light is cleared when it is taken (next)
	f.size = sizeof(f);
	f.strength = 1.0f;
	UINT& n = f.count;
	auto next = [&n]() -> RemasterNightLight& { RemasterNightLight& r = f.lights[n++]; memset(&r, 0, sizeof(r)); return r; };
	int basePools = 0;
	const UINT maxN = trim >= 3 ? 48u : (trim >= 2 ? 96u : (UINT)REMASTER_NIGHT_LIGHT_MAX);
	for (int i = 0; i < count && n + 2 <= maxN; ++i)
	{
		Cand c = s_cands[i];
		c.on = smooth(c.on, c.on + 0.12f, night);	// the threshold -> how far on this building is now
		if (c.on <= 0.0f)
			continue;
		const float h1 = hashPos(c.x, c.y, 2u), h2 = hashPos(c.x, c.y, 3u);
		if (c.kind == 0)
		{
			RemasterNightLight& w = next();
			w.kind = REMASTER_NIGHT_LIGHT_WINDOWS;
			w.position[0] = c.x;
			w.position[1] = c.y;
			w.position[2] = c.z;
			w.axisX[0] = cosf(c.angle);
			w.axisX[1] = sinf(c.angle);
			w.half[0] = std::min(c.major, 1999.0f);
			w.half[1] = std::min(c.minor, 1999.0f);
			w.half[2] = std::min(c.height, 1999.0f);
			w.seed = floorf(h1 * 997.0f);
			w.lit = clamp01((0.30f + 0.35f * h2) * c.on * c.damaged);
			const float e = 1.15f * (0.5f + 0.5f * c.on);
			w.color[0] = w.color[1] = w.color[2] = e;
			RemasterNightLight& l = next();
			l.kind = REMASTER_NIGHT_LIGHT_POOL;
			l.position[0] = c.x;
			l.position[1] = c.y;
			l.position[2] = c.z + std::min(c.height * 0.25f, 12.0f);
			l.radius = std::max(c.major, c.minor) * 1.6f + 45.0f;
			const float s = 1.0f * c.on * c.damaged;
			l.color[0] = 1.0f * s;
			l.color[1] = 0.62f * s;
			l.color[2] = 0.30f * s;
		}
		else if (c.kind == 1)
		{
			if (basePools >= 32)
				continue;	// dntune: the nearest 32 base floodlight pools only (subtle, and in a big battle there are many)
			++basePools;
			RemasterNightLight& l = next();
			l.kind = REMASTER_NIGHT_LIGHT_POOL;
			l.position[0] = c.x;
			l.position[1] = c.y;
			l.position[2] = c.z + std::min(c.height * 0.3f, 16.0f);
			// floodlights (user 2026-12-15 list: the pools were too subtle at 0.70 x and 1.5 x the size + 45; 1.30 measured only +8-10 % ground light): brighter and wider
			l.radius = std::max(c.major, c.minor) * 1.8f + 60.0f;
			const float s = 1.60f * c.on * c.damaged;
			l.color[0] = 0.92f * s;
			l.color[1] = 0.94f * s;
			l.color[2] = 1.0f * s;
		}
		else
		{
			const float top = c.z + std::max(c.height * 0.93f, 8.0f);
			RemasterNightLight& l = next();
			l.kind = REMASTER_NIGHT_LIGHT_POOL;
			l.position[0] = c.x;
			l.position[1] = c.y;
			l.position[2] = top - 2.0f;
			l.radius = 90.0f;
			const float s = 1.0f * c.on * c.damaged;
			l.color[0] = 1.0f * s;
			l.color[1] = 0.64f * s;
			l.color[2] = 0.30f * s;
			RemasterNightLight& gl = next();
			gl.kind = REMASTER_NIGHT_LIGHT_GLOW;
			gl.position[0] = c.x;
			gl.position[1] = c.y;
			gl.position[2] = top;
			gl.radius = 2.6f;
			const float gs = 1.6f * c.on * c.damaged;
			gl.color[0] = 1.0f * gs;
			gl.color[1] = 0.78f * gs;
			gl.color[2] = 0.48f * gs;
		}
	}
	if (n == 0)
		return;
	const BOOL armed = ext->SetNightLightFrame(&f);
	if (armed)
	{
		++s_framesArmed;
		if (n > s_mostLights)
			s_mostLights = n;
	}
	if (s_framesArmed == 1 && armed)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNightLights: first frame: night %.2f, %d candidates, %u lights", (double)night, count, (unsigned)n);
	if (armed && (s_framesArmed % (s_log ? 300u : 3600u)) == 0u)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNightLights: %u frames, %u armed (most %u lights); this frame night %.2f, %d candidates, %u lights",
			s_frames, s_framesArmed, s_mostLights, (double)night, count, (unsigned)n);
#else
	(void)ext;
#endif
}
