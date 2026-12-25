/*
**	0 Hour Remastered: smoke shadows (RemasterSmokeShadows) and the extra smoke budget (RemasterSmokeCap).
**	See W3DRemasterSmokeShadowMath.h for the sums. DRAWING ONLY.
**	  - Smoke shadows: W3DParticleSys.cpp asks W3DRemasterSmokeShadow_Fill once per drawn frame, before any particle is drawn.
**	    It picks up to MAX_PER_SYSTEM puffs of each smoke system in view, follows each from the sun (the classic point sun the
**	    shadow map uses, with RemasterShadowLength) down to the ground and lays a soft dark spot there (our own picture made in
**	    code, ZHR_SmokeShadow; no art file). With RemasterWind on the puffs are taken where they are DRAWN (downwind), so the
**	    shadows drift with the smoke. Fewer spots at each RemasterAutoTrim level, none at level 4.
**	  - Extra smoke budget: sets g_remasterSmokeCapExtraPercent (ParticleSys.cpp) every drawn frame: 0 while the switch is off,
**	    CAP_EXTRA_PERCENT at trim level 0, less while trimming, 0 at level 4.
**	The game's particles are read, never changed. No random numbers.
*/

#include "W3DDevice/GameClient/W3DRemasterSmokeShadowMath.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"

#include <math.h>
#include <string.h>

#include "Common/GlobalData.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/Shell.h"
#include "GameLogic/GameLogic.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/W3DShadow.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

int RemasterSmokeShadows_Mode();	// GlobalData.cpp: 0 off, 1 on, 2 on + log
bool RemasterSmokeCap_On();		// GlobalData.cpp
extern Int g_remasterSmokeCapExtraPercent;	// ParticleSys.cpp
UnsignedInt RemasterSmokeCap_SmokeCount();	// ParticleSys.cpp
bool W3DRemasterWindDrift_SystemDrifts(int shader, int priority, bool billboard, bool groundAligned, bool plainParticles);
void W3DRemasterWindDrift_Offset(float x, float y, float ageSeconds, float* ox, float* oy);

namespace
{
	TextureClass* s_spotTex = nullptr;
	int s_mode = -1;			// RemasterSmokeShadows_Mode, read once
	int s_cap = -1;				// RemasterSmokeCap_On, read once
	unsigned int s_nextLog = 0;
	unsigned int s_frames = 0, s_spotsTotal = 0;

