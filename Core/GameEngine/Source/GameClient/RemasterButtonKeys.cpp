// 0 Hour Remastered (uifix): the player's own letters for the command-bar buttons. See RemasterButtonKeys.h.
// Client only - never read by the game logic, replays or multiplayer sync (a pressed button sends what a click sends).

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/RemasterButtonKeys.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/Keyboard.h"

#include <ctype.h>
#include <string>
#include <vector>
#include <wctype.h>

RemasterButtonKeyPressedFunc TheRemasterButtonKeyPressed = nullptr;

namespace
{
	struct Override
	{
		std::string label;	///< lower case
		AsciiString original;	///< as written
		Int key;
	};
	std::vector<Override> s_overrides;

	std::string lower(const char *s)
	{
		std::string r = s ? s : "";
		for (char &c : r)
			c = (char)tolower((unsigned char)c);
		return r;
	}

	/// The character a key makes for buttons, as HotKeyTranslator reads it (getPrintableKey, no shift); 0 for KEY_NONE.
	WideChar keyChar(Int key)
	{
		if (key == KEY_NONE)
			return 0;
		WideChar c = TheKeyboard ? TheKeyboard->getPrintableKey((KeyDefType)key, 0) : 0;
		if (c == 0)
		{
			// no keyboard yet: the US layout (only letters and digits are allowed)
			static const struct { Int key; char c; } kUs[] = {
				{ KEY_A, 'a' }, { KEY_B, 'b' }, { KEY_C, 'c' }, { KEY_D, 'd' }, { KEY_E, 'e' }, { KEY_F, 'f' }, { KEY_G, 'g' },
				{ KEY_H, 'h' }, { KEY_I, 'i' }, { KEY_J, 'j' }, { KEY_K, 'k' }, { KEY_L, 'l' }, { KEY_M, 'm' }, { KEY_N, 'n' },
				{ KEY_O, 'o' }, { KEY_P, 'p' }, { KEY_Q, 'q' }, { KEY_R, 'r' }, { KEY_S, 's' }, { KEY_T, 't' }, { KEY_U, 'u' },
				{ KEY_V, 'v' }, { KEY_W, 'w' }, { KEY_X, 'x' }, { KEY_Y, 'y' }, { KEY_Z, 'z' }, { KEY_0, '0' }, { KEY_1, '1' },
				{ KEY_2, '2' }, { KEY_3, '3' }, { KEY_4, '4' }, { KEY_5, '5' }, { KEY_6, '6' }, { KEY_7, '7' }, { KEY_8, '8' },
				{ KEY_9, '9' } };
			for (const auto &k : kUs)
				if (k.key == key)
					return (WideChar)k.c;
		}
		return c;
	}

	bool buttonKey(Int key)
	{
		if (key == KEY_NONE)
			return true;
		static const Int kKeys[] = { KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
			KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
			KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9 };
		for (Int k : kKeys)
			if (k == key)
				return true;
		return false;
	}
}

void RemasterButtonKeys_Clear()
{
	s_overrides.clear();
}

Bool RemasterButtonKeys_Set(const char *label, Int key)
{
	if (label == nullptr || *label == 0 || !buttonKey(key))
		return FALSE;
	const std::string l = lower(label);
	for (Override &o : s_overrides)
	{
		if (o.label == l)
		{
			o.key = key;
			return TRUE;
		}
	}
	Override o;
	o.label = l;
	o.original = label;
	o.key = key;
	s_overrides.push_back(o);
	return TRUE;
}

Int RemasterButtonKeys_Count()
{
	return (Int)s_overrides.size();
}

Bool RemasterButtonKeys_Get(Int n, AsciiString &label, Int &key)
{
	if (n < 0 || n >= (Int)s_overrides.size())
		return FALSE;
	label = s_overrides[n].original;
	key = s_overrides[n].key;
	return TRUE;
}

UnicodeString RemasterButtonKeys_MoveAmp(const UnicodeString &text, WideChar ch)
{
	// the text without its (first) '&' marker
	std::wstring t;
	bool removed = false;
	for (const WideChar *p = text.str(); p && *p; ++p)
	{
		if (!removed && *p == L'&' && p[1] != 0)
		{
			removed = true;
			continue;
		}
		t.push_back(*p);
	}
	if (ch != 0)
	{
		const wint_t want = towupper(ch);
		size_t at = std::wstring::npos;
		for (size_t i = 0; i < t.size(); ++i)
		{
			if ((wint_t)towupper(t[i]) == want)
			{
				at = i;
				break;
			}
		}
		if (at != std::wstring::npos)
			t.insert(at, 1, L'&');
		else
		{
			t += L" (&";
			t.push_back((wchar_t)towupper(ch));
			t += L")";
		}
	}
	UnicodeString r;
	r.set(t.c_str());
	return r;
}

Bool RemasterButtonKeys_Relabel(const AsciiString &label, UnicodeString &text)
{
	if (s_overrides.empty() || label.isEmpty())
		return FALSE;
	const std::string l = lower(label.str());
	for (const Override &o : s_overrides)
	{
		if (o.label == l)
		{
			text = RemasterButtonKeys_MoveAmp(text, keyChar(o.key));
			return TRUE;
		}
	}
	return FALSE;
}
