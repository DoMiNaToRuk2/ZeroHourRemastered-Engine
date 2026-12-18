#pragma once

#include <cstdint>
#include <vector>

// The byte layout of what a client signs: a header, then the frame or command. The service rebuilds and checks the same bytes.
namespace GenOnlineSignedBytes
{

inline void AppendLittleEndian(std::vector<uint8_t>& out, uint64_t value, int count)
{
	for (int i = 0; i < count; ++i)
	{
		out.push_back(static_cast<uint8_t>(value >> (8 * i)));
	}
}

inline void AppendHeader(std::vector<uint8_t>& out, char kind, uint64_t matchID, int64_t userID, int slot)
{
	out.push_back('G');
	out.push_back('O');
	out.push_back('S');
	out.push_back(static_cast<uint8_t>(kind));
	out.push_back(1); // version
	AppendLittleEndian(out, matchID, 8);
	AppendLittleEndian(out, static_cast<uint64_t>(userID), 8);
	out.push_back(static_cast<uint8_t>(slot));
}

}
