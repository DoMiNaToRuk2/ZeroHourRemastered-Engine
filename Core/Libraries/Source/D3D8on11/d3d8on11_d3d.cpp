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

// D3D8on11 native renderer: IDirect3D8 on DXGI. Adapters are DXGI outputs in DXGI order (the output that
// holds the primary display comes first, like D3D8's adapter 0). Identifiers and display modes are read
// live; caps and format support come from the caps oracle.

#include "D3D8on11.h"
#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include <algorithm>
#include <dxgi1_6.h>
#include <string.h>

namespace d3d8on11
{

template <typename T>
static void SafeReleaseCom(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

NativeDirect3D8::NativeDirect3D8(HMODULE d3d11, HMODULE dxgi, IDXGIFactory1* factory)
	: m_d3d11(d3d11)
	, m_dxgi(dxgi)
	, m_factory(factory)
{
}

NativeDirect3D8::~NativeDirect3D8()
{
	for (AdapterOutput& a : m_adapters)
	{
		if (a.output)
			a.output->Release();
		if (a.adapter)
			a.adapter->Release();
	}
	SafeReleaseCom(m_renderAdapter);
	if (m_factory)
		m_factory->Release();
	// d3d11.dll / dxgi.dll stay loaded: D3D11 objects may still be released after this interface.
}

bool NativeDirect3D8::Init()
{
	m_oracle.Load(GetConfig().oracleFile.c_str());

	// G25: without tearing support a windowed flip-model swap chain is paced to the display refresh by DWM, while
	// D3D8's windowed (blt) presents never wait for it.
	IDXGIFactory5* factory5 = nullptr;
	if (SUCCEEDED(m_factory->QueryInterface(__uuidof(IDXGIFactory5), (void**)&factory5)))
	{
		BOOL allow = FALSE;
		if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow))))
			m_tearingSupported = allow != FALSE;
		factory5->Release();
	}
	Log("D3D8on11: DXGI tearing support: %s", m_tearingSupported ? "yes" : "no");
	TraceNote("device", "tearing", m_tearingSupported ? "supported" : "not supported");

	IDXGIAdapter1* adapter = nullptr;
	for (UINT a = 0; m_factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a)
	{
		DXGI_ADAPTER_DESC1 desc;
		adapter->GetDesc1(&desc);
		if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
		{
			adapter->Release();
			continue;
		}
		LARGE_INTEGER umd = {};
		adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd);
		IDXGIOutput* output = nullptr;
		for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o)
		{
			AdapterOutput ao;
			ao.adapter = adapter;
			adapter->AddRef();
			ao.output = output;
			ao.adapterDesc = desc;
			ao.umdVersion = umd;
			output->GetDesc(&ao.outputDesc);

			UINT count = 0;
			output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, nullptr);
			std::vector<DXGI_MODE_DESC> modes(count);
			if (count)
				output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, modes.data());
			for (const DXGI_MODE_DESC& m : modes)
			{
				if (m.Scaling == DXGI_MODE_SCALING_CENTERED || m.Scaling == DXGI_MODE_SCALING_STRETCHED)
					continue;
				D3DDISPLAYMODE dm;
				dm.Width = m.Width;
				dm.Height = m.Height;
				dm.RefreshRate = m.RefreshRate.Denominator ? (m.RefreshRate.Numerator + m.RefreshRate.Denominator / 2) / m.RefreshRate.Denominator : 0;
				dm.Format = D3DFMT_X8R8G8B8;
				const bool dup = std::any_of(ao.modes.begin(), ao.modes.end(), [&](const D3DDISPLAYMODE& x)
					{ return x.Width == dm.Width && x.Height == dm.Height && x.RefreshRate == dm.RefreshRate; });
				if (!dup)
					ao.modes.push_back(dm);
			}
			m_adapters.push_back(ao);
		}
		adapter->Release();
	}
	Log("D3D8on11: %u adapter outputs", (unsigned)m_adapters.size());
	if (m_adapters.empty())
	{
		Fail("no DXGI adapter with a display output");
		return false;
	}

	if (!ChooseRenderAdapter())
		return false;
	return ProbeRenderDevice();
}

