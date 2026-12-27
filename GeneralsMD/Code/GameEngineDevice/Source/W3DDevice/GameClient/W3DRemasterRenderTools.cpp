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

// 0 Hour Remastered: testing aids for renderer work (docs\DX11_DESIGN.md, milestone M0).

#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"
#include "WW3D2/textureloader.h"

#include "Common/file.h"
#include "Common/ArchiveFileSystem.h"
#include "Common/FileSystem.h"
#include "Common/GlobalData.h"
#include "Common/GameEngine.h"	// lag fix: whether the game has the focus
#include "GameClient/Display.h"
#include "GameClient/Drawable.h"	// W5/F5 chunk 4: infantry (RemasterShadowInfantryDecals)
#include "GameClient/DrawableInfo.h"
#include "GameClient/Shell.h"
#include "GameClient/Water.h"	// F8: TheWaterTransparency (read only)
#include "GameLogic/PolygonTrigger.h"	// F8: whether the map has water (read only)
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"	// (also brings GENERALS_ONLINE_HIGH_FPS_SERVER, which GameLOD.h's members depend on)
#include "Common/GameLOD.h"	// W5/F5 chunk 5 gates: Generals Online's quality reduction (read only)
#include "WW3D2/camera.h"	// F8 chunk 3: the water's frustum test
#include "WW3D2/texture.h"	// F8 chunk 3b: the sky plane's texture
#include "W3DDevice/GameClient/W3DWater.h"	// F8 chunk 3b: the sky plane (TheWaterRenderObj, read only)
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/mesh.h"	// W5/F5 chunk 4: the mesh renderer's shadow hook
#include "WW3D2/meshmdl.h"	// F9 chunk 3: the mesh renderer's TAA hook (the model's flags)
#include "WW3D2/surfaceclass.h"
#include "Common/MapObject.h"	// F7 chunk 3: MAP_XY_FACTOR (the terrain atlas's texel size in world units)
#include "W3DDevice/GameClient/TileData.h"	// F7 chunk 3: TILE_PIXEL_EXTENT
#include "W3DDevice/GameClient/WorldHeightMap.h"	// F7 chunk 3c: WorldHeightMap_TerrainAtlasHook
#include "W3DDevice/GameClient/BaseHeightMap.h"	// fog track: the look-at point's ground height (read only)
#include "WW3D2/texture.h"
#include <stb_image_write.h>
#if RTS_REMASTER_D3D11
#include "D3D8on11.h"
#include "D3D8on11Ext.h"
#endif
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog, the release log (W1's "Renderer features:" line)
#include "W3DDevice/GameClient/W3DView.h"	// heat haze: the tactical view's camera
#include "W3DDevice/GameClient/W3DRemasterHeatHaze.h"	// heat haze: the frame's heat sources (drawing only)
#include "W3DDevice/GameClient/W3DRemasterGrass.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"	// cloudcore track: volumetric clouds (drawing only)
#include "W3DDevice/GameClient/W3DRemasterNightLights.h"	// dnlights track: night lights (drawing only)
#include "W3DDevice/GameClient/W3DRemasterShockwaves.h"	// shockwave rings: their ring of bent air goes through the heat haze pass (drawing only)
#include "GameClient/RemasterHeatHaze.h"
#include "W3DDevice/GameClient/W3DRemasterAutoTrim.h"	// smooth track: effect trimming (drawing only)
#include "W3DDevice/GameClient/W3DRemasterSkyShape.h"	// sky track: the sky's colours (pure)
#include "W3DDevice/GameClient/W3DRemasterDayNight.h"	// dncore track: the day and night cycle's render-side clock (drawing only)
#include "W3DDevice/GameClient/W3DRemasterDayNightShape.h"
#include "GameLogic/TerrainLogic.h"	// sky track: the play area (read only)
#include "GameClient/TerrainVisual.h"	// sky track: the map's ground colours (read only, as the radar reads them)
#include "W3DDevice/GameClient/W3DRemasterRain.h"	// RemasterWaterRainRipples: is it raining on this map (drawing only)
#include "W3DDevice/GameClient/W3DRemasterGroundParticlesMath.h"	// small visuals track: W3DRemasterSkyAmbientMath::tints

#include <stddef.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <algorithm>
#include <vector>
#include <map>	// F7
#include <string>

void W3DRemaster_WriteCaptureDepth(const char* pngPath);	///< F4 chunk 3 (-remasterCaptureDepth), defined below

namespace
{

struct FormatName
{
	D3DFORMAT format;
	const char* name;
};

// Every format the game can create or query (docs\DX11_DESIGN.md section 3.5) plus the common depth formats.
const FormatName s_formats[] =
{
	{ D3DFMT_A8R8G8B8, "A8R8G8B8" }, { D3DFMT_X8R8G8B8, "X8R8G8B8" }, { D3DFMT_R8G8B8, "R8G8B8" },
	{ D3DFMT_R5G6B5, "R5G6B5" }, { D3DFMT_X1R5G5B5, "X1R5G5B5" }, { D3DFMT_A1R5G5B5, "A1R5G5B5" },
	{ D3DFMT_A4R4G4B4, "A4R4G4B4" }, { D3DFMT_X4R4G4B4, "X4R4G4B4" }, { D3DFMT_R3G3B2, "R3G3B2" },
	{ D3DFMT_A8R3G3B2, "A8R3G3B2" }, { D3DFMT_A8, "A8" }, { D3DFMT_L8, "L8" }, { D3DFMT_A8L8, "A8L8" },
	{ D3DFMT_A4L4, "A4L4" }, { D3DFMT_P8, "P8" }, { D3DFMT_A8P8, "A8P8" },
	{ D3DFMT_V8U8, "V8U8(U8V8)" }, { D3DFMT_L6V5U5, "L6V5U5" }, { D3DFMT_X8L8V8U8, "X8L8V8U8" },
	{ D3DFMT_Q8W8V8U8, "Q8W8V8U8" }, { D3DFMT_V16U16, "V16U16" }, { D3DFMT_W11V11U10, "W11V11U10" },
	{ D3DFMT_DXT1, "DXT1" }, { D3DFMT_DXT2, "DXT2" }, { D3DFMT_DXT3, "DXT3" }, { D3DFMT_DXT4, "DXT4" }, { D3DFMT_DXT5, "DXT5" },
	{ D3DFMT_D16_LOCKABLE, "D16_LOCKABLE" }, { D3DFMT_D32, "D32" }, { D3DFMT_D15S1, "D15S1" }, { D3DFMT_D24S8, "D24S8" },
	{ D3DFMT_D16, "D16" }, { D3DFMT_D24X8, "D24X8" }, { D3DFMT_D24X4S4, "D24X4S4" },
	{ D3DFMT_INDEX16, "INDEX16" }, { D3DFMT_INDEX32, "INDEX32" },
};

const char* FormatToName(D3DFORMAT f)
{
	for (const FormatName& n : s_formats)
		if (n.format == f)
			return n.name;
	static char buf[16];
	snprintf(buf, sizeof(buf), "%d", (int)f);
	return buf;
}

void DumpIdentifier(FILE* f, const char* prefix, const D3DADAPTER_IDENTIFIER8& id)
{
	fprintf(f, "%s.Driver = %s\n", prefix, id.Driver);
	fprintf(f, "%s.Description = %s\n", prefix, id.Description);
	fprintf(f, "%s.DriverVersion = %lu.%lu.%lu.%lu\n", prefix,
		(unsigned long)HIWORD(id.DriverVersion.HighPart), (unsigned long)LOWORD(id.DriverVersion.HighPart),
		(unsigned long)HIWORD(id.DriverVersion.LowPart), (unsigned long)LOWORD(id.DriverVersion.LowPart));
	fprintf(f, "%s.VendorId = 0x%04lX\n", prefix, (unsigned long)id.VendorId);
	fprintf(f, "%s.DeviceId = 0x%04lX\n", prefix, (unsigned long)id.DeviceId);
	fprintf(f, "%s.SubSysId = 0x%08lX\n", prefix, (unsigned long)id.SubSysId);
	fprintf(f, "%s.Revision = 0x%lX\n", prefix, (unsigned long)id.Revision);
	fprintf(f, "%s.WHQLLevel = %lu\n", prefix, (unsigned long)id.WHQLLevel);
}

void DumpCaps(FILE* f, const D3DCAPS8& c)
{
#define CAP_HEX(name) fprintf(f, "caps." #name " = 0x%08lX\n", (unsigned long)c.name)
#define CAP_UINT(name) fprintf(f, "caps." #name " = %lu\n", (unsigned long)c.name)
#define CAP_FLOAT(name) fprintf(f, "caps." #name " = %.9g\n", (double)c.name)
	CAP_UINT(DeviceType); CAP_UINT(AdapterOrdinal);
	CAP_HEX(Caps); CAP_HEX(Caps2); CAP_HEX(Caps3); CAP_HEX(PresentationIntervals); CAP_HEX(CursorCaps); CAP_HEX(DevCaps);
	CAP_HEX(PrimitiveMiscCaps); CAP_HEX(RasterCaps); CAP_HEX(ZCmpCaps); CAP_HEX(SrcBlendCaps); CAP_HEX(DestBlendCaps);
	CAP_HEX(AlphaCmpCaps); CAP_HEX(ShadeCaps); CAP_HEX(TextureCaps); CAP_HEX(TextureFilterCaps); CAP_HEX(CubeTextureFilterCaps);
	CAP_HEX(VolumeTextureFilterCaps); CAP_HEX(TextureAddressCaps); CAP_HEX(VolumeTextureAddressCaps); CAP_HEX(LineCaps);
	CAP_UINT(MaxTextureWidth); CAP_UINT(MaxTextureHeight); CAP_UINT(MaxVolumeExtent); CAP_UINT(MaxTextureRepeat);
	CAP_UINT(MaxTextureAspectRatio); CAP_UINT(MaxAnisotropy); CAP_FLOAT(MaxVertexW);
	CAP_FLOAT(GuardBandLeft); CAP_FLOAT(GuardBandTop); CAP_FLOAT(GuardBandRight); CAP_FLOAT(GuardBandBottom); CAP_FLOAT(ExtentsAdjust);
	CAP_HEX(StencilCaps); CAP_HEX(FVFCaps); CAP_HEX(TextureOpCaps); CAP_UINT(MaxTextureBlendStages); CAP_UINT(MaxSimultaneousTextures);
	CAP_HEX(VertexProcessingCaps); CAP_UINT(MaxActiveLights); CAP_UINT(MaxUserClipPlanes); CAP_UINT(MaxVertexBlendMatrices);
	CAP_UINT(MaxVertexBlendMatrixIndex); CAP_FLOAT(MaxPointSize); CAP_UINT(MaxPrimitiveCount); CAP_UINT(MaxVertexIndex);
	CAP_UINT(MaxStreams); CAP_UINT(MaxStreamStride); CAP_HEX(VertexShaderVersion); CAP_UINT(MaxVertexShaderConst);
	CAP_HEX(PixelShaderVersion); CAP_FLOAT(MaxPixelShaderValue);
#undef CAP_HEX
#undef CAP_UINT
#undef CAP_FLOAT
}

/// A requested capture: the logic frame, and (F9 testing aid, "f.j") the j-th rendered frame after the logic reached it (0..255;
/// key = frame << 8 | j, so the list sorts by frame then sub-frame). subGiven: the entry was written "f.j" (its file name says j).
struct CaptureEntry
{
	unsigned long long key;
	Bool subGiven;
	bool operator<(const CaptureEntry& o) const { return key < o.key; }
	bool operator==(const CaptureEntry& o) const { return key == o.key; }
};
std::vector<CaptureEntry> s_captureFrames;
size_t s_captureNext = 0;
Bool s_captureParsed = FALSE;

void ParseCaptureFrames()
{
	s_captureParsed = TRUE;
	const char* p = TheGlobalData->m_remasterCaptureFrames.str();
	while (p && *p)
	{
		char* end = nullptr;
		const unsigned long v = strtoul(p, &end, 10);
		if (end == p)
		{
			++p;
			continue;
		}
		p = end;
		unsigned long sub = 0;
		Bool subGiven = FALSE;
		if (*p == '.')
		{
			// F9 testing aid: "f.j" = the j-th rendered frame after logic frame f (smooth mode draws several per logic frame)
			const unsigned long j = strtoul(p + 1, &end, 10);
			if (end != p + 1)
			{
				sub = j > 255 ? 255 : j;
				subGiven = TRUE;
				p = end;
			}
			else
				++p;
		}
		if (v > 0)
		{
			const CaptureEntry e = { ((unsigned long long)v << 8) | sub, subGiven };
			s_captureFrames.push_back(e);
		}
	}
	std::sort(s_captureFrames.begin(), s_captureFrames.end());
	s_captureFrames.erase(std::unique(s_captureFrames.begin(), s_captureFrames.end()), s_captureFrames.end());
}

Bool SaveBackBufferPNG(const char* pathname)
{
	SurfaceClass* surface = DX8Wrapper::_Get_DX8_Back_Buffer();
	if (surface == nullptr)
		return FALSE;
	SurfaceClass::SurfaceDescription desc;
	surface->Get_Description(desc);
	const Bool is32Bit = desc.Format == WW3D_FORMAT_A8R8G8B8 || desc.Format == WW3D_FORMAT_X8R8G8B8;
	const Bool is16Bit = desc.Format == WW3D_FORMAT_R5G6B5;
	if (!is32Bit && !is16Bit)
	{
		surface->Release_Ref();
		return FALSE;
	}

	IDirect3DSurface8* d3dCopy = DX8Wrapper::_Create_DX8_Surface(desc.Width, desc.Height, desc.Format);
	if (d3dCopy == nullptr)
	{
		surface->Release_Ref();
		return FALSE;
	}
	SurfaceClass* copy = NEW_REF(SurfaceClass, (d3dCopy));
	d3dCopy->Release();	// SurfaceClass::Attach took its own reference
	DX8Wrapper::_Copy_DX8_Rects(surface->Peek_D3D_Surface(), nullptr, 0, copy->Peek_D3D_Surface(), nullptr);
	surface->Release_Ref();

	int pitch = 0;
	const unsigned char* bits = static_cast<const unsigned char*>(copy->Lock(&pitch));
	if (bits == nullptr)
	{
		copy->Release_Ref();
		return FALSE;
	}

	std::vector<unsigned char> rgb(3 * desc.Width * desc.Height);
	for (unsigned int y = 0; y < desc.Height; ++y)
	{
		for (unsigned int x = 0; x < desc.Width; ++x)
		{
			unsigned char* dst = &rgb[3 * (x + y * desc.Width)];
			if (is32Bit)
			{
				const unsigned int argb = reinterpret_cast<const unsigned int*>(bits + y * pitch)[x];
				dst[0] = (unsigned char)(argb >> 16);
				dst[1] = (unsigned char)(argb >> 8);
				dst[2] = (unsigned char)(argb);
			}
			else
			{
				const unsigned short c = reinterpret_cast<const unsigned short*>(bits + y * pitch)[x];
				dst[0] = (unsigned char)((c & 0xF800) >> 8);
				dst[1] = (unsigned char)((c & 0x07E0) >> 3);
				dst[2] = (unsigned char)((c & 0x001F) << 3);
			}
		}
	}
	copy->Unlock();
	copy->Release_Ref();

	const Bool ok = stbi_write_png(pathname, desc.Width, desc.Height, 3, rgb.data(), desc.Width * 3) != 0;
	if (ok && TheGlobalData->m_remasterCaptureDepth)
		W3DRemaster_WriteCaptureDepth(pathname);	// F4 chunk 3: the view-space depth next to it (.pfm)
	return ok;
}

} // namespace

void W3DRemaster_DumpCapsIfRequested()
{
	if (TheGlobalData->m_remasterDumpCapsFile.isEmpty())
		return;

	IDirect3D8* d3d = DX8Wrapper::_Get_D3D8();
	IDirect3DDevice8* device = DX8Wrapper::_Get_D3D_Device8();
	if (d3d == nullptr || device == nullptr)
		return;

	FILE* f = fopen(TheGlobalData->m_remasterDumpCapsFile.str(), "w");
	if (f == nullptr)
		return;

	fprintf(f, "# Zero Hour Remastered D3D8 caps oracle (-remasterDumpCaps). key = value, one per line.\n");

	D3DDEVICE_CREATION_PARAMETERS cp;
	memset(&cp, 0, sizeof(cp));
	device->GetCreationParameters(&cp);
	const UINT adapter = cp.AdapterOrdinal;
	fprintf(f, "device.AdapterOrdinal = %u\n", adapter);
	fprintf(f, "device.DeviceType = %d\n", (int)cp.DeviceType);
	fprintf(f, "device.BehaviorFlags = 0x%08lX\n", (unsigned long)cp.BehaviorFlags);
	fprintf(f, "device.AvailableTextureMem = %u\n", device->GetAvailableTextureMem());

	const UINT adapterCount = d3d->GetAdapterCount();
	fprintf(f, "adapters.Count = %u\n", adapterCount);
	for (UINT a = 0; a < adapterCount; ++a)
	{
		D3DADAPTER_IDENTIFIER8 id;
		memset(&id, 0, sizeof(id));
		if (SUCCEEDED(d3d->GetAdapterIdentifier(a, 0, &id)))
		{
			char prefix[32];
			snprintf(prefix, sizeof(prefix), "adapter%u", a);
			DumpIdentifier(f, prefix, id);
		}
	}

	D3DDISPLAYMODE dm;
	memset(&dm, 0, sizeof(dm));
	d3d->GetAdapterDisplayMode(adapter, &dm);
	fprintf(f, "displaymode = %ux%u@%u %s\n", dm.Width, dm.Height, dm.RefreshRate, FormatToName(dm.Format));
	const UINT modeCount = d3d->GetAdapterModeCount(adapter);
	fprintf(f, "modes.Count = %u\n", modeCount);
	for (UINT m = 0; m < modeCount; ++m)
	{
		D3DDISPLAYMODE mode;
		if (SUCCEEDED(d3d->EnumAdapterModes(adapter, m, &mode)))
			fprintf(f, "mode%u = %ux%u@%u %s\n", m, mode.Width, mode.Height, mode.RefreshRate, FormatToName(mode.Format));
	}

	D3DCAPS8 caps;
	memset(&caps, 0, sizeof(caps));
	if (SUCCEEDED(device->GetDeviceCaps(&caps)))
		DumpCaps(f, caps);

	// CheckDeviceFormat matrix against the current display format
	struct UsageName { DWORD usage; const char* name; };
	const UsageName usages[] =
	{
		{ 0, "none" }, { D3DUSAGE_RENDERTARGET, "RENDERTARGET" }, { D3DUSAGE_DEPTHSTENCIL, "DEPTHSTENCIL" }, { D3DUSAGE_DYNAMIC, "DYNAMIC" },
	};
	struct TypeName { D3DRESOURCETYPE type; const char* name; };
	const TypeName types[] =
	{
		{ D3DRTYPE_SURFACE, "SURFACE" }, { D3DRTYPE_TEXTURE, "TEXTURE" }, { D3DRTYPE_CUBETEXTURE, "CUBETEXTURE" }, { D3DRTYPE_VOLUMETEXTURE, "VOLUMETEXTURE" },
	};
	for (const FormatName& fmt : s_formats)
	{
		if (fmt.format == D3DFMT_INDEX16 || fmt.format == D3DFMT_INDEX32)
			continue;
		for (const TypeName& t : types)
			for (const UsageName& u : usages)
			{
				const HRESULT hr = d3d->CheckDeviceFormat(adapter, D3DDEVTYPE_HAL, dm.Format, u.usage, t.type, fmt.format);
				fprintf(f, "format.%s.%s.%s = %s\n", fmt.name, t.name, u.name, SUCCEEDED(hr) ? "yes" : "no");
			}
	}

	// MSAA support for the back buffer and depth formats
	const D3DFORMAT msaaFormats[] = { D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_R5G6B5, D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D16, D3DFMT_D32 };
	for (D3DFORMAT fmt : msaaFormats)
		for (int windowed = 0; windowed <= 1; ++windowed)
		{
			fprintf(f, "msaa.%s.%s =", FormatToName(fmt), windowed ? "windowed" : "fullscreen");
			for (int samples = 2; samples <= 16; ++samples)
				if (SUCCEEDED(d3d->CheckDeviceMultiSampleType(adapter, D3DDEVTYPE_HAL, fmt, windowed, (D3DMULTISAMPLE_TYPE)samples)))
					fprintf(f, " %d", samples);
			fprintf(f, "\n");
		}

	// Depth/stencil formats that match each render target format
	const D3DFORMAT rtFormats[] = { D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_R5G6B5 };
	const D3DFORMAT dsFormats[] = { D3DFMT_D16, D3DFMT_D15S1, D3DFMT_D24X8, D3DFMT_D24S8, D3DFMT_D24X4S4, D3DFMT_D32 };
	for (D3DFORMAT rt : rtFormats)
	{
		fprintf(f, "depthmatch.%s =", FormatToName(rt));
		for (D3DFORMAT ds : dsFormats)
			if (SUCCEEDED(d3d->CheckDepthStencilMatch(adapter, D3DDEVTYPE_HAL, dm.Format, rt, ds)))
				fprintf(f, " %s", FormatToName(ds));
		fprintf(f, "\n");
	}

	// Back buffer formats the device type supports
	for (D3DFORMAT rt : rtFormats)
		for (int windowed = 0; windowed <= 1; ++windowed)
		{
			const D3DFORMAT display = windowed ? dm.Format : rt;
			fprintf(f, "devicetype.%s.%s = %s\n", FormatToName(rt), windowed ? "windowed" : "fullscreen",
				SUCCEEDED(d3d->CheckDeviceType(adapter, D3DDEVTYPE_HAL, display, rt, windowed)) ? "yes" : "no");
		}

	fclose(f);
}

void W3DRemaster_SelfTestIfRequested()
{
	if (TheGlobalData->m_remasterSelfTestFile.isEmpty())
		return;
	UINT result = 2;
#if RTS_REMASTER_D3D11
	IDirect3DDevice8* device = DX8Wrapper::_Get_D3D_Device8();
	if (device != nullptr)
	{
		// M8: the shader cases run the game's own D3D8 shader files, read the way W3DShaderManager::LoadAndCreateD3DShader
		// reads them (the W3DWater and profiler shaders are assembled from their strings by the self-test itself).
		static const char* const shaderFiles[] =
		{
			"terrain.pso", "terrainnoise.pso", "terrainnoise2.pso", "roadnoise2.pso", "fterrain.pso", "fterrain0.pso",
			"fterrainnoise.pso", "fterrainnoise2.pso", "Trees.pso", "Trees.vso", "monochrome.pso", "wave.pso", "wave.vso",
		};
		for (const char* name : shaderFiles)
		{
			AsciiString path("shaders\\");
			path.concat(name);
			File* file = TheFileSystem ? TheFileSystem->openFile(path.str(), File::READ | File::BINARY) : nullptr;
			if (file == nullptr)
				continue;
			std::vector<char> data(file->size());
			if (!data.empty() && file->read(data.data(), (Int)data.size()) == (Int)data.size())
				D3D8on11_SelfTestShaderFile(name, data.data(), (unsigned)data.size());
			file->close();
		}
		const char* reference = TheGlobalData->m_remasterSelfTestReference.isEmpty() ? nullptr : TheGlobalData->m_remasterSelfTestReference.str();
		result = (UINT)D3D8on11_SelfTest(device, TheGlobalData->m_remasterSelfTestFile.str(), reference);
	}
	D3D8on11_FlushTrace();
#endif
	// The test changed device state behind DX8Wrapper's caches, so the game must not continue.
#if defined(_WIN32)
	::TerminateProcess(::GetCurrentProcess(), result);
#else
	_exit((int)result);
#endif
}

// M10c: next to each captured image, one line in <dir>\camera.txt with the tactical view's camera (where it looks, zoom,
// pitch, angle, height above ground), so captures whose view should be the same can be checked for it (the unpaused
// camera settles in frame-time-dependent steps unless -remasterSettleCamera is given). Reads the view only.
static void LogCaptureCamera(const char* dir, const char* image, UnsignedInt frame)
{
	if (TheTacticalView == nullptr)
		return;
	char pathname[_MAX_PATH];
	snprintf(pathname, sizeof(pathname), "%s\\camera.txt", dir);
	if (FILE* f = fopen(pathname, "a"))
	{
		const Coord3D& pos = TheTacticalView->getPosition();
		fprintf(f, "%s frame=%u pos=%.5f,%.5f,%.5f zoom=%.7f pitch=%.7f angle=%.7f height=%.5f settle=%d\n", image, frame,
			pos.x, pos.y, pos.z, TheTacticalView->getZoom(), TheTacticalView->getPitch(), TheTacticalView->getAngle(),
			TheTacticalView->getHeightAboveGround(), TheGlobalData->m_remasterSettleCamera ? 1 : 0);
		fclose(f);
	}
}

/// F9 testing aid (-remasterPausePan dx,dy[,frames]): with the pause's capture at paused draw 90, the camera scrolls by (dx, dy) in the
/// keyboard scroll's units (W3DView::scrollBy, the same code path) after each of the draws 90 - frames .. 89, and every frame drawn
/// after a scroll is saved as <dir>\p<N>_pan<k>.png with its camera line (k = 1..frames; k = frames is p<N>.png too). Only the client
/// camera moves.
static void W3DRemaster_PausePanStep(UnsignedInt pausedDraws)
{
	if (TheGlobalData->m_remasterPausePan.isEmpty() || TheTacticalView == nullptr)
		return;
	static Bool s_parsed = FALSE;
	static Real s_dx = 0.0f, s_dy = 0.0f;
	static Int s_frames = 0;
	if (!s_parsed)
	{
		s_parsed = TRUE;
		float dx = 0.0f, dy = 0.0f;
		int frames = 8;
		const int n = sscanf(TheGlobalData->m_remasterPausePan.str(), "%f,%f,%d", &dx, &dy, &frames);
		if (n < 2 || frames < 1 || frames > 60)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Remaster: -remasterPausePan '%s' not understood (dx,dy[,frames 1..60]); ignored", TheGlobalData->m_remasterPausePan.str());
			return;
		}
		s_dx = dx;
		s_dy = dy;
		s_frames = frames;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Remaster: -remasterPausePan: the paused camera scrolls by %g,%g for the %d frames before the capture", (double)dx, (double)dy, frames);
	}
	if (s_frames <= 0)
		return;
	const UnsignedInt first = 90u - (UnsignedInt)s_frames;
	if (pausedDraws > first && pausedDraws <= 90u && TheGlobalData->m_remasterCaptureDir.isNotEmpty())
	{
		CreateDirectory(TheGlobalData->m_remasterCaptureDir.str(), nullptr);
		char pathname[_MAX_PATH];
		snprintf(pathname, sizeof(pathname), "%s\\p%06u_pan%02u.png", TheGlobalData->m_remasterCaptureDir.str(), TheGlobalData->m_remasterPauseAtFrame, pausedDraws - first);
		SaveBackBufferPNG(pathname);
		LogCaptureCamera(TheGlobalData->m_remasterCaptureDir.str(), strrchr(pathname, '\\') + 1, TheGameLogic->getFrame());
	}
	if (pausedDraws >= first && pausedDraws < 90u)
	{
		Coord2D delta = { s_dx, s_dy };
		TheTacticalView->scrollBy(&delta);
	}
}

void W3DRemaster_CaptureFrameIfRequested()
{
	W3DRemaster_AutoTrimFrame();	// smooth track (RemasterAutoTrim): once per drawn frame; does nothing with the switch off
	// With -remasterPauseAtFrame N and -remasterCaptureDir: save <dir>\p<N>.png once, 90 draws after the pause, when the
	// camera has moved (-remasterPauseCamera) and the view has settled (M6 close-ups).
	if (TheGlobalData->m_remasterPauseAtFrame != 0 && TheGlobalData->m_remasterCaptureDir.isNotEmpty())
	{
		static UnsignedInt s_pausedDraws = 0;
		static Bool s_pausedSaved = FALSE;
		if (!s_pausedSaved && TheGameLogic != nullptr && TheGameLogic->isInGame() && TheGameLogic->isGamePaused()
			&& TheGameLogic->getFrame() >= TheGlobalData->m_remasterPauseAtFrame && (W3DRemaster_PausePanStep(s_pausedDraws + 1), ++s_pausedDraws >= 90))
		{
			s_pausedSaved = TRUE;
			CreateDirectory(TheGlobalData->m_remasterCaptureDir.str(), nullptr);
			char pathname[_MAX_PATH];
			snprintf(pathname, sizeof(pathname), "%s\\p%06u.png", TheGlobalData->m_remasterCaptureDir.str(), TheGlobalData->m_remasterPauseAtFrame);
			SaveBackBufferPNG(pathname);
			LogCaptureCamera(TheGlobalData->m_remasterCaptureDir.str(), strrchr(pathname, '\\') + 1, TheGameLogic->getFrame());
			// -remasterPauseScreenshot (M9): the same frame through the screenshot key's code (MSG_META_TAKE_SCREENSHOT_PNG);
			// the file goes to UserData\Screenshots\sshot_<time>.png.
			if (TheGlobalData->m_remasterPauseScreenshot && TheDisplay != nullptr)
				TheDisplay->takeScreenShot(SCREENSHOT_PNG);
		}
	}

	if (TheGlobalData->m_remasterCaptureFrames.isEmpty())
		return;
	if (!s_captureParsed)
		ParseCaptureFrames();
	if (s_captureNext >= s_captureFrames.size())
		return;
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame())
		return;

	// The rendered frames since the logic reached this frame (0 = the first draw of it; "f.j" captures count them)
	const UnsignedInt frame = TheGameLogic->getFrame();
	static UnsignedInt s_subFrame = 0;
	static UnsignedInt s_subFrameOf = ~0u;
	if (frame != s_subFrameOf)
	{
		s_subFrameOf = frame;
		s_subFrame = 0;
	}
	else if (s_subFrame < 255)
		++s_subFrame;
	const unsigned long long now = ((unsigned long long)frame << 8) | s_subFrame;
	const CaptureEntry& want = s_captureFrames[s_captureNext];
	if (now < want.key)
		return;
	const UnsignedInt wantFrame = (UnsignedInt)(want.key >> 8), wantSub = (UnsignedInt)(want.key & 0xFF);

	AsciiString dir = TheGlobalData->m_remasterCaptureDir;
	if (dir.isEmpty())
	{
		dir = TheGlobalData->getPath_UserData();
		dir.concat("Screenshots\\");
		CreateDirectory(dir.str(), nullptr);
		dir.concat("Capture");
	}
	CreateDirectory(dir.str(), nullptr);

	// Name the file after the requested frame; note the real frame if the logic skipped past it.
	char pathname[_MAX_PATH];
	char sub[16] = "";
	if (want.subGiven)
		snprintf(sub, sizeof(sub), "_%02u", wantSub);	// "f.j": f<frame>_<jj>.png
	if (now == want.key)
		snprintf(pathname, sizeof(pathname), "%s\\f%06u%s.png", dir.str(), wantFrame, sub);
	else if (want.subGiven)
		snprintf(pathname, sizeof(pathname), "%s\\f%06u%s_at%06u_%02u.png", dir.str(), wantFrame, sub, frame, s_subFrame);
	else
		snprintf(pathname, sizeof(pathname), "%s\\f%06u_at%06u.png", dir.str(), wantFrame, frame);
	SaveBackBufferPNG(pathname);
	LogCaptureCamera(dir.str(), strrchr(pathname, '\\') + 1, frame);

	while (s_captureNext < s_captureFrames.size() && s_captureFrames[s_captureNext].key <= now)
		++s_captureNext;
}

// ---------------------------------------------------------------------------------------------------
// W1: the native renderer's extension interface and the pass markers (see W3DRemasterRenderTools.h)

#if RTS_REMASTER_D3D11
static_assert((int)W3DREMASTER_PASS_WORLD == (int)REMASTER_PASS_WORLD && (int)W3DREMASTER_PASS_TERRAIN == (int)REMASTER_PASS_TERRAIN
	&& (int)W3DREMASTER_PASS_OPAQUE == (int)REMASTER_PASS_OPAQUE && (int)W3DREMASTER_PASS_WATER == (int)REMASTER_PASS_WATER
	&& (int)W3DREMASTER_PASS_TRANSLUCENT == (int)REMASTER_PASS_TRANSLUCENT && (int)W3DREMASTER_PASS_PARTICLES == (int)REMASTER_PASS_PARTICLES
	&& (int)REMASTER_PASS_COUNT == 6, "W3DRemasterPass must match RemasterPass (D3D8on11Ext.h)");

/// The extension of the current device, or null (DX8, dgVoodoo, the proxy, the automatic fallback, no device).
static IRemasterD3D11Ext* s_rendererExt = nullptr;

