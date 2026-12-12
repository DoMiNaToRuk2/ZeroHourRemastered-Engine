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

// D3D8on11 native renderer (-renderer d3d11native):
// M2: IDirect3D8 on DXGI with the caps oracle, IDirect3DDevice8 on a D3D11 device with a flip-model swap
// chain, an internal scene colour target (with the game's MSAA) and a D24S8 depth buffer, Clear / Present / Reset.
// M3: every resource keeps its D3D8 CPU copy (like the D3D8 managed pool) and gets a D3D11 copy: textures
// and cube textures in the matching DXGI format (converted where none matches), uploaded per dirty rectangle
// on UnlockRect / CopyRects / UpdateTexture; vertex and index buffers uploaded on Unlock (dynamic buffers
// with Map DISCARD / NO_OVERWRITE following the D3D8 lock flags).
// M4: drawing with fixed-function emulation in shaders (d3d8on11_draw.cpp, shaders/ff.hlsl).
// M9: render-target and depth textures and surfaces live on the GPU only; SetRenderTarget, Clear, CopyRects between any
// surfaces, LockRect of lockable render targets, GetFrontBuffer (d3d8on11_targets.cpp).

#pragma once

#include <d3d8.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_5.h>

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
const char* FormatName(D3DFORMAT format);

/// How the D3D8 bytes become the bytes of the D3D11 texture (d3d8on11_formats.cpp)
enum class GpuConv : unsigned char
{
	None,	///< no GPU copy (unsupported or not implemented yet; logged once)
	Copy,	///< bit-identical
	SetAlpha1555,	///< X1R5G5B5 -> B5G5R5A1 with the alpha bit set
	SetAlpha4444,	///< X4R4G4B4 -> B4G4R4A4 with the alpha nibble set
	ToBGRA8,	///< converted to B8G8R8A8 with D3D8 sampling semantics
	ToSNORM16,	///< bump formats with luminance -> R16G16B16A16_SNORM (u, v, l, 1)
	Depth,	///< M9: depth formats; a typeless texture with a depth-stencil view, no CPU copy (DepthFormats)
};

/// M9: the DXGI formats of a D3D8 depth format: the texture (typeless), its depth-stencil view and its shader view.
/// False for formats that are not depth formats.
bool DepthFormats(D3DFORMAT format, DXGI_FORMAT& typeless, DXGI_FORMAT& dsv, DXGI_FORMAT& srv);

/// The MSAA quality level of every multisampled target (scene colour and depth, render-target surfaces, substitute depth
/// buffers; they must all match): D3D11_STANDARD_MULTISAMPLE_PATTERN, or the testing aid -d3d11MsaaQuality n (G20) when
/// the device offers that level for both the colour and the depth format. 0 for a single sample.
UINT MsaaQuality(ID3D11Device* device, UINT samples);

struct GpuFormat
{
	DXGI_FORMAT dxgi = DXGI_FORMAT_UNKNOWN;
	GpuConv conv = GpuConv::None;
	unsigned int bytesPerPixel = 0;	///< of the DXGI format, 0 for block-compressed
	unsigned int bytesPerBlock = 0;	///< of the DXGI format, BC only
};

/// Optional DXGI formats the device can sample (filled from CheckFormatSupport at device creation)
struct GpuFormatCaps
{
	bool b5g6r5 = false;
	bool b5g5r5a1 = false;
	bool b4g4r4a4 = false;
	bool a8 = false;
};

GpuFormat ChooseGpuFormat(D3DFORMAT format, const GpuFormatCaps& caps, UINT width, UINT height);

/// Converts a rectangle (in pixels) of one D3D8 level into tightly packed rows of the DXGI format.
/// Not used for GpuConv::Copy, which uploads the D3D8 bytes directly.
bool ConvertRect(D3DFORMAT format, const GpuFormat& gpu, const unsigned char* srcLevel, unsigned srcPitch, UINT levelWidth, UINT levelHeight,
	const RECT& rect, std::vector<unsigned char>& out, unsigned& outPitch);

