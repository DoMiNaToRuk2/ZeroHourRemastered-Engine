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
#include "Common/RemasterHDUnits.h"
#include "Common/OptionPreferences.h"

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

// 0 Hour Remastered (sharp interface): originals that an earlier Remaster texture pack already checked and now stands in
// front of (path -> the original's size it was checked against). A later pack made from the same original (the sharp
// interface pages whose original is already a .dds, e.g. the general's-power pages) would otherwise see the earlier
// pack's bigger file where it expects the original and be skipped.
static std::map<AsciiString, UnsignedInt> s_remasterHDCheckedOriginals;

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

// 0 Hour Remastered (sharp interface, hud-art track): high-res versions of the interface pages the player sees while
// playing (command-bar frame, unit / building / upgrade / power buttons, general's emblems), made from the game's own art
// by our own upscale pipeline (tools\hdtex\hud_pack.py). Folder GameData\RemasterHUD, archives *.hdbig; same filter as
// the HD textures (image files under Art\Textures only, same names), mounted in front of them. Mounted only when
// RemasterSharpHUD (or -remasterSharpHUD on) is on AND the screen is larger than 1920x1080 - at 1080p and below the
// original pages are already drawn about 1:1. The pages are bigger pictures of the same art: positions and sizes on screen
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
#if defined(GENERALS_ONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSharpHUD: interface art: screen %dx%d is not larger than 1920x1080, original pages kept", xres, yres);
#endif
		return 0;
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
#if defined(GENERALS_ONLINE)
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
	ArchivedFileLocationMap::iterator fileIt = dirInfo->m_files.find(token);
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
#if defined(GENERALS_ONLINE)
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
#if defined(GENERALS_ONLINE)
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
#if defined(GENERALS_ONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHDUnits: %s: %d models checked of %d listed, %d skipped (original changed or missing), %d skipped (bones/names not identical), %d skipped (bad entry); %d parts/textures/tables mounted, %d skipped (name exists)",
			it->str(), (Int)models.size(), listed, skippedOriginal, skippedLogic, skippedOther, parts, partsSkipped);
#endif
	}
#if defined(GENERALS_ONLINE)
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
#if defined(GENERALS_ONLINE)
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
			ArchivedFileLocationMap::iterator fileIt = dirInfo->m_files.find(token);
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
#if defined(GENERALS_ONLINE)
		NetworkLog(ELogVerbosity::LOG_RELEASE, grassOnly ? "RemasterGrass: %s: %d files mounted (grass art pack only), %d skipped" : "RemasterUpgradeParts: %s: %d add-on models mounted, %d skipped (not art\\w3d\\zhr_*.w3d or art\\textures\\zhr_*, or the name already exists)",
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
