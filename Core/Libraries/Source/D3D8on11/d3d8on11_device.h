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

// D3D8on11: IDirect3DDevice8 on Direct3D 11 (milestone M2 skeleton, see d3d8on11_native.h).

#pragma once

#include "d3d8on11_native.h"
#include "d3d8on11_selftest.h"
#include "d3d8on11_trace.h"

#include <set>

namespace d3d8on11
{

class NativeDevice8 final : public IDirect3DDevice8, public SelfTestAccess
{
public:
	NativeDevice8(NativeDirect3D8* parent, UINT adapter, HWND focusWindow, DWORD behaviorFlags);
	HRESULT Init(ID3D11Device* device, ID3D11DeviceContext* context, const D3DPRESENT_PARAMETERS& pp);

	// IUnknown
	STDMETHOD(QueryInterface)(REFIID riid, void** ppvObj) override;
	STDMETHOD_(ULONG, AddRef)() override;
	STDMETHOD_(ULONG, Release)() override;

	// IDirect3DDevice8
	STDMETHOD(TestCooperativeLevel)() override;
	STDMETHOD_(UINT, GetAvailableTextureMem)() override;
	STDMETHOD(ResourceManagerDiscardBytes)(DWORD Bytes) override;
	STDMETHOD(GetDirect3D)(IDirect3D8** ppD3D8) override;
	STDMETHOD(GetDeviceCaps)(D3DCAPS8* pCaps) override;
	STDMETHOD(GetDisplayMode)(D3DDISPLAYMODE* pMode) override;
	STDMETHOD(GetCreationParameters)(D3DDEVICE_CREATION_PARAMETERS* pParameters) override;
	STDMETHOD(SetCursorProperties)(UINT XHotSpot, UINT YHotSpot, IDirect3DSurface8* pCursorBitmap) override;
	STDMETHOD_(void, SetCursorPosition)(UINT XScreenSpace, UINT YScreenSpace, DWORD Flags) override;
	STDMETHOD_(BOOL, ShowCursor)(BOOL bShow) override;
	STDMETHOD(CreateAdditionalSwapChain)(D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DSwapChain8** pSwapChain) override;
	STDMETHOD(Reset)(D3DPRESENT_PARAMETERS* pPresentationParameters) override;
	STDMETHOD(Present)(CONST RECT* pSourceRect, CONST RECT* pDestRect, HWND hDestWindowOverride, CONST RGNDATA* pDirtyRegion) override;
	STDMETHOD(GetBackBuffer)(UINT BackBuffer, D3DBACKBUFFER_TYPE Type, IDirect3DSurface8** ppBackBuffer) override;
	STDMETHOD(GetRasterStatus)(D3DRASTER_STATUS* pRasterStatus) override;
	STDMETHOD_(void, SetGammaRamp)(DWORD Flags, CONST D3DGAMMARAMP* pRamp) override;
	STDMETHOD_(void, GetGammaRamp)(D3DGAMMARAMP* pRamp) override;
	STDMETHOD(CreateTexture)(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture8** ppTexture) override;
	STDMETHOD(CreateVolumeTexture)(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DVolumeTexture8** ppVolumeTexture) override;
	STDMETHOD(CreateCubeTexture)(UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DCubeTexture8** ppCubeTexture) override;
	STDMETHOD(CreateVertexBuffer)(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer8** ppVertexBuffer) override;
	STDMETHOD(CreateIndexBuffer)(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer8** ppIndexBuffer) override;
	STDMETHOD(CreateRenderTarget)(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, BOOL Lockable, IDirect3DSurface8** ppSurface) override;
	STDMETHOD(CreateDepthStencilSurface)(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, IDirect3DSurface8** ppSurface) override;
	STDMETHOD(CreateImageSurface)(UINT Width, UINT Height, D3DFORMAT Format, IDirect3DSurface8** ppSurface) override;
	STDMETHOD(CopyRects)(IDirect3DSurface8* pSourceSurface, CONST RECT* pSourceRectsArray, UINT cRects, IDirect3DSurface8* pDestinationSurface, CONST POINT* pDestPointsArray) override;
	STDMETHOD(UpdateTexture)(IDirect3DBaseTexture8* pSourceTexture, IDirect3DBaseTexture8* pDestinationTexture) override;
	STDMETHOD(GetFrontBuffer)(IDirect3DSurface8* pDestSurface) override;
	STDMETHOD(SetRenderTarget)(IDirect3DSurface8* pRenderTarget, IDirect3DSurface8* pNewZStencil) override;
	STDMETHOD(GetRenderTarget)(IDirect3DSurface8** ppRenderTarget) override;
	STDMETHOD(GetDepthStencilSurface)(IDirect3DSurface8** ppZStencilSurface) override;
	STDMETHOD(BeginScene)() override;
	STDMETHOD(EndScene)() override;
	STDMETHOD(Clear)(DWORD Count, CONST D3DRECT* pRects, DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil) override;
	STDMETHOD(SetTransform)(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX* pMatrix) override;
	STDMETHOD(GetTransform)(D3DTRANSFORMSTATETYPE State, D3DMATRIX* pMatrix) override;
	STDMETHOD(MultiplyTransform)(D3DTRANSFORMSTATETYPE State, CONST D3DMATRIX* pMatrix) override;
	STDMETHOD(SetViewport)(CONST D3DVIEWPORT8* pViewport) override;
	STDMETHOD(GetViewport)(D3DVIEWPORT8* pViewport) override;
	STDMETHOD(SetMaterial)(CONST D3DMATERIAL8* pMaterial) override;
	STDMETHOD(GetMaterial)(D3DMATERIAL8* pMaterial) override;
	STDMETHOD(SetLight)(DWORD Index, CONST D3DLIGHT8* pLight) override;
	STDMETHOD(GetLight)(DWORD Index, D3DLIGHT8* pLight) override;
	STDMETHOD(LightEnable)(DWORD Index, BOOL Enable) override;
	STDMETHOD(GetLightEnable)(DWORD Index, BOOL* pEnable) override;
	STDMETHOD(SetClipPlane)(DWORD Index, CONST float* pPlane) override;
	STDMETHOD(GetClipPlane)(DWORD Index, float* pPlane) override;
	STDMETHOD(SetRenderState)(D3DRENDERSTATETYPE State, DWORD Value) override;
	STDMETHOD(GetRenderState)(D3DRENDERSTATETYPE State, DWORD* pValue) override;
	STDMETHOD(BeginStateBlock)() override;
	STDMETHOD(EndStateBlock)(DWORD* pToken) override;
	STDMETHOD(ApplyStateBlock)(DWORD Token) override;
	STDMETHOD(CaptureStateBlock)(DWORD Token) override;
	STDMETHOD(DeleteStateBlock)(DWORD Token) override;
	STDMETHOD(CreateStateBlock)(D3DSTATEBLOCKTYPE Type, DWORD* pToken) override;
	STDMETHOD(SetClipStatus)(CONST D3DCLIPSTATUS8* pClipStatus) override;
	STDMETHOD(GetClipStatus)(D3DCLIPSTATUS8* pClipStatus) override;
	STDMETHOD(GetTexture)(DWORD Stage, IDirect3DBaseTexture8** ppTexture) override;
	STDMETHOD(SetTexture)(DWORD Stage, IDirect3DBaseTexture8* pTexture) override;
	STDMETHOD(GetTextureStageState)(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD* pValue) override;
	STDMETHOD(SetTextureStageState)(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value) override;
	STDMETHOD(ValidateDevice)(DWORD* pNumPasses) override;
	STDMETHOD(GetInfo)(DWORD DevInfoID, void* pDevInfoStruct, DWORD DevInfoStructSize) override;
	STDMETHOD(SetPaletteEntries)(UINT PaletteNumber, CONST PALETTEENTRY* pEntries) override;
	STDMETHOD(GetPaletteEntries)(UINT PaletteNumber, PALETTEENTRY* pEntries) override;
	STDMETHOD(SetCurrentTexturePalette)(UINT PaletteNumber) override;
	STDMETHOD(GetCurrentTexturePalette)(UINT* PaletteNumber) override;
	STDMETHOD(DrawPrimitive)(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount) override;
	STDMETHOD(DrawIndexedPrimitive)(D3DPRIMITIVETYPE PrimitiveType, UINT minIndex, UINT NumVertices, UINT startIndex, UINT primCount) override;
	STDMETHOD(DrawPrimitiveUP)(D3DPRIMITIVETYPE PrimitiveType, UINT PrimitiveCount, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride) override;
	STDMETHOD(DrawIndexedPrimitiveUP)(D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertexIndices, UINT PrimitiveCount, CONST void* pIndexData, D3DFORMAT IndexDataFormat, CONST void* pVertexStreamZeroData, UINT VertexStreamZeroStride) override;
	STDMETHOD(ProcessVertices)(UINT SrcStartIndex, UINT DestIndex, UINT VertexCount, IDirect3DVertexBuffer8* pDestBuffer, DWORD Flags) override;
	STDMETHOD(CreateVertexShader)(CONST DWORD* pDeclaration, CONST DWORD* pFunction, DWORD* pHandle, DWORD Usage) override;
	STDMETHOD(SetVertexShader)(DWORD Handle) override;
	STDMETHOD(GetVertexShader)(DWORD* pHandle) override;
	STDMETHOD(DeleteVertexShader)(DWORD Handle) override;
	STDMETHOD(SetVertexShaderConstant)(DWORD Register, CONST void* pConstantData, DWORD ConstantCount) override;
	STDMETHOD(GetVertexShaderConstant)(DWORD Register, void* pConstantData, DWORD ConstantCount) override;
	STDMETHOD(GetVertexShaderDeclaration)(DWORD Handle, void* pData, DWORD* pSizeOfData) override;
	STDMETHOD(GetVertexShaderFunction)(DWORD Handle, void* pData, DWORD* pSizeOfData) override;
	STDMETHOD(SetStreamSource)(UINT StreamNumber, IDirect3DVertexBuffer8* pStreamData, UINT Stride) override;
	STDMETHOD(GetStreamSource)(UINT StreamNumber, IDirect3DVertexBuffer8** ppStreamData, UINT* pStride) override;
	STDMETHOD(SetIndices)(IDirect3DIndexBuffer8* pIndexData, UINT BaseVertexIndex) override;
	STDMETHOD(GetIndices)(IDirect3DIndexBuffer8** ppIndexData, UINT* pBaseVertexIndex) override;
	STDMETHOD(CreatePixelShader)(CONST DWORD* pFunction, DWORD* pHandle) override;
	STDMETHOD(SetPixelShader)(DWORD Handle) override;
	STDMETHOD(GetPixelShader)(DWORD* pHandle) override;
	STDMETHOD(DeletePixelShader)(DWORD Handle) override;
	STDMETHOD(SetPixelShaderConstant)(DWORD Register, CONST void* pConstantData, DWORD ConstantCount) override;
	STDMETHOD(GetPixelShaderConstant)(DWORD Register, void* pConstantData, DWORD ConstantCount) override;
	STDMETHOD(GetPixelShaderFunction)(DWORD Handle, void* pData, DWORD* pSizeOfData) override;
	STDMETHOD(DrawRectPatch)(UINT Handle, CONST float* pNumSegs, CONST D3DRECTPATCH_INFO* pRectPatchInfo) override;
	STDMETHOD(DrawTriPatch)(UINT Handle, CONST float* pNumSegs, CONST D3DTRIPATCH_INFO* pTriPatchInfo) override;
	STDMETHOD(DeletePatch)(UINT Handle) override;