/// Phase 6 prerequisite 1 (docs\DX11_DESIGN.md section 0.42): the bytes of the textures' CPU copies (the D3D8 levels the
/// renderer keeps in memory, as D3D8's managed pool does), by pool, and for the managed pool by format and by size.
enum
{
	TEXCPU_FORMATS = 18,	///< TexCpuFormatSlot: the formats the game uses, the last slot is "other"
	TEXCPU_SIZES = 7,	///< TexCpuSizeSlot: the larger side of level 0: <=32, 64, 128, 256, 512, 1024, more
	TEXCPU_POOLS = 3	///< 0 managed, 1 default (dynamic textures; render targets have no CPU copy), 2 system memory
};
struct TexCpuMemory
{
	unsigned long long bytes[TEXCPU_FORMATS][TEXCPU_SIZES] = {};	///< managed pool only
	unsigned long long count[TEXCPU_FORMATS][TEXCPU_SIZES] = {};	///< managed pool only
	unsigned long long poolBytes[TEXCPU_POOLS] = {};
	unsigned long long poolCount[TEXCPU_POOLS] = {};
};
unsigned TexCpuFormatSlot(D3DFORMAT format);
const char* TexCpuFormatSlotName(unsigned slot);
unsigned TexCpuSizeSlot(UINT width, UINT height);
const char* TexCpuSizeSlotName(unsigned slot);

/// Phase 6 prerequisites 1 and 2: the textures' CPU copies (NativeDevice8::TexStats). G56 (W3a): kept apart from
/// ResourceStats, as the device's last member, so ResourceStats and every device member before it keep their M10 layout
/// (the two 2 KB tables inside ResourceStats had moved the draw path's members by 4.2 KB).
struct TexCpuStats
{
	TexCpuMemory texCpu;	///< the textures' CPU copies now
	TexCpuMemory texCpuPeak;	///< as they were when the managed pool's copies were largest
	unsigned long long texCpuPeakPresent = 0;	///< the present count when texCpuPeak was taken
	// Phase 6 prerequisite 2: CPU copies dropped once the D3D11 copy existed (IRemasterD3D11Ext::DropTextureCpuCopy)
	unsigned long long texCpuMarked = 0;	///< textures the game said it can reload (DropTextureCpuCopy calls accepted)
	unsigned long long texCpuDrops = 0;	///< CPU copies freed
	unsigned long long texCpuDroppedBytes = 0;	///< their bytes (cumulative)
	unsigned long long texCpuDroppedNow = 0;	///< bytes of the copies dropped and not read back, of textures still alive
	unsigned long long texCpuDroppedPeak = 0;	///< the largest texCpuDroppedNow
	unsigned long long texCpuReadbacks = 0;	///< dropped copies read back from the D3D11 copy (a later LockRect, CopyRects, UpdateTexture)
	unsigned long long texCpuReadbackBytes = 0;
	unsigned long long texCpuReadbackTicks = 0;	///< QueryPerformanceCounter ticks spent in the read-backs
	unsigned long long texCpuReadbackMaxTicks = 0;	///< the longest one
	unsigned long long texCpuLost = 0;	///< dropped textures used after a device loss without the game reloading them (zeros)
};

/// Counters reported when the device is released and by -d3d8on11SelfTest
struct ResourceStats
{
	unsigned long long texturesCreated = 0;
	unsigned long long textureCreateFailures = 0;	///< CreateTexture / CreateCubeTexture calls that failed
	unsigned long long gpuTextures = 0;	///< D3D11 textures created
	unsigned long long gpuTextureFailures = 0;	///< D3D11 texture creation failed, or a format without a GPU copy
	unsigned long long textureUploads = 0;
	unsigned long long textureUploadBytes = 0;
	unsigned long long convertedUploads = 0;
	unsigned long long buffersCreated = 0;
	unsigned long long gpuBufferFailures = 0;
	unsigned long long bufferUploads = 0;
	unsigned long long bufferUploadBytes = 0;
	unsigned long long bufferUploadBytesByMode[4] = {};	///< static (UpdateSubresource), DISCARD, NOOVERWRITE, plain lock of a dynamic buffer (whole copy)
	unsigned long long bufferUploadsByMode[4] = {};
	unsigned long long texturesRebuilt = 0;	///< D3D11 textures made again after a device loss
	unsigned long long buffersRebuilt = 0;	///< D3D11 buffers made again after a device loss
};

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
// Resources

