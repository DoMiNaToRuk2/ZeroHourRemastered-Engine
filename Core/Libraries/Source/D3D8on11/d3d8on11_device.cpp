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

// D3D8on11 native renderer: IDirect3DDevice8 on Direct3D 11 (milestones M2 and M3).
//
// Implemented: device and flip-model swap chain on the game window, the scene colour target (B8G8R8A8
// with the game's MSAA) and its D24S8 depth buffer, Clear, Present (resolve + present), Reset (resize),
// TestCooperativeLevel, the full state shadow behind every Get* method, resources with CPU and D3D11 copies
// (d3d8on11_resources.cpp), CopyRects and UpdateTexture, shader handles, and the D3D11 debug layer (-d3d11debug).
// Present follows D3D8's presentation interval with tearing and a bounded frame queue (ChoosePresentMode, gap G25);
// -d3d11Profile times the draw and present paths (d3d8on11_profile.h, gap G17).
// The draw path (M4) is in d3d8on11_draw.cpp; render targets, depth surfaces and GPU copies (M9) in d3d8on11_targets.cpp.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "gamma_vs.h"
#include "gamma_ps.h"

#include <d3d11_1.h>
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace d3d8on11
{

static const D3DMATRIX s_identity = { { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } } };

static inline DWORD FloatBits(float f)
{
	DWORD d;
	memcpy(&d, &f, 4);
	return d;
}

template <typename T>
static void SafeRelease(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

NativeDevice8::NativeDevice8(NativeDirect3D8* parent, UINT adapter, HWND focusWindow, DWORD behaviorFlags)
	: m_parent(parent)
	, m_adapter(adapter)
	, m_focusWindow(focusWindow)
	, m_behaviorFlags(behaviorFlags)
{
	m_parent->AddRef();
	for (int i = 0; i < 256; ++i)
		m_gamma.red[i] = m_gamma.green[i] = m_gamma.blue[i] = (WORD)(i * 257);
	for (DWORD i = 0; i < TRANSFORM_SLOTS; ++i)
		m_transformArray[i] = s_identity;
}

// G56 (W3a): see operator new in d3d8on11_device.h. Every device object has a 16-byte header before it: the allocation's
// base and its kind (0 heap, 1 VirtualAlloc).
int NativeDevice8::s_placementOffset = -1;

static int DevicePlacementOffset()
{
	const char* cl = GetCommandLineA();
	const char* k = cl ? strstr(cl, "-d3d11DeviceOffset ") : nullptr;
	if (!k)
		return -1;
	const int v = atoi(k + 19);
	return v < 0 ? -1 : (v & 4095 & ~15);
}

void* NativeDevice8::operator new(size_t size)
{
	const int offset = DevicePlacementOffset();
	unsigned char* base = nullptr;
	unsigned char* p = nullptr;
	uintptr_t kind = 0;
	if (offset >= 0)
	{
		base = static_cast<unsigned char*>(VirtualAlloc(nullptr, size + 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (base)
		{
			p = base + 4096 + offset;	// VirtualAlloc returns a page-aligned (64 KB) base; the header fits in the page before
			kind = 1;
		}
	}
	if (!p)
	{
		base = static_cast<unsigned char*>(::operator new(size + 16));
		p = base + 16;
		kind = 0;
	}
	void** header = reinterpret_cast<void**>(p - 16);
	header[0] = base;
	header[1] = reinterpret_cast<void*>(kind);
	s_placementOffset = kind ? offset : -1;
	return p;
}

void NativeDevice8::operator delete(void* p)
{
	if (!p)
		return;
	void** header = reinterpret_cast<void**>(static_cast<unsigned char*>(p) - 16);
	if (reinterpret_cast<uintptr_t>(header[1]) == 1)
		VirtualFree(header[0], 0, MEM_RELEASE);
	else
		::operator delete(header[0]);
}

NativeDevice8::~NativeDevice8()
{
	RestoreDisplayMode();	// G40: D3D8 puts the desktop's mode back when its fullscreen device goes
	for (int i = 0; i < 8; ++i)
		SafeRelease(m_textures[i]);
	for (int i = 0; i < 16; ++i)
		SafeRelease(m_streams[i]);
	SafeRelease(m_indices);
	if (m_renderTarget && m_renderTarget != m_backBuffer && m_renderTarget != m_autoDepth)
		m_renderTarget->Release();
	if (m_depthStencil && m_depthStencil != m_backBuffer && m_depthStencil != m_autoDepth)
		m_depthStencil->Release();
	m_renderTarget = m_depthStencil = nullptr;
	m_targetRTV = nullptr;
	m_targetDSV = nullptr;
	if (m_backBuffer)
		m_backBuffer->DestroyStandalone();
	if (m_autoDepth)
		m_autoDepth->DestroyStandalone();
	m_backBuffer = m_autoDepth = nullptr;

	DrainDebugMessages();
	char buf[1024];
	snprintf(buf, sizeof(buf), "%llu presents, %llu draws, %llu draws skipped (not ready %llu, render target %llu, vertex shader %llu, "
		"no stream %llu, no indices %llu, viewport %llu), %llu draws with ported D3D8 shaders (%llu sampling a stage without a texture), %llu pixel-shader draws done with fixed function, "
		"%llu point draws, %llu wrapped draws, %llu biased draws, %llu clip-plane draws, %llu debug errors, %llu debug warnings",
		m_presents, m_draws, m_skippedDraws, m_skips[SKIP_NOT_READY], m_skips[SKIP_RENDER_TARGET], m_skips[SKIP_VERTEX_SHADER],
		m_skips[SKIP_NO_STREAM], m_skips[SKIP_NO_INDICES], m_skips[SKIP_VIEWPORT], m_legacyDraws, m_legacyUnboundDraws, m_pixelShaderFallbackDraws,
		m_pointDraws, m_wrapDraws, m_biasDraws, m_clipPlaneDraws, m_debugErrors, m_debugWarnings);
	Log("D3D8on11: device released: %s", buf);
	TraceNote("device", "summary", buf);
	snprintf(buf, sizeof(buf), "%llu render target changes, %llu draws into render targets, %llu depth substitutions, %llu refused SetRenderTarget, "
		"%llu GPU copies, %llu GPU reads, %llu GPU writes", m_targetChanges, m_targetDraws, m_depthSubstitutions, m_targetFailures,
		m_gpuCopies, m_gpuReads, m_gpuWrites);
	Log("D3D8on11: render targets: %s", buf);
	TraceNote("device", "targets", buf);
	const std::string stats = StatsLine();
	Log("D3D8on11: resources: %s", stats.c_str());
	TraceNote("device", "resources", stats.c_str());
	NoteTextureMemory(true);	// Phase 6 prerequisite 1
	TraceFlush();

	snprintf(buf, sizeof(buf), "SyncInterval %u, flags 0x%X, maximum frame latency %u, %llu occluded presents, %llu frame latency wait timeouts, "
		"%llu device losses, %llu presents and %llu draws dropped while lost, %llu fullscreen focus-loss minimises, %llu display mode changes",
		m_syncInterval, m_presentFlags, m_frameLatency, m_occludedPresents, m_frameWaitTimeouts, m_deviceLosses, m_lostPresents, m_lostDraws,
		m_focusMinimizes, m_modeChanges);
	Log("D3D8on11: presents: %s", buf);
	TraceNote("device", "presents", buf);
	LogPassSummary();	// W1
	LogSceneDepthSummary();	// W2
	LogWorldTargetSummary();	// W3
	LogPostSummary();	// F1
	LogHdrSummary();	// F3 chunk 2
	LogShadowSummary();	// W5/F5 chunk 2
	LogSoftSummary();	// F6
	LogFxSummary();	// fx track
	LogFogSummary();	// fog track
	LogHazeSummary();	// heat haze track
	LogCloudSummary();	// cloudcore track
	LogNightLightSummary();	// dnlights track
	LogSkySummary();	// sky track
	LogDayNightSummary();	// dncore track
	LogAoSummary();	// F4 chunk 2
	LogNormalMapSummary();	// F7 chunk 2
	LogWaterSummary();	// F8
	LogTaaSummary();	// F9
	LogSmallVisSummary();	// small visuals track
	if (m_profile.enabled && m_context)
	{
		EndGpuFrame();
		PollGpuFrames(true);
	}
	WriteProfile();
	CloseProfile();

	ReleaseDrawing();
	ReleaseTargets();
	ReleaseSizeDependent();
	ReleaseGamma();
	if (m_frameLatencyWait)
	{
		CloseHandle(m_frameLatencyWait);
		m_frameLatencyWait = nullptr;
	}
	SafeRelease(m_swapChain);
	if (m_context)
	{
		m_context->ClearState();
		m_context->Flush();
	}
	ReportLiveObjects();
	SafeRelease(m_infoQueue);
	SafeRelease(m_context);
	SafeRelease(m_device);
	m_parent->Release();
}

// Flip-model swap chain on the game window. The game's own back buffer is the internal scene target, so MSAA and the
// back buffer format do not constrain the swap chain. Also used by RecreateDevice after a device loss.
HRESULT NativeDevice8::CreateSwapChain()
{
	IDXGIFactory2* factory2 = nullptr;
	if (FAILED(m_parent->Factory()->QueryInterface(__uuidof(IDXGIFactory2), (void**)&factory2)))
	{
		Fail("IDXGIFactory2 not available (DXGI 1.2 is needed for the flip-model swap chain)");
		return D3DERR_NOTAVAILABLE;
	}
	DXGI_SWAP_CHAIN_DESC1 sd = {};
	sd.Width = m_pp.BackBufferWidth;
	sd.Height = m_pp.BackBufferHeight;
	sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	sd.SampleDesc.Count = 1;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	// M10b (G46): three buffers. A windowed flip-model swap chain is composed by DWM, which holds the buffer it last
	// composed until its next composition; with two, a frame whose copy needed that buffer waited for DWM, and when another
	// program loaded the GPU (DWM's composition waits for the GPU too) such waits stretched frames to 20-70 ms (1% low 52
	// FPS at smooth 144 against DX8's 102). Three keep a free buffer; since section 0.26 a window has eight (SwapBufferCount).
	// G46 testing aids: -d3d11SwapBuffers n sets the count, -d3d11SwapModel copy|sequential makes a window use a
	// copy-model swap chain (the blit D3D8's windowed present does); fullscreen always flips.
	const int model = GetConfig().swapModel;
	m_swapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	if (m_pp.Windowed && model == 2)
		m_swapEffect = DXGI_SWAP_EFFECT_DISCARD;
	else if (m_pp.Windowed && model == 3)
		m_swapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;
	const bool flipModel = (m_swapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD);
	m_swapBufferCount = SwapBufferCount(flipModel, m_pp.Windowed != FALSE || GetConfig().borderless);
	sd.BufferCount = m_swapBufferCount;
	sd.Scaling = DXGI_SCALING_STRETCH;
	sd.SwapEffect = m_swapEffect;
	sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
	// G25: ALLOW_TEARING lets a present skip the refresh (SyncInterval 0), which D3D8's windowed presents always do.
	// The waitable object bounds the queued frames, so input lag stays at or below D3D8's (ChoosePresentMode).
	// The copy model never waits for the refresh with SyncInterval 0 and takes no tearing flag.
	m_swapChainFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
	if (flipModel && m_parent->TearingSupported())
		m_swapChainFlags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
	sd.Flags = m_swapChainFlags;
	HRESULT hr = DXGI_ERROR_UNSUPPORTED;
	if (ForceFail("swapchain"))
		Log("D3D8on11: -d3d11ForceFail swapchain: CreateSwapChainForHwnd is not called and treated as failed");
	else
	{
		hr = factory2->CreateSwapChainForHwnd(m_device, m_deviceWindow, &sd, nullptr, nullptr, &m_swapChain);
		if (FAILED(hr) && !flipModel)
		{
			// The waitable object may need the flip model; the copy model then bounds its queue through IDXGIDevice1.
			Log("D3D8on11: copy-model swap chain with a frame latency waitable object failed (hr 0x%08lX); trying without", (unsigned long)hr);
			m_swapChainFlags = 0;
			sd.Flags = 0;
			hr = factory2->CreateSwapChainForHwnd(m_device, m_deviceWindow, &sd, nullptr, nullptr, &m_swapChain);
		}
	}
	if (SUCCEEDED(hr))
		factory2->MakeWindowAssociation(m_deviceWindow, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
	factory2->Release();
	if (FAILED(hr))
	{
		Fail("CreateSwapChainForHwnd failed (hr 0x%08lX)", (unsigned long)hr);
		return D3DERR_NOTAVAILABLE;
	}
	// M10b (G28): three queued frames by default, the queue NVIDIA's D3D8 driver allows, so the input lag stays at or below
	// DX8's. With one (the G25 choice) every frame waited for the previous one to be retired, and the 1% low FPS fell below
	// DX8's on Golden Oasis (887 against 993-1001) while three gave 1410-1431; when the GPU keeps up (any capped rate on this
	// PC) the queue stays empty and nothing changes. -d3d11FrameLatency 1 keeps the old behaviour.
	m_frameLatency = GetConfig().frameLatency > 0 ? (UINT)GetConfig().frameLatency : 3;
	if (m_frameLatency > DXGI_MAX_SWAP_CHAIN_BUFFERS)
		m_frameLatency = DXGI_MAX_SWAP_CHAIN_BUFFERS;
	IDXGISwapChain2* swapChain2 = nullptr;
	if ((m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
		&& SUCCEEDED(m_swapChain->QueryInterface(__uuidof(IDXGISwapChain2), (void**)&swapChain2)))
	{
		swapChain2->SetMaximumFrameLatency(m_frameLatency);
		m_frameLatencyWait = swapChain2->GetFrameLatencyWaitableObject();
		swapChain2->Release();
	}
	if (!m_frameLatencyWait)
	{
		IDXGIDevice1* dxgiDevice1 = nullptr;
		if (SUCCEEDED(m_device->QueryInterface(__uuidof(IDXGIDevice1), (void**)&dxgiDevice1)))
		{
			dxgiDevice1->SetMaximumFrameLatency(m_frameLatency);
			dxgiDevice1->Release();
		}
		Log("D3D8on11: no frame latency waitable object; the queue is bounded by IDXGIDevice1::SetMaximumFrameLatency(%u)", m_frameLatency);
	}
	Log("D3D8on11: swap chain: %s, %u buffers, flags 0x%X", flipModel ? "flip model (FLIP_DISCARD)"
		: (m_swapEffect == DXGI_SWAP_EFFECT_SEQUENTIAL ? "copy model (SEQUENTIAL)" : "copy model (DISCARD)"), m_swapBufferCount, m_swapChainFlags);
	return D3D_OK;
}

// M10b (G46, section 0.26 of docs\DX11_DESIGN.md): eight buffers for a windowed flip-model swap chain, three in
// fullscreen. In a window DWM composes the chain at every refresh and holds buffers while it does; with three, about one
// present per composition (31 a second at 2,800 FPS on Golden Oasis) waited ~0.6 ms inside IDXGISwapChain::Present, which
// set the 1% and 0.1% low FPS (0.85-0.88 x DX8's). Measured over six alternating rounds (1% / 0.1% low against DX8):
// 4 buffers 1.15 / 1.07, 6 buffers 1.62 / 1.61, 8 buffers 1.69 / 1.79 (a copy-model swap chain 1.66 / 1.74). Only queued
// presents that DWM drops use the extra buffers: the frame latency (SetMaximumFrameLatency, 3) and so the input lag are
// unchanged. Fullscreen is flipped without composition and never waited (section 0.23), so it keeps three.
// -d3d11SwapBuffers n overrides both.
UINT NativeDevice8::SwapBufferCount(bool flipModel, bool windowed) const
{
	UINT buffers = flipModel ? (windowed ? 8 : 3) : 1;
	if (GetConfig().swapBuffers > 0)
		buffers = (UINT)GetConfig().swapBuffers;
	if (flipModel && buffers < 2)
		buffers = 2;
	if (buffers > DXGI_MAX_SWAP_CHAIN_BUFFERS)
		buffers = DXGI_MAX_SWAP_CHAIN_BUFFERS;
	return buffers;
}

// The D3D11 device and its debug-layer queue (CreateDevice, and RecreateDevice after a device loss)
void NativeDevice8::AttachDevice(ID3D11Device* device, ID3D11DeviceContext* context)
{
	m_device = device;
	m_device->AddRef();
	m_context = context;
	m_context->AddRef();
	if (SUCCEEDED(m_device->QueryInterface(__uuidof(ID3D11InfoQueue), (void**)&m_infoQueue)))
	{
		m_infoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_CORRUPTION, FALSE);
		m_infoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_ERROR, FALSE);
		Log("D3D8on11: D3D11 debug layer active");
		TraceNote("device", "debuglayer", "active");
	}
}

HRESULT NativeDevice8::Init(ID3D11Device* device, ID3D11DeviceContext* context, const D3DPRESENT_PARAMETERS& pp)
{
	AttachDevice(device, context);
	m_pp = pp;
	m_deviceWindow = pp.hDeviceWindow ? pp.hDeviceWindow : m_focusWindow;

	if (m_pp.BackBufferWidth == 0 || m_pp.BackBufferHeight == 0)
	{
		RECT rc;
		GetClientRect(m_deviceWindow, &rc);
		m_pp.BackBufferWidth = rc.right - rc.left;
		m_pp.BackBufferHeight = rc.bottom - rc.top;
	}
	if (m_pp.BackBufferFormat == D3DFMT_UNKNOWN)
		m_pp.BackBufferFormat = D3DFMT_X8R8G8B8;

	HRESULT hr = CreateSwapChain();
	if (FAILED(hr))
		return hr;
	ApplyFullscreenMode();
	PlaceFullscreenWindow();
	m_profile.enabled = !GetConfig().profileFile.empty();
	m_passLog = !GetConfig().logFile.empty();	// W1: the pass sequence goes into the -d3d8trace log
	PixelHistoryInit();	// testing aid -d3d11PixelHistory (off unless given)
	ChoosePresentMode();

	m_backBuffer = new Surface8(this, static_cast<IDirect3DDevice8*>(this), m_pp.BackBufferWidth, m_pp.BackBufferHeight,
		m_pp.BackBufferFormat, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT, m_pp.MultiSampleType, false);
	if (m_pp.EnableAutoDepthStencil)
		m_autoDepth = new Surface8(this, static_cast<IDirect3DDevice8*>(this), m_pp.BackBufferWidth, m_pp.BackBufferHeight,
			m_pp.AutoDepthStencilFormat, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT, m_pp.MultiSampleType, false);
	m_renderTarget = m_backBuffer;
	m_depthStencil = m_autoDepth;

	hr = CreateSizeDependent();
	if (FAILED(hr))
	{
		Fail("creating the %ux%u scene targets failed (hr 0x%08lX)", m_pp.BackBufferWidth, m_pp.BackBufferHeight, (unsigned long)hr);
		return hr;
	}

	SetDefaultStates();
	DetectFormatCaps();
	if (!InitDrawing())
	{
		// Automatic DX8 fallback: a device that cannot draw is no use; D3D8 draws.
		Fail("creating the fixed-function shaders and draw buffers failed");
		return D3DERR_NOTAVAILABLE;
	}
	if (ForceFail("createdevice"))
	{
		// Everything above was created, so this also checks that a half-made device is released cleanly before D3D8 starts.
		Fail("CreateDevice failed after the device, swap chain and scene targets were created (forced by -d3d11ForceFail createdevice)");
		return D3DERR_OUTOFVIDEOMEMORY;
	}

	char buf[200];
	snprintf(buf, sizeof(buf), "%ux%u fmt=%d msaa=%d windowed=%d autodepth=%d depthfmt=%d behavior=0x%lX",
		m_pp.BackBufferWidth, m_pp.BackBufferHeight, (int)m_pp.BackBufferFormat, (int)m_pp.MultiSampleType, (int)m_pp.Windowed,
		(int)m_pp.EnableAutoDepthStencil, (int)m_pp.AutoDepthStencilFormat, (unsigned long)m_behaviorFlags);
	Log("D3D8on11: device created: %s", buf);
	TraceNote("device", "CreateDevice", buf);
	// G56 (W3a): where the device object lies (its address modulo 4096 decides the 4K aliasing of its members)
	Log("D3D8on11: device object %u bytes at page offset %u (%s)", (unsigned)sizeof(NativeDevice8), (unsigned)((uintptr_t)this & 4095),
		s_placementOffset >= 0 ? "placed by -d3d11DeviceOffset" : "heap");
	return D3D_OK;
}

UINT MsaaQuality(ID3D11Device* device, UINT samples)
{
	if (samples <= 1)
		return 0;
	const int wanted = GetConfig().msaaQuality;
	if (wanted < 0 || device == nullptr)
		return (UINT)D3D11_STANDARD_MULTISAMPLE_PATTERN;
	UINT colorLevels = 0, depthLevels = 0;
	if (FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, samples, &colorLevels)))
		colorLevels = 0;
	if (FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, samples, &depthLevels)))
		depthLevels = 0;
	const UINT levels = colorLevels < depthLevels ? colorLevels : depthLevels;
	if ((UINT)wanted >= levels)
	{
		LogOnce("msaa.quality.unsupported", "-d3d11MsaaQuality %d: %u samples offer %u colour and %u depth quality levels; using the standard pattern",
			wanted, samples, colorLevels, depthLevels);
		return (UINT)D3D11_STANDARD_MULTISAMPLE_PATTERN;
	}
	LogOnce("msaa.quality", "-d3d11MsaaQuality %d: %u samples, quality level %d of %u colour / %u depth levels",
		wanted, samples, wanted, colorLevels, depthLevels);
	return (UINT)wanted;
}

