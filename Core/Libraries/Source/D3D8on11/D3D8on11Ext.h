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

// D3D8on11 W1 (docs\DX11_DESIGN.md section 5.6, PLAN.md "Next phase"): the private extension interface of the native
// renderer. The renderer features (F1-F9) reach the Direct3D 11 device through it and learn from the pass markers which
// part of the frame the game is drawing.
//
// IDirect3DDevice8::QueryInterface(IID_IRemasterD3D11Ext) on the native device (RemasterRenderer = DX11, the default)
// returns an IRemasterD3D11Ext*. It is not reference counted and stays valid while the IDirect3DDevice8 lives (Reset and
// a device loss keep it; the D3D11 device and context it hands out can change at a Reset, so ask for them each frame).
// Every other device (System32 D3D8, dgVoodoo, the d3d8proxy testing renderer, the automatic DX8 fallback) returns
// E_NOINTERFACE, so every feature turns itself off there and the DX8 path stays as it is.
//
// The markers change nothing by themselves: they record which pass the following D3D8 calls belong to. With -d3d8trace the
// log has the pass sequence of every frame (see NativeDevice8::NotePassFrame).

#pragma once

#include <d3d8.h>

struct ID3D11Device;
struct ID3D11DeviceContext;

// {A3C1E5F2-7B4D-4C8E-9F10-2D6B8E4A1C37}
static const GUID IID_IRemasterD3D11Ext = { 0xa3c1e5f2, 0x7b4d, 0x4c8e, { 0x9f, 0x10, 0x2d, 0x6b, 0x8e, 0x4a, 0x1c, 0x37 } };

/// The interface version. A caller that needs more than it was built against checks Version().
#define REMASTER_D3D11_EXT_VERSION 1

/// The passes of a frame. WORLD is the 3D world of the tactical view (W3DDisplay::draw's drawViews(); also the menus' shell
/// map); the UI, mouse, videos and letterbox follow it outside any pass. The others nest inside WORLD in this order (from
/// RTS3DScene): TERRAIN (the height map, drawn first), OPAQUE (non-stencil shadow decals, opaque meshes, occluded objects,
/// trees, stencil shadows), WATER (the static sort lists), TRANSLUCENT (translucent meshes without per-polygon sorting),
/// PARTICLES (particles, heat-haze smudges and the sorted translucent polygons).
enum RemasterPass
{
	REMASTER_PASS_WORLD = 0,
	REMASTER_PASS_TERRAIN,
	REMASTER_PASS_OPAQUE,
	REMASTER_PASS_WATER,
	REMASTER_PASS_TRANSLUCENT,
	REMASTER_PASS_PARTICLES,
	REMASTER_PASS_COUNT
};

/// What the renderer knows about the pass the game is in (GetPassState).
struct RemasterPassState
{
	UINT size;	///< sizeof(RemasterPassState), set by the caller
	UINT openPasses;	///< bit (1 << RemasterPass) for every pass begun and not yet ended
	int innermost;	///< the pass begun last that is still open, -1 = none
	BOOL worldOnBackBuffer;	///< the WORLD pass began with the back buffer as the render target (a screen filter's
	                       	///< render-to-texture starts later, inside it: see targetIsBackBuffer)
	BOOL targetIsBackBuffer;	///< the current colour target is the back buffer
	UINT worldTargetChanges;	///< SetRenderTarget calls that changed the colour target inside WORLD in this frame
	UINT worldBackBufferReads;	///< back-buffer reads inside WORLD in this frame (heat haze's CopyRects, GetBackBuffer + LockRect)
	unsigned long long frame;	///< presents so far (the frame the markers belong to)
};

/// Settings of the post-processing chain (F1 onwards). Version 1 holds no setting that changes the picture yet: the
/// renderer stores it and logs a change, nothing else (W1).
struct RemasterPostSettings
{
	UINT size;	///< sizeof(RemasterPostSettings), set by the caller
	UINT postAA;	///< F1 (not yet implemented): 0 = off
	UINT reserved[6];	///< zero
};

class IRemasterD3D11Ext
{
public:
	/// REMASTER_D3D11_EXT_VERSION of the renderer.
	virtual UINT STDMETHODCALLTYPE Version() = 0;
	/// The Direct3D 11 device and immediate context (not AddRef'd; valid until the next Reset or device loss).
	virtual ID3D11Device* STDMETHODCALLTYPE GetDevice() = 0;
	virtual ID3D11DeviceContext* STDMETHODCALLTYPE GetContext() = 0;
	/// Pass markers. Begin and end must pair up and nest (WORLD around the others); a mismatch is counted and logged once.
	/// They change nothing that is drawn.
	virtual void STDMETHODCALLTYPE MarkPass(RemasterPass pass, BOOL begin) = 0;
	/// Fills state (state->size must be set); false if the size is unknown.
	virtual BOOL STDMETHODCALLTYPE GetPassState(RemasterPassState* state) = 0;
	/// Stores the post-processing settings (settings->size must be set); false if the size is unknown.
	virtual BOOL STDMETHODCALLTYPE SetPostSettings(const RemasterPostSettings* settings) = 0;
	/// Direct3D 11 drawing outside the D3D8 calls. Between BeginNativeDraw and EndNativeDraw the caller may change any
	/// state of the context; EndNativeDraw makes the renderer bind its own state again on the next D3D8 draw (render
	/// targets, viewport, shaders, constant buffers, input layout, buffers, blend/depth/raster states, textures, samplers),
	/// so the D3D8 drawing after it is the same as without the native draw. BeginNativeDraw returns false (and the caller
	/// must not draw) while the device is lost or not ready, or inside another BeginNativeDraw.
	virtual BOOL STDMETHODCALLTYPE BeginNativeDraw() = 0;
	virtual void STDMETHODCALLTYPE EndNativeDraw() = 0;
};
