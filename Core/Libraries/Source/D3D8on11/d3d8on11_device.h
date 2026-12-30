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
#include "D3D8on11Ext.h"
#include "d3d8on11_profile.h"
#include "d3d8on11_selftest.h"
#include "d3d8on11_trace.h"

#include <set>
#include <tuple>
#include <unordered_map>
#include <string.h>

namespace d3d8on11
{

/// One port in the legacy shader registry (d3d8on11_legacy.cpp)
struct LegacyEntry
{
	unsigned long long hash;	///< FNV-1a 64 of the D3D8 token stream
	const char* name;
	bool vertex;
	const BYTE* code;	///< D3D11 bytecode of the HLSL port (shaders/legacy.hlsl)
	SIZE_T size;
	UINT textures;	///< pixel shaders: stages 0..textures-1 are sampled
	bool clampConstants;	///< pixel shaders: ps.1.x clamps c0..c7 to [-1, 1] (measured on D3D8, M8 / G21)
};

class NativeDevice8 final : public IDirect3DDevice8, public SelfTestAccess, public IRemasterD3D11Ext
{
public:
	NativeDevice8(NativeDirect3D8* parent, UINT adapter, HWND focusWindow, DWORD behaviorFlags);
	/// G56 (W3a): the device object's placement. By default it comes from the heap; the testing aid -d3d11DeviceOffset n
	/// places it n bytes (0..4080, a multiple of 16) after the start of a page of its own, so its members' addresses modulo
	/// 4096 (and so the CPU's 4K aliasing between them and other buffers) are the same in every run and every build.
	static void* operator new(size_t size);
	static void operator delete(void* p);
	static int s_placementOffset;	///< the offset used for the last device made (-1: the heap)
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
	TexCpuStats& TexStats() { return m_texStats; }	///< Phase 6 prerequisites 1-2 (G56: the device's last member)
	unsigned long long PresentCount() const { return m_presents; }
	Profiler& Profile() { return m_profile; }
	/// Phase 7 perf (PERF-FINDINGS.md P3): every GPU write into a static buffer or a texture comes here first, so the shadow
	/// casters recorded for OPAQUE's end are drawn into the map while their buffers and textures still hold what they drew with
	/// (never from inside PrepareDraw, whose bound-state cache a run would break: counted, expected 0)
	void BeforeGpuResourceWrite()
	{
		if (m_shadowDeferred.empty())
			return;
		if (m_inPrepareDraw || m_nativeDrawActive)	// never inside a native pass (BeginNativeDraw runs them first): counted, expected 0
			++m_shadowDeferredUnsafeWrites;
		else
			ShadowCasterFlushDeferred(true, true);
	}
	/// A recorded caster samples this view: the texture pool does not hand its texture to a new texture until the run
	bool ShadowDeferredUses(ID3D11ShaderResourceView* srv) const
	{
		for (const ShadowDeferredCaster& d : m_shadowDeferred)
			if (d.srv == srv)
				return true;
		return false;
	}
	/// Device loss: incremented each time a new D3D11 device replaces a lost one; resources rebuild their D3D11 copies
	/// when theirs were made under another generation (GpuTexture::EnsureGpu, GpuBuffer::EnsureGpu, Surface8).
	unsigned Generation() const { return m_generation; }
	/// M10b (G17): the inputs of the vertex constants, the pixel state or the output state changed, so the next draw builds
	/// them again; a draw whose inputs did not change since the last build skips the builder (its result would be the same).
	void TouchVertexState() { ++m_vsSerial; }
	void TouchPixelState() { ++m_psSerial; }
	void TouchAllState() { ++m_vsSerial; ++m_psSerial; ++m_outSerial; ++m_worldSerial; }
	/// M10b: D3D11 copies of freed plain textures (shader resource only, one face, at most 512 x 512), reused for a new
	/// texture of the same description. Take: true and the pool's references when one matches. Return: true when the pool
	/// took the references (false: the caller releases them).
	bool TakePooledTexture(const D3D11_TEXTURE2D_DESC& desc, ID3D11Texture2D** texture, ID3D11ShaderResourceView** srv);
	bool ReturnPooledTexture(const D3D11_TEXTURE2D_DESC& desc, ID3D11Texture2D* texture, ID3D11ShaderResourceView* srv);
	void ReleaseTexturePool();
	// M9: LockRect of surfaces that live on the GPU (lockable render targets, d3d8on11_targets.cpp)
	HRESULT LockGpuSurface(Surface8* s, std::vector<unsigned char>& bits, D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags, int& locks, DWORD& lockFlags);
	HRESULT UnlockGpuSurface(Surface8* s, std::vector<unsigned char>& bits, int& locks, DWORD lockFlags);

	// SelfTestAccess (-d3d8on11SelfTest)
	bool ReadTextureLevel(IDirect3DBaseTexture8* texture, UINT face, UINT level, std::vector<unsigned char>& gpu,
		std::vector<unsigned char>& expected, std::string& error) override;
	bool SampleTexture(IDirect3DTexture8* texture, std::vector<DWORD>& argb, std::string& error) override;
	bool ReadBuffer(IDirect3DResource8* buffer, std::vector<unsigned char>& gpu, std::vector<unsigned char>& cpu, std::string& error) override;
	std::string DescribeTexture(IDirect3DBaseTexture8* texture) override;
	int TextureCpuState(IDirect3DBaseTexture8* texture, bool makeGpuCopy) override;	///< Phase 6 prerequisite 2
	void DebugCounts(unsigned long long& errors, unsigned long long& warnings) override;
	std::string StatsLine() override;
	void NoteTextureMemory(bool log);	///< Phase 6 prerequisite 1: the textures' CPU copies (release summary, trace)
	void SetPassLogging(bool on) override { m_passLogSuspended = !on; }

