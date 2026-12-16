/*
**	0 Hour Remastered: helicopter rotor wash (RemasterRotorWash = Off (default) / On; -remasterRotorWash on|off).
**
**	Drawing only. Once per frame of the main 3D view, right after the water is drawn:
**	  - every helicopter (an aircraft whose object name says Chinook / Comanche / Helix / Helicopter; W3DRemasterRotorWashSim.h)
**	    that is alive and can be seen is looked at: how high it is above the ground or the water under it;
**	  - low over ground it raises dust puffs on a ring under the rotor's edge that roll outward and round it, in the
**	    ground's own colour (TerrainVisual::getTerrainColorAt, a read-only look at the map's tile colours), lit by the map's
**	    light; low over water it makes rings, low spray and white water in the water-wakes pools (W3DRemasterWakes draws them);
**	  - the lower the helicopter, the stronger: full when nearly landed, a faint wisp at flying height.
**	Nothing is made for helicopters that are hidden, stealthed-invisible, dead or under the shroud. GameClientRandom only;
**	positions are only read; no object, visibility or shroud change; nothing the logic reads. Real time, 0 while paused.
*/

#include "W3DDevice/GameClient/W3DRemasterRotorWash.h"
#include "W3DDevice/GameClient/W3DRemasterRotorWashSim.h"
#include "W3DDevice/GameClient/W3DRemasterWakes.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"	// RemasterAutoTrim: the trim level (drawing only)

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
#include "GameClient/TerrainVisual.h"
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
		int mode = TheGlobalData->m_remasterRotorWash ? 1 : 0;
		const AsciiString& sw = TheGlobalData->m_remasterRotorWashSwitch;
		if (!sw.isEmpty())
		{
			if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0 || sw.compareNoCase("no") == 0)
				mode = 0;
			else if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("yes") == 0)
				mode = 1;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: unknown -remasterRotorWash '%s' (known: on, off); the Options.ini value is used", sw.str());
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: %s", mode ? "on" : "off");
		return mode;
	}

	float rnd01()
	{
		return GameClientRandomValueReal(0.0f, 1.0f);
	}

	struct Heli
	{
		ZHRRotor::Emitter emit;
		unsigned int seen = 0;
	};
	std::unordered_map<unsigned int, Heli> s_helis;						///< by drawable id
	std::unordered_map<const ThingTemplate*, bool> s_isRotor;			///< is this kind of object a helicopter (asked once per kind)
	unsigned int s_tick = 0;
	DWORD s_lastTime = 0;
	/// The helicopters update() looks at (an aircraft with an object and a rotor template, not a projectile), in
	/// drawable-list order. Only the template and the bound object decide it, and both are set when the drawable
	/// joins the list, so the list stays right until a drawable joins or leaves it.
	std::vector<Drawable*> s_rotorDrawables;
	UnsignedInt s_rotorVersion = 0;
	bool s_rotorValid = false;
	AsciiString s_map;

	ZHRRotor::World s_world;
	int s_watched = 0, s_washing = 0;
	bool s_loggedGround = false, s_loggedWater = false, s_loggedDraw = false;

	// ---- testing aid -remasterRotorWashDemo <frame>[,<mode>[,<start>[,<camera height>]]]
	//	mode 0: the pause camera of a picture run looks at the real helicopter with the strongest wash;
	//	mode 1: two client-only "virtual helicopters" (effects only, no model) near the start: one at height 10, one at 60;
	//	mode 2: one virtual helicopter at height 10 over the open water nearest the start.
	struct Demo
	{
		bool parsed = false, placed = false, active = false;
		int frame = 0, mode = 0, start = 1;
		float camHeight = 220.0f;
		float x[2] = { 0, 0 }, y[2] = { 0, 0 }, h[2] = { 10.0f, 60.0f };
		int count = 0;
		bool water = false;
		ZHRRotor::Emitter emit[2];
		unsigned int lastLog = 0;
		unsigned int bestId = 0;
	} s_demo;

	TextureClass* s_texDust = nullptr;
	bool s_texLoaded = false;

	void loadTextures()
	{
		if (s_texLoaded)
			return;
		s_texLoaded = true;
		WW3DAssetManager* am = WW3DAssetManager::Get_Instance();
		if (am == nullptr)
			return;
		s_texDust = am->Get_Texture("EXSmokePuf07.tga");	// the game's own soft dust puff (TreeBounceDust uses it)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: dust texture %s", s_texDust ? "ok" : "missing");
	}

	void onMapChange()
	{
		s_map = TheGlobalData->m_mapName;
		s_helis.clear();
		s_world.clear();
		s_demo.placed = false;
		s_demo.active = false;
		s_demo.bestId = 0;
		s_loggedGround = s_loggedWater = s_loggedDraw = false;
	}

	bool active()
	{
		if (TheGlobalData == nullptr || TheGameLogic == nullptr || TheGameClient == nullptr || TheTerrainLogic == nullptr || TheTerrainRenderObject == nullptr || TheTerrainVisual == nullptr)
			return false;
		if (s_mode < 0)
			s_mode = resolveMode();
		// switch off: nothing, except that the testing aid -remasterRotorWashDemo still points the pause camera (so an Off
		// picture shows the same view as the On one); no effect is made or drawn then. The shell map behind the menus gets the
		// wash like every map (user 2026-12-16); the testing aid never runs there (kept: it points the camera, which the shell
		// map's own script drives).
		const bool demoHere = !TheGlobalData->m_remasterRotorWashDemo.isEmpty() && !TheGameLogic->isInShellGame();
		if ((s_mode == 0 && !demoHere) || TheGlobalData->m_mapName.isEmpty())
			return false;
		if (TheGlobalData->m_mapName != s_map)
			onMapChange();
		return true;
	}

	/// The wash of one rotor at (x, y, z) for dt seconds. Returns its strength (0 = too high).
	float wash(ZHRRotor::Emitter& e, float x, float y, float z, float rotor, float dt, const char* who)
	{
		Real waterZ = 0.0f, bedZ = 0.0f;
		const bool overWater = TheTerrainLogic->isUnderwater(x, y, &waterZ, &bedZ) && waterZ - bedZ > 0.6f;
		const float groundZ = TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr);
		const float surface = overWater ? waterZ : groundZ;
		const float height = z - surface;
		const float s = ZHRRotor::strength(height);
		if (!(s > 0.0f) || !(dt > 0.0f))
			return s;
		if (overWater)
		{
			ZHRWakes::World* ww = W3DRemasterWakes_WorldForRotorWash();
			if (ww != nullptr)
			{
				ZHRRotor::emitWater(*ww, s_world, e, x, y, waterZ, rotor, height, s, dt, rnd01);
				if (!s_loggedWater)
				{
					s_loggedWater = true;
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: first wash on water: %s, height %.0f, strength %.2f, rotor %.0f", who, (double)height, (double)s, (double)rotor);
				}
			}
			return s;
		}
		const int n = W3DRemaster_AutoTrimLevel() >= 1 ? 0 : ZHRRotor::dustCount(e, s, rotor, dt);	// RemasterAutoTrim: no new dust while the frame rate is low (live puffs fade out as usual)
		const float ring = ZHRRotor::ringRadius(rotor, height);
		for (int i = 0; i < n; ++i)
		{
			const float a = rnd01() * 6.2831853f, ox = cosf(a), oy = sinf(a);
			const float r = ring * (0.85f + 0.40f * rnd01());
			const float px = x + ox * r, py = y + oy * r;
			Real wz = 0.0f, bz = 0.0f;
			if (TheTerrainLogic->isUnderwater(px, py, &wz, &bz) && wz - bz > 0.3f)
				continue;	// that part of the ring is over water: no dust there
			const float gz = TheTerrainRenderObject->getHeightMapHeight(px, py, nullptr);
			if (fabsf(gz - groundZ) > rotor * 1.5f)
				continue;	// a cliff edge: the ground there is far above / below the wash
			RGBColor col;
			col.red = col.green = col.blue = 0.0f;
			TheTerrainVisual->getTerrainColorAt(px, py, &col);
			const float rgb[3] = { col.red, col.green, col.blue };
			ZHRRotor::Puff& p = s_world.puffs.add();
			++s_world.spawnedPuffs;
			ZHRRotor::initPuff(p, px, py, gz, ox, oy, rotor, s, rgb, rnd01);
		}
		if (n > 0 && !s_loggedGround)
		{
			s_loggedGround = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: first wash on ground: %s, height %.0f, strength %.2f, rotor %.0f", who, (double)height, (double)s, (double)rotor);
		}
		return s;
	}

	void demoParse()
	{
		Demo& d = s_demo;
		if (d.parsed)
			return;
		d.parsed = true;
		const char* spec = TheGlobalData->m_remasterRotorWashDemo.str();
		if (spec == nullptr || *spec == '\0' || sscanf(spec, "%d,%d,%d,%f", &d.frame, &d.mode, &d.start, &d.camHeight) < 1 || d.frame <= 0)
			d.frame = 0;
		if (!(d.camHeight > 20.0f))
			d.camHeight = 220.0f;
	}

	void demoCamera(float x, float y)
	{
		AsciiString cam;
		cam.format("%.1f,%.1f,%.1f", (double)x, (double)y, (double)s_demo.camHeight);
		TheWritableGlobalData->m_remasterPauseCamera = cam;
	}

	/// The virtual helicopters of demo modes 1 and 2 (effects only).
	void demoStep(float dt)
	{
		Demo& d = s_demo;
		demoParse();
		if (d.frame <= 0 || d.mode == 0 || (int)TheGameLogic->getFrame() < d.frame)
			return;
		if (!d.placed)
		{
			d.placed = true;
			AsciiString wp;
			wp.format("Player_%d_Start", d.start);
			Region3D ext;
			TheTerrainLogic->getExtent(&ext);
			Coord3D from;
			from.set((ext.lo.x + ext.hi.x) * 0.5f, (ext.lo.y + ext.hi.y) * 0.5f, 0.0f);
			if (Waypoint* w = TheTerrainLogic->getWaypointByName(wp))
				from = *w->getLocation();
			if (d.mode == 1)
			{
				const float cx = from.x + 110.0f, cy = from.y - 150.0f;
				d.x[0] = cx - 50.0f; d.y[0] = cy; d.h[0] = 10.0f;
				d.x[1] = cx + 50.0f; d.y[1] = cy; d.h[1] = 60.0f;
				d.count = 2;
				d.active = true;
				demoCamera(cx, cy);
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: demo: two virtual helicopters near %s at (%.0f, %.0f) height 10 and (%.0f, %.0f) height 60; pause camera '%s'",
					wp.str(), (double)d.x[0], (double)d.y[0], (double)d.x[1], (double)d.y[1], TheGlobalData->m_remasterPauseCamera.str());
			}
			else
			{
				// the open water nearest the start: a 45-unit circle round the point must be water all round
				float best = 1e30f, bx = 0, by = 0;
				for (float cy = ext.lo.y + 20.0f; cy < ext.hi.y; cy += 40.0f)
					for (float cx = ext.lo.x + 20.0f; cx < ext.hi.x; cx += 40.0f)
					{
						const float dd = (cx - from.x) * (cx - from.x) + (cy - from.y) * (cy - from.y);
						if (dd >= best)
							continue;
						Real wz = 0, tz = 0;
						if (!TheTerrainLogic->isUnderwater(cx, cy, &wz, &tz) || wz - tz < 1.5f)
							continue;
						bool ok = true;
						for (int k = 0; k < 8 && ok; ++k)
						{
							const float a = k * 0.7853982f;
							ok = TheTerrainLogic->isUnderwater(cx + cosf(a) * 45.0f, cy + sinf(a) * 45.0f, &wz, &tz) && wz - tz > 1.0f;
						}
						if (ok)
						{
							best = dd; bx = cx; by = cy;
						}
					}
				if (best < 1e29f)
				{
					d.x[0] = bx; d.y[0] = by; d.h[0] = 10.0f;
					d.count = 1;
					d.water = true;
					d.active = true;
					demoCamera(bx, by);
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: demo: a virtual helicopter at height 10 over the water at (%.0f, %.0f); pause camera '%s'",
						(double)bx, (double)by, TheGlobalData->m_remasterPauseCamera.str());
				}
				else
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: demo: no open water found near %s", wp.str());
			}
		}
		if (!d.active || s_mode == 0)
			return;
		for (int i = 0; i < d.count; ++i)
		{
			Real wz = 0.0f, bz = 0.0f;
			const bool overWater = TheTerrainLogic->isUnderwater(d.x[i], d.y[i], &wz, &bz) && wz - bz > 0.6f;
			const float surface = overWater ? wz : TheTerrainRenderObject->getHeightMapHeight(d.x[i], d.y[i], nullptr);
			wash(d.emit[i], d.x[i], d.y[i], surface + d.h[i], 20.0f, dt, "virtual helicopter (demo)");
		}
	}

	/// Look at every helicopter; make the dust / spray.
	void update()
	{
		const DWORD now = timeGetTime();
		float dt = s_lastTime == 0 ? 0.0f : (float)(now - s_lastTime) / 1000.0f;
		s_lastTime = now;
		if (dt > 0.1f) dt = 0.1f;
		if (dt < 0.0f) dt = 0.0f;
		if (TheGameLogic->isGamePaused())
			dt = 0.0f;

		ZHRRotor::step(s_world, dt);
		const bool shellMap = TheGameLogic->isInShellGame();	// kept: no testing aid on the shell map (see active())
		if (!shellMap)
		{
			demoStep(dt);
			demoParse();
		}
		const bool demoReal = !shellMap && s_demo.frame > 0 && s_demo.mode == 0 && (int)TheGameLogic->getFrame() >= s_demo.frame && !TheGameLogic->isGamePaused();
		if (s_mode == 0 && !demoReal)
			return;	// the demo's camera only

		++s_tick;
		s_watched = 0;
		s_washing = 0;
		float bestS = 0.0f, bestX = 0.0f, bestY = 0.0f, bestH = 0.0f;
		unsigned int bestId = 0;
		const char* bestName = "";
		if (!s_rotorValid || s_rotorVersion != TheRemasterDrawableListVersion)
		{
			s_rotorDrawables.clear();
			s_rotorVersion = TheRemasterDrawableListVersion;
			s_rotorValid = true;
			for (Drawable* draw = TheGameClient->firstDrawable(); draw != nullptr; draw = draw->getNextDrawable())
			{
				if (!draw->isKindOf(KINDOF_AIRCRAFT) || draw->isKindOf(KINDOF_PROJECTILE))
					continue;
				if (draw->getObject() == nullptr)
					continue;
				const ThingTemplate* tmpl = draw->getTemplate();
				if (tmpl == nullptr)
					continue;
				auto kind = s_isRotor.find(tmpl);
				if (kind == s_isRotor.end())
					kind = s_isRotor.emplace(tmpl, ZHRRotor::isRotorName(tmpl->getName().str())).first;
				if (!kind->second)
					continue;
				s_rotorDrawables.push_back(draw);
			}
		}
		for (Drawable* draw : s_rotorDrawables)
		{
			const Object* obj = draw->getObject();
			const ThingTemplate* tmpl = draw->getTemplate();
			++s_watched;
			if (obj->isEffectivelyDead())
				continue;	// shot down: it is falling, the rotor no longer pushes air down
			if (draw->isDrawableEffectivelyHidden() || draw->getFullyObscuredByShroud() || draw->getStealthLook() == STEALTHLOOK_INVISIBLE)
				continue;	// never give away what the player cannot see
			const Coord3D* pos = draw->getPosition();
			const float rotor = ZHRRotor::rotorRadius(obj->getGeometryInfo().getBoundingCircleRadius());
			const unsigned int id = (unsigned int)draw->getID();
			Heli& h = s_helis[id];
			h.seen = s_tick;
			float s = 0.0f;
			if (s_mode != 0)
				s = wash(h.emit, pos->x, pos->y, pos->z, rotor, dt, tmpl->getName().str());
			else
			{
				Real wz = 0.0f, bz = 0.0f;
				const bool overWater = TheTerrainLogic->isUnderwater(pos->x, pos->y, &wz, &bz) && wz - bz > 0.6f;
				s = ZHRRotor::strength(pos->z - (overWater ? wz : TheTerrainRenderObject->getHeightMapHeight(pos->x, pos->y, nullptr)));
			}
			if (s > 0.0f)
				++s_washing;
			// the demo camera stays with the helicopter it chose while that one still has a clear wash
			const float score = s + ((id == s_demo.bestId && s > 0.3f) ? 1.0f : 0.0f);
			if (score > bestS)
			{
				bestS = score; bestX = pos->x; bestY = pos->y; bestId = id;
				bestH = pos->z - TheTerrainRenderObject->getHeightMapHeight(pos->x, pos->y, nullptr);
				bestName = tmpl->getName().str();
			}
		}
		for (auto it = s_helis.begin(); it != s_helis.end();)
		{
			if (it->second.seen != s_tick)
				it = s_helis.erase(it);
			else
				++it;
		}
		if (demoReal)
		{
			if (bestS > 0.0f)
			{
				s_demo.bestId = bestId;
				demoCamera(bestX, bestY);
			}
			const unsigned int frame = TheGameLogic->getFrame();
			if (frame >= s_demo.lastLog + 120)
			{
				s_demo.lastLog = frame;
				if (bestS > 0.0f)
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: demo: f=%u helicopters %d (washing %d); camera on %s at (%.0f, %.0f) height %.0f strength %.2f",
						frame, s_watched, s_washing, bestName, (double)bestX, (double)bestY, (double)bestH, (double)(bestS > 1.0f ? bestS - 1.0f : bestS));
				else
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: demo: f=%u helicopters %d, none low enough or none in view", frame, s_watched);
			}
		}
	}

	// ---- drawing
	struct V { float x, y, z; unsigned int c; float u, v; };
	std::vector<V> s_dustV;

	inline unsigned int argb(float r, float g, float b, float a)
	{
		auto c = [](float v) -> unsigned int { int i = (int)(v * 255.0f + 0.5f); return (unsigned int)(i < 0 ? 0 : i > 255 ? 255 : i); };
		return (c(a) << 24) | (c(r) << 16) | (c(g) << 8) | c(b);
	}

	inline void quad(std::vector<V>& out, const Vector3& c, const Vector3& a, const Vector3& b, unsigned int col)
	{
		V v;
		v.c = col;
		v.x = c.X - a.X - b.X; v.y = c.Y - a.Y - b.Y; v.z = c.Z - a.Z - b.Z; v.u = 0.0f; v.v = 0.0f; out.push_back(v);
		v.x = c.X - a.X + b.X; v.y = c.Y - a.Y + b.Y; v.z = c.Z - a.Z + b.Z; v.u = 0.0f; v.v = 1.0f; out.push_back(v);
		v.x = c.X + a.X + b.X; v.y = c.Y + a.Y + b.Y; v.z = c.Z + a.Z + b.Z; v.u = 1.0f; v.v = 1.0f; out.push_back(v);
		v.x = c.X + a.X - b.X; v.y = c.Y + a.Y - b.Y; v.z = c.Z + a.Z - b.Z; v.u = 1.0f; v.v = 0.0f; out.push_back(v);
	}

	const int BATCH_QUADS = 2000;

	/// All the dust in one alpha-blended batch (depth tested against the scene, no depth written).
	void flush(std::vector<V>& verts, TextureClass* tex)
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
		shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_SRC_ALPHA);
		shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE_MINUS_SRC_ALPHA);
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

		s_dustV.clear();
		const Matrix3D& camTm = rinfo.Camera.Get_Transform();
		const Vector3 right = camTm.Get_X_Vector(), up = camTm.Get_Y_Vector();
		for (int i = 0; i < ZHRRotor::MAX_PUFFS; ++i)
		{
			const ZHRRotor::Puff& p = s_world.puffs.items[i];
			if (!p.used)
				continue;
			const float a = ZHRRotor::puffAlpha(p);
			if (a < 0.008f)
				continue;
			float c[3];
			ZHRRotor::dustColour(p.rgb, amb, dif, c);
			const float s = ZHRRotor::puffSize(p);
			// the puff rolls along the ground: its height follows the slope under it
			const float z = TheTerrainRenderObject->getHeightMapHeight(p.x, p.y, nullptr) + p.lift + s * 0.35f;
			const float cs = cosf(p.spin), sn = sinf(p.spin);
			quad(s_dustV, Vector3(p.x, p.y, z), (right * cs + up * sn) * s, (up * cs - right * sn) * s, argb(c[0], c[1], c[2], a));
		}
		flush(s_dustV, s_texDust);
		ShaderClass::Invalidate();
		if (!s_loggedDraw && !s_dustV.empty())
		{
			s_loggedDraw = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: first drawn frame: %d dust puffs (1 draw)", (int)s_dustV.size() / 4);
		}
		static unsigned int s_lastReport = 0;
		const unsigned int frame = TheGameLogic->getFrame();
		if (frame < s_lastReport)
			s_lastReport = 0;
		if (frame >= s_lastReport + 1800 && (s_world.spawnedPuffs + s_world.spawnedRings) > 0)
		{
			s_lastReport = frame;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRotorWash: frame %u: helicopters %d (washing %d); made so far: dust puffs %d, water rings %d, spray drops %d, white water %d; live dust puffs %d",
				frame, s_watched, s_washing, s_world.spawnedPuffs, s_world.spawnedRings, s_world.spawnedDrops, s_world.spawnedFoam, s_world.puffs.count());
		}
	}
}

bool W3DRemasterRotorWash_On()
{
	if (s_mode < 0 && TheGlobalData != nullptr)
		s_mode = resolveMode();
	return s_mode > 0;
}

void W3DRemasterRotorWash_AfterWater(RenderInfoClass &rinfo)
{
	if (ShaderClass::Is_Backface_Culling_Inverted())	// not the water's mirrored pass
		return;
	if (!active())
		return;
	update();
	if (s_mode == 0)
		return;
	draw(rinfo);
}
