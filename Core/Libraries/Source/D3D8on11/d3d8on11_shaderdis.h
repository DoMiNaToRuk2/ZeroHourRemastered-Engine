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

// D3D8on11: disassembly of D3D8 shader tokens and vertex shader declarations, for the log (docs\DX11_DESIGN.md 5.4).

#pragma once

#include <d3d8.h>
#include <string.h>
#include <string>

namespace d3d8on11
{

/// One line: "ps.1.1 | tex t0 | mul r0, t0, v0 ...". maxTokens bounds the read (the token count including the end token).
std::string DisassembleShader(const DWORD* tokens, unsigned maxTokens);

/// "stream 0, v0 type 2, ..." for a D3DVSD_* declaration (ends with D3DVSD_END).
std::string DescribeDeclaration(const DWORD* declaration, unsigned maxTokens);

} // namespace d3d8on11