	// W1: IRemasterD3D11Ext (D3D8on11Ext.h; d3d8on11_ext.cpp)
	UINT STDMETHODCALLTYPE Version() override;
	ID3D11Device* STDMETHODCALLTYPE GetDevice() override;
	ID3D11DeviceContext* STDMETHODCALLTYPE GetContext() override;
	void STDMETHODCALLTYPE MarkPass(RemasterPass pass, BOOL begin) override;
	BOOL STDMETHODCALLTYPE GetPassState(RemasterPassState* state) override;
	BOOL STDMETHODCALLTYPE SetPostSettings(const RemasterPostSettings* settings) override;
	BOOL STDMETHODCALLTYPE BeginNativeDraw() override;
	void STDMETHODCALLTYPE EndNativeDraw() override;
	// W2: the scene depth and the debug views (d3d8on11_depth.cpp)
	void STDMETHODCALLTYPE RequestSceneDepth(BOOL on) override;
	BOOL STDMETHODCALLTYPE GetSceneDepth(RemasterSceneDepth* depth) override;
	BOOL STDMETHODCALLTYPE SetDebugView(UINT view) override;
	// W3: the world target (d3d8on11_world.cpp)
	BOOL STDMETHODCALLTYPE SetWorldSettings(const RemasterWorldSettings* settings) override;
	BOOL STDMETHODCALLTYPE GetWorldInfo(RemasterWorldInfo* info) override;
	// Phase 6 prerequisite 2: IRemasterD3D11Ext version 4 (d3d8on11_resources.cpp)
	BOOL STDMETHODCALLTYPE DropTextureCpuCopy(IDirect3DBaseTexture8* texture) override;
	// F1: IRemasterD3D11Ext version 5, the post chain (d3d8on11_post.cpp)
	void STDMETHODCALLTYPE WorldSceneDone() override;
	// F3 chunk 2: IRemasterD3D11Ext version 9, the HDR settings (d3d8on11_hdr.cpp)
	BOOL STDMETHODCALLTYPE SetHdrSettings(const RemasterHdrSettings* settings) override;
	// W5/F5 chunk 2: IRemasterD3D11Ext version 12, the sun shadow map (d3d8on11_shadow.cpp)
	BOOL STDMETHODCALLTYPE SetShadowSettings(const RemasterShadowSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetShadowFrame(const RemasterShadowFrame* frame) override;
	// W5/F5 chunk 4: IRemasterD3D11Ext version 14 (d3d8on11_shadow.cpp)
	BOOL STDMETHODCALLTYPE SetShadowCasterMode(UINT mode) override;
	BOOL STDMETHODCALLTYPE SetShadowLights(const RemasterShadowLight* lights, UINT count) override;	// version 15
	// F6: IRemasterD3D11Ext version 16, soft particles (d3d8on11_soft.cpp)
	BOOL STDMETHODCALLTYPE SetSoftParticleSettings(const RemasterSoftParticleSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetSoftParticleFrame(BOOL armed) override;
	BOOL STDMETHODCALLTYPE SetSoftParticleClass(UINT cls) override;
	// F4 chunk 2: IRemasterD3D11Ext version 17, the ambient occlusion (d3d8on11_ao.cpp)
	BOOL STDMETHODCALLTYPE SetAoSettings(const RemasterAoSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetAoFrame(const RemasterAoFrame* frame) override;
	BOOL STDMETHODCALLTYPE WriteAoDepth(const char* path) override;	// F4 chunk 3
	// F7 chunk 2: IRemasterD3D11Ext version 18, normal maps on units and buildings (d3d8on11_normalmap.cpp)
	BOOL STDMETHODCALLTYPE SetNormalMapSettings(const RemasterNormalMapSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetNormalMapFrame(BOOL armed) override;
	BOOL STDMETHODCALLTYPE SetCompanionTextures(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* normal) override;
	BOOL STDMETHODCALLTYPE SetNormalMapTerrainLights(const RemasterNormalMapTerrainLights* lights) override;	// F7 chunk 3
	BOOL STDMETHODCALLTYPE SetNormalMapTerrainClass(UINT cls) override;	// F7 chunk 3b
	BOOL STDMETHODCALLTYPE SetCompanionRoughness(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* rough) override;	// F7 chunk 4
	// F8: IRemasterD3D11Ext version 19, water (d3d8on11_water.cpp)
	BOOL STDMETHODCALLTYPE SetWaterSettings(const RemasterWaterSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetWaterFrame(const RemasterWaterFrame* frame) override;
	BOOL STDMETHODCALLTYPE SetWaterDraw(UINT kind, float clock, DWORD shade) override;
	BOOL STDMETHODCALLTYPE SetWaterSky(const RemasterWaterSky* sky) override;	// chunk 3b
	UINT STDMETHODCALLTYPE WaterDrawsShaded() override;	// chunk 3c
	// F9: IRemasterD3D11Ext version 20, temporal anti-aliasing (d3d8on11_taa.cpp)
	BOOL STDMETHODCALLTYPE SetTaaSettings(const RemasterTaaSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetTaaFrame(UINT flags) override;
	BOOL STDMETHODCALLTYPE SetTaaObject(const RemasterTaaObject* object) override;
	// Look track: IRemasterD3D11Ext version 21, the evening sun's colour and cloud shadows (d3d8on11_shadow.cpp)
	BOOL STDMETHODCALLTYPE SetLookSettings(const RemasterLookSettings* settings) override;
	// fx track: IRemasterD3D11Ext version 22, lit particles (d3d8on11_fx.cpp)
	BOOL STDMETHODCALLTYPE SetFxSettings(const RemasterFxSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetFxFrame(const RemasterFxFrame* frame) override;
	// fog track: IRemasterD3D11Ext version 23, distance and low height haze (d3d8on11_fog.cpp)
	BOOL STDMETHODCALLTYPE SetFogFrame(const RemasterFogFrame* frame) override;
	// heat haze track: IRemasterD3D11Ext version 24 (d3d8on11_haze.cpp)
	BOOL STDMETHODCALLTYPE SetHazeFrame(const RemasterHazeFrame* frame) override;
	// cloudcore track: IRemasterD3D11Ext version 27 (d3d8on11_clouds.cpp)
	BOOL STDMETHODCALLTYPE SetCloudFrame(const RemasterCloudFrame* frame) override;
	BOOL STDMETHODCALLTYPE SetDayNightFrame(const RemasterDayNightFrame* frame) override;	// dncore track
	// dnlights track: IRemasterD3D11Ext version 29 (d3d8on11_nightlights.cpp)
	BOOL STDMETHODCALLTYPE SetNightLightFrame(const RemasterNightLightFrame* frame) override;
	BOOL STDMETHODCALLTYPE PrepareFeatures() override;	// prewarm: IRemasterD3D11Ext version 30 (d3d8on11_ext.cpp)
	BOOL STDMETHODCALLTYPE SetWaterBed(const RemasterWaterBed* bed) override;	// version 31 (d3d8on11_water.cpp)
	BOOL STDMETHODCALLTYPE SetTerrainNormals(const RemasterTerrainNormals* normals) override;	// version 32 (d3d8on11_shadow.cpp)
	// sky track: IRemasterD3D11Ext version 25 (d3d8on11_sky.cpp)
	BOOL STDMETHODCALLTYPE SetSkyFrame(const RemasterSkyFrame* frame) override;
	// small visuals track: IRemasterD3D11Ext version 26 (d3d8on11_smallvis.cpp)
	BOOL STDMETHODCALLTYPE SetSmallVisSettings(const RemasterSmallVisSettings* settings) override;
	BOOL STDMETHODCALLTYPE SetCompanionTeamGlow(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* glow) override;	// small visuals track
	// SelfTestAccess (W2)
	bool ReadSceneDepth(std::vector<float>& linear, UINT& width, UINT& height, std::string& error) override;
	// SelfTestAccess (W3c, G53; d3d8on11_pixelhistory.cpp)
	bool ReadTargetSamples(UINT x, UINT y, UINT width, UINT height, std::vector<float>& rgba, UINT& samples, std::string& error) override;
	// SelfTestAccess (G64 chunk 2; d3d8on11_world.cpp)
	void MsaaAverageCheck(bool on, unsigned long long counts[5]) override;
	// SelfTestAccess (F9 diagnostics; d3d8on11_taa.cpp)
	bool TaaProbe(UINT x, UINT y, std::string& line) override;

private:
	/// W1: the bookkeeping of MarkPass; false when the call was refused (a mismatch), so nothing else may follow it
	bool RecordPass(RemasterPass pass, BOOL begin);
	// W2: scene depth (d3d8on11_depth.cpp)
	bool SceneDepthWanted() const { return m_depthRequests != 0 || m_debugView == REMASTER_DEBUG_VIEW_DEPTH; }
	void SceneDepthAtMarker(RemasterPass pass, BOOL begin);	///< called by MarkPass after an accepted marker while SceneDepthWanted()
	void ResolveSceneDepth();	///< the end of OPAQUE: the scene depth into m_linearDepth
	void DrawDebugView();	///< the end of WORLD: the debug view over the world
	bool EnsureSceneDepthObjects();	///< false (logged once) when an object cannot be created
	void BindDepthPass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv, UINT srvSlot, ID3D11RenderTargetView* rtv);	///< common state of the two passes
	void EndDepthPass(UINT srvSlot);	///< puts the D3D8 targets back and makes the next D3D8 draw bind its state again
	void ReleaseSceneDepth();	///< size-dependent and device objects (ReleaseSizeDependent)
	void LogSceneDepthSummary();	///< device release
	// W3: the world target (d3d8on11_world.cpp)
	void WorldTargetAtMarker(BOOL begin);	///< MarkPass(WORLD): begin draws the world into the world target, end writes it back
	void BeginWorldTarget();
	void EndWorldTarget(const char* why);	///< why: null at WORLD's end, else the reason it is ended early (logged once)
	bool EnsureWorldObjects();	///< false (logged once) when an object cannot be created
	/// The one conversion blit between the back buffer and the world target (shaders/worldtarget.hlsl): per sample with MSAA;
	/// rect null = the whole target. mode: WORLD_BLIT_COPY, WORLD_BLIT_TONEMAP (exposure and tonemap) or WORLD_BLIT_RANGE.
	void WorldBlit(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, UINT mode, const RECT* rect, bool average = false);
	bool WorldAverages() const;	///< the world target's samples are averaged when they go to the back buffer (RemasterWorldResolve)
	/// W3a: this blit between the back buffer and the 8-bit twin target is a plain copy (CopyResource, bit for bit)
	bool WorldCopiesExactly(UINT mode, bool average) const;
	void WorldCopy(ID3D11Texture2D* dst, ID3D11Texture2D* src);	///< CopyResource between the back buffer and its twin
	/// A D3D8 read of the back buffer while WORLD is drawn into the world target: the back buffer gets the world target's
	/// 8-bit picture first (SingleSampled calls it).
	void SyncBackBufferFromWorld();
	/// W3b: inside WORLD with the 8-bit twin (exposure 1, samples one by one) a read of the back buffer reads the twin: the
	/// texture to read (counted as a converted read), else null (then SyncBackBufferFromWorld applies).
	ID3D11Texture2D* WorldTwinForRead();
	/// W3b: at WORLD's end the twin and the back buffer change places (textures and views; the D3D8 back buffer's texture).
	void SwapBackBufferWithTwin();
	/// A D3D8 write into the back buffer while WORLD is drawn into the world target: before (the rest of the back buffer is
	/// the world's picture) and after it (the written rectangle goes into the world target).
	void BeforeBackBufferWrite();
	void AfterBackBufferWrite(const RECT& rect);
	/// W3c (G53): the output state being built (D3D8 blend, depth and stencil writes) draws into the HDR world target with MSAA
	/// and the 8-bit target's rule applies to it (RemasterWorldMsaaBlend PIXEL): ApplyOutputState sets m_outMsaaBlend from it
	bool WorldMsaaBlendWanted(bool blend, DWORD src, DWORD dst, DWORD op, bool stencilTest, bool depthWrites, bool stencilWrites, bool points);
	/// W3c (G53): after such a draw, the same primitives twice more (shaders/worldtarget.hlsl): every pixel the draw covered fully
	/// (inside it, depth and stencil passed in every sample) is set to the average of its samples, as the 8-bit target
	/// blends it; partly covered pixels keep their per-sample blend
	void WorldMsaaBlendAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex);
	/// G64 chunk 3 (docs\DX11_DESIGN.md section 0.61): consecutive fix-ups inside the Terrain pass form a run whose passes 2
	/// and 3 are drawn once at its end. A draw call that does not join the open run closes it first (MsaaRunBeforeDraw, with
	/// the draw's bound state put back); so does everything else that reads or writes the world target, changes the targets
	/// or the pass, or presents (MsaaRunClose). Both are one test while no run is open.
	void MsaaRunBeforeDraw(bool fan) { if (m_msaaRun.open) MsaaRunBeforeDrawSlow(fan); }
	void MsaaRunClose() { if (m_shadowCasterTargetBound) ShadowCasterTargetRestore(); if (m_msaaRun.open) MsaaRunFlush(); }	// W5/F5 chunk 4: and a cast-only run's shadow map binding (every target change, copy, clear and present comes here first)
	void MsaaRunBeforeDrawSlow(bool fan);
	void MsaaRunFlush();	///< passes 2 and 3 of the open run, then the bound state (m_bound) put back
	bool MsaaMergeHere() const;	///< a fix-up now may join a run: merging on, the Terrain pass innermost inside World
	void ReleaseWorldTarget();	///< size-dependent and device objects (ReleaseSizeDependent)
	void ReleaseWorldColor();	///< the world target itself (its memory), when the settings go back to the back buffer
	/// The sum of the counters of everything that writes into the back buffer apart from Clear (draws, copies, writes, native
	/// draws, the debug view, the world target's blits, the device generation): unchanged since a full Clear of the back
	/// buffer means the back buffer still holds only the clear colour, so WORLD's begin clears the world target with it
	/// instead of copying the back buffer (the same values, one full-screen pass less).
	unsigned long long BackBufferWriteSignature() const
	{
		return m_draws + m_gpuCopies + m_gpuWrites + m_nativeDraws + m_depthDebugDraws + m_worldBlitWrites + m_generation + m_postWrites;
	}
	void NoteBackBufferClear(bool full, const float color[4]);	///< Clear of the back buffer itself (d3d8on11_targets.cpp)
	void LogWorldTargetSummary();	///< device release
	// W4: render scale (d3d8on11_world.cpp)
	/// A separate world target is wanted: the settings ask for one (LDR, HDR) or for a render scale
	/// rscale: the depth buffer of the world's scene when it is the bound depth target: the automatic one, or inside the scaled
	/// world (W4) the scaled world's own (when shaders can read it); nullptr for any other target (a render target texture, a substitute depth buffer)
	ID3D11Texture2D* BoundSceneDepth() const
	{
		ID3D11Texture2D* depth = m_targetScaled ? (m_worldDepthSRV ? m_worldDepth : nullptr) : m_sceneDepth;	// a scaled world without its view: none
		return depth && m_targetDepthResource == (ID3D11Resource*)depth ? depth : nullptr;
	}
	bool WorldTargetWanted() const { return m_worldSettings.target != REMASTER_WORLD_TARGET_BACKBUFFER || m_worldSettings.renderScale > 1.0f; }
	/// Makes the scaled world (colour, depth/stencil, the MSAA resolve and the downsample's view) at width x height
	HRESULT CreateScaledWorld(UINT width, UINT height, DXGI_FORMAT format, const char*& what);
	/// The scaled world into the back buffer (resolve with MSAA, then the area-weighted downsample)
	void RenderScaleDown();
	/// The back buffer (rect: one rectangle of it, null = all) into the scaled world (nearest, sample by sample with MSAA)
	void RenderScaleUp(const RECT* rect);
	/// One full-screen pass of the render-scale shaders into dst, limited to the viewport rectangle
	void RenderScalePass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* src, UINT slot, ID3D11RenderTargetView* dst, const D3D11_VIEWPORT& vp,
		const float constants[8]);
	/// The scaled world's first pixel column / row of the back buffer's column / row v (the one whose centre lies in it)
	LONG ScaledEdgeX(LONG v) const;
	LONG ScaledEdgeY(LONG v) const;
	// W4 (G59): the scale twins of render-target textures of the back buffer's size (GpuTexture::ScaleTwin)
	/// The texture behind s when it gets a twin here: a level-0 colour render target of the back buffer's size, one sample,
	/// while the scaled world is in effect; else null
	GpuTexture* ScaleTwinCandidate(Surface8* s) const;
	/// Makes the twin at the scaled world's size when it has none (or another size); false (logged once) when it cannot
	bool ScaleTwinEnsure(GpuTexture* g, Surface8* level);
	/// The twin becomes the target in the texture's place: made, and filled from the texture when it does not hold its contents
	bool ScaleTwinBind(GpuTexture* g, Surface8* level);
	/// Before the texture's own copy is read or written: the twin downsampled into it when it is older
	void ScaleTwinRead(Surface8* s);
	/// After a write into the texture's own copy (rectangles of it): the written pixels into the twin, nearest
	void ScaleTwinAfterWrite(Surface8* s, const std::vector<RECT>& rects, const std::vector<POINT>& points);
	/// The texture is drawn into at its own size again: downsampled when older, the twin no longer holds its contents
	void ScaleTwinRetire(Surface8* s);
	/// The heat haze's CopyRects of the back buffer inside the scaled world: the twin gets the scaled world's pixels
	void ScaleTwinFromWorld(GpuTexture* g, Surface8* level, const std::vector<RECT>& rects, const std::vector<POINT>& points);
	void ScaleTwinDown(GpuTexture* g, Surface8* level);	///< the twin into the texture's own copy (area-weighted, as the world's)
	void ScaleTwinUp(GpuTexture* g, const RECT* rect);	///< the texture's own copy (rect: one rectangle of it) into the twin, nearest
	// F1: the post chain (d3d8on11_post.cpp). Nothing is made or run while m_postSettings.postAA is off.
	bool EnsurePostObjects(UINT postAA);	///< false (logged once) when an object cannot be created
	/// One full-screen pass of the post chain: the shader resources from slot 0 (count of them) into rtv
	void PostPass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* const* srvs, UINT count, ID3D11RenderTargetView* rtv);
	void ReleasePostChain();	///< size-dependent and device objects (ReleaseSizeDependent)
	void LogPostSummary();	///< device release
	// Testing aid -d3d11PixelHistory x,y (G53, d3d8on11_pixelhistory.cpp): off unless m_phEnabled
	void PixelHistoryInit();	///< reads the switch (CreateDevice)
	bool PixelHistoryEnsure();	///< false (logged once) when an object cannot be created
	void PixelHistoryRelease();	///< size-dependent and device objects (ReleaseSizeDependent)
	void PixelHistorySceneChanged();	///< W3b: the back buffer's texture changed (the twin's swap): its view is made again
	void PixelHistoryProbe();	///< copies the pixel's samples of the bound colour target, labelled with m_phPending
	void PixelHistoryEvent(const char* label);	///< probe, then label becomes the pending event
	void PixelHistoryDraw(D3DPRIMITIVETYPE type, UINT primitiveCount);	///< probe, then this draw (its states) is the pending event
	void PixelHistoryPresent();	///< probe, read the frame's history back, log it when the frame repeats the one before
	// W1: pass markers (d3d8on11_ext.cpp)
	void NotePassFrame();	///< Present: closes the frame's pass sequence (counts, the -d3d8trace log line)
	void NotePassTargetChange();	///< SetRenderTarget changed the colour target
	void NotePassBackBufferRead();	///< a CopyRects or LockRect read of the back buffer
	void NotePassEvent(const char* token);	///< appends to the frame's sequence (only while the log is on)
	void LogPassSummary();	///< device release
	// Drawing: fixed-function emulation and D3D11 state caches (d3d8on11_draw.cpp, milestone M4)
	struct RingBuffer
	{
		ID3D11Buffer* buffer = nullptr;
		UINT size = 0;
		UINT pos = 0;
		UINT bind = 0;
	};
	struct SamplerKey
	{
		DWORD address[3];
		DWORD mag, min, mip;
		DWORD anisotropy;
		DWORD minLod;	///< max(D3DTSS_MAXMIPLEVEL, texture LOD)
		DWORD lodBias;	///< float bits
		DWORD border;
		bool operator<(const SamplerKey& o) const { return memcmp(this, &o, sizeof(*this)) < 0; }
		bool operator==(const SamplerKey& o) const { return memcmp(this, &o, sizeof(*this)) == 0; }
	};
	struct BoundState
	{
		ID3D11InputLayout* layout;
		ID3D11Buffer* vb;
		UINT vbStride, vbOffset;
		ID3D11Buffer* ib;
		DXGI_FORMAT ibFormat;
		UINT ibOffset;
		D3D11_PRIMITIVE_TOPOLOGY topology;
		ID3D11BlendState* blend;
		UINT sampleMask;
		ID3D11DepthStencilState* depth;
		UINT stencilRef;
		ID3D11RasterizerState* raster;
		ID3D11ShaderResourceView* srv[16];	///< 0..7: 2D textures, 8..15: cube textures of stages 0..7
		ID3D11SamplerState* sampler[8];
		D3D11_VIEWPORT viewport;
		ID3D11VertexShader* vs;
		ID3D11GeometryShader* gs;
		ID3D11PixelShader* ps;
		ID3D11RenderTargetView* rtv;	///< M9: the bound targets (BindTargets chooses them)
		ID3D11DepthStencilView* dsv;
		bool valid;	///< false: everything is rebound on the next draw
	};
	/// A D3D8 shader handle whose token stream is in the legacy shader registry (d3d8on11_legacy.cpp). The D3D11 objects
	/// are created on first use and released with the other draw objects (Reset); the entry lives as long as the handle.
	struct LegacyShader
	{
		const LegacyEntry* entry = nullptr;
		ID3D11VertexShader* vs = nullptr;
		ID3D11PixelShader* ps = nullptr;
		ID3D11InputLayout* layout = nullptr;	///< vertex shaders: from the D3DVSD declaration
		bool failed = false;
		UINT unboundLogged = 0;	///< pixel shaders: stages already logged as sampled without a texture (M8)
	};
	enum DrawSkip { SKIP_NOT_READY, SKIP_RENDER_TARGET, SKIP_VERTEX_SHADER, SKIP_NO_STREAM, SKIP_NO_INDICES, SKIP_VIEWPORT, SKIP_COUNT };

	bool InitDrawing();
	void ReleaseDrawing();
	void InvalidateBoundState() { m_bound.valid = false; }
	bool PrepareDraw(D3DPRIMITIVETYPE type, UINT primitiveCount);	///< false: the draw is skipped (counted and logged)
	void Skip(DrawSkip reason);
	ID3D11InputLayout* InputLayout(DWORD fvf);
	void ApplyVertexConstants(DWORD fvf);
	void ApplyVertexMatrices();	///< M10b: FFVSMatrices (slot b2), see m_worldSerial
	UINT BuildLights(const D3DMATRIX& view, void* outLights);	///< FFLightConstants[MAX_ACTIVE_LIGHTS] (d3d8on11_draw.cpp)
	void BuildRestOfVertexConstants(void* constants, DWORD fvf, bool rhw, const D3DMATRIX& view);	///< FFVSConstants
	/// legacyTextures >= 0: a D3D8 pixel shader port samples stages 0..n-1; pointSprite: a point list with POINTSPRITEENABLE
	void ApplyPixelState(int legacyTextures, bool pointSprite);
	LegacyShader* FindLegacyShader(bool pixel, DWORD handle);	///< null when the handle is not in the registry
	void ForgetLegacyShader(bool pixel, DWORD handle);
	void ReleaseLegacyShaders();
	void UploadLegacyConstants(bool vertex, bool clampPixelConstants = false);
	void NoteUnboundStages(LegacyShader& shader);	///< M8: logs (once per stage) and counts ports that sample a stage without a texture
	ID3D11InputLayout* DeclarationLayout(DWORD handle, const BYTE* code, SIZE_T size);
	void ApplyOutputState(bool points);	///< points: point lists are never culled (they are drawn as quads by gs_point)
	UINT StageWrapMask(UINT stage) const;	///< D3DRS_WRAPn of the stage's texture coordinate set
	ID3D11SamplerState* Sampler(const SamplerKey& key);
	bool RingAppend(RingBuffer& ring, const void* data, UINT bytes, UINT align, UINT& offset);
	void BindVertexBuffer(ID3D11Buffer* vb, UINT stride, UINT offset);
	void BindIndexBuffer(ID3D11Buffer* ib, DXGI_FORMAT format, UINT offset);
	void SetTopology(D3D11_PRIMITIVE_TOPOLOGY topology);
	bool DrawFan(UINT primitiveCount, const void* indices, bool index32, UINT firstVertex, INT baseVertex);
	const D3DMATRIX& Transform(DWORD state) const;
	D3DMATRIX& TransformSlot(DWORD state);	///< M10b: storage of a transform (identity until set)
	void ResolveScene();
	/// The view format of the MSAA resolve of a B8G8R8A8 target: sRGB (gamma-correct, as NVIDIA's D3D8 driver resolves,
	/// G15) when the GPU supports it, else UNORM (linear; logged once).
	DXGI_FORMAT ResolveFormat();

	// M9 render targets (d3d8on11_targets.cpp)
	/// Binds the D3D8 render target and depth surface (m_renderTarget, m_depthStencil) to the context: their views, or a
	/// substitute depth buffer when D3D11 cannot pair the two (sizes or sample counts differ, see SetRenderTarget).
	void BindTargets();
	/// A depth buffer of the render target's size and sample count that stands in for a larger D3D8 depth surface.
	ID3D11DepthStencilView* SubstituteDepth(Surface8* depth, UINT width, UINT height, UINT samples);
	void ReleaseTargets();	///< substitutes, blit objects and resolve scratch (device release and Reset)
	/// The single-sampled D3D11 texture holding a surface's contents: the surface itself, or a resolved copy (MSAA,
	/// gamma-correct like the D3D8 driver's back buffer resolve). Null when the surface has no GPU contents.
	ID3D11Texture2D* SingleSampled(Surface8* s, UINT& subresource);
	/// Reads a GPU surface (resolved) into tightly packed rows of its D3D8 format.
	bool ReadSurface(Surface8* s, std::vector<unsigned char>& bytes, std::string& error);
	/// GPU to GPU copy of one rectangle (CopyRects): CopySubresourceRegion when the DXGI formats are copy-compatible,
	/// else a point-exact draw (shaders/blit.hlsl).
	HRESULT CopyGpuRect(ID3D11Texture2D* src, UINT srcSub, const RECT& rect, Surface8* dst, POINT point);
	/// CPU rows (D3D8 format) into a GPU surface.
	HRESULT WriteGpuRect(const unsigned char* bits, UINT pitch, const RECT& rect, Surface8* dst, POINT point);
	bool BlitRect(ID3D11Texture2D* src, UINT srcSub, const RECT& rect, ID3D11RenderTargetView* dst, POINT point);
	/// D3D8 copies between surfaces of one format, and of the same size for every rectangle.
	HRESULT CopyRectsImpl(Surface8* src, CONST RECT* rects, UINT count, Surface8* dst, CONST POINT* points);
	void NoteRenderState(DWORD state, DWORD value);
	void NoteShaderCreated(bool pixel, DWORD handle);	///< legacy shader registry (d3d8on11_legacy.cpp)

	~NativeDevice8();
	void AttachDevice(ID3D11Device* device, ID3D11DeviceContext* context);
	HRESULT CreateSwapChain();
	void NoteDeviceLost(HRESULT hr, const char* where);
	HRESULT RecreateDevice();
	HRESULT CreateSizeDependent();
	void ReleaseSizeDependent();
	void ChoosePresentMode();
	void WaitFrameLatency();	///< waits on the frame latency object (after Present, or at BeginScene with -d3d11LatencyWaitAtBeginScene)
	UINT SwapBufferCount(bool flipModel, bool windowed) const;	///< G46: 8 in a window, 3 in fullscreen (flip model), 1 (copy model)
	void PlaceFullscreenWindow();	///< M10: fullscreen window geometry as D3D8's exclusive mode gives it
	void TrackFullscreenFocus();	///< M10: minimise the fullscreen window when it loses the focus, as D3D8's exclusive mode does
	void ApplyFullscreenMode();	///< G40 (M10c): fullscreen at another size than the desktop's changes the display mode, as D3D8 does
	void RestoreDisplayMode();	///< G40 (M10c): puts the desktop's display mode back (window, focus loss, release)
	bool CurrentMonitorRect(RECT& rc) const;	///< G40: the D3D8 adapter's monitor in its current display mode
	bool ApplyGamma(ID3D11Texture2D* frame);	///< M10: the frame into the swap chain through the D3D8 gamma ramp
	void ReleaseGamma();
	void WriteProfile();
	void CloseProfile();
	/// M10b (-d3d11Profile): GPU time per frame (timestamps) and pipeline statistics, and the slow-frame file
	void BeginGpuFrame();
	void EndGpuFrame();
	void PollGpuFrames(bool wait);
	void ReleaseGpuTimers();
	void NoteProfileFrame();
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
	// Present semantics (G25), from the D3D8 present parameters: see ChoosePresentMode
	UINT m_swapChainFlags = 0;	///< DXGI_SWAP_CHAIN_FLAG_*, the same at creation and in ResizeBuffers
	UINT m_syncInterval = 0;	///< IDXGISwapChain::Present SyncInterval
	UINT m_presentFlags = 0;	///< IDXGISwapChain::Present Flags (DXGI_PRESENT_ALLOW_TEARING or 0)
	HANDLE m_frameLatencyWait = nullptr;	///< IDXGISwapChain2::GetFrameLatencyWaitableObject (owned)
	UINT m_frameLatency = 1;
	DXGI_SWAP_EFFECT m_swapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;	///< the swap chain's effect (G46: copy model in a window, see CreateSwapChain)
	UINT m_swapBufferCount = 0;	///< the swap chain's buffer count
	bool m_latencyWaitPending = false;	///< -d3d11LatencyWaitAtBeginScene: Present left the frame latency wait to the next BeginScene
	unsigned long long m_frameWaitTimeouts = 0;
	unsigned long long m_occludedPresents = 0;
	// Device loss (R8, see TestCooperativeLevel)
	bool m_lost = false;	///< the D3D11 device was removed or reset: D3DERR_DEVICELOST / DEVICENOTRESET until Reset
	bool m_forcedLoss = false;	///< the loss was simulated by -d3d11ForceDeviceLost
	unsigned m_generation = 1;
	unsigned long long m_deviceLosses = 0;
	unsigned long long m_lostPresents = 0;
	unsigned long long m_lostDraws = 0;
	// Fullscreen focus (TrackFullscreenFocus)
	bool m_hadFocus = false;	///< the fullscreen window was the foreground window at the last present
	bool m_minimizedOnFocusLoss = false;	///< minimised by TrackFullscreenFocus; placed again when it has the focus again
	unsigned long long m_focusMinimizes = 0;
	// G40: display mode changed by ApplyFullscreenMode (CDS_FULLSCREEN: temporary, never written to the registry)
	bool m_modeChanged = false;
	bool m_modeRestoredOnFocusLoss = false;	///< TrackFullscreenFocus put the desktop's mode back; set again with the focus
	WCHAR m_modeDevice[32] = {};	///< the output whose mode was changed (DXGI_OUTPUT_DESC::DeviceName)
	unsigned long long m_modeChanges = 0;
	Profiler m_profile;
	struct GpuTimer
	{
		ID3D11Query* disjoint = nullptr;
		ID3D11Query* begin = nullptr;
		ID3D11Query* end = nullptr;
		ID3D11Query* stats = nullptr;
		bool open = false;	///< begun, not yet ended
		bool pending = false;	///< ended, not yet read back
	};
	static const int GPU_TIMERS = 8;
	GpuTimer m_gpuTimers[GPU_TIMERS];
	int m_gpuTimerNext = 0;
	int m_gpuTimerOpen = -1;
	ID3D11Texture2D* m_swapBuffer = nullptr;
	ID3D11Texture2D* m_sceneColor = nullptr;	///< game's back buffer (with the game's MSAA)
	ID3D11RenderTargetView* m_sceneRTV = nullptr;
	ID3D11Texture2D* m_sceneResolved = nullptr;	///< MSAA only: the resolved scene (Present, back buffer reads)
	ID3D11Texture2D* m_sceneDepth = nullptr;	///< auto depth/stencil, D24S8 on R24G8_TYPELESS
	ID3D11DepthStencilView* m_sceneDSV = nullptr;
	UINT m_sampleCount = 1;

	Surface8* m_backBuffer = nullptr;	///< device-owned D3D8 view of the scene colour target
	Surface8* m_autoDepth = nullptr;	///< device-owned D3D8 view of the scene depth buffer
	Surface8* m_renderTarget = nullptr;	///< current (AddRef'd)
	Surface8* m_depthStencil = nullptr;	///< current (AddRef'd), may be null

	// M9: what BindTargets bound for m_renderTarget / m_depthStencil
	ID3D11RenderTargetView* m_targetRTV = nullptr;	///< not owned
	ID3D11DepthStencilView* m_targetDSV = nullptr;	///< not owned (the surface's, or a substitute)
	ID3D11Resource* m_targetResource = nullptr;	///< the render target's texture (a texture bound to a stage that is also the target reads nothing)
	ID3D11Resource* m_targetDepthResource = nullptr;
	UINT m_targetWidth = 0, m_targetHeight = 0;
	bool m_targetNoAlpha = false;	///< the back buffer is X8R8G8B8 and is the target: alpha writes are masked
	// small visuals track (d3d8on11_smallvis.cpp). All zero = nothing changes.
	RemasterSmallVisSettings m_smallVis = {};
	bool m_targetMsaa = false;	///< BindTargets: the bound colour target is multisampled
	UINT m_psBuiltA2C = 0;	///< the alpha-to-coverage mode the pixel constants were last built with
	unsigned long long m_smallVisSkyDraws = 0, m_smallVisA2CDraws = 0;	///< summary
	unsigned long long m_smallVisGlowLinks = 0, m_smallVisGlowDraws = 0;	///< summary (team colour glow maps)
	unsigned long long m_smallVisSkySkipLights = 0, m_smallVisSkySkipDark = 0;	///< summary: hemisphere ambient skipped (too many lights / no ambient)
	float m_smallVisSkyAmbientMax = 0.0f;	///< summary: the brightest ambient channel the hemisphere ambient shaped
	/// 1 when the draw about to be made gets alpha to coverage (see RemasterSmallVisSettings), else 0
	UINT SmallVisAlphaMode() const;
	/// summary: why alpha-tested draws did not get alpha to coverage (0 no MSAA target, 1 not the world pass, 2 alpha func, 3 blended, 4 no depth write / no colour, 5 reference < 8)
	unsigned long long m_smallVisA2CMiss[6] = {};
	void SmallVisCountA2CMiss();
	/// the hemisphere ambient: rewrites the ambient and appends the two lights (constants = FFVSConstants; returns the light count)
	UINT SmallVisSkyAmbient(const D3DMATRIX& view, float* globalAmbient, void* lights, UINT count);
	void LogSmallVisSummary();	///< device release
	struct SubstituteDepthBuffer
	{
		UINT width, height, samples;
		DXGI_FORMAT typeless, dsvFormat;
		ID3D11Texture2D* texture;
		ID3D11DepthStencilView* dsv;
	};
	std::vector<SubstituteDepthBuffer> m_substitutes;
	ID3D11Texture2D* m_resolveScratch = nullptr;	///< MSAA render-target surfaces resolved for reads and copies
	ID3D11VertexShader* m_blitVS = nullptr;
	ID3D11PixelShader* m_blitPS = nullptr;
	ID3D11Buffer* m_blitConstants = nullptr;
	ID3D11Texture2D* m_frontCopy = nullptr;	///< GetFrontBuffer: the last presented frame (kept once GetFrontBuffer was called)
	unsigned long long m_targetDraws = 0;	///< draws into a render target other than the back buffer
	unsigned long long m_targetChanges = 0;	///< SetRenderTarget calls that changed the colour target
	unsigned long long m_depthSubstitutions = 0;	///< SetRenderTarget pairs bound with a substitute depth buffer
	unsigned long long m_gpuCopies = 0;	///< CopyRects rectangles GPU to GPU
	unsigned long long m_gpuReads = 0;	///< CopyRects / LockRect reads of GPU surfaces
	unsigned long long m_gpuWrites = 0;	///< CopyRects / UpdateTexture writes from the CPU into GPU surfaces
	unsigned long long m_targetFailures = 0;	///< SetRenderTarget calls refused like D3D8 refuses them

	// State shadow (returned by the Get* methods exactly as set)
	DWORD m_renderStates[256] = {};
	DWORD m_textureStageStates[8][32] = {};
	/// M10b: D3DTS_VIEW .. D3DTS_WORLDMATRIX(255) in a flat array (a std::map lookup per transform per draw was a G17
	/// hotspot); other values in the map. All start as the identity, which Get/Transform return for a transform never set.
	static const DWORD TRANSFORM_SLOTS = 512;
	D3DMATRIX m_transformArray[TRANSFORM_SLOTS];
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
	bool m_gammaActive = false;	///< M10: the ramp is not the identity (applied in fullscreen, as D3D8 does)
	bool m_gammaDirty = true;	///< the ramp texture must be uploaded again
	ID3D11VertexShader* m_gammaVS = nullptr;
	ID3D11PixelShader* m_gammaPS = nullptr;
	ID3D11Texture2D* m_gammaRamp = nullptr;	///< 256 x 3 R16_UNORM
	ID3D11ShaderResourceView* m_gammaRampSRV = nullptr;
	ID3D11RenderTargetView* m_swapRTV = nullptr;	///< size-dependent
	ID3D11ShaderResourceView* m_gammaSourceSRV = nullptr;	///< size-dependent: the frame Present copies
	unsigned long long m_gammaPresents = 0;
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

	// Drawing (d3d8on11_draw.cpp)
	ID3D11VertexShader* m_ffVS = nullptr;
	ID3D11PixelShader* m_ffPS = nullptr;
	ID3D11PixelShader* m_ffPS1 = nullptr;	///< M10b (G44): ps_main1, at most one active stage
	ID3D11PixelShader* m_ffPS2 = nullptr;	///< ps_main2, at most two
	UINT m_psStages = 8;	///< active stages of the last ApplyPixelState build (FFPSConstants flags.x)
	ID3D11GeometryShader* m_ffGSPoint = nullptr;	///< M7: point sizes and point sprites
	ID3D11GeometryShader* m_ffGSWrap = nullptr;	///< M7: D3DRS_WRAPn
	ID3D11Buffer* m_vsConstants11 = nullptr;
	ID3D11Buffer* m_vsMatrices11 = nullptr;	///< M10b: FFVSMatrices, slot b2
	ID3D11Buffer* m_psConstants11 = nullptr;
	ID3D11Buffer* m_vertexDefaults = nullptr;
	ID3D11SamplerState* m_defaultSampler = nullptr;	///< bound to sampler slots no stage uses	///< slot 1: values for the vertex elements an FVF does not have
	RingBuffer m_ringVB;	///< DrawPrimitiveUP / DrawIndexedPrimitiveUP vertices
	RingBuffer m_ringIB;	///< UP indices and triangle fans converted to lists
	std::vector<unsigned char> m_vsShadow;	///< last FFVSConstants uploaded
	std::vector<unsigned char> m_psShadow;	///< last FFPSConstants uploaded
	std::vector<unsigned char> m_vsBuild;
	std::vector<unsigned char> m_psBuild;
	// M10b (G17): skipping builders whose inputs did not change (TouchVertexState and the others), and caches of results
	unsigned long long m_vsSerial = 1, m_psSerial = 1, m_outSerial = 1;
	unsigned long long m_worldSerial = 1;	///< D3DTS_WORLD (feeds only FFVSMatrices)
	unsigned long long m_matBuiltWorldSerial = 0, m_matBuiltVsSerial = 0;	///< FFVSMatrices built for these serials (0: build)
	float m_matShadow[3][16] = {};	///< last FFVSMatrices uploaded
	bool m_matShadowValid = false;
	unsigned long long m_vsBuiltSerial = 0, m_psBuiltSerial = 0, m_outBuiltSerial = 0;	///< 0: build on the next draw
	DWORD m_vsBuiltFvf = 0;
	int m_psBuiltLegacyTextures = 0;
	bool m_psBuiltPointSprite = false;
	bool m_outBuiltPoints = false;
	UINT m_outBuiltA2C = 0;	///< Perf (A5): the alpha-to-coverage mode the output state was last built with
	unsigned long long m_lightSerial = 1;	///< SetLight / LightEnable
	unsigned long long m_lightCacheSerial = 0;	///< 0: not built
	D3DMATRIX m_lightCacheView = {};
	UINT m_lightCacheCount = 0;
	std::vector<unsigned char> m_lightCache;	///< FFLightConstants[MAX_ACTIVE_LIGHTS] in view space
	bool m_matrixCacheValid = false;
	D3DMATRIX m_matrixCacheIn[3] = {};	///< world, view, projection the products below were made from
	float m_matrixCacheOut[3][16] = {};	///< world * view * projection, world * view, normal matrix
	DWORD m_lastLayoutFvf = 0;
	ID3D11InputLayout* m_lastLayout = nullptr;	///< InputLayout(m_lastLayoutFvf), null: no entry
	unsigned long long m_vsSkips = 0, m_psSkips = 0, m_outSkips = 0;	///< draws that skipped the builder (profile)
	struct PooledTexture
	{
		D3D11_TEXTURE2D_DESC desc;
		ID3D11Texture2D* texture;
		ID3D11ShaderResourceView* srv;
	};
	std::vector<PooledTexture> m_texturePool;	///< oldest first
	unsigned long long m_texturePoolHits = 0;
	std::map<DWORD, ID3D11InputLayout*> m_inputLayouts;
	std::map<unsigned long long, ID3D11BlendState*> m_blendStates;
	std::map<unsigned long long, ID3D11DepthStencilState*> m_depthStates;
	std::map<unsigned long long, ID3D11RasterizerState*> m_rasterStates;
	std::map<SamplerKey, ID3D11SamplerState*> m_samplers;
	SamplerKey m_lastSamplerKey[8] = {};
	ID3D11SamplerState* m_lastSampler[8] = {};
	BoundState m_bound = {};
	bool m_drawReady = false;
	std::map<DWORD, LegacyShader> m_legacyVS;	///< by vertex shader handle
	std::map<DWORD, LegacyShader> m_legacyPS;	///< by pixel shader handle
	ID3D11Buffer* m_vsLegacyConstants11 = nullptr;	///< c0..c95 (slot b1)
	ID3D11Buffer* m_psLegacyConstants11 = nullptr;	///< c0..c7 (slot b1)
	bool m_vsConstantsDirty = true;
	bool m_psConstantsDirty = true;
	bool m_psConstantsClamped = false;	///< the uploaded pixel constants were clamped (M8)
	unsigned long long m_legacyDraws = 0;	///< draws with a ported D3D8 vertex or pixel shader
	unsigned long long m_legacyUnboundDraws = 0;	///< draws whose pixel shader port samples a stage without a texture (M8)
	std::vector<unsigned char> m_fanScratch;

	// Diagnostics
	unsigned long long m_presents = 0;
	unsigned long long m_draws = 0;
	unsigned long long m_skips[SKIP_COUNT] = {};
	unsigned long long m_pixelShaderFallbackDraws = 0;	///< draws with a D3D8 pixel shader done with fixed function (M8)
	unsigned long long m_pointDraws = 0;	///< M7: point lists drawn through the point geometry shader
	unsigned long long m_wrapDraws = 0;	///< M7: draws through the D3DRS_WRAPn geometry shader
	unsigned long long m_biasDraws = 0;	///< M7: draws with D3DRS_ZBIAS
	unsigned long long m_clipPlaneDraws = 0;	///< M7: draws with user clip planes
	unsigned long long m_skippedDraws = 0;
	unsigned long long m_debugErrors = 0;
	unsigned long long m_debugWarnings = 0;
	std::set<int> m_unimplementedLogged;
	std::map<int, unsigned long long> m_debugMessageCounts;	///< per D3D11 message ID

	// W1: pass markers and the extension (d3d8on11_ext.cpp)
	UINT m_passOpen = 0;	///< bit per RemasterPass begun and not yet ended
	int m_passStack[REMASTER_PASS_COUNT] = {};	///< open passes, innermost last
	int m_passDepth = 0;
	bool m_passWorldOnBackBuffer = false;
	UINT m_passWorldTargetChanges = 0;	///< this frame
	UINT m_passWorldBackBufferReads = 0;	///< this frame
	bool m_passLog = false;	///< -d3d8trace: the frame's pass sequence goes to the log
	bool m_passLogSuspended = false;	///< self-test timing (SetPassLogging)
	std::string m_passSeq;	///< this frame's sequence (log only)
	std::string m_passSeqPrev;	///< the sequence of the frames since m_passSeqFirst
	unsigned long long m_passSeqFirst = 0;	///< first present of the run of frames with m_passSeqPrev
	unsigned long long m_passSeqLines = 0;	///< sequence lines written (capped)
	unsigned long long m_passSeqChanges = 0;	///< frames whose sequence differed from the previous frame's
	unsigned long long m_passBegins[REMASTER_PASS_COUNT] = {};
	unsigned long long m_passFramesWithWorld = 0;
	unsigned long long m_passFramesWorldToTexture = 0;	///< frames whose WORLD drew into a render-target texture at some point
	unsigned long long m_passWorldTargetChangesTotal = 0;
	unsigned long long m_passWorldBackBufferReadsTotal = 0;
	unsigned long long m_passMismatches = 0;	///< an end without its begin, a begin of an open pass, passes left open at a present
	unsigned long long m_passMarkerCalls = 0;
	bool m_passWorldTextureThisFrame = false;
	bool m_passWorldSeenThisFrame = false;
	RemasterPostSettings m_postSettings = {};
	bool m_nativeDrawActive = false;
	unsigned long long m_nativeDraws = 0;	///< BeginNativeDraw / EndNativeDraw pairs
	unsigned long long m_extQueries = 0;	///< QueryInterface(IID_IRemasterD3D11Ext)

	// W2: scene depth (d3d8on11_depth.cpp). Every object is made on first use, so nothing exists unless it is wanted.
	UINT m_depthRequests = 0;	///< RequestSceneDepth(TRUE) minus RequestSceneDepth(FALSE)
	UINT m_debugView = REMASTER_DEBUG_VIEW_OFF;
	bool m_depthFailed = false;	///< an object could not be created: the scene depth stays off (logged once)
	ID3D11ShaderResourceView* m_sceneDepthSRV = nullptr;	///< size-dependent: R24_UNORM_X8_TYPELESS view of m_sceneDepth
	ID3D11Texture2D* m_linearDepth = nullptr;	///< size-dependent: R32_FLOAT view-space depth, single sample
	ID3D11RenderTargetView* m_linearDepthRTV = nullptr;
	ID3D11ShaderResourceView* m_linearDepthSRV = nullptr;
	ID3D11VertexShader* m_depthVS = nullptr;
	ID3D11PixelShader* m_depthResolvePS = nullptr;	///< single sample
	ID3D11PixelShader* m_depthResolveMSPS = nullptr;	///< MSAA: the closest sample
	ID3D11PixelShader* m_debugDepthPS = nullptr;
	ID3D11Buffer* m_depthConstants = nullptr;
	D3DMATRIX m_depthProjection = {};	///< captured when OPAQUE began
	D3DVIEWPORT8 m_depthViewport = {};	///< captured when OPAQUE began
	bool m_depthCaptured = false;	///< m_depthProjection belongs to the open OPAQUE pass
	D3DMATRIX m_depthWorldProjection = {};	///< the projection when WORLD began (only compared, for the log)
	unsigned long long m_depthFrame = ~0ull;	///< the present count of the last resolve
	float m_depthNear = 0.0f, m_depthFar = 0.0f;
	unsigned long long m_depthResolves = 0;
	unsigned long long m_depthDebugDraws = 0;
	unsigned long long m_depthSkipNoWorld = 0;	///< OPAQUE ended outside WORLD
	unsigned long long m_depthSkipOtherTarget = 0;	///< the depth target was not the scene's depth buffer
	unsigned long long m_depthSkipNotReady = 0;	///< lost, not ready, inside a native draw, or an object failed
	unsigned long long m_depthDebugSkips = 0;	///< WORLD ended without this frame's depth, or not on the back buffer
	unsigned long long m_depthProjectionChangedInOpaque = 0;	///< the projection at OPAQUE's end differed from its begin
	unsigned long long m_depthProjectionWorldDiffers = 0;	///< the projection at OPAQUE's begin differed from WORLD's begin
	bool m_depthLoggedFirst = false;

	// W3: the world target (d3d8on11_world.cpp). Nothing is made unless the settings ask for a separate target.
	RemasterWorldSettings m_worldSettings = { sizeof(RemasterWorldSettings), REMASTER_WORLD_TARGET_BACKBUFFER, REMASTER_TONEMAP_NEUTRAL, 1.0f, REMASTER_WORLD_RESOLVE_AUTO, {} };
	bool m_worldActive = false;	///< WORLD is open and the back buffer is redirected to m_worldColor (BindTargets)
	bool m_worldFailed = false;	///< an object could not be created: the world stays on the back buffer (logged once)
	UINT m_worldTargetInUse = REMASTER_WORLD_TARGET_BACKBUFFER;	///< the target of the last WORLD pass that used one (GetWorldInfo)
	DXGI_FORMAT m_worldFormat = DXGI_FORMAT_UNKNOWN;	///< the format m_worldColor was made with
	bool m_worldTwin = false;	///< W3a: m_worldColor has the back buffer's description (the 8-bit target): copies are CopyResource
	unsigned long long m_worldExactCopies = 0;	///< W3a: CopyResource copies between the back buffer and the twin
	ID3D11Texture2D* m_worldColor = nullptr;	///< size-dependent: the world target (m_sampleCount samples, the scene's quality)
	ID3D11RenderTargetView* m_worldRTV = nullptr;
	ID3D11ShaderResourceView* m_worldSRV = nullptr;
	ID3D11ShaderResourceView* m_sceneColorSRV = nullptr;	///< size-dependent: B8G8R8A8_UNORM view of the back buffer (m_sceneColor)
	ID3D11VertexShader* m_worldVS = nullptr;
	ID3D11PixelShader* m_worldPS = nullptr;	///< single sample
	ID3D11PixelShader* m_worldPSMS = nullptr;	///< MSAA: runs per sample
	ID3D11PixelShader* m_worldPSAvg = nullptr;	///< MSAA: the average of the pixel's samples
	ID3D11Buffer* m_worldConstants = nullptr;
	float m_worldConstantsShadow[4] = { -1.0f, -1.0f, -1.0f, -1.0f };	///< last uploaded (exposure, mode, samples, 0)
	unsigned long long m_worldPasses = 0;	///< WORLD passes drawn into the world target
	unsigned long long m_worldBackBufferReads = 0;	///< reads of the back buffer converted from the world target
	unsigned long long m_worldBackBufferWrites = 0;	///< writes into the back buffer copied into the world target
	unsigned long long m_worldSkipNotBackBuffer = 0;	///< WORLD began on another target (not redirected)
	unsigned long long m_worldSkipNotReady = 0;	///< lost, not ready, inside a native draw, or an object failed
	unsigned long long m_worldEndedEarly = 0;	///< ended by a Present with WORLD open, or by a Reset / device loss
	unsigned long long m_worldRangeViews = 0;	///< WORLD ends shown as the hdr debug view
	bool m_worldLoggedFirst = false;
	unsigned long long m_worldBlitWrites = 0;	///< conversion blits that wrote the back buffer (sync, WORLD end)
	unsigned long long m_worldClearedBegins = 0;	///< WORLD begins that cleared the world target instead of copying the back buffer
	bool m_bbClearValid = false;	///< the back buffer held only m_bbClearColor when m_bbClearSignature was taken
	// -d3d11PixelHistory (d3d8on11_pixelhistory.cpp)
	struct PixelHistoryEntry
	{
		char label[320];
		char target;	///< 'B' back buffer, 'W' world target, 'T' a texture (not read)
		float value[8][4];
	};
	bool m_phEnabled = false;
	bool m_phFailed = false;
	int m_phX = 0;
	int m_phY = 0;
	UINT m_phCount = 0;
	UINT m_phLogs = 0;
	bool m_phReadThisFrame = false;	///< the back buffer was read (NotePassBackBufferRead)
	bool m_phWorldThisFrame = false;	///< a draw inside a pass marker
	UINT m_phReadLogs = 0;
	unsigned long long m_phLastHash = 0;
	unsigned long long m_phLoggedHash = 0;
	char m_phPending[320] = "frame start";
	std::vector<PixelHistoryEntry> m_phEntries;
	ID3D11VertexShader* m_phVS = nullptr;
	ID3D11PixelShader* m_phPS = nullptr;
	ID3D11PixelShader* m_phPSMS = nullptr;
	ID3D11Buffer* m_phConstants = nullptr;
	ID3D11Texture2D* m_phRT = nullptr;
	ID3D11RenderTargetView* m_phRTV = nullptr;
	ID3D11Texture2D* m_phStaging = nullptr;
	ID3D11ShaderResourceView* m_phSceneSRV = nullptr;
	float m_bbClearColor[4] = {};
	unsigned long long m_bbClearSignature = 0;
	// Phase 6 prerequisites 1-2: the textures' CPU copies. G56 (W3a): the last member, so nothing before it moves.
	TexCpuStats m_texStats;
	// W3b: the 8-bit twin's reads and swaps (after the last member of W3a, so nothing before them moves)
	unsigned long long m_worldTwinReads = 0;
	unsigned long long m_worldSwaps = 0;
	unsigned long long m_coopCheckedPresent = ~0ull;	///< W3b: the present at which TestCooperativeLevel last asked GetDeviceRemovedReason
	// F1: the post chain (d3d8on11_post.cpp; after the last member of W3b, so nothing before it moves). Nothing is made while
	// m_postSettings.postAA is off; everything is released with the size-dependent objects and made again on first use.
	unsigned long long m_postWrites = 0;	///< post chains that wrote the back buffer (or the twin); part of BackBufferWriteSignature
	unsigned long long m_postWorldPass = ~0ull;	///< m_passBegins[WORLD] of the WORLD pass the chain last ran in (once per pass)
	unsigned long long m_postRuns[REMASTER_POST_AA_COUNT] = {};	///< chains run, per mode
	unsigned long long m_postSkipOutsideWorld = 0;	///< WorldSceneDone outside WORLD
	unsigned long long m_postSkipRepeat = 0;	///< a second WorldSceneDone in the same WORLD pass (another view)
	unsigned long long m_postSkipNotBackBuffer = 0;	///< the render target was a texture (a screen filter still drawing into it)
	unsigned long long m_postSkipNotReady = 0;	///< lost, not ready, inside a native draw, or an object failed
	unsigned long long m_postSkipHdr = 0;	///< the HDR world target was in use (F3)
	bool m_postFailed = false;	///< an object could not be created: the chain is off until the next Reset (logged once)
	bool m_postLoggedFirst = false;
	ID3D11VertexShader* m_postVS = nullptr;
	ID3D11PixelShader* m_postFxaaPS = nullptr;
	ID3D11PixelShader* m_smaaEdgesPS = nullptr;
	ID3D11PixelShader* m_smaaWeightsPS = nullptr;
	ID3D11PixelShader* m_smaaBlendPS = nullptr;
	ID3D11Buffer* m_postConstants = nullptr;
	float m_postConstantsShadow[8] = { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };	///< last uploaded
	ID3D11SamplerState* m_postLinear = nullptr;	///< bilinear, clamp (s0)
	ID3D11SamplerState* m_postPoint = nullptr;	///< point, clamp (s1)
	ID3D11Texture2D* m_smaaArea = nullptr;	///< SMAA's AreaTex (R8G8, 160 x 560, immutable)
	ID3D11ShaderResourceView* m_smaaAreaSRV = nullptr;
	ID3D11Texture2D* m_smaaSearch = nullptr;	///< SMAA's SearchTex (R8, 64 x 16, immutable)
	ID3D11ShaderResourceView* m_smaaSearchSRV = nullptr;
	ID3D11Texture2D* m_postInput = nullptr;	///< size-dependent: the world's picture, single sample (B8G8R8A8_TYPELESS)
	ID3D11ShaderResourceView* m_postInputSRV = nullptr;	///< B8G8R8A8_UNORM view
	ID3D11Texture2D* m_smaaEdges = nullptr;	///< size-dependent: SMAA's edges (R8G8_UNORM)
	ID3D11RenderTargetView* m_smaaEdgesRTV = nullptr;
	ID3D11ShaderResourceView* m_smaaEdgesSRV = nullptr;
	ID3D11Texture2D* m_smaaBlend = nullptr;	///< size-dependent: SMAA's blending weights (R8G8B8A8_UNORM)
	ID3D11RenderTargetView* m_smaaBlendRTV = nullptr;
	ID3D11ShaderResourceView* m_smaaBlendSRV = nullptr;
	// W4: render scale (d3d8on11_world.cpp; after the last member of F1, so nothing before it moves). Nothing is made while
	// m_worldSettings.renderScale is off; everything is released with the size-dependent objects and made again on first use.
	bool m_worldScaled = false;	///< m_worldColor is the scaled world (renderScale x the back buffer, its own depth/stencil)
	bool m_targetScaled = false;	///< BindTargets bound the scaled world: viewports, Clear rectangles and the mip LOD bias are scaled
	UINT m_worldScaledWidth = 0, m_worldScaledHeight = 0;	///< the scaled world's size
	ID3D11Texture2D* m_worldDepth = nullptr;	///< size-dependent: the scaled world's depth/stencil (D24S8, the scene's samples)
	ID3D11DepthStencilView* m_worldDSV = nullptr;
	ID3D11ShaderResourceView* m_worldDepthSRV = nullptr;	///< rscale: R24_UNORM_X8_TYPELESS view of m_worldDepth (the shadow map and soft particles read it)
	ID3D11Texture2D* m_worldResolved = nullptr;	///< MSAA: the scaled world resolved (single sample, B8G8R8A8_TYPELESS)
	ID3D11ShaderResourceView* m_worldDownSRV = nullptr;	///< the downsample's input (m_worldResolved with MSAA, else m_worldColor), UNORM
	ID3D11PixelShader* m_rsDownPS = nullptr;
	ID3D11PixelShader* m_rsUpPS = nullptr;
	ID3D11PixelShader* m_rsUpMSPS = nullptr;
	ID3D11Buffer* m_rsConstants = nullptr;
	float m_rsConstantsShadow[8] = { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };	///< last uploaded
	float m_adClearZ = 1.0f;	///< the last depth value a full Clear of the automatic depth buffer wrote (the scaled world's depth starts with it)
	DWORD m_adClearStencil = 0;	///< and the last stencil value
	unsigned long long m_adClearSignature = ~0ull;	///< BackBufferWriteSignature() at that Clear
	unsigned long long m_worldScaledPasses = 0;	///< WORLD passes drawn into the scaled world
	unsigned long long m_worldScaleDowns = 0;	///< downsamples into the back buffer (the scene's end, reads inside the scaled world)
	unsigned long long m_worldScaleUps = 0;	///< upsamples of the back buffer into the scaled world (WORLD's begin, writes)
	unsigned long long m_worldScaleSceneEnds = 0;	///< scaled worlds ended by WorldSceneDone (the others by WORLD's end or a Present)
	unsigned long long m_worldScaleDepthAfterDraws = 0;	///< scaled worlds whose depth began with the last Clear's values although draws came after it
	// W4 (G59): scale twins of render-target textures (counted for the release summary)
	unsigned long long m_scaleTwinMade = 0;	///< twins made
	unsigned long long m_scaleTwinBinds = 0;	///< twins bound as the target in their texture's place
	unsigned long long m_scaleTwinFromWorld = 0;	///< copies of the back buffer into a texture that took the scaled world's pixels
	unsigned long long m_scaleTwinDowns = 0;	///< twins downsampled into their texture's own copy
	unsigned long long m_scaleTwinUps = 0;	///< textures' own copies upsampled into their twin
	unsigned long long m_scaleTwinSamples = 0;	///< pixel-state builds that sampled a twin in its texture's place
	// W3c (G53, docs\DX11_DESIGN.md section 0.57; d3d8on11_world.cpp; after the last member of W4, so nothing before it moves).
	// Nothing here runs unless WORLD is drawn into the HDR world target with MSAA.
	bool m_outMsaaBlend = false;	///< the output state built last blends into the HDR world target with the 8-bit rule (PIXEL)
	UINT m_outMsaaWriteMask = 0xF;	///< its colour write mask (the fix-up pass writes the same channels)
	int m_msaaBlendOverride = -1;	///< -d3d11MsaaBlend auto|pixel|sample|all (testing aid): replaces AUTO; -1 not read yet, -2 not given, -3 not understood
	// G64 chunk 2 (docs\DX11_DESIGN.md section 0.60): the fix-up follows the draw's area. A coverage stamp (a per-fix-up ID in
	// an R8_UINT target of the world's samples, cleared only when the ID wraps, at World begin and when made), the samples'
	// average written into a single-sample scratch target only where the draw covered every sample (with the ID into a
	// single-sample "valid" target), and the write-back of that scratch where valid holds the ID.
	ID3D11Texture2D* m_worldAverage = nullptr;	///< size-dependent: single sample RGBA16F, the fully covered pixels' averages (scratch)
	ID3D11ShaderResourceView* m_worldAverageSRV = nullptr;
	ID3D11RenderTargetView* m_worldAverageRTV = nullptr;
	ID3D11PixelShader* m_msaaBlendPS = nullptr;	///< pass 3: valid == ID: the scratch's average into the world target (ps_msaablend)
	ID3D11PixelShader* m_msaaCoverPS = nullptr;	///< pass 1: the ID into every sample the draw's primitives cover and pass (ps_msaacover)
	ID3D11PixelShader* m_msaaAveragePS = nullptr;	///< pass 2: every stamp == ID and the samples differ: their average (ps_msaaaverage)
	ID3D11Texture2D* m_msaaCover = nullptr;	///< size-dependent: R8_UINT, the world target's samples: the ID of the fix-up that covered each
	ID3D11RenderTargetView* m_msaaCoverRTV = nullptr;
	ID3D11ShaderResourceView* m_msaaCoverSRV = nullptr;	///< Texture2DMS<uint>
	ID3D11Texture2D* m_msaaValid = nullptr;	///< size-dependent: single sample R8_UINT, the ID where pass 2 wrote the scratch
	ID3D11RenderTargetView* m_msaaValidRTV = nullptr;
	ID3D11ShaderResourceView* m_msaaValidSRV = nullptr;
	ID3D11Buffer* m_msaaStampConstants = nullptr;	///< dynamic, PS b5: (ID, sample count, 0, 0)
	UINT m_msaaStampId = 0;	///< the last ID written; 0: the stamps must be cleared before the next fix-up
	bool m_msaaStatesReady = false;	///< the 16 unblended states below were made (EnsureWorldObjects)
	ID3D11BlendState* m_msaaBlendStates[16] = {};	///< unblended, by colour write mask
	unsigned long long m_msaaBlendDraws = 0;	///< draws followed by the fix-up pass
	unsigned long long m_msaaBlendSkipped = 0;	///< blends into the HDR target with MSAA left per sample (not linear, writes depth/stencil, a fan)
	unsigned long long m_msaaStampClears = 0;	///< clears of the stamps (World begin with a fix-up, ID wrap)
	// self-test (rt_world.blendrule.average): pass 2's average against ResolveSubresource's, after every fix-up while on
	bool m_msaaAverageCheck = false;
	unsigned long long m_msaaAverageCounts[5] = {};	///< pixels compared, bit-identical, at most 1 FP16 ULP, more, the largest ULP distance
	ID3D11Texture2D* m_msaaCheckResolved = nullptr;
	ID3D11Texture2D* m_msaaCheckStaging[3] = {};	///< the resolve, the scratch, valid
	void MsaaAverageCheckAfterPass2(UINT first, UINT last);
	bool m_msaaBlendLogged = false;
	// G64 chunk 3 (docs\DX11_DESIGN.md section 0.61; d3d8on11_world.cpp): merged runs of the Terrain pass's fix-ups, and the
	// per-ID constants that replace the per-fix-up Map of m_msaaStampConstants (which now only carries a run's range).
	ID3D11Buffer* m_msaaIdConstants[256] = {};	///< size-dependent, immutable, PS b5: (id, sample count, id, id) for id 1..255
	bool m_msaaIdsReady = false;
	struct MsaaRun
	{
		bool open;
		UINT first, last;	///< the IDs of its draws
		UINT writeMask;	///< the draws' colour write mask (pass 3 writes these channels)
		D3D11_VIEWPORT viewport;	///< the draws' D3D11 viewport (passes 2 and 3 cover it)
	};
	MsaaRun m_msaaRun = {};
	int m_msaaMerge = -1;	///< -d3d11MsaaMerge on|off (testing aid; default on): -1 not read yet, 0 off, 1 on
	unsigned long long m_msaaRuns = 0;	///< merged runs drawn (passes 2 and 3 once each)
	unsigned long long m_msaaRunDraws = 0;	///< fix-ups in them
	unsigned long long m_msaaRunLongest = 0;
	unsigned long long m_msaaRunSingles = 0;	///< runs of one draw
	// testing aid -d3d11MsaaOverlap: every merged run counts the samples two or more of its draws wrote (reads back and waits)
	bool m_msaaOverlapCheck = false;
	ID3D11PixelShader* m_msaaCoverCountPS = nullptr;
	ID3D11PixelShader* m_msaaOverlapPS = nullptr;
	ID3D11BlendState* m_msaaCountBlend = nullptr;	///< RT0 unblended mask 0x1 (the stamps), RT1 ONE + ONE (the count)
	ID3D11Texture2D* m_msaaCount = nullptr;	///< R8_UNORM, the world's samples
	ID3D11RenderTargetView* m_msaaCountRTV = nullptr;
	ID3D11ShaderResourceView* m_msaaCountSRV = nullptr;
	ID3D11Texture2D* m_msaaOverlap = nullptr;	///< single sample R8_UINT: per pixel the samples shared by two draws of the run
	ID3D11RenderTargetView* m_msaaOverlapRTV = nullptr;
	ID3D11Texture2D* m_msaaOverlapStaging = nullptr;
	unsigned long long m_msaaOverlapRuns = 0;	///< runs checked
	unsigned long long m_msaaOverlapBadRuns = 0;	///< runs with a shared sample
	unsigned long long m_msaaOverlapPixels = 0;	///< pixels with a shared sample
	unsigned long long m_msaaOverlapSamples = 0;	///< shared samples
	unsigned long long m_msaaOverlapNextLog = 0;	///< present of the next progress line
	bool EnsureMsaaOverlapObjects();
	void MsaaOverlapCount(UINT first, UINT last);
	void ReleaseMsaaRunObjects();
	// F3 chunk 2 (docs\DX11_DESIGN.md sections 0.64 and 0.65; d3d8on11_hdr.cpp; after the last member of G64 chunk 3, so nothing
	// before it moves). Nothing here runs unless RemasterWorldSettings.tonemap is a curve (not NEUTRAL) with the HDR world target.
	/// The HDR world target is in use and its write-back is a curve (it ends at WorldSceneDone, not at WORLD's end)
	bool HdrCurveActive() const { return m_worldFormat == DXGI_FORMAT_R16G16B16A16_FLOAT && m_worldSettings.tonemap != REMASTER_TONEMAP_NEUTRAL; }
	/// The HDR world (scaled or not) through the curve (or the hdr debug view) into the back buffer, every sample
	void HdrWriteBack();
	/// The scaled HDR world downsampled into dst (a 1x target: the float intermediate, or the back buffer for a reader)
	void HdrScaleDown(ID3D11RenderTargetView* dst);
	/// One full-screen pass of shaders/hdrpost.hlsl: src in slot (0 single sample, 1 multisampled) into dst over vp
	void HdrPass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* src, UINT slot, ID3D11RenderTargetView* dst, const D3D11_VIEWPORT& vp,
		const float constants[16], ID3D11ShaderResourceView* bloom = nullptr, ID3D11BlendState* blend = nullptr, bool linear = false);
	bool EnsureHdrObjects(bool scaled);	///< false (logged once) when an object cannot be created
	void ReleaseHdr();	///< size-dependent and device objects (ReleaseSizeDependent, with the world target)
	void LogHdrSummary();	///< device release
	RemasterHdrSettings m_hdrSettings = { sizeof(RemasterHdrSettings), 1.0f, 0.85f, 2.5f, 0, 0.0f, 1.0f, 0.5f, 0, 0.0f, 0.0f, 0.0f, {} };
	ID3D11PixelShader* m_hdrTonemapPS = nullptr;	///< ps_tonemap: a single-sample source (the 1x intermediate of a scaled world)
	ID3D11PixelShader* m_hdrTonemapMSPS = nullptr;	///< ps_tonemap_ms: the multisampled world target, sample by sample
	ID3D11PixelShader* m_hdrResolvePS = nullptr;	///< ps_resolve_ms: the scaled multisampled world resolved (in linear light with an sRGB resolve)
	ID3D11PixelShader* m_hdrDownPS = nullptr;	///< ps_down: the area-weighted downsample of the scaled world, unclamped, sharpen limited
	ID3D11Buffer* m_hdrConstants = nullptr;	///< 64 bytes (shaders/hdrpost.hlsl HdrConstants)
	float m_hdrConstantsShadow[16] = {};	///< last uploaded (-1 = none)
	ID3D11Texture2D* m_hdrInter = nullptr;	///< size-dependent: the scaled world's 1x picture (R16G16B16A16_FLOAT, single sample)
	ID3D11RenderTargetView* m_hdrInterRTV = nullptr;
	ID3D11ShaderResourceView* m_hdrInterSRV = nullptr;
	ID3D11RenderTargetView* m_worldResolvedRTV = nullptr;	///< the scaled HDR world's resolve target (m_worldResolved, float) as a target
	bool m_hdrFailed = false;	///< an object could not be made: the plain write-back until the next Reset
	bool m_hdrEndAtSceneDone = false;	///< WorldSceneDone is ending the world (not WORLD's end or a Present)
	unsigned long long m_hdrWriteBacks = 0;	///< HDR worlds written back through a curve (or the hdr view with a curve)
	unsigned long long m_hdrAtSceneDone = 0;	///< of them at WorldSceneDone
	unsigned long long m_hdrFallbacks = 0;	///< of them at WORLD's end, a Present or a Reset (no WorldSceneDone came)
	unsigned long long m_hdrScaled = 0;	///< of them from a scaled world (downsampled into the intermediate first)
	unsigned long long m_hdrRangeViews = 0;	///< of them as the hdr debug view
	unsigned long long m_hdrRepeat = 0;	///< WorldSceneDone again in a World pass whose HDR world already ended (a second view: back buffer)
	unsigned long long m_hdrEndedPass = ~0ull;	///< m_passBegins[WORLD] of the pass whose HDR world ended at WorldSceneDone
	unsigned long long m_hdrSettingsRefused = 0;
	bool m_hdrLoggedFirst = false;
	// F3 chunk 3 (docs\DX11_DESIGN.md section 0.66; d3d8on11_hdr.cpp; after the last member of F3 chunk 2, so nothing before it
	// moves). Nothing here runs unless the curve is active (HdrCurveActive) and RemasterHdrSettings.bloom is 1 with a strength above 0.
	static const UINT kBloomMaxLevels = 7;
	/// The bloom runs at the next write-back: on, a strength above 0, and its objects not failed
	bool BloomActive() const { return m_hdrSettings.bloom == 1 && m_hdrSettings.bloomStrength > 0.0f && !m_bloomFailed; }
	UINT BloomLevels() const { return m_hdrSettings.bloomLevels >= 3 && m_hdrSettings.bloomLevels <= kBloomMaxLevels ? m_hdrSettings.bloomLevels : 6; }
	/// The pyramid from src (the world: multisampled or the 1x intermediate); null (logged once, bloom off) on a failure. With
	/// sourceOnly (the bloomsource view) only the prefilter runs.
	ID3D11ShaderResourceView* BuildBloom(ID3D11ShaderResourceView* src, bool ms, bool sourceOnly);
	bool EnsureBloomObjects();	///< false (logged once, m_bloomFailed) when an object cannot be created
	void ReleaseBloom(bool device);	///< the pyramid (size-dependent); with device also the shaders and states, and a failure is forgotten
	ID3D11PixelShader* m_bloomPrefilterPS = nullptr;
	ID3D11PixelShader* m_bloomPrefilterMSPS = nullptr;
	ID3D11PixelShader* m_bloomDownPS = nullptr;
	ID3D11PixelShader* m_bloomUpPS = nullptr;
	ID3D11PixelShader* m_bloomTonemapPS = nullptr;
	ID3D11PixelShader* m_bloomTonemapMSPS = nullptr;
	ID3D11SamplerState* m_bloomSampler = nullptr;	///< bilinear, clamped
	ID3D11BlendState* m_bloomAdd = nullptr;	///< ONE + ONE (the upsample added into its level)
	ID3D11Texture2D* m_bloomTex[kBloomMaxLevels] = {};	///< size-dependent: level i is the back buffer / 2^(i+1) (rounded up), R11G11B10_FLOAT
	ID3D11RenderTargetView* m_bloomRTV[kBloomMaxLevels] = {};
	ID3D11ShaderResourceView* m_bloomSRV[kBloomMaxLevels] = {};
	UINT m_bloomWidth[kBloomMaxLevels] = {};
	UINT m_bloomHeight[kBloomMaxLevels] = {};
	bool m_bloomFailed = false;	///< an object could not be made: no bloom (the curve goes on) until the next Reset
	unsigned long long m_bloomBuilds = 0;	///< write-backs with the bloom
	unsigned long long m_bloomViews = 0;	///< of them as the bloom or bloomsource debug view
	bool m_bloomLoggedFirst = false;
	// F3 chunk 4 (docs\DX11_DESIGN.md section 0.67; after the last member of F3 chunk 3). Set by SetHdrSettings from
	// RemasterHdrSettings.filmExposure / filmToe / bloomScatter; at 0 (their default) everything is version 10's.
	float m_filmFitExposure = 0.0f;	///< the filmic fit's exposure (shaders/hdrpost.hlsl g_hdr1.y); 0 = version 10's mid-grey-matched one
	float m_filmToeLinear = 0.0f;	///< the fit's linear term with a toe (g_size.x of the write-back); 0 = the fit's own (no toe)
	/// The bloom's upsample weight per level (bloomScatter; 0 = 1)
	float BloomScatter() const { return m_hdrSettings.bloomScatter > 0.0f ? m_hdrSettings.bloomScatter : 1.0f; }
	/// The sum of the levels' weights, scatter^k for k = 0 .. levels - 1 (= the number of levels at scatter 1)
	float BloomWeightSum() const;

	// W5/F5 chunk 2 (docs\DX11_DESIGN.md section 0.70; after the last member of F3 chunk 4): the sun shadow map
	// (d3d8on11_shadow.cpp). Nothing here runs unless SetShadowSettings turned it on and SetShadowFrame armed an OPAQUE pass.
	void ShadowAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: OPAQUE's end applies an armed map; any other end disarms
	/// After a D3D8 draw while armed: a caster (opaque or alpha-tested, depth-writing, the camera's view) is drawn again into the map
	void ShadowCasterAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex);
	void ShadowCasterTargetRestore();	///< W5/F5 chunk 4: the scene target back after a cast-only run
	bool EnsureShadowObjects();	///< false (logged once, the feature off until the next Reset) when an object cannot be made
	void ShadowApply();	///< OPAQUE's end: the receivers' multiply into the world drawn so far
	void ReleaseShadow();	///< size-dependent and device objects (ReleaseSizeDependent)
	void LogShadowSummary();	///< device release
	RemasterShadowSettings m_shadowSettings = {};	///< enabled 0 until the game turns it on
	bool m_shadowArmed = false;	///< SetShadowFrame accepted this OPAQUE pass: casters are recorded until it ends
	bool m_shadowFailed = false;	///< an object could not be made: off until the next Reset (logged once)
	bool m_shadowLoggedFirst = false;
	LegacyShader* m_drawLegacyVS = nullptr;	///< PrepareDraw: the draw's ported vertex shader (null = fixed function)
	ID3D11Texture2D* m_shadowMap = nullptr;	///< R32_TYPELESS, mapSize x mapSize
	ID3D11DepthStencilView* m_shadowDSV = nullptr;
	ID3D11ShaderResourceView* m_shadowSRV = nullptr;
	UINT m_shadowMapSize = 0;
	ID3D11ShaderResourceView* m_shadowDepthSRV = nullptr;	///< the scene's depth buffer read as R24_UNORM_X8 (Texture2DMS with MSAA)
	ID3D11VertexShader* m_shadowCasterVS = nullptr;	///< fixed-function casters (the game's input layouts)
	ID3D11VertexShader* m_shadowTreeVS = nullptr;	///< Trees.vso casters (the same sway)
	ID3D11PixelShader* m_shadowAlphaPS = nullptr;	///< alpha-tested casters (stage 0's texture and the alpha test)
	ID3D11VertexShader* m_shadowFullVS = nullptr;	///< the full-screen triangle of the multiply
	ID3D11PixelShader* m_shadowApplyPS = nullptr;
	ID3D11PixelShader* m_shadowApplyMSPS = nullptr;	///< per sample, the multisampled scene depth
	ID3D11PixelShader* m_shadowApplyPxMSAllPS = nullptr;	///< RemasterShadowQuality = Low: every MSAA pixel once (simple edges)
	ID3D11Buffer* m_shadowCasterCB = nullptr;	///< dynamic: world x light view-projection, the alpha test
	ID3D11Buffer* m_shadowApplyCB = nullptr;
	ID3D11RasterizerState* m_shadowCasterRS = nullptr;	///< no culling, slope-scaled bias, no depth clip
	ID3D11DepthStencilState* m_shadowCasterDS = nullptr;
	ID3D11SamplerState* m_shadowCmpSampler = nullptr;	///< LESS_EQUAL comparison, bilinear (the 2 x 2 PCF)
	ID3D11BlendState* m_shadowMultiply = nullptr;	///< DESTCOLOR x src, the destination's alpha kept
	float m_shadowLight[16] = {};	///< world -> light clip (row-major, D3DMATRIX order)
	float m_shadowInvViewProj[16] = {};	///< the camera's NDC -> world at the arming
	float m_shadowCamera[3] = {};	///< the camera's world position
	float m_shadowSun[3] = {};
	float m_shadowShade[3] = {};	///< darkness x (1 - the shadow colour)
	float m_shadowTexelWorld = 0.0f;	///< the larger world size of one map texel
	D3DMATRIX m_shadowView = {};	///< the camera's view at the arming: casters must be drawn with it
	D3DVIEWPORT8 m_shadowViewport = {};
	unsigned long long m_shadowCasterWorldSerial = ~0ull;	///< the world serial and alpha key the caster constants were built for
	unsigned long long m_shadowCasterKey = ~0ull;
	unsigned long long m_shadowFrames = 0, m_shadowApplies = 0, m_shadowRefused = 0, m_shadowSettingsRefused = 0;
	unsigned long long m_shadowCasters = 0, m_shadowAlphaCasters = 0, m_shadowTreeCasters = 0;
	unsigned long long m_shadowSkipState = 0, m_shadowSkipBlend = 0, m_shadowSkipShader = 0, m_shadowSkipView = 0, m_shadowSkipType = 0, m_shadowSkipTarget = 0;
	unsigned long long m_shadowApplySkipped = 0;
	void ShadowTerrainAtMarker();	///< TERRAIN's end: a copy of the depth so far (the terrain's), so the receivers know terrain from objects
	ID3D11Texture2D* m_shadowTerrainDepth = nullptr;	///< the same description as m_sceneDepth, shader resource only
	ID3D11ShaderResourceView* m_shadowTerrainSRV = nullptr;
	bool m_shadowTerrainValid = false;	///< copied since the last apply
	std::vector<short> m_terrainNormalTexels;	///< version 32: the terrain's smooth normals (SetTerrainNormals's copy as R16G16B16A16_SNORM; empty = none)
	UINT m_terrainNormalSize[2] = {};	///< its width and height (texels)
	float m_terrainNormalOrigin[2] = {};	///< world x, y of texel (0, 0)
	float m_terrainNormalTexelsPerUnit = 0.0f;
	ID3D11ShaderResourceView* m_terrainNormalSRV = nullptr;	///< t8 of the receivers' pass, made from the copy at the first use (again after a Reset)
	ID3D11SamplerState* m_terrainNormalSampler = nullptr;	///< s2 of the receivers' pass: bilinear, clamped (one fetch per pixel)
	std::vector<unsigned short> m_terrainHeightTexels;	///< version 33: the heights (SetTerrainNormals), 0..65535 over m_terrainHeightRange (empty = none)
	float m_terrainHeightRange[2] = {};	///< the lowest height and the span (world units)
	ID3D11ShaderResourceView* m_terrainHeightSRV = nullptr;	///< t9 of the receivers' pass: the heights with mips of the highest heights
	ID3D11ShaderResourceView* m_terrainHeightMaxSRV = nullptr;	///< t10: the highest height of each kTerrainCoarse cell and its neighbours
	UINT m_terrainHeightMaxSize[2] = {};
	bool m_terrainHeightFailed = false;	///< the textures could not be made (logged once): the height map casts into the map as before
	/// Version 33: the terrain shadows come from the heights (the height map's own draws do not cast)
	bool TerrainHeightShadows() const { return m_shadowTerrainCasts && !m_terrainHeightTexels.empty() && !m_terrainHeightFailed; }
	void TerrainHeightTextures();
	bool m_terrainNormalFailed = false;	///< the texture could not be made (logged once); none until the next SetTerrainNormals
	bool m_shadowTerrainFailed = false;	///< the copy could not be made: not tried again until the next Reset
	unsigned long long m_shadowTerrainCopies = 0;
	// W5/F5 chunk 3 (docs\DX11_DESIGN.md section 0.71): soft and stable shadows
	ID3D11PixelShader* m_shadowApplyPxMSPS = nullptr;	///< MSAA: once per pixel where its samples lie on one surface
	ID3D11SamplerState* m_shadowPointSampler = nullptr;	///< the blocker search's Gather
	ID3D11PixelShader* m_shadowMinPS = nullptr;	///< the smallest depth of each 16 x 16 texel tile of the map
	ID3D11Texture2D* m_shadowMinMap = nullptr;	///< (map size / 16)^2 R32F: the receivers skip the filter where no tile nearby holds a caster
	ID3D11RenderTargetView* m_shadowMinRTV = nullptr;
	ID3D11ShaderResourceView* m_shadowMinSRV = nullptr;
	ID3D11Texture2D* m_shadowMinMid = nullptr;	///< (map size / 4)^2 R32F: the tile minimum's first step
	ID3D11RenderTargetView* m_shadowMinMidRTV = nullptr;
	ID3D11ShaderResourceView* m_shadowMinMidSRV = nullptr;
	bool m_shadowPointSun = false;	///< the stable fit (the point sun's ground-plane projection); false = chunk 2's orthographic box
	float m_shadowSunPoint[3] = {};
	float m_shadowConv[3] = {};	///< a, the box's top z, the sun's z (map depth = a (top - z) / (sunZ - z))
	float m_shadowDepthPerHeight = 0.0f;	///< map depth per world unit of height (at the ground plane)
	float m_shadowEdgeInfinity = 0.0f;	///< the camera's viewport depth at infinity (0 = not a perspective projection)
	float m_shadowGridOrigin[2] = {};	///< the map's first texel in world texels, mod 1024
	double m_shadowFitExtent = 0.0;	///< the light box's size on the ground plane (a multiple of 64, kept while the view fits it)
	unsigned long long m_shadowFitChanges = 0;	///< times the box's size changed after its first frame
	void ShadowGpuTimer(bool begin);	///< -d3d11Profile: GPU timestamps around the receivers' pass
	void ReleaseShadowGpuTimers();
	static const int SHADOW_GPU_TIMERS = 4;
	ID3D11Query* m_shadowGpuBegin[SHADOW_GPU_TIMERS] = {};
	ID3D11Query* m_shadowGpuEnd[SHADOW_GPU_TIMERS] = {};
	bool m_shadowGpuPending[SHADOW_GPU_TIMERS] = {};
	int m_shadowGpuNext = 0;
	bool m_shadowGpuOpen = false;
	double m_shadowGpuMs = 0.0;	///< the receivers' pass, summed
	unsigned long long m_shadowGpuSamples = 0;
	unsigned long long m_gpuFrequency = 0;	///< the GPU timestamp frequency from the frame timers (-d3d11Profile)
	// W5/F5 chunk 4 (docs\DX11_DESIGN.md section 0.72; after the last member of chunk 3): tuning
	UINT m_shadowCasterMode = 0;	///< SetShadowCasterMode (RemasterShadowCasterMode)
	bool m_shadowCasterTargetBound = false;	///< chunk 4: a cast-only run left the shadow map bound (restored on leaving the mode)
	bool m_shadowTerrainCasts = false;	///< this armed frame's TERRAIN draws cast (RemasterShadowSettings.terrain)
	float m_shadowPhysical[4] = {};	///< the physical model: xyz the ambient / (ambient + diffuse x the flat ground's N.L) per channel, w 1 = on
	float m_shadowAmbient[3] = {};	///< the physical model: the ambient light per channel (0..1)
	float m_shadowDiffuse[3] = {};	///< the physical model: the sun's diffuse light per channel (0..1)
	unsigned long long m_shadowCastOnly = 0, m_shadowNoCast = 0, m_shadowTerrainCasters = 0;	///< draws (summary line)
	/// A CAST_ONLY draw: the caster pass only (if armed and the draw qualifies), nothing into the target. True = the caller skips its draw.
	bool ShadowCastOnly(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex)
	{
		if (m_shadowCasterMode != 2u)
			return false;
		++m_shadowCastOnly;
		if (m_shadowArmed)
			ShadowCasterAfterDraw(type, indexed, count, start, baseVertex);
		return true;
	}
	// W5/F5 chunk 5 (docs\DX11_DESIGN.md section 0.73; after the last member of chunk 4): the frame's dynamic point lights
	RemasterShadowLight m_shadowLights[REMASTER_SHADOW_MAX_LIGHTS] = {};	///< SetShadowLights; cleared by SetShadowFrame
	UINT m_shadowLightCount = 0;
	unsigned long long m_shadowLightFrames = 0, m_shadowLightsGiven = 0, m_shadowLightsRefused = 0;	///< summary line
	float m_shadowTint[4] = {};	///< 1 - the frame's shadow colour (xyz), its luminance (w): the physical model's hue
	float m_shadowSinElevation = 0.0f;	///< the flat ground's N.L (the sun's elevation over the ground under the screen's centre)
	// W5/F5 chunk 5 gates (docs\DX11_DESIGN.md section 0.74; after the last member above): the additive draws' light mask, the
	// game's own (unscaled) sun for the physical model's lighting
	ID3D11Texture2D* m_shadowMask = nullptr;	///< RGBA8, the scene depth's size and sample count: the light additive draws add in OPAQUE
	ID3D11RenderTargetView* m_shadowMaskRTV = nullptr;
	ID3D11ShaderResourceView* m_shadowMaskSRV = nullptr;
	UINT m_shadowMaskWidth = 0, m_shadowMaskHeight = 0, m_shadowMaskSamples = 0;
	bool m_shadowMaskFailed = false;	///< creation failed (logged once); retried after the next Reset
	bool m_shadowMaskUsed = false;	///< this armed frame drew into the mask (it is cleared at the first such draw)
	ID3D11BlendState* m_shadowMaskBlend[16] = {};	///< by D3DBLEND source factor: src x factor + mask, RGB only
	ID3D11DepthStencilState* m_shadowMaskDepth[9] = {};	///< by D3DCMPFUNC (0 = no depth test): the test only, no writes, no stencil
	float m_shadowRealSun[3] = {};	///< towards the game's sun without the length (the physical model's N.L)
	RemasterLookSettings m_lookSettings = { sizeof(RemasterLookSettings) };	///< look track (version 21): SetLookSettings
	unsigned long long m_lookClockStart = 0;	///< look track: the QueryPerformanceCounter of the first cloud frame (the clouds' clock)
	unsigned long long m_lookCloudPasses = 0;	///< look track: shadow passes drawn with cloud shadows
	unsigned long long m_lookEveningPasses = 0;	///< look track: shadow passes drawn with the evening colour
	unsigned long long m_lookRefused = 0;	///< look track: SetLookSettings calls refused
	unsigned long long m_shadowMaskDraws = 0, m_shadowSkipAdditive = 0;	///< summary line
	void ShadowMaskAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex);	///< an additive OPAQUE draw again into the mask
	bool EnsureShadowMask();
	// F6 (soft particles, docs\DX11_DESIGN.md section 0.76; after the last member above, G56) (d3d8on11_soft.cpp). Nothing here
	// runs unless SetSoftParticleSettings turned it on and SetSoftParticleFrame armed a PARTICLES pass.
	RemasterSoftParticleSettings m_softSettings = {};	///< enabled 0 = off (the default)
	bool m_softArmed = false;	///< SetSoftParticleFrame accepted this PARTICLES pass (until it ends)
	bool m_softResolved = false;	///< this armed pass's depth was made (at its first soft draw)
	bool m_softFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	UINT m_softClass = 0;	///< SetSoftParticleClass
	UINT m_softKind = 0;	///< the blend kind of the draw PrepareDraw found soft (0 = not soft)
	ID3D11ShaderResourceView* m_softSceneSRV = nullptr;	///< the scene depth read as R24_UNORM_X8_TYPELESS (size-dependent)
	ID3D11Texture2D* m_softDepth = nullptr;	///< R32G32_FLOAT, single sample, the back buffer's size: the closest / farthest view depth
	ID3D11RenderTargetView* m_softDepthRTV = nullptr;
	ID3D11ShaderResourceView* m_softDepthSRV = nullptr;
	ID3D11VertexShader* m_softVS = nullptr;
	ID3D11PixelShader* m_softResolvePS = nullptr;
	ID3D11PixelShader* m_softResolveMSPS = nullptr;
	ID3D11PixelShader* m_softDebugPS = nullptr;
	ID3D11PixelShader* m_ffPSSoft = nullptr;	///< ps_main_soft (8 stages), ps_main_soft1, ps_main_soft2
	ID3D11PixelShader* m_ffPSSoft1 = nullptr;
	ID3D11PixelShader* m_ffPSSoft2 = nullptr;
	ID3D11Buffer* m_softResolveConstants = nullptr;	///< b0 of the resolve and the debug view
	ID3D11Buffer* m_softConstants = nullptr;	///< b7 of the soft pixel shaders
	float m_softUploaded[12] = {};	///< what m_softConstants holds (uploaded only when it changes)
	bool m_softUploadedValid = false;
	float m_softViewScale = 0.0f;	///< 2 / sqrt(P11 P22 W H) of this pass's projection and viewport
	unsigned long long m_softDepthFrame = ~0ull;	///< the present whose depth m_softDepth holds (the debug view)
	float m_softNear = 0.0f, m_softFar = 0.0f;
	unsigned long long m_softFrames = 0, m_softFramesRefused = 0, m_softDraws = 0, m_softResolves = 0;	///< summary line
	unsigned long long m_softRefused[8] = {};	///< marked draws refused, by reason (SoftRefusal)
	unsigned long long m_softDebugDraws = 0;
	bool SoftEnsureObjects();	///< false (logged once) when an object cannot be created
	void SoftResolve();	///< the min/max depth (at the first soft draw of an armed pass)
	/// PrepareDraw: the blend kind (1..5) if this draw is softened (the depth is made first if needed), else 0
	UINT SoftDrawKind(D3DPRIMITIVETYPE type, DWORD fvf, bool legacy);
	void SoftBind(UINT kind);	///< PrepareDraw: b7 and t20 for a soft draw
	void SoftAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: PARTICLES' end disarms; WORLD's end draws the depth debug view
	void ReleaseSoft();	///< size-dependent and device objects (ReleaseSizeDependent)
	void LogSoftSummary();	///< device release

