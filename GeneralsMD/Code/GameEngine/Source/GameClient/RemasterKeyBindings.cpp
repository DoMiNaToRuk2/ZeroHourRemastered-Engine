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

// RemasterKeyBindings.cpp
// Zero Hour Remastered (hotkeys): the player's own keys. See RemasterKeyBindings.h.
// CLIENT ONLY: changes which keyboard key makes which of the game's own keyboard commands. Never touches game logic,
// never uses a random number; the commands themselves (and what replays and the network carry) are unchanged.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/RemasterKeyBindings.h"
#include "GameClient/RemasterButtonKeys.h"	// uifix: [Buttons] = the command-bar button letters

#include "Common/GlobalData.h"
#include "Common/MessageStream.h"
#include "GameClient/GameClient.h"
#include "GameClient/ControlBar.h"
#include "GameClient/Drawable.h"
#include "GameClient/GadgetPushButton.h"
#include "GameClient/GameText.h"
#include "GameClient/GameWindow.h"
#include "GameClient/HotKey.h"
#include "GameClient/InGameUI.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ThingTemplate.h"
#include "GameLogic/Object.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/MetaEvent.h"
#include "GameClient/Shell.h"
#include "GameLogic/GameLogic.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <windows.h>

namespace
{
	const char* const kFileName = "ZHR_KeyBindings.ini";