/// W2 testing aids: -remasterDebugView <depth> and -remasterSceneDepth, handed to each new device's extension. Without the
/// extension (DX8, dgVoodoo, the proxy, the automatic fallback) they are off, with one release-log line.
static void W3DRemaster_ApplyRendererTestAids()
{
	const AsciiString& name = TheGlobalData->m_remasterDebugView;
	const bool sceneDepth = TheGlobalData->m_remasterSceneDepth ? true : false;
	UINT view = REMASTER_DEBUG_VIEW_OFF;
	if (!name.isEmpty())
	{
		if (name.compareNoCase("depth") == 0)
			view = REMASTER_DEBUG_VIEW_DEPTH;
		else if (name.compareNoCase("hdr") == 0)
			view = REMASTER_DEBUG_VIEW_HDR;
		else if (name.compareNoCase("bloom") == 0)
			view = REMASTER_DEBUG_VIEW_BLOOM;	// F3 chunk 3
		else if (name.compareNoCase("bloomsource") == 0)
			view = REMASTER_DEBUG_VIEW_BLOOM_SOURCE;	// F3 chunk 3
		else if (name.compareNoCase("shadow") == 0)
			view = REMASTER_DEBUG_VIEW_SHADOW;	// W5/F5 chunk 2
		else if (name.compareNoCase("softdepth") == 0)
			view = REMASTER_DEBUG_VIEW_SOFT_DEPTH;	// F6
		else if (name.compareNoCase("softfade") == 0)
			view = REMASTER_DEBUG_VIEW_SOFT_FADE;	// F6
		else if (name.compareNoCase("ao") == 0)
			view = REMASTER_DEBUG_VIEW_AO;	// F4 chunk 2
		else if (name.compareNoCase("aoraw") == 0)
			view = REMASTER_DEBUG_VIEW_AO_RAW;	// F4 chunk 2
		else if (name.compareNoCase("normals") == 0)
			view = REMASTER_DEBUG_VIEW_NORMALS;	// F7 chunk 2
		else if (name.compareNoCase("nmcoverage") == 0)
			view = REMASTER_DEBUG_VIEW_NM_COVERAGE;	// F7 chunk 2
		else if (name.compareNoCase("nmspecular") == 0)
			view = REMASTER_DEBUG_VIEW_NM_SPECULAR;	// F7 chunk 5a
		else if (name.compareNoCase("waterdepth") == 0)
			view = REMASTER_DEBUG_VIEW_WATER_DEPTH;	// F8 chunk 3b
		else if (name.compareNoCase("waterreflect") == 0)
			view = REMASTER_DEBUG_VIEW_WATER_REFLECT;
		else if (name.compareNoCase("waterfoam") == 0)
			view = REMASTER_DEBUG_VIEW_WATER_FOAM;
		else if (name.compareNoCase("off") != 0 && name.compareNoCase("none") != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterDebugView '%s' (known: depth, hdr, bloom, bloomsource, shadow, softdepth, softfade, ao, aoraw, normals, nmcoverage, waterdepth, waterreflect, waterfoam, nmspecular); off", name.str());
	}
	if (view == REMASTER_DEBUG_VIEW_OFF && !sceneDepth)
		return;
	const UINT needed = view == REMASTER_DEBUG_VIEW_NM_SPECULAR ? 18 : view >= REMASTER_DEBUG_VIEW_WATER_DEPTH ? 19 : view >= REMASTER_DEBUG_VIEW_NORMALS ? 18 : view >= REMASTER_DEBUG_VIEW_AO ? 17 : view >= REMASTER_DEBUG_VIEW_SOFT_DEPTH ? 16 : view == REMASTER_DEBUG_VIEW_SHADOW ? 13 : view >= REMASTER_DEBUG_VIEW_BLOOM ? 10 : view == REMASTER_DEBUG_VIEW_HDR ? 3 : 2;
	if (!s_rendererExt || s_rendererExt->Version() < needed)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: %s%s%s needs the native renderer's extension (version %u); off",
			view != REMASTER_DEBUG_VIEW_OFF ? "-remasterDebugView " : "", view != REMASTER_DEBUG_VIEW_OFF ? name.str() : "",
			sceneDepth ? (view != REMASTER_DEBUG_VIEW_OFF ? " with -remasterSceneDepth" : "-remasterSceneDepth") : "", needed);
		return;
	}
	if (sceneDepth)
	{
		s_rendererExt->RequestSceneDepth(TRUE);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the scene depth is made every frame without being shown (-remasterSceneDepth, testing aid)");
	}
	if (view != REMASTER_DEBUG_VIEW_OFF)
	{
		s_rendererExt->SetDebugView(view);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: debug view %s (-remasterDebugView, testing aid)", name.str());
	}
}

static bool s_renderScaleOn = false;	///< W4: the native renderer draws the world scaled (W3DRemaster_DeviceHook sets the WorldSceneDone hook for it)
// F3 chunk 2: the HDR world's write-back through a curve at WorldSceneDone (W3DRemaster_DeviceHook sets the hook for it)
static bool s_f3On = false;	///< a curve (RemasterTonemap, or the clamp for HDR with post-AA or a render scale) is set
static UINT s_f3Variant = 0;	///< the RemasterTonemap set for the game (REMASTER_TONEMAP_*)
static UINT s_f3Current = 0;	///< the one the renderer has now
#if RTS_REMASTER_D3D11
static RemasterWorldSettings s_f3Settings = {};	///< the world settings set with it
static RemasterHdrSettings s_f3Hdr = {};	///< F3 chunk 3: the HDR settings set with it (the bloom)
// perffix (RemasterAutoTrim level 5+): the accepted world settings with a render scale, and the scale the renderer has now
static bool s_trimWorldValid = false;
static RemasterWorldSettings s_trimWorldBase = {};
static bool s_trimWorldUnscaled = false;	///< the renderer was given the world without the render scale
#endif
static bool s_f3BloomCurrent = false;	///< F3 chunk 3: the renderer has the bloom on now

/// F1: the post-AA request (RemasterPostAA / -remasterPostAA), read as W3DRemaster_ApplyPostAA reads it (no log)
static Int W3DRemaster_PostAAWanted()
{
	Int aa = TheGlobalData->m_remasterPostAA;
	const AsciiString& name = TheGlobalData->m_remasterPostAASwitch;
	if (name.compareNoCase("off") == 0 || name.compareNoCase("none") == 0)
		aa = 0;
	else if (name.compareNoCase("fxaa") == 0)
		aa = 1;
	else if (name.compareNoCase("smaa") == 0)
		aa = 2;
	return aa >= 1 && aa <= 2 ? aa : 0;
}

/// F3 chunk 2: a testing aid's number (-remasterTonemapKnee and the like): true and v when it is a number in [lo, hi]
static bool W3DRemaster_ParseReal(const AsciiString& text, Real lo, Real hi, bool loOpen, Real& v)
{
	if (text.isEmpty())
		return false;
	char* end = nullptr;
	const double d = strtod(text.str(), &end);
	if (end == text.str() || !(d == d) || d > (double)hi || d < (double)lo || (loOpen && d == (double)lo))
		return false;
	while (*end == ' ' || *end == '\t')
		++end;
	if (*end != 0)
		return false;	// W5/F5 chunk 5 gates: text after the number ("0.5xyz") is refused, as the Options.ini keys refuse it
	v = (Real)d;
	return true;
}

/// W3: the world target. RemasterHDR (Options.ini) / -remasterHDR draws the world into a float target that is written to the
/// back buffer through the neutral tonemap before the UI; the testing aids -remasterWorldTarget and -remasterExposure override
/// it. Without the extension (DX8, dgVoodoo, the proxy, the automatic fallback) the feature is off, with one release-log line.
/// W4 (docs\DX11_DESIGN.md section 0.50): RemasterRenderScale (Options.ini, 1.0 = off .. 2.0) / -remasterRenderScale draws the
/// world's 3D scene at that multiple of the window size; it is downsampled where the scene is complete (WorldSceneDone), so the
/// health bars, floating text, the UI and the mouse are drawn at their original pixels, and the game's own coordinates
/// (viewport, mouse picking) never see the scale. Its mip LOD bias is -log2(scale) (testing aid -remasterRenderScaleLodBias).
/// F2 (section 0.54): at a fractional scale the box downsample mixes neighbouring window pixels and is softer than at 2 (G63),
/// so the downsample is followed by a contrast-adaptive sharpen of min(0.3, 0.4 x (2 - scale)): 0.2 at 1.5, none at 2
/// (extension version 7; testing aid -remasterRenderScaleSharpen <0..1>, 0 = W4's plain box).
/// F3 chunk 2 (docs\DX11_DESIGN.md sections 0.64 and 0.65): RemasterTonemap = Off (default) | ACES / -remasterTonemap
/// off|neutral|clamp|aces|acesfull|hue (clamp, acesfull, hue: testing aids) implies the HDR world target and has the renderer
/// write the HDR world back through the curve where the view's 3D scene is complete (WorldSceneDone), so the health bars, the
/// floating text, the UI and the mouse are drawn untouched; RemasterTonemapStrength (0..1, default 1) blends it with the
/// plain clamp; testing aids -remasterTonemapKnee and -remasterTonemapWhite. The HDR world target with post-AA or a render
/// scale and no curve is written back the same way through the plain clamp. The shell map behind the menus gets the same
/// curve as every map (user 2026-12-16); the menus themselves are drawn after WorldSceneDone, untouched. Needs the native renderer's extension version 9 (else off, one line).
/// F3 chunk 3 (section 0.66): RemasterBloom = Off (default) | On / -remasterBloom on|off adds a glow of the HDR world's values
/// above RemasterBloomThreshold (default 1) at RemasterBloomStrength (0..2, default 1; 0 = no passes) before the curve, the 3D
/// world only (testing aids -remasterBloomKnee 0..1, -remasterBloomRadius 3..7 levels); without a curve it runs with the plain
/// clamp at the scene's end; the shell map gets it like every map. Needs the extension version 10 (else off, one line).
static void W3DRemaster_ApplyWorldTarget()
{
	s_renderScaleOn = false;
	s_trimWorldValid = s_trimWorldUnscaled = false;	// perffix
	s_f3On = false;
	s_f3Variant = s_f3Current = 0;
	s_f3BloomCurrent = false;
	const UINT extVersion = s_rendererExt ? s_rendererExt->Version() : 0u;
	// F3: the curve
	// F3 chunk 5 (section 0.68): RemasterTonemap = Film (or ACESFull) / -remasterTonemap film is the filmic fit with the look the user
	// picked ("Film 0.5") as the defaults of its strength, toe and exposure; -remasterTonemap acesfull stays the bare testing aid
	UINT tonemap = TheGlobalData->m_remasterTonemap == 1 ? (UINT)REMASTER_TONEMAP_ACES
		: TheGlobalData->m_remasterTonemap == 2 ? (UINT)REMASTER_TONEMAP_ACES_FULL : (UINT)REMASTER_TONEMAP_NEUTRAL;
	bool filmLook = TheGlobalData->m_remasterTonemap == 2;
	const char* tonemapSource = "RemasterTonemap";
	const AsciiString& tonemapName = TheGlobalData->m_remasterTonemapSwitch;
	if (!tonemapName.isEmpty())
	{
		static const char* const names[] = { "neutral", "clamp", "aces", "acesfull", "hue" };
		int found = tonemapName.compareNoCase("off") == 0 ? 0 : -1;
		for (int i = 0; i < 5 && found < 0; ++i)
			if (tonemapName.compareNoCase(names[i]) == 0)
				found = i;
		const bool film = found < 0 && tonemapName.compareNoCase("film") == 0;
		if (film)
			found = REMASTER_TONEMAP_ACES_FULL;
		if (found >= 0)
		{
			tonemap = (UINT)found;
			filmLook = film;
			tonemapSource = film || found == REMASTER_TONEMAP_ACES || found == REMASTER_TONEMAP_NEUTRAL ? "-remasterTonemap" : "-remasterTonemap, testing aid";
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTonemap '%s' (known: off, neutral, aces, film, clamp, acesfull, hue); ignored",
				tonemapName.str());
		}
	}
	Real strength = TheGlobalData->m_remasterTonemapStrength;
	if (!(strength >= 0.0f && strength <= 1.0f))
		strength = filmLook ? 0.5f : 1.0f;	// F3 chunk 5: absent = the curve's default
	if (!TheGlobalData->m_remasterTonemapStrengthSwitch.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterTonemapStrengthSwitch, 0.0f, 1.0f, false, strength))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterTonemapStrength '%s' is out of range (0..1); ignored",
			TheGlobalData->m_remasterTonemapStrengthSwitch.str());
	Real knee = 0.85f, white = 2.5f;
	if (!TheGlobalData->m_remasterTonemapKnee.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterTonemapKnee, 0.5f, 0.99f, false, knee))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterTonemapKnee '%s' is out of range (0.5..0.99); 0.85 is used",
			TheGlobalData->m_remasterTonemapKnee.str());
	if (!TheGlobalData->m_remasterTonemapWhite.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterTonemapWhite, 1.0f, 64.0f, true, white))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterTonemapWhite '%s' is out of range (above 1, up to 64); 2.5 is used",
			TheGlobalData->m_remasterTonemapWhite.str());
	// F3 chunk 3: the bloom
	bool bloom = TheGlobalData->m_remasterBloom == 1;
	const char* bloomSource = "RemasterBloom";
	const AsciiString& bloomName = TheGlobalData->m_remasterBloomSwitch;
	if (!bloomName.isEmpty())
	{
		if (bloomName.compareNoCase("on") == 0 || bloomName.compareNoCase("yes") == 0)
		{
			bloom = true;
			bloomSource = "-remasterBloom";
		}
		else if (bloomName.compareNoCase("off") == 0 || bloomName.compareNoCase("no") == 0)
		{
			bloom = false;
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterBloom '%s' (known: on, off); ignored", bloomName.str());
		}
	}
	Real bloomStrength = TheGlobalData->m_remasterBloomStrength;
	if (!(bloomStrength >= 0.0f && bloomStrength <= 2.0f))
		bloomStrength = 1.0f;
	if (!TheGlobalData->m_remasterBloomStrengthSwitch.isEmpty()
		&& !W3DRemaster_ParseReal(TheGlobalData->m_remasterBloomStrengthSwitch, 0.0f, 2.0f, false, bloomStrength))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterBloomStrength '%s' is out of range (0..2); ignored",
			TheGlobalData->m_remasterBloomStrengthSwitch.str());
	Real bloomThreshold = TheGlobalData->m_remasterBloomThreshold;
	if (!(bloomThreshold >= 0.1f && bloomThreshold <= 16.0f))
		bloomThreshold = 1.0f;
	if (!TheGlobalData->m_remasterBloomThresholdSwitch.isEmpty()
		&& !W3DRemaster_ParseReal(TheGlobalData->m_remasterBloomThresholdSwitch, 0.1f, 16.0f, false, bloomThreshold))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterBloomThreshold '%s' is out of range (0.1..16); ignored",
			TheGlobalData->m_remasterBloomThresholdSwitch.str());
	Real bloomKnee = 0.5f, bloomRadius = 6.0f;
	if (!TheGlobalData->m_remasterBloomKnee.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterBloomKnee, 0.0f, 1.0f, false, bloomKnee))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterBloomKnee '%s' is out of range (0..1); 0.5 is used",
			TheGlobalData->m_remasterBloomKnee.str());
	if (!TheGlobalData->m_remasterBloomRadius.isEmpty() && (!W3DRemaster_ParseReal(TheGlobalData->m_remasterBloomRadius, 3.0f, 7.0f, false, bloomRadius)
		|| bloomRadius != (Real)(int)bloomRadius))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterBloomRadius '%s' is not a whole number 3..7; 6 is used",
			TheGlobalData->m_remasterBloomRadius.str());
		bloomRadius = 6.0f;
	}
	// F3 chunk 4 (section 0.67): tuning aids, 0 / 1 = chunk 3's picture
	// F3 chunk 5: their Options.ini keys; absent = the curve's default (the film look: +0.3 stops, toe 0.75; otherwise 0 / 0)
	Real filmExposure = filmLook ? 0.3f : 0.0f, filmToe = filmLook ? 0.75f : 0.0f, bloomScatter = 1.0f;
	if (TheGlobalData->m_remasterFilmExposureKey >= -2.0f && TheGlobalData->m_remasterFilmExposureKey <= 2.0f)
		filmExposure = TheGlobalData->m_remasterFilmExposureKey;
	if (TheGlobalData->m_remasterFilmToeKey >= 0.0f && TheGlobalData->m_remasterFilmToeKey <= 1.0f)
		filmToe = TheGlobalData->m_remasterFilmToeKey;
	if (TheGlobalData->m_remasterBloomScatterKey >= 0.5f && TheGlobalData->m_remasterBloomScatterKey <= 2.0f)
		bloomScatter = TheGlobalData->m_remasterBloomScatterKey;
	if (!TheGlobalData->m_remasterFilmExposure.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterFilmExposure, -2.0f, 2.0f, false, filmExposure))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterFilmExposure '%s' is out of range (-2..2 stops); 0 is used",
			TheGlobalData->m_remasterFilmExposure.str());
	if (!TheGlobalData->m_remasterFilmToe.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterFilmToe, 0.0f, 1.0f, false, filmToe))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterFilmToe '%s' is out of range (0..1); 0 is used",
			TheGlobalData->m_remasterFilmToe.str());
	if (!TheGlobalData->m_remasterBloomScatter.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterBloomScatter, 0.5f, 2.0f, false, bloomScatter))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterBloomScatter '%s' is out of range (0.5..2); 1 is used",
			TheGlobalData->m_remasterBloomScatter.str());
	if ((filmExposure != 0.0f || filmToe != 0.0f || bloomScatter != 1.0f) && extVersion < 11u)
	{
		// without the extension (DX8, the fallback) the line below about RemasterTonemap / RemasterBloom is the only one
		if (extVersion >= 9u)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterFilmExposure / RemasterFilmToe / RemasterBloomScatter (and the film look's "
				"defaults) need the native renderer's extension (version 11); ignored");
		filmExposure = filmToe = 0.0f;
		bloomScatter = 1.0f;
	}
	// look track (version 21): the stronger colour grade after the curve; RemasterGrade, -remasterGrade overrides it (0 = off)
	Real grade = TheGlobalData->m_remasterGradeKey;
	if (!(grade >= 0.0f && grade <= 1.0f))
		grade = 0.0f;
	if (!TheGlobalData->m_remasterGrade.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterGrade, 0.0f, 1.0f, false, grade))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterGrade '%s' is out of range (0..1); 0 (off) is used",
			TheGlobalData->m_remasterGrade.str());
		grade = 0.0f;
	}
	if (grade > 0.0f && extVersion < 21u)
	{
		if (extVersion >= 9u)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterGrade (-remasterGrade) needs the native renderer's extension (version 21); off");
		grade = 0.0f;
	}
	if (bloom && !(bloomStrength > 0.0f))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: bloom (%s) at strength 0: off (its passes are not run)", bloomSource);
		bloom = false;
	}
	if ((tonemap != REMASTER_TONEMAP_NEUTRAL || bloom) && extVersion < 9u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterTonemap / RemasterBloom need the native renderer's extension (version %u); off",
			bloom ? 10u : 9u);
		tonemap = REMASTER_TONEMAP_NEUTRAL;
		bloom = false;
	}
	if (bloom && extVersion < 10u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterBloom needs the native renderer's extension (version 10); off");
		bloom = false;
	}
	if (bloom && tonemap == REMASTER_TONEMAP_NEUTRAL)
	{
		// F3 chunk 3: a bloom without a curve is added before the plain clamp at the scene's end
		tonemap = REMASTER_TONEMAP_CLAMP;
		tonemapSource = bloomSource;
	}
	UINT target = TheGlobalData->m_remasterHDR ? REMASTER_WORLD_TARGET_HDR : REMASTER_WORLD_TARGET_BACKBUFFER;
	const AsciiString& name = TheGlobalData->m_remasterWorldTarget;
	const char* source = TheGlobalData->m_remasterHDR ? "RemasterHDR" : "";
	if (!name.isEmpty())
	{
		if (name.compareNoCase("backbuffer") == 0 || name.compareNoCase("off") == 0)
			target = REMASTER_WORLD_TARGET_BACKBUFFER;
		else if (name.compareNoCase("ldr") == 0)
			target = REMASTER_WORLD_TARGET_LDR;
		else if (name.compareNoCase("hdr") == 0)
			target = REMASTER_WORLD_TARGET_HDR;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterWorldTarget '%s' (known: backbuffer, ldr, hdr); ignored", name.str());
		source = "-remasterWorldTarget, testing aid";
	}
	if (tonemap != REMASTER_TONEMAP_NEUTRAL && target != REMASTER_WORLD_TARGET_HDR)
	{
		// F3: the curve implies the HDR world target
		if (!name.isEmpty())
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterWorldTarget '%s' is replaced by the HDR world target (the tone curve needs it)", name.str());
		target = REMASTER_WORLD_TARGET_HDR;
		source = tonemapSource;
	}
	Real exposure = TheGlobalData->m_remasterExposure;
	if (!(exposure > 0.0f && exposure < 1000.0f))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterExposure %g is out of range (0..1000); 1 is used", (double)exposure);
		exposure = 1.0f;
	}
	// W4: the render scale and its mip LOD bias
	Real scale = TheGlobalData->m_remasterRenderScale;
	const char* scaleSource = "RemasterRenderScale";
	const AsciiString& scaleName = TheGlobalData->m_remasterRenderScaleSwitch;
	if (!scaleName.isEmpty())
	{
		const Real v = (Real)atof(scaleName.str());
		if (v >= 1.0f && v <= 2.0f)
		{
			scale = v;
			scaleSource = "-remasterRenderScale";
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterRenderScale '%s' is out of range (1.0..2.0); ignored", scaleName.str());
		}
	}
	if (!(scale >= 1.0f && scale <= 2.0f))
		scale = 1.0f;
	bool scaleOn = scale > 1.0f;
	Real lodBias = scaleOn ? (Real)(-log((double)scale) / log(2.0)) : 0.0f;
	const char* biasSource = "-log2 of the scale";
	const AsciiString& biasName = TheGlobalData->m_remasterRenderScaleLodBias;
	if (!biasName.isEmpty())
	{
		const Real b = (Real)atof(biasName.str());
		if (!scaleOn)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterRenderScaleLodBias needs a render scale above 1; ignored");
		}
		else if (b >= -4.0f && b <= 4.0f)
		{
			lodBias = b;
			biasSource = "-remasterRenderScaleLodBias, testing aid";
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterRenderScaleLodBias '%s' is out of range (-4..4); -log2 of the scale is used",
				biasName.str());
		}
	}
	// F2: the downsample's sharpen
	Real sharpen = scaleOn ? (Real)(0.4 * (2.0 - (double)scale)) : 0.0f;
	if (sharpen > 0.3f)
		sharpen = 0.3f;
	if (sharpen < 0.0f)
		sharpen = 0.0f;
	const char* sharpenSource = "min(0.3, 0.4 x (2 - scale))";
	const AsciiString& sharpenName = TheGlobalData->m_remasterRenderScaleSharpen;
	if (!sharpenName.isEmpty())
	{
		const Real v = (Real)atof(sharpenName.str());
		if (!scaleOn)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterRenderScaleSharpen needs a render scale above 1; ignored");
		}
		else if (v >= 0.0f && v <= 1.0f)
		{
			sharpen = v;
			sharpenSource = "-remasterRenderScaleSharpen, testing aid";
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterRenderScaleSharpen '%s' is out of range (0..1); the default is used",
				sharpenName.str());
		}
	}
	const Int postAA = W3DRemaster_PostAAWanted();
	if (target == REMASTER_WORLD_TARGET_HDR && tonemap == REMASTER_TONEMAP_NEUTRAL && (scaleOn || postAA) && extVersion >= 9u)
	{
		// F3 chunk 2: the HDR world then ends where the 3D scene is complete, written back through the plain clamp
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the HDR world target with %s%s%s is written back at the scene's end through the plain clamp",
			scaleOn ? "a render scale" : "", scaleOn && postAA ? " and " : "", postAA ? "post-process anti-aliasing" : "");
		tonemap = REMASTER_TONEMAP_CLAMP;
		tonemapSource = scaleOn ? "the HDR world target with a render scale" : "the HDR world target with post-AA";
	}
	if (scaleOn && target == REMASTER_WORLD_TARGET_HDR && tonemap == REMASTER_TONEMAP_NEUTRAL)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: render scale %g (%s) with the HDR world target needs the native renderer's extension (version 9); off",
			(double)scale, scaleSource);
		scaleOn = false;
	}
	if (scaleOn && exposure != 1.0f)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterExposure is not applied with a render scale; ignored");
		exposure = 1.0f;
	}
	if (target == REMASTER_WORLD_TARGET_BACKBUFFER && !scaleOn)
	{
		if (exposure != 1.0f)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterExposure needs a world target (RemasterHDR or -remasterWorldTarget); ignored");
		return;
	}
	if (!s_rendererExt || s_rendererExt->Version() < (scaleOn ? 6u : 3u))
	{
		if (target != REMASTER_WORLD_TARGET_BACKBUFFER)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the %s world target (%s) needs the native renderer's extension (version 3); off",
				target == REMASTER_WORLD_TARGET_HDR ? "HDR" : "LDR", source);
		if (scaleOn)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: render scale %g (%s) needs the native renderer's extension (version 6); off", (double)scale,
				scaleSource);
		return;
	}
	UINT resolve = REMASTER_WORLD_RESOLVE_AUTO;
	const AsciiString& resolveName = TheGlobalData->m_remasterWorldResolve;
	if (!resolveName.isEmpty())
	{
		if (resolveName.compareNoCase("sample") == 0)
			resolve = REMASTER_WORLD_RESOLVE_PER_SAMPLE;
		else if (resolveName.compareNoCase("average") == 0)
			resolve = REMASTER_WORLD_RESOLVE_AVERAGE;
		else if (resolveName.compareNoCase("auto") != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterWorldResolve '%s' (known: auto, sample, average); auto", resolveName.str());
	}
	RemasterWorldSettings settings = {};
	settings.size = sizeof(settings);
	settings.target = target;
	settings.tonemap = tonemap;
	settings.exposure = exposure;
	settings.resolve = resolve;
	settings.renderScale = scaleOn ? (float)scale : 0.0f;
	settings.lodBias = scaleOn ? (float)lodBias : 0.0f;
	// F2: the sharpen needs version 7 (an older extension keeps the plain box)
	if (scaleOn && sharpen > 0.0f && s_rendererExt->Version() < 7u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the render scale's sharpen needs the native renderer's extension (version 7); the plain "
			"downsample is used");
		sharpen = 0.0f;
	}
	settings.sharpen = scaleOn ? (float)sharpen : 0.0f;
	if (grade > 0.0f && tonemap == REMASTER_TONEMAP_NEUTRAL)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterGrade (-remasterGrade) needs a tone curve (RemasterTonemap, e.g. Film); off");
	if (tonemap != REMASTER_TONEMAP_NEUTRAL)
	{
		RemasterHdrSettings hdr = {};
		hdr.size = sizeof(hdr);
		hdr.tonemapStrength = (float)strength;
		hdr.knee = (float)knee;
		hdr.whitePoint = (float)white;
		hdr.filmExposure = (float)filmExposure;	// F3 chunk 4 (0 = chunk 3's)
		hdr.filmToe = (float)filmToe;
		hdr.grade = (float)grade;	// look track (version 21; 0 = off)
		if (bloom)
		{
			hdr.bloom = 1;	// F3 chunk 3
			hdr.bloomStrength = (float)bloomStrength;
			hdr.bloomThreshold = (float)bloomThreshold;
			hdr.bloomKnee = (float)bloomKnee;
			hdr.bloomLevels = (UINT)bloomRadius;
			hdr.bloomScatter = bloomScatter != 1.0f ? (float)bloomScatter : 0.0f;	// F3 chunk 4 (0 = 1)
		}
		if (!s_rendererExt->SetHdrSettings(&hdr))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the HDR settings were refused; the renderer's defaults are used");
			bloom = false;
			hdr.bloom = 0;	// F3 chunk 3 verification: WorldSceneDone then never asks for the refused bloom again each frame
		}
		s_f3Hdr = hdr;
	}
	bool accepted = s_rendererExt->SetWorldSettings(&settings) ? true : false;
	if (!accepted && scaleOn && target == REMASTER_WORLD_TARGET_HDR)
	{
		// F3 chunk 2: should the renderer refuse the float scaled world (it accepts every scale and sample count since its memory was
		// measured, docs\DX11_DESIGN.md section 0.65), the tone mapping goes on without the render scale
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: render scale %g with the HDR world target was refused at this anti-aliasing; the render scale is off",
			(double)scale);
		scaleOn = false;
		settings.renderScale = 0.0f;
		settings.lodBias = 0.0f;
		settings.sharpen = 0.0f;
		accepted = s_rendererExt->SetWorldSettings(&settings) ? true : false;
	}
	if (accepted)
	{
		static const char* const tonemapNames[] = { "neutral tonemap", "the plain clamp at the scene's end", "the ACES curve at the scene's end",
			"the filmic ACES fit at the scene's end", "the hue-keeping curve at the scene's end" };
		if (target != REMASTER_WORLD_TARGET_BACKBUFFER)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the world is drawn into the %s world target (%s), %s, exposure %g, MSAA resolve %s",
				target == REMASTER_WORLD_TARGET_HDR ? "HDR (R16G16B16A16_FLOAT)" : "LDR (B8G8R8A8)", source, tonemapNames[tonemap < 5 ? tonemap : 0], (double)exposure,
				resolve == REMASTER_WORLD_RESOLVE_AUTO ? "auto" : resolve == REMASTER_WORLD_RESOLVE_PER_SAMPLE ? "per sample" : "average");
		if (tonemap != REMASTER_TONEMAP_NEUTRAL)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: tone mapping (%s): curve strength %g, knee %g, white point %g; the 3D world only, the UI is "
				"drawn after it untouched; the shell map behind the menus gets it too", tonemapSource, (double)strength, (double)knee, (double)white);
			if (filmExposure != 0.0f || filmToe != 0.0f)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the filmic curve's exposure %+g stops, toe %g (%s; the filmic curve only)",
					(double)filmExposure, (double)filmToe, filmLook ? "the film look, RemasterFilmExposure / RemasterFilmToe" : "RemasterFilmExposure / RemasterFilmToe");
			if (grade > 0.0f)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: colour grade %g (RemasterGrade / -remasterGrade): more contrast, darker shadows, "
					"warmer; the 3D world only", (double)grade);
			s_f3On = true;
			s_f3Variant = s_f3Current = tonemap;
			s_f3Settings = settings;
			if (bloom)
			{
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: bloom (%s): strength %g, threshold %g, knee %g, %d levels; added to the 3D world before "
					"the curve, the UI is drawn after it untouched; the shell map behind the menus gets it too", bloomSource, (double)bloomStrength, (double)bloomThreshold,
					(double)bloomKnee, (int)bloomRadius);
				if (bloomScatter != 1.0f)
					NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: bloom scatter %g (RemasterBloomScatter)", (double)bloomScatter);
				s_f3BloomCurrent = true;
			}
		}
		if (scaleOn)
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: render scale %g (%s): the world's 3D scene is drawn at %g x the window size and downsampled "
				"before the UI, mip LOD bias %g (%s), sharpen %g (%s)", (double)scale, scaleSource, (double)scale, (double)lodBias, biasSource, (double)sharpen,
				sharpenSource);
			s_renderScaleOn = true;
			s_trimWorldBase = settings;	// perffix: RemasterAutoTrim level 5+ sends it without the scale
			s_trimWorldValid = true;
		}
	}
	else
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the world target settings were refused; off");
	}
}
#endif

#if RTS_REMASTER_D3D11
/// Phase 6 prerequisite 2: the texture loader hands over each texture of the asset manager it loaded from a file
/// (DX8Wrapper_TextureLoadedHook); the native renderer then makes its D3D11 copy and frees its CPU copy. The house-colour
/// textures ("ZHC...") keep theirs: W3DAssetManager::Recolor_Texture reads them (Get_Surface_Level + a lock) every time a
/// unit needs them in a player colour it has not had yet, which happens during a game, and a dropped copy would then be read
/// back from the GPU (a wait for the GPU of up to 6 ms in the suite replays, docs\DX11_DESIGN.md section 0.42).
static unsigned s_textureCopiesKept = 0;
static bool s_dropTextureCopies = false;	///< RemasterTextureCopies = Drop accepted (the hook may be set for F7 alone)
static void W3DRemaster_LinkNormalMap(IDirect3DBaseTexture8* texture, const char* name);	// F7, below

static void W3DRemaster_TextureLoaded(IDirect3DBaseTexture8* texture, const char* name)
{
	W3DRemaster_LinkNormalMap(texture, name);	// F7: before the copy is dropped (nothing here reads it)
	if (!s_dropTextureCopies)
		return;
	if (name != nullptr && _strnicmp(name, "zhc", 3) == 0)
	{
		++s_textureCopiesKept;
		return;
	}
	if (s_rendererExt)
		s_rendererExt->DropTextureCpuCopy(texture);
}

/// Phase 6 prerequisite 2: RemasterTextureCopies (Options.ini, default Drop) / -remasterTextureCopies drop|keep. Without the
/// extension (DX8, dgVoodoo, the proxy, the automatic fallback) it is off, with one release-log line.
static void W3DRemaster_ApplyTextureCopies()
{
	DX8Wrapper_TextureLoadedHook = nullptr;
	s_dropTextureCopies = false;
	bool drop = TheGlobalData->m_remasterDropTextureCopies ? true : false;
	const char* source = drop ? "RemasterTextureCopies = Drop, the default" : "RemasterTextureCopies = Keep";
	const AsciiString& name = TheGlobalData->m_remasterTextureCopies;
	if (!name.isEmpty())
	{
		if (name.compareNoCase("drop") == 0)
			drop = true;
		else if (name.compareNoCase("keep") == 0)
			drop = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTextureCopies '%s' (known: drop, keep); ignored", name.str());
		if (name.compareNoCase("drop") == 0 || name.compareNoCase("keep") == 0)
			source = drop ? "-remasterTextureCopies drop" : "-remasterTextureCopies keep";
	}
	if (!drop)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: textures keep their CPU copies (%s)", source);
		return;
	}
	if (!s_rendererExt || s_rendererExt->Version() < 4)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: dropping the textures' CPU copies (%s) needs the native renderer's extension (version 4); off", source);
		return;
	}
	DX8Wrapper_TextureLoadedHook = W3DRemaster_TextureLoaded;
	s_dropTextureCopies = true;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: textures loaded from files give up their CPU copy once their D3D11 copy exists (%s)", source);
}

