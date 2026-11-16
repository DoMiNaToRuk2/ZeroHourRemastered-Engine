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

// D3D8on11 milestone M1: pass-through proxy (-renderer d3d8proxy).
// IDirect3D8 and IDirect3DDevice8 are wrapped and every call is forwarded unchanged to System32's
// d3d8.dll. Resources (textures, surfaces, buffers, swap chains) are the real objects; the game only
// passes them back to the device, which forwards them unchanged. With -d3d8trace the proxy records
// which methods, states, formats and shaders the game uses (docs\D3D8_COVERAGE.md), and whether any
// call changes the x87 control word or MXCSR.

#include "D3D8on11.h"
#include "d3d8on11_trace.h"

namespace d3d8on11
{

template <typename F>
static inline HRESULT Fwd(Method m, F&& f)
{
	if (!TraceEnabled())
		return f();
	TraceCall(m);
	const FpState before = CaptureFpState();
	const HRESULT hr = f();
	TraceFpChange(m, before, CaptureFpState());
	return hr;
}

template <typename F>
static inline void FwdVoid(Method m, F&& f)
{
	if (!TraceEnabled())
	{
		f();
		return;
	}
	TraceCall(m);
	const FpState before = CaptureFpState();
	f();
	TraceFpChange(m, before, CaptureFpState());
}

class ProxyDirect3D8;

class ProxyDevice8 final : public IDirect3DDevice8
{
public:
	ProxyDevice8(IDirect3DDevice8* real, ProxyDirect3D8* parent);

	// IUnknown
	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override
	{
		TraceCall(M_Dev_QueryInterface);
		if (ppvObj == nullptr)
			return E_POINTER;
		if (riid == IID_IUnknown || riid == IID_IDirect3DDevice8)
		{
			*ppvObj = static_cast<IDirect3DDevice8*>(this);
			AddRef();
			return S_OK;
		}
		return m_real->QueryInterface(riid, ppvObj);
	}
	STDMETHOD_(ULONG, AddRef)() override { return m_real->AddRef(); }
	STDMETHOD_(ULONG, Release)() override;

