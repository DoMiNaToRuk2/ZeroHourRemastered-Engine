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

#pragma once

class SimulationMathCrc
{
public:
	static UnsignedInt calculate();

	// 0 Hour Remastered (Phase 5, x64 chunk 2): writes one hash per maths function that frozen logic calls
	// (SimulationMathCases.h, sampled inputs), plus matrix, vector and D3DX results, so the x86 and x64
	// builds can be compared line by line. Command line: -simMathCrcReport <file> (then the game quits).
	// Returns false when the file cannot be written.
	static Bool writeReport(const char *path);
	static void requestReport(const char *path);	///< from the command line
	static Bool runRequestedReport();				///< from the engine loop once the engine is up; TRUE if it ran
};
