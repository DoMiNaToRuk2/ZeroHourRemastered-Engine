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

// D3D8on11 native renderer: textures, cube textures, surfaces, vertex and index buffers (milestone M3).
//
// Every resource keeps a CPU copy that behaves like D3D8 managed / system memory (always lockable, what the
// game and the statically linked D3DX8 read and write), plus a D3D11 copy for drawing:
//   - textures: created on the first upload, in the DXGI format from ChooseGpuFormat; UnlockRect uploads only
//     the rectangle that was locked (UpdateSubresource with a box), CopyRects / UpdateTexture / AddDirtyRect
//     upload what they changed. Nothing is uploaded when a texture is bound, so unchanged textures cost nothing
//     (W3DNext's re-upload-on-bind trap, docs\DX11_DESIGN.md). SYSTEMMEM textures have no GPU copy, as in D3D8.
//   - buffers: see GpuBuffer in d3d8on11_native.h.
// Like D3D8, a resource holds a reference to its device.
//
// Phase 6 prerequisite 2 (docs\DX11_DESIGN.md section 0.42): a texture the game can reload by itself
// (IRemasterD3D11Ext::DropTextureCpuCopy; W3D marks the textures it loads from files) gets its D3D11 copy at once and
// frees its CPU copy. A later lock, CopyRects or UpdateTexture of it reads the D3D11 copy back first (RestoreCpu) and the texture
// keeps its CPU copy from then on. After a device loss the game loads such textures from their files again.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include <stdio.h>
#include <string.h>

