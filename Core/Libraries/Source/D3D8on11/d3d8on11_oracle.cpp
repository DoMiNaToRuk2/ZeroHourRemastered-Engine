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

// D3D8on11: format table and the caps oracle. The game picks its render paths and texture formats from
// the D3D8 caps, so d3d11native reports exactly what the real D3D8 device reported on this PC.

#include "d3d8on11_native.h"
#include "d3d8on11_trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace d3d8on11
{

static const char* const s_defaultOracle[] =
{
#include "d3d8on11_oracle_default.inl"
};

bool GetFormatInfo(D3DFORMAT format, FormatInfo& info)
{
	info = FormatInfo{ 0, 0, false };
	switch (format)
	{
	case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_X8L8V8U8: case D3DFMT_Q8W8V8U8: case D3DFMT_V16U16:
	case D3DFMT_W11V11U10: case D3DFMT_A2B10G10R10: case D3DFMT_G16R16: case D3DFMT_INDEX32:
		info.bytesPerPixel = 4; return true;
	case D3DFMT_D32: case D3DFMT_D24S8: case D3DFMT_D24X8: case D3DFMT_D24X4S4:
		info.bytesPerPixel = 4; info.depth = true; return true;
	case D3DFMT_R8G8B8:
		info.bytesPerPixel = 3; return true;
	case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4:
	case D3DFMT_A8R3G3B2: case D3DFMT_A8L8: case D3DFMT_V8U8: case D3DFMT_L6V5U5: case D3DFMT_A8P8: case D3DFMT_INDEX16:
		info.bytesPerPixel = 2; return true;
	case D3DFMT_D16_LOCKABLE: case D3DFMT_D15S1: case D3DFMT_D16:
		info.bytesPerPixel = 2; info.depth = true; return true;
	case D3DFMT_R3G3B2: case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_A4L4: case D3DFMT_P8:
		info.bytesPerPixel = 1; return true;
	case D3DFMT_DXT1:
		info.bytesPerBlock = 8; return true;
	case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5:
		info.bytesPerBlock = 16; return true;
	default:
		return false;
	}
}

unsigned int RowPitch(D3DFORMAT format, unsigned int width)
{
	FormatInfo info;
	if (!GetFormatInfo(format, info))
		return width * 4;
	if (info.bytesPerBlock)
		return ((width + 3) / 4) * info.bytesPerBlock;
	return width * info.bytesPerPixel;
}

unsigned int RowCount(D3DFORMAT format, unsigned int height)
{
	FormatInfo info;
	if (GetFormatInfo(format, info) && info.bytesPerBlock)
		return (height + 3) / 4;
	return height;
}

// Names used by -remasterDumpCaps (W3DRemasterRenderTools.cpp)
static const struct { D3DFORMAT format; const char* name; } s_formatNames[] =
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
};

static const char* FormatName(D3DFORMAT f)
{
	for (const auto& n : s_formatNames)
		if (n.format == f)
			return n.name;
	return nullptr;
}

static const char* TypeName(D3DRESOURCETYPE t)
{
	switch (t)
	{
	case D3DRTYPE_SURFACE: return "SURFACE";
	case D3DRTYPE_TEXTURE: return "TEXTURE";
	case D3DRTYPE_CUBETEXTURE: return "CUBETEXTURE";
	case D3DRTYPE_VOLUMETEXTURE: return "VOLUMETEXTURE";
	default: return nullptr;
	}
}

void CapsOracle::Set(const std::string& key, const std::string& value)
{
	m_values[key] = value;
	if (key == "device.AvailableTextureMem")
	{
		m_textureMem = (UINT)strtoul(value.c_str(), nullptr, 0);
		return;
	}
	if (key.compare(0, 5, "caps.") != 0)
		return;
	const std::string name = key.substr(5);
	const DWORD u = (DWORD)strtoul(value.c_str(), nullptr, 0);
	const float f = (float)atof(value.c_str());
#define ORACLE_U(field) if (name == #field) { m_caps.field = u; return; }
#define ORACLE_F(field) if (name == #field) { m_caps.field = f; return; }
	if (name == "DeviceType") { m_caps.DeviceType = (D3DDEVTYPE)u; return; }
	ORACLE_U(AdapterOrdinal) ORACLE_U(Caps) ORACLE_U(Caps2) ORACLE_U(Caps3) ORACLE_U(PresentationIntervals) ORACLE_U(CursorCaps)
	ORACLE_U(DevCaps) ORACLE_U(PrimitiveMiscCaps) ORACLE_U(RasterCaps) ORACLE_U(ZCmpCaps) ORACLE_U(SrcBlendCaps) ORACLE_U(DestBlendCaps)
	ORACLE_U(AlphaCmpCaps) ORACLE_U(ShadeCaps) ORACLE_U(TextureCaps) ORACLE_U(TextureFilterCaps) ORACLE_U(CubeTextureFilterCaps)
	ORACLE_U(VolumeTextureFilterCaps) ORACLE_U(TextureAddressCaps) ORACLE_U(VolumeTextureAddressCaps) ORACLE_U(LineCaps)
	ORACLE_U(MaxTextureWidth) ORACLE_U(MaxTextureHeight) ORACLE_U(MaxVolumeExtent) ORACLE_U(MaxTextureRepeat)
	ORACLE_U(MaxTextureAspectRatio) ORACLE_U(MaxAnisotropy) ORACLE_F(MaxVertexW)
	ORACLE_F(GuardBandLeft) ORACLE_F(GuardBandTop) ORACLE_F(GuardBandRight) ORACLE_F(GuardBandBottom) ORACLE_F(ExtentsAdjust)
	ORACLE_U(StencilCaps) ORACLE_U(FVFCaps) ORACLE_U(TextureOpCaps) ORACLE_U(MaxTextureBlendStages) ORACLE_U(MaxSimultaneousTextures)
	ORACLE_U(VertexProcessingCaps) ORACLE_U(MaxActiveLights) ORACLE_U(MaxUserClipPlanes) ORACLE_U(MaxVertexBlendMatrices)
	ORACLE_U(MaxVertexBlendMatrixIndex) ORACLE_F(MaxPointSize) ORACLE_U(MaxPrimitiveCount) ORACLE_U(MaxVertexIndex)
	ORACLE_U(MaxStreams) ORACLE_U(MaxStreamStride) ORACLE_U(VertexShaderVersion) ORACLE_U(MaxVertexShaderConst)
	ORACLE_U(PixelShaderVersion) ORACLE_F(MaxPixelShaderValue)
#undef ORACLE_U
#undef ORACLE_F
}

