/*
**	0 Hour Remastered: SHOCKWAVE RINGS (Options.ini RemasterShockwaves = Off (default, also when missing) / On;
**	-remasterShockwaves on|off).
**
**	When something really big goes off - the nuclear missile, each SCUD Storm warhead, MOAB / daisy cutter / fuel-air
**	bomb, nuke cannon shells, SCUD launcher missiles, bomb trucks, the particle cannon's beam landing, a building coming
**	down - a ring of dust with a thin pale pressure line at its front runs out over the ground from the blast: fast at
**	first, slowing, thinning to nothing. It starts in the same frame as the game's own explosion effect (it listens for
**	that effect being shown), so it is timed to it. The ring is a picture laid on the terrain like a scorch mark, lit by
**	the map's ground light, drawn only while it runs.
**
**	LOOK ONLY. It follows the ground's heights (read only); the blast, its damage and timing, the height map, pathing,
**	objects and everything the game logic reads are never changed, and the game logic never reads anything from here. No
**	random numbers at all (hashes of the place), so neither GameLogicRandom nor GameClientRandom is touched. The two
**	pictures are made in code (ZHR_ShockDust, ZHR_ShockFront): no art files.
*/
#include "W3DDevice/GameClient/W3DRemasterShockwaves.h"
#include "W3DDevice/GameClient/W3DRemasterShockwavesSim.h"

#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAir.h"
#include "W3DDevice/GameClient/W3DRemasterBlastMath.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unordered_map>
#include <windows.h>

