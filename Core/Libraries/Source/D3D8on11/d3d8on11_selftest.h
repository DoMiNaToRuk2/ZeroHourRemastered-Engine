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

// D3D8on11: private access the native device gives to -d3d8on11SelfTest (milestone M3).
// IDirect3DDevice8::QueryInterface(IID_D3D8on11SelfTestAccess) returns a SelfTestAccess* (not reference
// counted, valid while the device lives). Other devices (System32 D3D8, the proxy) return E_NOINTERFACE.

#pragma once

#include <d3d8.h>
#include <map>
#include <string>
#include <vector>

namespace d3d8on11
{

// {6F1D2C83-5B0E-4E57-9A43-0D8B1C3E7A21}
static const GUID IID_D3D8on11SelfTestAccess = { 0x6f1d2c83, 0x5b0e, 0x4e57, { 0x9a, 0x43, 0x0d, 0x8b, 0x1c, 0x3e, 0x7a, 0x21 } };

class SelfTestAccess
{
public:
	/// Reads one level of the D3D11 copy of a texture (rows tightly packed in the DXGI format) and builds the
	/// bytes the upload path should have produced from the D3D8 CPU copy. False with an error if there is no GPU copy.
	virtual bool ReadTextureLevel(IDirect3DBaseTexture8* texture, UINT face, UINT level, std::vector<unsigned char>& gpu,
		std::vector<unsigned char>& expected, std::string& error) = 0;

	/// Point-samples every texel of level 0 of a 2D texture on the GPU (Texture2D.Load into a B8G8R8A8 target)
	/// and returns them as D3DCOLOR (A8R8G8B8), row by row.
	virtual bool SampleTexture(IDirect3DTexture8* texture, std::vector<DWORD>& argb, std::string& error) = 0;

	/// Reads the D3D11 copy of a vertex or index buffer and returns the CPU copy next to it.
	virtual bool ReadBuffer(IDirect3DResource8* buffer, std::vector<unsigned char>& gpu, std::vector<unsigned char>& cpu, std::string& error) = 0;

	/// DXGI format chosen for a texture, for the report.
	virtual std::string DescribeTexture(IDirect3DBaseTexture8* texture) = 0;

	/// Drains the debug layer and returns the number of errors and warnings seen since the device was created.
	virtual void DebugCounts(unsigned long long& errors, unsigned long long& warnings) = 0;

	/// Resource counters (ResourceStats) as one line.
	virtual std::string StatsLine() = 0;

	/// W1: turns the pass-sequence log off while the self-test times the pass markers (on again with true).
	virtual void SetPassLogging(bool on) = 0;

	/// W2: reads the scene depth the last OPAQUE end produced (IRemasterD3D11Ext::GetSceneDepth's linearDepth), row by row.
	virtual bool ReadSceneDepth(std::vector<float>& linear, UINT& width, UINT& height, std::string& error) = 0;

	/// Phase 6 prerequisite 2: the CPU copy of a texture of this device: -1 not one of its textures, 0 held, 1 dropped
	/// (IRemasterD3D11Ext::DropTextureCpuCopy), 2 read back after a drop and kept. With makeGpuCopy the D3D11 copy is made
	/// first (as the first draw with the texture makes it), which drops a CPU copy that may be dropped.
	virtual int TextureCpuState(IDirect3DBaseTexture8* texture, bool makeGpuCopy) = 0;

	/// W3c (G53): every sample of a rectangle (at most 8192 pixels) of the colour target bound now (the back buffer, or the
	/// world target inside WORLD), as RGBA floats: rgba[((y * width + x) * samples + s) * 4 + c]. 8-bit targets read 0..1.
	virtual bool ReadTargetSamples(UINT x, UINT y, UINT width, UINT height, std::vector<float>& rgba, UINT& samples, std::string& error) = 0;

	/// G64 chunk 2: on (true) every later MSAA blend fix-up compares its area average (pass 2's scratch, where it is valid) with
	/// ResolveSubresource's FP16 average of the same pixels; off (false) stops and returns the counts: pixels compared,
	/// bit-identical, within 1 FP16 ULP (not identical), more than 1 ULP, the largest ULP distance.
	virtual void MsaaAverageCheck(bool on, unsigned long long counts[5]) = 0;

	/// F9 (diagnostics for ext.taa.object / ext.taa.skin): one line with TAA's moving-mesh counters and, at (x, y) of the last
	/// TAA pass, the closest depth and the packed object motion it kept (0 = camera motion only). False with an error when TAA
	/// has not run.
	virtual bool TaaProbe(UINT x, UINT y, std::string& line) = 0;
};

/// One line of the draw self-test report (d3d8on11_selftest_draw.cpp, milestone M5).
struct DrawTestLine
{
	std::string key;
	std::string value;
	bool fail;
};

/// Draws the fixed-function cases (texture stage operations and arguments, samplers, texgen and texture transforms,
/// fog, bump mapping, cube textures) into small images and reads them back. On D3D8 (native == false) into a lockable
/// render target, on d3d11native into the back buffer. With a reference (draw.<case> lines of a D3D8 report) every image
/// is compared pixel by pixel.
void RunDrawTests(IDirect3DDevice8* device, bool native, const std::map<std::string, std::string>& reference, bool haveReference,
	std::vector<DrawTestLine>& out);

/// M8: the port the legacy shader registry has for a D3D8 token-stream hash (d3d8on11_legacy.cpp), or nullptr.
const char* LegacyRegistryName(unsigned long long hash, bool vertex);

/// M8: a shader file the game handed to D3D8on11_SelfTestShaderFile (the token stream as loaded), or nullptr.
const std::vector<DWORD>* SelfTestShaderFile(const std::string& name);

/// F8 chunk 3b: the game's standing-water (DFFC98B0) or river (63222F72) pixel shader, assembled from W3DWater.cpp's string as
/// the game does (d3d8on11_selftest_draw.cpp); 0 if it could not be made. The caller deletes it (DeletePixelShader).
DWORD SelfTestCreateGameWaterPS(IDirect3DDevice8* dev, bool river);

} // namespace d3d8on11
