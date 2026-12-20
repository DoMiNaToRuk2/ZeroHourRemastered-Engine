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

// 0 Hour Remastered (gas clouds, part of RemasterVolumetricClouds): toxin / anthrax fields are drawn as low, heavy,
// lit ground fog by the shared volumetric cloud renderer (cloudcore). See W3DRemasterGasMath.h.
// DRAWING ONLY. The fields themselves are logic objects (PoisonField*, Chem_/GC_Chem_ variants) that fire a weapon every
// 500 ms; the weapon's FX starts a field particle system (client side) whose emission radius is the damage radius. We read
// those systems while the particle manager draws: position, radius, colour, and when new ones stop coming (= the field is
// gone). Nothing of the game is changed; with the clouds on, the classic puddle systems are simply not drawn (they are still
// simulated exactly as before). Clouds off, trimmed to classic or the renderer missing = the classic puddles as always.
// No random numbers.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <windows.h>

#include "Common/GlobalData.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/W3DRemasterGasMath.h"
#include "W3DDevice/GameClient/W3DRemasterGasSink.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
	struct Field
	{
		bool used;
		int kind;
		float x, y, z, radius;
		float drawRadius;	///< gas2: the fog's radius (ZHRGas::drawRadius: a small field's fog covers its classic puddle)
		float colour[3], glow;
		float ground[ZHRGas::GROUND_N * ZHRGas::GROUND_N];	///< the ground minus z under the fog (6 x 6 grid)
		int firstFrame, lastNewFrame, lastSeenFrame;
		unsigned int maxSystemId;
		float lastStrength;
	};

	Field s_fields[ZHRGas::MAX_FIELDS];
	std::unordered_map<const ParticleSystemTemplate*, unsigned char> s_kinds;	///< template -> kind (templates live as long as the game)
	int s_log = -1;			///< -remasterGasLog on: a line per new / ended field
	int s_puddles = -1;		///< the classic puddles stay drawn under the fog (ground stain + its glow at night); -remasterGasPuddles off hides them
	bool s_active = false;	///< clouds drawn this frame (decided in FrameBegin)
	unsigned int s_fieldsTotal = 0, s_fieldsLogged = 0;
	int s_lastFrame = -1;

	bool commandLineHas(const char* name)
	{
		const char* cl = GetCommandLineA();
		if (cl == nullptr)
			return false;
		const size_t n = strlen(name);
		for (const char* p = cl; *p != 0; ++p)
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t' || p[n] == 0))
				return true;
		return false;
	}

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

	const char* kindName(int kind)
	{
		switch (kind)
		{
		case ZHRGas::KIND_TOXIN: return "toxin";
		case ZHRGas::KIND_ANTHRAX: return "anthrax";
		case ZHRGas::KIND_GAMMA: return "anthrax gamma";
		case ZHRGas::KIND_RADIATION: return "radiation";
		default: return "?";
		}
	}

	int kindOf(ParticleSystem* sys)
	{
		const ParticleSystemTemplate* tmpl = sys->getTemplate();
		if (tmpl == nullptr)
			return 0;
		const auto it = s_kinds.find(tmpl);
		if (it != s_kinds.end())
			return it->second;
		const char* name = tmpl->getName().str();
		int kind = ZHRGas::classify(name, false);
		// only the ground puddle systems of a field (ground-aligned, cylinder emission): anything else stays classic
		const bool groundCylinder = !sys->shouldBillboard() && sys->getEmisionVolumeType() == ParticleSystemInfo::CYLINDER;
		if (kind && !groundCylinder)
			kind = 0;
		s_kinds[tmpl] = (unsigned char)kind;
		if (kind && s_log > 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: source: particle system '%s' is a %s field -> 3D CLOUD", name, kindName(kind));
		else if (s_log > 0 && ZHRGas::looksLikeGas(name))
		{
			// gas2 (-remasterGasLog on): every other toxic-looking system once, with why it stays classic
			const char* why = ZHRGas::classify(name, true) == ZHRGas::KIND_RADIATION ? "a radiation field (not gas: classic glow by design)"
				: (ZHRGas::classify(name, false) ? "not a ground puddle (billboard or not a cylinder)"
				: "not a lingering field (spray, shell burst, trail, puddle decal or flare: no damage field object behind it)");
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: source: particle system '%s' stays classic: %s", name, why);
		}
		return kind;
	}

	void brightestKey(ParticleSystem* sys, float* r, float* g, float* b)
	{
		float best = -1.0f;
		*r = *g = *b = 0.0f;
		for (int i = 0; i < 4 && i < MAX_KEYFRAMES; ++i)
		{
			const RGBColor& c = sys->m_colorKey[i].color;
			const float top = c.red > c.green ? (c.red > c.blue ? c.red : c.blue) : (c.green > c.blue ? c.green : c.blue);
			if (top > best)
			{
				best = top;
				*r = c.red;
				*g = c.green;
				*b = c.blue;
			}
		}
	}

	void forget(Field& f, const char* why)
	{
		if (s_log > 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: %s field at %.0f,%.0f (radius %.0f) %s, frames %d..%d",
				kindName(f.kind), f.x, f.y, f.radius, why, f.firstFrame, f.lastNewFrame);
		f.used = false;
	}

	// ------------------------------------------------------------------------------------------------ testing aid
	// -remasterGasDemo <frame>@<x>@<y>@<System>@<radius>@<seconds>[/...]: from that game frame on, the named field particle
	// system of the game is started at that place every 15 frames with that emission radius, for that many seconds - exactly
	// what a field's weapon FX does (client particle systems only; nothing in the game logic). Nothing without the argument.
	// x written as v<dx> (e.g. v-120@40): the place is the point the camera looks at when the field starts, + (dx, y);
	// x written as s<n>:<dx> (e.g. s1:-120@40): player n's start position + (dx, y) (same as the capture camera 'start<n>,h,dx,dy').
	struct DemoField { int frame; float x, y, radius; int seconds; char name[64]; int lastStart; bool fromView; int start; };
	DemoField s_demo[32];	// gas2: up to 32 (the 20-field cost test)
	int s_demoCount = -1;

	void runDemo()
	{
		if (s_demoCount < 0)
		{
			s_demoCount = 0;
			char spec[4000];
			if (commandLineValue("-remasterGasDemo", spec, sizeof(spec)))
			{
				char* p = spec;
				while (p != nullptr && *p != 0 && s_demoCount < 32)
				{
					char* next = strchr(p, '/');
					if (next != nullptr)
						*next++ = 0;
					DemoField g;
					memset(&g, 0, sizeof(g));
					for (char* c = p; *c; ++c)
						if (*c == '@')
							*c = ' ';
					char xs[32];
					if (sscanf(p, "%d %31s %f %63s %f %d", &g.frame, xs, &g.y, g.name, &g.radius, &g.seconds) == 6)
					{
						g.fromView = xs[0] == 'v' || xs[0] == 'V';
						g.x = (float)atof(g.fromView ? xs + 1 : xs);
						if ((xs[0] == 's' || xs[0] == 'S') && strchr(xs, ':') != nullptr)
						{
							g.start = atoi(xs + 1);
							g.x = (float)atof(strchr(xs, ':') + 1);
						}
						g.lastStart = -1000;
						s_demo[s_demoCount++] = g;
					}
					else
						NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: demo: cannot read '%s' (want frame@x@y@System@radius@seconds)", p);
					p = next;
				}
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: demo: %d test field(s) asked for (testing aid)", s_demoCount);
			}
		}
		if (s_demoCount == 0 || TheGameLogic == nullptr || TheParticleSystemManager == nullptr || TheTerrainLogic == nullptr)
			return;
		const int now = (int)TheGameLogic->getFrame();
		for (int i = 0; i < s_demoCount; ++i)
		{
			DemoField& g = s_demo[i];
			if (now < g.frame || now >= g.frame + g.seconds * 30 || now - g.lastStart < 15)
				continue;
			const bool first = g.lastStart < 0;
			if (first && g.fromView && TheTacticalView == nullptr)
				continue;
			g.lastStart = now;
			if (first && g.start > 0)
			{
				AsciiString wname;
				wname.format("Player_%d_Start", g.start);
				if (Waypoint* way = TheTerrainLogic->getWaypointByName(wname))
				{
					g.x += way->getLocation()->x;
					g.y += way->getLocation()->y;
				}
				else
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: demo: no start position %d on this map", g.start);
				g.start = 0;
			}
			if (first && g.fromView)
			{
				g.x += TheTacticalView->getPosition().x;
				g.y += TheTacticalView->getPosition().y;
				g.fromView = false;
			}
			const ParticleSystemTemplate* tmpl = TheParticleSystemManager->findTemplate(AsciiString(g.name));
			ParticleSystem* sys = tmpl ? TheParticleSystemManager->createParticleSystem(tmpl) : nullptr;
			if (sys == nullptr)
			{
				if (first)
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: demo: no particle system called '%s'", g.name);
				continue;
			}
			Coord3D pos;
			pos.x = g.x;
			pos.y = g.y;
			pos.z = TheTerrainLogic->getGroundHeight(g.x, g.y) + 1.0f;
			sys->setPosition(&pos);
			sys->setEmissionVolumeCylinderRadius(g.radius);
			if (first)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: demo: field '%s' radius %.0f at %.0f,%.0f from frame %d for %d s", g.name, g.radius, g.x, g.y, now, g.seconds);
		}
	}
}

