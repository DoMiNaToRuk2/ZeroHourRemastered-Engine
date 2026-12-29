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
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAir.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAirMath.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
	const float FPS = (float)LOGICFRAMES_PER_SECOND;
	const float SAME_BOMB = 60.0f;	///< the gas falls a little between the bomb's effects

	struct Bomb
	{
		float x, y, z, slopeX, slopeY, seed;
		float open, ignite, blast;	///< logic frames; < 0 = not yet
		bool alpha;	///< the Alpha Aurora's
	};
	std::vector<Bomb> s_bombs;

	/// Where a bomb of any kind was lit lately: the systems it made belong to the nearest one
	struct Origin { float x, y, frame; bool fuel, alpha; };	///< fuel = drawn as a cloud (else its systems stay classic)
	std::vector<Origin> s_origins;

	struct Owned { UnsignedInt start; bool fuel; };
	std::unordered_map<int, Owned> s_owned;	///< particle system id -> whose it is (only the systems named below)

	enum Part { NOT_OURS = 0, SHARED, OPENING, ALPHA, ALPHA_SPARKS, ALPHA_PUFF };	///< SHARED: the MOAB uses it too; OPENING: a small burst many
		///< effects use; ALPHA: the Alpha Aurora's; _SPARKS: the neutron shell uses it too; _PUFF: hangs on the falling bomb
	std::unordered_map<const ParticleSystemTemplate*, int> s_parts;

	float s_now = 0.0f;
	bool s_available = false;
	UnsignedInt s_bombCount = 0;

	float distance2(float ax, float ay, float bx, float by) { return (ax - bx) * (ax - bx) + (ay - by) * (ay - by); }

	int partOf(const char* n)
	{
		if (_stricmp(n, "BuggySubExplosion") == 0)
			return OPENING;	// its fire ball hung in the mist for two seconds like a small sun
		if (_strnicmp(n, "AirF_Aurora", 11) == 0)
		{
			if (_stricmp(n + 11, "BombScatterIgnite2") == 0)
				return ALPHA_SPARKS;
			if (_stricmp(n + 11, "BombScatter1") == 0)
				return ALPHA_PUFF;	// the green-grey puff that was left standing
			if (_stricmp(n + 11, "BombGas1") == 0 || _stricmp(n + 11, "BombScatterIgnite1") == 0 || _stricmp(n + 11, "BombExplosion") == 0 || _stricmp(n + 11, "DustRing") == 0)
				return ALPHA;
			return NOT_OURS;
		}
		if (_strnicmp(n, "Daisy", 5) != 0)
			return NOT_OURS;
		if (_stricmp(n, "DaisyExplosionScatterIgnite1") == 0 || _stricmp(n, "DaisyExplosionScatterIgnite2") == 0 || _stricmp(n, "DaisyFlameShockwave") == 0
			|| _stricmp(n, "DaisyExplosion") == 0 || _stricmp(n, "DaisyExplosionSmoke") == 0 || _stricmp(n, "DaisyFlameShockwaveSmoke") == 0)
			return SHARED;
		return NOT_OURS;	// the spray and its mist stay
	}

	Bomb* openBomb(const Coord3D& pos, float frame, bool alpha)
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
		b.alpha = alpha;
		s_bombs.push_back(b);
		if (++s_bombCount <= 12)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterFuelAir: bomb %u%s opened at (%.0f, %.0f, %.0f), frame %.0f, %s", s_bombCount, alpha ? " (Alpha Aurora)" : "",
				(double)b.x, (double)b.y, (double)b.z, (double)frame, s_available ? "cloud" : "classic");
		return &s_bombs.back();
	}

	/// Whose system is this (true = a fuel air bomb's)
	bool ownerOf(ParticleSystem* sys, int part)
	{
		Coord3D pos;
		sys->getPosition(&pos);
		if (part == ALPHA_PUFF)
			pos = *sys->getFirstParticle()->getPosition();	// (attached to the bomb: its own position is only an offset)
		if (part == OPENING)
		{
			for (const Bomb& b : s_bombs)
				if ((b.alpha || b.ignite < 0.0f) && s_now - b.open < 30.0f && distance2(b.x, b.y, pos.x, pos.y) < 1.0f)
					return true;
			return false;
		}
		float best = 340.0f * 340.0f;
		bool fuel = false;
		for (const Origin& o : s_origins)
		{
			const float d = distance2(o.x, o.y, pos.x, pos.y);
			if (part >= ALPHA && !o.alpha)
				continue;
			if (part == ALPHA_SPARKS && (d > 1.0f || s_now - o.frame > 30.0f))
				continue;	// (a neutron shell's, close by)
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
		"AirF_FX_AuroraBombExplode", "AirF_FX_AuroraBombIgnite", "AirF_FX_AuroraBombFinalExplosion", "FX_MOABIgnite" };
	if (fxName != nullptr)
		for (const char* name : NAMES)
			if (_stricmp(fxName, name) == 0)
				return name;
	return nullptr;
}

