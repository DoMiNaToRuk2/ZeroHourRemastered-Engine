// 0 Hour Remastered (x64 chunk 7): our own D3DX8 umbrella header, written from the public D3DX 8 API reference.
// Not derived from the Microsoft DirectX 8 SDK header files. Only the parts of D3DX8 the game uses are declared;
// their implementation is our d3dx8compat library (Core/Libraries/Source/X64Compat).

#pragma once
#ifndef ZHR_DX8DECL_D3DX8_H
#define ZHR_DX8DECL_D3DX8_H

#include "d3d8.h"
#include <limits.h>

#ifndef D3DXINLINE
#define D3DXINLINE inline
#endif

#define D3DX_DEFAULT ULONG_MAX

// D3DX error codes
#define _FACDD 0x876
#ifndef MAKE_DDHRESULT
#define MAKE_DDHRESULT(code) MAKE_HRESULT(1, _FACDD, code)
#endif

enum _D3DXERR
{
	D3DXERR_CANNOTMODIFYINDEXBUFFER = MAKE_DDHRESULT(2900),
	D3DXERR_INVALIDMESH = MAKE_DDHRESULT(2901),
	D3DXERR_CANNOTATTRSORT = MAKE_DDHRESULT(2902),
	D3DXERR_SKINNINGNOTSUPPORTED = MAKE_DDHRESULT(2903),
	D3DXERR_TOOMANYINFLUENCES = MAKE_DDHRESULT(2904),
	D3DXERR_INVALIDDATA = MAKE_DDHRESULT(2905),
	D3DXERR_LOADEDMESHASNODATA = MAKE_DDHRESULT(2906),
};

#include "d3dx8math.h"
#include "d3dx8core.h"
#include "d3dx8tex.h"

#endif // ZHR_DX8DECL_D3DX8_H
