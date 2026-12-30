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
// 0 Hour Remastered (black napalm): see W3DRemasterNapalm.h. DRAWING ONLY.

#include <math.h>
#include <unordered_map>
#include <vector>

#include "Common/FramePacer.h"
#include "Common/GlobalData.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/RemasterHeatHaze.h"
#include "GameClient/RemasterNewFire.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "W3DDevice/GameClient/W3DRemasterFireArtMath.h"
#include "W3DDevice/GameClient/W3DRemasterNapalm.h"
#include "W3DDevice/GameClient/W3DRemasterNapalmMath.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
	const float FPS = (float)LOGICFRAMES_PER_SECOND;
	const float SAME_PLACE = 45.0f;	///< hits this close to each other burn as one fire
	const float MANY_FROM = 40.0f, MANY_OVER = 85.0f;	///< flames of the low fire: more than one missile leaves
	const size_t MOST = 16;			///< fires at once (more of them are drawn as flame pictures)

	struct Place
	{
		int id;
		float x, y, z, slopeX, slopeY, seed;
		float lit, hit, out;	///< logic frames: first lit, last hit, last seen burning
		float main, low, storm, wide;
		float sumMain, sumLow, sumStorm, sumX, sumY, sumWide;	///< of this frame
		int systems;
		float struck;	///< lit by a hit (1 = with a fire field, a missile's)
		float many;
		bool drawn;		///< its cloud found room this frame (or it needs none)
	};
	std::vector<Place> s_places;
	std::unordered_map<int, int> s_mine, s_mineNext;	///< particle system number -> its fire's id (0 = drawn as flame pictures)
	int s_lastId = 0;
	float s_now = 0.0f;

	// hot air: the strongest few only (laser beams share the same short list)
	const int MOST_HEATS = 8;
	struct Heat { float x, y, z, r, k; };
	Heat s_heat[MOST_HEATS];
	int s_heats = 0;

	void addHeat(float x, float y, float z, float r, float k)
	{
		int at = s_heats;
		if (s_heats < MOST_HEATS)
			++s_heats;
		else
		{
			at = 0;
			for (int i = 1; i < MOST_HEATS; ++i)
				if (s_heat[i].k < s_heat[at].k)
					at = i;
			if (s_heat[at].k >= k)
				return;
		}
		s_heat[at] = { x, y, z, r, k };
	}

	Place* placeOf(int id)
	{
		for (Place& p : s_places)
			if (p.id == id)
				return &p;
		return nullptr;
	}

	/// The fire a new system belongs to (0 = no room)
	int join(const Coord3D& at, bool hit)
	{
		Place* best = nullptr;
		float least = SAME_PLACE * SAME_PLACE;
		for (Place& p : s_places)
		{
			const float dx = p.x - at.x, dy = p.y - at.y, d = dx * dx + dy * dy;
			if (d < least && s_now - p.out < 0.5f * FPS)
			{
				least = d;
				best = &p;
			}
		}
		if (best == nullptr)
		{
			if (s_places.size() >= MOST || TheTerrainLogic == nullptr)
				return 0;
			Place p = {};
			p.id = ++s_lastId;
			p.x = at.x;
			p.y = at.y;
			const float ground = TheTerrainLogic->getGroundHeight(at.x, at.y), reach = 40.0f;
			p.z = at.z - ground > 24.0f ? at.z - 4.0f : ground;	// (a bridge, a roof)
			if (p.z == ground)
			{
				p.slopeX = ZhrCloudsMath::clampf((TheTerrainLogic->getGroundHeight(at.x + reach, at.y) - TheTerrainLogic->getGroundHeight(at.x - reach, at.y)) / (2.0f * reach), -0.3f, 0.3f);
				p.slopeY = ZhrCloudsMath::clampf((TheTerrainLogic->getGroundHeight(at.x, at.y + reach) - TheTerrainLogic->getGroundHeight(at.x, at.y - reach)) / (2.0f * reach), -0.3f, 0.3f);
			}
			p.seed = fmodf(fabsf(at.x * 0.37f + at.y * 0.73f), 1000.0f);
			p.lit = p.hit = p.out = s_now;
			p.struck = hit ? 0.75f : 0.0f;
			p.drawn = true;
			s_places.push_back(p);
			best = &s_places.back();
			hit = false;
			if (s_lastId <= 12)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNapalm: fire %d at (%.0f, %.0f, %.0f), frame %.0f", s_lastId, (double)p.x, (double)p.y, (double)p.z, (double)s_now);
		}
		if (hit)
		{
			if (s_now - best->hit > 1.2f * FPS)	// (a salvo is one splash)
				best->hit = s_now;
		}
		return best->id;
	}
}

