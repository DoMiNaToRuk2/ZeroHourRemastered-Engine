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

// Zero Hour Remastered (new fire, switch RemasterNewFire): see GameClient/RemasterNewFire.h and W3DRemasterNewFireMath.h.
// DRAWING ONLY: reads the game's particle systems while they are drawn; makes two pictures in code; no random numbers.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unordered_map>
#include <windows.h>

#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/RemasterNewFire.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/W3DRemasterNewFireMath.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	TextureClass* s_tex[ZHRFire::KIND_COUNT] = { nullptr, nullptr, nullptr };
	bool s_texTried = false;
	std::unordered_map<const ParticleSystemTemplate*, unsigned char> s_kinds;	///< template -> kind (templates live as long as the game)
	unsigned int s_systems[ZHRFire::KIND_COUNT] = { 0 }, s_classicSystems = 0;
	unsigned long long s_drawn[ZHRFire::KIND_COUNT] = { 0 };
	unsigned int s_reports = 0;
	unsigned long long s_nextReport = 1;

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

	int resolveMode()
	{
		int mode = 0;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterNewFire");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
		}
		char word[32];
		if (commandLineValue("-remasterNewFire", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: unknown -remasterNewFire '%s' (known: on, off); the Options.ini value is used", word);
		}
		if (mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: on (fire and fireball particles get our own flipbook pictures: white-hot cores cooling to orange, red and soot; the game's particles, sizes and timing are unchanged)");
		return mode;
	}

	TextureClass* makeTexture(int kind)
	{
		const int N = ZHRFire::ATLAS;
		SurfaceClass* surf = NEW_REF(SurfaceClass, (N, N, WW3D_FORMAT_A8R8G8B8));
		if (surf == nullptr)
			return nullptr;
		int pitch = 0;
		unsigned char* bits = (unsigned char*)surf->Lock(&pitch);
		if (bits == nullptr)
		{
			REF_PTR_RELEASE(surf);
			return nullptr;
		}
		for (int y = 0; y < N; ++y)
		{
			UnsignedInt* row = (UnsignedInt*)(bits + y * pitch);
			for (int x = 0; x < N; ++x)
			{
				float c[4];
				ZHRFire::texelAtlas(kind, x, y, c);
				row[x] = ((UnsignedInt)(c[3] * 255.0f + 0.5f) << 24) | ((UnsignedInt)(c[0] * 255.0f + 0.5f) << 16)
					| ((UnsignedInt)(c[1] * 255.0f + 0.5f) << 8) | (UnsignedInt)(c[2] * 255.0f + 0.5f);
			}
		}
		surf->Unlock();
		TextureClass* tex = NEW_REF(TextureClass, (surf, MIP_LEVELS_ALL));
		REF_PTR_RELEASE(surf);
		if (tex)
		{
			tex->Get_Filter().Set_Min_Filter(TextureFilterClass::FILTER_TYPE_BEST);
			tex->Get_Filter().Set_Mag_Filter(TextureFilterClass::FILTER_TYPE_BEST);
			tex->Get_Filter().Set_Mip_Mapping(TextureFilterClass::FILTER_TYPE_BEST);
			tex->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
			tex->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		}
		return tex;
	}

	void makeTextures()
	{
		if (s_texTried)
			return;
		s_texTried = true;
		const DWORD t0 = GetTickCount();
		s_tex[ZHRFire::KIND_BALL] = makeTexture(ZHRFire::KIND_BALL);
		s_tex[ZHRFire::KIND_FLAME] = makeTexture(ZHRFire::KIND_FLAME);
		const bool ok = s_tex[ZHRFire::KIND_BALL] != nullptr && s_tex[ZHRFire::KIND_FLAME] != nullptr;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: pictures ZHR_FireBall / ZHR_Flame made in code (%d x %d, %d moments each, %lu ms): %s",
			ZHRFire::ATLAS, ZHRFire::ATLAS, ZHRFire::FRAMES, (unsigned long)(GetTickCount() - t0), ok ? "ok" : "FAILED");
	}
}

Bool RemasterNewFire_On()
{
	if (s_mode < 0)
	{
		if (TheGlobalData == nullptr)
			return FALSE;
		s_mode = resolveMode();
	}
	return s_mode == 1;
}

Int RemasterNewFire_KindOf(ParticleSystem* sys)
{
	if (sys == nullptr)
		return 0;
	const ParticleSystemTemplate* tmpl = sys->getTemplate();
	if (tmpl == nullptr)
		return 0;
	const auto it = s_kinds.find(tmpl);
	if (it != s_kinds.end())
		return it->second;
	int shader = ZHRFire::SHADER_OTHER;
	if (sys->getShaderType() == ParticleSystemInfo::ADDITIVE)
		shader = ZHRFire::SHADER_ADDITIVE;
	else if (sys->getShaderType() == ParticleSystemInfo::ALPHA)
		shader = ZHRFire::SHADER_ALPHA;
	// the tint: the brightest of the system's first three colour keys
	float r = 0.0f, g = 0.0f, b = 0.0f, best = -1.0f;
	for (int i = 0; i < 3 && i < MAX_KEYFRAMES; ++i)
	{
		const RGBColor& c = sys->m_colorKey[i].color;
		const float top = c.red > c.green ? (c.red > c.blue ? c.red : c.blue) : (c.green > c.blue ? c.green : c.blue);
		if (top > best)
		{
			best = top;
			r = c.red;
			g = c.green;
			b = c.blue;
		}
	}
	const int kind = ZHRFire::classify(tmpl->getName().str(), sys->getParticleTypeName().str(), shader, sys->isUsingParticles(), r, g, b);
	s_kinds[tmpl] = (unsigned char)kind;
	if (kind)
	{
		if (++s_systems[kind] <= 6)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: system '%s' (picture %s, tint %.2f %.2f %.2f) is drawn as a %s",
				tmpl->getName().str(), sys->getParticleTypeName().str(), r, g, b, kind == ZHRFire::KIND_BALL ? "fireball" : "flame");
	}
	else
		++s_classicSystems;
	return kind;
}

