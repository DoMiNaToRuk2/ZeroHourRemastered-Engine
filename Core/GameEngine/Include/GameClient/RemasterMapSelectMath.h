// 0 Hour Remastered (mapselect track): pure helpers for the map-select search box and favourites.
// No engine types, so the offline self-test can compile this header on its own.
// Menu/UI only: nothing here is read by the game logic, replays or multiplayer sync.
#pragma once

#include <string>
#include <vector>
#include <algorithm>
#include <cwchar>

namespace ZhrMapSelectMath
{
	/// Lower-case one character for matching (ASCII and Latin-1 letters).
	inline wchar_t fold(wchar_t c)
	{
		if (c >= L'A' && c <= L'Z')
			return (wchar_t)(c - L'A' + L'a');
		if (c >= 0xC0 && c <= 0xDE && c != 0xD7)
			return (wchar_t)(c + 0x20);
		return c;
	}

	inline bool isSpace(wchar_t c) { return c == L' ' || c == L'\t'; }

	/// True when every word of the query (split at spaces) appears somewhere in the name, ignoring case.
	/// An empty query matches everything. "tour isl" matches "Tournament Island".
	inline bool matches(const wchar_t* name, const wchar_t* query)
	{
		if (query == nullptr)
			return true;
		if (name == nullptr)
			name = L"";
		std::wstring n;
		for (const wchar_t* p = name; *p; ++p)
			n.push_back(fold(*p));
		const wchar_t* q = query;
		while (*q)
		{
			while (*q && isSpace(*q))
				++q;
			if (!*q)
				break;
			std::wstring word;
			while (*q && !isSpace(*q))
				word.push_back(fold(*q++));
			if (n.find(word) == std::wstring::npos)
				return false;
		}
		return true;
	}

	inline std::string lower(const std::string& s)
	{
		std::string r(s);
		for (size_t i = 0; i < r.size(); ++i)
			if (r[i] >= 'A' && r[i] <= 'Z')
				r[i] = (char)(r[i] - 'A' + 'a');
		return r;
	}

	inline std::string trim(const std::string& s)
	{
		size_t a = 0, b = s.size();
		while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
			++a;
		while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
			--b;
		return s.substr(a, b - a);
	}

	static const char* const kUserDataToken = "<userdata>\\";

	/// Map key as kept in the favourites file: custom maps lose the (portable) user-data folder in front,
	/// so the favourites still work when the game folder is moved.
	inline std::string toStored(const std::string& key, const std::string& userDataLower)
	{
		std::string k = lower(key);
		if (!userDataLower.empty() && k.compare(0, userDataLower.size(), userDataLower) == 0)
			return std::string(kUserDataToken) + k.substr(userDataLower.size());
		return k;
	}

	inline std::string fromStored(const std::string& stored, const std::string& userDataLower)
	{
		const std::string tok(kUserDataToken);
		if (stored.compare(0, tok.size(), tok) == 0)
			return userDataLower + lower(stored.substr(tok.size()));
		return lower(stored);
	}

	/// Reads "Favourite = <map>" lines (any case, spaces allowed, ';' or '#' comments). Duplicates are dropped.
	inline std::vector<std::string> parseFavourites(const std::string& text)
	{
		std::vector<std::string> out;
		size_t pos = 0;
		while (pos <= text.size())
		{
			size_t end = text.find('\n', pos);
			if (end == std::string::npos)
				end = text.size();
			const std::string line = trim(text.substr(pos, end - pos));
			pos = end + 1;
			if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[')
				continue;
			const size_t eq = line.find('=');
			if (eq == std::string::npos)
				continue;
			if (lower(trim(line.substr(0, eq))) != "favourite")
				continue;
			const std::string v = lower(trim(line.substr(eq + 1)));
			if (!v.empty() && std::find(out.begin(), out.end(), v) == out.end())
				out.push_back(v);
		}
		return out;
	}

	inline std::string writeFavourites(const std::vector<std::string>& stored)
	{
		std::string s = "; Zero Hour Remastered - favourite maps (the Add to favourites button on the map-select screen). One map per line.\r\n[Favourites]\r\n";
		for (size_t i = 0; i < stored.size(); ++i)
			s += "Favourite = " + stored[i] + "\r\n";
		return s;
	}
}
