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

// Zero Hour Remastered (new fire, switch RemasterNewFire): see GameClient/RemasterNewFire.h and W3DRemasterNewFireMath.h.
// DRAWING ONLY: reads the game's particle systems while they are drawn; makes two pictures in code; no random numbers.

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <thread>
#include <unordered_map>
#include <vector>
#include <windows.h>

#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "GameClient/Drawable.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/RemasterNewFire.h"
#include "GameClient/RemasterNukeCloud.h"
#include "Common/FramePacer.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/W3DRemasterFlameJetMath.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAir.h"	// is this a mod's own effect
#include "W3DDevice/GameClient/W3DRemasterFireArtMath.h"
#include "W3DDevice/GameClient/W3DRemasterNewFireMath.h"
#include "W3DDevice/GameClient/W3DRemasterNapalmLook.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	TextureClass* s_tex[ZHRFire::KIND_COUNT] = { nullptr };
	TextureClass* s_glowTex = nullptr;	///< a soft round light (the lit ground at a fire wall's feet; coloured per point)
	bool s_texTried = false;
	std::unordered_map<const ParticleSystemTemplate*, unsigned char> s_kinds;	///< template -> kind (templates live as long as the game)
	std::unordered_map<const ParticleSystemTemplate*, unsigned char> s_roles;	///< template -> part of the flamethrower
	unsigned int s_systems[ZHRFire::KIND_COUNT] = { 0 }, s_classicSystems = 0;
	unsigned long long s_drawn[ZHRFire::KIND_COUNT] = { 0 };
	unsigned int s_reports = 0;
	unsigned long long s_nextReport = 1;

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
			OptionPreferences::const_iterator it = pref.find("RemasterNewFire");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
		}
		char word[32];
		if (commandLineValue("-remasterNewFire", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: unknown -remasterNewFire '%s' (known: on, off); the Options.ini value is used", word);
		}
		if (mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: on (fire and fireball particles get our own flipbook pictures: white-hot cores cooling to orange, red and soot; the game's particles, sizes and timing are unchanged)");
		return mode;
	}

	TextureClass* finishTexture(SurfaceClass* surf)
	{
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

	/// The flamethrower's two pictures: the shapes once (on a few threads, plain sums only), then coloured as burning fuel
	/// (1024 x 1024) and as black napalm (half of that).
	void makeJetTextures()
	{
		const int N = ZHRJet::JET_ATLAS, C = ZHRJet::JET_CELL;
		std::vector<float> shape((size_t)N * N * 2);
		const auto rows = [&shape, N, C](int first, int step)
		{
			for (int y = first; y < N; y += step)
				for (int x = 0; x < N; ++x)
				{
					const int cx = x / C, cy = y / C;
					float* o = &shape[((size_t)y * N + x) * 2];
					ZHRJet::field((cy << ZHRJet::CELLS_LOG2) + cx, ((float)(x - cx * C) + 0.5f) / (float)C * 2.0f - 1.0f,
						((float)(y - cy * C) + 0.5f) / (float)C * 2.0f - 1.0f, o, o + 1);
				}
		};
		const unsigned cores = std::thread::hardware_concurrency();
		const int threads = cores >= 8 ? 6 : (cores >= 4 ? 3 : 1);
		std::vector<std::thread> pool;
		for (int i = 1; i < threads; ++i)
		{
			try { pool.emplace_back(rows, i, threads); }
			catch (...) { rows(i, threads); }
		}
		rows(0, threads);
		for (std::thread& t : pool)
			t.join();
		for (int blue = 0; blue < 2; ++blue)
		{
			const int each = blue ? 2 : 1, M = N / each;
			SurfaceClass* surf = NEW_REF(SurfaceClass, (M, M, WW3D_FORMAT_A8R8G8B8));
			int pitch = 0;
			unsigned char* bits = surf ? (unsigned char*)surf->Lock(&pitch) : nullptr;
			if (bits == nullptr)
			{
				REF_PTR_RELEASE(surf);
				continue;
			}
			for (int y = 0; y < M; ++y)
			{
				UnsignedInt* row = (UnsignedInt*)(bits + y * pitch);
				for (int x = 0; x < M; ++x)
				{
					float sum[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
					for (int k = 0; k < each * each; ++k)
					{
						const int sx = x * each + k % each, sy = y * each + k / each;
						const float* s = &shape[((size_t)sy * N + sx) * 2];
						float c[4];
						ZHRJet::colourOf(((sy / C) << ZHRJet::CELLS_LOG2) + sx / C, s[0], s[1], blue != 0, c);
						for (int j = 0; j < 4; ++j)
							sum[j] += c[j];
					}
					const float k = 255.0f / (float)(each * each);
					row[x] = ((UnsignedInt)(sum[3] * k + 0.5f) << 24) | ((UnsignedInt)(sum[0] * k + 0.5f) << 16)
						| ((UnsignedInt)(sum[1] * k + 0.5f) << 8) | (UnsignedInt)(sum[2] * k + 0.5f);
				}
			}
			surf->Unlock();
			s_tex[blue ? ZHRFire::KIND_JETBLUE : ZHRFire::KIND_JET] = finishTexture(surf);
		}
		// fire art (black napalm, the Aurora's bomb): the same shapes in other colours, and its own sprays of earth
		SurfaceClass* surf = NEW_REF(SurfaceClass, (N, N, WW3D_FORMAT_A8R8G8B8));
		int pitch = 0;
		unsigned char* bits = surf ? (unsigned char*)surf->Lock(&pitch) : nullptr;
		if (bits == nullptr)
		{
			REF_PTR_RELEASE(surf);
			return;
		}
		for (int y = 0; y < N; ++y)
		{
			UnsignedInt* row = (UnsignedInt*)(bits + y * pitch);
			for (int x = 0; x < N; ++x)
			{
				const int cell = ((y / C) << ZHRJet::CELLS_LOG2) + x / C, from = ZHRArt::shapeOf(cell), ix = x % C, iy = y % C;
				float c[4];
				if (from < 0 && cell >= ZHRArt::ART_BURST)
					ZHRArt::burst(cell, ((float)ix + 0.5f) / (float)C * 2.0f - 1.0f, ((float)iy + 0.5f) / (float)C * 2.0f - 1.0f, c);
				else if (from < 0)
					ZHRArt::plume(cell, ((float)ix + 0.5f) / (float)C * 2.0f - 1.0f, ((float)iy + 0.5f) / (float)C * 2.0f - 1.0f, c);
				else
				{
					const auto at = [&shape, from, N, C](int px, int py) { return &shape[((size_t)((from >> ZHRJet::CELLS_LOG2) * C + py) * N + (from & 7) * C + px) * 2]; };
					const float* s = at(ix, iy);
					ZHRArt::colourOf(cell, s[0], s[1], at(ix > 6 ? ix - 6 : 0, iy > 9 ? iy - 9 : 0)[1], c);
				}
				row[x] = 0;
				static const int shift[4] = { 16, 8, 0, 24 };
				for (int j = 0; j < 4; ++j)
					row[x] |= (UnsignedInt)(ZHRFire::clamp01(c[j]) * 255.0f + 0.5f) << shift[j];
			}
		}
		surf->Unlock();
		s_tex[ZHRFire::KIND_ART] = finishTexture(surf);
	}

	void makeGlowTexture()
	{
		const int N = 64;
		SurfaceClass* surf = NEW_REF(SurfaceClass, (N, N, WW3D_FORMAT_A8R8G8B8));
		int pitch = 0;
		unsigned char* bits = surf ? (unsigned char*)surf->Lock(&pitch) : nullptr;
		if (bits == nullptr)
		{
			REF_PTR_RELEASE(surf);
			return;
		}
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
			{
				float light, cover;
				ZHRJet::field(ZHRJet::CELL_GLOW, ((float)x + 0.5f) / (float)N * 2.0f - 1.0f, ((float)y + 0.5f) / (float)N * 2.0f - 1.0f, &light, &cover);
				((UnsignedInt*)(bits + y * pitch))[x] = 0xFF000000u | (UnsignedInt)(light * 255.0f + 0.5f) * 0x010101u;
			}
		surf->Unlock();
		s_glowTex = finishTexture(surf);
	}

	TextureClass* makeTexture(int kind)
	{
		const int N = ZHRFire::ATLAS;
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
				float c[4];
				ZHRFire::texelAtlas(kind, x, y, c);
				row[x] = ((UnsignedInt)(c[3] * 255.0f + 0.5f) << 24) | ((UnsignedInt)(c[0] * 255.0f + 0.5f) << 16)
					| ((UnsignedInt)(c[1] * 255.0f + 0.5f) << 8) | (UnsignedInt)(c[2] * 255.0f + 0.5f);
			}
		}
		surf->Unlock();
		return finishTexture(surf);
	}

	void makeTextures()
	{
		if (s_texTried)
			return;
		s_texTried = true;
		const DWORD t0 = GetTickCount();
		s_tex[ZHRFire::KIND_BALL] = makeTexture(ZHRFire::KIND_BALL);
		s_tex[ZHRFire::KIND_FLAME] = makeTexture(ZHRFire::KIND_FLAME);
		const bool ok = s_tex[ZHRFire::KIND_BALL] != nullptr && s_tex[ZHRFire::KIND_FLAME] != nullptr;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: pictures ZHR_FireBall / ZHR_Flame made in code (%d x %d, %d moments each, %lu ms): %s",
			ZHRFire::ATLAS, ZHRFire::ATLAS, ZHRFire::FRAMES, (unsigned long)(GetTickCount() - t0), ok ? "ok" : "FAILED");
		const DWORD t1 = GetTickCount();
		makeJetTextures();
		makeGlowTexture();
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: flamethrower pictures ZHR_FlameJet / ZHR_FlameJetBlue made in code (%d x %d, %lu ms): %s",
			ZHRJet::JET_ATLAS, ZHRJet::JET_ATLAS, (unsigned long)(GetTickCount() - t1),
			s_tex[ZHRFire::KIND_JET] != nullptr && s_tex[ZHRFire::KIND_JETBLUE] != nullptr ? "ok" : "FAILED");
	}
}

