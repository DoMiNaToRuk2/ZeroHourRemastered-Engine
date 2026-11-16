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

// 0 Hour Remastered: testing aids for renderer work (docs\DX11_DESIGN.md, milestone M0). Client only;
// each one does nothing unless its command line switch is given.

#pragma once

/// -remasterDumpCaps <file>: writes the D3D8 caps oracle (caps, adapter, formats, MSAA, texture memory)
/// of the device that was just created.
void W3DRemaster_DumpCapsIfRequested();

/// -remasterCaptureFrames <f1,f2,...> [-remasterCaptureDir <dir>]: saves the finished back buffer as
/// <dir>\f<frame>.png the first time the logic frame reaches each listed frame. Call right before
/// the frame is presented.
void W3DRemaster_CaptureFrameIfRequested();