	/// The release log (GeneralsOnline.log) and stdout (headless runs: the test tools keep it per run).
	void klog(const char* fmt, ...)
	{
		char buf[1024];
		va_list args;
		va_start(args, fmt);
		vsnprintf(buf, sizeof(buf), fmt, args);
		va_end(args);
		buf[sizeof(buf) - 1] = 0;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "%s", buf);
		printf("%s\n", buf);
		fflush(stdout);
	}

	/// "-name" present on the process command line; when out != nullptr also the following value (quotes allowed).
	bool commandLineArg(const char* name, std::string* out)
	{
		const char* cl = GetCommandLineA();
		if (cl == nullptr)
			return false;
		const size_t n = strlen(name);
		for (const char* p = cl; *p != 0; ++p)
		{
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t' || p[n] == 0))
			{
				if (out == nullptr)
					return true;
				p += n;
				while (*p == ' ' || *p == '\t')
					++p;
				out->clear();
				if (*p == '"')
				{
					for (++p; *p != 0 && *p != '"'; ++p)
						out->push_back(*p);
				}
				else
				{
					for (; *p != 0 && *p != ' ' && *p != '\t'; ++p)
						out->push_back(*p);
				}
				return !out->empty();
			}
		}
		return false;
	}

	int lookupName(const LookupListRec* list, const char* name)
	{
		for (; list->name != nullptr; ++list)
			if (_stricmp(list->name, name) == 0)
				return list->value;
		return -1;
	}

	const char* nameOf(const LookupListRec* list, int value)
	{
		for (; list->name != nullptr; ++list)
			if (list->value == value)
				return list->name;
		return "?";
	}

	MetaMapRec* findRec(MetaMap* map, GameMessage::Type t)
	{
		for (MetaMapRec* r = const_cast<MetaMapRec*>(map->getFirstMetaMapRec()); r != nullptr; r = r->m_next)
			if (r->m_meta == t)
				return r;
		return nullptr;
	}

	std::string trim(const std::string& s)
	{
		size_t a = 0, b = s.size();
		while (a < b && isspace((unsigned char)s[a]))
			++a;
		while (b > a && isspace((unsigned char)s[b - 1]))
			--b;
		return s.substr(a, b - a);
	}

	struct ApplyResult
	{
		int changed = 0;
		int skipped = 0;
		int buttons = 0;	///< [Buttons] lines taken (uifix)
	};

	/// uifix: one [Buttons] line "BUTTON TEXT LABEL = KEY" (a letter / digit key, or KEY_NONE = no letter).
	void applyButtonLine(const std::string& rawLine, bool log, ApplyResult& res)
	{
		std::string line = rawLine;
		const size_t cut = line.find_first_of(";#");
		if (cut != std::string::npos)
			line.erase(cut);
		line = trim(line);
		if (line.empty())
			return;
		const size_t eq = line.find('=');
		const std::string name = eq == std::string::npos ? std::string() : trim(line.substr(0, eq));
		char keyWord[64] = { 0 };
		const int words = eq == std::string::npos ? 0 : sscanf(line.substr(eq + 1).c_str(), "%63s", keyWord);
		const int key = words >= 1 ? lookupName(KeyNames, keyWord) : -1;
		if (name.empty() || key < 0 || !RemasterButtonKeys_Set(name.c_str(), key))
		{
			++res.skipped;
			if (log)
				klog("RemasterKeys: button line '%s' skipped (needs BUTTON TEXT LABEL = a letter or digit key, or KEY_NONE)", line.c_str());
			return;
		}
		++res.buttons;
		if (log)
			klog("RemasterKeys: button %s -> %s", name.c_str(), keyWord);
	}

	/// One line "COMMAND = KEY [MODIFIER]". Returns true when it changed a command (or set it to what it already was).
	bool applyLine(MetaMap* map, const std::string& rawLine, bool log, ApplyResult& res)
	{
		std::string line = rawLine;
		const size_t cut = line.find_first_of(";#");
		if (cut != std::string::npos)
			line.erase(cut);
		line = trim(line);
		if (line.empty() || line[0] == '[')
			return false;

		const size_t eq = line.find('=');
		if (eq == std::string::npos)
		{
			++res.skipped;
			if (log)
				klog("RemasterKeys: line '%s' skipped (no '=')", line.c_str());
			return false;
		}
		const std::string name = trim(line.substr(0, eq));
		std::string value = trim(line.substr(eq + 1));
		for (char& c : value)
			if (c == '+' || c == ',')
				c = ' ';

		char keyWord[64] = { 0 };
		char modWord[64] = { 0 };
		const int words = sscanf(value.c_str(), "%63s %63s", keyWord, modWord);

		const GameMessage::Type t = MetaMapFindMetaTypeQuiet(name.c_str());
		MetaMapRec* rec = (t == GameMessage::MSG_INVALID) ? nullptr : findRec(map, t);
		const int key = (words >= 1) ? lookupName(KeyNames, keyWord) : -1;
		const int mod = (words >= 2) ? lookupName(ModifierNames, modWord) : (int)NONE;

		const char* why = nullptr;
		if (rec == nullptr)
			why = "unknown command";
		else if (rec->m_key == MK_NONE && rec->m_modState != NONE)
			why = "this command has no key of its own (it is a modifier hold) and is not changed";
		else if (key < 0)
			why = "unknown key name";
		else if (mod < 0)
			why = "unknown modifier name";
		if (why != nullptr)
		{
			++res.skipped;
			if (log)
				klog("RemasterKeys: line '%s' skipped (%s)", line.c_str(), why);
			return false;
		}

		if (log)
			klog("RemasterKeys: %s %s %s -> %s %s", name.c_str(),
				nameOf(KeyNames, rec->m_key), nameOf(ModifierNames, rec->m_modState), nameOf(KeyNames, key), nameOf(ModifierNames, mod));
		rec->m_key = (MappableKeyType)key;
		rec->m_modState = (MappableKeyModState)mod;
		++res.changed;
		return true;
	}

	ApplyResult applyText(MetaMap* map, const std::string& text, bool log)
	{
		ApplyResult res;
		size_t pos = 0;
		bool buttons = false;	// uifix: inside [Buttons]
		while (pos <= text.size())
		{
			size_t nl = text.find('\n', pos);
			if (nl == std::string::npos)
				nl = text.size();
			const std::string line = text.substr(pos, nl - pos);
			const std::string t = trim(line);
			if (!t.empty() && t[0] == '[')
				buttons = _strnicmp(t.c_str(), "[Buttons]", 9) == 0;
			else if (buttons)
				applyButtonLine(line, log, res);
			else
				applyLine(map, line, log, res);
			pos = nl + 1;
		}
		return res;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// Offline self-test (-remasterKeyBindingsSelfTest): runs the reader against the real key table, then puts it back.
	int s_checks = 0;
	int s_failed = 0;

	void check(bool ok, const char* what)
	{
		++s_checks;
		if (!ok)
			++s_failed;
		klog("RemasterKeys self-test: %s %s", ok ? "PASS" : "FAIL", what);
	}

	bool recIs(MetaMap* map, const char* name, int key, int mod)
	{
		MetaMapRec* r = findRec(map, MetaMapFindMetaTypeQuiet(name));
		return r != nullptr && r->m_key == key && r->m_modState == mod;
	}

	void selfTest(MetaMap* map)
	{
		struct Saved { MetaMapRec* rec; MappableKeyType key; MappableKeyModState mod; MappableKeyTransition tr; CommandUsableInType usable; };
		std::vector<Saved> saved;
		for (MetaMapRec* r = const_cast<MetaMapRec*>(map->getFirstMetaMapRec()); r != nullptr; r = r->m_next)
			saved.push_back({ r, r->m_key, r->m_modState, r->m_transition, r->m_usableIn });
		auto unchanged = [&]() {
			for (const Saved& s : saved)
				if (s.rec->m_key != s.key || s.rec->m_modState != s.mod || s.rec->m_transition != s.tr || s.rec->m_usableIn != s.usable)
					return false;
			return true;
		};

		MetaMapRec* scatter = findRec(map, MetaMapFindMetaTypeQuiet("SCATTER"));
		const MappableKeyType scatterKey = scatter ? scatter->m_key : MK_NONE;
		const MappableKeyModState scatterMod = scatter ? scatter->m_modState : NONE;
		MetaMapRec* zoomEnd = findRec(map, MetaMapFindMetaTypeQuiet("END_CAMERA_ZOOM_IN"));
		const MappableKeyTransition zoomEndTr = zoomEnd ? zoomEnd->m_transition : DOWN;

		check(saved.size() > 90, "the game's key table has its commands (more than 90)");
		check(recIs(map, "SELECT_ALL", MK_Q, NONE), "SELECT_ALL starts on Q (the game's own key)");

		ApplyResult none = applyText(map, "", false);
		check(none.changed == 0 && none.skipped == 0 && unchanged(), "an empty file changes nothing");
		ApplyResult comments = applyText(map, "; comment\r\n[KeyBindings]\r\n# another\r\n\r\n", false);
		check(comments.changed == 0 && comments.skipped == 0 && unchanged(), "comments, a section line and blank lines change nothing");

		const std::string text =
			"; test\r\n[KeyBindings]\r\n"
			"SELECT_ALL = KEY_J\r\n"
			"STOP = KEY_S SHIFT\r\n"
			"select_hero = key_k alt\r\n"
			"BEGIN_CAMERA_ZOOM_IN = KEY_KP9 CTRL\r\n"
			"END_CAMERA_ZOOM_IN = KEY_KP9+CTRL\r\n"
			"NOT_A_COMMAND = KEY_A\r\n"
			"SCATTER = KEY_BOGUS\r\n"
			"SCATTER = KEY_Z CTRLX\r\n"
			"BEGIN_FORCEATTACK = KEY_A\r\n"
			"SCATTER without equals\r\n"
			"VIEW_COMMAND_CENTER = KEY_NONE\r\n";
		ApplyResult r = applyText(map, text, false);
		check(r.changed == 6, "six good lines applied");
		check(r.skipped == 5, "five bad lines skipped");
		check(recIs(map, "SELECT_ALL", MK_J, NONE), "SELECT_ALL = KEY_J");
		check(recIs(map, "STOP", MK_S, SHIFT), "STOP = KEY_S SHIFT");
		check(recIs(map, "SELECT_HERO", MK_K, ALT), "names are not case sensitive (select_hero = key_k alt)");
		check(recIs(map, "BEGIN_CAMERA_ZOOM_IN", MK_KP9, CTRL) && recIs(map, "END_CAMERA_ZOOM_IN", MK_KP9, CTRL),
			"a hold command moves with its release half (zoom in = Ctrl+keypad 9)");
		check(zoomEnd != nullptr && zoomEnd->m_transition == zoomEndTr && zoomEndTr == UP, "the release half keeps its UP transition");
		check(scatter != nullptr && scatter->m_key == scatterKey && scatter->m_modState == scatterMod, "bad lines leave SCATTER as it was");
		check(recIs(map, "BEGIN_FORCEATTACK", MK_NONE, CTRL), "modifier-hold commands (force attack) are never changed");
		check(recIs(map, "VIEW_COMMAND_CENTER", MK_NONE, NONE), "KEY_NONE takes a command's key away");
		{
			bool usableSame = true;
			for (const Saved& s : saved)
				if (s.rec->m_transition != s.tr || s.rec->m_usableIn != s.usable)
					usableSame = false;
			check(usableSame, "no command changes where it can be used or its down/up transition");
		}
		int count = 0;
		for (const MetaMapRec* m = map->getFirstMetaMapRec(); m != nullptr; m = m->m_next)
			++count;
		check(count == (int)saved.size(), "no command added or removed");

		// uifix: [Buttons] (the command-bar button letters)
		check(r.buttons == 0 && RemasterButtonKeys_Count() == 0, "no button lines outside [Buttons]");
		ApplyResult b = applyText(map, "[KeyBindings]\r\nSCATTER = KEY_X\r\n[Buttons]\r\nCONTROLBAR:ConstructAmericaPowerPlant = KEY_J\r\n"
			"CONTROLBAR:ConstructAmericaBarracks = KEY_F1\r\nCONTROLBAR:Stop = KEY_NONE\r\nSELECT_ALL = KEY_K\r\n[KeyBindings]\r\n", false);
		check(b.buttons == 3 && b.skipped == 1 && RemasterButtonKeys_Count() == 3, "[Buttons]: 3 good lines (a letter, KEY_NONE, a command name is a label there), F1 skipped");
		check(recIs(map, "SELECT_ALL", MK_J, NONE), "a command name inside [Buttons] never changes the command's key");
		{
			UnicodeString t = L"Powe&r Plant";
			check(RemasterButtonKeys_Relabel("controlbar:constructamericapowerplant", t) && t.compare(L"Power Plant (&J)") == 0,
				"Powe&r Plant -> J: not in the text, so ' (&J)' is added (labels not case sensitive)");
			UnicodeString u = L"&Barracks";
			check(!RemasterButtonKeys_Relabel("CONTROLBAR:ConstructAmericaBarracks", u) && u.compare(L"&Barracks") == 0, "a skipped line keeps the game's letter");
			check(RemasterButtonKeys_MoveAmp(L"&Power Plant", L'l').compare(L"Power P&lant") == 0, "the '&' moves to the first matching letter");
			check(RemasterButtonKeys_MoveAmp(L"Powe&r Plant", L'P').compare(L"&Power Plant") == 0, "upper / lower case both match");
			check(RemasterButtonKeys_MoveAmp(L"&Stop", 0).compare(L"Stop") == 0, "no key = no letter");
			check(RemasterButtonKeys_MoveAmp(L"Cluster M&ines", L'7').compare(L"Cluster Mines (&7)") == 0, "a digit works");
			check(TheHotKeyManager == nullptr || TheHotKeyManager->searchHotKey(UnicodeString(L"Power Plant (&J)")).compareNoCase("j") == 0,
				"the game's own letter search finds the new letter");
		}
		RemasterButtonKeys_Clear();

		for (const Saved& s : saved)
		{
			s.rec->m_key = s.key;
			s.rec->m_modState = s.mod;
		}
		check(unchanged() && recIs(map, "SELECT_ALL", MK_Q, NONE), "the game's own table is back after the test");
		klog("RemasterKeys self-test: %d checks, %d failed", s_checks, s_failed);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// In-game test (-remasterKeyBindingsTest): presses a few keys through the game's real key path (the same raw key
	// messages the keyboard makes) and logs the command each one made.
	struct TestPress { Int key; Int mods; const char* label; };
	const TestPress kPresses[] = {
		{ KEY_J, 0, "J" },
		{ KEY_Q, 0, "Q" },
		{ KEY_H, KEY_STATE_LSHIFT, "Shift+H" },
		{ KEY_H, 0, "H" },
	};
	int s_tick = 0;
	int s_pressIndex = -1;

	void appendRawKey(Int key, Int state)
	{
		GameMessage* msg = TheMessageStream->appendMessage((state & KEY_STATE_DOWN) ? GameMessage::MSG_RAW_KEY_DOWN : GameMessage::MSG_RAW_KEY_UP);
		if (msg != nullptr)
		{
			msg->appendIntegerArgument(key);
			msg->appendIntegerArgument(state);
		}
	}

	void testFrameTick()
	{
		if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || (TheShell != nullptr && TheShell->isShellActive()) ||
			TheGameClient == nullptr || TheGameClient->getFrame() == 0)
			return;
		++s_tick;
		// one press every 30 client frames from frame 120 of the game: down, then up 2 frames later
		const int n = (int)ARRAY_SIZE(kPresses);
		const int start = 120;
		if (s_tick < start || s_tick >= start + n * 30)
			return;
		const int i = (s_tick - start) / 30;
		const int phase = (s_tick - start) % 30;
		if (phase == 0)
		{
			s_pressIndex = i;
			klog("RemasterKeys test: pressing %s", kPresses[i].label);
			appendRawKey(kPresses[i].key, KEY_STATE_DOWN | kPresses[i].mods);
		}
		else if (phase == 2)
		{
			appendRawKey(kPresses[i].key, KEY_STATE_UP | kPresses[i].mods);
		}
		if (i == n - 1 && phase == 29)
			klog("RemasterKeys test: done (%d presses)", n);
	}

	// ---------------------------------------------------------------------------------------------------------------
	// uifix in-game test (-remasterButtonKeysTest <logic frame>): from that game frame, selects the local player's object whose
	// buttons include the first [Buttons] label (a dozer / worker first), presses the game's own letter, then the new letter,
	// through the real key path, logs what each pressed, and keeps the pressed button's tooltip shown (pictures).
	int s_btnStart = 0;
	int s_btnStage = 0;
	AsciiString s_btnLabel;
	Int s_btnKey = KEY_NONE;
	AsciiString s_btnOldLetter, s_btnNewLetter;
	GameWindow* s_btnWin = nullptr;
	const char* s_btnPressing = "";

	void btnPressed(GameWindow* win, const AsciiString& key)
	{
		const CommandButton* cb = win ? (const CommandButton*)GadgetButtonGetData(win) : nullptr;
		klog("RemasterButtonKeys test: %s letter '%s' -> %s%s", s_btnPressing, key.str(), win ? "pressed button " : "no button",
			win ? (cb ? cb->getTextLabel().str() : "(not a command button)") : "");
	}

	bool objectHasLabel(const Object* obj, const AsciiString& label)
	{
		if (TheControlBar == nullptr || obj == nullptr)
			return false;
		const CommandSet* cs = TheControlBar->findCommandSet(obj->getCommandSetString());
		if (cs == nullptr)
			return false;
		for (Int i = 0; i < MAX_COMMANDS_PER_SET; ++i)
		{
			const CommandButton* b = cs->getCommandButton(i);
			if (b && b->getTextLabel().compareNoCase(label) == 0)
				return true;
		}
		return false;
	}

	void pressLetter(const AsciiString& letter, const char* what)
	{
		char name[16];
		snprintf(name, sizeof(name), "KEY_%c", (char)toupper((unsigned char)letter.getCharAt(0)));
		const int key = lookupName(KeyNames, name);
		s_btnPressing = what;
		klog("RemasterButtonKeys test: pressing %s letter %s", what, name);
		appendRawKey(key, KEY_STATE_DOWN);
		appendRawKey(key, KEY_STATE_UP);
	}

	void buttonTestTick()
	{
		if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || (TheShell != nullptr && TheShell->isShellActive()) || TheInGameUI == nullptr)
			return;
		const int f = (int)TheGameLogic->getFrame();
		if (s_btnStage == 0 && f >= s_btnStart)
		{
			s_btnStage = 1;
			Player* me = ThePlayerList ? ThePlayerList->getLocalPlayer() : nullptr;
			const Object* pick = nullptr;
			for (int pass = 0; pass < 2 && pick == nullptr; ++pass)
			{
				for (Int n = 0; pick == nullptr && RemasterButtonKeys_Get(n, s_btnLabel, s_btnKey); ++n)
				{
					for (Object* o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject())
					{
						if (o->getControllingPlayer() != me || o->isEffectivelyDead() || !o->isSelectable() || o->getDrawable() == nullptr)
							continue;
						if (pass == 0 && !o->isKindOf(KINDOF_DOZER))
							continue;
						if (objectHasLabel(o, s_btnLabel))
						{
							pick = o;
							break;
						}
					}
				}
			}
			if (pick == nullptr)
			{
				klog("RemasterButtonKeys test: FAILED - no object of the local player has a button from the [Buttons] lines");
				s_btnStage = 9;
				return;
			}
			s_btnOldLetter = TheHotKeyManager ? TheHotKeyManager->searchHotKey(TheGameText->fetch(s_btnLabel)) : AsciiString::TheEmptyString;
			UnicodeString now = TheGameText->fetch(s_btnLabel);
			RemasterButtonKeys_Relabel(s_btnLabel, now);
			s_btnNewLetter = TheHotKeyManager ? TheHotKeyManager->searchHotKey(now) : AsciiString::TheEmptyString;
			AsciiString a1, a2;
			a1.translate(TheGameText->fetch(s_btnLabel));
			a2.translate(now);
			klog("RemasterButtonKeys test: frame %d, selecting %s (%s) for button %s: text '%s' -> '%s', letter '%s' -> '%s'", f,
				pick->getTemplate()->getName().str(), pick->isKindOf(KINDOF_DOZER) ? "a worker" : "not a worker", s_btnLabel.str(),
				a1.str(), a2.str(), s_btnOldLetter.str(), s_btnNewLetter.str());
			TheInGameUI->deselectAllDrawables();
			TheInGameUI->selectDrawable(pick->getDrawable());
			TheRemasterButtonKeyPressed = &btnPressed;
			return;
		}
		if (s_btnStage == 1 && f >= s_btnStart + 6)
		{
			s_btnStage = 2;
			GameWindow* w = TheHotKeyManager ? TheHotKeyManager->findHotKeyWindow(s_btnNewLetter) : nullptr;
			const CommandButton* cb = w ? (const CommandButton*)GadgetButtonGetData(w) : nullptr;
			klog("RemasterButtonKeys test: the command bar has the new letter '%s' on %s", s_btnNewLetter.str(),
				cb ? cb->getTextLabel().str() : "NO BUTTON");
			GameWindow* o = TheHotKeyManager ? TheHotKeyManager->findHotKeyWindow(s_btnOldLetter) : nullptr;
			const CommandButton* ob = o ? (const CommandButton*)GadgetButtonGetData(o) : nullptr;
			klog("RemasterButtonKeys test: the old letter '%s' is on %s", s_btnOldLetter.str(), ob ? ob->getTextLabel().str() : "no button");
			s_btnWin = w;
			if (s_btnOldLetter.isNotEmpty() && s_btnOldLetter.compareNoCase(s_btnNewLetter) != 0)
				pressLetter(s_btnOldLetter, "the game's own");
			return;
		}
		if (s_btnStage == 2 && f >= s_btnStart + 12)
		{
			s_btnStage = 3;
			pressLetter(s_btnNewLetter, "the new");
			return;
		}
		if (s_btnStage == 3 && f >= s_btnStart + 15)
		{
			s_btnStage = 4;
			const ThingTemplate* place = TheInGameUI->getPendingPlaceType();
			klog("RemasterButtonKeys test: after the new letter: placing a building = %s", place ? place->getName().str() : "none");
			TheRemasterButtonKeyPressed = nullptr;
			klog("RemasterButtonKeys test: done");
		}
		if (s_btnStage == 4 && s_btnWin != nullptr && TheControlBar != nullptr)
			TheControlBar->showBuildTooltipLayout(s_btnWin);	// keep the tooltip up for the pictures
	}

	void frameTickBoth()
	{
		testFrameTick();
		buttonTestTick();
	}

	Bool testKeyResult(Int key, Int modState, Int keyState, GameMessage::Type meta)
	{
		if ((keyState & KEY_STATE_DOWN) == 0 && meta == GameMessage::MSG_INVALID)
			return FALSE;	// releases that make no command are not interesting
		const char* metaName = (meta == GameMessage::MSG_INVALID) ? "no command" : MetaMapMetaTypeNameQuiet(meta);
		const Bool headless = TheGlobalData != nullptr && TheGlobalData->m_headless;
		klog("RemasterKeys test: key %s %s %s -> %s%s", nameOf(KeyNames, key), nameOf(ModifierNames, modState),
			(keyState & KEY_STATE_DOWN) ? "down" : "up", metaName ? metaName : "?",
			(headless && meta != GameMessage::MSG_INVALID) ? " (headless: logged, not passed on)" : "");
		return headless;	// with no screen the command is only logged (the view and selection of a headless run are not real)
	}
}