/// Fire art: a mod's own particle systems and effect lists are shown as its author made them
static bool modEffects() { return W3DRemasterFuelAir_ModEffects(); }

static int scudRole(ParticleSystem* sys);	// (below)

Bool RemasterNewFire_On()
{
	if (s_mode < 0)
	{
		if (TheGlobalData == nullptr)
			return FALSE;
		s_mode = resolveMode();
	}
	return s_mode == 1;
}

Int RemasterNewFire_KindOf(ParticleSystem* sys)
{
	if (sys == nullptr)
		return 0;
	const ParticleSystemTemplate* tmpl = sys->getTemplate();
	if (tmpl == nullptr)
		return 0;
	if (scudRole(sys))	// a SCUD Storm warhead's green balls and dark puffs (one by one: other effects use them too)
		return ZHRFire::KIND_ART;
	const auto it = s_kinds.find(tmpl);
	if (it != s_kinds.end())
		return it->second;
	int shader = ZHRFire::SHADER_OTHER;
	if (sys->getShaderType() == ParticleSystemInfo::ADDITIVE)
		shader = ZHRFire::SHADER_ADDITIVE;
	else if (sys->getShaderType() == ParticleSystemInfo::ALPHA)
		shader = ZHRFire::SHADER_ALPHA;
	// the tint: the brightest of the system's first three colour keys
	float r = 0.0f, g = 0.0f, b = 0.0f, best = -1.0f;
	for (int i = 0; i < 3 && i < MAX_KEYFRAMES; ++i)
	{
		const RGBColor& c = sys->m_colorKey[i].color;
		const float top = c.red > c.green ? (c.red > c.blue ? c.red : c.blue) : (c.green > c.blue ? c.green : c.blue);
		if (top > best)
		{
			best = top;
			r = c.red;
			g = c.green;
			b = c.blue;
		}
	}
	int kind = ZHRFire::classify(tmpl->getName().str(), sys->getParticleTypeName().str(), shader, sys->isUsingParticles(), r, g, b);
	// the flamethrower's own systems have their own picture (also in black napalm's blue, which is no "warm" tint)
	bool blue = false;
	const int role = shader == ZHRFire::SHADER_ADDITIVE && sys->isUsingParticles() ? ZHRJet::roleOf(tmpl->getName().str(), &blue) : 0;
	if (role)
	{
		makeTextures();
		const int jet = blue ? ZHRFire::KIND_JETBLUE : ZHRFire::KIND_JET;
		if (s_tex[jet] != nullptr)
		{
			kind = jet;
			s_roles[tmpl] = (unsigned char)role;
		}
	}
	// black napalm's explosions, fires and fire storms
	const int black = !modEffects() && sys->getShaderType() == ParticleSystemInfo::ADDITIVE && sys->isUsingParticles() ? ZHRArt::roleOf(tmpl->getName().str()) : 0;
	if (black)
	{
		makeTextures();
		if (s_tex[ZHRFire::KIND_ART] != nullptr)
		{
			kind = ZHRFire::KIND_ART;
			s_roles[tmpl] = (unsigned char)black;
		}
	}
	s_kinds[tmpl] = (unsigned char)kind;
	if (kind)
	{
		if (++s_systems[kind] <= 6)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: system '%s' (picture %s, tint %.2f %.2f %.2f) is drawn as a %s",
				tmpl->getName().str(), sys->getParticleTypeName().str(), r, g, b, kind == ZHRFire::KIND_BALL ? "fireball" : (kind == ZHRFire::KIND_FLAME ? "flame" : (kind == ZHRFire::KIND_ART ? "black napalm" : "part of the flamethrower")));
	}
	else
		++s_classicSystems;
	return kind;
}

static void forgetShots();

void RemasterNewFire_Prepare()
{
	if (TheGlobalData != nullptr && TheGlobalData->m_headless)
		return;	// no drawing device without a window (autotests, headless replays): nothing to make, nothing to draw
	if (RemasterNewFire_On())
		makeTextures();
	// a new map or a loaded game: the remembered shots belong to the old one (their numbers may be other objects now)
	forgetShots();
}

TextureClass* RemasterNewFire_Texture(Int kind)
{
	if (kind <= 0 || kind >= ZHRFire::KIND_COUNT)
		return nullptr;
	makeTextures();
	return s_tex[kind];
}

Int RemasterNewFire_KindOfTexture(const TextureClass* texture)
{
	if (texture == nullptr || !s_texTried)
		return 0;
	for (int kind = 1; kind < ZHRFire::KIND_COUNT; ++kind)
		if (texture == s_tex[kind])
			return kind;
	return 0;
}

void RemasterNewFire_Particle(Int kind, const RGBColor* color, UnsignedInt lifetime, UnsignedInt lifetimeLeft, UnsignedInt personality,
	Real* rgba, UnsignedByte* frame, UnsignedByte* turn)
{
	if (kind == ZHRFire::KIND_FLAME)
		*turn = ZHRFire::flameLean(*turn);
	float age = 0.0f;
	if (lifetime > 0)
	{
		if (lifetimeLeft > lifetime)
			lifetimeLeft = lifetime;
		age = 1.0f - (float)lifetimeLeft / (float)lifetime;
	}
	ZHRFire::particleColour(kind, color->red, color->green, color->blue, age, rgba);
	*frame = (UnsignedByte)ZHRFire::frameOf(age, personality);
}

void RemasterNewFire_NoteDrawn(Int kind, UnsignedInt particles)
{
	if (kind <= 0 || kind >= ZHRFire::KIND_COUNT)
		return;
	s_drawn[kind] += particles;
	const unsigned long long total = s_drawn[ZHRFire::KIND_BALL] + s_drawn[ZHRFire::KIND_FLAME];
	if (total >= s_nextReport && s_reports < 12)
	{
		++s_reports;
		s_nextReport = total * 8 + 2000;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: %llu fireball and %llu flame particles drawn our way so far (%u fireball and %u flame systems; %u other systems stay classic)",
			s_drawn[ZHRFire::KIND_BALL], s_drawn[ZHRFire::KIND_FLAME], s_systems[ZHRFire::KIND_BALL], s_systems[ZHRFire::KIND_FLAME], s_classicSystems);
	}
}

// ------------------------------------------------------------------------------------------------------- the flamethrower
// The game's stream is a row of invisible shots; each has particle systems hanging on it. The drawing remembers, per shooter,
// the shots it sees (places only, read from the objects) and lays the jet between them. A shot that is gone has hit: its last
// piece of the jet flies on to the hit and its smoke rises. Kept outside the game, never saved, no game random numbers.
static_assert((int)REMASTER_FLAME_KIND_FIRST == (int)ZHRFire::KIND_JET && (int)REMASTER_FLAME_KIND_END == (int)ZHRFire::KIND_COUNT, "flamethrower picture kinds");
namespace
{
	struct SeenShot
	{
		UnsignedInt id = 0, born = 0, seen = 0;	///< first / last logic frame it was there
		float from[3], prev[3], cur[3], dir[3];
		float step = 0.0f;		///< 0 = its direction is not known yet
		float shift[3] = { 0.0f, 0.0f, 0.0f };		///< from where it was let go to the mouth of the drawn barrel
		float barrel[3] = { 0.0f, 0.0f, 0.0f };	///< the way the drawn barrel points (0 0 0 = not known)
		bool hit = false, hidden = false;
	};
	struct Stream
	{
		UnsignedInt owner = 0;
		int kind = 0;
		float reach = 60.0f;			///< how far its shots fly before they hit
		std::vector<SeenShot> shots;	///< oldest first
	};
	std::vector<Stream> s_streams;
	std::vector<ZHRJet::Puff> s_puffs[2];	///< this frame's jets: burning fuel, black napalm
	std::vector<ZHRJet::Puff> s_wallPuffs[2];	///< this frame's smoke and sparks of the fire walls (drawn with the jets)
	std::vector<ZHRJet::Puff> s_laidPuffs[2];	///< this frame's fire that is laid on the ground around soldiers
	std::vector<ZHRJet::Glow> s_wallGlows;	///< this frame's lit ground at the feet of the fire walls
	UnsignedInt s_jetFrame = 0;
	ZHRJet::View s_view;
	std::vector<ObjectID> s_soldierIds;	///< soldiers near the jets' ends (looked for every few logic frames)
	std::vector<float> s_soldiers;			///< where they are drawn this frame, x y z each
	UnsignedInt s_soldierFrame = 0;