HRESULT NativeDevice8::CreateSizeDependent()
{
	HRESULT hr = m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&m_swapBuffer);
	if (FAILED(hr))
		return D3DERR_NOTAVAILABLE;

	m_sampleCount = (m_pp.MultiSampleType >= D3DMULTISAMPLE_2_SAMPLES) ? (UINT)m_pp.MultiSampleType : 1;
	UINT quality = 0;
	if (m_sampleCount > 1 && (FAILED(m_device->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, m_sampleCount, &quality)) || quality == 0))
	{
		Log("D3D8on11: %u samples not supported for the scene target, using 1", m_sampleCount);
		m_sampleCount = 1;
	}

	D3D11_TEXTURE2D_DESC td = {};
	td.Width = m_pp.BackBufferWidth;
	td.Height = m_pp.BackBufferHeight;
	td.MipLevels = 1;
	td.ArraySize = 1;
	// Typeless, so the MSAA resolve can read it through an sRGB view (see Present).
	td.Format = m_sampleCount > 1 ? DXGI_FORMAT_B8G8R8A8_TYPELESS : DXGI_FORMAT_B8G8R8A8_UNORM;
	td.SampleDesc.Count = m_sampleCount;
	// The standard sample positions (the D3D9-era rotated grid), as the D3D8 driver uses for its MSAA back buffer.
	td.SampleDesc.Quality = MsaaQuality(m_device, m_sampleCount);
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	hr = m_device->CreateTexture2D(&td, nullptr, &m_sceneColor);
	if (FAILED(hr))
		return D3DERR_OUTOFVIDEOMEMORY;
	D3D11_RENDER_TARGET_VIEW_DESC rtvd = {};
	rtvd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	rtvd.ViewDimension = m_sampleCount > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
	hr = m_device->CreateRenderTargetView(m_sceneColor, &rtvd, &m_sceneRTV);
	if (FAILED(hr))
		return D3DERR_OUTOFVIDEOMEMORY;
	if (m_sampleCount > 1)
	{
		// Single-sample copy of the scene for Present and back buffer reads.
		D3D11_TEXTURE2D_DESC rd = td;
		rd.SampleDesc.Count = 1;
		rd.SampleDesc.Quality = 0;
		rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&rd, nullptr, &m_sceneResolved);
		if (FAILED(hr))
			return D3DERR_OUTOFVIDEOMEMORY;
	}

	if (m_autoDepth)
	{
		td.SampleDesc.Quality = MsaaQuality(m_device, m_sampleCount);
		td.Format = DXGI_FORMAT_R24G8_TYPELESS;
		td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_sceneDepth);
		if (FAILED(hr))
			return D3DERR_OUTOFVIDEOMEMORY;
		D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
		dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		dd.ViewDimension = m_sampleCount > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
		hr = m_device->CreateDepthStencilView(m_sceneDepth, &dd, &m_sceneDSV);
		if (FAILED(hr))
			return D3DERR_OUTOFVIDEOMEMORY;
	}

	// M9: the D3D8 back buffer and automatic depth surface are views of the scene targets.
	m_backBuffer->SetExternal(m_sceneColor, m_sceneRTV, nullptr, m_sampleCount);
	if (m_autoDepth)
		m_autoDepth->SetExternal(m_sceneDepth, nullptr, m_sceneDSV, m_sampleCount);
	BindTargets();
	m_viewport.X = 0;
	m_viewport.Y = 0;
	m_viewport.Width = m_pp.BackBufferWidth;
	m_viewport.Height = m_pp.BackBufferHeight;
	m_viewport.MinZ = 0.0f;
	m_viewport.MaxZ = 1.0f;
	TouchAllState();
	return D3D_OK;
}

void NativeDevice8::ReleaseSizeDependent()
{
	if (m_context)
		m_context->OMSetRenderTargets(0, nullptr, nullptr);
	if (m_backBuffer)
		m_backBuffer->SetExternal(nullptr, nullptr, nullptr, 1);
	if (m_autoDepth)
		m_autoDepth->SetExternal(nullptr, nullptr, nullptr, 1);
	m_targetRTV = nullptr;
	m_targetDSV = nullptr;
	m_targetResource = m_targetDepthResource = nullptr;
	SafeRelease(m_frontCopy);
	SafeRelease(m_swapRTV);
	SafeRelease(m_gammaSourceSRV);
	ReleaseSceneDepth();	// W2: made again on first use after a Reset or a device loss
	ReleaseShadow();	// W5/F5 chunk 2: the same
	ReleaseSoft();	// F6: the same
	ReleaseFx();	// fx track
	ReleaseFog();	// fog track
	ReleaseHaze();	// heat haze track
	ReleaseClouds();	// cloudcore track
	ReleaseNightLights();	// dnlights track
	ReleaseSky();	// sky track
	ReleaseDayNight();	// dncore track
	ReleaseAo();	// F4 chunk 2: the same
	ReleaseNormalMaps();	// F7 chunk 2: the same
	ReleaseWater();	// F8: the same
	ReleaseTaa();	// F9: the same (the history is thrown away)
	ReleaseWorldTarget();	// W3: the same
	ReleasePostChain();	// F1: the same
	PixelHistoryRelease();	// testing aid -d3d11PixelHistory: the same
	ReleaseWarm();	// prewarm 2: warmed again at the next PrepareFeatures
	SafeRelease(m_sceneDSV);
	SafeRelease(m_sceneDepth);
	SafeRelease(m_sceneRTV);
	SafeRelease(m_sceneResolved);
	SafeRelease(m_sceneColor);
	SafeRelease(m_swapBuffer);
}