	NativeDirect3D8* Parent() const { return m_parent; }

	// Used by the resources (d3d8on11_resources.cpp)
	ID3D11Device* D3D11Device() const { return m_device; }
	ID3D11DeviceContext* Context() const { return m_context; }
	const GpuFormatCaps& FormatCaps() const { return m_formatCaps; }
	ResourceStats& Stats() { return m_stats; }

	// SelfTestAccess (-d3d8on11SelfTest)
	bool ReadTextureLevel(IDirect3DBaseTexture8* texture, UINT face, UINT level, std::vector<unsigned char>& gpu,
		std::vector<unsigned char>& expected, std::string& error) override;
	bool SampleTexture(IDirect3DTexture8* texture, std::vector<DWORD>& argb, std::string& error) override;
	bool ReadBuffer(IDirect3DResource8* buffer, std::vector<unsigned char>& gpu, std::vector<unsigned char>& cpu, std::string& error) override;
	std::string DescribeTexture(IDirect3DBaseTexture8* texture) override;
	void DebugCounts(unsigned long long& errors, unsigned long long& warnings) override;
	std::string StatsLine() override;

private:
	~NativeDevice8();
	HRESULT CreateSizeDependent();
	void ReleaseSizeDependent();
	void SetDefaultStates();
	void DetectFormatCaps();
	void DrainDebugMessages();
	void ReportLiveObjects();
	void Unimplemented(Method m);
	bool ReadStaging(ID3D11Resource* resource, UINT subresource, UINT rowBytes, UINT rows, std::vector<unsigned char>& out, std::string& error);

