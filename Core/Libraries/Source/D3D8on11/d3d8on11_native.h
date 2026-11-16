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

// D3D8on11 native renderer (-renderer d3d11native), milestone M2 skeleton:
// IDirect3D8 on DXGI with the caps oracle, IDirect3DDevice8 on a D3D11 device with a flip-model swap chain,
// an internal scene colour target (with the game's MSAA) and a D24S8 depth buffer, Clear / Present / Reset.
// Resources are CPU-side only (lockable memory, CopyRects, UpdateTexture) so the game and D3DX8 run;
// GPU upload (M3) and drawing (M4 onwards) are not implemented yet: draws are counted and skipped.

#pragma once

#include <d3d8.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include <map>
#include <string>
#include <vector>

namespace d3d8on11
{

class NativeDirect3D8;
class NativeDevice8;

// ---------------------------------------------------------------------------------------------------
// Formats

struct FormatInfo
{
	unsigned int bytesPerPixel;	///< 0 for block-compressed formats
	unsigned int bytesPerBlock;	///< DXT: 8 or 16, else 0
	bool depth;
};
bool GetFormatInfo(D3DFORMAT format, FormatInfo& info);
unsigned int RowPitch(D3DFORMAT format, unsigned int width);	///< bytes per row (per block row for DXT)
unsigned int RowCount(D3DFORMAT format, unsigned int height);	///< rows (block rows for DXT)

// ---------------------------------------------------------------------------------------------------
// Caps oracle (recorded from the real D3D8 device, see tools\caps-oracle-to-inl.ps1)

class CapsOracle
{
public:
	void Load(const char* overrideFile);
	const D3DCAPS8& Caps() const { return m_caps; }
	UINT AvailableTextureMem() const { return m_textureMem; }
	bool CheckFormat(D3DFORMAT format, D3DRESOURCETYPE type, DWORD usage) const;
	bool CheckMultiSample(D3DFORMAT format, BOOL windowed, D3DMULTISAMPLE_TYPE type) const;
	bool CheckDepthMatch(D3DFORMAT rt, D3DFORMAT ds) const;
	bool CheckDeviceType(D3DFORMAT backBuffer, BOOL windowed) const;

private:
	void Set(const std::string& key, const std::string& value);
	D3DCAPS8 m_caps = {};
	UINT m_textureMem = 0;
	std::map<std::string, std::string> m_values;
};

// ---------------------------------------------------------------------------------------------------
// Resources (CPU side)

class Surface8;

class Texture8 final : public IDirect3DTexture8
{
public:
	Texture8(NativeDevice8* device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool);

	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override;
	STDMETHOD_(ULONG, AddRef)() override;
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetDevice)(IDirect3DDevice8** ppDevice) override;
	STDMETHOD(SetPrivateData)(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) override { return D3DERR_INVALIDCALL; }
	STDMETHOD(GetPrivateData)(REFGUID refguid, void* pData, DWORD* pSizeOfData) override { return D3DERR_NOTFOUND; }
	STDMETHOD(FreePrivateData)(REFGUID refguid) override { return D3DERR_NOTFOUND; }
	STDMETHOD_(DWORD, SetPriority)(DWORD PriorityNew) override { DWORD old = m_priority; m_priority = PriorityNew; return old; }
	STDMETHOD_(DWORD, GetPriority)() override { return m_priority; }
	STDMETHOD_(void, PreLoad)() override {}
	STDMETHOD_(D3DRESOURCETYPE, GetType)() override { return D3DRTYPE_TEXTURE; }
	STDMETHOD_(DWORD, SetLOD)(DWORD LODNew) override { DWORD old = m_lod; m_lod = LODNew; return old; }
	STDMETHOD_(DWORD, GetLOD)() override { return m_lod; }
	STDMETHOD_(DWORD, GetLevelCount)() override { return (DWORD)m_levels.size(); }
	STDMETHOD(GetLevelDesc)(UINT Level, D3DSURFACE_DESC* pDesc) override;
	STDMETHOD(GetSurfaceLevel)(UINT Level, IDirect3DSurface8** ppSurfaceLevel) override;
	STDMETHOD(LockRect)(UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) override;
	STDMETHOD(UnlockRect)(UINT Level) override;
	STDMETHOD(AddDirtyRect)(CONST RECT* pDirtyRect) override { return D3D_OK; }