void NativeDevice8::SetDefaultStates()
{
	// D3D8 default render states (the values the real runtime reports before the game sets anything)
	TouchAllState();
	DWORD* rs = m_renderStates;
	rs[D3DRS_ZENABLE] = m_pp.EnableAutoDepthStencil ? D3DZB_TRUE : D3DZB_FALSE;
	rs[D3DRS_FILLMODE] = D3DFILL_SOLID;
	rs[D3DRS_SHADEMODE] = D3DSHADE_GOURAUD;
	rs[D3DRS_ZWRITEENABLE] = TRUE;
	rs[D3DRS_LASTPIXEL] = TRUE;
	rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
	rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
	rs[D3DRS_CULLMODE] = D3DCULL_CCW;
	rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
	rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
	rs[D3DRS_FOGEND] = FloatBits(1.0f);
	rs[D3DRS_FOGDENSITY] = FloatBits(1.0f);
	rs[D3DRS_STENCILFAIL] = D3DSTENCILOP_KEEP;
	rs[D3DRS_STENCILZFAIL] = D3DSTENCILOP_KEEP;
	rs[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
	rs[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
	rs[D3DRS_STENCILMASK] = 0xFFFFFFFF;
	rs[D3DRS_STENCILWRITEMASK] = 0xFFFFFFFF;
	rs[D3DRS_TEXTUREFACTOR] = 0xFFFFFFFF;
	rs[D3DRS_CLIPPING] = TRUE;
	rs[D3DRS_LIGHTING] = TRUE;
	rs[D3DRS_COLORVERTEX] = TRUE;
	rs[D3DRS_LOCALVIEWER] = TRUE;
	rs[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1;
	rs[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2;
	rs[D3DRS_AMBIENTMATERIALSOURCE] = D3DMCS_MATERIAL;
	rs[D3DRS_EMISSIVEMATERIALSOURCE] = D3DMCS_MATERIAL;
	rs[D3DRS_POINTSIZE] = FloatBits(1.0f);
	rs[D3DRS_POINTSIZE_MIN] = FloatBits(0.0f);
	rs[D3DRS_POINTSCALE_A] = FloatBits(1.0f);
	rs[D3DRS_MULTISAMPLEANTIALIAS] = TRUE;
	rs[D3DRS_MULTISAMPLEMASK] = 0xFFFFFFFF;
	rs[D3DRS_PATCHSEGMENTS] = FloatBits(1.0f);
	rs[D3DRS_POINTSIZE_MAX] = FloatBits(m_parent->Oracle().Caps().MaxPointSize);
	rs[D3DRS_COLORWRITEENABLE] = 0xF;
	rs[D3DRS_BLENDOP] = D3DBLENDOP_ADD;

	for (DWORD s = 0; s < 8; ++s)
	{
		DWORD* t = m_textureStageStates[s];
		t[D3DTSS_COLOROP] = s == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
		t[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
		t[D3DTSS_COLORARG2] = D3DTA_CURRENT;
		t[D3DTSS_ALPHAOP] = s == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
		t[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
		t[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
		t[D3DTSS_TEXCOORDINDEX] = s;
		t[D3DTSS_ADDRESSU] = D3DTADDRESS_WRAP;
		t[D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
		t[D3DTSS_ADDRESSW] = D3DTADDRESS_WRAP;
		t[D3DTSS_MAGFILTER] = D3DTEXF_POINT;
		t[D3DTSS_MINFILTER] = D3DTEXF_POINT;
		t[D3DTSS_MIPFILTER] = D3DTEXF_NONE;
		t[D3DTSS_MAXANISOTROPY] = 1;
		t[D3DTSS_COLORARG0] = D3DTA_CURRENT;
		t[D3DTSS_ALPHAARG0] = D3DTA_CURRENT;
		t[D3DTSS_RESULTARG] = D3DTA_CURRENT;
	}
	m_material = D3DMATERIAL8{};
}

void NativeDevice8::DetectFormatCaps()
{
	// The 16-bit DXGI formats are optional for sampling on feature level 11_0 (they need WDDM 1.2).
	auto sampleable = [&](DXGI_FORMAT f)
	{
		UINT support = 0;
		const UINT need = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE | D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_MIP;
		return SUCCEEDED(m_device->CheckFormatSupport(f, &support)) && (support & need) == need;
	};
	m_formatCaps.b5g6r5 = sampleable(DXGI_FORMAT_B5G6R5_UNORM);
	m_formatCaps.b5g5r5a1 = sampleable(DXGI_FORMAT_B5G5R5A1_UNORM);
	m_formatCaps.b4g4r4a4 = sampleable(DXGI_FORMAT_B4G4R4A4_UNORM);
	m_formatCaps.a8 = sampleable(DXGI_FORMAT_A8_UNORM);
	char buf[128];
	snprintf(buf, sizeof(buf), "B5G6R5=%d B5G5R5A1=%d B4G4R4A4=%d A8=%d", (int)m_formatCaps.b5g6r5, (int)m_formatCaps.b5g5r5a1,
		(int)m_formatCaps.b4g4r4a4, (int)m_formatCaps.a8);
	Log("D3D8on11: sampleable optional formats: %s", buf);
	TraceNote("device", "formats", buf);
}

std::string NativeDevice8::StatsLine()
{
	const ResourceStats& s = m_stats;
	char buf[768];
	snprintf(buf, sizeof(buf),
		"textures created %llu, create failures %llu, D3D11 textures %llu, D3D11 texture failures %llu, texture uploads %llu (%llu converted, %llu bytes), "
		"buffers %llu, D3D11 buffer failures %llu, buffer uploads %llu (%llu bytes; static %llu/%llu, discard %llu/%llu, nooverwrite %llu/%llu, plain dynamic %llu/%llu), "
		"rebuilt after device loss: %llu textures, %llu buffers",
		s.texturesCreated, s.textureCreateFailures, s.gpuTextures, s.gpuTextureFailures, s.textureUploads, s.convertedUploads, s.textureUploadBytes,
		s.buffersCreated, s.gpuBufferFailures, s.bufferUploads, s.bufferUploadBytes, s.bufferUploadsByMode[0], s.bufferUploadBytesByMode[0],
		s.bufferUploadsByMode[1], s.bufferUploadBytesByMode[1], s.bufferUploadsByMode[2], s.bufferUploadBytesByMode[2], s.bufferUploadsByMode[3], s.bufferUploadBytesByMode[3],
		s.texturesRebuilt, s.buffersRebuilt);
	return buf;
}

// Phase 6 prerequisite 1 (docs\DX11_DESIGN.md section 0.42): the textures' CPU copies. At device release (log = true) two
// lines go to the log and the trace; every 600 presents the trace gets them too, for runs that are killed.
static double TicksToMs(unsigned long long ticks)
{
	LARGE_INTEGER freq;
	QueryPerformanceFrequency(&freq);
	return (double)ticks * 1000.0 / (double)freq.QuadPart;
}

static void AppendMB(std::string& out, const char* label, unsigned long long bytes, unsigned long long count)
{
	char buf[96];
	snprintf(buf, sizeof(buf), "%s%s %.1f MB (%llu)", out.empty() ? "" : ", ", label, (double)bytes / 1048576.0, count);
	out += buf;
}

void NativeDevice8::NoteTextureMemory(bool log)
{
	const TexCpuStats& s = m_texStats;
	const TexCpuMemory& now = s.texCpu;
	const TexCpuMemory& peak = s.texCpuPeak;
	char buf[1024];
	snprintf(buf, sizeof(buf), "managed %.1f MB in %llu textures (peak %.1f MB in %llu textures at present %llu), default (dynamic) %.1f MB in %llu, "
		"system memory %.1f MB in %llu; dropped (IRemasterD3D11Ext::DropTextureCpuCopy): %llu textures marked, %llu copies dropped (%.1f MB), "
		"%.1f MB not held now (peak %.1f MB), %llu read back (%.1f MB, %.2f ms, longest %.2f ms), %llu lost at a device loss without a reload",
		(double)now.poolBytes[0] / 1048576.0, now.poolCount[0], (double)peak.poolBytes[0] / 1048576.0, peak.poolCount[0], s.texCpuPeakPresent,
		(double)now.poolBytes[1] / 1048576.0, now.poolCount[1], (double)now.poolBytes[2] / 1048576.0, now.poolCount[2],
		s.texCpuMarked, s.texCpuDrops, (double)s.texCpuDroppedBytes / 1048576.0, (double)s.texCpuDroppedNow / 1048576.0,
		(double)s.texCpuDroppedPeak / 1048576.0, s.texCpuReadbacks, (double)s.texCpuReadbackBytes / 1048576.0,
		TicksToMs(s.texCpuReadbackTicks), TicksToMs(s.texCpuReadbackMaxTicks), s.texCpuLost);
	// The managed pool at its peak, by format and by size (the larger side of level 0)
	std::string byFormat, bySize;
	for (unsigned f = 0; f < TEXCPU_FORMATS; ++f)
	{
		unsigned long long bytes = 0, count = 0;
		for (unsigned z = 0; z < TEXCPU_SIZES; ++z)
		{
			bytes += peak.bytes[f][z];
			count += peak.count[f][z];
		}
		if (count)
			AppendMB(byFormat, TexCpuFormatSlotName(f), bytes, count);
	}
	for (unsigned z = 0; z < TEXCPU_SIZES; ++z)
	{
		unsigned long long bytes = 0, count = 0;
		for (unsigned f = 0; f < TEXCPU_FORMATS; ++f)
		{
			bytes += peak.bytes[f][z];
			count += peak.count[f][z];
		}
		if (count)
			AppendMB(bySize, TexCpuSizeSlotName(z), bytes, count);
	}
	const std::string breakdown = "by format: " + byFormat + "; by size: " + bySize;
	if (log)
	{
		Log("D3D8on11: texture CPU copies: %s", buf);
		Log("D3D8on11: texture CPU copies of the managed pool at its peak, %s", breakdown.c_str());
	}
	TraceNote("device", "texcpu", buf);
	TraceNote("device", "texcpu.peak", breakdown.c_str());
}

void NativeDevice8::DrainDebugMessages()
{
	if (!m_infoQueue)
		return;
	const UINT64 count = m_infoQueue->GetNumStoredMessages();
	for (UINT64 i = 0; i < count; ++i)
	{
		SIZE_T size = 0;
		m_infoQueue->GetMessage(i, nullptr, &size);
		std::vector<char> buf(size);
		D3D11_MESSAGE* msg = reinterpret_cast<D3D11_MESSAGE*>(buf.data());
		if (FAILED(m_infoQueue->GetMessage(i, msg, &size)))
			continue;
		const char* sev = "info";
		switch (msg->Severity)
		{
		case D3D11_MESSAGE_SEVERITY_CORRUPTION: sev = "CORRUPTION"; ++m_debugErrors; break;
		case D3D11_MESSAGE_SEVERITY_ERROR: sev = "ERROR"; ++m_debugErrors; break;
		case D3D11_MESSAGE_SEVERITY_WARNING: sev = "WARNING"; ++m_debugWarnings; break;
		case D3D11_MESSAGE_SEVERITY_INFO: sev = "INFO"; break;
		case D3D11_MESSAGE_SEVERITY_MESSAGE: sev = "MESSAGE"; break;
		}
		// Every message is counted; the log keeps the first 20 of each ID, so a repeated message cannot flood it.
		if (msg->Severity <= D3D11_MESSAGE_SEVERITY_WARNING && ++m_debugMessageCounts[(int)msg->ID] <= 20)
			Log("D3D11 debug %s #%d: %.*s", sev, (int)msg->ID, (int)msg->DescriptionByteLength, msg->pDescription);
	}
	m_infoQueue->ClearStoredMessages();
}

void NativeDevice8::ReportLiveObjects()
{
	// -d3d11debug: when the device goes away every texture and buffer has already been released (each holds a
	// device reference), so the D3D11 objects still alive should only be the device and its immediate context.
	// Anything else is a leak. The report goes to the log; it is not counted as debug-layer warnings.
	if (!m_infoQueue || !m_device)
		return;
	ID3D11Debug* debug = nullptr;
	if (FAILED(m_device->QueryInterface(__uuidof(ID3D11Debug), (void**)&debug)))
		return;
	m_infoQueue->ClearStoredMessages();
	debug->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL | D3D11_RLDO_IGNORE_INTERNAL);
	debug->Release();
	const UINT64 count = m_infoQueue->GetNumStoredMessages();
	for (UINT64 i = 0; i < count; ++i)
	{
		SIZE_T size = 0;
		m_infoQueue->GetMessage(i, nullptr, &size);
		std::vector<char> buf(size);
		D3D11_MESSAGE* msg = reinterpret_cast<D3D11_MESSAGE*>(buf.data());
		if (SUCCEEDED(m_infoQueue->GetMessage(i, msg, &size)))
			Log("D3D11 live object report #%d: %.*s", (int)msg->ID, (int)msg->DescriptionByteLength, msg->pDescription);
	}
	Log("D3D8on11: live object report at device release: %llu lines (expected: the device and its context only)", (unsigned long long)count);
	m_infoQueue->ClearStoredMessages();
}

void NativeDevice8::Unimplemented(Method m)
{
	if (m_unimplementedLogged.insert((int)m).second)
	{
		Log("D3D8on11: %s is not implemented yet (logged once)", MethodName(m));
		TraceNote("unimplemented", MethodName(m), "called");
	}
}

// ---------------------------------------------------------------------------------------------------
// IUnknown

HRESULT NativeDevice8::QueryInterface(REFIID riid, void** ppvObj)
{
	TraceCall(M_Dev_QueryInterface);
	if (!ppvObj)
		return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DDevice8)
	{
		*ppvObj = static_cast<IDirect3DDevice8*>(this);
		AddRef();
		return S_OK;
	}
	if (riid == IID_D3D8on11SelfTestAccess)
	{
		*ppvObj = static_cast<SelfTestAccess*>(this);	// not reference counted, see d3d8on11_selftest.h
		return S_OK;
	}
	if (riid == IID_IRemasterD3D11Ext)
	{
		// W1: the private extension interface (D3D8on11Ext.h); not reference counted, valid while this device lives
		*ppvObj = static_cast<IRemasterD3D11Ext*>(this);
		++m_extQueries;
		return S_OK;
	}
	*ppvObj = nullptr;
	return E_NOINTERFACE;
}

ULONG NativeDevice8::AddRef()
{
	return (ULONG)InterlockedIncrement(&m_ref);
}

ULONG NativeDevice8::Release()
{
	const LONG count = InterlockedDecrement(&m_ref);
	if (count == 0)
		delete this;
	return (ULONG)count;
}

// ---------------------------------------------------------------------------------------------------
// Device, swap chain and frame

// Device loss (risk R8). D3D8 games see a lost device as D3DERR_DEVICELOST from Present and then poll
// TestCooperativeLevel until it says D3DERR_DEVICENOTRESET, release their DEFAULT-pool resources and call Reset; MANAGED
// resources survive. A removed or reset D3D11 device (driver update, TDR, GPU removed) is mapped onto that: Present
// returns D3DERR_DEVICELOST, TestCooperativeLevel D3DERR_DEVICENOTRESET (a new device can be made at once), draws and
// presents are dropped meanwhile, and Reset creates a new D3D11 device and swap chain (RecreateDevice). Every texture and
// buffer then rebuilds its D3D11 copy from its CPU copy the next time it is used (the device generation, see
// GpuTexture::EnsureGpu), which is what D3D8's managed pool does. Render targets keep their size but lose their
// contents, as D3D8's DEFAULT pool does.
HRESULT NativeDevice8::TestCooperativeLevel()
{
	TraceCall(M_Dev_TestCooperativeLevel);
	// W3b (G56): GetDeviceRemovedReason is a system call and the game asks three times a frame; asking once per present is
	// enough (Present itself reports a removed device as D3DERR_DEVICELOST at once).
	if (!m_lost && m_device && m_coopCheckedPresent != m_presents)
	{
		m_coopCheckedPresent = m_presents;
		const HRESULT reason = m_device->GetDeviceRemovedReason();
		if (reason != S_OK)
			NoteDeviceLost(reason, "TestCooperativeLevel");
	}
	return m_lost ? D3DERR_DEVICENOTRESET : D3D_OK;
}

void NativeDevice8::NoteDeviceLost(HRESULT hr, const char* where)
{
	if (m_lost)
		return;
	m_lost = true;
	m_msaaRun.open = false;	// G64 chunk 3: dropped (the frame is lost)
	++m_deviceLosses;
	m_coopCheckedPresent = ~0ull;	// W3b: after the loss the new device is asked again at the first TestCooperativeLevel
	const HRESULT reason = m_device ? m_device->GetDeviceRemovedReason() : E_FAIL;
	char buf[200];
	snprintf(buf, sizeof(buf), "device lost #%llu in %s at present %llu (hr 0x%08lX, GetDeviceRemovedReason 0x%08lX)%s",
		m_deviceLosses, where, m_presents, (unsigned long)hr, (unsigned long)reason,
		m_forcedLoss ? " (simulated by -d3d11ForceDeviceLost)" : "");
	Log("D3D8on11: %s; D3DERR_DEVICELOST until the game calls Reset", buf);
	TraceNote("device", "devicelost", buf);
}

// A new D3D11 device, context and swap chain on the same adapter and window after a device loss. The objects of the old
// device are released first (a flip-model swap chain must be gone before another one is made for the window).
HRESULT NativeDevice8::RecreateDevice()
{
	ReleaseDrawing();
	ReleaseTargets();
	ReleaseSizeDependent();
	ReleaseGamma();
	if (m_frameLatencyWait)
	{
		CloseHandle(m_frameLatencyWait);
		m_frameLatencyWait = nullptr;
	}
	SafeRelease(m_swapChain);
	if (m_context)
	{
		m_context->ClearState();
		m_context->Flush();
	}
	DrainDebugMessages();
	SafeRelease(m_infoQueue);
	SafeRelease(m_context);
	SafeRelease(m_device);

	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;
	HRESULT hr = m_parent->CreateD3D11Device(m_adapter, &device, &context);
	if (FAILED(hr))
	{
		Log("D3D8on11: a new Direct3D 11 device cannot be created yet after the device loss (hr 0x%08lX); Reset fails and the game tries again", (unsigned long)hr);
		return D3DERR_DEVICELOST;
	}
	AttachDevice(device, context);
	device->Release();
	context->Release();
	hr = CreateSwapChain();
	if (FAILED(hr))
	{
		Log("D3D8on11: the swap chain cannot be created again after the device loss (hr 0x%08lX)", (unsigned long)hr);
		return D3DERR_DEVICELOST;
	}
	++m_generation;	// every texture, buffer and render target surface rebuilds its D3D11 copy when next used
	m_lost = false;
	m_forcedLoss = false;
	DetectFormatCaps();
	if (!InitDrawing())
		Log("D3D8on11: draw path set-up failed after the device loss; draws are skipped");
	Log("D3D8on11: new Direct3D 11 device after device loss #%llu (generation %u)", m_deviceLosses, m_generation);
	TraceNote("device", "devicerecreated", "yes");
	return D3D_OK;
}

UINT NativeDevice8::GetAvailableTextureMem()
{
	TraceCall(M_Dev_GetAvailableTextureMem);
	return m_parent->Oracle().AvailableTextureMem();
}

HRESULT NativeDevice8::ResourceManagerDiscardBytes(DWORD Bytes)
{
	TraceCall(M_Dev_ResourceManagerDiscardBytes);
	return D3D_OK;
}

HRESULT NativeDevice8::GetDirect3D(IDirect3D8** ppD3D8)
{
	TraceCall(M_Dev_GetDirect3D);
	if (!ppD3D8)
		return D3DERR_INVALIDCALL;
	m_parent->AddRef();
	*ppD3D8 = m_parent;
	return D3D_OK;
}

HRESULT NativeDevice8::GetDeviceCaps(D3DCAPS8* pCaps)
{
	TraceCall(M_Dev_GetDeviceCaps);
	return m_parent->GetDeviceCaps(m_adapter, D3DDEVTYPE_HAL, pCaps);
}

HRESULT NativeDevice8::GetDisplayMode(D3DDISPLAYMODE* pMode)
{
	TraceCall(M_Dev_GetDisplayMode);
	return m_parent->GetAdapterDisplayMode(m_adapter, pMode);
}

HRESULT NativeDevice8::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* pParameters)
{
	TraceCall(M_Dev_GetCreationParameters);
	if (!pParameters)
		return D3DERR_INVALIDCALL;
	pParameters->AdapterOrdinal = m_adapter;
	pParameters->DeviceType = D3DDEVTYPE_HAL;
	pParameters->hFocusWindow = m_focusWindow;
	pParameters->BehaviorFlags = m_behaviorFlags;
	return D3D_OK;
}

HRESULT NativeDevice8::SetCursorProperties(UINT XHotSpot, UINT YHotSpot, IDirect3DSurface8* pCursorBitmap)
{
	TraceCall(M_Dev_SetCursorProperties);
	Unimplemented(M_Dev_SetCursorProperties);
	return D3D_OK;
}

void NativeDevice8::SetCursorPosition(UINT XScreenSpace, UINT YScreenSpace, DWORD Flags)
{
	TraceCall(M_Dev_SetCursorPosition);
}

BOOL NativeDevice8::ShowCursor(BOOL bShow)
{
	TraceCall(M_Dev_ShowCursor);
	const BOOL old = m_cursorVisible;
	m_cursorVisible = bShow;
	return old;
}

HRESULT NativeDevice8::CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DSwapChain8** pSwapChain)
{
	TraceCall(M_Dev_CreateAdditionalSwapChain);
	Unimplemented(M_Dev_CreateAdditionalSwapChain);
	return D3DERR_NOTAVAILABLE;
}

HRESULT NativeDevice8::Reset(D3DPRESENT_PARAMETERS* pPresentationParameters)
{
	MsaaRunClose();	// G64 chunk 3
	TraceCall(M_Dev_Reset);
	if (!pPresentationParameters)
		return D3DERR_INVALIDCALL;
	if (m_lost)
	{
		const HRESULT lost = RecreateDevice();
		if (FAILED(lost))
			return lost;
	}
	ReleaseSizeDependent();
	ReleaseTargets();
	m_pp = *pPresentationParameters;
	if (m_pp.hDeviceWindow)
		m_deviceWindow = m_pp.hDeviceWindow;
	if (m_pp.BackBufferWidth == 0 || m_pp.BackBufferHeight == 0)
	{
		RECT rc;
		GetClientRect(m_deviceWindow, &rc);
		m_pp.BackBufferWidth = rc.right - rc.left;
		m_pp.BackBufferHeight = rc.bottom - rc.top;
	}
	m_context->ClearState();
	m_context->Flush();
	InvalidateBoundState();
	HRESULT hr;
	const int model = GetConfig().swapModel;
	const bool wantCopy = m_pp.Windowed && (model == 2 || model == 3);
	if (wantCopy != (m_swapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD))
	{
		// -d3d11SwapModel copy|sequential: windowed and fullscreen use different swap effects, which ResizeBuffers cannot
		// change, so the swap chain is made again (the old one must be gone before another is made for the window).
		m_latencyWaitPending = false;
		if (m_frameLatencyWait)
		{
			CloseHandle(m_frameLatencyWait);
			m_frameLatencyWait = nullptr;
		}
		SafeRelease(m_swapChain);
		m_context->Flush();
		hr = CreateSwapChain();
		if (FAILED(hr))
			return D3DERR_INVALIDCALL;
	}
	else
	{
		// G46: a window and fullscreen have different buffer counts (SwapBufferCount)
		const UINT buffers = SwapBufferCount(m_swapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD, m_pp.Windowed != FALSE || GetConfig().borderless);
		hr = m_swapChain->ResizeBuffers(buffers, m_pp.BackBufferWidth, m_pp.BackBufferHeight, DXGI_FORMAT_UNKNOWN, m_swapChainFlags);
		if (FAILED(hr))
		{
			Log("D3D8on11: ResizeBuffers failed (hr 0x%08lX)", (unsigned long)hr);
			return D3DERR_INVALIDCALL;
		}
		if (buffers != m_swapBufferCount)
			Log("D3D8on11: swap chain: %u buffers (was %u)", buffers, m_swapBufferCount);
		m_swapBufferCount = buffers;
	}
	m_backBuffer->Resize(m_pp.BackBufferWidth, m_pp.BackBufferHeight, m_pp.MultiSampleType);
	if (m_autoDepth)
		m_autoDepth->Resize(m_pp.BackBufferWidth, m_pp.BackBufferHeight, m_pp.MultiSampleType);

	// Like D3D8, Reset puts the default targets back and resets the device states.
	if (m_renderTarget && m_renderTarget != m_backBuffer && m_renderTarget != m_autoDepth)
		m_renderTarget->Release();
	if (m_depthStencil && m_depthStencil != m_backBuffer && m_depthStencil != m_autoDepth)
		m_depthStencil->Release();
	m_renderTarget = m_backBuffer;
	m_depthStencil = m_autoDepth;
	hr = CreateSizeDependent();
	if (FAILED(hr))
		return hr;
	memset(m_renderStates, 0, sizeof(m_renderStates));
	memset(m_textureStageStates, 0, sizeof(m_textureStageStates));
	SetDefaultStates();
	ChoosePresentMode();	// DX8Wrapper::Set_Swap_Interval changes the interval through Reset
	ApplyFullscreenMode();	// G40: a window puts the desktop's mode back, fullscreen sets the back buffer's
	PlaceFullscreenWindow();

	char buf[96];
	snprintf(buf, sizeof(buf), "%ux%u msaa=%d windowed=%d", m_pp.BackBufferWidth, m_pp.BackBufferHeight, (int)m_pp.MultiSampleType, (int)m_pp.Windowed);
	Log("D3D8on11: Reset to %s", buf);
	TraceNote("device", "Reset", buf);
	return D3D_OK;
}

// Present semantics of D3D8, mapped onto the flip-model swap chain (gap G25):
// - A windowed D3D8 device presents with a blit that never waits for the vertical blank (FullScreen_PresentationInterval
//   must be DEFAULT there). DWM composes the window, so nothing tears. Here: SyncInterval 0 with DXGI_PRESENT_ALLOW_TEARING
//   when the system supports it. Without the flag DWM paces a windowed flip-model chain to the refresh rate, which is
//   what held d3d11native to 60 FPS (G25); with 3 buffers it still stops at 2 frames per refresh. While DWM composes the
//   window the flag does not make it tear. A window that covers its whole monitor can be flipped independently and then
//   tears like D3D8 fullscreen with D3DPRESENT_INTERVAL_IMMEDIATE, where D3D8's windowed blit would drop frames instead.
// - A fullscreen D3D8 device waits for 1 (DEFAULT, ONE), 2, 3 or 4 refreshes; IMMEDIATE presents at once and may tear.
//   The swap chain here is a borderless window in fullscreen too (section 5.2 of docs\DX11_DESIGN.md), so the interval
//   becomes the SyncInterval, and IMMEDIATE becomes SyncInterval 0 with tearing.
// - The game (DX8Wrapper) uses DEFAULT; Set_Swap_Interval would change it through Reset.
// -d3d11NoTearing drops the flag (the behaviour before the fix, for comparisons).
// M10 (gaps G26, G27), decided to match what players see with DX8 on this PC: its D3D8 ignores the presentation interval
// in exclusive fullscreen (a D3D8 test program presents 5500-5700 times a second with DEFAULT, ONE or IMMEDIATE; section
// 0.6 of docs\DX11_DESIGN.md), so DX8 fullscreen runs uncapped and may tear. Fullscreen therefore presents like the
// window: SyncInterval 0 with tearing, and smooth mode keeps its 60 logic frames a second (a refresh-paced present costs
// logic frames, section 0.6). A window that covers its whole monitor (G27) is flipped independently and may tear the same
// way, where D3D8's windowed blit would not; it keeps the uncapped rate like DX8. RemasterVSync = yes (-remasterVSync)
// waits for the refresh instead: the D3D8 interval in fullscreen (DEFAULT and ONE = 1), SyncInterval 1 in a window.
void NativeDevice8::ChoosePresentMode()
{
	UINT interval = 0;	// 0 = immediate
	if (!GetConfig().vsync)
	{
		interval = 0;
	}
	else if (m_pp.Windowed)
	{
		interval = 1;
	}
	else
	{
		switch (m_pp.FullScreen_PresentationInterval)
		{
		case D3DPRESENT_INTERVAL_DEFAULT:
		case D3DPRESENT_INTERVAL_ONE: interval = 1; break;
		case D3DPRESENT_INTERVAL_TWO: interval = 2; break;
		case D3DPRESENT_INTERVAL_THREE: interval = 3; break;
		case D3DPRESENT_INTERVAL_FOUR: interval = 4; break;
		case D3DPRESENT_INTERVAL_IMMEDIATE: interval = 0; break;
		default:
			LogOnce("present.interval", "FullScreen_PresentationInterval 0x%lX is not a D3D8 value; presenting with SyncInterval 1",
				(unsigned long)m_pp.FullScreen_PresentationInterval);
			interval = 1;
			break;
		}
	}
	m_syncInterval = interval;
	m_presentFlags = (interval == 0 && (m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) && !GetConfig().noTearing)
		? DXGI_PRESENT_ALLOW_TEARING : 0;

	char buf[224];
	snprintf(buf, sizeof(buf), "windowed=%d interval=0x%lX vsync=%d -> SyncInterval %u, flags 0x%X (tearing %s), maximum frame latency %u",
		(int)m_pp.Windowed, (unsigned long)m_pp.FullScreen_PresentationInterval, (int)GetConfig().vsync, m_syncInterval, m_presentFlags,
		(m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) ? (GetConfig().noTearing ? "supported, off" : "supported") : "not supported",
		m_frameLatency);
	Log("D3D8on11: present mode: %s", buf);
	TraceNote("device", "presentmode", buf);
}

// G40 (M10c): the D3D8 adapter's monitor rectangle in its current display mode (after ApplyFullscreenMode the monitor is
// smaller than DXGI_OUTPUT_DESC::DesktopCoordinates, which was read when the adapters were enumerated).
bool NativeDevice8::CurrentMonitorRect(RECT& rc) const
{
	const AdapterOutput* a = m_parent->Adapter(m_adapter);
	if (!a)
		return false;
	rc = a->outputDesc.DesktopCoordinates;
	DEVMODEW cur = {};
	cur.dmSize = sizeof(cur);
	if (EnumDisplaySettingsW(a->outputDesc.DeviceName, ENUM_CURRENT_SETTINGS, &cur) && (cur.dmFields & DM_POSITION)
		&& cur.dmPelsWidth > 0 && cur.dmPelsHeight > 0)
	{
		rc.left = cur.dmPosition.x;
		rc.top = cur.dmPosition.y;
		rc.right = rc.left + (LONG)cur.dmPelsWidth;
		rc.bottom = rc.top + (LONG)cur.dmPelsHeight;
	}
	return true;
}

// G40 (M10c): D3D8's exclusive mode sets the display mode to the back buffer's size (D3DPRESENT_RATE_DEFAULT: the
// driver's default refresh rate) and puts the desktop's mode back when the device window loses the focus, when the device
// goes back to a window or is released, and when the process ends. The native renderer keeps its flip-model swap chain in a
// borderless window (DXGI's own exclusive mode would refuse the tearing presents of G26 and handle Alt+Tab itself, which
// MakeWindowAssociation turns off), so it changes the mode itself with ChangeDisplaySettingsEx(CDS_FULLSCREEN): a temporary
// change of this output only, never written to the registry, which Windows also undoes when the process ends (a crash or a
// kill included). At the desktop's own size nothing is changed (as before). RestoreDisplayMode puts the registry's mode back.
void NativeDevice8::ApplyFullscreenMode()
{
	const AdapterOutput* a = m_parent->Adapter(m_adapter);
	// Comfort options: borderless fullscreen (D3D8on11_SetBorderless) keeps the desktop's display mode, like a window
	if (m_pp.Windowed || !a || GetConfig().borderless)
	{
		RestoreDisplayMode();
		return;
	}
	const WCHAR* name = a->outputDesc.DeviceName;
	DEVMODEW reg = {};
	reg.dmSize = sizeof(reg);
	if (!EnumDisplaySettingsW(name, ENUM_REGISTRY_SETTINGS, &reg))
		return;
	const DWORD w = m_pp.BackBufferWidth, h = m_pp.BackBufferHeight;
	if (reg.dmPelsWidth == w && reg.dmPelsHeight == h)
	{
		RestoreDisplayMode();	// the desktop's size: the desktop's mode, as before G40
		return;
	}
	DEVMODEW cur = {};
	cur.dmSize = sizeof(cur);
	if (m_modeChanged && EnumDisplaySettingsW(name, ENUM_CURRENT_SETTINGS, &cur) && cur.dmPelsWidth == w && cur.dmPelsHeight == h)
		return;	// already set (Reset with the same size)

	// The mode: the back buffer's size at 32 bits per pixel, the driver's default scaling. Refresh rate (the game asks for
	// D3DPRESENT_RATE_DEFAULT): the desktop's if this size has it, else the highest one below it, else the lowest one above
	// it. On this PC D3D8 sets 1280x720 and 1600x900 at 60 Hz on a 60 Hz desktop whose monitor offers 50-240 Hz at those
	// sizes, and so does this (section 0.28 of docs\DX11_DESIGN.md).
	DEVMODEW best = {};
	bool found = false;
	for (DWORD i = 0;; ++i)
	{
		DEVMODEW dm = {};
		dm.dmSize = sizeof(dm);
		if (!EnumDisplaySettingsW(name, i, &dm))
			break;
		if (dm.dmPelsWidth != w || dm.dmPelsHeight != h || dm.dmBitsPerPel != 32)
			continue;
		if ((dm.dmFields & DM_DISPLAYFIXEDOUTPUT) && dm.dmDisplayFixedOutput != DMDFO_DEFAULT)
			continue;
		const DWORD want = reg.dmDisplayFrequency;
		bool better = !found;
		if (found)
		{
			const DWORD f = dm.dmDisplayFrequency, b = best.dmDisplayFrequency;
			if (b == want)
				better = false;
			else if (f == want)
				better = true;
			else if (f < want && (b > want || f > b))
				better = true;
			else if (f > want && b > want && f < b)
				better = true;
		}
		if (better)
		{
			best = dm;
			found = true;
		}
	}
	if (!found)
	{
		LogOnce("fullscreen.nomode", "no %ux%u 32-bit display mode on %ls; the fullscreen window covers part of the monitor", w, h, name);
		return;
	}
	best.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
	const LONG r = ChangeDisplaySettingsExW(name, &best, nullptr, CDS_FULLSCREEN, nullptr);
	if (m_parent)
		m_parent->InvalidateDisplayModes();	// W3b: GetAdapterDisplayMode reads the new mode
	if (r != DISP_CHANGE_SUCCESSFUL)
	{
		Log("D3D8on11: display mode %ux%u at %lu Hz on %ls failed (ChangeDisplaySettingsEx %ld); the fullscreen window covers part of the monitor",
			w, h, (unsigned long)best.dmDisplayFrequency, name, r);
		return;
	}
	m_modeChanged = true;
	wcsncpy_s(m_modeDevice, name, _TRUNCATE);
	++m_modeChanges;
	char buf[160];
	snprintf(buf, sizeof(buf), "%ls %ux%u at %lu Hz (desktop %lux%lu at %lu Hz)", name, w, h, (unsigned long)best.dmDisplayFrequency,
		(unsigned long)reg.dmPelsWidth, (unsigned long)reg.dmPelsHeight, (unsigned long)reg.dmDisplayFrequency);
	Log("D3D8on11: display mode set: %s", buf);
	TraceNote("device", "displaymode", buf);
}

void NativeDevice8::RestoreDisplayMode()
{
	if (!m_modeChanged)
		return;
	m_modeChanged = false;
	const LONG r = ChangeDisplaySettingsExW(m_modeDevice, nullptr, nullptr, 0, nullptr);
	if (m_parent)
		m_parent->InvalidateDisplayModes();	// W3b: GetAdapterDisplayMode reads the desktop's mode again
	Log("D3D8on11: display mode of %ls restored to the desktop's (ChangeDisplaySettingsEx %ld)", m_modeDevice, r);
	TraceNote("device", "displaymode", "restored");
}

// M10: fullscreen (Windowed = FALSE). D3D8's exclusive mode makes the device window topmost and sizes it to the display
// mode at the monitor's origin. The native renderer keeps a borderless window (section 5.2 of docs\DX11_DESIGN.md): it
// gets the back buffer's size at the origin of the D3D8 adapter's monitor, which since G40 (ApplyFullscreenMode) is in a
// display mode of that size, so the window covers the monitor exactly as D3D8's does. If the mode could not be set, the
// rest of the monitor shows the desktop (logged).
void NativeDevice8::PlaceFullscreenWindow()
{
	RECT mon;
	if (m_pp.Windowed || !m_deviceWindow || !CurrentMonitorRect(mon))
		return;
	if (GetConfig().borderless)
	{
		// Comfort options: borderless fullscreen. The window covers the whole monitor in the desktop's mode and is not topmost
		// (another program can be put in front of it); the swap chain stretches the back buffer to it (DXGI_SCALING_STRETCH).
		const LONG bw = mon.right - mon.left, bh = mon.bottom - mon.top;
		SetWindowPos(m_deviceWindow, HWND_NOTOPMOST, mon.left, mon.top, (int)bw, (int)bh, SWP_SHOWWINDOW | SWP_FRAMECHANGED);
		char bbuf[160];
		snprintf(bbuf, sizeof(bbuf), "%ux%u shown on the whole %ldx%ld monitor at %ld,%ld", m_pp.BackBufferWidth, m_pp.BackBufferHeight, bw, bh, mon.left, mon.top);
		Log("D3D8on11: borderless window %s", bbuf);
		TraceNote("device", "borderlesswindow", bbuf);
		return;
	}
	SetWindowPos(m_deviceWindow, HWND_TOPMOST, mon.left, mon.top, (int)m_pp.BackBufferWidth, (int)m_pp.BackBufferHeight, SWP_SHOWWINDOW | SWP_FRAMECHANGED);
	const LONG mw = mon.right - mon.left, mh = mon.bottom - mon.top;
	char buf[160];
	snprintf(buf, sizeof(buf), "%ux%u at %ld,%ld on a %ldx%ld monitor", m_pp.BackBufferWidth, m_pp.BackBufferHeight, mon.left, mon.top, mw, mh);
	Log("D3D8on11: fullscreen window %s", buf);
	TraceNote("device", "fullscreenwindow", buf);
	if ((LONG)m_pp.BackBufferWidth != mw || (LONG)m_pp.BackBufferHeight != mh)
		LogOnce("fullscreen.size", "fullscreen %ux%u differs from the monitor's %ldx%ld (the display mode could not be set); the window covers part of the monitor",
			m_pp.BackBufferWidth, m_pp.BackBufferHeight, mw, mh);
}

// M10 (found in the independent verification of M10a): D3D8's exclusive mode minimises the device window when it loses the
// focus (Alt+Tab, a click on another monitor), and the player brings the game back from the taskbar. The native fullscreen
// window is topmost (PlaceFullscreenWindow), so without this it stayed on top of the program the player had switched to.
// Checked once per present: only a change from "had the focus" to "lost it" minimises (a game started in the background is
// left alone), and getting the focus back after such a minimise places the window again.
void NativeDevice8::TrackFullscreenFocus()
{
	// Comfort options: a borderless fullscreen window stays where it is when it loses the focus, like a window
	if (m_pp.Windowed || !m_deviceWindow || GetConfig().borderless)
	{
		m_hadFocus = false;
		m_minimizedOnFocusLoss = false;
		m_modeRestoredOnFocusLoss = false;
		return;
	}
	const HWND fg = GetForegroundWindow();
	const bool focus = fg != nullptr && (fg == m_deviceWindow || fg == m_focusWindow || fg == GetAncestor(m_deviceWindow, GA_ROOT));
	if (focus)
	{
		if ((m_minimizedOnFocusLoss || m_modeRestoredOnFocusLoss) && !IsIconic(m_deviceWindow))
		{
			m_minimizedOnFocusLoss = false;
			m_modeRestoredOnFocusLoss = false;
			ApplyFullscreenMode();	// G40: the game's mode again, as D3D8 sets it when its window is activated
			PlaceFullscreenWindow();
		}
		m_hadFocus = true;
		return;
	}
	if (m_hadFocus)
	{
		m_hadFocus = false;
		if (!IsIconic(m_deviceWindow))
		{
			ShowWindow(m_deviceWindow, SW_SHOWMINNOACTIVE);
			m_minimizedOnFocusLoss = true;
			++m_focusMinimizes;
			Log("D3D8on11: the fullscreen window lost the focus at present %llu and was minimised, as D3D8 does", m_presents);
		}
		if (m_modeChanged)
		{
			RestoreDisplayMode();	// G40: the desktop's mode while another program has the focus, as with D3D8
			m_modeRestoredOnFocusLoss = true;
		}
	}
}

// -d3d11Profile <file>: one CSV row per 600 presents and one at release, with cumulative values. The CPU time per
// section in a window is the difference of two rows (tools: see tests\README.md).
void NativeDevice8::WriteProfile()
{
	const std::string& file = GetConfig().profileFile;
	if (!m_profile.enabled || file.empty())
		return;
	if (!m_profile.file)
		m_profile.file = fopen(file.c_str(), m_profile.fileStarted ? "ab" : "wb");
	FILE* f = m_profile.file;
	if (!f)
		return;
	LARGE_INTEGER freq;
	QueryPerformanceFrequency(&freq);
	const double toMs = 1000.0 / (double)freq.QuadPart;
	if (!m_profile.fileStarted)
	{
		fprintf(f, "seconds,presents,draws,vsuploads,psuploads");
		for (int s = 0; s < PROF_COUNT; ++s)
			fprintf(f, ",%s_ms,%s_calls", ProfileSectionName(s), ProfileSectionName(s));
		fprintf(f, ",vsskips,psskips,outskips,bufuploadbytes,texpoolhits");	// M10b
		fprintf(f, ",gpu_ms,gpu_frames,gpu_max_ms,gpu_disjoint,vs_invocations,gs_invocations,ps_invocations,ia_primitives,raster_primitives,vsmatuploads");
		// Phase 6 prerequisites 1 and 2: the textures' CPU copies (bytes now by pool, the managed pool's peak, dropped copies)
		fprintf(f, ",texcpu_managed_bytes,texcpu_default_bytes,texcpu_sysmem_bytes,texcpu_managed_peak_bytes,texcpu_dropped_now_bytes,"
			"texcpu_drops,texcpu_readbacks");
		fprintf(f, ",cloud_gpu_ms,cloud_gpu_passes,cloud_gpu_clouds,cloud_gpu_max_ms\r\n");	// gas2: the volumetric clouds' pass
		m_profile.fileStarted = true;
	}
	const double seconds = m_profile.first.QuadPart ? (double)(m_profile.last.QuadPart - m_profile.first.QuadPart) / (double)freq.QuadPart : 0.0;
	fprintf(f, "%.3f,%llu,%llu,%llu,%llu", seconds, m_presents, m_draws, m_profile.vsUploads, m_profile.psUploads);
	for (int s = 0; s < PROF_COUNT; ++s)
		fprintf(f, ",%.3f,%llu", (double)m_profile.ticks[s] * toMs, m_profile.calls[s]);
	fprintf(f, ",%llu,%llu,%llu,%llu,%llu", m_vsSkips, m_psSkips, m_outSkips, m_stats.bufferUploadBytes, m_texturePoolHits);
	fprintf(f, ",%.3f,%llu,%.3f,%llu,%llu,%llu,%llu,%llu,%llu,%llu", m_profile.gpuMs, m_profile.gpuFrames, m_profile.gpuMaxMs, m_profile.gpuDisjoint,
		m_profile.vsInvocations, m_profile.gsInvocations, m_profile.psInvocations, m_profile.iaPrimitives, m_profile.rasterPrimitives,
		m_profile.vsMatrixUploads);
	fprintf(f, ",%llu,%llu,%llu,%llu,%llu,%llu,%llu", m_texStats.texCpu.poolBytes[0], m_texStats.texCpu.poolBytes[1], m_texStats.texCpu.poolBytes[2],
		m_texStats.texCpuPeak.poolBytes[0], m_texStats.texCpuDroppedNow, m_texStats.texCpuDrops, m_texStats.texCpuReadbacks);
	fprintf(f, ",%.3f,%llu,%llu,%.3f\r\n", m_cloudGpuMs, m_cloudGpuSamples, m_cloudGpuClouds, m_cloudGpuMaxMs);
	fflush(f);

	// M10b (G45): frames that took 8 ms or more from present to present, with the D3D8on11 sections inside them
	if (!m_profile.slow.empty() || !m_profile.slowStarted)
	{
		if (!m_profile.slowFile)
		{
			const std::string slowFile = file + ".slow.csv";
			m_profile.slowFile = fopen(slowFile.c_str(), m_profile.slowStarted ? "ab" : "wb");
		}
		FILE* sf = m_profile.slowFile;
		if (sf)
		{
			if (!m_profile.slowStarted)
			{
				fprintf(sf, "present,frame_ms,draws");
				for (int s = 0; s < PROF_COUNT; ++s)
					fprintf(sf, ",%s_ms,%s_calls,%s_max_ms", ProfileSectionName(s), ProfileSectionName(s), ProfileSectionName(s));
				fprintf(sf, ",buf_static_bytes,buf_static_calls,buf_discard_bytes,buf_discard_calls,buf_nooverwrite_bytes,buf_nooverwrite_calls,"
					"buf_plain_bytes,buf_plain_calls,tex_bytes");
				// M10b (G46): wall time from the previous present to the frame's first BeginScene (the game's logic, input and
				// frame limiter run there), and the CPU time of the render thread and of the process's other threads
				// (driver worker, audio, ...) during the frame; a frame much longer than its render-thread CPU time waited.
				fprintf(sf, ",before_scene_ms,render_thread_cpu_ms,other_threads_cpu_ms\r\n");
				m_profile.slowStarted = true;
			}
			fwrite(m_profile.slow.data(), 1, m_profile.slow.size(), sf);
			fflush(sf);
		}
		m_profile.slow.clear();
	}
}

void NativeDevice8::CloseProfile()
{
	if (m_profile.file)
	{
		fclose(m_profile.file);
		m_profile.file = nullptr;
	}
	if (m_profile.slowFile)
	{
		fclose(m_profile.slowFile);
		m_profile.slowFile = nullptr;
	}
	if (m_warmProbeFile)
	{
		WarmProbeSummary();
		fclose(m_warmProbeFile);	// prewarm 2: <profile>.firstuse.txt
		m_warmProbeFile = nullptr;
	}
}

// M10b (-d3d11Profile, G44): the GPU time of each frame from the first command after a present to the end of the next
// present's copy (timestamp queries; it includes any idle time inside the frame, so it is an upper bound when the CPU
// is the limit), and the pipeline statistics of the frame. Read back without stalling, a few frames later.
void NativeDevice8::BeginGpuFrame()
{
	if (!m_profile.enabled || !m_device || m_lost || m_gpuTimerOpen >= 0)
		return;
	GpuTimer& t = m_gpuTimers[m_gpuTimerNext];
	if (t.pending)
		PollGpuFrames(false);
	if (t.pending)
	{
		// Not back after GPU_TIMERS frames: dropped (counted)
		t.pending = false;
		++m_profile.gpuDisjoint;
	}
	if (!t.disjoint)
	{
		D3D11_QUERY_DESC qd = {};
		qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
		m_device->CreateQuery(&qd, &t.disjoint);
		qd.Query = D3D11_QUERY_TIMESTAMP;
		m_device->CreateQuery(&qd, &t.begin);
		m_device->CreateQuery(&qd, &t.end);
		qd.Query = D3D11_QUERY_PIPELINE_STATISTICS;
		m_device->CreateQuery(&qd, &t.stats);
		if (!t.disjoint || !t.begin || !t.end || !t.stats)
			return;
	}
	m_context->Begin(t.disjoint);
	m_context->End(t.begin);
	m_context->Begin(t.stats);
	t.open = true;
	m_gpuTimerOpen = m_gpuTimerNext;
	m_gpuTimerNext = (m_gpuTimerNext + 1) % GPU_TIMERS;
}

void NativeDevice8::EndGpuFrame()
{
	if (m_gpuTimerOpen < 0)
		return;
	GpuTimer& t = m_gpuTimers[m_gpuTimerOpen];
	m_context->End(t.end);
	m_context->End(t.stats);
	m_context->End(t.disjoint);
	t.open = false;
	t.pending = true;
	m_gpuTimerOpen = -1;
}

void NativeDevice8::PollGpuFrames(bool wait)
{
	for (int i = 0; i < GPU_TIMERS; ++i)
	{
		GpuTimer& t = m_gpuTimers[i];
		if (!t.pending)
			continue;
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
		UINT64 t0 = 0, t1 = 0;
		D3D11_QUERY_DATA_PIPELINE_STATISTICS ps = {};
		const UINT flags = wait ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH;
		int spins = wait ? 1000 : 1;
		HRESULT hr = S_FALSE;
		while (spins-- > 0 && (hr = m_context->GetData(t.disjoint, &dj, sizeof(dj), flags)) == S_FALSE)
			Sleep(0);
		if (hr != S_OK || m_context->GetData(t.begin, &t0, sizeof(t0), flags) != S_OK || m_context->GetData(t.end, &t1, sizeof(t1), flags) != S_OK
			|| m_context->GetData(t.stats, &ps, sizeof(ps), flags) != S_OK)
		{
			if (wait)
			{
				t.pending = false;
				++m_profile.gpuDisjoint;
			}
			continue;
		}
		t.pending = false;
		if (dj.Disjoint || dj.Frequency == 0 || t1 < t0)
		{
			++m_profile.gpuDisjoint;
			continue;
		}
		m_gpuFrequency = dj.Frequency;	// W5/F5 chunk 3: the shadow pass's timestamps
		const double ms = (double)(t1 - t0) * 1000.0 / (double)dj.Frequency;
		m_profile.gpuMs += ms;
		if (ms > m_profile.gpuMaxMs)
			m_profile.gpuMaxMs = ms;
		++m_profile.gpuFrames;
		m_profile.vsInvocations += ps.VSInvocations;
		m_profile.gsInvocations += ps.GSInvocations;
		m_profile.psInvocations += ps.PSInvocations;
		m_profile.iaPrimitives += ps.IAPrimitives;
		m_profile.rasterPrimitives += ps.CPrimitives;
	}
}

void NativeDevice8::ReleaseGpuTimers()
{
	for (GpuTimer& t : m_gpuTimers)
	{
		SafeRelease(t.disjoint);
		SafeRelease(t.begin);
		SafeRelease(t.end);
		SafeRelease(t.stats);
		t.open = t.pending = false;
	}
	m_gpuTimerOpen = -1;
}

// At the end of each present (-d3d11Profile): a frame of 8 ms or more (present to present) is noted in the slow-frame
// file with what each D3D8on11 section took inside it; then the per-frame figures start again.
void NativeDevice8::NoteProfileFrame()
{
	LARGE_INTEGER now, freq;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&freq);
	const double toMs = 1000.0 / (double)freq.QuadPart;
	// G46: CPU time of the render thread and of the whole process in this frame. Both counters are in TSC cycles, which
	// are calibrated against QueryPerformanceCounter over the run.
	ULONG64 threadCycles = 0, processCycles = 0;
	QueryThreadCycleTime(GetCurrentThread(), &threadCycles);
	QueryProcessCycleTime(GetCurrentProcess(), &processCycles);
	const unsigned long long tsc = __rdtsc();
	if (m_profile.calTsc == 0)
	{
		m_profile.calTsc = tsc;
		m_profile.calQpc = now;
		m_profile.renderThread = GetCurrentThreadId();
	}
	if (m_profile.frameStart.QuadPart)
	{
		const double frameMs = (double)(now.QuadPart - m_profile.frameStart.QuadPart) * toMs;
		// -d3d11ProfileSlowMs: a lower threshold shows the 1-1.5 ms tail frames of uncapped runs (G46)
		const double slowMs = GetConfig().profileSlowMs > 0.0 ? GetConfig().profileSlowMs : 8.0;
		if (frameMs >= slowMs)
		{
			char buf[96];
			snprintf(buf, sizeof(buf), "%llu,%.3f,%llu", m_presents, frameMs, m_draws - m_profile.frameDraws0);
			m_profile.slow += buf;
			for (int s = 0; s < PROF_COUNT; ++s)
			{
				snprintf(buf, sizeof(buf), ",%.3f,%llu,%.3f", (double)(m_profile.ticks[s] - m_profile.frameTicks0[s]) * toMs,
					m_profile.calls[s] - m_profile.frameCalls0[s], (double)m_profile.frameMax[s] * toMs);
				m_profile.slow += buf;
			}
			for (int m = 0; m < 4; ++m)
			{
				snprintf(buf, sizeof(buf), ",%llu,%llu", m_stats.bufferUploadBytesByMode[m] - m_profile.frameBufBytes0[m],
					m_stats.bufferUploadsByMode[m] - m_profile.frameBufCalls0[m]);
				m_profile.slow += buf;
			}
			const double calMs = (double)(now.QuadPart - m_profile.calQpc.QuadPart) * toMs;
			const double cyclesPerMs = calMs > 100.0 ? (double)(tsc - m_profile.calTsc) / calMs : 0.0;
			const double beforeScene = m_profile.sceneStart.QuadPart ? (double)(m_profile.sceneStart.QuadPart - m_profile.frameStart.QuadPart) * toMs : -1.0;
			const unsigned long long thr = threadCycles - m_profile.frameThreadCycles0;
			const unsigned long long proc = processCycles - m_profile.frameProcessCycles0;
			snprintf(buf, sizeof(buf), ",%llu,%.3f,%.3f,%.3f\r\n", m_stats.textureUploadBytes - m_profile.frameTexBytes0, beforeScene,
				cyclesPerMs > 0.0 ? (double)thr / cyclesPerMs : -1.0, cyclesPerMs > 0.0 && proc >= thr ? (double)(proc - thr) / cyclesPerMs : -1.0);
			m_profile.slow += buf;
		}
	}
	m_profile.frameThreadCycles0 = threadCycles;
	m_profile.frameProcessCycles0 = processCycles;
	m_profile.sceneStart.QuadPart = 0;
	for (int m = 0; m < 4; ++m)
	{
		m_profile.frameBufBytes0[m] = m_stats.bufferUploadBytesByMode[m];
		m_profile.frameBufCalls0[m] = m_stats.bufferUploadsByMode[m];
	}
	m_profile.frameTexBytes0 = m_stats.textureUploadBytes;
	for (int s = 0; s < PROF_COUNT; ++s)
	{
		m_profile.frameTicks0[s] = m_profile.ticks[s];
		m_profile.frameCalls0[s] = m_profile.calls[s];
		m_profile.frameMax[s] = 0;
	}
	m_profile.frameDraws0 = m_draws;
	PollGpuFrames(false);
	BeginGpuFrame();
	QueryPerformanceCounter(&m_profile.frameStart);
}

// ---------------------------------------------------------------------------------------------------
// M10b: pool of the D3D11 copies of freed plain textures (G17: CreateTexture2D took 12 us, twice per frame in game)

static const size_t TEXTURE_POOL_MAX = 64;

static bool SameTextureDesc(const D3D11_TEXTURE2D_DESC& a, const D3D11_TEXTURE2D_DESC& b)
{
	return memcmp(&a, &b, sizeof(a)) == 0;
}

bool NativeDevice8::TakePooledTexture(const D3D11_TEXTURE2D_DESC& desc, ID3D11Texture2D** texture, ID3D11ShaderResourceView** srv)
{
	for (size_t i = m_texturePool.size(); i-- > 0;)
	{
		if (SameTextureDesc(m_texturePool[i].desc, desc) && !ShadowDeferredUses(m_texturePool[i].srv))
		{
			*texture = m_texturePool[i].texture;
			*srv = m_texturePool[i].srv;
			m_texturePool.erase(m_texturePool.begin() + i);
			++m_texturePoolHits;
			return true;
		}
	}
	return false;
}

bool NativeDevice8::ReturnPooledTexture(const D3D11_TEXTURE2D_DESC& desc, ID3D11Texture2D* texture, ID3D11ShaderResourceView* srv)
{
	if (!m_device || m_lost || desc.BindFlags != D3D11_BIND_SHADER_RESOURCE || desc.MiscFlags != 0 || desc.ArraySize != 1
		|| desc.Usage != D3D11_USAGE_DEFAULT || desc.Width > 512 || desc.Height > 512)
		return false;
	if (m_texturePool.size() >= TEXTURE_POOL_MAX)
	{
		SafeRelease(m_texturePool.front().srv);
		SafeRelease(m_texturePool.front().texture);
		m_texturePool.erase(m_texturePool.begin());
	}
	m_texturePool.push_back(PooledTexture{ desc, texture, srv });
	return true;
}

void NativeDevice8::ReleaseTexturePool()
{
	for (PooledTexture& p : m_texturePool)
	{
		SafeRelease(p.srv);
		SafeRelease(p.texture);
	}
	m_texturePool.clear();
}

HRESULT NativeDevice8::Present(CONST RECT* pSourceRect, CONST RECT* pDestRect, HWND hDestWindowOverride, CONST RGNDATA* pDirtyRegion)
{
	MsaaRunClose();	// G64 chunk 3
	TraceCall(M_Dev_Present);
	NotePassFrame();	// W1: a present ends the frame's pass sequence
	if (m_worldActive)
		EndWorldTarget("a Present");	// W3: WORLD left open; the world target is written to the back buffer as at WORLD's end
	if (m_lost)
	{
		// Nothing is shown until the game has called Reset (TestCooperativeLevel says D3DERR_DEVICENOTRESET).
		++m_lostPresents;
		return D3DERR_DEVICELOST;
	}
	TrackFullscreenFocus();
	if (m_phEnabled)
		PixelHistoryPresent();	// testing aid -d3d11PixelHistory
	{
		ProfileScope prof(m_profile, PROF_PRESENT_COPY);
		ID3D11Texture2D* frame = m_sceneColor;
		if (m_sampleCount > 1)
		{
			ResolveScene();
			frame = m_sceneResolved;
		}
		// M10: D3D8 applies the gamma ramp in fullscreen only; a window shows the frame as it is.
		if (m_pp.Windowed || !m_gammaActive || !ApplyGamma(frame))
			m_context->CopyResource(m_swapBuffer, frame);
		// M9: GetFrontBuffer reads the last presented frame; kept only once the game has asked for it.
		if (m_frontCopy)
			m_context->CopyResource(m_frontCopy, m_swapBuffer);
	}
	EndGpuFrame();
	HRESULT hr;
	{
		ProfileScope prof(m_profile, PROF_PRESENT);
		hr = m_swapChain->Present(m_syncInterval, m_presentFlags);
	}
	if (hr == DXGI_STATUS_OCCLUDED)
		++m_occludedPresents;
	// Flip model unbinds the swap chain's buffer; the current D3D8 targets stay bound (M9: they may be a texture).
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_presents;
	// Testing aid (-d3d11ForceDeviceLost N): present N behaves as if the GPU had been removed. Everything after that is
	// the real path: the game's Reset makes a new D3D11 device and every resource is rebuilt from its CPU copy.
	if (GetConfig().forceDeviceLost > 0 && m_presents == (unsigned long long)GetConfig().forceDeviceLost && SUCCEEDED(hr))
	{
		m_forcedLoss = true;
		hr = DXGI_ERROR_DEVICE_REMOVED;
	}
	if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
	{
		// R8: no wait on the frame latency object after a failed present (nothing was queued, it would time out).
		NoteDeviceLost(hr, "Present");
		TracePresent();
		return D3DERR_DEVICELOST;
	}
	if (m_frameLatencyWait && SUCCEEDED(hr))
	{
		// Before the game reads input and builds the next frame: at most m_frameLatency presented frames may still be
		// queued. The waitable object starts with that many slots and gets one back per frame DXGI retires; waiting after
		// each present (not before the first frame) keeps one frame of CPU/GPU overlap.
		// -d3d11LatencyWaitAtBeginScene (G46 testing aid) moves the wait to the next frame's first BeginScene.
		if (GetConfig().latencyWaitAtBeginScene)
			m_latencyWaitPending = true;
		else
			WaitFrameLatency();
	}
	if (m_profile.enabled)
	{
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		if (m_profile.frames == 0 && m_profile.first.QuadPart == 0)
			m_profile.first = now;
		else
			++m_profile.frames;
		m_profile.last = now;
		NoteProfileFrame();
		if ((m_presents % 600) == 0)
			WriteProfile();
		if ((m_presents % 6000) == 0)
			WarmProbeSummary();	// prewarm 2: <profile>.firstuse.txt
	}
	DrainDebugMessages();
	if (TraceEnabled() && (m_presents % 600) == 0)
	{
		// The trace is rewritten every 600 presents; keep the counters in it current for runs that are killed.
		TraceNote("device", "resources", StatsLine().c_str());
		NoteTextureMemory(false);	// Phase 6 prerequisite 1
		char buf[256];
		snprintf(buf, sizeof(buf), "%llu errors, %llu warnings", m_debugErrors, m_debugWarnings);
		TraceNote("device", "debuglayer.counts", buf);
		snprintf(buf, sizeof(buf), "%llu render target changes, %llu draws into render targets, %llu depth substitutions, %llu refused SetRenderTarget, "
			"%llu GPU copies, %llu GPU reads, %llu GPU writes", m_targetChanges, m_targetDraws, m_depthSubstitutions, m_targetFailures,
			m_gpuCopies, m_gpuReads, m_gpuWrites);
		TraceNote("device", "targets", buf);
	}
	TracePresent();
	if (FAILED(hr))
		LogOnce("present.failed", "IDXGISwapChain::Present failed (hr 0x%08lX); the frame was not shown", (unsigned long)hr);
	return D3D_OK;
}

HRESULT NativeDevice8::GetBackBuffer(UINT BackBuffer, D3DBACKBUFFER_TYPE Type, IDirect3DSurface8** ppBackBuffer)
{
	TraceCall(M_Dev_GetBackBuffer);
	if (!ppBackBuffer || BackBuffer != 0)
		return D3DERR_INVALIDCALL;
	m_backBuffer->AddRef();
	*ppBackBuffer = m_backBuffer;
	return D3D_OK;
}

HRESULT NativeDevice8::GetRasterStatus(D3DRASTER_STATUS* pRasterStatus)
{
	TraceCall(M_Dev_GetRasterStatus);
	if (!pRasterStatus)
		return D3DERR_INVALIDCALL;
	pRasterStatus->InVBlank = FALSE;
	pRasterStatus->ScanLine = 0;
	return D3D_OK;
}

void NativeDevice8::SetGammaRamp(DWORD Flags, CONST D3DGAMMARAMP* pRamp)
{
	TraceCall(M_Dev_SetGammaRamp);
	if (!pRamp)
		return;
	// D3D8 keeps the ramp in the display hardware and uses it only in fullscreen (a windowed device ignores it; the game
	// itself never sets it in a window, W3DDisplay::setGamma). The native renderer applies it in Present (ApplyGamma).
	// D3DSGR_CALIBRATE would run a colour calibrator if one were installed; none is, so it is ignored.
	m_gamma = *pRamp;
	m_gammaDirty = true;
	m_gammaActive = false;
	for (int i = 0; i < 256 && !m_gammaActive; ++i)
	{
		const WORD identity = (WORD)(i * 257);
		m_gammaActive = m_gamma.red[i] != identity || m_gamma.green[i] != identity || m_gamma.blue[i] != identity;
	}
	char buf[160];
	snprintf(buf, sizeof(buf), "flags 0x%lX, %s, entries 0/128/255 = %u/%u/%u (red)", (unsigned long)Flags,
		m_gammaActive ? "not the identity" : "identity", m_gamma.red[0], m_gamma.red[128], m_gamma.red[255]);
	Log("D3D8on11: SetGammaRamp %s (applied in fullscreen only, as D3D8)", buf);
	TraceNote("device", "gammaramp", buf);
}

// M10: the frame goes into the swap chain through the gamma ramp (a full-screen triangle with shaders/gamma.hlsl), instead
// of CopyResource. Only in fullscreen with a ramp that is not the identity, which is when D3D8's display hardware applies
// it. False when something could not be created (the frame is then copied without the ramp; logged once).
bool NativeDevice8::ApplyGamma(ID3D11Texture2D* frame)
{
	if (!m_gammaPS)
	{
		if (FAILED(m_device->CreateVertexShader(g_gamma_vs, sizeof(g_gamma_vs), nullptr, &m_gammaVS))
			|| FAILED(m_device->CreatePixelShader(g_gamma_ps, sizeof(g_gamma_ps), nullptr, &m_gammaPS)))
		{
			LogOnce("gamma.shaders", "the gamma ramp shaders could not be created; the ramp is not applied");
			ReleaseGamma();
			return false;
		}
	}
	if (!m_gammaRamp)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = 256;
		td.Height = 3;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R16_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_gammaRamp)) || FAILED(m_device->CreateShaderResourceView(m_gammaRamp, nullptr, &m_gammaRampSRV)))
		{
			LogOnce("gamma.ramp", "the gamma ramp texture could not be created; the ramp is not applied");
			return false;
		}
		m_gammaDirty = true;
	}
	if (m_gammaDirty)
	{
		WORD rows[3][256];
		memcpy(rows[0], m_gamma.red, sizeof(rows[0]));
		memcpy(rows[1], m_gamma.green, sizeof(rows[1]));
		memcpy(rows[2], m_gamma.blue, sizeof(rows[2]));
		m_context->UpdateSubresource(m_gammaRamp, 0, nullptr, rows, sizeof(rows[0]), 0);
		m_gammaDirty = false;
	}
	if (!m_swapRTV && FAILED(m_device->CreateRenderTargetView(m_swapBuffer, nullptr, &m_swapRTV)))
	{
		LogOnce("gamma.rtv", "no render target view of the swap chain; the gamma ramp is not applied");
		return false;
	}
	if (!m_gammaSourceSRV)
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sd.Texture2D.MipLevels = 1;
		if (FAILED(m_device->CreateShaderResourceView(frame, &sd, &m_gammaSourceSRV)))
		{
			LogOnce("gamma.srv", "no shader view of the frame; the gamma ramp is not applied");
			return false;
		}
	}
	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_pp.BackBufferWidth, (float)m_pp.BackBufferHeight, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_gammaVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_gammaPS, nullptr, 0);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	// The target goes first: without multisampling the frame is the scene target itself, still bound for drawing, and D3D11
	// binds nothing in place of a texture that is still a render target (the whole screen went black, 1.0.0).
	m_context->OMSetRenderTargets(1, &m_swapRTV, nullptr);
	ID3D11ShaderResourceView* srvs[2] = { m_gammaSourceSRV, m_gammaRampSRV };
	m_context->PSSetShaderResources(0, 2, srvs);
	m_context->Draw(3, 0);
	ID3D11ShaderResourceView* nulls[2] = {};
	m_context->PSSetShaderResources(0, 2, nulls);
	InvalidateBoundState();
	++m_gammaPresents;
	return true;
}

