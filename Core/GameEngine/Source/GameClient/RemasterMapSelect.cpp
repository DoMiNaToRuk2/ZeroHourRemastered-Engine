// 0 Hour Remastered (mapselect track): search box, favourite maps and a larger map preview on the map-select screens.
// See RemasterMapSelect.h. Menu only - never read by the game logic, replays or multiplayer sync.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/RemasterMapSelect.h"
#include "GameClient/RemasterMapSelectMath.h"
#include "GameClient/RemasterPreviewUpscale.h"	// uifix: sharper larger preview
#include "Common/FileSystem.h"
#include "Common/file.h"

#include "Common/GlobalData.h"
#include "Common/NameKeyGenerator.h"
#include "Common/OptionPreferences.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/Gadget.h"
#include "GameClient/GadgetListBox.h"
#include "GameClient/GadgetPushButton.h"
#include "GameClient/GadgetTextEntry.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/Image.h"
#include "GameClient/MapUtil.h"
#include "GameClient/Mouse.h"
#include "GameClient/Shell.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

#include <algorithm>
#include <map>
#include <set>
#include <stdio.h>

namespace
{
	int s_mode = -1;	///< -1 not resolved yet, 0 off, 1 on

	std::vector<std::string> s_favourites;	///< map keys (lower case, as in the map cache), in the order they were added
	bool s_favouritesLoaded = false;

	UnicodeString s_query;	///< current search text

	GameWindow* s_parent = nullptr;
	GameWindow* s_list = nullptr;
	GameWindow* s_preview = nullptr;
	GameWindow* s_search = nullptr;
	GameWindow* s_favButton = nullptr;
	GameWindow* s_big = nullptr;
	bool s_noSharp = false;	///< uifix testing aid -remasterMapSelectDemo ...,nosharp: the game's own (soft) picture, for before/after pictures
	GameWinDrawFunc s_previewDraw = nullptr;	///< the preview's own draw function (W3DDrawMapPreview)
	GameWinDrawFunc s_searchDraw = nullptr;	///< the text entry's own draw function
	DisplayString* s_hint = nullptr;	///< "Search maps" shown in the empty box
	DisplayString* s_caption = nullptr;	///< map name over the larger preview
	DisplayString* s_numbers[MAX_SLOTS] = {};

	// testing aid (-remasterMapSelectDemo): opens skirmish -> map select by itself; favourites are then never saved
	struct Demo
	{
		bool parsed = false;
		bool active = false;
		bool hover = false;	///< show the larger preview without the mouse on the preview
		UnicodeString search;	///< put into the search box
		UnicodeString fav;	///< maps whose name matches become favourites (in memory only)
		int stage = 0;	///< 0 main menu, 1 skirmish pushed, 2 map select opened
		int frames = 0;
	};
	Demo s_demo;

	struct PopulateCall { Bool useSystemMaps; Bool isMultiplayer; };
	std::vector<PopulateCall> s_calls;	///< how the menu last filled the list, replayed when the search changes
	bool s_replaying = false;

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

	UnicodeString widen(const std::string& s)
	{
		UnicodeString u;
		for (size_t i = 0; i < s.size(); ++i)
			u.concat((WideChar)(s[i] == '_' ? ' ' : (unsigned char)s[i]));
		return u;
	}