/// W3b (G56, docs\DX11_DESIGN.md section 0.47): RemasterCpuSets (Options.ini, default Cores) / -remasterCpuSets cores|all.
/// Uncapped, the game has two busy threads: its main thread and the display driver's submission thread. Windows keeps both
/// on the best-rated cores and in some runs puts them on the two logical processors of one core, where the main thread
/// waits about a quarter of each frame (2,150 against 2,550 FPS on the desert early). With Cores the process's default CPU
/// sets are one logical processor per physical core (SetProcessDefaultCpuSets, Windows 10 and later), so two of the game's
/// threads never share a core; the other processes keep every logical processor. Nothing else changes: no thread priority,
/// no affinity, no logic. Off without the native renderer's extension (one release-log line), on a system without SMT (one
/// logical processor per core already) and before Windows 10 (the functions are looked up, not linked).
static void W3DRemaster_ApplyCpuSets()
{
	bool cores = TheGlobalData->m_remasterCpuSetsCores ? true : false;
	const char* source = cores ? "RemasterCpuSets = Cores, the default" : "RemasterCpuSets = All";
	const AsciiString& name = TheGlobalData->m_remasterCpuSets;
	if (!name.isEmpty())
	{
		if (name.compareNoCase("cores") == 0)
			cores = true;
		else if (name.compareNoCase("all") == 0)
			cores = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterCpuSets '%s' (known: cores, all); ignored", name.str());
		if (name.compareNoCase("cores") == 0 || name.compareNoCase("all") == 0)
			source = cores ? "-remasterCpuSets cores" : "-remasterCpuSets all";
	}
	if (!cores)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the game's threads may use every logical processor (%s)", source);
		return;
	}
	if (!s_rendererExt)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: one logical processor per core (%s) needs the native renderer's extension; off", source);
		return;
	}
	typedef BOOL (WINAPI *GetSystemCpuSetInformationFn)(void* information, ULONG bufferLength, PULONG returnedLength, HANDLE process, ULONG flags);
	typedef BOOL (WINAPI *SetProcessDefaultCpuSetsFn)(HANDLE process, const ULONG* cpuSetIds, ULONG cpuSetIdCount);
	HMODULE kernel = GetModuleHandleA("kernel32.dll");
	GetSystemCpuSetInformationFn getInfo = kernel ? (GetSystemCpuSetInformationFn)GetProcAddress(kernel, "GetSystemCpuSetInformation") : nullptr;
	SetProcessDefaultCpuSetsFn setDefault = kernel ? (SetProcessDefaultCpuSetsFn)GetProcAddress(kernel, "SetProcessDefaultCpuSets") : nullptr;
	if (!getInfo || !setDefault)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: one logical processor per core (%s): this Windows has no CPU sets; off", source);
		return;
	}
	ULONG length = 0;
	getInfo(nullptr, 0, &length, GetCurrentProcess(), 0);
	std::vector<unsigned char> buffer(length);
	if (length == 0 || !getInfo(buffer.data(), length, &length, GetCurrentProcess(), 0))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: one logical processor per core (%s): GetSystemCpuSetInformation failed (%lu); off",
			source, (unsigned long)GetLastError());
		return;
	}
	// SYSTEM_CPU_SET_INFORMATION (winnt.h): Size (DWORD), Type (0 = CpuSetInformation), then Id (DWORD), Group (WORD),
	// LogicalProcessorIndex, CoreIndex (BYTE). For each core (group and core index) the logical processor with the lowest index.
	struct Chosen { WORD group; BYTE core; BYTE logical; ULONG id; };
	std::vector<Chosen> chosen;
	unsigned total = 0;
	for (ULONG offset = 0; offset + 16 <= length; )
	{
		const unsigned char* e = buffer.data() + offset;
		const DWORD size = *reinterpret_cast<const DWORD*>(e);
		if (size < 16 || offset + size > length)
			break;
		if (*reinterpret_cast<const DWORD*>(e + 4) == 0)
		{
			const ULONG id = *reinterpret_cast<const DWORD*>(e + 8);
			const WORD group = *reinterpret_cast<const WORD*>(e + 12);
			const BYTE logical = e[14];
			const BYTE core = e[15];
			++total;
			bool found = false;
			for (Chosen& c : chosen)
			{
				if (c.group == group && c.core == core)
				{
					if (logical < c.logical)
					{
						c.logical = logical;
						c.id = id;
					}
					found = true;
					break;
				}
			}
			if (!found)
			{
				const Chosen c = { group, core, logical, id };
				chosen.push_back(c);
			}
		}
		offset += size;
	}
	if (chosen.empty() || chosen.size() == total)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: one logical processor per core (%s): %u logical processors on %u cores, nothing to do",
			source, total, (unsigned)chosen.size());
		return;
	}
	std::vector<ULONG> ids;
	for (const Chosen& c : chosen)
		ids.push_back(c.id);
	if (!setDefault(GetCurrentProcess(), ids.data(), (ULONG)ids.size()))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: one logical processor per core (%s): SetProcessDefaultCpuSets failed (%lu); off",
			source, (unsigned long)GetLastError());
		return;
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the game's threads use one logical processor per core (%u of %u logical processors; %s)",
		(unsigned)ids.size(), total, source);
}

/// F1: W3DView::draw reports the view's 3D scene complete (DX8Wrapper_WorldSceneDoneHook, set only while post-AA, a render scale,
/// F3's curve or F9's -remasterTaaPoint scene is on). The shell map behind the menus gets the launcher's curve and bloom like every map
/// (user 2026-12-16: every map including the shell map); the menus are drawn after this point, so they are never tone-mapped.
static void W3DRemaster_HazeSubmit();	// heat haze, defined below
static bool s_hazeOn = false;

static void W3DRemaster_WorldSceneDone()
{
	if (!s_rendererExt)
		return;
	if (s_hazeOn)
		W3DRemaster_HazeSubmit();	// heat haze: this frame's heat sources, drawn by the renderer at WorldSceneDone below
	W3DRemasterClouds_Submit(s_rendererExt);	// cloudcore track: this frame's volumetric clouds (nothing while RemasterVolumetricClouds is off)
	if (s_f3On)
	{
		const UINT want = s_f3Variant;
		if (want != s_f3Current)
		{
			RemasterWorldSettings settings = s_f3Settings;
			settings.tonemap = want;
			if (s_rendererExt->SetWorldSettings(&settings))
				s_f3Current = want;
		}
		// F3 chunk 3: the bloom as set (the shell map included)
		const bool bloomWant = s_f3Hdr.bloom == 1;
		if (bloomWant != s_f3BloomCurrent)
		{
			RemasterHdrSettings hdr = s_f3Hdr;
			hdr.bloom = bloomWant ? 1u : 0u;
			if (s_rendererExt->SetHdrSettings(&hdr))
				s_f3BloomCurrent = bloomWant;
		}
	}
	s_rendererExt->WorldSceneDone();
}

/// F1 (docs\DX11_DESIGN.md section 0.49): RemasterPostAA (Options.ini, default Off) / -remasterPostAA off|fxaa|smaa. The
/// native renderer anti-aliases the world's picture once its 3D scene is complete, before the drawables' icon UI, the
/// floating text and the UI are drawn, so those stay sharp; MSAA is unchanged and combines with it. Off (the default) sets
/// nothing: the hook stays null. Without the extension (DX8, dgVoodoo, the proxy, the automatic fallback) and with the
/// HDR world target it is off, with one release-log line.
static void W3DRemaster_ApplyPostAA()
{
	DX8Wrapper_WorldSceneDoneHook = nullptr;
	Int aa = TheGlobalData->m_remasterPostAA;
	const char* source = "RemasterPostAA";
	const AsciiString& name = TheGlobalData->m_remasterPostAASwitch;
	if (!name.isEmpty())
	{
		if (name.compareNoCase("off") == 0 || name.compareNoCase("none") == 0)
			aa = REMASTER_POST_AA_OFF;
		else if (name.compareNoCase("fxaa") == 0)
			aa = REMASTER_POST_AA_FXAA;
		else if (name.compareNoCase("smaa") == 0)
			aa = REMASTER_POST_AA_SMAA;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterPostAA '%s' (known: off, fxaa, smaa); ignored", name.str());
		if (name.compareNoCase("off") == 0 || name.compareNoCase("none") == 0 || name.compareNoCase("fxaa") == 0 || name.compareNoCase("smaa") == 0)
			source = "-remasterPostAA";
	}
	if (aa <= REMASTER_POST_AA_OFF || aa >= REMASTER_POST_AA_COUNT)
		return;
	const char* const aaName = aa == REMASTER_POST_AA_FXAA ? "FXAA" : "SMAA";
	if (!s_rendererExt || s_rendererExt->Version() < 5)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: post-process anti-aliasing %s (%s) needs the native renderer's extension (version 5); off",
			aaName, source);
		return;
	}
	if ((TheGlobalData->m_remasterHDR || TheGlobalData->m_remasterWorldTarget.compareNoCase("hdr") == 0) && !s_f3On)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: post-process anti-aliasing %s (%s) on the HDR world target needs the native renderer's "
			"extension (version 9); off", aaName, source);
		return;
	}
	RemasterPostSettings settings = {};
	settings.size = sizeof(settings);
	settings.postAA = (UINT)aa;
	if (!s_rendererExt->SetPostSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the post-process anti-aliasing settings were refused; off");
		return;
	}
	DX8Wrapper_WorldSceneDoneHook = W3DRemaster_WorldSceneDone;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: post-process anti-aliasing %s on the world before the UI (%s)", aaName, source);
}
#endif

#if RTS_REMASTER_D3D11
// W5/F5 chunk 2 (docs\DX11_DESIGN.md section 0.70): the sun shadow map
static bool s_shadowsOn = false;	///< the renderer accepted RemasterShadows = On: each Opaque pass asks for the map
static int s_shadowClassic = 0;	///< testing aid -remasterShadowClassic: 0 = replaced by the map, 1 = both, 2 = no shadows at all
// W5/F5 chunk 4 (docs\DX11_DESIGN.md section 0.72)
static bool s_shadowInfantryDecals = false;	///< RemasterShadowInfantryDecals = On: infantry keep their decal and cast no map shadow
// Smooth track (RemasterAutoTrim): the trim level and what the renderer was last given. Drawing only.
static int s_trimLevel = 0;	///< 0 = everything drawn (also with the switch off)
static bool s_trimOn = false, s_trimLog = false, s_trimForced = false;
static RemasterAutoTrim::Controller s_trim = {};
static bool s_trimShadowValid = false, s_trimAoValid = false;
static RemasterShadowSettings s_trimShadowBase = {};	///< the shadow settings the options chose (accepted by the renderer)
static RemasterAoSettings s_trimAoBase = {};
static UINT s_trimShadowSent = 0, s_trimAoSent = 0;	///< the map size / quality the renderer has now
static UINT s_trimShadowEdgesSent = 0;	///< perffix: the shadow edges the renderer has now (1 = simple)
static bool s_taaTrimSkipped = false;	///< perffix: TAA was left out for RemasterAutoTrim; the next armed frame starts a new history
static LARGE_INTEGER s_trimLast = {};
static double s_trimLevelSeconds[RemasterAutoTrim::MAX_LEVEL + 1] = {};
static unsigned s_trimFrames = 0;

static bool s_shadowOffscreen = true;	///< objects just off screen cast into the view (testing aid -remasterShadowOffscreen off)
static bool s_shadowLengthLimited = true;	///< the player's shadow look is not one of the long ones: W3DScene keeps a low sun's shadows short
static float s_shadowLength = 1.0f;	///< RemasterShadowLength (the off-screen sweep uses it)
static bool s_shadowFrameArmed = false;	///< this pass's SetShadowFrame was accepted (from the Terrain pass's begin to Opaque's end)
static UINT s_shadowCasterMode = 0;	///< the mode last sent to the renderer (SetShadowCasterMode)
static UINT s_shadowBatchMode = 0;	///< the mode of the draws outside the infantry meshes (2 inside the cast-only batch)

static bool W3DRemaster_IsInfantryRobj(RenderObjClass* robj)
{
	if (robj == nullptr)
		return false;
	while (robj->Get_Container() != nullptr)
		robj = robj->Get_Container();
	const DrawableInfo* info = static_cast<const DrawableInfo*>(robj->Get_User_Data());
	return info != nullptr && info->m_drawable != nullptr && info->m_drawable->isKindOf(KINDOF_INFANTRY);
}

static void W3DRemaster_SetCasterMode(UINT mode)
{
	if (mode != s_shadowCasterMode && s_rendererExt != nullptr)
	{
		s_rendererExt->SetShadowCasterMode(mode);
		s_shadowCasterMode = mode;
	}
}

/// The mesh renderer's hook (installed only with RemasterShadowInfantryDecals = On): an infantry mesh does not cast while a frame is
/// armed; null (after a texture category's meshes) = back to the default
static void W3DRemaster_ShadowMeshHook(MeshClass* mesh)
{
	if (!s_shadowFrameArmed)
		return;
	UINT mode = s_shadowBatchMode;
	if (mesh != nullptr && mode == 0 && W3DRemaster_IsInfantryRobj(mesh))
		mode = 1;
	W3DRemaster_SetCasterMode(mode);
}

static float s_lookCloudStrength = 0.0f;	///< RemasterWaterCaustics: the cloud shadows' strength the renderer accepted (0 = none): clouds dim the underwater light

/// RemasterShadows (Options.ini, default Off) / -remasterShadows on|off, with RemasterShadowQuality and RemasterShadowDarkness. Without the
/// extension version 12 (DX8, dgVoodoo, the proxy, the automatic fallback, an older renderer) it is off, with one release-log line.
static void W3DRemaster_ApplyShadows()
{
	s_shadowsOn = false;
	s_shadowClassic = 0;
	s_trimShadowValid = false;	// smooth track
	DX8Wrapper_ClassicShadowsReplaced = false;
	DX8Wrapper_ShadowCastOnly = false;	// W5/F5 chunk 4
	DX8Wrapper_ShadowMeshHook = nullptr;
	s_shadowInfantryDecals = false;
	s_shadowOffscreen = true;
	s_shadowLength = 1.0f;
	s_shadowFrameArmed = false;
	s_shadowCasterMode = 0;
	s_shadowBatchMode = 0;
	bool on = TheGlobalData->m_remasterShadows == 1;
	const char* source = "RemasterShadows";
	const AsciiString& name = TheGlobalData->m_remasterShadowsSwitch;
	if (!name.isEmpty())
	{
		if (name.compareNoCase("on") == 0 || name.compareNoCase("yes") == 0)
		{
			on = true;
			source = "-remasterShadows";
		}
		else if (name.compareNoCase("off") == 0 || name.compareNoCase("no") == 0)
			on = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterShadows '%s' (known: on, off); ignored", name.str());
	}
	const AsciiString& classic = TheGlobalData->m_remasterShadowClassic;
	if (!classic.isEmpty())
	{
		if (classic.compareNoCase("both") == 0)
			s_shadowClassic = 1;
		else if (classic.compareNoCase("off") == 0 || classic.compareNoCase("none") == 0)
			s_shadowClassic = 2;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterShadowClassic '%s' (known: both, off); ignored", classic.str());
	}
	if (s_shadowClassic == 2)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: no shadows at all: the shadow map off and the classic shadows left out (-remasterShadowClassic off, testing aid)");
		return;
	}
	if (!on)
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 15u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterShadows (%s) needs the native renderer's extension (version 15); off", source);
		return;
	}
	Int quality = TheGlobalData->m_remasterShadowQuality;
	const AsciiString& qualityName = TheGlobalData->m_remasterShadowQualitySwitch;
	if (!qualityName.isEmpty())
	{
		if (qualityName.compareNoCase("medium") == 0)
			quality = 0;
		else if (qualityName.compareNoCase("high") == 0)
			quality = 1;
		else if (qualityName.compareNoCase("ultra") == 0)
			quality = 2;
		else if (qualityName.compareNoCase("low") == 0)
			quality = 3;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterShadowQuality '%s' (known: low, medium, high, ultra); ignored", qualityName.str());
	}
	if (quality < 0 || quality > 3)
		quality = 1;
	Real darkness = TheGlobalData->m_remasterShadowDarknessKey;
	if (!(darkness >= 0.0f && darkness <= 1.5f))
		darkness = 1.0f;
	// W5/F5 chunk 4: "Physical [strength]" picks the physical model
	UINT model = TheGlobalData->m_remasterShadowModelKey == 1 ? 1u : 0u;
	if (!TheGlobalData->m_remasterShadowDarkness.isEmpty())
	{
		const char* text = TheGlobalData->m_remasterShadowDarkness.str();
		UINT switchModel = 0;
		if (strnicmp(text, "physical", 8) == 0)
		{
			switchModel = 1;
			text += 8;
			while (*text == ' ' || *text == '\t' || *text == ',' || *text == ':')
				++text;
		}
		Real v = 1.0f;
		if (*text == 0 || W3DRemaster_ParseReal(AsciiString(text), 0.0f, 1.5f, false, v))
		{
			darkness = v;
			model = switchModel;
		}
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterShadowDarkness '%s' is not 0..1.5 or physical [0..1.5]; ignored", TheGlobalData->m_remasterShadowDarkness.str());
	}
	// W5/F5 chunk 4: the length, the infantry decals, the terrain, the off-screen casters (testing aid)
	Real length = TheGlobalData->m_remasterShadowLengthKey;
	if (!(length >= 0.5f && length <= 2.0f))
		length = 1.0f;
	if (!TheGlobalData->m_remasterShadowLength.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterShadowLength, 0.5f, 2.0f, false, length))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterShadowLength '%s' is out of range (0.5..2); ignored", TheGlobalData->m_remasterShadowLength.str());
	s_shadowLengthLimited = length <= 1.251f;	// the look itself, before the evening sun stretches it
	bool infantryDecals = TheGlobalData->m_remasterShadowInfantryDecalsKey == 1;
	bool terrain = TheGlobalData->m_remasterShadowTerrainKey == 1;
	struct OnOffSwitch { const AsciiString* text; bool* value; const char* name; };
	const OnOffSwitch switches[3] = { { &TheGlobalData->m_remasterShadowInfantryDecals, &infantryDecals, "-remasterShadowInfantryDecals" },
		{ &TheGlobalData->m_remasterShadowTerrain, &terrain, "-remasterShadowTerrain" }, { &TheGlobalData->m_remasterShadowOffscreen, &s_shadowOffscreen, "-remasterShadowOffscreen" } };
	for (const OnOffSwitch& sw : switches)
	{
		if (sw.text->isEmpty())
			continue;
		if (sw.text->compareNoCase("on") == 0 || sw.text->compareNoCase("yes") == 0)
			*sw.value = true;
		else if (sw.text->compareNoCase("off") == 0 || sw.text->compareNoCase("no") == 0)
			*sw.value = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown %s '%s' (known: on, off); ignored", sw.name, sw.text->str());
	}
	// W5/F5 chunk 3: the softness key and the testing aids for the filter and the fit
	Real softness = TheGlobalData->m_remasterShadowSoftnessKey;
	if (!(softness >= 0.0f && softness <= 2.0f))
		softness = 1.0f;
	if (!TheGlobalData->m_remasterShadowSoftness.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterShadowSoftness, 0.0f, 2.0f, false, softness))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterShadowSoftness '%s' is out of range (0..2); ignored", TheGlobalData->m_remasterShadowSoftness.str());
	UINT filter = 0;
	const AsciiString& filterName = TheGlobalData->m_remasterShadowFilter;
	if (!filterName.isEmpty())
	{
		if (filterName.compareNoCase("soft") == 0 || filterName.compareNoCase("pcss") == 0)
			filter = 0;
		else if (filterName.compareNoCase("pcf") == 0)
			filter = 1;
		else if (filterName.compareNoCase("hard") == 0)
			filter = 2;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterShadowFilter '%s' (known: soft, pcf, hard); ignored", filterName.str());
	}
	UINT fit = 0;
	const AsciiString& fitName = TheGlobalData->m_remasterShadowFit;
	if (!fitName.isEmpty())
	{
		if (fitName.compareNoCase("stable") == 0)
			fit = 0;
		else if (fitName.compareNoCase("chunk2") == 0)
			fit = 1;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterShadowFit '%s' (known: stable, chunk2); ignored", fitName.str());
	}
	float fitOffset[2] = { 0.0f, 0.0f };
	const AsciiString& offsetText = TheGlobalData->m_remasterShadowFitOffset;
	if (!offsetText.isEmpty())
	{
		float o[2] = { 0.0f, 0.0f };
		if (sscanf(offsetText.str(), "%f,%f", &o[0], &o[1]) == 2 && o[0] >= -64.0f && o[0] <= 64.0f && o[1] >= -64.0f && o[1] <= 64.0f)
		{
			fitOffset[0] = o[0];
			fitOffset[1] = o[1];
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: shadow fit offset %g, %g units (-remasterShadowFitOffset, testing aid)", (double)o[0], (double)o[1]);
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterShadowFitOffset '%s' is not dx,dy in range (-64..64); ignored", offsetText.str());
		}
	}
	// look track (version 21): the low evening sun and moving cloud shadows (render only; the shadow map's pass)
	Real evening = TheGlobalData->m_remasterEveningSunKey, clouds = TheGlobalData->m_remasterCloudShadowsKey, cloudTime = -1.0f;
	if (!(evening >= 0.0f && evening <= 1.0f))
		evening = 0.0f;
	if (!(clouds >= 0.0f && clouds <= 1.0f))
		clouds = 0.0f;
	if (!TheGlobalData->m_remasterEveningSun.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterEveningSun, 0.0f, 1.0f, false, evening))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterEveningSun '%s' is out of range (0..1); 0 (off) is used",
			TheGlobalData->m_remasterEveningSun.str());
		evening = 0.0f;
	}
	if (!TheGlobalData->m_remasterCloudShadows.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterCloudShadows, 0.0f, 1.0f, false, clouds))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterCloudShadows '%s' is out of range (0..1); 0 (off) is used",
			TheGlobalData->m_remasterCloudShadows.str());
		clouds = 0.0f;
	}
	if (!TheGlobalData->m_remasterCloudTime.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterCloudTime, 0.0f, 100000.0f, false, cloudTime))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterCloudTime '%s' is out of range (0..100000 seconds); the renderer's clock is used",
			TheGlobalData->m_remasterCloudTime.str());
		cloudTime = -1.0f;
	}
	const UINT shadowExtVersion = s_rendererExt->Version();
	if ((evening > 0.0f || clouds > 0.0f) && shadowExtVersion < 21u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterEveningSun / RemasterCloudShadows need the native renderer's extension (version 21); off");
		evening = clouds = 0.0f;
	}
	if (evening > 0.0f)
		length = length + (2.0f - length) * evening;	// the evening's low sun: longer shadows, up to the renderer's 2
	RemasterShadowSettings settings = {};
	settings.size = sizeof(settings);
	settings.enabled = 1;
	settings.mapSize = (quality == 0 || quality == 3) ? 2048u : quality == 2 ? 8192u : 4096u;
	settings.edges = quality == 3 ? 1u : 0u;	// Low (weak PCs): simple shadow edges with MSAA
	settings.darkness = (float)darkness;
	settings.softness = (float)softness;
	settings.filter = filter;
	settings.fit = fit;
	settings.fitOffset[0] = fitOffset[0];
	settings.fitOffset[1] = fitOffset[1];
	settings.model = model;	// W5/F5 chunk 4
	settings.length = (float)length;
	settings.terrain = terrain ? 1u : 0u;
	const AsciiString& bias = TheGlobalData->m_remasterShadowBias;
	if (!bias.isEmpty())
	{
		float b[3] = { 0.0f, 0.0f, 0.0f };
		const int n = sscanf(bias.str(), "%f,%f,%f", &b[0], &b[1], &b[2]);
		if (n >= 1 && b[0] >= 0.0f && b[0] <= 16.0f && b[1] >= 0.0f && b[1] <= 8.0f && b[2] >= 0.0f && b[2] <= 16.0f)
		{
			settings.depthBias = b[0];
			settings.normalBias = b[1];
			settings.slopeBias = b[2];
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: shadow biases %g / %g / %g (-remasterShadowBias, testing aid; 0 = the default)", (double)b[0],
				(double)b[1], (double)b[2]);
		}
		else
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterShadowBias '%s' is not depth,normal,slope in range (0..16, 0..8, 0..16); ignored", bias.str());
		}
	}
	if (!s_rendererExt->SetShadowSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the shadow settings were refused; off");
		return;
	}
	s_trimShadowBase = settings;	// smooth track: what RemasterAutoTrim scales the map size from
	s_trimShadowSent = settings.mapSize;
	s_trimShadowEdgesSent = settings.edges;
	s_trimShadowValid = true;
	s_shadowsOn = true;
	if (shadowExtVersion >= 21u)
	{
		RemasterLookSettings look = {};
		look.size = sizeof(look);
		look.evening = (float)evening;
		look.cloudStrength = (float)clouds;
		look.cloudSize = 900.0f;
		look.cloudSpeed = 25.0f;
		look.cloudTime = (float)cloudTime;
		if (!s_rendererExt->SetLookSettings(&look))
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the look settings (evening sun, cloud shadows) were refused; off");
		else
		{
			s_lookCloudStrength = (float)clouds;	// RemasterWaterCaustics: a cloudy sky dims the underwater light
			if (evening > 0.0f)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: evening sun %g (RemasterEveningSun / -remasterEveningSun): golden sunlight, cooler shadows, "
					"shadow length %g; render only, the game's lights are unchanged", (double)evening, (double)length);
			if (clouds > 0.0f)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: cloud shadows %g (RemasterCloudShadows / -remasterCloudShadows): size 900, drift 25 units/s%s",
					(double)clouds, cloudTime >= 0.0f ? " (-remasterCloudTime: a fixed clock, testing aid)" : " (the renderer's clock)");
		}
	}
	s_shadowInfantryDecals = infantryDecals;	// W5/F5 chunk 4
	s_shadowLength = (float)length;
	if (infantryDecals)
		DX8Wrapper_ShadowMeshHook = W3DRemaster_ShadowMeshHook;
	static const char* const filterNames[3] = { "soft", "pcf", "hard" };
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: sun shadow map (%s): %ux%u, darkness %g (%s), softness %g, length %g, terrain %s, infantry %s, "
		"off-screen casters %s, filter %s, fit %s; replaces the classic stencil shadows and shadow decals in the 3D world%s; the shell map behind the menus "
		"gets them too", source, settings.mapSize, settings.mapSize, (double)darkness, model ? "physical" : "classic", (double)softness, (double)length,
		terrain ? "casts" : "does not cast", infantryDecals ? "keep their decals" : "cast real shadows", s_shadowOffscreen ? "on" : "off (testing aid)",
		fit == 1 ? "hard" : filterNames[filter], fit == 1 ? "chunk2 (testing aid)" : "stable",
		s_shadowClassic == 1 ? " (-remasterShadowClassic both: the classic shadows are drawn as well, testing aid)" : "");
}

// ---------------------------------------------------------------------------------------------------
// F4 chunk 2 (the F4 plan, docs\plans\F4-SSAO.md): screen-space ambient occlusion
static bool s_aoOn = false;	///< the renderer accepted RemasterSSAO: each tactical World pass arms a frame at its Terrain pass's begin
static bool s_aoFrameArmed = false;	///< F4 chunk 3: this pass's SetAoFrame was accepted (its dynamic lights are handed over)

/// A testing aid's whole number in [lo, hi]: true and v when it is one
static bool W3DRemaster_ParseUInt(const AsciiString& text, UINT lo, UINT hi, UINT& v)
{
	if (text.isEmpty())
		return false;
	char* endp = nullptr;
	const long n = strtol(text.str(), &endp, 10);
	if (endp == text.str() || *endp != 0 || n < (long)lo || n > (long)hi)
		return false;
	v = (UINT)n;
	return true;
}

/// RemasterSSAO (Options.ini, default Off) = Low | High / -remasterSSAO off|low|high, with RemasterSSAOStrength (0..2, default 1) and
/// RemasterSSAORadius (4..32 world units, default 12) and their switches; testing aids -remasterSSAOModel multiply|ambient,
/// -remasterSSAOSlices, -remasterSSAOSteps, -remasterSSAOFalloff, -remasterSSAOThickness, -remasterSSAODenoise, -remasterSSAOTerrain and
/// -remasterSSAOEdges. Without the extension version 17 (DX8, dgVoodoo, the proxy, the automatic fallback, an older renderer) it is
/// off, with one release-log line. The shell map behind the menus gets it too.
static void W3DRemaster_ApplySSAO()
{
	s_aoOn = false;
	s_trimAoValid = false;	// smooth track
	Int level = TheGlobalData->m_remasterSSAO;
	const char* source = "RemasterSSAO";
	const AsciiString& name = TheGlobalData->m_remasterSSAOSwitch;
	if (!name.isEmpty())
	{
		if (name.compareNoCase("off") == 0 || name.compareNoCase("no") == 0)
			level = 0;
		else if (name.compareNoCase("low") == 0)
		{
			level = 1;
			source = "-remasterSSAO";
		}
		else if (name.compareNoCase("high") == 0 || name.compareNoCase("on") == 0)
		{
			level = 2;
			source = "-remasterSSAO";
		}
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSSAO '%s' (known: off, low, high); ignored", name.str());
	}
	if (level != 1 && level != 2)
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 17u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterSSAO (%s) needs the native renderer's extension (version 17); off", source);
		return;
	}
	RemasterAoSettings settings = {};
	settings.size = sizeof(settings);
	settings.enabled = 1;
	settings.quality = level == 2 ? (UINT)REMASTER_AO_HIGH : (UINT)REMASTER_AO_LOW;
	Real strength = TheGlobalData->m_remasterSSAOStrengthKey;
	if (!(strength >= 0.0f && strength <= 2.0f))
		strength = 1.0f;
	Real v = 0.0f;
	if (!TheGlobalData->m_remasterSSAOStrength.isEmpty())
	{
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterSSAOStrength, 0.0f, 2.0f, false, v))
			strength = v;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAOStrength '%s' is not 0..2; ignored", TheGlobalData->m_remasterSSAOStrength.str());
	}
	Real radius = TheGlobalData->m_remasterSSAORadiusKey;
	if (!(radius >= 4.0f && radius <= 32.0f))
		radius = 12.0f;
	if (!TheGlobalData->m_remasterSSAORadius.isEmpty())
	{
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterSSAORadius, 4.0f, 32.0f, false, v))
			radius = v;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAORadius '%s' is not 4..32; ignored", TheGlobalData->m_remasterSSAORadius.str());
	}
	settings.strength = (float)strength;
	settings.radius = (float)radius;
	settings.falloff = 0.4f;
	settings.thickness = 0.0f;
	settings.model = REMASTER_AO_AMBIENT;	// chunk 3: the ambient model (with the shadow map's sun visibility and the dynamic lights)
	settings.denoise = 1;
	settings.flags = REMASTER_AO_FLAG_MULTI_BOUNCE;	// chunk 3
	settings.edgeFade = 0.02f;
	const AsciiString& model = TheGlobalData->m_remasterSSAOModel;
	if (!model.isEmpty())
	{
		if (model.compareNoCase("ambient") == 0)
			settings.model = REMASTER_AO_AMBIENT;
		else if (model.compareNoCase("multiply") != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSSAOModel '%s' (known: multiply, ambient); ignored", model.str());
	}
	UINT n = 0;
	if (!TheGlobalData->m_remasterSSAOSlices.isEmpty())
	{
		if (W3DRemaster_ParseUInt(TheGlobalData->m_remasterSSAOSlices, 1, 8, n))
			settings.slices = n;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAOSlices '%s' is not 1..8; ignored", TheGlobalData->m_remasterSSAOSlices.str());
	}
	if (!TheGlobalData->m_remasterSSAOSteps.isEmpty())
	{
		if (W3DRemaster_ParseUInt(TheGlobalData->m_remasterSSAOSteps, 1, 16, n))
			settings.steps = n;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAOSteps '%s' is not 1..16; ignored", TheGlobalData->m_remasterSSAOSteps.str());
	}
	if (!TheGlobalData->m_remasterSSAODenoise.isEmpty())
	{
		if (W3DRemaster_ParseUInt(TheGlobalData->m_remasterSSAODenoise, 0, 2, n))
			settings.denoise = n;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAODenoise '%s' is not 0..2; ignored", TheGlobalData->m_remasterSSAODenoise.str());
	}
	if (!TheGlobalData->m_remasterSSAOFalloff.isEmpty())
	{
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterSSAOFalloff, 0.0f, 1.0f, false, v))
			settings.falloff = (float)v;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAOFalloff '%s' is not 0..1; ignored", TheGlobalData->m_remasterSSAOFalloff.str());
	}
	if (!TheGlobalData->m_remasterSSAOThickness.isEmpty())
	{
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterSSAOThickness, 0.0f, 1000.0f, false, v) && (v == 0.0f || v >= 1.0f))
			settings.thickness = (float)v;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAOThickness '%s' is not 0 or 1..1000; ignored", TheGlobalData->m_remasterSSAOThickness.str());
	}
	const AsciiString& terrain = TheGlobalData->m_remasterSSAOTerrain;
	if (!terrain.isEmpty())
	{
		if (terrain.compareNoCase("off") == 0 || terrain.compareNoCase("no") == 0)
			settings.flags |= REMASTER_AO_FLAG_NO_TERRAIN;
		else if (terrain.compareNoCase("on") != 0 && terrain.compareNoCase("yes") != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSSAOTerrain '%s' (known: on, off); ignored", terrain.str());
	}
	const AsciiString& edges = TheGlobalData->m_remasterSSAOEdges;
	if (!edges.isEmpty())
	{
		if (edges.compareNoCase("pixel") == 0)
			settings.flags |= REMASTER_AO_FLAG_PIXEL_EDGES;
		else if (edges.compareNoCase("sample") != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSSAOEdges '%s' (known: sample, pixel); ignored", edges.str());
	}
	const AsciiString& bounce = TheGlobalData->m_remasterSSAOMultiBounce;	// chunk 3
	if (!bounce.isEmpty())
	{
		if (bounce.compareNoCase("off") == 0 || bounce.compareNoCase("no") == 0)
			settings.flags &= ~REMASTER_AO_FLAG_MULTI_BOUNCE;
		else if (bounce.compareNoCase("on") != 0 && bounce.compareNoCase("yes") != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSSAOMultiBounce '%s' (known: on, off); ignored", bounce.str());
	}
	if (!TheGlobalData->m_remasterSSAOEdgeFade.isEmpty())
	{
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterSSAOEdgeFade, 0.0f, 0.25f, false, v))
			settings.edgeFade = (float)v;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSSAOEdgeFade '%s' is not 0..0.25; ignored", TheGlobalData->m_remasterSSAOEdgeFade.str());
	}
	if (!s_rendererExt->SetAoSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the ambient occlusion's settings were refused; off");
		return;
	}
	s_trimAoBase = settings;	// smooth track: RemasterAutoTrim may lower the quality while the frame rate is low
	s_trimAoSent = settings.quality;
	s_trimAoValid = true;
	s_aoOn = true;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: screen-space ambient occlusion (%s): %s, strength %g, radius %g, falloff %g, thickness %g, "
		"model %s, slices %u, steps %u, denoise %u, terrain %s, MSAA edges %s, multi-bounce %s, edge fade %g; the 3D world only, the shell map behind the "
		"menus included", source,
		level == 2 ? "high" : "low", (double)settings.strength, (double)settings.radius, (double)settings.falloff, (double)settings.thickness,
		settings.model == REMASTER_AO_AMBIENT ? "ambient" : "multiply", settings.slices, settings.steps, settings.denoise,
		(settings.flags & REMASTER_AO_FLAG_NO_TERRAIN) ? "off (testing aid)" : "on", (settings.flags & REMASTER_AO_FLAG_PIXEL_EDGES) ? "per pixel (testing aid)" : "per sample",
		(settings.flags & REMASTER_AO_FLAG_MULTI_BOUNCE) ? "on" : "off", (double)settings.edgeFade);
}
#endif

#if RTS_REMASTER_D3D11
// F6 (soft particles, docs\DX11_DESIGN.md section 0.76): RemasterSoftParticles = Off (default) | On / -remasterSoftParticles
// on|off|resolveonly. The game marks its particle draws (DX8Wrapper_SoftParticleClass, W3DParticleSys.cpp and the sorting
// renderer) and arms each scene's PARTICLES pass; the native renderer fades them against the scene's depth. The hook that
// tells the renderer the class is set only while the feature is on, so with it off nothing new runs. The shell map behind the
// menus gets it too. Needs the extension version 16 (else off, one line).
static bool s_softOn = false;	///< the renderer accepted the soft particle settings
static UINT s_softClassSent = 0;	///< the class last given to the renderer

