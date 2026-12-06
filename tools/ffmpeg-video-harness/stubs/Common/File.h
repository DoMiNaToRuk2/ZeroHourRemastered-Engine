// Test-harness stand-in for Common/File.h: a whole-file reader with the engine's interface shape.
#pragma once
#include "Lib/BaseType.h"
#include <vector>

class File
{
public:
	enum { NONE = 0, READ = 0x1, BINARY = 0x40 };
	explicit File(std::vector<UnsignedByte> &&data) : m_data(std::move(data)) {}
	virtual ~File() {}
	virtual Int read(void *buffer, Int bytes)
	{
		Int left = (Int)m_data.size() - m_pos;
		if (bytes > left) bytes = left;
		if (bytes <= 0) return 0;
		memcpy(buffer, m_data.data() + m_pos, (size_t)bytes);
		m_pos += bytes;
		return bytes;
	}
	virtual Int size() { return (Int)m_data.size(); }
	virtual void close() { delete this; }
private:
	std::vector<UnsignedByte> m_data;
	Int m_pos = 0;
};