void NativeDevice8::ReleaseGamma()
{
	SafeRelease(m_gammaVS);
	SafeRelease(m_gammaPS);
	SafeRelease(m_gammaRampSRV);
	SafeRelease(m_gammaRamp);
	m_gammaDirty = true;
}

void NativeDevice8::GetGammaRamp(D3DGAMMARAMP* pRamp)
{
	TraceCall(M_Dev_GetGammaRamp);
	if (pRamp)
		*pRamp = m_gamma;
}

// ---------------------------------------------------------------------------------------------------
// Resources

HRESULT NativeDevice8::CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture8** ppTexture)
{
	TraceCall(M_Dev_CreateTexture);
	TraceResource("Texture", Format, Usage, Pool, Width, Height, Levels);
	FormatInfo info;
	if (!ppTexture || Width == 0 || Height == 0 || !GetFormatInfo(Format, info))
	{
		char key[48];
		snprintf(key, sizeof(key), "CreateTexture.format.%d", (int)Format);
		LogOnce(key, "CreateTexture %ux%u with format %s (%d) fails (unknown format or size 0)", Width, Height, FormatName(Format), (int)Format);
		++m_stats.textureCreateFailures;
		return D3DERR_INVALIDCALL;
	}
	if (info.bytesPerBlock && ((Width % 4) != 0 || (Height % 4) != 0))
	{
		// The real D3D8 runtime refuses this too (-d3d8on11SelfTest, DXT1 2x2: D3DERR_INVALIDCALL).
		LogOnce("CreateTexture.dxtsize", "CreateTexture %ux%u %s fails: block-compressed sizes must be multiples of 4, as in D3D8", Width, Height, FormatName(Format));
		++m_stats.textureCreateFailures;
		return D3DERR_INVALIDCALL;
	}
	// M9: render-target and depth textures exist only in the DEFAULT pool, and a depth texture needs a depth format
	if (((Usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) && Pool != D3DPOOL_DEFAULT)
		|| ((Usage & D3DUSAGE_DEPTHSTENCIL) != 0) != info.depth || ((Usage & D3DUSAGE_RENDERTARGET) && info.bytesPerBlock))
	{
		LogOnce("CreateTexture.rt.invalid", "CreateTexture with usage 0x%lX, format %s and pool %d fails, as in D3D8", (unsigned long)Usage, FormatName(Format), (int)Pool);
		++m_stats.textureCreateFailures;
		return D3DERR_INVALIDCALL;
	}
	if (Usage & ~(D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_DYNAMIC))
	{
		char key[48];
		snprintf(key, sizeof(key), "CreateTexture.usage.0x%lX", (unsigned long)Usage);
		LogOnce(key, "CreateTexture usage 0x%lX is not handled specially", (unsigned long)Usage);
	}
	*ppTexture = new Texture8(this, Width, Height, Levels, Usage, Format, Pool);
	++m_stats.texturesCreated;
	return D3D_OK;
}

