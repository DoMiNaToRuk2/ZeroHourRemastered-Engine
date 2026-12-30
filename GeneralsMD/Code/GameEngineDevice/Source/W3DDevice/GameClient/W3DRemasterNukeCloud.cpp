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

// 0 Hour Remastered (nuke clouds): see GameClient/RemasterNukeCloud.h and W3DRemasterNukeCloudMath.h.
// DRAWING ONLY: reads the game's particle systems while they are drawn; no random numbers; nothing the logic reads.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <vector>
#include <windows.h>

#include "Common/ArchiveFileSystem.h"
#include "Common/FramePacer.h"
#include "Common/GlobalData.h"
#include "GameClient/FXList.h"
#include "GameClient/GameClient.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/RemasterNukeCloud.h"
#include "GameClient/RemasterNewFire.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "GameClient/TerrainVisual.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "W3DDevice/GameClient/W3DRemasterDayNight.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAir.h"
#include "W3DDevice/GameClient/W3DRemasterNukeCloudMath.h"
#include "W3DDevice/GameClient/W3DRemasterBlastMath.h"	// blast rework: the look of every nuke and the MOAB
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
	// which part of the classic effect a system is (the FX lists' own delays in seconds, so the blast time is known
	// whichever part is seen first)
	enum Part { PART_NONE = 0, PART_FLARE, PART_RING, PART_EXPLOSION, PART_MRING, PART_CLOUDRING, PART_STEM, PART_SHOCK };

	const int FAMILY_MOAB = ZHRNuke::FAMILY_COUNT;	///< the MOAB's blast (blast rework)
	const int FAMILY_NEUTRON = 20;	///< the neutron shell (Neutron_WeaponFX_NukeCannon; its shell of hot air is ZHRBlast::neutronAt)

	/// Which look a blast gets. The Chinese reactor uses the small nuke's systems, but only its FX list starts the stem 2 s late.
	int styleOf(int family, int style, int part, float delay)
	{
		if (family == FAMILY_MOAB)
			return ZHRBlast::STYLE_MOAB;
		if (family == FAMILY_NEUTRON)
			return ZHRBlast::STYLE_NEUTRON;
		if (family == ZHRNuke::FAMILY_BIG)
			return ZHRBlast::STYLE_MISSILE;
		if (family == ZHRNuke::FAMILY_GLA)
			return ZHRBlast::STYLE_GLA;
		if (part == PART_STEM && delay > 1.0f)
			return ZHRBlast::STYLE_REACTOR;
		return style;
	}

	struct Kind
	{
		unsigned char family;	///< ZHRNuke::Family
		unsigned char part;		///< Part
		unsigned char neutron;	///< RemasterNeutronPart
	};

	struct Event
	{
		int family;
		int style;			///< ZHRBlast::Style
		float x, y, z;		///< blast point on the ground
		float blastFrame;	///< logic frame of the blast (fractional)
		float age;			///< seconds since the blast
		float life;			///< the classic effect's life
		ZHRNuke::Profile prof;	///< the classic effect of this blast, measured from its own particle systems
		unsigned int partsSeen;	///< bit per Part already measured into prof
		float seed;			///< 0..1000: another look per blast (from its place, no random numbers)
		float nextLog;		///< age (s) of the next "cloud" log line (release log, a few per blast)
	};

	std::unordered_map<const ParticleSystemTemplate*, Kind> s_kinds;	///< template -> kind (templates live as long as the game)
	struct Seen
	{
		UnsignedInt lastFrame;	///< client frame last seen
		float firstNow;		///< logic time (frames) when first seen
		bool covered;		///< a cloud draws this system's blast (else it stays classic: the event table was full)
	};
	std::unordered_map<unsigned int, Seen> s_seen;	///< system id -> when seen (only nuke systems)
	std::vector<Event> s_events;
	unsigned int s_eventCount = 0;
	UnsignedInt s_frame = 0;
	float s_now = 0.0f;	///< logic time now in frames (with the smooth-motion phase)
	bool s_available = false;	///< the cloud renderer draws this frame (else everything stays classic)
	float s_lastNow = 0.0f;	///< s_now of the previous call (a jump back = a new game / map: old clouds are dropped)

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

	/// Seconds between the blast and the moment this system is first seen. The FX list makes ALL its systems at the blast and
	/// gives the later ones an initial delay inside the system, so every part is seen at the blast itself.
	float partDelay(int family, int part) { (void)family; (void)part; return 0.0f; }

	/// The start delay the FX list gave this system (seconds; the FX list sets it with setInitialDelay, and it differs per
	/// FX list: the power plant death stem starts at 2 s, the Nuke Cannon stem at 0.2 s). Particle frames run 30 per second.
	float startDelay(const ParticleSystem& sys) { return (float)sys.getDelayLeft() * (1.0f / 30.0f); }

	/// How far something moves in n particle frames that starts at speed v and is multiplied by d every frame (the particle
	/// update: v *= d; p += v).
	float travel(float v, float d, float n)
	{
		if (d <= 0.0f || n <= 0.0f)
			return 0.0f;
		if (d >= 0.9999f)
			return v * n;
		return v * d * (1.0f - powf(d, n)) / (1.0f - d);
	}

	float midValue(const GameClientRandomVariable& r) { return 0.5f * (r.getMinimumValue() + r.getMaximumValue()); }

	/// Measures one classic part of a blast into its profile, read only from the system's settings (no random numbers drawn).
	/// offZ = the system's height above the ground (the FX list's offset). Particle frames are 30 per second.
	void measurePart(ZHRNuke::Profile& P, int part, const ParticleSystemInfo& t, float offZ, float delay)
	{
		const float L = t.m_lifetime.getMaximumValue();
		if (L < 1.0f || L > 5000.0f)
			return;
		const float size = midValue(t.m_startSize) + travel(midValue(t.m_sizeRate), midValue(t.m_sizeRateDamping), L);
		const float half = 0.5f * (size > 0.0f ? size : 0.0f);
		const float vd = midValue(t.m_velDamping);
		float emitR = 0.0f;
		if (t.m_emissionVolumeType == ParticleSystemInfo::CYLINDER)
			emitR = t.m_emissionVolume.cylinder.radius;
		else if (t.m_emissionVolumeType == ParticleSystemInfo::SPHERE)
			emitR = t.m_emissionVolume.sphere.radius;
		float vr = 0.0f, vup = 0.0f;
		switch (t.m_emissionVelocityType)
		{
		case ParticleSystemInfo::CYLINDRICAL: vr = midValue(t.m_emissionVelocity.cylindrical.radial); vup = midValue(t.m_emissionVelocity.cylindrical.normal); break;
		case ParticleSystemInfo::OUTWARD: vr = midValue(t.m_emissionVelocity.outward.speed); break;
		case ParticleSystemInfo::HEMISPHERICAL: vr = vup = 0.7f * midValue(t.m_emissionVelocity.hemispherical.speed); break;
		case ParticleSystemInfo::SPHERICAL: vr = midValue(t.m_emissionVelocity.spherical.speed); break;
		default: break;
		}
		// the particles have mostly faded by 60% of their life: that is where the visible edge is
		const float rad = fabsf(emitR + travel(vr, vd, L * 0.6f));
		const float rise = t.m_driftVelocity.z * L + travel(vup, vd, L);
		const float end = delay + ((float)t.m_systemLifetime + L) * (1.0f / 30.0f);
		if (offZ < 0.0f)
			offZ = 0.0f;
		switch (part)
		{
		case PART_EXPLOSION:
			P.fireR = rad + half; P.fireZ0 = offZ; P.fireZ1 = offZ + rise * 0.75f; P.fireT0 = delay; P.fireT1 = end;
			break;
		case PART_CLOUDRING:
			P.capR = rad + half; P.capZ0 = offZ; P.capZ1 = offZ + rise; P.capT0 = delay; P.capT1 = end;
			break;
		case PART_MRING:
			P.ringR = rad; P.ringZ0 = offZ; P.ringZ1 = offZ + rise; P.ringT0 = delay; P.ringT1 = end;
			break;
		case PART_STEM:
			P.stemR = half + 0.5f * emitR; P.stemTop = offZ + rise; P.stemT0 = delay; P.stemT1 = end;
			break;
		case PART_SHOCK:
			P.surgeR = emitR + (vr > 0.0f ? travel(vr, vd, L * 0.6f) : 0.0f) + half * 0.5f;
			break;
		default:
			return;
		}
		ZHRNuke::finishProfile(P);
	}

	const char* familyName(int f) { return f == FAMILY_MOAB ? "moab" : f == FAMILY_NEUTRON ? "neutron" : f == ZHRNuke::FAMILY_BIG ? "big" : (f == ZHRNuke::FAMILY_GLA ? "gla" : "small"); }

	Kind classify(const AsciiString& name)
	{
		Kind k = { ZHRNuke::FAMILY_NONE, PART_NONE, REMASTER_NEUTRON_NONE };
		const char* n = name.str();
		// the MOAB's fireball and smoke pall (its embers, dust surge, fire ring and flare stay particles)
		if (_stricmp(n, "MOABExplosionArms") == 0) { k.family = FAMILY_MOAB; k.part = PART_EXPLOSION; return k; }
		if (_stricmp(n, "MOABMushroomStem") == 0) { k.family = FAMILY_MOAB; k.part = PART_STEM; return k; }
		// the neutron shell: these five are in its effect list only. Its other two (NeutronFlare, AirF_AuroraBombScatterIgnite2)
		// are shared with the neutron mines and the Aurora bomb: see neutronShared
		// (a mod with its own effect lists keeps its own shell: it is told by what its list is made of)
		const bool neutron = !W3DRemasterFuelAir_ModEffects();
		static const struct { const char* name; unsigned char part, neutron; } shell[] = {
			{ "NeutronRing", PART_SHOCK, REMASTER_NEUTRON_HIDDEN }, { "NeutronLenzflare", PART_SHOCK, REMASTER_NEUTRON_LENS },
			{ "NeutronMushroomExplosion", PART_SHOCK, REMASTER_NEUTRON_FLAME }, { "NeutronDust", PART_SHOCK, REMASTER_NEUTRON_SMOKE },
			{ "NeutronDustRingDust", PART_SHOCK, REMASTER_NEUTRON_SMOKE }, { "NeutronFlare", PART_FLARE, REMASTER_NEUTRON_FLARE },
			{ "AirF_AuroraBombScatterIgnite2", PART_FLARE, REMASTER_NEUTRON_HEART } };
		for (size_t i = 0; neutron && i < sizeof(shell) / sizeof(shell[0]); ++i)
			if (_stricmp(n, shell[i].name) == 0)
			{
				k.family = FAMILY_NEUTRON;
				k.part = shell[i].part;
				k.neutron = shell[i].neutron;
				return k;
			}
		// (no part of a blast by itself: only where a shell's sparks carry it, see noteNeutronKids)
		if (neutron && _stricmp(n, "AirF_AuroraBombExplosion") == 0) { k.neutron = REMASTER_NEUTRON_FIRE; return k; }
		const char* rest = nullptr;
		if (_strnicmp(n, "NukeCannon", 10) == 0) { k.family = ZHRNuke::FAMILY_SMALL; rest = n + 10; }
		else if (_strnicmp(n, "NukeGLA", 7) == 0) { k.family = ZHRNuke::FAMILY_GLA; rest = n + 7; }
		else if (_strnicmp(n, "NukeBaikonur", 12) == 0) return k;	// green campaign nuke: stays classic
		else if (_strnicmp(n, "Nuke", 4) == 0) { k.family = ZHRNuke::FAMILY_BIG; rest = n + 4; }
		else return k;
		if (_stricmp(rest, "Flare") == 0) k.part = PART_FLARE;
		else if (_stricmp(rest, "Ring") == 0) k.part = PART_RING;
		else if (_stricmp(rest, "MushroomExplosion") == 0) k.part = PART_EXPLOSION;
		else if (_stricmp(rest, "MushroomRing") == 0) k.part = PART_MRING;
		else if (_stricmp(rest, "MushroomCloudRing") == 0) k.part = PART_CLOUDRING;
		else if (_stricmp(rest, "MushroomStem") == 0) k.part = PART_STEM;
		else if (_stricmp(rest, "Shockwave") == 0 || _stricmp(rest, "ShockwaveInverted") == 0) k.part = PART_SHOCK;
		if (k.part == PART_NONE)
			k.family = ZHRNuke::FAMILY_NONE;
		return k;
	}

	// ---- the neutron shell's shared systems ----
	const ParticleSystem* s_partOf = nullptr;	///< the system RemasterNukeCloud_SkipSystem was asked about last
	Int s_part = REMASTER_NEUTRON_NONE;			///< ... and what it is of a neutron shell's blast
	std::unordered_map<unsigned int, UnsignedInt> s_neutronKids;	///< systems the shell's ignition sparks carry (fire and smoke) -> frame last seen

	/// What the sparks of a shell carry: the Aurora's fireballs and their smoke, here part of the shell's blast
	void noteNeutronKids(ParticleSystem* sys)
	{
		for (Particle* p = sys->getFirstParticle(); p != nullptr; p = p->m_systemNext)
			if (p->m_systemUnderControl != nullptr)
				s_neutronKids[(unsigned int)p->m_systemUnderControl->getSystemID()] = s_frame;
	}

	/// NeutronFlare or AirF_AuroraBombScatterIgnite2: part of a neutron shell's blast? The effect list makes all its systems in one
	/// call: the same place, the same frame, ids next to each other. A mine or an Aurora bomb never makes a NeutronRing beside them.
	bool neutronShared(ParticleSystem* sys)
	{
		const int id = (int)sys->getSystemID();
		Coord3D pos;
		sys->getPosition(&pos);
		const bool flare = _stricmp(sys->getTemplate()->getName().str(), "NeutronFlare") == 0;
		for (int k = flare ? -1 : 1; k != (flare ? -9 : 9); k += flare ? -1 : 1)	// (the flare is made just after the ring, the sparks before)
		{
			ParticleSystem* other = TheParticleSystemManager->findParticleSystem((ParticleSystemID)(id + k));
			if (other == nullptr || other->getTemplate() == nullptr || other->getStartFrame() != sys->getStartFrame() ||
				_stricmp(other->getTemplate()->getName().str(), "NeutronRing") != 0)
				continue;
			Coord3D at;
			other->getPosition(&at);
			return fabsf(at.x - pos.x) < 1.0f && fabsf(at.y - pos.y) < 1.0f;
		}
		return false;
	}

	float s_neutronLight[3] = { 1.0f, 0.88f, 0.74f };	///< looks 1 to 3: how much of the game's own light on the ground is drawn
	std::vector<Coord3D> s_neutronRefused;	///< looks 1 to 3: shells whose cloud found no room in this frame's list

	/// ... their fireball and smoke are the game's own then
	bool neutronRefused(ParticleSystem* sys)
	{
		if (s_neutronRefused.empty())
			return false;
		Coord3D pos;
		sys->getPosition(&pos);
		for (size_t i = 0; i < s_neutronRefused.size(); ++i)
			if (fabsf(pos.x - s_neutronRefused[i].x) < 130.0f && fabsf(pos.y - s_neutronRefused[i].y) < 130.0f)
				return true;
		return false;
	}

	/// Neutron shell, looks 1 to 3: its dust has the colour of the ground there (sand, grass, snow), and its smoke the light of the
	/// hour (the day and night cycle darkens the drawn world, not the map's own light)
	void neutronSurroundings(float x, float y, W3DRemasterCloudDesc& d)
	{
		if (TheTerrainVisual != nullptr)
		{
			float sum[3] = { 0.0f, 0.0f, 0.0f };
			static const float at[5][2] = { { 0.0f, 0.0f }, { 60.0f, 15.0f }, { -60.0f, -15.0f }, { 15.0f, -60.0f }, { -15.0f, 60.0f } };
			for (int i = 0; i < 5; ++i)
			{
				RGBColor c;
				TheTerrainVisual->getTerrainColorAt(x + at[i][0], y + at[i][1], &c);
				sum[0] += 0.2f * c.red; sum[1] += 0.2f * c.green; sum[2] += 0.2f * c.blue;
			}
			const float grey = 0.30f * sum[0] + 0.59f * sum[1] + 0.11f * sum[2];
			if (grey > 0.02f)	// (always as light as dust is; its tint is the ground's: sand, soil, or grey-white from snow)
			{
				const float hi = fmaxf(sum[0], fmaxf(sum[1], sum[2])), lo = fminf(sum[0], fminf(sum[1], sum[2]));
				const float pale = 1.0f - fminf(1.0f, 3.5f * (hi - lo) / hi);
				for (int k = 0; k < 3; ++k)
				{
					const float v = (0.36f + (0.22f + 0.16f * pale) * grey) * (0.15f + 0.85f * sum[k] / grey);
					d.litColor[k] = v < 0.72f ? v : 0.72f;
				}
				// the game's own light on the ground: firelight, and less of it where the ground is pale (snow must not go white)
				s_neutronLight[0] = 1.0f - 0.45f * pale;
				s_neutronLight[1] = 0.88f * (1.0f - 0.55f * pale);
				s_neutronLight[2] = 0.74f * (1.0f - 0.65f * pale);
			}
		}
		W3DRemaster_DayNightMultiply(d.shadeColor);
		const float light = 0.30f * d.shadeColor[0] + 0.59f * d.shadeColor[1] + 0.11f * d.shadeColor[2];
		if (light < 1.0f)
			d.glowColor[0] *= 0.75f + 0.25f * light;	// (a dark world needs less of the fire's light)
	}

	// ---- the shared cloud renderer (cloudcore, W3DRemasterClouds.h): drawn in immediate mode, every drawn frame ----
	bool cloudsAvailable() { return W3DRemasterClouds_DrawingBlasts(); }

	/// Testing aid: -remasterNukeCloudDemo <frame>@<x>@<y>@big|small|<FX list name>[/...] plays the real FX list (FX_Nuke,
	/// WeaponFX_NukeCannon or the one named: flash, sound, shake, the classic systems) at that place - client effects only.
	void demo()
	{
		struct Group { int frame; float x, y; char kind[64]; bool done; };
		static Group s_groups[8];
		static int s_groupCount = -1;
		if (s_groupCount < 0)
		{
			s_groupCount = 0;
			char spec[600];
			if (commandLineValue("-remasterNukeCloudDemo", spec, sizeof(spec)))
			{
				char* p = spec;
				while (p != nullptr && *p != 0 && s_groupCount < 8)
				{
					char* next = strchr(p, '/');
					if (next != nullptr)
						*next++ = 0;
					Group g = { 0, 0.0f, 0.0f, { 0 }, false };
					if (sscanf(p, "%d@%f@%f@%63s", &g.frame, &g.x, &g.y, g.kind) == 4)
						s_groups[s_groupCount++] = g;
					else
						NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: demo: cannot read '%s' (want frame@x@y@big|small)", p);
					p = next;
				}
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: demo: %d test nuke(s) asked for (testing aid)", s_groupCount);
			}
		}
		if (s_groupCount == 0 || TheGameLogic == nullptr || TheFXListStore == nullptr || TheTerrainLogic == nullptr)
			return;
		const int now = (int)TheGameLogic->getFrame();
		for (int i = 0; i < s_groupCount; ++i)
		{
			Group& g = s_groups[i];
			if (g.done || now < g.frame || now > g.frame + 30)
				continue;
			g.done = true;
			// big, small, or the name of any FX list (e.g. Nuke_WeaponFX_NapalmMissileDetonation, the Nuke Battlemaster death)
			const char* fx = _stricmp(g.kind, "small") == 0 ? "WeaponFX_NukeCannon" : (_stricmp(g.kind, "big") == 0 ? "FX_Nuke" : g.kind);
			const FXList* list = TheFXListStore->findFXList(fx);
			Coord3D pos;
			pos.x = g.x;
			pos.y = g.y;
			pos.z = TheTerrainLogic->getGroundHeight(g.x, g.y);
			if (list != nullptr)
				FXList::doFXPos(list, &pos);
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: demo: frame %d, %s at (%.0f, %.0f, %.0f)%s", now, fx, pos.x, pos.y, pos.z,
				list != nullptr ? "" : " - no such FX list");
		}
	}
}

