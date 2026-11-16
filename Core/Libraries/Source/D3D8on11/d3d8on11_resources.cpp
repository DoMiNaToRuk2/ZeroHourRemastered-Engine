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

// D3D8on11 native renderer: CPU-side resources (textures, surfaces, vertex and index buffers).
// They behave like D3D8 MANAGED / SYSTEMMEM resources: the memory is always lockable. Like D3D8, a
// resource holds a reference to its device. GPU copies are added in milestone M3.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

namespace d3d8on11
{

// ---------------------------------------------------------------------------------------------------
// Texture8

Texture8::Texture8(NativeDevice8* device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool)
	: m_device(device)
{
	m_device->AddRef();
	if (levels == 0)
	{
		levels = 1;
		UINT w = width, h = height;
		while (w > 1 || h > 1)
		{
			w = w > 1 ? w / 2 : 1;
			h = h > 1 ? h / 2 : 1;
			++levels;
		}
	}
	UINT w = width, h = height;
	for (UINT i = 0; i < levels; ++i)
	{
		m_levels.push_back(new Surface8(device, this, w, h, format, usage, pool, D3DMULTISAMPLE_NONE, true));
		w = w > 1 ? w / 2 : 1;
		h = h > 1 ? h / 2 : 1;
	}
}

Texture8::~Texture8()
{
	for (Surface8* s : m_levels)
		delete s;
	m_device->Release();
}

HRESULT Texture8::QueryInterface(REFIID riid, void** ppvObj)
{
	if (!ppvObj)
		return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource8 || riid == IID_IDirect3DBaseTexture8 || riid == IID_IDirect3DTexture8)
	{
		*ppvObj = static_cast<IDirect3DTexture8*>(this);
		AddRef();
		return S_OK;
	}
	*ppvObj = nullptr;
	return E_NOINTERFACE;
}

ULONG Texture8::AddRef()
{
	return (ULONG)InterlockedIncrement(&m_ref);
}

ULONG Texture8::Release()
{
	const LONG count = InterlockedDecrement(&m_ref);
	if (count == 0)
		delete this;
	return (ULONG)count;
}

HRESULT Texture8::GetDevice(IDirect3DDevice8** ppDevice)
{
	if (!ppDevice)
		return D3DERR_INVALIDCALL;
	m_device->AddRef();
	*ppDevice = m_device;
	return D3D_OK;
}

HRESULT Texture8::GetLevelDesc(UINT Level, D3DSURFACE_DESC* pDesc)
{
	if (!pDesc || Level >= m_levels.size())
		return D3DERR_INVALIDCALL;
	*pDesc = m_levels[Level]->Desc();
	return D3D_OK;
}

HRESULT Texture8::GetSurfaceLevel(UINT Level, IDirect3DSurface8** ppSurfaceLevel)
{
	if (!ppSurfaceLevel || Level >= m_levels.size())
		return D3DERR_INVALIDCALL;
	m_levels[Level]->AddRef();
	*ppSurfaceLevel = m_levels[Level];
	return D3D_OK;
}

HRESULT Texture8::LockRect(UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags)
{
	if (Level >= m_levels.size())
		return D3DERR_INVALIDCALL;
	return m_levels[Level]->LockRect(pLockedRect, pRect, Flags);
}

HRESULT Texture8::UnlockRect(UINT Level)
{
	if (Level >= m_levels.size())
		return D3DERR_INVALIDCALL;
	return m_levels[Level]->UnlockRect();
}

// ---------------------------------------------------------------------------------------------------
// Surface8

