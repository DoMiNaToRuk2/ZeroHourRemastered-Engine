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

// D3D8on11 native renderer: CPU time per section of the draw and present paths (-d3d11Profile <file>, gap G17).
// Off unless the switch is given; then each section costs two QueryPerformanceCounter calls.

#pragma once

#include <windows.h>

namespace d3d8on11
{

enum ProfileSection
{
	PROF_DRAW,	///< a whole Draw*Primitive* call (includes the four sections below; the rest is binding, ring copies and the D3D11 draw)
	PROF_PREPARE,	///< PrepareDraw: shader/layout selection, binding, viewport, the three state builders below
	PROF_VS_CONSTANTS,	///< ApplyVertexConstants: matrices, lights, fog, compare and upload of the vertex constant buffer
	PROF_OUTPUT_STATE,	///< ApplyOutputState: blend, depth-stencil and rasterizer state lookups
	PROF_PIXEL_STATE,	///< ApplyPixelState: texture stages, textures, samplers, pixel constant buffer
	PROF_BUFFER_UPLOAD,	///< vertex/index buffer Unlock (copy of the CPU shadow to the D3D11 buffer)
	PROF_TEXTURE_UPLOAD,	///< texture/surface Unlock (UpdateSubresource, format conversion)
	PROF_PRESENT_COPY,	///< Present: MSAA resolve and copy to the swap chain buffer
	PROF_PRESENT,	///< Present: IDXGISwapChain::Present
	PROF_PRESENT_WAIT,	///< Present: wait on the frame latency object
	PROF_TEXTURE_CREATE,	///< M10b: CreateTexture2D of a texture's D3D11 copy (inside texupload when the first upload makes it)
	PROF_TARGETS,	///< M10b: SetRenderTarget, Clear, CopyRects, UpdateTexture, GetFrontBuffer, LockRect/UnlockRect of GPU surfaces
	PROF_COUNT
};

struct Profiler
{
	bool enabled = false;
	unsigned long long ticks[PROF_COUNT] = {};
	unsigned long long calls[PROF_COUNT] = {};
	unsigned long long vsUploads = 0;	///< vertex constant buffer uploads (constants changed since the previous draw)
	unsigned long long psUploads = 0;	///< pixel constant buffer uploads
	LARGE_INTEGER first = {};	///< first present
	LARGE_INTEGER last = {};	///< latest present
	unsigned long long frames = 0;	///< presents since the first one
	bool fileStarted = false;	///< the profile file was truncated and got its header
};

/// Column names of the profile file, in ProfileSection order
inline const char* ProfileSectionName(int s)
{
	static const char* const names[PROF_COUNT] = { "draw", "prepare", "vsconst", "output", "pixel", "bufupload", "texupload",
		"presentcopy", "present", "presentwait", "texcreate", "targets" };
	return (s >= 0 && s < PROF_COUNT) ? names[s] : "?";
}

class ProfileScope
{
public:
	ProfileScope(Profiler& p, ProfileSection s)
		: m_p(p.enabled ? &p : nullptr)
		, m_s(s)
	{
		if (m_p)
			QueryPerformanceCounter(&m_t0);
	}
	~ProfileScope()
	{
		if (m_p)
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			m_p->ticks[m_s] += (unsigned long long)(t.QuadPart - m_t0.QuadPart);
			++m_p->calls[m_s];
		}
	}

private:
	Profiler* m_p;
	ProfileSection m_s;
	LARGE_INTEGER m_t0 = {};
};

} // namespace d3d8on11
