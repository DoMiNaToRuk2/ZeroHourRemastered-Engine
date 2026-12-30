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

// 0 Hour Remastered (Fuel Air Bomb): see W3DRemasterFuelAir.h. DRAWING ONLY.

#include <math.h>
#include <string.h>
#include <unordered_map>
#include <vector>

#include "Common/ArchiveFileSystem.h"
#include "Common/GlobalData.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/RemasterNewFire.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAir.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAirMath.h"
#include "W3DDevice/GameClient/W3DRemasterAlphaMath.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
	const float FPS = (float)LOGICFRAMES_PER_SECOND;
	const float ALPHA_REACH = 160.0f;	///< an Alpha Aurora's particles are never further from its middle
	const float SAME_BOMB = 60.0f;	///< the gas falls a little between the bomb's effects

	struct Bomb
	{
		float x, y, z, slopeX, slopeY, seed;
		float open, ignite, blast;	///< logic frames; < 0 = not yet
	};
	std::vector<Bomb> s_bombs;

	/// Where a bomb of any kind was lit lately: the systems it made belong to the nearest one
	struct Origin { float x, y, frame; bool fuel, alpha; };	///< fuel = drawn as a cloud (else its systems stay classic); alpha = the Alpha Aurora's
	std::vector<Origin> s_origins;

	/// The Alpha Auroras' bombs that are burning now (W3DRemasterAlphaMath.h); drawn = its cloud found room in this frame's list
	struct AlphaBomb { float x, y, z, slopeX, slopeY, seed, frame; bool drawn; };
	std::vector<AlphaBomb> s_alphas;

	struct Owned { UnsignedInt start; bool fuel; };
	std::unordered_map<int, Owned> s_owned;	///< particle system id -> whose it is (only the systems named below)

	enum Part { NOT_OURS = 0, SHARED, OPENING };	///< SHARED: the MOAB and the Alpha Aurora use it too; OPENING: a small burst many effects use
	std::unordered_map<const ParticleSystemTemplate*, int> s_parts;

	float s_now = 0.0f;
	bool s_available = false;
	UnsignedInt s_bombCount = 0;

	float distance2(float ax, float ay, float bx, float by) { return (ax - bx) * (ax - bx) + (ay - by) * (ay - by); }

	int partOf(const char* n)
	{
		if (_stricmp(n, "BuggySubExplosion") == 0)
			return OPENING;	// its fire ball hung in the mist for two seconds like a small sun
		if (_strnicmp(n, "Daisy", 5) != 0)
			return NOT_OURS;
		if (_stricmp(n, "DaisyExplosionScatterIgnite1") == 0 || _stricmp(n, "DaisyExplosionScatterIgnite2") == 0 || _stricmp(n, "DaisyFlameShockwave") == 0
			|| _stricmp(n, "DaisyExplosion") == 0 || _stricmp(n, "DaisyExplosionSmoke") == 0 || _stricmp(n, "DaisyFlameShockwaveSmoke") == 0)
			return SHARED;
		return NOT_OURS;	// the spray and its mist stay
	}

	Bomb* openBomb(const Coord3D& pos, float frame)
	{
		if (s_bombs.size() >= 16 || TheTerrainLogic == nullptr)
			return nullptr;	// (more at once stay classic)
		Bomb b;
		b.x = pos.x;
		b.y = pos.y;
		b.z = TheTerrainLogic->getGroundHeight(pos.x, pos.y);
		const float reach = 80.0f;
		b.slopeX = (TheTerrainLogic->getGroundHeight(pos.x + reach, pos.y) - TheTerrainLogic->getGroundHeight(pos.x - reach, pos.y)) / (2.0f * reach);
		b.slopeY = (TheTerrainLogic->getGroundHeight(pos.x, pos.y + reach) - TheTerrainLogic->getGroundHeight(pos.x, pos.y - reach)) / (2.0f * reach);
		b.slopeX = ZhrCloudsMath::clampf(b.slopeX, -0.25f, 0.25f);
		b.slopeY = ZhrCloudsMath::clampf(b.slopeY, -0.25f, 0.25f);
		b.seed = fmodf(fabsf(pos.x * 0.37f + pos.y * 0.73f), 1000.0f);
		b.open = frame;
		b.ignite = b.blast = -1.0f;
		s_bombs.push_back(b);
		if (++s_bombCount <= 12)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterFuelAir: bomb %u opened at (%.0f, %.0f, %.0f), frame %.0f, %s", s_bombCount,
				(double)b.x, (double)b.y, (double)b.z, (double)frame, s_available ? "cloud" : "classic");
		return &s_bombs.back();
	}

	/// Whose system is this (true = a fuel air bomb's)
	bool ownerOf(ParticleSystem* sys, int part)
	{
		Coord3D pos;
		sys->getPosition(&pos);
		if (part == OPENING)
		{
			for (const Bomb& b : s_bombs)
				if (b.ignite < 0.0f && s_now - b.open < 30.0f && distance2(b.x, b.y, pos.x, pos.y) < 1.0f)
					return true;
			return false;
		}
		float best = 340.0f * 340.0f;
		bool fuel = false;
		for (const Origin& o : s_origins)
		{
			const float d = distance2(o.x, o.y, pos.x, pos.y);
			if (d < best)
			{
				best = d;
				fuel = o.fuel;
			}
		}
		return fuel;
	}
}

