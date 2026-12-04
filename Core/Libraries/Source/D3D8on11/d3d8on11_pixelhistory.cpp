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

// D3D8on11 testing aid -d3d11PixelHistory x,y (G53, docs\DX11_DESIGN.md section 0.40): the history of one pixel through
// a frame. Before every draw, Clear, target change and Present, every sample of that pixel of the bound colour target (the
// back buffer or the W3 world target; a texture target is noted, not read) is copied into one column of a small float
// texture (shaders/pixelhistory.hlsl), labelled with the event that wrote it (the draw's states). At Present the column
// block is read back once. A frame is written to the log (-d3d8trace's .log) when it gives the same history as the frame
// before it (a paused, settled view), at most four times and only when it differs from the last one written. Off unless
// the switch is given; then the only cost elsewhere is one test per draw, Clear and target change.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "worldtarget_vs.h"
#include "pixelhistory_ps.h"
#include "pixelhistory_ms_ps.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace d3d8on11
{

namespace
{

template <typename T>
void SafeRelease(T*& p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

const UINT PH_MAX = 8192;	// events per frame
const UINT PH_ROWS = 8;	// samples

} // namespace

void NativeDevice8::PixelHistoryInit()
{
	const char* spec = GetConfig().pixelHistory.c_str();
	int x = -1, y = -1;
	if (spec[0] && sscanf(spec, "%d,%d", &x, &y) == 2 && x >= 0 && y >= 0)
	{
		m_phEnabled = true;
		m_phX = x;
		m_phY = y;
		Log("D3D8on11: pixel history of pixel (%d, %d) (-d3d11PixelHistory, testing aid): written for a frame that repeats the one before it", x, y);
	}
	else if (spec[0])
	{
		Log("D3D8on11: -d3d11PixelHistory '%s' not understood (x,y expected); off", spec);
	}
}

bool NativeDevice8::PixelHistoryEnsure()
{
	if (m_phFailed)
		return false;
	if (m_phRT)
		return true;
	HRESULT hr = m_device->CreateVertexShader(g_worldtarget_vs, sizeof(g_worldtarget_vs), nullptr, &m_phVS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_pixelhistory_ps, sizeof(g_pixelhistory_ps), nullptr, &m_phPS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_pixelhistory_ms_ps, sizeof(g_pixelhistory_ms_ps), nullptr, &m_phPSMS);
	if (SUCCEEDED(hr))
	{
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = 16;
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		const int c[4] = { m_phX, m_phY, (int)m_sampleCount, 0 };
		D3D11_SUBRESOURCE_DATA init = { c, 0, 0 };
		hr = m_device->CreateBuffer(&bd, &init, &m_phConstants);
	}
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = PH_MAX;
	td.Height = PH_ROWS;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET;
	if (SUCCEEDED(hr))
		hr = m_device->CreateTexture2D(&td, nullptr, &m_phRT);
	if (SUCCEEDED(hr))
		hr = m_device->CreateRenderTargetView(m_phRT, nullptr, &m_phRTV);
	if (SUCCEEDED(hr))
	{
		td.Usage = D3D11_USAGE_STAGING;
		td.BindFlags = 0;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_phStaging);
	}
	if (SUCCEEDED(hr) && m_sceneColor)
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		if (m_sampleCount > 1)
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		}
		else
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
		}
		hr = m_device->CreateShaderResourceView(m_sceneColor, &sd, &m_phSceneSRV);
	}
	if (FAILED(hr) || !m_phSceneSRV)
	{
		Log("D3D8on11: pixel history: objects could not be created (hr 0x%08lX); off", (unsigned long)hr);
		PixelHistoryRelease();
		m_phFailed = true;
		return false;
	}
	m_phEntries.resize(PH_MAX);
	return true;
}

void NativeDevice8::PixelHistorySceneChanged()
{
	if (!m_phSceneSRV)
		return;
	SafeRelease(m_phSceneSRV);
	D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
	sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	if (m_sampleCount > 1)
	{
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
	}
	else
	{
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sd.Texture2D.MipLevels = 1;
	}
	if (!m_sceneColor || FAILED(m_device->CreateShaderResourceView(m_sceneColor, &sd, &m_phSceneSRV)))
	{
		Log("D3D8on11: pixel history: the back buffer's view could not be made again; off");
		PixelHistoryRelease();
		m_phFailed = true;
	}
}

