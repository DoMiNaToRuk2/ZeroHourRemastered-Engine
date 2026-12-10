/*
**	0 Hour Remastered: the add-on table FILE format (upgrade parts on vehicles, infantry gear, building parts).
**
**	Plain C++ (std only, no engine types) so tools and an offline self-test can compile it on its own.
**	Used by W3DModelDraw (draw code only: never logic, never an INI, nothing saved).
**
**	Files: remaster\addons\*.txt, read through the game's file system, so they come from
**	GameData\RemasterModels\*.hdbig (mounted with the add-on models) or, for quick tests, loose files in
**	GameData\remaster\addons\. Made by tools\w3d\addons_table.py from tools\w3d\addons\<faction>_<kind>.json.
**
**	One row per line, '#' or ';' starts a comment, tokens separated by spaces or tabs; a name with spaces goes in
**	double quotes (infantry bones: "AIRNGR SPINE1"; shown= values cannot have spaces):
**
**	  <model> <upgrades> <addOn> <bone> [shown=PART] [need=FLAG,FLAG] [not=FLAG,FLAG] [hide=dead,build,rubble,sold,contained|none]
**
**	  model     W3D model name of a condition state (case-insensitive), e.g. NICOLRAN_SKN or ABBarracks_D
**	  upgrades  upgrade template name(s), comma separated (any one is enough); '-' = always shown (no upgrade needed)
**	  addOn     add-on mesh = art\w3d\<addOn>.w3d; must start with ZHR_ and be at most 15 characters
**	  bone      an EXISTING bone of the model (never a new bone); the add-on follows it in every animation
**	  shown=    a part of the model that must be visible (e.g. the Quad Cannon's crate-tier turret TURRETUP01)
**	  need=     model-condition flags that must ALL be set (e.g. need=REALLY_DAMAGED)
**	  not=      model-condition flags that must ALL be clear (e.g. not=DAMAGED,REALLY_DAMAGED = pristine only)
**	  hide=     when to hide (default dead,build,rubble,sold):
**	            dead      the unit is dead or dying
**	            build     the building is not finished (awaiting / partially / actively being constructed)
**	            rubble    the building is rubble or has collapsed
**	            sold      the building is being sold
**	            contained the unit is inside a building, transport or tunnel
**	            none      never hide for these reasons
*/

#pragma once

#include <cctype>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

enum
{
	ZHR_ADDON_HIDE_DEAD = 1,
	ZHR_ADDON_HIDE_BUILD = 2,
	ZHR_ADDON_HIDE_RUBBLE = 4,
	ZHR_ADDON_HIDE_SOLD = 8,
	ZHR_ADDON_HIDE_CONTAINED = 16,
	ZHR_ADDON_HIDE_DEFAULT = ZHR_ADDON_HIDE_DEAD | ZHR_ADDON_HIDE_BUILD | ZHR_ADDON_HIDE_RUBBLE | ZHR_ADDON_HIDE_SOLD,
};

struct W3DRemasterAddOnRow
{
	std::string model;
	std::vector<std::string> upgrades;	///< empty = always shown
	std::string addOn;
	std::string bone;
	std::string whenShown;							///< empty = no part condition
	std::vector<std::string> need;			///< model-condition flag names that must all be set
	std::vector<std::string> notFlags;	///< model-condition flag names that must all be clear
	unsigned hide = 0;
	std::string source;									///< file name, for log lines
	int line = 0;
};

inline bool W3DRemasterAddOnEqualNoCase(const std::string& a, const std::string& b)
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); ++i)
		if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
			return false;
	return true;
}

inline void W3DRemasterAddOnSplit(const std::string& s, char sep, std::vector<std::string>& out)
{
	size_t start = 0;
	while (start <= s.size())
	{
		size_t end = s.find(sep, start);
		if (end == std::string::npos)
			end = s.size();
		if (end > start)
			out.push_back(s.substr(start, end - start));
		start = end + 1;
	}
}

