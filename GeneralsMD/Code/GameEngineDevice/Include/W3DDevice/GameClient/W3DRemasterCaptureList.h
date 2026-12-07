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

// 0 Hour Remastered testing aid: -remasterCaptureList <file>, many paused captures from one launch (the multi-view capture
// runner, tools\capture-multi.ps1). Client only; without the switch nothing in here runs.
//
// The file (plain text, one entry per line, '#' starts a comment):
//   dir <folder>                    where the pictures go (default: -remasterCaptureDir, else the list file's folder)
//   settle <draws>                  draws after the camera move before a view is saved (default 90, as -remasterPauseAtFrame)
//   release <draws>                 draws at the original camera before the game resumes for a later frame (default 1)
//   restore camera|terrain|anims on|off   diagnosis switches for the state put back between views (default on)
//   view <name> <frame> [camera <spec>] [debug <view>]
//        <name>   the picture, <folder>\<name>.png; may hold sub-folders (cap_closeupB\p001800); camera.txt next to it
//        <frame>  the logic frame to pause at (views of one frame share one pause; frames in any order, sorted here)
//        <spec>   as -remasterPauseCamera: x,y,height or startN,height[,dx,dy]; without it the map centre, as there
//        <view>   a debug view of the native renderer for this picture only (depth, hdr, bloom, bloomsource, shadow, off)
//
// What happens: the replay or map plays as usual. When the logic reaches the first listed frame the game pauses at exactly
// the point -remasterPauseAtFrame pauses, and the first view of that frame is made exactly as -remasterPauseAtFrame /
// -remasterPauseCamera make theirs (the camera moved, <settle> draws, the back buffer saved). Every further view of the same
// frame starts from the state the game had when it paused: the camera, the terrain window and the camera adjust speed are
// put back first, then the view's camera is applied and <settle> draws follow. While the game is paused the logic does not
// step, the drawables, particles, tree sway and W3D animation time do not advance (the game counts as halted), so the views
// see the same world. Before a later frame the animations' time state, the camera and the terrain window are put back as
// they were at the pause, <release> draws are made at the original camera and the game resumes. After the last view the
// game stays paused and writes <folder>\capturelist.done; the runner ends it. <folder>\capturelist.log lists each picture.
//
// Validated (2026-12-06, docs\DX11_DESIGN.md section 0.75): the FIRST view of every pause, also after earlier pauses of the
// same launch, is identical (0 px) to a -remasterPauseAtFrame launch. A FURTHER view of the same pause is not: the update
// after the pause is the only non-halted draw (tree sway, water and the W3D clock step there, at the first view's camera),
// and the shadow map keeps state from the earlier view, so tools\capture-multi.ps1 gives every view of a frame its own
// launch and chains only one view per frame.

#pragma once

/// Called by W3DDisplay::draw right after W3DRemaster_CaptureFrameIfRequested (inside the render block, before the frame is
/// presented): counts the paused draws and saves the current view when they are complete.
void W3DRemaster_CaptureListRendered();

/// Called once per GameEngine::update at the -remasterPauseAtFrame point (through TheRemasterCaptureListHook, set by this
/// file): pauses at a listed frame, moves between the views, resumes.
void W3DRemaster_CaptureListUpdate();