static void W3DRemaster_SoftParticleClassHook(unsigned cls)
{
	if (cls != s_softClassSent && s_rendererExt != nullptr)
	{
		s_softClassSent = cls;
		s_rendererExt->SetSoftParticleClass(cls);
	}
}

// fx track (lit particles): RemasterLitParticles = Off (default) | On / -remasterLitParticles on|off. Rides on F6: inside each scene's
// PARTICLES pass armed for the soft particles, the scene's sun, ambient and dynamic point lights (read only, client objects) are
// handed to the renderer, which lights the soft alpha-blended billboards (smoke, dust). Needs the extension version 22 (else off,
// one line). The shell map behind the menus gets it too.
static bool s_fxOn = false;	///< the renderer accepted the fx settings (lit particles or scene lights)
static bool s_fxLit = false;	///< lit particles on
static bool s_fxScene = false;	///< scene lights on
static bool s_fxFrameValid = false;	///< s_fxFrame holds this scene's lights (from its Terrain pass's begin)
static RemasterFxFrame s_fxFrame = {};

static void W3DRemaster_ApplyFx()
{
	s_fxOn = false;
	s_fxLit = false;
	s_fxScene = false;
	s_fxFrameValid = false;
	UINT scene = TheGlobalData->m_remasterSceneLights == 1 ? 1u : 0u;
	const char* sceneSource = "RemasterSceneLights";
	const AsciiString& sceneName = TheGlobalData->m_remasterSceneLightsSwitch;
	if (!sceneName.isEmpty())
	{
		sceneSource = "-remasterSceneLights";
		if (sceneName.compareNoCase("on") == 0 || sceneName.compareNoCase("yes") == 0)
			scene = 1;
		else if (sceneName.compareNoCase("off") == 0 || sceneName.compareNoCase("no") == 0)
			scene = 0;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSceneLights '%s' (known: on, off); ignored", sceneName.str());
	}
	UINT lit = TheGlobalData->m_remasterLitParticles == 1 ? 1u : 0u;
	const char* source = "RemasterLitParticles";
	const AsciiString& name = TheGlobalData->m_remasterLitParticlesSwitch;
	if (!name.isEmpty())
	{
		source = "-remasterLitParticles";
		if (name.compareNoCase("on") == 0 || name.compareNoCase("yes") == 0)
			lit = 1;
		else if (name.compareNoCase("off") == 0 || name.compareNoCase("no") == 0)
			lit = 0;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterLitParticles '%s' (known: on, off); ignored", name.str());
	}
	if (!lit && !scene)
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 22u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: %s / %s need the native renderer's extension (version 22); off", lit ? source : "lit particles off",
			scene ? sceneSource : "scene lights off");
		return;
	}
	if (lit && !s_softOn)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterLitParticles (%s) needs the soft particles (RemasterSoftParticles = On); lit particles off", source);
		lit = 0;
		if (!scene)
			return;
	}
	Real sceneStrength = TheGlobalData->m_remasterSceneLightsStrengthKey;
	if (!(sceneStrength >= 0.0f && sceneStrength <= 4.0f))
		sceneStrength = 1.0f;
	if (!TheGlobalData->m_remasterSceneLightsStrength.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterSceneLightsStrength, 0.0f, 4.0f, false, sceneStrength))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSceneLightsStrength '%s' is out of range (0..4); ignored", TheGlobalData->m_remasterSceneLightsStrength.str());
	UINT sceneMax = 0;
	if (!TheGlobalData->m_remasterSceneLightsMax.isEmpty())
	{
		const int m = atoi(TheGlobalData->m_remasterSceneLightsMax.str());
		if (m >= 1 && m <= REMASTER_FX_MAX_LIGHTS)
			sceneMax = (UINT)m;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSceneLightsMax '%s' is out of range (1..16); ignored", TheGlobalData->m_remasterSceneLightsMax.str());
	}
	UINT sceneShadows = TheGlobalData->m_remasterSceneLightsShadows == 1 ? 1u : 0u;
	const AsciiString& shadowsName = TheGlobalData->m_remasterSceneLightsShadowsSwitch;
	if (!shadowsName.isEmpty())
	{
		if (shadowsName.compareNoCase("on") == 0 || shadowsName.compareNoCase("yes") == 0)
			sceneShadows = 1;
		else if (shadowsName.compareNoCase("off") == 0 || shadowsName.compareNoCase("no") == 0)
			sceneShadows = 0;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSceneLightsShadows '%s' (known: on, off); ignored", shadowsName.str());
	}
	Real strength = TheGlobalData->m_remasterLitParticlesStrengthKey;
	if (!(strength >= 0.0f && strength <= 1.0f))
		strength = 0.6f;
	if (!TheGlobalData->m_remasterLitParticlesStrength.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterLitParticlesStrength, 0.0f, 1.0f, false, strength))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterLitParticlesStrength '%s' is out of range (0..1); ignored", TheGlobalData->m_remasterLitParticlesStrength.str());
	Real density = TheGlobalData->m_remasterParticleDensityKey;
	if (!(density >= 0.0f && density <= 2.0f))
		density = 0.0f;
	if (!TheGlobalData->m_remasterParticleDensity.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterParticleDensity, 0.0f, 2.0f, false, density))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterParticleDensity '%s' is out of range (0..2); ignored", TheGlobalData->m_remasterParticleDensity.str());
	Real fire = TheGlobalData->m_remasterParticleFireLightKey;
	if (!(fire >= 0.0f && fire <= 4.0f))
		fire = 1.0f;
	if (!TheGlobalData->m_remasterParticleFireLight.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterParticleFireLight, 0.0f, 4.0f, false, fire))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterParticleFireLight '%s' is out of range (0..4); ignored", TheGlobalData->m_remasterParticleFireLight.str());
	RemasterFxSettings settings = {};
	settings.size = sizeof(settings);
	settings.litParticles = lit;
	settings.sceneLights = scene;
	settings.sceneStrength = (float)sceneStrength;
	settings.maxLights = sceneMax;
	settings.sceneShadows = scene ? sceneShadows : 0u;
	settings.litStrength = (float)strength;
	settings.density = (float)density;
	settings.fireLight = (float)fire;
	settings.bend = 1.0f;
	settings.wrap = 0.4f;
	if (!s_rendererExt->SetFxSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the lit particle settings were refused; off");
		return;
	}
	s_fxOn = true;
	s_fxLit = lit != 0;
	s_fxScene = scene != 0;
	if (lit)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: lit particles (%s): sun strength %g, density +%g, fire light %g; smoke and dust only (fire, glows, sparks "
			"and trails stay as the soft particles draw them); the shell map behind the menus gets it too", source, (double)strength, (double)density, (double)fire);
	if (scene)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: scene lights (%s): explosions and fires light the ground, units and buildings per pixel, strength %g, "
			"at most %u lights, shadows %s; the shell map behind the menus gets it too", sceneSource, (double)sceneStrength, sceneMax ? sceneMax : (UINT)REMASTER_FX_MAX_LIGHTS,
			sceneShadows ? "on" : "off");
}

static void W3DRemaster_ApplySoftParticles()
{
	s_softOn = false;
	s_softClassSent = 0;
	DX8Wrapper_SoftParticleClassHook = nullptr;
	UINT enabled = TheGlobalData->m_remasterSoftParticles == 1 ? 1u : 0u;
	const char* source = "RemasterSoftParticles";
	const AsciiString& name = TheGlobalData->m_remasterSoftParticlesSwitch;
	if (!name.isEmpty())
	{
		source = "-remasterSoftParticles";
		if (name.compareNoCase("on") == 0 || name.compareNoCase("yes") == 0)
			enabled = 1;
		else if (name.compareNoCase("resolveonly") == 0)
			enabled = 2;
		else if (name.compareNoCase("off") == 0 || name.compareNoCase("no") == 0)
			enabled = 0;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSoftParticles '%s' (known: on, off, resolveonly); ignored", name.str());
	}
	if (!enabled)
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 16u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterSoftParticles (%s) needs the native renderer's extension (version 16); off", source);
		return;
	}
	Real fade = TheGlobalData->m_remasterSoftParticlesFadeKey;
	if (!(fade >= 0.05f && fade <= 4.0f))
		fade = 0.5f;
	if (!TheGlobalData->m_remasterSoftParticlesFade.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterSoftParticlesFade, 0.05f, 4.0f, false, fade))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSoftParticlesFade '%s' is out of range (0.05..4); ignored", TheGlobalData->m_remasterSoftParticlesFade.str());
	bool streaks = TheGlobalData->m_remasterSoftParticlesStreaksKey != 0;
	const AsciiString& streakName = TheGlobalData->m_remasterSoftParticlesStreaks;
	if (!streakName.isEmpty())
	{
		if (streakName.compareNoCase("on") == 0 || streakName.compareNoCase("yes") == 0)
			streaks = true;
		else if (streakName.compareNoCase("off") == 0 || streakName.compareNoCase("no") == 0)
			streaks = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSoftParticlesStreaks '%s' (known: on, off); ignored", streakName.str());
	}
	RemasterSoftParticleSettings settings = {};
	settings.size = sizeof(settings);
	settings.enabled = enabled;
	settings.fade = (float)fade;
	settings.minDistance = 1.0f;
	settings.maxDistance = 40.0f;
	settings.streakDistance = 4.0f;
	settings.curve = REMASTER_SOFT_CURVE_SMOOTH;
	settings.depthRule = REMASTER_SOFT_DEPTH_MINMAX;
	settings.classes = (1u << REMASTER_SOFT_BILLBOARD) | (1u << REMASTER_SOFT_VOLUME) | (streaks ? (1u << REMASTER_SOFT_STREAK) : 0u);
	settings.glowFloor = 0.5f;	// F6 tuning (user's choice): additive glows keep at least half their strength (a light on a building wall)
	// Testing aids
	const AsciiString& distance = TheGlobalData->m_remasterSoftParticlesDistance;
	if (!distance.isEmpty())
	{
		Real d = 0.0f;
		if (W3DRemaster_ParseReal(distance, 0.1f, 400.0f, false, d))
			settings.constDistance = (float)d;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSoftParticlesDistance '%s' is out of range (0.1..400); ignored", distance.str());
	}
	const AsciiString& range = TheGlobalData->m_remasterSoftParticlesRange;
	if (!range.isEmpty())
	{
		float r[2] = { 0.0f, 0.0f };
		if (sscanf(range.str(), "%f,%f", &r[0], &r[1]) == 2 && r[0] >= 0.1f && r[0] <= 100.0f && r[1] >= r[0] && r[1] <= 400.0f)
		{
			settings.minDistance = r[0];
			settings.maxDistance = r[1];
		}
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSoftParticlesRange '%s' is not min,max in range (0.1..100, min..400); ignored", range.str());
	}
	const AsciiString& curve = TheGlobalData->m_remasterSoftParticlesCurve;
	if (!curve.isEmpty())
	{
		if (curve.compareNoCase("linear") == 0)
			settings.curve = REMASTER_SOFT_CURVE_LINEAR;
		else if (curve.compareNoCase("smooth") == 0)
			settings.curve = REMASTER_SOFT_CURVE_SMOOTH;
		else if (curve.compareNoCase("contrast") == 0)
			settings.curve = REMASTER_SOFT_CURVE_CONTRAST;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSoftParticlesCurve '%s' (known: linear, smooth, contrast); ignored", curve.str());
	}
	const AsciiString& depth = TheGlobalData->m_remasterSoftParticlesDepth;
	if (!depth.isEmpty())
	{
		if (depth.compareNoCase("minmax") == 0)
			settings.depthRule = REMASTER_SOFT_DEPTH_MINMAX;
		else if (depth.compareNoCase("closest") == 0)
			settings.depthRule = REMASTER_SOFT_DEPTH_CLOSEST;
		else if (depth.compareNoCase("farthest") == 0)
			settings.depthRule = REMASTER_SOFT_DEPTH_FARTHEST;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterSoftParticlesDepth '%s' (known: minmax, closest, farthest); ignored", depth.str());
	}
	if (!s_rendererExt->SetSoftParticleSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the soft particle settings were refused; off");
		return;
	}
	s_softOn = true;
	s_rendererExt->SetSoftParticleClass(0);
	DX8Wrapper_SoftParticleClassHook = W3DRemaster_SoftParticleClassHook;
	static const char* const curves[3] = { "linear", "smooth", "contrast" };
	static const char* const rules[3] = { "min/max", "closest (testing aid)", "farthest (testing aid)" };
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: soft particles (%s)%s: fade %g of each particle's size (%g..%g units)%s, streaks %s, curve %s, MSAA depth %s, glows at least %g; "
		"ground-aligned and alpha-tested particles, snow and heat haze stay classic; the shell map behind the menus gets it too", source,
		enabled == 2 ? " resolveonly (testing aid: nothing is softened)" : "", (double)fade, (double)settings.minDistance, (double)settings.maxDistance,
		settings.constDistance > 0.0f ? " (constant length, testing aid)" : "", streaks ? "soften" : "classic", curves[settings.curve], rules[settings.depthRule],
		(double)settings.glowFloor);
}
#endif

bool W3DRemaster_AoPassBegin(bool sceneAllows, const float sunTowards[3], unsigned int ambient, unsigned int diffuse)
{
#if RTS_REMASTER_D3D11
	s_aoFrameArmed = false;
	if (!s_aoOn || !s_rendererExt || !sceneAllows || RemasterAutoTrim::noAo(s_trimLevel))	// perffix: none at trim level 6+
		return false;
	RemasterAoFrame frame = {};
	frame.size = sizeof(frame);
	frame.sunDirection[0] = sunTowards[0];
	frame.sunDirection[1] = sunTowards[1];
	frame.sunDirection[2] = sunTowards[2];
	frame.ambient = ambient & 0xFFFFFFu;
	frame.diffuse = diffuse & 0xFFFFFFu;
	s_aoFrameArmed = s_rendererExt->SetAoFrame(&frame) != FALSE;
	return s_aoFrameArmed;
#else
	(void)sceneAllows;
	(void)sunTowards;
	(void)ambient;
	(void)diffuse;
	return false;
#endif
}

/// F4 chunk 3 (-remasterCaptureDepth, testing aid): <picture>.pfm next to a capture's <picture>.png, the view-space depth of the
/// last World pass the ambient occlusion was applied to (needs RemasterSSAO on; else one release-log line)
void W3DRemaster_WriteCaptureDepth(const char* pngPath)
{
#if RTS_REMASTER_D3D11
	static bool s_warned = false;
	if (!s_rendererExt || s_rendererExt->Version() < 17u || !s_aoOn)
	{
		if (!s_warned)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterCaptureDepth needs RemasterSSAO on the native renderer (extension version 17); no depth written");
		s_warned = true;
		return;
	}
	const char* dot = strrchr(pngPath, '.');
	if (dot == nullptr)
		return;
	char path[_MAX_PATH];
	const int n = snprintf(path, sizeof(path), "%.*s.pfm", (int)(dot - pngPath), pngPath);
	if (n <= 0 || n >= (int)sizeof(path))
		return;
	s_rendererExt->WriteAoDepth(path);
#else
	(void)pngPath;
#endif
}

#if RTS_REMASTER_D3D11
// F7 chunk 2 (normal maps on units and buildings, docs\plans\F7-normalmaps.md): RemasterNormalMaps = Off (default) | On /
// -remasterNormalMaps on|off, RemasterNormalMapStrength (0..2, default 1). The game arms each scene's OPAQUE pass; the native renderer
// draws the lit, textured, opaque mesh draws there with a twin of its shaders that lights them per pixel with a normal derived from
// their own texture (its luminance as a height field: nothing is loaded). Testing aids: -remasterNormalMapTest flat|bumps|derived,
// -remasterNormalMapScale, -remasterNormalMapFlipY. The shell map behind the menus gets it too. Needs the extension version 18.
static bool s_nmOn = false;	///< the renderer accepted the normal map settings
static bool s_nmTerrain = false;	///< F7 chunk 3: the terrain too (RemasterNormalMapTerrain)
/// F7 chunk 5a: the current map's terrain tile size in atlas pixels (from the atlas hook; TILE_PIXEL_EXTENT unless the HD terrain
/// atlas is scaled), for the derived source's world height per texel
static Int s_nmTerrainTileExtent = TILE_PIXEL_EXTENT;
extern void (*W3DAssetManager_RecolorHook)(IDirect3DBaseTexture8* recolored, const char* sourceName);	// W3DAssetManager.cpp
static AsciiString s_nmDir;	///< -remasterNormalMapDir: the folder of <texture>_nrm.dds files (empty = none linked)
static std::map<std::string, bool> s_nmExists;	///< texture base name -> its _nrm.dds exists in s_nmDir (looked up once)
static unsigned s_nmLinked = 0, s_nmLoadFailed = 0;
/// F7 (review pass 3): the normal map last loaded for each base name (referenced). The loader's hook always reads the file again
/// (after a Reset the textures are reloaded, and so are their normal maps) and replaces the entry; house-colour copies, made
/// during a game, link the cached one instead of reading and creating it again (no hitch, no duplicate copies).
static std::map<std::string, IDirect3DTexture8*> s_nmCache;
static size_t s_nmCacheSwept = 0;	///< the cache's size after the last sweep (W3DRemaster_SweepNormalMapCache)
static void W3DRemaster_ReleaseNormalMapCache()
{
	for (auto& e : s_nmCache)
		if (e.second)
			e.second->Release();
	s_nmCache.clear();
	s_nmCacheSwept = 0;
}

/// F7 (review pass 7 LOW): drops the cached normal / roughness maps no texture links any more (the cache holds their only
/// reference: their textures were freed, e.g. with the last map's), so memory does not grow map after map. Run at each new map's
/// terrain atlas and whenever the cache has grown by 64 entries since the last sweep.
static void W3DRemaster_SweepNormalMapCache()
{
	for (auto it = s_nmCache.begin(); it != s_nmCache.end();)
	{
		IDirect3DTexture8* t = it->second;
		if (t == nullptr)
		{
			it = s_nmCache.erase(it);
			continue;
		}
		t->AddRef();
		if (t->Release() == 1)
		{
			t->Release();
			it = s_nmCache.erase(it);
		}
		else
			++it;
	}
	s_nmCacheSwept = s_nmCache.size();
}

/// F7: reads a DDS normal map (DXT5, or 32-bit A8R8G8B8 / X8R8G8B8, with or without mip levels; our own HD texture output packed by
/// tools\hdtex\nrm_pack.py) into a new managed texture of the device; null (counted) for anything else.
static IDirect3DTexture8* W3DRemaster_LoadNormalDds(const char* path)
{
	FILE* fp = fopen(path, "rb");
	if (!fp)
		return nullptr;
	std::vector<unsigned char> data;
	fseek(fp, 0, SEEK_END);
	const long size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (size > 128 && size < 256L * 1024L * 1024L)
	{
		data.resize((size_t)size);
		if (fread(&data[0], 1, data.size(), fp) != data.size())
			data.clear();
	}
	fclose(fp);
	if (data.size() < 128 || memcmp(&data[0], "DDS ", 4) != 0)
		return nullptr;
	auto u32 = [&data](size_t o) { DWORD v; memcpy(&v, &data[o], 4); return v; };
	const UINT height = u32(12), width = u32(16);
	UINT levels = u32(28);
	if ((u32(8) & 0x20000) == 0)	// DDSD_MIPMAPCOUNT not set: the count at offset 28 is not defined (review pass 3)
		levels = 1;
	const DWORD pfFlags = u32(80), fourCC = u32(84), bits = u32(88), rMask = u32(92), aMask = u32(104);
	D3DFORMAT format = D3DFMT_UNKNOWN;
	if ((pfFlags & 0x4) != 0 && fourCC == MAKEFOURCC('D', 'X', 'T', '5'))
		format = D3DFMT_DXT5;
	else if ((pfFlags & 0x4) != 0 && fourCC == MAKEFOURCC('D', 'X', 'T', '1'))
		format = D3DFMT_DXT1;	// F7 chunk 4: roughness maps
	else if ((pfFlags & 0x40) != 0 && bits == 32 && rMask == 0x00FF0000)
		format = aMask == 0xFF000000 ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8;
	if (format == D3DFMT_UNKNOWN || width == 0 || height == 0 || width > 8192 || height > 8192)
		return nullptr;
	if (levels == 0)
		levels = 1;
	IDirect3DDevice8* device = DX8Wrapper::_Get_D3D_Device8();
	IDirect3DTexture8* texture = nullptr;
	if (device == nullptr || FAILED(device->CreateTexture(width, height, levels, 0, format, D3DPOOL_MANAGED, &texture)) || texture == nullptr)
		return nullptr;
	size_t offset = 128;
	const UINT made = texture->GetLevelCount();
	for (UINT level = 0; level < made; ++level)
	{
		const UINT w = std::max(1u, width >> level), h = std::max(1u, height >> level);
		const bool dxt = format == D3DFMT_DXT5 || format == D3DFMT_DXT1;
		const size_t rowBytes = dxt ? (size_t)((w + 3) / 4) * (format == D3DFMT_DXT1 ? 8 : 16) : (size_t)w * 4;
		const UINT rows = dxt ? (h + 3) / 4 : h;
		D3DLOCKED_RECT lr;
		if (offset + rowBytes * rows > data.size() || FAILED(texture->LockRect(level, &lr, nullptr, 0)))
		{
			texture->Release();
			return nullptr;
		}
		for (UINT r = 0; r < rows; ++r)
			memcpy((unsigned char*)lr.pBits + (size_t)r * lr.Pitch, &data[offset + r * rowBytes], rowBytes);
		texture->UnlockRect(level);
		offset += rowBytes * rows;
	}
	return texture;
}

/// F7: the texture loader's hook (W3DRemaster_TextureLoaded): with -remasterNormalMapDir, links <dir>\<texture base>_nrm.dds to the
/// texture just loaded. After a Reset the textures are loaded again and linked again. `fromCache`: a house-colour copy (the
/// recolour hook) links the normal map already loaded for its source if there is one.
static bool s_nmSpecular = false;	///< F7 chunk 4: RemasterNormalMapSpecular > 0 (roughness maps are linked too)
static void W3DRemaster_LinkCompanion(IDirect3DBaseTexture8* texture, const std::string& base, bool rough, bool fromCache);
/// The base name of a texture's normal map (no folder, no ending, lower case); empty for a normal or roughness map itself
static std::string W3DRemaster_NormalMapBase(const char* name)
{
	std::string base(name);
	const size_t slash = base.find_last_of("\\/");
	if (slash != std::string::npos)
		base = base.substr(slash + 1);
	const size_t dot = base.find_last_of('.');
	if (dot != std::string::npos)
		base = base.substr(0, dot);
	std::transform(base.begin(), base.end(), base.begin(), [](char c) { return (char)tolower((unsigned char)c); });
	if (base.size() > 4 && (base.compare(base.size() - 4, 4, "_nrm") == 0 || base.compare(base.size() - 4, 4, "_rgh") == 0))
		base.clear();
	return base;
}

static void W3DRemaster_LinkNormalMapFrom(IDirect3DBaseTexture8* texture, const char* name, bool fromCache)
{
	if (!s_nmOn || s_nmDir.isEmpty() || !s_rendererExt || texture == nullptr || name == nullptr || *name == '\0')
		return;
	const std::string base = W3DRemaster_NormalMapBase(name);
	if (base.empty())
		return;
	W3DRemaster_LinkCompanion(texture, base, false, fromCache);
	if (s_nmSpecular)
		W3DRemaster_LinkCompanion(texture, base, true, fromCache);	// F7 chunk 4: <texture>_rgh.dds
}

/// F7: links <dir>\<base>_nrm.dds (or, `rough`, <dir>\<base>_rgh.dds) to the texture (cached per name, see s_nmCache)
static void W3DRemaster_LinkCompanion(IDirect3DBaseTexture8* texture, const std::string& base, bool rough, bool fromCache)
{
	const std::string key = rough ? base + "_rgh" : base;
	const std::string path = std::string(s_nmDir.str()) + "\\" + base + (rough ? "_rgh.dds" : "_nrm.dds");
	auto it = s_nmExists.find(key);
	if (it == s_nmExists.end())
	{
		const DWORD attributes = GetFileAttributesA(path.c_str());
		it = s_nmExists.insert(std::make_pair(key, attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)
			&& !TheArchiveFileSystem->isRemasterModTexture(base.c_str()))).first;	// made from the original picture: wrong on a mod's
	}
	if (!it->second)
		return;
	if (fromCache)
	{
		auto cached = s_nmCache.find(key);
		if (cached != s_nmCache.end() && cached->second)
		{
			if (rough ? s_rendererExt->SetCompanionRoughness(texture, cached->second) : s_rendererExt->SetCompanionTextures(texture, cached->second))
				++s_nmLinked;
			return;
		}
	}
	IDirect3DTexture8* normal = W3DRemaster_LoadNormalDds(path.c_str());
	if (normal == nullptr)
	{
		if (s_nmLoadFailed++ < 8)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: %s '%s' could not be read (DXT1, DXT5 or 32-bit RGB DDS expected); not linked",
				rough ? "roughness map" : "normal map", path.c_str());
		it->second = false;
		return;
	}
	if (rough ? s_rendererExt->SetCompanionRoughness(texture, normal) : s_rendererExt->SetCompanionTextures(texture, normal))
	{
		++s_nmLinked;
		s_rendererExt->DropTextureCpuCopy(normal);	// reloaded with its texture after a Reset
	}
	IDirect3DTexture8*& slot = s_nmCache[key];
	if (slot)
		slot->Release();
	slot = normal;	// the cache keeps our reference (the texture holds its own)
	if (s_nmCache.size() >= s_nmCacheSwept + 64)
		W3DRemaster_SweepNormalMapCache();
}

static void W3DRemaster_LinkNormalMap(IDirect3DBaseTexture8* texture, const char* name)
{
	W3DRemaster_LinkNormalMapFrom(texture, name, false);
}

static void W3DRemaster_LinkRecoloredNormalMap(IDirect3DBaseTexture8* texture, const char* name)
{
	W3DRemaster_LinkNormalMapFrom(texture, name, true);
}

/// F7 chunk 3c: a DDS normal map (as W3DRemaster_LoadNormalDds reads: DXT5nm or 32-bit) decoded to X, Y codes (0..255, 128 = 0) of its
/// first level; false for anything else.
static bool W3DRemaster_ReadNormalXY(const char* path, std::vector<unsigned char>& xy, UINT& width, UINT& height)
{
	FILE* fp = fopen(path, "rb");
	if (!fp)
		return false;
	std::vector<unsigned char> data;
	fseek(fp, 0, SEEK_END);
	const long size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (size > 128 && size < 256L * 1024L * 1024L)
	{
		data.resize((size_t)size);
		if (fread(&data[0], 1, data.size(), fp) != data.size())
			data.clear();
	}
	fclose(fp);
	if (data.size() < 128 || memcmp(&data[0], "DDS ", 4) != 0)
		return false;
	auto u32 = [&data](size_t o) { DWORD v; memcpy(&v, &data[o], 4); return v; };
	height = u32(12);
	width = u32(16);
	const DWORD pfFlags = u32(80), fourCC = u32(84), bits = u32(88), rMask = u32(92);
	if (width == 0 || height == 0 || width > 8192 || height > 8192)
		return false;
	xy.assign((size_t)width * height * 2, 128);
	if ((pfFlags & 0x4) != 0 && fourCC == MAKEFOURCC('D', 'X', 'T', '5'))
	{
		// BC3: X in the alpha block, Y in the colour block's green (always the four-colour mode in BC3)
		const UINT bw = (width + 3) / 4, bh = (height + 3) / 4;
		if (128 + (size_t)bw * bh * 16 > data.size())
			return false;
		for (UINT by = 0; by < bh; ++by)
			for (UINT bx = 0; bx < bw; ++bx)
			{
				const unsigned char* b = &data[128 + ((size_t)by * bw + bx) * 16];
				int a[8];
				a[0] = b[0];
				a[1] = b[1];
				if (a[0] > a[1])
					for (int i = 1; i < 7; ++i)
						a[i + 1] = ((7 - i) * a[0] + i * a[1]) / 7;
				else
				{
					for (int i = 1; i < 5; ++i)
						a[i + 1] = ((5 - i) * a[0] + i * a[1]) / 5;
					a[6] = 0;
					a[7] = 255;
				}
				unsigned long long ai = 0;
				for (int i = 0; i < 6; ++i)
					ai |= (unsigned long long)b[2 + i] << (8 * i);
				const unsigned c0 = b[8] | (b[9] << 8), c1 = b[10] | (b[11] << 8);
				int g[4];
				g[0] = (int)((c0 >> 5) & 63);
				g[1] = (int)((c1 >> 5) & 63);
				g[0] = (g[0] << 2) | (g[0] >> 4);
				g[1] = (g[1] << 2) | (g[1] >> 4);
				g[2] = (2 * g[0] + g[1]) / 3;
				g[3] = (g[0] + 2 * g[1]) / 3;
				const DWORD ci = (DWORD)b[12] | ((DWORD)b[13] << 8) | ((DWORD)b[14] << 16) | ((DWORD)b[15] << 24);
				for (UINT py = 0; py < 4; ++py)
					for (UINT px = 0; px < 4; ++px)
					{
						const UINT x = bx * 4 + px, y = by * 4 + py;
						if (x >= width || y >= height)
							continue;
						const UINT k = py * 4 + px;
						unsigned char* o = &xy[((size_t)y * width + x) * 2];
						o[0] = (unsigned char)a[(ai >> (3 * k)) & 7];
						o[1] = (unsigned char)g[(ci >> (2 * k)) & 3];
					}
			}
		return true;
	}
	if ((pfFlags & 0x40) != 0 && bits == 32 && rMask == 0x00FF0000)
	{
		if (128 + (size_t)width * height * 4 > data.size())
			return false;
		for (size_t i = 0; i < (size_t)width * height; ++i)
		{
			xy[i * 2] = data[128 + i * 4 + 2];	// red (BGRA in memory)
			xy[i * 2 + 1] = data[128 + i * 4 + 1];	// green
		}
		return true;
	}
	return false;
}

