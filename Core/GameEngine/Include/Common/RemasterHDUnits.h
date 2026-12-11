/*
**	0 Hour Remastered: "HD unit models" switch (RemasterHDUnits), separate from "Rounder tyres" (RemasterHDModels).
**
**	Pack: GameData\RemasterModels\0HR_HDUnits*.hdbig (e.g. 0HR_HDUnits.hdbig with the replacement models + their
**	0hr_modelmanifest.txt, and 0HR_HDUnitsParts.hdbig or the same archive with the ZHR_X detail parts, their textures and the
**	add-on table remaster\addons\hd_*.txt). Every archive whose name starts with "0HR_HDUnits" belongs to this switch only:
**	  - RemasterHDUnits off (default, also when the key is missing): never opened, nothing from it is mounted or read.
**	  - RemasterHDUnits on: its replacement models are checked against the ORIGINAL models (the same rule as the rounder-tyre
**	    pack: original size + CRC-32, bones / HLOD / animations / mesh names and flags byte-identical) BEFORE the rounder-tyre
**	    pack is mounted, and are put in front of everything AFTER it, so an HD unit's model wins over the rounder-tyre copy of
**	    the same model (its own tyres then). Its parts / textures / table mount as new names only (never shadow a file).
**	  - The rounder-tyre loader (RemasterHDModels) and the add-on loader (upgrade parts, road wheels, debris, tank deaths)
**	    skip these archives, so RemasterHDModels keeps loading only the round-wheel pack exactly as before.
**	Add-on table rows: rows from a table file whose name starts with "hd_" are used only when RemasterHDUnits is on; the
**	built-in rows and the rows of every other file only when RemasterUpgradeParts is on.
**
**	Plain rules only (no engine types), so the offline self-test can include this header as the game does.
*/
#pragma once

#include <string.h>
#include <ctype.h>

/// The archive name prefix of the HD-units pack (case-insensitive, file name only).
#define ZHR_HDUNITS_ARCHIVE_PREFIX "0hr_hdunits"

/// The Options.ini value (0/1) overridden by a command-line switch ("on"/"yes"/"1" or "off"/"no"/"0"; anything else = keep).
inline bool RemasterHDUnits_SwitchOn(int optionValue, const char* commandLine)
{
	if (commandLine != nullptr && *commandLine)
	{
		if (_stricmp(commandLine, "on") == 0 || _stricmp(commandLine, "yes") == 0 || _stricmp(commandLine, "1") == 0)
			return true;
		if (_stricmp(commandLine, "off") == 0 || _stricmp(commandLine, "no") == 0 || _stricmp(commandLine, "0") == 0)
			return false;
	}
	return optionValue != 0;
}

/// The file name part of a path (after the last \ or /).
inline const char* RemasterHDUnits_BaseName(const char* path)
{
	const char* base = path;
	for (const char* p = path; p && *p; ++p)
		if (*p == '\\' || *p == '/')
			base = p + 1;
	return base;
}

inline bool RemasterHDUnits_StartsNoCase(const char* s, const char* prefix)
{
	return s != nullptr && _strnicmp(s, prefix, strlen(prefix)) == 0;
}

inline bool RemasterHDUnits_EndsNoCase(const char* s, const char* suffix)
{
	const size_t n = s ? strlen(s) : 0, m = strlen(suffix);
	return n >= m && _stricmp(s + n - m, suffix) == 0;
}

/// Is this archive (path or name) part of the HD-units pack? Only "0HR_HDUnits*.hdbig".
inline bool RemasterHDUnits_IsPackArchive(const char* archivePath)
{
	const char* base = RemasterHDUnits_BaseName(archivePath);
	return RemasterHDUnits_StartsNoCase(base, ZHR_HDUNITS_ARCHIVE_PREFIX) && RemasterHDUnits_EndsNoCase(base, ".hdbig");
}

/// Which files of an HD-units archive are mounted as NEW names (lower-case path): its ZHR_ parts, their textures and its
/// add-on table (remaster\addons\hd_*.txt). Replacement models (art\w3d\<stock name>.w3d) go through the manifest check.
inline bool RemasterHDUnits_IsPartPath(const char* lowerPath)
{
	if (RemasterHDUnits_StartsNoCase(lowerPath, "art\\w3d\\zhr_") && RemasterHDUnits_EndsNoCase(lowerPath, ".w3d"))
		return true;
	if (RemasterHDUnits_StartsNoCase(lowerPath, "art\\textures\\zhr_") && (RemasterHDUnits_EndsNoCase(lowerPath, ".tga") || RemasterHDUnits_EndsNoCase(lowerPath, ".dds")))
		return true;
	return RemasterHDUnits_StartsNoCase(lowerPath, "remaster\\addons\\hd_") && RemasterHDUnits_EndsNoCase(lowerPath, ".txt");
}

/// Is an add-on table file (remaster\addons\<name>.txt) an HD-units table? (name starts with "hd_")
inline bool RemasterHDUnits_IsTableFile(const char* tablePath)
{
	return RemasterHDUnits_StartsNoCase(RemasterHDUnits_BaseName(tablePath), "hd_");
}

/// Are the rows of this table file used? builtIn = the compiled-in rows.
inline bool RemasterHDUnits_UseTableRows(const char* tablePath, bool builtIn, bool upgradePartsOn, bool hdUnitsOn)
{
	if (builtIn)
		return upgradePartsOn;
	return RemasterHDUnits_IsTableFile(tablePath) ? hdUnitsOn : upgradePartsOn;
}