bool W3DRemasterNapalm_PlaceOf(ParticleSystem* sys, Coord3D& at, bool guess)
{
	sys->getPosition(&at);
	const Object* obj = sys->getAttachedObject() != INVALID_ID && TheGameLogic != nullptr ? TheGameLogic->findObjectByID(sys->getAttachedObject()) : nullptr;
	const Drawable* draw = sys->getAttachedDrawable() != INVALID_DRAWABLE_ID && TheGameClient != nullptr ? TheGameClient->findDrawableByID(sys->getAttachedDrawable()) : nullptr;
	const Coord3D* on = draw != nullptr ? draw->getPosition() : obj != nullptr ? obj->getPosition() : nullptr;
	if (on != nullptr)
	{
		at = *on;
		return true;
	}
	if (sys->getAttachedObject() == INVALID_ID && sys->getAttachedDrawable() == INVALID_DRAWABLE_ID && (at.x != 0.0f || at.y != 0.0f))
		return true;
	// what it hung on is gone: it goes on burning where it was
	const auto was = s_mine.find((int)sys->getSystemID());
	if (const Place* place = was != s_mine.end() ? placeOf(was->second) : nullptr)
	{
		at.x = place->x;
		at.y = place->y;
		at.z = place->z;
		return true;
	}
	if (!guess)
		return false;
	int n = 0;
	Coord3D sum = { 0.0f, 0.0f, 0.0f };
	float low = 0.0f;
	for (Particle* p = sys->getFirstParticle(); p != nullptr; p = p->m_systemNext, ++n)
	{
		const Coord3D* pos = p->getPosition();
		sum.x += pos->x;
		sum.y += pos->y;
		low = n == 0 || pos->z < low ? pos->z : low;
	}
	if (n == 0)
		return false;
	at.x = sum.x / (float)n;
	at.y = sum.y / (float)n;
	at.z = low;	// (its particles climb)
	return true;
}

bool W3DRemasterNapalm_Owns(ParticleSystem* sys)
{
	if (s_mine.empty())
		return false;
	const auto it = s_mine.find((int)sys->getSystemID());
	if (it == s_mine.end() || it->second == 0)
		return false;
	const Place* p = placeOf(it->second);
	return p != nullptr && p->drawn;	// (no room for its cloud: the flame pictures)
}

bool W3DRemasterNapalm_Near(float x, float y, float reach)
{
	for (const Place& p : s_places)
	{
		const float dx = p.x - x, dy = p.y - y;
		if (p.drawn && dx * dx + dy * dy < reach * reach)
			return true;
	}
	return false;
}

void W3DRemasterNapalm_Forget()
{
	s_places.clear();
	s_mine.clear();
}