/// F7 chunk 3c: the terrain atlas was made (WorldHeightMap::getTerrainTexture). With -remasterNormalMapDir, a normal atlas of the
/// same size and layout is built from <dir>\terrain\<terrain texture base>_nrm.dds (else <dir>\...) (our own HD texture output, packed by
/// tools\hdtex\nrm_pack.py) and linked to it, so the terrain twins sample it at the tile and blend tile coordinates. Classes
/// without a file stay flat (the derived source does not apply to a linked atlas: flat there means classic).
static void W3DRemaster_TerrainAtlasMade(TextureClass* atlas, Int numClasses, const WorldHeightMapAtlasClass* classes)
{
	// chunk 5a: the tile size is recorded for every map (also without a normal map folder: the derived source's scale needs it)
	s_nmTerrainTileExtent = TILE_PIXEL_EXTENT;
	if (classes != nullptr && numClasses > 0 && classes[0].tileExtent >= TILE_PIXEL_EXTENT && classes[0].tileExtent <= 4 * TILE_PIXEL_EXTENT)
		s_nmTerrainTileExtent = classes[0].tileExtent;
	if (!s_nmOn || !s_nmTerrain || s_nmDir.isEmpty() || !s_rendererExt || atlas == nullptr || classes == nullptr)
		return;
	IDirect3DTexture8* d3d = atlas->Peek_D3D_Texture();
	D3DSURFACE_DESC desc;
#ifdef _WIN64
	const UINT maxSide = 8192;	// chunk 5a: the 4x HD terrain atlas (hd-terrain); the CPU copies (~0.4 GB at 8192) fit in 64 bits
#else
	const UINT maxSide = 4096;	// 32 bits: an 8192 atlas's CPU copies would not fit beside the game
#endif
	if (d3d == nullptr || FAILED(d3d->GetLevelDesc(0, &desc)) || desc.Width < 256 || desc.Height < 64 || desc.Width > maxSide || desc.Height > maxSide)
	{
		if (d3d != nullptr)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: terrain normal atlas: the terrain atlas's size is outside 256..%u; the terrain uses the derived source", maxSide);
		return;
	}
	W3DRemaster_SweepNormalMapCache();	// a new map: drop the last map's unused normal maps
	const UINT W = desc.Width, H = desc.Height;
	std::vector<unsigned char> atlasXY((size_t)W * H * 2, 128);
	unsigned found = 0, missing = 0;
	// review pass 9 LOW: classes that share a terrain texture decode its normal map once
	struct Decoded { std::vector<unsigned char> xy; UINT w = 0, h = 0; bool ok = false; };
	std::map<std::string, Decoded> decoded;
	// review pass 12 LOW: each decoded map is dropped after the last class that uses it (peak = the maps in use, not all of them)
	std::vector<std::string> bases((size_t)numClasses);
	std::map<std::string, Int> lastUse;
	for (Int c = 0; c < numClasses; ++c)
	{
		const WorldHeightMapAtlasClass& k = classes[c];
		if (k.texture == nullptr || k.widthInTiles <= 0 || k.position.x <= 0)
			continue;
		std::string base(k.texture);
		const size_t slash = base.find_last_of("\\/");
		if (slash != std::string::npos)
			base = base.substr(slash + 1);
		const size_t dot = base.find_last_of('.');
		if (dot != std::string::npos)
			base = base.substr(0, dot);
		std::transform(base.begin(), base.end(), base.begin(), [](char ch) { return (char)tolower((unsigned char)ch); });
		lastUse[base] = c;
		bases[(size_t)c] = std::move(base);
	}
	for (Int c = 0; c < numClasses; ++c)
	{
		const WorldHeightMapAtlasClass& k = classes[c];
		if (k.texture == nullptr || k.widthInTiles <= 0 || k.position.x <= 0)
			continue;
		const std::string& base = bases[(size_t)c];
		struct DropAfterLastUse
		{
			std::map<std::string, Decoded>& m; const std::string& b; bool last;
			~DropAfterLastUse() { if (last) m.erase(b); }
		} dropAfterLastUse{ decoded, base, lastUse[base] == c };
		auto dit = decoded.find(base);
		if (dit == decoded.end())
		{
			Decoded d;
			// <dir>\terrain\ first (a terrain TGA and a model's texture can share a base name), then <dir>
			const std::string path = std::string(s_nmDir.str()) + "\\terrain\\" + base + "_nrm.dds";
			const std::string path2 = std::string(s_nmDir.str()) + "\\" + base + "_nrm.dds";
			d.ok = !TheArchiveFileSystem->isRemasterModFile(("art\\terrain\\" + base + ".tga").c_str())
				&& (W3DRemaster_ReadNormalXY(path.c_str(), d.xy, d.w, d.h) || W3DRemaster_ReadNormalXY(path2.c_str(), d.xy, d.w, d.h));
			dit = decoded.insert(std::make_pair(base, std::move(d))).first;
		}
		if (!dit->second.ok)
		{
			++missing;
			continue;
		}
		const std::vector<unsigned char>& src = dit->second.xy;
		const UINT sw = dit->second.w, sh = dit->second.h;
		++found;
		// chunk 5a: the tile size and edge border as the colour atlas has them (scaled with the HD terrain atlas)
		const Int tileExtent = k.tileExtent > 0 ? k.tileExtent : TILE_PIXEL_EXTENT;
		const Int side = k.widthInTiles * tileExtent;
		const Int pad = k.border >= 0 ? k.border : 4;
		for (Int y = -pad; y < side + pad; ++y)
		{
			const Int ay = k.position.y + y;
			if (ay < 0 || ay >= (Int)H)
				continue;
			const Int cy = std::min(std::max(y, 0), side - 1);
			const Int imageRow = k.topLeftOrigin ? side - 1 - cy : cy;	// a top-down TGA's block is its image flipped
			for (Int x = -pad; x < side + pad; ++x)
			{
				const Int ax = k.position.x + x;
				if (ax < 0 || ax >= (Int)W)
					continue;
				const Int cx = std::min(std::max(x, 0), side - 1);
				// box filter of the source over this atlas pixel's footprint
				const UINT x0 = (UINT)((unsigned long long)cx * sw / side), x1 = std::max(x0 + 1, (UINT)((unsigned long long)(cx + 1) * sw / side));
				const UINT y0 = (UINT)((unsigned long long)imageRow * sh / side), y1 = std::max(y0 + 1, (UINT)((unsigned long long)(imageRow + 1) * sh / side));
				unsigned sumX = 0, sumY = 0, n = 0;
				for (UINT sy = y0; sy < y1 && sy < sh; ++sy)
					for (UINT sx = x0; sx < x1 && sx < sw; ++sx)
					{
						const unsigned char* p = &src[((size_t)sy * sw + sx) * 2];
						sumX += p[0];
						sumY += p[1];
						++n;
					}
				if (n == 0)
					continue;
				int nx = (int)((sumX + n / 2) / n), ny = (int)((sumY + n / 2) / n);
				if (k.topLeftOrigin)
					ny = 256 - ny > 255 ? 255 : 256 - ny;	// mirrored in v: the slope along v changes sign (128 stays 128)
				unsigned char* o = &atlasXY[((size_t)ay * W + ax) * 2];
				o[0] = (unsigned char)nx;
				o[1] = (unsigned char)ny;
			}
		}
	}
	if (found == 0)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: terrain normal atlas: none of %u terrain textures has a normal map in '%s'; the terrain uses the derived source",
			missing, s_nmDir.str());
		return;
	}
	// A8R8G8B8 with a full mip chain (each level a 2 x 2 box of the one above), X in red, Y in green
	IDirect3DDevice8* device = DX8Wrapper::_Get_D3D_Device8();
	IDirect3DTexture8* normal = nullptr;
	if (device == nullptr || FAILED(device->CreateTexture(W, H, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &normal)) || normal == nullptr)
		return;
	std::vector<unsigned char> level = atlasXY;
	UINT lw = W, lh = H;
	const UINT levels = normal->GetLevelCount();
	for (UINT l = 0; l < levels; ++l)
	{
		D3DLOCKED_RECT lr;
		if (FAILED(normal->LockRect(l, &lr, nullptr, 0)))
			break;
		for (UINT y = 0; y < lh; ++y)
		{
			DWORD* row = (DWORD*)((unsigned char*)lr.pBits + (size_t)y * lr.Pitch);
			for (UINT x = 0; x < lw; ++x)
			{
				const unsigned char* p = &level[((size_t)y * lw + x) * 2];
				row[x] = 0xFF0000FFu | ((DWORD)p[0] << 16) | ((DWORD)p[1] << 8);
			}
		}
		normal->UnlockRect(l);
		if (lw == 1 && lh == 1)
			break;
		const UINT nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
		std::vector<unsigned char> next((size_t)nw * nh * 2);
		for (UINT y = 0; y < nh; ++y)
			for (UINT x = 0; x < nw; ++x)
				for (int ch = 0; ch < 2; ++ch)
				{
					unsigned sum = 0, n = 0;
					for (UINT dy = 0; dy < 2; ++dy)
						for (UINT dx = 0; dx < 2; ++dx)
						{
							const UINT sx = std::min(x * 2 + dx, lw - 1), sy = std::min(y * 2 + dy, lh - 1);
							sum += level[((size_t)sy * lw + sx) * 2 + ch];
							++n;
						}
					next[((size_t)y * nw + x) * 2 + ch] = (unsigned char)((sum + n / 2) / n);
				}
		level.swap(next);
		lw = nw;
		lh = nh;
	}
	if (s_rendererExt->SetCompanionTextures(d3d, normal))
	{
		s_rendererExt->DropTextureCpuCopy(normal);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: terrain normal atlas %ux%u linked (%u terrain textures with a normal map from '%s', %u without: flat)",
			W, H, found, s_nmDir.str(), missing);
	}
	normal->Release();	// the atlas references it now
}

/// F7 chunk 3b: the roads and 3-way blend tiles bracket their draws with this (DX8Wrapper_NormalMapTerrainClassHook)
static void W3DRemaster_NormalMapTerrainClass(unsigned cls)
{
	if (s_rendererExt)
		s_rendererExt->SetNormalMapTerrainClass(cls);
}

static void W3DRemaster_ApplyNormalMaps()
{
	s_nmOn = false;
	s_nmTerrain = false;
	s_nmSpecular = false;
	W3DAssetManager_RecolorHook = nullptr;
	DX8Wrapper_NormalMapTerrainClassHook = nullptr;
	WorldHeightMap_TerrainAtlasHook = nullptr;
	W3DRemaster_ReleaseNormalMapCache();
	bool enabled = TheGlobalData->m_remasterNormalMaps == 1;
	const char* source = "RemasterNormalMaps";
	const AsciiString& name = TheGlobalData->m_remasterNormalMapsSwitch;
	if (!name.isEmpty())
	{
		source = "-remasterNormalMaps";
		if (name.compareNoCase("on") == 0 || name.compareNoCase("yes") == 0)
			enabled = true;
		else if (name.compareNoCase("off") == 0 || name.compareNoCase("no") == 0)
			enabled = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterNormalMaps '%s' (known: on, off); ignored", name.str());
	}
	if (!enabled)
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 18u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterNormalMaps (%s) needs the native renderer's extension (version 18); off", source);
		return;
	}
	Real strength = TheGlobalData->m_remasterNormalMapStrengthKey;
	if (!(strength >= 0.0f && strength <= 2.0f))
		strength = 1.0f;
	if (!TheGlobalData->m_remasterNormalMapStrength.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterNormalMapStrength, 0.0f, 2.0f, false, strength))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterNormalMapStrength '%s' is out of range (0..2); ignored", TheGlobalData->m_remasterNormalMapStrength.str());
	RemasterNormalMapSettings settings = {};
	settings.size = sizeof(settings);
	settings.enabled = 1;
	settings.source = REMASTER_NM_SOURCE_DERIVED;
	settings.strength = (float)strength;
	settings.derivedScale = 8.0f;
	settings.flipY = TheGlobalData->m_remasterNormalMapFlipY ? 1u : 0u;
	s_nmDir = TheGlobalData->m_remasterNormalMapDir;
	// The installed normal maps: GameData\RemasterHD\Normals (<texture>_nrm.dds / _rgh.dds, terrain\<tile>_nrm.dds), the
	// same layout as -remasterNormalMapDir, used when that switch is not given and no -remasterNormalMapTest is (so the
	// flat / bumps / derived test runs stay as they were). "-remasterNormalMapDir none" turns it off.
	bool installedNormals = false;
	if (s_nmDir.compareNoCase("none") == 0)
		s_nmDir.clear();
	else if (s_nmDir.isEmpty() && TheGlobalData->m_remasterNormalMapTest.isEmpty())
	{
		const DWORD attributes = GetFileAttributesA("RemasterHD\\Normals");
		if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
		{
			s_nmDir = "RemasterHD\\Normals";
			installedNormals = true;
		}
	}
	s_nmExists.clear();
	settings.companions = s_nmDir.isEmpty() ? 0u : 1u;
	// F7 chunk 3: the terrain (RemasterNormalMapTerrain, default On; -remasterNormalMapTerrain on|off)
	bool terrain = TheGlobalData->m_remasterNormalMapTerrain != 0;
	const AsciiString& terrainSwitch = TheGlobalData->m_remasterNormalMapTerrainSwitch;
	if (!terrainSwitch.isEmpty())
	{
		if (terrainSwitch.compareNoCase("on") == 0 || terrainSwitch.compareNoCase("yes") == 0)
			terrain = true;
		else if (terrainSwitch.compareNoCase("off") == 0 || terrainSwitch.compareNoCase("no") == 0)
			terrain = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterNormalMapTerrain '%s' (known: on, off); ignored", terrainSwitch.str());
	}
	settings.terrain = terrain ? 1u : 0u;
	// F7 chunk 4: the sun's highlights from <texture>_rgh.dds (RemasterNormalMapSpecular 0..1, default 0; -remasterNormalMapSpecular)
	Real specular = TheGlobalData->m_remasterNormalMapSpecularKey;
	if (!(specular >= 0.0f && specular <= 1.0f))
		specular = 0.0f;
	if (!TheGlobalData->m_remasterNormalMapSpecular.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterNormalMapSpecular, 0.0f, 1.0f, false, specular))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterNormalMapSpecular '%s' is out of range (0..1); ignored", TheGlobalData->m_remasterNormalMapSpecular.str());
	settings.specular = (float)specular;
	const AsciiString& test = TheGlobalData->m_remasterNormalMapTest;
	if (!test.isEmpty())
	{
		if (test.compareNoCase("flat") == 0)
			settings.source = REMASTER_NM_SOURCE_FLAT;
		else if (test.compareNoCase("bumps") == 0)
			settings.source = REMASTER_NM_SOURCE_BUMPS;
		else if (test.compareNoCase("derived") == 0)
			settings.source = REMASTER_NM_SOURCE_DERIVED;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterNormalMapTest '%s' (known: flat, bumps, derived); ignored", test.str());
	}
	const AsciiString& scale = TheGlobalData->m_remasterNormalMapScale;
	if (!scale.isEmpty())
	{
		Real s = 0.0f;
		if (W3DRemaster_ParseReal(scale, 0.0f, 64.0f, false, s))
			settings.derivedScale = (float)s;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterNormalMapScale '%s' is out of range (0..64); ignored", scale.str());
	}
	if (!s_rendererExt->SetNormalMapSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the normal map settings were refused; off");
		return;
	}
	s_nmOn = true;
	s_nmTerrain = terrain;
	s_nmSpecular = specular > 0.0f && !s_nmDir.isEmpty();	// F7 chunk 4: link <texture>_rgh.dds too
	if (terrain)
		DX8Wrapper_NormalMapTerrainClassHook = W3DRemaster_NormalMapTerrainClass;	// 3b: roads and 3-way blend tiles
	if (terrain)
		WorldHeightMap_TerrainAtlasHook = W3DRemaster_TerrainAtlasMade;	// 3c: the terrain's normal atlas from our own HD output (5a: and the tile size)
	if (!s_nmDir.isEmpty())
	{
		// The loader's hook links them (set here as well when the CPU copies are kept: it then only links)
		DX8Wrapper_TextureLoadedHook = W3DRemaster_TextureLoaded;
		W3DAssetManager_RecolorHook = W3DRemaster_LinkRecoloredNormalMap;	// house-colour copies get their source texture's normal map (cached)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: normal maps: <texture>_nrm.dds files are linked from '%s' (%s; textures without one use the %s source)",
			s_nmDir.str(), installedNormals ? "the installed normal maps" : "testing aid", settings.source == REMASTER_NM_SOURCE_DERIVED ? "derived" : "test");
	}
	static const char* const sources[3] = { "flat (testing aid: the classic picture through the new shaders)", "derived from each texture", "bumps (testing aid)" };
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: normal maps (%s): %s, strength %g, height scale %g, specular %g%s; lit, textured, opaque models%s (water, "
		"effects and the UI stay classic); the shell map behind the menus gets it too", source, sources[settings.source], (double)strength,
		(double)settings.derivedScale, (double)settings.specular, settings.flipY ? ", green flipped (testing aid)" : "",
		terrain ? " and the terrain with its roads and blend tiles (RemasterNormalMapTerrain = On)" : " only (RemasterNormalMapTerrain = Off)");
}
#endif

#if RTS_REMASTER_D3D11
// F8 (water, docs\plans\F8-water.md, chunk 2): RemasterWater = Off (default) | On / -remasterWater on|off. The game marks its
// standing-water and river draws (W3DWater.cpp, through DX8Wrapper_WaterDrawHook) and arms each scene's frame at the TERRAIN
// pass's begin when the map has water; the native renderer shades the marked draws with depth colour, ripples, refraction, a
// sky reflection and a sun glint. The hook is set only while the feature is on, so with it off nothing new runs. The shell map
// behind the menus gets it too. Needs the extension version 19 (else off, one line).
static bool s_waterOn = false;	///< the renderer accepted the water settings
static bool s_waterFixedTime = false;	///< chunk 3b: -remasterWaterTime (testing aid)
static float s_waterFixedClock = 0.0f;	///< the water clock it gives (the renderer's seconds / 16)

static void W3DRemaster_WaterDrawHook(unsigned kind, float clock, unsigned long shade)
{
	if (s_rendererExt != nullptr)
		s_rendererExt->SetWaterDraw(kind, s_waterFixedTime ? s_waterFixedClock : clock, (DWORD)shade);
}

/// chunk 3c: the marked water draws the renderer shaded so far (FeatherWater stops after its first layer only if it was shaded)
static unsigned W3DRemaster_WaterShadedCount()
{
	return s_rendererExt != nullptr ? (unsigned)s_rendererExt->WaterDrawsShaded() : 0u;
}

static void W3DRemaster_ApplyWater()
{
	s_waterOn = false;
	s_waterFixedTime = false;
	DX8Wrapper_WaterDrawHook = nullptr;
	DX8Wrapper_WaterShadedCount = nullptr;
	DX8Wrapper_WaterArmed = false;
	UINT enabled = TheGlobalData->m_remasterWater == 1 ? 1u : 0u;
	const char* source = "RemasterWater";
	const AsciiString& name = TheGlobalData->m_remasterWaterSwitch;
	if (!name.isEmpty())
	{
		source = "-remasterWater";
		if (name.compareNoCase("on") == 0 || name.compareNoCase("yes") == 0 || name.compareNoCase("enhanced") == 0)
			enabled = 1;
		else if (name.compareNoCase("off") == 0 || name.compareNoCase("no") == 0 || name.compareNoCase("classic") == 0)
			enabled = 0;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterWater '%s' (known: on, off); ignored", name.str());
	}
	if (!enabled)
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 19u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterWater (%s) needs the native renderer's extension (version 19); off", source);
		return;
	}
	Real clarity = TheGlobalData->m_remasterWaterClarityKey;
	Real waves = TheGlobalData->m_remasterWaterWavesKey;
	Real reflection = TheGlobalData->m_remasterWaterReflectionKey;
	if (!(clarity >= 0.0f && clarity <= 2.0f))
		clarity = 1.0f;
	if (!(waves >= 0.0f && waves <= 2.0f))
		waves = 1.0f;
	if (!(reflection >= 0.0f && reflection <= 2.0f))
		reflection = 1.0f;
	if (!TheGlobalData->m_remasterWaterClarity.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterWaterClarity, 0.0f, 2.0f, false, clarity))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterWaterClarity '%s' is out of range (0..2); ignored", TheGlobalData->m_remasterWaterClarity.str());
	if (!TheGlobalData->m_remasterWaterWaves.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterWaterWaves, 0.0f, 2.0f, false, waves))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterWaterWaves '%s' is out of range (0..2); ignored", TheGlobalData->m_remasterWaterWaves.str());
	if (!TheGlobalData->m_remasterWaterReflection.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterWaterReflection, 0.0f, 2.0f, false, reflection))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterWaterReflectionStrength '%s' is out of range (0..2); ignored",
			TheGlobalData->m_remasterWaterReflection.str());
	UINT parts = REMASTER_WATER_PART_ALL;
	const AsciiString& partList = TheGlobalData->m_remasterWaterParts;
	if (!partList.isEmpty())
	{
		parts = 0;
		char buf[256];
		strncpy(buf, partList.str(), sizeof(buf) - 1);
		buf[sizeof(buf) - 1] = '\0';
		for (char* tok = strtok(buf, ",;+ "); tok != nullptr; tok = strtok(nullptr, ",;+ "))
		{
			if (stricmp(tok, "depth") == 0)
				parts |= REMASTER_WATER_PART_DEPTH;
			else if (stricmp(tok, "refraction") == 0)
				parts |= REMASTER_WATER_PART_REFRACTION;
			else if (stricmp(tok, "reflection") == 0)
				parts |= REMASTER_WATER_PART_REFLECTION;
			else if (stricmp(tok, "specular") == 0)
				parts |= REMASTER_WATER_PART_SPECULAR;
			else if (stricmp(tok, "sparkles") == 0)
				parts |= REMASTER_WATER_PART_SPARKLES;
			else if (stricmp(tok, "foam") == 0)
				parts |= REMASTER_WATER_PART_FOAM;
			else if (stricmp(tok, "shadow") == 0)
				parts |= REMASTER_WATER_PART_SHADOW;
			else if (stricmp(tok, "shorewaves") == 0)
				parts |= REMASTER_WATER_PART_SHOREWAVES;
			else if (stricmp(tok, "refract2") == 0)
				parts |= REMASTER_WATER_PART_REFRACT2;
			else if (stricmp(tok, "all") == 0)
				parts |= REMASTER_WATER_PART_ALL;
			else if (stricmp(tok, "none") != 0)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterWaterParts part '%s' (known: depth, refraction, reflection, specular, sparkles, foam, shadow, all, none); ignored", tok);
		}
	}
	// RemasterShoreWaves = On / -remasterShoreWaves on|off: the extra part "shorewaves" (small waves rolling onto the shores;
	// off unless switched on; with -remasterWaterParts only when the list names it)
	{
		Bool shoreWaves = TheGlobalData->m_remasterShoreWaves != 0;
		const AsciiString& shoreName = TheGlobalData->m_remasterShoreWavesSwitch;
		if (!shoreName.isEmpty())
		{
			if (shoreName.compareNoCase("on") == 0 || shoreName.compareNoCase("yes") == 0 || shoreName.compare("1") == 0)
				shoreWaves = TRUE;
			else if (shoreName.compareNoCase("off") == 0 || shoreName.compareNoCase("no") == 0 || shoreName.compare("0") == 0)
				shoreWaves = FALSE;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterShoreWaves '%s' (known: on, off); the Options.ini value is used", shoreName.str());
		}
		if (shoreWaves && partList.isEmpty())
			parts |= REMASTER_WATER_PART_SHOREWAVES;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterShoreWaves: %s", (parts & REMASTER_WATER_PART_SHOREWAVES) ? "on (waves roll onto the shores of standing water)" : "off");
	}
	// RemasterWaterRefraction = On / -remasterWaterRefraction on|off: the extra part "refract2" (what is seen through the water
	// wobbles with the waves; off unless switched on; with -remasterWaterParts only when the list names it)
	{
		Bool refraction = TheGlobalData->m_remasterWaterRefraction != 0;
		const AsciiString& refractionName = TheGlobalData->m_remasterWaterRefractionSwitch;
		if (!refractionName.isEmpty())
		{
			if (refractionName.compareNoCase("on") == 0 || refractionName.compareNoCase("yes") == 0 || refractionName.compare("1") == 0)
				refraction = TRUE;
			else if (refractionName.compareNoCase("off") == 0 || refractionName.compareNoCase("no") == 0 || refractionName.compare("0") == 0)
				refraction = FALSE;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterWaterRefraction '%s' (known: on, off); the Options.ini value is used", refractionName.str());
		}
		if (refraction && partList.isEmpty())
			parts |= REMASTER_WATER_PART_REFRACT2;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterRefraction: %s", (parts & REMASTER_WATER_PART_REFRACT2) ? "on (the bed and things under the water wobble with the waves)" : "off");
	}
	// chunk 3: the foam, the reflection's kind and the quality
	Real foam = TheGlobalData->m_remasterWaterFoamKey;
	if (!(foam >= 0.0f && foam <= 2.0f))
		foam = 1.0f;
	if (!TheGlobalData->m_remasterWaterFoam.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterWaterFoam, 0.0f, 2.0f, false, foam))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterWaterFoam '%s' is out of range (0..2); ignored", TheGlobalData->m_remasterWaterFoam.str());
	UINT reflectionMode = TheGlobalData->m_remasterWaterReflectionModeKey >= 0 && TheGlobalData->m_remasterWaterReflectionModeKey <= 2
		? (UINT)TheGlobalData->m_remasterWaterReflectionModeKey : (UINT)REMASTER_WATER_REFLECTION_SCREEN;
	const AsciiString& modeName = TheGlobalData->m_remasterWaterReflectionMode;
	if (!modeName.isEmpty())
	{
		if (modeName.compareNoCase("off") == 0 || modeName.compareNoCase("sky") == 0)
			reflectionMode = REMASTER_WATER_REFLECTION_SKY;
		else if (modeName.compareNoCase("screen") == 0)
			reflectionMode = REMASTER_WATER_REFLECTION_SCREEN;
		else if (modeName.compareNoCase("planar") == 0)
			reflectionMode = REMASTER_WATER_REFLECTION_PLANAR;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterWaterReflection '%s' (known: off, screen, planar); ignored", modeName.str());
	}
	UINT quality = TheGlobalData->m_remasterWaterQualityKey == 0 ? 0u : 1u;
	const AsciiString& qualityName = TheGlobalData->m_remasterWaterQuality;
	if (!qualityName.isEmpty())
	{
		if (qualityName.compareNoCase("medium") == 0)
			quality = 0;
		else if (qualityName.compareNoCase("high") == 0)
			quality = 1;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterWaterQuality '%s' (known: medium, high); ignored", qualityName.str());
	}
	RemasterWaterSettings settings = {};
	settings.size = sizeof(settings);
	settings.enabled = 1;
	settings.reflectionStrength = (float)reflection;
	settings.clarity = (float)clarity;
	settings.waves = (float)waves;
	settings.parts = parts;
	settings.foam = (float)foam;
	settings.reflection = reflectionMode;
	settings.quality = quality;
	if (!s_rendererExt->SetWaterSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the water settings were refused; off");
		return;
	}
	s_waterOn = true;
	DX8Wrapper_WaterDrawHook = W3DRemaster_WaterDrawHook;
	DX8Wrapper_WaterShadedCount = W3DRemaster_WaterShadedCount;
	// chunk 3b: -remasterWaterTime <seconds> fixes the new water's own phase (boards; the classic texture still follows the game)
	if (!TheGlobalData->m_remasterWaterTime.isEmpty())
	{
		Real seconds = 0.0f;
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterWaterTime, 0.0f, 4096.0f, false, seconds))
		{
			s_waterFixedTime = true;
			s_waterFixedClock = (float)seconds / 16.0f;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the new water's phase is fixed at %g s (-remasterWaterTime, testing aid)", (double)seconds);
		}
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterWaterTime '%s' is out of range (0..4096); ignored", TheGlobalData->m_remasterWaterTime.str());
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: water (%s): clarity %g, waves %g, reflection %g (%s), foam %g, quality %s, parts 0x%X; the "
		"water grid and water tracks stay classic; the shell map behind the menus gets it too", source, (double)clarity, (double)waves, (double)reflection,
		reflectionMode == REMASTER_WATER_REFLECTION_SKY ? "sky" : (reflectionMode == REMASTER_WATER_REFLECTION_PLANAR ? "planar = screen" : "screen"),
		(double)foam, quality ? "high" : "medium", parts);
}

/// F8 chunk 3: whether a water area's box (its points' xy, their heights from 60 below to 20 above) meets the camera's frustum.
/// A few hundred comparisons for a map's water polygons (no allocation).
static bool W3DRemaster_WaterInView(const CameraClass& camera)
{
	for (PolygonTrigger* trigger = PolygonTrigger::getFirstPolygonTrigger(); trigger != nullptr; trigger = trigger->getNext())
	{
		const Int count = trigger->getNumPoints();
		if (!trigger->isWaterArea() || count <= 2)
			continue;
		const ICoord3D* p = trigger->getPoint(0);
		Int minX = p->x, maxX = p->x, minY = p->y, maxY = p->y, minZ = p->z, maxZ = p->z;
		for (Int i = 1; i < count; ++i)
		{
			p = trigger->getPoint(i);
			minX = p->x < minX ? p->x : minX;
			maxX = p->x > maxX ? p->x : maxX;
			minY = p->y < minY ? p->y : minY;
			maxY = p->y > maxY ? p->y : maxY;
			minZ = p->z < minZ ? p->z : minZ;
			maxZ = p->z > maxZ ? p->z : maxZ;
		}
		AABoxClass box;
		box.Init_Min_Max(Vector3((float)minX, (float)minY, (float)minZ - 60.0f), Vector3((float)maxX, (float)maxY, (float)maxZ + 20.0f));
		if (!camera.Cull_Box(box))
			return true;
	}
	return false;
}

/// RemasterWaterRainRipples: the rain's strength on the water for this frame: 0 unless the switch is on AND RemasterRain is
/// raining on this map (W3DRemasterRain_Active: a pure function of the map's name and the rain option). The rain has one
/// strength today, so 1 while it rains. Drawing only: read from options, never from or by the game logic.
static float W3DRemaster_WaterRainStrength()
{
	static int s_mode = -1;	// the resolved switch (-1 = not read yet)
	static int s_logged = -1;	// the last state logged (0 dry, 1 rain)
	if (s_mode < 0)
	{
		s_mode = TheGlobalData->m_remasterWaterRainRipples ? 1 : 0;
		const AsciiString& sw = TheGlobalData->m_remasterWaterRainRipplesSwitch;
		if (!sw.isEmpty())
		{
			if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0 || sw.compareNoCase("no") == 0)
				s_mode = 0;
			else if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("yes") == 0)
				s_mode = 1;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterRainRipples: unknown -remasterWaterRainRipples '%s' (known: on, off); the Options.ini value is used", sw.str());
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterRainRipples: %s", s_mode ? "on" : "off");
	}
	if (s_mode == 0)
		return 0.0f;
	const int raining = W3DRemasterRain_Active() ? 1 : 0;
	if (raining != s_logged)
	{
		s_logged = raining;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterRainRipples: %s", raining ? "it rains on this map: rings and splashes on the water" : "no rain on this map: the water is unchanged");
	}
	return raining ? 1.0f : 0.0f;
}

/// RemasterWaterCaustics: the strength (0..1) of the sunlight patterns on the bed of shallow water for this frame: 0 unless
/// the switch is on; full in daylight and clear weather, dim at night (moonlight: 0.12), in the rain (x 0.25: an overcast
/// sky has no sharp sunbeams), on snowy maps (x 0.4) and under the cloud shadows option (down to x 0.6). The sun's own
/// colour and height are applied by the shader. Drawing only: read from options and the map's time of day / weather,
/// never by the game logic.
static float W3DRemaster_WaterCausticsStrength()
{
	static int s_mode = -1;	// the resolved switch (-1 = not read yet)
	static int s_logged = -1;	// the last strength logged (in 1/255)
	if (s_mode < 0)
	{
		s_mode = TheGlobalData->m_remasterWaterCaustics ? 1 : 0;
		const AsciiString& sw = TheGlobalData->m_remasterWaterCausticsSwitch;
		if (!sw.isEmpty())
		{
			if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0 || sw.compareNoCase("no") == 0)
				s_mode = 0;
			else if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("yes") == 0)
				s_mode = 1;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterCaustics: unknown -remasterWaterCaustics '%s' (known: on, off); the Options.ini value is used", sw.str());
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterCaustics: %s", s_mode ? "on" : "off");
	}
	if (s_mode == 0)
		return 0.0f;
	const bool night = TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT;
	const bool raining = W3DRemasterRain_Active();
	const bool snowy = TheGlobalData->m_weather == WEATHER_SNOWY;
	float strength = night ? 0.12f : 1.0f;
	if (raining)
		strength *= 0.25f;
	else if (snowy)
		strength *= 0.4f;
	strength *= 1.0f - 0.4f * (s_lookCloudStrength >= 0.0f && s_lookCloudStrength <= 1.0f ? s_lookCloudStrength : 0.0f);
	const int level = (int)(strength * 255.0f + 0.5f);
	if (level != s_logged)
	{
		s_logged = level;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWaterCaustics: light patterns on the bed of shallow water at strength %.2f (%s%s%s%s)", (double)strength,
			night ? "night" : "day", raining ? ", rain" : "", (!raining && snowy) ? ", snow" : "", s_lookCloudStrength > 0.0f ? ", cloud shadows" : "");
	}
	return strength;
}

static float W3DRemaster_Clamp(float v, float lo, float hi)
{
	return v >= lo ? (v <= hi ? v : hi) : lo;	// NaN: lo
}

/// Water bed (extension version 31): the map's smoothed standing-water depth and distance to the shore, made once per map from
/// the height map and the standing water areas (read only) and handed to the renderer for the water's colour. The maps' shallow
/// sea floors are flat terraces 0.625 units apart (8-bit heights), so the depth under each pixel steps; smoothed over about 40
/// world units where the floor is flat (and over about one cell on steep shores, which look as before) the colour is one smooth
/// gradient from the beach to open water. Drawing only: nothing the logic reads changes, no random numbers.
static bool s_waterBedDirty = true;	///< a map was loaded since the bed was made (W3DRemasterFeatures_Prepare)
static const void* s_waterBedMap = nullptr;	///< the height map the bed was made from
static double s_waterBedLevels = 0.0;	///< the standing water areas' heights it was made with (W3DRemaster_WaterBedLevels)
static unsigned s_waterBedTime = 0;	///< timeGetTime() when it was made

/// A sum of the standing water areas' point heights (and counts): it changes when a script raises or lowers a water area
/// (TerrainLogic::setWaterHeight / changeWaterHeightOverTime move the polygon's points), so the bed is made again for the new level.
static double W3DRemaster_WaterBedLevels()
{
	double sum = 0.0;
	Int index = 0;
	for (PolygonTrigger* trigger = PolygonTrigger::getFirstPolygonTrigger(); trigger != nullptr; trigger = trigger->getNext())
	{
		const Int count = trigger->getNumPoints();
		if (!trigger->isWaterArea() || trigger->isRiver() || count <= 2)
			continue;
		++index;
		for (Int i = 0; i < count; ++i)
			sum += (double)trigger->getPoint(i)->z * (double)index + 0.001 * (double)index;
	}
	return sum;
}

static void W3DRemaster_WaterBedBlur(std::vector<float>& v, Int w, Int h, const std::vector<float>& kernel)
{
	const Int r = (Int)kernel.size() / 2;
	std::vector<float> tmp((size_t)w * h);
	for (Int y = 0; y < h; ++y)
		for (Int x = 0; x < w; ++x)
		{
			float sum = 0.0f;
			for (Int k = -r; k <= r; ++k)
			{
				const Int xx = x + k < 0 ? 0 : (x + k >= w ? w - 1 : x + k);
				sum += kernel[(size_t)(k + r)] * v[(size_t)y * w + xx];
			}
			tmp[(size_t)y * w + x] = sum;
		}
	for (Int y = 0; y < h; ++y)
		for (Int x = 0; x < w; ++x)
		{
			float sum = 0.0f;
			for (Int k = -r; k <= r; ++k)
			{
				const Int yy = y + k < 0 ? 0 : (y + k >= h ? h - 1 : y + k);
				sum += kernel[(size_t)(k + r)] * tmp[(size_t)yy * w + x];
			}
			v[(size_t)y * w + x] = sum;
		}
}

static std::vector<float> W3DRemaster_WaterBedKernel(float sigma)
{
	const Int r = (Int)ceilf(sigma * 3.0f);
	std::vector<float> k((size_t)(2 * r + 1));
	float sum = 0.0f;
	for (Int i = -r; i <= r; ++i)
	{
		k[(size_t)(i + r)] = expf(-0.5f * (float)(i * i) / (sigma * sigma));
		sum += k[(size_t)(i + r)];
	}
	for (float& f : k)
		f /= sum;
	return k;
}

