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

// RemasterRules.cpp - see RemasterRules.h. Client-side bookkeeping only: no random numbers, nothing in the CRC.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/RemasterRules.h"

#include "Common/Recorder.h"
#include "GameNetwork/GameInfo.h"
#include "GameNetwork/NetworkDefs.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog, the release log

#include <wchar.h>

Int RemasterRules::s_matchFlags = RemasterRules::FLAGS_ORIGINAL;

static Bool s_optionMineFix = FALSE;		// Options.ini RemasterMineFix
static Int s_cmdMineFix = -1;						// -remasterMineFix on|off, -1 = not given
static Bool s_forcedOriginal = FALSE;		// -remasterRules original
static Int s_playbackFlags = RemasterRules::FLAGS_UNKNOWN;
static Int s_loadedSaveFlags = RemasterRules::FLAGS_UNKNOWN;

static const WideChar s_markerPrefix[] = L" [ZHR rules ";

void RemasterRules::setOptionMineFix(Bool on) { s_optionMineFix = on; }
void RemasterRules::setCommandLineMineFix(Int onOff) { s_cmdMineFix = onOff ? 1 : 0; }
void RemasterRules::setCommandLineOriginal(Bool original) { s_forcedOriginal = original; }
Bool RemasterRules::isForcedOriginal() { return s_forcedOriginal; }
Bool RemasterRules::wantsMineFix() { return s_cmdMineFix >= 0 ? (s_cmdMineFix == 1) : s_optionMineFix; }
Bool RemasterRules::wantsMineFixFromCommandLine() { return s_cmdMineFix == 1; }
void RemasterRules::setPlaybackFlags(Int flags) { s_playbackFlags = flags; }
void RemasterRules::setLoadedSaveFlags(Int flags) { s_loadedSaveFlags = flags; }

// ------------------------------------------------------------------------------------------------
// Only from the slot list (the same on every player's PC and in the replay header) and, for a single-player skirmish
// with nobody to stay in sync with, this PC's own preference (which is then recorded).
// ------------------------------------------------------------------------------------------------
Int RemasterRules::computeFreshFlags(const GameInfo *game, Bool network, Bool skirmish, Bool preferMineFix)
{
	Int humans = 0;
	Bool brutal = FALSE;
	if (game)
	{
		for (Int i = 0; i < game->getSlotCount(); ++i)
		{
			const GameSlot *slot = game->getConstSlot(i);
			if (slot == nullptr)
				continue;
			if (slot->isHuman())
				++humans;
			if (slot->getState() == SLOT_REMASTER_BRUTAL_AI)
				brutal = TRUE;
		}
	}
	Int flags = FLAGS_ORIGINAL;
	// Keep-busy: as before in every game with at most one human; a Brutal lobby can only hold 0 Hour Remastered players
	// (no other game knows the Brutal slot), so Brutal games keep it in LAN too (the Brutal AI was tuned with it).
	if (humans <= 1 || brutal)
		flags |= FLAG_KEEP_BUSY;
	// Mine fix: a single-player skirmish only, and only when asked for.
	if (preferMineFix && !network && skirmish && game != nullptr && humans <= 1)
		flags |= FLAG_MINE_FIX;
	if (s_forcedOriginal)
		flags = FLAGS_ORIGINAL;
	return flags;
}

// ------------------------------------------------------------------------------------------------
void RemasterRules::decideForMatch(const GameInfo *game, Bool loadingSaveGame)
{
	Int flags;
	const char *source;
	if (TheRecorder && TheRecorder->isPlaybackMode())
	{
		if (s_playbackFlags == FLAGS_UNKNOWN)
		{
			flags = FLAGS_LEGACY;
			source = "replay without a rules marker (older build: both extras were on)";
		}
		else
		{
			flags = s_playbackFlags;
			source = "replay marker";
		}
	}
	else if (loadingSaveGame && game != nullptr && game == TheSkirmishGameInfo)
	{
		if (s_loadedSaveFlags == FLAGS_UNKNOWN)
		{
			flags = FLAGS_LEGACY;
			source = "skirmish save game from an older build (both extras were on)";
		}
		else
		{
			flags = s_loadedSaveFlags;
			source = "skirmish save game";
		}
	}
	else
	{
		const Bool skirmish = game != nullptr && game == TheSkirmishGameInfo;
		flags = computeFreshFlags(game, TheNetwork != nullptr, skirmish, wantsMineFix());
		source = TheNetwork != nullptr ? "network game slot list" : (skirmish ? "skirmish slot list and this PC's mine fix setting" : "no skirmish slots");
	}
	s_loadedSaveFlags = FLAGS_UNKNOWN;	// used once
	if (s_forcedOriginal)
	{
		flags = FLAGS_ORIGINAL;
		source = "-remasterRules original (testing aid)";
	}
	s_matchFlags = flags;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "[Remaster] Match rules: %s (from %s)", describe(flags), source);
}

const char *RemasterRules::describe(Int flags)
{
	switch (flags & FLAGS_LEGACY)
	{
		case FLAGS_ORIGINAL: return "original rules (mine fix off, AI keep-busy off)";
		case FLAG_KEEP_BUSY: return "mine fix off, AI keep-busy on";
		case FLAG_MINE_FIX: return "mine fix on, AI keep-busy off";
		default: return "mine fix on, AI keep-busy on";
	}
}

// ------------------------------------------------------------------------------------------------
void RemasterRules::appendReplayMarker(UnicodeString &replayName, Int flags)
{
	UnicodeString marker;
	marker.format(L"%s%d]", s_markerPrefix, flags & FLAGS_LEGACY);
	replayName.concat(marker);
}

Int RemasterRules::parseReplayMarker(const UnicodeString &replayName)
{
	const WideChar *s = replayName.str();
	if (s == nullptr)
		return FLAGS_UNKNOWN;
	const WideChar *found = nullptr;
	for (const WideChar *p = wcsstr(s, s_markerPrefix); p != nullptr; p = wcsstr(p + 1, s_markerPrefix))
		found = p;	// the last marker counts
	if (found == nullptr)
		return FLAGS_UNKNOWN;
	const WideChar *d = found + wcslen(s_markerPrefix);
	if (*d < L'0' || *d > L'3' || d[1] != L']')
		return FLAGS_UNKNOWN;
	return (Int)(*d - L'0');
}