HRESULT NativeDevice8::CreateVolumeTexture(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DVolumeTexture8** ppVolumeTexture)
{
	TraceCall(M_Dev_CreateVolumeTexture);
	TraceResource("VolumeTexture", Format, Usage, Pool, Width, Height, Levels);
	// Not seen in any trace (docs\D3D8_COVERAGE.md); the game treats the failure as a missing texture.
	LogOnce("CreateVolumeTexture", "CreateVolumeTexture %ux%ux%u %s is not implemented; the call fails", Width, Height, Depth, FormatName(Format));
	++m_stats.textureCreateFailures;
	if (ppVolumeTexture)
		*ppVolumeTexture = nullptr;
	return D3DERR_NOTAVAILABLE;
}

HRESULT NativeDevice8::CreateCubeTexture(UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DCubeTexture8** ppCubeTexture)
{
	TraceCall(M_Dev_CreateCubeTexture);
	TraceResource("CubeTexture", Format, Usage, Pool, EdgeLength, EdgeLength, Levels);
	FormatInfo info;
	if (!ppCubeTexture || EdgeLength == 0 || !GetFormatInfo(Format, info) || info.depth || (info.bytesPerBlock && (EdgeLength % 4) != 0))
	{
		char key[48];
		snprintf(key, sizeof(key), "CreateCubeTexture.format.%d", (int)Format);
		LogOnce(key, "CreateCubeTexture %u with format %s (%d) fails", EdgeLength, FormatName(Format), (int)Format);
		++m_stats.textureCreateFailures;
		return D3DERR_INVALIDCALL;
	}
	*ppCubeTexture = new CubeTexture8(this, EdgeLength, Levels, Usage, Format, Pool);
	++m_stats.texturesCreated;
	return D3D_OK;
}

