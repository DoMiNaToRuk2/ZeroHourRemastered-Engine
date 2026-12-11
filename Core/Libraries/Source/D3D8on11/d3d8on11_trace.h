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

// D3D8on11 call statistics (-d3d8trace). Single-threaded like the game's D3D8 device.

#pragma once

#include <d3d8.h>
#include <string>

namespace d3d8on11
{

// One entry per traced COM method. Keep in sync with s_methodNames in d3d8on11_trace.cpp.
enum Method
{
#define D3D8ON11_METHOD(name) M_##name,
#include "d3d8on11_methods.inl"
#undef D3D8ON11_METHOD
	M_COUNT
};

struct Config
{
	std::string traceFile;
	std::string oracleFile;
	std::string logFile;
	std::string profileFile;
	bool debugLayer = false;
	int frameLatency = 0;	///< 0 = default
	bool noTearing = false;
	std::string forceFail;	///< -d3d11ForceFail <stage> (testing aid for the automatic DX8 fallback)
	int forceDeviceLost = 0;	///< -d3d11ForceDeviceLost <present>: that present acts as if the device were removed (testing aid)
	bool warp = false;	///< -d3d11Warp: render on the WARP software rasteriser (testing aid for a non-NVIDIA device)
	int adapterIndex = -1;	///< -d3d11Adapter <n>: render on DXGI adapter n (IDXGIFactory1::EnumAdapters1 order); -1 = the high-performance GPU
	bool vsync = false;	///< RemasterVSync / -remasterVSync: present on the vertical blank (G26, G27)
	int swapBuffers = 0;	///< -d3d11SwapBuffers <n>: swap-chain buffers (0 = default)
	int swapModel = 0;	///< -d3d11SwapModel flip|copy|sequential: the windowed swap effect (0 = default)
	bool latencyWaitAtBeginScene = false;	///< -d3d11LatencyWaitAtBeginScene: the frame latency wait moves to the next BeginScene
	double profileSlowMs = 0.0;	///< -d3d11ProfileSlowMs <ms>: -d3d11Profile's slow-frame threshold (0 = 8 ms)
	int msaaQuality = -1;	///< -d3d11MsaaQuality <n>: MSAA quality level of the scene targets (-1 = D3D11_STANDARD_MULTISAMPLE_PATTERN; testing aid, G20)
	bool borderless = false;	///< D3D8on11_SetBorderless: fullscreen is a borderless window in the desktop's mode (comfort options)
	std::string pixelHistory;	///< -d3d11PixelHistory x,y: the pixel's history through a settled frame into the log (testing aid, G53)
};

Config& GetConfig();

/// -d3d11ForceFail: true when the testing aid names this stage (create, featurelevel, device, swapchain, createdevice).
bool ForceFail(const char* stage);

/// Records why the native renderer cannot be created (D3D8on11_LastError), and logs it like Log.
void Fail(const char* format, ...);

bool TraceEnabled();

// FPU / SSE control state, to check that no D3D call leaks a change into the game.
struct FpState
{
	unsigned int x87;
	unsigned int mxcsr;
};
FpState CaptureFpState();

void TraceCall(Method m);
void TraceFpChange(Method m, const FpState& before, const FpState& after);
void TraceRenderState(DWORD state, DWORD value);
void TraceTextureStageState(DWORD stage, DWORD type, DWORD value);
void TraceVertexShader(DWORD handle);
void TracePixelShader(DWORD handle);
void TraceShaderCreated(bool pixel, const DWORD* function, const DWORD* declaration, DWORD handle);
void TraceResource(const char* kind, D3DFORMAT format, DWORD usage, D3DPOOL pool, UINT width, UINT height, UINT levels);
void TraceDraw(Method m, D3DPRIMITIVETYPE type, UINT primitiveCount);
void TraceNote(const char* section, const char* key, const char* value);
void TracePresent();
void TraceFlush();

/// Writes a line to the D3D8on11 log (Config::logFile) and to OutputDebugString.
void Log(const char* format, ...);

/// Like Log, but only the first time a given key is seen; also noted in the trace ("unsupported" section).
/// Used for every state, format or flag the native renderer does not handle, so nothing is silently wrong.
void LogOnce(const char* key, const char* format, ...);

/// FNV-1a 64 of a D3D8 shader token stream (ends with the 0x0000FFFF end token).
unsigned long long HashShaderTokens(const DWORD* tokens, unsigned int* outTokenCount);

const char* MethodName(Method m);

} // namespace d3d8on11