Surface8::Surface8(NativeDevice8* device, IUnknown* container, UINT width, UINT height, D3DFORMAT format, DWORD usage, D3DPOOL pool,
	D3DMULTISAMPLE_TYPE multiSample, bool cpu)
	: m_device(device)
	, m_container(container)
{
	// A stand-alone surface keeps its device alive like any D3D8 resource. Texture levels rely on the texture.
	if (!m_container)
		m_device->AddRef();
	m_desc.Format = format;
	m_desc.Type = D3DRTYPE_SURFACE;
	m_desc.Usage = usage;
	m_desc.Pool = pool;
	m_desc.MultiSampleType = multiSample;
	m_desc.Width = width;
	m_desc.Height = height;
	m_pitch = RowPitch(format, width);
	m_desc.Size = m_pitch * RowCount(format, height);
	if (cpu)
		m_bits.assign(m_desc.Size, 0);
}

void Surface8::Resize(UINT width, UINT height, D3DMULTISAMPLE_TYPE multiSample)
{
	m_desc.Width = width;
	m_desc.Height = height;
	m_desc.MultiSampleType = multiSample;
	m_pitch = RowPitch(m_desc.Format, width);
	m_desc.Size = m_pitch * RowCount(m_desc.Format, height);
	if (!m_bits.empty())
		m_bits.assign(m_desc.Size, 0);
}

void Surface8::DestroyStandalone()
{
	// Device-owned surfaces (back buffer, auto depth) do not reference the device, see NativeDevice8.
	delete this;
}

HRESULT Surface8::QueryInterface(REFIID riid, void** ppvObj)
{
	if (!ppvObj)
		return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DSurface8)
	{
		*ppvObj = static_cast<IDirect3DSurface8*>(this);
		AddRef();
		return S_OK;
	}
	*ppvObj = nullptr;
	return E_NOINTERFACE;
}

ULONG Surface8::AddRef()
{
	if (m_container)
		return m_container->AddRef();
	return (ULONG)InterlockedIncrement(&m_ref);
}

ULONG Surface8::Release()
{
	if (m_container)
		return m_container->Release();
	const LONG count = InterlockedDecrement(&m_ref);
	if (count == 0)
	{
		NativeDevice8* device = m_device;
		delete this;
		device->Release();
	}
	return (ULONG)count;
}

HRESULT Surface8::GetDevice(IDirect3DDevice8** ppDevice)
{
	if (!ppDevice)
		return D3DERR_INVALIDCALL;
	m_device->AddRef();
	*ppDevice = m_device;
	return D3D_OK;
}

HRESULT Surface8::GetContainer(REFIID riid, void** ppContainer)
{
	if (!ppContainer)
		return D3DERR_INVALIDCALL;
	if (m_container)
		return m_container->QueryInterface(riid, ppContainer);
	return m_device->QueryInterface(riid, ppContainer);
}

HRESULT Surface8::GetDesc(D3DSURFACE_DESC* pDesc)
{
	if (!pDesc)
		return D3DERR_INVALIDCALL;
	*pDesc = m_desc;
	return D3D_OK;
}

HRESULT Surface8::LockRect(D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags)
{
	if (!pLockedRect || m_bits.empty())
		return D3DERR_INVALIDCALL;
	FormatInfo info;
	GetFormatInfo(m_desc.Format, info);
	unsigned int offset = 0;
	if (pRect)
	{
		if (info.bytesPerBlock)
			offset = (pRect->top / 4) * m_pitch + (pRect->left / 4) * info.bytesPerBlock;
		else
			offset = pRect->top * m_pitch + pRect->left * info.bytesPerPixel;
	}
	pLockedRect->Pitch = (INT)m_pitch;
	pLockedRect->pBits = m_bits.data() + offset;
	m_locked = true;
	return D3D_OK;
}