void RemasterKeyBindings_Apply(MetaMap* map)
{
	if (map == nullptr)
		return;

	if (commandLineArg("-remasterKeyBindingsSelfTest", nullptr))
		selfTest(map);

	std::string path;
	if (!commandLineArg("-remasterKeyBindingsFile", &path))
		path = std::string(TheGlobalData->getPath_UserData().str()) + kFileName;

	FILE* f = fopen(path.c_str(), "rb");
	if (f != nullptr)
	{
		std::string text;
		char buf[4096];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < 256 * 1024)
			text.append(buf, n);
		fclose(f);
		const ApplyResult res = applyText(map, text, true);
		klog("RemasterKeys: %d key(s) changed from %s (%d line(s) skipped)", res.changed, path.c_str(), res.skipped);
		if (res.buttons > 0)
			klog("RemasterKeys: %d button letter(s) changed (build / ability buttons)", res.buttons);
	}
	else
	{
		klog("RemasterKeys: no %s - the game's own keys", kFileName);
	}

	if (commandLineArg("-remasterKeyBindingsTest", nullptr))
	{
		TheRemasterKeyHooks.onFrameTick = &testFrameTick;
		TheRemasterKeyHooks.onKeyResult = &testKeyResult;
		klog("RemasterKeys test: on - test key presses from game frame 120");
	}

	std::string btnFrame;
	if (commandLineArg("-remasterButtonKeysTest", &btnFrame))
	{
		s_btnStart = atoi(btnFrame.c_str());
		TheRemasterKeyHooks.onFrameTick = TheRemasterKeyHooks.onFrameTick ? &frameTickBoth : &buttonTestTick;
		klog("RemasterButtonKeys test: on - from game frame %d (%d button label(s) in the file)", s_btnStart, RemasterButtonKeys_Count());
	}
}
