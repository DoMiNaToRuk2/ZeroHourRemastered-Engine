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
#include <stdio.h>
#include <string>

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
	PROF_BUFFER_CREATE,	///< M10b: CreateBuffer of a vertex/index buffer's D3D11 copy (inside bufupload or draw)
	PROF_STATE_CREATE,	///< M10b: input layouts, blend/depth/rasterizer/sampler states, shader resource views, legacy shader objects
	PROF_PASS_MARK,	///< W1: IRemasterD3D11Ext::MarkPass (the pass markers; the scene depth passes are timed apart)
	PROF_SCENE_DEPTH,	///< W2: the scene depth resolve at the end of OPAQUE and the debug view at the end of WORLD (only while wanted)
	PROF_WORLD_TARGET,	///< W3: the world target's copy at WORLD begin and its tonemap pass at WORLD end (only with a separate target)
	PROF_COUNT
};

struct Profiler
{
	bool enabled = false;
	unsigned long long ticks[PROF_COUNT] = {};
	unsigned long long calls[PROF_COUNT] = {};
	unsigned long long vsUploads = 0;	///< vertex constant buffer uploads (constants changed since the previous draw)
	unsigned long long psUploads = 0;	///< pixel constant buffer uploads
	unsigned long long vsMatrixUploads = 0;	///< M10b: FFVSMatrices uploads
	LARGE_INTEGER first = {};	///< first present
	LARGE_INTEGER last = {};	///< latest present
	unsigned long long frames = 0;	///< presents since the first one
	bool fileStarted = false;	///< the profile file was truncated and got its header
	// M10b (G45): per-frame figures for the slow-frame file (<file>.slow.csv)
	unsigned long long frameTicks0[PROF_COUNT] = {};	///< ticks at the end of the previous present
	unsigned long long frameCalls0[PROF_COUNT] = {};
	unsigned long long frameMax[PROF_COUNT] = {};	///< the longest single call of each section in this frame
	unsigned long long frameDraws0 = 0;
	unsigned long long frameBufBytes0[4] = {};	///< ResourceStats::bufferUploadBytesByMode at the start of the frame
	unsigned long long frameBufCalls0[4] = {};
	unsigned long long frameTexBytes0 = 0;
	LARGE_INTEGER frameStart = {};	///< end of the previous present
	std::string slow;	///< lines not yet written
	bool slowStarted = false;
	// M10b (G46): the files stay open (opening and closing them every 600 presents took up to 190 ms on a loaded PC and
	// made slow frames of its own), and each slow frame says where its time went outside D3D8on11
	FILE* file = nullptr;	///< the profile file
	FILE* slowFile = nullptr;	///< <file>.slow.csv
	LARGE_INTEGER sceneStart = {};	///< the frame's first BeginScene (0 until then)
	unsigned long long frameThreadCycles0 = 0;	///< QueryThreadCycleTime of the render thread at the start of the frame
	unsigned long long frameProcessCycles0 = 0;	///< QueryProcessCycleTime at the start of the frame
	LARGE_INTEGER calQpc = {};	///< calibration of the cycle counter against QueryPerformanceCounter
	unsigned long long calTsc = 0;
	unsigned long renderThread = 0;	///< the thread that presents
	// M10b (G44): GPU time per frame (timestamp queries) and pipeline statistics
	double gpuMs = 0.0;	///< sum over the frames read back
	double gpuMaxMs = 0.0;
	unsigned long long gpuFrames = 0;
	unsigned long long gpuDisjoint = 0;	///< frames whose timestamps were unreliable or not read back in time
	unsigned long long vsInvocations = 0, psInvocations = 0, gsInvocations = 0, iaPrimitives = 0, rasterPrimitives = 0;
};

/// Column names of the profile file, in ProfileSection order
inline const char* ProfileSectionName(int s)
{
	static const char* const names[PROF_COUNT] = { "draw", "prepare", "vsconst", "output", "pixel", "bufupload", "texupload",
		"presentcopy", "present", "presentwait", "texcreate", "targets", "bufcreate", "statecreate", "passmark", "scenedepth", "worldtarget" };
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
			const unsigned long long d = (unsigned long long)(t.QuadPart - m_t0.QuadPart);
			m_p->ticks[m_s] += d;
			++m_p->calls[m_s];
			if (d > m_p->frameMax[m_s])
				m_p->frameMax[m_s] = d;
		}
	}

private:
	Profiler* m_p;
	ProfileSection m_s;
	LARGE_INTEGER m_t0 = {};
};

} // namespace d3d8on11