HRESULT NativeDevice8::CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer8** ppVertexBuffer)
{
	TraceCall(M_Dev_CreateVertexBuffer);
	TraceResource("VertexBuffer", (D3DFORMAT)FVF, Usage, Pool, 1, 1, 1);
	if (!ppVertexBuffer || Length == 0)
		return D3DERR_INVALIDCALL;
	*ppVertexBuffer = new VertexBuffer8(this, Length, Usage, FVF, Pool);
	return D3D_OK;
}

HRESULT NativeDevice8::CreateIndexBuffer(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer8** ppIndexBuffer)
{
	TraceCall(M_Dev_CreateIndexBuffer);
	TraceResource("IndexBuffer", Format, Usage, Pool, 1, 1, 1);
	if (!ppIndexBuffer || Length == 0)
		return D3DERR_INVALIDCALL;
	*ppIndexBuffer = new IndexBuffer8(this, Length, Usage, Format, Pool);
	return D3D_OK;
}

HRESULT NativeDevice8::CreateImageSurface(UINT Width, UINT Height, D3DFORMAT Format, IDirect3DSurface8** ppSurface)
{
	TraceCall(M_Dev_CreateImageSurface);
	TraceResource("ImageSurface", Format, 0, D3DPOOL_SYSTEMMEM, Width, Height, 1);
	FormatInfo info;
	if (!ppSurface || Width == 0 || Height == 0 || !GetFormatInfo(Format, info))
		return D3DERR_INVALIDCALL;
	*ppSurface = new Surface8(this, nullptr, Width, Height, Format, 0, D3DPOOL_SYSTEMMEM, D3DMULTISAMPLE_NONE, true);
	return D3D_OK;
}