#include "Common/GlobalData.h"
#include "Common/GameType.h"
#include "Common/ArchiveFileSystem.h"
#include "Common/NameKeyGenerator.h"
#include "Common/OptionPreferences.h"
#include "GameClient/FXList.h"
#include "GameClient/RemasterNewFire.h"
#include "GameClient/View.h"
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
	ZHRShock::Pool s_pool;
    // The second flash reuses a common FXList name. Match it back to the first
    // picture at this location so the standalone Daisy animation keeps its own art.
    struct AuroraFlash { float x,y; unsigned int frame; bool active; };
    AuroraFlash s_aurora[64] = {};
    unsigned s_nextFlash = 0;
    bool isAuroraFlash(const char* fx, const Coord3D* pos, unsigned frame)
    {
        if (!_stricmp(fx,"AirF_FX_AuroraBombExplode")) {
            s_aurora[s_nextFlash++ % 64] = {pos->x,pos->y,frame,true};
            return true;
        }
        if (_stricmp(fx,"FX_DaisyCutterFinalExplosion")) return false;
        for (auto& mark : s_aurora) {
            if (!mark.active || frame-mark.frame>140u) continue;
            const float dx=mark.x-pos->x, dy=mark.y-pos->y;
            if (dx*dx+dy*dy<16.f) {
                mark.active=false;
                return true;
            }
        }
        return false;
    }
	std::unordered_map<unsigned int, ZHRShock::Spec> s_pick;	///< FXList name key -> its ring (kind 0 = none)
	AsciiString s_map;
	unsigned int s_lastFrame = 0;
	TextureClass* s_tex[ZHRShock::LAYERS] = { nullptr, nullptr };
	bool s_texMade = false;
	bool s_loggedFirst = false, s_loggedDraw = false;
	unsigned int s_lastReport = 0, s_reportedAdded = 0;
	unsigned int s_skipAir = 0, s_byKind[ZHRShock::KIND_COUNT] = { 0 };
	unsigned int s_drawnFrames = 0, s_peakVerts = 0;

	const char* const KIND_NAME[ZHRShock::KIND_COUNT] = { "none", "nuke", "scud", "bigbomb", "shell", "beam", "building" };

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
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterShockwaves");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
		}
		char word[32];
		if (commandLineValue("-remasterShockwaves", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: unknown -remasterShockwaves '%s' (known: on, off); the Options.ini value is used", word);
		}
		s_pool.fps = LOGICFRAMES_PER_SECOND;
		if (mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: on (ground dust ring + pressure line from big blasts; %d logic frames a second; at most %d rings at once)",
				s_pool.fps, ZHRShock::MAX_RINGS);
		return mode;
	}

	void releaseTextures()
	{
		for (int i = 0; i < ZHRShock::LAYERS; ++i)
			REF_PTR_RELEASE(s_tex[i]);
		s_texMade = false;
	}

	TextureClass* makeTexture(int layer)
	{
		const int N = 256;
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
			UnsignedInt* row = (UnsignedInt*)(bits + y * pitch);
			for (int x = 0; x < N; ++x)
			{
				const float u = ((float)x + 0.5f) / (float)N * 2.0f - 1.0f;
				const float v = ((float)y + 0.5f) / (float)N * 2.0f - 1.0f;
				float c[4];
				ZHRShock::texel(layer, u, v, c);
				row[x] = ((UnsignedInt)(c[3] * 255.0f + 0.5f) << 24) | ((UnsignedInt)(c[0] * 255.0f + 0.5f) << 16)
					| ((UnsignedInt)(c[1] * 255.0f + 0.5f) << 8) | (UnsignedInt)(c[2] * 255.0f + 0.5f);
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

	void makeTextures()
	{
		if (s_texMade)
			return;
		bool ok = true;
		for (int i = 0; i < ZHRShock::LAYERS; ++i)
		{
			s_tex[i] = makeTexture(i);
			ok = ok && s_tex[i] != nullptr;
		}
		s_texMade = true;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: textures ZHR_ShockDust / ZHR_ShockFront made in code (256 x 256): %s", ok ? "ok" : "FAILED");
	}

	/// A new map (or a new game on the same map): running rings go.
	void checkMap()
	{
		const unsigned int frame = TheGameLogic ? TheGameLogic->getFrame() : 0;
		if (TheGlobalData->m_mapName.compare(s_map) != 0 || frame + 30 < s_lastFrame)
		{
			s_map = TheGlobalData->m_mapName;
			s_pool.clear();
            for (auto& mark : s_aurora) mark.active=false;
			s_loggedFirst = s_loggedDraw = false;
			s_lastReport = 0;
			s_reportedAdded = 0;
			s_skipAir = 0;
			for (int i = 0; i < ZHRShock::KIND_COUNT; ++i)
				s_byKind[i] = 0;
		}
		s_lastFrame = frame;
	}

	/// FXList tells us an effect was shown at pos (only where the watching player can see it).
	// Rendering only. The existing FX event owns the timing. One low bloom and one rolling rim.
    void RemasterFireBloom(float x, float y, float ground, unsigned int frame, bool large, bool aurora)
    {
        if (!W3DRemasterClouds_Drawing()) return;
        // 0 Hour Remastered (MOAB rework): the MOAB (the only "large" big bomb) gets no cloud bloom. Its lifted puff over a
        // low rolling rim read as a small mushroom cloud and hid the fireball; the MOAB's look is now drawn from its own
        // particle systems (W3DParticleSys.cpp, MoabArt) plus this file's dust ring. Daisy cutter / Aurora unchanged.
        if (large && !aurora) return;
        static const float at[] = { 0.f, .067f, .19f, .44f, 1.f };
        static const float wide[] = { 24.f, 97.f, 140.f, 163.f, 179.f };
        static const float tall[] = { 31.f, 58.f, 76.f, 92.f, 114.f };
        static const float lift[] = { 8.f, 0.f, 0.f, 13.f, 56.f };
        static const float heat[] = { 10.f, 5.8f, 2.2f, .26f, 0.f };
        const float scale = large ? 1.18f : .9f;
        const float seed = fmodf(fabsf(x*.72f+y*.48f), 922.f);
        for (int rim=0; rim<2; ++rim) {
            W3DRemasterCloudKey keys[5];
            for (int i=0; i<5; ++i) {
                keys[i].at=at[i];
                W3DRemasterCloudDesc& d=keys[i].desc;
                ZhrCloudsMath::defaults(d, rim ? W3DREMASTER_CLOUD_TORUS : W3DREMASTER_CLOUD_PUFF);
                d.x=x; d.y=y;
                d.z=ground + (rim ? 0.f : lift[i]*scale+(large ? 0.f : 3.f));
                d.height=tall[i]*scale*(rim ? .42f : (large ? 1.07f : 1.09f));
                d.radius=wide[i]*scale*(rim ? 1.34f : (large ? 1.f : 1.08f));
                d.shapeParams[0] = rim ? .72f+.16f*at[i] : 0.f;
                d.density=rim ? 1.35f : 2.75f;
                d.opacity=rim ? .59f : .91f-.45f*at[i];
                d.noiseScale=scale*(rim ? 17.f : 25.f);
                d.churn = 1.8f;
                d.rise = rim ? 3.f : 13.f;
                d.shadow = rim ? .12f : .40f;
                d.seed=seed+37.f*rim;
                d.glowX=x; d.glowY=y; d.glowZ=d.z+d.height*.47f;
                d.glowRadius=d.radius*(rim ? 1.34f : 1.09f);
                d.glowColor[0]=heat[i]*(rim ? .54f : (large ? 1.f : 1.42f));
                d.glowColor[1]=d.glowColor[0]*(i==0 ? .8f : i==1 ? .42f : .18f);
                d.glowColor[2]=d.glowColor[0]*(i==0 ? .33f : .021f);
                d.litColor[0]=.55f; d.litColor[1]=.39f; d.litColor[2]=.28f;
                d.shadeColor[0]=.26f; d.shadeColor[1]=.19f; d.shadeColor[2]=.16f;
            // A short, thin flash hugs the impact. Let the stock particles
            // and their separate dust fronts stay visible through the glow.
            if (aurora) {
                static const float fire[]  = {10.f, 7.f, 3.1f, .62f, 0.f};
                static const float alpha[] = {.78f, .65f, .47f, .22f, 0.f};
                d.radius=wide[i]*(rim ? .61f : .43f);
                d.height=tall[i]*(rim ? .16f : .56f);
                d.z=ground+(rim ? 1.f : 4.f+lift[i]*.36f);
                d.density=(rim ? .66f : .83f)*(1.f-.75f*at[i]);
                d.opacity=alpha[i]*(rim ? .34f : 1.f);
                d.shadow=rim ? .04f : .12f;
                d.churn=2.3f;
                d.noiseScale=rim ? 9.f : 14.f;
                d.rise=rim ? 1.5f : 8.f;
                d.glowZ=d.z+d.height*.44f;
                d.glowRadius=d.radius*(rim ? 1.16f : 1.06f);
                d.glowColor[0]=fire[i]*(rim ? .28f : 1.f);
                d.glowColor[1]=d.glowColor[0]*(i==0 ? .91f : i==1 ? .55f : .27f);
                d.glowColor[2]=d.glowColor[0]*(i==0 ? .58f : i==1 ? .15f : .045f);
                d.litColor[0]=.60f; d.litColor[1]=.54f; d.litColor[2]=.48f;
                d.shadeColor[0]=.25f; d.shadeColor[1]=.22f; d.shadeColor[2]=.21f;
            }
            }
            if (aurora)
                W3DRemasterClouds_Spawn(keys,5,frame,rim ? 32u : 47u,.012f,.42f);
            else
                W3DRemasterClouds_Spawn(keys,5,frame,rim ? 103u : (large ? 201u : 157u),.012f,.49f);
        }
    }




	/// What an effect list is to the drawn blasts, kept by its name key
	struct Known
	{
		const char* fuelAir;	///< its name when the Fuel Air Bomb's cloud listens for it, else nullptr
		int fireArt;			///< RemasterBlastArt, or -1
	};
	const Known& knownList(UnsignedInt nameKey)
	{
		static std::unordered_map<unsigned int, Known> s_known;
		const auto it = s_known.find(nameKey);
		if (it != s_known.end())
			return it->second;
		const AsciiString name = TheNameKeyGenerator->keyToName((NameKeyType)nameKey);
		Known k = { W3DRemasterFuelAir_KnownFX(name.str()), -1 };
		if (strcmp(name.str(), "FX_AuroraBombDetonate") == 0)
			k.fireArt = REMASTER_BLAST_AURORA;
		else if (strcmp(name.str(), "ScudStormMissileDetonation") == 0 || strcmp(name.str(), "Demo_ScudStormMissileDetonation") == 0)
			k.fireArt = REMASTER_BLAST_SCUDSTORM;
		return s_known.emplace(nameKey, k).first->second;
	}

    void blastHook(UnsignedInt nameKey, Real /*scorchRadius*/, Int /*shake*/, const Coord3D* pos)
	{
		// the blasts known by their effect lists (also with the shock waves off). A key's name is looked up once only: that is a walk
		// through every name of the game. (Never nameToKey: a name a mod does not have would get a new key, and keys must stay the same.)
		const Known* known = pos != nullptr && TheNameKeyGenerator != nullptr ? &knownList(nameKey) : nullptr;
		if (known != nullptr && known->fireArt >= 0 && RemasterNewFire_On())
			RemasterNewFire_Blast((RemasterBlastArt)known->fireArt, pos);
		const bool fuelAir = known != nullptr && known->fuelAir != nullptr && W3DRemasterFuelAir_FX(known->fuelAir, pos);
		if (s_mode != 1 || pos == nullptr || TheGameLogic == nullptr || TheTerrainLogic == nullptr || TheNameKeyGenerator == nullptr)
			return;
		ZHRShock::Spec spec;
		std::unordered_map<unsigned int, ZHRShock::Spec>::const_iterator it = s_pick.find(nameKey);
		if (it != s_pick.end())
			spec = it->second;
		else
		{
			const AsciiString name = TheNameKeyGenerator->keyToName((NameKeyType)nameKey);
			spec = ZHRShock::pick(name.str());
			// the neutron shell kills crews, not machines: no wall of dust with it (on a dark map that was a blue ring, like an EMP's)
			if (_stricmp(name.str(), "Neutron_WeaponFX_NukeCannon") == 0)
				spec.dust = -spec.dust;
			s_pick[nameKey] = spec;
		}
		if (spec.dust < 0.0f)
		{
			spec.dust = -spec.dust;	// (3D clouds off, or a mod's own particles: the classic effect keeps its ring)
			if (!W3DRemasterFuelAir_ModEffects() && W3DRemasterClouds_DrawingBlasts())
				spec = ZHRBlast::neutronLook() < 2 ? ZHRShock::spec(ZHRShock::KIND_SHELL, 72.0f, 0.8f, 0.0f, 0.0f, 0.60f)
					: ZHRShock::spec(ZHRShock::KIND_SHELL, 92.0f, 0.9f, 0.0f, 0.0f, 1.30f);	// (looks 2 and 3: a stronger wave of hot air)
		}
		if (spec.kind == ZHRShock::KIND_NONE)
			return;
		if (fuelAir)
			spec.dust = spec.front = 0.0f;	// its cloud has its own wall of dust; the bent air stays
		checkMap();
		// only blasts at ground level (read only): a warhead shot down high in the air leaves no ring on the ground
		const Real ground = TheTerrainLogic->getGroundHeight(pos->x, pos->y);
		// The Daisy Cutter animation ends above rooftops. Preserve the default ground filter elsewhere.
        const bool raisedBloom = spec.kind == ZHRShock::KIND_BIGBOMB && spec.radius < 285.f;
        if (pos->z - ground > (raisedBloom ? 95.f : 40.f))
		{
			++s_skipAir;
			return;
		}
		const unsigned int frame = TheGameLogic->getFrame();
		if (s_pool.add(pos->x, pos->y, ground, spec, (int)frame))
		{
			++s_byKind[spec.kind];
            if (spec.kind == ZHRShock::KIND_BIGBOMB)
                {
                const AsciiString fx = TheNameKeyGenerator->keyToName((NameKeyType)nameKey);
                const bool aurora = isAuroraFlash(fx.str(),pos,frame);
                // (Alpha Aurora, test looks 1-3: the opening puff stays, the main blast is the look's own cloud)
                const bool ownBlast = aurora && W3DRemasterFuelAir_AlphaLook() > 0 && !_stricmp(fx.str(),"FX_DaisyCutterFinalExplosion");
                if (!fuelAir && !ownBlast) RemasterFireBloom(pos->x,pos->y,ground,frame,spec.radius > 285.f,aurora);
            }
			if (!s_loggedFirst)
			{
				s_loggedFirst = true;
				const AsciiString name = TheNameKeyGenerator->keyToName((NameKeyType)nameKey);
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: first ring at (%.0f, %.0f): %s, runs %.0f units in %.2f s, from %s (frame %u)",
					(double)pos->x, (double)pos->y, KIND_NAME[spec.kind], (double)spec.radius, (double)spec.seconds, name.str(), frame);
			}
		}
	}

	// ---- testing aid: -remasterShockwavesDemo <frame> [-remasterShockwavesDemoKind nuke|scud|moab|daisy|shell|beam|building]
	// [-remasterShockwavesDemoX <x> -remasterShockwavesDemoY <y>]: at that logic frame the ring(s) of that blast start at the
	// given place (or where the camera looks), without the blast itself, so pictures do not have to wait ten minutes for a
	// superweapon. "scud" starts the nine rings of a SCUD Storm, one after the other. Pictures only; nothing else changes.
	int s_demoFrame = -1;		///< -1 = not read yet, 0 = off
	bool s_demoDone = false;

	void demo(unsigned int frame)
	{
		if (s_demoFrame < 0)
		{
			char word[32];
			s_demoFrame = (commandLineValue("-remasterShockwavesDemo", word, sizeof(word)) && isdigit((unsigned char)word[0]) != 0) ? atoi(word) : 0;
		}
		if (s_demoFrame <= 0 || s_demoDone || (int)frame < s_demoFrame || TheTacticalView == nullptr || TheTerrainLogic == nullptr)
			return;
		s_demoDone = true;
		Coord3D at = TheTacticalView->getPosition();
		char word[32];
		if (commandLineValue("-remasterShockwavesDemoX", word, sizeof(word)))
			at.x = (Real)atof(word);
		if (commandLineValue("-remasterShockwavesDemoY", word, sizeof(word)))
			at.y = (Real)atof(word);
		char kind[32] = "nuke";
		commandLineValue("-remasterShockwavesDemoKind", kind, sizeof(kind));
		const char* fx = "FX_Nuke";
		int count = 1;
		if (_stricmp(kind, "scud") == 0) { fx = "ScudStormMissileDetonation"; count = 9; }
		else if (_stricmp(kind, "moab") == 0) fx = "FX_MOABFinalExplosion";
		else if (_stricmp(kind, "daisy") == 0) fx = "FX_DaisyCutterFinalExplosion";
		else if (_stricmp(kind, "shell") == 0) fx = "WeaponFX_NukeCannon";
		else if (_stricmp(kind, "beam") == 0) fx = "FX_ParticleUplinkCannon_BeamHitsGround";
		else if (_stricmp(kind, "building") == 0) fx = "FX_LargeStructureDeath";
		const ZHRShock::Spec spec = ZHRShock::pick(fx);
		int made = 0;
		for (int i = 0; i < count; ++i)
		{
			float x = at.x, y = at.y;
			int born = s_demoFrame;
			if (count > 1)
			{
				// the storm's warheads land scattered over about 100 units, a third of a second apart
				const float a = 6.2831853f * ZHRShock::hash01(i, 3, 911), d = 20.0f + 75.0f * ZHRShock::hash01(i, 7, 912);
				x += cosf(a) * d; y += sinf(a) * d;
				born += i * (s_pool.fps / 3);
			}
			if (s_pool.add(x, y, TheTerrainLogic->getGroundHeight(x, y), spec, born))
			{
				++made;
				++s_byKind[spec.kind];
			}
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: demo: %d ring(s) of kind %s (as %s) started round (%.0f, %.0f) at frame %d (seen at frame %u)",
			made, KIND_NAME[spec.kind], fx, (double)at.x, (double)at.y, s_demoFrame, frame);
	}
}

