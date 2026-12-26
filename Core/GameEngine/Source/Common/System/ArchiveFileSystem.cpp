/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

//----------------------------------------------------------------------------
//
//                       Westwood Studios Pacific.
//
//                       Confidential Information
//                Copyright (C) 2001 - All Rights Reserved
//
//----------------------------------------------------------------------------
//
// Project:   Generals
//
// Module:    Game Engine Common
//
// File name: ArchiveFileSystem.cpp
//
// Created:   11/26/01 TR
//
//----------------------------------------------------------------------------

//----------------------------------------------------------------------------
//         Includes
//----------------------------------------------------------------------------

#include "PreRTS.h"
#if defined(GENONLINE)
#include <algorithm>
#include <cctype>
#include <vector>
#include <set>
#include <string>
#endif
#include "Common/ArchiveFile.h"
#include "Common/ArchiveFileSystem.h"
#include "Common/AsciiString.h"
#if defined(GENONLINE)
#include "Common/LocalFileSystem.h"
#endif
#include "Common/PerfTimer.h"
#include "Common/RemasterHDUnits.h"
#include "Common/OptionPreferences.h"
#include "Common/GlobalData.h"
#include "Common/LocalFileSystem.h"

#include <map>
#include <string>
#include <vector>
#if defined(GENONLINE)
#include "Common/Registry.h"
#include "../GenOnlineInclude.h"
#include "../GenOnlineInit.h"
#include "GameNetwork/GenOnline/GenOnlineClientFile.h"
#endif
#if defined(GENONLINE)
#include "gitinfo.h"
#endif


//----------------------------------------------------------------------------
//         Externals
//----------------------------------------------------------------------------



//----------------------------------------------------------------------------
//         Defines
//----------------------------------------------------------------------------



//----------------------------------------------------------------------------
//         Private Types
//----------------------------------------------------------------------------


//----------------------------------------------------------------------------
//         Private Data
//----------------------------------------------------------------------------



//----------------------------------------------------------------------------
//         Public Data
//----------------------------------------------------------------------------

ArchiveFileSystem *TheArchiveFileSystem = nullptr;


//----------------------------------------------------------------------------
//         Private Prototypes
//----------------------------------------------------------------------------



//----------------------------------------------------------------------------
//         Private Functions
//----------------------------------------------------------------------------

#if defined(GENONLINE)
static AsciiString getBaseFilename(const AsciiString& path)
{
	const char* str = path.str();
	const char* p1 = strrchr(str, '\\');
	const char* p2 = strrchr(str, '/');
	const char* sep = (p1 == nullptr) ? p2 : ((p2 == nullptr) ? p1 : ((p1 > p2) ? p1 : p2));
	return sep ? AsciiString(sep + 1) : path;
}

#endif


//----------------------------------------------------------------------------
//         Public Functions
//----------------------------------------------------------------------------

//------------------------------------------------------
// ArchivedFileInfo
//------------------------------------------------------
ArchiveFileSystem::ArchiveFileSystem()
{
}

ArchiveFileSystem::~ArchiveFileSystem()
{
	ArchiveFileMap::iterator iter = m_archiveFileMap.begin();
	while (iter != m_archiveFileMap.end()) {
		ArchiveFile *file = iter->second;
		delete file;
		iter++;
	}
#if defined(GENONLINE)
	for (size_t i = 0; i < m_unmountedArchives.size(); ++i)
	{
		delete m_unmountedArchives[i];
	}
	delete m_mapArchive;
	delete m_retiredMapArchive;
#endif
}

#if defined(GENONLINE)
void ArchiveFileSystem::loadIntoDirectoryTree(ArchiveFile *archiveFile, Int priority)
#else
void ArchiveFileSystem::loadIntoDirectoryTree(ArchiveFile *archiveFile, Bool overwrite)
#endif
{
#if defined(GENONLINE)
	archiveFile->setPriority(priority);
	Int shadowedFiles = 0;
#endif

	FilenameList filenameList;

	archiveFile->getFileListInDirectory("", "", "*", filenameList, TRUE);

	FilenameListIter it = filenameList.begin();

	while (it != filenameList.end())
	{
		ArchivedDirectoryInfo *dirInfo = &m_rootDirectory;

		AsciiString path;
		AsciiString token;
		AsciiString tokenizer = *it;
		tokenizer.toLower();
		tokenizer.nextToken(&token, "\\/");

		while (!tokenizer.isEmpty())
		{
			path.concat(token);
			path.concat('\\');

			ArchivedDirectoryInfoMap::iterator tempiter = dirInfo->m_directories.find(token);
			if (tempiter == dirInfo->m_directories.end())
			{
				dirInfo = &(dirInfo->m_directories[token]);
				dirInfo->m_path = path;
				dirInfo->m_directoryName = token;
			}
			else
			{
				dirInfo = &tempiter->second;
			}

			tokenizer.nextToken(&token, "\\/");
		}

#if defined(GENONLINE)
		// Insert behind every archive of the same or a lower priority number, so the first one mounted wins on equal priority.
		// A plain insert goes to the end of the range of equal keys, the range is rebuilt when the new archive belongs in front of others.
		std::pair<ArchivedFileLocationMap::iterator, ArchivedFileLocationMap::iterator> range = dirInfo->m_files.equal_range(token);
		std::vector<ArchiveFile*> ordered;
		for (ArchivedFileLocationMap::iterator rangeIt = range.first; rangeIt != range.second; ++rangeIt)
			ordered.push_back(rangeIt->second);

		size_t position = 0;
		while (position < ordered.size() && ordered[position]->getPriority() <= priority)
			++position;

		if (position > 0)
			++shadowedFiles;

		if (position == ordered.size())
#else
		ArchivedFileLocationMap::iterator fileIt;
		if (overwrite)
#endif
		{
#if defined(GENONLINE)
			dirInfo->m_files.insert(std::make_pair(token, archiveFile));
#else
			// When overwriting, try place the new value at the beginning of the key list.
			fileIt = dirInfo->m_files.lower_bound(token);
#endif
		}
		else
		{
#if defined(GENONLINE)
			ordered.insert(ordered.begin() + position, archiveFile);
			dirInfo->m_files.erase(range.first, range.second);
			for (size_t k = 0; k < ordered.size(); ++k)
				dirInfo->m_files.insert(std::make_pair(token, ordered[k]));
#else
			// Append to the end of the key list.
			fileIt = dirInfo->m_files.end();
#endif
		}

#if defined(GENONLINE)
		DEBUG_LOG(("ArchiveFileSystem::loadIntoDirectoryTree - adding file %s, archived in %s, priority %d", it->str(), archiveFile->getName().str(), priority));

		it++;
	}

	archiveFile->setShadowedFiles(shadowedFiles);
}

const char* ArchiveFileSystem::getPriorityTierName(Int priority, Bool zeroHour)
{
	if (priority == ARCHIVE_PRIORITY_EXCLUDED)
		return "excluded";
	if (priority >= ARCHIVE_PRIORITY_RETAIL_GENERALS)
		return "retail Generals";
	if (priority >= ARCHIVE_PRIORITY_RETAIL)
		return zeroHour ? "retail Zero Hour" : "retail Generals";
	if (priority >= ARCHIVE_PRIORITY_DATA)
		return "data pack";
	if (priority >= ARCHIVE_PRIORITY_GAME_FOLDER_GENERALS)
		return "Generals folder mod";
	if (priority >= ARCHIVE_PRIORITY_GAME_FOLDER)
		return "game folder mod";
	return "mod";
}

std::string ArchiveFileSystem::formatMountSummary(const std::string& folder, Int retail, Int other, Int excluded, const char* retailTier)
{
	std::string line = "Mounted " + (folder.empty() ? std::string("game folder") : folder) + ": " + std::to_string(retail + other) + " archives";
	if (retail > 0)
		line += ", " + std::to_string(retail) + " " + retailTier;
	if (other > 0)
		line += ", " + std::to_string(other) + " not retail";
	if (excluded > 0)
		line += ", " + std::to_string(excluded) + " excluded";
	return line;
}

// Retail archive names, without the extension and in lower case. Only the language of the game counts as retail.
static void addRetailNames(std::set<std::string>& names, Bool zeroHour)
{
	auto add = [&names](const std::string& name)
	{
		std::string lower = name;
		for (char& c : lower)
			c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
		names.insert(lower);
	};

	const std::string language = GetRegistryLanguage().str();

	if (zeroHour)
	{
		add(language + "ZH");
		add("Audio" + language + "ZH");
		add("Speech" + language + "ZH");
		add("W3D" + language + "ZH");
		for (const char* name : { "AudioZH", "INIZH", "MapsZH", "Music", "MusicZH", "ShadersZH", "SpeechZH", "TerrainZH", "TexturesZH", "W3DZH", "WindowZH", "gensecZH",
			"PatchData", "PatchINI", "PatchWindow", "PatchZH" })
			add(name);
	}
	else
	{
		add(language);
		add("Audio" + language);
		add("Speech" + language);
		for (const char* name : { "Audio", "INI", "Music", "Patch", "PatchData", "PatchINI", "PatchWindow", "Speech", "Terrain", "Textures", "W3D", "Window", "gensec", "maps", "shaders" })
			add(name);
	}
}

Bool ArchiveFileSystem::isGeneralsArchivePath(const AsciiString& path, Bool generalsFolder)
{
	if (generalsFolder)
		return TRUE;

	AsciiString lowerPath = path;
	lowerPath.toLower();
	return strstr(lowerPath.str(), "zh_generals\\") != nullptr || strstr(lowerPath.str(), "zh_generals/") != nullptr;
}

Bool ArchiveFileSystem::isRetailArchive(const AsciiString& path, Bool generalsFolder, Bool zeroHour)
{
	static std::set<std::string> zeroHourNames;
	static std::set<std::string> generalsNames;
	if (zeroHourNames.empty())
	{
		addRetailNames(zeroHourNames, TRUE);
		addRetailNames(generalsNames, FALSE);
	}

	AsciiString name = getBaseFilename(path);
	if (!name.endsWithNoCase(".big"))
		return FALSE;
	name.truncateBy(4);
	std::string lower = name.str();
	for (char& c : lower)
		c = static_cast<char>(tolower(static_cast<unsigned char>(c)));

	// The Generals archives are in the Generals install folder, or in a ZH_Generals folder inside the game folder
	const Bool inGeneralsFolder = isGeneralsArchivePath(path, generalsFolder);

	if (zeroHour && !inGeneralsFolder)
		return zeroHourNames.count(lower) != 0;
	return generalsNames.count(lower) != 0;
}

Int ArchiveFileSystem::getGameFolderArchivePriority(const AsciiString& path, Bool generalsFolder, Bool zeroHour)
{
	// The Zero Hour archives rank above the Generals ones in their tier, whatever the order of the scan
	const Bool generals = zeroHour && isGeneralsArchivePath(path, generalsFolder);
	if (isRetailArchive(path, generalsFolder, zeroHour))
		return generals ? ARCHIVE_PRIORITY_RETAIL_GENERALS : ARCHIVE_PRIORITY_RETAIL;

	if (TheFileSystem != nullptr && TheFileSystem->getExcludedPaths().matchesPath(path.str()))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Archive %s is excluded by data.exclude", path.str());
		return ARCHIVE_PRIORITY_EXCLUDED;
	}

	m_gameFolderArchives.push_back(path);
	return generals ? ARCHIVE_PRIORITY_GAME_FOLDER_GENERALS : ARCHIVE_PRIORITY_GAME_FOLDER;
}