HRESULT NativeDevice8::BeginScene()
{
	TraceCall(M_Dev_BeginScene);
	if (m_profile.enabled && m_profile.sceneStart.QuadPart == 0)
		QueryPerformanceCounter(&m_profile.sceneStart);
	if (m_latencyWaitPending)
	{
		m_latencyWaitPending = false;
		if (m_frameLatencyWait && !m_lost)
			WaitFrameLatency();
	}
	return D3D_OK;
}

void NativeDevice8::WaitFrameLatency()
{
	ProfileScope prof(m_profile, PROF_PRESENT_WAIT);
	if (WaitForSingleObjectEx(m_frameLatencyWait, 1000, TRUE) == WAIT_TIMEOUT)
	{
		++m_frameWaitTimeouts;
		LogOnce("present.wait.timeout", "the frame latency waitable object was not signalled within 1 s (counted in the release summary)");
	}
}

HRESULT NativeDevice8::EndScene()
{
	MsaaRunClose();	// G64 chunk 3
	TraceCall(M_Dev_EndScene);
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// Fixed-function state (shadowed; consumed by the draw path, d3d8on11_draw.cpp)

HRESULT NativeDevice8::SetTransform(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX* pMatrix)
{
	TraceCall(M_Dev_SetTransform);
	if (!pMatrix)
		return D3DERR_INVALIDCALL;
	D3DMATRIX& slot = TransformSlot((DWORD)State);
	if (memcmp(&slot, pMatrix, sizeof(D3DMATRIX)) != 0)
	{
		slot = *pMatrix;
		// M10b (G17): the world matrix feeds only the per-object matrices (ApplyVertexMatrices)
		if (State == D3DTS_WORLD)
			++m_worldSerial;
		else
			TouchVertexState();
		if (State == D3DTS_PROJECTION)
			TouchPixelState();	// table fog: eye depth or z (ApplyPixelState)
	}
	return D3D_OK;
}

HRESULT NativeDevice8::GetTransform(D3DTRANSFORMSTATETYPE State, D3DMATRIX* pMatrix)
{
	TraceCall(M_Dev_GetTransform);
	if (!pMatrix)
		return D3DERR_INVALIDCALL;
	*pMatrix = Transform((DWORD)State);
	return D3D_OK;
}

HRESULT NativeDevice8::MultiplyTransform(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX* pMatrix)
{
	TraceCall(M_Dev_MultiplyTransform);
	if (!pMatrix)
		return D3DERR_INVALIDCALL;
	D3DMATRIX a;
	GetTransform(State, &a);
	D3DMATRIX r;
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			r.m[i][j] = pMatrix->m[i][0] * a.m[0][j] + pMatrix->m[i][1] * a.m[1][j] + pMatrix->m[i][2] * a.m[2][j] + pMatrix->m[i][3] * a.m[3][j];
	TransformSlot((DWORD)State) = r;
	TouchAllState();
	return D3D_OK;
}

HRESULT NativeDevice8::SetViewport(CONST D3DVIEWPORT8* pViewport)
{
	TraceCall(M_Dev_SetViewport);
	if (!pViewport)
		return D3DERR_INVALIDCALL;
	if (memcmp(&m_viewport, pViewport, sizeof(m_viewport)) != 0)
	{
		m_viewport = *pViewport;
		TouchVertexState();
	}
	return D3D_OK;
}

HRESULT NativeDevice8::GetViewport(D3DVIEWPORT8* pViewport)
{
	TraceCall(M_Dev_GetViewport);
	if (!pViewport)
		return D3DERR_INVALIDCALL;
	*pViewport = m_viewport;
	return D3D_OK;
}

HRESULT NativeDevice8::SetMaterial(CONST D3DMATERIAL8* pMaterial)
{
	TraceCall(M_Dev_SetMaterial);
	if (!pMaterial)
		return D3DERR_INVALIDCALL;
	if (memcmp(&m_material, pMaterial, sizeof(m_material)) != 0)
	{
		m_material = *pMaterial;
		TouchVertexState();
	}
	return D3D_OK;
}

HRESULT NativeDevice8::GetMaterial(D3DMATERIAL8* pMaterial)
{
	TraceCall(M_Dev_GetMaterial);
	if (!pMaterial)
		return D3DERR_INVALIDCALL;
	*pMaterial = m_material;
	return D3D_OK;
}

HRESULT NativeDevice8::SetLight(DWORD Index, CONST D3DLIGHT8* pLight)
{
	TraceCall(M_Dev_SetLight);
	if (!pLight)
		return D3DERR_INVALIDCALL;
	m_lights[Index] = *pLight;
	++m_lightSerial;
	TouchVertexState();
	return D3D_OK;
}

HRESULT NativeDevice8::GetLight(DWORD Index, D3DLIGHT8* pLight)
{
	TraceCall(M_Dev_GetLight);
	auto it = m_lights.find(Index);
	if (!pLight || it == m_lights.end())
		return D3DERR_INVALIDCALL;
	*pLight = it->second;
	return D3D_OK;
}

HRESULT NativeDevice8::LightEnable(DWORD Index, BOOL Enable)
{
	TraceCall(M_Dev_LightEnable);
	if (m_lights.find(Index) == m_lights.end())
	{
		// D3D8 creates a default directional light when an unset light is enabled.
		D3DLIGHT8 l = {};
		l.Type = D3DLIGHT_DIRECTIONAL;
		l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 1.0f;
		l.Direction.z = 1.0f;
		m_lights[Index] = l;
	}
	m_lightEnables[Index] = Enable ? TRUE : FALSE;
	++m_lightSerial;
	TouchVertexState();
	return D3D_OK;
}

HRESULT NativeDevice8::GetLightEnable(DWORD Index, BOOL* pEnable)
{
	TraceCall(M_Dev_GetLightEnable);
	auto it = m_lightEnables.find(Index);
	if (!pEnable || it == m_lightEnables.end())
		return D3DERR_INVALIDCALL;
	*pEnable = it->second;
	return D3D_OK;
}

HRESULT NativeDevice8::SetClipPlane(DWORD Index, CONST float* pPlane)
{
	TraceCall(M_Dev_SetClipPlane);
	if (!pPlane || Index >= 8)
		return D3DERR_INVALIDCALL;
	memcpy(m_clipPlanes[Index], pPlane, sizeof(m_clipPlanes[Index]));
	TouchVertexState();
	return D3D_OK;
}

HRESULT NativeDevice8::GetClipPlane(DWORD Index, float* pPlane)
{
	TraceCall(M_Dev_GetClipPlane);
	if (!pPlane || Index >= 8)
		return D3DERR_INVALIDCALL;
	memcpy(pPlane, m_clipPlanes[Index], sizeof(m_clipPlanes[Index]));
	return D3D_OK;
}

// Perf (A5): which builders read each render state (d3d8on11_draw.cpp: ApplyVertexConstants with BuildRestOfVertexConstants
// and StageWrapMask, ApplyPixelState, ApplyOutputState with SmallVisAlphaMode). A changed state touches only those; a
// state not listed here touches all three. No render state feeds the per-object matrices or the shadow caster's world
// constants (its alpha key carries ALPHAREF, ALPHAFUNC and the coordinate set), so none bumps m_worldSerial.
enum : unsigned char { RS_VS = 1, RS_PS = 2, RS_OUT = 4, RS_ALL = RS_VS | RS_PS | RS_OUT };
static const unsigned char* RenderStateTouchMasks()
{
	static unsigned char masks[256];
	static bool built = false;
	if (!built)
	{
		for (unsigned char& m : masks)
			m = RS_ALL;
		const struct { D3DRENDERSTATETYPE state; unsigned char mask; } reads[] = {
			// vertex constants
			{ D3DRS_LIGHTING, RS_VS }, { D3DRS_NORMALIZENORMALS, RS_VS }, { D3DRS_LOCALVIEWER, RS_VS }, { D3DRS_COLORVERTEX, RS_VS },
			{ D3DRS_DIFFUSEMATERIALSOURCE, RS_VS }, { D3DRS_AMBIENTMATERIALSOURCE, RS_VS }, { D3DRS_SPECULARMATERIALSOURCE, RS_VS },
			{ D3DRS_EMISSIVEMATERIALSOURCE, RS_VS }, { D3DRS_AMBIENT, RS_VS }, { D3DRS_FOGVERTEXMODE, RS_VS }, { D3DRS_RANGEFOGENABLE, RS_VS },
			{ D3DRS_CLIPPLANEENABLE, RS_VS }, { D3DRS_POINTSIZE, RS_VS }, { D3DRS_POINTSIZE_MIN, RS_VS }, { D3DRS_POINTSIZE_MAX, RS_VS },
			{ D3DRS_POINTSCALE_A, RS_VS }, { D3DRS_POINTSCALE_B, RS_VS }, { D3DRS_POINTSCALE_C, RS_VS }, { D3DRS_POINTSCALEENABLE, RS_VS },
			{ D3DRS_POINTSPRITEENABLE, RS_VS },
			{ D3DRS_WRAP0, RS_VS }, { D3DRS_WRAP1, RS_VS }, { D3DRS_WRAP2, RS_VS }, { D3DRS_WRAP3, RS_VS },
			{ D3DRS_WRAP4, RS_VS }, { D3DRS_WRAP5, RS_VS }, { D3DRS_WRAP6, RS_VS }, { D3DRS_WRAP7, RS_VS },
			// vertex constants and pixel state
			{ D3DRS_SPECULARENABLE, RS_VS | RS_PS }, { D3DRS_FOGENABLE, RS_VS | RS_PS }, { D3DRS_FOGTABLEMODE, RS_VS | RS_PS },
			{ D3DRS_FOGSTART, RS_VS | RS_PS }, { D3DRS_FOGEND, RS_VS | RS_PS }, { D3DRS_FOGDENSITY, RS_VS | RS_PS },
			// pixel state (its alpha-to-coverage mode is part of its skip key)
			{ D3DRS_TEXTUREFACTOR, RS_PS }, { D3DRS_SHADEMODE, RS_PS }, { D3DRS_FOGCOLOR, RS_PS },
			// pixel state and output state (SmallVisAlphaMode)
			{ D3DRS_ALPHATESTENABLE, RS_PS | RS_OUT }, { D3DRS_ALPHAFUNC, RS_PS | RS_OUT }, { D3DRS_ALPHAREF, RS_PS | RS_OUT },
			// output state
			{ D3DRS_SRCBLEND, RS_OUT }, { D3DRS_DESTBLEND, RS_OUT }, { D3DRS_BLENDOP, RS_OUT }, { D3DRS_COLORWRITEENABLE, RS_OUT },
			{ D3DRS_ALPHABLENDENABLE, RS_OUT }, { D3DRS_MULTISAMPLEMASK, RS_OUT }, { D3DRS_ZENABLE, RS_OUT }, { D3DRS_ZWRITEENABLE, RS_OUT },
			{ D3DRS_ZFUNC, RS_OUT }, { D3DRS_STENCILENABLE, RS_OUT }, { D3DRS_STENCILFAIL, RS_OUT }, { D3DRS_STENCILZFAIL, RS_OUT },
			{ D3DRS_STENCILPASS, RS_OUT }, { D3DRS_STENCILFUNC, RS_OUT }, { D3DRS_STENCILMASK, RS_OUT }, { D3DRS_STENCILWRITEMASK, RS_OUT },
			{ D3DRS_STENCILREF, RS_OUT }, { D3DRS_CULLMODE, RS_OUT }, { D3DRS_FILLMODE, RS_OUT }, { D3DRS_ZBIAS, RS_OUT },
		};
		for (const auto& r : reads)
			masks[(DWORD)r.state] = r.mask;
		built = true;
	}
	return masks;
}

HRESULT NativeDevice8::SetRenderState(D3DRENDERSTATETYPE State, DWORD Value)
{
	TraceCall(M_Dev_SetRenderState);
	TraceRenderState(State, Value);
	if ((DWORD)State >= 256)
		return D3DERR_INVALIDCALL;
	if (m_renderStates[State] != Value)
	{
		NoteRenderState(State, Value);
		static const unsigned char* const s_masks = RenderStateTouchMasks();
		const unsigned char mask = s_masks[(DWORD)State];
		if (mask & RS_VS)
			++m_vsSerial;
		if (mask & RS_PS)
			++m_psSerial;
		if (mask & RS_OUT)
			++m_outSerial;
	}
	m_renderStates[State] = Value;
	return D3D_OK;
}

HRESULT NativeDevice8::GetRenderState(D3DRENDERSTATETYPE State, DWORD* pValue)
{
	TraceCall(M_Dev_GetRenderState);
	if (!pValue || (DWORD)State >= 256)
		return D3DERR_INVALIDCALL;
	*pValue = m_renderStates[State];
	return D3D_OK;
}

HRESULT NativeDevice8::BeginStateBlock()
{
	TraceCall(M_Dev_BeginStateBlock);
	Unimplemented(M_Dev_BeginStateBlock);
	return D3D_OK;
}

HRESULT NativeDevice8::EndStateBlock(DWORD* pToken)
{
	TraceCall(M_Dev_EndStateBlock);
	if (pToken)
		*pToken = m_nextStateBlock++;
	return D3D_OK;
}

HRESULT NativeDevice8::ApplyStateBlock(DWORD Token)
{
	TraceCall(M_Dev_ApplyStateBlock);
	Unimplemented(M_Dev_ApplyStateBlock);
	return D3D_OK;
}

HRESULT NativeDevice8::CaptureStateBlock(DWORD Token)
{
	TraceCall(M_Dev_CaptureStateBlock);
	return D3D_OK;
}

HRESULT NativeDevice8::DeleteStateBlock(DWORD Token)
{
	TraceCall(M_Dev_DeleteStateBlock);
	return D3D_OK;
}

HRESULT NativeDevice8::CreateStateBlock(D3DSTATEBLOCKTYPE Type, DWORD* pToken)
{
	TraceCall(M_Dev_CreateStateBlock);
	Unimplemented(M_Dev_CreateStateBlock);
	if (pToken)
		*pToken = m_nextStateBlock++;
	return D3D_OK;
}

HRESULT NativeDevice8::SetClipStatus(CONST D3DCLIPSTATUS8* pClipStatus)
{
	TraceCall(M_Dev_SetClipStatus);
	if (pClipStatus)
		m_clipStatus = *pClipStatus;
	return D3D_OK;
}

HRESULT NativeDevice8::GetClipStatus(D3DCLIPSTATUS8* pClipStatus)
{
	TraceCall(M_Dev_GetClipStatus);
	if (!pClipStatus)
		return D3DERR_INVALIDCALL;
	*pClipStatus = m_clipStatus;
	return D3D_OK;
}

HRESULT NativeDevice8::GetTexture(DWORD Stage, IDirect3DBaseTexture8** ppTexture)
{
	TraceCall(M_Dev_GetTexture);
	if (!ppTexture || Stage >= 8)
		return D3DERR_INVALIDCALL;
	*ppTexture = m_textures[Stage];
	if (m_textures[Stage])
		m_textures[Stage]->AddRef();
	return D3D_OK;
}

HRESULT NativeDevice8::SetTexture(DWORD Stage, IDirect3DBaseTexture8* pTexture)
{
	TraceCall(M_Dev_SetTexture);
	if (Stage >= 8)
		return D3DERR_INVALIDCALL;
	if (pTexture)
		pTexture->AddRef();
	if (m_textures[Stage])
		m_textures[Stage]->Release();
	if (m_textures[Stage] != pTexture)
		TouchPixelState();
	m_textures[Stage] = pTexture;
	return D3D_OK;
}

HRESULT NativeDevice8::GetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD* pValue)
{
	TraceCall(M_Dev_GetTextureStageState);
	if (!pValue || Stage >= 8 || (DWORD)Type >= 32)
		return D3DERR_INVALIDCALL;
	*pValue = m_textureStageStates[Stage][Type];
	return D3D_OK;
}

