// 0 Hour Remastered (mapselect track): a search box, favourite maps and a larger map preview on the game's own
// map-select screens (skirmish, LAN and online). The new controls are ADDED in empty space; the game's own controls are
// never moved, removed or restyled. Switch: Options.ini RemasterMapSelect = On / Off (off when missing), command line
// -remasterMapSelect on|off. Favourites are kept in <UserData>\ZHR_MapFavourites.ini.
// Menu only: nothing here is read by the game logic, replays or multiplayer sync (the chosen map is sent exactly as before).
#pragma once

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"
#include "Common/UnicodeString.h"
#include "GameClient/GameWindow.h"

namespace ZhrMapSelect
{
	bool on();	///< the switch (resolved once; always off in headless runs)

	// ---- used by MapUtil's populateMapListbox ----
	bool listActive(GameWindow* listbox);	///< true when this listbox is the attached map list and the switch is on
	bool keep(const AsciiString& mapKey, const UnicodeString& displayName, int pass);	///< pass 0 = favourites only, 1 = the rest
	Color favouriteColor();
	void notePopulate(GameWindow* listbox, Bool useSystemMaps, Bool isMultiplayer, Bool reset);	///< remembered to refill on typing

	// ---- used by the map-select menus ----
	/// Call from the menu's Init before the list is filled. Adds the search box, the favourite button and the larger preview.
	void attach(GameWindow* parent, GameWindow* listbox, GameWindow* preview, GameWindow* border, GameWindow* rowSizeRef);
	/// Call from the menu's shutdown: forgets the menu's windows (they are destroyed with the menu).
	void release();
	/// Call first in the menu's system callback. Returns true when the message was ours (then return *result).
	bool handleSystem(GameWindow* window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2, WindowMsgHandledType* result);
	/// True when the OK button must do nothing because the search shows no map.
	bool listEmpty();

	// ---- testing aid: -remasterMapSelectDemo open|hover|search=<word>|fav=<word> (comma separated) ----
	void demoMainMenuTick();	///< from MainMenuUpdate: opens the skirmish screen after the menu settled
	void demoSkirmishTick();	///< from SkirmishGameOptionsMenuUpdate: opens the map select screen
}
