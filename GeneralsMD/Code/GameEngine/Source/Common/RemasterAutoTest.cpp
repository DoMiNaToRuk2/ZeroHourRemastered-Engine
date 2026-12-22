/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered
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

// RemasterAutoTest.cpp
// 0 Hour Remastered: deterministic headless AI-vs-AI regression harness. See RemasterAutoTest.h.
//
// IMPORTANT: this file only READS simulation state. It never calls anything that changes the game state,
// never consumes the game logic random number generator, and is only active behind its command-line switches.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/RemasterAutoTest.h"
#include "Common/RemasterRules.h"

#include "Common/GameEngine.h"
#include "Common/GlobalData.h"
#include "Common/MultiplayerSettings.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/PlayerTemplate.h"
#include "Common/Recorder.h"
#include "Common/ScoreKeeper.h"
#include "Common/version.h"
#if defined(GENONLINE)
#include "GameNetwork/GenOnline/GenOnlineSlots.h"
#endif
#include "GameClient/MapUtil.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "Common/ThingTemplate.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/DozerAIUpdate.h"
#include "GameLogic/Module/ProductionUpdate.h"
#include "GameNetwork/GameInfo.h"

#include <stdarg.h>
#include "Common/Diagnostic/FpTripwire.h"
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>

namespace
{

// The CRC sampling interval. This is also written as the replay CRC interval ("C=" in the slot list), so the
// engine itself computes its sync CRC exactly on the frames we sample.
const Int AUTOTEST_CRC_INTERVAL = 100;
const UnsignedInt AUTOTEST_DEFAULT_FRAMES = 18000;	// 5 game minutes at 60 Hz logic
const Int AUTOTEST_FORMAT_VERSION = 1;

struct AutoTestConfig
{
	AutoTestConfig() : requested(FALSE), listMaps(FALSE), noReplay(FALSE), seed(1), setupSeed(0), hasSetupSeed(FALSE), frames(AUTOTEST_DEFAULT_FRAMES), players(0) {}