	// fx track (lit particles, d3d8on11_fx.cpp). Nothing here runs unless SetFxSettings turned it on and SetFxFrame gave a frame
	// to a PARTICLES pass armed for the soft particles.
	RemasterFxSettings m_fxSettings = {};	///< litParticles 0 = off (the default)
	RemasterFxFrame m_fxFrame = {};	///< the armed pass's lights (world space)
	bool m_fxArmed = false;	///< SetFxFrame accepted this PARTICLES pass (until it ends)
	bool m_fxFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	bool m_fxSceneArmed = false;	///< SetFxFrame accepted a TERRAIN / OPAQUE frame: OPAQUE's end lights the world (until WORLD ends)
	RemasterFxFrame m_fxSceneFrame = {};	///< that frame
	ID3D11VertexShader* m_fxLightVS = nullptr;	///< shaders\fxlight.hlsl
	ID3D11PixelShader* m_fxLightPS = nullptr;
	ID3D11Buffer* m_fxLightConstants = nullptr;
	ID3D11BlendState* m_fxLightBlend = nullptr;	///< DESTCOLOR x src + dest: the pixel x (1 + light)
	ID3D11ShaderResourceView* m_fxSceneSRV = nullptr;	///< the automatic depth buffer as R24_UNORM_X8_TYPELESS (size-dependent)
	unsigned long long m_fxSceneFrames = 0, m_fxSceneRefused = 0, m_fxSceneApplies = 0, m_fxSceneSkipped = 0, m_fxSceneLightsUsed = 0;
	void FxSceneApply();	///< OPAQUE's end of an armed scene frame
	bool FxSceneEnsureObjects();
	ID3D11PixelShader* m_ffPSLit = nullptr;	///< ps_main_lit (8 stages), ps_main_lit1, ps_main_lit2
	ID3D11PixelShader* m_ffPSLit1 = nullptr;
	ID3D11PixelShader* m_ffPSLit2 = nullptr;
	ID3D11Buffer* m_fxConstants = nullptr;	///< b13 of the lit pixel shaders
	float m_fxUploaded[4 * (6 + 2 * REMASTER_FX_MAX_LIGHTS)] = {};	///< what m_fxConstants holds (uploaded only when it changes)
	bool m_fxUploadedValid = false;
	unsigned long long m_fxFrames = 0, m_fxFramesRefused = 0, m_fxDraws = 0, m_fxLightsSeen = 0;	///< summary line
	bool FxEnsureObjects();	///< false (logged once) when an object cannot be created
	/// PrepareDraw: the lit pixel shader for a soft draw of blend kind softKind (nullptr = not lit; then the soft one is used)
	ID3D11PixelShader* FxDrawShader(UINT softKind);
	void FxBind();	///< PrepareDraw: b13 for a lit draw
	void FxAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: PARTICLES' or WORLD's end disarms
	void ReleaseFx();	///< device objects (ReleaseSizeDependent)
	void LogFxSummary();	///< device release

