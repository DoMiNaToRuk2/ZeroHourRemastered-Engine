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

// RemasterKeyBindings.h
// Zero Hour Remastered (hotkeys): the player's own keys for the game's keyboard commands.
//
// The launcher's Keys page writes <UserData>\ZHR_KeyBindings.ini, one line per changed command:
//     SELECT_ALL = KEY_J
//     STOP = KEY_S SHIFT
// (command names as in the game's CommandMap.ini, key and modifier names as in MetaEvent.h). At start, right after the game
// has built its own key table (CommandMap.ini + MetaMap::generateMetaMap), each line replaces the key / modifier of that
// command. Nothing else changes: the same commands, the same "down / up" transition, the same places they work in.
// Without the file the table is exactly the game's own. Keys are a client matter: replays and the network carry the
// commands the keys make, never the keys.
//
// Test switches (never needed in play):
//   -remasterKeyBindingsFile "<path>"  read this file instead of the one in UserData
//   -remasterKeyBindingsSelfTest       offline self-test of the reader against the real key table (log lines, PASS/FAIL)
//   -remasterKeyBindingsTest           in a game, presses test keys through the real key path and logs which command each
//                                      one made ("RemasterKeys test: ...")

#pragma once

class MetaMap;

/// Apply <UserData>\ZHR_KeyBindings.ini (or the test file) to the game's key table. Call once, after generateMetaMap().
void RemasterKeyBindings_Apply(MetaMap *map);
