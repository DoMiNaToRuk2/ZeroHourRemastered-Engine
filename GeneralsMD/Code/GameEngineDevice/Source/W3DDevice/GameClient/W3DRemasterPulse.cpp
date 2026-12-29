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

// 0 Hour Remastered (EMP bomb, truck bombs): see GameClient/RemasterPulse.h.
//
// EMP bomb: what was wrong. WeaponFX_EMPPulseImpact ends with EMPLensFlare2: two full-white additive lens flare pictures lying FLAT
// (IsGroundAligned), growing by 100 units a step to about 3000 units across. They lie 15 units over the ground (where the bomb bursts),
// so every rise in the land cuts through them: a white hourglass with the land's contour lines as its hard edge, and vehicles taller
// than that stand out of it. The original engine draws the same thing. (RemasterGroundParticles lays such pictures on the land, but
// only those within 10 units of it, and its squares would be 250 units wide here.)

#include <math.h>
#include <string.h>
#include <unordered_map>
#include <vector>

#include "Common/ArchiveFileSystem.h"
#include "Common/FramePacer.h"
#include "Common/GlobalData.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Drawable.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/RemasterPulse.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "W3DDevice/GameClient/W3DRemasterEmpMath.h"
#include "W3DDevice/GameClient/W3DRemasterTruckMath.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

Int s_remasterPulseCount = 0;

namespace
{
	enum Role : unsigned char
	{
		ROLE_NONE = 0,
		ROLE_EMP_RING,	///< EMPRing: one per EMP bomb, it starts the pulse
		ROLE_EMP_PART,	///< the EMP bomb's lens flares (also those its flares carry): gone while a pulse is drawn there
		ROLE_EMP_FLARE,	///< EMPLensFlare2, the one that cut through the land
		ROLE_DISC,	///< a truck bomb's flat fire disc: it starts the blast that takes its place
		ROLE_GLARE,	///< a truck bomb's (or the demo trap's) wide white or red flare, up to 8 s long: the new blast brings its own light
		ROLE_SCRAP_FLARE,	///< high explosive truck: the wide yellow haze round each scrap it throws out
		ROLE_SCRAP_FIRE,	///< ... the scrap's fire
		ROLE_SCRAP_SMOKE,	///< ... and its smoke, a round black ball
		ROLE_FIREBALL	///< the classic fireball: drawn as ever, and noted (the new blast burns on alone where there is none)
	};
	struct Kind { Role role; unsigned char style; };
	struct Event
	{
		Int style;		///< -1 = EMP, else ZHRTruck::Style
		float start;	///< logic frame
		unsigned int id;	///< the system that started it
		float x, y, z, seed;
		float own;		///< 1 = no classic fireball there, 0 = it burns (moves over slowly)
		float lie[3];	///< truck: how the ground lies round it (the slope along x and y, and how it bends with the distance squared)
		int fire;		///< particles of the classic fireball there, counted while drawing
	};

	std::unordered_map<const ParticleSystemTemplate*, Kind> s_kinds;
	std::vector<Event> s_events;
	const float HOLD = 7.0f;	///< seconds the EMP's classic systems may go on after the bomb burst
	const size_t MAX_EVENTS = 48;
	bool s_available = false;
	float s_now = 0.0f, s_lastNow = 0.0f;
	unsigned int s_logged = 0;