Bool W3DRemasterShockwaves_On()
{
	if (s_mode < 0)
	{
		if (TheGlobalData == nullptr)
			return FALSE;
		s_mode = resolveMode();
		FXList::s_remasterShockwaveHook = blastHook;	// (also with the rings off: the Fuel Air Bomb's cloud is told here)
	}
	return s_mode == 1;
}

void W3DRemasterShockwaves_Reset()
{
	s_pool.clear();
            for (auto& mark : s_aurora) mark.active=false;
	s_map.clear();
}

Int W3DRemasterShockwaves_AirRings(W3DRemasterShockAirRing* out, Int max)
{
	if (s_mode != 1 || out == nullptr || max <= 0 || TheGameLogic == nullptr)
		return 0;
	const int frame = (int)TheGameLogic->getFrame();
	Int n = 0;
	for (int i = 0; i < s_pool.count && n < max; ++i)
	{
		const ZHRShock::Ring& k = s_pool.r[i];
		const float t = s_pool.t(k, frame);
		const float strength = ZHRShock::airStrength(k.s, t);
		if (strength <= 0.004f)
			continue;
		out[n].x = k.x; out[n].y = k.y; out[n].z = k.z + 4.0f;
		out[n].radius = ZHRShock::radiusAt(k.s, t);
		out[n].width = ZHRShock::airWidth(k.s, t);
		out[n].strength = strength;
		++n;
	}
	return n;
}