	/// The mouth of the shooter's barrel as it is drawn, against the place the game lets its shots go (it reckons with a tank
	/// that stands level; the drawn tank tilts with the ground). Only for shooters with the Dragon Tank's barrel; reads only.
	void drawnMuzzle(const Object* owner, SeenShot& s)
	{
		const Drawable* draw = owner ? owner->getDrawable() : nullptr;
		Matrix3D mouth(true), launch(true);
		if (draw == nullptr || owner->getContainedBy() != nullptr
			|| !(draw->getCurrentWorldspaceClientBonePositions("WeaponA01", mouth) || draw->getCurrentWorldspaceClientBonePositions("WeaponA", mouth)))
			return;
		Coord3D from;
		Weapon::calcProjectileLaunchPosition(owner, PRIMARY_WEAPON, 0, launch, from);
		const Vector3 at = mouth.Get_Translation(), way = mouth.Get_X_Vector();
		const float d[3] = { at.X - from.x, at.Y - from.y, at.Z - from.z };
		if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 34.0f * 34.0f)
			return;	// a drawn tank that was not kept up to date (off screen), or no tank at all
		ZHRJet::set3(s.shift, d[0], d[1], d[2]);
		ZHRJet::set3(s.barrel, way.X, way.Y, way.Z);
	}

	/// The part of a shot the jet's shape needs besides its place now
	void muzzleOf(const SeenShot& s, float reach, ZHRJet::Shot& d)
	{
		const bool known = s.barrel[0] != 0.0f || s.barrel[1] != 0.0f || s.barrel[2] != 0.0f;
		for (int c = 0; c < 3; ++c)
		{
			d.from[c] = s.from[c];
			d.dir[c] = s.dir[c];
			d.shift[c] = s.shift[c];
			d.lead[c] = known ? s.barrel[c] - s.dir[c] : 0.0f;
		}
		d.bend = reach * 0.85f < 10.0f ? 10.0f : (reach * 0.85f > 50.0f ? 50.0f : reach * 0.85f);
	}

	void shotAt(SeenShot& s, const Object* obj, UnsignedInt now)
	{
		if (s.seen == now)
			return;
		const Coord3D* p = obj->getPosition();
		const float frames = now > s.seen ? (float)(now - s.seen) : 1.0f;
		for (int c = 0; c < 3; ++c)
			s.prev[c] = s.cur[c];
		ZHRJet::set3(s.cur, p->x, p->y, p->z);
		float d[3] = { s.cur[0] - s.prev[0], s.cur[1] - s.prev[1], s.cur[2] - s.prev[2] };
		const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		if (len > 0.05f)
		{
			for (int c = 0; c < 3; ++c)
				s.dir[c] = d[c] / len;
			s.step = len / frames;
		}
		s.seen = now;
	}
}

// ---- fire art (W3DRemasterFireArtMath.h): black napalm, the Aurora's bomb, the shared light of stacked flares and puddles
namespace
{
	/// Parts of the blasts that are drawn our way: found by the place and frame of the effect list, then by descent
	enum Part { PART_NONE = 0, PART_HIDDEN, PART_SCUD_ARMS, PART_SCUD_FIRE, PART_SCUD_FLARE, PART_SCUD_VAPOUR, PART_SCUD_SMOKE };
	struct Blast { float at[3]; UnsignedInt step; int art; };	///< (step: the particles' own clock, which their start frames are in)
	std::vector<Blast> s_blasts;							///< effect lists shown a moment ago
	std::unordered_map<int, unsigned char> s_owned, s_ownedNext;	///< particle system number -> what it is (kept only while the system lives)

	/// The part a system started by the effect list itself is
	int rootPart(int art, const char* name)
	{
		if (art == REMASTER_BLAST_AURORA)
			return ZHRJet::same(name, "CarpetBombExplosion") || ZHRJet::same(name, "CarpetBombWave") || ZHRJet::same(name, "CarpetBombExplosionPuff") ? PART_HIDDEN : PART_NONE;
		if (ZHRJet::same(name, "ScudMissleExplosionArms"))
			return PART_SCUD_ARMS;
		return ZHRJet::same(name, "ScudMissleLenzFlare") || ZHRJet::same(name, "ScudMissleExplosionTrailArms") ? PART_SCUD_FLARE : PART_NONE;
	}
	/// ... and what hangs on its particles
	int childPart(int part)
	{
		return part == PART_HIDDEN ? PART_HIDDEN : (part == PART_SCUD_ARMS ? PART_SCUD_FIRE : (part == PART_SCUD_FLARE ? PART_SCUD_VAPOUR
			: (part == PART_SCUD_FIRE || part == PART_SCUD_VAPOUR ? PART_SCUD_SMOKE : PART_NONE)));
	}
	int partOf(ParticleSystem* sys)
	{
		if (s_owned.empty())
			return PART_NONE;
		const auto it = s_owned.find((int)sys->getSystemID());
		return it != s_owned.end() ? it->second : PART_NONE;
	}

	/// Once a frame, before anything is drawn. Only while such a blast is running; reads only.
	void findParts(const std::list<ParticleSystem*>& systems)
	{
		const UnsignedInt now = TheParticleSystemManager->getParticleStepFrame();
		for (size_t i = 0; i < s_blasts.size(); )
			if (now < s_blasts[i].step || now > s_blasts[i].step + 10)
			{
				s_blasts[i] = s_blasts.back();
				s_blasts.pop_back();
			}
			else
				++i;
		if (s_blasts.empty() && s_owned.empty())
			return;
		s_ownedNext.clear();
		for (ParticleSystem* sys : systems)
		{
			if (sys == nullptr || sys->getTemplate() == nullptr)
				continue;
			const UnsignedInt born = sys->getStartFrame();
			int part = partOf(sys);
			if (part == PART_NONE)
			{
				const auto it = s_ownedNext.find((int)sys->getSystemID());	// (its parent came first in the list)
				if (it != s_ownedNext.end())
					part = it->second;
			}
			if (part == PART_NONE)
			{
				const char* name = sys->getTemplate()->getName().str();
				const char first = (char)(name[0] | 0x20);
				if (first == 'c' || first == 's')
					for (const Blast& b : s_blasts)
					{
						const int root = born + 1 >= b.step && born <= b.step + 1 ? rootPart(b.art, name) : PART_NONE;
						if (root == PART_NONE)
							continue;
						Coord3D at;
						sys->getPosition(&at);
						const float dx = at.x - b.at[0], dy = at.y - b.at[1];
						if (dx * dx + dy * dy < 1.0f)
							part = root;
					}
			}
			if (part == PART_NONE)
				continue;
			s_ownedNext[(int)sys->getSystemID()] = (unsigned char)part;
			const int child = childPart(part);
			if (child != PART_NONE)
				for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
					if (ParticleSystem* s = p->m_systemUnderControl)
						s_ownedNext[(int)s->getSystemID()] = (unsigned char)child;
		}
		s_owned.swap(s_ownedNext);
	}

	float s_sun[3] = { 1.0f, 1.0f, 1.0f };		///< the ground's own light
	struct Strike { float at[3]; UnsignedInt frame; unsigned seed; };
	struct ArtGlow { int x, y; float light, at[3]; };
	std::vector<Strike> s_strikes;				///< running Aurora bombs
	std::vector<ZHRJet::Puff> s_artPuffs;		///< this frame's puffs
	bool s_blackOwned = false;	///< ... and it is drawn as a cloud (an enhanced look)
	float s_blackMiddle[3] = { 0.0f, 0.0f, 0.0f };	///< of the black napalm system being drawn
	std::vector<ArtGlow> s_artGlows;			///< this frame's ground lit by black napalm
	std::unordered_map<const ParticleSystemTemplate*, unsigned char> s_shares;	///< template -> light limit
	/// The summed light of the particles that share it, in squares: only the part of the view where there are any
	struct ShareGrid
	{
		struct Light { float x, y, light, full; };
		std::vector<Light> lights;	///< this frame's, in or near the view
		std::vector<float> sums;
		int x0, y0, w, h;			///< w = 0: nothing summed
	};
	ShareGrid s_shareGrid[ZHRArt::SHARE_COUNT];
	struct Burning { float x, y; bool shown; };	///< (shown: it has particles)
	std::vector<Burning> s_burning;				///< the black napalm fires of the last drawn frame
	UnsignedInt s_newestSystem = 0;				///< the highest particle system number of the last drawn frame