Bool ArchiveFileSystem::parseMountEntry(const AsciiString& text, ArchiveMountEntry* entry, AsciiString* reason)
{
	auto fail = [reason](const char* why)
	{
		if (reason != nullptr)
			*reason = why;
		return FALSE;
	};

	std::string value = text.str();
	while (!value.empty() && isspace(static_cast<unsigned char>(value.back())))
		value.pop_back();
	size_t start = 0;
	while (start < value.size() && isspace(static_cast<unsigned char>(value[start])))
		++start;
	value = value.substr(start);
	if (value.empty())
		return fail("empty");

	for (char& c : value)
	{
		if (c == '/')
			c = '\\';
		if (static_cast<unsigned char>(c) < 32 || c == '<' || c == '>' || c == '"' || c == '|')
			return fail("invalid character");
	}

	ArchiveMountEntry::Base base;
	std::string path;
	std::string lowerPrefix = value.substr(0, 5);
	for (char& c : lowerPrefix)
		c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
	if (lowerPrefix == "game:")
	{
		base = ArchiveMountEntry::BASE_GAME;
		path = value.substr(5);
	}
	else if (lowerPrefix == "user:")
	{
		base = ArchiveMountEntry::BASE_USER;
		path = value.substr(5);
	}
	else if (value.size() > 3 && isalpha(static_cast<unsigned char>(value[0])) && value[1] == ':' && value[2] == '\\')
	{
		base = ArchiveMountEntry::BASE_ABSOLUTE;
		path = value;
	}
	else if (value.size() > 2 && value[0] == '\\' && value[1] == '\\')
	{
		base = ArchiveMountEntry::BASE_ABSOLUTE;
		path = value;
	}
#ifndef _WIN32
	// GenOnline @fix bobtista 05/12/2026 An absolute path off Windows starts at the root folder.
	else if (value.size() > 1 && value[0] == '\\')
	{
		base = ArchiveMountEntry::BASE_ABSOLUTE;
		path = value;
	}
#endif
	else
	{
		return fail("needs the prefix game: or user:, or an absolute path");
	}

	if (base != ArchiveMountEntry::BASE_ABSOLUTE)
	{
		if (path.empty() || path[0] == '\\' || path.find(':') != std::string::npos)
			return fail("invalid path");
	}

	size_t pos = 0;
	while (pos <= path.size())
	{
		size_t next = path.find('\\', pos);
		if (next == std::string::npos)
			next = path.size();
		if (path.substr(pos, next - pos) == "..")
			return fail("parent folder");
		pos = next + 1;
	}

	const size_t lastSeparator = path.find_last_of('\\');
	const std::string lastComponent = lastSeparator == std::string::npos ? path : path.substr(lastSeparator + 1);
	const std::string directory = lastSeparator == std::string::npos ? std::string() : path.substr(0, lastSeparator + 1);
	if (directory.find_first_of("*?") != std::string::npos)
		return fail("wildcards are only allowed in the file name");

	std::string lowerLast = lastComponent;
	for (char& c : lowerLast)
		c = static_cast<char>(tolower(static_cast<unsigned char>(c)));

	ArchiveMountEntry::Kind kind;
	if (lastComponent.empty())
	{
		if (directory.empty() || directory == "\\\\")
			return fail("invalid path");
		kind = ArchiveMountEntry::KIND_BIG_GLOB;
		path += "*.big";
	}
	else if (lowerLast.size() < 5 || (lowerLast.compare(lowerLast.size() - 4, 4, ".big") != 0 && lowerLast.compare(lowerLast.size() - 4, 4, ".gpk") != 0))
	{
		return fail("not a BIG or GPK file, a folder or a pattern for them");
	}
	else if (lastComponent.find_first_of("*?") != std::string::npos)
	{
		kind = ArchiveMountEntry::KIND_BIG_GLOB;
	}
	else
	{
		kind = ArchiveMountEntry::KIND_BIG;
	}

	if (entry != nullptr)
	{
		entry->m_kind = kind;
		entry->m_base = base;
		entry->m_path = path.c_str();
	}
	return TRUE;
}

void ArchiveFileSystem::mountListedArchive(const ArchiveMountEntry& entry, Int priority, std::vector<AsciiString>* genOnlineArchives)
{
	std::string fullPath = entry.m_path.str();
	if (entry.m_base == ArchiveMountEntry::BASE_USER)
		fullPath = std::string(TheGlobalData->getPath_UserData().str()) + fullPath;

	std::vector<std::string> bigPaths;
	if (entry.m_kind == ArchiveMountEntry::KIND_BIG)
	{
		bigPaths.push_back(fullPath);
	}
	else
	{
		const size_t lastSeparator = fullPath.find_last_of('\\');
		const std::string directory = lastSeparator == std::string::npos ? std::string() : fullPath.substr(0, lastSeparator + 1);
		const std::string mask = lastSeparator == std::string::npos ? fullPath : fullPath.substr(lastSeparator + 1);
		FilenameList files;
		TheLocalFileSystem->getFileListInDirectory(AsciiString(directory.c_str()), "", AsciiString(mask.c_str()), files, FALSE);
		for (FilenameListIter it = files.begin(); it != files.end(); ++it)
			bigPaths.push_back(it->str());
	}
#else
		dirInfo->m_files.insert(fileIt, std::make_pair(token, archiveFile));
#endif

#if defined(GENONLINE)
	Int mountedCount = 0;
	for (const std::string& bigPath : bigPaths)
	{
		if (!TheLocalFileSystem->doesFileExist(bigPath.c_str()))
			continue;
		if (m_archiveFileMap.find(AsciiString(bigPath.c_str())) != m_archiveFileMap.end())
#endif
#if defined(GENONLINE)
		{
#if defined(GENONLINE)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Archive %s is already mounted", bigPath.c_str());
			continue;
		}
		const Bool genOnline = getBaseFilename(AsciiString(bigPath.c_str())).startsWithNoCase("genonline_");
		ArchiveFile* archiveFile = openArchiveFile(bigPath.c_str());
		if (archiveFile == nullptr)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Archive %s could not be opened", bigPath.c_str());
			continue;
		}
		loadIntoDirectoryTree(archiveFile, priority);
		m_archiveFileMap[AsciiString(bigPath.c_str())] = archiveFile;
		if (genOnline && genOnlineArchives != nullptr)
			genOnlineArchives->push_back(AsciiString(bigPath.c_str()));
		++mountedCount;
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Archive %s at priority %d: %d archives", fullPath.c_str(), priority, mountedCount);
}
#else
			const stl::const_range<ArchivedFileLocationMap> range = stl::get_range(dirInfo->m_files, token, 0);
			if (range.distance() >= 2)
			{
				ArchivedFileLocationMap::const_iterator rangeIt0;
				ArchivedFileLocationMap::const_iterator rangeIt1;
#endif

#if defined(GENONLINE)
// A GO menu layout: Window/Menus without the screens shown during a match (the list of GenOnline/tools/genonline_wnd_layouts.py IN_MATCH_MENUS),
// or the GO header templates those layouts use
static Bool isGenOnlineShellLayout(char* path)
{
	static const char* const inGameLayouts[] = {
		"crcmismatch.wnd", "defeat.wnd", "disconnectscreen.wnd", "localdefeat.wnd", "observerquit.wnd", "popupsaveload.wnd",
		"quitmenu.wnd", "quitmessagebox.wnd", "quitnosave.wnd", "saveload.wnd", "victorious.wnd" };
#else
				if (overwrite)
				{
					rangeIt0 = range.begin;
					rangeIt1 = std::next(rangeIt0);
#endif

#if defined(GENONLINE)
	AsciiString lower(path);
	lower.toLower();
	const char* name = lower.str();
	if (strcmp(name, "data/genonline/headertemplate.ini") == 0 || strcmp(name, "data\\genonline\\headertemplate.ini") == 0)
	{
		return TRUE;
	}
	const char* prefixes[] = { "window/menus/", "window\\menus\\" };
	Bool inMenus = FALSE;
	for (size_t p = 0; p < ARRAY_SIZE(prefixes); ++p)
	{
		const size_t len = strlen(prefixes[p]);
		if (strncmp(name, prefixes[p], len) == 0)
		{
			name += len;
			inMenus = TRUE;
			break;
		}
	}
	if (!inMenus || strchr(name, '/') != nullptr || strchr(name, '\\') != nullptr)
	{
		return FALSE;
	}
#if defined(RTS_REMASTER_PORTABLE) && RTS_REMASTER_PORTABLE
	// 0 Hour Remastered: the main menu belongs to the Modern menu skin (GameData\340_ZHR_MainMenu.big: our logo, navy
	// panels), so GO's MainMenu.wnd stays in the data tier below the BIGs of the game folder instead of ranking above them.
	if (strcmp(name, "mainmenu.wnd") == 0)
	{
		return FALSE;
	}
#endif
	for (size_t i = 0; i < ARRAY_SIZE(inGameLayouts); ++i)
	{
		if (strcmp(name, inGameLayouts[i]) == 0)
		{
			return FALSE;
		}
	}
	return TRUE;
}
#else
					DEBUG_LOG(("ArchiveFileSystem::loadIntoDirectoryTree - adding file %s, archived in %s, overwriting same file in %s",
						it->str(),
						rangeIt0->second->getName().str(),
						rangeIt1->second->getName().str()
					));
				}
				else
				{
					rangeIt1 = std::prev(range.end);
					rangeIt0 = std::prev(rangeIt1);
#endif
#if defined(GENONLINE)
#endif

void ArchiveFileSystem::mountGenOnlineMenus(const std::vector<AsciiString>& genOnlineArchives)
{
	// the GO menu layouts also rank above -mod and every BIG so a mod cannot replace them, loose files still win.
	for (const AsciiString& archivePath : genOnlineArchives)
	{
		ArchiveFile* guiArchive = openArchiveFile(archivePath.str(), isGenOnlineShellLayout);
		if (guiArchive == nullptr)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "GO menu layouts of %s could not be opened", archivePath.str());
			continue;
		}
		loadIntoDirectoryTree(guiArchive, ARCHIVE_PRIORITY_GENONLINE_GUI);
		AsciiString mapName;
		mapName.format("%s|menus", archivePath.str());
		m_archiveFileMap[mapName] = guiArchive;
		FilenameList guiFiles;
		guiArchive->getFileListInDirectory("", "", "*", guiFiles, TRUE);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "GO menu layouts of %s at priority %d: %d files", archivePath.str(), (Int)ARCHIVE_PRIORITY_GENONLINE_GUI, (Int)guiFiles.size());
	}
}

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <limits.h>
#elif !defined(_WIN32)
#include <limits.h>
#include <unistd.h>
#endif

#if defined(GENONLINE)
// The build id is the client version the services see, so the baseline pack of a build names that build.
static std::string getBaselineDataPackPath()
{
#if RTS_ZEROHOUR
	const char* game = "zerohour";
#else
	const char* game = "generals";
#endif
	return std::string("data\\genonline_") + game + "@" + GenOnlineRealtime::CompatibilityVersion(GitReleaseTag, GitCommitDate) + ".gpk";
}

// A relative data pack path starts at the folder of the executable because the launcher may set the working directory to the retail folder.
static std::string getExecutableFolder()
{
#if defined(__APPLE__)
	// GenOnline @fix bobtista 05/12/2026 The executable path comes from dyld off Windows.
	char path[PATH_MAX];
	uint32_t size = sizeof(path);
	if (_NSGetExecutablePath(path, &size) != 0)
		return std::string();
	const std::string folder(path);
#elif !defined(_WIN32)
	char path[PATH_MAX];
	const ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
	if (length <= 0)
		return std::string();
	const std::string folder(path, length);
#else
	char path[MAX_PATH];
	const DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
	if (length == 0 || length >= MAX_PATH)
		return std::string();
	const std::string folder(path, length);
#endif
	return folder.substr(0, folder.find_last_of("\\/") + 1);
}

static Bool isAbsoluteWindowsPath(const std::string& path)
{
#ifndef _WIN32
	if (!path.empty() && (path[0] == '\\' || path[0] == '/') && (path.size() < 2 || path[1] != '\\'))
		return TRUE;
#endif
	return (path.size() > 2 && isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':' && path[2] == '\\') || (path.size() > 1 && path[0] == '\\' && path[1] == '\\');
}