void W3DRemasterNapalm_Frame(const std::list<ParticleSystem*>& systems, std::vector<ZHRJet::Puff>& puffs)
{
	if (TheGameLogic == nullptr)
		return;
	const float phase = (TheFramePacer != nullptr && TheFramePacer->isSmoothMotion()) ? (float)TheFramePacer->getLogicFramePhase() : 1.0f;
	const float now = (float)TheGameLogic->getFrame() - 1.0f + phase, passed = ZhrCloudsMath::clampf((now - s_now) / FPS, 0.0f, 0.1f);
	if (now + 2.0f < s_now)
		W3DRemasterNapalm_Forget();
	s_now = now;
	if (!W3DRemasterClouds_DrawingBlasts())
	{
		W3DRemasterNapalm_Forget();	// 3D clouds off: the flame pictures
		return;
	}
	for (Place& p : s_places)
	{
		p.sumMain = p.sumLow = p.sumStorm = p.sumX = p.sumY = p.sumWide = 0.0f;
		p.systems = 0;
	}
	s_mineNext.clear();
	s_heats = 0;
	for (ParticleSystem* sys : systems)
	{
		if (sys == nullptr || RemasterNewFire_KindOf(sys) != ZHRFire::KIND_ART)
			continue;
		const Int role = RemasterNewFire_FlameRole(sys);
		if (role < ZHRArt::BLACK_FIRE || role > ZHRArt::BLACK_FIELD)
			continue;
		Coord3D at;
		if (!W3DRemasterNapalm_PlaceOf(sys, at, false))
			continue;
		const int number = (int)sys->getSystemID();
		const auto known = s_mine.find(number);
		const int id = known != s_mine.end() ? known->second : join(at, role == ZHRArt::BLACK_FIRE || role == ZHRArt::BLACK_FIELD);
		s_mineNext[number] = id;
		Place* place = placeOf(id);
		if (place == nullptr)
		{
			s_mineNext[number] = 0;
			continue;
		}
		float sum = 0.0f;
		for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
		{
			const UnsignedInt life = p->m_lifetime, left = p->getLifetimeLeft();
			const float age = life > 0 && left < life ? 1.0f - (float)left / (float)life : 0.0f;
			sum += ZHRJet::smooth(0.0f, 0.12f, age) * (1.0f - (role == ZHRArt::BLACK_FIRE ? ZHRJet::smooth(0.18f, 0.85f, age) : ZHRJet::smooth(0.35f, 1.0f, age)));
		}
		(role == ZHRArt::BLACK_FIRE ? place->sumLow : role == ZHRArt::BLACK_FIELD ? place->sumMain : place->sumStorm) += sum;
		const float dx = at.x - place->x, dy = at.y - place->y;
		place->sumX += dx;
		place->sumY += dy;
		place->sumWide += sqrtf(dx * dx + dy * dy);
		++place->systems;
	}
	s_mine.swap(s_mineNext);
	float night = 0.0f;
	if (TheGlobalData != nullptr)
	{
		const RGBColor& dl = TheGlobalData->m_terrainDiffuse[0];
		night = ZHRNuke::nightAmount(dl.red, dl.green, dl.blue, TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT);
	}
	for (size_t i = 0; i < s_places.size();)
	{
		Place& p = s_places[i];
		// (the particles come and go in handfuls: eased)
		const float ease = 1.0f - expf(-passed * 9.0f);
		p.main += (ZhrCloudsMath::clampf(p.sumMain / 55.0f, 0.0f, 1.0f) - p.main) * ease;
		p.low += (ZhrCloudsMath::clampf(p.sumLow / 32.0f, 0.0f, 1.0f) - p.low) * ease;
		p.storm += (ZhrCloudsMath::clampf(p.sumStorm / 55.0f, 0.0f, 1.0f) - p.storm) * ease * 0.5f;
		p.many += (ZhrCloudsMath::clampf((p.sumLow - MANY_FROM) / MANY_OVER, 0.0f, 1.0f) - p.many) * ease * 0.3f;
		if (p.sumMain > 0.0f)
			p.struck = 1.0f;
		if (p.systems > 0)
		{
			const float slow = (1.0f - expf(-passed * 4.0f)) / (float)p.systems;
			p.x += p.sumX * slow;
			p.y += p.sumY * slow;
			p.wide += p.sumWide * slow - p.wide * slow * (float)p.systems;
		}
		if (p.systems > 0 || p.main > 0.02f || p.low > 0.02f || p.storm > 0.02f)
			p.out = s_now;
		if (s_now - p.out > ZHRNapalm::SMOKE_STAYS * FPS)
		{
			s_places[i] = s_places.back();
			s_places.pop_back();
			continue;
		}
		ZHRNapalm::Fire f;
		f.age = (s_now - p.lit) / FPS;
		f.hit = (s_now - p.hit) / FPS;
		f.main = p.main;
		f.low = p.low;
		f.storm = p.storm;
		f.gone = (s_now - p.out) / FPS;
		f.wide = p.wide;
		f.struck = p.struck;
		f.many = p.many;
		W3DRemasterCloudDesc d;
		if (ZHRNapalm::cloudAt(f, p.x, p.y, p.z, p.slopeX, p.slopeY, p.seed, night, d))
			p.drawn = W3DRemasterClouds_Add(d);
		else
			p.drawn = true;
		if (p.drawn)
		{
			ZHRJet::Puff drops[ZHRNapalm::DROP_PUFFS];
			const int n = ZHRNapalm::dropsAt(f.hit, p.x, p.y, p.z, (unsigned)(p.seed * 13.0f), drops);
			puffs.insert(puffs.end(), drops, drops + n);
			const float hot = p.main > p.storm ? p.main : p.storm, R = p.storm > 0.5f ? 55.0f : 38.0f;
			// hot air over it, and once racing outward with the hit
			if (hot > 0.05f)
				addHeat(p.x, p.y, p.z + 1.2f * R, 0.9f * R, 0.75f * hot);
			if (f.hit < 0.55f)
				for (int j = 0; j < 3; ++j)
				{
					const float a = 2.0944f * (float)j + p.seed, r = 8.0f + 75.0f * f.hit;
					addHeat(p.x + cosf(a) * r, p.y + sinf(a) * r, p.z + 6.0f, 20.0f + 26.0f * f.hit, 0.9f * (1.0f - f.hit / 0.55f));
				}
		}
		++i;
	}
	for (int i = 0; i < s_heats; ++i)
		RemasterHeatHaze_NoteHeat(s_heat[i].x, s_heat[i].y, s_heat[i].z, s_heat[i].r, s_heat[i].k);
}