	// IDirect3DDevice8
	STDMETHOD(TestCooperativeLevel)() override { return Fwd(M_Dev_TestCooperativeLevel, [&] { return m_real->TestCooperativeLevel(); }); }
	STDMETHOD_(UINT, GetAvailableTextureMem)() override { TraceCall(M_Dev_GetAvailableTextureMem); return m_real->GetAvailableTextureMem(); }
	STDMETHOD(ResourceManagerDiscardBytes)(DWORD Bytes) override { return Fwd(M_Dev_ResourceManagerDiscardBytes, [&] { return m_real->ResourceManagerDiscardBytes(Bytes); }); }
	STDMETHOD(GetDirect3D)(IDirect3D8** ppD3D8) override;
	STDMETHOD(GetDeviceCaps)(D3DCAPS8* pCaps) override { return Fwd(M_Dev_GetDeviceCaps, [&] { return m_real->GetDeviceCaps(pCaps); }); }
	STDMETHOD(GetDisplayMode)(D3DDISPLAYMODE* pMode) override { return Fwd(M_Dev_GetDisplayMode, [&] { return m_real->GetDisplayMode(pMode); }); }
	STDMETHOD(GetCreationParameters)(D3DDEVICE_CREATION_PARAMETERS* pParameters) override;
	STDMETHOD(SetCursorProperties)(UINT XHotSpot, UINT YHotSpot, IDirect3DSurface8* pCursorBitmap) override { return Fwd(M_Dev_SetCursorProperties, [&] { return m_real->SetCursorProperties(XHotSpot, YHotSpot, pCursorBitmap); }); }
	STDMETHOD_(void, SetCursorPosition)(UINT XScreenSpace, UINT YScreenSpace, DWORD Flags) override { FwdVoid(M_Dev_SetCursorPosition, [&] { m_real->SetCursorPosition(XScreenSpace, YScreenSpace, Flags); }); }
	STDMETHOD_(BOOL, ShowCursor)(BOOL bShow) override { TraceCall(M_Dev_ShowCursor); return m_real->ShowCursor(bShow); }
	STDMETHOD(CreateAdditionalSwapChain)(D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DSwapChain8** pSwapChain) override { return Fwd(M_Dev_CreateAdditionalSwapChain, [&] { return m_real->CreateAdditionalSwapChain(pPresentationParameters, pSwapChain); }); }
	STDMETHOD(Reset)(D3DPRESENT_PARAMETERS* pPresentationParameters) override { return Fwd(M_Dev_Reset, [&] { return m_real->Reset(pPresentationParameters); }); }
	STDMETHOD(Present)(CONST RECT* pSourceRect, CONST RECT* pDestRect, HWND hDestWindowOverride, CONST RGNDATA* pDirtyRegion) override
	{
		const HRESULT hr = Fwd(M_Dev_Present, [&] { return m_real->Present(pSourceRect, pDestRect, hDestWindowOverride, pDirtyRegion); });
		TracePresent();
		return hr;
	}
	STDMETHOD(GetBackBuffer)(UINT BackBuffer, D3DBACKBUFFER_TYPE Type, IDirect3DSurface8** ppBackBuffer) override { return Fwd(M_Dev_GetBackBuffer, [&] { return m_real->GetBackBuffer(BackBuffer, Type, ppBackBuffer); }); }
	STDMETHOD(GetRasterStatus)(D3DRASTER_STATUS* pRasterStatus) override { return Fwd(M_Dev_GetRasterStatus, [&] { return m_real->GetRasterStatus(pRasterStatus); }); }
	STDMETHOD_(void, SetGammaRamp)(DWORD Flags, CONST D3DGAMMARAMP* pRamp) override { FwdVoid(M_Dev_SetGammaRamp, [&] { m_real->SetGammaRamp(Flags, pRamp); }); }
	STDMETHOD_(void, GetGammaRamp)(D3DGAMMARAMP* pRamp) override { FwdVoid(M_Dev_GetGammaRamp, [&] { m_real->GetGammaRamp(pRamp); }); }
	STDMETHOD(CreateTexture)(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture8** ppTexture) override
	{
		TraceResource("Texture", Format, Usage, Pool, Width, Height, Levels);
		return Fwd(M_Dev_CreateTexture, [&] { return m_real->CreateTexture(Width, Height, Levels, Usage, Format, Pool, ppTexture); });
	}
	STDMETHOD(CreateVolumeTexture)(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DVolumeTexture8** ppVolumeTexture) override
	{
		TraceResource("VolumeTexture", Format, Usage, Pool, Width, Height, Levels);
		return Fwd(M_Dev_CreateVolumeTexture, [&] { return m_real->CreateVolumeTexture(Width, Height, Depth, Levels, Usage, Format, Pool, ppVolumeTexture); });
	}
	STDMETHOD(CreateCubeTexture)(UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DCubeTexture8** ppCubeTexture) override
	{
		TraceResource("CubeTexture", Format, Usage, Pool, EdgeLength, EdgeLength, Levels);
		return Fwd(M_Dev_CreateCubeTexture, [&] { return m_real->CreateCubeTexture(EdgeLength, Levels, Usage, Format, Pool, ppCubeTexture); });
	}
	STDMETHOD(CreateVertexBuffer)(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer8** ppVertexBuffer) override
	{
		TraceResource("VertexBuffer", (D3DFORMAT)FVF, Usage, Pool, 1, 1, 1);
		return Fwd(M_Dev_CreateVertexBuffer, [&] { return m_real->CreateVertexBuffer(Length, Usage, FVF, Pool, ppVertexBuffer); });
	}
	STDMETHOD(CreateIndexBuffer)(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer8** ppIndexBuffer) override
	{
		TraceResource("IndexBuffer", Format, Usage, Pool, 1, 1, 1);
		return Fwd(M_Dev_CreateIndexBuffer, [&] { return m_real->CreateIndexBuffer(Length, Usage, Format, Pool, ppIndexBuffer); });
	}
	STDMETHOD(CreateRenderTarget)(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, BOOL Lockable, IDirect3DSurface8** ppSurface) override
	{
		TraceResource("RenderTargetSurface", Format, (DWORD)MultiSample, D3DPOOL_DEFAULT, Width, Height, 1);
		return Fwd(M_Dev_CreateRenderTarget, [&] { return m_real->CreateRenderTarget(Width, Height, Format, MultiSample, Lockable, ppSurface); });
	}
	STDMETHOD(CreateDepthStencilSurface)(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, IDirect3DSurface8** ppSurface) override
	{
		TraceResource("DepthStencilSurface", Format, (DWORD)MultiSample, D3DPOOL_DEFAULT, Width, Height, 1);
		return Fwd(M_Dev_CreateDepthStencilSurface, [&] { return m_real->CreateDepthStencilSurface(Width, Height, Format, MultiSample, ppSurface); });
	}
	STDMETHOD(CreateImageSurface)(UINT Width, UINT Height, D3DFORMAT Format, IDirect3DSurface8** ppSurface) override
	{
		TraceResource("ImageSurface", Format, 0, D3DPOOL_SYSTEMMEM, Width, Height, 1);
		return Fwd(M_Dev_CreateImageSurface, [&] { return m_real->CreateImageSurface(Width, Height, Format, ppSurface); });
	}
	STDMETHOD(CopyRects)(IDirect3DSurface8* pSourceSurface, CONST RECT* pSourceRectsArray, UINT cRects, IDirect3DSurface8* pDestinationSurface, CONST POINT* pDestPointsArray) override { return Fwd(M_Dev_CopyRects, [&] { return m_real->CopyRects(pSourceSurface, pSourceRectsArray, cRects, pDestinationSurface, pDestPointsArray); }); }
	STDMETHOD(UpdateTexture)(IDirect3DBaseTexture8* pSourceTexture, IDirect3DBaseTexture8* pDestinationTexture) override { return Fwd(M_Dev_UpdateTexture, [&] { return m_real->UpdateTexture(pSourceTexture, pDestinationTexture); }); }
	STDMETHOD(GetFrontBuffer)(IDirect3DSurface8* pDestSurface) override { return Fwd(M_Dev_GetFrontBuffer, [&] { return m_real->GetFrontBuffer(pDestSurface); }); }
	STDMETHOD(SetRenderTarget)(IDirect3DSurface8* pRenderTarget, IDirect3DSurface8* pNewZStencil) override { return Fwd(M_Dev_SetRenderTarget, [&] { return m_real->SetRenderTarget(pRenderTarget, pNewZStencil); }); }
	STDMETHOD(GetRenderTarget)(IDirect3DSurface8** ppRenderTarget) override { return Fwd(M_Dev_GetRenderTarget, [&] { return m_real->GetRenderTarget(ppRenderTarget); }); }
	STDMETHOD(GetDepthStencilSurface)(IDirect3DSurface8** ppZStencilSurface) override { return Fwd(M_Dev_GetDepthStencilSurface, [&] { return m_real->GetDepthStencilSurface(ppZStencilSurface); }); }
	STDMETHOD(BeginScene)() override { return Fwd(M_Dev_BeginScene, [&] { return m_real->BeginScene(); }); }
	STDMETHOD(EndScene)() override { return Fwd(M_Dev_EndScene, [&] { return m_real->EndScene(); }); }
	STDMETHOD(Clear)(DWORD Count, CONST D3DRECT* pRects, DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil) override { return Fwd(M_Dev_Clear, [&] { return m_real->Clear(Count, pRects, Flags, Color, Z, Stencil); }); }
	STDMETHOD(SetTransform)(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX* pMatrix) override { return Fwd(M_Dev_SetTransform, [&] { return m_real->SetTransform(State, pMatrix); }); }
	STDMETHOD(GetTransform)(D3DTRANSFORMSTATETYPE State, D3DMATRIX* pMatrix) override { return Fwd(M_Dev_GetTransform, [&] { return m_real->GetTransform(State, pMatrix); }); }
	STDMETHOD(MultiplyTransform)(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX* pMatrix) override { return Fwd(M_Dev_MultiplyTransform, [&] { return m_real->MultiplyTransform(State, pMatrix); }); }
	STDMETHOD(SetViewport)(CONST D3DVIEWPORT8* pViewport) override { return Fwd(M_Dev_SetViewport, [&] { return m_real->SetViewport(pViewport); }); }
	STDMETHOD(GetViewport)(D3DVIEWPORT8* pViewport) override { return Fwd(M_Dev_GetViewport, [&] { return m_real->GetViewport(pViewport); }); }
	STDMETHOD(SetMaterial)(CONST D3DMATERIAL8* pMaterial) override { return Fwd(M_Dev_SetMaterial, [&] { return m_real->SetMaterial(pMaterial); }); }
	STDMETHOD(GetMaterial)(D3DMATERIAL8* pMaterial) override { return Fwd(M_Dev_GetMaterial, [&] { return m_real->GetMaterial(pMaterial); }); }
	STDMETHOD(SetLight)(DWORD Index, CONST D3DLIGHT8* pLight) override
	{
		if (TraceEnabled() && pLight)
		{
			char key[32], value[32];
			snprintf(key, sizeof(key), "light%lu.type%d", (unsigned long)Index, (int)pLight->Type);
			snprintf(value, sizeof(value), "used");
			TraceNote("light", key, value);
		}
		return Fwd(M_Dev_SetLight, [&] { return m_real->SetLight(Index, pLight); });
	}
	STDMETHOD(GetLight)(DWORD Index, D3DLIGHT8* pLight) override { return Fwd(M_Dev_GetLight, [&] { return m_real->GetLight(Index, pLight); }); }
	STDMETHOD(LightEnable)(DWORD Index, BOOL Enable) override { return Fwd(M_Dev_LightEnable, [&] { return m_real->LightEnable(Index, Enable); }); }
	STDMETHOD(GetLightEnable)(DWORD Index, BOOL* pEnable) override { return Fwd(M_Dev_GetLightEnable, [&] { return m_real->GetLightEnable(Index, pEnable); }); }
	STDMETHOD(SetClipPlane)(DWORD Index, CONST float* pPlane) override { return Fwd(M_Dev_SetClipPlane, [&] { return m_real->SetClipPlane(Index, pPlane); }); }
	STDMETHOD(GetClipPlane)(DWORD Index, float* pPlane) override { return Fwd(M_Dev_GetClipPlane, [&] { return m_real->GetClipPlane(Index, pPlane); }); }
	STDMETHOD(SetRenderState)(D3DRENDERSTATETYPE State, DWORD Value) override
	{
		TraceRenderState(State, Value);
		return Fwd(M_Dev_SetRenderState, [&] { return m_real->SetRenderState(State, Value); });
	}
	STDMETHOD(GetRenderState)(D3DRENDERSTATETYPE State, DWORD* pValue) override { return Fwd(M_Dev_GetRenderState, [&] { return m_real->GetRenderState(State, pValue); }); }
	STDMETHOD(BeginStateBlock)() override { return Fwd(M_Dev_BeginStateBlock, [&] { return m_real->BeginStateBlock(); }); }
	STDMETHOD(EndStateBlock)(DWORD* pToken) override { return Fwd(M_Dev_EndStateBlock, [&] { return m_real->EndStateBlock(pToken); }); }
	STDMETHOD(ApplyStateBlock)(DWORD Token) override { return Fwd(M_Dev_ApplyStateBlock, [&] { return m_real->ApplyStateBlock(Token); }); }
	STDMETHOD(CaptureStateBlock)(DWORD Token) override { return Fwd(M_Dev_CaptureStateBlock, [&] { return m_real->CaptureStateBlock(Token); }); }
	STDMETHOD(DeleteStateBlock)(DWORD Token) override { return Fwd(M_Dev_DeleteStateBlock, [&] { return m_real->DeleteStateBlock(Token); }); }
	STDMETHOD(CreateStateBlock)(D3DSTATEBLOCKTYPE Type, DWORD* pToken) override { return Fwd(M_Dev_CreateStateBlock, [&] { return m_real->CreateStateBlock(Type, pToken); }); }
	STDMETHOD(SetClipStatus)(CONST D3DCLIPSTATUS8* pClipStatus) override { return Fwd(M_Dev_SetClipStatus, [&] { return m_real->SetClipStatus(pClipStatus); }); }
	STDMETHOD(GetClipStatus)(D3DCLIPSTATUS8* pClipStatus) override { return Fwd(M_Dev_GetClipStatus, [&] { return m_real->GetClipStatus(pClipStatus); }); }
	STDMETHOD(GetTexture)(DWORD Stage, IDirect3DBaseTexture8** ppTexture) override { return Fwd(M_Dev_GetTexture, [&] { return m_real->GetTexture(Stage, ppTexture); }); }
	STDMETHOD(SetTexture)(DWORD Stage, IDirect3DBaseTexture8* pTexture) override { return Fwd(M_Dev_SetTexture, [&] { return m_real->SetTexture(Stage, pTexture); }); }
	STDMETHOD(GetTextureStageState)(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD* pValue) override { return Fwd(M_Dev_GetTextureStageState, [&] { return m_real->GetTextureStageState(Stage, Type, pValue); }); }
	STDMETHOD(SetTextureStageState)(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value) override
	{
		TraceTextureStageState(Stage, Type, Value);
		return Fwd(M_Dev_SetTextureStageState, [&] { return m_real->SetTextureStageState(Stage, Type, Value); });
	}
	STDMETHOD(ValidateDevice)(DWORD* pNumPasses) override { return Fwd(M_Dev_ValidateDevice, [&] { return m_real->ValidateDevice(pNumPasses); }); }
	STDMETHOD(GetInfo)(DWORD DevInfoID, void* pDevInfoStruct, DWORD DevInfoStructSize) override { return Fwd(M_Dev_GetInfo, [&] { return m_real->GetInfo(DevInfoID, pDevInfoStruct, DevInfoStructSize); }); }
	STDMETHOD(SetPaletteEntries)(UINT PaletteNumber, CONST PALETTEENTRY* pEntries) override { return Fwd(M_Dev_SetPaletteEntries, [&] { return m_real->SetPaletteEntries(PaletteNumber, pEntries); }); }
	STDMETHOD(GetPaletteEntries)(UINT PaletteNumber, PALETTEENTRY* pEntries) override { return Fwd(M_Dev_GetPaletteEntries, [&] { return m_real->GetPaletteEntries(PaletteNumber, pEntries); }); }
	STDMETHOD(SetCurrentTexturePalette)(UINT PaletteNumber) override { return Fwd(M_Dev_SetCurrentTexturePalette, [&] { return m_real->SetCurrentTexturePalette(PaletteNumber); }); }
	STDMETHOD(GetCurrentTexturePalette)(UINT* PaletteNumber) override { return Fwd(M_Dev_GetCurrentTexturePalette, [&] { return m_real->GetCurrentTexturePalette(PaletteNumber); }); }
	STDMETHOD(DrawPrimitive)(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount) override
	{
		TraceDraw(M_Dev_DrawPrimitive, PrimitiveType, PrimitiveCount);
		return Fwd(M_Dev_DrawPrimitive, [&] { return m_real->DrawPrimitive(PrimitiveType, StartVertex, PrimitiveCount); });
	}
	STDMETHOD(DrawIndexedPrimitive)(D3DPRIMITIVETYPE PrimitiveType, UINT minIndex, UINT NumVertices, UINT startIndex, UINT primCount) override
	{
		TraceDraw(M_Dev_DrawIndexedPrimitive, PrimitiveType, primCount);
		return Fwd(M_Dev_DrawIndexedPrimitive, [&] { return m_real->DrawIndexedPrimitive(PrimitiveType, minIndex, NumVertices, startIndex, primCount); });
	}
	STDMETHOD(DrawPrimitiveUP)(D3DPRIMITIVETYPE PrimitiveType, UINT PrimitiveCount, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride) override
	{
		TraceDraw(M_Dev_DrawPrimitiveUP, PrimitiveType, PrimitiveCount);
		return Fwd(M_Dev_DrawPrimitiveUP, [&] { return m_real->DrawPrimitiveUP(PrimitiveType, PrimitiveCount, pVertexStreamZeroData, VertexStreamZeroStride); });
	}
	STDMETHOD(DrawIndexedPrimitiveUP)(D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertexIndices, UINT PrimitiveCount, CONST void* pIndexData, D3DFORMAT IndexDataFormat, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride) override
	{
		TraceDraw(M_Dev_DrawIndexedPrimitiveUP, PrimitiveType, PrimitiveCount);
		return Fwd(M_Dev_DrawIndexedPrimitiveUP, [&] { return m_real->DrawIndexedPrimitiveUP(PrimitiveType, MinVertexIndex, NumVertexIndices, PrimitiveCount, pIndexData, IndexDataFormat, pVertexStreamZeroData, VertexStreamZeroStride); });
	}
	STDMETHOD(ProcessVertices)(UINT SrcStartIndex, UINT DestIndex, UINT VertexCount, IDirect3DVertexBuffer8* pDestBuffer, DWORD Flags) override { return Fwd(M_Dev_ProcessVertices, [&] { return m_real->ProcessVertices(SrcStartIndex, DestIndex, VertexCount, pDestBuffer, Flags); }); }
	STDMETHOD(CreateVertexShader)(CONST DWORD* pDeclaration, CONST DWORD* pFunction, DWORD* pHandle, DWORD Usage) override
	{
		const HRESULT hr = Fwd(M_Dev_CreateVertexShader, [&] { return m_real->CreateVertexShader(pDeclaration, pFunction, pHandle, Usage); });
		if (SUCCEEDED(hr) && pHandle)
			TraceShaderCreated(false, pFunction, pDeclaration, *pHandle);
		return hr;
	}
	STDMETHOD(SetVertexShader)(DWORD Handle) override
	{
		TraceVertexShader(Handle);
		return Fwd(M_Dev_SetVertexShader, [&] { return m_real->SetVertexShader(Handle); });
	}
	STDMETHOD(GetVertexShader)(DWORD* pHandle) override { return Fwd(M_Dev_GetVertexShader, [&] { return m_real->GetVertexShader(pHandle); }); }
	STDMETHOD(DeleteVertexShader)(DWORD Handle) override { return Fwd(M_Dev_DeleteVertexShader, [&] { return m_real->DeleteVertexShader(Handle); }); }
	STDMETHOD(SetVertexShaderConstant)(DWORD Register, CONST void* pConstantData, DWORD ConstantCount) override { return Fwd(M_Dev_SetVertexShaderConstant, [&] { return m_real->SetVertexShaderConstant(Register, pConstantData, ConstantCount); }); }
	STDMETHOD(GetVertexShaderConstant)(DWORD Register, void* pConstantData, DWORD ConstantCount) override { return Fwd(M_Dev_GetVertexShaderConstant, [&] { return m_real->GetVertexShaderConstant(Register, pConstantData, ConstantCount); }); }
	STDMETHOD(GetVertexShaderDeclaration)(DWORD Handle, void* pData, DWORD* pSizeOfData) override { return Fwd(M_Dev_GetVertexShaderDeclaration, [&] { return m_real->GetVertexShaderDeclaration(Handle, pData, pSizeOfData); }); }
	STDMETHOD(GetVertexShaderFunction)(DWORD Handle, void* pData, DWORD* pSizeOfData) override { return Fwd(M_Dev_GetVertexShaderFunction, [&] { return m_real->GetVertexShaderFunction(Handle, pData, pSizeOfData); }); }
	STDMETHOD(SetStreamSource)(UINT StreamNumber, IDirect3DVertexBuffer8* pStreamData, UINT Stride) override { return Fwd(M_Dev_SetStreamSource, [&] { return m_real->SetStreamSource(StreamNumber, pStreamData, Stride); }); }
	STDMETHOD(GetStreamSource)(UINT StreamNumber, IDirect3DVertexBuffer8** ppStreamData, UINT* pStride) override { return Fwd(M_Dev_GetStreamSource, [&] { return m_real->GetStreamSource(StreamNumber, ppStreamData, pStride); }); }
	STDMETHOD(SetIndices)(IDirect3DIndexBuffer8* pIndexData, UINT BaseVertexIndex) override { return Fwd(M_Dev_SetIndices, [&] { return m_real->SetIndices(pIndexData, BaseVertexIndex); }); }
	STDMETHOD(GetIndices)(IDirect3DIndexBuffer8** ppIndexData, UINT* pBaseVertexIndex) override { return Fwd(M_Dev_GetIndices, [&] { return m_real->GetIndices(ppIndexData, pBaseVertexIndex); }); }
	STDMETHOD(CreatePixelShader)(CONST DWORD* pFunction, DWORD* pHandle) override
	{
		const HRESULT hr = Fwd(M_Dev_CreatePixelShader, [&] { return m_real->CreatePixelShader(pFunction, pHandle); });
		if (SUCCEEDED(hr) && pHandle)
			TraceShaderCreated(true, pFunction, nullptr, *pHandle);
		return hr;
	}
	STDMETHOD(SetPixelShader)(DWORD Handle) override
	{
		TracePixelShader(Handle);
		return Fwd(M_Dev_SetPixelShader, [&] { return m_real->SetPixelShader(Handle); });
	}
	STDMETHOD(GetPixelShader)(DWORD* pHandle) override { return Fwd(M_Dev_GetPixelShader, [&] { return m_real->GetPixelShader(pHandle); }); }
	STDMETHOD(DeletePixelShader)(DWORD Handle) override { return Fwd(M_Dev_DeletePixelShader, [&] { return m_real->DeletePixelShader(Handle); }); }
	STDMETHOD(SetPixelShaderConstant)(DWORD Register, CONST void* pConstantData, DWORD ConstantCount) override { return Fwd(M_Dev_SetPixelShaderConstant, [&] { return m_real->SetPixelShaderConstant(Register, pConstantData, ConstantCount); }); }
	STDMETHOD(GetPixelShaderConstant)(DWORD Register, void* pConstantData, DWORD ConstantCount) override { return Fwd(M_Dev_GetPixelShaderConstant, [&] { return m_real->GetPixelShaderConstant(Register, pConstantData, ConstantCount); }); }
	STDMETHOD(GetPixelShaderFunction)(DWORD Handle, void* pData, DWORD* pSizeOfData) override { return Fwd(M_Dev_GetPixelShaderFunction, [&] { return m_real->GetPixelShaderFunction(Handle, pData, pSizeOfData); }); }
	STDMETHOD(DrawRectPatch)(UINT Handle, CONST float* pNumSegs, CONST D3DRECTPATCH_INFO* pRectPatchInfo) override { return Fwd(M_Dev_DrawRectPatch, [&] { return m_real->DrawRectPatch(Handle, pNumSegs, pRectPatchInfo); }); }
	STDMETHOD(DrawTriPatch)(UINT Handle, CONST float* pNumSegs, CONST D3DTRIPATCH_INFO* pTriPatchInfo) override { return Fwd(M_Dev_DrawTriPatch, [&] { return m_real->DrawTriPatch(Handle, pNumSegs, pTriPatchInfo); }); }
	STDMETHOD(DeletePatch)(UINT Handle) override { return Fwd(M_Dev_DeletePatch, [&] { return m_real->DeletePatch(Handle); }); }

private:
	~ProxyDevice8() = default;

