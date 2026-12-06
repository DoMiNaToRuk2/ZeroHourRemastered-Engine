// Test-harness stand-in for Common/FileSystem.h: opens files below the harness root (and its ZH_Generals folder).
#pragma once
#include "Common/File.h"

class FileSystem
{
public:
	std::string m_root;
	int m_opens = 0;
	File *openFile(const char *name, Int access = File::NONE)
	{
		(void)access;
		std::string rel(name);
		std::replace(rel.begin(), rel.end(), '\\', '/');
		const std::string candidates[] = { m_root + "/" + rel, m_root + "/ZH_Generals/" + rel };
		for (const std::string &path : candidates) {
			FILE *f = fopen(path.c_str(), "rb");
			if (!f) continue;
			fseek(f, 0, SEEK_END);
			long n = ftell(f);
			fseek(f, 0, SEEK_SET);
			std::vector<UnsignedByte> data((size_t)n);
			size_t got = fread(data.data(), 1, (size_t)n, f);
			fclose(f);
			if (got != (size_t)n) return nullptr;
			++m_opens;
			return new File(std::move(data));
		}
		return nullptr;
	}
};
extern FileSystem *TheFileSystem;
