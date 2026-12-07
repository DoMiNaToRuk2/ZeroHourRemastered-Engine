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

// 0 Hour Remastered (Phase 5, x64 chunk 2): floating-point exception tripwire around the logic update.
//
// Diagnostic only, off by default (command line -fpTripwire <file>). Before each logic frame it clears the
// FPU status flags, after it reads them with _statusfp2 and records any x87 or SSE overflow, underflow,
// invalid, zero-divide or denormal flag. On x86, logic functions that return float keep intermediates in
// x87 registers; they give the same bits as the x64 (SSE) build only while no intermediate leaves float
// range, which is what the x87 overflow/underflow/denormal flags would show. The exceptions stay masked:
// nothing about the game's maths changes, only the sticky status flags are cleared and read.

#pragma once

class FpTripwire
{
public:
	static void setOutput(const char *path);	///< turn it on; the report is written at shutdown
	static Bool isOn();
	static void beforeLogicUpdate();
	static void afterLogicUpdate(UnsignedInt logicFrame);
	static void writeReport();					///< also called from the atexit handler
};
