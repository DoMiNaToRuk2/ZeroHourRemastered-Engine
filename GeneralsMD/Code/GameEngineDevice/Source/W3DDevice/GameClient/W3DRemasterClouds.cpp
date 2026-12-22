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

// 0 Hour Remastered (cloudcore track): volumetric clouds - switches, the immediate and timed cloud lists, the wind on the billows,
// and once per drawn frame the hand-over to the native renderer (SetCloudFrame, extension version 27). See W3DRemasterClouds.h.
// DRAWING ONLY: read from client state; nothing is written back to the game; no GameLogicRandom (or any random generator).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <mmsystem.h>

#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "GameClient/GameClient.h"
#include "GameClient/Shell.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "WW3D2/camera.h"
#include "W3DDevice/GameClient/W3DView.h"
#include "W3DDevice/GameClient/W3DShadow.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"
#include "W3DDevice/GameClient/W3DRemasterWind.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

#if RTS_REMASTER_D3D11
#include "D3D8on11Ext.h"
#endif

namespace
{
	int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	int s_quality = 2;	///< chosen quality 0..2
	int s_drawQuality = -1;	///< this frame's quality after trimming (-1 = classic)
	bool s_rendererOk = false;	///< the renderer has extension 27
	int s_test = 0;	///< -remasterCloudTest: 0 none, 1 show, 2 grid of n
	int s_testCount = 0;
	bool s_testPlaced = false;
	float s_testX = 0.0f, s_testY = 0.0f, s_testZ = 0.0f;
	unsigned int s_testStart = 0;
	bool s_testAtGiven = false;	///< -remasterCloudTestAt x,y[,frame]: the show's place (and the nuke's start frame)
	float s_testAtX = 0.0f, s_testAtY = 0.0f;
	unsigned int s_testAtFrame = 0;
	bool s_log = false;

	double s_clock = 0.0;
	DWORD s_lastTick = 0;
	bool s_haveTick = false;
	float s_lastDt = 0.0f;

	const int kMaxImmediate = 128;
	W3DRemasterCloudDesc s_immediate[kMaxImmediate];
	int s_immediateCount = 0;

	const int kMaxTimed = 64;
	const int kMaxKeys = 5;
	struct Timed
	{
		int id;	///< 0 = free slot
		W3DRemasterCloudKey keys[kMaxKeys];
		int keyCount;
		unsigned int start, life;
		float fadeIn, fadeOut;
		float moveX, moveY, moveZ;	///< W3DRemasterClouds_Move's offset from the keys' place
		unsigned int endAt, endFade;	///< W3DRemasterClouds_End: fade out from endAt over endFade frames (endAt 0 = not ended)
		float drift[3];	///< the wind's and the rise's push on the billows so far
	};
	Timed s_timed[kMaxTimed];
	int s_nextId = 1;
	unsigned int s_lastLogicFrame = 0;
	const char* s_mapPtr = nullptr;
	float s_immediateDrift[3] = { 0.0f, 0.0f, 0.0f };	///< the wind's push for immediate clouds (one shared drift)

	unsigned int s_framesDrawn = 0, s_framesWithClouds = 0, s_cloudSum = 0, s_mostClouds = 0;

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

	bool isOnWord(const char* s) { return _stricmp(s, "on") == 0 || _stricmp(s, "1") == 0 || _stricmp(s, "yes") == 0 || _stricmp(s, "log") == 0; }
	bool isOffWord(const char* s) { return _stricmp(s, "off") == 0 || _stricmp(s, "0") == 0 || _stricmp(s, "no") == 0; }