HRESULT NativeDevice8::SetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value)
{
	TraceCall(M_Dev_SetTextureStageState);
	TraceTextureStageState(Stage, Type, Value);
	if (Stage >= 8 || (DWORD)Type >= 32)
		return D3DERR_INVALIDCALL;
	if (m_textureStageStates[Stage][Type] != Value)
	{
		m_textureStageStates[Stage][Type] = Value;
		TouchPixelState();
		// The vertex constants read the coordinate set and texture transform of each stage (ApplyVertexConstants)
		if (Type == D3DTSS_TEXCOORDINDEX || Type == D3DTSS_TEXTURETRANSFORMFLAGS)
			TouchVertexState();
	}
	return D3D_OK;
}

HRESULT NativeDevice8::ValidateDevice(DWORD* pNumPasses)
{
	TraceCall(M_Dev_ValidateDevice);
	if (pNumPasses)
		*pNumPasses = 1;
	return D3D_OK;
}

HRESULT NativeDevice8::GetInfo(DWORD DevInfoID, void* pDevInfoStruct, DWORD DevInfoStructSize)
{
	TraceCall(M_Dev_GetInfo);
	return S_FALSE;
}

HRESULT NativeDevice8::SetPaletteEntries(UINT PaletteNumber, CONST PALETTEENTRY* pEntries)
{
	TraceCall(M_Dev_SetPaletteEntries);
	return D3D_OK;
}

HRESULT NativeDevice8::GetPaletteEntries(UINT PaletteNumber, PALETTEENTRY* pEntries)
{
	TraceCall(M_Dev_GetPaletteEntries);
	return D3DERR_INVALIDCALL;
}

HRESULT NativeDevice8::SetCurrentTexturePalette(UINT PaletteNumber)
{
	TraceCall(M_Dev_SetCurrentTexturePalette);
	m_currentPalette = PaletteNumber;
	return D3D_OK;
}

HRESULT NativeDevice8::GetCurrentTexturePalette(UINT* PaletteNumber)
{
	TraceCall(M_Dev_GetCurrentTexturePalette);
	if (!PaletteNumber)
		return D3DERR_INVALIDCALL;
	*PaletteNumber = m_currentPalette;
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// Drawing: DrawPrimitive, DrawIndexedPrimitive, DrawPrimitiveUP and DrawIndexedPrimitiveUP are in d3d8on11_draw.cpp (M4)

HRESULT NativeDevice8::ProcessVertices(UINT SrcStartIndex, UINT DestIndex, UINT VertexCount, IDirect3DVertexBuffer8* pDestBuffer, DWORD Flags)
{
	TraceCall(M_Dev_ProcessVertices);
	Unimplemented(M_Dev_ProcessVertices);
	return D3DERR_INVALIDCALL;
}

// ---------------------------------------------------------------------------------------------------
// Shaders (handles and constants only; the legacy shader registry is M8)

static unsigned int TokenCount(const DWORD* tokens, DWORD end)
{
	unsigned int n = 0;
	while (tokens && n < 65536 && tokens[n] != end)
		++n;
	return n + 1;
}

HRESULT NativeDevice8::CreateVertexShader(CONST DWORD* pDeclaration, CONST DWORD* pFunction, DWORD* pHandle, DWORD Usage)
{
	TraceCall(M_Dev_CreateVertexShader);
	if (!pHandle || !pDeclaration)
		return D3DERR_INVALIDCALL;
	const DWORD handle = (m_nextVertexShader++ << 1) | 1;	// odd: never an FVF code
	m_vertexShaderDeclarations[handle].assign(pDeclaration, pDeclaration + TokenCount(pDeclaration, 0xFFFFFFFF));
	if (pFunction)
		m_vertexShaderFunctions[handle].assign(pFunction, pFunction + TokenCount(pFunction, 0x0000FFFF));
	*pHandle = handle;
	TraceShaderCreated(false, pFunction, pDeclaration, handle);
	NoteShaderCreated(false, handle);
	return D3D_OK;
}

HRESULT NativeDevice8::SetVertexShader(DWORD Handle)
{
	TraceCall(M_Dev_SetVertexShader);
	TraceVertexShader(Handle);
	if (m_vertexShader != Handle)
		TouchPixelState();	// table fog reads whether the vertices are pre-transformed (ApplyPixelState)
	m_vertexShader = Handle;
	return D3D_OK;
}

HRESULT NativeDevice8::GetVertexShader(DWORD* pHandle)
{
	TraceCall(M_Dev_GetVertexShader);
	if (!pHandle)
		return D3DERR_INVALIDCALL;
	*pHandle = m_vertexShader;
	return D3D_OK;
}

HRESULT NativeDevice8::DeleteVertexShader(DWORD Handle)
{
	TraceCall(M_Dev_DeleteVertexShader);
	ForgetLegacyShader(false, Handle);
	m_vertexShaderDeclarations.erase(Handle);
	m_vertexShaderFunctions.erase(Handle);
	return D3D_OK;
}

HRESULT NativeDevice8::SetVertexShaderConstant(DWORD Register, CONST void* pConstantData, DWORD ConstantCount)
{
	TraceCall(M_Dev_SetVertexShaderConstant);
	if (!pConstantData || Register + ConstantCount > 96)
		return D3DERR_INVALIDCALL;
	memcpy(m_vsConstants[Register], pConstantData, ConstantCount * 16);
	m_vsConstantsDirty = true;
	return D3D_OK;
}

HRESULT NativeDevice8::GetVertexShaderConstant(DWORD Register, void* pConstantData, DWORD ConstantCount)
{
	TraceCall(M_Dev_GetVertexShaderConstant);
	if (!pConstantData || Register + ConstantCount > 96)
		return D3DERR_INVALIDCALL;
	memcpy(pConstantData, m_vsConstants[Register], ConstantCount * 16);
	return D3D_OK;
}

static HRESULT CopyTokens(const std::map<DWORD, std::vector<DWORD>>& map, DWORD handle, void* pData, DWORD* pSizeOfData)
{
	auto it = map.find(handle);
	if (it == map.end() || !pSizeOfData)
		return D3DERR_INVALIDCALL;
	const DWORD bytes = (DWORD)(it->second.size() * sizeof(DWORD));
	if (!pData)
	{
		*pSizeOfData = bytes;
		return D3D_OK;
	}
	if (*pSizeOfData < bytes)
		return D3DERR_MOREDATA;
	memcpy(pData, it->second.data(), bytes);
	*pSizeOfData = bytes;
	return D3D_OK;
}

HRESULT NativeDevice8::GetVertexShaderDeclaration(DWORD Handle, void* pData, DWORD* pSizeOfData)
{
	TraceCall(M_Dev_GetVertexShaderDeclaration);
	return CopyTokens(m_vertexShaderDeclarations, Handle, pData, pSizeOfData);
}

HRESULT NativeDevice8::GetVertexShaderFunction(DWORD Handle, void* pData, DWORD* pSizeOfData)
{
	TraceCall(M_Dev_GetVertexShaderFunction);
	return CopyTokens(m_vertexShaderFunctions, Handle, pData, pSizeOfData);
}

HRESULT NativeDevice8::SetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer8* pStreamData, UINT Stride)
{
	TraceCall(M_Dev_SetStreamSource);
	if (StreamNumber >= 16)
		return D3DERR_INVALIDCALL;
	if (pStreamData)
		pStreamData->AddRef();
	if (m_streams[StreamNumber])
		m_streams[StreamNumber]->Release();
	m_streams[StreamNumber] = pStreamData;
	m_streamStrides[StreamNumber] = Stride;
	return D3D_OK;
}

HRESULT NativeDevice8::GetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer8** ppStreamData, UINT* pStride)
{
	TraceCall(M_Dev_GetStreamSource);
	if (StreamNumber >= 16 || !ppStreamData || !pStride)
		return D3DERR_INVALIDCALL;
	*ppStreamData = m_streams[StreamNumber];
	if (*ppStreamData)
		(*ppStreamData)->AddRef();
	*pStride = m_streamStrides[StreamNumber];
	return D3D_OK;
}

HRESULT NativeDevice8::SetIndices(IDirect3DIndexBuffer8* pIndexData, UINT BaseVertexIndex)
{
	TraceCall(M_Dev_SetIndices);
	if (pIndexData)
		pIndexData->AddRef();
	if (m_indices)
		m_indices->Release();
	m_indices = pIndexData;
	m_baseVertexIndex = BaseVertexIndex;
	return D3D_OK;
}

HRESULT NativeDevice8::GetIndices(IDirect3DIndexBuffer8** ppIndexData, UINT* pBaseVertexIndex)
{
	TraceCall(M_Dev_GetIndices);
	if (!ppIndexData || !pBaseVertexIndex)
		return D3DERR_INVALIDCALL;
	*ppIndexData = m_indices;
	if (m_indices)
		m_indices->AddRef();
	*pBaseVertexIndex = m_baseVertexIndex;
	return D3D_OK;
}

HRESULT NativeDevice8::CreatePixelShader(CONST DWORD* pFunction, DWORD* pHandle)
{
	TraceCall(M_Dev_CreatePixelShader);
	if (!pFunction || !pHandle)
		return D3DERR_INVALIDCALL;
	const DWORD handle = m_nextPixelShader++;
	m_pixelShaderFunctions[handle].assign(pFunction, pFunction + TokenCount(pFunction, 0x0000FFFF));
	*pHandle = handle;
	TraceShaderCreated(true, pFunction, nullptr, handle);
	NoteShaderCreated(true, handle);
	return D3D_OK;
}

HRESULT NativeDevice8::SetPixelShader(DWORD Handle)
{
	TraceCall(M_Dev_SetPixelShader);
	TracePixelShader(Handle);
	m_pixelShader = Handle;
	return D3D_OK;
}

HRESULT NativeDevice8::GetPixelShader(DWORD* pHandle)
{
	TraceCall(M_Dev_GetPixelShader);
	if (!pHandle)
		return D3DERR_INVALIDCALL;
	*pHandle = m_pixelShader;
	return D3D_OK;
}

HRESULT NativeDevice8::DeletePixelShader(DWORD Handle)
{
	TraceCall(M_Dev_DeletePixelShader);
	ForgetLegacyShader(true, Handle);
	m_pixelShaderFunctions.erase(Handle);
	return D3D_OK;
}

HRESULT NativeDevice8::SetPixelShaderConstant(DWORD Register, CONST void* pConstantData, DWORD ConstantCount)
{
	TraceCall(M_Dev_SetPixelShaderConstant);
	if (!pConstantData || Register + ConstantCount > 8)
		return D3DERR_INVALIDCALL;
	memcpy(m_psConstants[Register], pConstantData, ConstantCount * 16);
	m_psConstantsDirty = true;
	return D3D_OK;
}

HRESULT NativeDevice8::GetPixelShaderConstant(DWORD Register, void* pConstantData, DWORD ConstantCount)
{
	TraceCall(M_Dev_GetPixelShaderConstant);
	if (!pConstantData || Register + ConstantCount > 8)
		return D3DERR_INVALIDCALL;
	memcpy(pConstantData, m_psConstants[Register], ConstantCount * 16);
	return D3D_OK;
}

HRESULT NativeDevice8::GetPixelShaderFunction(DWORD Handle, void* pData, DWORD* pSizeOfData)
{
	TraceCall(M_Dev_GetPixelShaderFunction);
	return CopyTokens(m_pixelShaderFunctions, Handle, pData, pSizeOfData);
}

HRESULT NativeDevice8::DrawRectPatch(UINT Handle, CONST float* pNumSegs, CONST D3DRECTPATCH_INFO* pRectPatchInfo)
{
	TraceCall(M_Dev_DrawRectPatch);
	Unimplemented(M_Dev_DrawRectPatch);
	return D3DERR_INVALIDCALL;
}

HRESULT NativeDevice8::DrawTriPatch(UINT Handle, CONST float* pNumSegs, CONST D3DTRIPATCH_INFO* pTriPatchInfo)
{
	TraceCall(M_Dev_DrawTriPatch);
	Unimplemented(M_Dev_DrawTriPatch);
	return D3DERR_INVALIDCALL;
}

HRESULT NativeDevice8::DeletePatch(UINT Handle)
{
	TraceCall(M_Dev_DeletePatch);
	return D3D_OK;
}

} // namespace d3d8on11