Int W3DRemasterShockwaves_AirPatches(float* out6, Int room)
{
	if (s_mode != 1 || out6 == nullptr || room <= 0 || TheGameLogic == nullptr)
		return 0;
	const int frame = (int)TheGameLogic->getFrame();
	Int n = 0;
	static bool logged = false;
	// several rings at once (a SCUD storm) share the room evenly, so the first does not take it all
	int alive = 0;
	for (int i = 0; i < s_pool.count; ++i)
		if (ZHRShock::airStrength(s_pool.r[i].s, s_pool.t(s_pool.r[i], frame)) >= 0.03f)
			++alive;
	const int share = alive > 0 ? (room / alive < 8 ? 8 : room / alive) : 0;
	for (int i = 0; i < s_pool.count; ++i)
	{
		const ZHRShock::Ring& k = s_pool.r[i];
		const float t = s_pool.t(k, frame);
		const float strength = ZHRShock::airStrength(k.s, t);
		const float radius = ZHRShock::radiusAt(k.s, t);
		float pr = 0.0f, step = 0.0f;
		const int count = ZHRShock::airPatches(radius, ZHRShock::airWidth(k.s, t), strength, room - n < share ? room - n : share, &pr, &step);
		for (int j = 0; j < count; ++j)
		{
			const float a = k.turn + step * (float)j;
			float* o = out6 + 6 * n++;
			o[0] = k.x + cosf(a) * radius;
			o[1] = k.y + sinf(a) * radius;
			o[2] = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(o[0], o[1]) + 3.0f : k.z + 3.0f;
			o[3] = pr;
			o[4] = strength * ZHRShock::AIR_HAZE;
			o[5] = 0.25f;
		}
		if (count > 0 && !logged)
		{
			logged = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: air ring: first %d patches of bent air (radius %.0f, strength %.2f) round a ring %.0f wide given to the heat haze pass (frame %d)",
				count, (double)pr, (double)(strength * ZHRShock::AIR_HAZE), (double)(2.0f * radius), frame);
		}
	}
	return n;
}