	LONG m_ref = 1;
	NativeDirect3D8* m_parent;
	UINT m_adapter;
	HWND m_focusWindow;
	DWORD m_behaviorFlags;
	D3DPRESENT_PARAMETERS m_pp = {};
	HWND m_deviceWindow = nullptr;

	ID3D11Device* m_device = nullptr;
	ID3D11DeviceContext* m_context = nullptr;
	ID3D11InfoQueue* m_infoQueue = nullptr;
	IDXGISwapChain1* m_swapChain = nullptr;
	ID3D11Texture2D* m_swapBuffer = nullptr;
	ID3D11Texture2D* m_sceneColor = nullptr;	///< game's back buffer (with the game's MSAA)
	ID3D11RenderTargetView* m_sceneRTV = nullptr;
	ID3D11Texture2D* m_sceneDepth = nullptr;	///< auto depth/stencil, D24S8 on R24G8_TYPELESS
	ID3D11DepthStencilView* m_sceneDSV = nullptr;
	UINT m_sampleCount = 1;

	Surface8* m_backBuffer = nullptr;	///< device-owned D3D8 view of the scene colour target
	Surface8* m_autoDepth = nullptr;	///< device-owned D3D8 view of the scene depth buffer
	Surface8* m_renderTarget = nullptr;	///< current (AddRef'd)
	Surface8* m_depthStencil = nullptr;	///< current (AddRef'd), may be null