static Bool hasArchiveExtension(const std::string& path)
{
	return path.size() > 4 && (_stricmp(path.c_str() + path.size() - 4, ".big") == 0 || _stricmp(path.c_str() + path.size() - 4, ".gpk") == 0);
}

void ArchiveFileSystem::mountDataPacks(const std::vector<std::string>* include)
{
#if defined(RTS_REMASTER_PORTABLE) && RTS_REMASTER_PORTABLE
	// 0 Hour Remastered: no Generals Online launcher writes data.include for the portable exe (its client folder is
	// <exe folder>\UserData\genonline), so without the list it mounts what a Generals Online player gets from theirs:
	// the Community Patch INI first (PLAN.md hard rule 4, pinned by tools\community-patch.sha256), then GO's baseline pack.
	std::vector<std::string> baseline;
	if (!m_remasterModRules)	// 0 Hour Remastered: a mod with its own INI is made for the retail INI (mountRemasterMod)
		baseline.push_back(std::string(TheGlobalData->getPath_UserData().str()) + "GeneralsOnlineGameData\\500_900_CommunityPatch_CoreINI.big");
	baseline.push_back(getBaselineDataPackPath());
#else
	const std::vector<std::string> baseline(1, getBaselineDataPackPath());
#endif
	const std::vector<std::string>& entries = include != nullptr ? *include : baseline;
	const std::string executableFolder = getExecutableFolder();
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Data packs: %d entries%s", static_cast<int>(entries.size()), include != nullptr ? "" : ", the baseline");

	std::vector<AsciiString> genOnlineArchives;
	for (size_t i = 0; i < entries.size(); ++i)
	{
		std::string path = entries[i];
		for (char& c : path)
		{
			if (c == '/')
				c = '\\';
		}
		while (!path.empty() && isspace(static_cast<unsigned char>(path.back())))
			path.pop_back();
		size_t start = 0;
		while (start < path.size() && isspace(static_cast<unsigned char>(path[start])))
			++start;
		path = path.substr(start);
		if (path.empty())
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Data pack %d is ignored (empty)", static_cast<int>(i));
			continue;
		}
		if (!isAbsoluteWindowsPath(path))
			path = executableFolder + path;
#if defined(RTS_REMASTER_PORTABLE) && RTS_REMASTER_PORTABLE
		// 0 Hour Remastered: nothing is read from the player's own Generals Online folder (%LOCALAPPDATA%\genonline).
		if (GenOnlineClientFile::IsRealGoPathA(path))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Data pack ignored (in the Generals Online folder of the player): %s", path.c_str());
			continue;
		}
#endif

		const Bool archive = hasArchiveExtension(path);
		if (!archive && path.back() != '\\')
			path += '\\';

		ArchiveMountEntry entry;
		AsciiString reason;
		if (!parseMountEntry(AsciiString(path.c_str()), &entry, &reason))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Data pack ignored (%s): %s", reason.str(), path.c_str());
			continue;
		}

		const Int priority = ARCHIVE_PRIORITY_DATA + static_cast<Int>(i) * ARCHIVE_PRIORITY_PACK_STRIDE;
		if (archive)
		{
			if (entry.m_kind == ArchiveMountEntry::KIND_BIG && !TheLocalFileSystem->doesFileExist(path.c_str()))
			{
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Data pack is missing: %s", path.c_str());
				continue;
			}
			mountListedArchive(entry, priority, &genOnlineArchives);
			continue;
		}

		mountPackFolderFiles(path, priority + ARCHIVE_PRIORITY_PACK_FILES);
		mountListedArchive(entry, priority + ARCHIVE_PRIORITY_PACK_TOP_BIGS, &genOnlineArchives);
		entry.m_path = (path + "*.gpk").c_str();
		mountListedArchive(entry, priority + ARCHIVE_PRIORITY_PACK_TOP_BIGS, &genOnlineArchives);
	}

	// GenOnline @bugfix bobtista 14/12/2026 A release build without its baseline pack falls back to the retail menus, which players report as the old options menu.
	if (include == nullptr && genOnlineArchives.empty() && GenOnlineRealtime::IsReleaseTag(GitTag))
	{
		const std::string missing = executableFolder + baseline[0];
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Baseline data pack could not be mounted, the game exits: %s", missing.c_str());
		if (!(TheGlobalData && TheGlobalData->m_headless))
		{
#if RTS_REMASTER_PORTABLE
			const char* const product = "Zero Hour Remastered";
#else
			const char* const product = "Generals Online";
#endif
			const std::string message = std::string(product) + " could not load its data file:\n\n" + missing
				+ "\n\nAntivirus software may have quarantined or deleted it. Restore the file or reinstall " + product + ", then start the game again.";
			::MessageBoxA(nullptr, message.c_str(), product, MB_OK | MB_SYSTEMMODAL | MB_ICONERROR);
		}
		_exit(1);
	}

	mountGenOnlineMenus(genOnlineArchives);
}
#endif

#if defined(GENONLINE)
void ArchiveFileSystem::applyDataExcludes(const std::vector<std::string>& excludes)
{
	if (TheFileSystem == nullptr)
	{
		return;
	}

	// The loose files and BIGs of the game folder are retail, so the excludes apply to them from here on
	TheFileSystem->setExcludedPaths(excludes);
	if (TheFileSystem->getExcludedPaths().isEmpty())
	{
		return;
	}

	std::vector<ArchiveFile*> unmounted;
	std::vector<AsciiString>::iterator gameFolderArchive = m_gameFolderArchives.begin();
	while (gameFolderArchive != m_gameFolderArchives.end())
	{
		ArchiveFileMap::iterator mounted = m_archiveFileMap.find(*gameFolderArchive);
		if (mounted == m_archiveFileMap.end() || !TheFileSystem->getExcludedPaths().matchesPath(gameFolderArchive->str()))
		{
			++gameFolderArchive;
			continue;
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Archive %s is excluded by data.exclude", gameFolderArchive->str());
		unmounted.push_back(mounted->second);
		m_unmountedArchives.push_back(mounted->second);
		m_archiveFileMap.erase(mounted);
		gameFolderArchive = m_gameFolderArchives.erase(gameFolderArchive);
	}

	// The archives mounted before were loaded into the lookup in full, so the files of the unmounted ones leave it now
	removeUnmountedFiles(m_rootDirectory, unmounted);
}

void ArchiveFileSystem::removeUnmountedFiles(ArchivedDirectoryInfo& dirInfo, const std::vector<ArchiveFile*>& unmounted)
{
	ArchivedFileLocationMap::iterator file = dirInfo.m_files.begin();
	while (file != dirInfo.m_files.end())
	{
		if (std::find(unmounted.begin(), unmounted.end(), file->second) != unmounted.end())
		{
			dirInfo.m_files.erase(file++);
		}
		else
		{
			++file;
		}
	}

	for (ArchivedDirectoryInfoMap::iterator directory = dirInfo.m_directories.begin(); directory != dirInfo.m_directories.end(); ++directory)
	{
		removeUnmountedFiles(directory->second, unmounted);
#else
		it++;
#endif
	}
}

#if defined(GENONLINE)
void ArchiveFileSystem::mountPackFolderFiles(const std::string& folder, Int priority)
{
	AsciiString root(folder.c_str());
	if (m_archiveFileMap.find(root) != m_archiveFileMap.end())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Data pack folder %s is listed twice, the first one stays", folder.c_str());
		return;
	}

	FilenameList files;
	TheLocalFileSystem->getFileListInDirectory(AsciiString::TheEmptyString, root, "*", files, TRUE);

	ArchiveFile* folderArchive = nullptr;
	Int count = 0;
	for (FilenameListIter it = files.begin(); it != files.end(); ++it)
	{
		const std::string fullPath = it->str();
		if (fullPath.size() <= static_cast<size_t>(root.getLength()))
		{
			continue;
		}

		// The archives at the top of the folder are mounted as archives. One deeper in the folder is a file, as the archive of a map is.
		if ((it->endsWithNoCase(".big") || it->endsWithNoCase(".gpk")) && fullPath.find_first_of("\\/", root.getLength()) == std::string::npos)
		{
			continue;
		}

		FileInfo info;
		if (!TheLocalFileSystem->getFileInfo(*it, &info) || info.sizeHigh != 0)
		{
			continue;
		}

		const std::string relative = fullPath.substr(root.getLength());
		const size_t lastSeparator = relative.find_last_of("\\/");
		ArchivedFileInfo fileInfo;
		fileInfo.m_filename = (lastSeparator == std::string::npos ? relative : relative.substr(lastSeparator + 1)).c_str();
		fileInfo.m_filename.toLower();
		fileInfo.m_archiveFilename = root;
		fileInfo.m_offset = 0;
		fileInfo.m_size = static_cast<UnsignedInt>(info.sizeLow);

		if (folderArchive == nullptr)
		{
			folderArchive = NEW ArchiveFile(root, root);
		}
		folderArchive->addFile(AsciiString(lastSeparator == std::string::npos ? "" : relative.substr(0, lastSeparator + 1).c_str()), &fileInfo);
		++count;
	}

	if (folderArchive != nullptr)
	{
		loadIntoDirectoryTree(folderArchive, priority);
		m_archiveFileMap[root] = folderArchive;
		m_packFolderArchives[folderArchive] = root;
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Data pack folder %s: %d loose files at priority %d", folder.c_str(), count, priority);
}

// =============================================================================================
// 0 Hour Remastered: mods (-remasterMod <folder>, the launcher's Mods choice). A mod is made to be dropped into the Zero
// Hour folder; here it stays in a folder of its own and gives the same result:
//   - mounted before the game's archives, so also GameData.ini comes from the mod
//   - its loose files first, then its archives in name order, the first one wins (as in the game folder, NOT as -mod)
//   - in front of the game's own loose files too (isRemasterModFile, asked by FileSystem::isLooseFileExcluded): a mod's
//     SkirmishScripts.scb replaces the one in GameData\Data\Scripts
//   - with its own Data\INI it plays on the retail 1.04 INI: the Community Patch splits the retail INI files into many
//     more, which would override the mod's again (mountDataPacks)
//   - our HD textures and models never replace a file of the mod
// Without -remasterMod none of this runs.
// =============================================================================================
// Is this the player's own original archive, only copied into the mod's folder? (Some mods replace one, e.g. a changed INIZH.big.)
// Big ones are compared by their file table only (the first bytes), the others whole.
static Bool isCopyOfGameArchive(const Char *modFile)
{
	const Char *name = modFile;
	for (const Char *c = modFile; *c; ++c)
		if (*c == '\\' || *c == '/')
			name = c + 1;
	const std::string candidates[] = { name, std::string("ZH_Generals\\") + name };
	for (const std::string& own : candidates)
	{
		FILE *a = fopen(modFile, "rb");
		FILE *b = fopen(own.c_str(), "rb");
		Bool same = a != nullptr && b != nullptr;
		if (same)
		{
			_fseeki64(a, 0, SEEK_END);
			_fseeki64(b, 0, SEEK_END);
			const __int64 size = _ftelli64(a);
			same = size == _ftelli64(b);
			__int64 left = size > 64 * 1024 * 1024 ? 4 * 1024 * 1024 : size;
			_fseeki64(a, 0, SEEK_SET);
			_fseeki64(b, 0, SEEK_SET);
			std::vector<char> bufA(256 * 1024), bufB(256 * 1024);
			while (same && left > 0)
			{
				const size_t want = static_cast<size_t>(std::min<__int64>(left, static_cast<__int64>(bufA.size())));
				same = fread(bufA.data(), 1, want, a) == want && fread(bufB.data(), 1, want, b) == want && memcmp(bufA.data(), bufB.data(), want) == 0;
				left -= want;
			}
		}
		if (a != nullptr)
			fclose(a);
		if (b != nullptr)
			fclose(b);
		if (same)
			return TRUE;
	}
	return FALSE;
}

// Contra keeps its archives as .ctr; its own launcher turns only the wanted ones into .big. These are its extras, off by default.
static Bool isOptionalCtr(const AsciiString& file)
{
	static const Char *const endings[] = { "FogOff.ctr", "WaterEffectsOff.ctr", "FunnyGenPics.ctr", "_RU.ctr", "_EngVO.ctr" };
	for (const Char *ending : endings)
		if (file.endsWithNoCase(ending))
			return TRUE;
	return FALSE;
}

void ArchiveFileSystem::mountRemasterMod()
{
	const AsciiString& dir = TheGlobalData->m_remasterModDir;
	if (dir.isEmpty())
		return;

	mountPackFolderFiles(dir.str(), ARCHIVE_PRIORITY_MOD);
	ArchiveFileMap::const_iterator loose = m_archiveFileMap.find(dir);
	if (loose != m_archiveFileMap.end())
		m_remasterModArchives.push_back(loose->second);

	FilenameList all;
	TheLocalFileSystem->getFileListInDirectory(dir, "", "*", all, FALSE);
	for (FilenameListIter it = all.begin(); it != all.end(); ++it)
	{
		if (!it->endsWithNoCase(".big") && !it->endsWithNoCase(".gib") && !it->endsWithNoCase(".ctr"))
			continue;
		// some mods are handed out as a copy of the whole game folder
		if (isRetailArchive(*it, FALSE, TRUE) && isCopyOfGameArchive(it->str()))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Mod: %s is the original game's, not used", it->str());
			continue;
		}
		if (isOptionalCtr(*it))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Mod: %s is an optional extra, not used", it->str());
			continue;
		}
		if (m_archiveFileMap.find(*it) != m_archiveFileMap.end())
			continue;
		ArchiveFile *archive = openArchiveFile(it->str());
		if (archive == nullptr)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Mod: %s could not be opened", it->str());
			continue;
		}
		loadIntoDirectoryTree(archive, ARCHIVE_PRIORITY_MOD);
		m_archiveFileMap[*it] = archive;
		m_remasterModArchives.push_back(archive);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Mod: %s", it->str());
	}

	for (size_t i = 0; i < m_remasterModArchives.size() && !m_remasterModRules; ++i)
	{
		FilenameList files;
		m_remasterModArchives[i]->getFileListInDirectory("", "", "*.ini", files, TRUE);
		for (FilenameListIter it = files.begin(); it != files.end(); ++it)
		{
			AsciiString lower = *it;
			lower.toLower();
			const Char *path = lower.str();
			while (*path == '\\' || *path == '/')
				++path;
			if (strncmp(path, "data\\ini\\", 9) == 0 && strncmp(path + 9, "mappedimages\\", 13) != 0)
			{
				m_remasterModRules = TRUE;
				break;
			}
		}
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Mod '%s': %d archives (the loose files count as one), own rules: %s", TheGlobalData->m_remasterModName.str(),
		static_cast<Int>(m_remasterModArchives.size()), m_remasterModRules ? "yes, on the retail INI" : "no");
}