/// Parses one table file. Good rows are appended to `rows`; every bad line adds a message to `errors` and is skipped.
/// `isFlagName` (may be nullptr) checks a model-condition flag name. Returns the number of rows added.
inline int W3DRemasterParseAddOnTable(const char* text, size_t len, const char* source,
	std::vector<W3DRemasterAddOnRow>& rows, std::vector<std::string>& errors, bool (*isFlagName)(const char*))
{
	int added = 0;
	int lineNo = 0;
	size_t pos = 0;
	while (pos < len)
	{
		size_t eol = pos;
		while (eol < len && text[eol] != '\n' && text[eol] != '\r')
			++eol;
		std::string line(text + pos, eol - pos);
		++lineNo;
		pos = eol;
		if (pos < len && text[pos] == '\r')
			++pos;
		if (pos < len && text[pos] == '\n')
			++pos;
		if (lineNo == 1 && line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF)
			line.erase(0, 3);	// UTF-8 BOM
		const size_t hash = line.find_first_of("#;");
		if (hash != std::string::npos)
			line.erase(hash);

		std::vector<std::string> tok;
		{
			size_t i = 0;
			while (i < line.size())
			{
				while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
					++i;
				if (i < line.size() && line[i] == '"')
				{
					// "a name with spaces" (infantry bones are called e.g. "AIRNGR SPINE1")
					size_t j = line.find('"', i + 1);
					if (j == std::string::npos)
						j = line.size();
					tok.push_back(line.substr(i + 1, j - i - 1));
					i = j + 1;
					continue;
				}
				size_t j = i;
				while (j < line.size() && line[j] != ' ' && line[j] != '\t')
					++j;
				if (j > i)
					tok.push_back(line.substr(i, j - i));
				i = j;
			}
		}
		if (tok.empty())
			continue;

		const std::string where = std::string(source ? source : "?") + " line " + std::to_string(lineNo) + ": ";
		if (tok.size() < 4)
		{
			errors.push_back(where + "need at least 4 fields: model upgrades addOn bone");
			continue;
		}
		W3DRemasterAddOnRow row;
		row.model = tok[0];
		if (tok[1] != "-")
			W3DRemasterAddOnSplit(tok[1], ',', row.upgrades);
		row.addOn = tok[2];
		row.bone = tok[3];
		row.hide = ZHR_ADDON_HIDE_DEFAULT;
		row.source = source ? source : "";
		row.line = lineNo;

		bool ok = true;
		if (row.addOn.size() < 5 || row.addOn.size() > 15 || !W3DRemasterAddOnEqualNoCase(row.addOn.substr(0, 4), "ZHR_"))
		{
			errors.push_back(where + "add-on name '" + row.addOn + "' must start with ZHR_ and be 5-15 characters");
			ok = false;
		}
		if (W3DRemasterAddOnEqualNoCase(row.bone.substr(0, 4), "ZHR_"))
		{
			errors.push_back(where + "bone '" + row.bone + "' is an add-on name; use an existing bone of the model");
			ok = false;
		}
		for (size_t t = 4; t < tok.size() && ok; ++t)
		{
			const size_t eq = tok[t].find('=');
			const std::string key = eq == std::string::npos ? tok[t] : tok[t].substr(0, eq);
			const std::string value = eq == std::string::npos ? std::string() : tok[t].substr(eq + 1);
			if (W3DRemasterAddOnEqualNoCase(key, "shown") && !value.empty())
				row.whenShown = value;
			else if (W3DRemasterAddOnEqualNoCase(key, "need") || W3DRemasterAddOnEqualNoCase(key, "not"))
			{
				std::vector<std::string>& list = W3DRemasterAddOnEqualNoCase(key, "need") ? row.need : row.notFlags;
				std::vector<std::string> names;
				W3DRemasterAddOnSplit(value, ',', names);
				if (names.empty())
				{
					errors.push_back(where + key + "= has no flag names");
					ok = false;
				}
				for (size_t n = 0; n < names.size() && ok; ++n)
				{
					if (isFlagName && !isFlagName(names[n].c_str()))
					{
						errors.push_back(where + "unknown model-condition flag '" + names[n] + "'");
						ok = false;
					}
					list.push_back(names[n]);
				}
			}
			else if (W3DRemasterAddOnEqualNoCase(key, "hide"))
			{
				std::vector<std::string> names;
				W3DRemasterAddOnSplit(value, ',', names);
				row.hide = 0;
				for (size_t n = 0; n < names.size() && ok; ++n)
				{
					const std::string& h = names[n];
					if (W3DRemasterAddOnEqualNoCase(h, "dead")) row.hide |= ZHR_ADDON_HIDE_DEAD;
					else if (W3DRemasterAddOnEqualNoCase(h, "build")) row.hide |= ZHR_ADDON_HIDE_BUILD;
					else if (W3DRemasterAddOnEqualNoCase(h, "rubble")) row.hide |= ZHR_ADDON_HIDE_RUBBLE;
					else if (W3DRemasterAddOnEqualNoCase(h, "sold")) row.hide |= ZHR_ADDON_HIDE_SOLD;
					else if (W3DRemasterAddOnEqualNoCase(h, "contained")) row.hide |= ZHR_ADDON_HIDE_CONTAINED;
					else if (W3DRemasterAddOnEqualNoCase(h, "none")) {}
					else
					{
						errors.push_back(where + "unknown hide reason '" + h + "' (dead, build, rubble, sold, contained, none)");
						ok = false;
					}
				}
			}
			else
			{
				errors.push_back(where + "unknown option '" + tok[t] + "' (shown=, need=, not=, hide=)");
				ok = false;
			}
		}
		if (!ok)
			continue;
		rows.push_back(row);
		++added;
	}
	return added;
}
