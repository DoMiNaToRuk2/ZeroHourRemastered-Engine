/*
**	0 Hour Remastered (wind): drifting smoke / dust and blowing sand (snow). See W3DRemasterWindDriftMath.h for the sums.
**
**	DRAWING ONLY. Uses the ONE shared client wind (W3DRemasterWind.h, sway track): same direction and gusts as the trees.
**	  - Smoke drift (switch RemasterWind): W3DParticleSys.cpp asks W3DRemasterWindDrift_Offset for each drawn smoke / dust
**	    particle and adds the offset to the COPY of the position that goes to the screen. The game's particles are never
**	    moved; nothing the game logic reads is touched.
**	  - Blowing sand (switch RemasterBlowingSand, needs RemasterWind): on desert-looking maps (the rain's name test, so the
**	    same maps that never get rain) thin sand wisps skim the ground near the camera downwind; on snow maps the same in
**	    white, fewer and slower. Colour = the ground's own colour under the wisp, lit by the map's light. Our own picture made
**	    in code (ZHR_SandWisp, no art file). Fewer wisps at each RemasterAutoTrim level, none at level 4.
**	No random numbers (hashes only).
*/

#include "W3DDevice/GameClient/W3DRemasterWind.h"
#include "W3DDevice/GameClient/W3DRemasterWindDriftMath.h"
#include "W3DDevice/GameClient/W3DRemasterRainPick.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"

#include <math.h>
#include <string.h>

#include "Common/GlobalData.h"
#include "GameClient/View.h"
#include "GameClient/Snow.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

bool RemasterBlowingSand_On();	// GlobalData.cpp: Options.ini RemasterBlowingSand / -remasterBlowingSand on|off

namespace
{
	// ---- per frame ----
	bool s_frameOn = false;			// smoke drift this frame
	float s_weight = 0.0f;			// the shared wind's weight now (glides to 0 while trimming hard)

	// ---- the map ----
	AsciiString s_lastMap;
	int s_ground = 0;				// 0 none, 1 sand (desert-looking map), 2 snow
	unsigned int s_seed = 0;

	// ---- sand ----
	TextureClass* s_wispTex = nullptr;
	ZHRWindDrift::Wisp s_wisps[ZHRWindDrift::MAX_WISPS];
	float s_wispColor[ZHRWindDrift::MAX_WISPS][3];
	bool s_wispValid[ZHRWindDrift::MAX_WISPS];
bool s_wispWet[ZHRWindDrift::MAX_WISPS];	// over water at the start or end of this life (asked once per life, not per frame)
	unsigned int s_frames = 0;
	unsigned int s_drawnTotal = 0;

	inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