void ArchiveFileSystem::finishRemasterMod()
{
	// The engine's menus need the buttons of our main menu, so a mod's own MainMenu.wnd is not used (GO's other menus rank
	// above a mod already).
	static const Char *const mainMenu = "window\\menus\\mainmenu.wnd";
	if (!isRemasterModFile(mainMenu))
		return;
	for (FileInstance i = 0; ; ++i)
	{
		ArchiveFile *archive = getArchiveFile(mainMenu, i);
		if (archive == nullptr)
			return;
		if (std::find(m_remasterModArchives.begin(), m_remasterModArchives.end(), archive) == m_remasterModArchives.end())
		{
			if (i > 0)
			{
				ArchivedDirectoryInfoResult result = getArchivedDirectoryInfo(mainMenu);
				result.dirInfo->m_files.insert(result.dirInfo->m_files.lower_bound(result.lastToken), std::make_pair(result.lastToken, archive));
			}
			return;
		}
	}
}

Bool ArchiveFileSystem::isRemasterModFile(const Char *filename) const
{
	if (m_remasterModArchives.empty() || filename == nullptr)
		return FALSE;
	FastCriticalSectionClass::LockClass lock(m_directoryMutex);
	ArchivedDirectoryInfoResult result = const_cast<ArchiveFileSystem*>(this)->getArchivedDirectoryInfo(filename);
	if (!result.valid())
		return FALSE;
	const std::pair<ArchivedFileLocationMap::const_iterator, ArchivedFileLocationMap::const_iterator> range =
		static_cast<const ArchivedDirectoryInfo*>(result.dirInfo)->m_files.equal_range(result.lastToken);
	for (ArchivedFileLocationMap::const_iterator it = range.first; it != range.second; ++it)
	{
		if (std::find(m_remasterModArchives.begin(), m_remasterModArchives.end(), it->second) != m_remasterModArchives.end())
			return TRUE;
	}
	return FALSE;
}

Bool ArchiveFileSystem::isRemasterModTexture(const Char *baseName) const
{
	if (m_remasterModArchives.empty())
		return FALSE;
	const std::string folders[] = { "art\\textures\\", std::string("data\\") + GetRegistryLanguage().str() + "\\art\\textures\\" };
	for (const std::string& folder : folders)
	{
		const std::string path = folder + baseName;
		if (isRemasterModFile((path + ".dds").c_str()) || isRemasterModFile((path + ".tga").c_str()))
			return TRUE;
	}
	return FALSE;
}

Bool ArchiveFileSystem::isRemasterModModel(const Char *modelName) const
{
	if (m_remasterModArchives.empty())
		return FALSE;
	const std::string file = std::string(modelName) + ".w3d";
	return isRemasterModFile(("art\\w3d\\" + file).c_str())
		|| isRemasterModFile((std::string("data\\") + GetRegistryLanguage().str() + "\\art\\w3d\\" + file).c_str());
}

Bool ArchiveFileSystem::findFileOnDisk(const AsciiString& filename, AsciiString* diskPath, UnsignedInt* offset, UnsignedInt* size) const
{
	ArchiveFile* archive = getArchiveFile(filename);
	if (archive == nullptr)
	{
		return FALSE;
	}

	std::map<ArchiveFile*, AsciiString>::const_iterator folder = m_packFolderArchives.find(archive);
	if (folder != m_packFolderArchives.end())
	{
		AsciiString path = folder->second;
		path.concat(filename);
		FileInfo info;
		if (!TheLocalFileSystem->getFileInfo(path, &info) || info.sizeHigh != 0)
		{
			return FALSE;
		}
		*diskPath = path;
		*offset = 0;
		*size = static_cast<UnsignedInt>(info.sizeLow);
		return TRUE;
	}

	if (!archive->getFileLocation(filename, offset, size))
	{
		return FALSE;
	}
	*diskPath = archive->getName();
	return TRUE;
}

void ArchiveFileSystem::mountMapArchive(ArchiveFile* archive)
{
	FastCriticalSectionClass::LockClass lock(m_directoryMutex);

	delete m_retiredMapArchive;
	m_retiredMapArchive = m_mapArchive;
	m_mapArchive = nullptr;
	if (m_retiredMapArchive != nullptr)
	{
		removeUnmountedFiles(m_rootDirectory, std::vector<ArchiveFile*>(1, m_retiredMapArchive));
	}

	if (archive != nullptr)
	{
		loadIntoDirectoryTree(archive, ARCHIVE_PRIORITY_MAP);
		m_mapArchive = archive;
	}
}

#endif
Bool ArchiveFileSystem::doesFileExist(const Char *filename, FileInstance instance) const
{
#if defined(GENONLINE)
	FastCriticalSectionClass::LockClass lock(m_directoryMutex);
#endif
	ArchivedDirectoryInfoResult result = const_cast<ArchiveFileSystem*>(this)->getArchivedDirectoryInfo(filename);

	if (!result.valid())
		return false;

	stl::const_range<ArchivedFileLocationMap> range = stl::get_range(result.dirInfo->m_files, result.lastToken, instance);

	return range.valid();
}

ArchivedDirectoryInfo* ArchiveFileSystem::friend_getArchivedDirectoryInfo(const Char* directory)
{
	ArchivedDirectoryInfoResult result = getArchivedDirectoryInfo(directory);

	return result.dirInfo;
}

ArchiveFileSystem::ArchivedDirectoryInfoResult ArchiveFileSystem::getArchivedDirectoryInfo(const Char* directory)
{
	ArchivedDirectoryInfoResult result;
	ArchivedDirectoryInfo* dirInfo = &m_rootDirectory;

	AsciiString token;
	AsciiString tokenizer = directory;
	tokenizer.toLower();
	tokenizer.nextToken(&token, "\\/");

#else
#if defined(DEBUG_LOGGING) && ENABLE_FILESYSTEM_LOGGING
		{
			const stl::const_range<ArchivedFileLocationMap> range = stl::get_range(dirInfo->m_files, token, 0);
			if (range.distance() >= 2)
			{
				ArchivedFileLocationMap::const_iterator rangeIt0;
				ArchivedFileLocationMap::const_iterator rangeIt1;

				if (overwrite)
				{
					rangeIt0 = range.begin;
					rangeIt1 = std::next(rangeIt0);

					DEBUG_LOG(("ArchiveFileSystem::loadIntoDirectoryTree - adding file %s, archived in %s, overwriting same file in %s",
						it->str(),
						rangeIt0->second->getName().str(),
						rangeIt1->second->getName().str()
					));
				}
				else
				{
					rangeIt1 = std::prev(range.end);
					rangeIt0 = std::prev(rangeIt1);

					DEBUG_LOG(("ArchiveFileSystem::loadIntoDirectoryTree - adding file %s, archived in %s, overwritten by same file in %s",
						it->str(),
						rangeIt1->second->getName().str(),
						rangeIt0->second->getName().str()
					));
				}
			}
			else
			{
				DEBUG_LOG(("ArchiveFileSystem::loadIntoDirectoryTree - adding file %s, archived in %s", it->str(), archiveFile->getName().str()));
			}
		}
#endif

		it++;
	}
}

Bool ArchiveFileSystem::doesFileExist(const Char *filename, FileInstance instance) const
{
	ArchivedDirectoryInfoResult result = const_cast<ArchiveFileSystem*>(this)->getArchivedDirectoryInfo(filename);

	if (!result.valid())
		return false;

	stl::const_range<ArchivedFileLocationMap> range = stl::get_range(result.dirInfo->m_files, result.lastToken, instance);

	return range.valid();
}

ArchivedDirectoryInfo* ArchiveFileSystem::friend_getArchivedDirectoryInfo(const Char* directory)
{
	ArchivedDirectoryInfoResult result = getArchivedDirectoryInfo(directory);

	return result.dirInfo;
}

ArchiveFileSystem::ArchivedDirectoryInfoResult ArchiveFileSystem::getArchivedDirectoryInfo(const Char* directory)
{
	ArchivedDirectoryInfoResult result;
	ArchivedDirectoryInfo* dirInfo = &m_rootDirectory;

	AsciiString token;
	AsciiString tokenizer = directory;
	tokenizer.toLower();
	tokenizer.nextToken(&token, "\\/");

#endif
	while (!tokenizer.isEmpty())
	{
		ArchivedDirectoryInfoMap::iterator tempiter = dirInfo->m_directories.find(token);
		if (tempiter != dirInfo->m_directories.end())
		{
			dirInfo = &tempiter->second;
			tokenizer.nextToken(&token, "\\/");
		}
		else
		{
			// the directory doesn't exist
			result.dirInfo = nullptr;
			result.lastToken = AsciiString::TheEmptyString;
			return result;
		}
	}

	result.dirInfo = dirInfo;
	result.lastToken = token;
	return result;
}

