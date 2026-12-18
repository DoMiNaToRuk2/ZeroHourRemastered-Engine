/*
**	0 Hour Remastered: battle scars, CRATERS (Options.ini RemasterBattleScars = Off (default, also when missing) / On;
**	-remasterBattleScars on|off; optional RemasterBattleScarsCraters = how many craters may lie on the map at once,
**	default 96, 0 = none; -remasterBattleScarsCraters <n>).
**
**	Where a shell, bomb or missile goes off on open ground (not on water, bridges or buildings) a crater picture is laid
**	on the terrain: scorched middle, raised-looking dirt rim lit by the map's sun, dirt flecks and soot streaks around.
**	Its size comes from the blast effect that was shown. A crater stays at full strength for 5 minutes of game time, then
**	melts over 30 s into the scorch mark under it (fpsnight 2026-12-18; a new blast in the same hole starts its 5 minutes
**	again). At most `cap` craters stay; the oldest melts away over 8 seconds when a new one needs its place.
**	The pictures are painted on worker threads while the map loads (W3DRemasterCraters_Prepare), not at the first crater.
**
**	LOOK ONLY. The pictures follow the ground's heights (read only); the height map, pathing, objects and everything the
**	game logic reads are never changed. The game logic never reads anything from here. No random numbers at all (hashes of
**	the place), so neither GameLogicRandom nor GameClientRandom is touched. The textures are made in code (ZHR_Crater0..3):
**	no art files.
*/
#include "W3DDevice/GameClient/W3DRemasterCraters.h"
#include "W3DDevice/GameClient/W3DRemasterCratersSim.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include <future>
#include <unordered_map>
#include <vector>
#include <windows.h>