class Surface8;

/// The levels (and faces) of a texture and its D3D11 copy. Shared by Texture8 and CubeTexture8.
class GpuTexture
{
public:
	GpuTexture() = default;
	~GpuTexture() { Destroy(); }
	GpuTexture(const GpuTexture&) = delete;
	GpuTexture& operator=(const GpuTexture&) = delete;
	void Destroy();	///< deletes the levels and the D3D11 copy
	void Init(NativeDevice8* device, IUnknown* container, UINT width, UINT height, UINT levels, UINT faces, DWORD usage, D3DFORMAT format, D3DPOOL pool);

	UINT Levels() const { return m_levels; }
	UINT Faces() const { return m_faces; }
	D3DFORMAT Format() const { return m_format; }
	D3DPOOL Pool() const { return m_pool; }
	DWORD Usage() const { return m_usage; }
	Surface8* Surface(UINT face, UINT level) const { return (face < m_faces && level < m_levels) ? m_surfaces[face * m_levels + level] : nullptr; }
	const GpuFormat& Gpu() const { return m_gpu; }
	bool WantsGpuCopy() const { return m_gpu.conv != GpuConv::None && m_pool != D3DPOOL_SYSTEMMEM; }
	/// M9: render-target and depth textures keep their contents only on the GPU (no CPU copy, like D3D8's DEFAULT pool)
	bool GpuOnly() const { return (m_usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) != 0 || m_gpu.conv == GpuConv::Depth; }

	/// Uploads a rectangle (pixels) of one level from its CPU copy into the D3D11 copy, if that exists (M10b: it is made from
	/// the whole CPU copy when the texture is first needed).
	void Upload(Surface8* surface, const RECT& rect);
	void UploadAll();
	void UploadRect(Surface8* surface, const RECT& rect);	///< Upload without its profile section (M10b)
	ID3D11Texture2D* Texture();	///< null when there is no GPU copy
	ID3D11ShaderResourceView* SRV();	///< all levels; null when there is no GPU copy

	/// Phase 6 prerequisite 2 (IRemasterD3D11Ext::DropTextureCpuCopy): the game can reload this texture, so its D3D11 copy is
	/// made now (if it has none) and its CPU copy freed. False for a texture that keeps its CPU copy.
	bool AllowDropCpu();
	bool CpuDropped() const { return m_cpuDropped; }
	bool CpuPinned() const { return m_cpuPinned; }
	/// Reads the D3D11 copy back into a new CPU copy (a lock, CopyRects or UpdateTexture of a dropped texture); the texture
	/// keeps it from then on.
	void RestoreCpu();

	/// W4 (render scale, d3d8on11_world.cpp): a render-target texture of the back buffer's size that is drawn into, or gets a
	/// copy of the back buffer, inside the scaled world (the screen filter's and the heat haze's) gets a twin of the scaled
	/// world's size, which holds its contents from then on: it is sampled in its place, drawn into inside the scaled world, and
	/// downsampled into the texture's own D3D11 copy before that is read or drawn into at its own size.
	struct ScaleTwin
	{
		ID3D11Texture2D* texture = nullptr;
		ID3D11RenderTargetView* rtv = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		UINT width = 0, height = 0;
		bool current = false;	///< the twin holds the texture's contents
		bool levelStale = false;	///< current, and the texture's own D3D11 copy is older (a read downsamples first)
	};
	ScaleTwin& Twin() { return m_twin; }
	void ReleaseTwin();	///< the texture's own copy keeps what it holds (the caller downsamples first when it must)