void NativeDevice8::PixelHistoryRelease()
{
	SafeRelease(m_phVS);
	SafeRelease(m_phPS);
	SafeRelease(m_phPSMS);
	SafeRelease(m_phConstants);
	SafeRelease(m_phRTV);
	SafeRelease(m_phRT);
	SafeRelease(m_phStaging);
	SafeRelease(m_phSceneSRV);
	m_phCount = 0;
	m_phFailed = false;
}

void NativeDevice8::PixelHistoryProbe()
{
	// The state left by m_phPending: every sample of the pixel of the bound colour target.
	if (m_lost || !m_context || !PixelHistoryEnsure() || m_phCount >= PH_MAX)
		return;
	PixelHistoryEntry& e = m_phEntries[m_phCount];
	memcpy(e.label, m_phPending, sizeof(e.label));
	ID3D11ShaderResourceView* src = nullptr;
	if (m_targetRTV && m_targetRTV == m_sceneRTV)
	{
		src = m_phSceneSRV;
		e.target = 'B';
	}
	else if (m_targetRTV && m_targetRTV == m_worldRTV && m_worldSRV)
	{
		src = m_worldSRV;
		e.target = 'W';
	}
	else
	{
		e.target = 'T';	// a texture: not read
	}
	if (src)
	{
		const bool ms = m_sampleCount > 1;
		const UINT slot = ms ? 1 : 0;
		ID3D11ShaderResourceView* nulls[16] = {};
		m_context->PSSetShaderResources(0, 16, nulls);
		m_context->OMSetRenderTargets(1, &m_phRTV, nullptr);
		const D3D11_VIEWPORT vp = { (float)m_phCount, 0.0f, 1.0f, (float)PH_ROWS, 0.0f, 1.0f };
		m_context->IASetInputLayout(nullptr);
		m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		m_context->VSSetShader(m_phVS, nullptr, 0);
		m_context->GSSetShader(nullptr, nullptr, 0);
		m_context->PSSetShader(ms ? m_phPSMS : m_phPS, nullptr, 0);
		m_context->PSSetConstantBuffers(0, 1, &m_phConstants);
		m_context->PSSetShaderResources(slot, 1, &src);
		m_context->RSSetState(nullptr);
		m_context->RSSetViewports(1, &vp);
		m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		m_context->OMSetDepthStencilState(nullptr, 0);
		m_context->Draw(3, 0);
		m_context->PSSetShaderResources(slot, 1, nulls);
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
		InvalidateBoundState();
	}
	++m_phCount;
}

void NativeDevice8::PixelHistoryEvent(const char* label)
{
	PixelHistoryProbe();
	strncpy(m_phPending, label, sizeof(m_phPending) - 1);
	m_phPending[sizeof(m_phPending) - 1] = 0;
}

void NativeDevice8::PixelHistoryDraw(D3DPRIMITIVETYPE type, UINT primitiveCount)
{
	PixelHistoryProbe();
	const DWORD* rs = m_renderStates;
	const int pass = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	if (pass >= 0)
		m_phWorldThisFrame = true;
	snprintf(m_phPending, sizeof(m_phPending),
		"draw %llu pass %d prim %u x%u vs %lX ps %lX | ab %lu %lu/%lu op %lu | at %lu %lu ref %lu | z %lu w %lu f %lu | cwe %lX | "
		"s0 c%lu(%lX,%lX) a%lu(%lX,%lX) tex %p | s1 c%lu a%lu tex %p | fog %lu | dither %lu",
		m_draws, pass, (unsigned)type, primitiveCount, (unsigned long)m_vertexShader, (unsigned long)m_pixelShader,
		(unsigned long)rs[D3DRS_ALPHABLENDENABLE], (unsigned long)rs[D3DRS_SRCBLEND], (unsigned long)rs[D3DRS_DESTBLEND], (unsigned long)rs[D3DRS_BLENDOP],
		(unsigned long)rs[D3DRS_ALPHATESTENABLE], (unsigned long)rs[D3DRS_ALPHAFUNC], (unsigned long)rs[D3DRS_ALPHAREF],
		(unsigned long)rs[D3DRS_ZENABLE], (unsigned long)rs[D3DRS_ZWRITEENABLE], (unsigned long)rs[D3DRS_ZFUNC], (unsigned long)rs[D3DRS_COLORWRITEENABLE],
		(unsigned long)m_textureStageStates[0][D3DTSS_COLOROP], (unsigned long)m_textureStageStates[0][D3DTSS_COLORARG1],
		(unsigned long)m_textureStageStates[0][D3DTSS_COLORARG2], (unsigned long)m_textureStageStates[0][D3DTSS_ALPHAOP],
		(unsigned long)m_textureStageStates[0][D3DTSS_ALPHAARG1], (unsigned long)m_textureStageStates[0][D3DTSS_ALPHAARG2], (void*)m_textures[0],
		(unsigned long)m_textureStageStates[1][D3DTSS_COLOROP], (unsigned long)m_textureStageStates[1][D3DTSS_ALPHAOP], (void*)m_textures[1],
		(unsigned long)rs[D3DRS_FOGENABLE], (unsigned long)rs[D3DRS_DITHERENABLE]);
}