	/// -remasterMapSelectDemo <tokens joined by commas>: open (always), hover, search=<word>, fav=<word> ('_' = space).
	void parseDemo()
	{
		if (s_demo.parsed)
			return;
		s_demo.parsed = true;
		char buf[256];
		if (!commandLineValue("-remasterMapSelectDemo", buf, sizeof(buf)))
			return;
		s_demo.active = true;
		std::string all(buf);
		size_t pos = 0;
		while (pos <= all.size())
		{
			size_t end = all.find(',', pos);
			if (end == std::string::npos)
				end = all.size();
			const std::string tok = all.substr(pos, end - pos);
			pos = end + 1;
			if (_stricmp(tok.c_str(), "hover") == 0)
				s_demo.hover = true;
			else if (_stricmp(tok.c_str(), "nosharp") == 0)
				s_noSharp = true;	// uifix: the game's own picture in the larger preview (before/after)
			else if (_strnicmp(tok.c_str(), "search=", 7) == 0)
				s_demo.search = widen(tok.substr(7));
			else if (_strnicmp(tok.c_str(), "fav=", 4) == 0)
				s_demo.fav = widen(tok.substr(4));
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect demo: '%s' (testing aid: opens skirmish map select by itself; favourites are not saved)", buf);
	}

	std::string userDataLower()
	{
		if (TheGlobalData == nullptr)
			return std::string();
		return ZhrMapSelectMath::lower(TheGlobalData->getPath_UserData().str());
	}

	std::string favouritesPath()
	{
		std::string p = TheGlobalData ? TheGlobalData->getPath_UserData().str() : "";
		return p + "ZHR_MapFavourites.ini";
	}

	void loadFavourites()
	{
		if (s_favouritesLoaded)
			return;
		s_favouritesLoaded = true;
		s_favourites.clear();
		FILE* f = fopen(favouritesPath().c_str(), "rb");
		if (f == nullptr)
			return;
		std::string text;
		char buf[4096];
		size_t got;
		while ((got = fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < 1024 * 1024)
			text.append(buf, got);
		fclose(f);
		const std::string ud = userDataLower();
		const std::vector<std::string> stored = ZhrMapSelectMath::parseFavourites(text);
		for (size_t i = 0; i < stored.size(); ++i)
			s_favourites.push_back(ZhrMapSelectMath::fromStored(stored[i], ud));
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: %d favourite map(s) read from ZHR_MapFavourites.ini", (int)s_favourites.size());
	}

	void saveFavourites()
	{
		if (s_demo.active)
			return;	// testing aid: never write the player's favourites file
		const std::string ud = userDataLower();
		std::vector<std::string> stored;
		for (size_t i = 0; i < s_favourites.size(); ++i)
			stored.push_back(ZhrMapSelectMath::toStored(s_favourites[i], ud));
		const std::string text = ZhrMapSelectMath::writeFavourites(stored);
		const std::string path = favouritesPath();
		const std::string tmp = path + ".tmp";
		FILE* f = fopen(tmp.c_str(), "wb");
		if (f == nullptr)
			return;
		const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
		fclose(f);
		if (ok)
			MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
		else
			DeleteFileA(tmp.c_str());
	}

	bool isFavourite(const AsciiString& key)
	{
		loadFavourites();
		const std::string k = ZhrMapSelectMath::lower(key.str());
		return std::find(s_favourites.begin(), s_favourites.end(), k) != s_favourites.end();
	}

	/// The map key of the selected row, or empty.
	AsciiString selectedMap()
	{
		AsciiString out;
		if (s_list == nullptr)
			return out;
		Int sel = -1;
		GadgetListBoxGetSelected(s_list, &sel);
		if (sel < 0 || sel >= GadgetListBoxGetNumEntries(s_list))
			return out;
		const char* name = (const char*)GadgetListBoxGetItemData(s_list, sel);
		if (name)
			out = name;
		return out;
	}

	void updateFavButton()
	{
		if (s_favButton == nullptr)
			return;
		const AsciiString map = selectedMap();
		const bool fav = !map.isEmpty() && isFavourite(map);
		GadgetButtonSetText(s_favButton, fav ? UnicodeString(L"Remove favourite") : UnicodeString(L"Add to favourites"));
		s_favButton->winSetEnabledTextColors(fav ? ZhrMapSelect::favouriteColor() : GameMakeColor(254, 254, 254, 255), GameMakeColor(0, 0, 0, 255));
		s_favButton->winEnable(!map.isEmpty());
	}

	/// Fill the list again the way the menu last did, keeping the selected map selected when it is still shown.
	void refill()
	{
		if (s_list == nullptr || s_calls.empty())
			return;
		const AsciiString keepMap = selectedMap();
		const std::vector<PopulateCall> calls = s_calls;
		s_replaying = true;
		for (size_t i = 0; i < calls.size(); ++i)
		{
			if (i == 0)
				populateMapListbox(s_list, calls[i].useSystemMaps, calls[i].isMultiplayer, keepMap);
			else
				populateMapListboxNoReset(s_list, calls[i].useSystemMaps, calls[i].isMultiplayer, keepMap);
		}
		s_replaying = false;
		updateFavButton();
		AsciiString q;
		q.translate(s_query);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: search '%s' -> %d map(s) shown", q.str(), (int)GadgetListBoxGetNumEntries(s_list));
	}

	// ---- drawing ----

	void searchDraw(GameWindow* window, WinInstanceData* instData)
	{
		if (s_searchDraw)
			s_searchDraw(window, instData);
		if (s_hint == nullptr || window != s_search)
			return;
		if (TheWindowManager->winGetFocus() == window || GadgetTextEntryGetText(window).getLength() > 0)
			return;
		Int x, y, w, h, tw, th;
		window->winGetScreenPosition(&x, &y);
		window->winGetSize(&w, &h);
		s_hint->getSize(&tw, &th);
		s_hint->draw(x + 5, y + (h - th) / 2, GameMakeColor(150, 150, 160, 255), GameMakeColor(0, 0, 0, 255));
	}

	/// The preview draws as before; while the mouse rests on it the larger preview is shown.
	void previewDraw(GameWindow* window, WinInstanceData* instData)
	{
		if (s_previewDraw)
			s_previewDraw(window, instData);
		if (s_big == nullptr || window != s_preview || TheMouse == nullptr)
			return;
		Int x, y, w, h;
		window->winGetScreenPosition(&x, &y);
		window->winGetSize(&w, &h);
		const ICoord2D& m = TheMouse->getMouseStatus()->pos;
		const bool inside = m.x >= x && m.x < x + w && m.y >= y && m.y < y + h;
		const bool show = (inside || s_demo.hover) && window->winGetUserData() != nullptr;
		if (show == (bool)s_big->winIsHidden())
			s_big->winHide(!show);
	}

	/// uifix: a 4x sharper copy of a map's preview picture for the larger preview (made once per map, kept next to the game's
	/// own copy in UserData\MapPreviews as <name>_zhr4x.tga). nullptr = use the game's picture (file missing or not a TGA).
	const Image* sharpPreview(const Image* src)
	{
		static std::map<std::string, const Image*> s_made;
		if (src == nullptr || TheGlobalData == nullptr || TheFileSystem == nullptr || TheMappedImageCollection == nullptr)
			return nullptr;
		const std::string key = src->getName().str();
		auto it = s_made.find(key);
		if (it != s_made.end())
			return it->second;
		s_made[key] = nullptr;

		AsciiString fn = src->getFilename();
		if (fn.isEmpty() || fn.getLength() < 5)
			return nullptr;
		AsciiString dir;
		dir.format(MAP_PREVIEW_DIR_PATH, TheGlobalData->getPath_UserData().str());
		AsciiString srcPath = dir;
		srcPath.concat(fn);
		File* in = TheFileSystem->openFile(srcPath.str(), File::READ | File::BINARY);
		if (in == nullptr)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: sharp preview: %s not found - the game's picture is used", srcPath.str());
			return nullptr;
		}
		const Int size = in->seek(0, File::END);
		in->seek(0, File::START);
		std::vector<uint8_t> bytes(size > 0 ? (size_t)size : 0);
		const bool readOk = size > 0 && in->read(bytes.data(), size) == size;
		in->close();
		std::vector<uint8_t> px;
		int w = 0, h = 0;
		uint8_t desc = 0;
		if (!readOk || !ZhrPreviewUpscale::readTga(bytes, px, w, h, desc))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: sharp preview: %s is not a picture we read - the game's picture is used", srcPath.str());
			return nullptr;
		}
		const int scale = (w <= 256 && h <= 256) ? 4 : 2;
		const std::vector<uint8_t> big = ZhrPreviewUpscale::upscale(px, w, h, scale, 1.2f);
		const std::vector<uint8_t> tga = ZhrPreviewUpscale::writeTga(big, w * scale, h * scale, desc);

		AsciiString outName = fn;
		outName.truncateBy(4);	// ".tga"
		outName.concat("_zhr4x.tga");
		AsciiString outPath = dir;
		outPath.concat(outName);
		File* out = TheFileSystem->openFile(outPath.str(), File::WRITE | File::CREATE | File::BINARY);
		const bool wrote = out != nullptr && out->write(tga.data(), (Int)tga.size()) == (Int)tga.size();
		if (out)
			out->close();
		if (!wrote)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: sharp preview: could not write %s - the game's picture is used", outPath.str());
			return nullptr;
		}
		AsciiString imageName = src->getName();
		imageName.concat("_zhr4x");
		Image* image = newInstance(Image);
		image->setName(imageName);
		image->setFilename(outName);
		image->setStatus(IMAGE_STATUS_NONE);
		Region2D uv;
		uv.lo.x = 0.0f; uv.lo.y = 0.0f; uv.hi.x = 1.0f; uv.hi.y = 1.0f;
		image->setUV(&uv);
		image->setTextureWidth(w * scale);
		image->setTextureHeight(h * scale);
		TheMappedImageCollection->addImage(image);
		s_made[key] = image;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: sharp preview %s: %dx%d -> %dx%d (bicubic x%d + sharpen)", outName.str(), w, h,
			w * scale, h * scale, scale);
		return image;
	}

	void bigDraw(GameWindow* window, WinInstanceData*)
	{
		if (s_preview == nullptr)
			return;
		const MapMetaData* mmd = (const MapMetaData*)s_preview->winGetUserData();
		if (mmd == nullptr)
			return;
		Int x, y, w, h;
		window->winGetScreenPosition(&x, &y);
		window->winGetSize(&w, &h);
		const Color black = GameMakeColor(0, 0, 0, 235);
		const Color frame = GameMakeColor(49, 55, 168, 255);
		TheDisplay->drawFillRect(x, y, w, h, black);

		ICoord2D ul, lr;
		findDrawPositions(x + 4, y + 4, w - 8, h - 8, mmd->m_extent, &ul, &lr);
		const Image* image = s_preview->winGetEnabledImage(0);
		if (image && !s_noSharp)
		{
			const Image* sharp = sharpPreview(image);	// uifix: 4x sharper copy of the same picture
			if (sharp)
				image = sharp;
		}
		if (BitIsSet(s_preview->winGetStatus(), WIN_STATUS_IMAGE) && image)
			TheDisplay->drawImage(image, ul.x, ul.y, lr.x, lr.y);
		else
			TheDisplay->drawFillRect(ul.x, ul.y, lr.x - ul.x, lr.y - ul.y, GameMakeColor(50, 50, 50, 255));

		const Real ex = mmd->m_extent.hi.x - mmd->m_extent.lo.x;
		const Real ey = mmd->m_extent.hi.y - mmd->m_extent.lo.y;
		if (ex > 0.0f && ey > 0.0f)
		{
			const Int iw = lr.x - ul.x, ih = lr.y - ul.y;
			const Int icon = std::max(12, (Int)((Real)SUPPLY_TECH_SIZE * (Real)h / 300.0f));
			struct Icons { const Coord3DList* list; const char* name; };
			const Icons icons[2] = { { &mmd->m_techPositions, "TecBuilding" }, { &mmd->m_supplyPositions, "Cash" } };
			for (int k = 0; k < 2; ++k)
			{
				const Image* img = TheMappedImageCollection->findImageByName(icons[k].name);
				if (img == nullptr)
					continue;
				for (Coord3DList::const_iterator it = icons[k].list->begin(); it != icons[k].list->end(); ++it)
				{
					const Int px = ul.x + (Int)((it->x - mmd->m_extent.lo.x) / ex * iw) - icon / 2;
					const Int py = ul.y + (Int)((1.0f - (it->y - mmd->m_extent.lo.y) / ey) * ih) - icon / 2;
					TheDisplay->drawImage(img, px, py, px + icon, py + icon);
				}
			}
			// start positions: numbered boxes
			const Int box = std::max(14, (Int)(18.0f * (Real)h / 300.0f));
			AsciiString wp;
			for (Int i = 0; i < mmd->m_numPlayers && i < MAX_SLOTS && mmd->m_isMultiplayer; ++i)
			{
				wp.format("Player_%d_Start", i + 1);
				WaypointMap::const_iterator it = mmd->m_waypoints.find(wp);
				if (it == mmd->m_waypoints.end())
					continue;
				const Int px = ul.x + (Int)((it->second.x - mmd->m_extent.lo.x) / ex * iw) - box / 2;
				const Int py = ul.y + (Int)((1.0f - (it->second.y - mmd->m_extent.lo.y) / ey) * ih) - box / 2;
				TheDisplay->drawFillRect(px, py, box, box, GameMakeColor(0, 0, 0, 200));
				TheDisplay->drawOpenRect(px, py, box, box, 1.0f, GameMakeColor(255, 200, 60, 255));
				if (s_numbers[i])
				{
					Int tw, th;
					s_numbers[i]->getSize(&tw, &th);
					s_numbers[i]->draw(px + (box - tw) / 2, py + (box - th) / 2, GameMakeColor(255, 255, 255, 255), GameMakeColor(0, 0, 0, 255));
				}
			}
		}

		if (s_caption)
		{
			UnicodeString text = mmd->m_displayName;
			if (mmd->m_isMultiplayer && mmd->m_numPlayers > 0)
			{
				UnicodeString players;
				players.format(L"  (%d players)", mmd->m_numPlayers);
				text.concat(players);
			}
			s_caption->setText(text);
			Int tw, th;
			s_caption->getSize(&tw, &th);
			TheDisplay->drawFillRect(x, y, w, th + 6, GameMakeColor(0, 0, 0, 170));
			s_caption->draw(x + 6, y + 3, GameMakeColor(255, 255, 255, 255), GameMakeColor(0, 0, 0, 255));
		}
		TheDisplay->drawOpenRect(x, y, w, h, 1.0f, frame);
	}

	void freeStrings()
	{
		if (TheDisplayStringManager == nullptr)
			return;
		if (s_hint) TheDisplayStringManager->freeDisplayString(s_hint);
		if (s_caption) TheDisplayStringManager->freeDisplayString(s_caption);
		s_hint = s_caption = nullptr;
		for (int i = 0; i < MAX_SLOTS; ++i)
		{
			if (s_numbers[i]) TheDisplayStringManager->freeDisplayString(s_numbers[i]);
			s_numbers[i] = nullptr;
		}
	}

	void detach()
	{
		freeStrings();
		s_parent = s_list = s_preview = s_search = s_favButton = s_big = nullptr;
		s_previewDraw = s_searchDraw = nullptr;
		s_calls.clear();
		s_query.clear();
	}

	void screenRect(GameWindow* w, Int& x, Int& y, Int& wd, Int& ht)
	{
		w->winGetScreenPosition(&x, &y);
		w->winGetSize(&wd, &ht);
	}

	void styleBox(GameWindow* g)
	{
		const Color fill = GameMakeColor(0, 0, 0, 126);	// the map list's own fill and border colours
		const Color border = GameMakeColor(49, 55, 168, 255);
		const Color hilite = GameMakeColor(128, 128, 255, 255);
		const Color white = GameMakeColor(254, 254, 254, 255);
		const Color black = GameMakeColor(0, 0, 0, 255);
		for (Int i = 0; i < MAX_DRAW_DATA; ++i)
		{
			g->winSetEnabledImage(i, nullptr);
			g->winSetDisabledImage(i, nullptr);
			g->winSetHiliteImage(i, nullptr);
			g->winSetEnabledColor(i, fill);
			g->winSetDisabledColor(i, fill);
			g->winSetHiliteColor(i, fill);
			g->winSetEnabledBorderColor(i, border);
			g->winSetDisabledBorderColor(i, border);
			g->winSetHiliteBorderColor(i, hilite);
		}
		g->winSetEnabledTextColors(white, black);
		g->winSetHiliteTextColors(white, black);
		g->winSetDisabledTextColors(GameMakeColor(140, 140, 140, 255), black);
	}
}