	// fog track (distance and low height haze, d3d8on11_fog.cpp). Nothing here runs unless SetFogFrame armed a WORLD pass.
	RemasterFogFrame m_fogFrame = {};	///< the armed WORLD pass's haze
	bool m_fogArmed = false;	///< SetFogFrame accepted this WORLD pass (WORLD's end draws it)
	bool m_fogFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	ID3D11VertexShader* m_fogVS = nullptr;	///< shaders\fog.hlsl
	ID3D11PixelShader* m_fogPS = nullptr;
	ID3D11Buffer* m_fogConstants = nullptr;
	ID3D11BlendState* m_fogBlend = nullptr;	///< SRCALPHA / INVSRCALPHA, colour only
	ID3D11ShaderResourceView* m_fogSRV = nullptr;	///< the automatic depth buffer as R24_UNORM_X8_TYPELESS (size-dependent)
	unsigned long long m_fogFrames = 0, m_fogRefused = 0, m_fogApplies = 0, m_fogSkipped = 0;	///< summary line
	bool FogEnsureObjects();	///< false (logged once) when an object cannot be created
	void FogApply();	///< WorldSceneDone of an armed pass (the view's 3D scene complete)
	void FogAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: WORLD's end disarms a haze that was not drawn
	void ReleaseFog();	///< device objects (ReleaseSizeDependent)
	void LogFogSummary();	///< device release