float W3DRemasterFuelAir_FX(const char* fxName, const Coord3D* pos)
{
	if (fxName == nullptr || pos == nullptr || TheGameLogic == nullptr || W3DRemasterFuelAir_ModEffects())
		return 0.0f;
	const bool alpha = _strnicmp(fxName, "AirF_FX_AuroraBomb", 18) == 0;
	const bool moab = _stricmp(fxName, "FX_MOABIgnite") == 0;
	const bool daisy = _strnicmp(fxName, "FX_DaisyCutter", 14) == 0;
	if (!alpha && !moab && !daisy)
		return 0.0f;
	const float frame = (float)TheGameLogic->getFrame();
	if (moab)
	{
		s_origins.push_back({ pos->x, pos->y, frame, false, false });
		return 0.0f;
	}
	const char* step = fxName + (alpha ? 18 : 14);
	if (_stricmp(step, "Explode") == 0)
	{
		Bomb* opened = openBomb(*pos, frame, alpha);
		if (!alpha)
			return 0.0f;
		// it is lit in the next logic frame, but that effect is hardly ever shown: its gas is so new that it still counts as unseen
		const bool drawn = opened != nullptr;
		if (drawn)
			opened->ignite = frame;
		s_origins.push_back({ pos->x, pos->y, frame, drawn, true });	// (it makes most of its systems at once)
		return drawn && s_available ? -1.0f : 0.0f;
	}
	const bool ignite = _stricmp(step, "Ignite") == 0;
	if (!ignite && _stricmp(step, "FinalExplosion") != 0)
		return 0.0f;
	Bomb* bomb = nullptr;
	float best = SAME_BOMB * SAME_BOMB;
	for (Bomb& b : s_bombs)
	{
		if (ignite && b.alpha != alpha)
			continue;
		if (ignite ? ((b.ignite >= 0.0f && !(alpha && b.blast < 0.0f)) || frame - b.open > ZHRFuelAir::WAIT_IGNITE * FPS) : (b.ignite < 0.0f || b.blast >= 0.0f))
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
		if (alpha && bomb != nullptr)
		{
			if (frame - bomb->ignite > 10.0f)
				bomb->ignite = frame;	// (the gas fell a while first)
			return 0.0f;
		}
		if (bomb == nullptr)
			bomb = openBomb(*pos, frame - 0.5f * FPS, alpha);	// (its opening was not seen: out of the fog of war since)
		// (no room for another cloud: its systems are known as classic ones, not taken for the next bomb's)
		s_origins.push_back({ pos->x, pos->y, frame, bomb != nullptr, alpha });
		if (bomb != nullptr)
			bomb->ignite = frame;
		return 0.0f;
	}
	if (bomb == nullptr)
		return 0.0f;
	// a bomb that stays classic ends with this same effect: the nearer one of the two has just gone off
	for (const Origin& o : s_origins)
		if (!o.fuel && frame - o.frame <= 140.0f && distance2(o.x, o.y, pos->x, pos->y) < best)
			return 0.0f;
	bomb->blast = frame;
	return s_available ? (bomb->alpha ? ZHRFuelAir::ALPHA_SIZE : 1.0f) : 0.0f;
}

void W3DRemasterFuelAir_FrameBegin(float now, bool available)
{
	if (now + 2.0f < s_now)
	{
		// another game
		s_bombs.clear();
		s_origins.clear();
		s_owned.clear();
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
		const ZHRFuelAir::Times t = { since(b.open), since(b.ignite), b.alpha && b.blast >= 0.0f ? since(b.blast) * ZHRFuelAir::ALPHA_PACE : since(b.blast) };
		if (ZHRFuelAir::over(t))
		{
			s_bombs[i] = s_bombs.back();
			s_bombs.pop_back();
			continue;
		}
		W3DRemasterCloudDesc d;
		if (s_available && ZHRFuelAir::cloudAt(t, b.x, b.y, b.z, b.slopeX, b.slopeY, b.seed, night, d, b.alpha ? ZHRFuelAir::ALPHA_SIZE : 1.0f))
			W3DRemasterClouds_Add(d);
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
	if (part->second == ALPHA_PUFF && sys->getFirstParticle() == nullptr)
		return false;	// (nothing to draw, and nothing to tell its place by)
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