	void resolve()
	{
		int mode = 0;
		int quality = 2;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterVolumetricClouds");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
			it = pref.find("RemasterCloudQuality");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				quality = ZhrCloudsMath::parseQuality(v.str(), 2);
			}
		}
		char word[32];
		if (commandLineValue("-remasterVolumetricClouds", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: unknown -remasterVolumetricClouds '%s' (known: on, off, log); the Options.ini value is used", word);
			s_log = _stricmp(word, "log") == 0;
		}
		if (commandLineValue("-remasterCloudQuality", word, sizeof(word)))
			quality = ZhrCloudsMath::parseQuality(word, quality);
		if (commandLineValue("-remasterCloudTest", word, sizeof(word)))
		{
			if (_stricmp(word, "show") == 0)
				s_test = 1;
			else
			{
				s_test = 2;
				s_testCount = atoi(word);
				if (s_testCount < 1)
					s_testCount = 1;
				if (s_testCount > 100)
					s_testCount = 100;
			}
		}
		if (commandLineValue("-remasterCloudTestAt", word, sizeof(word)))
		{
			float x = 0.0f, y = 0.0f;
			unsigned int fr = 0;
			const int got = sscanf(word, "%f,%f,%u", &x, &y, &fr);
			if (got >= 2)
			{
				s_testAtGiven = true;
				s_testAtX = x;
				s_testAtY = y;
				s_testAtFrame = got >= 3 ? fr : 0u;
			}
		}
		if (TheGlobalData != nullptr && TheGlobalData->m_headless)
			mode = 0;
		s_mode = mode;
		s_quality = quality;
	}

	const char* qualityName(int q) { return q >= 2 ? "High" : (q == 1 ? "Medium" : "Low"); }

	/// A map is loaded (the shell map behind the menus included, user 2026-12-16); nothing with no map (the menus before the
	/// shell map loads, or with it switched off)
	bool inGame()
	{
		return TheGameLogic != nullptr && TheGameLogic->isInGame();
	}

	/// The clouds' clock: real time (smooth at any frame rate), standing still while paused; never read by the logic
	void tick(bool paused)
	{
		const DWORD now = timeGetTime();
		s_lastDt = 0.0f;
		if (s_haveTick && !paused)
		{
			DWORD ms = now - s_lastTick;
			if (ms > 100)
				ms = 100;
			s_lastDt = ms * 0.001f;
			s_clock += s_lastDt;
			if (s_clock > 36000.0)
				s_clock -= 36000.0;
		}
		s_lastTick = now;
		s_haveTick = true;
	}

	/// A new map or a replay jumping back: the timed clouds belong to the old game
	void followGame()
	{
		const char* mapName = TheGlobalData != nullptr ? TheGlobalData->m_mapName.str() : nullptr;
		const unsigned int frame = TheGameLogic != nullptr ? (unsigned int)TheGameLogic->getFrame() : 0u;
		if (mapName != s_mapPtr || frame < s_lastLogicFrame)
		{
			W3DRemasterClouds_Clear();
			s_testPlaced = false;
		}
		s_mapPtr = mapName;
		s_lastLogicFrame = frame;
	}

	float groundZ(float x, float y)
	{
		return TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr) : 0.0f;
	}

	/// The testing aid's clouds: 'show' at -remasterCloudTestAt (fixed, so the camera can move round them; from its frame) or
	/// round the first look-at point; the grid follows the camera's look-at (always on the screen: the perf test)
	void addTestClouds(unsigned int logicFrame)
	{
		if (TheTacticalView == nullptr)
			return;
		if (s_test == 2)
		{
			const Coord3D& pos = TheTacticalView->getPosition();
			s_testX = pos.x;
			s_testY = pos.y;
			s_testZ = groundZ(pos.x, pos.y);
		}
		if (s_test == 1 && s_testAtGiven && logicFrame < s_testAtFrame)
			return;
		if (!s_testPlaced)
		{
			const Coord3D& pos = TheTacticalView->getPosition();
			s_testX = s_testAtGiven ? s_testAtX : pos.x;
			s_testY = s_testAtGiven ? s_testAtY : pos.y;
			s_testZ = groundZ(s_testX, s_testY);
			s_testStart = logicFrame;
			s_testPlaced = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: test clouds (%s) at %.0f,%.0f,%.0f from logic frame %u",
				s_test == 1 ? "show" : "grid", (double)s_testX, (double)s_testY, (double)s_testZ, logicFrame);
			if (s_test == 1)
			{
				// a nuke-like mushroom over 40 s (1200 logic frames) in the middle
				W3DRemasterCloudKey keys[5];
				const int n = ZhrCloudsMath::nukeKeys(keys, s_testX, s_testY, s_testZ, 100.0f);
				W3DRemasterClouds_Spawn(keys, n, logicFrame, 1200u, 0.02f, 0.15f);
			}
		}
		W3DRemasterCloudDesc d;
		if (s_test == 1)
		{
			ZhrCloudsMath::toxinFog(d, s_testX - 420.0f, s_testY + 60.0f, groundZ(s_testX - 420.0f, s_testY + 60.0f), 140.0f);
			W3DRemasterClouds_Add(d);
			ZhrCloudsMath::anthraxFog(d, s_testX + 420.0f, s_testY + 60.0f, groundZ(s_testX + 420.0f, s_testY + 60.0f), 140.0f, false);
			W3DRemasterClouds_Add(d);
			ZhrCloudsMath::anthraxFog(d, s_testX + 60.0f, s_testY - 380.0f, groundZ(s_testX + 60.0f, s_testY - 380.0f), 110.0f, true);
			W3DRemasterClouds_Add(d);
			ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_PUFF);
			d.x = s_testX - 300.0f;
			d.y = s_testY - 320.0f;
			d.z = groundZ(d.x, d.y);
			d.radius = 60.0f;
			d.height = 90.0f;
			d.noiseScale = 30.0f;
			W3DRemasterClouds_Add(d);
			return;
		}
		// grid: n puffs and fogs side by side (the perf test: many clouds on the screen at once)
		const int side = (int)ceilf(sqrtf((float)s_testCount));
		const float spacing = 70.0f;
		for (int i = 0; i < s_testCount; ++i)
		{
			const float gx = s_testX + ((i % side) - 0.5f * (side - 1)) * spacing;
			const float gy = s_testY + ((i / side) - 0.5f * (side - 1)) * spacing;
			if (i % 2 == 0)
			{
				ZhrCloudsMath::toxinFog(d, gx, gy, groundZ(gx, gy), 45.0f);
				if (i % 4 == 2)
					ZhrCloudsMath::anthraxFog(d, gx, gy, groundZ(gx, gy), 45.0f, (i % 8) == 6);
			}
			else
			{
				ZhrCloudsMath::defaults(d, W3DREMASTER_CLOUD_PUFF);
				d.x = gx;
				d.y = gy;
				d.z = groundZ(gx, gy);
				d.radius = 32.0f;
				d.height = 50.0f;
				d.noiseScale = 18.0f;
			}
			d.seed = (float)(i * 7 % 997);
			W3DRemasterClouds_Add(d);
		}
	}

