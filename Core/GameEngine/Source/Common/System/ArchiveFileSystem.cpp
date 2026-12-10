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
#include "Common/ArchiveFile.h"
#include "Common/ArchiveFileSystem.h"
#include "Common/AsciiString.h"
#include "Common/LocalFileSystem.h"
#include "Common/PerfTimer.h"

#include <map>
#include <string>
#include <vector>
#include "../NGMP_include.h"
#include "../OnlineServices_Init.h"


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

static AsciiString getBaseFilename(const AsciiString& path)
{
	const char* str = path.str();
	const char* p1 = strrchr(str, '\\');
	const char* p2 = strrchr(str, '/');
	const char* sep = (p1 == nullptr) ? p2 : ((p2 == nullptr) ? p1 : ((p1 > p2) ? p1 : p2));
	return sep ? AsciiString(sep + 1) : path;
}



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
}

void ArchiveFileSystem::loadIntoDirectoryTree(ArchiveFile *archiveFile, Bool overwrite, Bool sortedByName)
{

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

		ArchivedFileLocationMap::iterator fileIt;
		if (sortedByName)
		{
			// Insert by case-insensitive archive filename, matching game folder load order where the alphabetically first archive wins.
			const AsciiString baseName = getBaseFilename(archiveFile->getName());
			std::pair<ArchivedFileLocationMap::iterator, ArchivedFileLocationMap::iterator> range = dirInfo->m_files.equal_range(token);
			fileIt = range.first;
			while (fileIt != range.second && getBaseFilename(fileIt->second->getName()).compareNoCase(baseName) <= 0)
				++fileIt;
		}
		else if (overwrite)
		{
			// When overwriting, try place the new value at the beginning of the key list.
			fileIt = dirInfo->m_files.find(token);
		}
		else
		{
			// Append to the end of the key list.
			fileIt = dirInfo->m_files.end();
		}

		dirInfo->m_files.insert(fileIt, std::make_pair(token, archiveFile));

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

Int ArchiveFileSystem::loadTexturesIntoDirectoryTree(ArchiveFile *archiveFile)
{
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
				++skippedChanged;
				continue;
			}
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

		ArchivedFileLocationMap::iterator fileIt = dirInfo->m_files.find(token);
		dirInfo->m_files.insert(fileIt, std::make_pair(token, archiveFile));
		++taken;
		if (isTerrain)
			++terrainTaken;
	}
	TheWritableGlobalData->m_remasterHDTerrainFiles += terrainTaken;
	if (terrainFileScale > TheWritableGlobalData->m_remasterHDTerrainFileScale)
		TheWritableGlobalData->m_remasterHDTerrainFileScale = terrainFileScale;
#if defined(GENERALS_ONLINE)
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
	if (!on)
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
		ArchiveFile *archiveFile = openArchiveFile(it->str());
		if (archiveFile == nullptr)
			continue;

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
			if (!model && !texture && !table)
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
			ArchivedFileLocationMap::iterator fileIt = dirInfo->m_files.find(token);
			dirInfo->m_files.insert(fileIt, std::make_pair(token, archiveFile));
			++taken;
		}
		m_archiveFileMap[*it] = archiveFile;
		total += taken;
#if defined(GENERALS_ONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterUpgradeParts: %s: %d add-on models mounted, %d skipped (not art\\w3d\\zhr_*.w3d or art\\textures\\zhr_*, or the name already exists)",
			archiveFile->getName().str(), taken, skipped);
#endif
	}
	return total;
}