File * ArchiveFileSystem::openFile(const Char *filename, Int access, FileInstance instance)
{
	ArchiveFile* archive = getArchiveFile(filename, instance);

	if (archive == nullptr)
		return nullptr;

#if defined(GENONLINE)
	// a loose file of a pack folder is read from the folder, which is never written
	std::map<ArchiveFile*, AsciiString>::const_iterator folder = m_packFolderArchives.find(archive);
	if (folder != m_packFolderArchives.end())
	{
		if ((access & (File::WRITE | File::APPEND | File::CREATE | File::TRUNCATE)) != 0)
		{
			return nullptr;
		}
		AsciiString path = folder->second;
		path.concat(filename);
		return TheLocalFileSystem->openFile(path.str(), access);
	}

#endif
	return archive->openFile(filename, access);
}

Bool ArchiveFileSystem::getFileInfo(const AsciiString& filename, FileInfo *fileInfo, FileInstance instance) const
{
	if (fileInfo == nullptr) {
		return FALSE;
	}

	if (filename.isEmpty()) {
		return FALSE;
	}

	ArchiveFile* archive = getArchiveFile(filename, instance);

	if (archive == nullptr)
		return FALSE;

#if defined(GENONLINE)
	std::map<ArchiveFile*, AsciiString>::const_iterator folder = m_packFolderArchives.find(archive);
	if (folder != m_packFolderArchives.end())
	{
		AsciiString path = folder->second;
		path.concat(filename);
		return TheLocalFileSystem->getFileInfo(path, fileInfo);
	}

#endif
	return archive->getFileInfo(filename, fileInfo);
}

ArchiveFile* ArchiveFileSystem::getArchiveFile(const AsciiString& filename, FileInstance instance) const
{
#if defined(GENONLINE)
	FastCriticalSectionClass::LockClass lock(m_directoryMutex);
#endif
	ArchivedDirectoryInfoResult result = const_cast<ArchiveFileSystem*>(this)->getArchivedDirectoryInfo(filename.str());

	if (!result.valid())
		return nullptr;

	stl::const_range<ArchivedFileLocationMap> range = stl::get_range(result.dirInfo->m_files, result.lastToken, instance);

	if (!range.valid())
		return nullptr;
	
	return range.get()->second;
}

#if defined(GENONLINE)
Bool ArchiveFileSystem::isGenOnlineMenuFile(const AsciiString& filename) const
{
	const ArchiveFile* archive = getArchiveFile(filename);
	return archive != nullptr && archive->getPriority() == ARCHIVE_PRIORITY_GENONLINE_GUI;
}

#endif

void ArchiveFileSystem::getFileListInDirectory(const AsciiString& currentDirectory, const AsciiString& originalDirectory, const AsciiString& searchName, FilenameList &filenameList, Bool searchSubdirectories) const
{
	ArchiveFileMap::const_iterator it = m_archiveFileMap.begin();
	while (it != m_archiveFileMap.end()) {
		it->second->getFileListInDirectory(currentDirectory, originalDirectory, searchName, filenameList, searchSubdirectories);
		it++;
	}
}

//----------------------------------------------------------------------------
// 0 Hour Remastered: HD textures, sharp interface art, HD / add-on models (called from BIGFileSystem::loadMods)
//----------------------------------------------------------------------------

// 0 Hour Remastered (Phase 6, HD textures; docs\HD_TEXTURES.md section 6): is this archive path (lower case) an image file
// the HD pack may replace? Only .dds and .tga under art\textures\ or data\<language>\art\textures\, so an HD archive can
// never reach INI, maps, scripts, W3D models or anything else the logic reads.
static Bool isRemasterHDTexturePath(const AsciiString& lowerPath)
{
	const char* s = lowerPath.str();
	size_t len = strlen(s);
	if (len < 5)
		return FALSE;
	const char* ext = s + len - 4;
	if (strcmp(ext, ".dds") != 0 && strcmp(ext, ".tga") != 0)
		return FALSE;
	const char* rest = s;
	if (strncmp(rest, "data\\", 5) == 0 || strncmp(rest, "data/", 5) == 0)
	{
		rest += 5;
		const char* sep = strpbrk(rest, "\\/");
		if (sep == nullptr || sep == rest)
			return FALSE;
		rest = sep + 1;
	}
	if (strncmp(rest, "art", 3) != 0 || (rest[3] != '\\' && rest[3] != '/'))
		return FALSE;
	rest += 4;
	if (strncmp(rest, "textures", 8) == 0 && (rest[8] == '\\' || rest[8] == '/'))
		rest += 9;
	else if (s == rest - 4 && strcmp(ext, ".tga") == 0 && strncmp(rest, "terrain", 7) == 0 && (rest[7] == '\\' || rest[7] == '/'))
		rest += 8;	// HD terrain tiles (docs\HD_TEXTURES.md section 10): art\terrain\*.tga only, read by WorldHeightMap::readTexClass
	else
		return FALSE;
	// a plain file name directly in the textures folder (no sub folders, no "..")
	return *rest != 0 && strpbrk(rest, "\\/") == nullptr && strstr(rest, "..") == nullptr;
}

static Bool isRemasterHDTerrainPath(const AsciiString& lowerPath)
{
	if (strncmp(lowerPath.str(), "art\\terrain\\", 12) != 0 && strncmp(lowerPath.str(), "art/terrain/", 12) != 0)
		return FALSE;
	// HD trees (docs\HD_TEXTURES.md section 11): the tree/shrub TGAs in the same folder (pt*.tga, W3DTreeBuffer's atlas)
	// are not terrain classes, so they do not switch the terrain atlas to 2x on their own.
	return strncmp(lowerPath.str() + 12, "pt", 2) != 0;
}

// 0 Hour Remastered (Phase 6, docs\HD_TEXTURES.md section 6): the manifest an HD archive carries at its root
// (0hr_hdmanifest.txt, written by tools\hdtex\pack.py). One line per HD file: "<hd path>|<original path>|<original bytes>",
// lower case, backslashes. The HD file was made from that original; if the original the game would load now has another
// size (a patch changed it) or is missing, the HD file is not mounted and the current original stays.
struct RemasterHDManifestEntry
{
	AsciiString originalPath;
	Int originalBytes;
};
typedef std::map<AsciiString, RemasterHDManifestEntry> RemasterHDManifest;

static Bool readRemasterHDManifest(ArchiveFile *archiveFile, RemasterHDManifest& manifest)
{
	File *file = archiveFile->openFile("0hr_hdmanifest.txt");
	if (file == nullptr)
		return FALSE;
	Int size = file->size();
	std::vector<char> text(size > 0 ? size + 1 : 1, 0);
	Int got = size > 0 ? file->read(&text[0], size) : 0;
	file->close();
	if (got != size)
		return FALSE;

	const char* p = &text[0];
	while (*p)
	{
		const char* eol = strpbrk(p, "\r\n");
		std::string line(p, eol ? eol - p : strlen(p));
		p = eol ? eol + 1 : p + line.size();
		size_t a = line.find('|');
		size_t b = a == std::string::npos ? std::string::npos : line.find('|', a + 1);
		if (b == std::string::npos)
			continue;
		AsciiString hd(line.substr(0, a).c_str());
		RemasterHDManifestEntry e;
		e.originalPath = AsciiString(line.substr(a + 1, b - a - 1).c_str());
		e.originalBytes = atoi(line.c_str() + b + 1);
		hd.toLower();
		e.originalPath.toLower();
		manifest[hd] = e;
	}
	return TRUE;
}

// 0 Hour Remastered (sharp interface): originals that an earlier Remaster texture pack already checked and now stands in
// front of (path -> the original's size it was checked against). A later pack made from the same original (the sharp
// interface pages whose original is already a .dds, e.g. the general's-power pages) would otherwise see the earlier
// pack's bigger file where it expects the original and be skipped.
static std::map<AsciiString, UnsignedInt> s_remasterHDCheckedOriginals;

Int ArchiveFileSystem::loadTexturesIntoDirectoryTree(ArchiveFile *archiveFile)
{
#if defined(GENONLINE)
	// GO's priority mount (loadIntoDirectoryTree): Remaster packs go in front of the same paths by hand (below), at mod rank.
	archiveFile->setPriority(ARCHIVE_PRIORITY_MOD);
#endif
	FilenameList filenameList;
	archiveFile->getFileListInDirectory("", "", "*", filenameList, TRUE);

	RemasterHDManifest manifest;
	const Bool hasManifest = readRemasterHDManifest(archiveFile, manifest);
	Int skippedChanged = 0;
	Int skippedUnlisted = 0;

	Int taken = 0;
	Int terrainTaken = 0;
	Int terrainFileScale = 0;
	for (FilenameListIter it = filenameList.begin(); it != filenameList.end(); ++it)
	{
		AsciiString lower = *it;
		lower.toLower();
		if (!isRemasterHDTexturePath(lower))
			continue;
		if (!m_remasterModArchives.empty())
		{
			// A mod's picture is never covered: our .dds would win from its .tga of the same name. Asked before the checks
			// below, so they never take a mod's file for the original.
			const Char *slash = strrchr(lower.str(), '\\');
			std::string base = slash != nullptr ? slash + 1 : lower.str();
			base = base.substr(0, base.find_last_of('.'));
			if (isRemasterModFile(lower.str()) || (!isRemasterHDTerrainPath(lower) && isRemasterModTexture(base.c_str())))
				continue;
		}

		if (hasManifest)
		{
			// Checked before this file goes into the tree, so the lookup sees the original (loose file first, then the
			// archives), as FileSystem::getFileInfo would.
			RemasterHDManifest::const_iterator m = manifest.find(lower);
			if (m == manifest.end())
			{
				++skippedUnlisted;
				continue;
			}
			FileInfo info;
			memset(&info, 0, sizeof(info));
			Bool found = TheLocalFileSystem->getFileInfo(m->second.originalPath, &info);
			if (!found)
				found = getFileInfo(m->second.originalPath, &info);
			if (!found || info.sizeHigh != 0 || info.sizeLow != m->second.originalBytes)
			{
				// Not the original's size: fine only if what stands there is an earlier Remaster pack's file that was
				// itself checked against this very original.
				std::map<AsciiString, UnsignedInt>::const_iterator c = s_remasterHDCheckedOriginals.find(m->second.originalPath);
				if (c == s_remasterHDCheckedOriginals.end() || c->second != (UnsignedInt)m->second.originalBytes)
				{
					++skippedChanged;
					continue;
				}
			}
			if (m->second.originalPath == lower)
				s_remasterHDCheckedOriginals[lower] = (UnsignedInt)m->second.originalBytes;
		}

		// HD terrain tiles: how much bigger than the original (docs\HD_TEXTURES.md section 13). pack.py keeps a terrain TGA's
		// depth and writes it uncompressed, so the bytes grow with the square of the scale: about 4x for 2x, 16x for 4x.
		// Looked up before this file goes into the tree, so the original is what the game would load without the pack.
		const Bool isTerrain = isRemasterHDTerrainPath(lower);
		if (isTerrain)
		{
			FileInfo hdInfo;
			FileInfo origInfo;
			memset(&hdInfo, 0, sizeof(hdInfo));
			memset(&origInfo, 0, sizeof(origInfo));
			const AsciiString& origPath = hasManifest ? manifest.find(lower)->second.originalPath : lower;
			Bool origFound = TheLocalFileSystem->getFileInfo(origPath, &origInfo);
			if (!origFound)
				origFound = getFileInfo(origPath, &origInfo);
			if (origFound && origInfo.sizeLow > 0 && archiveFile->getFileInfo(lower, &hdInfo))
			{
				const double ratio = (double)hdInfo.sizeLow / (double)origInfo.sizeLow;
				const Int fileScale = ratio >= 9.0 ? 4 : (ratio >= 2.5 ? 2 : 1);
				if (fileScale > terrainFileScale)
					terrainFileScale = fileScale;
			}
		}

		// The same walk as loadIntoDirectoryTree with overwrite TRUE: the HD file goes in front of the same path in
		// retail and the Community Patch.
		ArchivedDirectoryInfo *dirInfo = &m_rootDirectory;
		AsciiString path;
		AsciiString token;
		AsciiString tokenizer = lower;
		Bool infoInPath = tokenizer.nextToken(&token, "\\/");
		while (infoInPath && (!token.find('.') || tokenizer.find('.')))
		{
			path.concat(token);
			path.concat('\\');
			ArchivedDirectoryInfoMap::iterator tempiter = dirInfo->m_directories.find(token);
			if (tempiter == dirInfo->m_directories.end())
			{
				dirInfo = &(dirInfo->m_directories[token]);
				dirInfo->m_path = path;
				dirInfo->m_directoryName = token;
			}
			else
			{
				dirInfo = &tempiter->second;
			}
			infoInPath = tokenizer.nextToken(&token, "\\/");
		}

		ArchivedFileLocationMap::iterator fileIt = dirInfo->m_files.lower_bound(token);	// in front of every archive that has this path
		dirInfo->m_files.insert(fileIt, std::make_pair(token, archiveFile));
		++taken;
		if (isTerrain)
			++terrainTaken;
	}
	TheWritableGlobalData->m_remasterHDTerrainFiles += terrainTaken;
	if (terrainFileScale > TheWritableGlobalData->m_remasterHDTerrainFileScale)
		TheWritableGlobalData->m_remasterHDTerrainFileScale = terrainFileScale;
#if defined(GENONLINE)
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHD: %s: %d texture files mounted (%d terrain, file scale %d), manifest %s, %d skipped (original changed or missing), %d skipped (not in manifest)",
		archiveFile->getName().str(), taken, terrainTaken, terrainFileScale, hasManifest ? "yes" : "no", skippedChanged, skippedUnlisted);