static void AdapterName(const DXGI_ADAPTER_DESC1& desc, char* name, int size)
{
	WideCharToMultiByte(CP_ACP, 0, desc.Description, -1, name, size, nullptr, nullptr);
}

// M10 GPU selection. Every D3D8 adapter (one per display output, primary first, like D3D8) renders on one GPU:
// - by default the high-performance GPU (IDXGIFactory6::EnumAdapterByGpuPreference), so a PC with an integrated and a
//   discrete GPU renders on the discrete one even when a monitor hangs off the integrated one (DXGI presents across
//   adapters). On a PC whose primary display is on the discrete GPU (this one: RTX 4090, plus the CPU's Radeon) that is
//   the same GPU D3D8 uses (the primary display's adapter). Without IDXGIFactory6 (before Windows 10 1803): the GPU of
//   the primary display, as D3D8.
// - -d3d11Adapter <n>: DXGI adapter n (EnumAdapters1 order), -d3d11Warp: the WARP software rasteriser (testing aids).
// The adapter identifier the game reads (W3DShaderManager::getChipset, the release log) is this GPU's.
bool NativeDirect3D8::ChooseRenderAdapter()
{
	IDXGIAdapter1* chosen = nullptr;
	const char* how = "";
	if (GetConfig().warp)
	{
		IDXGIFactory4* factory4 = nullptr;
		if (SUCCEEDED(m_factory->QueryInterface(__uuidof(IDXGIFactory4), (void**)&factory4)))
		{
			factory4->EnumWarpAdapter(__uuidof(IDXGIAdapter1), (void**)&chosen);
			factory4->Release();
		}
		how = "WARP (-d3d11Warp)";
	}
	else if (GetConfig().adapterIndex >= 0)
	{
		if (m_factory->EnumAdapters1((UINT)GetConfig().adapterIndex, &chosen) == DXGI_ERROR_NOT_FOUND)
			chosen = nullptr;
		how = "-d3d11Adapter";
	}
	else
	{
		IDXGIFactory6* factory6 = nullptr;
		if (SUCCEEDED(m_factory->QueryInterface(__uuidof(IDXGIFactory6), (void**)&factory6)))
		{
			IDXGIAdapter1* a = nullptr;
			for (UINT i = 0; factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), (void**)&a) != DXGI_ERROR_NOT_FOUND; ++i)
			{
				DXGI_ADAPTER_DESC1 desc;
				a->GetDesc1(&desc);
				if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
				{
					chosen = a;
					break;
				}
				a->Release();
			}
			factory6->Release();
			how = "the high-performance GPU (IDXGIFactory6::EnumAdapterByGpuPreference)";
		}
		if (!chosen)
		{
			chosen = m_adapters[0].adapter;
			chosen->AddRef();
			how = "the GPU of the primary display";
		}
	}
	if (!chosen)
	{
		Fail("the requested render adapter (%s) does not exist", how);
		return false;
	}
	m_renderAdapter = chosen;
	m_renderAdapter->GetDesc1(&m_renderDesc);
	m_renderAdapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &m_renderUmd);

	char name[128];
	AdapterName(m_renderDesc, name, sizeof(name));
	char buf[384];
	snprintf(buf, sizeof(buf), "%s (vendor 0x%04X, device 0x%04X, %u MB dedicated video memory), chosen as %s; D3D8 adapters (display outputs): %u",
		name, m_renderDesc.VendorId, m_renderDesc.DeviceId, (unsigned)(m_renderDesc.DedicatedVideoMemory >> 20), how, (unsigned)m_adapters.size());
	Log("D3D8on11: render adapter %s", buf);
	TraceNote("device", "adapter", buf);
	for (size_t i = 0; i < m_adapters.size(); ++i)
	{
		char out[128], gpu[128];
		WideCharToMultiByte(CP_ACP, 0, m_adapters[i].outputDesc.DeviceName, -1, out, sizeof(out), nullptr, nullptr);
		AdapterName(m_adapters[i].adapterDesc, gpu, sizeof(gpu));
		Log("D3D8on11: D3D8 adapter %u = output %s of %s", (unsigned)i, out, gpu);
	}
	return true;
}