/// Once per drawn frame before the particle systems are walked. Returns true when the clouds draw the gas this frame
/// (so the classic field puddles are skipped).
bool W3DRemasterGas_FrameBegin()
{
	if (s_log < 0)
	{
		char word[16];
		s_log = (commandLineValue("-remasterGasLog", word, sizeof(word)) && (_stricmp(word, "on") == 0 || _stricmp(word, "1") == 0)) ? 1 : 0;
		s_puddles = (commandLineValue("-remasterGasPuddles", word, sizeof(word)) && (_stricmp(word, "off") == 0 || _stricmp(word, "0") == 0)) ? 0 : 1;
	}
	runDemo();	// testing aid: nothing without -remasterGasDemo
	// switched off / trimmed to classic: no fog is handed over, the classic puddles show again
	s_active = W3DRemasterGasSink_Available();
	return s_active;
}

/// For every particle system, before its in-view test (so fields off screen are followed too). Returns true when this
/// system is a gas field drawn as fog this frame (the caller then skips drawing it).
bool W3DRemasterGas_System(ParticleSystem* sys)
{
	if (sys == nullptr || TheGameLogic == nullptr)
		return false;
	// gas2: with the gas clouds off (the default since 2026-12-20) nothing is followed: the classic look, no extra work
	if (!s_active)
		return false;
	const int kind = kindOf(sys);
	if (kind == 0)
		return false;
	const int now = (int)TheGameLogic->getFrame();
	Coord3D pos;
	sys->getPosition(&pos);
	const float radius = sys->m_emissionVolume.cylinder.radius;
	if (!(radius > 0.5f))
		return false;
	const unsigned int id = (unsigned int)sys->getSystemID();

	int found = -1, freeSlot = -1;
	for (int i = 0; i < ZHRGas::MAX_FIELDS; ++i)
	{
		Field& f = s_fields[i];
		if (!f.used)
		{
			if (freeSlot < 0)
				freeSlot = i;
			continue;
		}
		if (f.kind == kind && ZHRGas::sameField(f.x, f.y, f.radius, pos.x, pos.y, radius))
		{
			found = i;
			break;
		}
	}
	if (found < 0)
	{
		if (freeSlot < 0)
			return false;	// more fields than we follow: this one stays classic
		Field& f = s_fields[freeSlot];
		memset(&f, 0, sizeof(f));
		f.used = true;
		f.kind = kind;
		f.x = pos.x;
		f.y = pos.y;
		// the fog's foot: the mean ground height over the field (its glow sits there; the fog itself follows the ground grid below)
		f.z = pos.z;
		{
			// a puddle particle's size at mid-life (it starts at Size and grows by SizeRate a frame): small fields' puddles reach
			// well past their damage radius (PoisonFieldSmall: radius 10, particles 10 -> 40 over their second of life)
			const float mean = 0.5f;
			const float startSize = mean * (sys->m_startSize.getMinimumValue() + sys->m_startSize.getMaximumValue());
			const float rate = mean * (sys->m_sizeRate.getMinimumValue() + sys->m_sizeRate.getMaximumValue());
			const float life = mean * (sys->m_lifetime.getMinimumValue() + sys->m_lifetime.getMaximumValue());
			f.drawRadius = ZHRGas::drawRadius(radius, startSize + rate * life * 0.5f);
		}
		if (TheTerrainLogic)
		{
			float sum = TheTerrainLogic->getGroundHeight(pos.x, pos.y);
			for (int k = 0; k < 8; ++k)
				sum += TheTerrainLogic->getGroundHeight(pos.x + radius * 0.6f * cosf(k * 0.785398f), pos.y + radius * 0.6f * sinf(k * 0.785398f));
			f.z = sum / 9.0f;
			// the ground under the whole fog (the renderer measures the fog's height from it: no floating / sinking on slopes)
			for (int j = 0; j < ZHRGas::GROUND_N; ++j)
				for (int i = 0; i < ZHRGas::GROUND_N; ++i)
				{
					// (over water the fog lies on the water, not on the bed)
					const Real gx = pos.x + ZHRGas::groundNode(i, f.drawRadius), gy = pos.y + ZHRGas::groundNode(j, f.drawRadius);
					Real waterZ = 0.0f;
					const Real z = TheTerrainLogic->isUnderwater(gx, gy, &waterZ) ? waterZ : TheTerrainLogic->getGroundHeight(gx, gy);
					f.ground[j * ZHRGas::GROUND_N + i] = z - f.z;
				}
		}
		f.radius = radius;
		float r, g, b;
		brightestKey(sys, &r, &g, &b);
		ZHRGas::fogColour(kind, r, g, b, f.colour, &f.glow);
		f.firstFrame = now;
		f.lastNewFrame = now;
		f.maxSystemId = id;
		++s_fieldsTotal;
		if (s_log > 0 || s_fieldsLogged < 6)
		{
			++s_fieldsLogged;
			float gLo = 0.0f, gHi = 0.0f;
			for (float g : f.ground)
			{
				gLo = g < gLo ? g : gLo;
				gHi = g > gHi ? g : gHi;
			}
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: new %s field at %.0f,%.0f,%.0f radius %.1f -> 3D cloud radius %.1f height %.0f ground %.0f..%.0f (system '%s', frame %d, %u so far)",
				kindName(kind), f.x, f.y, f.z, radius, f.drawRadius, ZHRGas::fogHeight(f.drawRadius), gLo, gHi, sys->getTemplate()->getName().str(), now, s_fieldsTotal);
		}
		found = freeSlot;
	}
	Field& f = s_fields[found];
	if (id > f.maxSystemId)
	{
		f.maxSystemId = id;
		f.lastNewFrame = now;
	}
	f.lastSeenFrame = now;
	return s_active && s_puddles <= 0;
}

