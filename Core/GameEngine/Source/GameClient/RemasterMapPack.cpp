// Zero Hour Remastered: the maps that come with the game. See GameClient/RemasterMapPack.h.
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include <algorithm>
#include <set>
#include <string>
#include <vector>
#include <stdio.h>
#include <string.h>

#include "Common/file.h"
#include "Common/FileSystem.h"
#include "Common/GlobalData.h"
#include "Compression.h"
#include "GameClient/RemasterMapPack.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

#if !defined(_WIN32)
// The paths are built with backslashes and the C runtime of the host wants slashes.
#define fopen(path, mode) fopen(NormalizeWin32PathForHost(path).c_str(), mode)
#endif

namespace
{
	const char* const kListName = "ZHR_MapPack.txt";
	const char* const kFlyKey = "*" REMASTER_FLY_MAP_NAME " 1";	// raise the number when the made map changes
	const unsigned kMaxFiles = 20000;
	const unsigned kMaxFileBytes = 64u * 1024u * 1024u;

	struct Entry { std::string name; unsigned offset; unsigned size; };

	std::string lower(std::string s)
	{
		std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
		return s;
	}

	bool exists(const std::string& path) { return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

	unsigned big32(const unsigned char* p) { return ((unsigned)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
	unsigned get32(const std::string& s, size_t o) { unsigned v; memcpy(&v, s.data() + o, 4); return v; }
	unsigned get16(const std::string& s, size_t o) { unsigned short v; memcpy(&v, s.data() + o, 2); return v; }

	bool writeFile(const std::string& path, const void* data, size_t size)
	{
		FILE* f = fopen(path.c_str(), "wb");
		if (f == nullptr)
			return false;
		const bool ok = size == 0 || fwrite(data, 1, size, f) == size;
		return (fclose(f) == 0) && ok;
	}

	/// Deletes the files of our own side folder (it never holds folders).
	void clearFolder(const std::string& folder)
	{
		WIN32_FIND_DATAA found;
		HANDLE find = FindFirstFileA((folder + "\\*").c_str(), &found);
		if (find == INVALID_HANDLE_VALUE)
			return;
		do
		{
			if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
				DeleteFileA((folder + "\\" + found.cFileName).c_str());
		} while (FindNextFileA(find, &found));
		FindClose(find);
	}

	/// One map folder and one plain file name: nothing that could leave the maps folder.
	bool splitName(const std::string& name, std::string& folder, std::string& file)
	{
		const size_t cut = name.find('\\');
		if (cut == std::string::npos || cut == 0 || cut + 1 >= name.size() || name.find('\\', cut + 1) != std::string::npos)
			return false;
		if (name.find_first_of("/:*?\"<>|") != std::string::npos || name.find("..") != std::string::npos)
			return false;
		folder = name.substr(0, cut);
		file = name.substr(cut + 1);
		return true;
	}

	bool readIndex(FILE* f, std::vector<Entry>& out)
	{
		unsigned char head[16];
		if (fread(head, 1, 16, f) != 16 || memcmp(head, "BIGF", 4) != 0)
			return false;
		const unsigned count = big32(head + 8);
		const unsigned end = big32(head + 12);
		if (count > kMaxFiles || end < 16 || end > 16u * 1024u * 1024u)
			return false;
		std::vector<unsigned char> index(end - 16);
		if (index.empty() || fread(index.data(), 1, index.size(), f) != index.size())
			return false;
		size_t at = 0;
		for (unsigned i = 0; i < count; ++i)
		{
			if (at + 9 > index.size())
				return false;
			Entry e;
			e.offset = big32(&index[at]);
			e.size = big32(&index[at + 4]);
			at += 8;
			while (at < index.size() && index[at] != 0)
				e.name.push_back((char)index[at++]);
			if (at >= index.size() || e.size > kMaxFileBytes)
				return false;
			++at;
			out.push_back(e);
		}
		return true;
	}

	// ---- the fly-around map: the menu background map without its camera flight ----

	struct ChunkIds { unsigned playerScripts, scriptList, group, script, action, moveCamera, lookToward; };

	bool readIds(const std::string& map, size_t& body, ChunkIds& ids)
	{
		if (map.size() < 8 || map.compare(0, 4, "CkMp") != 0)
			return false;
		memset(&ids, 0, sizeof(ids));
		const unsigned count = get32(map, 4);
		size_t at = 8;
		for (unsigned i = 0; i < count; ++i)
		{
			if (at >= map.size())
				return false;
			const size_t len = (unsigned char)map[at++];
			if (at + len + 4 > map.size())
				return false;
			const std::string name = map.substr(at, len);
			const unsigned id = get32(map, at + len);
			at += len + 4;
			if (name == "PlayerScriptsList") ids.playerScripts = id;
			else if (name == "ScriptList") ids.scriptList = id;
			else if (name == "ScriptGroup") ids.group = id;
			else if (name == "Script") ids.script = id;
			else if (name == "ScriptAction") ids.action = id;
			else if (name == "MOVE_CAMERA_TO") ids.moveCamera = id;
			else if (name == "CAMERA_MOD_LOOK_TOWARD") ids.lookToward = id;
		}
		body = at;
		return ids.playerScripts && ids.scriptList && ids.script && ids.action && ids.moveCamera;
	}

	/// The chunks in map[from, to) again, without the two camera actions. removed counts them; false = not understood.
	bool copyChunks(const std::string& map, size_t from, size_t to, const ChunkIds& ids, std::string& out, int& removed)
	{
		while (from < to)
		{
			if (from + 10 > to)
				return false;
			const unsigned id = get32(map, from);
			const unsigned version = get16(map, from + 4);
			const size_t size = get32(map, from + 6);
			const size_t data = from + 10;
			if (size > to - data)
				return false;
			const size_t end = data + size;
			size_t own = size;	// bytes of the chunk's own fields before the chunks inside it
			bool inside = false;
			if (id == ids.playerScripts || id == ids.scriptList)
			{
				own = 0;
				inside = true;
			}
			else if (id == ids.group || id == ids.script)
			{
				size_t at = data;
				for (int i = 0; i < (id == ids.group ? 1 : 4); ++i)
				{
					if (at + 2 > end)
						return false;
					at += 2 + get16(map, at);
				}
				at += id == ids.group ? (version >= 2 ? 2 : 1) : (version >= 2 ? 10 : 6);
				if (at > end)
					return false;
				own = at - data;
				inside = true;
			}
			else if (id == ids.action && version >= 2 && size >= 8)
			{
				const unsigned key = get32(map, data + 4) >> 8;
				if (key == ids.moveCamera || (ids.lookToward != 0 && key == ids.lookToward))
				{
					++removed;
					from = end;
					continue;
				}
			}
			std::string body = map.substr(data, own);
			if (inside && !copyChunks(map, data + own, end, ids, body, removed))
				return false;
			const unsigned newSize = (unsigned)body.size();
			out.append(map, from, 6);
			out.append((const char*)&newSize, 4);
			out += body;
			from = end;
		}
		return true;
	}

	bool readGameFile(const char* name, std::string& out)
	{
		File* file = TheFileSystem->openFile(name, File::READ | File::BINARY);
		if (file == nullptr)
			return false;
		const Int size = file->size();
		char* data = file->readEntireAndClose();
		if (data == nullptr)
			return false;
		out.assign(data, size > 0 ? size : 0);
		delete[] data;
		return !out.empty();
	}

	bool makeFlyMap(const std::string& mapsDir)
	{
		std::string packed, map;
		if (!readGameFile("Maps\\ShellMapMD\\ShellMapMD.map", packed))
			return false;
		if (CompressionManager::isDataCompressed(packed.data(), (Int)packed.size()))
		{
			const Int size = CompressionManager::getUncompressedSize(packed.data(), (Int)packed.size());
			if (size <= 0 || (unsigned)size > kMaxFileBytes)
				return false;
			map.resize(size);
			if (CompressionManager::decompressData(&packed[0], (Int)packed.size(), &map[0], size) != size)
				return false;
		}
		else
			map = packed;

		size_t body = 0;
		ChunkIds ids;
		if (!readIds(map, body, ids))
			return false;

		// the scripts are the last part of the SidesList chunk: find it, then the PlayerScriptsList that ends where it ends
		std::string out = map.substr(0, body);
		int removed = 0;
		for (size_t at = body; at + 10 <= map.size(); )
		{
			const size_t size = get32(map, at + 6);
			const size_t data = at + 10;
			if (size > map.size() - data)
				return false;
			const size_t end = data + size;
			size_t scripts = 0;
			if (removed == 0)
			{
				for (size_t p = data; p + 10 <= end; ++p)
				{
					if (get32(map, p) == ids.playerScripts && get16(map, p + 4) < 16 && p + 10 + (size_t)get32(map, p + 6) == end)
					{
						scripts = p;
						break;
					}
				}
			}
			std::string edited;
			int here = 0;
			if (scripts != 0 && copyChunks(map, scripts, end, ids, edited, here) && here > 0)
			{
				const unsigned newSize = (unsigned)(scripts - data + edited.size());
				out.append(map, at, 6);
				out.append((const char*)&newSize, 4);
				out.append(map, data, scripts - data);
				out += edited;
				removed = here;
			}
			else
				out.append(map, at, end - at);
			at = end;
		}
		if (removed == 0)
			return false;

		const std::string name = REMASTER_FLY_MAP_NAME;
		const std::string folder = mapsDir + name;
		CreateDirectoryA(folder.c_str(), nullptr);
		if (!writeFile(folder + "\\" + name + ".map", out.data(), out.size()))
			return false;
		std::string picture;
		if (readGameFile("Maps\\ShellMapMD\\ShellMapMD.tga", picture))
			writeFile(folder + "\\" + name + ".tga", picture.data(), picture.size());
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapPack: made the map \"%s\" (%d camera moves taken out)", name.c_str(), removed);
		return true;
	}
}

static void installMaps()
{
	const DWORD started = GetTickCount();
	char exe[MAX_PATH] = {};
	GetModuleFileNameA(nullptr, exe, MAX_PATH - 1);
	std::string packPath = exe;
	packPath = packPath.substr(0, packPath.find_last_of("\\/") + 1) + "RemasterMaps\\Maps.hdbig";

	const std::string mapsDir = std::string(TheGlobalData->getPath_UserData().str()) + "Maps\\";
	const std::string listPath = mapsDir + kListName;

	std::string packLine;
#if defined(_WIN32)
	WIN32_FILE_ATTRIBUTE_DATA info;
	const bool havePack = GetFileAttributesExA(packPath.c_str(), GetFileExInfoStandard, &info) != 0;
	if (havePack)
	{
		char text[96];
		snprintf(text, sizeof(text), "pack %u %08x%08x", (unsigned)info.nFileSizeLow, (unsigned)info.ftLastWriteTime.dwHighDateTime,
			(unsigned)info.ftLastWriteTime.dwLowDateTime);
		packLine = text;
	}
#else
	struct stat info;
	const bool havePack = stat(NormalizeWin32PathForHost(packPath.c_str()).c_str(), &info) == 0;
	if (havePack)
	{
		char text[96];
		snprintf(text, sizeof(text), "pack %llu %llx", (unsigned long long)info.st_size, (unsigned long long)info.st_mtime);
		packLine = text;
	}
#endif

	std::set<std::string> given;
	std::string lastPack;
	if (FILE* f = fopen(listPath.c_str(), "r"))
	{
		char line[512];
		while (fgets(line, sizeof(line), f))
		{
			std::string s = line;
			while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
				s.pop_back();
			if (s.compare(0, 5, "pack ") == 0)
				lastPack = s;
			else if (!s.empty() && s[0] != ';')
				given.insert(lower(s));
		}
		fclose(f);
	}
	const bool needPack = havePack && packLine != lastPack;
	const bool needFly = given.count(lower(kFlyKey)) == 0;
	if (!needPack && !needFly)
		return;

	CreateDirectoryA(mapsDir.c_str(), nullptr);
	bool changed = false;
	if (needFly && makeFlyMap(mapsDir))
	{
		given.insert(lower(kFlyKey));
		changed = true;
	}

	int copied = 0, already = 0, failed = 0;
	bool packOk = false;
	if (needPack)
	{
		if (FILE* f = fopen(packPath.c_str(), "rb"))
		{
			std::vector<Entry> entries;
			if (readIndex(f, entries))
			{
				packOk = true;
				const std::string work = mapsDir + "ZHR_unpacking";
				clearFolder(work);	// what a start that was stopped half way left
				for (size_t i = 0; i < entries.size(); )
				{
					std::string folder, file;
					if (!splitName(entries[i].name, folder, file))
					{
						++i;
						continue;
					}
					// the files of one map stand together in the pack
					const std::string prefix = folder + "\\";
					size_t end = i;
					while (end < entries.size() && entries[end].name.compare(0, prefix.size(), prefix) == 0)
						++end;
					const std::string target = mapsDir + folder;
					if (given.count(lower(folder)) != 0 || exists(target))
					{
						given.insert(lower(folder));
						++already;
						i = end;
						continue;
					}
					// into a side folder first, so a stopped start never leaves half a map
					CreateDirectoryA(work.c_str(), nullptr);
					bool ok = true;
					std::vector<std::string> written;
					for (; i < end; ++i)
					{
						if (!ok || !splitName(entries[i].name, folder, file))
							continue;
						std::vector<char> data(entries[i].size + 1);
						const std::string path = work + "\\" + file;
						ok = fseek(f, (long)entries[i].offset, SEEK_SET) == 0 && fread(data.data(), 1, entries[i].size, f) == entries[i].size
							&& writeFile(path, data.data(), entries[i].size);
						written.push_back(path);
					}
					ok = ok && MoveFileA(work.c_str(), target.c_str()) != 0;
					if (ok)
					{
						given.insert(lower(folder));
						++copied;
					}
					else
					{
						++failed;
						for (const std::string& path : written)
							DeleteFileA(path.c_str());
						RemoveDirectoryA(work.c_str());
					}
				}
			}
			fclose(f);
		}
		changed = changed || packOk;
		if (packOk && failed == 0)
			lastPack = packLine;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMapPack: %d maps copied into UserData\\Maps, %d there already, %d failed%s (%u ms)",
			copied, already, failed, packOk ? "" : ", the pack could not be read", (unsigned)(GetTickCount() - started));
	}

	if (changed)
	{
		std::string text = "; Zero Hour Remastered: the maps the game has already copied into this folder. A map you delete stays deleted.\n"
			"; Delete this file to get them all back.\n";
		if (!lastPack.empty())
			text += lastPack + "\n";
		for (const std::string& name : given)
			text += name + "\n";
		writeFile(listPath, text.data(), text.size());
	}
}

void RemasterMapPack_Install()
{
	if (TheGlobalData == nullptr || TheFileSystem == nullptr)
		return;
	// two copies of the game started together: the second waits until the first has the maps in place
	HANDLE turn = CreateMutexA(nullptr, FALSE, "ZHR_MapPack");
	const DWORD waited = turn != nullptr ? WaitForSingleObject(turn, 30000) : WAIT_FAILED;
	if (turn == nullptr || waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED)
		installMaps();
	if (turn != nullptr)
	{
		if (waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED)
			ReleaseMutex(turn);
		CloseHandle(turn);
	}
}