	/// ZHR_SandWisp: 128 x 32 picture laid in a 128 x 128 square: a few thin, slightly wavy grain streaks along u, thickest in
	/// the middle, fading to nothing at both ends and at the edges. White; the colour comes per wisp.
	TextureClass* makeWispTexture()
	{
		const int N = 128;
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
		// five strands: centre line (v), thickness, brightness, wave phase
		static const float strand[5][4] = {
			{ 0.50f, 0.050f, 1.00f, 0.0f }, { 0.45f, 0.022f, 0.70f, 1.3f }, { 0.56f, 0.028f, 0.65f, 2.6f },
			{ 0.40f, 0.016f, 0.40f, 4.1f }, { 0.61f, 0.018f, 0.45f, 5.0f } };
		for (int y = 0; y < N; ++y)
		{
			unsigned int* row = (unsigned int*)(bits + y * pitch);
			const float v = ((float)y + 0.5f) / (float)N;
			for (int x = 0; x < N; ++x)
			{
				const float u = ((float)x + 0.5f) / (float)N;
				// along the streak: soft ends, a longer tail than head (u = 0 is the downwind end)
				const float along = u < 0.25f ? ZhrWind::smooth01(u / 0.25f) : ZhrWind::smooth01(clamp01((1.0f - u) / 0.6f));
				float a = 0.0f;
				for (int k = 0; k < 5; ++k)
				{
					const float c = strand[k][0] + 0.018f * sinf(u * 9.0f + strand[k][3]) + 0.008f * sinf(u * 23.0f + strand[k][3] * 2.0f);
					const float d = (v - c) / strand[k][1];
					a += strand[k][2] * expf(-d * d);
				}
				// a little grain: tiny gaps along the strands
				const unsigned int h = ZHRWindDrift::hash((unsigned int)(x / 3) * 131u + (unsigned int)y * 7919u);
				a *= 0.75f + 0.25f * ZHRWindDrift::unit(h);
				a = clamp01(a * along * 0.9f);
				const unsigned int A = (unsigned int)(a * 255.0f + 0.5f);
				row[x] = (A << 24) | 0x00ffffffu;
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

	/// Re-decides the map's ground kind when the map changes.
	void checkMap()
	{
		const AsciiString& map = TheGlobalData->m_mapName;
		if (map == s_lastMap)
			return;
		s_lastMap = map;
		char base[260];
		ZHRRain::baseName(map.str(), base, sizeof(base));
		s_seed = ZHRRain::nameHash(base) ^ 0x2545f491u;
		const bool snow = (TheWeatherSetting != nullptr && TheWeatherSetting->m_snowEnabled) || ZHRRain::looksWintry(base);
		if (ZHRRain::isShellOrTest(base))
			s_ground = 0;
		else if (snow)
			s_ground = 2;
		else if (ZHRRain::looksDesert(base))
			s_ground = 1;
		else
			s_ground = 0;
		for (int i = 0; i < ZHRWindDrift::MAX_WISPS; ++i)
			s_wispValid[i] = false;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWind drift: map '%s': smoke drifts %s; blowing %s", map.str(),
			W3DRemasterWind_On() ? "on" : "off (RemasterWind off)",
			!RemasterBlowingSand_On() ? "ground off (RemasterBlowingSand off)" : s_ground == 1 ? "SAND (desert-looking map)" :
			s_ground == 2 ? "SNOW (snow / winter map)" : "nothing (neither desert nor snow map)");
	}

	/// The map's light on a lifted grain: ambient + most of the sun (its colour), never brighter than 1.
	void mapLight(float out[3])
	{
		const TimeOfDay tod = TheGlobalData->m_timeOfDay;
		const int t = (tod >= TIME_OF_DAY_FIRST && tod < TIME_OF_DAY_COUNT) ? (int)tod : (int)TIME_OF_DAY_AFTERNOON;
		const GlobalData::TerrainLighting& l = TheGlobalData->m_terrainLighting[t][0];
		out[0] = l.ambient.red + 0.85f * l.diffuse.red;
		out[1] = l.ambient.green + 0.85f * l.diffuse.green;
		out[2] = l.ambient.blue + 0.85f * l.diffuse.blue;
		for (int k = 0; k < 3; ++k)
			out[k] = out[k] > 1.15f ? 1.15f : out[k];
	}
}

/// Once per drawn frame before the particles: is smoke drift on now? (switch on, real game, not the menu map)
bool W3DRemasterWindDrift_FrameBegin()
{
	s_frameOn = false;
	if (TheGlobalData == nullptr || TheGameLogic == nullptr || !W3DRemasterWind_On())
		return false;
	if (!TheGameLogic->isInGame() || TheGameLogic->isInShellGame())
		return false;
	checkMap();
	s_weight = W3DRemasterWind_Weight();
	s_frameOn = s_weight > 0.001f;
	return s_frameOn;
}

/// Does a particle system of this kind drift? (plain ints: the game's shader type and priority numbers)
bool W3DRemasterWindDrift_SystemDrifts(int shader, int priority, bool billboard, bool groundAligned, bool plainParticles)
{
	return s_frameOn && ZHRWindDrift::systemDrifts(shader, priority, billboard, groundAligned, plainParticles);
}

/// Offset (world units) to draw a smoke particle at x, y of this age (seconds) away from its own place.
void W3DRemasterWindDrift_Offset(float x, float y, float ageSeconds, float* ox, float* oy)
{
	const ZhrWind::Sample s = W3DRemasterWind_Sample(x, y);
	const float d = ZHRWindDrift::driftDistance(s.airSpeed * s_weight, ageSeconds);
	*ox = s.dirX * d;
	*oy = s.dirY * d;
}

/// Blowing sand: fills the arrays with this frame's wisps (at most maxCount). Returns how many and the picture to draw them
/// with (laid flat, alpha blended). 0 = nothing to draw.
int W3DRemasterWindDrift_FillSand(const float cam[3], const float fwd[3], Vector3* pos, Vector4* rgba, float* sizes, unsigned char* angles, int maxCount, TextureClass** texture)
{
	*texture = nullptr;
	if (!s_frameOn || s_ground == 0 || !RemasterBlowingSand_On() || TheTacticalView == nullptr || TheTerrainRenderObject == nullptr)
		return 0;

	const ZhrWind::Params& P = W3DRemasterWind_Params();
	const float t = W3DRemasterWind_Time();
	// the ground point in the middle of the picture: the drawing camera's view line meets the ground (two steps, so hills
	// count); the tactical view's own middle if the camera looks too flat
	Coord3D middle = TheTacticalView->getPosition();
	{
		const float len = sqrtf(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
		if (len > 1e-4f && fwd[2] / len < -0.1f)
		{
			const float fx = fwd[0] / len, fy = fwd[1] / len, fz = fwd[2] / len;
			float gz = TheTerrainRenderObject->getHeightMapHeight(cam[0], cam[1], nullptr);
			for (int k = 0; k < 2; ++k)
			{
				float d = (gz - cam[2]) / fz;
				if (d < 0.0f) d = 0.0f;
				if (d > 3000.0f) d = 3000.0f;
				middle.x = cam[0] + fx * d;
				middle.y = cam[1] + fy * d;
				gz = TheTerrainRenderObject->getHeightMapHeight(middle.x, middle.y, nullptr);
			}
		}
	}
	// strength in the air over the view's middle (the map's swell and the passing gust)
	const ZhrWind::Sample mid = W3DRemasterWind_Sample(middle.x, middle.y);
	const float strength = mid.strength * s_weight * (s_ground == 2 ? 0.7f : 1.0f);
	int count = ZHRWindDrift::wispCount(strength, W3DRemaster_AutoTrimLevel());
	if (s_ground == 2)
		count = count * 2 / 3;	// snow: fewer
	if (s_ground == 1)
		count = count / 3; // Sparse desert drift. The snow budget stays independent.
	if (count > maxCount)
		count = maxCount;
	if (count <= 0)
		return 0;

	if (s_wispTex == nullptr)
	{
		s_wispTex = makeWispTexture();
		if (s_wispTex == nullptr)
			return 0;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWind drift: blowing %s on (picture ZHR_SandWisp made in code, up to %d wisps)",
			s_ground == 1 ? "sand" : "snow", ZHRWindDrift::MAX_WISPS);
	}

	float light[3];
	mapLight(light);
	WorldHeightMap* map = TheTerrainRenderObject->getMap();
	// Keep blowing sand low and slow even during a gust. Smoke and snow are separate.
	const float breeze = ZHRWindDrift::sandSpeed(strength);
	const float desertSpeed = breeze * 0.16f;
	const float speed = s_ground == 2 ? breeze * 0.75f : (desertSpeed > 18.0f ? 18.0f : desertSpeed);
	const unsigned char ang = ZHRWindDrift::angleByte(P.dirX, P.dirY);

	int n = 0;
	for (int i = 0; i < count; ++i)
	{
		unsigned int cycle;
		float u, life;
		ZHRWindDrift::lifeOf(i, s_seed, (double)t, &cycle, &u, &life);
		ZHRWindDrift::Wisp& w = s_wisps[i];
		if (!s_wispValid[i] || w.cycle != cycle)
		{
			// a new life: a new place around the view's middle now, and the ground's colour there
			ZHRWindDrift::place(i, s_seed, cycle, middle.x, middle.y, P.dirX, P.dirY, speed * life, &w.startX, &w.startY, &w.size);
			w.cycle = cycle;
			s_wispValid[i] = true;
			// no sand over water: a read-only question to the terrain, asked once per life for both ends of its path
			s_wispWet[i] = TheTerrainLogic != nullptr && (TheTerrainLogic->isUnderwater(w.startX, w.startY, nullptr)
				|| TheTerrainLogic->isUnderwater(w.startX + P.dirX * speed * life, w.startY + P.dirY * speed * life, nullptr));
			RGBColor c;
			c.red = c.green = c.blue = 0.8f;
			if (map != nullptr)
				map->getTerrainColorAt(w.startX, w.startY, &c);
			// lifted grains look a little lighter and less saturated than the ground they come from
			const float lum = 0.299f * c.red + 0.587f * c.green + 0.114f * c.blue;
			const float lift = s_ground == 2 ? 0.35f : 0.30f;
			s_wispColor[i][0] = clamp01(lift + (1.0f - lift) * (0.8f * c.red + 0.2f * lum));
			s_wispColor[i][1] = clamp01(lift + (1.0f - lift) * (0.8f * c.green + 0.2f * lum));
			s_wispColor[i][2] = clamp01(lift + (1.0f - lift) * (0.8f * c.blue + 0.2f * lum));
		}
		const float travel = speed * u * life;
		float x = w.startX + P.dirX * travel;
		float y = w.startY + P.dirY * travel;
		// kept inside the square around the picture's middle (wrapped round): after a camera jump, or while paused, the
		// wisps are at once where the camera looks; a wrapped wisp takes the ground colour of its new place
		const float span = 2.0f * ZHRWindDrift::WISP_AREA;
		const float wx = span * floorf((x - middle.x + ZHRWindDrift::WISP_AREA) / span);
		const float wy = span * floorf((y - middle.y + ZHRWindDrift::WISP_AREA) / span);
		float col[3] = { s_wispColor[i][0], s_wispColor[i][1], s_wispColor[i][2] };
		bool wet = s_wispWet[i];
		if (wx != 0.0f || wy != 0.0f)
		{
			wet = TheTerrainLogic != nullptr && TheTerrainLogic->isUnderwater(x - wx, y - wy, nullptr);
			x -= wx;
			y -= wy;
			RGBColor c;
			c.red = c.green = c.blue = 0.8f;
			if (map != nullptr)
				map->getTerrainColorAt(x, y, &c);
			const float lum = 0.299f * c.red + 0.587f * c.green + 0.114f * c.blue;
			const float lift = s_ground == 2 ? 0.35f : 0.30f;
			col[0] = clamp01(lift + (1.0f - lift) * (0.8f * c.red + 0.2f * lum));
			col[1] = clamp01(lift + (1.0f - lift) * (0.8f * c.green + 0.2f * lum));
			col[2] = clamp01(lift + (1.0f - lift) * (0.8f * c.blue + 0.2f * lum));
		}
		const float a = ZHRWindDrift::WISP_ALPHA_MAX * ZHRWindDrift::fade(u) * (s_ground == 2 ? 0.8f : 0.22f);
		if (a < 0.004f)
			continue;
		// no sand over water (a read-only question to the terrain; nothing is changed)
		if (wet)
			continue;
		// a flat wisp: lifted over the highest of its middle and both ends, so it never cuts into a slope
		const float reach = w.size * 0.8f;
		float z = TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr);
		const float z1 = TheTerrainRenderObject->getHeightMapHeight(x + P.dirX * reach, y + P.dirY * reach, nullptr);
		const float z2 = TheTerrainRenderObject->getHeightMapHeight(x - P.dirX * reach, y - P.dirY * reach, nullptr);
		z = z1 > z ? z1 : z;
		z = z2 > z ? z2 : z;
		pos[n].Set(x, y, z + ZHRWindDrift::WISP_LIFT);
		rgba[n].Set(clamp01(col[0] * light[0]), clamp01(col[1] * light[1]), clamp01(col[2] * light[2]), a);
		sizes[n] = w.size;
		angles[n] = ang;
		++n;
	}

	++s_frames;
	s_drawnTotal += (unsigned int)n;
	if (s_frames == 600 || (s_frames % 18000u) == 0u)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWind drift: blowing %s: %d wisps this frame (strength %.2f, speed %.0f, trim level %d), %u drawn over %u frames",
			s_ground == 1 ? "sand" : "snow", n, strength, speed, W3DRemaster_AutoTrimLevel(), s_drawnTotal, s_frames);
	*texture = s_wispTex;
	return n;
}

/// Device lost / shutdown: let the picture go (it is made again when needed).
void W3DRemasterWindDrift_ReleaseResources()
{
	REF_PTR_RELEASE(s_wispTex);
}