	Bool requested;
	Bool listMaps;
	Bool noReplay;
	std::string map;
	Int seed;
	Int setupSeed;		///< seed for factions/start positions; defaults to 'seed'
	Bool hasSetupSeed;
	UnsignedInt frames;
	Int players;
	std::string outFile;
	std::string replayName;
	std::string aiLevels;		///< "easy", "medium", "hard", "brutal" or a comma list per slot (default: every slot Hard)
	std::string factions;		///< optional comma list of player template names per slot (default: from the seed)
	std::string statsFile;		///< optional per-player build/army log (separate from the CRC log, read only)
	std::string oldAISlots;		///< optional comma list of slots whose skirmish AI runs without the keep-busy change (A/B tests)
};

Int s_oldAIStartPositions[MAX_SLOTS];
Int s_numOldAIStartPositions = 0;

AutoTestConfig s_config;

struct SlotSetup
{
	SlotState state;
	Int templateIndex;
	Int startPos;
	Int color;
};

struct CRCSample
{
	UnsignedInt frame;
	UnsignedInt crc;
};

// Integer hash (lowbias32). Deliberately independent from the game's random number generators.
UnsignedInt mixBits(UnsignedInt x)
{
	x ^= x >> 16;
	x *= 0x7feb352dU;
	x ^= x >> 15;
	x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

UnsignedInt seedHash(Int seed, UnsignedInt salt)
{
	return mixBits(mixBits((UnsignedInt)seed) ^ mixBits(salt * 0x9e3779b9U + 0x632be5abU));
}

std::string normalizeName(const char *s)
{
	std::string out;
	for (; s && *s; ++s)
	{
		char c = *s;
		if (c == '_')
			c = ' ';
		else if (c == '/')
			c = '\\';
		else if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		out += c;
	}
	return out;
}

// "maps\tournament desert\tournament desert.map" -> "tournament desert"
std::string mapLeafName(const AsciiString &key)
{
	std::string s = key.str();
	size_t slash = s.find_last_of("\\/");
	if (slash != std::string::npos)
		s = s.substr(slash + 1);
	size_t dot = s.find_last_of('.');
	if (dot != std::string::npos)
		s = s.substr(0, dot);
	return s;
}

std::string fileSafe(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.size(); ++i)
	{
		char c = s[i];
		Bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
		out += ok ? c : '_';
	}
	return out;
}

const MapMetaData *findAutoTestMap(const std::string &wanted, AsciiString &outKey)
{
	if (!TheMapCache)
		return nullptr;

	const std::string w = normalizeName(wanted.c_str());
	const MapMetaData *best = nullptr;
	for (MapCache::const_iterator it = TheMapCache->begin(); it != TheMapCache->end(); ++it)
	{
		const MapMetaData &md = it->second;
		if (!md.m_isMultiplayer)
			continue;

		AsciiString displayAscii;
		displayAscii.translate(md.m_displayName);

		Bool match = normalizeName(it->first.str()) == w
			|| normalizeName(mapLeafName(it->first).c_str()) == w
			|| normalizeName(displayAscii.str()) == w;
		if (!match)
			continue;

		// Prefer official maps over user maps with the same name.
		if (best == nullptr || (md.m_isOfficial && !best->m_isOfficial))
		{
			best = &md;
			outKey = it->first;
		}
	}
	return best;
}

void collectPlayableTemplates(std::vector<Int> &out)
{
	out.clear();
	for (Int i = 0; i < ThePlayerTemplateStore->getPlayerTemplateCount(); ++i)
	{
		const PlayerTemplate *pt = ThePlayerTemplateStore->getNthPlayerTemplate(i);
		if (!pt || !pt->isPlayableSide())
			continue;
		if (pt->getStartingBuilding().isEmpty())
			continue;
		if (pt->getSide().compareNoCase("Boss") == 0)
			continue;
		out.push_back(i);
	}
}

FILE *openOutFile()
{
	if (s_config.outFile.empty())
		return nullptr;
	FILE *fp = fopen(s_config.outFile.c_str(), "wb");
	if (!fp)
	{
		printf("AUTOTEST ERROR: cannot open output file \"%s\"\n", s_config.outFile.c_str());
		fflush(stdout);
	}
	return fp;
}

// Writes to the output file (if one is open).
void emit(FILE *fp, const char *fmt, ...)
{
	char buf[4096];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	buf[sizeof(buf) - 1] = 0;
	if (fp)
		fputs(buf, fp);
}

// i-th item of a comma separated list (trimmed; the last item repeats for later slots; empty if the list is empty).
std::string listItem(const std::string &list, Int index)
{
	std::vector<std::string> items;
	std::string cur;
	for (size_t k = 0; k <= list.size(); ++k)
	{
		if (k == list.size() || list[k] == ',')
		{
			size_t a = cur.find_first_not_of(" \t");
			size_t b = cur.find_last_not_of(" \t");
			items.push_back(a == std::string::npos ? std::string() : cur.substr(a, b - a + 1));
			cur.clear();
		}
		else
			cur += list[k];
	}
	if (list.empty() || items.empty())
		return std::string();
	return items[index < (Int)items.size() ? index : items.size() - 1];
}

SlotState slotStateFor(Int slot)
{
	const std::string level = normalizeName(listItem(s_config.aiLevels, slot).c_str());
	if (level == "easy")
		return SLOT_EASY_AI;
	if (level == "medium" || level == "normal" || level == "med")
		return SLOT_MED_AI;
	if (level == "brutal")
		return SLOT_REMASTER_BRUTAL_AI;
	return SLOT_BRUTAL_AI;	// "hard" and the default
}

const char *slotStateName(SlotState state)
{
	switch (state)
	{
		case SLOT_EASY_AI: return "Easy";
		case SLOT_MED_AI: return "Medium";
		case SLOT_REMASTER_BRUTAL_AI: return "Brutal";
		default: return "Hard";
	}
}

// ------------------------------------------------------------------------------------------------
// Build/army statistics for the AI tuning work (read only, written to -autoTestStats).
// One line per reported player every STATS_INTERVAL frames:
//   F=<frame> p<i> $<money> S<structures done>/<under construction> A<army units> V<army value> D<dozers>/<busy dozers>
//   H<harvesters> P<factories producing>/<factories> Q<queued production items> B<units built> L<units lost> K<kills> X<buildings lost>
// ------------------------------------------------------------------------------------------------
const UnsignedInt STATS_INTERVAL = 30;

Bool isReportedPlayerForStats(Player *p)
{
	return p && p->getPlayerTemplate() && !p->isPlayerObserver() && p->isPlayableSide();
}

void writeBuildStats(FILE *fp, UnsignedInt frame)
{
	struct Row { Int done, uc, army, value, dozers, busy, harv, producing, factories, queued; };
	Row rows[MAX_PLAYER_COUNT];
	memset(rows, 0, sizeof(rows));
	for (Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject())
	{
		if (obj->isEffectivelyDead())
			continue;
		Player *owner = obj->getControllingPlayer();
		if (!owner)
			continue;
		const Int idx = owner->getPlayerIndex();
		if (idx < 0 || idx >= MAX_PLAYER_COUNT)
			continue;
		Row &r = rows[idx];
		if (obj->isKindOf(KINDOF_STRUCTURE))
		{
			if (obj->getStatusBits().test(OBJECT_STATUS_UNDER_CONSTRUCTION))
				r.uc++;
			else
				r.done++;
			ProductionUpdateInterface *pu = obj->getProductionUpdateInterface();
			if (pu && !obj->getStatusBits().test(OBJECT_STATUS_UNDER_CONSTRUCTION))
			{
				r.factories++;
				const Int n = (Int)pu->getProductionCount();
				if (n > 0)
				{
					r.producing++;
					r.queued += n;
				}
			}
			continue;
		}
		if (!(obj->isKindOf(KINDOF_INFANTRY) || obj->isKindOf(KINDOF_VEHICLE) || obj->isKindOf(KINDOF_AIRCRAFT)))
			continue;
		AIUpdateInterface *ai = obj->getAIUpdateInterface();
		if (obj->isKindOf(KINDOF_DOZER))
		{
			r.dozers++;
			DozerAIInterface *dz = ai ? ai->getDozerAIInterface() : nullptr;
			if (dz && dz->isAnyTaskPending())
				r.busy++;
			continue;
		}
		if (obj->isKindOf(KINDOF_HARVESTER))
		{
			r.harv++;
			continue;
		}
		if (obj->isKindOf(KINDOF_PROJECTILE) || obj->isKindOf(KINDOF_MOB_NEXUS))
			continue;
		r.army++;
		r.value += obj->getTemplate()->friend_getBuildCost();
	}
	for (Int i = 0; i < ThePlayerList->getPlayerCount(); ++i)
	{
		Player *p = ThePlayerList->getNthPlayer(i);
		if (!isReportedPlayerForStats(p))
			continue;
		const Row &r = rows[i];
		ScoreKeeper *sk = p->getScoreKeeper();
		emit(fp, "F=%06u p%d $%u S%d/%d A%d V%d D%d/%d H%d P%d/%d Q%d B%d L%d K%d X%d\n", frame, i, p->getMoney()->countMoney(),
			r.done, r.uc, r.army, r.value, r.dozers, r.busy, r.harv, r.producing, r.factories, r.queued,
			sk->getTotalUnitsBuilt(), sk->getTotalUnitsLost(), sk->getTotalUnitsDestroyed(), sk->getTotalBuildingsLost());
	}
}

Int listMaps()
{
	FILE *fp = openOutFile();
	printf("Multiplayer/skirmish maps known to the map cache:\n");
	for (MapCache::const_iterator it = TheMapCache->begin(); it != TheMapCache->end(); ++it)
	{
		const MapMetaData &md = it->second;
		if (!md.m_isMultiplayer)
			continue;
		AsciiString displayAscii;
		displayAscii.translate(md.m_displayName);
		char line[1024];
		snprintf(line, sizeof(line), "%d\t%s\t%s\t%s\n", md.m_numPlayers, md.m_isOfficial ? "official" : "user",
			mapLeafName(it->first).c_str(), displayAscii.str());
		line[sizeof(line) - 1] = 0;
		fputs(line, stdout);
		if (fp)
			fputs(line, fp);
	}
	fflush(stdout);
	if (fp)
		fclose(fp);
	return 0;
}

// ------------------------------------------------------------------------------------------------
// Replay file writing. The layout matches RecorderClass::startRecording / writeToFile exactly.
// ------------------------------------------------------------------------------------------------
class ReplayWriter
{
public:
	ReplayWriter() : m_fp(nullptr) {}
	~ReplayWriter() { close(); }

