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
// The game selects it with RemasterRenderer / -renderer; since M10d the native renderer is the default when neither
// is given (RemasterRenderer = DX8 / -renderer dx8 runs System32's d3d8.dll, and a failed native device falls back to it).
//
//   d3d8proxy   : pass-through proxy around System32's d3d8.dll that records call statistics (milestone M1)
//   d3d11native : IDirect3D8 / IDirect3DDevice8 implemented on Direct3D 11 (milestones M2-M10; "dx11" in the settings)
//
// The library never touches the x87 control word or MXCSR itself. d3d11.dll and dxgi.dll are loaded
// dynamically, so a process that does not select d3d11native never loads them.

#pragma once

#include <d3d8.h>

struct D3D8on11Config
{
	const char* traceFile;	///< CSV with call statistics, rewritten every 600 presents and on release (nullptr = off)
	const char* oracleFile;	///< caps oracle written by -remasterDumpCaps; d3d11native reports these caps (nullptr = built-in)
	bool debugLayer;	///< d3d11native: create the device with D3D11_CREATE_DEVICE_DEBUG and log its messages
	const char* logFile;	///< d3d11native: log of unimplemented calls and debug-layer messages (nullptr = off)
	const char* profileFile;	///< d3d11native: CPU time per draw/present section, rewritten every 600 presents (nullptr = off)
	int frameLatency;	///< d3d11native: maximum queued frames (IDXGISwapChain2::SetMaximumFrameLatency); 0 = default (3 since M10b)
	bool noTearing;	///< d3d11native: never present with DXGI_PRESENT_ALLOW_TEARING (testing aid; G25 behaviour)
	const char* forceFail;	///< d3d11native: testing aid (-d3d11ForceFail), this stage fails: create, featurelevel, device, swapchain, createdevice
	int forceDeviceLost;	///< d3d11native: testing aid (-d3d11ForceDeviceLost N), present N acts as if the device were removed; 0 = off
	bool warp;	///< d3d11native: render on WARP (-d3d11Warp, testing aid for a non-NVIDIA device)
	int adapterIndex;	///< d3d11native: render on this DXGI adapter (-d3d11Adapter n); -1 = the high-performance GPU (IDXGIFactory6)
	bool vsync;	///< d3d11native: present on the vertical blank (Options.ini RemasterVSync); off = what this PC's D3D8 does (G26)
	int swapBuffers;	///< d3d11native: swap-chain buffer count (-d3d11SwapBuffers n, testing aid); 0 = default
	int swapModel;	///< d3d11native: windowed swap effect (-d3d11SwapModel, testing aid): 0 = default, 1 = flip, 2 = copy DISCARD, 3 = copy SEQUENTIAL
	bool latencyWaitAtBeginScene;	///< d3d11native: wait on the frame latency object at the next BeginScene, not after Present (testing aid)
	double profileSlowMs;	///< d3d11native: -d3d11Profile's slow-frame threshold in ms (-d3d11ProfileSlowMs); 0 = 8 ms
	int msaaQuality;	///< d3d11native: MSAA quality level of the scene targets (-d3d11MsaaQuality n, testing aid, G20); -1 = the standard sample pattern
	const char* pixelHistory;	///< d3d11native: "x,y" (-d3d11PixelHistory, testing aid, G53): that pixel's history through a settled frame into the log; nullptr = off
};

/// Must be called before one of the create functions. The strings are copied.
void D3D8on11_Configure(const D3D8on11Config& config);

/// 0 Hour Remastered (comfort options): borderless fullscreen for the native renderer. While on, a fullscreen device
/// (Windowed = FALSE) keeps the desktop's display mode, its window covers the whole monitor without being topmost (the swap
/// chain stretches the back buffer to it) and it is not minimised when it loses the focus. Takes effect at the next
/// CreateDevice or Reset. Off by default: fullscreen behaves as before.
void D3D8on11_SetBorderless(bool borderless);
bool D3D8on11_GetBorderless();

/// Milestone M1: pass-through proxy around System32's d3d8.dll. Signature of Direct3DCreate8.
IDirect3D8* WINAPI D3D8on11_CreateProxy(UINT sdkVersion);

/// Milestone M2: Direct3D 11 implementation (skeleton: clears and presents, draws are skipped).
/// Signature of Direct3DCreate8. Loads d3d11.dll and dxgi.dll from System32 only when called.
IDirect3D8* WINAPI D3D8on11_CreateNative(UINT sdkVersion);

/// Why the native renderer could not be created (D3D8on11_CreateNative returned null, or CreateDevice failed); empty
/// when nothing failed. DX8Wrapper puts it into the automatic DX8 fallback's log line.
const char* D3D8on11_LastError();

/// Writes the trace file now (if tracing). Safe to call at any time.
void D3D8on11_FlushTrace();

/// Milestone M3 testing aid (-d3d8on11SelfTest): creates, fills and reads back textures of every format, cube
/// textures and buffers on the given device (System32 D3D8 or d3d11native) and point-samples each colour format.
/// With referenceFile (a report written on the D3D8 renderer) the samples are compared texel by texel.
/// Writes a key = value report and returns 0 when every check passed, 1 otherwise. Leaves the device in an
/// arbitrary state, so the caller must not keep rendering with it.
int D3D8on11_SelfTest(IDirect3DDevice8* device, const char* reportFile, const char* referenceFile);

/// Milestone M8 testing aid: before D3D8on11_SelfTest the game hands over each of its D3D8 shader files as it loads them
/// (W3DShaderManager::LoadAndCreateD3DShader), so the shader cases of the self-test run the real token streams.
/// name is the file name without the folder ("terrain.pso"). The data is copied.
void D3D8on11_SelfTestShaderFile(const char* name, const void* data, unsigned bytes);