bool W3DRemasterFuelAir_ModEffects()
{
	static const bool s_mod = TheArchiveFileSystem != nullptr && (TheArchiveFileSystem->isRemasterModFile("data\\ini\\particlesystem.ini")
		|| TheArchiveFileSystem->isRemasterModFile("data\\ini\\fxlist.ini"));
	return s_mod;
}

const char* W3DRemasterFuelAir_KnownFX(const char* fxName)
{
	static const char* const NAMES[] = { "FX_DaisyCutterExplode", "FX_DaisyCutterIgnite", "FX_DaisyCutterFinalExplosion",
		"AirF_FX_AuroraBombExplode", "FX_MOABIgnite" };
	if (fxName != nullptr)
		for (const char* name : NAMES)
			if (_stricmp(fxName, name) == 0)
				return name;
	return nullptr;
}

bool W3DRemasterFuelAir_FX(const char* fxName, const Coord3D* pos)
{
	if (fxName == nullptr || pos == nullptr || TheGameLogic == nullptr || W3DRemasterFuelAir_ModEffects())
		return false;
	const float frame = (float)TheGameLogic->getFrame();
	const bool alpha = _stricmp(fxName, "AirF_FX_AuroraBombExplode") == 0;
	if (alpha || _stricmp(fxName, "FX_MOABIgnite") == 0)
	{
		s_origins.push_back({ pos->x, pos->y, frame, false, alpha });	// (these two keep their own fire)
		if (alpha && s_alphas.size() < 24 && TheTerrainLogic != nullptr)	// (more at once burn without a cloud)
		{
			const float reach = 40.0f;
			AlphaBomb a = { pos->x, pos->y, TheTerrainLogic->getGroundHeight(pos->x, pos->y), 0.0f, 0.0f, fmodf(fabsf(pos->x * 0.37f + pos->y * 0.73f), 1000.0f), frame, s_available && RemasterNewFire_On() == TRUE };
			a.slopeX = ZhrCloudsMath::clampf((TheTerrainLogic->getGroundHeight(pos->x + reach, pos->y) - TheTerrainLogic->getGroundHeight(pos->x - reach, pos->y)) / (2.0f * reach), -0.25f, 0.25f);
			a.slopeY = ZhrCloudsMath::clampf((TheTerrainLogic->getGroundHeight(pos->x, pos->y + reach) - TheTerrainLogic->getGroundHeight(pos->x, pos->y - reach)) / (2.0f * reach), -0.25f, 0.25f);
			s_alphas.push_back(a);
		}
		return false;
	}
	if (_strnicmp(fxName, "FX_DaisyCutter", 14) != 0)
		return false;
	const char* step = fxName + 14;
	if (_stricmp(step, "Explode") == 0)
	{
		openBomb(*pos, frame);
		return false;
	}
	const bool ignite = _stricmp(step, "Ignite") == 0;
	if (!ignite && _stricmp(step, "FinalExplosion") != 0)
		return false;
	Bomb* bomb = nullptr;
	float best = SAME_BOMB * SAME_BOMB;
	for (Bomb& b : s_bombs)
	{
		if (ignite ? (b.ignite >= 0.0f || frame - b.open > ZHRFuelAir::WAIT_IGNITE * FPS) : (b.ignite < 0.0f || b.blast >= 0.0f))
			continue;
		const float d = distance2(b.x, b.y, pos->x, pos->y);
		if (d < best)
		{
			best = d;
			bomb = &b;
		}
	}
	if (ignite)
	{
		if (bomb == nullptr)
			bomb = openBomb(*pos, frame - 0.5f * FPS);	// (its opening was not seen: out of the fog of war since)
		// (no room for another cloud: its systems are known as classic ones, not taken for the next bomb's)
		s_origins.push_back({ pos->x, pos->y, frame, bomb != nullptr, false });
		if (bomb != nullptr)
			bomb->ignite = frame;
		return false;
	}
	if (bomb == nullptr)
		return false;
	// a bomb that stays classic ends with this same effect: the nearer one of the two has just gone off
	for (const Origin& o : s_origins)
		if (!o.fuel && frame - o.frame <= 140.0f && distance2(o.x, o.y, pos->x, pos->y) < best)
			return false;
	bomb->blast = frame;
	return s_available;
}