namespace ZhrMapSelect
{
	bool on()
	{
		if (s_mode >= 0)
			return s_mode == 1;
		int mode = 0;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterMapSelect");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
		}
		char word[32];
		if (commandLineValue("-remasterMapSelect", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: unknown -remasterMapSelect '%s' (known: on, off); the Options.ini value is used", word);
		}
		if (TheGlobalData && TheGlobalData->m_headless)
			mode = 0;
#if defined(GENONLINE)
		// Generals Online's own map list (MapSelectList) has its own search field and favourites in its own layout; our search
		// box and favourite button were placed for the retail layout and showed as a stray box over GO's map screen.
		if (mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: off, Generals Online's map list has its own search and favourites");
		mode = 0;
#endif
		s_mode = mode;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: %s (map search box, favourites first, larger preview on hover; menus only)", mode ? "on" : "off");
		return mode == 1;
	}

	bool listActive(GameWindow* listbox)
	{
		return listbox != nullptr && listbox == s_list && on();
	}

	bool keep(const AsciiString& mapKey, const UnicodeString& displayName, int pass)
	{
		if (pass == 0 && !isFavourite(mapKey))
			return false;
		if (pass == 1 && isFavourite(mapKey))
			return false;
		return ZhrMapSelectMath::matches(displayName.str(), s_query.str());
	}

	Color favouriteColor()
	{
		return GameMakeColor(255, 200, 60, 255);
	}

	void notePopulate(GameWindow* listbox, Bool useSystemMaps, Bool isMultiplayer, Bool reset)
	{
		if (s_replaying || listbox == nullptr || listbox != s_list)
			return;
		if (reset)
			s_calls.clear();
		PopulateCall c;
		c.useSystemMaps = useSystemMaps;
		c.isMultiplayer = isMultiplayer;
		s_calls.push_back(c);
		// a new fill (e.g. the official / custom maps switch) updates the favourite button after the selection is set
	}

	void release()
	{
		detach();
	}

	void attach(GameWindow* parent, GameWindow* listbox, GameWindow* preview, GameWindow* border, GameWindow* rowSizeRef)
	{
		detach();
		const bool switchOn = on();
		if (!switchOn || parent == nullptr || listbox == nullptr || TheWindowManager == nullptr || TheDisplayStringManager == nullptr)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: map screen left as it is (switch %s, menu %s, list %s)", switchOn ? "on" : "off", parent ? "found" : "missing", listbox ? "found" : "missing");
			return;
		}
		loadFavourites();
		s_parent = parent;
		s_list = listbox;
		s_preview = preview;

		Int px, py, pw, ph;
		screenRect(parent, px, py, pw, ph);
		Int lx, ly, lw, lh;
		screenRect(listbox, lx, ly, lw, lh);
		Int rowH = 21 * TheDisplay->getHeight() / 600;
		if (rowSizeRef)
		{
			Int rx, ry, rw;
			screenRect(rowSizeRef, rx, ry, rw, rowH);
		}
		Int top = ly - 2 * rowH;	// fallback when there is no border window
		if (border)
		{
			Int bx, by, bw, bh;
			screenRect(border, bx, by, bw, bh);
			top = by - std::max(2, rowH / 10) - rowH;
		}
		GameFont* font = listbox->winGetFont();

		// search box: right half of the empty space right of the "Select a map" title, ending where the list ends
		{
			WinInstanceData inst;
			inst.init();
			inst.m_style = GWS_ENTRY_FIELD | GWS_MOUSE_TRACK;
			EntryData ed;
			memset(&ed, 0, sizeof(ed));
			ed.maxTextLen = 40;
			const Int w = lw / 2;
			s_search = TheWindowManager->gogoGadgetTextEntry(parent, WIN_STATUS_ENABLED, lx + lw - w - px, top - py, w, rowH, &inst, &ed, font, TRUE);
			if (s_search)
			{
				styleBox(s_search);
				s_search->winSetTooltip(UnicodeString(L"Type part of a map name to show only matching maps"));
				s_searchDraw = s_search->winGetDrawFunc();
				s_search->winSetDrawFunc(searchDraw);
				s_hint = TheDisplayStringManager->newDisplayString();
				s_hint->setFont(font);
				s_hint->setText(UnicodeString(L"Search maps"));
			}
		}

		// favourite button: above the preview, same width
		if (preview)
		{
			Int vx, vy, vw, vh;
			screenRect(preview, vx, vy, vw, vh);
			WinInstanceData inst;
			inst.init();
			inst.m_style = GWS_PUSH_BUTTON | GWS_MOUSE_TRACK;
			s_favButton = TheWindowManager->gogoGadgetPushButton(parent, WIN_STATUS_ENABLED, vx - px, top - py, vw, rowH, &inst, font, TRUE);
			if (s_favButton)
			{
				styleBox(s_favButton);
				s_favButton->winSetTooltip(UnicodeString(L"Favourite maps are listed first, in gold"));
			}

			// larger preview, shown while the mouse rests on the preview, to the left of it over the list
			Int side = (Int)(2.2f * (Real)std::max(vw, vh));
			side = std::min(side, vx - lx - 6);
			const Int screenH = TheDisplay->getHeight();
			Int bx = vx - 6 - side;
			Int by = vy + vh / 2 - side / 2;
			by = std::max(4, std::min(by, screenH - 4 - side));
			if (side > vw)
			{
				s_big = TheWindowManager->winCreate(parent, WIN_STATUS_ENABLED | WIN_STATUS_NO_INPUT | WIN_STATUS_HIDDEN, bx - px, by - py, side, side, nullptr, nullptr);
				if (s_big)
				{
					s_big->winSetDrawFunc(bigDraw);
					s_previewDraw = preview->winGetDrawFunc();
					preview->winSetDrawFunc(previewDraw);
					s_caption = TheDisplayStringManager->newDisplayString();
					s_caption->setFont(font);
					for (int i = 0; i < MAX_SLOTS; ++i)
					{
						s_numbers[i] = TheDisplayStringManager->newDisplayString();
						s_numbers[i]->setFont(font);
						UnicodeString n;
						n.format(L"%d", i + 1);
						s_numbers[i]->setText(n);
					}
				}
			}
		}
		if (s_demo.active)
		{
			if (!s_demo.fav.isEmpty() && TheMapCache)
			{
				for (MapCache::iterator it = TheMapCache->begin(); it != TheMapCache->end(); ++it)
				{
					const std::string k = ZhrMapSelectMath::lower(it->first.str());
					if (ZhrMapSelectMath::matches(it->second.m_displayName.str(), s_demo.fav.str()) && std::find(s_favourites.begin(), s_favourites.end(), k) == s_favourites.end())
						s_favourites.push_back(k);
				}
			}
			if (!s_demo.search.isEmpty() && s_search)
			{
				s_query = s_demo.search;
				GadgetTextEntrySetText(s_search, s_query);
			}
		}

		// where the new controls are (screen pixels), for tests that click or type into them
		{
			Int x, y, w, h;
			if (s_search) { screenRect(s_search, x, y, w, h); NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: search box at %d,%d size %dx%d", x, y, w, h); }
			if (s_favButton) { screenRect(s_favButton, x, y, w, h); NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: favourite button at %d,%d size %dx%d", x, y, w, h); }
			if (s_preview) { screenRect(s_preview, x, y, w, h); NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: preview at %d,%d size %dx%d", x, y, w, h); }
			if (s_big) { screenRect(s_big, x, y, w, h); NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: larger preview at %d,%d size %dx%d", x, y, w, h); }
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: map screen controls added (search %s, favourite button %s, larger preview %s; %d favourite(s))",
			s_search ? "yes" : "no", s_favButton ? "yes" : "no", s_big ? "yes" : "no", (int)s_favourites.size());
	}

	bool listEmpty()
	{
		return s_list != nullptr && GadgetListBoxGetNumEntries(s_list) <= 0;
	}

	bool handleSystem(GameWindow* window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2, WindowMsgHandledType* result)
	{
		if (s_parent == nullptr || window != s_parent)
			return false;
		switch (msg)
		{
			case GWM_DESTROY:
				detach();
				return false;	// the menu does its own clean-up too

			case GEM_UPDATE_TEXT:
			case GEM_EDIT_DONE:
				if ((GameWindow*)mData1 == s_search && s_search)
				{
					UnicodeString q = GadgetTextEntryGetText(s_search);
					if (msg == GEM_UPDATE_TEXT && q.compare(s_query) != 0)
					{
						s_query = q;
						refill();
					}
					*result = MSG_HANDLED;
					return true;
				}
				return false;

			case GLM_SELECTED:
				if ((GameWindow*)mData1 == s_list)
					updateFavButton();
				return false;	// the menu updates its preview as always

			case GBM_SELECTED:
			{
				GameWindow* control = (GameWindow*)mData1;
				if (control != nullptr && control == s_favButton)
				{
					const AsciiString map = selectedMap();
					if (!map.isEmpty())
					{
						const std::string k = ZhrMapSelectMath::lower(map.str());
						std::vector<std::string>::iterator it = std::find(s_favourites.begin(), s_favourites.end(), k);
						const bool wasFav = it != s_favourites.end();
						if (wasFav)
							s_favourites.erase(it);
						else
							s_favourites.push_back(k);
						saveFavourites();
						NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect: '%s' %s favourites (%d now)", map.str(), wasFav ? "removed from" : "added to", (int)s_favourites.size());
						refill();
					}
					*result = MSG_HANDLED;
					return true;
				}
				// with the search showing no map, OK has nothing to pick: ignore it
				if (control != nullptr && listEmpty())
				{
					const AsciiString& name = control->winGetInstanceData()->m_decoratedNameString;
					if (name.endsWith(":ButtonOK"))
					{
						*result = MSG_HANDLED;
						return true;
					}
				}
				return false;
			}
		}
		return false;
	}

	void demoMainMenuTick()
	{
		parseDemo();
		if (!s_demo.active || s_demo.stage != 0 || TheShell == nullptr)	// also with the switch off: the classic screen for before/after pictures
			return;
		if (++s_demo.frames < 120)	// let the main menu settle first
			return;
		s_demo.stage = 1;
		s_demo.frames = 0;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect demo: opening the skirmish screen");
		TheShell->push("Menus/SkirmishGameOptionsMenu.wnd");
	}

	void demoSkirmishTick()
	{
		if (!s_demo.active || s_demo.stage != 1)
			return;
		if (++s_demo.frames < 60)
			return;
		GameWindow* button = TheWindowManager->winGetWindowFromId(nullptr, TheNameKeyGenerator->nameToKey("SkirmishGameOptionsMenu.wnd:ButtonSelectMap"));
		GameWindow* parent = TheWindowManager->winGetWindowFromId(nullptr, TheNameKeyGenerator->nameToKey("SkirmishGameOptionsMenu.wnd:SkirmishGameOptionsMenuParent"));
		if (button == nullptr || parent == nullptr)
			return;
		s_demo.stage = 2;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapSelect demo: opening the map select screen");
		TheWindowManager->winSendSystemMsg(parent, GBM_SELECTED, (WindowMsgData)button, button->winGetWindowId());
	}
}
