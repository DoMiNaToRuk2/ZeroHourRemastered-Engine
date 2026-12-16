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

// 0 Hour Remastered testing aid: -remasterCaptureList <file>, many paused captures from one launch. See the header for the
// file format and for what is put back between views. Client only: the logic is only paused and resumed (as the pause menu
// does); nothing here writes game state. Without the switch the hook returns at its first test.

#include "W3DDevice/GameClient/W3DRemasterCaptureList.h"

#include "Common/FramePacer.h"
#include "Common/GlobalData.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"	// upgrade parts boards: thing:<template> cameras (read only)
#include "Common/ThingTemplate.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "W3DDevice/GameClient/W3DView.h"
#include "WW3D2/hlod.h"
#include "WW3D2/ww3d.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog, the release log

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>

extern void (*TheRemasterCaptureListHook)();	// GameEngine.cpp
extern HeightMapRenderObjClass *TheHeightMap;	// HeightMap.cpp
extern Coord3D TheRemasterLastRagdollPos;	// W3DModelDraw.cpp (ragdolls testing aid)

namespace
{

struct CaptureView
{
	std::string name;	///< the picture, relative to the folder, without ".png"
	UnsignedInt frame;
	std::string camera;	///< -remasterPauseCamera syntax; empty = the map centre
	std::string debug;	///< the debug view for this picture
	bool hasDebug;
	int line;	///< the list file's line, for the log
};

enum Phase
{
	PHASE_LOAD,	///< the list is read at the first update
	PHASE_WAIT,	///< playing towards the next listed frame
	PHASE_SETTLE,	///< paused, a view's draws are counted; the picture is saved at the last one
	PHASE_RELEASE,	///< paused, the state of the pause is back; a few draws before the game resumes
	PHASE_DONE,	///< every view saved (or the list failed); stays paused
	PHASE_OFF	///< no list
};

Phase s_phase = PHASE_LOAD;
std::vector<CaptureView> s_views;
size_t s_index = 0;	///< the view being made
size_t s_groupEnd = 0;	///< one past the last view of the current pause
std::string s_dir;
UnsignedInt s_settle = 90;
UnsignedInt s_release = 1;
bool s_restoreCamera = true;
bool s_restoreTerrain = true;
bool s_restoreAnims = true;
bool s_restoreClock = true;
UnsignedInt s_draws = 0;
bool s_viewSaved = false;
UnsignedInt s_saved = 0;
UnsignedInt s_failed = 0;
UnsignedInt s_pauses = 0;

// The state when the game paused (what every view and the resume start from)
W3DView::RemasterCameraSnapshot s_camera;
HeightMapRenderObjClass::RemasterTerrainWindow s_terrain;
Real s_cameraAdjustSpeed = 0.0f;
bool s_debugChanged = false;	///< the renderer's debug view is not the launch's now

// The clock state at the pause, put back just before the game resumes (see Resume)
struct ClockSnapshot
{
	bool valid;
	unsigned int sync, previous;
	float fractional, step;
	Int swayCount;
	Real sway[16];
};
ClockSnapshot s_clock = {};

struct AnimEntry
{
	RenderObjClass* robj;	///< holds a reference
	Animatable3DObjClass::RemasterAnimSnapshot snap;
};
std::vector<AnimEntry> s_anims;

/// Installs the update hook when this file is linked (W3DDisplay.cpp calls W3DRemaster_CaptureListRendered, so it is).
struct HookInstaller
{
	HookInstaller() { TheRemasterCaptureListHook = &W3DRemaster_CaptureListUpdate; }
};
HookInstaller s_hookInstaller;

std::string s_logText;	///< log lines not yet written (see Log)

/// Adds a line to capturelist.log. The lines are written by FlushLog only after a picture is saved (or at the end), never
/// in the update that pauses or resumes: a file write there makes that update longer than in a launch with
/// -remasterPauseAtFrame, and the wall-clock length of an update feeds the next draw's tree sway and water steps
/// (FramePacer::getActualLogicTimeScaleOverFpsRatio), so the first picture of a pause could differ by a level.
void Log(const char* format, ...)
{
	char text[1024];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	s_logText += text;
	s_logText += "\n";
}

void FlushLog()
{
	if (s_dir.empty() || s_logText.empty())
		return;
	const std::string path = s_dir + "\\capturelist.log";
	if (FILE* f = fopen(path.c_str(), "a"))
	{
		fputs(s_logText.c_str(), f);
		fclose(f);
	}
	s_logText.clear();
}

/// Creates the folder and every missing folder above it.
void MakeFolders(const std::string& folder)
{
	for (size_t i = 1; i < folder.size(); ++i)
	{
		if ((folder[i] == '\\' || folder[i] == '/') && folder[i - 1] != ':' && folder[i - 1] != '\\' && folder[i - 1] != '/')
			CreateDirectoryA(folder.substr(0, i).c_str(), nullptr);
	}
	CreateDirectoryA(folder.c_str(), nullptr);
}

std::string FolderOf(const std::string& path)
{
	const size_t slash = path.find_last_of("\\/");
	return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

void WriteDone(const char* status)
{
	FlushLog();
	if (s_dir.empty())
		return;
	const std::string path = s_dir + "\\capturelist.done";
	if (FILE* f = fopen(path.c_str(), "w"))
	{
		fprintf(f, "%s views=%u saved=%u failed=%u pauses=%u\n", status, (unsigned)s_views.size(), s_saved, s_failed, s_pauses);
		fclose(f);
	}
}

std::vector<std::string> SplitWords(const char* line)
{
	std::vector<std::string> words;
	const char* p = line;
	while (*p)
	{
		while (*p == ' ' || *p == '\t')
			++p;
		if (*p == '\0')
			break;
		const char* start = p;
		while (*p && *p != ' ' && *p != '\t')
			++p;
		words.push_back(std::string(start, p - start));
	}
	return words;
}

bool ParseOnOff(const std::string& word, bool& value)
{
	if (_stricmp(word.c_str(), "on") == 0)
		value = true;
	else if (_stricmp(word.c_str(), "off") == 0)
		value = false;
	else
		return false;
	return true;
}

/// Reads the list. On any error nothing is captured: the log says why and capturelist.done says "error".
bool LoadList()
{
	const char* file = TheGlobalData->m_remasterCaptureList.str();
	s_dir = TheGlobalData->m_remasterCaptureDir.isNotEmpty() ? std::string(TheGlobalData->m_remasterCaptureDir.str()) : FolderOf(file);

	FILE* f = fopen(file, "r");
	if (f == nullptr)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Capture list: cannot open '%s'; nothing is captured", file);
		return false;
	}
	bool ok = true;
	char buffer[2048];
	int lineNumber = 0;
	std::string dirLine;
	while (fgets(buffer, sizeof(buffer), f) != nullptr)
	{
		++lineNumber;
		char* hash = strchr(buffer, '#');
		if (hash != nullptr)
			*hash = '\0';
		size_t length = strlen(buffer);
		while (length > 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r' || buffer[length - 1] == ' ' || buffer[length - 1] == '\t'))
			buffer[--length] = '\0';
		const std::vector<std::string> words = SplitWords(buffer);
		if (words.empty())
			continue;
		const std::string& key = words[0];
		if (_stricmp(key.c_str(), "dir") == 0 && words.size() >= 2)
		{
			// the rest of the line (folders may hold spaces)
			const char* rest = strstr(buffer, key.c_str()) + key.size();
			while (*rest == ' ' || *rest == '\t')
				++rest;
			dirLine = rest;
		}
		else if (_stricmp(key.c_str(), "settle") == 0 && words.size() == 2 && atoi(words[1].c_str()) >= 1 && atoi(words[1].c_str()) <= 100000)
		{
			s_settle = (UnsignedInt)atoi(words[1].c_str());
		}
		else if (_stricmp(key.c_str(), "release") == 0 && words.size() == 2 && atoi(words[1].c_str()) >= 0 && atoi(words[1].c_str()) <= 100000)
		{
			s_release = (UnsignedInt)atoi(words[1].c_str());
		}
		else if (_stricmp(key.c_str(), "restore") == 0 && words.size() == 3)
		{
			bool value = true;
			bool known = ParseOnOff(words[2], value);
			if (known && _stricmp(words[1].c_str(), "camera") == 0)
				s_restoreCamera = value;
			else if (known && _stricmp(words[1].c_str(), "terrain") == 0)
				s_restoreTerrain = value;
			else if (known && _stricmp(words[1].c_str(), "anims") == 0)
				s_restoreAnims = value;
			else if (known && _stricmp(words[1].c_str(), "clock") == 0)
				s_restoreClock = value;
			else
			{
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Capture list: line %d: bad restore line", lineNumber);
				ok = false;
			}
		}
		else if (_stricmp(key.c_str(), "view") == 0 && words.size() >= 3 && (words.size() % 2) == 1)
		{
			CaptureView view;
			view.name = words[1];
			const long frame = strtol(words[2].c_str(), nullptr, 10);
			view.frame = frame > 0 ? (UnsignedInt)frame : 0;
			view.hasDebug = false;
			view.line = lineNumber;
			bool viewOk = view.frame > 0 && view.name.find("..") == std::string::npos && view.name.find(':') == std::string::npos;
			for (size_t i = 3; viewOk && i + 1 < words.size(); i += 2)
			{
				if (_stricmp(words[i].c_str(), "camera") == 0)
					view.camera = words[i + 1] == "-" ? std::string() : words[i + 1];
				else if (_stricmp(words[i].c_str(), "debug") == 0)
				{
					view.debug = words[i + 1];
					view.hasDebug = true;
				}
				else
					viewOk = false;
			}
			if (viewOk)
				s_views.push_back(view);
			else
			{
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Capture list: line %d: bad view line", lineNumber);
				ok = false;
			}
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Capture list: line %d: not understood", lineNumber);
			ok = false;
		}
	}
	fclose(f);

	if (!dirLine.empty())
		s_dir = dirLine;
	MakeFolders(s_dir);
	if (!ok || s_views.empty())
	{
		Log("error: the list '%s' has errors or no views (see the release log); nothing is captured", file);
		return false;
	}
	// views of one frame share one pause; the order of the list is kept within a frame
	std::stable_sort(s_views.begin(), s_views.end(), [](const CaptureView& a, const CaptureView& b) { return a.frame < b.frame; });
	Log("list '%s': %u views, settle %u, release %u, restore camera %s terrain %s anims %s clock %s", file, (unsigned)s_views.size(),
		s_settle, s_release, s_restoreCamera ? "on" : "off", s_restoreTerrain ? "on" : "off", s_restoreAnims ? "on" : "off",
		s_restoreClock ? "on" : "off");
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Capture list: %u views from '%s' (testing aid)", (unsigned)s_views.size(), file);
	return true;
}

/// Upgrade parts boards: where "thing:<ObjectTemplate>[#n],height[,dx,dy]" looks: the n-th (default first) live object of that
/// template (or of any of A|B|C) in the object list, moved by dx, dy; unchanged when there is none (logged). Reads the logic objects only.
void RemasterThingCentre(const char* spec, Coord3D& centre, Real& height)
{
	char name[128] = { 0 };
	Int i = 0;
	while (spec[i] != '\0' && spec[i] != ',' && spec[i] != '#' && i < 127)
	{
		name[i] = spec[i];
		++i;
	}
	Int nth = 1;
	const char* p = spec + i;
	if (*p == '#')
	{
		nth = atoi(p + 1);
		while (*p != '\0' && *p != ',')
			++p;
	}
	Real x = 0.0f, y = 0.0f;
	if (*p == ',')
		sscanf(p + 1, "%f,%f,%f", &height, &x, &y);
	Int seen = 0;
	// ragdolls board: the special name DEADINFANTRY looks at the n-th dying / dead infantry instead (read only)
	const Bool deadInfantry = _stricmp(name, "DEADINFANTRY") == 0 || _stricmp(name, "LASTRAGDOLL") == 0;
	// LIVEINFANTRY<n> (the list format allows no '#'): the n-th one
	const Bool liveInfantry = _strnicmp(name, "LIVEINFANTRY", 12) == 0;
	if (liveInfantry && isdigit((unsigned char)name[12]) != 0)
		nth = atoi(name + 12);
	// ragdolls board: LASTRAGDOLL looks where the most recent ragdoll started (client data, read only); else as DEADINFANTRY
	if (_stricmp(name, "LASTRAGDOLL") == 0 && TheRemasterLastRagdollPos.z > -1.0e8f)
	{
		centre.x = TheRemasterLastRagdollPos.x + x;
		centre.y = TheRemasterLastRagdollPos.y + y;
		Log("camera thing:%s at %.1f,%.1f", name, centre.x, centre.y);
		return;
	}
	// dnlights board: CIVBUILDING<n> looks at the n-th live civilian building (side Civilian, a structure at least 16 high, not a tech
	// building), STREETLAMP<n> at the n-th street lamp (template name with StreetLamp / StreetLight / Lamppost) (read only)
	const Bool civBuilding = _strnicmp(name, "CIVBUILDING", 11) == 0 && isdigit((unsigned char)name[11]) != 0;
	const Bool streetLamp = _strnicmp(name, "STREETLAMP", 10) == 0 && isdigit((unsigned char)name[10]) != 0;
	if (civBuilding || streetLamp)
	{
		nth = atoi(name + (civBuilding ? 11 : 10));
		for (Object* obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject())
		{
			const ThingTemplate* t = obj->getTemplate();
			if (obj->isEffectivelyDead() || t == nullptr)
				continue;
			const char* tn = t->getName().str();
			Bool ok = FALSE;
			if (civBuilding)
				ok = t->isKindOf(KINDOF_STRUCTURE) && !t->isKindOf(KINDOF_TECH_BUILDING) && !t->isKindOf(KINDOF_BRIDGE) && !t->isKindOf(KINDOF_LINEBUILD)
					&& t->getDefaultOwningSide().compareNoCase("Civilian") == 0 && obj->getGeometryInfo().getMaxHeightAbovePosition() >= 16.0f
					&& obj->getGeometryInfo().getMajorRadius() >= 8.0f;
			else
				for (const char* q = tn; *q != 0 && !ok; ++q)
					ok = _strnicmp(q, "StreetLamp", 10) == 0 || _strnicmp(q, "StreetLight", 11) == 0 || _strnicmp(q, "Lamppost", 8) == 0;
			if (!ok || ++seen < nth)
				continue;
			centre.x = obj->getPosition()->x + x;
			centre.y = obj->getPosition()->y + y;
			Log("camera thing:%s #%d at %.1f,%.1f (%s)", name, nth, centre.x, centre.y, tn);
			return;
		}
		Log("camera thing:%s: only %d found; map centre", name, seen);
		return;
	}
	for (Object* obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject())
	{
		// grasstune board: LIVEINFANTRY looks at the n-th live infantry standing in the open (not inside a building or vehicle)
		if (liveInfantry)
		{
			if (obj->isEffectivelyDead() || !obj->isKindOf(KINDOF_INFANTRY) || obj->getContainedBy() != nullptr)
				continue;
			if (++seen < nth)
				continue;
			centre.x = obj->getPosition()->x + x;
			centre.y = obj->getPosition()->y + y;
			Log("camera thing:%s #%d at %.1f,%.1f (%s)", name, nth, centre.x, centre.y, obj->getTemplate() ? obj->getTemplate()->getName().str() : "?");
			return;
		}
		if (deadInfantry)
		{
			if (!obj->isEffectivelyDead() || !obj->isKindOf(KINDOF_INFANTRY))
				continue;
			if (++seen < nth)
				continue;
			centre.x = obj->getPosition()->x + x;
			centre.y = obj->getPosition()->y + y;
			Log("camera thing:%s #%d at %.1f,%.1f (%s)", name, nth, centre.x, centre.y, obj->getTemplate() ? obj->getTemplate()->getName().str() : "?");
			return;
		}
		if (obj->isEffectivelyDead() || obj->getTemplate() == nullptr)
			continue;
		// name may list alternatives: A|B|C (the same unit in several generals' factions)
		const char* tmpl = obj->getTemplate()->getName().str();
		const size_t tlen = strlen(tmpl);
		Bool match = FALSE;
		for (const char* alt = name; *alt != 0 && !match; )
		{
			const char* bar = strchr(alt, '|');
			const size_t len = bar ? (size_t)(bar - alt) : strlen(alt);
			match = len == tlen && _strnicmp(alt, tmpl, len) == 0;
			alt = bar ? bar + 1 : alt + len;
		}
		if (!match)
			continue;
		if (++seen < nth)
			continue;
		centre.x = obj->getPosition()->x + x;
		centre.y = obj->getPosition()->y + y;
		Log("camera thing:%s #%d at %.1f,%.1f", name, nth, centre.x, centre.y);
		return;
	}
	Log("camera thing:%s #%d: no such live object (%d found); map centre", name, nth, seen);
}

/// Where a view looks: the map centre, or spec "x,y,height" / "startN,height[,dx,dy]" (GameEngine.cpp's remasterPauseCentre
/// with the view's own spec). Reads the terrain logic only.
void ViewCentre(const std::string& spec, Coord3D& centre, Real& height)
{
	Region3D extent;
	TheTerrainLogic->getExtent(&extent);
	centre.x = (extent.lo.x + extent.hi.x) * 0.5f;
	centre.y = (extent.lo.y + extent.hi.y) * 0.5f;
	centre.z = 0.0f;
	height = 0.0f;
	if (!spec.empty())
	{
		Int start = 0;
		Real x = 0.0f, y = 0.0f;
		if (_strnicmp(spec.c_str(), "thing:", 6) == 0)
		{
			// upgrade parts boards: thing:<ObjectTemplate>[#n],height[,dx,dy] = the n-th (1 = first) live object of that template
			RemasterThingCentre(spec.c_str() + 6, centre, height);
		}
		else if (sscanf(spec.c_str(), "start%d,%f,%f,%f", &start, &height, &x, &y) >= 1)
		{
			AsciiString name;
			name.format("Player_%d_Start", start);
			if (Waypoint* way = TheTerrainLogic->getWaypointByName(name))
			{
				centre.x = way->getLocation()->x + x;
				centre.y = way->getLocation()->y + y;
			}
		}
		else if (sscanf(spec.c_str(), "%f,%f,%f", &x, &y, &height) >= 2)
		{
			centre.x = x;
			centre.y = y;
		}
	}
}

bool TerrainIsHeightMap()
{
	return TheHeightMap != nullptr && TheTerrainRenderObject == static_cast<BaseHeightMapRenderObjClass*>(TheHeightMap);
}

void SaveTerrain()
{
	s_terrain.valid = FALSE;
	if (TerrainIsHeightMap())
		TheHeightMap->remasterSaveWindow(s_terrain);
}

void RestoreTerrain()
{
	if (!s_terrain.valid || !TerrainIsHeightMap())
		return;
	// GO 2026.12.4 removed RTS3DScene::createLightsIterator; iterate the scene light list directly (as W3DTerrainVisual does)
	RefRenderObjListIterator* lights = W3DDisplay::m_3DScene != nullptr ? NEW RefRenderObjListIterator(W3DDisplay::m_3DScene->getLightList()) : nullptr;
	if (!TheHeightMap->remasterRestoreWindow(s_terrain, lights))
		Log("  note: the terrain window was not put back (its size changed)");
	delete lights;
}

void SaveAnimsOf(RenderObjClass* robj, int depth)
{
	if (robj == nullptr || depth > 8)
		return;
	if (robj->Class_ID() == RenderObjClass::CLASSID_HLOD)
	{
		AnimEntry entry;
		entry.robj = robj;
		robj->Add_Ref();
		static_cast<HLodClass*>(robj)->Remaster_Save_Anim(entry.snap);
		s_anims.push_back(entry);
	}
	const int count = robj->Get_Num_Sub_Objects();
	for (int i = 0; i < count; ++i)
	{
		RenderObjClass* sub = robj->Get_Sub_Object(i);	// adds a reference
		if (sub != nullptr)
		{
			SaveAnimsOf(sub, depth + 1);
			sub->Release_Ref();
		}
	}
}

/// Every animated object of the scene: its animation's time state (read only, apart from the references held).
void SaveAnims()
{
	s_anims.clear();
	if (W3DDisplay::m_3DScene == nullptr)
		return;
	SceneIterator* it = W3DDisplay::m_3DScene->Create_Iterator(false);
	if (it == nullptr)
		return;
	for (it->First(); !it->Is_Done(); it->Next())
		SaveAnimsOf(it->Current_Item(), 0);
	W3DDisplay::m_3DScene->Destroy_Iterator(it);
}

void RestoreAnims()
{
	UnsignedInt restored = 0;
	UnsignedInt kept = 0;
	for (AnimEntry& entry : s_anims)
	{
		// only objects still alive elsewhere (the logic was paused, so none should have gone)
		if (entry.robj->Num_Refs() > 1 && static_cast<HLodClass*>(entry.robj)->Remaster_Restore_Anim(entry.snap))
			++restored;
		else
			++kept;
		entry.robj->Release_Ref();
	}
	if (!s_anims.empty())
		Log("  animations put back: %u of %u (%u not single animations or changed)", restored, (unsigned)s_anims.size(), kept);
	s_anims.clear();
}

/// The renderer's debug view for this picture (the launch's when the view names none).
void ApplyDebugView(const CaptureView& view)
{
	if (!view.hasDebug && !s_debugChanged)
		return;
	const char* name = view.hasDebug ? view.debug.c_str() : TheGlobalData->m_remasterDebugView.str();
	const int result = W3DRemaster_SetDebugViewByName(name);
	if (result <= 0)
		Log("  note: debug view '%s' %s", name, result == 0 ? "is unknown" : "needs the native renderer's extension");
	s_debugChanged = view.hasDebug;
}

void ApplyView(size_t index, bool firstOfPause)
{
	const CaptureView& view = s_views[index];
	if (!firstOfPause)
	{
		// back to the state of the pause, so this view starts where a launch of its own would
		if (s_restoreCamera)
		{
			if (W3DView* w3dView = dynamic_cast<W3DView*>(TheTacticalView))
				w3dView->remasterRestoreCamera(s_camera);
		}
		if (s_restoreTerrain)
			RestoreTerrain();
		TheWritableGlobalData->m_cameraAdjustSpeed = s_cameraAdjustSpeed;
	}
	ApplyDebugView(view);

	// exactly what -remasterPauseAtFrame / -remasterPauseCamera do at the pause (GameEngine.cpp)
	if (TheTacticalView != nullptr && TheTerrainLogic != nullptr)
	{
		Coord3D centre;
		Real height;
		ViewCentre(view.camera, centre, height);
		if (!view.camera.empty())
			TheWritableGlobalData->m_cameraAdjustSpeed = 1000.0f;
		TheTacticalView->lookAt(&centre);
		if (height > 0.0f)
			TheTacticalView->setHeightAboveGround(height);
	}
	s_draws = 0;
	s_viewSaved = false;
}

/// The clock at the pause: the W3D library time and the trees' sway phase (read only).
void SaveClock()
{
	s_clock.valid = true;
	WW3D::Remaster_Get_Time(s_clock.sync, s_clock.previous, s_clock.fractional, s_clock.step);
	s_clock.swayCount = TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->remasterGetTreeSway(s_clock.sway, 16) : 0;
}

/// Resumes the game for a later frame. In a launch that never paused, the update after logic frame N steps the drawables
/// (sway, client update modules) a full step and its draw steps the W3D time and the trees' sway once. Here that draw
/// happened as the first paused draw (the frame pacer still counted the game as running), while the drawables were frozen.
/// The pacer would also count the first update after the resume as halted (it learns the pause state only in the next
/// logic query), so the drawables' step there would be zero. So: the W3D time and the sway are put back as they were at the
/// pause, and the pacer is told at once that the game runs; the first update after the resume then is the update after
/// frame N of a launch that never paused (drawables, W3D time and sway one step each).
void Resume()
{
	if (s_restoreClock && s_clock.valid)
	{
		WW3D::Remaster_Set_Time(s_clock.sync, s_clock.previous, s_clock.fractional, s_clock.step);
		if (TheTerrainRenderObject != nullptr && s_clock.swayCount > 0)
			TheTerrainRenderObject->remasterSetTreeSway(s_clock.sway, s_clock.swayCount);
	}
	s_clock.valid = false;
	TheGameLogic->setGamePaused(FALSE);
	if (s_restoreClock)
		TheFramePacer->setGameHalted(FALSE);
}

/// Before the game resumes for a later frame: everything back as it was at the pause.
void Release()
{
	if (s_restoreAnims)
		RestoreAnims();
	if (s_restoreCamera)
	{
		if (W3DView* w3dView = dynamic_cast<W3DView*>(TheTacticalView))
			w3dView->remasterRestoreCamera(s_camera);
	}
	if (s_restoreTerrain)
		RestoreTerrain();
	TheWritableGlobalData->m_cameraAdjustSpeed = s_cameraAdjustSpeed;
	if (s_debugChanged)
	{
		W3DRemaster_SetDebugViewByName(TheGlobalData->m_remasterDebugView.str());
		s_debugChanged = false;
	}
	s_draws = 0;
}

void SaveCurrentView()
{
	const CaptureView& view = s_views[s_index];
	const std::string pathname = s_dir + "\\" + view.name + ".png";
	const std::string folder = FolderOf(pathname);
	MakeFolders(folder);
	const UnsignedInt frame = TheGameLogic->getFrame();
	const bool ok = W3DRemaster_SaveBackBufferPNG(pathname.c_str());
	if (ok)
		++s_saved;
	else
		++s_failed;
	// camera.txt next to the picture, in the format of the other captures (W3DRemasterRenderTools.cpp, LogCaptureCamera)
	if (TheTacticalView != nullptr)
	{
		const std::string cameraFile = folder + "\\camera.txt";
		if (FILE* f = fopen(cameraFile.c_str(), "a"))
		{
			const Coord3D& pos = TheTacticalView->getPosition();
			const size_t slash = pathname.find_last_of("\\/");
			fprintf(f, "%s frame=%u pos=%.5f,%.5f,%.5f zoom=%.7f pitch=%.7f angle=%.7f height=%.5f settle=%d\n",
				pathname.c_str() + (slash == std::string::npos ? 0 : slash + 1), frame, pos.x, pos.y, pos.z, TheTacticalView->getZoom(),
				TheTacticalView->getPitch(), TheTacticalView->getAngle(), TheTacticalView->getHeightAboveGround(),
				TheGlobalData->m_remasterSettleCamera ? 1 : 0);
			fclose(f);
		}
	}
	Log("view %s frame %u (logic %u) camera %s debug %s draws %u: %s", view.name.c_str(), view.frame, frame,
		view.camera.empty() ? "centre" : view.camera.c_str(), view.hasDebug ? view.debug.c_str() : "-", s_draws, ok ? "saved" : "FAILED");
	FlushLog();	// paused, right after the PNG write (the -remasterPauseAtFrame path writes its PNG at the same point)
	s_viewSaved = true;
}

} // namespace

void W3DRemaster_CaptureListUpdate()
{
	if (s_phase == PHASE_OFF || s_phase == PHASE_DONE)
		return;
	if (s_phase == PHASE_LOAD)
	{
		if (TheGlobalData->m_remasterCaptureList.isEmpty())
		{
			s_phase = PHASE_OFF;
			return;
		}
		if (TheGlobalData->m_remasterPauseAtFrame != 0)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Capture list: not used together with -remasterPauseAtFrame; off");
			s_phase = PHASE_OFF;
			return;
		}
		if (!LoadList())
		{
			WriteDone("error");
			s_phase = PHASE_DONE;
			return;
		}
		s_phase = PHASE_WAIT;
	}
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame())
		return;

	switch (s_phase)
	{
	case PHASE_WAIT:
	{
		const UnsignedInt frame = TheGameLogic->getFrame();
		if (frame < s_views[s_index].frame)
			return;
		// this pause: every view whose frame has been reached (normally exactly the views of this frame)
		s_groupEnd = s_index;
		while (s_groupEnd < s_views.size() && s_views[s_groupEnd].frame <= frame)
			++s_groupEnd;
		++s_pauses;
		Log("pause %u at logic frame %u: views %u..%u", s_pauses, frame, (unsigned)s_index + 1, (unsigned)s_groupEnd);
		TheGameLogic->setGamePaused(TRUE);
		// the state every view of this pause, and the resume, start from (read only)
		s_camera.valid = FALSE;
		if (W3DView* w3dView = dynamic_cast<W3DView*>(TheTacticalView))
			w3dView->remasterSaveCamera(s_camera);
		SaveTerrain();
		s_cameraAdjustSpeed = TheGlobalData->m_cameraAdjustSpeed;
		if (s_groupEnd < s_views.size() && s_restoreAnims)
			SaveAnims();
		if (s_groupEnd < s_views.size())
			SaveClock();
		ApplyView(s_index, true);
		s_phase = PHASE_SETTLE;
		break;
	}
	case PHASE_SETTLE:
		if (!s_viewSaved)
			return;
		++s_index;
		if (s_index < s_groupEnd)
		{
			ApplyView(s_index, false);
		}
		else if (s_index < s_views.size())
		{
			Release();
			if (s_release == 0)
			{
				Resume();
				s_phase = PHASE_WAIT;
			}
			else
			{
				s_phase = PHASE_RELEASE;
			}
		}
		else
		{
			Log("done: %u saved, %u failed, %u pauses", s_saved, s_failed, s_pauses);
			WriteDone(s_failed == 0 ? "ok" : "failed");
			s_phase = PHASE_DONE;	// stays paused; the runner ends the game
		}
		break;
	case PHASE_RELEASE:
		if (s_draws >= s_release)
		{
			Resume();
			s_phase = PHASE_WAIT;
		}
		break;
	default:
		break;
	}
}

void W3DRemaster_CaptureListRendered()
{
	if (s_phase != PHASE_SETTLE && s_phase != PHASE_RELEASE)
		return;
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || !TheGameLogic->isGamePaused())
		return;
	++s_draws;
	if (s_phase == PHASE_SETTLE && !s_viewSaved && s_draws >= s_settle)
		SaveCurrentView();
}