	Surface8* Level(UINT level) { return level < m_levels.size() ? m_levels[level] : nullptr; }
	NativeDevice8* Device() const { return m_device; }

private:
	~Texture8();
	LONG m_ref = 1;
	NativeDevice8* m_device;
	std::vector<Surface8*> m_levels;
	DWORD m_priority = 0;
	DWORD m_lod = 0;
};

class Surface8 final : public IDirect3DSurface8
{
public:
	/// container: texture that owns this level (reference counting goes to it), or null for a stand-alone surface.
	/// cpu: false for the back buffer and depth buffer, which have no CPU copy.
	Surface8(NativeDevice8* device, IUnknown* container, UINT width, UINT height, D3DFORMAT format, DWORD usage, D3DPOOL pool,
		D3DMULTISAMPLE_TYPE multiSample, bool cpu);

	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override;
	STDMETHOD_(ULONG, AddRef)() override;
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetDevice)(IDirect3DDevice8** ppDevice) override;
	STDMETHOD(SetPrivateData)(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) override { return D3DERR_INVALIDCALL; }
	STDMETHOD(GetPrivateData)(REFGUID refguid, void* pData, DWORD* pSizeOfData) override { return D3DERR_NOTFOUND; }
	STDMETHOD(FreePrivateData)(REFGUID refguid) override { return D3DERR_NOTFOUND; }
	STDMETHOD(GetContainer)(REFIID riid, void** ppContainer) override;
	STDMETHOD(GetDesc)(D3DSURFACE_DESC* pDesc) override;
	STDMETHOD(LockRect)(D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) override;
	STDMETHOD(UnlockRect)() override;

	const D3DSURFACE_DESC& Desc() const { return m_desc; }
	unsigned char* Bits() { return m_bits.empty() ? nullptr : m_bits.data(); }
	unsigned int Pitch() const { return m_pitch; }
	void Resize(UINT width, UINT height, D3DMULTISAMPLE_TYPE multiSample);	///< back buffer / depth buffer on Reset
	void DestroyStandalone();	///< device-owned surfaces: delete when the device goes away

private:
	friend class Texture8;
	~Surface8() = default;
	LONG m_ref = 1;
	NativeDevice8* m_device;
	IUnknown* m_container;
	D3DSURFACE_DESC m_desc = {};
	std::vector<unsigned char> m_bits;
	unsigned int m_pitch = 0;
	bool m_locked = false;
};

class VertexBuffer8 final : public IDirect3DVertexBuffer8
{
public:
	VertexBuffer8(NativeDevice8* device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool);

	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override;
	STDMETHOD_(ULONG, AddRef)() override;
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetDevice)(IDirect3DDevice8** ppDevice) override;
	STDMETHOD(SetPrivateData)(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) override { return D3DERR_INVALIDCALL; }
	STDMETHOD(GetPrivateData)(REFGUID refguid, void* pData, DWORD* pSizeOfData) override { return D3DERR_NOTFOUND; }
	STDMETHOD(FreePrivateData)(REFGUID refguid) override { return D3DERR_NOTFOUND; }
	STDMETHOD_(DWORD, SetPriority)(DWORD PriorityNew) override { return 0; }
	STDMETHOD_(DWORD, GetPriority)() override { return 0; }
	STDMETHOD_(void, PreLoad)() override {}
	STDMETHOD_(D3DRESOURCETYPE, GetType)() override { return D3DRTYPE_VERTEXBUFFER; }
	STDMETHOD(Lock)(UINT OffsetToLock, UINT SizeToLock, BYTE** ppbData, DWORD Flags) override;
	STDMETHOD(Unlock)() override { return D3D_OK; }
	STDMETHOD(GetDesc)(D3DVERTEXBUFFER_DESC* pDesc) override;

private:
	~VertexBuffer8();
	LONG m_ref = 1;
	NativeDevice8* m_device;
	D3DVERTEXBUFFER_DESC m_desc = {};
	std::vector<unsigned char> m_data;
};