void W3DRemasterFuelAir_FrameBegin(float now, bool available)
{
	if (now + 2.0f < s_now)
	{
		// another game
		s_bombs.clear();
		s_origins.clear();
		s_owned.clear();
		s_alphas.clear();
	}
	s_now = now;
	s_available = available && !W3DRemasterFuelAir_ModEffects();
	if (s_bombs.empty() && s_origins.empty() && s_owned.empty())
		return;
	float night = 0.0f;
	if (TheGlobalData != nullptr)
	{
		const RGBColor& dl = TheGlobalData->m_terrainDiffuse[0];
		night = ZHRNuke::nightAmount(dl.red, dl.green, dl.blue, TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT);
	}
	const auto since = [now](float frame) { return frame < 0.0f ? -1.0f : (now > frame ? (now - frame) / FPS : 0.0f); };
	for (size_t i = 0; i < s_bombs.size();)
	{
		const Bomb& b = s_bombs[i];
		const ZHRFuelAir::Times t = { since(b.open), since(b.ignite), since(b.blast) };
		if (ZHRFuelAir::over(t))
		{
			s_bombs[i] = s_bombs.back();
			s_bombs.pop_back();
			continue;
		}
		W3DRemasterCloudDesc d;
		if (s_available && ZHRFuelAir::cloudAt(t, b.x, b.y, b.z, b.slopeX, b.slopeY, b.seed, night, d))
			W3DRemasterClouds_Add(d);
		++i;
	}
	for (size_t i = 0; i < s_alphas.size();)
	{
		AlphaBomb& a = s_alphas[i];
		const float t = since(a.frame);
		if (t >= ZHRAlpha::LIFE)
		{
			s_alphas[i] = s_alphas.back();
			s_alphas.pop_back();
			continue;
		}
		W3DRemasterCloudDesc d;
		// (New Fire off: the game's own particles alone; undimmed they would stand white round the cloud)
		a.drawn = s_available && RemasterNewFire_On() && ZHRAlpha::cloudAt(t, a.x, a.y, a.z, a.slopeX, a.slopeY, a.seed, night, d) && W3DRemasterClouds_Add(d);
		++i;
	}
	for (size_t i = 0; i < s_origins.size();)
	{
		if (now - s_origins[i].frame > 14.0f * FPS)	// the last smoke of its systems has gone
		{
			s_origins[i] = s_origins.back();
			s_origins.pop_back();
		}
		else
			++i;
	}
	if (s_origins.empty() && s_bombs.empty())
		s_owned.clear();
}

bool W3DRemasterFuelAir_AlphaCloudAt(float x, float y)
{
	for (const AlphaBomb& a : s_alphas)
		if (a.drawn && distance2(a.x, a.y, x, y) < SAME_BOMB * SAME_BOMB)
			return true;
	return false;
}

bool W3DRemasterFuelAir_AlphaCloudOver(ParticleSystem* sys)
{
	Particle* first = s_alphas.empty() ? nullptr : sys->getFirstParticle();
	if (first == nullptr)
		return false;
	const Coord3D pos = *first->getPosition();
	for (const AlphaBomb& a : s_alphas)
		if (a.drawn && distance2(a.x, a.y, pos.x, pos.y) < ALPHA_REACH * ALPHA_REACH)
			return true;
	return false;
}

bool W3DRemasterFuelAir_IsAlphaAurora(ParticleSystem* sys)
{
	// (a system that rides on another one's particle does not know its own place: its particles do)
	Particle* first = s_origins.empty() ? nullptr : sys->getFirstParticle();
	if (first == nullptr)
		return false;
	const Coord3D pos = *first->getPosition();
	for (const Origin& o : s_origins)
		if (o.alpha && distance2(o.x, o.y, pos.x, pos.y) < ALPHA_REACH * ALPHA_REACH)
			return true;
	return false;
}

bool W3DRemasterFuelAir_SkipSystem(ParticleSystem* sys)
{
	if (s_origins.empty() && s_bombs.empty())
		return false;	// (none of these systems can be a fuel air bomb's)
	const ParticleSystemTemplate* tmpl = sys->getTemplate();
	if (tmpl == nullptr)
		return false;
	auto part = s_parts.find(tmpl);
	if (part == s_parts.end())
		part = s_parts.emplace(tmpl, partOf(tmpl->getName().str())).first;
	if (part->second == NOT_OURS)
		return false;
	const int id = (int)sys->getSystemID();
	const UnsignedInt start = sys->getStartFrame();
	auto own = s_owned.find(id);
	if (own == s_owned.end() || own->second.start != start)
	{
		const Owned o = { start, ownerOf(sys, part->second) };
		s_owned[id] = o;
		own = s_owned.find(id);
	}
	const bool fuel = own->second.fuel;
	// what hangs on its particles belongs to the same bomb, however far it flies
	for (Particle* p = sys->getFirstParticle(); p != nullptr; p = p->m_systemNext)
		if (ParticleSystem* child = p->m_systemUnderControl)
		{
			Owned& c = s_owned[(int)child->getSystemID()];
			c.start = child->getStartFrame();
			c.fuel = fuel;
		}
	return fuel && s_available;
}