	void buildStrikes()
	{
		const float phase = (TheFramePacer != nullptr && TheFramePacer->isSmoothMotion()) ? (float)TheFramePacer->getLogicFramePhase() : 1.0f;
		if (TheGlobalData != nullptr)
		{
			const RGBColor& a = TheGlobalData->m_terrainAmbient[0];
			const RGBColor& d = TheGlobalData->m_terrainDiffuse[0];
			s_sun[0] = ZHRFire::clamp01(a.red + d.red * 0.6f);
			s_sun[1] = ZHRFire::clamp01(a.green + d.green * 0.6f);
			s_sun[2] = ZHRFire::clamp01(a.blue + d.blue * 0.6f);
		}
		for (size_t i = 0; i < s_strikes.size(); )
		{
			const Strike& s = s_strikes[i];
			const float t = ((float)(s_jetFrame - s.frame) - 1.0f + phase) / (float)LOGICFRAMES_PER_SECOND;
			if (s_jetFrame < s.frame || t >= ZHRArt::STRIKE_LIFE)
			{
				s_strikes[i] = s_strikes.back();
				s_strikes.pop_back();
				continue;
			}
			ZHRJet::Puff puffs[ZHRArt::STRIKE_PUFFS];
			const int made = ZHRArt::strikePuffs(s.at, t < 0.0f ? 0.0f : t, s.seed, s_sun, puffs);
			s_artPuffs.insert(s_artPuffs.end(), puffs, puffs + made);
			++i;
		}
	}
}

void RemasterNewFire_Blast(RemasterBlastArt art, const Coord3D* pos)
{
	if (TheGameLogic == nullptr || TheParticleSystemManager == nullptr || s_tex[ZHRFire::KIND_ART] == nullptr || s_blasts.size() >= 64 || (art == REMASTER_BLAST_AURORA && s_strikes.size() >= 24))
		return;
	if (modEffects())
		return;	// a mod's own explosions are shown as its author made them
	Blast b;
	b.step = TheParticleSystemManager->getParticleStepFrame();
	b.art = art;
	ZHRJet::set3(b.at, pos->x, pos->y, pos->z);
	s_blasts.push_back(b);
	if (art != REMASTER_BLAST_AURORA)
		return;
	Strike s;
	s.frame = TheGameLogic->getFrame();
	const float ground = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(pos->x, pos->y) : pos->z;
	ZHRJet::set3(s.at, pos->x, pos->y, pos->z > ground ? pos->z : ground);
	s.seed = (unsigned)(int)(pos->x * 7.0f) * 31u + (unsigned)(int)(pos->y * 7.0f) + s.frame % 7u;
	s_strikes.push_back(s);
}

Bool RemasterNewFire_StrikeOwns(ParticleSystem* sys)
{
	return partOf(sys) == PART_HIDDEN;
}

static int scudRole(ParticleSystem* sys)
{
	const Int neutron = RemasterNukeCloud_NeutronPart(sys);	// a neutron shell's heart, fireball and smoke
	if (neutron == REMASTER_NEUTRON_HEART || neutron == REMASTER_NEUTRON_FIRE || neutron == REMASTER_NEUTRON_SMOKE)
		return s_tex[ZHRFire::KIND_ART] == nullptr ? 0 : (neutron == REMASTER_NEUTRON_HEART ? ZHRArt::NEUTRON_HEART : (neutron == REMASTER_NEUTRON_FIRE ? ZHRArt::NEUTRON_FIRE : ZHRArt::NEUTRON_SMOKE));
	const int part = partOf(sys);
	return part == PART_SCUD_FIRE ? ZHRArt::SCUD_FIRE : (part == PART_SCUD_VAPOUR ? ZHRArt::SCUD_VAPOUR : (part == PART_SCUD_SMOKE ? ZHRArt::SCUD_SMOKE : 0));
}

RGBColor RemasterNewFire_PulseColour(const Coord3D* pos, const RGBColor* color)
{
	RGBColor c = *color;
	if (!RemasterNewFire_On() || pos == nullptr || TheParticleSystemManager == nullptr || modEffects())
		return c;
	// is there black napalm here? The fires of the last drawn frame are known; the hit this pulse belongs to is newer than that: new
	// systems are always added at the end of the list, so only those are looked at
	const auto isHere = [pos](float x, float y) { return (x - pos->x) * (x - pos->x) + (y - pos->y) * (y - pos->y) < 45.0f * 45.0f; };
	bool burns = false;
	for (const Burning& b : s_burning)
		if (isHere(b.x, b.y))
		{
			burns = true;
			break;
		}
	const std::list<ParticleSystem*>& systems = TheParticleSystemManager->getAllParticleSystems();
	for (auto it = systems.rbegin(); !burns && it != systems.rend(); ++it)
	{
		ParticleSystem* sys = *it;
		if (sys == nullptr)
			continue;
		if ((UnsignedInt)sys->getSystemID() <= s_newestSystem)
			break;
		if (RemasterNewFire_ShareOf(sys) != ZHRArt::SHARE_NAPALM)
			continue;
		Coord3D at;
		sys->getPosition(&at);
		burns = isHere(at.x, at.y);
	}
	if (!burns)
		return c;
	// its own orange (255 128 51), but the hits of one moment share one light: a unit in the middle never glows white
	struct Pulse { float x, y; UnsignedInt frame; };
	static Pulse s_pulses[16];
	static int s_pulseNext = 0;
	const UnsignedInt now = TheGameLogic != nullptr ? TheGameLogic->getFrame() : 0;
	int shared = 1;
	for (const Pulse& p : s_pulses)
	{
		const float dx = p.x - pos->x, dy = p.y - pos->y;
		shared += p.frame != 0 && p.frame <= now && now - p.frame < 90 && dx * dx + dy * dy < 45.0f * 45.0f ? 1 : 0;
	}
	s_pulses[s_pulseNext] = { pos->x, pos->y, now };
	s_pulseNext = (s_pulseNext + 1) % 16;
	const float k = 0.62f / (float)shared;
	c.red *= k;
	c.green *= k;
	c.blue *= k;
	return c;
}

Int RemasterNewFire_ShareOf(ParticleSystem* sys)
{
	const ParticleSystemTemplate* tmpl = sys->getTemplate();
	if (tmpl == nullptr)
		return 0;
	const int part = partOf(sys);
	if (part == PART_SCUD_FIRE)
		return ZHRArt::SHARE_FIRE;	// (drawn as our own puffs; its sum tells the vapour where it burns)
	if (part == PART_SCUD_FLARE)
		return ZHRArt::SHARE_FLARE;
	const auto it = s_shares.find(tmpl);
	if (it != s_shares.end())
		return it->second;
	int share = !modEffects() && sys->isUsingParticles() ? ZHRArt::shareOf(tmpl->getName().str(), sys->getParticleTypeName().str(), sys->getShaderType() == ParticleSystemInfo::ADDITIVE) : 0;
	if (W3DRemasterNapalmLook_Look() != 0 && strcmp(tmpl->getName().str(), "FireStormMainEmbersUpgraded") == 0)
		share = ZHRArt::SHARE_STORM_EMBER;
	s_shares[tmpl] = (unsigned char)share;
	return share;
}

void RemasterNewFire_ShareBegin(const std::list<ParticleSystem*>& systems, Real centreX, Real centreY, Real extentX, Real extentY)
{
	for (int i = 1; i < ZHRArt::SHARE_COUNT; ++i)
	{
		s_shareGrid[i].lights.clear();
		s_shareGrid[i].w = s_shareGrid[i].h = 0;
	}
	s_newestSystem = 0;
	findParts(systems);
	W3DRemasterNapalmLook_Frame(systems, s_artPuffs);
	s_burning.clear();
	for (ParticleSystem* sys : systems)
	{
		if (sys == nullptr)
			continue;
		if ((UnsignedInt)sys->getSystemID() > s_newestSystem)
			s_newestSystem = (UnsignedInt)sys->getSystemID();
		const Int share = RemasterNewFire_ShareOf(sys);
		if (share == ZHRArt::SHARE_NAPALM)
		{
			Coord3D at;
			sys->getPosition(&at);
			s_burning.push_back({ at.x, at.y, sys->getFirstParticle() != nullptr });
		}
		if (share == 0 || share >= ZHRArt::SHARE_COUNT)
			continue;
		for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
		{
			const RGBColor* c = p->getColor();
			const float light = c->red > c->green ? c->red : (c->green > c->blue ? c->green : c->blue);
			const Coord3D* at = p->getPosition();
			const float full = p->getSize() < 240.0f ? p->getSize() : 240.0f;
			if (light <= 0.002f)
				continue;
			// out of the view by more than its own reach and that of the widest particle it could share with: adds to nothing drawn
			const float room = full + 300.0f;
			if (!(fabsf(at->x - centreX) <= extentX + room && fabsf(at->y - centreY) <= extentY + room))
				continue;
			s_shareGrid[share].lights.push_back({ at->x, at->y, light, full });
		}
	}
	const float square = ZHRArt::SHARE_SQUARE;
	for (int share = 1; share < ZHRArt::SHARE_COUNT; ++share)
	{
		ShareGrid& g = s_shareGrid[share];
		float all = 0.0f;
		for (const ShareGrid::Light& l : g.lights)
			all += l.light;
		if (g.lights.empty() || (share != ZHRArt::SHARE_FIRE && all <= ZHRArt::shareMost(share)))
			continue;	// even all of it in one place stays under the limit: nothing to share (the SCUD's vapour asks for the fire's own sum)
		const auto low = [square](float v, float full) { return (int)floorf((v - 0.5f * full) / square - 0.35f); };
		const auto high = [square](float v, float full) { return (int)floorf((v + 0.5f * full) / square + 0.35f) + 1; };
		int x1 = 0, y1 = 0;
		for (size_t i = 0; i < g.lights.size(); ++i)
		{
			const ShareGrid::Light& l = g.lights[i];
			const int lx = low(l.x, l.full), ly = low(l.y, l.full), hx = high(l.x, l.full), hy = high(l.y, l.full);
			g.x0 = i == 0 || lx < g.x0 ? lx : g.x0;
			g.y0 = i == 0 || ly < g.y0 ? ly : g.y0;
			x1 = i == 0 || hx > x1 ? hx : x1;
			y1 = i == 0 || hy > y1 ? hy : y1;
		}
		if (x1 - g.x0 >= 2048 || y1 - g.y0 >= 2048)
			continue;	// (no map is that wide)
		g.w = x1 - g.x0 + 1;
		g.h = y1 - g.y0 + 1;
		g.sums.assign((size_t)g.w * g.h, 0.0f);
		for (const ShareGrid::Light& l : g.lights)
			for (int y = low(l.y, l.full), hy = high(l.y, l.full), hx = high(l.x, l.full); y <= hy; ++y)
				for (int x = low(l.x, l.full); x <= hx; ++x)
				{
					const float dx = (float)x * square - l.x, dy = (float)y * square - l.y;
					g.sums[(size_t)(y - g.y0) * g.w + (x - g.x0)] += ZHRArt::shareAt(l.light, l.full, sqrtf(dx * dx + dy * dy));
				}
	}
}