#endif
	return taken;
}

// 0 Hour Remastered (Phase 6): mount the HD texture archives when RemasterHDTextures (or -remasterHDTextures) is on.
// Default folder GameData\RemasterHD, archives *.hdbig (BIG format with their own extension, so the game folder's
// "*.big" scan never mounts them). -remasterHDTexturesDir <folder> (testing aid) takes *.hdbig and *.big from that
// folder instead and turns the switch on unless -remasterHDTextures off is given. Off = nothing happens.
Int ArchiveFileSystem::loadRemasterHDTextures()
{
	const AsciiString& sw = TheGlobalData->m_remasterHDTexturesSwitch;
	Bool on = TheGlobalData->m_remasterHDTextures != 0;
	AsciiString dir = "RemasterHD\\";
	if (TheGlobalData->m_remasterHDTexturesDir.isNotEmpty())
	{
		on = TRUE;
		dir = TheGlobalData->m_remasterHDTexturesDir;
		if (!dir.endsWith("\\") && !dir.endsWith("/"))
			dir.concat('\\');
	}
	if (sw.compareNoCase("on") == 0 || sw.compareNoCase("yes") == 0 || sw.compareNoCase("1") == 0)
		on = TRUE;
	else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("no") == 0 || sw.compareNoCase("0") == 0)
		on = FALSE;
	if (!on)
		return 0;

	FilenameList archives;
	TheLocalFileSystem->getFileListInDirectory(dir, "", "*.hdbig", archives, FALSE);
	if (TheGlobalData->m_remasterHDTexturesDir.isNotEmpty())
		TheLocalFileSystem->getFileListInDirectory(dir, "", "*.big", archives, FALSE);

	Int total = 0;
	for (FilenameListIter it = archives.begin(); it != archives.end(); ++it)
	{
		// FindFirstFile's 3-letter extension rule: "*.big" also matches "*.bigxyz"; take only the two real extensions.
		if (!it->endsWithNoCase(".hdbig") && !it->endsWithNoCase(".big"))
			continue;
		if (m_archiveFileMap.find(*it) != m_archiveFileMap.end())
			continue;
		ArchiveFile *archiveFile = openArchiveFile(it->str());
		if (archiveFile == nullptr)
			continue;
		Int taken = loadTexturesIntoDirectoryTree(archiveFile);
		m_archiveFileMap[*it] = archiveFile;
		total += taken;
		DEBUG_LOG(("ArchiveFileSystem::loadRemasterHDTextures - %s: %d texture files mounted.", it->str(), taken));
	}
	return total;
}

// 0 Hour Remastered (sharp interface, hud-art track): high-res versions of the interface pages the player sees while
// playing (command-bar frame, unit / building / upgrade / power buttons, general's emblems), made from the game's own art
// by our own upscale pipeline (tools\hdtex\hud_pack.py). Folder GameData\RemasterHUD, archives *.hdbig; same filter as
// the HD textures (image files under Art\Textures only, same names), mounted in front of them. Mounted only when
// RemasterSharpHUD (or -remasterSharpHUD on) is on AND the screen is larger than 1920x1080 - at 1080p and below the
// 2x pages (RemasterHD\0HR_ZHUDIcons.hdbig) are enough. The pages are bigger pictures of the same art: positions and sizes on screen
// come from the MappedImage INI (TextureWidth / Height), so the layout cannot change. Off = nothing happens.
Int ArchiveFileSystem::loadRemasterSharpHUDArt()
{
	const AsciiString& sw = TheGlobalData->m_remasterSharpHUDSwitch;
	Bool on = TheGlobalData->m_remasterSharpHUD != 0;
	if (sw.compareNoCase("on") == 0 || sw.compareNoCase("yes") == 0 || sw.compareNoCase("1") == 0)
		on = TRUE;
	else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("no") == 0 || sw.compareNoCase("0") == 0)
		on = FALSE;
	if (!on)
		return 0;

	const Int xres = TheGlobalData->m_xResolution;
	const Int yres = TheGlobalData->m_yResolution;
	if (xres <= 1920 && yres <= 1080)
	{
		// The 2x pages (unit / power / promotion pictures) normally come with the HD textures. With the HD textures off they are
		// mounted here on their own, so the pictures are never the small originals while the sharp interface is on.
		const char* icons = "RemasterHD\\0HR_ZHUDIcons.hdbig";
		Int iconPages = 0;
		if (m_archiveFileMap.find(AsciiString(icons)) == m_archiveFileMap.end() && TheLocalFileSystem->doesFileExist(icons))
		{
			ArchiveFile *iconFile = openArchiveFile(icons);
			if (iconFile != nullptr)
			{
				iconPages = loadTexturesIntoDirectoryTree(iconFile);
				m_archiveFileMap[AsciiString(icons)] = iconFile;
			}
		}
#if defined(GENONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSharpHUD: interface art: screen %dx%d is not larger than 1920x1080, 4x pages not needed; %d 2x pages mounted here", xres, yres, iconPages);
#endif
		return iconPages;
	}

	const Bool testDir = TheGlobalData->m_remasterSharpHUDArtDir.isNotEmpty();
	AsciiString dir = "RemasterHUD\\";
	if (testDir)
	{
		dir = TheGlobalData->m_remasterSharpHUDArtDir;
		if (!dir.endsWith("\\") && !dir.endsWith("/"))
			dir.concat('\\');
	}

	FilenameList archives;
	TheLocalFileSystem->getFileListInDirectory(dir, "", "*.hdbig", archives, FALSE);
	if (testDir)
		TheLocalFileSystem->getFileListInDirectory(dir, "", "*.big", archives, FALSE);

	Int total = 0;
	Int packs = 0;
	for (FilenameListIter it = archives.begin(); it != archives.end(); ++it)
	{
		if (!it->endsWithNoCase(".hdbig") && !it->endsWithNoCase(".big"))
			continue;
		if (m_archiveFileMap.find(*it) != m_archiveFileMap.end())
			continue;
		ArchiveFile *archiveFile = openArchiveFile(it->str());
		if (archiveFile == nullptr)
			continue;
		Int taken = loadTexturesIntoDirectoryTree(archiveFile);
		m_archiveFileMap[*it] = archiveFile;
		total += taken;
		++packs;
	}
#if defined(GENONLINE)
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSharpHUD: interface art: %d high-res pages mounted from %d pack(s) in %s (screen %dx%d)", total, packs, dir.str(), xres, yres);
#endif
	return total;
}