	Bool open(const AsciiString &fullPath)
	{
		m_fp = fopen(fullPath.str(), "wb");
		return m_fp != nullptr;
	}
	void close()
	{
		if (m_fp)
			fclose(m_fp);
		m_fp = nullptr;
	}
	void raw(const void *data, size_t size) { fwrite(data, 1, size, m_fp); }
	void wide(const WideChar *s)
	{
		for (; s && *s; ++s)
			raw(s, sizeof(WideChar));
		WideChar zero = 0;
		raw(&zero, sizeof(zero));
	}
	void ascii(const char *s) { raw(s, strlen(s) + 1); }

	void header(UnsignedInt frameCount, const UnicodeString &replayName, const AsciiString &slotList, Int localIndex, Int maxFPS)
	{
		raw("GENREP", 6);
		int32_t t = 0;
		raw(&t, sizeof(t));	// start time
		raw(&t, sizeof(t));	// end time
		raw(&frameCount, sizeof(frameCount));
		Bool flag = FALSE;
		raw(&flag, sizeof(flag));	// desync
		raw(&flag, sizeof(flag));	// quit early
#if defined(GENONLINE)
		// "GENREP" is Generals Online's 8 slot replay layout: exactly 8 disconnect flags (MAX_SLOTS is 12 there).
		for (Int i = 0; i < GENONLINE_RETAIL_SLOTS; ++i)
#else
		for (Int i = 0; i < MAX_SLOTS; ++i)
#endif
			raw(&flag, sizeof(flag));	// player disconnects
		wide(replayName.str());

		// Fixed date so that two runs of the same build produce byte-identical replay files.
		SYSTEMTIME st;
		memset(&st, 0, sizeof(st));
		st.wYear = 2026;
		st.wMonth = 1;
		st.wDay = 1;
		raw(&st, sizeof(st));

		wide(TheVersion->getUnicodeVersion().str());
		wide(TheVersion->getUnicodeBuildTime().str());
		UnsignedInt versionNumber = TheVersion->getVersionNumber();
		raw(&versionNumber, sizeof(versionNumber));
		raw(&TheGlobalData->m_exeCRC, sizeof(TheGlobalData->m_exeCRC));
		raw(&TheGlobalData->m_iniCRC, sizeof(TheGlobalData->m_iniCRC));

		ascii(slotList.str());
		AsciiString local;
		local.format("%d", localIndex);
		ascii(local.str());

		Int difficulty = DIFFICULTY_NORMAL;	// what the skirmish menu sends
		Int gameMode = GAME_SKIRMISH;
		Int rankPoints = 0;
		raw(&difficulty, sizeof(difficulty));
		raw(&gameMode, sizeof(gameMode));
		raw(&rankPoints, sizeof(rankPoints));
		raw(&maxFPS, sizeof(maxFPS));
	}