	// heat haze track (shimmering air over heat sources, d3d8on11_haze.cpp). Nothing here runs unless SetHazeFrame armed a WORLD pass.
	RemasterHazeFrame m_hazeFrame = {};	///< the armed WORLD pass's sources
	bool m_hazeArmed = false;	///< SetHazeFrame accepted this WORLD pass (WorldSceneDone draws it)
	bool m_hazeFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	ID3D11VertexShader* m_hazeMaskVS = nullptr;	///< shaders\haze.hlsl
	ID3D11PixelShader* m_hazeMaskPS = nullptr;
	ID3D11VertexShader* m_hazeFullVS = nullptr;
	ID3D11PixelShader* m_hazeCompositePS = nullptr;
	ID3D11Buffer* m_hazeConstants = nullptr;
	ID3D11BlendState* m_hazeAddBlend = nullptr;	///< ONE / ONE (the mask)
	ID3D11BlendState* m_hazeBlend = nullptr;	///< SRCALPHA / INVSRCALPHA, colour only (the composite)
	ID3D11SamplerState* m_hazeSampler = nullptr;	///< linear, clamped
	ID3D11RasterizerState* m_hazeRaster = nullptr;	///< no culling
	ID3D11ShaderResourceView* m_hazeDepthSRV = nullptr;	///< the automatic depth buffer as R24_UNORM_X8_TYPELESS (size-dependent)
	ID3D11Texture2D* m_hazeCopy = nullptr;	///< the world's picture, one sample (size-dependent)
	ID3D11ShaderResourceView* m_hazeCopySRV = nullptr;
	ID3D11Texture2D* m_hazeMask = nullptr;	///< half size, R16_FLOAT: the sources' summed strength
	ID3D11RenderTargetView* m_hazeMaskRTV = nullptr;
	ID3D11ShaderResourceView* m_hazeMaskSRV = nullptr;
	UINT m_hazeWidth = 0, m_hazeHeight = 0;	///< the copy's size
	DXGI_FORMAT m_hazeFormat = DXGI_FORMAT_UNKNOWN;	///< the copy's format
	unsigned long long m_hazeFrames = 0, m_hazeRefused = 0, m_hazeApplies = 0, m_hazeEmpty = 0, m_hazeSkipped = 0;	///< summary line
	unsigned long long m_hazeSourcesSeen = 0, m_hazeSourcesDrawn = 0, m_hazeArea = 0;	///< summary line
	bool HazeEnsureObjects();	///< false (logged once) when an object cannot be created
	bool HazeEnsureTargets(UINT width, UINT height, DXGI_FORMAT format);	///< the copy and the mask at the world's size
	void HazeApply();	///< WorldSceneDone of an armed pass (the view's 3D scene complete)
	void HazeAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: WORLD's end disarms a haze that was not drawn
	void ReleaseHaze();	///< device objects (ReleaseSizeDependent)
	void LogHazeSummary();	///< device release