	/// F7 (version 18, SetCompanionTextures): the normal map linked to this texture (referenced), or null
	IDirect3DBaseTexture8* NormalCompanion() const { return m_nmCompanion; }
	void SetNormalCompanion(IDirect3DBaseTexture8* normal);	///< references the new one, releases the old one (null unlinks)
	/// F7 chunk 4 (SetCompanionRoughness): the roughness map (red roughness, green metallic) linked to this texture, or null
	IDirect3DBaseTexture8* RoughCompanion() const { return m_rghCompanion; }
	void SetRoughCompanion(IDirect3DBaseTexture8* rough);
	/// small visuals track (SetCompanionTeamGlow): the team colour glow map linked to this texture, or null
	IDirect3DBaseTexture8* GlowCompanion() const { return m_glowCompanion; }
	void SetGlowCompanion(IDirect3DBaseTexture8* glow);

private:
	bool EnsureGpu();
	/// M10b: every level's CPU copy (converted to the D3D11 format) as CreateTexture2D initial data; false: some level has none
	bool InitialData(std::vector<D3D11_SUBRESOURCE_DATA>& init, std::vector<std::vector<unsigned char>>& converted);
	NativeDevice8* m_device = nullptr;
	std::vector<Surface8*> m_surfaces;	///< face-major: face * levels + level (D3D11 subresource order)
	UINT m_width = 0, m_height = 0, m_levels = 0, m_faces = 1;
	DWORD m_usage = 0;
	D3DFORMAT m_format = D3DFMT_UNKNOWN;
	D3DPOOL m_pool = D3DPOOL_MANAGED;
	GpuFormat m_gpu;
	ID3D11Texture2D* m_texture = nullptr;
	ID3D11ShaderResourceView* m_srv = nullptr;
	D3D11_TEXTURE2D_DESC m_desc = {};	///< of m_texture (M10b: the key of the device's texture pool)
	bool m_gpuFailed = false;
	unsigned m_generation = 0;	///< NativeDevice8::Generation() the D3D11 copy was made under (device loss)
	std::vector<unsigned char> m_scratch;
	// Phase 6 prerequisite 1: this texture's share of ResourceStats::texCpu
	void CountCpu(int sign);
	unsigned long long m_cpuBytes = 0;	///< the bytes of all levels' CPU copies (0 without a CPU copy)
	unsigned char m_cpuPool = 0, m_cpuFormat = 0, m_cpuSize = 0;	///< its TEXCPU_POOLS / format / size slots
	bool m_cpuCounted = false;	///< m_cpuBytes is in texCpu now
	// Phase 6 prerequisite 2
	void MaybeDropCpu();	///< frees the CPU copy when it is wanted and allowed and the D3D11 copy holds the texels
	bool m_dropWanted = false;	///< DropTextureCpuCopy accepted this texture
	bool m_cpuDropped = false;	///< the levels have no CPU copy now (Surface8::m_bits empty)
	bool m_cpuPinned = false;	///< read back once: keeps its CPU copy from then on
	// W4
	ScaleTwin m_twin;
	// F7 (after the last member, G56)
	IDirect3DBaseTexture8* m_nmCompanion = nullptr;
	IDirect3DBaseTexture8* m_rghCompanion = nullptr;	// F7 chunk 4
	IDirect3DBaseTexture8* m_glowCompanion = nullptr;	// small visuals track (team colour glow)
};