#if RTS_REMASTER_D3D11
	void toCloud(const W3DRemasterCloudDesc& d, const float drift[3], RemasterCloud& o)
	{
		using ZhrCloudsMath::clampf;
		memset(&o, 0, sizeof(o));
		o.position[0] = d.x;
		o.position[1] = d.y;
		o.position[2] = d.z;
		o.radius = clampf(d.radius, 1.0f, 5000.0f);
		o.height = clampf(d.height, 1.0f, 5000.0f);
		o.shape = (UINT)(d.shape >= 0 && d.shape < (int)REMASTER_CLOUD_SHAPE_COUNT ? d.shape : 0);
		o.density = clampf(d.density, 0.0f, 8.0f);
		o.opacity = clampf(d.opacity, 0.0f, 1.0f);
		const float scroll[3] = { d.scrollX, d.scrollY, d.scrollZ };
		for (int k = 0; k < 3; ++k)
		{
			o.litColor[k] = clampf(d.litColor[k], 0.0f, 4.0f);
			o.shadeColor[k] = clampf(d.shadeColor[k], 0.0f, 4.0f);
			o.glowColor[k] = clampf(d.glowColor[k], 0.0f, 64.0f);
			o.offset[k] = clampf(drift[k] + scroll[k], -1e7f, 1e7f);
		}
		o.glowPosition[0] = d.glowX;
		o.glowPosition[1] = d.glowY;
		o.glowPosition[2] = d.glowZ;
		o.glowRadius = clampf(d.glowRadius, 0.0f, 5000.0f);
		o.noiseScale = clampf(d.noiseScale, 4.0f, 5000.0f);
		o.churn = clampf(d.churn, 0.0f, 8.0f);
		o.shadow = clampf(d.shadow, 0.0f, 1.0f);
		o.seed = clampf(d.seed, 0.0f, 1000.0f);
		for (int k = 0; k < 6; ++k)
			o.shapeParams[k] = clampf(d.shapeParams[k], -4.0f, 4.0f);
		static_assert(sizeof(o.ground) == sizeof(d.ground), "the fog's ground grid");
		if (o.shape == (UINT)REMASTER_CLOUD_SHAPE_FOG)
			for (int k = 0; k < REMASTER_CLOUD_GROUND_N * REMASTER_CLOUD_GROUND_N; ++k)
				o.ground[k] = clampf(d.ground[k], -5000.0f, 5000.0f);
	}

	bool finite3(float a, float b, float c) { return a > -1e6f && a < 1e6f && b > -1e6f && b < 1e6f && c > -1e6f && c < 1e6f; }