void NativeDevice8::PixelHistoryPresent()
{
	PixelHistoryProbe();
	const UINT count = m_phCount;
	m_phCount = 0;
	strcpy(m_phPending, "frame start");
	if (!count || !m_phRT || m_lost)
		return;
	m_context->CopyResource(m_phStaging, m_phRT);
	D3D11_MAPPED_SUBRESOURCE map;
	if (FAILED(m_context->Map(m_phStaging, 0, D3D11_MAP_READ, 0, &map)))
		return;
	const UINT samples = m_sampleCount > 1 ? (m_sampleCount < PH_ROWS ? m_sampleCount : PH_ROWS) : 1;
	// FNV-1a over the values and the labels
	unsigned long long hash = 1469598103934665603ull;
	auto mix = [&hash](const void* p, size_t n) {
		const unsigned char* b = (const unsigned char*)p;
		for (size_t i = 0; i < n; ++i)
		{
			hash ^= b[i];
			hash *= 1099511628211ull;
		}
	};
	for (UINT i = 0; i < count; ++i)
	{
		PixelHistoryEntry& e = m_phEntries[i];
		for (UINT s = 0; s < samples; ++s)
		{
			const float* v = (const float*)((const unsigned char*)map.pData + s * map.RowPitch) + i * 4;
			memcpy(e.value[s], v, sizeof(e.value[s]));
		}
		mix(e.value, sizeof(float) * 4 * samples);
		mix(&e.target, 1);
	}
	m_context->Unmap(m_phStaging, 0);
	// Written for a frame whose values repeat the frame before (a paused, settled view) and for a frame in which the back
	// buffer was read (a capture or a screenshot), at most four times and not twice the same.
	const bool repeats = hash == m_phLastHash && m_phWorldThisFrame;
	const bool read = m_phReadThisFrame;
	m_phReadThisFrame = false;
	m_phWorldThisFrame = false;
	m_phLastHash = hash;
	if (read ? m_phReadLogs >= 8 : (!repeats || hash == m_phLoggedHash || m_phLogs >= 4))
		return;
	if (read)
	{
		++m_phReadLogs;
	}
	else
	{
		m_phLoggedHash = hash;
		++m_phLogs;
	}
	Log("D3D8on11: pixel history (%d, %d), present %llu (%s), %u events, %u sample(s); B = back buffer, W = world target, T = a texture target "
		"(not read); values 0..255 (a float outside 0..1 is shown as it is); only events that changed the pixel are listed:",
		m_phX, m_phY, m_presents, read ? "the back buffer was read" : "repeats the frame before", count, samples);
	for (UINT i = 0; i < count; ++i)
	{
		const PixelHistoryEntry& e = m_phEntries[i];
		bool changed = i == 0 || e.target != m_phEntries[i - 1].target;
		if (!changed)
			changed = memcmp(e.value, m_phEntries[i - 1].value, sizeof(float) * 4 * samples) != 0;
		if (!changed)
			continue;
		char buf[512];
		int n = snprintf(buf, sizeof(buf), "  #%u %c", i, e.target);
		if (e.target != 'T')
		{
			for (UINT s = 0; s < samples && n < (int)sizeof(buf) - 40; ++s)
			{
				n += snprintf(buf + n, sizeof(buf) - n, " [");
				for (int c = 0; c < 4; ++c)
				{
					const float f = e.value[s][c];
					if (f >= 0.0f && f <= 1.0f)
						n += snprintf(buf + n, sizeof(buf) - n, c ? ",%.1f" : "%.1f", f * 255.0f);
					else
						n += snprintf(buf + n, sizeof(buf) - n, c ? ",(%.3f)" : "(%.3f)", f);
				}
				n += snprintf(buf + n, sizeof(buf) - n, "]");
			}
		}
		Log("%s  after: %s", buf, e.label);
	}
}