/// Returns the GpuTexture behind a texture created by the native device (2D or cube), else null.
GpuTexture* GetGpuTexture(IDirect3DBaseTexture8* texture);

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
	STDMETHOD_(DWORD, SetLOD)(DWORD LODNew) override;	///< managed textures only, as in D3D8
	STDMETHOD_(DWORD, GetLOD)() override { return m_lod; }
	STDMETHOD_(DWORD, GetLevelCount)() override { return m_tex.Levels(); }
	STDMETHOD(GetLevelDesc)(UINT Level, D3DSURFACE_DESC* pDesc) override;
	STDMETHOD(GetSurfaceLevel)(UINT Level, IDirect3DSurface8** ppSurfaceLevel) override;
	STDMETHOD(LockRect)(UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) override;
	STDMETHOD(UnlockRect)(UINT Level) override;
	STDMETHOD(AddDirtyRect)(CONST RECT* pDirtyRect) override;

	Surface8* Level(UINT level) { return m_tex.Surface(0, level); }
	GpuTexture& Gpu() { return m_tex; }
	NativeDevice8* Device() const { return m_device; }

private:
	~Texture8();
	LONG m_ref = 1;
	NativeDevice8* m_device;
	GpuTexture m_tex;
	DWORD m_priority = 0;
	DWORD m_lod = 0;
};

class CubeTexture8 final : public IDirect3DCubeTexture8
{
public:
	CubeTexture8(NativeDevice8* device, UINT edge, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool);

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
	STDMETHOD_(D3DRESOURCETYPE, GetType)() override { return D3DRTYPE_CUBETEXTURE; }
	STDMETHOD_(DWORD, SetLOD)(DWORD LODNew) override;	///< managed textures only, as in D3D8
	STDMETHOD_(DWORD, GetLOD)() override { return m_lod; }
	STDMETHOD_(DWORD, GetLevelCount)() override { return m_tex.Levels(); }
	STDMETHOD(GetLevelDesc)(UINT Level, D3DSURFACE_DESC* pDesc) override;
	STDMETHOD(GetCubeMapSurface)(D3DCUBEMAP_FACES FaceType, UINT Level, IDirect3DSurface8** ppCubeMapSurface) override;
	STDMETHOD(LockRect)(D3DCUBEMAP_FACES FaceType, UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags) override;
	STDMETHOD(UnlockRect)(D3DCUBEMAP_FACES FaceType, UINT Level) override;
	STDMETHOD(AddDirtyRect)(D3DCUBEMAP_FACES FaceType, CONST RECT* pDirtyRect) override;

	GpuTexture& Gpu() { return m_tex; }

private:
	~CubeTexture8();
	LONG m_ref = 1;
	NativeDevice8* m_device;
	GpuTexture m_tex;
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

	/// Level of a texture: the GpuTexture that uploads it and its D3D11 subresource index.
	void SetOwner(GpuTexture* owner, UINT subresource) { m_owner = owner; m_subresource = subresource; }
	GpuTexture* Owner() const { return m_owner; }
	UINT Subresource() const { return m_subresource; }
	/// Marks a rectangle as changed outside LockRect (CopyRects, UpdateTexture, AddDirtyRect) and uploads it.
	void Changed(const RECT* rect);
	/// Phase 6 prerequisite 2: a level of a texture whose CPU copy was dropped gets it back from the D3D11 copy first. Call
	/// before Bits() is read or written outside LockRect. False when the surface has no CPU copy (a GPU surface).
	bool EnsureCpu();