void W3DRemasterShockwaves_Draw(BaseHeightMapRenderObjClass* terrain, CameraClass* camera)
{
	if (!W3DRemasterShockwaves_On() || terrain == nullptr || TheGameLogic == nullptr || TheGlobalData == nullptr)
		return;
	WorldHeightMap* map = terrain->getMap();
	if (map == nullptr)
		return;	// (the shell map behind the menus gets the shockwaves like every map, user 2026-12-16)
	checkMap();
	const unsigned int frame = TheGameLogic->getFrame();
	if (!TheGameLogic->isInShellGame())
		demo(frame);	// kept: the testing aid fires once, on the match's map only, not on the menu background
	s_pool.age((int)frame);
	if (frame >= s_lastReport + 1800 && s_pool.added != s_reportedAdded)
	{
		s_lastReport = frame;
		s_reportedAdded = s_pool.added;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: frame %u: %u rings so far (nuke %u, scud %u, big bomb %u, shell %u, beam %u, building %u), %u folded into one, %u no room, %u too high in the air; %d running; drawn in %u frames, at most %u vertices a frame",
			frame, s_pool.added, s_byKind[ZHRShock::KIND_NUKE], s_byKind[ZHRShock::KIND_SCUD], s_byKind[ZHRShock::KIND_BIGBOMB], s_byKind[ZHRShock::KIND_SHELL],
			s_byKind[ZHRShock::KIND_BEAM], s_byKind[ZHRShock::KIND_BUILDING], s_pool.merged, s_pool.dropped, s_skipAir, s_pool.count, s_drawnFrames, s_peakVerts);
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
	unsigned int rgb = 0;
	for (int c = 0; c < 3; ++c)
		rgb = (rgb << 8) | (unsigned int)(ZHRShock::clamp(shade[c], 0.0f, 1.0f) * 255.0f + 0.5f);

	ShaderClass shader = ShaderClass::_PresetAlphaShader;
	Matrix4x4 identity(true);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, identity);
	VertexMaterialClass* vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	DX8Wrapper::Set_Shader(shader);

	const int MAX_VERTS = 24000;	// four a ground square; a nuclear ring at its widest needs about 6000
	int totalVerts = 0, draws = 0, ringsDrawn = 0;
	for (int layer = 0; layer < ZHRShock::LAYERS; ++layer)
	{
		if (s_tex[layer] == nullptr)
			continue;
		for (int i = 0; i < s_pool.count; ++i)
		{
			const ZHRShock::Ring& k = s_pool.r[i];
			const float t = s_pool.t(k, (int)frame);
			const float a = layer == 0 ? ZHRShock::dustAlpha(k.s, t) : ZHRShock::frontAlpha(k.s, t);
			const unsigned int A = (unsigned int)(a * 255.0f + 0.5f);
			if (A == 0)
				continue;
			const float R = ZHRShock::radiusAt(k.s, t);
			const float half = R / ZHRShock::EDGE;
			if (camera != nullptr && camera->Cull_Sphere(SphereClass(Vector3(k.x, k.y, k.z), half * 1.45f + 10.0f)))
				continue;
			// big rings are laid on every 2nd / 3rd ground point (each taking the highest ground near it, so they never sink in)
			const int step = half < 190.0f ? 1 : (half < 420.0f ? 2 : 3);
			const float cell = MAP_XY_FACTOR * (float)step;
			const float hd = cell * 0.7072f;
			Int minX = REAL_TO_INT_FLOOR((k.x - half) / cell) * step, minY = REAL_TO_INT_FLOOR((k.y - half) / cell) * step;
			Int maxX = (REAL_TO_INT_CEIL((k.x + half) / cell) + 1) * step, maxY = (REAL_TO_INT_CEIL((k.y + half) / cell) + 1) * step;
			if (minX < -border) minX = -border;
			if (minY < -border) minY = -border;
			if (maxX > xExtent - border - 1) maxX = xExtent - border - 1;
			if (maxY > yExtent - border - 1) maxY = yExtent - border - 1;
			// count the ground squares the ring covers (dynamic buffers are asked for at their exact size)
			int cells = 0;
			for (Int j = minY; j + step <= maxY; j += step)
				for (Int i2 = minX; i2 + step <= maxX; i2 += step)
				{
					const float dx = ((float)i2 + 0.5f * (float)step) * MAP_XY_FACTOR - k.x, dy = ((float)j + 0.5f * (float)step) * MAP_XY_FACTOR - k.y;
					if (ZHRShock::cellInRing(layer, sqrtf(dx * dx + dy * dy), hd, half))
						++cells;
				}
			if (cells == 0 || cells * 4 > MAX_VERTS)
				continue;
			const int nv = cells * 4, ni = cells * 6;
			const unsigned int diffuse = (A << 24) | rgb;
			const float lift = MAP_HEIGHT_SCALE * (step == 1 ? 0.30f : 0.60f);	// just above the ground, the scorch marks and the craters
			const float cs = cosf(k.turn), sn = sinf(k.turn);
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
				for (Int j = minY; j + step <= maxY; j += step)
					for (Int i2 = minX; i2 + step <= maxX; i2 += step)
					{
						const float dx = ((float)i2 + 0.5f * (float)step) * MAP_XY_FACTOR - k.x, dy = ((float)j + 0.5f * (float)step) * MAP_XY_FACTOR - k.y;
						if (!ZHRShock::cellInRing(layer, sqrtf(dx * dx + dy * dy), hd, half))
							continue;
						for (int q = 0; q < 4; ++q)
						{
							const Int gx = i2 + ((q & 1) ? step : 0), gy = j + ((q & 2) ? step : 0);
							const float X = (float)gx * MAP_XY_FACTOR, Y = (float)gy * MAP_XY_FACTOR;
							Int h = terrain->getClipHeight(gx + border, gy + border);
							if (step > 1)
							{
								for (Int oy = -1; oy <= 1; ++oy)
									for (Int ox = -1; ox <= 1; ++ox)
									{
										const Int hh = terrain->getClipHeight(gx + ox + border, gy + oy + border);
										if (hh > h)
											h = hh;
									}
							}
							v->x = X; v->y = Y;
							v->z = lift + (float)h * MAP_HEIGHT_SCALE;
							v->nx = 0.0f; v->ny = 0.0f; v->nz = 1.0f;
							v->diffuse = diffuse;
							const float px = (X - k.x) / (2.0f * half), py = (Y - k.y) / (2.0f * half);
							v->u1 = 0.5f + px * cs - py * sn;
							v->v1 = 0.5f + px * sn + py * cs;
							v->u2 = 0.0f; v->v2 = 0.0f;
							++v;
						}
						// corners: base+0 = (x, y), +1 = (x+1, y), +2 = (x, y+1), +3 = (x+1, y+1); split like the ground under it
						int tr[6];
						if (step == 1 && map->getFlipState(i2 + border, j + border))
						{
							tr[0] = base + 1; tr[1] = base + 2; tr[2] = base; tr[3] = base + 1; tr[4] = base + 3; tr[5] = base + 2;
						}
						else
						{
							tr[0] = base; tr[1] = base + 3; tr[2] = base + 2; tr[3] = base; tr[4] = base + 1; tr[5] = base + 3;
						}
						for (int q = 0; q < 6; ++q)
							*ib++ = (unsigned short)tr[q];
						base += 4;
					}
			}
			DX8Wrapper::Set_Texture(0, s_tex[layer]);
			DX8Wrapper::Set_Index_Buffer(ibAccess, 0);
			DX8Wrapper::Set_Vertex_Buffer(vbAccess);
			DX8Wrapper::Draw_Triangles(0, ni / 3, 0, nv);
			totalVerts += nv;
			++draws;
			if (layer == 0)
				++ringsDrawn;
		}
	}
	DX8Wrapper::Set_Texture(0, nullptr);

	if (draws > 0)
	{
		++s_drawnFrames;
		if ((unsigned int)totalVerts > s_peakVerts)
			s_peakVerts = (unsigned int)totalVerts;
	}
	if (!s_loggedDraw && draws > 0)
	{
		s_loggedDraw = true;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShockwaves: first drawn frame %u: %d ring(s), %d vertices, %d draws, ground light %.2f %.2f %.2f",
			frame, ringsDrawn, totalVerts, draws, (double)shade[0], (double)shade[1], (double)shade[2]);
	}
}