	Kind classify(const char* n)
	{
		Kind k = { ROLE_NONE, 0 };
		static const struct { const char* name; Role role; unsigned char style; } NAMES[] =
		{
			{ "EMPRing", ROLE_EMP_RING, 0 }, { "EMPLensFlare", ROLE_EMP_PART, 0 }, { "EMPLensFlare1", ROLE_EMP_PART, 0 }, { "EMPLensFlare2", ROLE_EMP_FLARE, 0 },
			{ "BombTruckHEShockwave", ROLE_DISC, ZHRTruck::STYLE_TRUCK }, { "Demo_BombTruckHEShockwave", ROLE_DISC, ZHRTruck::STYLE_DEMO },
			{ "BombTruckHEBioShockwave", ROLE_DISC, ZHRTruck::STYLE_TOXIN }, { "BombTruckHEAnthraxShockwave", ROLE_DISC, ZHRTruck::STYLE_ANTHRAX },
			{ "BombTruckHELenzFlare", ROLE_GLARE, 0 }, { "Demo_BombTruckHELenzFlare", ROLE_GLARE, 0 }, { "DemoTrapLenzFlare", ROLE_GLARE, 0 },
			{ "Demo_BombTruckHEExplosionTrailArms", ROLE_GLARE, 0 },
			{ "BombTruckHEExplosionTrailArms", ROLE_SCRAP_FLARE, 0 }, { "BombTruckHEExplosionTrail", ROLE_SCRAP_FIRE, 0 },
			{ "BombTruckHEExplosionTrailSmoke", ROLE_SCRAP_SMOKE, 0 },
			{ "BombTruckHEExplosion", ROLE_FIREBALL, 0 }, { "Demo_BombTruckHEExplosion", ROLE_FIREBALL, 0 }, { "BombTruckHEBioExplosion", ROLE_FIREBALL, 0 },
			{ "BombTruckHEAnthraxExplosion", ROLE_FIREBALL, 0 }, { "BombTruckDefaultExplosion", ROLE_FIREBALL, 0 },
		};
		for (const auto& e : NAMES)
			if (_stricmp(n, e.name) == 0)
			{
				k.role = e.role;
				k.style = e.style;
				break;
			}
		return k;
	}

	Kind kindOf(const ParticleSystemTemplate* tmpl)
	{
		static const Bool s_mod = TheArchiveFileSystem != nullptr && TheArchiveFileSystem->isRemasterModFile("data\\ini\\particlesystem.ini");
		if (tmpl == nullptr || s_mod)	// a mod's own explosions are shown as its author made them
			return { ROLE_NONE, 0 };
		std::unordered_map<const ParticleSystemTemplate*, Kind>::iterator it = s_kinds.find(tmpl);
		if (it == s_kinds.end())
			it = s_kinds.emplace(tmpl, classify(tmpl->getName().str())).first;
		return it->second;
	}

	/// The demo trap borrows the truck's disc, with its own flare made just before it by the same effect list
	bool isDemoTrap(ParticleSystem* sys)
	{
		for (int k = 1; k < 4; ++k)
		{
			ParticleSystem* other = TheParticleSystemManager->findParticleSystem((ParticleSystemID)((int)sys->getSystemID() - k));
			if (other != nullptr && other->getTemplate() != nullptr && _stricmp(other->getTemplate()->getName().str(), "DemoTrapLenzFlare") == 0)
				return true;
		}
		return false;
	}

	float ageOf(const Event& e)
	{
		const float a = (s_now - e.start) * (1.0f / (float)LOGICFRAMES_PER_SECOND);
		return a > 0.0f ? a : 0.0f;
	}

	float holdOf(const Event& e) { return e.style < 0 ? HOLD : 9.0f; }	// (as long as the classic systems it hides)

	/// Where the system's particles are. One that rides on another's particle keeps (0, 0, 0) as its own place: its particles tell
	bool placeOf(ParticleSystem* sys, Coord3D& pos)
	{
		Particle* p = sys->getFirstParticle();
		if (p == nullptr)
			return false;
		pos = *p->getPosition();
		return true;
	}

	/// The latest truck blast there
	Event* blastNear(float x, float y)
	{
		Event* best = nullptr;
		for (Event& e : s_events)
			if (e.style >= 0 && (e.x - x) * (e.x - x) + (e.y - y) * (e.y - y) < 90.0f * 90.0f && (best == nullptr || e.start > best->start))
				best = &e;
		return best;
	}

