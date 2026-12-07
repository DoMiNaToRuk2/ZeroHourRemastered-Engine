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

#include "Common/File.h"
#include "Common/FileSystem.h"
#include "Common/GlobalData.h"
#include "GameClient/Display.h"
#include "GameClient/Drawable.h"	// W5/F5 chunk 4: infantry (RemasterShadowInfantryDecals)
#include "GameClient/DrawableInfo.h"
#include "GameClient/Shell.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"	// (also brings GENERALS_ONLINE_HIGH_FPS_SERVER, which GameLOD.h's members depend on)
#include "Common/GameLOD.h"	// W5/F5 chunk 5 gates: Generals Online's quality reduction (read only)
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/mesh.h"	// W5/F5 chunk 4: the mesh renderer's shadow hook
#include "WW3D2/meshmdl.h"	// F9 chunk 3: the mesh renderer's TAA hook (the model's flags)
#include "WW3D2/surfaceclass.h"
#include <stb_image_write.h>
#if RTS_REMASTER_D3D11
#include "D3D8on11.h"
#include "D3D8on11Ext.h"
#endif
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog, the release log (W1's "Renderer features:" line)

#include <stdio.h>
#include <math.h>
#include <algorithm>
#include <vector>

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

	return stbi_write_png(pathname, desc.Width, desc.Height, 3, rgb.data(), desc.Width * 3) != 0;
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

	fprintf(f, "# 0 Hour Remastered D3D8 caps oracle (-remasterDumpCaps). key = value, one per line.\n");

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
	::TerminateProcess(::GetCurrentProcess(), result);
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
		else if (name.compareNoCase("off") != 0 && name.compareNoCase("none") != 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterDebugView '%s' (known: depth, hdr, bloom, bloomsource, shadow, softdepth, softfade); off", name.str());
	}
	if (view == REMASTER_DEBUG_VIEW_OFF && !sceneDepth)
		return;
	const UINT needed = view >= REMASTER_DEBUG_VIEW_SOFT_DEPTH ? 16 : view == REMASTER_DEBUG_VIEW_SHADOW ? 13 : view >= REMASTER_DEBUG_VIEW_BLOOM ? 10 : view == REMASTER_DEBUG_VIEW_HDR ? 3 : 2;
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
static UINT s_f3Current = 0;	///< the one the renderer has now (the clamp while the shell map is shown)
#if RTS_REMASTER_D3D11
static RemasterWorldSettings s_f3Settings = {};	///< the world settings set with it
static RemasterHdrSettings s_f3Hdr = {};	///< F3 chunk 3: the HDR settings set with it (the bloom)
#endif
static bool s_f3BloomCurrent = false;	///< F3 chunk 3: the renderer has the bloom on now (off while the shell map is shown)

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
/// scale and no curve is written back the same way through the plain clamp. While the shell map is shown behind the menus
/// the clamp is used (the menus stay classic). Needs the native renderer's extension version 9 (else off, one line).
/// F3 chunk 3 (section 0.66): RemasterBloom = Off (default) | On / -remasterBloom on|off adds a glow of the HDR world's values
/// above RemasterBloomThreshold (default 1) at RemasterBloomStrength (0..2, default 1; 0 = no passes) before the curve, the 3D
/// world only (testing aids -remasterBloomKnee 0..1, -remasterBloomRadius 3..7 levels); without a curve it runs with the plain
/// clamp at the scene's end; off behind the menus. Needs the extension version 10 (else off, one line).
static void W3DRemaster_ApplyWorldTarget()
{
	s_renderScaleOn = false;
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
	if (tonemap != REMASTER_TONEMAP_NEUTRAL)
	{
		RemasterHdrSettings hdr = {};
		hdr.size = sizeof(hdr);
		hdr.tonemapStrength = (float)strength;
		hdr.knee = (float)knee;
		hdr.whitePoint = (float)white;
		hdr.filmExposure = (float)filmExposure;	// F3 chunk 4 (0 = chunk 3's)
		hdr.filmToe = (float)filmToe;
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
				"drawn after it untouched; the shell map behind the menus keeps the plain clamp", tonemapSource, (double)strength, (double)knee, (double)white);
			if (filmExposure != 0.0f || filmToe != 0.0f)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: the filmic curve's exposure %+g stops, toe %g (%s; the filmic curve only)",
					(double)filmExposure, (double)filmToe, filmLook ? "the film look, RemasterFilmExposure / RemasterFilmToe" : "RemasterFilmExposure / RemasterFilmToe");
			s_f3On = true;
			s_f3Variant = s_f3Current = tonemap;
			s_f3Settings = settings;
			if (bloom)
			{
				NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: bloom (%s): strength %g, threshold %g, knee %g, %d levels; added to the 3D world before "
					"the curve, the UI is drawn after it untouched; off behind the menus", bloomSource, (double)bloomStrength, (double)bloomThreshold,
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
static void W3DRemaster_TextureLoaded(IDirect3DBaseTexture8* texture, const char* name)
{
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
/// F3's curve or F9's -remasterTaaPoint scene is on). F3 chunk 2: while the shell map is shown behind the menus the curve is replaced by the plain clamp
/// (the menus stay classic until the user decides otherwise); the change takes effect at this write-back.
static void W3DRemaster_WorldSceneDone()
{
	if (!s_rendererExt)
		return;
	if (s_f3On)
	{
		const bool shell = TheShell != nullptr && TheShell->isShellActive();
		const UINT want = shell ? (UINT)REMASTER_TONEMAP_CLAMP : s_f3Variant;
		if (want != s_f3Current)
		{
			RemasterWorldSettings settings = s_f3Settings;
			settings.tonemap = want;
			if (s_rendererExt->SetWorldSettings(&settings))
				s_f3Current = want;
		}
		// F3 chunk 3: no bloom behind the menus
		const bool bloomWant = !shell && s_f3Hdr.bloom == 1;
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
static bool s_shadowOffscreen = true;	///< objects just off screen cast into the view (testing aid -remasterShadowOffscreen off)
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

/// RemasterShadows (Options.ini, default Off) / -remasterShadows on|off, with RemasterShadowQuality and RemasterShadowDarkness. Without the
/// extension version 12 (DX8, dgVoodoo, the proxy, the automatic fallback, an older renderer) it is off, with one release-log line.
static void W3DRemaster_ApplyShadows()
{
	s_shadowsOn = false;
	s_shadowClassic = 0;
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
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: unknown -remasterShadowQuality '%s' (known: medium, high, ultra); ignored", qualityName.str());
	}
	if (quality < 0 || quality > 2)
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
	RemasterShadowSettings settings = {};
	settings.size = sizeof(settings);
	settings.enabled = 1;
	settings.mapSize = quality == 0 ? 2048u : quality == 2 ? 8192u : 4096u;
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
	s_shadowsOn = true;
	s_shadowInfantryDecals = infantryDecals;	// W5/F5 chunk 4
	s_shadowLength = (float)length;
	if (infantryDecals)
		DX8Wrapper_ShadowMeshHook = W3DRemaster_ShadowMeshHook;
	static const char* const filterNames[3] = { "soft", "pcf", "hard" };
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: sun shadow map (%s): %ux%u, darkness %g (%s), softness %g, length %g, terrain %s, infantry %s, "
		"off-screen casters %s, filter %s, fit %s; replaces the classic stencil shadows and shadow decals in the 3D world%s; the shell map behind the menus keeps "
		"the classic shadows", source, settings.mapSize, settings.mapSize, (double)darkness, model ? "physical" : "classic", (double)softness, (double)length,
		terrain ? "casts" : "does not cast", infantryDecals ? "keep their decals" : "cast real shadows", s_shadowOffscreen ? "on" : "off (testing aid)",
		fit == 1 ? "hard" : filterNames[filter], fit == 1 ? "chunk2 (testing aid)" : "stable",
		s_shadowClassic == 1 ? " (-remasterShadowClassic both: the classic shadows are drawn as well, testing aid)" : "");
}
#endif

#if RTS_REMASTER_D3D11
// F6 (soft particles, docs\DX11_DESIGN.md section 0.76): RemasterSoftParticles = Off (default) | On / -remasterSoftParticles
// on|off|resolveonly. The game marks its particle draws (DX8Wrapper_SoftParticleClass, W3DParticleSys.cpp and the sorting
// renderer) and arms each scene's PARTICLES pass; the native renderer fades them against the scene's depth. The hook that
// tells the renderer the class is set only while the feature is on, so with it off nothing new runs. The shell map behind the
// menus stays classic. Needs the extension version 16 (else off, one line).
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
		"ground-aligned and alpha-tested particles, snow and heat haze stay classic; the shell map behind the menus stays classic", source,
		enabled == 2 ? " resolveonly (testing aid: nothing is softened)" : "", (double)fade, (double)settings.minDistance, (double)settings.maxDistance,
		settings.constDistance > 0.0f ? " (constant length, testing aid)" : "", streaks ? "soften" : "classic", curves[settings.curve], rules[settings.depthRule],
		(double)settings.glowFloor);
}
#endif

#if RTS_REMASTER_D3D11
// F9 (temporal anti-aliasing, docs\plans\F9-TAA.md): RemasterTAA = Off (default) | On / -remasterTAA on|off,
// RemasterTaaStability / -remasterTaaStability 0..1 (default 0.5), RemasterTaaSharpen / -remasterTaaSharpen 0..1 (default 0.25);
// testing aids -remasterTaaJitter off|8|16, -remasterTaaClip variance|aabb|off, -remasterTaaHistory catmull|bilinear,
// -remasterTaaMotion camera|rigid|full, -remasterTaaReference <n>, -remasterTaaPoint opaque|scene and -remasterTaaWithPostAA. The game arms each scene's TERRAIN pass; the native renderer jitters the opaque world and blends it with
// the previous frames at TRANSLUCENT's begin, so effects, health bars, text and the UI are never touched. The shell map behind
// the menus stays classic. Needs the extension version 20 (else off, one line).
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
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: TAA (%s): stability %g, sharpen %g, jitter %u%s%s%s%s%s; %s; with a render scale it works on the scaled world; screen filters keep the classic frame; the shell map behind the menus stays classic", source,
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
	return s_shadowsOn && s_rendererExt != nullptr && !(TheShell != nullptr && TheShell->isShellActive()) && W3DRemaster_ShadowOptionAllows();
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
	if (!s_shadowsOn || !s_rendererExt || !sceneAllows || (TheShell != nullptr && TheShell->isShellActive()) || !W3DRemaster_ShadowOptionAllows())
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
	if (!s_shadowFrameArmed || !s_rendererExt || count < 0 || (count > 0 && lights == nullptr))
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
		DX8Wrapper_ClassicShadowsReplaced = false;
		DX8Wrapper_ShadowCastOnly = false;	// W5/F5 chunk 4
		DX8Wrapper_ShadowMeshHook = nullptr;
		DX8Wrapper_ShadowReachHook = nullptr;
		s_shadowFrameArmed = false;
		s_shadowCasterMode = 0;
		s_shadowBatchMode = 0;
		s_softOn = false;	// F6
		s_softClassSent = 0;
		DX8Wrapper_SoftParticleClassHook = nullptr;
		DX8Wrapper_SoftParticleClass = 0;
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
	W3DRemaster_ApplyTaa();	// F9
	if (s_renderScaleOn || s_f3On || s_taaPointScene)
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
	if (created && (TheGlobalData->m_remasterTaa != 0 || TheGlobalData->m_remasterTaaSwitch.compareNoCase("on") == 0))
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: RemasterTAA (-remasterTAA) needs the native renderer's extension (version 20); off");
#endif
}