static void W3DRemaster_WaterBedUpdate()
{
	if (s_rendererExt == nullptr || s_rendererExt->Version() < 31u)
		return;
	WorldHeightMap* map = TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->getMap() : nullptr;
	if (map == nullptr)
		return;
	const double levels = W3DRemaster_WaterBedLevels();
	const unsigned now = timeGetTime();
	if (!s_waterBedDirty && map == s_waterBedMap)
	{
		// a script moved a water area's level: made again, at most once a second while the level is changing over time
		if (levels == s_waterBedLevels || now - s_waterBedTime < 1000u)
			return;
	}
	s_waterBedDirty = false;
	s_waterBedMap = map;
	s_waterBedLevels = levels;
	s_waterBedTime = now;
	const Int w = map->getXExtent(), h = map->getYExtent();
	if (w < 2 || h < 2 || w > 2048 || h > 2048)
	{
		s_rendererExt->SetWaterBed(nullptr);
		return;
	}
	const Int border = map->getBorderSizeInline();
	const size_t n = (size_t)w * h;
	// the depth of standing water at each height map vertex (the deepest of the areas it is in; 0 on land and outside them)
	std::vector<float> depth(n, 0.0f);
	Int areas = 0;
	for (PolygonTrigger* trigger = PolygonTrigger::getFirstPolygonTrigger(); trigger != nullptr; trigger = trigger->getNext())
	{
		const Int count = trigger->getNumPoints();
		if (!trigger->isWaterArea() || trigger->isRiver() || count <= 2)
			continue;
		++areas;
		float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f, z = 0.0f;
		for (Int i = 0; i < count; ++i)
		{
			const ICoord3D* p = trigger->getPoint(i);
			minX = (float)p->x < minX ? (float)p->x : minX;
			maxX = (float)p->x > maxX ? (float)p->x : maxX;
			minY = (float)p->y < minY ? (float)p->y : minY;
			maxY = (float)p->y > maxY ? (float)p->y : maxY;
			z += (float)p->z;
		}
		z /= (float)count;
		const Int x0 = std::max<Int>(0, (Int)floorf(minX / MAP_XY_FACTOR) + border), x1 = std::min<Int>(w - 1, (Int)ceilf(maxX / MAP_XY_FACTOR) + border);
		const Int y0 = std::max<Int>(0, (Int)floorf(minY / MAP_XY_FACTOR) + border), y1 = std::min<Int>(h - 1, (Int)ceilf(maxY / MAP_XY_FACTOR) + border);
		for (Int y = y0; y <= y1; ++y)
		{
			const float wy = (float)(y - border) * MAP_XY_FACTOR;
			for (Int x = x0; x <= x1; ++x)
			{
				const float wx = (float)(x - border) * MAP_XY_FACTOR;
				bool inside = false;	// even-odd rule
				for (Int i = 0, j = count - 1; i < count; j = i++)
				{
					const ICoord3D* a = trigger->getPoint(i);
					const ICoord3D* b = trigger->getPoint(j);
					if (((float)a->y > wy) != ((float)b->y > wy)
						&& wx < (float)(b->x - a->x) * (wy - (float)a->y) / (float)(b->y - a->y) + (float)a->x)
						inside = !inside;
				}
				if (!inside)
					continue;
				const float d = z - (float)map->getHeight(x, y) * MAP_HEIGHT_SCALE;
				float& out = depth[(size_t)y * w + x];
				out = d > out ? d : out;
			}
		}
	}
	if (areas == 0)
	{
		s_rendererExt->SetWaterBed(nullptr);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Remaster water bed: no standing water on this map");
		return;
	}
	// the distance to the nearest vertex not under water (two-pass chamfer, world units); the grid's edge is not a shore
	const float big = 1e6f, side = MAP_XY_FACTOR, diag = MAP_XY_FACTOR * 1.41421356f;
	std::vector<float> dist(n);
	for (size_t i = 0; i < n; ++i)
		dist[i] = depth[i] > 0.0f ? big : 0.0f;
	for (Int y = 0; y < h; ++y)
		for (Int x = 0; x < w; ++x)
		{
			float& d = dist[(size_t)y * w + x];
			if (x > 0) d = std::min(d, dist[(size_t)y * w + x - 1] + side);
			if (y > 0)
			{
				d = std::min(d, dist[(size_t)(y - 1) * w + x] + side);
				if (x > 0) d = std::min(d, dist[(size_t)(y - 1) * w + x - 1] + diag);
				if (x < w - 1) d = std::min(d, dist[(size_t)(y - 1) * w + x + 1] + diag);
			}
		}
	for (Int y = h - 1; y >= 0; --y)
		for (Int x = w - 1; x >= 0; --x)
		{
			float& d = dist[(size_t)y * w + x];
			if (x < w - 1) d = std::min(d, dist[(size_t)y * w + x + 1] + side);
			if (y < h - 1)
			{
				d = std::min(d, dist[(size_t)(y + 1) * w + x] + side);
				if (x < w - 1) d = std::min(d, dist[(size_t)(y + 1) * w + x + 1] + diag);
				if (x > 0) d = std::min(d, dist[(size_t)(y + 1) * w + x - 1] + diag);
			}
		}
	for (float& d : dist)
		d = d > 5000.0f ? 5000.0f : d;	// a map with no shore at all
	W3DRemaster_WaterBedBlur(dist, w, h, W3DRemaster_WaterBedKernel(2.0f));
	// the depth smoothed widely (sigma 40 world units) and lightly (about one cell); the wide one where the floor is flat or
	// stepped, the light one where it falls steeply (its slope over 0.02 .. 0.06 units per unit)
	std::vector<float> wide = depth, light = depth;
	W3DRemaster_WaterBedBlur(wide, w, h, W3DRemaster_WaterBedKernel(4.0f));
	W3DRemaster_WaterBedBlur(light, w, h, W3DRemaster_WaterBedKernel(0.7f));
	std::vector<float> texels(n * 2);
	Int steep = 0;
	for (Int y = 0; y < h; ++y)
		for (Int x = 0; x < w; ++x)
		{
			const size_t i = (size_t)y * w + x;
			const float gx = (wide[(size_t)y * w + std::min(x + 1, w - 1)] - wide[(size_t)y * w + std::max(x - 1, 0)]) / (2.0f * MAP_XY_FACTOR);
			const float gy = (wide[(size_t)std::min(y + 1, h - 1) * w + x] - wide[(size_t)std::max(y - 1, 0) * w + x]) / (2.0f * MAP_XY_FACTOR);
			const float g = sqrtf(gx * gx + gy * gy);
			float t = (g - 0.02f) / 0.04f;
			t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
			t = t * t * (3.0f - 2.0f * t);
			steep += t > 0.5f && depth[i] > 0.0f ? 1 : 0;
			const float v = wide[i] + (light[i] - wide[i]) * t;
			texels[i * 2] = v > 0.0f ? v : 0.0f;
			texels[i * 2 + 1] = dist[i] > 0.0f ? dist[i] : 0.0f;
		}
	RemasterWaterBed bed = {};
	bed.size = sizeof(bed);
	bed.width = (UINT)w;
	bed.height = (UINT)h;
	bed.texels = texels.data();
	bed.origin[0] = -(float)border * MAP_XY_FACTOR;
	bed.origin[1] = -(float)border * MAP_XY_FACTOR;
	bed.texelsPerUnit = 1.0f / MAP_XY_FACTOR;
	const BOOL ok = s_rendererExt->SetWaterBed(&bed);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Remaster water bed: %dx%d, %d standing water area(s), %d steep-shore cells%s", w, h, areas, steep, ok ? "" : " (refused)");
}

/// Terrain normals (extension version 32): the height map's smooth vertex normals, made as the classic terrain lighting makes them
/// (HeightMapRenderObjClass::updateVB: central differences over two cells) and handed to the renderer, whose sun shadow receivers
/// shade terrain pixels by them instead of each triangle's own slope. Drawing only: the height map is read, nothing the logic
/// reads changes, no random numbers.
static const void* s_terrainNormalsMap = nullptr;	///< the height map the normals were made from
static unsigned s_terrainNormalsSum = 0;	///< a sum of its heights (made again when a height changes)
static unsigned s_terrainNormalsTime = 0;	///< timeGetTime() of the last check

static void W3DRemaster_TerrainNormalsUpdate()
{
	if (s_rendererExt == nullptr || s_rendererExt->Version() < 32u)
		return;
	WorldHeightMap* map = TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->getMap() : nullptr;
	if (map == nullptr)
		return;
	const unsigned now = timeGetTime();
	if (map == s_terrainNormalsMap && now - s_terrainNormalsTime < 1000u)
		return;
	s_terrainNormalsTime = now;
	const Int w = map->getXExtent(), h = map->getYExtent();
	if (w < 2 || h < 2 || w > 2048 || h > 2048)
	{
		if (s_terrainNormalsMap != nullptr)
			s_rendererExt->SetTerrainNormals(nullptr);
		s_terrainNormalsMap = nullptr;
		return;
	}
	const UnsignedByte* data = map->getDataPtr();
	unsigned sum = 2166136261u;
	for (Int i = 0; i < w * h; ++i)
		sum = (sum ^ data[i]) * 16777619u;
	if (map == s_terrainNormalsMap && sum == s_terrainNormalsSum)
		return;
	s_terrainNormalsMap = map;
	s_terrainNormalsSum = sum;
	std::vector<float> texels((size_t)w * h * 3);
	std::vector<float> heights((size_t)w * h);	// version 33: the terrain's soft shadows
	for (size_t i = 0; i < heights.size(); ++i)
		heights[i] = MAP_HEIGHT_SCALE * (float)data[i];
	for (Int y = 0; y < h; ++y)
	{
		const Int y0 = y > 0 ? y - 1 : 0, y1 = y < h - 1 ? y + 1 : h - 1;
		for (Int x = 0; x < w; ++x)
		{
			const Int x0 = x > 0 ? x - 1 : 0, x1 = x < w - 1 ? x + 1 : w - 1;
			// cross((2F, 0, dzx), (0, 2F, dzy)) = (-2F dzx, -2F dzy, 4F^2)
			const float dzx = MAP_HEIGHT_SCALE * ((float)data[(size_t)y * w + x1] - (float)data[(size_t)y * w + x0]);
			const float dzy = MAP_HEIGHT_SCALE * ((float)data[(size_t)y1 * w + x] - (float)data[(size_t)y0 * w + x]);
			float nx = -2.0f * MAP_XY_FACTOR * dzx, ny = -2.0f * MAP_XY_FACTOR * dzy, nz = 4.0f * MAP_XY_FACTOR * MAP_XY_FACTOR;
			const float len = sqrtf(nx * nx + ny * ny + nz * nz);
			float* t = &texels[((size_t)y * w + x) * 3];
			t[0] = nx / len;
			t[1] = ny / len;
			t[2] = nz / len;
		}
	}
	RemasterTerrainNormals normals = {};
	normals.size = sizeof(normals);
	normals.width = (UINT)w;
	normals.height = (UINT)h;
	normals.texels = texels.data();
	const Int border = map->getBorderSizeInline();
	normals.origin[0] = -(float)border * MAP_XY_FACTOR;
	normals.origin[1] = -(float)border * MAP_XY_FACTOR;
	normals.texelsPerUnit = 1.0f / MAP_XY_FACTOR;
	if (s_rendererExt->Version() >= 33u)
		normals.heights = heights.data();
	else
		normals.size = (UINT)offsetof(RemasterTerrainNormals, heights);
	const BOOL ok = s_rendererExt->SetTerrainNormals(&normals);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Remaster terrain normals: %dx%d for the sun shadows' terrain slope%s", w, h, ok ? "" : " (refused)");
}

/// F8: arms this scene's water at the TERRAIN pass's begin (the frame's light and the map's water settings). Chunk 3: only
/// the default scene pass, and only when a water area is in the camera's view.
static void W3DRemaster_DayNightAdjustLight(float ambient[3], float diffuse[3]);	// dncore track, below
static void W3DRemaster_ArmWater(const CameraClass& camera, bool sceneAllows)
{
	DX8Wrapper_WaterArmed = false;
	if (!s_waterOn || s_rendererExt == nullptr || !sceneAllows || RemasterAutoTrim::noWater(s_trimLevel) || !W3DRemaster_WaterInView(camera))
		return;	// (perffix: RemasterAutoTrim level 7+ draws the classic water)
	W3DRemaster_WaterBedUpdate();	// version 31: once per map
	RemasterWaterFrame frame = {};
	frame.size = sizeof(frame);
	const Coord3D& d = TheGlobalData->m_terrainLightPos[0];
	const float len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
	if (len > 1e-4f)
	{
		frame.sunDirection[0] = d.x / len;
		frame.sunDirection[1] = d.y / len;
		frame.sunDirection[2] = d.z / len;
	}
	else
		frame.sunDirection[2] = -1.0f;
	const RGBColor& sun = TheGlobalData->m_terrainDiffuse[0];
	const RGBColor& ambient = TheGlobalData->m_terrainAmbient[0];
	frame.sunColor[0] = W3DRemaster_Clamp(sun.red, 0.0f, 2.0f);
	frame.sunColor[1] = W3DRemaster_Clamp(sun.green, 0.0f, 2.0f);
	frame.sunColor[2] = W3DRemaster_Clamp(sun.blue, 0.0f, 2.0f);
	frame.ambient[0] = W3DRemaster_Clamp(ambient.red, 0.0f, 2.0f);
	frame.ambient[1] = W3DRemaster_Clamp(ambient.green, 0.0f, 2.0f);
	frame.ambient[2] = W3DRemaster_Clamp(ambient.blue, 0.0f, 2.0f);
	// dncore track: the water is drawn after the world's day / night multiply, so it takes the light of the hour itself (its sun turns
	// with the cycle's); the map's own light while the cycle is off
	W3DRemaster_DayNightAdjustLight(frame.ambient, frame.sunColor);
	if (W3DRemaster_DayNightActive())
	{
		const float towards[3] = { -frame.sunDirection[0], -frame.sunDirection[1], -frame.sunDirection[2] };
		float now[3];
		W3DRemaster_DayNightSunTowards(towards, now);
		for (int k = 0; k < 3; ++k)
			frame.sunDirection[k] = -now[k];
	}
	frame.shoreDepth = W3DRemaster_Clamp(TheWaterTransparency->m_transparentWaterDepth, 0.0f, 1000.0f);
	frame.minOpacity = W3DRemaster_Clamp(TheWaterTransparency->m_minWaterOpacity, 0.0f, 1.0f);
	frame.additive = TheWaterTransparency->m_additiveBlend ? 1u : 0u;
	const Int feather = TheGlobalData->m_featherWater;
	frame.featherLayers = feather > 0 ? (UINT)(feather < 5 ? feather : 5) : 0u;
	frame.rain = W3DRemaster_WaterRainStrength();	// RemasterWaterRainRipples (0 = none)
	frame.caustics = W3DRemaster_WaterCausticsStrength();	// RemasterWaterCaustics (0 = none)
	DX8Wrapper_WaterArmed = s_rendererExt->SetWaterFrame(&frame) != FALSE;
	// chunk 3b: the time of day's sky plane (the classic reflected cloud layer) for the reflection where nothing is found on screen
	TextureClass* skyTexture = nullptr;
	Real texelsPerUnit = 0.0f, uPerMs = 0.0f, vPerMs = 0.0f;
	UnsignedInt mean = 0;
	if (DX8Wrapper_WaterArmed && TheWaterRenderObj != nullptr && TheWaterRenderObj->getRemasterSky(skyTexture, texelsPerUnit, uPerMs, vPerMs, mean)
		&& skyTexture->Peek_D3D_Base_Texture() != nullptr && texelsPerUnit > 0.0f && texelsPerUnit <= 1.0f)
	{
		RemasterWaterSky sky = {};
		sky.size = sizeof(sky);
		sky.texture = skyTexture->Peek_D3D_Base_Texture();
		sky.texelsPerUnit = texelsPerUnit;
		sky.scroll[0] = W3DRemaster_Clamp(uPerMs * texelsPerUnit * 1000.0f, -10.0f, 10.0f);
		sky.scroll[1] = W3DRemaster_Clamp(vPerMs * texelsPerUnit * 1000.0f, -10.0f, 10.0f);
		sky.height = 400.0f;
		sky.tint[0] = (float)((mean >> 16) & 0xFF) / 255.0f;
		sky.tint[1] = (float)((mean >> 8) & 0xFF) / 255.0f;
		sky.tint[2] = (float)(mean & 0xFF) / 255.0f;
		float dnMul[3];
		W3DRemaster_DayNightMultiply(dnMul);	// dncore track: the reflected sky darkens with the hour (1,1,1 while off)
		for (int k = 0; k < 3; ++k)
			sky.tint[k] = W3DRemaster_Clamp(sky.tint[k] * dnMul[k], 0.0f, 1.0f);
		s_rendererExt->SetWaterSky(&sky);
	}
}
#endif

#if RTS_REMASTER_D3D11
// F9 (temporal anti-aliasing, docs\plans\F9-TAA.md): RemasterTAA = Off (default) | On / -remasterTAA on|off,
// RemasterTaaStability / -remasterTaaStability 0..1 (default 0.5), RemasterTaaSharpen / -remasterTaaSharpen 0..1 (default 0.25);
// testing aids -remasterTaaJitter off|8|16, -remasterTaaClip variance|aabb|off, -remasterTaaHistory catmull|bilinear,
// -remasterTaaMotion camera|rigid|full, -remasterTaaReference <n>, -remasterTaaPoint opaque|scene and -remasterTaaWithPostAA. The game arms each scene's TERRAIN pass; the native renderer jitters the opaque world and blends it with
// the previous frames at TRANSLUCENT's begin, so effects, health bars, text and the UI are never touched. The shell map behind
// the menus gets it too. Needs the extension version 20 (else off, one line).
static bool s_taaOn = false;	///< the renderer accepted the TAA settings
static bool s_taaFrameArmed = false;	///< this scene's SetTaaFrame was accepted (from the Terrain pass's begin to Translucent's)
static bool s_taaPointScene = false;	///< chunk 4 boards: -remasterTaaPoint scene was accepted (TAA runs at WorldSceneDone, so the hook is needed)
static unsigned s_taaCameraCuts = 0;	///< chunk 3f: DX8Wrapper_CameraCuts at the last armed frame

/// F9 chunk 3: the mesh renderer's hook (installed while TAA is on): names the mesh whose draws follow, so a moving one gets its
/// own motion. Reads only what the renderer reads already (the mesh, its model, its flags).
static void W3DRemaster_TaaMeshHook(MeshClass* mesh)
{
	if (!s_taaFrameArmed || s_rendererExt == nullptr)
		return;
	if (mesh == nullptr)
	{
		s_rendererExt->SetTaaObject(nullptr);
		return;
	}
	MeshModelClass* model = mesh->Peek_Model();
	if (model == nullptr)
	{
		s_rendererExt->SetTaaObject(nullptr);
		return;
	}
	RemasterTaaObject object = {};
	object.size = sizeof(object);
	if (model->Get_Flag(MeshModelClass::SKIN))
		object.kind = REMASTER_TAA_OBJECT_SKIN;
	else if (model->Get_Flag(MeshModelClass::ALIGNED) || model->Get_Flag(MeshModelClass::ORIENTED))
		object.kind = REMASTER_TAA_OBJECT_FACING;
	else
		object.kind = REMASTER_TAA_OBJECT_RIGID;
	object.id = (unsigned long long)(uintptr_t)mesh;
	object.model = (unsigned long long)(uintptr_t)model;
	object.vertexCount = (UINT)model->Get_Vertex_Count();
	object.baseVertex = object.kind == REMASTER_TAA_OBJECT_SKIN ? (UINT)mesh->Get_Base_Vertex_Offset() : 0u;
	s_rendererExt->SetTaaObject(&object);
}


// ---------------------------------------------------------------------------------------------------
// fog track: RemasterFog (Options.ini, 0..1, default 0 = off) / -remasterFog <0..1>. A natural distance haze and a low height haze,
// tinted by the map's own light (night maps dark blue, deserts warm dust, winter pale), drawn by the native renderer over the
// complete 3D scene from its depth (one term for terrain, water, objects, particles and the sky). The play area round the camera's
// look-at point stays clear; the haze never reaches 1. Draw only: nothing the logic reads changes. The shell map gets it too.
static bool s_fogOn = false;
static Real s_fogStrength = 0.0f;
static bool s_skyOn = false;	///< sky track: RemasterSkyDome is on and the renderer can draw it
static bool s_skyArmedPass = false;	///< sky track: this scene's sky was accepted (the fog then leaves the untouched pixels to it)
static unsigned int s_skyLogged = 0;
static const void* s_skyGroundMap = nullptr;	///< sky track: the map whose ground colour is cached
static float s_skyGroundExtent[4] = {};
static float s_skyGroundTex[3] = {};	///< the average unlit colour of the ground near the play area's edges (0 = unknown)

/// sky track: the average colour of the map's ground along the inside of the play area's edges (unlit texture colours, read only
/// through the terrain visual the radar also reads), once per map
static void W3DRemaster_SkyMapGround(const void* map, const float lo[2], const float hi[2])
{
	if (map == s_skyGroundMap && s_skyGroundExtent[0] == lo[0] && s_skyGroundExtent[1] == lo[1] && s_skyGroundExtent[2] == hi[0] && s_skyGroundExtent[3] == hi[1])
		return;
	s_skyGroundMap = map;
	s_skyGroundExtent[0] = lo[0]; s_skyGroundExtent[1] = lo[1]; s_skyGroundExtent[2] = hi[0]; s_skyGroundExtent[3] = hi[1];
	s_skyGroundTex[0] = s_skyGroundTex[1] = s_skyGroundTex[2] = 0.0f;
	if (TheTerrainVisual == nullptr)
		return;
	double sum[3] = { 0.0, 0.0, 0.0 };
	int n = 0;
	const int steps = 48;
	for (int ring = 0; ring < 3; ++ring)
	{
		const float in = 30.0f + 120.0f * (float)ring;	// three rings just inside the edges
		const float x0 = lo[0] + in, y0 = lo[1] + in, x1 = hi[0] - in, y1 = hi[1] - in;
		if (!(x1 > x0 && y1 > y0))
			break;
		for (int i = 0; i < steps; ++i)
		{
			const float t = ((float)i + 0.5f) / (float)steps;
			const float pts[4][2] = { { x0 + (x1 - x0) * t, y0 }, { x0 + (x1 - x0) * t, y1 }, { x0, y0 + (y1 - y0) * t }, { x1, y0 + (y1 - y0) * t } };
			for (int e = 0; e < 4; ++e)
			{
				RGBColor c;
				c.red = c.green = c.blue = 0.0f;
				TheTerrainVisual->getTerrainColorAt(pts[e][0], pts[e][1], &c);
				if (!(c.red >= 0.0f && c.red <= 1.0f && c.green >= 0.0f && c.green <= 1.0f && c.blue >= 0.0f && c.blue <= 1.0f))
					continue;
				if (c.red + c.green + c.blue < 0.02f)
					continue;	// no texture there
				sum[0] += c.red; sum[1] += c.green; sum[2] += c.blue;
				++n;
			}
		}
	}
	if (n > 16)
		for (int k = 0; k < 3; ++k)
			s_skyGroundTex[k] = (float)(sum[k] / n);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyDome: the map's ground near its edges %.2f %.2f %.2f (%d samples)", (double)s_skyGroundTex[0],
		(double)s_skyGroundTex[1], (double)s_skyGroundTex[2], n);
}

/// The level changed: the renderer gets the shadow map size and edges, the occlusion quality and (perffix, level 5+) the world
/// without its render scale (they take effect at the next armed frame / World pass); the haze, the rotor wash, the occlusion's,
/// the water's and TAA's arming read s_trimLevel themselves.
static void W3DRemaster_AutoTrimApply(int level)
{
	s_trimLevel = level;
	if (!s_rendererExt)
		return;
	if (s_trimAoValid)
	{
		RemasterAoSettings ao = s_trimAoBase;
		if (RemasterAutoTrim::aoLow(level))
			ao.quality = (UINT)REMASTER_AO_LOW;
		if (ao.quality != s_trimAoSent && s_rendererExt->SetAoSettings(&ao))
			s_trimAoSent = ao.quality;
	}
	if (s_trimShadowValid)
	{
		RemasterShadowSettings shadow = s_trimShadowBase;
		shadow.mapSize = RemasterAutoTrim::shadowMapSize(s_trimShadowBase.mapSize, level);
		if (RemasterAutoTrim::simpleShadowEdges(level))
			shadow.edges = 1u;	// perffix: Low's simple edges (with MSAA ~10 ms a frame on an integrated GPU at 720p)
		if ((shadow.mapSize != s_trimShadowSent || shadow.edges != s_trimShadowEdgesSent) && s_rendererExt->SetShadowSettings(&shadow))
		{
			s_trimShadowSent = shadow.mapSize;
			s_trimShadowEdgesSent = shadow.edges;
		}
	}
	if (s_trimWorldValid)
	{
		// perffix: the render scale (1.5 in Remastered: about half the GPU time of a weak GPU) goes at level 5; the renderer makes
		// the world's targets again at the next World pass. The curve the WorldSceneDone hook resends keeps the same scale.
		const bool unscaled = RemasterAutoTrim::noRenderScale(level);
		if (unscaled != s_trimWorldUnscaled)
		{
			RemasterWorldSettings world = s_trimWorldBase;
			if (s_f3On)
				world.tonemap = s_f3Current;
			if (unscaled)
				world.renderScale = world.lodBias = world.sharpen = 0.0f;
			if (s_rendererExt->SetWorldSettings(&world))
			{
				s_trimWorldUnscaled = unscaled;
				if (s_f3On)
				{
					s_f3Settings.renderScale = world.renderScale;
					s_f3Settings.lodBias = world.lodBias;
					s_f3Settings.sharpen = world.sharpen;
				}
			}
		}
	}
}

static void W3DRemaster_ApplyAutoTrim()
{
	s_trimOn = s_trimLog = s_trimForced = false;
	s_trimLevel = 0;
	s_taaTrimSkipped = false;
	s_trimLast.QuadPart = 0;
	s_trimFrames = 0;
	for (int i = 0; i <= RemasterAutoTrim::MAX_LEVEL; ++i)
		s_trimLevelSeconds[i] = 0.0;
	bool on = TheGlobalData->m_remasterAutoTrim != 0;
	const AsciiString& sw = TheGlobalData->m_remasterAutoTrimSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			on = true;
		else if (sw.compareNoCase("log") == 0)
			on = s_trimLog = true;
		else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			on = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: unknown -remasterAutoTrim '%s' (known: on, off, log); ignored", sw.str());
	}
	UINT forced = 0;
	if (!TheGlobalData->m_remasterAutoTrimForce.isEmpty())
	{
		if (W3DRemaster_ParseUInt(TheGlobalData->m_remasterAutoTrimForce, 0u, (UINT)RemasterAutoTrim::MAX_LEVEL, forced))
			s_trimForced = true;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: -remasterAutoTrimForce '%s' is not 0..%d; ignored", TheGlobalData->m_remasterAutoTrimForce.str(),
				(int)RemasterAutoTrim::MAX_LEVEL);
	}
	if (!on && !s_trimForced)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: off");
		return;
	}
	if (!s_rendererExt)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: needs the native renderer; off");
		return;
	}
	Real target = 0.0f;
	if (!TheGlobalData->m_remasterAutoTrimTarget.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterAutoTrimTarget, 10.0f, 100000.0f, false, target))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: -remasterAutoTrimTarget '%s' is not 10..100000; the default is used", TheGlobalData->m_remasterAutoTrimTarget.str());
		target = 0.0f;
	}
	const Int cap = TheGlobalData->m_remasterMaxFPS;
	s_trim.reset((float)target, cap > 0 ? (float)cap : 0.0f);
	s_trimOn = true;
	if (s_trimForced)
	{
		W3DRemaster_AutoTrimApply((int)forced);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: level %d all the time (-remasterAutoTrimForce, testing aid): %s", (int)forced, RemasterAutoTrim::levelText((int)forced));
		return;
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: on (below %.1f fps for %g s = one step of visual extras less, up to %d steps; above %.1f fps for %g s = one step back, "
		"longer when a step back did not hold; a frame over %g s is a hitch and not counted unless it is under %g x the smoothed frame or the %dth in a "
		"row, never over %g s; menus, pauses and fast-forward are not counted; drawing only)", (double)s_trim.targetFps,
		(double)RemasterAutoTrim::TRIM_SECONDS, (int)RemasterAutoTrim::MAX_LEVEL, (double)s_trim.restoreFps, (double)RemasterAutoTrim::RESTORE_SECONDS,
		(double)RemasterAutoTrim::HITCH_SECONDS, (double)RemasterAutoTrim::HITCH_EMA_FACTOR, RemasterAutoTrim::HITCH_RUN, (double)RemasterAutoTrim::STALL_SECONDS);
}

static void W3DRemaster_AutoTrimSummary()
{
	if (!s_trimOn || s_trimForced)
		return;
	char secs[160] = "";
	for (int i = 0, used = 0; i <= RemasterAutoTrim::MAX_LEVEL && used >= 0 && used < (int)sizeof(secs); ++i)
		used += snprintf(secs + used, sizeof(secs) - used, i ? " / %.1f" : "%.1f", s_trimLevelSeconds[i]);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: summary: %u frames watched, %d steps down, %d steps back; seconds at level 0..%d: %s",
		s_trimFrames, s_trim.trims, s_trim.restores, (int)RemasterAutoTrim::MAX_LEVEL, secs);
}

static void W3DRemaster_ApplyFog()
{
	s_fogOn = false;
	Real strength = TheGlobalData->m_remasterFogKey;
	if (!(strength >= 0.0f && strength <= 1.0f))
		strength = 0.0f;
	const char* source = "RemasterFog";
	if (!TheGlobalData->m_remasterFog.isEmpty())
	{
		Real v = 0.0f;
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterFog, 0.0f, 1.0f, false, v))
		{
			strength = v;
			source = "-remasterFog";
		}
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterFog '%s' is not 0..1; ignored", TheGlobalData->m_remasterFog.str());
	}
	if (!(strength > 0.0f))
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 23u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterFog (%s) needs the native renderer's extension (version 23); off", source);
		return;
	}
	s_fogOn = true;
	s_fogStrength = strength;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: fog (%s) strength %g: distance and low height haze tinted by the map's light, the play area round "
		"the look-at point clear; the shell map behind the menus gets it too", source, (double)strength);
}

/// Each scene's TERRAIN begin: this WORLD pass's haze (the camera's look-at point and the map's light of the moment, read only)
static void W3DRemaster_ArmFog()
{
	if (TheTacticalView == nullptr)
		return;
	float ambient[3], diffuse[3];
	const RGBColor& a = TheGlobalData->m_terrainAmbient[0];
	const RGBColor& d = TheGlobalData->m_terrainDiffuse[0];
	ambient[0] = a.red;
	ambient[1] = a.green;
	ambient[2] = a.blue;
	diffuse[0] = d.red;
	diffuse[1] = d.green;
	diffuse[2] = d.blue;
	W3DRemaster_DayNightAdjustLight(ambient, diffuse);	// dncore track: the haze takes the light of the hour
	W3DRemasterFogShape shape;
	W3DRemaster_FogShape((float)s_fogStrength, ambient, diffuse, shape);
	RemasterFogFrame f = {};
	f.size = sizeof(f);
	const Coord3D& pos = TheTacticalView->getPosition();
	f.lookAt[0] = pos.x;
	f.lookAt[1] = pos.y;
	f.lookAt[2] = TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->getHeightMapHeight(pos.x, pos.y, nullptr) : pos.z;
	for (int k = 0; k < 3; ++k)
	{
		f.color[k] = shape.color[k];
		if (!(f.lookAt[k] >= -1e6f && f.lookAt[k] <= 1e6f))
			return;
	}
	f.clearScale = shape.clearScale;
	f.fullScale = shape.fullScale;
	f.distanceMax = shape.distanceMax;
	f.heightMax = shape.heightMax;
	f.heightRange = shape.heightRange;
	f.skyAmount = s_skyArmedPass ? 0.0f : shape.skyAmount;	// sky track: a drawn sky carries its own haze band
	s_rendererExt->SetFogFrame(&f);
}

// ---------------------------------------------------------------------------------------------------
// dncore track: RemasterDayNight (Options.ini, Off when missing) / -remasterDayNight on|off|log. During a match the DRAWN light moves
// through dawn, day, dusk and night from the map's own time of day, on a render-side clock (W3DRemasterDayNight.cpp). Each scene's
// TERRAIN begin gives the renderer the world's multiply (applied at OPAQUE's end, before the sky, water, particles and the UI); the
// sky, the haze and the shadow map's sun follow the same clock. Draw only: nothing the logic reads changes.
static bool s_dnOn = false;
static void W3DRemaster_ApplyDayNight()
{
	s_dnOn = false;
	if (!W3DRemaster_DayNightOn())
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 28u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDayNight: needs the native renderer's extension (version 28); off");
		return;
	}
	s_dnOn = true;
}

/// dncore track: the map's light (ambient, sun) as the cycle has it now (the classic light while the cycle is off or not running)
static void W3DRemaster_DayNightAdjustLight(float ambient[3], float diffuse[3])
{
	if (!s_dnOn || !W3DRemaster_DayNightActive())
		return;
	float m[3];
	W3DRemaster_DayNightMultiply(m);
	for (int k = 0; k < 3; ++k)
	{
		ambient[k] *= m[k];
		diffuse[k] *= m[k];
	}
}

/// dncore track: each scene's TERRAIN begin (before the sky and the haze): advance the clock and arm the world's light
static void W3DRemaster_ArmDayNight()
{
	W3DRemaster_DayNightTick();
	if (!W3DRemaster_DayNightActive())
		return;
	RemasterDayNightFrame f = {};
	f.size = sizeof(f);
	W3DRemaster_DayNightMultiply(f.multiply);
	if (f.multiply[0] == 1.0f && f.multiply[1] == 1.0f && f.multiply[2] == 1.0f)
		return;	// the map's own light: nothing to draw
	f.balance = W3DRemaster_DayNightBalance();	// dntune: warm (sand) maps' night reads blue-grey, desert dawn less orange
	s_rendererExt->SetDayNightFrame(&f);
}

// ---------------------------------------------------------------------------------------------------
// sky track: RemasterSkyDome (Options.ini, Off when missing) / -remasterSkyDome on|off. Where the view shows past the map (a tilted
// camera, the map's edges) the native renderer draws a sky matching the map's light, time of day and weather (our own computed
// clouds, a haze band running into the fog track's haze, far hills) and far land below the horizon, and the map's border strip fades
// into that land. Draw only: nothing the logic reads changes. The shell map included; not on maps that draw the game's own sky box.
static void W3DRemaster_ApplySky()
{
	s_skyOn = false;
	s_skyArmedPass = false;
	if (!RemasterSkyDome_On())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyDome: off");
		return;
	}
	if (!s_rendererExt || s_rendererExt->Version() < 25u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyDome: needs the native renderer's extension (version 25); off");
		return;
	}
	s_skyOn = true;
	s_skyLogged = 0;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyDome: on (a sky and far land where nothing of the map is drawn; the map's border strip fades into it)");
}