// Automatic DX8 fallback: find out now, before the game sees this IDirect3D8, whether a feature level 11_0 device can be
// made on the render adapter, and read what it supports for the caps that depend on the GPU (MSAA sample counts, the
// gamma-correct resolve). The probe device is released again; CreateDevice makes the real one.
bool NativeDirect3D8::ProbeRenderDevice()
{
	typedef HRESULT(WINAPI * CreateFn)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
		ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
	CreateFn create = (CreateFn)GetProcAddress(m_d3d11, "D3D11CreateDevice");
	if (!create)
	{
		Fail("d3d11.dll has no D3D11CreateDevice");
		return false;
	}
	char name[128];
	AdapterName(m_renderDesc, name, sizeof(name));
	const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
		D3D_FEATURE_LEVEL_9_3, D3D_FEATURE_LEVEL_9_2, D3D_FEATURE_LEVEL_9_1 };
	D3D_FEATURE_LEVEL got = (D3D_FEATURE_LEVEL)0;
	ID3D11Device* device = nullptr;
	HRESULT hr = create(m_renderAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
		(UINT)(sizeof(levels) / sizeof(levels[0])), D3D11_SDK_VERSION, &device, &got, nullptr);
	if (ForceFail("featurelevel"))
	{
		got = D3D_FEATURE_LEVEL_10_1;
		Log("D3D8on11: -d3d11ForceFail featurelevel: the adapter is treated as feature level 10_1");
	}
	if (FAILED(hr) || !device)
	{
		SafeReleaseCom(device);
		Fail("no Direct3D 11 device can be created on %s (D3D11CreateDevice hr 0x%08lX)", name, (unsigned long)hr);
		return false;
	}
	if (got < D3D_FEATURE_LEVEL_11_0)
	{
		device->Release();
		Fail("%s supports Direct3D feature level %u_%u; the native renderer needs 11_0", name, ((unsigned)got >> 12) & 0xF, ((unsigned)got >> 8) & 0xF);
		return false;
	}
	// MSAA: CheckDeviceMultiSampleType reports a sample count only when the caps oracle (this PC's D3D8) and this GPU's
	// D3D11 device both have it for the back buffer and the depth buffer, so on another GPU the game turns MSAA down
	// itself instead of the native device quietly drawing single-sampled.
	char samples[96] = "";
	for (UINT n = 2; n <= 16; ++n)
	{
		UINT q = 0;
		m_colorSamples[n] = SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, n, &q)) && q > 0;
		q = 0;
		m_depthSamples[n] = SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, n, &q)) && q > 0;
		if (m_colorSamples[n] && m_depthSamples[n])
		{
			char one[8];
			snprintf(one, sizeof(one), "%s%u", samples[0] ? "," : "", n);
			strncat(samples, one, sizeof(samples) - strlen(samples) - 1);
		}
	}
	UINT support = 0;
	m_srgbResolve = SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, &support)) && (support & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE) != 0;
	device->Release();
	Log("D3D8on11: %s: feature level %u_%u, MSAA sample counts %s, gamma-correct (sRGB) resolve %s", name, ((unsigned)got >> 12) & 0xF,
		((unsigned)got >> 8) & 0xF, samples[0] ? samples : "none", m_srgbResolve ? "yes" : "no (linear resolve)");
	return true;
}