	// State shadow (returned by the Get* methods exactly as set)
	DWORD m_renderStates[256] = {};
	DWORD m_textureStageStates[8][32] = {};
	std::map<DWORD, D3DMATRIX> m_transforms;
	D3DVIEWPORT8 m_viewport = {};
	D3DMATERIAL8 m_material = {};
	std::map<DWORD, D3DLIGHT8> m_lights;
	std::map<DWORD, BOOL> m_lightEnables;
	float m_clipPlanes[8][4] = {};
	D3DCLIPSTATUS8 m_clipStatus = {};
	IDirect3DBaseTexture8* m_textures[8] = {};
	IDirect3DVertexBuffer8* m_streams[16] = {};
	UINT m_streamStrides[16] = {};
	IDirect3DIndexBuffer8* m_indices = nullptr;
	UINT m_baseVertexIndex = 0;
	DWORD m_vertexShader = 0;
	DWORD m_pixelShader = 0;
	float m_vsConstants[96][4] = {};
	float m_psConstants[8][4] = {};
	D3DGAMMARAMP m_gamma = {};
	BOOL m_cursorVisible = FALSE;
	UINT m_currentPalette = 0;

	// Shader handles (vertex shader handles are odd, so they never collide with FVF codes)
	std::map<DWORD, std::vector<DWORD>> m_vertexShaderFunctions;
	std::map<DWORD, std::vector<DWORD>> m_vertexShaderDeclarations;
	std::map<DWORD, std::vector<DWORD>> m_pixelShaderFunctions;
	DWORD m_nextVertexShader = 1;
	DWORD m_nextPixelShader = 1;
	DWORD m_nextStateBlock = 1;

	GpuFormatCaps m_formatCaps;
	ResourceStats m_stats;

	// Diagnostics
	unsigned long long m_presents = 0;
	unsigned long long m_skippedDraws = 0;
	unsigned long long m_debugErrors = 0;
	unsigned long long m_debugWarnings = 0;
	std::set<int> m_unimplementedLogged;
};

} // namespace d3d8on11