/// The summed light of the particles that share it, here
static float sharedLight(int share, float px, float py)
{
	const ShareGrid& g = s_shareGrid[share];
	if (g.w <= 0)
		return 0.0f;
	const float fx = px / ZHRArt::SHARE_SQUARE, fy = py / ZHRArt::SHARE_SQUARE;
	const int x = (int)floorf(fx), y = (int)floorf(fy);
	float sum = 0.0f;
	for (int i = 0; i < 4; ++i)
	{
		const int cx = x + (i & 1) - g.x0, cy = y + (i >> 1) - g.y0;
		if (cx >= 0 && cy >= 0 && cx < g.w && cy < g.h)
			sum += g.sums[(size_t)cy * g.w + cx] * ((i & 1) ? fx - (float)x : 1.0f - fx + (float)x) * ((i >> 1) ? fy - (float)y : 1.0f - fy + (float)y);
	}
	return sum;
}

void RemasterNewFire_Share(Int share, Particle* p, Real* rgba, Real* size)
{
	const float age = p->m_lifetime > 0 ? ZHRFire::clamp01(1.0f - (float)p->getLifetimeLeft() / (float)p->m_lifetime) : 0.0f;
	if (share == ZHRArt::SHARE_SPARK)
	{
		// gold, a few bright ones among many faint ones, and lost in the glow of the fire as they were in the game's
		const float h = ZHRJet::rnd(p->getPersonality(), 61), k = (0.22f + 1.15f * h * h) / (1.0f + 1.6f * sharedLight(ZHRArt::SHARE_VIOLET, p->getPosition()->x, p->getPosition()->y));
		rgba[0] *= k;
		rgba[1] *= 0.60f * k;
		rgba[2] *= 0.24f * k;
		*size *= 0.75f + 0.75f * ZHRJet::rnd(p->getPersonality(), 62);
		return;
	}
	if (share == ZHRArt::SHARE_RING)	// it gives way as the flames take over
	{
		const float k = 1.0f - 0.85f * ZHRJet::smooth(0.05f, 0.45f, age);
		rgba[0] *= 0.80f * k;
		rgba[1] *= 0.80f * k;
		rgba[2] *= k;
		return;
	}
	if (share == ZHRArt::SHARE_FLASH)
	{
		// the flat white flashes of a struck tank lie across its hull: inside black napalm they are dim and violet
		for (const Burning& b : s_burning)
		{
			const float dx = b.x - p->getPosition()->x, dy = b.y - p->getPosition()->y;
			if (!b.shown || dx * dx + dy * dy >= 45.0f * 45.0f)
				continue;
			rgba[0] *= 0.20f;
			rgba[1] *= 0.14f;
			rgba[2] *= 0.34f;
			break;
		}
		return;
	}
	if (share == ZHRArt::SHARE_STORM_EMBER)	// (faint blue hoops: that fire has its own sparks)
	{
		if (W3DRemasterNapalmLook_Near(p->getPosition()->x, p->getPosition()->y, 140.0f))
			rgba[0] = rgba[1] = rgba[2] = 0.0f;
		return;
	}
	if (share >= ZHRArt::SHARE_COUNT)
		return;
	float k = ZHRArt::shareGain(share, sharedLight(share, p->getPosition()->x, p->getPosition()->y));
	if (share == ZHRArt::SHARE_FLARE && p->m_lifetime > 0)	// a warhead's first moment is a real flash
	{
		const float flash = ZHRFire::clamp01(1.0f - (1.0f - (float)p->getLifetimeLeft() / (float)p->m_lifetime) / 0.40f);
		k += (1.0f - k) * flash;
	}
	if (share == ZHRArt::SHARE_VIOLET)	// (where five lie on each other the middle is pale lilac, not white)
	{
		rgba[0] *= 0.68f;
		rgba[1] *= 0.60f;
		if (W3DRemasterNapalmLook_Near(p->getPosition()->x, p->getPosition()->y, 60.0f))	// (its flames stand out against a quieter glow)
			k *= 0.42f;
	}
	rgba[0] *= k;
	rgba[1] *= k;
	rgba[2] *= k;
}

/// Lays a puff that would be painted over soldiers back onto the ground around them (see ZHRJet::behindSoldiers). true = laid.
static bool layBehindSoldiers(ZHRJet::Puff& p, unsigned id, float front)
{
	float lay[2];
	p.plane[0] = p.plane[1] = p.plane[2] = p.plane[3] = 0.0f;
	if (s_soldiers.empty())
		return false;
	ZHRJet::behindSoldiers(p, s_soldiers.data(), (int)s_soldiers.size() / 3, s_view, id, front, lay);
	if (lay[0] <= 0.0f || TheTerrainRenderObject == nullptr)
		return false;
	// the ground where the line of sight meets it, and how steeply it climbs
	float x = p.pos[0], y = p.pos[1], z = TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr);
	const float high = p.pos[2] - z;
	if (high > 0.0f)
	{
		x += s_view.away[0] * high;
		y += s_view.away[1] * high;
	}
	const float e = 9.0f;
	const float x0 = TheTerrainRenderObject->getHeightMapHeight(x - e, y, nullptr), x1 = TheTerrainRenderObject->getHeightMapHeight(x + e, y, nullptr);
	const float y0 = TheTerrainRenderObject->getHeightMapHeight(x, y - e, nullptr), y1 = TheTerrainRenderObject->getHeightMapHeight(x, y + e, nullptr);
	float gx = (x1 - x0) / (2.0f * e), gy = (y1 - y0) / (2.0f * e);
	z = 0.25f * (x0 + x1 + y0 + y1);
	if (lay[1] > z + 8.0f + 20.0f * (fabsf(gx) + fabsf(gy)))	// they stand on a bridge
	{
		z = lay[1];
		gx = gy = 0.0f;
	}
	p.plane[0] = lay[0];
	p.plane[1] = gx;
	p.plane[2] = gy;
	p.plane[3] = s_view.eye[2] - (z + 0.9f) - gx * (s_view.eye[0] - x) - gy * (s_view.eye[1] - y);
	return true;
}

/// The soldiers near the end of a jet or in a fire wall, as far as the player can see them (a hidden one must not show by a gap in the fire).
static void findSoldiers(UnsignedInt now)
{
	s_soldiers.clear();
	if ((s_streams.empty() && s_wallGlows.empty()) || TheGameLogic == nullptr)
	{
		s_soldierIds.clear();
		s_soldierFrame = 0;
		return;
	}
	const Player* local = ThePlayerList ? ThePlayerList->getLocalPlayer() : nullptr;
	if (s_soldierFrame == 0 || now >= s_soldierFrame + 3)
	{
		s_soldierFrame = now;
		s_soldierIds.clear();
		for (Object* obj = TheGameLogic->getFirstObject(); obj != nullptr && s_soldierIds.size() < 64; obj = obj->getNextObject())
		{
			if (!obj->isKindOf(KINDOF_INFANTRY))
				continue;
			const Coord3D* p = obj->getPosition();
			bool close = false;
			for (size_t n = 0; n < s_streams.size() && !close; ++n)
				for (size_t i = s_streams[n].shots.size(); i-- > 0 && !close; )
				{
					const float* at = s_streams[n].shots[i].cur;
					close = fabsf(p->x - at[0]) < 60.0f && fabsf(p->y - at[1]) < 60.0f;
				}
			for (size_t n = 0; n < s_wallGlows.size() && !close; ++n)	// (last frame's walls)
				close = fabsf(p->x - ((float)s_wallGlows[n].x + 0.5f) * ZHRJet::GLOW_SQUARE) < 0.9f * ZHRJet::GLOW_SQUARE
					&& fabsf(p->y - ((float)s_wallGlows[n].y + 0.5f) * ZHRJet::GLOW_SQUARE) < 0.9f * ZHRJet::GLOW_SQUARE;
			if (close)
				s_soldierIds.push_back(obj->getID());
		}
	}
	for (const ObjectID id : s_soldierIds)
	{
		Object* obj = TheGameLogic->findObjectByID(id);
		const Drawable* draw = obj ? obj->getDrawable() : nullptr;
		if (draw == nullptr || obj->getContainedBy() != nullptr || draw->isDrawableEffectivelyHidden() || draw->getStealthLook() == STEALTHLOOK_INVISIBLE
			|| (local != nullptr && obj->getShroudedStatus(local->getPlayerIndex()) >= OBJECTSHROUD_FOGGED))
			continue;
		const Coord3D* p = draw->getPosition();
		s_soldiers.push_back(p->x);
		s_soldiers.push_back(p->y);
		s_soldiers.push_back(p->z);
	}
}