HRESULT Surface8::UnlockRect()
{
	m_locked = false;
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// VertexBuffer8 / IndexBuffer8

VertexBuffer8::VertexBuffer8(NativeDevice8* device, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool)
	: m_device(device)
{
	m_device->AddRef();
	m_desc.Format = D3DFMT_VERTEXDATA;
	m_desc.Type = D3DRTYPE_VERTEXBUFFER;
	m_desc.Usage = usage;
	m_desc.Pool = pool;
	m_desc.Size = length;
	m_desc.FVF = fvf;
	m_data.assign(length, 0);
}

VertexBuffer8::~VertexBuffer8()
{
	m_device->Release();
}

HRESULT VertexBuffer8::QueryInterface(REFIID riid, void** ppvObj)
{
	if (!ppvObj)
		return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource8 || riid == IID_IDirect3DVertexBuffer8)
	{
		*ppvObj = static_cast<IDirect3DVertexBuffer8*>(this);
		AddRef();
		return S_OK;
	}
	*ppvObj = nullptr;
	return E_NOINTERFACE;
}

ULONG VertexBuffer8::AddRef()
{
	return (ULONG)InterlockedIncrement(&m_ref);
}

ULONG VertexBuffer8::Release()
{
	const LONG count = InterlockedDecrement(&m_ref);
	if (count == 0)
		delete this;
	return (ULONG)count;
}

HRESULT VertexBuffer8::GetDevice(IDirect3DDevice8** ppDevice)
{
	if (!ppDevice)
		return D3DERR_INVALIDCALL;
	m_device->AddRef();
	*ppDevice = m_device;
	return D3D_OK;
}

HRESULT VertexBuffer8::Lock(UINT OffsetToLock, UINT SizeToLock, BYTE** ppbData, DWORD Flags)
{
	if (!ppbData || OffsetToLock > m_data.size())
		return D3DERR_INVALIDCALL;
	*ppbData = m_data.data() + OffsetToLock;
	return D3D_OK;
}

HRESULT VertexBuffer8::GetDesc(D3DVERTEXBUFFER_DESC* pDesc)
{
	if (!pDesc)
		return D3DERR_INVALIDCALL;
	*pDesc = m_desc;
	return D3D_OK;
}

IndexBuffer8::IndexBuffer8(NativeDevice8* device, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool)
	: m_device(device)
{
	m_device->AddRef();
	m_desc.Format = format;
	m_desc.Type = D3DRTYPE_INDEXBUFFER;
	m_desc.Usage = usage;
	m_desc.Pool = pool;
	m_desc.Size = length;
	m_data.assign(length, 0);
}

IndexBuffer8::~IndexBuffer8()
{
	m_device->Release();
}

HRESULT IndexBuffer8::QueryInterface(REFIID riid, void** ppvObj)
{
	if (!ppvObj)
		return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource8 || riid == IID_IDirect3DIndexBuffer8)
	{
		*ppvObj = static_cast<IDirect3DIndexBuffer8*>(this);
		AddRef();
		return S_OK;
	}
	*ppvObj = nullptr;
	return E_NOINTERFACE;
}

ULONG IndexBuffer8::AddRef()
{
	return (ULONG)InterlockedIncrement(&m_ref);
}

ULONG IndexBuffer8::Release()
{
	const LONG count = InterlockedDecrement(&m_ref);
	if (count == 0)
		delete this;
	return (ULONG)count;
}

HRESULT IndexBuffer8::GetDevice(IDirect3DDevice8** ppDevice)
{
	if (!ppDevice)
		return D3DERR_INVALIDCALL;
	m_device->AddRef();
	*ppDevice = m_device;
	return D3D_OK;
}

HRESULT IndexBuffer8::Lock(UINT OffsetToLock, UINT SizeToLock, BYTE** ppbData, DWORD Flags)
{
	if (!ppbData || OffsetToLock > m_data.size())
		return D3DERR_INVALIDCALL;
	*ppbData = m_data.data() + OffsetToLock;
	return D3D_OK;
}

HRESULT IndexBuffer8::GetDesc(D3DINDEXBUFFER_DESC* pDesc)
{
	if (!pDesc)
		return D3DERR_INVALIDCALL;
	*pDesc = m_desc;
	return D3D_OK;
}

} // namespace d3d8on11