void RemasterNukeCloud_FrameBegin()
{
	// testing aid: -remasterBlastLook 0..3 (0 = the approved neutron shell, 1 to 3 = the richer ones to choose from)
	static bool s_lookRead = false;
	if (!s_lookRead)
	{
		s_lookRead = true;
		char look[16];
		if (commandLineValue("-remasterBlastLook", look, sizeof(look)) && look[0] >= '0' && look[0] <= '3')
			ZHRBlast::neutronLook() = look[0] - '0';
	}
	demo();
	if (TheGameClient == nullptr)
		return;
	// The cloud renderer's immediate list is emptied by every submit, so the clouds are given again on EVERY drawn frame - also
	// when the client frame has not moved on (a paused game, or more pictures than client frames with smooth motion); giving
	// them only once per client frame made them vanish (paused: never drawn at all)
	const UnsignedInt frame = TheGameClient->getFrame();
	const bool newFrame = frame != s_frame;
	s_frame = frame;
	s_available = cloudsAvailable();
	// time from the logic frame counter (+ the smooth-motion phase): follows game speed and pause, same in every replay speed
	if (TheGameLogic != nullptr)
	{
		const float phase = (TheFramePacer != nullptr && TheFramePacer->isSmoothMotion()) ? (float)TheFramePacer->getLogicFramePhase() : 1.0f;
		s_now = (float)TheGameLogic->getFrame() - 1.0f + phase;
	}
	if (s_now + 2.0f < s_lastNow)
	{
		s_events.clear();
		s_seen.clear();
		s_neutronKids.clear();
	}
	s_lastNow = s_now;
	W3DRemasterFuelAir_FrameBegin(s_now, s_available);
	s_neutronRefused.clear();

	for (size_t i = 0; i < s_events.size();)
	{
		Event& e = s_events[i];
		float age = (s_now - e.blastFrame) * (1.0f / (float)LOGICFRAMES_PER_SECOND);
		if (age < e.age)
			age = e.age;	// never backwards
		e.age = age;
		e.life = ZHRBlast::life(e.style);
		if (e.age >= e.life)
		{
			s_events[i] = s_events.back();
			s_events.pop_back();
			continue;
		}
		if (s_available)
		{
			W3DRemasterCloudDesc clouds[1];
			// night maps: the fire glows deep orange / red and the smoke is darker (0 on day maps = the day look exactly)
			float night = 0.0f;
			if (TheGlobalData != nullptr)
			{
				const RGBColor& dl = TheGlobalData->m_terrainDiffuse[0];
				night = ZHRNuke::nightAmount(dl.red, dl.green, dl.blue, TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT);
				if (e.nextLog < 0.6f && e.age >= e.nextLog && s_eventCount <= 8)
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: scene light diffuse (%.2f, %.2f, %.2f) time of day %d -> night %.2f",
						(double)dl.red, (double)dl.green, (double)dl.blue, (int)TheGlobalData->m_timeOfDay, (double)night);
			}
			const int n = ZHRBlast::cloudAt(e.style, e.age, e.x, e.y, e.z, e.seed, night, clouds[0]) ? 1 : 0;
			if (n > 0 && e.style == ZHRBlast::STYLE_NEUTRON && ZHRBlast::neutronLook() > 0)
				neutronSurroundings(e.x, e.y, clouds[0]);
			else if (n > 0 && e.style == ZHRBlast::STYLE_NEUTRON && !RemasterNewFire_On())
				clouds[0].shadeColor[0] = 0.0f;	// (the game's own white fireball sprites are drawn: no second heart on top)
			int added = 0;
			for (int c = 0; c < n; ++c)
				added += W3DRemasterClouds_Add(clouds[c]) ? 1 : 0;
			if (added < n && e.style == ZHRBlast::STYLE_NEUTRON && ZHRBlast::neutronLook() > 0)
			{
				Coord3D at;
				at.x = e.x; at.y = e.y; at.z = e.z;
				s_neutronRefused.push_back(at);
			}
			// what is handed to the renderer, a few lines per blast (at 0.5, 3, 6, 12 s) - to check the game against the harness
			if (n > 0 && e.age >= e.nextLog && s_eventCount <= 8)
			{
				if (e.nextLog < 0.6f)
				{
					const ZHRNuke::Profile& P = e.prof;
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: look %d (0 missile, 1 GLA, 2 shell, 3 reactor, 4 MOAB)", e.style);
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: %s profile (parts %x): fire r%.0f z%.0f-%.0f %.1f-%.1f s, cap r%.0f z%.0f-%.0f %.1f-%.1f s, ring r%.0f, stem r%.0f top %.0f, ground r%.0f, life %.1f s",
						familyName(e.family), e.partsSeen, P.fireR, P.fireZ0, P.fireZ1, P.fireT0, P.fireT1, P.capR, P.capZ0, P.capZ1, P.capT0, P.capT1,
						P.ringR, P.stemR, P.stemTop, P.surgeR, P.life);
				}
				const W3DRemasterCloudDesc& d = clouds[0];
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: cloud at %.1f s: %d of %d added; [0] shape %d at (%.0f, %.0f, %.0f) radius %.0f height %.0f density %.2f opacity %.2f",
					(double)e.age, added, n, (int)d.shape, (double)d.x, (double)d.y, (double)d.z, (double)d.radius, (double)d.height, (double)d.density, (double)d.opacity);
				e.nextLog = e.nextLog < 0.6f ? 3.0f : e.nextLog * 2.0f;
			}
		}
		++i;
	}

	// forget nuke systems that are gone (ids are not reused for a long time; this only keeps the table small)
	if (newFrame && (frame & 63) == 0)
	{
		for (std::unordered_map<unsigned int, Seen>::iterator it = s_seen.begin(); it != s_seen.end();)
		{
			if (frame - it->second.lastFrame > 120)
				it = s_seen.erase(it);
			else
				++it;
		}
		for (std::unordered_map<unsigned int, UnsignedInt>::iterator it = s_neutronKids.begin(); it != s_neutronKids.end();)
		{
			if (frame - it->second > 120)
				it = s_neutronKids.erase(it);
			else
				++it;
		}
	}
}