static void forgetShots()
{
	W3DRemasterNapalmLook_Forget();
	s_strikes.clear();
	s_blasts.clear();
	s_owned.clear();
	s_artPuffs.clear();
	s_artGlows.clear();
	s_burning.clear();
	s_newestSystem = 0;
	s_soldierIds.clear();
	s_soldiers.clear();
	s_soldierFrame = 0;
	s_streams.clear();
	s_puffs[0].clear();
	s_puffs[1].clear();
	s_wallPuffs[0].clear();
	s_wallPuffs[1].clear();
	s_laidPuffs[0].clear();
	s_laidPuffs[1].clear();
	s_wallGlows.clear();
	s_jetFrame = 0;
}

Int RemasterNewFire_FlameRole(ParticleSystem* sys)
{
	const ParticleSystemTemplate* tmpl = sys ? sys->getTemplate() : nullptr;
	if (const int scud = sys ? scudRole(sys) : 0)
		return scud;
	const auto it = tmpl ? s_roles.find(tmpl) : s_roles.end();
	return it != s_roles.end() ? it->second : 0;
}

void RemasterNewFire_FlameBegin(const Real* right, const Real* up, const Real* eye, Bool softParticles)
{
	s_view.soft = softParticles != FALSE;
	s_wallPuffs[0].clear();
	s_wallPuffs[1].clear();
	s_laidPuffs[0].clear();
	s_laidPuffs[1].clear();
	s_artPuffs.clear();
	s_artGlows.clear();
	for (int c = 0; c < 3; ++c)
	{
		s_view.right[c] = right[c];
		s_view.up[c] = up[c];
		s_view.eye[c] = eye[c];
	}
	ZHRJet::set3(s_view.ahead, up[1] * right[2] - up[2] * right[1], up[2] * right[0] - up[0] * right[2], up[0] * right[1] - up[1] * right[0]);
	// away from the camera, level: up x right looks into the picture
	const float ax = up[1] * right[2] - up[2] * right[1], ay = up[2] * right[0] - up[0] * right[2], al = sqrtf(ax * ax + ay * ay);
	s_view.away[0] = al > 0.01f ? ax / al : 0.0f;
	s_view.away[1] = al > 0.01f ? ay / al : 0.0f;
	const UnsignedInt now = TheGameLogic ? TheGameLogic->getFrame() : 0;
	if (now < s_jetFrame)	// a new game or a loaded one
		s_streams.clear();
	s_jetFrame = now;
	findSoldiers(now);
	s_wallGlows.clear();
	buildStrikes();
}

Bool RemasterNewFire_FlameNote(ParticleSystem* sys, Int role)
{
	if (role >= ZHRArt::BLACK_FIRST)	// black napalm: the middle of this fire
	{
		Coord3D at;
		sys->getPosition(&at);
		ZHRJet::set3(s_blackMiddle, at.x, at.y, at.z);
		s_blackOwned = W3DRemasterNapalmLook_Owns(sys);
		return FALSE;
	}
	if (role != ZHRJet::ROLE_JET || TheGameLogic == nullptr)
		return FALSE;
	const ObjectID id = sys->getAttachedObject();
	if (id == INVALID_ID)
		return sys->isDestroyed();	// its shot has hit; what is left of it is the drawing's jet
	Object* obj = TheGameLogic->findObjectByID(id);
	if (obj == nullptr)
		return TRUE;
	const UnsignedInt owner = (UnsignedInt)obj->getProducerID();
	const int kind = RemasterNewFire_KindOf(sys);
	Stream* stream = nullptr;
	for (Stream& s : s_streams)
		if (s.owner == owner && s.kind == kind)
			stream = &s;
	if (stream == nullptr)
	{
		s_streams.push_back(Stream());
		stream = &s_streams.back();
		stream->owner = owner;
		stream->kind = kind;
	}
	for (size_t i = stream->shots.size(); i-- > 0; )
		if (stream->shots[i].id == (UnsignedInt)id)
			return TRUE;	// known (moved on in RemasterNewFire_FlameJets)
	SeenShot shot;
	const Coord3D* p = obj->getPosition();
	shot.id = (UnsignedInt)id;
	shot.born = shot.seen = s_jetFrame;
	ZHRJet::set3(shot.from, p->x, p->y, p->z);
	ZHRJet::set3(shot.prev, p->x, p->y, p->z);
	ZHRJet::set3(shot.cur, p->x, p->y, p->z);
	ZHRJet::set3(shot.dir, 0.0f, 0.0f, 0.0f);
	drawnMuzzle(TheGameLogic->findObjectByID((ObjectID)owner), shot);
	// in the order they were fired (the ids count up)
	size_t at = stream->shots.size();
	while (at > 0 && stream->shots[at - 1].id > shot.id)
		--at;
	stream->shots.insert(stream->shots.begin() + at, shot);
	return TRUE;
}

/// Moves the known shots on and builds this frame's puffs (once per drawn frame, from the first call).
static void buildJets(const Real* boxCentre, const Real* boxExtent)
{
	for (int i = 0; i < 2; ++i)	// the fire walls' extras first, the jets over them
	{
		s_puffs[i].swap(s_wallPuffs[i]);
		s_wallPuffs[i].clear();
	}
	if (s_streams.empty() || TheGameLogic == nullptr)
		return;
	const float phase = (TheFramePacer != nullptr && TheFramePacer->isSmoothMotion()) ? (float)TheFramePacer->getLogicFramePhase() : 1.0f;
	const Player* local = ThePlayerList ? ThePlayerList->getLocalPlayer() : nullptr;
	for (size_t n = 0; n < s_streams.size(); )
	{
		Stream& stream = s_streams[n];
		std::vector<SeenShot>& shots = stream.shots;
		for (SeenShot& s : shots)
		{
			if (s.hit)
				continue;
			Object* obj = TheGameLogic->findObjectByID((ObjectID)s.id);
			if (obj == nullptr)
			{
				s.hit = true;
				float far2 = 0.0f;
				for (int c = 0; c < 3; ++c)
					far2 += (s.cur[c] - s.from[c]) * (s.cur[c] - s.from[c]);
				stream.reach += (sqrtf(far2) - stream.reach) * 0.25f;	// (slowly: the jet's bend must not jump)
				continue;
			}
			shotAt(s, obj, s_jetFrame);
			s.hidden = local != nullptr && obj->getShroudedStatus(local->getPlayerIndex()) >= OBJECTSHROUD_FOGGED;	// as the particles do
		}
		size_t gone = 0;
		while (gone < shots.size() && shots[gone].hit && s_jetFrame - shots[gone].seen > (UnsignedInt)ZHRJet::SMOKE_FRAMES)
			++gone;
		shots.erase(shots.begin(), shots.begin() + gone);
		if (shots.empty())
		{
			s_streams.erase(s_streams.begin() + n);
			continue;
		}
		++n;
		std::vector<ZHRJet::Puff>& out = s_puffs[stream.kind == ZHRFire::KIND_JETBLUE ? 1 : 0];
		std::vector<ZHRJet::Puff>& low = s_laidPuffs[stream.kind == ZHRFire::KIND_JETBLUE ? 1 : 0];
		ZHRJet::Shot drawn[2];
		const float reach = stream.reach;
		const auto place = [phase, reach](const SeenShot& s, ZHRJet::Shot& d)
		{
			muzzleOf(s, reach, d);
			d.gap = (float)ZHRJet::SHOT_FRAMES;
			d.id = s.id;
			d.step = s.step;
			d.hit = s.hit;
			const float past = (float)(s_jetFrame - s.seen) - 1.0f + phase;	// logic frames since it was last there
			for (int c = 0; c < 3; ++c)
			{
				d.at[c] = s.hit ? s.cur[c] + s.dir[c] * s.step * past : s.prev[c] + (s.cur[c] - s.prev[c]) * phase;
				d.end[c] = s.cur[c] + s.dir[c] * s.step * 0.2f;	// (it was last seen less than a step before; the splash does the rest)
			}
			return past;
		};
		for (size_t i = 0; i < shots.size(); ++i)
		{
			const SeenShot& s = shots[i];
			if (s.hidden || s.step <= 0.0f)
				continue;
			if (fabsf(s.cur[0] - boxCentre[0]) > boxExtent[0] + 60.0f || fabsf(s.cur[1] - boxCentre[1]) > boxExtent[1] + 60.0f)
				continue;
			const float past = place(s, drawn[0]);
			if (!s.hit || past < 12.0f)
			{
				const bool joined = i + 1 < shots.size() && shots[i + 1].born - s.born <= (UnsignedInt)ZHRJet::SHOT_FRAMES + 3;
				if (joined)
				{
					place(shots[i + 1], drawn[1]);
					drawn[0].gap = (float)(shots[i + 1].born - s.born);
				}
				ZHRJet::Puff puffs[ZHRJet::PUFFS_PER_SHOT];
				const int made = ZHRJet::jetPuffs(drawn[0], joined ? &drawn[1] : nullptr, stream.kind == ZHRFire::KIND_JETBLUE, puffs);
				for (int k = 0; k < made; ++k)
				{
					ZHRJet::Puff& puff = puffs[k];
					if (TheTerrainRenderObject != nullptr)	// rolls over the ground, not into it
					{
						const float low = TheTerrainRenderObject->getHeightMapHeight(puff.pos[0], puff.pos[1], nullptr) + 0.28f * puff.size;
						if (puff.pos[2] < low)
							puff.pos[2] = low;
					}
					(layBehindSoldiers(puff, s.id * 16u + (unsigned)k, 0.16f) ? low : out).push_back(puff);
				}
			}
			ZHRJet::Puff smoke;
			if (s.hit && ZHRJet::smokePuff(drawn[0], past, s_view.soft, smoke))
			{
				(layBehindSoldiers(smoke, s.id, 0.0f) ? low : out).push_back(smoke);
			}
		}
	}
}