	void crcMessage(UnsignedInt frame, UnsignedInt crc)
	{
		raw(&frame, sizeof(frame));
		GameMessage::Type type = GameMessage::MSG_LOGIC_CRC;
		raw(&type, sizeof(type));
		Int playerIndex = 0;
		raw(&playerIndex, sizeof(playerIndex));
		UnsignedByte numTypes = 2;
		raw(&numTypes, sizeof(numTypes));
		UnsignedByte b;
		b = (UnsignedByte)ARGUMENTDATATYPE_INTEGER; raw(&b, 1);
		b = 1; raw(&b, 1);
		b = (UnsignedByte)ARGUMENTDATATYPE_BOOLEAN; raw(&b, 1);
		b = 1; raw(&b, 1);
		GameMessageArgumentType arg;
		arg.integer = (Int)crc;
		raw(&arg.integer, sizeof(arg.integer));
		arg.boolean = FALSE;	// "isPlayback" = FALSE: this is a recorded CRC that playback compares against
		raw(&arg.boolean, sizeof(arg.boolean));
	}

	void endMessage(UnsignedInt frame)
	{
		raw(&frame, sizeof(frame));
		GameMessage::Type type = GameMessage::MSG_CLEAR_GAME_DATA;
		raw(&type, sizeof(type));
		Int playerIndex = 0;
		raw(&playerIndex, sizeof(playerIndex));
		UnsignedByte numTypes = 0;
		raw(&numTypes, sizeof(numTypes));
	}

private:
	FILE *m_fp;
};

AsciiString replayFullPath(const AsciiString &relative)
{
	AsciiString full = RecorderClass::getReplayDir();
	full.concat(relative);
	return full;
}

Bool writeReplay(const AsciiString &relative, UnsignedInt frames, const UnicodeString &name, const AsciiString &slotList,
	const std::vector<CRCSample> *crcs)
{
	ReplayWriter w;
	if (!w.open(replayFullPath(relative)))
		return FALSE;
	// 0 Hour Remastered (rules switch): an autotest is a skirmish with no humans: AI keep-busy on, the mine fix only with
	// -remasterMineFix on (Options.ini is not read here), all off with -remasterRules original. Recorded like a real replay.
	Int rulesFlags = RemasterRules::FLAG_KEEP_BUSY;
	if (RemasterRules::wantsMineFixFromCommandLine())
		rulesFlags |= RemasterRules::FLAG_MINE_FIX;
	if (RemasterRules::isForcedOriginal())
		rulesFlags = RemasterRules::FLAGS_ORIGINAL;
	UnicodeString markedName = name;
	RemasterRules::appendReplayMarker(markedName, rulesFlags);
	w.header(frames, markedName, slotList, -1, 60);
	if (crcs)
	{
		// Like a real recording: the CRC computed on frame f reaches the command list (and the replay) on frame f+1.
		for (size_t i = 0; i < crcs->size(); ++i)
		{
			if ((*crcs)[i].frame + 1 < frames)
				w.crcMessage((*crcs)[i].frame + 1, (*crcs)[i].crc);
		}
	}
	// The playback ends once this last command has been read (end of file), i.e. on frame 'frames'.
	w.endMessage(frames);
	w.close();
	return TRUE;
}

// ------------------------------------------------------------------------------------------------
// Statistics (read only).
// ------------------------------------------------------------------------------------------------
struct PlayerStats
{
	Int units;
	Int structures;
};

Bool isReportedPlayer(Player *p)
{
	return p && p->getPlayerTemplate() && !p->isPlayerObserver() && p->isPlayableSide();
}

void writeSample(FILE *fp, UnsignedInt frame, UnsignedInt crc)
{
	PlayerStats stats[MAX_PLAYER_COUNT];
	memset(stats, 0, sizeof(stats));
	Int objects = 0;
	for (Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject())
	{
		++objects;
		if (obj->isEffectivelyDead())
			continue;
		Player *owner = obj->getControllingPlayer();
		if (!owner)
			continue;
		Int idx = owner->getPlayerIndex();
		if (idx < 0 || idx >= MAX_PLAYER_COUNT)
			continue;
		if (obj->isKindOf(KINDOF_STRUCTURE))
			stats[idx].structures++;
		else if (obj->isKindOf(KINDOF_INFANTRY) || obj->isKindOf(KINDOF_VEHICLE) || obj->isKindOf(KINDOF_AIRCRAFT))
			stats[idx].units++;
	}

	char line[4096];
	Int len = snprintf(line, sizeof(line), "F=%06u CRC=%08X OBJ=%d", frame, crc, objects);
	for (Int i = 0; i < ThePlayerList->getPlayerCount() && len > 0 && len < (Int)sizeof(line); ++i)
	{
		Player *p = ThePlayerList->getNthPlayer(i);
		if (!isReportedPlayer(p))
			continue;
		ScoreKeeper *sk = p->getScoreKeeper();
		len += snprintf(line + len, sizeof(line) - len, " | p%d $%u U%d S%d built=%d lost=%d killed=%d blost=%d",
			i, p->getMoney()->countMoney(), stats[i].units, stats[i].structures,
			sk->getTotalUnitsBuilt(), sk->getTotalUnitsLost(), sk->getTotalUnitsDestroyed(), sk->getTotalBuildingsLost());
	}
	line[sizeof(line) - 1] = 0;
	emit(fp, "%s\n", line);
	if (fp)
		fflush(fp);	// keep the log useful if the process crashes
}

Int runAutoTest()
{
	if (!TheGlobalData->m_headless)
	{
		printf("AUTOTEST ERROR: -remasterAutoTest requires -headless\n");
		fflush(stdout);
		return 2;
	}
	if (s_config.map.empty())
	{
		printf("AUTOTEST ERROR: no map given (-remasterAutoTest <map>)\n");
		fflush(stdout);
		return 2;
	}
	if (s_config.frames == 0)
	{
		printf("AUTOTEST ERROR: -autoTestFrames must be > 0\n");
		fflush(stdout);
		return 2;
	}

	AsciiString mapKey;
	const MapMetaData *md = findAutoTestMap(s_config.map, mapKey);
	if (!md)
	{
		printf("AUTOTEST ERROR: map \"%s\" not found (use -autoTestListMaps)\n", s_config.map.c_str());
		fflush(stdout);
		return 3;
	}

	Int numPlayers = md->m_numPlayers;
	if (s_config.players > 0 && s_config.players < numPlayers)
		numPlayers = s_config.players;
	if (numPlayers > MAX_SLOTS)
		numPlayers = MAX_SLOTS;
	if (numPlayers < 2)
	{
		printf("AUTOTEST ERROR: map \"%s\" has fewer than 2 start positions\n", mapKey.str());
		fflush(stdout);
		return 3;
	}

	std::vector<Int> templates;
	collectPlayableTemplates(templates);
	if (templates.empty())
	{
		printf("AUTOTEST ERROR: no playable factions found\n");
		fflush(stdout);
		return 3;
	}

	// ---- Deterministic slot setup from the seed (never touches the game RNG)
	// The map name is mixed in so that a suite of maps x seeds covers different faction match-ups per map.
	const Int setupSeed = s_config.hasSetupSeed ? s_config.setupSeed : s_config.seed;
	UnsignedInt mapSalt = 2166136261U;	// FNV-1a of the map's file name
	{
		const std::string leaf = normalizeName(mapLeafName(mapKey).c_str());
		for (size_t i = 0; i < leaf.size(); ++i)
			mapSalt = (mapSalt ^ (UnsignedByte)leaf[i]) * 16777619U;
	}
	std::vector<Int> startPositions;
	for (Int i = 0; i < md->m_numPlayers; ++i)
		startPositions.push_back(i);
	for (Int i = (Int)startPositions.size() - 1; i > 0; --i)
	{
		Int j = (Int)(seedHash(setupSeed, mapSalt + 1000 + i) % (UnsignedInt)(i + 1));
		Int tmp = startPositions[i];
		startPositions[i] = startPositions[j];
		startPositions[j] = tmp;
	}

	const Int numColors = TheMultiplayerSettings ? TheMultiplayerSettings->getNumColors() : MAX_SLOTS;
	ReplayGameInfo gameInfo;
	gameInfo.reset();
	gameInfo.setMap(mapKey);
	gameInfo.setMapCRC(md->m_CRC);
	gameInfo.setMapSize(md->m_filesize);
	gameInfo.setSeed(s_config.seed);
	gameInfo.setCRCInterval(AUTOTEST_CRC_INTERVAL);
	gameInfo.setStartingCash(TheGlobalData->m_defaultStartingCash);
	gameInfo.setSuperweaponRestriction(0);

	std::vector<SlotSetup> setups;
	for (Int i = 0; i < MAX_SLOTS; ++i)
	{
		GameSlot slot;
		if (i < numPlayers)
		{
			SlotSetup s;
			s.templateIndex = templates[seedHash(setupSeed, mapSalt + 100 + i) % (UnsignedInt)templates.size()];
			const std::string wantedFaction = listItem(s_config.factions, i);
			if (!wantedFaction.empty())
			{
				for (Int t = 0; t < ThePlayerTemplateStore->getPlayerTemplateCount(); ++t)
				{
					const PlayerTemplate *pt = ThePlayerTemplateStore->getNthPlayerTemplate(t);
					if (pt && normalizeName(pt->getName().str()) == normalizeName(wantedFaction.c_str()))
						s.templateIndex = t;
				}
			}
			s.state = slotStateFor(i);
			s.startPos = startPositions[i];
			s.color = i % numColors;
			setups.push_back(s);

			slot.setState(s.state);
			slot.setPlayerTemplate(s.templateIndex);
			slot.setStartPos(s.startPos);
			slot.setColor(s.color);
			slot.setTeamNumber(-1);	// free for all
		}
		else
		{
			slot.setState(SLOT_CLOSED);
		}
		gameInfo.setSlot(i, slot);
	}
	const AsciiString slotList = GameInfoToAsciiString(&gameInfo);

	// A/B tests of the skirmish AI change: these slots play the old (retail/GO) team selection.
	s_numOldAIStartPositions = 0;
	{
		std::string cur;
		for (size_t k = 0; k <= s_config.oldAISlots.size(); ++k)
		{
			if (k < s_config.oldAISlots.size() && s_config.oldAISlots[k] != ',')
			{
				cur += s_config.oldAISlots[k];
				continue;
			}
			const Int slot = cur.empty() ? -1 : atoi(cur.c_str());
			cur.clear();
			if (slot >= 0 && slot < (Int)setups.size() && s_numOldAIStartPositions < MAX_SLOTS)
				s_oldAIStartPositions[s_numOldAIStartPositions++] = setups[slot].startPos;
		}
	}

	// ---- Output header
	FILE *fp = openOutFile();
	if (!s_config.outFile.empty() && !fp)
		return 2;

	emit(fp, "# Zero Hour Remastered autotest (format %d)\n", AUTOTEST_FORMAT_VERSION);
	emit(fp, "map=%s\n", mapKey.str());
	emit(fp, "mapCRC=%08X\n", md->m_CRC);
	emit(fp, "seed=%d\n", s_config.seed);
	emit(fp, "setupSeed=%d\n", setupSeed);
	emit(fp, "frames=%u\n", s_config.frames);
	emit(fp, "crcInterval=%d\n", AUTOTEST_CRC_INTERVAL);
	emit(fp, "players=%d\n", numPlayers);
	for (size_t i = 0; i < setups.size(); ++i)
	{
		const PlayerTemplate *pt = ThePlayerTemplateStore->getNthPlayerTemplate(setups[i].templateIndex);
		emit(fp, "slot%d=%sAI faction=%s start=%d color=%d\n", (Int)i, slotStateName(setups[i].state), pt ? pt->getName().str() : "?", setups[i].startPos, setups[i].color);
	}
	emit(fp, "slotList=%s\n", slotList.str());
	emit(fp, "# rules: %s%s\n", RemasterRules::isForcedOriginal() ? "forced original (-remasterRules original)" : "keep-busy on",
		(!RemasterRules::isForcedOriginal() && RemasterRules::wantsMineFixFromCommandLine()) ? ", mine fix on" : ", mine fix off");
	emit(fp, "# F=frame CRC=GameLogic sync CRC of that frame OBJ=object count | pN $money U=units S=structures built/lost/killed=units, blost=buildings lost\n");

	printf("AUTOTEST: map=%s seed=%d setupSeed=%d frames=%u players=%d\n", mapKey.str(), s_config.seed, setupSeed, s_config.frames, numPlayers);
	fflush(stdout);

	// ---- Phase 1: replay with the slot list and an end marker only
	AsciiString replayDir = RecorderClass::getReplayDir();
	CreateDirectoryA(replayDir.str(), nullptr);
	AsciiString autoTestDir = replayDir;
	autoTestDir.concat("AutoTest");
	CreateDirectoryA(autoTestDir.str(), nullptr);

	AsciiString tempReplay;
	tempReplay.format("AutoTest\\_running_%u.rep", (UnsignedInt)GetCurrentProcessId());

	UnicodeString replayTitle;
	{
		UnicodeString mapW;
		mapW.translate(AsciiString(mapLeafName(mapKey).c_str()));
		replayTitle.format(L"AutoTest %s seed %d", mapW.str(), s_config.seed);
	}

	if (!writeReplay(tempReplay, s_config.frames, replayTitle, slotList, nullptr))
	{
		printf("AUTOTEST ERROR: cannot write replay \"%s\"\n", replayFullPath(tempReplay).str());
		fflush(stdout);
		if (fp)
			fclose(fp);
		return 4;
	}

	const DWORD startMs = GetTickCount();
	if (!TheRecorder->simulateReplay(tempReplay))
	{
		printf("AUTOTEST ERROR: the engine refused to start the game\n");
		fflush(stdout);
		DeleteFileA(replayFullPath(tempReplay).str());
		if (fp)
			fclose(fp);
		return 4;
	}

	FILE *statsFp = nullptr;
	if (!s_config.statsFile.empty())
	{
		statsFp = fopen(s_config.statsFile.c_str(), "wb");
		if (statsFp)
		{
			emit(statsFp, "# Zero Hour Remastered autotest build stats\nmap=%s\nseed=%d\n", mapKey.str(), s_config.seed);
			for (size_t i = 0; i < setups.size(); ++i)
			{
				const PlayerTemplate *pt = ThePlayerTemplateStore->getNthPlayerTemplate(setups[i].templateIndex);
				Bool oldAI = FALSE;
				for (Int k = 0; k < s_numOldAIStartPositions; ++k)
					oldAI = oldAI || s_oldAIStartPositions[k] == setups[i].startPos;
				emit(statsFp, "slot%d=%sAI%s faction=%s start=%d\n", (Int)i, slotStateName(setups[i].state), oldAI ? "(old)" : "", pt ? pt->getName().str() : "?", setups[i].startPos);
			}
		}
	}

	// ---- Simulation loop (identical to ReplaySimulation's headless loop, plus read-only sampling)
	std::vector<CRCSample> samples;
	Int stalledUpdates = 0;
	Int result = 0;
	const UnsignedInt progressInterval = 6000;
	while (TheRecorder->isPlaybackInProgress())
	{
		const UnsignedInt before = TheGameLogic->getFrame();
		FpTripwire::beforeLogicUpdate();
		TheGameLogic->UPDATE();
		FpTripwire::afterLogicUpdate(TheGameLogic->getFrame());
		const UnsignedInt after = TheGameLogic->getFrame();

		// The first update only processes MSG_NEW_GAME, the second one loads the map and runs frame 0.
		if (after == before + 1)
		{
			stalledUpdates = 0;
			if (statsFp && before % STATS_INTERVAL == 0)
			{
				if (before == 0)
				{
					for (Int i = 0; i < ThePlayerList->getPlayerCount(); ++i)
					{
						Player *p = ThePlayerList->getNthPlayer(i);
						if (isReportedPlayerForStats(p))
							emit(statsFp, "player p%d side=%s\n", i, p->getSide().str());
					}
				}
				writeBuildStats(statsFp, before);
			}
			if (before % AUTOTEST_CRC_INTERVAL == 0)
			{
				CRCSample s;
				s.frame = before;
				s.crc = TheGameLogic->getCRC(CRC_CACHED);	// computed by the engine itself on this frame
				samples.push_back(s);
				writeSample(fp, s.frame, s.crc);
			}
			if (before != 0 && before % progressInterval == 0)
			{
				printf("AUTOTEST: frame %u/%u (%u ms)\n", before, s_config.frames, (UnsignedInt)(GetTickCount() - startMs));
				fflush(stdout);
			}
		}
		else if (++stalledUpdates > 1000)
		{
			printf("AUTOTEST ERROR: the logic frame did not advance (stuck at %u)\n", after);
			fflush(stdout);
			result = 5;
			break;
		}
		if (after > s_config.frames + 1)
			break;
	}
	const UnsignedInt endFrame = TheGameLogic->getFrame();
	const DWORD elapsedMs = GetTickCount() - startMs;
	if (statsFp)
	{
		emit(statsFp, "END frame=%u\n", endFrame);
		fclose(statsFp);
	}

	if (TheRecorder->isPlaybackInProgress())
		TheRecorder->stopPlayback();	// only reached on errors; closes the replay file
	DeleteFileA(replayFullPath(tempReplay).str());

	if (result == 0 && endFrame < s_config.frames)
	{
		printf("AUTOTEST ERROR: the game ended at frame %u before %u frames were simulated\n", endFrame, s_config.frames);
		fflush(stdout);
		result = 5;
	}
	if (result == 0 && samples.empty())
		result = 5;

	UnsignedInt combined = 0;
	for (size_t i = 0; i < samples.size(); ++i)
		combined = mixBits(combined ^ samples[i].crc) + (UnsignedInt)i;
	emit(fp, "END frames=%u samples=%u lastCRC=%08X combined=%08X result=%d\n", s_config.frames, (UnsignedInt)samples.size(),
		samples.empty() ? 0 : samples.back().crc, combined, result);
	if (fp)
		fclose(fp);

	// ---- Phase 2: final replay that carries the CRCs, so -replay re-verifies it with the stock mismatch check
	if (result == 0 && !s_config.noReplay)
	{
		AsciiString finalReplay;
		if (!s_config.replayName.empty())
			finalReplay = s_config.replayName.c_str();
		else if (setupSeed != s_config.seed)
			finalReplay.format("AutoTest\\AutoTest_%s_s%d_setup%d_f%u.rep", fileSafe(mapLeafName(mapKey)).c_str(), s_config.seed, setupSeed, s_config.frames);
		else
			finalReplay.format("AutoTest\\AutoTest_%s_s%d_f%u.rep", fileSafe(mapLeafName(mapKey)).c_str(), s_config.seed, s_config.frames);
		if (writeReplay(finalReplay, s_config.frames, replayTitle, slotList, &samples))
			printf("AUTOTEST: replay written to %s\n", replayFullPath(finalReplay).str());
		else
			printf("AUTOTEST WARNING: cannot write replay %s\n", replayFullPath(finalReplay).str());
	}

	printf("AUTOTEST %s: %u frames, %u CRC samples, last CRC %08X, combined %08X, wall %u ms\n",
		result == 0 ? "DONE" : "FAILED", endFrame, (UnsignedInt)samples.size(), samples.empty() ? 0 : samples.back().crc, combined,
		(UnsignedInt)elapsedMs);
	fflush(stdout);
	return result;
}

} // namespace