	// M9: surfaces whose contents live only on the GPU: the back buffer and the automatic depth buffer (views owned by
	// the device), levels of render-target and depth textures (the owner's D3D11 texture), and the stand-alone surfaces
	// of CreateRenderTarget / CreateDepthStencilSurface (their own D3D11 texture). See d3d8on11_targets.cpp.
	bool IsGpu() const { return m_gpu; }
	bool IsDepth() const;
	UINT Samples() const { return m_samples; }
	ID3D11Texture2D* GpuTexture2D();	///< the D3D11 texture that holds the contents (null if none could be created)
	UINT GpuSubresource() const { return m_owner ? m_subresource : 0; }
	ID3D11RenderTargetView* RTV();	///< colour surfaces with D3DUSAGE_RENDERTARGET (created on first use)
	ID3D11DepthStencilView* DSV();	///< depth surfaces (created on first use)
	/// Back buffer and automatic depth buffer: the device's scene targets (not owned; set again after Reset).
	void SetExternal(ID3D11Texture2D* texture, ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, UINT samples);
	/// CreateRenderTarget / CreateDepthStencilSurface: creates the surface's own D3D11 texture.
	bool CreateStandalone(UINT samples, bool lockable);
	bool Lockable() const { return m_lockable; }

private:
	friend class GpuTexture;
	~Surface8();
	void AddDirty(const RECT* rect);
	void ReleaseGpu();
	void CheckGeneration();	///< device loss: a stand-alone surface makes its D3D11 texture again (contents lost, like D3D8's DEFAULT pool)
	LONG m_ref = 1;
	NativeDevice8* m_device;
	IUnknown* m_container;
	GpuTexture* m_owner = nullptr;
	UINT m_subresource = 0;
	D3DSURFACE_DESC m_desc = {};
	std::vector<unsigned char> m_bits;
	unsigned int m_pitch = 0;
	int m_locks = 0;
	RECT m_dirty = {};	///< pending upload, empty when right <= left
	// M9 (d3d8on11_targets.cpp)
	bool m_gpu = false;	///< contents on the GPU only (no CPU copy)
	bool m_external = false;	///< views and texture belong to the device (back buffer, automatic depth)
	bool m_lockable = false;	///< CreateRenderTarget(Lockable = TRUE): LockRect reads the GPU contents back
	unsigned m_gpuGeneration = 0;	///< stand-alone surfaces: NativeDevice8::Generation() of m_texture
	UINT m_samples = 1;
	ID3D11Texture2D* m_texture = nullptr;	///< stand-alone surfaces: owned; external: the device's
	ID3D11RenderTargetView* m_rtv = nullptr;	///< owned unless external
	ID3D11DepthStencilView* m_dsv = nullptr;	///< owned unless external
	std::vector<unsigned char> m_lockBits;	///< LockRect of a lockable GPU surface
	DWORD m_lockFlags = 0;
};

/// CPU copy plus D3D11 buffer of a vertex or index buffer (shared by VertexBuffer8 and IndexBuffer8).
/// The game always writes into the CPU copy; Unlock moves the written range to the GPU:
/// DYNAMIC buffers with Map(WRITE_DISCARD) for D3DLOCK_DISCARD, Map(WRITE_NO_OVERWRITE) for D3DLOCK_NOOVERWRITE
/// and a full copy with WRITE_DISCARD for a lock without either flag (D3D8 keeps the contents then);
/// other buffers with UpdateSubresource of the written range.
class GpuBuffer
{
public:
	GpuBuffer() = default;
	~GpuBuffer() { Destroy(); }
	GpuBuffer(const GpuBuffer&) = delete;
	GpuBuffer& operator=(const GpuBuffer&) = delete;
	void Destroy();
	void Init(NativeDevice8* device, UINT length, DWORD usage, UINT bindFlags);
	HRESULT Lock(UINT offset, UINT size, BYTE** ppbData, DWORD flags);
	HRESULT Unlock();
	ID3D11Buffer* Buffer();	///< null if the D3D11 buffer could not be created
	const std::vector<unsigned char>& Data() const { return m_data; }
	bool Dynamic() const { return m_dynamic; }

private:
	bool EnsureGpu();
	void Upload(UINT start, UINT end, DWORD flags);
	NativeDevice8* m_device = nullptr;
	std::vector<unsigned char> m_data;
	ID3D11Buffer* m_buffer = nullptr;
	unsigned m_generation = 0;	///< NativeDevice8::Generation() the D3D11 buffer was made under (device loss)
	UINT m_bind = 0;
	bool m_dynamic = false;
	bool m_gpuFailed = false;
	int m_locks = 0;
	UINT m_lockStart = 0, m_lockEnd = 0;
	DWORD m_lockFlags = 0;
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
	STDMETHOD(Unlock)() override;
	STDMETHOD(GetDesc)(D3DVERTEXBUFFER_DESC* pDesc) override;

