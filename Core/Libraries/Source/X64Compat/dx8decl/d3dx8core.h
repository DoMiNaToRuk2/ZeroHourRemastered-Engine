// 0 Hour Remastered (x64 chunk 7): our own declarations of the D3DX8 core API the game uses (ID3DXBuffer,
// D3DXAssembleShader, D3DXGetFVFVertexSize, D3DXGetErrorString), written from the public D3DX 8 API reference.
// Not derived from the Microsoft DirectX 8 SDK header files. Implemented by d3dx8compat (D3DX8CompatMisc.cpp).

#pragma once
#ifndef ZHR_DX8DECL_D3DX8CORE_H
#define ZHR_DX8DECL_D3DX8CORE_H

#include "d3dx8.h"

// ID3DXBuffer: a block of memory returned by D3DX (assembled shaders, error text).
DEFINE_GUID(IID_ID3DXBuffer, 0x932e6a7e, 0xc68e, 0x45dd, 0xa7, 0xbf, 0x53, 0xd1, 0x9c, 0x86, 0xdb, 0x1f);

typedef interface ID3DXBuffer ID3DXBuffer;
typedef interface ID3DXBuffer* LPD3DXBUFFER;

#undef INTERFACE
#define INTERFACE ID3DXBuffer

DECLARE_INTERFACE_(ID3DXBuffer, IUnknown)
{
	STDMETHOD(QueryInterface)(THIS_ REFIID iid, LPVOID* ppv) PURE;
	STDMETHOD_(ULONG, AddRef)(THIS) PURE;
	STDMETHOD_(ULONG, Release)(THIS) PURE;

	STDMETHOD_(LPVOID, GetBufferPointer)(THIS) PURE;
	STDMETHOD_(DWORD, GetBufferSize)(THIS) PURE;
};

#undef INTERFACE

// D3DXAssembleShader flags
#define D3DXASM_DEBUG           (1 << 0)
#define D3DXASM_SKIPVALIDATION  (1 << 1)

#ifdef __cplusplus
extern "C" {
#endif

HRESULT WINAPI D3DXAssembleShader(LPCVOID pSrcData, UINT SrcDataLen, DWORD Flags, LPD3DXBUFFER* ppConstants,
	LPD3DXBUFFER* ppCompiledShader, LPD3DXBUFFER* ppCompilationErrors);

UINT WINAPI D3DXGetFVFVertexSize(DWORD FVF);

HRESULT WINAPI D3DXGetErrorStringA(HRESULT hr, LPSTR pBuffer, UINT BufferLen);

#ifdef __cplusplus
}
#endif

#ifndef UNICODE
#define D3DXGetErrorString D3DXGetErrorStringA
#endif

#endif // ZHR_DX8DECL_D3DX8CORE_H