#endif
}

bool W3DRemasterClouds_On()
{
	if (s_mode < 0)
		resolve();
	return s_mode == 1;
}

bool W3DRemasterClouds_Drawing()
{
	return W3DRemasterClouds_On() && s_rendererOk && ZhrCloudsMath::trimmedQuality(s_quality, W3DRemaster_AutoTrimLevel()) >= 0;
}

bool W3DRemasterClouds_DrawingBlasts()
{
	return W3DRemasterClouds_On() && s_rendererOk;
}

int W3DRemasterClouds_Quality()
{
	return W3DRemasterClouds_Drawing() ? ZhrCloudsMath::trimmedQuality(s_quality, W3DRemaster_AutoTrimLevel()) : -1;
}

float W3DRemasterClouds_Time()
{
	return (float)s_clock;
}

bool W3DRemasterClouds_Add(const W3DRemasterCloudDesc& cloud)
{
	if (!W3DRemasterClouds_On() || s_immediateCount >= kMaxImmediate)
		return false;
	s_immediate[s_immediateCount++] = cloud;
	return true;
}

int W3DRemasterClouds_Spawn(const W3DRemasterCloudKey* keys, int keyCount, unsigned int startLogicFrame, unsigned int lifeFrames, float fadeIn, float fadeOut)
{
	if (!W3DRemasterClouds_On() || keys == nullptr || keyCount < 1 || lifeFrames == 0)
		return 0;
	for (int i = 0; i < kMaxTimed; ++i)
	{
		Timed& t = s_timed[i];
		if (t.id != 0)
			continue;
		memset(&t, 0, sizeof(t));
		t.id = s_nextId++;
		if (s_nextId > 0x3fffffff)
			s_nextId = 1;
		t.keyCount = keyCount < kMaxKeys ? keyCount : kMaxKeys;
		for (int k = 0; k < t.keyCount; ++k)
			t.keys[k] = keys[k];
		t.start = startLogicFrame;
		t.life = lifeFrames;
		t.fadeIn = ZhrCloudsMath::clampf(fadeIn, 0.0f, 1.0f);
		t.fadeOut = ZhrCloudsMath::clampf(fadeOut, 0.0f, 1.0f);
		return t.id;
	}
	return 0;
}

bool W3DRemasterClouds_Move(int id, float x, float y, float z)
{
	for (int i = 0; i < kMaxTimed; ++i)
	{
		Timed& t = s_timed[i];
		if (t.id == id && id != 0)
		{
			t.moveX = x - t.keys[0].desc.x;
			t.moveY = y - t.keys[0].desc.y;
			t.moveZ = z - t.keys[0].desc.z;
			return true;
		}
	}
	return false;
}

void W3DRemasterClouds_End(int id, unsigned int fadeFrames)
{
	const unsigned int now = TheGameLogic != nullptr ? (unsigned int)TheGameLogic->getFrame() : 0u;
	for (int i = 0; i < kMaxTimed; ++i)
	{
		Timed& t = s_timed[i];
		if (t.id == id && id != 0)
		{
			if (fadeFrames == 0)
				t.id = 0;
			else if (t.endAt == 0)
			{
				t.endAt = now > 0 ? now : 1;
				t.endFade = fadeFrames;
			}
		}
	}
}

void W3DRemasterClouds_Clear()
{
	for (int i = 0; i < kMaxTimed; ++i)
		s_timed[i].id = 0;
	s_immediateCount = 0;
}