void W3DRemaster_InstallDeviceHook()
{
	DX8Wrapper_DeviceHook = W3DRemaster_DeviceHook;
}

void W3DRemaster_MarkPass(W3DRemasterPass pass, bool begin)
{
#if RTS_REMASTER_D3D11
	if (s_rendererExt)
	{
		s_rendererExt->MarkPass((RemasterPass)pass, begin ? TRUE : FALSE);
		// F6: each scene's PARTICLES pass is armed for the soft particles (not behind the menus: the shell map stays classic)
		if (s_softOn && begin && pass == W3DREMASTER_PASS_PARTICLES && !(TheShell != nullptr && TheShell->isShellActive()))
			s_rendererExt->SetSoftParticleFrame(TRUE);
		// F9: each scene's TERRAIN pass arms TAA (not behind the menus: the shell map stays classic)
		if (s_taaOn && begin && pass == W3DREMASTER_PASS_TERRAIN && !(TheShell != nullptr && TheShell->isShellActive()))
		{
			// (chunk 3f: a camera jump since the last frame, W3DView::lookAt, is a CUT: the history is thrown away)
			UINT flags = (TheGameLogic != nullptr && TheGameLogic->isInGame() && TheGameLogic->isGamePaused()) ? (UINT)REMASTER_TAA_FRAME_STILL : 0u;
			if (DX8Wrapper_CameraCuts != s_taaCameraCuts)
			{
				s_taaCameraCuts = DX8Wrapper_CameraCuts;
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
		else
			return 0;
	}
	const UINT needed = view >= REMASTER_DEBUG_VIEW_SOFT_DEPTH ? 16 : view == REMASTER_DEBUG_VIEW_SHADOW ? 13 : view >= REMASTER_DEBUG_VIEW_BLOOM ? 10 : view == REMASTER_DEBUG_VIEW_HDR ? 3 : 2;
	if (!s_rendererExt || s_rendererExt->Version() < needed)
		return -1;
	s_rendererExt->SetDebugView(view);
	return 1;
#else
	(void)name;
	return -1;
#endif
}
