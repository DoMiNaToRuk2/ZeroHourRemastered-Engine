/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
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

// 0 Hour Remastered (gas clouds): adapter to the shared volumetric cloud renderer. Until the renderer's API is merged in,
// the renderer is "not available", so the classic puddles are drawn exactly as before.

#include "W3DDevice/GameClient/W3DRemasterGasSink.h"

bool W3DRemasterGasSink_Available()
{
	return false;
}

int W3DRemasterGasSink_Create(const W3DRemasterGasCloud&)
{
	return 0;
}

void W3DRemasterGasSink_Update(int, const W3DRemasterGasCloud&)
{
}

void W3DRemasterGasSink_Destroy(int)
{
}
