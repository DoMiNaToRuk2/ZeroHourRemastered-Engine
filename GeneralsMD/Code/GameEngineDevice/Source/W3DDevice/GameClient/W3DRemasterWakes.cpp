/*
**	0 Hour Remastered: water wakes and splashes (RemasterWaterWakes = Off (default) / On; -remasterWaterWakes on|off).
**
**	Drawing only. Once per frame of the main 3D view, right after the water is drawn:
**	  - every unit standing in a part of the map that has water (a coarse grid built from read-only TerrainLogic::isUnderwater
**	    queries when the map changes) is looked at: where it is, how fast it moves (its position change between logic
**	    frames), whether it floats on the water, wades through it or flies over it;
**	  - a unit moving on the water drops foam at its stern every few world units (churned white water + the two drifting arms
**	    of a V-wake), throws bow spray at speed, and a floating unit standing still sends out a gentle ring now and then;
**	  - a unit driving into or out of the water splashes; anything falling into the water (shells, missiles, wrecks,
**	    aircraft) splashes where it crosses the surface or where it disappears just above it;
**	  - the foam, rings and drops (W3DRemasterWakesSim.h: capped pools, fade over a few seconds) are drawn in three batched
**	    draws with the game's own water particle textures, lit like our water's foam and thinned out at the shore.
**	Nothing is spawned for units that are hidden, stealthed or under the shroud. GameClientRandom only; positions are only
**	read; no object, visibility or shroud change; nothing the logic reads.
*/

#include "W3DDevice/GameClient/W3DRemasterWakes.h"
#include "W3DDevice/GameClient/W3DRemasterWakesSim.h"
#include "W3DDevice/GameClient/W3DRemasterRotorWash.h"	// its spray on water uses these pools

#include <math.h>
#include <stdio.h>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <mmsystem.h>