Int RemasterNewFire_FlameJets(Int kind, Bool laid, Int first, Int room, const Real* boxCentre, const Real* boxExtent,
	Real* pos, Real* size, Real* rgba, UnsignedByte* frame, UnsignedByte* turn, Real* axis, Real* plane)
{
	if (laid && kind == ZHRFire::KIND_JET && first == 0)
		buildJets(boxCentre, boxExtent);
	if (kind == ZHRFire::KIND_ART)
	{
		if (laid)
			return 0;
		// far to near over all of them: they are drawn in groups, and each group is only sorted in itself
		if (first == 0 && s_artPuffs.size() > (size_t)room)
		{
			const float* a = s_view.ahead;
			std::sort(s_artPuffs.begin(), s_artPuffs.end(), [a](const ZHRJet::Puff& p, const ZHRJet::Puff& q)
				{ return a[0] * (p.pos[0] - q.pos[0]) + a[1] * (p.pos[1] - q.pos[1]) + a[2] * (p.pos[2] - q.pos[2]) > 0.0f; });
		}
	}
	const std::vector<ZHRJet::Puff>& puffs = kind == ZHRFire::KIND_ART ? s_artPuffs : (laid ? s_laidPuffs : s_puffs)[kind == ZHRFire::KIND_JETBLUE ? 1 : 0];
	Int n = 0;
	for (; n < room && (size_t)(first + n) < puffs.size(); ++n)
	{
		const ZHRJet::Puff& p = puffs[first + n];
		for (int c = 0; c < 3; ++c)
		{
			pos[n * 3 + c] = p.pos[c];
			axis[n * 3 + c] = p.axis[c];
		}
		for (int c = 0; c < 4; ++c)
		{
			rgba[n * 4 + c] = p.rgba[c];
			plane[n * 4 + c] = p.plane[c];
		}
		size[n] = p.size;
		frame[n] = p.cell;
		turn[n] = p.turn;
	}
	return n;
}

TextureClass* RemasterNewFire_FlameGround(Int room, Real* pos, Real* size, Real* rgba, UnsignedByte* turn, Int* count)
{
	Int n = 0;
	for (; n < room && (size_t)n < s_wallGlows.size() && s_glowTex != nullptr; ++n)
	{
		ZHRJet::Puff p;
		ZHRJet::glowPatch(s_wallGlows[n], p);
		for (int c = 0; c < 3; ++c)
			pos[n * 3 + c] = p.pos[c];
		for (int c = 0; c < 4; ++c)
			rgba[n * 4 + c] = p.rgba[c];
		size[n] = p.size;
		turn[n] = p.turn;
	}
	// fire art: ground lit by black napalm (violet) and by the Aurora's bomb
	const float phase = (TheFramePacer != nullptr && TheFramePacer->isSmoothMotion()) ? (float)TheFramePacer->getLogicFramePhase() : 1.0f;
	const size_t strikes = s_strikes.size(), all = strikes + s_artGlows.size();
	for (size_t i = 0; i < all && n < room && s_glowTex != nullptr; ++i, ++n)
	{
		float* c = rgba + n * 4;
		c[3] = 1.0f;
		turn[n] = 0;
		if (i < strikes)
		{
			const Strike& s = s_strikes[i];
			const float t = ((float)(s_jetFrame - s.frame) - 1.0f + phase) / (float)LOGICFRAMES_PER_SECOND;
			const float k = ZHRFire::clamp01(ZHRArt::strikeLight(t < 0.0f ? 0.0f : t, &size[n]));
			ZHRJet::set3(pos + n * 3, s.at[0], s.at[1], s.at[2] + 1.0f);
			ZHRJet::set3(c, k, 0.62f * k, 0.30f * k);
			continue;
		}
		const ArtGlow& g = s_artGlows[i - strikes];
		const float k = 0.42f * g.light / (g.light + 0.60f);
		ZHRJet::set3(pos + n * 3, g.at[0] / g.light, g.at[1] / g.light, g.at[2] / g.light + 0.8f);
		ZHRJet::set3(c, 0.46f * k, 0.30f * k, 1.00f * k);
		size[n] = 90.0f;
	}
	*count = n;
	return s_glowTex;
}