/// Each scene's TERRAIN begin (before the fog's frame): this WORLD pass's sky from the map's light of the moment (read only)
static void W3DRemaster_ArmSky()
{
	s_skyArmedPass = false;
	if (TheTacticalView == nullptr || TheGlobalData->m_drawSkyBox > 0.0f)
		return;
	float ambient[3], diffuse[3], travel[3];
	const RGBColor& a = TheGlobalData->m_terrainAmbient[0];
	const RGBColor& d = TheGlobalData->m_terrainDiffuse[0];
	const Coord3D& l = TheGlobalData->m_terrainLightPos[0];
	ambient[0] = a.red; ambient[1] = a.green; ambient[2] = a.blue;
	diffuse[0] = d.red; diffuse[1] = d.green; diffuse[2] = d.blue;
	travel[0] = l.x; travel[1] = l.y; travel[2] = l.z;
	W3DRemasterSkyTime time = W3DREMASTER_SKY_AFTERNOON;
	switch (TheGlobalData->m_timeOfDay)
	{
		case TIME_OF_DAY_MORNING: time = W3DREMASTER_SKY_MORNING; break;
		case TIME_OF_DAY_EVENING: time = W3DREMASTER_SKY_EVENING; break;
		case TIME_OF_DAY_NIGHT: time = W3DREMASTER_SKY_NIGHT; break;
		default: break;
	}
	const bool snowy = TheGlobalData->m_weather == WEATHER_SNOWY;
	W3DRemasterSkyShape shape;
	W3DRemaster_SkyShape(time, snowy, s_fogOn ? (float)s_fogStrength : 0.0f, ambient, diffuse, travel, shape);
	// dncore track: the cycle's hour (its light, its sun, a mix of the two nearest skies); the map's own sky while it is off
	if (s_dnOn && W3DRemaster_DayNightActive())
	{
		W3DRemaster_DayNightAdjustLight(ambient, diffuse);
		const float towards[3] = { -travel[0], -travel[1], -travel[2] };
		float now[3];
		W3DRemaster_DayNightSunTowards(towards, now);
		for (int k = 0; k < 3; ++k)
			travel[k] = -now[k];
		int first = 1, second = 1;
		float mix = 0.0f;
		W3DRemaster_DayNightSkyTimes(W3DRemaster_DayNightPhase(), first, second, mix);
		time = (W3DRemasterSkyTime)(mix < 0.5f ? first : second);
		W3DRemaster_SkyShape((W3DRemasterSkyTime)first, snowy, s_fogOn ? (float)s_fogStrength : 0.0f, ambient, diffuse, travel, shape);
		if (second != first && mix > 0.0f)
		{
			W3DRemasterSkyShape other;
			W3DRemaster_SkyShape((W3DRemasterSkyTime)second, snowy, s_fogOn ? (float)s_fogStrength : 0.0f, ambient, diffuse, travel, other);
			float* const a = &shape.zenith[0];
			const float* const b = &other.zenith[0];
			for (size_t n = 0; n < sizeof(W3DRemasterSkyShape) / sizeof(float); ++n)
				a[n] += (b[n] - a[n]) * mix;
		}
	}
	RemasterSkyFrame f = {};
	f.size = sizeof(f);
	for (int k = 0; k < 3; ++k)
	{
		f.zenith[k] = shape.zenith[k];
		f.horizon[k] = shape.horizon[k];
		f.haze[k] = shape.haze[k];
		f.ground[k] = shape.ground[k];
		f.cloudLit[k] = shape.cloudLit[k];
		f.cloudDark[k] = shape.cloudDark[k];
		f.glow[k] = shape.glow[k];
		f.sunDirection[k] = shape.sunDirection[k];
	}
	f.cloudCover = shape.cloudCover;
	f.cloudOpacity = shape.cloudOpacity;
	f.stars = shape.stars;
	f.hazeAmount = shape.hazeAmount;
	f.hills = shape.hills;
	f.landHazeDistance = shape.landHazeDistance;
	f.time = (float)((timeGetTime() / 10u) % 60000000u) * 0.01f;	// the clouds drift with the wall clock (drawing only)
	const Coord3D& pos = TheTacticalView->getPosition();
	f.groundHeight = TheTerrainRenderObject != nullptr ? TheTerrainRenderObject->getHeightMapHeight(pos.x, pos.y, nullptr) : pos.z;
	if (!(f.groundHeight >= -1e6f && f.groundHeight <= 1e6f))
		return;
	// the play area and the border strip round it (no edge fade when either is unknown)
	Real border = 0.0f;
	f.playMin[0] = f.playMin[1] = -1.0e6f;
	f.playMax[0] = f.playMax[1] = 1.0e6f;
	if (TheTerrainLogic != nullptr && TheTerrainRenderObject != nullptr && TheTerrainRenderObject->getMap() != nullptr)
	{
		Region3D extent;
		TheTerrainLogic->getExtent(&extent);
		if (extent.hi.x > extent.lo.x && extent.hi.y > extent.lo.y && extent.lo.x > -1.0e6f && extent.hi.x < 1.0e6f && extent.lo.y > -1.0e6f && extent.hi.y < 1.0e6f)
		{
			f.playMin[0] = extent.lo.x;
			f.playMin[1] = extent.lo.y;
			f.playMax[0] = extent.hi.x;
			f.playMax[1] = extent.hi.y;
			border = (Real)TheTerrainRenderObject->getMap()->getBorderSizeInline() * MAP_XY_FACTOR;
			// the far land in the map's own ground colour
			W3DRemaster_SkyMapGround(TheTerrainRenderObject->getMap(), f.playMin, f.playMax);
			W3DRemaster_SkyGroundFromMap(s_skyGroundTex, ambient, diffuse, travel, shape);
			for (int k = 0; k < 3; ++k)
				f.ground[k] = shape.ground[k];
		}
	}
	f.edgeWidth = W3DRemaster_SkyEdgeWidth((float)border);
	f.edgeMax = f.edgeWidth > 0.0f ? 1.0f : 0.0f; // Fully replace the outer black shroud at the terrain seam.
	s_skyArmedPass = s_rendererExt->SetSkyFrame(&f) ? true : false;
	if (s_skyLogged < 2u && s_skyArmedPass)
	{
		++s_skyLogged;
		static const char* const times[4] = { "morning", "afternoon", "evening", "night" };
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyDome: %s%s sky: zenith %.2f %.2f %.2f, horizon %.2f %.2f %.2f, haze %.2f %.2f %.2f, clouds %.2f, "
			"stars %.2f, sun towards %.2f %.2f %.2f; play area %.0f,%.0f..%.0f,%.0f, border %.0f, edge fade over %.0f", times[time], snowy ? " snow" : "",
			(double)f.zenith[0], (double)f.zenith[1], (double)f.zenith[2], (double)f.horizon[0], (double)f.horizon[1], (double)f.horizon[2], (double)f.haze[0],
			(double)f.haze[1], (double)f.haze[2], (double)f.cloudCover, (double)f.stars, (double)f.sunDirection[0], (double)f.sunDirection[1],
			(double)f.sunDirection[2], (double)f.playMin[0], (double)f.playMin[1], (double)f.playMax[0], (double)f.playMax[1], (double)border, (double)f.edgeWidth);
	}
}

// ---------------------------------------------------------------------------------------------------
// heat haze: RemasterHeatHaze (Options.ini, Off when missing) / -remasterHeatHaze on|off. The air shimmers over fires, burning
// wrecks, flame weapons, laser beams and missile / jet exhausts: the particle and laser drawing code note what they draw
// (W3DRemasterHeatHaze.cpp), and once per frame, when the view's 3D scene is complete, the native renderer bends the picture a
// little over those places (d3d8on11_haze.cpp; never the UI, which is drawn afterwards). Draw only: nothing the logic reads
// changes, no random numbers. The shell map behind the menus gets it too.
static Real s_hazeStrength = 1.0f;
static unsigned int s_hazeFrames = 0, s_hazeFramesWithSources = 0, s_hazeSourceSum = 0, s_hazeMostSources = 0;
static bool s_hazeLog = false;	///< -remasterHeatHaze log: the test jobs' extra lines
static unsigned int s_hazeLogBucket = 0;

// small visuals track (IRemasterD3D11Ext version 26): hemisphere sky / ground ambient (RemasterSkyAmbient) and alpha to coverage
// (RemasterAlphaToCoverage). Drawing only. Off (the default) = the renderer is not told anything and nothing changes.
bool RemasterSkyAmbient_On();	// GlobalData.cpp
bool RemasterTeamGlow_On();	// GlobalData.cpp
extern void (*W3DAssetManager_TeamGlowHook)(IDirect3DBaseTexture8* recolored, IDirect3DBaseTexture8* glow);	// W3DAssetManager.cpp

// RemasterTeamGlow (textures): each team copy of a ZHC* texture gets its glow map linked (W3DAssetManager.cpp makes it)
static void W3DRemaster_LinkTeamGlow(IDirect3DBaseTexture8* recolored, IDirect3DBaseTexture8* glow)
{
	if (s_rendererExt != nullptr && recolored != nullptr && glow != nullptr)
		s_rendererExt->SetCompanionTeamGlow(recolored, glow);
}
bool RemasterAlphaToCoverage_On();

static bool s_smallVisSky = false, s_smallVisCoverage = false;
static Real s_smallVisStrength = 1.0f;
static float s_smallVisSun[3] = { -1.0f, -1.0f, -1.0f };	///< the sun colour the renderer's tints were made from

/// Gives the renderer the two switches and the hemisphere tints made from this sun colour. Called at start-up (a white sun) and
/// again from each scene's TERRAIN begin when the map's sun colour is another one (a new map, a time-of-day change). Read only.
static void W3DRemaster_SendSmallVis(const float sun[3])
{
	RemasterSmallVisSettings settings = {};
	settings.size = sizeof(settings);
	settings.skyAmbient = s_smallVisSky ? 1u : 0u;
	settings.alphaToCoverage = s_smallVisCoverage ? 1u : 0u;
	W3DRemasterSkyAmbientMath::tints(sun, (float)s_smallVisStrength, settings.skyScale, settings.groundScale);
	s_smallVisSun[0] = sun[0];
	s_smallVisSun[1] = sun[1];
	s_smallVisSun[2] = sun[2];
	if (!s_rendererExt->SetSmallVisSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyAmbient / RemasterAlphaToCoverage: the settings were refused; off");
		s_smallVisSky = s_smallVisCoverage = false;
		return;
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyAmbient: %s (strength %g, sun colour %.2f %.2f %.2f: faces looking up get the ambient x %.2f %.2f %.2f, faces looking down x %.2f %.2f %.2f)",
		s_smallVisSky ? "on" : "off", (double)s_smallVisStrength, (double)sun[0], (double)sun[1], (double)sun[2],
		(double)settings.skyScale[0], (double)settings.skyScale[1], (double)settings.skyScale[2],
		(double)settings.groundScale[0], (double)settings.groundScale[1], (double)settings.groundScale[2]);
}

/// Each scene's TERRAIN begin: follow the map's sun colour (a few float compares; the renderer is told only when it changed)
static void W3DRemaster_SmallVisSceneBegin()
{
	const RGBColor& d = TheGlobalData->m_terrainDiffuse[0];
	const float sun[3] = { d.red, d.green, d.blue };
	if (sun[0] == s_smallVisSun[0] && sun[1] == s_smallVisSun[1] && sun[2] == s_smallVisSun[2])
		return;
	W3DRemaster_SendSmallVis(sun);
}

static void W3DRemaster_ApplySmallVis()
{
	s_smallVisSky = s_smallVisCoverage = false;
	// Team colour glow on the ZHC* textures: needs the glow maps of the extension (version 26); the HOUSECOLOR meshes' part
	// (W3DAssetManager.cpp, the material's own light) works without it
	W3DAssetManager_TeamGlowHook = nullptr;
	if (RemasterTeamGlow_On())
	{
		if (s_rendererExt != nullptr && s_rendererExt->Version() >= 26u)
			W3DAssetManager_TeamGlowHook = W3DRemaster_LinkTeamGlow;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTeamGlow: team-colour textures %s", W3DAssetManager_TeamGlowHook != nullptr ?
			"get glow maps (the renderer adds them to the lit picture)" : "unchanged (needs the native renderer's extension version 26)");
	}
	const bool sky = RemasterSkyAmbient_On();
	const bool coverage = RemasterAlphaToCoverage_On();
	if (!sky && !coverage)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyAmbient: off; RemasterAlphaToCoverage: off");
		return;
	}
	if (!s_rendererExt || s_rendererExt->Version() < 26u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyAmbient / RemasterAlphaToCoverage: need the native renderer's extension (version 26); off");
		return;
	}
	Real strength = 1.0f;
	if (!TheGlobalData->m_remasterSkyAmbientStrength.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterSkyAmbientStrength, 0.0f, 3.0f, false, strength))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkyAmbient: -remasterSkyAmbientStrength '%s' is not 0..3; ignored", TheGlobalData->m_remasterSkyAmbientStrength.str());
		strength = 1.0f;
	}
	// The designed look: each model's own ambient (which the game makes from the map's lighting) is split into light from the sky
	// (stronger, onto faces looking up) and light bounced off the ground (weaker, tinted by the map's sun, onto faces looking
	// down). The two average to exactly the classic ambient, so walls keep their brightness and nothing gets brighter overall.
	// The tints: W3DRemasterSkyAmbientMath::tints (W3DRemasterGroundParticlesMath.h).
	s_smallVisSky = sky;
	s_smallVisCoverage = coverage;
	s_smallVisStrength = strength;
	const float white[3] = { 1.0f, 1.0f, 1.0f };
	W3DRemaster_SendSmallVis(white);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAlphaToCoverage: %s (cut-out edges of fences and foliage get the multisampling's steps; needs anti-aliasing 2x or more)",
		s_smallVisCoverage ? "on" : "off");
}

static void W3DRemaster_ApplyHaze()
{
	s_hazeOn = false;
	s_hazeLog = false;
	W3DRemasterHeatHaze_Enable(false, false);
	if (!RemasterHeatHaze_On())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHeatHaze: off");
		return;
	}
	if (!s_rendererExt || s_rendererExt->Version() < 24u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHeatHaze: needs the native renderer's extension (version 24); off");
		return;
	}
	s_hazeStrength = 1.0f;
	if (!TheGlobalData->m_remasterHeatHazeStrength.isEmpty())
	{
		Real v = 1.0f;
		if (W3DRemaster_ParseReal(TheGlobalData->m_remasterHeatHazeStrength, 0.0f, 4.0f, false, v))
			s_hazeStrength = v;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHeatHaze: -remasterHeatHazeStrength '%s' is not 0..4; ignored", TheGlobalData->m_remasterHeatHazeStrength.str());
	}
	s_hazeOn = true;
	s_hazeFrames = s_hazeFramesWithSources = s_hazeSourceSum = s_hazeMostSources = 0;
	s_hazeLog = TheGlobalData->m_remasterHeatHazeSwitch.compareNoCase("log") == 0;
	s_hazeLogBucket = 0;
	W3DRemasterHeatHaze_Enable(true, s_hazeLog);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHeatHaze: on (strength %g; the air shimmers over fires, flame weapons, beams and exhausts on the screen, "
		"at most %d sources a frame, half-size mask; the shell map behind the menus gets it too)", (double)s_hazeStrength, (int)REMASTER_HAZE_MAX_SOURCES);
}

/// The view's 3D scene is complete: what the particle and laser drawing noted this frame goes to the renderer (and is forgotten)
static void W3DRemaster_HazeSubmit()
{
	static W3DRemasterHazeSource sources[REMASTER_HAZE_MAX_SOURCES];
	W3DRemasterHazeStats stats;
	float seconds = 0.0f;
	const bool paused = TheGameLogic != nullptr && TheGameLogic->isInGame() && TheGameLogic->isGamePaused();
	// testing aid (-remasterHeatHaze log): every 300 logic frames, where on the whole map the fires are (read before Take empties it)
	const unsigned int logicFrame = TheGameLogic != nullptr ? (unsigned int)TheGameLogic->getFrame() : 0u;
	bool logNow = false;
	char scanText[160];
	scanText[0] = 0;
	if (s_hazeLog && logicFrame / 300u != s_hazeLogBucket)
	{
		s_hazeLogBucket = logicFrame / 300u;
		logNow = true;
		W3DRemasterHeatHaze_ScanText(scanText, (int)sizeof(scanText));
	}
	int n = W3DRemasterHeatHaze_Take(sources, (int)REMASTER_HAZE_MAX_SOURCES, paused, &seconds, &stats);
	if (s_trimLevel >= 1)
		n = 0;	// RemasterAutoTrim: the frame rate is low, no shimmer for now (the sources were taken, so nothing piles up)
	else if (W3DRemasterShockwaves_On())
	{
		// RemasterShockwaves: the ring of bent air above each running shockwave ring, as round patches set side by side. The
		// fires come strongest first; while a ring runs the weakest ones beyond 32 make room for it.
		static float patches[6 * 32];
		const int room = (int)REMASTER_HAZE_MAX_SOURCES - (n < 32 ? n : 32);
		const int added = (int)W3DRemasterShockwaves_AirPatches(patches, room < 32 ? room : 32);
		if (added > 0)
		{
			if (n > (int)REMASTER_HAZE_MAX_SOURCES - added)
				n = (int)REMASTER_HAZE_MAX_SOURCES - added;
			for (int i = 0; i < added; ++i)
			{
				W3DRemasterHazeSource& s = sources[n++];
				s.x = patches[6 * i]; s.y = patches[6 * i + 1]; s.z = patches[6 * i + 2];
				s.radius = patches[6 * i + 3]; s.strength = patches[6 * i + 4]; s.rise = patches[6 * i + 5];
			}
		}
	}
	++s_hazeFrames;
	if (n > 0)
	{
		static RemasterHazeFrame f;
		memset(&f, 0, sizeof(f));
		f.size = sizeof(f);
		f.time = seconds;
		f.strength = (float)s_hazeStrength;
		UINT count = 0;
		for (int i = 0; i < n; ++i)
		{
			const W3DRemasterHazeSource& s = sources[i];
			if (!(s.x > -1e6f && s.x < 1e6f && s.y > -1e6f && s.y < 1e6f && s.z > -1e6f && s.z < 1e6f) || !(s.radius >= 0.5f && s.radius <= 500.0f)
				|| !(s.strength > 0.0f && s.strength <= 4.0f))
				continue;
			RemasterHazeSource& o = f.sources[count++];
			o.position[0] = s.x;
			o.position[1] = s.y;
			o.position[2] = s.z;
			o.radius = s.radius;
			o.strength = s.strength;
			o.rise = s.rise >= 0.0f && s.rise <= 2.0f ? s.rise : 0.0f;
		}
		f.count = count;
		// the camera's own world-to-view matrix (the device's view is stale here: particles are drawn with an identity view)
		CameraClass* const camera = TheTacticalView != nullptr ? static_cast<W3DView*>(TheTacticalView)->get3DCamera() : nullptr;
		if (camera == nullptr)
			count = 0;
		else
		{
			Matrix3D view;
			camera->Get_View_Matrix(&view);
			for (int r = 0; r < 3; ++r)
				for (int k = 0; k < 4; ++k)
					f.view[r * 4 + k] = view[r][k];
		}
		if (count > 0)
			s_rendererExt->SetHazeFrame(&f);
		++s_hazeFramesWithSources;
		s_hazeSourceSum += count;
		if (count > s_hazeMostSources)
			s_hazeMostSources = count;
	}
	if (logNow && scanText[0] != 0)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHeatHaze: scan f=%u on screen %d hot %s", logicFrame, n, scanText);
	// a release-log line every 1800 drawn frames in which something was hot (proof for the test jobs; nothing while idle;
	// perf: only with -remasterHeatHaze log)
	if (s_hazeLog && (s_hazeFrames % 1800u == 0u || logNow) && s_hazeFramesWithSources > 0)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterHeatHaze: %u drawn frames, %u with heat sources (mean %.1f, most %u); this frame %d sources "
			"(fire %d, flame %d, exhaust %d, beam %d) from %d hot particles (%d not counted), strongest %.2f at %.0f,%.0f, most heat from '%s', logic frame %u",
			s_hazeFrames, s_hazeFramesWithSources, (double)s_hazeSourceSum / (double)s_hazeFramesWithSources, s_hazeMostSources, n, stats.fire, stats.flame,
			stats.exhaust, stats.beam, stats.particles, stats.dropped, (double)stats.strongest, (double)stats.strongestX, (double)stats.strongestY,
			stats.topSystem != nullptr ? stats.topSystem : "",
			TheGameLogic != nullptr ? (unsigned)TheGameLogic->getFrame() : 0u);
	}
}

static void W3DRemaster_ApplyTaa()
{
	s_taaOn = false;
	s_taaFrameArmed = false;
	s_taaPointScene = false;
	DX8Wrapper_TaaMeshHook = nullptr;
	bool enabled = TheGlobalData->m_remasterTaa == 1;
	const char* source = "RemasterTAA";
	const AsciiString& name = TheGlobalData->m_remasterTaaSwitch;
	if (!name.isEmpty())
	{
		source = "-remasterTAA";
		if (name.compareNoCase("on") == 0 || name.compareNoCase("yes") == 0)
			enabled = true;
		else if (name.compareNoCase("off") == 0 || name.compareNoCase("no") == 0)
			enabled = false;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTAA '%s' (known: on, off); ignored", name.str());
	}
	if (!enabled)
		return;
	if (!s_rendererExt || s_rendererExt->Version() < 20u)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterTAA (%s) needs the native renderer's extension (version 20); off", source);
		return;
	}
	Real stability = TheGlobalData->m_remasterTaaStabilityKey;
	if (!(stability >= 0.0f && stability <= 1.0f))
		stability = 0.5f;
	if (!TheGlobalData->m_remasterTaaStability.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterTaaStability, 0.0f, 1.0f, false, stability))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterTaaStability '%s' is out of range (0..1); ignored", TheGlobalData->m_remasterTaaStability.str());
	Real sharpen = TheGlobalData->m_remasterTaaSharpenKey;
	if (!(sharpen >= 0.0f && sharpen <= 1.0f))
		sharpen = 0.25f;
	if (!TheGlobalData->m_remasterTaaSharpen.isEmpty() && !W3DRemaster_ParseReal(TheGlobalData->m_remasterTaaSharpen, 0.0f, 1.0f, false, sharpen))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterTaaSharpen '%s' is out of range (0..1); ignored", TheGlobalData->m_remasterTaaSharpen.str());
	RemasterTaaSettings settings = {};
	settings.size = sizeof(settings);
	settings.enabled = 1;
	settings.stability = (float)stability;
	settings.sharpen = (float)sharpen;
	settings.jitter = 8;
	settings.clip = REMASTER_TAA_CLIP_VARIANCE;
	settings.history = REMASTER_TAA_HISTORY_CATMULL;
	settings.clipWidth = 1.25f;
	// Testing aids
	const AsciiString& jitter = TheGlobalData->m_remasterTaaJitter;
	if (!jitter.isEmpty())
	{
		if (jitter.compareNoCase("off") == 0 || jitter.compareNoCase("0") == 0)
			settings.jitter = 0;
		else if (jitter.compareNoCase("8") == 0)
			settings.jitter = 8;
		else if (jitter.compareNoCase("16") == 0)
			settings.jitter = 16;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTaaJitter '%s' (known: off, 8, 16); ignored", jitter.str());
	}
	const AsciiString& clip = TheGlobalData->m_remasterTaaClip;
	if (!clip.isEmpty())
	{
		if (clip.compareNoCase("variance") == 0)
			settings.clip = REMASTER_TAA_CLIP_VARIANCE;
		else if (clip.compareNoCase("off") == 0)
			settings.clip = REMASTER_TAA_CLIP_OFF;
		else if (clip.compareNoCase("aabb") == 0)
			settings.clip = REMASTER_TAA_CLIP_AABB;	// chunk 4 boards
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTaaClip '%s' (known: variance, aabb, off); ignored", clip.str());
	}
	const AsciiString& history = TheGlobalData->m_remasterTaaHistory;
	if (!history.isEmpty())
	{
		if (history.compareNoCase("catmull") == 0)
			settings.history = REMASTER_TAA_HISTORY_CATMULL;
		else if (history.compareNoCase("bilinear") == 0)
			settings.history = REMASTER_TAA_HISTORY_BILINEAR;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTaaHistory '%s' (known: catmull, bilinear); ignored", history.str());
	}
	const AsciiString& motion = TheGlobalData->m_remasterTaaMotion;	// chunk 4 boards
	if (!motion.isEmpty())
	{
		if (motion.compareNoCase("full") == 0)
			settings.motion = REMASTER_TAA_MOTION_FULL;
		else if (motion.compareNoCase("camera") == 0)
			settings.motion = REMASTER_TAA_MOTION_CAMERA;
		else if (motion.compareNoCase("rigid") == 0)
			settings.motion = REMASTER_TAA_MOTION_RIGID;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTaaMotion '%s' (known: camera, rigid, full); ignored", motion.str());
	}
	const AsciiString& reference = TheGlobalData->m_remasterTaaReference;	// chunk 4 boards
	if (!reference.isEmpty())
	{
		char* end = nullptr;
		const long n = strtol(reference.str(), &end, 10);
		if (end != nullptr && *end == 0 && n >= 2 && n <= 256)
			settings.reference = (UINT)n;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterTaaReference '%s' is out of range (2..256); ignored", reference.str());
	}
	const AsciiString& point = TheGlobalData->m_remasterTaaPoint;	// chunk 4 boards (approach B)
	if (!point.isEmpty())
	{
		if (point.compareNoCase("opaque") == 0)
			settings.point = REMASTER_TAA_POINT_OPAQUE;
		else if (point.compareNoCase("scene") == 0)
			settings.point = REMASTER_TAA_POINT_SCENE;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTaaPoint '%s' (known: opaque, scene); ignored", point.str());
	}
	settings.withPostAA = TheGlobalData->m_remasterTaaWithPostAA ? 1u : 0u;
	const AsciiString& debug = TheGlobalData->m_remasterTaaDebug;	// chunk 3: testing aid
	if (!debug.isEmpty())
	{
		if (debug.compareNoCase("velocity") == 0)
			settings.debugView = REMASTER_TAA_DEBUG_VELOCITY;
		else if (debug.compareNoCase("age") == 0)
			settings.debugView = REMASTER_TAA_DEBUG_AGE;
		else if (debug.compareNoCase("reactive") == 0)
			settings.debugView = REMASTER_TAA_DEBUG_REACTIVE;	// chunk 3f
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterTaaDebug '%s' (known: velocity, age, reactive); ignored", debug.str());
	}
	if (!s_rendererExt->SetTaaSettings(&settings))
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the TAA settings were refused; off");
		return;
	}
	s_taaOn = true;
	s_taaPointScene = settings.point == REMASTER_TAA_POINT_SCENE;
	DX8Wrapper_TaaMeshHook = W3DRemaster_TaaMeshHook;	// chunk 3: moving meshes get their own motion
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: TAA (%s): stability %g, sharpen %g, jitter %u%s%s%s%s%s; %s; with a render scale it works on the scaled world; screen filters keep the classic frame; the shell map behind the menus gets it too", source,
		(double)stability, (double)sharpen, settings.jitter, settings.clip == REMASTER_TAA_CLIP_OFF ? ", clip off (testing aid)" : (settings.clip == REMASTER_TAA_CLIP_AABB ? ", aabb clip (testing aid)" : ""),
		settings.history == REMASTER_TAA_HISTORY_BILINEAR ? ", bilinear history (testing aid)" : "",
		settings.motion == REMASTER_TAA_MOTION_CAMERA ? ", camera motion only (testing aid)" : (settings.motion == REMASTER_TAA_MOTION_RIGID ? ", camera and rigid meshes only (testing aid)" : ""),
		settings.reference ? ", paused reference (testing aid)" : "", settings.withPostAA ? ", post-AA kept (testing aid)" : "",
		settings.point == REMASTER_TAA_POINT_SCENE ? "the whole 3D scene, effects jittered and marked reactive (testing aid: -remasterTaaPoint scene; health bars, text "
		"and the UI are drawn after it)" : "the opaque world only (effects, health bars, text and the UI are drawn after it)");
}
#endif

/// W5/F5 chunk 5 gates: the Options menu's 3D Shadows box (m_useShadowVolumes, read only: game logic reads it too) still turns the
/// shadows off; Generals Online's short quality reduction while the frame rate is low (GameLODManager) does not, since the shadow
/// map costs little and the shadows would blink off and on in a battle.
static bool W3DRemaster_ShadowOptionAllows()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_useShadowVolumes)
		return true;
#if defined(GENERALS_ONLINE_HIGH_FPS_SERVER)
	if (TheGameLODManager != nullptr && TheGameLODManager->isQualityReduced())
		return true;
#endif
	return false;
}

bool W3DRemaster_ShadowsWanted()
{
#if RTS_REMASTER_D3D11
	return s_shadowsOn && s_rendererExt != nullptr && W3DRemaster_ShadowOptionAllows();
#else
	return false;
#endif
}

bool W3DRemaster_ShadowLengthLimited()
{
#if RTS_REMASTER_D3D11
	return s_shadowLengthLimited;
#else
	return false;
#endif
}

bool W3DRemaster_ShadowOffscreenWanted(float* lengthScale)
{
#if RTS_REMASTER_D3D11
	if (lengthScale != nullptr)
		*lengthScale = s_shadowLength;
	return s_shadowOffscreen && s_shadowClassic == 0 && W3DRemaster_ShadowsWanted();
#else
	(void)lengthScale;
	return false;
#endif
}

bool W3DRemaster_ShadowInfantryDecalsKept()
{
#if RTS_REMASTER_D3D11
	return s_shadowsOn && s_shadowInfantryDecals;
#else
	return false;
#endif
}

bool W3DRemaster_ShadowKeepsDecal(RenderObjClass* robj)
{
#if RTS_REMASTER_D3D11
	return s_shadowsOn && s_shadowInfantryDecals && W3DRemaster_IsInfantryRobj(robj);
#else
	(void)robj;
	return false;
#endif
}

bool W3DRemaster_ShadowCastOnlyBegin()
{
#if RTS_REMASTER_D3D11
	if (!s_shadowFrameArmed || s_rendererExt == nullptr)
		return false;
	DX8Wrapper_ShadowCastOnly = true;
	s_shadowBatchMode = 2;
	W3DRemaster_SetCasterMode(2);
	return true;
#else
	return false;
#endif
}

void W3DRemaster_ShadowCastOnlyEnd()
{
#if RTS_REMASTER_D3D11
	DX8Wrapper_ShadowCastOnly = false;
	s_shadowBatchMode = 0;
	W3DRemaster_SetCasterMode(0);
#endif
}

/// Version 33: the height map's own draws are marked, so a renderer that shadows the terrain from its heights leaves them out of
/// the shadow map (the hills' triangles gave hard, notched outlines); an older renderer keeps them as casters
void W3DRemaster_TerrainMeshShadowBegin()
{
#if RTS_REMASTER_D3D11
	if (s_shadowFrameArmed && s_rendererExt != nullptr && s_rendererExt->Version() >= 33u)
		W3DRemaster_SetCasterMode(3);
#endif
}

void W3DRemaster_TerrainMeshShadowEnd()
{
#if RTS_REMASTER_D3D11
	if (s_shadowCasterMode == 3)
		W3DRemaster_SetCasterMode(0);
#endif
}

void W3DRemaster_ShadowPassBegin(bool sceneAllows, const float sunTowards[3], const float sunPosition[3], unsigned int shadowColor, float minZ, float maxZ,
	unsigned int ambient, unsigned int diffuse)
{
	DX8Wrapper_ClassicShadowsReplaced = false;
#if RTS_REMASTER_D3D11
	s_shadowFrameArmed = false;
	if (s_shadowClassic == 2)
	{
		DX8Wrapper_ClassicShadowsReplaced = true;	// testing aid: no shadows at all
		return;
	}
	if (!s_shadowsOn || !s_rendererExt || !sceneAllows || !W3DRemaster_ShadowOptionAllows())
		return;
	RemasterShadowFrame frame = {};
	frame.size = sizeof(frame);
	frame.sunDirection[0] = sunTowards[0];
	frame.sunDirection[1] = sunTowards[1];
	frame.sunDirection[2] = sunTowards[2];
	frame.shadowColor[0] = (float)((shadowColor >> 16) & 0xFF) / 255.0f;
	frame.shadowColor[1] = (float)((shadowColor >> 8) & 0xFF) / 255.0f;
	frame.shadowColor[2] = (float)(shadowColor & 0xFF) / 255.0f;
	frame.groundMinZ = minZ;
	frame.groundMaxZ = maxZ;
	frame.casterHeight = 0.0f;	// the renderer's default
	frame.sunPosition[0] = sunPosition[0];	// W5/F5 chunk 3: the classic point sun
	frame.sunPosition[1] = sunPosition[1];
	frame.sunPosition[2] = sunPosition[2];
	frame.ambient = ambient & 0xFFFFFFu;	// W5/F5 chunk 4: the physical model's lights
	frame.diffuse = diffuse & 0xFFFFFFu;
	W3DRemaster_TerrainNormalsUpdate();	// version 32: once per map (and when the heights change)
	if (s_rendererExt->SetShadowFrame(&frame))
	{
		s_shadowFrameArmed = true;
		if (s_shadowClassic == 0)
			DX8Wrapper_ClassicShadowsReplaced = true;
	}
#else
	(void)ambient;
	(void)diffuse;
	(void)sceneAllows;
	(void)sunTowards;
	(void)sunPosition;
	(void)shadowColor;
	(void)minZ;
	(void)maxZ;
#endif
}

void W3DRemaster_ShadowLights(const W3DRemasterShadowLight* lights, int count)
{
#if RTS_REMASTER_D3D11
	if ((!s_shadowFrameArmed && !s_aoFrameArmed) || !s_rendererExt || count < 0 || (count > 0 && lights == nullptr))	// F4 chunk 3: or the occlusion
		return;
	RemasterShadowLight out[REMASTER_SHADOW_MAX_LIGHTS] = {};
	UINT n = 0;
	for (int i = 0; i < count && n < REMASTER_SHADOW_MAX_LIGHTS; ++i)
	{
		const W3DRemasterShadowLight& l = lights[i];
		if (!(l.innerRange >= 0.0f && l.outerRange > l.innerRange && l.outerRange <= 100000.0f))
			continue;
		RemasterShadowLight& o = out[n++];
		for (int k = 0; k < 3; ++k)
		{
			o.position[k] = l.position[k];
			o.diffuse[k] = l.diffuse[k] > 0.0f ? (l.diffuse[k] < 8.0f ? l.diffuse[k] : 8.0f) : 0.0f;	// NaN gives 0
			o.ambient[k] = l.ambient[k] > 0.0f ? (l.ambient[k] < 8.0f ? l.ambient[k] : 8.0f) : 0.0f;
		}
		o.innerRange = l.innerRange;
		o.outerRange = l.outerRange;
	}
	s_rendererExt->SetShadowLights(out, n);
#else
	(void)lights;
	(void)count;
#endif
}

bool W3DRemaster_FxWanted()
{
#if RTS_REMASTER_D3D11
	return s_fxOn && s_rendererExt != nullptr;
#else
	return false;
#endif
}

void W3DRemaster_FxLightStats(int total, int enabled, int point, int ranged, int inView)
{
#if RTS_REMASTER_D3D11
	// fx track: the light boards came out empty; this tells whether the game has no lights, or the lights are off/culled
	static int s_calls = 0, s_total = 0, s_enabled = 0, s_point = 0, s_ranged = 0, s_inView = 0, s_maxInView = 0, s_framesWith = 0;
	// perf: the 600-frame line is a testing aid, written only with -remasterFxLog (it was in every game's log)
	static const bool s_fxLog = strstr(GetCommandLineA(), "-remasterFxLog") != nullptr;
	if (!s_fxOn || !s_fxLog)
		return;
	++s_calls;
	s_total += total;
	s_enabled += enabled;
	s_point += point;
	s_ranged += ranged;
	s_inView += inView;
	s_maxInView = inView > s_maxInView ? inView : s_maxInView;
	s_framesWith += inView > 0 ? 1 : 0;
	if (s_calls >= 600)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Scene lights (fx): logic frame %u, last 600 drawn frames: frames with lights in view %d, most in one frame %d; "
			"sums: listed %d, enabled %d, point %d, with range %d, in view %d", TheGameLogic != nullptr ? (unsigned)TheGameLogic->getFrame() : 0u, s_framesWith, s_maxInView, s_total, s_enabled, s_point, s_ranged, s_inView);
		s_calls = s_total = s_enabled = s_point = s_ranged = s_inView = s_maxInView = s_framesWith = 0;
	}