#include "Common/GlobalData.h"
#include "Common/GameType.h"
#include "GameClient/ClientRandomValue.h"	// GameClientRandom only (never the logic's random numbers)
#include "Common/ThingTemplate.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/rinfo.h"
#include "WW3D2/camera.h"
#include "WW3D2/texture.h"
#include "WW3D2/vertmaterial.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)

	int resolveMode()
	{
		if (TheGlobalData == nullptr)
			return 0;
		int mode = TheGlobalData->m_remasterWaterWakes ? 1 : 0;
		const AsciiString& sw = TheGlobalData->m_remasterWaterWakesSwitch;
		if (!sw.isEmpty())
		{
			if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0 || sw.compareNoCase("no") == 0)
				mode = 0;
			else if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("yes") == 0)
				mode = 1;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: unknown -remasterWaterWakes '%s' (known: on, off); the Options.ini value is used", sw.str());
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: %s", mode ? "on" : "off");
		return mode;
	}

	float rnd01()
	{
		return GameClientRandomValueReal(0.0f, 1.0f);
	}

	// ---- the coarse "is there water here" grid (built a few rows per frame when the map changes)
	const float CELL = 40.0f;
	AsciiString s_gridMap;
	std::vector<unsigned char> s_wet;	///< 1 = water in the cell, 2 = next to such a cell
	int s_gw = 0, s_gh = 0, s_gridRow = 0;
	float s_gx0 = 0.0f, s_gy0 = 0.0f;
	bool s_gridDone = false;
	int s_wetCells = 0;

	void gridReset()
	{
		Region3D ext;
		TheTerrainLogic->getExtent(&ext);
		s_gx0 = ext.lo.x - CELL;
		s_gy0 = ext.lo.y - CELL;
		s_gw = (int)((ext.hi.x - ext.lo.x) / CELL) + 3;
		s_gh = (int)((ext.hi.y - ext.lo.y) / CELL) + 3;
		if (s_gw < 1 || s_gh < 1 || s_gw > 2000 || s_gh > 2000)
			s_gw = s_gh = 0;
		s_wet.assign((size_t)s_gw * (size_t)s_gh, 0);
		s_gridRow = 0;
		s_gridDone = false;
		s_wetCells = 0;
	}

	void gridBuildSome()
	{
		if (s_gridDone)
			return;
		const int rowsPerFrame = 12;
		for (int n = 0; n < rowsPerFrame && s_gridRow < s_gh; ++n, ++s_gridRow)
		{
			const int j = s_gridRow;
			for (int i = 0; i < s_gw; ++i)
			{
				const float cx = s_gx0 + (i + 0.5f) * CELL, cy = s_gy0 + (j + 0.5f) * CELL;
				static const float off[5][2] = { { 0.0f, 0.0f }, { -0.3f, -0.3f }, { 0.3f, -0.3f }, { -0.3f, 0.3f }, { 0.3f, 0.3f } };
				for (int k = 0; k < 5; ++k)
				{
					if (TheTerrainLogic->isUnderwater(cx + off[k][0] * CELL, cy + off[k][1] * CELL))
					{
						s_wet[(size_t)j * s_gw + i] = 1;
						++s_wetCells;
						break;
					}
				}
			}
		}
		if (s_gridRow >= s_gh)
		{
			// mark the neighbours, so units approaching the shore are already watched
			for (int j = 0; j < s_gh; ++j)
				for (int i = 0; i < s_gw; ++i)
					if (s_wet[(size_t)j * s_gw + i] == 1)
						for (int dj = -1; dj <= 1; ++dj)
							for (int di = -1; di <= 1; ++di)
							{
								const int a = i + di, b = j + dj;
								if (a >= 0 && b >= 0 && a < s_gw && b < s_gh && s_wet[(size_t)b * s_gw + a] == 0)
									s_wet[(size_t)b * s_gw + a] = 2;
							}
			s_gridDone = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: map '%s': %d of %d grid cells have water", s_gridMap.str(), s_wetCells, s_gw * s_gh);
		}
	}

	bool gridWet(float x, float y)
	{
		if (!s_gridDone || s_wetCells == 0)
			return false;
		const int i = (int)floorf((x - s_gx0) / CELL), j = (int)floorf((y - s_gy0) / CELL);
		if (i < 0 || j < 0 || i >= s_gw || j >= s_gh)
			return false;
		return s_wet[(size_t)j * s_gw + i] != 0;
	}

	// ---- the units being watched
	struct Track
	{
		float x = 0, y = 0, z = 0;			///< position at the last logic frame seen
		float vx = 0, vy = 0, vz = 0;		///< world units / s
		float speed = 0;					///< smoothed horizontal speed
		unsigned int logicFrame = 0;
		int state = ZHRWakes::STATE_DRY;
		float waterZ = 0, depth = 0;
		float distAcc = 0, ringTimer = 0, sprayCarry = 0, cooldown = 0;
		float radius = 5;
		unsigned int seen = 0;
		bool projectile = false, aircraft = false, visible = false, splashed = false;
	};
	std::unordered_map<unsigned int, Track> s_tracks;
	unsigned int s_tick = 0;
	unsigned int s_lastLogicFrame = 0;
	/// The drawables update() looks at (an object, not a structure / immobile / bridge, standing on a wet cell), in
	/// drawable-list order. They depend on the logic only (positions), so the list is made once per logic frame and
	/// again when a drawable joins or leaves the list; the draws in between reuse it.
	std::vector<Drawable*> s_wetDrawables;
	unsigned int s_wetFrame = 0;
	UnsignedInt s_wetVersion = 0;
	bool s_wetValid = false;
	DWORD s_lastTime = 0;

	ZHRWakes::World s_world;
	int s_wakeUnits = 0, s_splashes = 0, s_entries = 0, s_impacts = 0;
	bool s_loggedWake = false, s_loggedSplash = false, s_loggedDraw = false, s_loggedImpact = false, s_loggedEntry = false;

	// ---- testing aid: a virtual boat (effects only)
	struct Demo
	{
		bool parsed = false, active = false, placed = false;
		int frame = 0, start = 1;
		float height = 0.0f;
		float cx = 0, cy = 0, waterZ = 0, angle = 0, splashTimer = 0.5f, bigTimer = 3.0f, carry = 0, dist = 0, ringTimer = 0;
	} s_demo;

	TextureClass* s_texFoam = nullptr;
	TextureClass* s_texRing = nullptr;
	TextureClass* s_texDrop = nullptr;
	bool s_texLoaded = false;

	void loadTextures()
	{
		if (s_texLoaded)
			return;
		s_texLoaded = true;
		WW3DAssetManager* am = WW3DAssetManager::Get_Instance();
		if (am == nullptr)
			return;
		s_texFoam = am->Get_Texture("EXWater01.tga");	// the aircraft carrier's wake foam
		s_texRing = am->Get_Texture("EXShockWav.tga");	// the battleship's water ripples
		s_texDrop = am->Get_Texture("EXWater04.tga");	// the splash drops
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: textures foam %s, ring %s, drop %s",
			s_texFoam ? "ok" : "missing", s_texRing ? "ok" : "missing", s_texDrop ? "ok" : "missing");
	}

	void onMapChange()
	{
		s_gridMap = TheGlobalData->m_mapName;
		gridReset();
		s_tracks.clear();
		s_world.clear();
		s_demo.active = false;
		s_demo.placed = false;
		s_loggedWake = s_loggedSplash = s_loggedDraw = s_loggedImpact = s_loggedEntry = false;
	}

	void splashAt(float x, float y, float waterZ, float strength)
	{
		ZHRWakes::emitSplash(s_world, x, y, waterZ, strength, rnd01);
		++s_splashes;
		if (!s_loggedSplash)
		{
			s_loggedSplash = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: first splash at (%.0f, %.0f), strength %.2f", (double)x, (double)y, (double)strength);
		}
	}

	bool active()
	{
		if (TheGlobalData == nullptr || TheGameLogic == nullptr || TheGameClient == nullptr || TheTerrainLogic == nullptr || TheTerrainRenderObject == nullptr)
			return false;
		if (s_mode < 0)
			s_mode = resolveMode();
		// switch off: nothing, except that the testing aid -remasterWaterWakesDemo still points the pause camera at its water
		// (so an Off picture shows the same view as the On one); no effect is made or drawn then
		// (RemasterRotorWash on: the pools still run for its spray, the wakes' own effects stay off)
		// The shell map behind the menus gets the wakes like every map (user 2026-12-16); the testing aid never runs there (kept:
		// it points the camera, which the shell map's own script drives).
		const bool demoHere = !TheGlobalData->m_remasterWaterWakesDemo.isEmpty() && !TheGameLogic->isInShellGame();
		if ((s_mode == 0 && !demoHere && !W3DRemasterRotorWash_On()) || TheGlobalData->m_mapName.isEmpty())
			return false;
		if (TheGlobalData->m_mapName != s_gridMap)
			onMapChange();
		return true;
	}

	void demoStep(float dt)
	{
		Demo& d = s_demo;
		if (!d.parsed)
		{
			d.parsed = true;
			const char* spec = TheGlobalData->m_remasterWaterWakesDemo.str();
			if (spec == nullptr || *spec == '\0' || sscanf(spec, "%d,%d,%f", &d.frame, &d.start, &d.height) < 1 || d.frame <= 0)
				d.frame = 0;
		}
		if (d.frame <= 0 || !s_gridDone || (int)TheGameLogic->getFrame() < d.frame)
			return;
		if (!d.placed)
		{
			d.placed = true;
			// the open water nearest to the start waypoint: a 60-unit circle round it must be water all round
			AsciiString wp;
			wp.format("Player_%d_Start", d.start);
			Coord3D from;
			Region3D ext;
			TheTerrainLogic->getExtent(&ext);
			from.set((ext.lo.x + ext.hi.x) * 0.5f, (ext.lo.y + ext.hi.y) * 0.5f, 0.0f);
			if (Waypoint* w = TheTerrainLogic->getWaypointByName(wp))
				from = *w->getLocation();
			float best = 1e30f;
			for (int j = 0; j < s_gh; ++j)
				for (int i = 0; i < s_gw; ++i)
				{
					if (s_wet[(size_t)j * s_gw + i] != 1)
						continue;
					const float cx = s_gx0 + (i + 0.5f) * CELL, cy = s_gy0 + (j + 0.5f) * CELL;
					const float dd = (cx - from.x) * (cx - from.x) + (cy - from.y) * (cy - from.y);
					if (dd >= best)
						continue;
					bool ok = true;
					Real wz = 0, tz = 0;
					for (int k = 0; k < 12 && ok; ++k)
					{
						const float a = k * 0.5235988f;
						ok = TheTerrainLogic->isUnderwater(cx + cosf(a) * 60.0f, cy + sinf(a) * 60.0f, &wz, &tz) && wz - tz > 1.5f;
					}
					if (ok && TheTerrainLogic->isUnderwater(cx, cy, &wz, &tz) && wz - tz > 1.5f)
					{
						best = dd;
						d.cx = cx; d.cy = cy; d.waterZ = wz;
					}
				}
			if (best < 1e29f)
			{
				d.active = true;
				// the pause camera of the picture run looks at the demo water (testing aid only)
				AsciiString cam;
				cam.format("%.1f,%.1f,%.1f", (double)d.cx, (double)d.cy, (double)(d.height > 0.0f ? d.height : 260.0f));
				TheWritableGlobalData->m_remasterPauseCamera = cam;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: demo boat circles on the water at (%.0f, %.0f), surface %.1f; pause camera '%s'",
					(double)d.cx, (double)d.cy, (double)d.waterZ, cam.str());
			}
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: demo: no open water found near %s", wp.str());
		}
		if (!d.active || !(dt > 0.0f) || s_mode == 0)
			return;
		// boat 1 circles (radius 50, speed 34, size 14); boat 2 stands still beside it; shells keep landing around
		const float R = 50.0f, speed = 34.0f, size = 14.0f;
		d.angle += dt * speed / R;
		const float x = d.cx + cosf(d.angle) * R, y = d.cy + sinf(d.angle) * R;
		const float hx = -sinf(d.angle), hy = cosf(d.angle);
		d.dist += dt * speed;
		while (d.dist >= ZHRWakes::wakeSpacing(size))
		{
			d.dist -= ZHRWakes::wakeSpacing(size);
			ZHRWakes::emitWake(s_world, x, y, d.waterZ, hx, hy, speed, size, false, rnd01);
		}
		ZHRWakes::emitBowSpray(s_world, x, y, d.waterZ, hx, hy, speed, size, dt, d.carry, rnd01);
		d.ringTimer -= dt;
		if (d.ringTimer <= 0.0f)
		{
			d.ringTimer = 1.8f + 0.8f * rnd01();
			ZHRWakes::emitRing(s_world, d.cx + 110.0f, d.cy, d.waterZ, size * 0.8f, size * 1.9f, 3.2f, 0.22f);
		}
		d.splashTimer -= dt;
		if (d.splashTimer <= 0.0f)
		{
			d.splashTimer = 0.9f + 0.6f * rnd01();
			const float a = rnd01() * 6.2831853f, r = 30.0f + 90.0f * rnd01();
			Real wz = 0, tz = 0;
			const float sx = d.cx + cosf(a) * r, sy = d.cy + sinf(a) * r;
			if (TheTerrainLogic->isUnderwater(sx, sy, &wz, &tz))
				splashAt(sx, sy, wz, 0.3f + 0.9f * rnd01());
		}
		d.bigTimer -= dt;
		if (d.bigTimer <= 0.0f)
		{
			d.bigTimer = 6.0f;
			splashAt(d.cx - 60.0f, d.cy + 40.0f, d.waterZ, 2.6f);	// an aircraft wreck
		}
	}

	/// Look at every unit in a part of the map with water; drop the effects.
	void update()
	{
		const DWORD now = timeGetTime();
		float dt = s_lastTime == 0 ? 0.0f : (float)(now - s_lastTime) / 1000.0f;
		s_lastTime = now;
		if (dt > 0.1f) dt = 0.1f;
		if (dt < 0.0f) dt = 0.0f;
		if (TheGameLogic->isGamePaused())
			dt = 0.0f;

		gridBuildSome();
		ZHRWakes::step(s_world, dt);
		if (!s_gridDone || s_wetCells == 0)
		{
			s_wetValid = false;
			return;
		}
		if (!TheGameLogic->isInShellGame())	// kept: no testing aid on the shell map (see active())
			demoStep(dt);
		if (s_mode == 0)
		{
			s_wetValid = false;
			return;	// the demo's camera only
		}

		++s_tick;
		const unsigned int frame = TheGameLogic->getFrame();
		const bool newLogic = frame != s_lastLogicFrame;
		s_lastLogicFrame = frame;

		// Walk the whole list (and note the wet drawables) on a new logic frame or a changed list, else only the noted
		// ones: the dry ones were already handled on this logic frame and nothing they depend on has changed.
		const bool rebuild = !s_wetValid || s_wetFrame != frame || s_wetVersion != TheRemasterDrawableListVersion;
		if (rebuild)
		{
			s_wetDrawables.clear();
			s_wetFrame = frame;
			s_wetVersion = TheRemasterDrawableListVersion;
			s_wetValid = true;
		}
		const size_t wetCount = s_wetDrawables.size();
		size_t wetIndex = 0;
		for (Drawable* draw = rebuild ? TheGameClient->firstDrawable() : (wetCount > 0 ? s_wetDrawables[0] : nullptr); draw != nullptr;
			draw = rebuild ? draw->getNextDrawable() : (++wetIndex < wetCount ? s_wetDrawables[wetIndex] : nullptr))
		{
			const Object* obj = draw->getObject();
			if (obj == nullptr)
				continue;
			const Coord3D* pos = draw->getPosition();
			const unsigned int id = (unsigned int)draw->getID();
			if (rebuild)
			{
				if (draw->isKindOf(KINDOF_STRUCTURE) || draw->isKindOf(KINDOF_IMMOBILE) || draw->isKindOf(KINDOF_BRIDGE))
					continue;
				if (!gridWet(pos->x, pos->y))
				{
					if (!s_tracks.empty())
					{
						auto dry = s_tracks.find(id);
						if (dry != s_tracks.end())
							s_tracks.erase(dry);	// left the wet part of the map (not a disappearance)
					}
					continue;
				}
				s_wetDrawables.push_back(draw);
			}
			auto it = s_tracks.find(id);
			Real waterZ = 0.0f, terrainZ = 0.0f;
			const bool under = TheTerrainLogic->isUnderwater(pos->x, pos->y, &waterZ, &terrainZ);
			const int state = ZHRWakes::classify(under, pos->z, waterZ, terrainZ);
			const bool visible = !draw->isDrawableEffectivelyHidden() && !draw->getFullyObscuredByShroud();
			if (it == s_tracks.end())
			{
				Track t;
				t.x = pos->x; t.y = pos->y; t.z = pos->z;
				t.logicFrame = frame;
				t.state = state;
				t.waterZ = waterZ; t.depth = waterZ - terrainZ;
				t.radius = obj->getGeometryInfo().getBoundingCircleRadius();
				t.projectile = draw->isKindOf(KINDOF_PROJECTILE);
				t.aircraft = draw->isKindOf(KINDOF_AIRCRAFT);
				t.visible = visible;
				t.seen = s_tick;
				t.ringTimer = 0.5f + rnd01();
				s_tracks[id] = t;
				continue;
			}
			Track& t = it->second;
			t.seen = s_tick;
			t.cooldown -= dt;
			if (newLogic && frame > t.logicFrame)
			{
				const float secs = (float)(frame - t.logicFrame) / (float)LOGICFRAMES_PER_SECOND;
				const float dx = pos->x - t.x, dy = pos->y - t.y, dz = pos->z - t.z;
				const float jump = sqrtf(dx * dx + dy * dy);
				if (jump > 400.0f)
				{
					t.x = pos->x; t.y = pos->y; t.z = pos->z; t.logicFrame = frame;	// teleported: no effects
					continue;
				}
				t.vx = dx / secs; t.vy = dy / secs; t.vz = dz / secs;
				const float sp = jump / secs;
				t.speed = t.speed * 0.5f + sp * 0.5f;
				const int prevState = t.state;
				const float prevZ = t.z;
				const float prevWaterZ = t.waterZ;
				// falling into the water: shells, missiles, wrecks, aircraft
				if (under && prevZ > waterZ + 3.0f && pos->z <= waterZ + 1.0f && t.vz < -12.0f && !t.splashed)
				{
					t.splashed = true;
					if (visible)
					{
						splashAt(pos->x, pos->y, waterZ, ZHRWakes::impactStrength(t.radius, -t.vz, t.aircraft) + (t.projectile ? 0.35f : 0.0f));
						++s_impacts;
						if (!s_loggedImpact)
						{
							s_loggedImpact = true;
							NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: first impact splash: %s falling at %.0f", draw->getTemplate()->getName().str(), (double)-t.vz);
						}
					}
				}
				// driving into / out of the water
				const bool wasIn = prevState == ZHRWakes::STATE_FLOAT || prevState == ZHRWakes::STATE_FORD;
				const bool isIn = state == ZHRWakes::STATE_FLOAT || state == ZHRWakes::STATE_FORD;
				if (wasIn != isIn && prevState != ZHRWakes::STATE_AIR && state != ZHRWakes::STATE_AIR && !t.projectile && t.speed > 4.0f && t.cooldown <= 0.0f)
				{
					t.cooldown = 1.5f;
					if (visible)
					{
						const float wz = isIn ? waterZ : prevWaterZ;
						splashAt(pos->x, pos->y, wz, ZHRWakes::clampf(0.35f + t.radius * 0.03f, 0.35f, 1.2f));
						++s_entries;
						if (!s_loggedEntry)
						{
							s_loggedEntry = true;
							NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: first %s splash: %s", isIn ? "entry" : "exit", draw->getTemplate()->getName().str());
						}
					}
				}
				// the wake: foam every few units of travel
				if (isIn && !t.projectile && visible)
				{
					t.distAcc += jump;
					const float spacing = ZHRWakes::wakeSpacing(t.radius);
					int drops = 0;
					float hx = 0, hy = 0;
					if (jump > 0.01f) { hx = dx / jump; hy = dy / jump; }
					while (t.distAcc >= spacing && drops < 3 && jump > 0.01f)
					{
						t.distAcc -= spacing;
						++drops;
						ZHRWakes::emitWake(s_world, pos->x, pos->y, waterZ, hx, hy, t.speed, t.radius, state == ZHRWakes::STATE_FORD, rnd01);
					}
					if (t.distAcc > spacing)
						t.distAcc = spacing;
					if (drops > 0)
					{
						++s_wakeUnits;
						if (!s_loggedWake)
						{
							s_loggedWake = true;
							NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: first wake: %s %s at %.0f units/s (size %.1f)", draw->getTemplate()->getName().str(),
								state == ZHRWakes::STATE_FORD ? "wading" : "on the water", (double)t.speed, (double)t.radius);
						}
					}
				}
				else
					t.distAcc = 0.0f;
				t.x = pos->x; t.y = pos->y; t.z = pos->z;
				t.logicFrame = frame;
				t.state = state;
				t.waterZ = waterZ; t.depth = waterZ - terrainZ;
				t.visible = visible;
			}
			// per draw: bow spray at speed, gentle rings round a floating unit standing still
			if (visible && !t.projectile && dt > 0.0f)
			{
				const float hx = t.speed > 1.0f ? t.vx / (t.speed + 1e-3f) : 0.0f, hy = t.speed > 1.0f ? t.vy / (t.speed + 1e-3f) : 0.0f;
				if (t.state == ZHRWakes::STATE_FLOAT && t.speed > 14.0f)
				{
					const float hl = sqrtf(hx * hx + hy * hy);
					if (hl > 0.1f)
						ZHRWakes::emitBowSpray(s_world, pos->x, pos->y, t.waterZ, hx / hl, hy / hl, t.speed, t.radius, dt, t.sprayCarry, rnd01);
				}
				if ((t.state == ZHRWakes::STATE_FLOAT || t.state == ZHRWakes::STATE_FORD) && t.speed < 3.0f)
				{
					t.ringTimer -= dt;
					if (t.ringTimer <= 0.0f)
					{
						t.ringTimer = 1.8f + 0.9f * rnd01();
						const float r = ZHRWakes::clampf(t.radius, 3.0f, 40.0f);
						const bool fl = t.state == ZHRWakes::STATE_FLOAT;
						ZHRWakes::emitRing(s_world, pos->x, pos->y, t.waterZ, r * (fl ? 0.8f : 0.6f), r * (fl ? 1.9f : 1.3f), 3.2f, fl ? 0.22f : 0.12f);
					}
				}
			}
		}
		// what disappeared: a shell / missile / aircraft that vanished just above or in the water splashes there
		for (auto it = s_tracks.begin(); it != s_tracks.end();)
		{
			Track& t = it->second;
			if (t.seen == s_tick)
			{
				++it;
				continue;
			}
			if ((t.projectile || t.aircraft) && !t.splashed && t.visible && t.depth > 0.6f && t.z < t.waterZ + 20.0f && t.z > t.waterZ - 30.0f
				&& (t.vz < 0.0f || t.z < t.waterZ + 4.0f))
			{
				splashAt(t.x, t.y, t.waterZ, ZHRWakes::impactStrength(t.radius, -t.vz, t.aircraft) + (t.projectile ? 0.35f : 0.0f));
				++s_impacts;
			}
			it = s_tracks.erase(it);
		}
	}

	// ---- drawing
	struct V { float x, y, z; unsigned int c; float u, v; };
	std::vector<V> s_foamV, s_ringV, s_dropV;

	inline unsigned int argb(float r, float g, float b, float a)
	{
		auto c = [](float v) -> unsigned int { int i = (int)(v * 255.0f + 0.5f); return (unsigned int)(i < 0 ? 0 : i > 255 ? 255 : i); };
		return (c(a) << 24) | (c(r) << 16) | (c(g) << 8) | c(b);
	}

	inline void quad(std::vector<V>& out, const Vector3& c, const Vector3& a, const Vector3& b, unsigned int col)
	{
		// corners c - a - b, c - a + b, c + a + b, c + a - b
		V v;
		v.c = col;
		v.x = c.X - a.X - b.X; v.y = c.Y - a.Y - b.Y; v.z = c.Z - a.Z - b.Z; v.u = 0.0f; v.v = 0.0f; out.push_back(v);
		v.x = c.X - a.X + b.X; v.y = c.Y - a.Y + b.Y; v.z = c.Z - a.Z + b.Z; v.u = 0.0f; v.v = 1.0f; out.push_back(v);
		v.x = c.X + a.X + b.X; v.y = c.Y + a.Y + b.Y; v.z = c.Z + a.Z + b.Z; v.u = 1.0f; v.v = 1.0f; out.push_back(v);
		v.x = c.X + a.X - b.X; v.y = c.Y + a.Y - b.Y; v.z = c.Z + a.Z - b.Z; v.u = 1.0f; v.v = 0.0f; out.push_back(v);
	}

	const int BATCH_QUADS = 2000;

	/// One texture, one blend: all of `verts` in batches.
	void flush(std::vector<V>& verts, TextureClass* tex, bool additive)
	{
		const int total = (int)verts.size() / 4;
		if (total == 0 || tex == nullptr)
			return;
		ShaderClass shader;
		shader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
		shader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
		shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
		shader.Set_Texturing(ShaderClass::TEXTURING_ENABLE);
		shader.Set_Fog_Func(ShaderClass::FOG_DISABLE);
		shader.Set_Primary_Gradient(ShaderClass::GRADIENT_MODULATE);
		if (additive)
		{
			shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_ONE);
			shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE);
		}
		else
		{
			shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_SRC_ALPHA);
			shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE_MINUS_SRC_ALPHA);
		}
		Matrix4x4 identity(true);
		DX8Wrapper::Set_Transform(D3DTS_WORLD, identity);
		DX8Wrapper::Set_Shader(shader);
		DX8Wrapper::Set_Texture(0, tex);
		VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
		DX8Wrapper::Set_Material(vmat);
		REF_PTR_RELEASE(vmat);
		for (int first = 0; first < total; first += BATCH_QUADS)
		{
			const int quads = (total - first) < BATCH_QUADS ? (total - first) : BATCH_QUADS;
			DynamicVBAccessClass vb_access(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, quads * 4);
			DynamicIBAccessClass ib_access(BUFFER_TYPE_DYNAMIC_DX8, quads * 6);
			{
				DynamicVBAccessClass::WriteLockClass lock(&vb_access);
				VertexFormatXYZNDUV2 *v = lock.Get_Formatted_Vertex_Array();
				DynamicIBAccessClass::WriteLockClass lockib(&ib_access);
				unsigned short *ib = lockib.Get_Index_Array();
				if (v == nullptr || ib == nullptr)
					return;
				for (int q = 0; q < quads; ++q)
				{
					for (int k = 0; k < 4; ++k)
					{
						const V& s = verts[(size_t)(first + q) * 4 + k];
						v->x = s.x; v->y = s.y; v->z = s.z;
						v->nx = 0.0f; v->ny = 0.0f; v->nz = 1.0f;
						v->diffuse = s.c;
						v->u1 = s.u; v->v1 = s.v; v->u2 = 0.0f; v->v2 = 0.0f;
						++v;
					}
					const unsigned short b = (unsigned short)(q * 4);
					*ib++ = b; *ib++ = (unsigned short)(b + 1); *ib++ = (unsigned short)(b + 2);
					*ib++ = b; *ib++ = (unsigned short)(b + 2); *ib++ = (unsigned short)(b + 3);
				}
			}
			DX8Wrapper::Set_Index_Buffer(ib_access, 0);
			DX8Wrapper::Set_Vertex_Buffer(vb_access);
			DX8Wrapper::Draw_Triangles(0, quads * 2, 0, quads * 4);
		}
	}

	void draw(RenderInfoClass &rinfo)
	{
		loadTextures();
		const TimeOfDay tod = TheGlobalData->m_timeOfDay;
		const int ti = (tod >= TIME_OF_DAY_FIRST && tod < TIME_OF_DAY_COUNT) ? (int)tod : (int)TIME_OF_DAY_AFTERNOON;
		const GlobalData::TerrainLighting& l = TheGlobalData->m_terrainLighting[ti][0];
		const float amb[3] = { l.ambient.red, l.ambient.green, l.ambient.blue };
		const float dif[3] = { l.diffuse.red, l.diffuse.green, l.diffuse.blue };
		float fc[3];
		ZHRWakes::foamColour(amb, dif, fc);
		// the game's foam / drop textures are greyish: lift them so the foam reads as white as our water's own shore foam
		for (int i = 0; i < 3; ++i)
			fc[i] = ZHRWakes::clampf(fc[i] * 1.35f, 0.0f, 1.0f);

		s_foamV.clear(); s_ringV.clear(); s_dropV.clear();
		const float lift = 0.3f;	// above the surface (the water writes no depth; this only keeps it off the river bed)
		for (int i = 0; i < ZHRWakes::MAX_FOAM; ++i)
		{
			const ZHRWakes::Foam& f = s_world.foam.items[i];
			if (!f.used)
				continue;
			const float depth = f.z - TheTerrainRenderObject->getHeightMapHeight(f.x, f.y, nullptr);
			const float a = f.alpha * ZHRWakes::fade(f.age, f.life) * ZHRWakes::shoreFade(depth);
			if (a < 0.01f)
				continue;
			const float w = ZHRWakes::foamSize(f);
			float ax = f.ax, ay = f.ay;
			if (f.stretch <= 1.01f)
			{
				const float cs = cosf(f.spin), sn = sinf(f.spin);
				ax = cs; ay = sn;
			}
			quad(s_foamV, Vector3(f.x, f.y, f.z + lift), Vector3(ax * w * f.stretch, ay * w * f.stretch, 0.0f), Vector3(-ay * w, ax * w, 0.0f), argb(fc[0], fc[1], fc[2], a));
		}
		for (int i = 0; i < ZHRWakes::MAX_RINGS; ++i)
		{
			const ZHRWakes::Ring& g = s_world.rings.items[i];
			if (!g.used)
				continue;
			const float depth = g.z - TheTerrainRenderObject->getHeightMapHeight(g.x, g.y, nullptr);
			const float a = g.alpha * ZHRWakes::fade(g.age, g.life) * ZHRWakes::shoreFade(depth + 2.0f);
			if (a < 0.01f)
				continue;
			const float r = ZHRWakes::ringRadius(g);
			// additive: the colour carries the strength
			quad(s_ringV, Vector3(g.x, g.y, g.z + lift + 0.05f), Vector3(r, 0.0f, 0.0f), Vector3(0.0f, r, 0.0f), argb(fc[0] * a, fc[1] * a, fc[2] * a, 1.0f));
		}
		const Matrix3D& camTm = rinfo.Camera.Get_Transform();
		const Vector3 right = camTm.Get_X_Vector(), up = camTm.Get_Y_Vector();
		for (int i = 0; i < ZHRWakes::MAX_DROPS; ++i)
		{
			const ZHRWakes::Drop& d = s_world.drops.items[i];
			if (!d.used)
				continue;
			const float k = d.age / d.life;
			const float a = d.alpha * sqrtf(ZHRWakes::clampf(1.0f - k, 0.0f, 1.0f));
			if (a < 0.01f)
				continue;
			const float s = d.size * (1.0f + 0.6f * k);
			quad(s_dropV, Vector3(d.x, d.y, d.z), right * s, up * s, argb(fc[0], fc[1], fc[2], a));
		}
		flush(s_foamV, s_texFoam, false);
		flush(s_ringV, s_texRing, true);
		flush(s_dropV, s_texDrop, false);
		ShaderClass::Invalidate();
		if (!s_loggedDraw && (s_foamV.size() + s_ringV.size() + s_dropV.size()) > 0)
		{
			s_loggedDraw = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: first drawn frame: %d foam, %d rings, %d drops (3 draws), foam colour %.2f %.2f %.2f",
				(int)s_foamV.size() / 4, (int)s_ringV.size() / 4, (int)s_dropV.size() / 4, (double)fc[0], (double)fc[1], (double)fc[2]);
		}
		static unsigned int s_lastReport = 0;
		if (TheGameLogic->getFrame() >= s_lastReport + 1800 && (s_splashes + s_wakeUnits) > 0)
		{
			s_lastReport = TheGameLogic->getFrame();
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterWakes: frame %u: wake drops %d, splashes %d (impacts %d, entries/exits %d); live foam %d rings %d drops %d; watching %d units",
				s_lastReport, s_wakeUnits, s_splashes, s_impacts, s_entries, s_world.foam.count(), s_world.rings.count(), s_world.drops.count(), (int)s_tracks.size());
		}
	}
}

bool W3DRemasterWakes_On()
{
	if (s_mode < 0 && TheGlobalData != nullptr)
		s_mode = resolveMode();
	return s_mode > 0;
}

void W3DRemasterWakes_Splash(float x, float y, float waterZ, float strength)
{
	if (!active() || s_mode == 0)
		return;
	splashAt(x, y, waterZ, strength);
}

void W3DRemasterWakes_AfterWater(RenderInfoClass &rinfo)
{
	if (ShaderClass::Is_Backface_Culling_Inverted())	// not the water's mirrored pass
		return;
	if (!active())
		return;
	update();
	if ((s_mode == 0 && !W3DRemasterRotorWash_On()) || s_wetCells == 0)
		return;
	draw(rinfo);
}

ZHRWakes::World* W3DRemasterWakes_WorldForRotorWash()
{
	if (!active())
		return nullptr;
	return &s_world;
}
