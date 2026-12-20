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

// RemasterRules.h
// 0 Hour Remastered: the "rules" of one match - which of our result-changing extras are active.
//
// Online games only stay in sync when every player's game computes exactly the same results, so our two extras that
// change results are decided ONCE per match, before the first logic frame, only from data that every player, every
// replay and every save game has:
//   - mine fix (DockUpdate::computeApproachPosition): own/allied mines no longer block a dock's wait spots.
//     DEFAULT OFF. Only in a single-player skirmish (no network, at most one human slot) and only when this PC asked for
//     it (Options.ini RemasterMineFix = yes, or -remasterMineFix on). Never in LAN / online / campaign / challenge.
//   - skirmish AI keep-busy (AISkirmishPlayer::selectTeamToBuild): ON when the match has at most one human slot, or
//     has a Brutal slot (a lobby with a Brutal slot only ever holds 0 Hour Remastered players), else OFF.
// "Original rules" = both off = Generals Online's code paths exactly.
//
// The decided flags are written into every replay this exe records (a marker at the end of the replay's name text,
// which every game version reads and ignores) and into skirmish save games (SkirmishGameInfo version 5), and a replay or
// save game is played back with its recorded flags. Replays and saves without the marker were made by older builds,
// which had both extras on everywhere: they keep playing exactly as before (FLAGS_LEGACY).
// Testing aid: -remasterRules original forces original rules for this run (tests only; never use it in a LAN game).

#pragma once

class GameInfo;
class UnicodeString;

class RemasterRules
{
public:
	enum
	{
		FLAG_MINE_FIX = 0x1,
		FLAG_KEEP_BUSY = 0x2,
		FLAGS_ORIGINAL = 0,
		FLAGS_LEGACY = FLAG_MINE_FIX | FLAG_KEEP_BUSY,	///< replays/saves made before the switch existed
		FLAGS_UNKNOWN = -1
	};

	// ---- per PC (never decides a match on its own)
	static void setOptionMineFix(Bool on);					///< Options.ini RemasterMineFix (read at startup)
	static void setCommandLineMineFix(Int onOff);		///< -remasterMineFix on|off (1/0), overrides Options.ini
	static void setCommandLineOriginal(Bool original);	///< -remasterRules original (testing aid)
	static Bool isForcedOriginal();
	static Bool wantsMineFix();										///< this PC's skirmish preference (command line, else Options.ini)
	static Bool wantsMineFixFromCommandLine();			///< the autotest harness uses only the command line

	// ---- the flags of a match that starts now on this PC (not a replay, not a save game)
	static Int computeFreshFlags(const GameInfo *game, Bool network, Bool skirmish, Bool preferMineFix);

	// ---- recorded flags (FLAGS_UNKNOWN = the replay/save has none = made by an older build)
	static void setPlaybackFlags(Int flags);
	static void setLoadedSaveFlags(Int flags);

	// ---- the match: decided once in GameLogic::tryStartNewGame (via LocalApiLiveMatchLoading), before any object exists
	static void decideForMatch(const GameInfo *game, Bool loadingSaveGame);
	static Int matchFlags() { return s_matchFlags; }
	static Bool mineFix() { return (s_matchFlags & FLAG_MINE_FIX) != 0; }
	static Bool keepBusy() { return (s_matchFlags & FLAG_KEEP_BUSY) != 0; }

	// ---- replay marker in the replay's name text: "<name> [ZHR rules N]"
	static void appendReplayMarker(UnicodeString &replayName, Int flags);
	static Int parseReplayMarker(const UnicodeString &replayName);	///< FLAGS_UNKNOWN when there is none

	static const char *describe(Int flags);

private:
	static Int s_matchFlags;
};