	const Event* pulseNear(float x, float y)
	{
		for (const Event& e : s_events)
			if (e.style < 0 && (e.x - x) * (e.x - x) + (e.y - y) * (e.y - y) < 130.0f * 130.0f)
				return &e;
		return nullptr;
	}
}

void RemasterPulse_FrameBegin()
{
	s_available = W3DRemasterClouds_DrawingBlasts();
	if (TheGameLogic != nullptr)
	{
		const float phase = (TheFramePacer != nullptr && TheFramePacer->isSmoothMotion()) ? (float)TheFramePacer->getLogicFramePhase() : 1.0f;
		s_now = (float)TheGameLogic->getFrame() - 1.0f + phase;
	}
	if (s_now + 2.0f < s_lastNow)
		s_events.clear();	// another game
	const float passed = s_now > s_lastNow ? (s_now - s_lastNow) * (1.0f / (float)LOGICFRAMES_PER_SECOND) : 0.0f;
	s_lastNow = s_now;
	float night = 0.0f;
	if (!s_events.empty() && TheGlobalData != nullptr)
	{
		const RGBColor& dl = TheGlobalData->m_terrainDiffuse[0];
		night = ZHRNuke::nightAmount(dl.red, dl.green, dl.blue, TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT);
	}
	Int pulses = 0;
	for (size_t i = 0; i < s_events.size();)
	{
		Event& e = s_events[i];
		const float age = ageOf(e);
		if (age >= holdOf(e))
		{
			s_events[i] = s_events.back();
			s_events.pop_back();
			continue;
		}
		if (e.style >= 0)
		{
			// the fireball has about thirty flames, most of them within a third of a second; it moves over in about a third of a second
			const float want = age < 0.10f ? 1.0f : 1.0f - (e.fire < 18 ? (float)e.fire / 18.0f : 1.0f), most = passed * 3.0f;
			const float by = want - e.own;
			e.own += by > most ? most : (by < -most ? -most : by);
			e.fire = 0;
		}
		if (s_available)
		{
			W3DRemasterCloudDesc d;
			if (e.style < 0 ? ZHREmp::cloudAt(age, e.x, e.y, e.z, e.seed, night, d) : ZHRTruck::cloudAt(e.style, age, e.x, e.y, e.z, e.seed, night, e.own, d))
			{
				if (e.style >= 0)
					for (int k = 0; k < 3; ++k)
						d.glowColor[k] = 1.0f + e.lie[k];	// (the blast has no use for a glow colour, which is never negative: + 1)
				W3DRemasterClouds_Add(d);
			}
			pulses += e.style < 0 ? 1 : 0;
		}
		++i;
	}
	s_remasterPulseCount = pulses;
}