/// Once per drawn frame after the particle systems were walked: fade and hand every field to the cloud renderer.
void W3DRemasterGas_FrameEnd()
{
	if (TheGameLogic == nullptr)
		return;
	const int now = (int)TheGameLogic->getFrame();
	if (now < s_lastFrame)	// a new game / replay seek back: start again
	{
		for (int i = 0; i < ZHRGas::MAX_FIELDS; ++i)
			if (s_fields[i].used)
				forget(s_fields[i], "dropped (game restarted)");
	}
	s_lastFrame = now;
	for (int i = 0; i < ZHRGas::MAX_FIELDS; ++i)
	{
		Field& f = s_fields[i];
		if (!f.used)
			continue;
		const float s = ZHRGas::strength(now, f.firstFrame, f.lastNewFrame);
		if (s < 0.0f || now - f.lastSeenFrame > ZHRGas::NEW_SYSTEM_GAP + ZHRGas::FADE_OUT_FRAMES)
		{
			forget(f, "faded out");
			continue;
		}
		f.lastStrength = s;
		if (!s_active)
			continue;
		W3DRemasterGasCloud c;
		c.x = f.x;
		c.y = f.y;
		c.z = f.z;
		c.radius = f.drawRadius;
		c.height = ZHRGas::fogHeight(f.drawRadius);
		c.strength = s;
		c.r = f.colour[0];
		c.g = f.colour[1];
		c.b = f.colour[2];
		c.glow = f.glow;
		c.seed = (unsigned int)i * 2654435761u + (unsigned int)f.firstFrame;
		static_assert(sizeof(c.ground) == sizeof(f.ground), "ground grid");
		memcpy(c.ground, f.ground, sizeof(c.ground));
		W3DRemasterGasSink_Draw(c);
	}
}