#include "Common/GlobalData.h"
#include "Common/GameType.h"
#include "Common/NameKeyGenerator.h"
#include "Common/OptionPreferences.h"
#include "GameClient/FXList.h"
#include "GameClient/View.h"
#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/camera.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "WW3D2/vertmaterial.h"
#include "WWMath/sphere.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	ZHRCraters::Pool s_pool;
	struct GroundMark { float radius; bool shallow; };
	std::unordered_map<unsigned int, GroundMark> s_pick;	///< FXList name key -> crater radius (0 = none)
	AsciiString s_map;
	unsigned int s_lastFrame = 0;
	TextureClass* s_tex[ZHRCraters::VARIANTS] = {};
	const int TEX_N = 256;
	/// fpsnight: the pictures' pixels, painted on worker threads (pure maths, no engine calls, buffers sized beforehand)
	std::vector<UnsignedInt> s_pix[ZHRCraters::VARIANTS];
	std::future<void> s_pixJob[ZHRCraters::VARIANTS];
	float s_pixSun[3] = { 0, 0, 0 };
	bool s_pixStarted = false;
	float s_texSun[3] = { 0, 0, 0 };
	bool s_texMade = false;
	bool s_loggedFirst = false, s_loggedDraw = false, s_demoPlaced = false;
	unsigned int s_lastReport = 0;
	unsigned int s_skipAir = 0, s_skipWater = 0, s_skipBuilding = 0, s_skipBridge = 0;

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
		int cap = 96;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterBattleScars");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
			it = pref.find("RemasterBattleScarsCraters");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				if (!v.isEmpty() && (isdigit((unsigned char)v.str()[0]) != 0))
					cap = atoi(v.str());
			}
		}
		char word[32];
		if (commandLineValue("-remasterBattleScars", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: unknown -remasterBattleScars '%s' (known: on, off); the Options.ini value is used", word);
		}
		if (commandLineValue("-remasterBattleScarsCraters", word, sizeof(word)) && isdigit((unsigned char)word[0]) != 0)
			cap = atoi(word);
		s_pool.setCap(cap);
		// testing aid: -remasterBattleScarsCraterLife <seconds> (0 = never by time); the default is 5 minutes
		unsigned int life = ZHRCraters::LIFE_SECONDS;
		if (commandLineValue("-remasterBattleScarsCraterLife", word, sizeof(word)) && isdigit((unsigned char)word[0]) != 0)
			life = (unsigned int)atoi(word);
		s_pool.setRate(LOGICFRAMES_PER_SECOND, life);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: %s (at most %d craters at once, each fades after %u s over %u s)", (mode && s_pool.cap > 0) ? "on" : "off", s_pool.cap,
			life, ZHRCraters::AGE_FADE_SECONDS);
		return (mode && s_pool.cap > 0) ? 1 : 0;
	}

	void releaseTextures()
	{
		for (int i = 0; i < ZHRCraters::VARIANTS; ++i)
			REF_PTR_RELEASE(s_tex[i]);
		s_texMade = false;
	}

	/// The map's sun as a unit vector from the ground to the sun.
	void sunDirection(float sun[3])
	{
		const Coord3D& p = TheGlobalData->m_terrainLightPos[0];	// the direction the light travels in
		float x = -p.x, y = -p.y, z = -p.z;
		const float l = sqrtf(x * x + y * y + z * z);
		if (l < 0.001f || z <= 0.0f)
		{
			sun[0] = 0.45f; sun[1] = -0.45f; sun[2] = 0.77f;
			return;
		}
		sun[0] = x / l; sun[1] = y / l; sun[2] = z / l;
	}

	/// One picture's pixels (runs on a worker thread: pure maths into a buffer sized beforehand).
	void paintPixels(int variant, float sunX, float sunY, float sunZ, UnsignedInt* out)
	{
		const int N = TEX_N;
		for (int y = 0; y < N; ++y)
		{
			UnsignedInt* row = out + (size_t)y * N;
			for (int x = 0; x < N; ++x)
			{
				const float u = ((float)x + 0.5f) / (float)N * 2.0f - 1.0f;
				const float v = ((float)y + 0.5f) / (float)N * 2.0f - 1.0f;
				float c[4];
				ZHRCraters::texel(variant, u, v, sunX, sunY, sunZ, c);
				row[x] = ((UnsignedInt)(c[3] * 255.0f + 0.5f) << 24) | ((UnsignedInt)(c[0] * 255.0f + 0.5f) << 16)
					| ((UnsignedInt)(c[1] * 255.0f + 0.5f) << 8) | (UnsignedInt)(c[2] * 255.0f + 0.5f);
			}
		}
	}

	bool sameSun(const float a[3], const float b[3])
	{
		return fabsf(a[0] - b[0]) + fabsf(a[1] - b[1]) + fabsf(a[2] - b[2]) < 0.02f;
	}

	void waitPaint()
	{
		for (int i = 0; i < ZHRCraters::VARIANTS; ++i)
			if (s_pixJob[i].valid())
				s_pixJob[i].wait();
	}

	/// True when no painting is under way.
	bool paintReady()
	{
		for (int i = 0; i < ZHRCraters::VARIANTS; ++i)
			if (s_pixJob[i].valid() && s_pixJob[i].wait_for(std::chrono::seconds(0)) != std::future_status::ready)
				return false;
		return true;
	}

	/// Starts painting the pictures for this sun (one worker per picture), unless that is already under way or done. While
	/// pictures for another sun are still being painted it does nothing (it is asked again the next frame).
	void startPaint(const float sun[3])
	{
		if (s_pixStarted && sameSun(sun, s_pixSun))
			return;
		if (!paintReady())
			return;
		s_pixSun[0] = sun[0]; s_pixSun[1] = sun[1]; s_pixSun[2] = sun[2];
		s_pixStarted = true;
		for (int i = 0; i < ZHRCraters::VARIANTS; ++i)
		{
			s_pix[i].resize((size_t)TEX_N * TEX_N);	// sized here (main thread): the workers allocate nothing
			UnsignedInt* out = s_pix[i].data();
			const float sx = sun[0], sy = sun[1], sz = sun[2];
			try
			{
				s_pixJob[i] = std::async(std::launch::async, [i, sx, sy, sz, out]() { paintPixels(i, sx, sy, sz, out); });
			}
			catch (...)
			{
				s_pixJob[i] = std::future<void>();
				paintPixels(i, sx, sy, sz, out);	// no worker thread to be had: paint it here
			}
		}
	}

	TextureClass* makeTexture(int variant, const float sun[3])
	{
		const int N = TEX_N;
		(void)sun;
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
			memcpy(bits + (size_t)y * pitch, s_pix[variant].data() + (size_t)y * N, (size_t)N * 4);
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
		float sun[3];
		sunDirection(sun);
		if (s_texMade && sameSun(sun, s_texSun))
			return;
		const DWORD t0 = GetTickCount();
		startPaint(sun);	// normally painted long ago: started when the map loaded / at the match's first frames
		if (s_texMade && !paintReady())
			return;		// the sun moved: the pictures for the new sun are still being painted, keep the old ones until then
		waitPaint();
		if (!s_texMade && !sameSun(sun, s_pixSun))
		{
			startPaint(sun);	// the very first pictures: those for an older sun were under way, paint the right ones now
			waitPaint();
		}
		if (!s_pixStarted)
			return;
		sun[0] = s_pixSun[0]; sun[1] = s_pixSun[1]; sun[2] = s_pixSun[2];	// what was painted
		if (s_texMade && sameSun(sun, s_texSun))
			return;
		releaseTextures();
		bool ok = true;
		for (int i = 0; i < ZHRCraters::VARIANTS; ++i)
		{
			s_tex[i] = makeTexture(i, sun);
			ok = ok && s_tex[i] != nullptr;
		}
		s_texSun[0] = sun[0]; s_texSun[1] = sun[1]; s_texSun[2] = sun[2];
		s_texMade = true;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: textures ZHR_Crater0..%d made in code (256 x 256) for the sun at (%.2f, %.2f, %.2f): %s (%u ms here)",
			ZHRCraters::VARIANTS - 1, (double)sun[0], (double)sun[1], (double)sun[2], ok ? "ok" : "FAILED", (unsigned)(GetTickCount() - t0));
	}

	/// A new map (or a new game on the same map): yesterday's craters go.
	void checkMap()
	{
		const unsigned int frame = TheGameLogic ? TheGameLogic->getFrame() : 0;
		if (TheGlobalData->m_mapName.compare(s_map) != 0 || frame + 30 < s_lastFrame)
		{
			s_map = TheGlobalData->m_mapName;
			s_pool.clear();
			s_demoPlaced = false;
			s_loggedFirst = s_loggedDraw = false;
			s_lastReport = 0;
			s_skipAir = s_skipWater = s_skipBuilding = s_skipBridge = 0;
		}
		s_lastFrame = frame;
	}

	/// FXList tells us a blast effect was shown at pos (only where the watching player can see it).
	void blastHook(UnsignedInt nameKey, Real scorchRadius, Int shake, const Coord3D* pos)
	{
		if (s_mode != 1 || pos == nullptr || TheGameLogic == nullptr || TheTerrainLogic == nullptr || TheNameKeyGenerator == nullptr)
			return;
		GroundMark mark = {};
		const auto it = s_pick.find(nameKey);
		if (it != s_pick.end())
			mark = it->second;
		else
		{
			const AsciiString name = TheNameKeyGenerator->keyToName((NameKeyType)nameKey);
			mark.radius = ZHRCraters::pick(name.str(), scorchRadius, shake, &mark.shallow);
			s_pick[nameKey] = mark;
		}
		if (mark.radius <= 0.0f)
			return;
		checkMap();
		// only blasts on open ground: not in the air or up a building's wall, not on water, bridges or buildings (all read only)
		const Real ground = TheTerrainLogic->getGroundHeight(pos->x, pos->y);
		if (pos->z - ground > 4.0f)
		{
			++s_skipAir;
			return;
		}
		if (TheTerrainLogic->isUnderwater(pos->x, pos->y))
		{
			++s_skipWater;
			return;
		}
		if (TheTerrainLogic->getLayerForDestination(pos) != LAYER_GROUND)
		{
			++s_skipBridge;
			return;
		}
		if (TheAI != nullptr && TheAI->pathfinder() != nullptr)
		{
			const PathfindCell* cell = TheAI->pathfinder()->getClippedCell(LAYER_GROUND, pos);
			if (cell != nullptr && cell->getType() == PathfindCell::CELL_OBSTACLE)
			{
				++s_skipBuilding;
				return;
			}
		}
		const unsigned int frame = TheGameLogic->getFrame();
		if (s_pool.add(pos->x, pos->y, ground, mark.radius, frame, mark.shallow) && !s_loggedFirst)
		{
			s_loggedFirst = true;
			const AsciiString name = TheNameKeyGenerator->keyToName((NameKeyType)nameKey);
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: first crater at (%.0f, %.0f), radius %.1f, from %s (frame %u)",
				(double)pos->x, (double)pos->y, (double)s_pool.c[s_pool.count - 1].radius, name.str(), frame);
		}
	}

	// ---- testing aid (-remasterBattleScarsDemo <frame>): from that logic frame a row of craters of every size lies where the
	// camera looks (pictures and the D3D11 debug run do not have to wait for a battle). Pictures only; nothing else changes.
	int s_demoFrame = -1;		///< -1 = not read yet, 0 = off
	float s_demoAt[2] = { 0, 0 };

	void demo(unsigned int frame)
	{
		if (s_demoFrame < 0)
		{
			char word[32];
			s_demoFrame = (commandLineValue("-remasterBattleScarsDemo", word, sizeof(word)) && isdigit((unsigned char)word[0]) != 0) ? atoi(word) : 0;
		}
		if (s_demoFrame <= 0 || (int)frame < s_demoFrame || TheTacticalView == nullptr || TheTerrainLogic == nullptr)
			return;
		const Coord3D at = TheTacticalView->getPosition();
		if (s_demoPlaced && fabsf(at.x - s_demoAt[0]) + fabsf(at.y - s_demoAt[1]) < 30.0f)
			return;
		s_pool.clear();
		static const float radius[7] = { 3.6f, 4.2f, 5.1f, 6.5f, 9.0f, 13.0f, 22.0f };
		static const float off[7][2] = { { -70, -45 }, { -45, -50 }, { -15, -52 }, { 22, -50 }, { 68, -42 }, { -55, 25 }, { 35, 35 } };
		int made = 0;
		const unsigned int born = frame > 100 ? frame - 100 : 0;
		for (int i = 0; i < 7; ++i)
		{
			const float x = at.x + off[i][0], y = at.y + off[i][1];
			if (TheTerrainLogic->isUnderwater(x, y))
				continue;
			if (s_pool.add(x, y, TheTerrainLogic->getGroundHeight(x, y), radius[i], born))
				++made;
		}
		s_demoPlaced = true;
		s_demoAt[0] = at.x; s_demoAt[1] = at.y;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: demo: %d craters (radius 3.6 .. 22) laid round (%.0f, %.0f) at frame %u", made, (double)at.x, (double)at.y, frame);
	}

	/// The crater with the most neighbours within 160 units (for the test pictures' camera).
	int densest(float& x, float& y)
	{
		int best = -1, bestN = 0;
		for (int i = 0; i < s_pool.count; ++i)
		{
			int nb = 0;
			for (int j = 0; j < s_pool.count; ++j)
			{
				const float dx = s_pool.c[i].x - s_pool.c[j].x, dy = s_pool.c[i].y - s_pool.c[j].y;
				if (dx * dx + dy * dy < 160.0f * 160.0f)
					++nb;
			}
			if (nb > bestN)
			{
				bestN = nb;
				best = i;
			}
		}
		if (best >= 0)
		{
			x = s_pool.c[best].x; y = s_pool.c[best].y;
		}
		return bestN;
	}
}