Bool RemasterPulse_SkipSystem(ParticleSystem* sys)
{
	const Kind k = kindOf(sys->getTemplate());
	if (k.role == ROLE_NONE || (k.role >= ROLE_SCRAP_FLARE && k.role <= ROLE_SCRAP_SMOKE))
		return FALSE;
	Coord3D pos;
	sys->getPosition(&pos);
	if (k.role == ROLE_EMP_PART || k.role == ROLE_EMP_FLARE)
		return s_available && placeOf(sys, pos) && pulseNear(pos.x, pos.y) != nullptr;
	if (k.role == ROLE_GLARE)
		return s_available && blastNear(pos.x, pos.y) != nullptr;
	if (k.role == ROLE_FIREBALL)
	{
		Event* e = placeOf(sys, pos) ? blastNear(pos.x, pos.y) : nullptr;
		if (e != nullptr)
			e->fire += (int)sys->getParticleCount();
		return FALSE;
	}

	const unsigned int id = (unsigned int)sys->getSystemID();
	for (const Event& e : s_events)
		if (e.id == id)
			return s_available;
	// a system's start is counted in particle steps, 30 a second
	const UnsignedInt step = TheParticleSystemManager->getParticleStepFrame(), began = sys->getStartFrame();
	const float age = step > began ? (float)(step - began) * (1.0f / 30.0f) : 0.0f;
	Event e;
	e.style = k.role == ROLE_EMP_RING ? -1 : (k.style == ZHRTruck::STYLE_TRUCK && isDemoTrap(sys) ? (Int)ZHRTruck::STYLE_TRAP : (Int)k.style);
	if (s_events.size() >= MAX_EVENTS || age >= holdOf(e))
		return FALSE;	// no room: the classic way
	e.start = s_now - age * (float)LOGICFRAMES_PER_SECOND;
	e.id = id;
	e.own = 1.0f;
	e.fire = 0;
	e.x = pos.x;
	e.y = pos.y;
	e.z = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(pos.x, pos.y) : pos.z;
	const bool raised = pos.z - 2.0f > e.z;
	if (e.style >= 0 && raised)
		e.z = pos.z - 2.0f;	// on a bridge or a roof
	e.lie[0] = e.lie[1] = e.lie[2] = 0.0f;
	if (e.style >= 0 && TheTerrainLogic != nullptr && !raised)
	{
		// the dust wall runs over the ground as it lies: eight looks at the height where it ends
		const float r = ZHRTruck::look(e.style).reach, most = 24.0f;
		for (int k = 0; k < 8; ++k)
		{
			const float cx = cosf(k * 0.7853982f), sy = sinf(k * 0.7853982f);
			float h = TheTerrainLogic->getGroundHeight(e.x + cx * r, e.y + sy * r) - e.z;
			h = h > most ? most : (h < -most ? -most : h);	// (past a cliff's edge: not down it)
			e.lie[0] += h * cx / (4.0f * r);
			e.lie[1] += h * sy / (4.0f * r);
			e.lie[2] += h / (8.0f * r * r);
		}
	}
	e.seed = fmodf(fabsf(pos.x * 0.37f + pos.y * 0.73f), 1000.0f);
	s_events.push_back(e);
	if (e.style < 0)
		++s_remasterPulseCount;
	if (s_logged < 12)
	{
		++s_logged;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterPulse: %s at (%.0f, %.0f, %.0f), frame %.0f, from '%s', renderer %s", e.style < 0 ? "EMP pulse" : "truck blast",
			(double)e.x, (double)e.y, (double)e.z, (double)e.start, sys->getTemplate()->getName().str(), s_available ? "on" : "off (classic)");
	}
	return s_available;
}

Real RemasterPulse_ScrapGain(ParticleSystem* sys)
{
	if (s_events.empty() || !s_available)
		return 1.0f;
	const Role role = kindOf(sys->getTemplate()).role;
	Coord3D pos;
	if (role < ROLE_SCRAP_FLARE || role > ROLE_SCRAP_SMOKE || !placeOf(sys, pos))
		return 1.0f;
	// other effect lists throw the same scraps, without the truck's disc that starts a blast here: those stay as they are
	const Event* e = nullptr;
	for (const Event& o : s_events)
		if (o.style == ZHRTruck::STYLE_TRUCK && (o.x - pos.x) * (o.x - pos.x) + (o.y - pos.y) * (o.y - pos.y) < 180.0f * 180.0f && (e == nullptr || o.start > e->start))
			e = &o;
	return e != nullptr ? ZHRTruck::scrapGain(role - ROLE_SCRAP_FLARE, ageOf(*e)) : 1.0f;
}

Bool RemasterPulse_HidesModel(const Drawable* draw)
{
	if (!s_available || draw->getTemplate() == nullptr || _stricmp(draw->getTemplate()->getName().str(), "EMPPulseEffectSpheroid") != 0)
		return FALSE;
	const Coord3D* pos = draw->getPosition();
	return pulseNear(pos->x, pos->y) != nullptr;
}

Bool RemasterPulse_IsClassicFlare(ParticleSystem* sys)
{
	return kindOf(sys->getTemplate()).role == ROLE_EMP_FLARE;
}