	IDirect3DDevice8* m_real;
	ProxyDirect3D8* m_parent;
};

class ProxyDirect3D8 final : public IDirect3D8
{
public:
	ProxyDirect3D8(IDirect3D8* real, HMODULE lib) : m_real(real), m_lib(lib) {}

	// IUnknown
	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override
	{
		if (ppvObj == nullptr)
			return E_POINTER;
		if (riid == IID_IUnknown || riid == IID_IDirect3D8)
		{
			*ppvObj = static_cast<IDirect3D8*>(this);
			AddRef();
			return S_OK;
		}
		return m_real->QueryInterface(riid, ppvObj);
	}
	STDMETHOD_(ULONG, AddRef)() override { return m_real->AddRef(); }
	STDMETHOD_(ULONG, Release)() override
	{
		const ULONG count = m_real->Release();
		if (count == 0)
		{
			TraceFlush();
			delete this;
		}
		return count;
	}

	// IDirect3D8
	STDMETHOD(RegisterSoftwareDevice)(void* pInitializeFunction) override { return Fwd(M_D3D_RegisterSoftwareDevice, [&] { return m_real->RegisterSoftwareDevice(pInitializeFunction); }); }
	STDMETHOD_(UINT, GetAdapterCount)() override { TraceCall(M_D3D_GetAdapterCount); return m_real->GetAdapterCount(); }
	STDMETHOD(GetAdapterIdentifier)(UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER8* pIdentifier) override { return Fwd(M_D3D_GetAdapterIdentifier, [&] { return m_real->GetAdapterIdentifier(Adapter, Flags, pIdentifier); }); }
	STDMETHOD_(UINT, GetAdapterModeCount)(UINT Adapter) override { TraceCall(M_D3D_GetAdapterModeCount); return m_real->GetAdapterModeCount(Adapter); }
	STDMETHOD(EnumAdapterModes)(UINT Adapter, UINT Mode, D3DDISPLAYMODE* pMode) override { return Fwd(M_D3D_EnumAdapterModes, [&] { return m_real->EnumAdapterModes(Adapter, Mode, pMode); }); }
	STDMETHOD(GetAdapterDisplayMode)(UINT Adapter, D3DDISPLAYMODE* pMode) override { return Fwd(M_D3D_GetAdapterDisplayMode, [&] { return m_real->GetAdapterDisplayMode(Adapter, pMode); }); }
	STDMETHOD(CheckDeviceType)(UINT Adapter, D3DDEVTYPE CheckType, D3DFORMAT DisplayFormat, D3DFORMAT BackBufferFormat, BOOL Windowed) override { return Fwd(M_D3D_CheckDeviceType, [&] { return m_real->CheckDeviceType(Adapter, CheckType, DisplayFormat, BackBufferFormat, Windowed); }); }
	STDMETHOD(CheckDeviceFormat)(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat) override { return Fwd(M_D3D_CheckDeviceFormat, [&] { return m_real->CheckDeviceFormat(Adapter, DeviceType, AdapterFormat, Usage, RType, CheckFormat); }); }
	STDMETHOD(CheckDeviceMultiSampleType)(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType) override { return Fwd(M_D3D_CheckDeviceMultiSampleType, [&] { return m_real->CheckDeviceMultiSampleType(Adapter, DeviceType, SurfaceFormat, Windowed, MultiSampleType); }); }
	STDMETHOD(CheckDepthStencilMatch)(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat) override { return Fwd(M_D3D_CheckDepthStencilMatch, [&] { return m_real->CheckDepthStencilMatch(Adapter, DeviceType, AdapterFormat, RenderTargetFormat, DepthStencilFormat); }); }
	STDMETHOD(GetDeviceCaps)(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS8* pCaps) override { return Fwd(M_D3D_GetDeviceCaps, [&] { return m_real->GetDeviceCaps(Adapter, DeviceType, pCaps); }); }
	STDMETHOD_(HMONITOR, GetAdapterMonitor)(UINT Adapter) override { TraceCall(M_D3D_GetAdapterMonitor); return m_real->GetAdapterMonitor(Adapter); }
	STDMETHOD(CreateDevice)(UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DDevice8** ppReturnedDeviceInterface) override
	{
		if (ppReturnedDeviceInterface == nullptr)
			return D3DERR_INVALIDCALL;
		IDirect3DDevice8* real = nullptr;
		const HRESULT hr = Fwd(M_D3D_CreateDevice, [&] { return m_real->CreateDevice(Adapter, DeviceType, hFocusWindow, BehaviorFlags, pPresentationParameters, &real); });
		if (FAILED(hr) || real == nullptr)
		{
			*ppReturnedDeviceInterface = nullptr;
			return hr;
		}
		if (TraceEnabled() && pPresentationParameters)
		{
			char value[256];
			snprintf(value, sizeof(value), "%ux%u fmt=%d count=%u msaa=%d swap=%d windowed=%d autodepth=%d depthfmt=%d flags=0x%lX interval=0x%lX behavior=0x%lX",
				pPresentationParameters->BackBufferWidth, pPresentationParameters->BackBufferHeight, (int)pPresentationParameters->BackBufferFormat,
				pPresentationParameters->BackBufferCount, (int)pPresentationParameters->MultiSampleType, (int)pPresentationParameters->SwapEffect,
				(int)pPresentationParameters->Windowed, (int)pPresentationParameters->EnableAutoDepthStencil, (int)pPresentationParameters->AutoDepthStencilFormat,
				(unsigned long)pPresentationParameters->Flags, (unsigned long)pPresentationParameters->FullScreen_PresentationInterval, (unsigned long)BehaviorFlags);
			TraceNote("device", "CreateDevice", value);
		}
		*ppReturnedDeviceInterface = new ProxyDevice8(real, this);
		return hr;
	}

private:
	~ProxyDirect3D8()
	{
		// The real IDirect3D8 is already released. Keep the DLL loaded: the game's resource objects
		// may still be released after the interface, and they live in that DLL.
	}