void RemasterNewFire_Prepare()
{
	if (TheGlobalData != nullptr && TheGlobalData->m_headless)
		return;	// no drawing device without a window (autotests, headless replays): nothing to make, nothing to draw
	if (RemasterNewFire_On())
		makeTextures();
}

TextureClass* RemasterNewFire_Texture(Int kind)
{
	if (kind <= 0 || kind >= ZHRFire::KIND_COUNT)
		return nullptr;
	makeTextures();
	return s_tex[kind];
}

Int RemasterNewFire_KindOfTexture(const TextureClass* texture)
{
	if (texture == nullptr || !s_texTried)
		return 0;
	if (texture == s_tex[ZHRFire::KIND_BALL])
		return ZHRFire::KIND_BALL;
	if (texture == s_tex[ZHRFire::KIND_FLAME])
		return ZHRFire::KIND_FLAME;
	return 0;
}

void RemasterNewFire_Particle(Int kind, const RGBColor* color, UnsignedInt lifetime, UnsignedInt lifetimeLeft, UnsignedInt personality,
	Real* rgba, UnsignedByte* frame, UnsignedByte* turn)
{
	if (kind == ZHRFire::KIND_FLAME)
		*turn = ZHRFire::flameLean(*turn);
	float age = 0.0f;
	if (lifetime > 0)
	{
		if (lifetimeLeft > lifetime)
			lifetimeLeft = lifetime;
		age = 1.0f - (float)lifetimeLeft / (float)lifetime;
	}
	ZHRFire::particleColour(kind, color->red, color->green, color->blue, age, rgba);
	*frame = (UnsignedByte)ZHRFire::frameOf(age, personality);
}

void RemasterNewFire_NoteDrawn(Int kind, UnsignedInt particles)
{
	if (kind <= 0 || kind >= ZHRFire::KIND_COUNT)
		return;
	s_drawn[kind] += particles;
	const unsigned long long total = s_drawn[ZHRFire::KIND_BALL] + s_drawn[ZHRFire::KIND_FLAME];
	if (total >= s_nextReport && s_reports < 12)
	{
		++s_reports;
		s_nextReport = total * 8 + 2000;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: %llu fireball and %llu flame particles drawn our way so far (%u fireball and %u flame systems; %u other systems stay classic)",
			s_drawn[ZHRFire::KIND_BALL], s_drawn[ZHRFire::KIND_FLAME], s_systems[ZHRFire::KIND_BALL], s_systems[ZHRFire::KIND_FLAME], s_classicSystems);
	}
}

// ------------------------------------------------------------------------------------------------------- testing aid
// -remasterNewFireDemo <frame>@<x>@<y>@<System>+<System>[/<frame>@<x>@<y>@...]: at that game frame the named particle
// systems of the game are started at that place (on the ground). Client-side particle systems only, exactly what the game's
// own effects start; nothing without the argument.
void RemasterNewFire_Demo()
{
	struct Group { int frame; float x, y; char names[200]; bool done; };
	static Group s_groups[8];
	static int s_groupCount = -1;	// -1 = command line not read yet
	if (s_groupCount < 0)
	{
		s_groupCount = 0;
		char spec[1200];
		if (commandLineValue("-remasterNewFireDemo", spec, sizeof(spec)))
		{
			char* p = spec;
			while (p != nullptr && *p != 0 && s_groupCount < 8)
			{
				char* next = strchr(p, '/');
				if (next != nullptr)
					*next++ = 0;
				Group g = { 0, 0.0f, 0.0f, { 0 }, false };
				if (sscanf(p, "%d@%f@%f@%199s", &g.frame, &g.x, &g.y, g.names) == 4)
					s_groups[s_groupCount++] = g;
				else
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: cannot read '%s' (want frame@x@y@System+System)", p);
				p = next;
			}
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: %d group(s) of test fires asked for (testing aid)", s_groupCount);
		}
	}
	if (s_groupCount == 0 || TheGameLogic == nullptr || TheParticleSystemManager == nullptr || TheTerrainLogic == nullptr)
		return;
	const int now = (int)TheGameLogic->getFrame();
	for (int i = 0; i < s_groupCount; ++i)
	{
		Group& g = s_groups[i];
		if (g.done || now < g.frame || now > g.frame + 30)
			continue;
		g.done = true;
		Coord3D pos;
		pos.x = g.x;
		pos.y = g.y;
		pos.z = TheTerrainLogic->getGroundHeight(g.x, g.y);
		int started = 0, missing = 0;
		char names[200];
		strcpy(names, g.names);
		for (char* n = strtok(names, "+"); n != nullptr; n = strtok(nullptr, "+"))
		{
			const ParticleSystemTemplate* tmpl = TheParticleSystemManager->findTemplate(AsciiString(n));
			ParticleSystem* sys = tmpl ? TheParticleSystemManager->createParticleSystem(tmpl) : nullptr;
			if (sys != nullptr)
			{
				sys->setPosition(&pos);
				++started;
			}
			else
			{
				++missing;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: no particle system called '%s'", n);
			}
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: frame %d, %d system(s) started at (%.0f, %.0f) (%s), %d not found", now, started, g.x, g.y, g.names, missing);
	}
}