	/// ZHR_SmokeShadow: 64 x 64 soft round spot (alpha only; the colour is black from the vertices)
	TextureClass* makeSpotTexture()
	{
		const int N = 64;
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
			unsigned int* row = (unsigned int*)(bits + y * pitch);
			for (int x = 0; x < N; ++x)
			{
				const float a = ZHRSmokeShadow::spotPicture(((float)x + 0.5f) / (float)N, ((float)y + 0.5f) / (float)N);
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

	bool inGame()
	{
		return TheGameLogic != nullptr && TheGameLogic->isInGame();	// the shell map behind the menus included (user 2026-12-16)
	}
}

/// Once per drawn frame (before the particles): the extra smoke budget for the client particle code.
void W3DRemasterSmokeShadow_FrameBegin()
{
	if (s_cap < 0)
	{
		s_cap = RemasterSmokeCap_On() ? 1 : 0;
		if (s_cap)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSmokeCap: on (smoke particles may use up to %d%% more than the particle cap %d; every other particle keeps the classic cap; less while RemasterAutoTrim trims, none at level 4)",
				ZHRSmokeShadow::CAP_EXTRA_PERCENT, TheGlobalData != nullptr ? TheGlobalData->m_maxParticleCount : 0);
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSmokeCap: off");
	}
	g_remasterSmokeCapExtraPercent = s_cap ? ZHRSmokeShadow::capExtraPercent(W3DRemaster_AutoTrimLevel()) : 0;
}

/// Fills up to maxCount shadow spots (world place just over the ground, black with the spot's darkness, half-width, turn).
/// boxCenter / boxExtent: the visible box the particle code culls with (the spots may lie a little outside it).
int W3DRemasterSmokeShadow_Fill(const float boxCenter[3], const float boxExtent[3], Vector3* pos, Vector4* rgba, float* sizes,
	unsigned char* angles, int maxCount, TextureClass** texture)
{
	if (s_mode < 0)
	{
		s_mode = RemasterSmokeShadows_Mode();
		if (s_mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSmokeShadows: on (up to %d soft spots, %d per smoke system, darkest %.2f each, %.0f units over the ground; follows the sun and RemasterShadowLength; fewer while RemasterAutoTrim trims)%s",
				ZHRSmokeShadow::MAX_SPOTS, ZHRSmokeShadow::MAX_PER_SYSTEM, (double)ZHRSmokeShadow::SPOT_ALPHA_MAX, (double)ZHRSmokeShadow::LIFT,
				s_mode == 2 ? " (log)" : "");
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSmokeShadows: off");
	}
	if (s_mode == 0 || TheParticleSystemManager == nullptr || TheTerrainRenderObject == nullptr || TheW3DShadowManager == nullptr || !inGame())
		return 0;
	const int trim = W3DRemaster_AutoTrimLevel();
	int budget = ZHRSmokeShadow::spotsFor(trim);
	if (budget > maxCount)
		budget = maxCount;
	if (budget <= 0)
		return 0;
	if (s_spotTex == nullptr)
	{
		s_spotTex = makeSpotTexture();
		if (s_spotTex == nullptr)
			return 0;
	}
	*texture = s_spotTex;

	const Vector3 mapSun = TheW3DShadowManager->getLightPosWorld(0);
	const float mapPoint[3] = { mapSun.X, mapSun.Y, mapSun.Z };
	float sunPoint[3];
	W3DRemaster_ShadowSunPoint(mapPoint, sunPoint);	// the same sun as the shadow map
	const Vector3 sun(sunPoint[0], sunPoint[1], sunPoint[2]);
	float lengthScale = 1.0f;
	W3DRemaster_ShadowOffscreenWanted(&lengthScale);
	const float reach = ZHRSmokeShadow::MAX_REACH + 100.0f;

	int n = 0, systems = 0;
	ParticleSystemManager::ParticleSystemList& list = TheParticleSystemManager->getAllParticleSystems();
	for (ParticleSystemManager::ParticleSystemListIt it = list.begin(); it != list.end() && n < budget; ++it)
	{
		ParticleSystem* sys = *it;
		if (sys == nullptr)
			continue;
		const int shader = (int)sys->getShaderType(), priority = (int)sys->getPriority();
		const bool billboard = sys->shouldBillboard() != FALSE, ground = sys->isFieldParticle() != FALSE;
		const bool plain = sys->isUsingParticles() != FALSE;
		if (!ZHRSmokeShadow::isSmoke(shader, priority, billboard, ground, plain))
			continue;
		const UnsignedInt count = sys->getParticleCount();
		if (count == 0)
			continue;
		const bool drifts = W3DRemasterWindDrift_SystemDrifts(shader, priority, billboard, ground, plain);
		const int stride = ZHRSmokeShadow::strideFor((int)count);
		const float share = ZHRSmokeShadow::shareFor(((int)count + stride - 1) / stride);
		int k = 0;
		bool any = false;
		for (Particle* p = sys->getFirstParticle(); p && n < budget; p = p->m_systemNext, ++k)
		{
			if (k % stride != 0)
				continue;
			const Coord3D* at = p->getPosition();
			if (fabsf(at->x - boxCenter[0]) > boxExtent[0] + reach || fabsf(at->y - boxCenter[1]) > boxExtent[1] + reach)
				continue;
			float px = at->x, py = at->y;
			if (drifts)	// where the puff is drawn (downwind), so the shadow drifts with it
			{
				const UnsignedInt left = p->getLifetimeLeft();
				const float age = (p->m_lifetime > left ? (float)(p->m_lifetime - left) : 0.0f) * (1.0f / (float)LOGICFRAMES_PER_SECOND);
				float ox = 0.0f, oy = 0.0f;
				W3DRemasterWindDrift_Offset(px, py, age, &ox, &oy);
				px += ox;
				py += oy;
			}
			const float groundHere = TheTerrainRenderObject->getHeightMapHeight(px, py, nullptr);
			const float height = at->z - groundHere;
			const float dx = sun.X - px, dy = sun.Y - py, dz = sun.Z - at->z;
			const float dl = sqrtf(dx * dx + dy * dy + dz * dz);
			const float a = share * ZHRSmokeShadow::spotAlpha(p->getAlpha(), p->getSize(), height, dl > 1.0f ? dz / dl : 1.0f);
			if (a < 0.004f)
				continue;
			float gx = 0.0f, gy = 0.0f;
			if (!ZHRSmokeShadow::project(px, py, at->z, groundHere, sun.X, sun.Y, sun.Z, lengthScale, gx, gy))
				continue;
			// the spot only if it lands near the view
			if (fabsf(gx - boxCenter[0]) > boxExtent[0] + 100.0f || fabsf(gy - boxCenter[1]) > boxExtent[1] + 100.0f)
				continue;
			const float gz = TheTerrainRenderObject->getHeightMapHeight(gx, gy, nullptr);
			pos[n].Set(gx, gy, gz + ZHRSmokeShadow::LIFT);
			rgba[n].Set(0.0f, 0.0f, 0.0f, a);
			sizes[n] = ZHRSmokeShadow::spotSize(p->getSize(), height);
			angles[n] = (unsigned char)((p->getPersonality() * 37u) & 255u);
			++n;
			any = true;
		}
		systems += any ? 1 : 0;
	}

	++s_frames;
	s_spotsTotal += (unsigned int)n;
	if (s_mode == 2 && TheGameLogic != nullptr)
	{
		const unsigned int frame = TheGameLogic->getFrame();
		if (frame >= s_nextLog || frame + 1200 < s_nextLog)
		{
			s_nextLog = frame + 10 * LOGICFRAMES_PER_SECOND;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSmokeShadows: f=%u %d spots this frame from %d smoke systems (budget %d, trim %d); %u spots in %u frames; smoke budget +%d%%, smoke particles %u of %u (cap %d)",
				frame, n, systems, budget, trim, s_spotsTotal, s_frames, g_remasterSmokeCapExtraPercent, RemasterSmokeCap_SmokeCount(),
				TheParticleSystemManager->getParticleCount(), TheGlobalData->m_maxParticleCount);
		}
	}
	return n;
}