	// cloudcore track (volumetric clouds, d3d8on11_clouds.cpp). Nothing here runs unless SetCloudFrame armed a WORLD pass.
	RemasterCloudFrame m_cloudFrame = {};	///< the armed WORLD pass's clouds
	bool m_cloudArmed = false;	///< SetCloudFrame accepted this WORLD pass (WorldSceneDone draws it)
	bool m_cloudFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	ID3D11VertexShader* m_cloudVS = nullptr;	///< shaders\clouds.hlsl
	ID3D11PixelShader* m_cloudPS = nullptr;
	ID3D11Buffer* m_cloudConstants = nullptr;
	ID3D11Buffer* m_cloudRun = nullptr;	///< the first cloud of a draw (vs_main, b5)
	ID3D11BlendState* m_cloudBlend = nullptr;	///< ONE / SRC1_COLOR (premultiplied cloud, the ground shadow), colour only
	ID3D11SamplerState* m_cloudSampler = nullptr;	///< linear, wrapped (the noise)
	ID3D11RasterizerState* m_cloudRaster = nullptr;	///< no culling
	ID3D11Texture3D* m_cloudNoise = nullptr;	///< ZHR_CloudNoise, 64^3 RGBA8
	ID3D11ShaderResourceView* m_cloudNoiseSRV = nullptr;
	ID3D11ShaderResourceView* m_cloudDepthSRV = nullptr;	///< the automatic depth buffer as R24_UNORM_X8_TYPELESS (size-dependent)
	unsigned long long m_cloudFrames = 0, m_cloudRefused = 0, m_cloudApplies = 0, m_cloudEmpty = 0, m_cloudSkipped = 0;	///< summary line
	unsigned long long m_cloudsSeen = 0, m_cloudsDrawn = 0, m_cloudArea = 0;	///< summary line
	// gas2 (cheaper clouds): -d3d11Profile GPU timestamps around the whole cloud pass (the shadows' way), in the profile CSV
	static const int CLOUD_GPU_TIMERS = 4;
	ID3D11Query* m_cloudGpuBegin[CLOUD_GPU_TIMERS] = {};
	ID3D11Query* m_cloudGpuEnd[CLOUD_GPU_TIMERS] = {};
	bool m_cloudGpuPending[CLOUD_GPU_TIMERS] = {};
	unsigned m_cloudGpuCount[CLOUD_GPU_TIMERS] = {};	///< clouds drawn in that pass
	int m_cloudGpuNext = 0;
	bool m_cloudGpuOpen = false;
	double m_cloudGpuMs = 0.0, m_cloudGpuMaxMs = 0.0;	///< the cloud pass, summed / the slowest
	unsigned long long m_cloudGpuSamples = 0, m_cloudGpuClouds = 0;
	void CloudGpuTimer(bool begin, unsigned clouds);
	void ReleaseCloudGpuTimers();
	// gas2: the fog clouds drawn into a smaller picture and scaled up with the depth (d3d8on11_clouds.cpp)
	ID3D11Texture2D* m_cloudLowTex = nullptr;	///< RGBA16F: premultiplied colour, how much of the scene stays (alpha)
	ID3D11RenderTargetView* m_cloudLowRTV = nullptr;
	ID3D11ShaderResourceView* m_cloudLowSRV = nullptr;
	ID3D11Texture2D* m_cloudLowDepthTex = nullptr;	///< R32F: the view depth each small pixel was marched to
	ID3D11RenderTargetView* m_cloudLowDepthRTV = nullptr;
	ID3D11ShaderResourceView* m_cloudLowDepthSRV = nullptr;
	UINT m_cloudLowW = 0, m_cloudLowH = 0;
	ID3D11PixelShader* m_cloudLowDepthPS = nullptr;	///< shaders\clouds.hlsl ps_lowdepth
	ID3D11PixelShader* m_cloudFogPS = nullptr;	///< ps_fog: the fog march into the small picture
	ID3D11PixelShader* m_cloudNapalmPS = nullptr;	///< ps_napalm: black napalm, drawn the same way
	ID3D11PixelShader* m_cloudFuelAirPS = nullptr;	///< ps_fuelair: the Fuel Air Bomb, drawn the same way
	ID3D11PixelShader* m_cloudAlphaPS = nullptr;	///< ps_alpha: the Alpha Aurora's bomb, drawn the same way
	ID3D11PixelShader* m_cloudBlastPS = nullptr;	///< ps_blast: a whole explosion in the small picture (blast rework)
	ID3D11PixelShader* m_cloudUpPS = nullptr;	///< ps_upsample: the small picture over the scene
	ID3D11VertexShader* m_cloudFullVS = nullptr;	///< vs_full: one triangle over the target
	ID3D11BlendState* m_cloudLowBlend = nullptr;	///< ONE / SRC1_COLOR on colour, ZERO / SRC1_ALPHA on alpha (back to front in the small picture)
	ID3D11BlendState* m_cloudUpBlend = nullptr;	///< ONE / SRC_ALPHA (colour + scene x what stays)
	int m_cloudFast = -1;	///< -remasterCloudFast on|off (testing aid; default on): off = the old full-size march for every cloud
	bool CloudEnsureLowTargets(UINT w, UINT h);
	void ReleaseCloudLowTargets();
	bool CloudEnsureObjects();	///< false (logged once) when an object cannot be created
	void CloudApply();	///< WorldSceneDone of an armed pass (the view's 3D scene complete)
	void CloudAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: WORLD's end disarms clouds that were not drawn
	void ReleaseClouds();	///< device objects (ReleaseSizeDependent)
	void LogCloudSummary();	///< device release

	// dncore track (day and night light, d3d8on11_daynight.cpp). Nothing here runs unless SetDayNightFrame armed a WORLD pass.
	RemasterDayNightFrame m_dnFrame = {};	///< the armed WORLD pass's light
	bool m_dnArmed = false;	///< SetDayNightFrame accepted this WORLD pass (OPAQUE's end applies it)
	bool m_dnFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	ID3D11VertexShader* m_dnVS = nullptr;	///< shaders\daynight.hlsl
	ID3D11PixelShader* m_dnPS = nullptr;
	ID3D11Buffer* m_dnConstants = nullptr;
	ID3D11BlendState* m_dnBlend = nullptr;	///< ONE / SRC1_COLOR, colour only
	unsigned long long m_dnFrames = 0, m_dnRefused = 0, m_dnApplies = 0, m_dnSkipped = 0;	///< summary line
	// dntune: the scene's average colour (before the day / night multiply), measured now and then from 16 small boxes read back
	// a few frames later without waiting; RemasterDayNightFrame.balance turns a warm average towards grey
	ID3D11Texture2D* m_dnMeasure[2] = {};	///< staging 32 x 32 (the boxes), two in turn
	bool m_dnMeasurePending[2] = {};
	int m_dnMeasureNext = 0;
	DXGI_FORMAT m_dnMeasureFormat = DXGI_FORMAT_UNKNOWN;
	UINT m_dnMeasureSamples = 0;
	bool m_dnMeasureFailed = false;	///< this target cannot be measured (logged once); retried after the next Reset
	ID3D11Texture2D* m_dnMeasureResolved = nullptr;	///< MSAA target: resolved whole every 48th frame, the boxes copied from it
	float m_dnAverage[3] = { 0.0f, 0.0f, 0.0f };	///< 0 = nothing measured yet
	unsigned long long m_dnMeasured = 0;
	void DayNightMeasure();	///< OPAQUE's end, before the multiply: read back an earlier copy, now and then copy the boxes
	void DayNightBalanced(float m[3]) const;	///< the frame's multiply with the balance applied
	bool DayNightEnsureObjects();	///< false (logged once) when an object cannot be created
	void DayNightAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: OPAQUE's end applies, WORLD's end disarms
	void ReleaseDayNight();	///< device objects (ReleaseSizeDependent)
	void LogDayNightSummary();	///< device release
	// dnlights track (night lights, d3d8on11_nightlights.cpp). Nothing here runs unless SetNightLightFrame armed a WORLD pass.
	RemasterNightLightFrame m_nlFrame = {};	///< the armed WORLD pass's lights
	bool m_nlArmed = false;	///< SetNightLightFrame accepted this WORLD pass (OPAQUE's end draws it)
	bool m_nlFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	ID3D11VertexShader* m_nlVS = nullptr;	///< shaders\nightlights.hlsl
	ID3D11PixelShader* m_nlPS = nullptr;
	ID3D11Buffer* m_nlConstants = nullptr;
	ID3D11BlendState* m_nlBlend = nullptr;	///< ONE / ONE (windows and glows: added light), colour only
	ID3D11PixelShader* m_nlPoolPS = nullptr;	///< ps_pool: the pools' light
	ID3D11VertexShader* m_nlPoolVS = nullptr;	///< vs_pool: the pools only (lights others .. n - 1)
	ID3D11BlendState* m_nlPoolBlend = nullptr;	///< DEST_COLOR / ONE (the pixel x (1 + the pools' light)), colour only
	ID3D11ShaderResourceView* m_nlDepthSRV = nullptr;	///< the automatic depth buffer as R24_UNORM_X8_TYPELESS (size-dependent)
	unsigned long long m_nlFrames = 0, m_nlRefused = 0, m_nlApplies = 0, m_nlSkipped = 0, m_nlSeen = 0, m_nlDrawn = 0;	///< summary line
	bool NightLightEnsureObjects();	///< false (logged once) when an object cannot be created
	void NightLightApply();	///< OPAQUE's end of an armed pass
	void NightLightAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: OPAQUE's end draws, WORLD's end disarms
	void ReleaseNightLights();	///< device objects (ReleaseSizeDependent)
	void LogNightLightSummary();	///< device release