bool NativeDirect3D8::DeviceSupportsSamples(D3DFORMAT format, D3DMULTISAMPLE_TYPE type) const
{
	if (type < D3DMULTISAMPLE_2_SAMPLES)
		return true;
	if ((UINT)type > 16)
		return false;
	FormatInfo info;
	const bool depth = GetFormatInfo(format, info) && info.depth;
	return depth ? m_depthSamples[type] : m_colorSamples[type];
}
HRESULT NativeDirect3D8::QueryInterface(REFIID riid, void** ppvObj)
{
	if (!ppvObj)
		return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3D8)
	{
		*ppvObj = static_cast<IDirect3D8*>(this);
		AddRef();
		return S_OK;
	}
	*ppvObj = nullptr;
	return E_NOINTERFACE;
}

ULONG NativeDirect3D8::AddRef()
{
	return (ULONG)InterlockedIncrement(&m_ref);
}

ULONG NativeDirect3D8::Release()
{
	const LONG count = InterlockedDecrement(&m_ref);
	if (count == 0)
	{
		TraceFlush();
		delete this;
	}
	return (ULONG)count;
}

UINT NativeDirect3D8::GetAdapterCount()
{
	TraceCall(M_D3D_GetAdapterCount);
	return (UINT)m_adapters.size();
}

HRESULT NativeDirect3D8::GetAdapterIdentifier(UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER8* pIdentifier)
{
	TraceCall(M_D3D_GetAdapterIdentifier);
	const AdapterOutput* a = this->Adapter(Adapter);
	if (!a || !pIdentifier)
		return D3DERR_INVALIDCALL;
	memset(pIdentifier, 0, sizeof(*pIdentifier));
	strcpy(pIdentifier->Driver, "d3d8on11");
	// M10: the GPU that renders (ChooseRenderAdapter), which is what the game's chipset detection should see.
	const DXGI_ADAPTER_DESC1& d = m_renderDesc;
	WideCharToMultiByte(CP_ACP, 0, d.Description, -1, pIdentifier->Description, MAX_DEVICE_IDENTIFIER_STRING, nullptr, nullptr);
	pIdentifier->DriverVersion = m_renderUmd;
	pIdentifier->VendorId = d.VendorId;
	pIdentifier->DeviceId = d.DeviceId;
	pIdentifier->SubSysId = d.SubSysId;
	pIdentifier->Revision = d.Revision;
	memcpy(&pIdentifier->DeviceIdentifier, &d.AdapterLuid, sizeof(d.AdapterLuid));
	pIdentifier->WHQLLevel = 1;
	return D3D_OK;
}

UINT NativeDirect3D8::GetAdapterModeCount(UINT Adapter)
{
	TraceCall(M_D3D_GetAdapterModeCount);
	const AdapterOutput* a = this->Adapter(Adapter);
	return a ? (UINT)a->modes.size() : 0;
}

HRESULT NativeDirect3D8::EnumAdapterModes(UINT Adapter, UINT Mode, D3DDISPLAYMODE* pMode)
{
	TraceCall(M_D3D_EnumAdapterModes);
	const AdapterOutput* a = this->Adapter(Adapter);
	if (!a || !pMode || Mode >= a->modes.size())
		return D3DERR_INVALIDCALL;
	*pMode = a->modes[Mode];
	return D3D_OK;
}