// =============================================================================================
// 0 Hour Remastered (shade track, plan E; docs\plans\MODELS_AND_UPGRADES.md section 5): replacement models, e.g. rounder
// wheels. GameData\RemasterModels\*.hdbig (or -remasterHDModelsDir) when RemasterHDModels / -remasterHDModels is on. An
// archive is a whitelist: only the files listed in its 0hr_modelmanifest.txt are mounted, one line each,
// "<path>|<original path>|<original bytes>|<original CRC-32, 8 hex digits>" (tools\w3d\pack_models.py), and a file is
// mounted only when ALL of these hold:
//   - it is a plain art\w3d\<name>.w3d path and replaces that same path;
//   - the original the game would load now (loose file first, then the archives) has exactly that size and CRC-32, so it
//     is the file the replacement was made and checked against;
//   - its logic-visible part is byte-identical to that original: every top-level chunk except the meshes (skeleton,
//     animations, HLOD sub-object list and bones, aggregates, boxes, ...) byte for byte and in order, and the same meshes
//     in the same order with the same container.name and attribute flags (hidden / collision). Only the triangles, UVs,
//     normals and textures of meshes may differ, and the logic never reads those (it reads bones and sub-object names,
//     ModelConditionInfo::validateStuff). The same rule as tools\w3d\w3d.py's bone checker, checked again here at mount.
// Anything else is skipped and the original stays.
// =============================================================================================
static UnsignedInt remasterCrc32(const unsigned char* p, size_t n)
{
	UnsignedInt crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < n; ++i)
	{
		crc ^= p[i];
		for (int k = 0; k < 8; ++k)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

static Bool remasterReadWholeFile(File* file, std::vector<unsigned char>& out)
{
	out.clear();
	if (file == nullptr)
		return FALSE;
	Int size = file->size();
	if (size > 0)
		out.resize(size);
	Int got = size > 0 ? file->read(&out[0], size) : 0;
	file->close();
	return size >= 0 && got == size;
}

// The logic-visible signature of a W3D file (see above); FALSE if the chunk structure is broken.
static Bool remasterW3DLogicSignature(const std::vector<unsigned char>& d, std::string& sig)
{
	sig.clear();
	size_t o = 0;
	while (o + 8 <= d.size())
	{
		UnsignedInt id, size;
		memcpy(&id, &d[o], 4);
		memcpy(&size, &d[o + 4], 4);
		size &= 0x7FFFFFFFu;
		if (o + 8 + (size_t)size > d.size())
			return FALSE;
		if (id != 0x00000000u)	// not a mesh: byte for byte, header included
		{
			sig.append((const char*)&d[o], 8 + (size_t)size);
		}
		else
		{
			Bool header = FALSE;
			size_t so = o + 8;
			const size_t se = o + 8 + size;
			while (so + 8 <= se)
			{
				UnsignedInt sid, ssize;
				memcpy(&sid, &d[so], 4);
				memcpy(&ssize, &d[so + 4], 4);
				ssize &= 0x7FFFFFFFu;
				if (so + 8 + (size_t)ssize > se)
					return FALSE;
				if (sid == 0x0000001Fu && ssize >= 40)	// W3D_CHUNK_MESH_HEADER3: attributes, mesh name, container name
				{
					sig.append("MESH", 4);
					sig.append((const char*)&d[so + 8 + 4], 36);
					header = TRUE;
					break;
				}
				so += 8 + (size_t)ssize;
			}
			if (!header)
				return FALSE;
		}
		o += 8 + (size_t)size;
	}
	return o == d.size();
}

static Bool isRemasterModelPath(const AsciiString& lowerPath)
{
	const char* s = lowerPath.str();
	if (strncmp(s, "art\\w3d\\", 8) != 0)
		return FALSE;
	const char* rest = s + 8;
	const size_t len = strlen(rest);
	return len > 4 && strcmp(rest + len - 4, ".w3d") == 0 && strpbrk(rest, "\\/") == nullptr && strstr(rest, "..") == nullptr;
}

// The manifest check of one replacement-model archive (see above): the art\w3d paths that may be mounted from it. Every check
// reads the original as the game would load it now (loose file first, then the archive tree), so call this before any of
// the archive's models go into the tree.
void ArchiveFileSystem::checkRemasterModelManifest(ArchiveFile *archiveFile, std::vector<AsciiString>& mount, Int& listed,
	Int& skippedOriginal, Int& skippedLogic, Int& skippedOther)
{
	mount.clear();
	listed = skippedOriginal = skippedLogic = skippedOther = 0;
	std::vector<unsigned char> text;
	remasterReadWholeFile(archiveFile->openFile("0hr_modelmanifest.txt"), text);
	text.push_back(0);
	const char* p = (const char*)&text[0];
	while (*p)
	{
		const char* eol = strpbrk(p, "\r\n");
		std::string line(p, eol ? eol - p : strlen(p));
		p = eol ? eol + 1 : p + line.size();
		size_t a = line.find('|');
		size_t b = a == std::string::npos ? std::string::npos : line.find('|', a + 1);
		size_t c = b == std::string::npos ? std::string::npos : line.find('|', b + 1);
		if (c == std::string::npos)
			continue;
		++listed;
		AsciiString path(line.substr(0, a).c_str());
		AsciiString origPath(line.substr(a + 1, b - a - 1).c_str());
		path.toLower();
		origPath.toLower();
		const UnsignedInt origBytes = (UnsignedInt)strtoul(line.c_str() + b + 1, nullptr, 10);
		const UnsignedInt origCrc = (UnsignedInt)strtoul(line.c_str() + c + 1, nullptr, 16);
		if (!isRemasterModelPath(path) || path.compare(origPath) != 0)
		{
			++skippedOther;
			continue;
		}
		// the original, as the game would load it without this archive (loose file first, then the archive tree)
		std::vector<unsigned char> orig, repl;
		File* of = TheLocalFileSystem->doesFileExist(path.str()) ? TheLocalFileSystem->openFile(path.str(), File::READ | File::BINARY) : openFile(path.str());
		if (!remasterReadWholeFile(of, orig) || orig.size() != origBytes || remasterCrc32(orig.empty() ? nullptr : &orig[0], orig.size()) != origCrc)
		{
			++skippedOriginal;
			continue;
		}
		std::string sigOrig, sigRepl;
		if (!remasterReadWholeFile(archiveFile->openFile(path.str()), repl) || !remasterW3DLogicSignature(orig, sigOrig)
			|| !remasterW3DLogicSignature(repl, sigRepl) || sigOrig != sigRepl)
		{
			++skippedLogic;
			continue;
		}
		mount.push_back(path);
	}
}

// The same walk as loadIntoDirectoryTree with overwrite TRUE: the file (lower-case path) goes in front of the same path in
// every archive mounted so far (retail, the Community Patch, earlier remaster packs).
void ArchiveFileSystem::mountRemasterFileInFront(ArchiveFile *archiveFile, const AsciiString& lowerPath)
{
	if (isRemasterModFile(lowerPath.str()))
		return;	// a mod's file is never replaced
#if defined(GENONLINE)
	// GO's priority mount (loadIntoDirectoryTree): Remaster packs go in front of the same paths by hand (below), at mod rank.
	archiveFile->setPriority(ARCHIVE_PRIORITY_MOD);
#endif
	ArchivedDirectoryInfo *dirInfo = &m_rootDirectory;
	AsciiString dpath;
	AsciiString token;
	AsciiString tokenizer = lowerPath;
	Bool infoInPath = tokenizer.nextToken(&token, "\\/");
	while (infoInPath && (!token.find('.') || tokenizer.find('.')))
	{
		dpath.concat(token);
		dpath.concat('\\');
		ArchivedDirectoryInfoMap::iterator tempiter = dirInfo->m_directories.find(token);
		if (tempiter == dirInfo->m_directories.end())
		{
			dirInfo = &(dirInfo->m_directories[token]);
			dirInfo->m_path = dpath;
			dirInfo->m_directoryName = token;
		}
		else
		{
			dirInfo = &tempiter->second;
		}
		infoInPath = tokenizer.nextToken(&token, "\\/");
	}
	ArchivedFileLocationMap::iterator fileIt = dirInfo->m_files.lower_bound(token);	// in front of every archive that has this path
	dirInfo->m_files.insert(fileIt, std::make_pair(token, archiveFile));
}

Int ArchiveFileSystem::loadRemasterHDModels()
{
	const AsciiString& sw = TheGlobalData->m_remasterHDModelsSwitch;
	Bool on = TheGlobalData->m_remasterHDModels != 0;
	AsciiString dir = "RemasterModels\\";
	if (TheGlobalData->m_remasterHDModelsDir.isNotEmpty())
	{
		on = TRUE;
		dir = TheGlobalData->m_remasterHDModelsDir;
		if (!dir.endsWith("\\") && !dir.endsWith("/"))
			dir.concat('\\');
	}
	if (sw.compareNoCase("on") == 0 || sw.compareNoCase("yes") == 0 || sw.compareNoCase("1") == 0)
		on = TRUE;
	else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("no") == 0 || sw.compareNoCase("0") == 0)
		on = FALSE;
	if (!on)
		return 0;

	FilenameList archives;
	TheLocalFileSystem->getFileListInDirectory(dir, "", "*.hdbig", archives, FALSE);
	Int total = 0;
	for (FilenameListIter it = archives.begin(); it != archives.end(); ++it)
	{
		if (!it->endsWithNoCase(".hdbig") || m_archiveFileMap.find(*it) != m_archiveFileMap.end())
			continue;
		// the "HD unit models" pack (0HR_HDUnits*.hdbig) has its own switch: loadRemasterHDUnitsCheck / Mount
		if (RemasterHDUnits_IsPackArchive(it->str()))
			continue;
		ArchiveFile *archiveFile = openArchiveFile(it->str());
		if (archiveFile == nullptr)
			continue;

		Int taken = 0, listed = 0, skippedOriginal = 0, skippedLogic = 0, skippedOther = 0;
		std::vector<AsciiString> mount;
		checkRemasterModelManifest(archiveFile, mount, listed, skippedOriginal, skippedLogic, skippedOther);

		// The model goes in front of the same path in retail and the Community Patch. Done after all the checks above, so
		// every check saw the original.
		for (size_t i = 0; i < mount.size(); ++i)
		{
			mountRemasterFileInFront(archiveFile, mount[i]);
			++taken;
		}
		if (taken == 0)
		{
			// nothing of ours in it (e.g. the other remaster loader's pack, which shares this folder): close it and leave it
			// out of the map, so the other loader still opens it
			delete archiveFile;
			continue;
		}
		m_archiveFileMap[*it] = archiveFile;
		total += taken;
#if defined(GENONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterModels: %s: %d models mounted of %d listed, %d skipped (original changed or missing), %d skipped (bones/names not identical), %d skipped (bad entry)",
			it->str(), taken, listed, skippedOriginal, skippedLogic, skippedOther);
#endif
	}
	return total;
}

// =============================================================================================
// 0 Hour Remastered: "HD unit models" (RemasterHDUnits / -remasterHDUnits on|off; rules in Common\RemasterHDUnits.h).
// GameData\RemasterModels\0HR_HDUnits*.hdbig (or -remasterHDUnitsDir <folder>, testing aid). Off = never opened. On:
//   loadRemasterHDUnitsCheck (before the rounder-tyre pack): the replacement models are checked against the ORIGINAL
//     models with the same rule as the rounder-tyre pack (checkRemasterModelManifest); the ZHR_ parts, their textures
//     and the add-on table remaster\addons\hd_*.txt mount as new names only (never shadow a file that exists).
//   loadRemasterHDUnitsMount (after the rounder-tyre pack): the checked models go in front of everything, so an HD unit
//     wins over the rounder-tyre copy of the same model.
// =============================================================================================
struct RemasterHDUnitsPending
{
	ArchiveFile *archiveFile;
	AsciiString path;
};
static std::vector<RemasterHDUnitsPending> s_remasterHDUnitsPending;

static Bool remasterHDUnitsSwitchOn()
{
	// -remasterHDUnitsDir implies on unless -remasterHDUnits off is given (as -remasterHDModelsDir)
	const Int option = TheGlobalData->m_remasterHDUnitsDir.isNotEmpty() ? 1 : TheGlobalData->m_remasterHDUnits;
	return RemasterHDUnits_SwitchOn(option, TheGlobalData->m_remasterHDUnitsSwitch.str()) ? TRUE : FALSE;
}

Int ArchiveFileSystem::loadRemasterHDUnitsCheck()
{
	s_remasterHDUnitsPending.clear();
	if (!remasterHDUnitsSwitchOn())
		return 0;
	AsciiString dir = "RemasterModels\\";
	if (TheGlobalData->m_remasterHDUnitsDir.isNotEmpty())
	{
		dir = TheGlobalData->m_remasterHDUnitsDir;
		if (!dir.endsWith("\\") && !dir.endsWith("/"))
			dir.concat('\\');
	}

	FilenameList archives;
	TheLocalFileSystem->getFileListInDirectory(dir, "", "*.hdbig", archives, FALSE);
	Int totalParts = 0;
	Int archivesSeen = 0;
	for (FilenameListIter it = archives.begin(); it != archives.end(); ++it)
	{
		if (!RemasterHDUnits_IsPackArchive(it->str()) || m_archiveFileMap.find(*it) != m_archiveFileMap.end())
			continue;
		ArchiveFile *archiveFile = openArchiveFile(it->str());
		if (archiveFile == nullptr)
			continue;
		++archivesSeen;

		// replacement models: checked now (the tree has no rounder-tyre or HD-unit model yet), mounted by Mount
		Int listed = 0, skippedOriginal = 0, skippedLogic = 0, skippedOther = 0;
		std::vector<AsciiString> models;
		checkRemasterModelManifest(archiveFile, models, listed, skippedOriginal, skippedLogic, skippedOther);

		// parts, their textures and the hd_*.txt table: new names only
		FilenameList filenameList;
		archiveFile->getFileListInDirectory("", "", "*", filenameList, TRUE);
		Int parts = 0, partsSkipped = 0;
		for (FilenameListIter f = filenameList.begin(); f != filenameList.end(); ++f)
		{
			AsciiString lower = *f;
			lower.toLower();
			if (!RemasterHDUnits_IsPartPath(lower.str()))
				continue;
			FileInfo info;
			if (TheLocalFileSystem->getFileInfo(lower, &info) || getFileInfo(lower, &info))
			{
				++partsSkipped;
				continue;
			}
			mountRemasterFileInFront(archiveFile, lower);
			++parts;
		}

		if (models.empty() && parts == 0)
		{
			delete archiveFile;
#if defined(GENONLINE)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHDUnits: %s: nothing usable (%d models listed, %d skipped (original changed or missing), %d skipped (bones/names not identical), %d skipped (bad entry), %d parts skipped (name exists))",
				it->str(), listed, skippedOriginal, skippedLogic, skippedOther, partsSkipped);
#endif
			continue;
		}
		m_archiveFileMap[*it] = archiveFile;
		for (size_t i = 0; i < models.size(); ++i)
		{
			RemasterHDUnitsPending pending;
			pending.archiveFile = archiveFile;
			pending.path = models[i];
			s_remasterHDUnitsPending.push_back(pending);
		}
		totalParts += parts;
#if defined(GENONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHDUnits: %s: %d models checked of %d listed, %d skipped (original changed or missing), %d skipped (bones/names not identical), %d skipped (bad entry); %d parts/textures/tables mounted, %d skipped (name exists)",
			it->str(), (Int)models.size(), listed, skippedOriginal, skippedLogic, skippedOther, parts, partsSkipped);