	// sky track (a sky and far land where nothing of the map is drawn, d3d8on11_sky.cpp). Nothing here runs unless SetSkyFrame armed a WORLD pass.
	RemasterSkyFrame m_skyFrame = {};	///< the armed WORLD pass's sky
	bool m_skyArmed = false;	///< SetSkyFrame accepted this WORLD pass (OPAQUE's end draws it)
	bool m_skyEdgeArmed = false;	///< the sky was drawn and the frame has an edge fade (WorldSceneDone draws it)
	bool m_skyFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	bool m_skyCamValid = false;	///< m_skyProj / m_skyView / m_skyViewport hold the scene camera (taken when OPAQUE begins)
	D3DMATRIX m_skyProj = {}, m_skyView = {};	///< the scene camera: later draws (shadows, reflections, overlays) may change the transforms
	D3DVIEWPORT8 m_skyViewport = {};
	unsigned long long m_skyCamMoved = 0;	///< edge fades where the transforms no longer matched the scene camera (summary line)
	ID3D11VertexShader* m_skyFarVS = nullptr;	///< shaders\sky.hlsl
	ID3D11VertexShader* m_skyVS = nullptr;
	ID3D11PixelShader* m_skyPS = nullptr;
	ID3D11PixelShader* m_skyEdgePS = nullptr;
	ID3D11Buffer* m_skyConstants = nullptr;
	ID3D11BlendState* m_skyOpaqueBlend = nullptr;	///< no blending, colour only
	ID3D11BlendState* m_skyEdgeBlend = nullptr;	///< SRCALPHA / INVSRCALPHA, colour only
	ID3D11DepthStencilState* m_skyDepthState = nullptr;	///< LESS_EQUAL, no write
	ID3D11RasterizerState* m_skyRaster = nullptr;	///< no culling, no depth clip
	ID3D11ShaderResourceView* m_skySRV = nullptr;	///< the automatic depth buffer as R24_UNORM_X8_TYPELESS (size-dependent)
	unsigned long long m_skyFrames = 0, m_skyRefused = 0, m_skyDraws = 0, m_skyEdgeDraws = 0, m_skySkipped = 0;	///< summary line
	bool SkyEnsureObjects();	///< false (logged once) when an object cannot be created
	bool SkyDraw(bool edge);	///< the sky on untouched pixels (false) or the border strip's fade (true)
	void SkyTakeCamera();	///< keeps the scene camera (projection, view, viewport) for the sky and the edge fade
	void SkyEdgeApply();	///< WorldSceneDone of a pass whose sky was drawn
	void SkyAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: OPAQUE's end draws the sky; WORLD's end disarms
	void ReleaseSky();	///< device objects (ReleaseSizeDependent)
	void LogSkySummary();	///< device release

