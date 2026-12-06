#pragma once
#include "Lib/BaseType.h"
#include <map>
extern std::map<AsciiString, AsciiString> g_harnessOptions;
class OptionPreferences : public std::map<AsciiString, AsciiString>
{
public:
	OptionPreferences() : std::map<AsciiString, AsciiString>(g_harnessOptions) {}
};