class IndexBuffer8 final : public IDirect3DIndexBuffer8
{
public:
	IndexBuffer8(NativeDevice8* device, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool);

	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override;
	STDMETHOD_(ULONG, AddRef)() override;
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(GetDevice)(IDirect3DDevice8** ppDevice) override;
	STDMETHOD(SetPrivateData)(REFGUID refguid, CONST void* pData, DWORD SizeOfData, DWORD Flags) override { return D3DERR_INVALIDCALL; }
	STDMETHOD(GetPrivateData)(REFGUID refguid, void* pData, DWORD* pSizeOfData) override { return D3DERR_NOTFOUND; }
	STDMETHOD(FreePrivateData)(REFGUID refguid) override { return D3DERR_NOTFOUND; }
	STDMETHOD_(DWORD, SetPriority)(DWORD PriorityNew) override { return 0; }
	STDMETHOD_(DWORD, GetPriority)() override { return 0; }
	STDMETHOD_(void, PreLoad)() override {}
	STDMETHOD_(D3DRESOURCETYPE, GetType)() override { return D3DRTYPE_INDEXBUFFER; }
	STDMETHOD(Lock)(UINT OffsetToLock, UINT SizeToLock, BYTE** ppbData, DWORD Flags) override;
	STDMETHOD(Unlock)() override { return D3D_OK; }
	STDMETHOD(GetDesc)(D3DINDEXBUFFER_DESC* pDesc) override;

private:
	~IndexBuffer8();
	LONG m_ref = 1;
	NativeDevice8* m_device;
	D3DINDEXBUFFER_DESC m_desc = {};
	std::vector<unsigned char> m_data;
};

// ---------------------------------------------------------------------------------------------------
// IDirect3D8 on DXGI

struct AdapterOutput
{
	IDXGIAdapter1* adapter = nullptr;
	IDXGIOutput* output = nullptr;
	DXGI_ADAPTER_DESC1 adapterDesc = {};
	DXGI_OUTPUT_DESC outputDesc = {};
	LARGE_INTEGER umdVersion = {};
	std::vector<D3DDISPLAYMODE> modes;
};

class NativeDirect3D8 final : public IDirect3D8
{
public:
	NativeDirect3D8(HMODULE d3d11, HMODULE dxgi, IDXGIFactory1* factory);
	bool Init();

	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override;
	STDMETHOD_(ULONG, AddRef)() override;
	STDMETHOD_(ULONG, Release)() override;
	STDMETHOD(RegisterSoftwareDevice)(void* pInitializeFunction) override { return D3DERR_INVALIDCALL; }
	STDMETHOD_(UINT, GetAdapterCount)() override;
	STDMETHOD(GetAdapterIdentifier)(UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER8* pIdentifier) override;
	STDMETHOD_(UINT, GetAdapterModeCount)(UINT Adapter) override;
	STDMETHOD(EnumAdapterModes)(UINT Adapter, UINT Mode, D3DDISPLAYMODE* pMode) override;
	STDMETHOD(GetAdapterDisplayMode)(UINT Adapter, D3DDISPLAYMODE* pMode) override;
	STDMETHOD(CheckDeviceType)(UINT Adapter, D3DDEVTYPE CheckType, D3DFORMAT DisplayFormat, D3DFORMAT BackBufferFormat, BOOL Windowed) override;
	STDMETHOD(CheckDeviceFormat)(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat) override;
	STDMETHOD(CheckDeviceMultiSampleType)(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType) override;
	STDMETHOD(CheckDepthStencilMatch)(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat) override;
	STDMETHOD(GetDeviceCaps)(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS8* pCaps) override;
	STDMETHOD_(HMONITOR, GetAdapterMonitor)(UINT Adapter) override;
	STDMETHOD(CreateDevice)(UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DDevice8** ppReturnedDeviceInterface) override;

	const CapsOracle& Oracle() const { return m_oracle; }
	const AdapterOutput* Adapter(UINT index) const { return index < m_adapters.size() ? &m_adapters[index] : nullptr; }
	HMODULE D3D11Module() const { return m_d3d11; }
	IDXGIFactory1* Factory() const { return m_factory; }

private:
	~NativeDirect3D8();
	LONG m_ref = 1;
	HMODULE m_d3d11;
	HMODULE m_dxgi;
	IDXGIFactory1* m_factory;
	std::vector<AdapterOutput> m_adapters;
	CapsOracle m_oracle;
};

} // namespace d3d8on11