void W3DRemasterClouds_DeviceReady(IRemasterD3D11Ext* ext)
{
	s_rendererOk = false;
	if (!W3DRemasterClouds_On())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: off");
		return;
	}
#if RTS_REMASTER_D3D11
	if (ext == nullptr || ext->Version() < 27u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: needs the native renderer's extension (version 27); off (the game's own clouds are shown)");
		return;
	}
	static RemasterCloudFrame f;
	memset(&f, 0, sizeof(f));
	f.size = sizeof(f);
	f.flags = REMASTER_CLOUD_FRAME_PREPARE;
	f.quality = (UINT)s_quality;
	f.sunTowards[2] = 1.0f;
	s_rendererOk = ext->SetCloudFrame(&f) != FALSE;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: %s (quality %s; lit 3D clouds for nuke, toxin and anthrax effects drawn by the renderer; "
		"RemasterAutoTrim level 1 = one quality lower, 2 = Low, 3+ = the game's own clouds; drawing only)%s",
		s_rendererOk ? "on" : "off (the renderer could not make its noise / shaders)", qualityName(s_quality),
		s_test == 1 ? " [test clouds: show]" : (s_test == 2 ? " [test clouds: grid]" : ""));
#else
	(void)ext;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: this build has no native renderer; off");
#endif
}