void ArchiveFileSystem::loadMods()
{
#if defined(GENERALS_ONLINE) && defined(GENERALS_ONLINE_COMMUNITY_PATCH_CHANGES)
    // load community data patch BIG
	if (NGMP_OnlineServicesManager::Settings.DataPacks_UseCommunityPatch()
		&& !TheGlobalData->m_commandLineData.isCommunityDataPatchDisabled())
    {
        std::string strBigPath = std::format("{}GeneralsOnlineGameData/500_900_CommunityPatch_CoreINI.big", TheGlobalData->getPath_UserData().str());
        bool bLoaded = false;
        if (TheLocalFileSystem->doesFileExist(strBigPath.c_str()))
        {
            ArchiveFile* archiveFile = openArchiveFile(strBigPath.c_str());
            if (archiveFile != nullptr)
            {
                // Sorted by filename so the patch respects the addon number order of BIGs in the game folder.
                loadIntoDirectoryTree(archiveFile, FALSE, TRUE);
                m_archiveFileMap[AsciiString(strBigPath.c_str())] = archiveFile;
                bLoaded = true;
            }
        }
        NetworkLog(ELogVerbosity::LOG_RELEASE, "Loaded community patch (%s): %d", strBigPath.c_str(), bLoaded);
    }
#endif

	// 0 Hour Remastered (Phase 6): HD textures in front of retail and the Community Patch; -mod archives below still go in
	// front of them.
	TheWritableGlobalData->m_remasterHDTexturesFiles = loadRemasterHDTextures();
	TheWritableGlobalData->m_remasterModelsFiles = loadRemasterModels();	// upgrade parts: new names only

	if (TheGlobalData->m_modBIG.isNotEmpty())
	{
		ArchiveFile *archiveFile = openArchiveFile(TheGlobalData->m_modBIG.str());

		if (archiveFile != nullptr) {
			DEBUG_LOG(("ArchiveFileSystem::loadMods - loading %s into the directory tree.", TheGlobalData->m_modBIG.str()));
			loadIntoDirectoryTree(archiveFile, TRUE);
			m_archiveFileMap[TheGlobalData->m_modBIG] = archiveFile;
			DEBUG_LOG(("ArchiveFileSystem::loadMods - %s inserted into the archive file map.", TheGlobalData->m_modBIG.str()));
		}
		else
		{
			DEBUG_LOG(("ArchiveFileSystem::loadMods - could not openArchiveFile(%s)", TheGlobalData->m_modBIG.str()));
		}
	}

	if (TheGlobalData->m_modDir.isNotEmpty())
	{
		MAYBE_UNUSED Bool ret = loadBigFilesFromDirectory(TheGlobalData->m_modDir, "*.big", TRUE);
		(void)ret;
		DEBUG_ASSERTLOG(ret, ("loadBigFilesFromDirectory(%s) returned FALSE!", TheGlobalData->m_modDir.str()));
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
	Bool infoInPath = tokenizer.nextToken(&token, "\\/");

	while (infoInPath && (!token.find('.') || tokenizer.find('.')))
	{
		ArchivedDirectoryInfoMap::iterator tempiter = dirInfo->m_directories.find(token);
		if (tempiter != dirInfo->m_directories.end())
		{
			dirInfo = &tempiter->second;
			infoInPath = tokenizer.nextToken(&token, "\\/");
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

	return archive->getFileInfo(filename, fileInfo);
}

ArchiveFile* ArchiveFileSystem::getArchiveFile(const AsciiString& filename, FileInstance instance) const
{
	ArchivedDirectoryInfoResult result = const_cast<ArchiveFileSystem*>(this)->getArchivedDirectoryInfo(filename.str());

	if (!result.valid())
		return nullptr;

	stl::const_range<ArchivedFileLocationMap> range = stl::get_range(result.dirInfo->m_files, result.lastToken, instance);

	if (!range.valid())
		return nullptr;
	
	return range.get()->second;
}

void ArchiveFileSystem::getFileListInDirectory(const AsciiString& currentDirectory, const AsciiString& originalDirectory, const AsciiString& searchName, FilenameList &filenameList, Bool searchSubdirectories) const
{
	ArchiveFileMap::const_iterator it = m_archiveFileMap.begin();
	while (it != m_archiveFileMap.end()) {
		it->second->getFileListInDirectory(currentDirectory, originalDirectory, searchName, filenameList, searchSubdirectories);
		it++;
	}
}
