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

// D3D8on11: an in-process implementation of the Direct3D 8 COM interfaces (see docs\DX11_DESIGN.md).
// Nothing in this library is used unless the game selects it (RemasterRenderer / -renderer).
//
//   d3d8proxy   : pass-through proxy around System32's d3d8.dll that records call statistics (milestone M1)
//
// The library never touches the x87 control word or MXCSR itself.

#pragma once

#include <d3d8.h>

struct D3D8on11Config
{
	const char* traceFile;	///< CSV with call statistics, rewritten every 600 presents and on release (nullptr = off)
	const char* oracleFile;	///< caps oracle written by -remasterDumpCaps; d3d11native reports these caps (nullptr = built-in)
	bool debugLayer;	///< d3d11native: create the device with D3D11_CREATE_DEVICE_DEBUG and log its messages
	const char* logFile;	///< d3d11native: log of unimplemented calls and debug-layer messages (nullptr = off)
};

/// Must be called before one of the create functions. The strings are copied.
void D3D8on11_Configure(const D3D8on11Config& config);

/// Milestone M1: pass-through proxy around System32's d3d8.dll. Signature of Direct3DCreate8.
IDirect3D8* WINAPI D3D8on11_CreateProxy(UINT sdkVersion);

/// Writes the trace file now (if tracing). Safe to call at any time.
void D3D8on11_FlushTrace();