Int RemasterNukeCloud_NeutronPart(const ParticleSystem* sys)
{
	return sys == s_partOf ? s_part : REMASTER_NEUTRON_NONE;
}

void RemasterNukeCloud_NeutronLight(Real rgb[3])
{
	for (int c = 0; ZHRBlast::neutronLook() > 0 && c < 3; ++c)
		rgb[c] *= s_neutronLight[c];
}

Bool RemasterNukeCloud_SkipSystem(ParticleSystem* sys)
{
	s_partOf = sys;
	s_part = REMASTER_NEUTRON_NONE;
	const ParticleSystemTemplate* tmpl = sys->getTemplate();
	if (tmpl == nullptr)
		return FALSE;
	static const Bool s_modParticles = TheArchiveFileSystem != nullptr && TheArchiveFileSystem->isRemasterModFile("data\\ini\\particlesystem.ini");
	if (s_modParticles)
		return FALSE;	// a mod's own explosions are shown as its author made them
	if (W3DRemasterFuelAir_SkipSystem(sys))
		return TRUE;
	std::unordered_map<const ParticleSystemTemplate*, Kind>::iterator it = s_kinds.find(tmpl);
	if (it == s_kinds.end())
		it = s_kinds.emplace(tmpl, classify(tmpl->getName())).first;
	const Kind k = it->second;
	if (!s_neutronKids.empty())
	{
		const std::unordered_map<unsigned int, UnsignedInt>::iterator kid = s_neutronKids.find((unsigned int)sys->getSystemID());
		if (kid != s_neutronKids.end())
		{
			kid->second = s_frame;
			noteNeutronKids(sys);	// the fireballs' own smoke
			if (s_available && ZHRBlast::neutronLook() > 0 && !neutronRefused(sys))
				return TRUE;	// (looks 1 to 3: the cloud is the fireball and its smoke)
			if (s_available && k.neutron == REMASTER_NEUTRON_FIRE)
				s_part = REMASTER_NEUTRON_FIRE;
			return FALSE;
		}
	}
	if (k.family == ZHRNuke::FAMILY_NONE)
		return FALSE;

	const unsigned int id = (unsigned int)sys->getSystemID();
	std::unordered_map<unsigned int, Seen>::iterator seen = s_seen.find(id);
	if (k.family == FAMILY_NEUTRON && k.part == PART_FLARE && seen == s_seen.end() && !neutronShared(sys))
	{
		const Seen other = { s_frame, s_now, false };	// a neutron mine or an Aurora bomb: as it always was
		seen = s_seen.emplace(id, other).first;
	}
	float sysAge = 0.0f;	// seconds since this system was first seen
	bool covered = false;
	if (seen == s_seen.end())
	{
		Seen sn = { s_frame, s_now, false };
		// a new system of a nuke: part of a blast we know, or a new blast?
		Coord3D pos;
		sys->getPosition(&pos);
		const float delay = partDelay(k.family, k.part);
		const float sysDelay = startDelay(*sys);
		const float groundZ = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(pos.x, pos.y) : pos.z;
		bool known = false;
		for (size_t i = 0; i < s_events.size(); ++i)
		{
			Event& e = s_events[i];
			const float dx = e.x - pos.x, dy = e.y - pos.y;
			// the same blast only: every part of one FX list is made in the same frame at the same X / Y (its offsets are
			// height only), and a part already measured means another blast close by (Battlemasters dying together, a salvo).
			// Both shock wave systems of FX_Nuke / FX_NukeGLA are PART_SHOCK
			if (e.family == k.family && dx * dx + dy * dy < 16.0f * 16.0f &&
				fabsf((s_now - e.blastFrame) * (1.0f / (float)LOGICFRAMES_PER_SECOND) - delay) < 0.1f &&
				(k.part == PART_SHOCK || k.family == FAMILY_NEUTRON || (e.partsSeen & (1u << k.part)) == 0))
			{
				known = true;
				// another part of this blast: measure it (the FX list makes all its parts in one frame, before the cloud is drawn)
				if ((e.partsSeen & (1u << k.part)) == 0)
				{
					e.partsSeen |= 1u << k.part;
					measurePart(e.prof, k.part, *sys, pos.z - e.z, sysDelay);
					e.style = styleOf(k.family, e.style, k.part, sysDelay);
				}
				break;
			}
		}
		sn.covered = known;
		if (!known && s_events.size() < 16)
		{
			sn.covered = true;
			Event e;
			e.family = k.family;
			e.style = styleOf(k.family, ZHRBlast::STYLE_SHELL, k.part, sysDelay);
			e.x = pos.x;
			e.y = pos.y;
			e.z = groundZ;
			e.age = delay;
			e.blastFrame = s_now - delay * (float)LOGICFRAMES_PER_SECOND;
			ZHRNuke::defaultProfile(k.family, e.prof);
			e.partsSeen = 1u << k.part;
			measurePart(e.prof, k.part, *sys, pos.z - groundZ, sysDelay);
			ZHRNuke::finishProfile(e.prof);
			e.life = ZHRBlast::life(e.style);
			e.seed = fmodf(fabsf(pos.x * 0.37f + pos.y * 0.73f), 1000.0f);
			e.nextLog = 0.5f;
			s_events.push_back(e);
			++s_eventCount;
			if (s_eventCount <= 20)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeCloud: nuke %u (%s, from '%s') at (%.0f, %.0f, %.0f), %.1f s, renderer %s",
					s_eventCount, familyName(k.family), tmpl->getName().str(), e.x, e.y, e.z, e.life,
					s_available ? "on" : "off (classic)");
		}
		s_seen.emplace(id, sn);
		covered = sn.covered;
	}
	else
	{
		covered = seen->second.covered;
		seen->second.lastFrame = s_frame;
		sysAge = (s_now - seen->second.firstNow) * (1.0f / (float)LOGICFRAMES_PER_SECOND);
	}

	if (k.family == FAMILY_NEUTRON)
	{
		if (covered && k.part == PART_FLARE)
			noteNeutronKids(sys);
		if (s_available && covered)
			s_part = k.neutron;
		else if (covered && k.neutron == REMASTER_NEUTRON_FLARE)
			s_part = REMASTER_NEUTRON_LAIDFLARE;
		if (ZHRBlast::neutronLook() > 0 && (s_part == REMASTER_NEUTRON_HEART || s_part == REMASTER_NEUTRON_SMOKE) && !neutronRefused(sys))
			return TRUE;	// (looks 1 to 3: these are in the cloud too)
		return s_part == REMASTER_NEUTRON_HIDDEN;	// only the flat ring is drawn anew
	}
	// while the new cloud is drawn, the classic cap, stem, rolling ring and the huge flat additive "fireball" disc are not
	// the lens flare keeps its first flash, then its huge white glow (it lives 23 s) would wash the cloud out
	// the grey dust sheets of the shock wave (alpha EXCloud01, 250 puffs living 20 s) are drawn by the cloud's ground surge instead
	return s_available && covered && (k.part == PART_CLOUDRING || k.part == PART_STEM || k.part == PART_MRING || k.part == PART_EXPLOSION || k.part == PART_SHOCK ||
		(k.part == PART_FLARE && sysAge > 1.2f));
}