#endif
	}
#if defined(GENONLINE)
	if (archivesSeen == 0)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHDUnits: on, but no %s*.hdbig in %s", ZHR_HDUNITS_ARCHIVE_PREFIX, dir.str());
#endif
	return totalParts;
}

Int ArchiveFileSystem::loadRemasterHDUnitsMount()
{
	Int taken = 0;
	for (size_t i = 0; i < s_remasterHDUnitsPending.size(); ++i)
	{
		mountRemasterFileInFront(s_remasterHDUnitsPending[i].archiveFile, s_remasterHDUnitsPending[i].path);
		++taken;
	}
	const Bool on = remasterHDUnitsSwitchOn();
	s_remasterHDUnitsPending.clear();
#if defined(GENONLINE)
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHDUnits: %s, %d HD unit models mounted in front of the rounder-tyre pack (RemasterHDModels %s, %d tyre models)",
		on ? "on" : "off", taken, TheGlobalData->m_remasterHDModelsFiles > 0 ? "mounted" : "not mounted", TheGlobalData->m_remasterHDModelsFiles);
#else
	(void)on;
#endif
	return taken;
}

// 0 Hour Remastered (ground grass): RemasterGrass (Options.ini) or -remasterGrass <on|off|log> - the same reading as
// W3DRemasterGrass.cpp resolve(); off when headless. Used only to mount the grass art pack (0HR_Grass*.hdbig) on its own.
static Bool remasterGrassSwitchOn()
{
	if (TheGlobalData != nullptr && TheGlobalData->m_headless)
		return FALSE;
	Bool on = FALSE;
	{
		OptionPreferences pref;
		OptionPreferences::const_iterator it = pref.find("RemasterGrass");
		if (it != pref.end())
		{
			AsciiString v = it->second;
			v.trim();
			on = v.compareNoCase("on") == 0 || v.compareNoCase("1") == 0 || v.compareNoCase("yes") == 0 || v.compareNoCase("log") == 0;
		}
	}
	const char* cl = GetCommandLineA();
	const char* name = "-remasterGrass";
	const size_t n = strlen(name);
	for (const char* p = cl; p != nullptr && *p != 0; ++p)
	{
		if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t'))
		{
			p += n;
			while (*p == ' ' || *p == '\t')
				++p;
			AsciiString w;
			for (; *p != 0 && *p != ' ' && *p != '\t'; ++p)
				w.concat(*p);
			if (w.compareNoCase("on") == 0 || w.compareNoCase("1") == 0 || w.compareNoCase("yes") == 0 || w.compareNoCase("log") == 0)
				on = TRUE;
			else if (w.compareNoCase("off") == 0 || w.compareNoCase("0") == 0 || w.compareNoCase("no") == 0)
				on = FALSE;
			break;
		}
	}
	return on;
}

static Bool isRemasterGrassPack(const AsciiString& path)
{
	const char* s = path.str();
	const char* slash = strrchr(s, '\\');
	const char* slash2 = strrchr(s, '/');
	if (slash2 != nullptr && (slash == nullptr || slash2 > slash))
		slash = slash2;
	const char* base = slash != nullptr ? slash + 1 : s;
	return _strnicmp(base, "0HR_Grass", 9) == 0;
}

// 0 Hour Remastered (upgrade parts, docs\plans\MODELS_AND_UPGRADES.md section 3): mount the draw-only add-on models when
// RemasterUpgradeParts (or -remasterUpgradeParts) is on. Folder GameData\RemasterModels, archives *.hdbig (never seen by
// the game folder's "*.big" scan). Only NEW names are taken: art\w3d\zhr_*.w3d and their textures art\textures\zhr_*.tga/.dds, and only when no other archive or loose
// file already has that path, so no existing model, texture or INI can ever be replaced from here.
Int ArchiveFileSystem::loadRemasterModels()
{
	const AsciiString& sw = TheGlobalData->m_remasterUpgradePartsSwitch;
	Bool on = TheGlobalData->m_remasterUpgradeParts != 0;
	if (sw.compareNoCase("on") == 0 || sw.compareNoCase("yes") == 0 || sw.compareNoCase("1") == 0)
		on = TRUE;
	else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("no") == 0 || sw.compareNoCase("0") == 0)
		on = FALSE;
	// road wheels (ZHR_RW* add-ons) use the same new-names-only mount
	Bool roadWheels = TheGlobalData->m_remasterRoadWheels != 0;
	const AsciiString& rw = TheGlobalData->m_remasterRoadWheelsSwitch;
	if (rw.compareNoCase("on") == 0 || rw.compareNoCase("yes") == 0 || rw.compareNoCase("1") == 0)
		roadWheels = TRUE;
	else if (rw.compareNoCase("off") == 0 || rw.compareNoCase("no") == 0 || rw.compareNoCase("0") == 0)
		roadWheels = FALSE;
	// building break-up (ZHR_D* pieces + remaster\debris\*.txt) uses the same new-names-only mount
	Bool debris = TheGlobalData->m_remasterBuildingDebris != 0;
	const AsciiString& db = TheGlobalData->m_remasterBuildingDebrisSwitch;
	if (db.compareNoCase("on") == 0 || db.compareNoCase("yes") == 0 || db.compareNoCase("1") == 0 || db.compareNoCase("log") == 0)
		debris = TRUE;
	else if (db.compareNoCase("off") == 0 || db.compareNoCase("no") == 0 || db.compareNoCase("0") == 0)
		debris = FALSE;
	// tank deaths (optional ZHR_TD* art: charred turrets, fragments) use the same new-names-only mount
	Bool tankDeaths = TheGlobalData->m_remasterTankDeaths != 0;
	const AsciiString& td = TheGlobalData->m_remasterTankDeathsSwitch;
	if (td.compareNoCase("on") == 0 || td.compareNoCase("log") == 0 || td.compareNoCase("1") == 0)
		tankDeaths = TRUE;
	else if (td.compareNoCase("off") == 0 || td.compareNoCase("0") == 0)
		tankDeaths = FALSE;
	// ground grass: its art pack (0HR_Grass*.hdbig) also mounts when only RemasterGrass is on; then nothing else from this
	// folder is opened (the other packs still load exactly when they did before)
	const Bool grassOnly = !on && !roadWheels && !debris && !tankDeaths && remasterGrassSwitchOn();
	if (!on && !roadWheels && !debris && !tankDeaths && !grassOnly)
		return 0;

	AsciiString dir = "RemasterModels\\";
	FilenameList archives;
	TheLocalFileSystem->getFileListInDirectory(dir, "", "*.hdbig", archives, FALSE);

	Int total = 0;
	for (FilenameListIter it = archives.begin(); it != archives.end(); ++it)
	{
		if (!it->endsWithNoCase(".hdbig"))
			continue;
		if (m_archiveFileMap.find(*it) != m_archiveFileMap.end())
			continue;
		// the "HD unit models" pack (0HR_HDUnits*.hdbig) mounts its parts only through its own switch (loadRemasterHDUnitsCheck)
		if (RemasterHDUnits_IsPackArchive(it->str()))
			continue;
		if (grassOnly && !isRemasterGrassPack(*it))
			continue;
		ArchiveFile *archiveFile = openArchiveFile(it->str());
		if (archiveFile == nullptr)
			continue;

#if defined(GENONLINE)
		archiveFile->setPriority(ARCHIVE_PRIORITY_MOD);	// see loadTexturesIntoDirectoryTree
#endif
		FilenameList filenameList;
		archiveFile->getFileListInDirectory("", "", "*", filenameList, TRUE);
		Int taken = 0;
		Int skipped = 0;
		for (FilenameListIter f = filenameList.begin(); f != filenameList.end(); ++f)
		{
			AsciiString lower = *f;
			lower.toLower();
			const Bool model = lower.startsWith("art\\w3d\\zhr_") && lower.endsWith(".w3d");
			const Bool texture = lower.startsWith("art\\textures\\zhr_") && (lower.endsWith(".tga") || lower.endsWith(".dds"));
			const Bool table = lower.startsWith("remaster\\addons\\") && lower.endsWith(".txt");	// add-on table rows (W3DRemasterAddOnTable.h); the game never reads this folder
			const Bool debrisTable = lower.startsWith("remaster\\debris\\") && lower.endsWith(".txt");	// building break-up table (W3DRemasterDebrisSim.h); the game never reads this folder
			if (!model && !texture && !table && !debrisTable)
			{
				++skipped;
				continue;
			}
			// a new name only: never shadow a file that exists anywhere else
			FileInfo info;
			if (TheLocalFileSystem->getFileInfo(lower, &info) || getFileInfo(lower, &info))
			{
				++skipped;
				continue;
			}
			ArchivedDirectoryInfo *dirInfo = &m_rootDirectory;
			AsciiString path;
			AsciiString token;
			AsciiString tokenizer = lower;
			Bool infoInPath = tokenizer.nextToken(&token, "\\/");
			while (infoInPath && (!token.find('.') || tokenizer.find('.')))
			{
				path.concat(token);
				path.concat('\\');
				ArchivedDirectoryInfoMap::iterator tempiter = dirInfo->m_directories.find(token);
				if (tempiter == dirInfo->m_directories.end())
				{
					dirInfo = &(dirInfo->m_directories[token]);
					dirInfo->m_path = path;
					dirInfo->m_directoryName = token;
				}
				else
				{
					dirInfo = &tempiter->second;
				}
				infoInPath = tokenizer.nextToken(&token, "\\/");
			}
			ArchivedFileLocationMap::iterator fileIt = dirInfo->m_files.lower_bound(token);	// in front of every archive that has this path
			dirInfo->m_files.insert(fileIt, std::make_pair(token, archiveFile));
			++taken;
		}
		if (taken == 0)
		{
			// nothing of ours in it (e.g. the other remaster loader's pack, which shares this folder): close it and leave it
			// out of the map, so the other loader still opens it
			delete archiveFile;
			continue;
		}
		m_archiveFileMap[*it] = archiveFile;
		total += taken;
#if defined(GENONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, grassOnly ? "RemasterGrass: %s: %d files mounted (grass art pack only), %d skipped" : "RemasterUpgradeParts: %s: %d add-on models mounted, %d skipped (not art\\w3d\\zhr_*.w3d or art\\textures\\zhr_*, or the name already exists)",
			archiveFile->getName().str(), taken, skipped);
#endif
	}
	return total;
}

void ArchiveFileSystem::loadRemasterPacks()
{
	// 0 Hour Remastered (Phase 6): HD textures in front of retail, the data packs and -mod (a texture another archive changed
	// fails the manifest size check and keeps that archive's file).
	TheWritableGlobalData->m_remasterHDTexturesFiles = loadRemasterHDTextures();
	// sharp interface: high-res interface pages in front of the HD textures' own (2x) interface pages
	TheWritableGlobalData->m_remasterSharpHUDArtFiles = loadRemasterSharpHUDArt();
	// upgrade parts: draw-only add-on models, new art\w3d\zhr_* names only (before the replacement models; each loader keeps
	// only the archives it takes files from)
	TheWritableGlobalData->m_remasterModelsFiles = loadRemasterModels();
	// HD unit models (RemasterHDUnits): models checked against the originals now, parts / table mounted now (new names)
	TheWritableGlobalData->m_remasterHDUnitsParts = loadRemasterHDUnitsCheck();
	// shade (plan E): replacement models (rounder wheels), whitelisted and checked against their originals
	TheWritableGlobalData->m_remasterHDModelsFiles = loadRemasterHDModels();
	// HD unit models: in front of the rounder-tyre copies (AFTER them, so an HD unit's own model and tyres win)
	TheWritableGlobalData->m_remasterHDUnitsFiles = loadRemasterHDUnitsMount();
}
