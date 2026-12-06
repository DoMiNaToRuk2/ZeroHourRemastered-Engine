// Test-harness stand-in for the engine's Lib/BaseType.h (types, AsciiString, debug macros only).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <string>
#include <algorithm>

typedef float Real;
typedef int32_t Int;
typedef uint32_t UnsignedInt;
typedef unsigned char UnsignedByte;
typedef char Char;
typedef bool Bool;
typedef int64_t Int64;
typedef uint64_t UnsignedInt64;

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

extern int g_harnessVerbose;
inline void harnessLog(const char *fmt, ...)
{
	if (!g_harnessVerbose) return;
	va_list ap; va_start(ap, fmt); fprintf(stderr, "  [log] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n"); va_end(ap);
}
#define DEBUG_LOG(x) harnessLog x
#define DEBUG_ASSERTLOG(c, x) ((void)0)
#define DEBUG_ASSERTCRASH(c, x) ((void)0)

class AsciiString
{
public:
	AsciiString() {}
	AsciiString(const char *s) : m_s(s ? s : "") {}
	const char *str() const { return m_s.c_str(); }
	bool isNotEmpty() const { return !m_s.empty(); }
	bool isEmpty() const { return m_s.empty(); }
	void trim()
	{
		size_t a = m_s.find_first_not_of(" \t\r\n");
		size_t b = m_s.find_last_not_of(" \t\r\n");
		m_s = (a == std::string::npos) ? std::string() : m_s.substr(a, b - a + 1);
	}
	int compareNoCase(const char *o) const { return _stricmp(m_s.c_str(), o); }
	bool operator<(const AsciiString &o) const { return m_s < o.m_s; }
	bool operator==(const AsciiString &o) const { return m_s == o.m_s; }
	static const AsciiString TheEmptyString;
private:
	std::string m_s;
};