void RemasterAutoTest::setMap(const char *mapName) { s_config.requested = TRUE; s_config.map = mapName ? mapName : ""; }
void RemasterAutoTest::setSeed(Int seed) { s_config.seed = seed; }
void RemasterAutoTest::setSetupSeed(Int seed) { s_config.setupSeed = seed; s_config.hasSetupSeed = TRUE; }
void RemasterAutoTest::setFrames(UnsignedInt frames) { s_config.frames = frames; }
void RemasterAutoTest::setOutFile(const char *path) { s_config.outFile = path ? path : ""; }
void RemasterAutoTest::setPlayers(Int players) { s_config.players = players; }
void RemasterAutoTest::setReplayName(const char *name) { s_config.replayName = name ? name : ""; }
void RemasterAutoTest::setAILevels(const char *levels) { s_config.aiLevels = levels ? levels : ""; }
void RemasterAutoTest::setFactions(const char *factions) { s_config.factions = factions ? factions : ""; }
void RemasterAutoTest::setOldAISlots(const char *slots) { s_config.oldAISlots = slots ? slots : ""; }
Bool RemasterAutoTest::isOldSkirmishAI(Int mpStartIndex)
{
	for (Int k = 0; k < s_numOldAIStartPositions; ++k)
		if (s_oldAIStartPositions[k] == mpStartIndex)
			return TRUE;
	return FALSE;
}
void RemasterAutoTest::setStatsFile(const char *path) { s_config.statsFile = path ? path : ""; }
void RemasterAutoTest::setNoReplay() { s_config.noReplay = TRUE; }
void RemasterAutoTest::setListMaps() { s_config.listMaps = TRUE; }

Bool RemasterAutoTest::isRequested()
{
	return s_config.requested || s_config.listMaps;
}

Int RemasterAutoTest::run()
{
	if (s_config.listMaps)
		return listMaps();
	return runAutoTest();
}