void W3DRemasterClouds_Submit(IRemasterD3D11Ext* ext)
{
#if RTS_REMASTER_D3D11
	if (!W3DRemasterClouds_On())
		return;
	const bool paused = TheGameLogic != nullptr && TheGameLogic->isInGame() && TheGameLogic->isGamePaused();
	tick(paused);
	if (!inGame() || ext == nullptr || !s_rendererOk)
	{
		s_immediateCount = 0;
		return;
	}
	followGame();
	const unsigned int logicFrame = TheGameLogic != nullptr ? (unsigned int)TheGameLogic->getFrame() : 0u;
	if (s_test != 0)
		addTestClouds(logicFrame);
	const int prevQuality = s_drawQuality;
	s_drawQuality = ZhrCloudsMath::trimmedQuality(s_quality, W3DRemaster_AutoTrimLevel());
	if (s_drawQuality != prevQuality && prevQuality != -2)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: drawing at %s", s_drawQuality < 0 ? "classic (trimmed: no clouds)" : qualityName(s_drawQuality));

	// the wind on the billows (the clouds stay where the game's effect is; only their insides drift)
	float windX = 0.0f, windY = 0.0f;
	if (W3DRemasterWind_On() && TheTacticalView != nullptr)
	{
		const Coord3D& pos = TheTacticalView->getPosition();
		const ZhrWind::Sample w = W3DRemasterWind_Sample(pos.x, pos.y);
		const float speed = w.airSpeed * W3DRemasterWind_Weight() * 0.5f;
		windX = w.dirX * speed;
		windY = w.dirY * speed;
	}

	static RemasterCloudFrame f;
	f.size = sizeof(f);
	f.count = 0;
	f.flags = 0;
	f.quality = (UINT)(s_drawQuality < 0 ? 0 : s_drawQuality);
	f.time = (float)s_clock;
	memset(f.reserved, 0, sizeof(f.reserved));

	// immediate clouds (one shared drift: they are re-given every frame)
	s_immediateDrift[0] -= windX * s_lastDt;
	s_immediateDrift[1] -= windY * s_lastDt;
	for (int i = 0; i < s_immediateCount && f.count < (UINT)REMASTER_CLOUD_MAX; ++i)
	{
		const W3DRemasterCloudDesc& d = s_immediate[i];
		if (!finite3(d.x, d.y, d.z) || !(d.opacity > 0.0f) || (s_drawQuality < 0 && d.shape != W3DREMASTER_CLOUD_BLAST))
			continue;
		const float drift[3] = { s_immediateDrift[0] * d.windDrift, s_immediateDrift[1] * d.windDrift, -(float)s_clock * d.rise };
		toCloud(d, drift, f.clouds[f.count++]);
	}
	s_immediateCount = 0;
	// timed clouds
	for (int i = 0; i < kMaxTimed; ++i)
	{
		Timed& t = s_timed[i];
		if (t.id == 0)
			continue;
		const float age = ((float)logicFrame - (float)t.start) / (float)t.life;
		if (age > 1.0f || (t.endAt != 0 && logicFrame >= t.endAt + t.endFade))
		{
			t.id = 0;
			continue;
		}
		if (age < 0.0f)
			continue;
		W3DRemasterCloudDesc d;
		ZhrCloudsMath::evaluate(t.keys, t.keyCount, age, d);
		float fade = ZhrCloudsMath::lifeFade(age, t.fadeIn, t.fadeOut);
		if (t.endAt != 0 && t.endFade > 0)
			fade *= 1.0f - ZhrCloudsMath::clampf(((float)logicFrame - (float)t.endAt) / (float)t.endFade, 0.0f, 1.0f);
		d.opacity *= fade;
		d.x += t.moveX;
		d.y += t.moveY;
		d.z += t.moveZ;
		d.glowX += t.moveX;
		d.glowY += t.moveY;
		d.glowZ += t.moveZ;
		t.drift[0] -= windX * d.windDrift * s_lastDt;
		t.drift[1] -= windY * d.windDrift * s_lastDt;
		t.drift[2] -= d.rise * s_lastDt;
		if (!finite3(d.x, d.y, d.z) || !(d.opacity > 0.0f) || (s_drawQuality < 0 && d.shape != W3DREMASTER_CLOUD_BLAST) || f.count >= (UINT)REMASTER_CLOUD_MAX)
			continue;
		toCloud(d, t.drift, f.clouds[f.count++]);
	}
	if (f.count == 0)
		return;

	// the light: the classic sun (the shadow map's), the map's diffuse / ambient light
	const Coord3D& look = TheTacticalView != nullptr ? TheTacticalView->getPosition() : Coord3D();
	Vector3 lightPos = TheW3DShadowManager != nullptr ? TheW3DShadowManager->getLightPosWorld(0) : Vector3(0.0f, 0.0f, 1.0f);
	float towards[3] = { lightPos.X - look.x, lightPos.Y - look.y, lightPos.Z - groundZ(look.x, look.y) };
	if (!(towards[2] > 0.0f))
	{
		towards[0] = 0.3f;
		towards[1] = 0.2f;
		towards[2] = 1.0f;
	}
	const RGBColor& a = TheGlobalData->m_terrainAmbient[0];
	const RGBColor& dl = TheGlobalData->m_terrainDiffuse[0];
	const float amb[3] = { a.red, a.green, a.blue }, dif[3] = { dl.red, dl.green, dl.blue };
	for (int k = 0; k < 3; ++k)
	{
		f.sunTowards[k] = towards[k];
		f.sunColor[k] = ZhrCloudsMath::clampf(dif[k] * 1.1f, 0.0f, 4.0f);
		f.skyColor[k] = ZhrCloudsMath::clampf(amb[k] * 1.15f + 0.05f, 0.0f, 4.0f);
		f.groundColor[k] = ZhrCloudsMath::clampf(dif[k] * 0.25f + amb[k] * 0.2f, 0.0f, 4.0f);
	}
	CameraClass* const camera = TheTacticalView != nullptr ? static_cast<W3DView*>(TheTacticalView)->get3DCamera() : nullptr;
	if (camera == nullptr)
		return;
	Matrix3D view;
	camera->Get_View_Matrix(&view);
	for (int r = 0; r < 3; ++r)
		for (int k = 0; k < 4; ++k)
			f.view[r * 4 + k] = view[r][k];
	const BOOL armed = ext->SetCloudFrame(&f);
	++s_framesDrawn;
	if (armed)
	{
		++s_framesWithClouds;
		s_cloudSum += f.count;
		if (f.count > s_mostClouds)
			s_mostClouds = f.count;
	}
	if (s_framesWithClouds > 0 && (s_framesDrawn % (s_log ? 300u : 3600u)) == 0u)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterVolumetricClouds: %u drawn frames, %u with clouds (mean %.1f, most %u); this frame %u clouds at %s, logic frame %u",
			s_framesDrawn, s_framesWithClouds, (double)s_cloudSum / (double)s_framesWithClouds, s_mostClouds, f.count, qualityName(s_drawQuality), logicFrame);
#else
	(void)ext;
#endif
}