static void SplitLine(const char* line, std::string& key, std::string& value)
{
	const char* eq = strstr(line, " = ");
	if (!eq)
	{
		eq = strchr(line, '=');
		if (!eq)
		{
			key.clear();
			return;
		}
		key.assign(line, eq - line);
		value = eq + 1;
	}
	else
	{
		key.assign(line, eq - line);
		value = eq + 3;
	}
	while (!key.empty() && (key.back() == ' ' || key.back() == '\t'))
		key.pop_back();
	while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' '))
		value.pop_back();
}

void CapsOracle::Load(const char* overrideFile)
{
	std::string key, value;
	for (const char* line : s_defaultOracle)
	{
		SplitLine(line, key, value);
		if (!key.empty())
			Set(key, value);
	}
	if (overrideFile && *overrideFile)
	{
		FILE* f = fopen(overrideFile, "r");
		if (f)
		{
			char buf[512];
			while (fgets(buf, sizeof(buf), f))
			{
				if (buf[0] == '#')
					continue;
				SplitLine(buf, key, value);
				if (!key.empty())
					Set(key, value);
			}
			fclose(f);
			Log("D3D8on11: caps oracle override loaded from %s", overrideFile);
		}
		else
		{
			Log("D3D8on11: caps oracle override %s not found, using the built-in oracle", overrideFile);
		}
	}
}

bool CapsOracle::CheckFormat(D3DFORMAT format, D3DRESOURCETYPE type, DWORD usage) const
{
	const char* fmt = FormatName(format);
	const char* typ = TypeName(type);
	if (!fmt || !typ)
		return false;
	auto lookup = [&](const char* usageName) -> bool
	{
		auto it = m_values.find(std::string("format.") + fmt + "." + typ + "." + usageName);
		return it != m_values.end() && it->second == "yes";
	};
	// Usage bits the matrix does not record (WRITEONLY, SOFTWAREPROCESSING, ...) do not change the answer.
	const DWORD known = D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_DYNAMIC;
	if ((usage & known) == 0)
		return lookup("none");
	if ((usage & D3DUSAGE_RENDERTARGET) && !lookup("RENDERTARGET"))
		return false;
	if ((usage & D3DUSAGE_DEPTHSTENCIL) && !lookup("DEPTHSTENCIL"))
		return false;
	if ((usage & D3DUSAGE_DYNAMIC) && !lookup("DYNAMIC"))
		return false;
	return true;
}

bool CapsOracle::CheckMultiSample(D3DFORMAT format, BOOL windowed, D3DMULTISAMPLE_TYPE type) const
{
	if (type == D3DMULTISAMPLE_NONE)
		return true;
	const char* fmt = FormatName(format);
	if (!fmt)
		return false;
	auto it = m_values.find(std::string("msaa.") + fmt + (windowed ? ".windowed" : ".fullscreen"));
	if (it == m_values.end())
		return false;
	char samples[8];
	snprintf(samples, sizeof(samples), "%d", (int)type);
	const std::string list = " " + it->second + " ";
	return list.find(std::string(" ") + samples + " ") != std::string::npos;
}

bool CapsOracle::CheckDepthMatch(D3DFORMAT rt, D3DFORMAT ds) const
{
	const char* rtName = FormatName(rt);
	const char* dsName = FormatName(ds);
	if (!rtName || !dsName)
		return false;
	auto it = m_values.find(std::string("depthmatch.") + rtName);
	if (it == m_values.end())
		return false;
	const std::string list = " " + it->second + " ";
	return list.find(std::string(" ") + dsName + " ") != std::string::npos;
}

bool CapsOracle::CheckDeviceType(D3DFORMAT backBuffer, BOOL windowed) const
{
	const char* fmt = FormatName(backBuffer);
	if (!fmt)
		return false;
	auto it = m_values.find(std::string("devicetype.") + fmt + (windowed ? ".windowed" : ".fullscreen"));
	return it != m_values.end() && it->second == "yes";
}

} // namespace d3d8on11