	IDirect3D8* m_real;
	HMODULE m_lib;
};

ProxyDevice8::ProxyDevice8(IDirect3DDevice8* real, ProxyDirect3D8* parent)
	: m_real(real)
	, m_parent(parent)
{
	m_parent->AddRef();	// like D3D8, the device keeps its IDirect3D8 alive
}

ULONG ProxyDevice8::Release()
{
	const ULONG count = m_real->Release();
	if (count == 0)
	{
		TraceFlush();
		ProxyDirect3D8* parent = m_parent;
		delete this;
		parent->Release();
	}
	return count;
}

HRESULT ProxyDevice8::GetDirect3D(IDirect3D8** ppD3D8)
{
	TraceCall(M_Dev_GetDirect3D);
	if (ppD3D8 == nullptr)
		return D3DERR_INVALIDCALL;
	m_parent->AddRef();
	*ppD3D8 = m_parent;
	return D3D_OK;
}

HRESULT ProxyDevice8::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* pParameters)
{
	return Fwd(M_Dev_GetCreationParameters, [&] { return m_real->GetCreationParameters(pParameters); });
}

} // namespace d3d8on11

IDirect3D8* WINAPI D3D8on11_CreateProxy(UINT sdkVersion)
{
	typedef IDirect3D8* (WINAPI * CreateFn)(UINT);
	HMODULE lib = LoadLibraryExA("d3d8.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (lib == nullptr)
		return nullptr;
	CreateFn create = (CreateFn)GetProcAddress(lib, "Direct3DCreate8");
	if (create == nullptr)
		return nullptr;
	IDirect3D8* real = create(sdkVersion);
	if (real == nullptr)
		return nullptr;
	d3d8on11::TraceNote("device", "renderer", "d3d8proxy");
	return new d3d8on11::ProxyDirect3D8(real, lib);
}