HRESULT NativeDirect3D8::GetAdapterDisplayMode(UINT Adapter, D3DDISPLAYMODE* pMode)
{
	TraceCall(M_D3D_GetAdapterDisplayMode);
	if (Adapter >= m_adapters.size() || !pMode)
		return D3DERR_INVALIDCALL;
	AdapterOutput& a = m_adapters[Adapter];
	// W3b (G56): D3DX's surface loads ask for the display mode several times a frame (the radar and the 2D layer), and
	// EnumDisplaySettings is a system call (2% of the main thread at 2,400 FPS). The answer is kept for a quarter of a second,
	// and asked again at once after the device changes the display mode itself (InvalidateDisplayModes).
	const ULONGLONG now = GetTickCount64();
	if (!a.cachedModeValid || now - a.cachedModeTick >= kDisplayModeCacheMs)
	{
		DEVMODEW dm = {};
		dm.dmSize = sizeof(dm);
		if (!EnumDisplaySettingsW(a.outputDesc.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
		{
			a.cachedModeValid = false;
			return D3DERR_INVALIDCALL;
		}
		a.cachedMode.Width = dm.dmPelsWidth;
		a.cachedMode.Height = dm.dmPelsHeight;
		a.cachedMode.RefreshRate = dm.dmDisplayFrequency;
		a.cachedMode.Format = D3DFMT_X8R8G8B8;
		a.cachedModeTick = now;
		a.cachedModeValid = true;
	}
	*pMode = a.cachedMode;
	return D3D_OK;
}

void NativeDirect3D8::InvalidateDisplayModes()
{
	for (AdapterOutput& a : m_adapters)
		a.cachedModeValid = false;
}

HRESULT NativeDirect3D8::CheckDeviceType(UINT Adapter, D3DDEVTYPE CheckType, D3DFORMAT DisplayFormat, D3DFORMAT BackBufferFormat, BOOL Windowed)
{
	TraceCall(M_D3D_CheckDeviceType);
	if (!this->Adapter(Adapter) || CheckType != D3DDEVTYPE_HAL)
		return D3DERR_NOTAVAILABLE;
	return m_oracle.CheckDeviceType(BackBufferFormat, Windowed) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT NativeDirect3D8::CheckDeviceFormat(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat)
{
	TraceCall(M_D3D_CheckDeviceFormat);
	if (!this->Adapter(Adapter) || DeviceType != D3DDEVTYPE_HAL)
		return D3DERR_NOTAVAILABLE;
	return m_oracle.CheckFormat(CheckFormat, RType, Usage) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT NativeDirect3D8::CheckDeviceMultiSampleType(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType)
{
	TraceCall(M_D3D_CheckDeviceMultiSampleType);
	if (!this->Adapter(Adapter) || DeviceType != D3DDEVTYPE_HAL)
		return D3DERR_NOTAVAILABLE;
	return (m_oracle.CheckMultiSample(SurfaceFormat, Windowed, MultiSampleType) && DeviceSupportsSamples(SurfaceFormat, MultiSampleType)) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT NativeDirect3D8::CheckDepthStencilMatch(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat)
{
	TraceCall(M_D3D_CheckDepthStencilMatch);
	if (!this->Adapter(Adapter) || DeviceType != D3DDEVTYPE_HAL)
		return D3DERR_NOTAVAILABLE;
	return m_oracle.CheckDepthMatch(RenderTargetFormat, DepthStencilFormat) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT NativeDirect3D8::GetDeviceCaps(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS8* pCaps)
{
	TraceCall(M_D3D_GetDeviceCaps);
	if (!this->Adapter(Adapter) || !pCaps)
		return D3DERR_INVALIDCALL;
	*pCaps = m_oracle.Caps();
	pCaps->AdapterOrdinal = Adapter;
	pCaps->DeviceType = DeviceType;
	return D3D_OK;
}

HMONITOR NativeDirect3D8::GetAdapterMonitor(UINT Adapter)
{
	TraceCall(M_D3D_GetAdapterMonitor);
	const AdapterOutput* a = this->Adapter(Adapter);
	return a ? a->outputDesc.Monitor : nullptr;
}

HRESULT NativeDirect3D8::CreateD3D11Device(UINT adapter, ID3D11Device** ppDevice, ID3D11DeviceContext** ppContext)
{
	*ppDevice = nullptr;
	*ppContext = nullptr;
	if (!this->Adapter(adapter) || !m_renderAdapter)
		return D3DERR_INVALIDCALL;
	typedef HRESULT(WINAPI * CreateFn)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
		ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
	CreateFn create = (CreateFn)GetProcAddress(m_d3d11, "D3D11CreateDevice");
	if (!create)
		return D3DERR_NOTAVAILABLE;

	const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0 };
	UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED;
	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;
	D3D_FEATURE_LEVEL got;
	HRESULT hr = E_FAIL;
	if (GetConfig().debugLayer)
	{
		hr = create(m_renderAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags | D3D11_CREATE_DEVICE_DEBUG, levels, 1, D3D11_SDK_VERSION, &device, &got, &context);
		if (FAILED(hr))
			Log("D3D8on11: debug layer not available (hr 0x%08lX), creating the device without it", (unsigned long)hr);
	}
	if (!device)
		hr = create(m_renderAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 1, D3D11_SDK_VERSION, &device, &got, &context);
	if (ForceFail("device"))
	{
		SafeReleaseCom(context);
		SafeReleaseCom(device);
		hr = DXGI_ERROR_UNSUPPORTED;
		Log("D3D8on11: -d3d11ForceFail device: D3D11CreateDevice is treated as failed");
	}
	if (FAILED(hr) || !device)
	{
		SafeReleaseCom(context);
		SafeReleaseCom(device);
		Fail("D3D11CreateDevice failed (hr 0x%08lX)", (unsigned long)hr);
		return FAILED(hr) ? hr : E_FAIL;
	}
	*ppDevice = device;
	*ppContext = context;
	return S_OK;
}

HRESULT NativeDirect3D8::CreateDevice(UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DDevice8** ppReturnedDeviceInterface)
{
	TraceCall(M_D3D_CreateDevice);
	if (!ppReturnedDeviceInterface || !pPresentationParameters || DeviceType != D3DDEVTYPE_HAL)
		return D3DERR_INVALIDCALL;
	*ppReturnedDeviceInterface = nullptr;
	if (!this->Adapter(Adapter))
		return D3DERR_INVALIDCALL;

	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;
	HRESULT hr = CreateD3D11Device(Adapter, &device, &context);
	if (FAILED(hr))
		return D3DERR_NOTAVAILABLE;

	NativeDevice8* dev = new NativeDevice8(this, Adapter, hFocusWindow, BehaviorFlags);
	hr = dev->Init(device, context, *pPresentationParameters);
	device->Release();
	context->Release();
	if (FAILED(hr))
	{
		dev->Release();
		return hr;
	}
	*ppReturnedDeviceInterface = dev;
	return D3D_OK;
}
} // namespace d3d8on11

IDirect3D8* WINAPI D3D8on11_CreateNative(UINT sdkVersion)
{
	using namespace d3d8on11;
	if (ForceFail("create"))
	{
		Fail("Direct3DCreate8 failed (forced by -d3d11ForceFail create, as if d3d11.dll were missing)");
		return nullptr;
	}
	HMODULE d3d11 = LoadLibraryExA("d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	HMODULE dxgi = LoadLibraryExA("dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!d3d11 || !dxgi)
	{
		Fail("d3d11.dll or dxgi.dll not found");
		return nullptr;
	}
	typedef HRESULT(WINAPI * FactoryFn)(REFIID, void**);
	FactoryFn createFactory = (FactoryFn)GetProcAddress(dxgi, "CreateDXGIFactory1");
	IDXGIFactory1* factory = nullptr;
	if (!createFactory || FAILED(createFactory(__uuidof(IDXGIFactory1), (void**)&factory)))
	{
		Fail("CreateDXGIFactory1 failed");
		return nullptr;
	}
	NativeDirect3D8* d3d = new NativeDirect3D8(d3d11, dxgi, factory);
	if (!d3d->Init())
	{
		d3d->Release();
		return nullptr;
	}
	TraceNote("device", "renderer", "d3d11native");
	return d3d;
}