Bool RemasterNewFire_FlameParticle(Int kind, Int role, Particle* p, Real* pos, Real* size, Real* rgba, UnsignedByte* frame, UnsignedByte* turn, Real* axis)
{
	if (role >= ZHRArt::BLACK_FIRST)	// black napalm: its puffs are drawn with the jets, after every system
	{
		const UnsignedInt life = p->m_lifetime, left = p->getLifetimeLeft();
		const float age = life > 0 && left < life ? 1.0f - (float)left / (float)life : 0.0f;
		const unsigned id = p->getPersonality();
		if (role >= ZHRArt::SCUD_FIRE)
		{
			ZHRJet::Puff puff;
			if (role >= ZHRArt::NEUTRON_HEART ? ZHRArt::neutronPuffs(role, pos, *size, age, (float)life * (1.0f / 30.0f), p->getAlpha(), id, s_sun, &puff) : ZHRArt::scudPuffs(role, pos, *size, age, p->getAlpha(), id, role == ZHRArt::SCUD_VAPOUR ? sharedLight(ZHRArt::SHARE_FIRE, pos[0], pos[1]) : 0.0f, s_sun, &puff))
			{
				puff.plane[0] = 0.0f;
				s_artPuffs.push_back(puff);
			}
			return FALSE;
		}
		if (s_blackOwned)
			return FALSE;	// (W3DRemasterNapalmLook.cpp)
		float ground = TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->getHeightMapHeight(pos[0], pos[1], nullptr) : pos[2];
		const float lit = role == ZHRArt::BLACK_TRAIL ? pos[2] : s_blackMiddle[2];	// (the fire's own foot: its particles climb)
		if (lit - ground > 24.0f)
			ground = lit - 4.0f;	// burns on a bridge or a roof
		ZHRJet::Puff made[ZHRArt::BLACK_PUFFS];
		const int n = ZHRArt::blackPuffs(role, pos, s_blackMiddle, *size, age, id, ground,
			role == ZHRArt::BLACK_FIRE ? ZHRJet::smooth(0.25f, 1.90f, sharedLight(ZHRArt::SHARE_VIOLET, pos[0], pos[1])) : 0.0f, s_view, made);
		for (int i = 0; i < n; ++i)
			made[i].plane[0] = 0.0f;
		s_artPuffs.insert(s_artPuffs.end(), made, made + n);
		const float light = ZHRArt::blackLight(role, age);
		if (light > 0.0f)
		{
			const int x = (int)floorf(pos[0] / 60.0f), y = (int)floorf(pos[1] / 60.0f);
			size_t i = s_artGlows.size();
			while (i > 0 && !(s_artGlows[i - 1].x == x && s_artGlows[i - 1].y == y))
				--i;
			if (i == 0)
			{
				s_artGlows.push_back({ x, y, 0.0f, { 0.0f, 0.0f, 0.0f } });
				i = s_artGlows.size();
			}
			ArtGlow& g = s_artGlows[i - 1];
			g.light += light;
			g.at[0] += pos[0] * light;
			g.at[1] += pos[1] * light;
			g.at[2] += ground * light;
		}
		return FALSE;
	}
	ZHRJet::Puff puff;
	ZHRJet::set3(puff.pos, pos[0], pos[1], pos[2]);
	puff.size = *size;
	puff.turn = *turn;
	puff.cell = 0;
	const RGBColor* c = p->getColor();
	const float glow = ZHRFire::clamp01(c->red > c->green ? (c->red > c->blue ? c->red : c->blue) : (c->green > c->blue ? c->green : c->blue));
	const UnsignedInt life = p->m_lifetime, left = p->getLifetimeLeft();
	const float age = life > 0 && left < life ? 1.0f - (float)left / (float)life : 0.0f;
	float ground = pos[2] - 1000.0f;
	if (TheTerrainRenderObject != nullptr && (role == ZHRJet::ROLE_HIT || role == ZHRJet::ROLE_SPRAY || role == ZHRJet::ROLE_WALL))
		ground = TheTerrainRenderObject->getHeightMapHeight(pos[0], pos[1], nullptr);
	if (role == ZHRJet::ROLE_WALL)
	{
		// a fire on a bridge or a roof: the particles rise about 28 from where they start, the rest is what stands below them
		const float foot = pos[2] - 30.0f * age - 8.0f;
		if (ground < foot)
			ground = foot;
	}
	if (role == ZHRJet::ROLE_NOZZLE)	// the glow sits at the mouth of the drawn barrel
	{
		const SeenShot* nearest = nullptr;
		float least = 14.0f * 14.0f, reach = 60.0f;
		for (const Stream& stream : s_streams)
			for (size_t i = stream.shots.size(); i-- > 0; )
			{
				const SeenShot& s = stream.shots[i];
				const float dx = pos[0] - s.from[0], dy = pos[1] - s.from[1], dz = pos[2] - s.from[2], far2 = dx * dx + dy * dy + dz * dz;
				if (s.step > 0.0f && far2 < least)
				{
					least = far2;
					nearest = &s;
					reach = stream.reach;
				}
			}
		if (nearest != nullptr)
		{
			ZHRJet::Shot shot;
			float d = ZHRJet::MUZZLE_BACK, by[3];
			muzzleOf(*nearest, reach, shot);
			for (int c = 0; c < 3; ++c)
				d += (pos[c] - nearest->from[c]) * nearest->dir[c];
			ZHRJet::muzzleShift(shot, d, by);
			for (int c = 0; c < 3; ++c)
				puff.pos[c] += by[c];
		}
	}
	if (role == ZHRJet::ROLE_WALL && life > 0)
	{
		ZHRJet::Puff extra[ZHRJet::WALL_EXTRAS];
		const bool blue = kind == ZHRFire::KIND_JETBLUE;
		const int made = ZHRJet::wallExtras(pos, age, p->getPersonality(), ground, blue, extra);
		for (int i = 0; i < made; ++i)
			extra[i].plane[0] = 0.0f;
		s_wallPuffs[blue ? 1 : 0].insert(s_wallPuffs[blue ? 1 : 0].end(), extra, extra + made);
		const float light = ZHRJet::wallLight(age);
		if (light > 0.0f)
		{
			const int x = (int)floorf(pos[0] / ZHRJet::GLOW_SQUARE), y = (int)floorf(pos[1] / ZHRJet::GLOW_SQUARE);
			size_t i = s_wallGlows.size();
			while (i > 0 && !(s_wallGlows[i - 1].x == x && s_wallGlows[i - 1].y == y && s_wallGlows[i - 1].blue == blue))
				--i;
			if (i == 0)
			{
				s_wallGlows.push_back({ x, y, blue, 0.0f, { 0.0f, 0.0f, 0.0f } });
				i = s_wallGlows.size();
			}
			ZHRJet::Glow& g = s_wallGlows[i - 1];
			g.light += light;
			g.at[0] += pos[0] * light;
			g.at[1] += pos[1] * light;
			g.at[2] += ground * light;
		}
	}
	const Coord3D* v = &p->m_vel;
	const float vel[3] = { v->x, v->y, v->z };
	if (!ZHRJet::particlePuff((ZHRJet::Role)role, puff, vel, age, glow, p->getPersonality(), s_view, ground, kind == ZHRFire::KIND_JETBLUE))
		return FALSE;
	if ((role == ZHRJet::ROLE_HIT || role == ZHRJet::ROLE_WALL) && layBehindSoldiers(puff, p->getPersonality(), role == ZHRJet::ROLE_HIT ? 0.20f : 0.10f))
	{
		s_laidPuffs[kind == ZHRFire::KIND_JETBLUE ? 1 : 0].push_back(puff);	// (drawn before the jets)
		return FALSE;
	}
	for (int i = 0; i < 3; ++i)
	{
		pos[i] = puff.pos[i];
		axis[i] = puff.axis[i];
	}
	for (int i = 0; i < 4; ++i)
		rgba[i] = puff.rgba[i];
	*size = puff.size;
	*frame = puff.cell;
	*turn = puff.turn;
	return TRUE;
}

Bool RemasterNewFire_FlameOnGround(Int role) { return role == ZHRJet::ROLE_WALL; }

Bool RemasterNewFire_ReplacesStream(const char* textureName, const Real* points, Int count)
{
	if (!RemasterNewFire_On() || !s_texTried || s_streams.empty() || TheGameLogic == nullptr)
		return FALSE;
	// only a line whose shots really carry our jet (a mod may keep the picture but not the particles)
	bool ours = false;
	for (size_t n = 0; n < s_streams.size() && !ours; ++n)
		for (const SeenShot& s : s_streams[n].shots)
		{
			bool near_ = false;	// (most other tanks' shots are ruled out without looking them up)
			for (Int i = 0; i < count && !near_ && !s.hit; ++i)
				near_ = fabsf(points[i * 3] - s.cur[0]) < 90.0f && fabsf(points[i * 3 + 1] - s.cur[1]) < 90.0f;
			const Object* obj = near_ ? TheGameLogic->findObjectByID((ObjectID)s.id) : nullptr;
			if (obj == nullptr)
				continue;
			const Coord3D* p = obj->getPosition();
			for (Int i = 0; i < count && !ours; ++i)
				ours = points[i * 3] == p->x && points[i * 3 + 1] == p->y;	// (the line's height is lifted over the tank's roof)
			if (ours)
				break;
		}
	if (!ours)
		return FALSE;
	if (ZHRJet::same(textureName, "EXfthrowerStream.tga"))
		return s_tex[ZHRFire::KIND_JET] != nullptr;
	if (ZHRJet::same(textureName, "EXfthrowerStreamUpgraded.tga"))
		return s_tex[ZHRFire::KIND_JETBLUE] != nullptr;
	return FALSE;
}

// ------------------------------------------------------------------------------------------------------- testing aid
// -remasterNewFireDemo <frame>@<x>@<y>@<System>+<System>[/<frame>@<x>@<y>@...]: at that game frame the named particle
// systems of the game are started at that place (on the ground). Client-side particle systems only, exactly what the game's
// own effects start; nothing without the argument.
void RemasterNewFire_Demo()
{
	struct Group { int frame; float x, y; char names[200]; bool done; };
	static Group s_groups[8];
	static int s_groupCount = -1;	// -1 = command line not read yet
	if (s_groupCount < 0)
	{
		s_groupCount = 0;
		char spec[1200];
		if (commandLineValue("-remasterNewFireDemo", spec, sizeof(spec)))
		{
			char* p = spec;
			while (p != nullptr && *p != 0 && s_groupCount < 8)
			{
				char* next = strchr(p, '/');
				if (next != nullptr)
					*next++ = 0;
				Group g = { 0, 0.0f, 0.0f, { 0 }, false };
				if (sscanf(p, "%d@%f@%f@%199s", &g.frame, &g.x, &g.y, g.names) == 4)
					s_groups[s_groupCount++] = g;
				else
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: cannot read '%s' (want frame@x@y@System+System)", p);
				p = next;
			}
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: %d group(s) of test fires asked for (testing aid)", s_groupCount);
		}
	}
	if (s_groupCount == 0 || TheGameLogic == nullptr || TheParticleSystemManager == nullptr || TheTerrainLogic == nullptr)
		return;
	const int now = (int)TheGameLogic->getFrame();
	for (int i = 0; i < s_groupCount; ++i)
	{
		Group& g = s_groups[i];
		if (g.done || now < g.frame || now > g.frame + 30)
			continue;
		g.done = true;
		Coord3D pos;
		pos.x = g.x;
		pos.y = g.y;
		pos.z = TheTerrainLogic->getGroundHeight(g.x, g.y);
		int started = 0, missing = 0;
		char names[200];
		strcpy(names, g.names);
		for (char* n = strtok(names, "+"); n != nullptr; n = strtok(nullptr, "+"))
		{
			const ParticleSystemTemplate* tmpl = TheParticleSystemManager->findTemplate(AsciiString(n));
			ParticleSystem* sys = tmpl ? TheParticleSystemManager->createParticleSystem(tmpl) : nullptr;
			if (sys != nullptr)
			{
				sys->setPosition(&pos);
				++started;
			}
			else
			{
				++missing;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: no particle system called '%s'", n);
			}
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNewFire: demo: frame %d, %d system(s) started at (%.0f, %.0f) (%s), %d not found", now, started, g.x, g.y, g.names, missing);
	}
}
