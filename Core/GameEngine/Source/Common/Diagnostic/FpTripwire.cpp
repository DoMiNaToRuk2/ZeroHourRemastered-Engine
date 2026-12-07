/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 TheSuperHackers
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

#include "PreRTS.h"

#include "Common/Diagnostic/FpTripwire.h"

#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>

namespace
{
enum { FLAG_INVALID, FLAG_DENORMAL, FLAG_ZERODIVIDE, FLAG_OVERFLOW, FLAG_UNDERFLOW, FLAG_COUNT };
const char *const kFlagNames[FLAG_COUNT] = { "invalid", "denormal", "zerodivide", "overflow", "underflow" };
const unsigned int kFlagBits[FLAG_COUNT] = { _SW_INVALID, _SW_DENORMAL, _SW_ZERODIVIDE, _SW_OVERFLOW, _SW_UNDERFLOW };
const int kMaxListedFrames = 200;

bool s_on = false;
bool s_written = false;
std::string s_path;
UnsignedInt s_frames = 0;
UnsignedInt s_x87Frames[FLAG_COUNT] = {};
UnsignedInt s_sseFrames[FLAG_COUNT] = {};
UnsignedInt s_firstX87Frame = 0xFFFFFFFFu;
int s_listed = 0;
char s_list[kMaxListedFrames][96];

void atExitWrite()
{
	FpTripwire::writeReport();
}

void describe(char *buf, size_t size, unsigned int status)
{
	buf[0] = 0;
	for (int f = 0; f < FLAG_COUNT; ++f)
	{
		if (status & kFlagBits[f])
		{
			strncat(buf, kFlagNames[f], size - strlen(buf) - 1);
			strncat(buf, ",", size - strlen(buf) - 1);
		}
	}
	if (buf[0] == 0)
		strncpy(buf, "-", size);
}
} // namespace

void FpTripwire::setOutput(const char *path)
{
	s_path = path;
	if (!s_on)
		atexit(atExitWrite);
	s_on = true;
}

Bool FpTripwire::isOn()
{
	return s_on ? TRUE : FALSE;
}

void FpTripwire::beforeLogicUpdate()
{
	if (!s_on)
		return;
	_clearfp();
}

void FpTripwire::afterLogicUpdate(UnsignedInt logicFrame)
{
	if (!s_on)
		return;
	unsigned int x87 = 0;
	unsigned int sse = 0;
#if defined(_M_IX86)
	_statusfp2(&x87, &sse);
#else
	sse = _statusfp();
#endif
	++s_frames;
	unsigned int x87Hit = 0;
	unsigned int sseHit = 0;
	for (int f = 0; f < FLAG_COUNT; ++f)
	{
		if (x87 & kFlagBits[f]) { ++s_x87Frames[f]; x87Hit |= kFlagBits[f]; }
		if (sse & kFlagBits[f]) { ++s_sseFrames[f]; sseHit |= kFlagBits[f]; }
	}
	if (x87Hit && s_firstX87Frame == 0xFFFFFFFFu)
		s_firstX87Frame = logicFrame;
	if ((x87Hit || sseHit) && s_listed < kMaxListedFrames)
	{
		char a[48], b[48];
		describe(a, sizeof(a), x87Hit);
		describe(b, sizeof(b), sseHit);
		snprintf(s_list[s_listed++], sizeof(s_list[0]), "frame %u x87=%s sse=%s", logicFrame, a, b);
	}
}

void FpTripwire::writeReport()
{
	if (!s_on || s_written)
		return;
	s_written = true;
	FILE *fp = fopen(s_path.c_str(), "w");
	if (fp == nullptr)
		return;
#if defined(_M_IX86)
	fprintf(fp, "# FP tripwire, x86 build (x87 and SSE status after each logic frame)\n");
#else
	fprintf(fp, "# FP tripwire, x64 build (SSE status after each logic frame; no x87 in use)\n");
#endif
	fprintf(fp, "logicFrames=%u\n", s_frames);
	UnsignedInt x87Total = 0;
	for (int f = 0; f < FLAG_COUNT; ++f)
	{
		fprintf(fp, "x87_%s_frames=%u\n", kFlagNames[f], s_x87Frames[f]);
		x87Total += s_x87Frames[f];
	}
	for (int f = 0; f < FLAG_COUNT; ++f)
		fprintf(fp, "sse_%s_frames=%u\n", kFlagNames[f], s_sseFrames[f]);
	if (s_firstX87Frame != 0xFFFFFFFFu)
		fprintf(fp, "firstX87Frame=%u\n", s_firstX87Frame);
	fprintf(fp, "x87_result=%s\n", x87Total == 0 ? "CLEAN" : "FLAGS");
	for (int i = 0; i < s_listed; ++i)
		fprintf(fp, "%s\n", s_list[i]);
	fclose(fp);
}