namespace d3d8on11
{

template <typename T>
static void SafeRelease(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

static inline bool RectEmpty(const RECT& r)
{
	return r.right <= r.left || r.bottom <= r.top;
}

static void RectUnion(RECT& a, const RECT& b)
{
	if (RectEmpty(b))
		return;
	if (RectEmpty(a))
	{
		a = b;
		return;
	}
	a.left = b.left < a.left ? b.left : a.left;
	a.top = b.top < a.top ? b.top : a.top;
	a.right = b.right > a.right ? b.right : a.right;
	a.bottom = b.bottom > a.bottom ? b.bottom : a.bottom;
}

static UINT FullMipCount(UINT width, UINT height)
{
	UINT levels = 1;
	while (width > 1 || height > 1)
	{
		width = width > 1 ? width / 2 : 1;
		height = height > 1 ? height / 2 : 1;
		++levels;
	}
	return levels;
}

// ---------------------------------------------------------------------------------------------------
// GpuTexture

void GpuTexture::Init(NativeDevice8* device, IUnknown* container, UINT width, UINT height, UINT levels, UINT faces, DWORD usage, D3DFORMAT format, D3DPOOL pool)
{
	m_device = device;
	m_width = width;
	m_height = height;
	m_levels = levels == 0 ? FullMipCount(width, height) : levels;
	m_faces = faces;
	m_usage = usage;
	m_format = format;
	m_pool = pool;
	m_gpu = ChooseGpuFormat(format, device->FormatCaps(), width, height);

	// M9: render-target and depth textures have no CPU copy; what is drawn into them lives on the GPU, and D3D8 cannot
	// lock them either (DEFAULT pool).
	const bool cpu = !GpuOnly();
	if (m_gpu.conv == GpuConv::None && pool != D3DPOOL_SYSTEMMEM)
	{
		char key[64];
		snprintf(key, sizeof(key), "texture.format.%s", FormatName(format));
		LogOnce(key, "texture format %s (%d) has no D3D11 copy yet; it will not be drawn", FormatName(format), (int)format);
		++device->Stats().gpuTextureFailures;
	}

	m_surfaces.reserve(m_levels * m_faces);
	for (UINT f = 0; f < m_faces; ++f)
	{
		UINT w = width, h = height;
		for (UINT l = 0; l < m_levels; ++l)
		{
			Surface8* s = new Surface8(device, container, w, h, format, usage, pool, D3DMULTISAMPLE_NONE, cpu);
			s->SetOwner(this, f * m_levels + l);
			m_surfaces.push_back(s);
			w = w > 1 ? w / 2 : 1;
			h = h > 1 ? h / 2 : 1;
		}
	}

	// Phase 6 prerequisite 1: count the CPU copy
	if (cpu)
	{
		for (Surface8* s : m_surfaces)
			m_cpuBytes += s->Desc().Size;
		m_cpuPool = (unsigned char)(pool == D3DPOOL_MANAGED ? 0 : pool == D3DPOOL_DEFAULT ? 1 : 2);
		m_cpuFormat = (unsigned char)TexCpuFormatSlot(format);
		m_cpuSize = (unsigned char)TexCpuSizeSlot(width, height);
		CountCpu(+1);
	}
}

// Phase 6 prerequisite 1: adds this texture's CPU copy to ResourceStats::texCpu (sign +1) or takes it away (-1). When the
// managed pool's total reaches a new high, the whole breakdown is kept as texCpuPeak (a copy of two small tables).
void GpuTexture::CountCpu(int sign)
{
	if (!m_device || m_cpuBytes == 0 || m_cpuCounted == (sign > 0))
		return;
	TexCpuStats& stats = m_device->TexStats();
	TexCpuMemory& t = stats.texCpu;
	if (sign > 0)
	{
		t.poolBytes[m_cpuPool] += m_cpuBytes;
		++t.poolCount[m_cpuPool];
		if (m_cpuPool == 0)
		{
			t.bytes[m_cpuFormat][m_cpuSize] += m_cpuBytes;
			++t.count[m_cpuFormat][m_cpuSize];
			if (t.poolBytes[0] > stats.texCpuPeak.poolBytes[0])
			{
				stats.texCpuPeak = t;
				stats.texCpuPeakPresent = m_device->PresentCount();
			}
		}
		m_cpuCounted = true;
	}
	else
	{
		t.poolBytes[m_cpuPool] -= m_cpuBytes;
		--t.poolCount[m_cpuPool];
		if (m_cpuPool == 0)
		{
			t.bytes[m_cpuFormat][m_cpuSize] -= m_cpuBytes;
			--t.count[m_cpuFormat][m_cpuSize];
		}
		m_cpuCounted = false;
	}
}

void GpuTexture::SetNormalCompanion(IDirect3DBaseTexture8* normal)
{
	if (normal == m_nmCompanion)
		return;
	if (normal)
		normal->AddRef();
	if (m_nmCompanion)
		m_nmCompanion->Release();
	m_nmCompanion = normal;
}

void GpuTexture::SetRoughCompanion(IDirect3DBaseTexture8* rough)
{
	if (rough == m_rghCompanion)
		return;
	if (rough)
		rough->AddRef();
	if (m_rghCompanion)
		m_rghCompanion->Release();
	m_rghCompanion = rough;
}

void GpuTexture::SetGlowCompanion(IDirect3DBaseTexture8* glow)
{
	if (glow == m_glowCompanion)
		return;
	if (glow)
		glow->AddRef();
	if (m_glowCompanion)
		m_glowCompanion->Release();
	m_glowCompanion = glow;
}

void GpuTexture::Destroy()
{
	SetNormalCompanion(nullptr);	// F7
	SetRoughCompanion(nullptr);	// F7 chunk 4
	SetGlowCompanion(nullptr);	// small visuals track
	CountCpu(-1);
	if (m_cpuDropped && m_device)
	{
		m_device->TexStats().texCpuDroppedNow -= m_cpuBytes;
		m_cpuDropped = false;
	}
	ReleaseTwin();	// W4
	for (Surface8* s : m_surfaces)
		delete s;
	m_surfaces.clear();
	// M10b: a plain texture's D3D11 copy goes back to the device's pool, so the next texture of the same description (the
	// text renderer makes and frees several every frame) does not have to create one.
	if (m_texture && m_srv && m_device && m_generation == m_device->Generation()
		&& m_device->ReturnPooledTexture(m_desc, m_texture, m_srv))
	{
		m_texture = nullptr;
		m_srv = nullptr;
	}
	SafeRelease(m_srv);
	SafeRelease(m_texture);
}

void GpuTexture::ReleaseTwin()
{
	SafeRelease(m_twin.srv);
	SafeRelease(m_twin.rtv);
	SafeRelease(m_twin.texture);
	m_twin = ScaleTwin();
}

bool GpuTexture::EnsureGpu()
{
	// Device loss (NativeDevice8::RecreateDevice): a copy made on the old D3D11 device is dropped and made again on the
	// new one; a texture with a CPU copy uploads all of it (D3D8's managed pool restores itself the same way), a
	// render-target or depth texture starts empty (D3D8's DEFAULT pool loses its contents).
	bool rebuild = false;
	if (m_generation != m_device->Generation())
	{
		rebuild = m_texture != nullptr;
		SafeRelease(m_srv);
		SafeRelease(m_texture);
		ReleaseTwin();	// W4: made on the old device (its contents are lost with the texture's)
		for (Surface8* s : m_surfaces)
			s->ReleaseGpu();	// a level's render-target / depth-stencil views
		m_gpuFailed = false;
		m_generation = m_device->Generation();
	}
	if (m_texture)
		return true;
	if (m_gpuFailed || !WantsGpuCopy())
		return false;
	if (m_cpuDropped)
	{
		// Phase 6 prerequisite 2: the CPU copy was dropped and the D3D11 copy went with the lost device. The game reloads its
		// textures from their files after a Reset (DX8Wrapper::Reset_Device invalidates every texture of the asset manager),
		// so this texture should not be drawn again; if it is, it is drawn from an empty copy.
		++m_device->TexStats().texCpuLost;
		LogOnce("texcpu.lost", "a texture whose CPU copy was dropped was used after a device loss without being reloaded; it is drawn empty (counted in the release summary)");
	}

	D3D11_TEXTURE2D_DESC td = {};
	td.Width = m_width;
	td.Height = m_height;
	td.MipLevels = m_levels;
	td.ArraySize = m_faces;
	td.Format = m_gpu.dxgi;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	if (m_gpu.conv == GpuConv::Depth)
		td.BindFlags |= D3D11_BIND_DEPTH_STENCIL;	// M9: depth textures (render-to-texture with a depth texture)
	else if (m_usage & D3DUSAGE_RENDERTARGET)
		td.BindFlags |= D3D11_BIND_RENDER_TARGET;	// M9: render-target textures
	if (m_faces == 6)
		td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
	m_desc = td;
	if (!rebuild && m_device->TakePooledTexture(td, &m_texture, &m_srv))
	{
		// M10b: a pooled copy holds an earlier texture's texels; this texture's are its CPU copy (zero where never
		// written, as a new D3D11 texture starts), so all of it is uploaded first.
		if (!GpuOnly())
			UploadAll();
		MaybeDropCpu();	// Phase 6 prerequisite 2
		return true;
	}
	// M10b (G45): a texture with a CPU copy is made with all of it as initial data, when it is first needed (a draw, a
	// copy, a read), like D3D8's managed pool fills its video-memory copy on first use. Unlocks before that only change the
	// CPU copy. One CreateTexture2D with data replaces a create and an UpdateSubresource per level; texels the game never
	// wrote are the CPU copy's zeros instead of whatever the new D3D11 memory held.
	std::vector<D3D11_SUBRESOURCE_DATA> init;
	std::vector<std::vector<unsigned char>> converted;
	const bool withData = !GpuOnly() && InitialData(init, converted);
	HRESULT hr;
	{
		ProfileScope prof(m_device->Profile(), PROF_TEXTURE_CREATE);
		hr = m_device->D3D11Device()->CreateTexture2D(&td, withData ? init.data() : nullptr, &m_texture);
	}
	if (FAILED(hr))
	{
		m_gpuFailed = true;
		++m_device->Stats().gpuTextureFailures;
		Log("D3D8on11: CreateTexture2D %ux%u levels=%u faces=%u %s (DXGI %d) failed (hr 0x%08lX)", m_width, m_height, m_levels, m_faces,
			FormatName(m_format), (int)m_gpu.dxgi, (unsigned long)hr);
		return false;
	}
	++m_device->Stats().gpuTextures;
	if (rebuild)
		++m_device->Stats().texturesRebuilt;
	if (!GpuOnly() && !withData)
		UploadAll();
	MaybeDropCpu();	// Phase 6 prerequisite 2
	return true;
}

// ---------------------------------------------------------------------------------------------------
// Phase 6 prerequisite 2: dropping the CPU copy of textures the game can reload

bool GpuTexture::AllowDropCpu()
{
	// Only a 2D texture of the managed pool that is not dynamic and whose D3D11 copy holds the very bytes of its D3D8 levels
	// (GpuConv::Copy: DXT1-5, A8R8G8B8, X8R8G8B8 and the 16-bit formats the GPU samples directly), so a read-back gives the
	// D3D8 bytes again.
	if (m_pool != D3DPOOL_MANAGED || m_faces != 1 || GpuOnly() || (m_usage & D3DUSAGE_DYNAMIC) || m_gpu.conv != GpuConv::Copy || m_cpuBytes == 0)
		return false;
	if (!m_dropWanted)
	{
		m_dropWanted = true;
		++m_device->TexStats().texCpuMarked;
	}
	// The D3D11 copy is made now rather than at the first draw: the game loads (preloads) far more textures than it draws
	// (a Tournament Desert replay: about 650 textures with a CPU copy, about 155 D3D11 copies made by draws), and a texture
	// never drawn would otherwise keep its CPU copy. EnsureGpu drops the CPU copy once the D3D11 copy holds the texels.
	if (!m_texture || m_generation != m_device->Generation())
		EnsureGpu();
	else
		MaybeDropCpu();
	return true;
}

void GpuTexture::MaybeDropCpu()
{
	if (!m_dropWanted || m_cpuDropped || m_cpuPinned || !m_texture || m_generation != m_device->Generation())
		return;
	// A level that is locked, or holds changes not uploaded yet (a lock with D3DLOCK_NO_DIRTY_UPDATE), keeps the copy.
	for (Surface8* s : m_surfaces)
		if (s->m_locks != 0 || !RectEmpty(s->m_dirty) || s->m_bits.empty())
			return;
	// CreateTexture2D and UpdateSubresource have taken their own copy of the data, so the CPU copy can go now.
	for (Surface8* s : m_surfaces)
		std::vector<unsigned char>().swap(s->m_bits);
	CountCpu(-1);
	m_cpuDropped = true;
	TexCpuStats& stats = m_device->TexStats();
	++stats.texCpuDrops;
	stats.texCpuDroppedBytes += m_cpuBytes;
	stats.texCpuDroppedNow += m_cpuBytes;
	if (stats.texCpuDroppedNow > stats.texCpuDroppedPeak)
		stats.texCpuDroppedPeak = stats.texCpuDroppedNow;
}

void GpuTexture::RestoreCpu()
{
	if (!m_cpuDropped)
		return;
	LARGE_INTEGER t0, t1;
	QueryPerformanceCounter(&t0);
	TexCpuStats& stats = m_device->TexStats();
	for (Surface8* s : m_surfaces)
		s->m_bits.assign(s->m_desc.Size, 0);
	m_cpuDropped = false;
	m_cpuPinned = true;	// a texture that is read or written again keeps its copy from then on
	stats.texCpuDroppedNow -= m_cpuBytes;
	CountCpu(+1);
	++stats.texCpuReadbacks;
	stats.texCpuReadbackBytes += m_cpuBytes;

	bool ok = false;
	if (m_texture && m_generation == m_device->Generation())
	{
		// The D3D11 copy holds the D3D8 bytes (GpuConv::Copy), so it is copied into a staging texture and read row by row.
		D3D11_TEXTURE2D_DESC sd = m_desc;
		sd.Usage = D3D11_USAGE_STAGING;
		sd.BindFlags = 0;
		sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		sd.MiscFlags = 0;
		ID3D11Texture2D* staging = nullptr;
		ID3D11DeviceContext* ctx = m_device->Context();
		if (SUCCEEDED(m_device->D3D11Device()->CreateTexture2D(&sd, nullptr, &staging)))
		{
			ctx->CopyResource(staging, m_texture);
			ok = true;
			for (Surface8* s : m_surfaces)
			{
				D3D11_MAPPED_SUBRESOURCE mapped;
				if (FAILED(ctx->Map(staging, s->m_subresource, D3D11_MAP_READ, 0, &mapped)))
				{
					ok = false;
					continue;
				}
				const unsigned rows = RowCount(m_format, s->m_desc.Height);
				const unsigned bytes = s->m_pitch < mapped.RowPitch ? s->m_pitch : mapped.RowPitch;
				for (unsigned r = 0; r < rows; ++r)
					memcpy(s->m_bits.data() + (size_t)r * s->m_pitch, (const unsigned char*)mapped.pData + (size_t)r * mapped.RowPitch, bytes);
				ctx->Unmap(staging, s->m_subresource);
			}
			staging->Release();
		}
	}
	if (!ok)
	{
		++stats.texCpuLost;
		LogOnce("texcpu.readback", "a texture whose CPU copy was dropped could not be read back (no D3D11 copy after a device loss, or a staging copy failed); its new CPU copy is empty");
	}
	QueryPerformanceCounter(&t1);
	const unsigned long long ticks = (unsigned long long)(t1.QuadPart - t0.QuadPart);
	stats.texCpuReadbackTicks += ticks;
	if (ticks > stats.texCpuReadbackMaxTicks)
		stats.texCpuReadbackMaxTicks = ticks;
	if (stats.texCpuReadbacks <= 20)
	{
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		Log("D3D8on11: texture CPU copy read back (%llu of at most 20 logged): %ux%u %s, %u levels, %.1f KB, %.2f ms, at present %llu",
			stats.texCpuReadbacks, m_width, m_height, FormatName(m_format), m_levels, (double)m_cpuBytes / 1024.0,
			(double)ticks * 1000.0 / (double)f.QuadPart, m_device->PresentCount());
	}
}

BOOL NativeDevice8::DropTextureCpuCopy(IDirect3DBaseTexture8* texture)
{
	GpuTexture* t = GetGpuTexture(texture);
	return (t && t->AllowDropCpu()) ? TRUE : FALSE;
}

bool GpuTexture::InitialData(std::vector<D3D11_SUBRESOURCE_DATA>& init, std::vector<std::vector<unsigned char>>& converted)
{
	init.resize(m_surfaces.size());
	if (m_gpu.conv != GpuConv::Copy)
		converted.resize(m_surfaces.size());
	ResourceStats& stats = m_device->Stats();
	for (size_t i = 0; i < m_surfaces.size(); ++i)
	{
		Surface8* s = m_surfaces[i];
		if (!s->Bits())
			return false;
		const D3DSURFACE_DESC& d = s->Desc();
		if (m_gpu.conv == GpuConv::Copy)
		{
			init[i].pSysMem = s->Bits();
			init[i].SysMemPitch = s->Pitch();
			init[i].SysMemSlicePitch = 0;
			stats.textureUploadBytes += (unsigned long long)s->Pitch() * (m_gpu.bytesPerBlock ? (d.Height + 3) / 4 : d.Height);
		}
		else
		{
			const RECT all = { 0, 0, (LONG)d.Width, (LONG)d.Height };
			unsigned pitch = 0;
			if (!ConvertRect(m_format, m_gpu, s->Bits(), s->Pitch(), d.Width, d.Height, all, converted[i], pitch))
				return false;
			init[i].pSysMem = converted[i].data();
			init[i].SysMemPitch = pitch;
			init[i].SysMemSlicePitch = 0;
			++stats.convertedUploads;
			stats.textureUploadBytes += converted[i].size();
		}
		++stats.textureUploads;
	}
	return true;
}

ID3D11Texture2D* GpuTexture::Texture()
{
	EnsureGpu();
	return m_texture;
}

ID3D11ShaderResourceView* GpuTexture::SRV()
{
	if (m_srv && m_generation == m_device->Generation())
		return m_srv;
	if (!EnsureGpu())
		return nullptr;
	if (m_srv)
		return m_srv;
	D3D11_SHADER_RESOURCE_VIEW_DESC* desc = nullptr;
	D3D11_SHADER_RESOURCE_VIEW_DESC depthDesc = {};
	if (m_gpu.conv == GpuConv::Depth)
	{
		// A typeless depth texture needs an explicit view format. NVIDIA's D3D8 driver samples depth textures with a
		// shadow comparison; D3D11 returns the depth (logged once by the draw path when it happens; never seen in game).
		DXGI_FORMAT typeless, dsv;
		DepthFormats(m_format, typeless, dsv, depthDesc.Format);
		depthDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		depthDesc.Texture2D.MipLevels = m_levels;
		desc = &depthDesc;
	}
	HRESULT hr;
	{
		ProfileScope prof(m_device->Profile(), PROF_STATE_CREATE);
		hr = m_device->D3D11Device()->CreateShaderResourceView(m_texture, desc, &m_srv);
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: CreateShaderResourceView for %s failed", FormatName(m_format));
		m_srv = nullptr;
	}
	return m_srv;
}

void GpuTexture::Upload(Surface8* surface, const RECT& rect)
{
	if (!WantsGpuCopy() || !surface->Bits())
		return;
	ProfileScope prof(m_device->Profile(), PROF_TEXTURE_UPLOAD);
	m_device->BeforeGpuResourceWrite();	// Phase 7 perf (P3)
	UploadRect(surface, rect);
}

void GpuTexture::UploadRect(Surface8* surface, const RECT& rectIn)
{
	if (!WantsGpuCopy() || !surface->Bits())
		return;
	// Render-target and depth textures have no CPU copy (Bits() is null above); CopyRects and UpdateTexture write
	// them on the GPU (d3d8on11_targets.cpp).
	// M10b (G45): before its D3D11 copy exists (or after a device loss) only the CPU copy changes; EnsureGpu makes the
	// D3D11 copy from all of it when the texture is first needed.
	if (!m_texture || m_generation != m_device->Generation())
		return;

	const D3DSURFACE_DESC& d = surface->Desc();
	RECT r = rectIn;
	r.left = r.left < 0 ? 0 : r.left;
	r.top = r.top < 0 ? 0 : r.top;
	r.right = (UINT)r.right > d.Width ? (LONG)d.Width : r.right;
	r.bottom = (UINT)r.bottom > d.Height ? (LONG)d.Height : r.bottom;
	if (RectEmpty(r))
		return;

	ID3D11DeviceContext* ctx = m_device->Context();
	const UINT sub = surface->Subresource();	// face * levels + level, the D3D11 subresource order
	ResourceStats& stats = m_device->Stats();
	++stats.textureUploads;

	if (m_gpu.conv == GpuConv::Copy && m_gpu.bytesPerBlock)
	{
		// Block-compressed: whole blocks. A box that reaches the edge of the level may end there.
		const bool full = r.left == 0 && r.top == 0 && (UINT)r.right == d.Width && (UINT)r.bottom == d.Height;
		D3D11_BOX box;
		box.left = (UINT)r.left & ~3u;
		box.top = (UINT)r.top & ~3u;
		box.right = ((UINT)r.right + 3) & ~3u;
		box.bottom = ((UINT)r.bottom + 3) & ~3u;
		box.front = 0;
		box.back = 1;
		const UINT physW = (d.Width + 3) & ~3u;
		const UINT physH = (d.Height + 3) & ~3u;
		if (box.right > physW) box.right = physW;
		if (box.bottom > physH) box.bottom = physH;
		const unsigned char* src = surface->Bits() + (box.top / 4) * surface->Pitch() + (box.left / 4) * m_gpu.bytesPerBlock;
		ctx->UpdateSubresource(m_texture, sub, full ? nullptr : &box, src, surface->Pitch(), 0);
		stats.textureUploadBytes += (unsigned long long)((box.right - box.left) / 4) * m_gpu.bytesPerBlock * ((box.bottom - box.top) / 4);
		return;
	}

	D3D11_BOX box = { (UINT)r.left, (UINT)r.top, 0, (UINT)r.right, (UINT)r.bottom, 1 };
	if (m_gpu.conv == GpuConv::Copy)
	{
		FormatInfo info;
		GetFormatInfo(m_format, info);
		const unsigned char* src = surface->Bits() + r.top * surface->Pitch() + r.left * info.bytesPerPixel;
		ctx->UpdateSubresource(m_texture, sub, &box, src, surface->Pitch(), 0);
		stats.textureUploadBytes += (unsigned long long)(r.right - r.left) * info.bytesPerPixel * (r.bottom - r.top);
		return;
	}

	unsigned pitch = 0;
	if (!ConvertRect(m_format, m_gpu, surface->Bits(), surface->Pitch(), d.Width, d.Height, r, m_scratch, pitch))
		return;
	ctx->UpdateSubresource(m_texture, sub, &box, m_scratch.data(), pitch, 0);
	++stats.convertedUploads;
	stats.textureUploadBytes += m_scratch.size();
}

void GpuTexture::UploadAll()
{
	for (Surface8* s : m_surfaces)
	{
		const RECT all = { 0, 0, (LONG)s->Desc().Width, (LONG)s->Desc().Height };
		UploadRect(s, all);
	}
}

GpuTexture* GetGpuTexture(IDirect3DBaseTexture8* texture)
{
	if (!texture)
		return nullptr;
	switch (texture->GetType())
	{
	case D3DRTYPE_TEXTURE: return &static_cast<Texture8*>(static_cast<IDirect3DTexture8*>(texture))->Gpu();
	case D3DRTYPE_CUBETEXTURE: return &static_cast<CubeTexture8*>(static_cast<IDirect3DCubeTexture8*>(texture))->Gpu();
	default: return nullptr;
	}
}

// ---------------------------------------------------------------------------------------------------
// Texture8

Texture8::Texture8(NativeDevice8* device, UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool)
	: m_device(device)
{
	m_device->AddRef();
	m_tex.Init(device, static_cast<IDirect3DTexture8*>(this), width, height, levels, 1, usage, format, pool);
}

Texture8::~Texture8()
{
	NativeDevice8* device = m_device;
	m_tex.Destroy();	// GPU copies go before the device reference
	device->Release();
}

// M10b: a changed LOD changes the sampler of the stages that use the texture, so the next draw builds the pixel state again.
DWORD Texture8::SetLOD(DWORD LODNew)
{
	if (m_tex.Pool() != D3DPOOL_MANAGED)
		return 0;
	const DWORD old = m_lod;
	m_lod = LODNew;
	if (old != LODNew)
		m_device->TouchPixelState();
	return old;
}

DWORD CubeTexture8::SetLOD(DWORD LODNew)
{
	if (m_tex.Pool() != D3DPOOL_MANAGED)
		return 0;
	const DWORD old = m_lod;
	m_lod = LODNew;
	if (old != LODNew)
		m_device->TouchPixelState();
	return old;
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
	Surface8* s = m_tex.Surface(0, Level);
	if (!pDesc || !s)
		return D3DERR_INVALIDCALL;
	*pDesc = s->Desc();
	return D3D_OK;
}

HRESULT Texture8::GetSurfaceLevel(UINT Level, IDirect3DSurface8** ppSurfaceLevel)
{
	Surface8* s = m_tex.Surface(0, Level);
	if (!ppSurfaceLevel || !s)
		return D3DERR_INVALIDCALL;
	s->AddRef();
	*ppSurfaceLevel = s;
	return D3D_OK;
}

HRESULT Texture8::LockRect(UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags)
{
	Surface8* s = m_tex.Surface(0, Level);
	if (!s)
		return D3DERR_INVALIDCALL;
	return s->LockRect(pLockedRect, pRect, Flags);
}

HRESULT Texture8::UnlockRect(UINT Level)
{
	Surface8* s = m_tex.Surface(0, Level);
	if (!s)
		return D3DERR_INVALIDCALL;
	return s->UnlockRect();
}

// D3D8: the rectangle is in level-0 coordinates and covers the matching area of every level.
static void DirtyAllLevels(GpuTexture& tex, UINT face, CONST RECT* pDirtyRect)
{
	for (UINT l = 0; l < tex.Levels(); ++l)
	{
		Surface8* s = tex.Surface(face, l);
		if (!pDirtyRect)
		{
			s->Changed(nullptr);
			continue;
		}
		const RECT r = { pDirtyRect->left >> l, pDirtyRect->top >> l, (pDirtyRect->right + (1 << l) - 1) >> l, (pDirtyRect->bottom + (1 << l) - 1) >> l };
		s->Changed(&r);
	}
}

HRESULT Texture8::AddDirtyRect(CONST RECT* pDirtyRect)
{
	DirtyAllLevels(m_tex, 0, pDirtyRect);
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// CubeTexture8

CubeTexture8::CubeTexture8(NativeDevice8* device, UINT edge, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool)
	: m_device(device)
{
	m_device->AddRef();
	m_tex.Init(device, static_cast<IDirect3DCubeTexture8*>(this), edge, edge, levels, 6, usage, format, pool);
}

CubeTexture8::~CubeTexture8()
{
	NativeDevice8* device = m_device;
	m_tex.Destroy();
	device->Release();
}

HRESULT CubeTexture8::QueryInterface(REFIID riid, void** ppvObj)
{
	if (!ppvObj)
		return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource8 || riid == IID_IDirect3DBaseTexture8 || riid == IID_IDirect3DCubeTexture8)
	{
		*ppvObj = static_cast<IDirect3DCubeTexture8*>(this);
		AddRef();
		return S_OK;
	}
	*ppvObj = nullptr;
	return E_NOINTERFACE;
}

ULONG CubeTexture8::AddRef()
{
	return (ULONG)InterlockedIncrement(&m_ref);
}

ULONG CubeTexture8::Release()
{
	const LONG count = InterlockedDecrement(&m_ref);
	if (count == 0)
		delete this;
	return (ULONG)count;
}

HRESULT CubeTexture8::GetDevice(IDirect3DDevice8** ppDevice)
{
	if (!ppDevice)
		return D3DERR_INVALIDCALL;
	m_device->AddRef();
	*ppDevice = m_device;
	return D3D_OK;
}

HRESULT CubeTexture8::GetLevelDesc(UINT Level, D3DSURFACE_DESC* pDesc)
{
	Surface8* s = m_tex.Surface(0, Level);
	if (!pDesc || !s)
		return D3DERR_INVALIDCALL;
	*pDesc = s->Desc();
	return D3D_OK;
}

HRESULT CubeTexture8::GetCubeMapSurface(D3DCUBEMAP_FACES FaceType, UINT Level, IDirect3DSurface8** ppCubeMapSurface)
{
	Surface8* s = m_tex.Surface((UINT)FaceType, Level);
	if (!ppCubeMapSurface || !s)
		return D3DERR_INVALIDCALL;
	s->AddRef();
	*ppCubeMapSurface = s;
	return D3D_OK;
}

HRESULT CubeTexture8::LockRect(D3DCUBEMAP_FACES FaceType, UINT Level, D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags)
{
	Surface8* s = m_tex.Surface((UINT)FaceType, Level);
	if (!s)
		return D3DERR_INVALIDCALL;
	return s->LockRect(pLockedRect, pRect, Flags);
}

HRESULT CubeTexture8::UnlockRect(D3DCUBEMAP_FACES FaceType, UINT Level)
{
	Surface8* s = m_tex.Surface((UINT)FaceType, Level);
	if (!s)
		return D3DERR_INVALIDCALL;
	return s->UnlockRect();
}

HRESULT CubeTexture8::AddDirtyRect(D3DCUBEMAP_FACES FaceType, CONST RECT* pDirtyRect)
{
	if ((UINT)FaceType >= 6)
		return D3DERR_INVALIDCALL;
	DirtyAllLevels(m_tex, (UINT)FaceType, pDirtyRect);
	return D3D_OK;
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
	m_gpu = !cpu;
	m_samples = multiSample >= D3DMULTISAMPLE_2_SAMPLES ? (UINT)multiSample : 1;
}

Surface8::~Surface8()
{
	ReleaseGpu();
}

void Surface8::Resize(UINT width, UINT height, D3DMULTISAMPLE_TYPE multiSample)
{
	m_desc.Width = width;
	m_desc.Height = height;
	m_desc.MultiSampleType = multiSample;
	m_samples = multiSample >= D3DMULTISAMPLE_2_SAMPLES ? (UINT)multiSample : 1;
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

void Surface8::AddDirty(const RECT* rect)
{
	RECT r = { 0, 0, (LONG)m_desc.Width, (LONG)m_desc.Height };
	if (rect)
		r = *rect;
	RectUnion(m_dirty, r);
}

bool Surface8::EnsureCpu()
{
	if (m_owner && m_owner->CpuDropped())
		m_owner->RestoreCpu();
	return !m_bits.empty();
}

void Surface8::Changed(const RECT* rect)
{
	if (!m_owner)
		return;
	AddDirty(rect);
	if (m_locks == 0 && !RectEmpty(m_dirty))
	{
		const RECT r = m_dirty;
		m_dirty = RECT{};
		m_owner->Upload(this, r);
	}
}

HRESULT Surface8::LockRect(D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags)
{
	if (pLockedRect && m_gpu)
		return m_device->LockGpuSurface(this, m_lockBits, pLockedRect, pRect, Flags, m_locks, m_lockFlags);	// M9
	if (pLockedRect && m_owner && m_owner->CpuDropped())
		m_owner->RestoreCpu();	// Phase 6 prerequisite 2: a dropped CPU copy comes back from the D3D11 copy
	if (!pLockedRect || m_bits.empty())
		return D3DERR_INVALIDCALL;
	FormatInfo info;
	GetFormatInfo(m_desc.Format, info);
	unsigned int offset = 0;
	if (pRect)
	{
		if (pRect->left < 0 || pRect->top < 0 || pRect->right <= pRect->left || pRect->bottom <= pRect->top
			|| (UINT)pRect->right > m_desc.Width || (UINT)pRect->bottom > m_desc.Height)
			return D3DERR_INVALIDCALL;
		if (info.bytesPerBlock)
			offset = (pRect->top / 4) * m_pitch + (pRect->left / 4) * info.bytesPerBlock;
		else
			offset = pRect->top * m_pitch + pRect->left * info.bytesPerPixel;
	}
	if (Flags & ~(D3DLOCK_READONLY | D3DLOCK_NO_DIRTY_UPDATE | D3DLOCK_NOSYSLOCK | D3DLOCK_DISCARD))
	{
		char key[48];
		snprintf(key, sizeof(key), "surface.lockflags.0x%lX", (unsigned long)Flags);
		LogOnce(key, "LockRect flags 0x%lX on a surface (handled as a plain lock)", (unsigned long)Flags);
	}
	// D3D8 refuses to lock a level of a DEFAULT-pool texture that is not DYNAMIC (checked by -d3d8on11SelfTest).
	if (m_owner && m_desc.Pool == D3DPOOL_DEFAULT && !(m_desc.Usage & D3DUSAGE_DYNAMIC))
	{
		LogOnce("surface.lock.defaultpool", "LockRect on a DEFAULT-pool texture fails, as in D3D8");
		return D3DERR_INVALIDCALL;
	}
	// D3D8: a read-only lock changes nothing; D3DLOCK_NO_DIRTY_UPDATE leaves the upload to AddDirtyRect.
	if (m_owner && !(Flags & (D3DLOCK_READONLY | D3DLOCK_NO_DIRTY_UPDATE)))
		AddDirty(pRect);
	pLockedRect->Pitch = (INT)m_pitch;
	pLockedRect->pBits = m_bits.data() + offset;
	++m_locks;
	return D3D_OK;
}

HRESULT Surface8::UnlockRect()
{
	if (m_locks == 0)
		return D3DERR_INVALIDCALL;
	if (m_gpu)
		return m_device->UnlockGpuSurface(this, m_lockBits, m_locks, m_lockFlags);	// M9
	if (--m_locks == 0 && m_owner && !RectEmpty(m_dirty))
	{
		const RECT r = m_dirty;
		m_dirty = RECT{};
		m_owner->Upload(this, r);
	}
	return D3D_OK;
}

// ---------------------------------------------------------------------------------------------------
// GpuBuffer

void GpuBuffer::Init(NativeDevice8* device, UINT length, DWORD usage, UINT bindFlags)
{
	m_device = device;
	m_bind = bindFlags;
	m_dynamic = (usage & D3DUSAGE_DYNAMIC) != 0;
	m_data.assign(length, 0);
	++device->Stats().buffersCreated;
}

void GpuBuffer::Destroy()
{
	SafeRelease(m_buffer);
}

bool GpuBuffer::EnsureGpu()
{
	// Device loss: a buffer made on the old D3D11 device is made again from the whole CPU copy (see GpuTexture::EnsureGpu).
	if (m_generation != m_device->Generation())
	{
		if (m_buffer)
			++m_device->Stats().buffersRebuilt;
		SafeRelease(m_buffer);
		m_gpuFailed = false;
		m_generation = m_device->Generation();
	}
	if (m_buffer)
		return true;
	if (m_gpuFailed || m_data.empty())
		return false;
	D3D11_BUFFER_DESC bd = {};
	bd.ByteWidth = (UINT)m_data.size();
	bd.BindFlags = m_bind;
	bd.Usage = m_dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
	bd.CPUAccessFlags = m_dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
	D3D11_SUBRESOURCE_DATA init = { m_data.data(), 0, 0 };
	HRESULT hr;
	{
		ProfileScope prof(m_device->Profile(), PROF_BUFFER_CREATE);
		hr = m_device->D3D11Device()->CreateBuffer(&bd, &init, &m_buffer);
	}
	if (FAILED(hr))
	{
		m_gpuFailed = true;
		++m_device->Stats().gpuBufferFailures;
		Log("D3D8on11: CreateBuffer %u bytes (bind 0x%X, dynamic %d) failed (hr 0x%08lX)", bd.ByteWidth, m_bind, (int)m_dynamic, (unsigned long)hr);
		return false;
	}
	ResourceStats& stats = m_device->Stats();
	++stats.bufferUploads;
	stats.bufferUploadBytes += m_data.size();
	return true;
}

ID3D11Buffer* GpuBuffer::Buffer()
{
	EnsureGpu();
	return m_buffer;
}

HRESULT GpuBuffer::Lock(UINT offset, UINT size, BYTE** ppbData, DWORD flags)
{
	if (!ppbData || offset > m_data.size())
		return D3DERR_INVALIDCALL;
	UINT end = size == 0 ? (UINT)m_data.size() : offset + size;
	if (end > m_data.size())
		end = (UINT)m_data.size();
	if (flags & ~(D3DLOCK_READONLY | D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE | D3DLOCK_NOSYSLOCK))
	{
		char key[48];
		snprintf(key, sizeof(key), "buffer.lockflags.0x%lX", (unsigned long)flags);
		LogOnce(key, "buffer Lock flags 0x%lX (handled as a plain lock)", (unsigned long)flags);
	}
	if (!(flags & D3DLOCK_READONLY))
	{
		if (m_locks == 0 || m_lockEnd <= m_lockStart)
		{
			m_lockStart = offset;
			m_lockEnd = end;
			m_lockFlags = flags;
		}
		else
		{
			m_lockStart = offset < m_lockStart ? offset : m_lockStart;
			m_lockEnd = end > m_lockEnd ? end : m_lockEnd;
			// Nested writes: only keep a flag that every lock asked for.
			m_lockFlags &= flags;
		}
	}
	++m_locks;
	*ppbData = m_data.data() + offset;
	return D3D_OK;
}

HRESULT GpuBuffer::Unlock()
{
	if (m_locks == 0)
		return D3DERR_INVALIDCALL;
	if (--m_locks == 0 && m_lockEnd > m_lockStart)
	{
		Upload(m_lockStart, m_lockEnd, m_lockFlags);
		m_lockStart = m_lockEnd = 0;
	}
	return D3D_OK;
}

void GpuBuffer::Upload(UINT start, UINT end, DWORD flags)
{
	ProfileScope prof(m_device->Profile(), PROF_BUFFER_UPLOAD);
	if (!m_buffer || m_generation != m_device->Generation())
	{
		EnsureGpu();	// created with the whole CPU copy as initial data (also after a device loss)
		return;
	}
	ID3D11DeviceContext* ctx = m_device->Context();
	ResourceStats& stats = m_device->Stats();
	++stats.bufferUploads;
	if (!m_dynamic)
	{
		m_device->BeforeGpuResourceWrite();	// Phase 7 perf (P3): recorded shadow casters may read this buffer
		const D3D11_BOX box = { start, 0, 0, end, 1, 1 };
		ctx->UpdateSubresource(m_buffer, 0, &box, m_data.data() + start, 0, 0);
		stats.bufferUploadBytes += end - start;
		stats.bufferUploadBytesByMode[0] += end - start;
		++stats.bufferUploadsByMode[0];
		return;
	}
	D3D11_MAPPED_SUBRESOURCE mapped;
	// A failed Map would leave the D3D11 copy stale, so it is counted and logged, never silent.
	auto mapFailed = [&](HRESULT hr)
	{
		++stats.gpuBufferFailures;
		char text[96];
		snprintf(text, sizeof(text), "Map of a dynamic buffer failed (hr 0x%08lX); its D3D11 copy is stale", (unsigned long)hr);
		LogOnce("buffer.map.failed", "%s", text);
	};
	if ((flags & D3DLOCK_NOOVERWRITE) && !(flags & D3DLOCK_DISCARD))
	{
		const HRESULT hr = ctx->Map(m_buffer, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped);
		if (FAILED(hr))
			return mapFailed(hr);
		memcpy((unsigned char*)mapped.pData + start, m_data.data() + start, end - start);
		stats.bufferUploadBytes += end - start;
		stats.bufferUploadBytesByMode[2] += end - start;
		++stats.bufferUploadsByMode[2];
	}
	else if (flags & D3DLOCK_DISCARD)
	{
		// The rest of the buffer is undefined after a D3D8 discard, so only the written range is copied.
		const HRESULT hr = ctx->Map(m_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
		if (FAILED(hr))
			return mapFailed(hr);
		memcpy((unsigned char*)mapped.pData + start, m_data.data() + start, end - start);
		stats.bufferUploadBytes += end - start;
		stats.bufferUploadBytesByMode[1] += end - start;
		++stats.bufferUploadsByMode[1];
	}
	else
	{
		// A plain D3D8 lock keeps the contents: new storage with the whole CPU copy.
		const HRESULT hr = ctx->Map(m_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
		if (FAILED(hr))
			return mapFailed(hr);
		memcpy(mapped.pData, m_data.data(), m_data.size());
		stats.bufferUploadBytes += m_data.size();
		stats.bufferUploadBytesByMode[3] += m_data.size();
		++stats.bufferUploadsByMode[3];
	}
	ctx->Unmap(m_buffer, 0);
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
	m_buffer.Init(device, length, usage, D3D11_BIND_VERTEX_BUFFER);
}

VertexBuffer8::~VertexBuffer8()
{
	NativeDevice8* device = m_device;
	m_buffer.Destroy();
	device->Release();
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
	return m_buffer.Lock(OffsetToLock, SizeToLock, ppbData, Flags);
}

HRESULT VertexBuffer8::Unlock()
{
	return m_buffer.Unlock();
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
	m_buffer.Init(device, length, usage, D3D11_BIND_INDEX_BUFFER);
}

IndexBuffer8::~IndexBuffer8()
{
	NativeDevice8* device = m_device;
	m_buffer.Destroy();
	device->Release();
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
	return m_buffer.Lock(OffsetToLock, SizeToLock, ppbData, Flags);
}

HRESULT IndexBuffer8::Unlock()
{
	return m_buffer.Unlock();
}

HRESULT IndexBuffer8::GetDesc(D3DINDEXBUFFER_DESC* pDesc)
{
	if (!pDesc)
		return D3DERR_INVALIDCALL;
	*pDesc = m_desc;
	return D3D_OK;
}

} // namespace d3d8on11