// W3c (G53): SelfTestAccess::ReadTargetSamples, the self-test's reader of every sample of a rectangle of the colour target
// bound now (rt_world.blendrule). It reuses this aid's objects: one column of the float texture per pixel.
bool NativeDevice8::ReadTargetSamples(UINT x, UINT y, UINT width, UINT height, std::vector<float>& rgba, UINT& samples, std::string& error)
{
	MsaaRunClose();	// G64 chunk 3
	if (m_lost || !m_context || !width || !height || (size_t)width * height > PH_MAX)
	{
		error = "no device, or the rectangle is empty or larger than 8192 pixels";
		return false;
	}
	if (!PixelHistoryEnsure())
	{
		error = "the pixel-history objects could not be created";
		return false;
	}
	ID3D11ShaderResourceView* src = nullptr;
	if (m_targetRTV && m_targetRTV == m_sceneRTV)
		src = m_phSceneSRV;
	else if (m_targetRTV && m_targetRTV == m_worldRTV && m_worldSRV)
		src = m_worldSRV;
	if (!src)
	{
		error = "the bound colour target is neither the back buffer nor the world target";
		return false;
	}
	const bool ms = m_sampleCount > 1;
	samples = ms ? (m_sampleCount < PH_ROWS ? m_sampleCount : PH_ROWS) : 1;
	const UINT slot = ms ? 1 : 0;
	ID3D11ShaderResourceView* nulls[16] = {};
	m_context->PSSetShaderResources(0, 16, nulls);
	m_context->OMSetRenderTargets(1, &m_phRTV, nullptr);
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_phVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(ms ? m_phPSMS : m_phPS, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_phConstants);
	m_context->PSSetShaderResources(slot, 1, &src);
	m_context->RSSetState(nullptr);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);
	for (UINT i = 0; i < width * height; ++i)
	{
		const int c[4] = { (int)(x + i % width), (int)(y + i / width), (int)m_sampleCount, 0 };
		m_context->UpdateSubresource(m_phConstants, 0, nullptr, c, 0, 0);
		const D3D11_VIEWPORT vp = { (float)i, 0.0f, 1.0f, (float)PH_ROWS, 0.0f, 1.0f };
		m_context->RSSetViewports(1, &vp);
		m_context->Draw(3, 0);
	}
	const int c0[4] = { m_phX, m_phY, (int)m_sampleCount, 0 };	// the aid's own pixel again
	m_context->UpdateSubresource(m_phConstants, 0, nullptr, c0, 0, 0);
	m_context->PSSetShaderResources(slot, 1, nulls);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	m_context->CopyResource(m_phStaging, m_phRT);
	D3D11_MAPPED_SUBRESOURCE map;
	if (FAILED(m_context->Map(m_phStaging, 0, D3D11_MAP_READ, 0, &map)))
	{
		error = "Map of the staging texture failed";
		return false;
	}
	rgba.assign((size_t)width * height * samples * 4, 0.0f);
	for (UINT i = 0; i < width * height; ++i)
		for (UINT s = 0; s < samples; ++s)
			memcpy(&rgba[((size_t)i * samples + s) * 4], (const float*)((const unsigned char*)map.pData + s * map.RowPitch) + i * 4, sizeof(float) * 4);
	m_context->Unmap(m_phStaging, 0);
	return true;
}

} // namespace d3d8on11
