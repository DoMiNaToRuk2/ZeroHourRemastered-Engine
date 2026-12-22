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

// RemasterAutoTest.h
// 0 Hour Remastered: deterministic headless AI-vs-AI regression harness.
//
// Usage (all switches are startup command-line switches, see CommandLine.cpp):
//   ZeroHourRemastered64.exe -headless -remasterAutoTest <map> [-autoTestSeed <n>] [-autoTestSetupSeed <n>] [-autoTestFrames <N>]
//                       [-autoTestOut <file>] [-autoTestPlayers <n>] [-autoTestReplay <name.rep>] [-autoTestNoReplay]
//   ZeroHourRemastered64.exe -headless -autoTestListMaps [-autoTestOut <file>]
//
// How it works: the harness builds a skirmish slot list in which every player slot is a Hard AI
// (factions and start positions are picked deterministically from the seed and the map name), writes it as the header of
// a replay file with no player commands, and plays that replay back through the engine's existing
// headless replay simulation path (GAME_REPLAY, local player = ReplayObserver). This is the same path the
// engine uses to re-simulate recorded skirmish games, so no GameLogic code has to be touched.
// Every 100 logic frames the engine's own replay/network sync CRC (GameLogic::getCRC) is logged together
// with a few statistics. Afterwards a final replay that also carries those CRCs (MSG_LOGIC_CRC) is written,
// so "-headless -replay AutoTest\<file>.rep" re-verifies the game with the stock CRC mismatch detection.

#pragma once

class RemasterAutoTest
{
public:
	// command line setters (called from CommandLine.cpp during startup parsing)
	static void setMap(const char *mapName);
	static void setSeed(Int seed);
	static void setSetupSeed(Int seed);	///< optional: seed for the faction/start position choice only (default: the game seed)
	static void setFrames(UnsignedInt frames);
	static void setOutFile(const char *path);
	static void setPlayers(Int players);
	static void setReplayName(const char *name);
	static void setNoReplay();
	static void setAILevels(const char *levels);	///< -autoTestAI easy|medium|hard or a comma list per slot (default hard)
	static void setFactions(const char *factions);	///< -autoTestFactions FactionAmerica,FactionChina,... per slot (default: from the seed)
	static void setStatsFile(const char *path);
	static void setOldAISlots(const char *slots);	///< -autoTestOldAI 1 (comma list of slots): those AIs play without the keep-busy change
	static Bool isOldSkirmishAI(Int mpStartIndex);	///< TRUE only in an autotest run for a slot listed in -autoTestOldAI	///< -autoTestStats <file>: per-player build/army log every 30 frames (read only)
	static void setListMaps();

	static Bool isRequested();	///< TRUE if any autotest mode was requested on the command line
	static Int run();						///< runs the requested mode after engine init; returns the process exit code
};