	GpuBuffer& Gpu() { return m_buffer; }

private:
	~VertexBuffer8();
	LONG m_ref = 1;
	NativeDevice8* m_device;
	D3DVERTEXBUFFER_DESC m_desc = {};
	GpuBuffer m_buffer;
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
	STDMETHOD(Unlock)() override;
	STDMETHOD(GetDesc)(D3DINDEXBUFFER_DESC* pDesc) override;

	GpuBuffer& Gpu() { return m_buffer; }
	D3DFORMAT Format() const { return m_desc.Format; }

private:
	~IndexBuffer8();
	LONG m_ref = 1;
	NativeDevice8* m_device;
	D3DINDEXBUFFER_DESC m_desc = {};
	GpuBuffer m_buffer;
};

// ---------------------------------------------------------------------------------------------------
// IDirect3D8 on DXGI

/// W3b (G56): how long GetAdapterDisplayMode keeps the display mode it read (AdapterOutput::cachedMode)
static const ULONGLONG kDisplayModeCacheMs = 250;

struct AdapterOutput
{
	IDXGIAdapter1* adapter = nullptr;
	IDXGIOutput* output = nullptr;
	DXGI_ADAPTER_DESC1 adapterDesc = {};
	DXGI_OUTPUT_DESC outputDesc = {};
	LARGE_INTEGER umdVersion = {};
	std::vector<D3DDISPLAYMODE> modes;
	// W3b (G56): GetAdapterDisplayMode's last answer (EnumDisplaySettings is a system call of about 10 us, and D3DX asks for
	// the display mode on every surface load, several times a frame), kept for kDisplayModeCacheMs or until the device changes
	// the display mode itself (NativeDirect3D8::InvalidateDisplayModes)
	D3DDISPLAYMODE cachedMode = {};
	ULONGLONG cachedModeTick = 0;
	bool cachedModeValid = false;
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
	/// The D3D11 device for a D3D8 adapter (feature level 11_0; the debug layer with -d3d11debug). Also used after a device loss.
	HRESULT CreateD3D11Device(UINT adapter, ID3D11Device** device, ID3D11DeviceContext** context);
	/// DXGI_FEATURE_PRESENT_ALLOW_TEARING (IDXGIFactory5): windowed flip-model presents may skip the refresh (G25)
	bool TearingSupported() const { return m_tearingSupported; }
	/// M10: the GPU that renders every D3D8 adapter (ChooseRenderAdapter) and what its D3D11 device supports
	const DXGI_ADAPTER_DESC1& RenderAdapterDesc() const { return m_renderDesc; }
	/// The MSAA resolve can average in sRGB space (the NVIDIA D3D8 driver's gamma-correct resolve, gap G15)
	bool SrgbResolve() const { return m_srgbResolve; }
	/// W3b: the display mode changed (the device's ChangeDisplaySettingsEx): GetAdapterDisplayMode asks Windows again
	void InvalidateDisplayModes();

private:
	~NativeDirect3D8();
	LONG m_ref = 1;
	HMODULE m_d3d11;
	HMODULE m_dxgi;
	IDXGIFactory1* m_factory;
	bool m_tearingSupported = false;
	std::vector<AdapterOutput> m_adapters;
	bool ChooseRenderAdapter();
	bool ProbeRenderDevice();
	bool DeviceSupportsSamples(D3DFORMAT format, D3DMULTISAMPLE_TYPE type) const;
	IDXGIAdapter1* m_renderAdapter = nullptr;	///< M10: the GPU that renders (high-performance GPU, -d3d11Adapter or -d3d11Warp)
	DXGI_ADAPTER_DESC1 m_renderDesc = {};
	LARGE_INTEGER m_renderUmd = {};
	bool m_colorSamples[17] = {};	///< M10: B8G8R8A8 render targets with n samples are supported by the render device
	bool m_depthSamples[17] = {};	///< and D24S8 depth buffers
	bool m_srgbResolve = true;
	CapsOracle m_oracle;
};

} // namespace d3d8on11