#else
	(void)total;
	(void)enabled;
	(void)point;
	(void)ranged;
	(void)inView;
#endif
}

void W3DRemaster_FxSceneLights(bool sceneAllows, const float sunTowards[3], const float sunColor[3], const float ambient[3],
	const W3DRemasterShadowLight* lights, int count)
{
#if RTS_REMASTER_D3D11
	s_fxFrameValid = false;
	if (!s_fxOn || !sceneAllows || count < 0 || (count > 0 && lights == nullptr))
		return;
	// fx track: while the game is paused the caller (RTS3DScene) hands the lights of the last unpaused frame, culled against the
	// camera of the moment (the game's own lights keep fading per drawn frame while the fireballs are frozen)
	RemasterFxFrame& f = s_fxFrame;
	f = RemasterFxFrame();
	f.size = sizeof(f);
	for (int k = 0; k < 3; ++k)
	{
		f.sunDirection[k] = sunTowards[k];
		f.sunColor[k] = sunColor[k] > 0.0f ? (sunColor[k] < 2.0f ? sunColor[k] : 2.0f) : 0.0f;	// NaN gives 0
		f.ambient[k] = ambient[k] > 0.0f ? (ambient[k] < 2.0f ? ambient[k] : 2.0f) : 0.0f;
	}
	if (!(sunTowards[0] * sunTowards[0] + sunTowards[1] * sunTowards[1] + sunTowards[2] * sunTowards[2] > 1e-6f))
	{
		f.sunDirection[0] = 0.0f;
		f.sunDirection[1] = 0.0f;
		f.sunDirection[2] = 1.0f;
	}
	UINT n = 0;
	for (int i = 0; i < count && n < REMASTER_FX_MAX_LIGHTS; ++i)
	{
		const W3DRemasterShadowLight& l = lights[i];
		if (!(l.innerRange >= 0.0f && l.outerRange > l.innerRange && l.outerRange <= 100000.0f))
			continue;
		RemasterFxLight& o = f.lights[n++];
		for (int k = 0; k < 3; ++k)
		{
			o.position[k] = l.position[k];
			const float c = l.diffuse[k] + l.ambient[k];
			o.color[k] = c > 0.0f ? (c < 8.0f ? c : 8.0f) : 0.0f;
		}
		o.innerRange = l.innerRange;
		o.outerRange = l.outerRange;
	}
	f.lightCount = n;
	s_fxFrameValid = true;
	// scene lights: we are inside the Terrain pass; the renderer lights the opaque world at Opaque's end
	if (s_fxScene && n > 0 && s_rendererExt != nullptr)
		s_rendererExt->SetFxFrame(&f);
#else
	(void)sceneAllows;
	(void)sunTowards;
	(void)sunColor;
	(void)ambient;
	(void)lights;
	(void)count;
#endif
}

void W3DRemaster_ShadowPassEnd()
{
	DX8Wrapper_ClassicShadowsReplaced = false;
#if RTS_REMASTER_D3D11
	s_shadowFrameArmed = false;	// W5/F5 chunk 4
	DX8Wrapper_ShadowCastOnly = false;
	s_shadowBatchMode = 0;
	W3DRemaster_SetCasterMode(0);
#endif
}

static void W3DRemaster_DeviceHook(IDirect3DDevice8* device, bool created)
{
#if RTS_REMASTER_D3D11
	if (!created)
	{
		if (DX8Wrapper_TextureLoadedHook != nullptr)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: %u house-colour textures (ZHC...) kept their CPU copies", s_textureCopiesKept);
		DX8Wrapper_TextureLoadedHook = nullptr;
		DX8Wrapper_WorldSceneDoneHook = nullptr;	// F1
		s_f3On = false;	// F3 chunk 2
		s_shadowsOn = false;	// W5/F5 chunk 2
		s_aoOn = false;	// F4 chunk 2
		DX8Wrapper_ClassicShadowsReplaced = false;
		DX8Wrapper_ShadowCastOnly = false;	// W5/F5 chunk 4
		DX8Wrapper_ShadowMeshHook = nullptr;
		DX8Wrapper_ShadowReachHook = nullptr;
		s_shadowFrameArmed = false;
		s_shadowCasterMode = 0;
		s_shadowBatchMode = 0;
		s_softOn = false;	// F6
		W3DRemaster_AutoTrimSummary();	// smooth track
		s_trimOn = false;
		s_trimLevel = 0;
		s_trimShadowValid = s_trimAoValid = false;
		s_trimWorldValid = s_trimWorldUnscaled = false;	// perffix
		s_nmOn = false;	// F7 chunk 2
		s_nmTerrain = false;	// F7 chunk 3
		W3DAssetManager_RecolorHook = nullptr;
		W3DRemaster_ReleaseNormalMapCache();	// before the device goes
		DX8Wrapper_NormalMapTerrainClassHook = nullptr;
		WorldHeightMap_TerrainAtlasHook = nullptr;
		s_softClassSent = 0;
		DX8Wrapper_SoftParticleClassHook = nullptr;
		DX8Wrapper_SoftParticleClass = 0;
		s_waterOn = false;	// F8
		DX8Wrapper_WaterDrawHook = nullptr;
		DX8Wrapper_WaterShadedCount = nullptr;
		DX8Wrapper_WaterArmed = false;
		s_taaOn = false;	// F9
		s_taaFrameArmed = false;
		s_taaPointScene = false;
		DX8Wrapper_TaaMeshHook = nullptr;
		s_rendererExt = nullptr;
		return;
	}
	void* p = nullptr;
	const HRESULT hr = device ? device->QueryInterface(IID_IRemasterD3D11Ext, &p) : E_POINTER;
	s_rendererExt = SUCCEEDED(hr) ? static_cast<IRemasterD3D11Ext*>(p) : nullptr;
	if (s_rendererExt)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the native renderer's extension is available (version %u); every feature is off by default",
			s_rendererExt->Version());
	else
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: off, this renderer has no extension interface (QueryInterface hr 0x%08lX)",
			(unsigned long)hr);
	W3DRemaster_ApplyRendererTestAids();
	W3DRemaster_ApplyWorldTarget();
	W3DRemaster_ApplyTextureCopies();
	W3DRemaster_ApplyCpuSets();
	W3DRemaster_ApplyPostAA();
	W3DRemaster_ApplyShadows();	// W5/F5 chunk 2
	W3DRemaster_ApplySoftParticles();	// F6
	W3DRemaster_ApplyFx();	// fx track (after F6: it needs the soft particles)
	W3DRemaster_ApplySSAO();	// F4 chunk 2
	W3DRemaster_ApplyNormalMaps();	// F7 chunk 2
	W3DRemaster_ApplyWater();	// F8
	W3DRemaster_ApplyTaa();	// F9
	W3DRemaster_ApplyFog();	// fog track
	W3DRemaster_ApplySky();	// sky track
	W3DRemaster_ApplyDayNight();	// dncore track
	W3DRemaster_ApplySmallVis();	// small visuals track
	W3DRemaster_ApplyHaze();	// heat haze
	W3DRemasterClouds_DeviceReady(s_rendererExt);	// cloudcore track
	W3DRemasterGrass_DeviceReady(s_rendererExt);	// grasscore track
	W3DRemaster_ApplyAutoTrim();	// smooth track (after the shadows and the occlusion: it scales their settings)
	if (s_renderScaleOn || s_f3On || s_taaPointScene || s_fogOn || s_hazeOn || s_skyOn || W3DRemasterClouds_Drawing())
		DX8Wrapper_WorldSceneDoneHook = W3DRemaster_WorldSceneDone;	// W4 / F3: the scaled or tone-mapped world ends where the view's 3D scene is complete; F9 point scene: TAA runs there
#else
	(void)device;
	if (created)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: off, this build has no native renderer");
	if (created && (!TheGlobalData->m_remasterDebugView.isEmpty() || TheGlobalData->m_remasterSceneDepth))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterDebugView / -remasterSceneDepth need the native renderer; off");
	if (created && (TheGlobalData->m_remasterHDR || !TheGlobalData->m_remasterWorldTarget.isEmpty()))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterHDR / -remasterWorldTarget need the native renderer; off");
	if (created && (TheGlobalData->m_remasterPostAA != 0 || !TheGlobalData->m_remasterPostAASwitch.isEmpty()))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterPostAA / -remasterPostAA need the native renderer; off");
	if (created && (TheGlobalData->m_remasterRenderScale > 1.0f || !TheGlobalData->m_remasterRenderScaleSwitch.isEmpty()))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterRenderScale / -remasterRenderScale need the native renderer; off");
	if (created && (TheGlobalData->m_remasterTonemap != 0 || !TheGlobalData->m_remasterTonemapSwitch.isEmpty() || TheGlobalData->m_remasterBloom != 0
		|| !TheGlobalData->m_remasterBloomSwitch.isEmpty()))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterTonemap / RemasterBloom need the native renderer's extension (version 10); off");
	if (created && (TheGlobalData->m_remasterShadows != 0 || TheGlobalData->m_remasterShadowsSwitch.compareNoCase("on") == 0))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterShadows needs the native renderer's extension (version 14); off");
	if (created && (TheGlobalData->m_remasterSoftParticles != 0 || TheGlobalData->m_remasterSoftParticlesSwitch.compareNoCase("on") == 0))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterSoftParticles needs the native renderer's extension (version 16); off");
	if (created && (TheGlobalData->m_remasterSSAO != 0 || TheGlobalData->m_remasterSSAOSwitch.compareNoCase("low") == 0
		|| TheGlobalData->m_remasterSSAOSwitch.compareNoCase("high") == 0 || TheGlobalData->m_remasterSSAOSwitch.compareNoCase("on") == 0))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterSSAO needs the native renderer's extension (version 17); off");
	if (created && (TheGlobalData->m_remasterNormalMaps != 0 || TheGlobalData->m_remasterNormalMapsSwitch.compareNoCase("on") == 0))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterNormalMaps needs the native renderer's extension (version 18); off");
	if (created && (TheGlobalData->m_remasterWater != 0 || TheGlobalData->m_remasterWaterSwitch.compareNoCase("on") == 0))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterWater needs the native renderer's extension (version 19); off");
	if (created && (TheGlobalData->m_remasterTaa != 0 || TheGlobalData->m_remasterTaaSwitch.compareNoCase("on") == 0))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterTAA (-remasterTAA) needs the native renderer's extension (version 20); off");
#endif
}

// shade (plan B): -remasterSmoothShading log writes one release-log line per round-named mesh as it loads
static void W3DRemaster_SmoothShadingReport(const char* name, int vertices, int changed, int sides)
{
	if (changed < 0)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Smooth shading: %s (%d vertices) not round; unchanged", name, vertices);
	else
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Smooth shading: %s (%d vertices, %d sides) %d normals smoothed", name, vertices, sides, changed);
}

/// shade (plan B): RemasterSmoothShading (Options.ini, default Off) / -remasterSmoothShading on|off|log. Must run before the
/// first model loads: the normals are changed once, when a mesh is read (MeshModelClass::remaster_smooth_round_parts).
/// CPU side only, so it works on every renderer and needs no renderer extension.
static void W3DRemaster_ApplySmoothShading()
{
	int mode = TheGlobalData->m_remasterSmoothShading == 1 ? 1 : 0;
	const char* source = "RemasterSmoothShading";
	const AsciiString& name = TheGlobalData->m_remasterSmoothShadingSwitch;
	if (!name.isEmpty())
	{
		source = "-remasterSmoothShading";
		if (name.compareNoCase("on") == 0)
			mode = 1;
		else if (name.compareNoCase("off") == 0)
			mode = 0;
		else if (name.compareNoCase("log") == 0)
			mode = 2;
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: -remasterSmoothShading '%s' not understood (on|off|log); %s", name.str(), mode ? "on" : "off");
	}
	MeshModelRemasterSmoothRound = mode;
	MeshModelRemasterSmoothReportFn = (mode == 2) ? W3DRemaster_SmoothShadingReport : nullptr;
	if (mode != 0)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: smooth shading on round parts (%s): on%s", source, mode == 2 ? ", each mesh logged" : "");
}

void W3DRemaster_LogSmoothShadingSummary()
{
	if (MeshModelRemasterSmoothRound != 0)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Smooth shading: %d round parts smoothed (%d round-named meshes checked)", MeshModelRemasterSmoothDone, MeshModelRemasterSmoothChecked);
}

void W3DRemaster_InstallDeviceHook()
{
	DX8Wrapper_DeviceHook = W3DRemaster_DeviceHook;
	W3DRemaster_ApplySmoothShading();	// shade (plan B): before WW3D::Init and the first model
}

void W3DRemaster_WaterSceneBegin(const CameraClass& camera, bool sceneAllows)
{
#if RTS_REMASTER_D3D11
	if (s_waterOn)
		W3DRemaster_ArmWater(camera, sceneAllows);
#else
	(void)camera;
	(void)sceneAllows;
#endif
}

void W3DRemaster_NormalMapFiles(const char* textureName, std::vector<AsciiString>& files)
{
#if RTS_REMASTER_D3D11
	const std::string base = s_nmOn && !s_nmDir.isEmpty() ? W3DRemaster_NormalMapBase(textureName) : std::string();
	if (base.empty())
		return;
	files.push_back(AsciiString((std::string(s_nmDir.str()) + "\\" + base + "_nrm.dds").c_str()));
	if (s_nmSpecular)
		files.push_back(AsciiString((std::string(s_nmDir.str()) + "\\" + base + "_rgh.dds").c_str()));
#endif
}

// Smoothness checks: the long-frame log. Every drawn frame of a running game (not the menus, not paused, not fast-forward)
// that took 25 ms or more (and less than 2 s) is written to the release log with the game step it happened in and how much
// of it was first-time sound loading - the first 40 of a session. It answers "what caused that hitch" from a log. Reads the
// clock only.
static volatile LONG s_loadStallMicroseconds = 0;

void W3DRemaster_NoteLoadStall(double milliseconds)
{
	if (milliseconds > 0.0 && milliseconds < 60000.0)
#if defined(_WIN32)
		InterlockedExchangeAdd(&s_loadStallMicroseconds, (LONG)(milliseconds * 1000.0));
#else
		__atomic_fetch_add(&s_loadStallMicroseconds, (LONG)(milliseconds * 1000.0), __ATOMIC_SEQ_CST);
#endif
}

static double s_modelLoadMs = 0.0;
static unsigned s_modelLoadCount = 0;

void W3DRemaster_NoteModelTime(double milliseconds)
{
	s_modelLoadMs += milliseconds;
	++s_modelLoadCount;
}

// Stutter fix (2026-12-19): the game-logic step time since the last drawn frame (GameEngine.cpp measures it), in ms
extern LONGLONG TheRemasterLogicTicksSinceDraw;
static double W3DRemaster_TakeLogicMs()
{
	LARGE_INTEGER freq;
	QueryPerformanceFrequency(&freq);
	const LONGLONG ticks = TheRemasterLogicTicksSinceDraw;
	TheRemasterLogicTicksSinceDraw = 0;
	return freq.QuadPart > 0 && ticks > 0 ? (double)ticks * 1000.0 / (double)freq.QuadPart : 0.0;
}

/// Returns the milliseconds of this frame that went into loading things for the first time.
static double W3DRemaster_LongFrameLog(double logicMs)
{
	static LARGE_INTEGER s_last = {};
	static unsigned s_logged = 0;
	LARGE_INTEGER now, freq;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&freq);
	const LONGLONG last = s_last.QuadPart;
	s_last = now;
	const LONG loadUs = InterlockedExchange(&s_loadStallMicroseconds, 0);
	double texMs = 0.0;
	unsigned texCount = 0;
	TextureLoader::Remaster_Take_Load_Time(texMs, texCount);
	const double modelMs = s_modelLoadMs;
	const unsigned modelCount = s_modelLoadCount;
	s_modelLoadMs = 0.0;
	s_modelLoadCount = 0;
	const double firstUseMs = (double)loadUs / 1000.0 + std::max(modelMs, texMs);	// loading a model can include its textures
	if (last == 0 || freq.QuadPart <= 0 || s_logged >= 200)
		return firstUseMs;
	// (kept: the shell check stays here on purpose - this log measures a running match; menu frames carry window
	// transitions and map loading, which are not game hitches. Diagnostics only, nothing is drawn differently.)
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || TheGameLogic->isInShellGame() || TheGameLogic->isGamePaused()
		|| (TheShell != nullptr && TheShell->isShellActive()) || TheGlobalData->m_TiVOFastMode)
		return firstUseMs;
	const double ms = (double)(now.QuadPart - last) * 1000.0 / (double)freq.QuadPart;
	// "long" = 25 ms or more and at least half as long again as the usual frame just now (so a 30 fps limit is not a hitch)
	static double s_usualMs = 0.0;
	const double usual = s_usualMs;
	if (ms <= 2000.0)
		s_usualMs = usual <= 0.0 ? ms : usual + (ms - usual) * 0.05;
	if (ms < 25.0 || ms > 2000.0 || (usual > 0.0 && ms < usual * 1.5))
		return firstUseMs;
	++s_logged;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLongFrame: %.1f ms between two drawn frames (usual %.1f ms) at logic frame %u; game logic: %.1f ms of it; first-time sound loading: %.1f ms of it; models made or loaded: %.1f ms (%u); textures loaded: %.1f ms (%u)",
		ms, usual, TheGameLogic->getFrame(), logicMs, (double)loadUs / 1000.0, modelMs, modelCount, texMs, texCount);
	return firstUseMs;
}

// Lag fix (2026-12-23): when other programs (a virus scan, a browser, a video export) fill every processor, the drawing
// thread waited 20-170 ms for its turn although it had only a few ms of work. While the game has the focus and is not
// minimised its process runs at "above normal" priority, so it is served first; out of focus it is normal again, so other
// work is not held up in the background. Only with six or more logical processors: on a smaller PC a busy game could
// starve voice chat. A priority set from outside (Task Manager, a tool) is left alone. RemasterCpuSets = All / -remasterCpuSets
// all also leaves this off. Called at the very start of W3DDisplay::draw, which also runs (and returns early) while the game is
// minimised or a map loads, so it is lowered then too. No logic involved.
extern HWND ApplicationHWnd;
void W3DRemaster_FocusPriority()
{
#if defined(_WIN32)	// raising the priority needs extra rights on Linux
	static int s_state = -1;	// -1 not looked yet, -2 leave alone, 0 normal, 1 raised
	static unsigned s_lastTick = 0;
	if (s_state == -2)
		return;
	const unsigned tick = GetTickCount();
	if (s_state >= 0 && tick - s_lastTick < 250)
		return;
	s_lastTick = tick;
	if (s_state == -1)
	{
		const bool off = TheGlobalData == nullptr || !TheGlobalData->m_remasterCpuSetsCores || TheGlobalData->m_remasterCpuSets.compareNoCase("all") == 0;
		const DWORD processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
		if (off || processors < 6 || GetPriorityClass(GetCurrentProcess()) != NORMAL_PRIORITY_CLASS)
		{
			s_state = -2;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: process priority left alone (%u logical processors)", (unsigned)processors);
			return;
		}
		s_state = 0;
	}
	const int want = (TheGameEngine != nullptr && TheGameEngine->isActive() && !IsIconic(ApplicationHWnd)) ? 1 : 0;
	if (want == s_state)
		return;
	if (GetPriorityClass(GetCurrentProcess()) != (DWORD)(s_state ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS)
		|| !SetPriorityClass(GetCurrentProcess(), want ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS))
	{
		s_state = -2;
		return;
	}
	s_state = want;
	static bool s_logged = false;
	if (!s_logged)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: above normal priority while the game has the focus");
	s_logged = true;
#endif
}

// Smooth track (RemasterAutoTrim): once per drawn frame. In a running game (not the menus, not paused, not fast-forward)
// each frame's length goes to the controller; when it moves the level, the renderer's settings follow. Drawing only: reads
// the clock and whether the game is paused, writes nothing the logic reads.
void W3DRemaster_AutoTrimFrame()
{
	const double logicMs = W3DRemaster_TakeLogicMs();
	const double loadMs = W3DRemaster_LongFrameLog(logicMs);
#if RTS_REMASTER_D3D11
	if (!s_trimOn || s_trimForced)
		return;
	LARGE_INTEGER now, freq;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&freq);
	const LONGLONG last = s_trimLast.QuadPart;
	s_trimLast = now;
	// (kept: the shell check stays here on purpose - the controller measures a running match's frame rate; menu frames carry
	// window transitions and map loading, and counting them would trim the next match's visuals for no reason. The level it
	// last chose still applies to the shell map like to every map.)
	const bool counted = TheGameLogic != nullptr && TheGameLogic->isInGame() && !TheGameLogic->isInShellGame() && !TheGameLogic->isGamePaused()
		&& !(TheShell != nullptr && TheShell->isShellActive()) && !TheGlobalData->m_TiVOFastMode;
	if (!counted || last == 0 || freq.QuadPart <= 0)
		return;
	const float dt = (float)((double)(now.QuadPart - last) / (double)freq.QuadPart);
	// Stutter fix (2026-12-19): the controller sees the frame without the unusual part of its game-logic steps. A long AI /
	// pathfinding step (180-550 ms with three Brutal armies) made it read 7-20 fps on an RTX 4090 and trim down to level 8 (no
	// clouds, AO, TAA, render scale 1.0) although trimming the picture cannot shorten a logic step. Only the logic time above
	// twice its usual amount (+2 ms) is left out, so a PC whose logic is always heavy still trims as before.
	static float s_logicUsual = 0.0f;	// seconds of logic per drawn frame, slowly smoothed; spikes enter only up to the limit
	const float logicSec = (float)(logicMs / 1000.0);
	const float logicLimit = 2.0f * s_logicUsual + 0.002f;
	const float logicSpike = logicSec > logicLimit ? logicSec - logicLimit : 0.0f;
	s_logicUsual += ((logicSec < logicLimit ? logicSec : logicLimit) - s_logicUsual) * 0.02f;
	// First-use loading is left out as well: a simpler picture does not shorten it
	const float loadSec = (float)(loadMs / 1000.0);
	const float dtDrawn = std::max(dt - logicSpike - loadSec, 0.0005f);
	++s_trimFrames;
	const int levelBefore = s_trimLevel;
	const int moved = s_trim.step(dtDrawn);
	if (s_trim.counted)
		s_trimLevelSeconds[levelBefore] += dt;
	if (moved != 0)
	{
		const int was = s_trimLevel;
		W3DRemaster_AutoTrimApply(s_trim.level);
		if (s_trimLog || s_trim.trims + s_trim.restores <= 8)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAutoTrim: level %d -> %d at %.1f fps (logic frame %u): %s%s", was, s_trimLevel, (double)s_trim.fps(),
				(unsigned)TheGameLogic->getFrame(), RemasterAutoTrim::levelText(s_trimLevel),
				(!s_trimLog && s_trim.trims + s_trim.restores == 8) ? " (further changes are not logged; the summary counts them)" : "");
	}
#endif
}

int W3DRemaster_AutoTrimLevel()
{
#if RTS_REMASTER_D3D11
	return s_trimLevel;
#else
	return 0;
#endif
}

void W3DRemaster_MarkPass(W3DRemasterPass pass, bool begin)
{
#if RTS_REMASTER_D3D11
	if (s_rendererExt)
	{
		s_rendererExt->MarkPass((RemasterPass)pass, begin ? TRUE : FALSE);
		// F6: each scene's PARTICLES pass is armed for the soft particles (the shell map behind the menus included)
		if (s_softOn && begin && pass == W3DREMASTER_PASS_PARTICLES)	// (kept at every RemasterAutoTrim level: classic edges made ground dust a thick wall over the units)
		{
			const BOOL softArmed = s_rendererExt->SetSoftParticleFrame(TRUE);
			// fx track: and lit with this scene's lights (from its Terrain pass's begin)
			if (s_fxLit && s_fxFrameValid && softArmed)
				s_rendererExt->SetFxFrame(&s_fxFrame);
		}
		if (pass == W3DREMASTER_PASS_PARTICLES && !begin)
			s_fxFrameValid = false;
		// F7 chunk 2: each scene's OPAQUE pass is armed for the normal maps (the shell map behind the menus included)
		if (s_nmOn && begin && pass == W3DREMASTER_PASS_OPAQUE)
			s_rendererExt->SetNormalMapFrame(TRUE);
		// F7 chunk 3: and each scene's TERRAIN pass, with the terrain's global lights of this frame (read only; the same ones
		// BaseHeightMapRenderObjClass::doTheLight bakes into the terrain's vertex colours)
		if (s_nmTerrain && begin && pass == W3DREMASTER_PASS_TERRAIN)
		{
			RemasterNormalMapTerrainLights lights = {};
			lights.size = sizeof(lights);
			const Int n = std::min<Int>(std::max<Int>(TheGlobalData->m_numGlobalLights, 0), std::min<Int>(MAX_GLOBAL_LIGHTS, 3));
			lights.count = (UINT)n;
			for (Int i = 0; i < n; ++i)
			{
				const Coord3D& p = TheGlobalData->m_terrainLightPos[i];
				lights.toLight[i][0] = -p.x;	// doTheLight's lightRay
				lights.toLight[i][1] = -p.y;
				lights.toLight[i][2] = -p.z;
				const RGBColor& d = TheGlobalData->m_terrainDiffuse[i];
				lights.diffuse[i][0] = std::min(std::max(d.red, 0.0f), 2.0f);
				lights.diffuse[i][1] = std::min(std::max(d.green, 0.0f), 2.0f);
				lights.diffuse[i][2] = std::min(std::max(d.blue, 0.0f), 2.0f);
				if (!(p.x * p.x + p.y * p.y + p.z * p.z > 1e-4f))
				{
					// a light without a direction adds nothing (and would be refused)
					lights.toLight[i][0] = lights.toLight[i][1] = 0.0f;
					lights.toLight[i][2] = 1.0f;
					lights.diffuse[i][0] = lights.diffuse[i][1] = lights.diffuse[i][2] = 0.0f;
				}
			}
			lights.texelWorld = MAP_XY_FACTOR / (Real)s_nmTerrainTileExtent;	// chunk 5a: one atlas texel's size in world units
			if (s_rendererExt->SetNormalMapTerrainLights(&lights))
				s_rendererExt->SetNormalMapFrame(TRUE);
		}
		// F8: each scene's frame is armed for the new water right after TERRAIN's begin (W3DRemaster_WaterSceneBegin, with the
		// camera); WATER's and WORLD's end disarm it
		if (s_waterOn && !begin && (pass == W3DREMASTER_PASS_WATER || pass == W3DREMASTER_PASS_WORLD))
			DX8Wrapper_WaterArmed = false;
		// dncore track: each scene's TERRAIN pass advances the cycle's clock and arms the world's light (before the sky and the haze)
		if (s_dnOn && begin && pass == W3DREMASTER_PASS_TERRAIN)
			W3DRemaster_ArmDayNight();
		// sky track: each scene's TERRAIN pass arms the sky, before the haze (the shell map included)
		if (s_skyOn && begin && pass == W3DREMASTER_PASS_TERRAIN)
		{
			s_skyArmedPass = false;
			W3DRemaster_ArmSky();
		}
		// dnlights track: each scene's TERRAIN pass collects and arms the night lights (drawn at OPAQUE's end; nothing while no
		// day / night cycle gives a night amount and the testing aid is off)
		if (begin && pass == W3DREMASTER_PASS_TERRAIN)
			W3DRemasterNightLights_SceneBegin(s_rendererExt);
		// fog track: each scene's TERRAIN pass arms the haze (the shell map behind the menus included); drawn at WorldSceneDone
		if (s_fogOn && begin && pass == W3DREMASTER_PASS_TERRAIN)
			W3DRemaster_ArmFog();
		// small visuals track: the hemisphere ambient's tints follow the map's sun colour
		if (s_smallVisSky && begin && pass == W3DREMASTER_PASS_TERRAIN)
			W3DRemaster_SmallVisSceneBegin();
		// F9: each scene's TERRAIN pass arms TAA (the shell map behind the menus included)
		if (s_taaOn && begin && pass == W3DREMASTER_PASS_TERRAIN && RemasterAutoTrim::noTaa(s_trimLevel))
		{
			s_taaFrameArmed = false;	// perffix: RemasterAutoTrim level 7+ draws the frame without TAA
			s_taaTrimSkipped = true;
		}
		else if (s_taaOn && begin && pass == W3DREMASTER_PASS_TERRAIN)
		{
			// (chunk 3f: a camera jump since the last frame, W3DView::lookAt, is a CUT: the history is thrown away)
			UINT flags = (TheGameLogic != nullptr && TheGameLogic->isInGame() && TheGameLogic->isGamePaused()) ? (UINT)REMASTER_TAA_FRAME_STILL : 0u;
			if (DX8Wrapper_CameraCuts != s_taaCameraCuts || s_taaTrimSkipped)
			{
				s_taaCameraCuts = DX8Wrapper_CameraCuts;
				s_taaTrimSkipped = false;	// perffix: TAA back after a trim: a new history
				flags |= (UINT)REMASTER_TAA_FRAME_CUT;
			}
			s_taaFrameArmed = s_rendererExt->SetTaaFrame(flags) != FALSE;
		}
		else if (s_taaFrameArmed && begin && (pass == W3DREMASTER_PASS_TRANSLUCENT || pass == W3DREMASTER_PASS_TERRAIN))
			s_taaFrameArmed = false;	// chunk 3: TAA ran (or another scene's Terrain pass was not armed): no more mesh calls
		if (s_taaFrameArmed && !begin && pass == W3DREMASTER_PASS_WORLD)
			s_taaFrameArmed = false;
	}
#else
	(void)pass;
	(void)begin;
#endif
}

bool W3DRemaster_HasRendererExtension()
{
#if RTS_REMASTER_D3D11
	return s_rendererExt != nullptr;
#else
	return false;
#endif
}

// -remasterCaptureList (W3DRemasterCaptureList.cpp): the PNG writer of the captures above, and the debug view switched while the
// game runs (the same values W3DRemaster_ApplyRendererTestAids sets at the device's creation). Testing aids; never called
// without the switch.
bool W3DRemaster_SaveBackBufferPNG(const char* pathname)
{
	return SaveBackBufferPNG(pathname) != FALSE;
}

int W3DRemaster_SetDebugViewByName(const char* name)
{
#if RTS_REMASTER_D3D11
	UINT view = REMASTER_DEBUG_VIEW_OFF;
	if (name != nullptr && *name != '\0' && stricmp(name, "off") != 0 && stricmp(name, "none") != 0)
	{
		if (stricmp(name, "depth") == 0)
			view = REMASTER_DEBUG_VIEW_DEPTH;
		else if (stricmp(name, "hdr") == 0)
			view = REMASTER_DEBUG_VIEW_HDR;
		else if (stricmp(name, "bloom") == 0)
			view = REMASTER_DEBUG_VIEW_BLOOM;
		else if (stricmp(name, "bloomsource") == 0)
			view = REMASTER_DEBUG_VIEW_BLOOM_SOURCE;
		else if (stricmp(name, "shadow") == 0)
			view = REMASTER_DEBUG_VIEW_SHADOW;
		else if (stricmp(name, "softdepth") == 0)
			view = REMASTER_DEBUG_VIEW_SOFT_DEPTH;	// F6
		else if (stricmp(name, "softfade") == 0)
			view = REMASTER_DEBUG_VIEW_SOFT_FADE;	// F6
		else if (stricmp(name, "ao") == 0)
			view = REMASTER_DEBUG_VIEW_AO;	// F4 chunk 2
		else if (stricmp(name, "aoraw") == 0)
			view = REMASTER_DEBUG_VIEW_AO_RAW;	// F4 chunk 2
		else if (stricmp(name, "normals") == 0)
			view = REMASTER_DEBUG_VIEW_NORMALS;	// F7 chunk 2
		else if (stricmp(name, "nmcoverage") == 0)
			view = REMASTER_DEBUG_VIEW_NM_COVERAGE;	// F7 chunk 2
		else if (stricmp(name, "nmspecular") == 0)
			view = REMASTER_DEBUG_VIEW_NM_SPECULAR;	// F7 chunk 5a
		else if (stricmp(name, "waterdepth") == 0)
			view = REMASTER_DEBUG_VIEW_WATER_DEPTH;	// F8 chunk 3b
		else if (stricmp(name, "waterreflect") == 0)
			view = REMASTER_DEBUG_VIEW_WATER_REFLECT;
		else if (stricmp(name, "waterfoam") == 0)
			view = REMASTER_DEBUG_VIEW_WATER_FOAM;
		else
			return 0;
	}
	const UINT needed = view == REMASTER_DEBUG_VIEW_NM_SPECULAR ? 18 : view >= REMASTER_DEBUG_VIEW_WATER_DEPTH ? 19 : view >= REMASTER_DEBUG_VIEW_NORMALS ? 18 : view >= REMASTER_DEBUG_VIEW_AO ? 17 : view >= REMASTER_DEBUG_VIEW_SOFT_DEPTH ? 16 : view == REMASTER_DEBUG_VIEW_SHADOW ? 13 : view >= REMASTER_DEBUG_VIEW_BLOOM ? 10 : view == REMASTER_DEBUG_VIEW_HDR ? 3 : 2;
	if (!s_rendererExt || s_rendererExt->Version() < needed)
		return -1;
	s_rendererExt->SetDebugView(view);
	return 1;
#else
	(void)name;
	return -1;
#endif
}

// prewarm (ext version 30): the lit particles', scene lights', heat haze's and night lights' renderer objects are made while the map
// loads (W3DTerrainVisual::load, RemasterMapPrepare.h), not at the first explosion, heat source or night of the match. Drawing only.
void W3DRemasterFeatures_Prepare()
{
	if (TheGlobalData != nullptr && TheGlobalData->m_headless)
		return;	// no drawing device without a window
#if RTS_REMASTER_D3D11
	s_waterBedDirty = true;	// version 31: the water bed is made again for this map at its first water frame
	if (s_rendererExt == nullptr || s_rendererExt->Version() < 30u)
		return;
	LARGE_INTEGER prepareStart, prepareEnd, prepareFreq;	// prewarm 2: the load time it costs, in the release log
	QueryPerformanceCounter(&prepareStart);
	const BOOL prepared = s_rendererExt->PrepareFeatures();
	QueryPerformanceCounter(&prepareEnd);
	QueryPerformanceFrequency(&prepareFreq);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Remaster: renderer prewarm (effect objects and shader variants) took %.1f ms",
		(double)(prepareEnd.QuadPart - prepareStart.QuadPart) * 1000.0 / (double)prepareFreq.QuadPart);
	if (!prepared)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Remaster: the renderer's effect objects were not all made during loading (device not ready or a "
			"creation failed); they are made, or stay off, at their first use as before");
#endif
}