	// F4 chunk 2 (the F4 plan; after the last member above): screen-space ambient occlusion (d3d8on11_ao.cpp). Nothing here runs unless
	// SetAoSettings turned it on and SetAoFrame armed a WORLD pass; with it off a marker and a draw do one more flag test each.
	void AoAtMarker(RemasterPass pass, BOOL begin, bool maskUsed, bool terrainValid);	///< MarkPass while armed: OPAQUE's end applies it
	void AoAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex);	///< an OPAQUE draw of an armed frame: the keep masks
	void AoOverlayAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex);	///< a depth-less overlay again into the keep mask
	bool EnsureAoObjects();	///< false (logged once, the feature off until the next Reset) when an object cannot be made
	bool EnsureAoTargets();	///< the size- and quality-dependent targets
	void AoApply(bool maskUsed, bool terrainValid);	///< OPAQUE's end: the passes and the multiply into the world drawn so far
	void ReleaseAo();	///< size-dependent and device objects (ReleaseSizeDependent)
	void LogAoSummary();	///< device release
	RemasterAoSettings m_aoSettings = {};	///< enabled 0 until the game turns it on
	bool m_aoArmed = false;	///< SetAoFrame accepted this WORLD pass: applied at OPAQUE's end
	bool m_aoFailed = false;	///< an object could not be made: off until the next Reset (logged once)
	bool m_aoCaptured = false;	///< the camera of the armed frame was taken (OPAQUE's begin, or SetAoFrame inside OPAQUE)
	bool m_aoLoggedFirst = false;
	D3DMATRIX m_aoProj = {};	///< the projection and view at OPAQUE's begin (the camera is applied inside WORLD)
	D3DMATRIX m_aoView = {};
	D3DVIEWPORT8 m_aoViewport = {};
	float m_aoSun[3] = {};	///< world space, towards the sun (normalised; 0 = none)
	float m_aoAmbient[3] = {}, m_aoDiffuse[3] = {};	///< the frame's lights, 0..1 per channel
	ID3D11VertexShader* m_aoVS = nullptr;	///< the full-screen triangle
	ID3D11PixelShader* m_aoDepthPS = nullptr;	///< the prefilter: view-space depth (closest sample)
	ID3D11PixelShader* m_aoDepthMSPS = nullptr;
	ID3D11PixelShader* m_aoMainPS = nullptr;	///< the horizon search
	ID3D11PixelShader* m_aoDenoisePS = nullptr;
	ID3D11PixelShader* m_aoApplyPS = nullptr;	///< the multiply without MSAA
	ID3D11PixelShader* m_aoApplyPxMSPS = nullptr;	///< MSAA: once per pixel where its samples lie on one surface
	ID3D11PixelShader* m_aoApplyMSPS = nullptr;	///< MSAA: per sample on edge pixels
	ID3D11Buffer* m_aoCB = nullptr;
	ID3D11BlendState* m_aoMultiply = nullptr;	///< DESTCOLOR x src, the destination's alpha kept
	ID3D11BlendState* m_aoKeepBlend = nullptr;	///< ZERO / ZERO into the keep mask's red channel
	ID3D11BlendState* m_aoKeepBlendAlpha = nullptr;	///< ZERO / INV_SRC_ALPHA: an alpha-blended overlay keeps (1 - its alpha) of the occlusion
	ID3D11ShaderResourceView* m_aoDepthSRV = nullptr;	///< the scene's depth buffer read as R24_UNORM_X8 (Texture2DMS with MSAA)
	ID3D11Texture2D* m_aoLinear = nullptr;	///< R32_FLOAT, full size: view-space depth (closest sample)
	ID3D11RenderTargetView* m_aoLinearRTV = nullptr;
	ID3D11ShaderResourceView* m_aoLinearSRV = nullptr;
	ID3D11Texture2D* m_aoTex[3] = {};	///< R8_UNORM at the occlusion's resolution: the raw term, then the denoise's two targets
	ID3D11RenderTargetView* m_aoRTV[3] = {};
	ID3D11ShaderResourceView* m_aoSRV[3] = {};
	ID3D11Texture2D* m_aoKeep = nullptr;	///< R8_UNORM, the scene depth's size and samples: 0 where a depth-less overlay was drawn
	ID3D11RenderTargetView* m_aoKeepRTV = nullptr;
	ID3D11ShaderResourceView* m_aoKeepSRV = nullptr;
	bool m_aoKeepUsed = false;	///< this armed frame drew into the keep mask (cleared to 1 at the first such draw)
	bool m_aoKeepFailed = false;
	UINT m_aoWidth = 0, m_aoHeight = 0, m_aoFullWidth = 0, m_aoFullHeight = 0, m_aoSamples = 0, m_aoQuality = ~0u;
	unsigned long long m_aoFrames = 0, m_aoApplies = 0, m_aoRefused = 0, m_aoSettingsRefused = 0, m_aoApplySkipped = 0;
	unsigned long long m_aoKeepDraws = 0, m_aoKeepSkipped = 0, m_aoMaskFrames = 0, m_aoTerrainFrames = 0;
	// F4 chunk 3: the sun's visibility from the shadow map's receivers' pass (the ambient model), the world's colour (multi-bounce),
	// the scaled world (render scale), the GPU timer and the depth dump. All of it only while the occlusion is armed.
	ID3D11RenderTargetView* AoLitTarget();	///< ShadowApply while armed with the ambient model: the R8 target for the sun's visibility (null: none)
	bool AoCopyColour();	///< multi-bounce: the world drawn so far into m_aoColor (one sample per pixel)
	bool EnsureAoShadowVariant();	///< the receivers' pass's lit variants and their blend state (made on first use)
	void AoGpuTimer(bool begin);	///< -d3d11Profile: GPU timestamps around the occlusion's passes
	void ReleaseAoGpuTimers();
	ID3D11Texture2D* m_aoLit = nullptr;	///< R8_UNORM, the scene depth's size and samples: the sun's visibility (1 = in the sun)
	ID3D11RenderTargetView* m_aoLitRTV = nullptr;
	ID3D11ShaderResourceView* m_aoLitSRV = nullptr;
	bool m_aoLitWritten = false;	///< this armed frame's receivers' pass wrote the lit target
	bool m_aoLitFailed = false;
	ID3D11PixelShader* m_aoShadowPS = nullptr;	///< shadows' ps_apply_lit, ps_apply_px_ms_lit, ps_apply_ms_lit
	ID3D11PixelShader* m_aoShadowPxMSPS = nullptr;
	ID3D11PixelShader* m_aoShadowMSPS = nullptr;
	ID3D11PixelShader* m_aoShadowPxMSAllPS = nullptr;	///< RemasterShadowQuality = Low: the lit per-pixel pass for every pixel
	ID3D11BlendState* m_aoShadowBlend = nullptr;	///< target 0 the shadows' multiply, target 1 written
	ID3D11Texture2D* m_aoColor = nullptr;	///< one sample per pixel: the world drawn so far (multi-bounce's albedo)
	ID3D11ShaderResourceView* m_aoColorSRV = nullptr;
	bool m_aoColorFailed = false;
	ID3D11Resource* m_aoDepthSource = nullptr;	///< the depth buffer m_aoDepthSRV reads (the scene's, or the scaled world's)
	bool m_aoScaled = false;	///< the armed frame is in the scaled world (W4): no masks, no terrain copy, no lit target
	ID3D11Query* m_aoGpuBegin[4] = {};
	ID3D11Query* m_aoGpuEnd[4] = {};
	bool m_aoGpuPending[4] = {};
	int m_aoGpuNext = 0;
	bool m_aoGpuOpen = false;
	double m_aoGpuMs = 0.0;
	unsigned long long m_aoGpuSamples = 0, m_aoLitFrames = 0, m_aoBounceFrames = 0, m_aoScaledFrames = 0, m_aoLightFrames = 0;
	bool m_aoDepthValid = false;	///< m_aoLinear holds an applied frame's depth (WriteAoDepth)
	// F7 chunk 2 (normal maps on units and buildings, docs\plans\F7-normalmaps.md; after the last member above, G56)
	// (d3d8on11_normalmap.cpp). Nothing here runs unless SetNormalMapSettings turned it on and SetNormalMapFrame armed an OPAQUE pass.
	RemasterNormalMapSettings m_nmSettings = {};	///< enabled 0 = off (the default)
	bool m_nmArmed = false;	///< SetNormalMapFrame accepted this OPAQUE pass (until it ends)
	bool m_nmFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	ID3D11VertexShader* m_nmVS = nullptr;	///< vs_main_nm
	ID3D11PixelShader* m_nmPS = nullptr;	///< ps_main_nm (8 stages), ps_main_nm1, ps_main_nm2
	ID3D11PixelShader* m_nmPS1 = nullptr;
	ID3D11PixelShader* m_nmPS2 = nullptr;
	ID3D11Buffer* m_nmConstants = nullptr;	///< b11 of the pixel twins
	float m_nmUploaded[36] = {};	///< what m_nmConstants holds (uploaded only when it changes; F7 chunk 3: 36 floats, NM_CONSTANT_FLOATS)
	bool m_nmUploadedValid = false;
	unsigned long long m_nmFrames = 0, m_nmFramesRefused = 0, m_nmDraws = 0, m_nmPrimitives = 0;	///< summary line
	unsigned long long m_nmRefused[8] = {};	///< OPAQUE draws not normal-mapped, by reason (NmRefusal)
	unsigned long long m_nmLinks = 0, m_nmCompanionDraws = 0;	///< SetCompanionTextures links; twin draws that used a linked normal map
	UINT m_nmDrawCompanion = 0;	///< NmDrawWanted: 0 no linked normal map for this draw, 1 RG, 2 DXT5nm (alpha, green)
	ID3D11ShaderResourceView* m_nmDrawCompanionSRV = nullptr;	///< its view (not referenced: the texture holds it)
	bool NmEnsureObjects();	///< false (logged once) when an object cannot be created
	/// PrepareDraw: true if this draw gets the normal-mapped twin (refusals counted by reason)
	bool NmDrawWanted(D3DPRIMITIVETYPE type, DWORD fvf, bool legacy, bool geometryShader);
	void NmBind();	///< PrepareDraw: b10 (the vertex constants), b11 and t24 for a twin draw
	void NmPickCompanion();	///< the draw's linked normal map (stage 0's texture's companion; counted); chunk 4: its roughness map
	/// After NmPickCompanion: true when a twin would change nothing (the flat source, no linked normal or roughness map, no normal-map
	/// debug view); such draws keep the classic shaders, so the flat source is exactly the classic picture (gate 3)
	bool NmDrawChangesNothing() const;
	unsigned long long m_nmFlatDraws = 0;	///< draws that kept the classic shaders for that reason (summary line)
	ID3D11ShaderResourceView* m_nmDrawRoughSRV = nullptr;	///< F7 chunk 4: the draw's roughness map (t26), or null
	unsigned long long m_nmRoughLinks = 0, m_nmSpecularDraws = 0;	///< F7 chunk 4: summary line
	void NmAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: OPAQUE's end disarms
	void ReleaseNormalMaps();	///< device objects (ReleaseSizeDependent)
	void LogNormalMapSummary();	///< device release
	// F7 chunk 3 (the terrain): the TERRAIN pass's twins of the terrain ports (shaders\legacy.hlsl ps_terrain*_nm)
	RemasterNormalMapTerrainLights m_nmTerrainLights = {};	///< SetNormalMapTerrainLights (count 0 and size 0 until then)
	bool m_nmTerrainPass = false;	///< the armed pass is TERRAIN (else OPAQUE)
	ID3D11PixelShader* m_nmTerrainPS[4] = {};	///< ps_terrain_nm, ps_terrainnoise_nm, ps_terrainnoise2_nm; 3b: ps_roadnoise2_nm
	unsigned long long m_nmTerrainDraws = 0, m_nmTerrainPrimitives = 0, m_nmTerrainRefused = 0;	///< summary line
	unsigned long long m_nmDetailDraws = 0, m_nmDetailRefused = 0;	///< 3b: terrain detail (class 1) draws normal-mapped / refused
	UINT m_nmTerrainClass = 0;	///< 3b: SetNormalMapTerrainClass
	bool m_nmDrawDetailFF = false;	///< 3b: this draw is terrain detail through the fixed-function stages (PixelMainNM's terrain mode)
	/// PrepareDraw inside an armed TERRAIN pass: the twin of this draw's terrain or road port (null for the fixed-function stages,
	/// then *ff says whether the draw is terrain detail for the fixed-function twin), or null (counted)
	ID3D11PixelShader* NmTerrainShader(D3DPRIMITIVETYPE type, DWORD fvf, const LegacyShader* legacyVS, const LegacyShader* legacyPS, bool wrap, bool* ff);
	// F8 (water, docs\plans\F8-water.md; after the last member above, G56) (d3d8on11_water.cpp). Nothing here runs unless
	// SetWaterSettings turned it on and SetWaterFrame armed a frame.
	RemasterWaterSettings m_waterSettings = {};	///< enabled 0 = off (the default)
	RemasterWaterFrame m_waterFrame = {};	///< the armed frame's inputs
	bool m_waterArmed = false;	///< SetWaterFrame accepted this frame (until WATER or WORLD ends)
	bool m_waterTerrainValid = false;	///< the terrain-only depth was copied at this armed frame's TERRAIN end
	bool m_waterPrepared = false;	///< this armed WATER pass's depth and colour copies were made (at its first marked draw)
	bool m_waterFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	UINT m_waterDrawKind = 0;	///< SetWaterDraw
	float m_waterClock = 0.0f;
	DWORD m_waterShade = 0;
	ID3D11Texture2D* m_waterTerrainDepth = nullptr;	///< the scene depth buffer's copy at TERRAIN's end (same description)
	ID3D11ShaderResourceView* m_waterTerrainSRV = nullptr;
	ID3D11ShaderResourceView* m_waterTerrainShared = nullptr;	///< perf (A7): the shadows' terrain copy made at this same TERRAIN end (own reference), used instead of a second copy
	unsigned long long m_waterShadowCopiesAtMarker = 0;	///< perf (A7): m_shadowTerrainCopies before this marker's shadow and AO calls (MarkPass)
	unsigned long long m_waterTerrainShares = 0;	///< summary: TERRAIN ends that used the shadows' copy
	ID3D11ShaderResourceView* m_waterSceneSRV = nullptr;	///< the scene depth read as R24_UNORM_X8_TYPELESS
	ID3D11Texture2D* m_waterDepth = nullptr;	///< R32G32_FLOAT: x the scene's closest view depth, y the terrain's
	ID3D11RenderTargetView* m_waterDepthRTV = nullptr;
	ID3D11ShaderResourceView* m_waterDepthSRV = nullptr;
	ID3D11Texture2D* m_waterColor = nullptr;	///< single-sample copy of the target at the first marked draw
	ID3D11ShaderResourceView* m_waterColorSRV = nullptr;
	DXGI_FORMAT m_waterColorFormat = DXGI_FORMAT_UNKNOWN;
	ID3D11VertexShader* m_waterVS = nullptr;
	ID3D11PixelShader* m_waterResolvePS = nullptr;
	ID3D11PixelShader* m_waterResolveMSPS = nullptr;
	ID3D11PixelShader* m_waterPS[2] = {};	///< trapezoid, river
	ID3D11BlendState* m_waterBlend = nullptr;	///< no blend, rgb written, alpha kept
	ID3D11ShaderResourceView* m_waterWindSRV = nullptr; // immutable mipmapped gradients (t31)
	ID3D11SamplerState* m_waterSampler = nullptr;	///< chunk 3b: linear wrap for the sky plane (s9)
	ID3D11SamplerState* m_waterCmpSampler = nullptr;	///< chunk 3d: a comparison sampler for s8 while F5's map is not bound (no #390)
	RemasterWaterSky m_waterSky = {};	///< chunk 3b: the armed frame's sky plane (texture null = the gradient)
	std::vector<float> m_waterBedTexels;	///< version 31: the map's water bed (SetWaterBed's copy; empty = none)
	UINT m_waterBedSize[2] = {};	///< its width and height (texels)
	float m_waterBedOrigin[2] = {};	///< world x, y of texel (0, 0)
	float m_waterBedTexelsPerUnit = 0.0f;
	ID3D11ShaderResourceView* m_waterBedSRV = nullptr;	///< R32G32_FLOAT at t28, made from the copy at the first bind (again after a Reset)
	bool m_waterBedFailed = false;	///< the texture could not be made (logged once); none until the next SetWaterBed
	ID3D11Buffer* m_waterResolveConstants = nullptr;
	ID3D11Buffer* m_waterConstants = nullptr;	///< b8 of the water pixel shaders
	float m_waterUploaded[88] = {};
	unsigned long long m_waterShadowAppliesAtArm = 0;	///< chunk 3: m_shadowApplies at SetWaterFrame (the map is this frame's if it grew by WATER)
	bool m_waterShadowBound = false;	///< chunk 3: this draw binds the shadow map (t23, s8)
	bool m_waterUploadedValid = false;
	float m_waterProj[4] = {};	///< _33, _34, _43, _44 at the preparation
	unsigned long long m_waterFrames = 0, m_waterFramesRefused = 0, m_waterDraws = 0, m_waterPreps = 0, m_waterTerrainCopies = 0;	///< summary
	unsigned long long m_waterRefused[8] = {};	///< marked draws refused, by reason (WaterRefusal)
	bool WaterEnsureObjects(UINT width, UINT height);	///< G60: the view-depth texture has the bound depth's size (the scaled world's with a render scale)
	bool WaterPrepare();	///< the depth and colour copies at the first marked draw of an armed WATER pass
	UINT WaterDrawKind(const LegacyShader* legacyPS);	///< PrepareDraw: 1 / 2 if this draw gets the water shader, else 0
	void WaterBind(UINT kind);	///< PrepareDraw: b8, t21..t23, s8 and the blend state for a water draw
	void WaterAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: TERRAIN's end copies the depth; WATER's / WORLD's end disarm
	void ReleaseWater();
	void LogWaterSummary();
	// F9 (temporal anti-aliasing, docs\plans\F9-TAA.md; after the last member above, G56) (d3d8on11_taa.cpp). Nothing here runs
	// unless SetTaaSettings turned it on and SetTaaFrame armed a frame.
	RemasterTaaSettings m_taaSettings = {};	///< enabled 0 = off (the default)
	bool m_taaArmed = false;	///< SetTaaFrame accepted this frame (until TRANSLUCENT begins or WORLD ends)
	bool m_taaJitterActive = false;	///< PrepareDraw moves projected world draws by m_taaJitter (while armed, before TAA)
	bool m_taaCaptured = false;	///< OPAQUE's begin kept this frame's camera
	bool m_taaAfterTranslucent = false;	///< chunk 4 (point scene): TRANSLUCENT began in this armed frame; draws until WorldSceneDone are marked reactive
	bool m_taaHistoryValid = false;	///< the history and previous depth belong to the previous frame
	bool m_taaFailed = false;	///< an object could not be created (logged once); retried after the next Reset
	bool m_taaStill = false;	///< SetTaaFrame's STILL flag for this frame
	bool m_taaWasStill = false;	///< the previous armed frame was STILL (the reference aid resets at the start of a still run)
	float m_taaJitter[2] = {};	///< this frame's jitter in pixels
	UINT m_taaIndex = 0;	///< frames since the last history reset (the jitter sequence's position)
	UINT m_taaCur = 0;	///< which of the two history / depth textures this frame writes
	DXGI_FORMAT m_taaInputFormat = DXGI_FORMAT_UNKNOWN;	///< the format m_taaInput was made with
	unsigned long long m_taaRanWorldPass = ~0ull;	///< the WORLD pass (m_passBegins) TAA last ran in (post-AA is skipped in it)
	D3DMATRIX m_taaView = {}, m_taaProj = {};	///< this frame's camera (OPAQUE's begin)
	D3DVIEWPORT8 m_taaViewport = {};
	double m_taaPrevViewProj[16] = {};	///< the previous frame's view x projection (row vectors)
	D3DMATRIX m_taaPrevProj = {};
	UINT m_taaWidth = 0, m_taaHeight = 0;	///< chunk 4: the size TAA's targets were made at (the world's, scaled or not)
	ID3D11Texture2D* m_taaDepthFor = nullptr;	///< chunk 4: the depth buffer m_taaSceneDepthSRV views
	D3DVIEWPORT8 m_taaPrevViewport = {};
	ID3D11Texture2D* m_taaInput = nullptr;	///< single sample: the world as Present would resolve it
	ID3D11ShaderResourceView* m_taaInputSRV = nullptr;
	ID3D11Texture2D* m_taaHistory[2] = {};	///< R16G16B16A16_FLOAT, the back buffer's size (ping-pong)
	ID3D11RenderTargetView* m_taaHistoryRTV[2] = {};
	ID3D11ShaderResourceView* m_taaHistorySRV[2] = {};
	ID3D11Texture2D* m_taaDepth[2] = {};	///< R32_FLOAT: the closest device depth (ping-pong)
	ID3D11RenderTargetView* m_taaDepthRTV[2] = {};
	ID3D11ShaderResourceView* m_taaDepthSRV[2] = {};
	ID3D11ShaderResourceView* m_taaSceneDepthSRV = nullptr;	///< R24_UNORM_X8_TYPELESS view of m_sceneDepth
	ID3D11VertexShader* m_taaVS = nullptr;
	ID3D11PixelShader* m_taaDepthPS = nullptr;
	ID3D11PixelShader* m_taaDepthMSPS = nullptr;
	ID3D11PixelShader* m_taaBlendPS = nullptr;
	ID3D11PixelShader* m_taaWritePS = nullptr;
	ID3D11Buffer* m_taaConstants = nullptr;
	ID3D11SamplerState* m_taaLinear = nullptr;
	ID3D11BlendState* m_taaWriteRGB = nullptr;	///< no blending, RGB write mask
	unsigned long long m_taaFrames = 0, m_taaRuns = 0, m_taaRefused = 0, m_taaResets = 0, m_taaCuts = 0, m_taaStillFrames = 0, m_taaSkipped = 0, m_taaJitteredDraws = 0;	///< summary
	bool TaaEnsureObjects(DXGI_FORMAT inputFormat);	///< false (logged once) when an object cannot be created
	void TaaAtMarker(RemasterPass pass, BOOL begin);	///< MarkPass: OPAQUE's begin keeps the camera, TRANSLUCENT's begin runs TAA, WORLD's end disarms
	void TaaRun();	///< the TAA pass
	void TaaAtSceneDone();	///< chunk 4 boards (point scene): WorldSceneDone runs TAA while armed
	void TaaNoteSize();	///< chunk 4: records the world's size and depth buffer for TAA's targets (once, until ReleaseTaa)
	/// Chunk 4 (render scale): TAA works on the world's depth buffer and size, the scaled world's inside a scaled World pass
	ID3D11Texture2D* TaaDepthTexture() const { return (m_worldActive && m_worldScaled && m_worldDepth) ? m_worldDepth : m_sceneDepth; }
	UINT TaaWidth() const { return (m_worldActive && m_worldScaled && m_worldDepth) ? m_worldScaledWidth : m_pp.BackBufferWidth; }
	UINT TaaHeight() const { return (m_worldActive && m_worldScaled && m_worldDepth) ? m_worldScaledHeight : m_pp.BackBufferHeight; }
	/// the back buffer (or its world target) is bound with TAA's depth buffer, scaled exactly when the world is
	bool TaaTargetOk() const
	{
		ID3D11Texture2D* const depth = TaaDepthTexture();
		return depth && m_renderTarget == m_backBuffer && m_targetDepthResource == (ID3D11Resource*)depth && m_targetScaled == (depth != m_sceneDepth) && m_targetDSV;
	}
	void TaaReset(const char* why);	///< throws the history away
	void ReleaseTaa();	///< size-dependent and device objects (ReleaseSizeDependent)
	void LogTaaSummary();	///< device release
	// F9 chunk 3 (moving objects; after the last member above): the mesh table, the velocity target and the camera-cut test
	struct TaaObjectEntry
	{
		unsigned long long model = 0;
		UINT vertexCount = 0;
		D3DMATRIX world[2] = {};	///< [0] this frame's (the first draw's), [1] the previous frame's
		unsigned long long frame[2] = {};	///< the armed frame (m_taaFrames) each was seen in; 0 = never
		UINT arenaFloat[2] = { ~0u, ~0u };	///< a skin's copy in that frame's arena (first float; ~0 = none)
		UINT strideFloats[2] = {};	///< its vertex size in floats
		UINT skinBase[2] = {};	///< its first vertex in the shared buffer
	};
	std::map<unsigned long long, TaaObjectEntry> m_taaObjects;	///< by RemasterTaaObject.id; aged out after 2 frames
	RemasterTaaObject m_taaObject = {};	///< SetTaaObject: the mesh whose draws follow
	bool m_taaObjectSet = false;	///< m_taaObject holds a mesh
	bool m_taaVelocityUsed = false;	///< this frame drew into the velocity target (it is cleared at the first such draw)
	ID3D11Texture2D* m_taaVelocity = nullptr;	///< R32G32_UINT, the scene depth's size and sample count: depth tag, packed motion
	ID3D11RenderTargetView* m_taaVelocityRTV = nullptr;
	ID3D11ShaderResourceView* m_taaVelocitySRV = nullptr;
	ID3D11Texture2D* m_taaMotion = nullptr;	///< R32_UINT single sample: the closest sample's packed motion (0 = camera motion)
	ID3D11RenderTargetView* m_taaMotionRTV = nullptr;
	ID3D11ShaderResourceView* m_taaMotionSRV = nullptr;
	ID3D11VertexShader* m_taaVelocityVS = nullptr;
	ID3D11PixelShader* m_taaVelocityPS = nullptr;
	ID3D11Buffer* m_taaVelocityCB = nullptr;	///< dynamic: the previous world x view-projection, the motion scale
	ID3D11DepthStencilState* m_taaVelocityDS = nullptr;	///< depth LESS_EQUAL with the biased raster state, no write, no stencil: the samples the draw won
	ID3D11RasterizerState* m_taaBiasRaster = nullptr;	///< the draw's raster state with kTaaRedrawBias more depth bias toward the camera
	D3D11_RASTERIZER_DESC m_taaBiasFrom = {};	///< the raster state m_taaBiasRaster was made from
	ID3D11RasterizerState* TaaBiasedRaster();	///< the bound raster state's biased twin (null: none could be made; the draw's own)
	bool m_taaVelocityFailed = false;	///< creation failed (logged once): camera motion only until the next Reset
	double m_taaPrevCamera[6] = {};	///< the previous frame's camera position and forward vector (the cut test)
	unsigned long long m_taaObjectCalls = 0, m_taaRedraws = 0, m_taaRedrawSkipped = 0, m_taaSkinDraws = 0, m_taaAutoCuts = 0, m_taaObjectsPeak = 0;	///< summary
	// F9 chunk 3b: the skin arena (each frame's copy of the skins' deformed vertices; ping-pong, 8 MB each)
	ID3D11Buffer* m_taaArena[2] = {};
	ID3D11ShaderResourceView* m_taaArenaSRV[2] = {};	///< R32_FLOAT
	ID3D11VertexShader* m_taaVelocitySkinVS = nullptr;
	UINT m_taaArenaUsed = 0;	///< floats used in this frame's arena
	unsigned long long m_taaArenaFrame = 0;	///< the armed frame m_taaArenaUsed counts for
	unsigned long long m_taaSkinRedraws = 0, m_taaArenaOverflows = 0, m_taaArenaPeak = 0;	///< summary
	// F9 chunk 3c: trees (Trees.vso): this frame's and the previous frame's sway table (c8..c18)
	ID3D11VertexShader* m_taaVelocityTreesVS = nullptr;
	float m_taaSway[2][24][4] = {};	// c8..c31 (Zero Hour Remastered wind: the tree sway table grew from c8..c18 to c8..c29)	///< [0] this frame's (the first tree draw's), [1] the previous frame's
	unsigned long long m_taaSwayFrame[2] = {};
	unsigned long long m_taaTreeRedraws = 0;	///< summary
	bool TaaEnsureVelocity();	///< false (logged once) when the velocity objects cannot be created
	void TaaObjectAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex, bool streams = false);	///< the moving mesh's redraw into the velocity target (streams: drawn from stream 0 / the bound indices, whose CPU copies can be read)
	static const UINT kTaaArenaFloats = 2u * 1024u * 1024u;	///< 8 MB per frame
	void TaaSkinCopy(TaaObjectEntry& e, bool indexed, INT baseVertex);	///< chunk 3b: a skin's vertices into this frame's arena
	bool TaaEnsureArena();	///< false (logged once) when the arena cannot be created
	void ReleaseTaaArena();
	void TaaTreeAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex);	///< chunk 3c: a swaying tree's redraw
	// F9 chunk 3f: the reactive mask (the WATER pass's draws: their pixels keep less history)
	ID3D11Texture2D* m_taaReactive = nullptr;	///< R8_UNORM, the scene depth's size and sample count (max-blended weights)
	ID3D11RenderTargetView* m_taaReactiveRTV = nullptr;
	ID3D11ShaderResourceView* m_taaReactiveSRV = nullptr;
	ID3D11Texture2D* m_taaReactive1 = nullptr;	///< R8_UNORM single sample: the pixel's largest weight (the depth pass writes it)
	ID3D11RenderTargetView* m_taaReactive1RTV = nullptr;
	ID3D11ShaderResourceView* m_taaReactive1SRV = nullptr;
	ID3D11PixelShader* m_taaReactivePS = nullptr;	///< no inputs (links with any vertex stage): the weight
	ID3D11BlendState* m_taaReactiveMax = nullptr;	///< blend op MAX
	ID3D11DepthStencilState* m_taaReactiveDS = nullptr;	///< depth LESS_EQUAL, no write, no stencil
	bool m_taaReactiveFailed = false;	///< creation failed (logged once): no reactive mask until the next Reset
	bool m_taaReactiveUsed = false;	///< this frame drew into the reactive target (it is cleared at the first such draw)
	unsigned long long m_taaReactiveDraws = 0, m_taaReactiveSkipped = 0;	///< summary
	bool TaaEnsureReactive();	///< false (logged once) when the reactive objects cannot be created
	bool TaaReactiveAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex, bool full = false);	///< a draw into the reactive target (0.5, full: 1); false when skipped
	void ReleaseTaaReactive();
	// F9 chunk 3g: moving decals and skins without history into the reactive mask
	ID3D11PixelShader* m_taaReactiveFullPS = nullptr;	///< weight 1 (a skin without a previous frame)
	ID3D11PixelShader* m_taaReactiveFF[3] = {};	///< chunk 3h: ff ps_main_reactive (8 / 1 / 2 stages): 0.5 scaled by the draw's own alpha
	unsigned long long m_taaReactiveAlpha = 0;	///< summary: reactive draws weighted by their alpha
	std::unordered_map<unsigned long long, unsigned long long> m_taaDecalHash[2];	///< [0] this frame, [1] the previous: decal key -> its vertices' hash
	std::unordered_map<unsigned long long, UINT> m_taaDecalOrdinal;	///< this frame's draws per texture and position cell (the key's second half)
	unsigned long long m_taaDecalFrame = 0;	///< m_taaFrames when m_taaDecalHash[0] was started
	unsigned long long m_taaDecalChecks = 0, m_taaDecalReactive = 0, m_taaSkinReactive = 0;	///< summary
	unsigned long long m_taaSceneReactive = 0, m_taaSceneRuns = 0;	///< summary (chunk 4, point scene): effect draws marked reactive, TAA passes at WorldSceneDone
	void TaaDecalAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex);	///< an OPAQUE decal draw: marked when its vertices changed
	// Phase 7 perf (PERF-FINDINGS.md P3): a fixed-function caster whose vertex and index buffers are static (and whose
	// alpha-test texture is neither a target nor dynamic) is not drawn into the map right after its draw (two target switches
	// per caster) but recorded and drawn with the others in one run with the map bound: at OPAQUE's end before the receivers,
	// or earlier when a static buffer or texture is written (BeforeGpuResourceWrite) or the settings change. The map keeps the
	// nearest depth per texel (depth test, no blending), which does not depend on the order of the draws: the same map.
	struct ShadowDeferredCaster
	{
		ID3D11InputLayout* layout;	///< each pointer here holds a reference until the run (or a discard) releases it
		ID3D11Buffer* vb;
		UINT vbStride, vbOffset;
		ID3D11Buffer* ib;	///< null: not indexed
		DXGI_FORMAT ibFormat;
		UINT ibOffset;
		D3D11_PRIMITIVE_TOPOLOGY topology;
		ID3D11ShaderResourceView* srv;	///< null: not alpha-tested
		ID3D11SamplerState* sampler;
		float constants[20];	///< CasterConstants: world x light, the alpha test
		UINT count, start;
		INT baseVertex;
	};
	std::vector<ShadowDeferredCaster> m_shadowDeferred;
	float m_shadowCasterConstants[20] = {};	///< the constants for m_shadowCasterWorldSerial / m_shadowCasterKey
	bool m_shadowCasterCBStale = true;	///< m_shadowCasterCB does not hold m_shadowCasterConstants
	unsigned long long m_shadowDeferredDraws = 0, m_shadowDeferredRuns = 0, m_shadowDeferredEarlyRuns = 0, m_shadowDeferredDiscarded = 0;
	unsigned long long m_shadowDeferredInlineDynamic = 0, m_shadowDeferredInlineTexture = 0;	///< summary line: casters drawn inline, why
	unsigned long long m_shadowDeferredUnsafeWrites = 0;	///< a resource write inside PrepareDraw while casters were recorded (expected 0)
	bool m_inPrepareDraw = false;	///< PrepareDraw is running (BeforeGpuResourceWrite)
	/// The recorded casters' run: draw = false only releases them (the map is cleared or not used); early = before OPAQUE's end
	void ShadowCasterFlushDeferred(bool draw, bool early);
	bool ShadowCasterDefer(bool indexed, bool alphaTest, UINT count, UINT start, INT baseVertex);	///< true: recorded

	// prewarm 2 (d3d8on11_warm.cpp): every shader variant the settings can use drawn once into 1x1 targets while the map loads
	// (PrepareFeatures), so the driver's compiles and the ports' creation are not first-use hitches in the match
public:
	/// -d3d11Profile: times one Draw*Primitive* call for <profile>.firstuse.txt (nothing without the switch)
	struct FirstUseProbe
	{
		NativeDevice8& device;
		LARGE_INTEGER t0;
		unsigned long long created0;	///< the texture, buffer and state creation ticks so far (what the draw made is told apart)
		bool on;
		explicit FirstUseProbe(NativeDevice8& d) : device(d), on(d.m_profile.enabled)
		{
			if (on)
			{
				QueryPerformanceCounter(&t0);
				created0 = device.m_profile.ticks[PROF_TEXTURE_CREATE] + device.m_profile.ticks[PROF_BUFFER_CREATE] + device.m_profile.ticks[PROF_STATE_CREATE];
				device.m_warmProbeNew = false;
			}
		}
		~FirstUseProbe()
		{
			if (on)
				device.WarmProbeEnd(t0, created0);
		}
	};
private:
	bool WarmPipelines();	///< once per device (ReleaseWarm); false: the targets could not be made
	void ReleaseWarm();
	void WarmProbeLine(const char* format, ...);
	void WarmNoteBound(const void* vs, const void* gs, const void* ps, const void* layout);	///< PrepareDraw, -d3d11Profile only
	void WarmProbeEnd(const LARGE_INTEGER& t0, unsigned long long created0);
	bool m_warmDone = false;
	bool m_warmSkippedLogged = false;
	double m_warmMs = 0.0;
	std::set<std::tuple<const void*, const void*, const void*, const void*>> m_warmSeen;	///< -d3d11Profile: combinations drawn so far
	bool m_warmProbeNew = false;	///< this draw bound a combination for the first time
	unsigned long long m_warmNewCombos = 0, m_warmStalls = 0, m_warmNewOver1 = 0;
	double m_warmNewMs = 0.0, m_warmNewMaxMs = 0.0;	///< -d3d11Profile: the first-use draws' time
	void WarmProbeSummary();
	FILE* m_warmProbeFile = nullptr;
	bool m_warmProbeFailed = false;
};

} // namespace d3d8on11