Bool W3DRemasterCraters_On()
{
	if (s_mode < 0)
	{
		if (TheGlobalData == nullptr)
			return FALSE;
		s_mode = resolveMode();
		if (s_mode == 1)
			FXList::s_remasterBlastHook = blastHook;
	}
	return s_mode == 1;
}

void W3DRemasterCraters_Prepare()
{
	if (!W3DRemasterCraters_On() || TheGlobalData == nullptr)
		return;
	float sun[3];
	sunDirection(sun);
	if (s_texMade && sameSun(sun, s_texSun))
		return;
	startPaint(sun);	// painted on worker threads during the rest of the loading; put on the card at the first crater
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: pictures being painted during loading (sun %.2f, %.2f, %.2f)", (double)sun[0], (double)sun[1], (double)sun[2]);
}

void W3DRemasterCraters_Reset()
{
	s_pool.clear();
	s_map.clear();
}

Int W3DRemasterCraters_Count()
{
	return s_pool.count;
}

void W3DRemasterCraters_Draw(BaseHeightMapRenderObjClass* terrain, CameraClass* camera)
{
	if (!W3DRemasterCraters_On() || terrain == nullptr || TheGameLogic == nullptr || TheGlobalData == nullptr)
		return;
	WorldHeightMap* map = terrain->getMap();
	if (map == nullptr)
		return;	// (the shell map behind the menus gets the craters like every map, user 2026-12-16)
	checkMap();
	const unsigned int frame = TheGameLogic->getFrame();
	if (!TheGameLogic->isInShellGame())
		demo(frame);	// kept: the testing aid places its marks on the match's map only, not on the menu background
	s_pool.age(frame);
	{
		// fpsnight: the map's own sun is only known once the match runs (the loading still has the default sun), so the
		// pictures for it are started here, on worker threads, long before the first crater (was a ~180 ms freeze there)
		float sun[3];
		sunDirection(sun);
		if (!(s_texMade && sameSun(sun, s_texSun)))
			startPaint(sun);
	}
	if (s_pool.count == 0)
		return;
	makeTextures();

	const Int border = map->getBorderSizeInline();
	const Int xExtent = map->getXExtent(), yExtent = map->getYExtent();
	// the ground's own light, as the game's scorch marks use it
	float shade[3];
	shade[0] = TheGlobalData->m_terrainAmbient[0].red + TheGlobalData->m_terrainDiffuse[0].red * 0.5f;
	shade[1] = TheGlobalData->m_terrainAmbient[0].green + TheGlobalData->m_terrainDiffuse[0].green * 0.5f;
	shade[2] = TheGlobalData->m_terrainAmbient[0].blue + TheGlobalData->m_terrainDiffuse[0].blue * 0.5f;
	const float lift = MAP_HEIGHT_SCALE * 0.16f;	// just above the ground and the game's scorch marks

	ShaderClass shader = ShaderClass::_PresetAlphaShader;
	Matrix4x4 identity(true);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, identity);
	VertexMaterialClass* vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	DX8Wrapper::Set_Shader(shader);

	const int MAX_VERTS = 12000, MAX_INDICES = 60000;
	int drawn = 0, totalVerts = 0, draws = 0;
	for (int variant = 0; variant < ZHRCraters::VARIANTS; ++variant)
	{
		if (s_tex[variant] == nullptr)
			continue;
		// count first (dynamic buffers are asked for at their exact size)
		int nv = 0, ni = 0;
		static unsigned char use[ZHRCraters::MAX_CAP + ZHRCraters::SPARE];
		for (int i = 0; i < s_pool.count; ++i)
		{
			use[i] = 0;
			const ZHRCraters::Crater& k = s_pool.c[i];
			if (k.variant != variant)
				continue;
			const float half = k.radius * ZHRCraters::QUAD_SCALE;
			if (camera != nullptr && camera->Cull_Sphere(SphereClass(Vector3(k.x, k.y, k.z), half * 1.5f + 10.0f)))
				continue;
			Int minX = REAL_TO_INT_FLOOR((k.x - half) / MAP_XY_FACTOR), minY = REAL_TO_INT_FLOOR((k.y - half) / MAP_XY_FACTOR);
			Int maxX = REAL_TO_INT_CEIL((k.x + half) / MAP_XY_FACTOR) + 1, maxY = REAL_TO_INT_CEIL((k.y + half) / MAP_XY_FACTOR) + 1;
			if (minX < -border) minX = -border;
			if (minY < -border) minY = -border;
			if (maxX > xExtent - border) maxX = xExtent - border;
			if (maxY > yExtent - border) maxY = yExtent - border;
			const int w = maxX - minX, h = maxY - minY;
			if (w < 2 || h < 2 || nv + w * h > MAX_VERTS || ni + (w - 1) * (h - 1) * 6 > MAX_INDICES)
				continue;
			use[i] = 1;
			nv += w * h;
			ni += (w - 1) * (h - 1) * 6;
		}
		if (nv == 0 || ni == 0)
			continue;
		DynamicVBAccessClass vbAccess(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, (unsigned short)nv);
		DynamicIBAccessClass ibAccess(BUFFER_TYPE_DYNAMIC_DX8, (unsigned short)ni);
		{
			DynamicVBAccessClass::WriteLockClass lock(&vbAccess);
			VertexFormatXYZNDUV2* v = lock.Get_Formatted_Vertex_Array();
			DynamicIBAccessClass::WriteLockClass lockIb(&ibAccess);
			unsigned short* ib = lockIb.Get_Index_Array();
			if (v == nullptr || ib == nullptr)
				return;
			int base = 0;
			for (int i = 0; i < s_pool.count; ++i)
			{
				if (!use[i])
					continue;
				const ZHRCraters::Crater& k = s_pool.c[i];
				const float half = k.radius * ZHRCraters::QUAD_SCALE;
				Int minX = REAL_TO_INT_FLOOR((k.x - half) / MAP_XY_FACTOR), minY = REAL_TO_INT_FLOOR((k.y - half) / MAP_XY_FACTOR);
				Int maxX = REAL_TO_INT_CEIL((k.x + half) / MAP_XY_FACTOR) + 1, maxY = REAL_TO_INT_CEIL((k.y + half) / MAP_XY_FACTOR) + 1;
				if (minX < -border) minX = -border;
				if (minY < -border) minY = -border;
				if (maxX > xExtent - border) maxX = xExtent - border;
				if (maxY > yExtent - border) maxY = yExtent - border;
				const int w = maxX - minX, h = maxY - minY;
				const float a = s_pool.alpha(k, frame);
				const unsigned int A = (unsigned int)(ZHRCraters::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
				unsigned int rgb[3];
				for (int c = 0; c < 3; ++c)
					rgb[c] = (unsigned int)(ZHRCraters::clamp(shade[c] * k.tint, 0.0f, 1.0f) * 255.0f + 0.5f);
				const unsigned int diffuse = (A << 24) | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
				for (Int j = minY; j < maxY; ++j)
					for (Int i2 = minX; i2 < maxX; ++i2)
					{
						const float X = (float)i2 * MAP_XY_FACTOR, Y = (float)j * MAP_XY_FACTOR;
						v->x = X; v->y = Y;
						v->z = lift + (float)terrain->getClipHeight(i2 + border, j + border) * MAP_HEIGHT_SCALE;
						v->nx = 0.0f; v->ny = 0.0f; v->nz = 1.0f;
						v->diffuse = diffuse;
						v->u1 = 0.5f + (X - k.x) / (2.0f * half);
						v->v1 = 0.5f + (Y - k.y) / (2.0f * half);
						v->u2 = 0.0f; v->v2 = 0.0f;
						++v;
					}
				for (int j = 0; j < h - 1; ++j)
					for (int i2 = 0; i2 < w - 1; ++i2)
					{
						const int p = base + j * w + i2;
						int t[6];
						if (map->getFlipState(i2 + minX + border, j + minY + border))
						{
							t[0] = p + 1; t[1] = p + w; t[2] = p; t[3] = p + 1; t[4] = p + 1 + w; t[5] = p + w;
						}
						else
						{
							t[0] = p; t[1] = p + 1 + w; t[2] = p + w; t[3] = p; t[4] = p + 1; t[5] = p + 1 + w;
						}
						for (int q = 0; q < 6; ++q)
							*ib++ = (unsigned short)t[q];
					}
				base += w * h;
				++drawn;
			}
		}
		DX8Wrapper::Set_Texture(0, s_tex[variant]);
		DX8Wrapper::Set_Index_Buffer(ibAccess, 0);
		DX8Wrapper::Set_Vertex_Buffer(vbAccess);
		DX8Wrapper::Draw_Triangles(0, ni / 3, 0, nv);
		totalVerts += nv;
		++draws;
	}
	DX8Wrapper::Set_Texture(0, nullptr);

	if (!s_loggedDraw && drawn > 0)
	{
		s_loggedDraw = true;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: first drawn frame: %d craters, %d vertices, %d draws, ground light %.2f %.2f %.2f",
			drawn, totalVerts, draws, (double)shade[0], (double)shade[1], (double)shade[2]);
	}
	if (frame >= s_lastReport + 1800)
	{
		s_lastReport = frame;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: frame %u: %d on the map (%d in view, %d vertices, %d draws); made %u, same-spot hits %u, faded away %u (%u grew old); not made: %u in the air / on walls, %u on water, %u on buildings, %u on bridges",
			frame, s_pool.count, drawn, totalVerts, draws, s_pool.added, s_pool.merged, s_pool.retired, s_pool.expired, s_skipAir, s_skipWater, s_skipBuilding, s_skipBridge);
		float dx = 0, dy = 0;
		const int dn = densest(dx, dy);
		if (dn > 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars craters: frame %u: most craters together: %d within 160 of (%.0f, %.0f)", frame, dn, (double)dx, (double)dy);
	}
}
