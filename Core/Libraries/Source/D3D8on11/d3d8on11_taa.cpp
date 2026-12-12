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


// D3D8on11 native renderer, F9 (temporal anti-aliasing, docs\plans\F9-TAA.md, approach A "opaque TAA"): the opaque world is
// drawn each frame from a slightly different sub-pixel position and blended with the previous frames, each moved to where it
// belongs now, so alpha-tested leaves and fences, thin poles, shadow edges and sparkle on metal stop crawling.
//
// The game arms each World pass at TERRAIN's begin (SetTaaFrame). From then until TRANSLUCENT begins, PrepareDraw moves every
// projected draw into the world's target with the scene's depth buffer by this frame's jitter through the D3D11 viewport only.
// At TRANSLUCENT's begin (TaaRun):
//   1. the world's colour is resolved as Present resolves it (or copied without MSAA) into a single-sample input;
//   2. the closest device depth of each pixel is kept (R32_FLOAT, ping-pong with the previous frame's);
//   3. one full-screen pass reprojects each pixel from its depth with the previous frame's view-projection (camera motion),
//      throws away history that was off screen or behind another surface (the previous depth), clips the rest to the current
//      3x3 neighbourhood's colours and blends (shaders\taa.hlsl ps_blend) into the new history;
//   4. the history is written back into the world's target, colour only, inside the 3D view's viewport, with the sharpen.
// Translucent meshes, particles, smoke and fire, the health bars, text and the UI are drawn afterwards on the result without
// jitter, so they never enter the history and never smear.
//
// Chunk 3 (moving objects): the mesh renderer names the mesh whose draws follow (SetTaaObject). Each mesh's world matrix is kept
// from frame to frame; an OPAQUE draw of a rigid or camera-facing mesh whose matrix changed is drawn again into the velocity
// target (TaaObjectAfterDraw: depth EQUAL, so only the samples the draw won; its depth as a tag and its screen motion). The
// closest-depth pass keeps the motion of the closest sample where the tag is still the final depth, and the blend follows it
// instead of the camera's reprojection. Static meshes and the terrain cost nothing more. Skins (infantry, chunk 3b): each frame's
// deformed vertices are copied on the GPU into an arena (TaaSkinCopy); the next frame's redraw reads its previous positions there. A camera jump (more than 20 degrees, a large move, a zoom of the field of
// view) throws the history away even without the game's CUT flag.
// Chunk 3f: the WATER pass's draws (water, its tracks, the lines and rings in that pass) are drawn again into a reactive target
// (TaaReactiveAfterDraw: their own vertex stage, depth LESS_EQUAL, MAX blend); those pixels take at least half of the new frame,
// so water that animates in place does not smear.
// Chunk 3g: OPAQUE decals (blended, no depth write, no mesh name) whose vertices changed since the last frame (TaaDecalAfterDraw:
// the cursor's radius, placement and target decals, moving units' shadow decals) are marked the same way (0.5), and a skin
// without a previous frame is marked with weight 1 (it has no vector and no history of its own).
//
// With the settings off (the default) SetTaaFrame refuses every frame, so the whole cost is one test in MarkPass and one in
// PrepareDraw, and the picture is the classic one by construction.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "taa_vs.h"
#include "taa_depth_ps.h"
#include "taa_depth_ms_ps.h"
#include "taa_blend_ps.h"
#include "taa_write_ps.h"
#include "taa_velocity_vs.h"
#include "taa_velocity_ps.h"
#include "taa_velocity_skin_vs.h"
#include "taa_velocity_trees_vs.h"
#include "taa_reactive_ps.h"
#include "taa_reactive_full_ps.h"
#include "ff_ps_reactive.h"
#include "ff_ps_reactive1.h"
#include "ff_ps_reactive2.h"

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

bool InRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

/// The radical inverse of i in base b (the Halton sequence), in [0, 1)
double Halton(UINT i, UINT b)
{
	double f = 1.0, r = 0.0;
	while (i > 0)
	{
		f /= (double)b;
		r += f * (double)(i % b);
		i /= b;
	}
	return r;
}

void ToDouble(const D3DMATRIX& m, double* d)
{
	const float* f = &m._11;
	for (int i = 0; i < 16; ++i)
		d[i] = (double)f[i];
}

/// r = a x b (row-major, row vectors: v' = v a b)
void Mul(const double* a, const double* b, double* r)
{
	for (int i = 0; i < 4; ++i)
	{
		for (int j = 0; j < 4; ++j)
		{
			double s = 0.0;
			for (int k = 0; k < 4; ++k)
				s += a[i * 4 + k] * b[k * 4 + j];
			r[i * 4 + j] = s;
		}
	}
}

/// Gauss-Jordan with partial pivoting; false for a singular matrix
bool Invert(const double* m, double* inv)
{
	double a[4][8];
	for (int i = 0; i < 4; ++i)
	{
		for (int j = 0; j < 4; ++j)
		{
			a[i][j] = m[i * 4 + j];
			a[i][j + 4] = i == j ? 1.0 : 0.0;
		}
	}
	for (int c = 0; c < 4; ++c)
	{
		int pivot = c;
		for (int r = c + 1; r < 4; ++r)
			if (fabs(a[r][c]) > fabs(a[pivot][c]))
				pivot = r;
		if (fabs(a[pivot][c]) < 1e-300)
			return false;
		if (pivot != c)
			for (int j = 0; j < 8; ++j)
			{
				const double t = a[c][j];
				a[c][j] = a[pivot][j];
				a[pivot][j] = t;
			}
		const double d = a[c][c];
		for (int j = 0; j < 8; ++j)
			a[c][j] /= d;
		for (int r = 0; r < 4; ++r)
		{
			if (r == c)
				continue;
			const double f = a[r][c];
			if (f != 0.0)
				for (int j = 0; j < 8; ++j)
					a[r][j] -= f * a[c][j];
		}
	}
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			inv[i * 4 + j] = a[i][j + 4];
	return true;
}

/// shaders\taa.hlsl TaaConstants
struct TaaConstants
{
	float reproj[4][4];
	float worldW[4];
	float viewport[4];
	float jitter[4];
	float projPrev[4];
	float params[4];
	float params2[4];
	float size[4];
	float params3[4];
	float debug[4];	///< x: RemasterTaaDebugView (chunk 3)
};

/// shaders\taa.hlsl VelocityConstants (chunk 3)
struct VelocityConstants
{
	float prevWvp[16];
	float motionScale[4];
	INT skin[4];	///< vs_velocity_skin (chunk 3b)
	float prevSway[24][4];	///< vs_velocity_trees (chunk 3c); c8..c31 (the wind's sway table uses c9..c29)
};

const char* const s_taaClipNames[REMASTER_TAA_CLIP_COUNT] = { "variance", "off (testing aid)", "aabb (testing aid)" };
const char* const s_taaMotionNames[REMASTER_TAA_MOTION_COUNT] = { "full", "camera only (testing aid)", "camera and rigid meshes (testing aid)" };
const char* const s_taaPointNames[REMASTER_TAA_POINT_COUNT] = { "Translucent's begin", "WorldSceneDone, effects jittered and reactive (testing aid)" };
const char* const s_taaHistoryNames[REMASTER_TAA_HISTORY_COUNT] = { "Catmull-Rom", "bilinear (testing aid)" };
const INT kTaaRedrawBias = 8;	///< depth bias steps (24-bit depth: 8 / 2^24) the velocity redraw is moved toward the camera
const unsigned long long kTaaTreesVsoHash = 0xED7AAC208626763Full;	///< Trees.vso (d3d8on11_legacy.cpp; d3d8on11_shadow.cpp kTreesVsoHash)

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 20

BOOL NativeDevice8::SetTaaSettings(const RemasterTaaSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterTaaSettings))
	{
		LogOnce("taa.settings.size", "SetTaaSettings: wrong size %u (expected %u); the settings are unchanged", settings ? settings->size : 0u,
			(unsigned)sizeof(RemasterTaaSettings));
		return FALSE;
	}
	const RemasterTaaSettings& s = *settings;
	const bool ok = s.enabled <= 1u && InRange(s.stability, 0.0f, 1.0f) && InRange(s.sharpen, 0.0f, 1.0f) && (s.jitter == 0 || s.jitter == 8 || s.jitter == 16)
		&& s.clip < (UINT)REMASTER_TAA_CLIP_COUNT && s.history < (UINT)REMASTER_TAA_HISTORY_COUNT && InRange(s.clipWidth, 0.5f, 4.0f) && s.withPostAA <= 1u
		&& s.debugView < (UINT)REMASTER_TAA_DEBUG_COUNT && s.motion < (UINT)REMASTER_TAA_MOTION_COUNT && (s.reference == 0 || (s.reference >= 2 && s.reference <= 256))
		&& s.point < (UINT)REMASTER_TAA_POINT_COUNT;
	if (!ok)
	{
		LogOnce("taa.settings.invalid", "SetTaaSettings: refused (enabled %u, stability %g, sharpen %g, jitter %u, clip %u, history %u, clip width %g, post-AA %u, "
			"debug %u, motion %u, reference %u, point %u); the settings are unchanged", s.enabled, (double)s.stability, (double)s.sharpen, s.jitter, s.clip, s.history,
			(double)s.clipWidth, s.withPostAA, s.debugView, s.motion, s.reference, s.point);
		return FALSE;
	}
	if (memcmp(&s, &m_taaSettings, sizeof(s)) != 0)
	{
		Log("D3D8on11: TAA: %s, stability %g (new frame weight %g), sharpen %g, jitter %s%u, clip %s (%g sigma), history %s, motion %s, at %s%s%s%s", s.enabled ? "on" : "off",
			(double)s.stability, (double)(0.2f - 0.15f * s.stability), (double)s.sharpen, s.jitter ? "Halton(2,3) x" : "off (testing aid) ", s.jitter,
			s_taaClipNames[s.clip], (double)s.clipWidth, s_taaHistoryNames[s.history], s_taaMotionNames[s.motion], s_taaPointNames[s.point],
			s.reference ? ", paused reference: an equal average of the first frames (testing aid)" : "", s.withPostAA ? ", post-AA kept after TAA (testing aid)" : "",
			s.debugView == REMASTER_TAA_DEBUG_VELOCITY ? ", debug view: velocity (testing aid)" : (s.debugView == REMASTER_TAA_DEBUG_AGE ? ", debug view: history age (testing aid)"
			: (s.debugView == REMASTER_TAA_DEBUG_REACTIVE ? ", debug view: reactive mask (testing aid)" : "")));
		const bool wasOn = m_taaSettings.enabled != 0;
		m_taaSettings = s;
		if (!s.enabled && wasOn)
			ReleaseTaa();	// gives the memory back (and the mesh table)
		m_taaHistoryValid = false;
		m_taaIndex = 0;
	}
	if (!s.enabled)
	{
		m_taaArmed = false;
		m_taaJitterActive = false;
		m_taaObjectSet = false;
	}
	return TRUE;
}

BOOL NativeDevice8::SetTaaFrame(UINT flags)
{
	m_taaArmed = false;
	m_taaStill = false;
	m_taaJitterActive = false;
	m_taaCaptured = false;
	m_taaAfterTranslucent = false;
	m_taaObjectSet = false;
	m_taaVelocityUsed = false;
	m_taaReactiveUsed = false;
	if (!m_taaSettings.enabled)
	{
		m_taaWasStill = false;
		return FALSE;
	}
	if ((m_passOpen & (1u << REMASTER_PASS_WORLD)) && m_taaRanWorldPass == m_passBegins[REMASTER_PASS_WORLD])
	{
		// A second view in the same World pass: it is drawn classic, and the first view's history is kept
		++m_taaRefused;
		LogOnce("taa.frame.secondview", "TAA: a second Terrain pass in one World pass at present %llu (a second view); it is drawn classic (counted)", m_presents);
		// m_taaWasStill is left as the first view set it this frame (clearing it would restart the reference aid every frame)
		return FALSE;
	}
	const char* why = nullptr;
	if (flags & ~(UINT)REMASTER_TAA_FRAME_ALL)
		why = "unknown flags";
	else if (m_taaFailed)
		why = "the objects could not be created";
	else if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
		why = "the device is not ready";
	else if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth == 0 || m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_TERRAIN)
		why = "not inside a Terrain pass of the World pass";
	else if (m_renderTarget != m_backBuffer)
		why = "the world is drawn into a texture (a screen filter)";
	else if (!TaaTargetOk())
		why = "the depth target is not the world's depth buffer";
	if (why)
	{
		++m_taaRefused;
		char key[64];
		snprintf(key, sizeof(key), "taa.frame.refused.%s", why);
		LogOnce(key, "TAA: SetTaaFrame refused at present %llu: %s; that frame is classic and the history starts again (counted)", m_presents, why);
		TaaReset(nullptr);
		m_taaWasStill = false;
		return FALSE;
	}
	// Chunk 4: TAA at a render scale works at the scaled world's size; a new size or depth buffer (the scale turned on, off or
	// changed) makes the targets again
	if (m_taaDepthFor && (m_taaWidth != TaaWidth() || m_taaHeight != TaaHeight() || m_taaDepthFor != TaaDepthTexture()))
	{
		Log("D3D8on11: TAA: the world's size changed (%ux%u to %ux%u%s); the targets are made again", m_taaWidth, m_taaHeight, TaaWidth(), TaaHeight(),
			TaaDepthTexture() != m_sceneDepth ? ", render scale" : "");
		ReleaseTaa();
	}
	// The reference aid averages the still run from its first frame: the first still frame after moving ones starts the history
	// again (else the moving history seeds the average and the jitter continues mid-cycle)
	const bool stillFlag = (flags & REMASTER_TAA_FRAME_STILL) != 0;
	const bool referenceStart = m_taaSettings.reference && stillFlag && !m_taaWasStill;
	m_taaWasStill = stillFlag;
	if ((flags & REMASTER_TAA_FRAME_CUT) || referenceStart)
	{
		++m_taaCuts;
		TaaReset(nullptr);
	}
	// The jitter: none in the first frame after a reset (so it equals the classic frame), then the Halton(2,3) sequence (in a
	// still frame with the reference aid, n points of it).
	m_taaJitter[0] = m_taaJitter[1] = 0.0f;
	const UINT jitterLength = (m_taaSettings.reference && (flags & REMASTER_TAA_FRAME_STILL)) ? m_taaSettings.reference : m_taaSettings.jitter;
	if (jitterLength && m_taaIndex > 0)
	{
		const UINT k = (m_taaIndex - 1) % jitterLength + 1;
		m_taaJitter[0] = (float)(Halton(k, 2) - 0.5);
		m_taaJitter[1] = (float)(Halton(k, 3) - 0.5);
	}
	m_taaArmed = true;
	m_taaJitterActive = true;
	m_taaStill = (flags & REMASTER_TAA_FRAME_STILL) != 0;
	++m_taaFrames;
	// Chunk 3: meshes not drawn for two frames leave the table (every 64 frames; a runaway table is emptied)
	if (m_taaObjects.size() > m_taaObjectsPeak)
		m_taaObjectsPeak = m_taaObjects.size();
	if (m_taaObjects.size() > 50000)
	{
		LogOnce("taa.objects.full", "TAA: the mesh table passed 50000 entries at present %llu; it is emptied (those meshes move with the camera for a frame)", m_presents);
		m_taaObjects.clear();
	}
	else if ((m_taaFrames & 63u) == 0)
	{
		for (auto it = m_taaObjects.begin(); it != m_taaObjects.end();)
			it = it->second.frame[0] + 2 < m_taaFrames ? m_taaObjects.erase(it) : std::next(it);
	}
	return TRUE;
}

BOOL NativeDevice8::SetTaaObject(const RemasterTaaObject* object)
{
	++m_taaObjectCalls;
	if (!object)
	{
		m_taaObjectSet = false;
		return TRUE;
	}
	if (object->size != sizeof(RemasterTaaObject) || object->kind < (UINT)REMASTER_TAA_OBJECT_RIGID || object->kind >= (UINT)REMASTER_TAA_OBJECT_KIND_COUNT
		|| object->id == 0 || object->reserved[0] != 0 || object->reserved[1] != 0 || !m_taaSettings.enabled)
	{
		LogOnce("taa.object.refused", "SetTaaObject: refused (size %u, kind %u, id %s, TAA %s); the draws that follow move with the camera only",
			object->size, object->kind, object->id ? "set" : "0", m_taaSettings.enabled ? "on" : "off");
		m_taaObjectSet = false;
		return FALSE;
	}
	m_taaObject = *object;
	m_taaObjectSet = m_taaArmed;	// outside an armed frame nothing is redrawn
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::TaaAtMarker(RemasterPass pass, BOOL begin)
{
	// Only called while armed.
	if (pass == REMASTER_PASS_OPAQUE && begin)
	{
		// The camera is applied inside WORLD before the terrain; OPAQUE's begin is the first marker that sees it (W2's rule).
		m_taaView = Transform(D3DTS_VIEW);
		m_taaProj = Transform(D3DTS_PROJECTION);
		m_taaViewport = m_viewport;
		m_taaCaptured = true;
		return;
	}
	if (pass == REMASTER_PASS_TRANSLUCENT && begin && m_taaSettings.point == (UINT)REMASTER_TAA_POINT_SCENE)
	{
		// Chunk 4 boards (approach B): the jitter goes on through the effects; TAA runs at WorldSceneDone (TaaAtSceneDone)
		m_taaAfterTranslucent = true;
		m_taaObjectSet = false;
		return;
	}
	if (pass == REMASTER_PASS_TRANSLUCENT && begin)
	{
		m_taaJitterActive = false;
		m_taaObjectSet = false;
		{
			ProfileScope prof(m_profile, PROF_WORLD_TARGET);
			TaaRun();
		}
		m_taaArmed = false;
		return;
	}
	if (pass == REMASTER_PASS_WORLD && !begin)
	{
		// The World pass ended without a Translucent pass (point scene: without WorldSceneDone): nothing was blended, and the
		// history no longer matches.
		++m_taaSkipped;
		if (m_taaSettings.point == (UINT)REMASTER_TAA_POINT_SCENE)
			LogOnce("taa.noscenedone", "TAA: a World pass ended without WorldSceneDone at present %llu (point scene); the history starts again (counted)", m_presents);
		else
			LogOnce("taa.notranslucent", "TAA: a World pass ended without a Translucent pass at present %llu; the history starts again (counted)", m_presents);
		TaaReset(nullptr);
		m_taaArmed = false;
		m_taaJitterActive = false;
		m_taaObjectSet = false;
		m_taaAfterTranslucent = false;
	}
}

// Chunk 4 boards (approach B, -remasterTaaPoint scene): TAA at WorldSceneDone, before the HDR curve, bloom and a render scale's
// end; everything drawn since TERRAIN's begin (effects included) was jittered, and the effects were marked reactive.
void NativeDevice8::TaaAtSceneDone()
{
	if (!m_taaArmed || m_taaSettings.point != (UINT)REMASTER_TAA_POINT_SCENE || !(m_passOpen & (1u << REMASTER_PASS_WORLD)))
		return;
	m_taaJitterActive = false;
	m_taaObjectSet = false;
	m_taaAfterTranslucent = false;
	const unsigned long long runs = m_taaRuns;
	{
		ProfileScope prof(m_profile, PROF_WORLD_TARGET);
		TaaRun();
	}
	if (m_taaRuns != runs)
		++m_taaSceneRuns;
	m_taaArmed = false;
}

// Chunk 4 (render scale): the first size-dependent object made notes the world's size and depth buffer; the others are made to
// match, and a change releases them all (SetTaaFrame)
void NativeDevice8::TaaNoteSize()
{
	if (m_taaDepthFor)
		return;
	m_taaDepthFor = TaaDepthTexture();
	m_taaWidth = TaaWidth();
	m_taaHeight = TaaHeight();
}

void NativeDevice8::TaaReset(const char* why)
{
	if (m_taaHistoryValid)
		++m_taaResets;
	m_taaHistoryValid = false;
	m_taaIndex = 0;
	if (why)
		LogOnce(why, "TAA: the history starts again (%s) at present %llu", why, m_presents);
}

void NativeDevice8::TaaRun()
{
	const char* why = nullptr;
	if (!m_taaCaptured)
		why = "no Opaque pass before Translucent (or WorldSceneDone)";
	else if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
		why = "the device is not ready";
	else if (!TaaTargetOk() || (m_taaDepthFor && (m_taaWidth != TaaWidth() || m_taaHeight != TaaHeight() || m_taaDepthFor != TaaDepthTexture())))
		why = "another target at Translucent's begin (or WorldSceneDone)";
	const D3DMATRIX& p = m_taaProj;
	if (!why && p._34 == 0.0f)
		why = "the projection is not a perspective one";
	const bool hdr = m_worldActive && !m_worldTwin && m_worldFormat != DXGI_FORMAT_B8G8R8A8_UNORM;	// (the scaled 8-bit world is not)
	ID3D11Texture2D* const source = m_worldActive ? m_worldColor : m_sceneColor;
	ID3D11RenderTargetView* const target = m_worldActive ? m_worldRTV : m_sceneRTV;
	if (!why && (!source || !target || target != m_targetRTV))
		why = "the world's target is not bound";
	const DXGI_FORMAT inputFormat = hdr ? m_worldFormat : DXGI_FORMAT_B8G8R8A8_TYPELESS;
	if (!why && !TaaEnsureObjects(inputFormat))
		why = "the objects could not be created";
	double view[16], proj[16], vp[16], inv[16];
	if (!why)
	{
		ToDouble(m_taaView, view);
		ToDouble(p, proj);
		Mul(view, proj, vp);
		if (!Invert(vp, inv))
			why = "the view-projection cannot be inverted";
	}
	if (why)
	{
		++m_taaSkipped;
		char key[80];
		snprintf(key, sizeof(key), "taa.run.skipped.%s", why);
		LogOnce(key, "TAA: skipped at present %llu: %s; that frame is classic and the history starts again (counted)", m_presents, why);
		TaaReset(nullptr);
		return;
	}
	const D3DVIEWPORT8& v = m_taaViewport;
	// Chunk 4: the 3D view in the target's pixels (the scaled world's at a render scale, as PrepareDraw sets the D3D11 viewport)
	const double scaleX = (double)TaaWidth() / (double)m_pp.BackBufferWidth, scaleY = (double)TaaHeight() / (double)m_pp.BackBufferHeight;
	const float vX = (float)(v.X * scaleX), vY = (float)(v.Y * scaleY), vW = (float)((v.Width ? v.Width : 1) * scaleX), vH = (float)((v.Height ? v.Height : 1) * scaleY);
	if (m_taaHistoryValid && memcmp(&v, &m_taaPrevViewport, sizeof(v)) != 0)
		TaaReset(nullptr);	// the 3D view's viewport changed (a resize of the view): no history
	// Chunk 3: a camera jump the game did not flag (the minimap, a bookmark, a scripted cut): the camera turned by more than 20
	// degrees, moved by more than half its height (at least 150 units) or changed its field of view by more than 5% in one frame
	double camera[6] = {};
	{
		double invView[16];
		if (Invert(view, invView))
		{
			for (int k = 0; k < 3; ++k)
			{
				camera[k] = invView[12 + k];	// the position (row 3)
				camera[3 + k] = invView[8 + k];	// the forward vector (row 2)
			}
			const double fl = sqrt(camera[3] * camera[3] + camera[4] * camera[4] + camera[5] * camera[5]);
			if (fl > 0.0)
				for (int k = 3; k < 6; ++k)
					camera[k] /= fl;
		}
	}
	if (m_taaHistoryValid)
	{
		const double dx = camera[0] - m_taaPrevCamera[0], dy = camera[1] - m_taaPrevCamera[1], dz = camera[2] - m_taaPrevCamera[2];
		const double moved = sqrt(dx * dx + dy * dy + dz * dz);
		const double cosTurn = camera[3] * m_taaPrevCamera[3] + camera[4] * m_taaPrevCamera[4] + camera[5] * m_taaPrevCamera[5];
		const double fovRatio = m_taaPrevProj._22 != 0.0f ? (double)p._22 / (double)m_taaPrevProj._22 : 1.0;
		const double limit = fabs(camera[2]) * 0.5 > 150.0 ? fabs(camera[2]) * 0.5 : 150.0;
		if (moved > limit || cosTurn < 0.93969262 || fovRatio > 1.05 || fovRatio < 1.0 / 1.05)
		{
			++m_taaAutoCuts;
			TaaReset(nullptr);
		}
	}
	memcpy(m_taaPrevCamera, camera, sizeof(camera));

	// The constants
	TaaConstants c = {};
	double m[16];
	if (m_taaHistoryValid)
		Mul(inv, m_taaPrevViewProj, m);	// current NDC -> world (homogeneous) -> previous clip
	else
		memcpy(m, inv, sizeof(m));
	for (int j = 0; j < 4; ++j)
	{
		for (int i = 0; i < 4; ++i)
			c.reproj[j][i] = (float)m[i * 4 + j];
		c.worldW[j] = (float)inv[j * 4 + 3];
	}
	c.viewport[0] = vX;
	c.viewport[1] = vY;
	c.viewport[2] = vW;
	c.viewport[3] = vH;
	c.jitter[0] = m_taaJitter[0];
	c.jitter[1] = m_taaJitter[1];
	c.jitter[2] = v.MinZ;
	c.jitter[3] = v.MaxZ > v.MinZ ? 1.0f / (v.MaxZ - v.MinZ) : 1.0f;
	const D3DMATRIX& pp = m_taaPrevProj;
	c.projPrev[0] = pp._33;
	c.projPrev[1] = pp._34;
	c.projPrev[2] = pp._43;
	c.projPrev[3] = pp._44;
	c.params[0] = 0.2f - 0.15f * m_taaSettings.stability;
	c.params[1] = m_taaHistoryValid ? 1.0f : 0.0f;
	c.params[2] = hdr ? 1.0f : 0.0f;
	c.params[3] = (float)m_sampleCount;
	c.params2[0] = m_taaSettings.sharpen;
	c.params2[1] = m_taaSettings.clipWidth;
	c.params2[2] = m_taaSettings.clip == REMASTER_TAA_CLIP_OFF ? 1.0f : (m_taaSettings.clip == REMASTER_TAA_CLIP_AABB ? 2.0f : 0.0f);
	c.params2[3] = m_taaSettings.history == REMASTER_TAA_HISTORY_BILINEAR ? 1.0f : 0.0f;
	c.size[0] = (float)m_taaWidth;
	c.size[1] = (float)m_taaHeight;
	c.size[2] = 1.0f / (float)m_taaWidth;
	c.size[3] = 1.0f / (float)m_taaHeight;
	// A still frame: the game paused and the camera exactly where it was (any camera move returns to the normal blend)
	const bool still = m_taaStill && m_taaHistoryValid && memcmp(vp, m_taaPrevViewProj, sizeof(vp)) == 0;
	if (still)
		++m_taaStillFrames;
	c.params3[0] = 1.0f / 32.0f;
	c.params3[1] = still ? 1.0f : 0.0f;
	c.params3[2] = 0.04f;
	c.params3[3] = 32.0f;
	if (still && m_taaSettings.reference)
	{
		// The reference aid: no clip and no still floor, so the first n frames are averaged equally (1/2, 1/3, ... 1/n; the age
		// stops at n - 1)
		c.params2[2] = 1.0f;
		c.params3[0] = 0.0f;
		c.params3[3] = (float)(m_taaSettings.reference - 1);
	}
	c.debug[0] = (float)m_taaSettings.debugView;
	// The vertex stage's D3D9 half-pixel offset in NDC (shaders/ff.hlsl g_pixelOffset): half a D3D8 pixel, also at a render scale
	c.debug[1] = 1.0f / (float)(v.Width ? v.Width : 1);
	c.debug[2] = -1.0f / (float)(v.Height ? v.Height : 1);
	m_context->UpdateSubresource(m_taaConstants, 0, nullptr, &c, 0, 0);

	const UINT cur = m_taaCur, prev = cur ^ 1u;
	const bool ms = m_sampleCount > 1;

	// 1. The input: the world as Present would resolve it
	if (ms)
		m_context->ResolveSubresource(m_taaInput, 0, source, 0, hdr ? m_worldFormat : ResolveFormat());
	else
		m_context->CopyResource(m_taaInput, source);

	// The passes' common state
	ID3D11ShaderResourceView* nulls[13] = {};
	m_context->PSSetShaderResources(0, 13, nulls);
	const D3D11_VIEWPORT full = { 0.0f, 0.0f, (float)m_taaWidth, (float)m_taaHeight, 0.0f, 1.0f };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_taaVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_taaConstants);
	m_context->PSSetSamplers(0, 1, &m_taaLinear);
	m_context->RSSetState(nullptr);
	m_context->RSSetViewports(1, &full);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetDepthStencilState(nullptr, 0);

	// 2. The closest depth and (chunk 3) its sample's object motion (the depth buffer is unbound first, so it can be read; no
	// velocity view when no moving mesh was redrawn this frame: every pixel then moves with the camera)
	// (chunk 3f: and the largest reactive weight of its samples; no reactive view when no WATER draw was marked)
	ID3D11RenderTargetView* const depthTargets[3] = { m_taaDepthRTV[cur], m_taaMotionRTV, m_taaReactive1RTV };
	m_context->OMSetRenderTargets(3, depthTargets, nullptr);
	m_context->PSSetShader(ms ? m_taaDepthMSPS : m_taaDepthPS, nullptr, 0);
	m_context->PSSetShaderResources(ms ? 4 : 5, 1, &m_taaSceneDepthSRV);
	ID3D11ShaderResourceView* const velocity = m_taaVelocityUsed ? m_taaVelocitySRV : nullptr;
	m_context->PSSetShaderResources(ms ? 6 : 7, 1, &velocity);
	ID3D11ShaderResourceView* const reactive = m_taaReactiveUsed ? m_taaReactiveSRV : nullptr;
	m_context->PSSetShaderResources(ms ? 10 : 11, 1, &reactive);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 13, nulls);

	// 3. The blend into the new history
	m_context->OMSetRenderTargets(1, &m_taaHistoryRTV[cur], nullptr);
	ID3D11ShaderResourceView* const blendViews[4] = { m_taaInputSRV, m_taaDepthSRV[cur], m_taaDepthSRV[prev], m_taaHistorySRV[prev] };
	m_context->PSSetShader(m_taaBlendPS, nullptr, 0);
	m_context->PSSetShaderResources(0, 4, blendViews);
	m_context->PSSetShaderResources(8, 1, &m_taaMotionSRV);
	m_context->PSSetShaderResources(12, 1, &m_taaReactive1SRV);
	m_context->Draw(3, 0);
	m_context->PSSetShaderResources(0, 13, nulls);

	// 4. The write-back into the world's target: colour only, inside the 3D view's viewport, every sample of each pixel
	const D3D11_VIEWPORT view3d = { vX, vY, vW, vH, 0.0f, 1.0f };
	m_context->OMSetRenderTargets(1, &target, nullptr);
	m_context->OMSetBlendState(m_taaWriteRGB, nullptr, 0xFFFFFFFF);
	m_context->RSSetViewports(1, &view3d);
	m_context->PSSetShader(m_taaWritePS, nullptr, 0);
	m_context->PSSetShaderResources(3, 1, &m_taaHistorySRV[cur]);
	m_context->PSSetShaderResources(8, 1, &m_taaMotionSRV);	// the debug views
	m_context->PSSetShaderResources(12, 1, &m_taaReactive1SRV);
	m_context->Draw(3, 0);

	// The D3D8 state again (EndNativeDraw's rule)
	m_context->PSSetShaderResources(0, 13, nulls);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();

	// Kept for the next frame
	memcpy(m_taaPrevViewProj, vp, sizeof(vp));
	m_taaVelocityUsed = false;
	m_taaReactiveUsed = false;
	m_taaPrevProj = p;
	m_taaPrevViewport = v;
	const bool first = m_taaRuns == 0;
	m_taaCur = prev;
	m_taaHistoryValid = true;
	++m_taaIndex;
	m_taaRanWorldPass = m_passBegins[REMASTER_PASS_WORLD];
	++m_taaRuns;
	NotePassEvent("taa");
	if (first)
		Log("D3D8on11: TAA: first pass at present %llu (%ux%u%s, %u sample(s), the %s world, view %lux%lu at %lu,%lu)", m_presents, m_taaWidth,
			m_taaHeight, TaaDepthTexture() != m_sceneDepth ? " (render scale)" : "", m_sampleCount, hdr ? "HDR" : "8-bit", (unsigned long)v.Width, (unsigned long)v.Height, (unsigned long)v.X, (unsigned long)v.Y);
}

bool NativeDevice8::TaaEnsureObjects(DXGI_FORMAT inputFormat)
{
	if (m_taaFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_taaVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_taa_vs, sizeof(g_taa_vs), nullptr, &m_taaVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_depth_ps, sizeof(g_taa_depth_ps), nullptr, &m_taaDepthPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_depth_ms_ps, sizeof(g_taa_depth_ms_ps), nullptr, &m_taaDepthMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_blend_ps, sizeof(g_taa_blend_ps), nullptr, &m_taaBlendPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_taa_write_ps, sizeof(g_taa_write_ps), nullptr, &m_taaWritePS);
		if (SUCCEEDED(hr))
		{
			what = "constant buffer";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(TaaConstants);
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_taaConstants);
		}
		if (SUCCEEDED(hr))
		{
			what = "sampler";
			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.MaxAnisotropy = 1;
			sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&sd, &m_taaLinear);
		}
		if (SUCCEEDED(hr))
		{
			what = "blend state";
			D3D11_BLEND_DESC bd = {};
			bd.RenderTarget[0].BlendEnable = FALSE;
			bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
			hr = m_device->CreateBlendState(&bd, &m_taaWriteRGB);
		}
	}
	if (SUCCEEDED(hr) && !m_taaSceneDepthSRV)
	{
		what = "depth view";
		TaaNoteSize();
		if (!m_taaDepthFor)
			hr = E_FAIL;
		else
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
			sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			if (m_sampleCount > 1)
				sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
			else
			{
				sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				sd.Texture2D.MipLevels = 1;
			}
			hr = m_device->CreateShaderResourceView(m_taaDepthFor, &sd, &m_taaSceneDepthSRV);
		}
	}
	if (SUCCEEDED(hr) && !m_taaHistory[0])
	{
		what = "history and depth textures";
		TaaNoteSize();
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_taaWidth;
		td.Height = m_taaHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		for (int i = 0; i < 2 && SUCCEEDED(hr); ++i)
		{
			td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
			hr = m_device->CreateTexture2D(&td, nullptr, &m_taaHistory[i]);
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_taaHistory[i], nullptr, &m_taaHistoryRTV[i]);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_taaHistory[i], nullptr, &m_taaHistorySRV[i]);
			if (SUCCEEDED(hr))
			{
				td.Format = DXGI_FORMAT_R32_FLOAT;
				hr = m_device->CreateTexture2D(&td, nullptr, &m_taaDepth[i]);
			}
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_taaDepth[i], nullptr, &m_taaDepthRTV[i]);
				if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_taaDepth[i], nullptr, &m_taaDepthSRV[i]);
		}
		if (SUCCEEDED(hr))
		{
			td.Format = DXGI_FORMAT_R32_UINT;	// chunk 3: the closest sample's packed motion
			hr = m_device->CreateTexture2D(&td, nullptr, &m_taaMotion);
		}
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_taaMotion, nullptr, &m_taaMotionRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_taaMotion, nullptr, &m_taaMotionSRV);
		if (SUCCEEDED(hr))
		{
			td.Format = DXGI_FORMAT_R8_UNORM;	// chunk 3f: the pixel's largest reactive weight
			hr = m_device->CreateTexture2D(&td, nullptr, &m_taaReactive1);
		}
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_taaReactive1, nullptr, &m_taaReactive1RTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_taaReactive1, nullptr, &m_taaReactive1SRV);
		m_taaHistoryValid = false;
		if (SUCCEEDED(hr))
			Log("D3D8on11: TAA: targets made: %ux%u, history 2 x R16G16B16A16_FLOAT, depth 2 x R32_FLOAT, motion R32_UINT, reactive R8_UNORM", td.Width, td.Height);
	}
	if (SUCCEEDED(hr) && m_taaInputFormat != inputFormat)
	{
		// The input follows the world's target: 8-bit (read through a UNORM view; the MSAA resolve goes through Present's view)
		// or the HDR world's own format. A change (the HDR world turned on or off) starts the history again.
		SafeRelease(m_taaInputSRV);
		SafeRelease(m_taaInput);
		m_taaInputFormat = DXGI_FORMAT_UNKNOWN;
		m_taaHistoryValid = false;
		what = "input texture";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_taaWidth;
		td.Height = m_taaHeight;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = inputFormat;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_taaInput);
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
			vd.Format = inputFormat == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : inputFormat;
			vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			vd.Texture2D.MipLevels = 1;
			hr = m_device->CreateShaderResourceView(m_taaInput, &vd, &m_taaInputSRV);
		}
		if (SUCCEEDED(hr))
			m_taaInputFormat = inputFormat;
	}
	if (FAILED(hr))
	{
		Log("D3D8on11: TAA: the %s could not be created (hr 0x%08lX%s); TAA is off until the next Reset", what ? what : "objects", (unsigned long)hr,
			m_sceneDepth ? "" : ", no automatic depth buffer");
		TraceNote("unsupported", "taa.create", what ? what : "objects");
		ReleaseTaa();
		m_taaFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ReleaseTaa()
{
	ReleaseTaaReactive();	// chunk 3f
	SafeRelease(m_taaReactive1SRV);
	SafeRelease(m_taaReactive1RTV);
	SafeRelease(m_taaReactive1);
	SafeRelease(m_taaMotionSRV);	// chunk 3
	SafeRelease(m_taaMotionRTV);
	SafeRelease(m_taaMotion);
	SafeRelease(m_taaVelocitySRV);
	SafeRelease(m_taaVelocityRTV);
	SafeRelease(m_taaVelocity);
	SafeRelease(m_taaVelocityVS);
	SafeRelease(m_taaVelocityPS);
	SafeRelease(m_taaVelocityCB);
	SafeRelease(m_taaVelocityDS);
	SafeRelease(m_taaBiasRaster);
	SafeRelease(m_taaVelocityTreesVS);	// chunk 3c
	m_taaSwayFrame[0] = m_taaSwayFrame[1] = 0;
	ReleaseTaaArena();	// chunk 3b
	m_taaVelocityFailed = false;
	m_taaVelocityUsed = false;
	m_taaObjectSet = false;
	m_taaObjects.clear();
	SafeRelease(m_taaInputSRV);
	SafeRelease(m_taaInput);
	for (int i = 0; i < 2; ++i)
	{
		SafeRelease(m_taaHistorySRV[i]);
		SafeRelease(m_taaHistoryRTV[i]);
		SafeRelease(m_taaHistory[i]);
		SafeRelease(m_taaDepthSRV[i]);
		SafeRelease(m_taaDepthRTV[i]);
		SafeRelease(m_taaDepth[i]);
	}
	SafeRelease(m_taaSceneDepthSRV);
	SafeRelease(m_taaVS);
	SafeRelease(m_taaDepthPS);
	SafeRelease(m_taaDepthMSPS);
	SafeRelease(m_taaBlendPS);
	SafeRelease(m_taaWritePS);
	SafeRelease(m_taaConstants);
	SafeRelease(m_taaLinear);
	SafeRelease(m_taaWriteRGB);
	m_taaInputFormat = DXGI_FORMAT_UNKNOWN;
	m_taaWidth = m_taaHeight = 0;	// chunk 4
	m_taaDepthFor = nullptr;
	m_taaHistoryValid = false;
	m_taaIndex = 0;
	m_taaArmed = false;
	m_taaJitterActive = false;
	m_taaFailed = false;	// a new size or device tries again
}

// ---------------------------------------------------------------------------------------------------
// Chunk 3: moving meshes

bool NativeDevice8::TaaEnsureVelocity()
{
	if (m_taaVelocityFailed)
		return false;
	if (m_taaVelocityRTV)
		return true;
	const char* what = "shaders";
	HRESULT hr = m_device->CreateVertexShader(g_taa_velocity_vs, sizeof(g_taa_velocity_vs), nullptr, &m_taaVelocityVS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_taa_velocity_ps, sizeof(g_taa_velocity_ps), nullptr, &m_taaVelocityPS);
	if (SUCCEEDED(hr))
	{
		what = "constant buffer";
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = sizeof(VelocityConstants);
		bd.Usage = D3D11_USAGE_DYNAMIC;
		bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		hr = m_device->CreateBuffer(&bd, nullptr, &m_taaVelocityCB);
	}
	if (SUCCEEDED(hr))
	{
		what = "depth state";
		D3D11_DEPTH_STENCIL_DESC dd = {};
		dd.DepthEnable = TRUE;
		dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		// LESS_EQUAL with the draw's raster state biased kTaaRedrawBias steps toward the camera (TaaBiasedRaster): the redraw's
		// depth may differ from the draw's by an ULP (another shader computes it), which an EQUAL test would lose; the depth tag
		// (ps_depth) still keeps only the samples whose final depth is this draw's
		dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
		hr = m_device->CreateDepthStencilState(&dd, &m_taaVelocityDS);
	}
	if (SUCCEEDED(hr))
	{
		what = "velocity target";
		D3D11_TEXTURE2D_DESC dd = {};
		TaaNoteSize();
		m_taaDepthFor->GetDesc(&dd);	// the velocity target shares the world's depth buffer: its size and samples
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = dd.Width;
		td.Height = dd.Height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32G32_UINT;
		td.SampleDesc = dd.SampleDesc;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_taaVelocity);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_taaVelocity, nullptr, &m_taaVelocityRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_taaVelocity, nullptr, &m_taaVelocitySRV);
		if (SUCCEEDED(hr))
			Log("D3D8on11: TAA: velocity target made: %ux%u R32G32_UINT, %u sample(s), %.1f MB", td.Width, td.Height, td.SampleDesc.Count,
				(double)td.Width * td.Height * 8.0 * td.SampleDesc.Count / (1024.0 * 1024.0));
	}
	if (FAILED(hr))
	{
		LogOnce("taa.velocity.create", "TAA: the velocity %s could not be created (hr 0x%08lX); moving meshes follow the camera only until the next Reset", what,
			(unsigned long)hr);
		TraceNote("unsupported", "taa.velocity.create", what);
		SafeRelease(m_taaVelocitySRV);
		SafeRelease(m_taaVelocityRTV);
		SafeRelease(m_taaVelocity);
		SafeRelease(m_taaVelocityVS);
		SafeRelease(m_taaVelocityPS);
		SafeRelease(m_taaVelocityCB);
		SafeRelease(m_taaVelocityDS);
		m_taaVelocityFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::TaaObjectAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex, bool streams)
{
	// Only OPAQUE draws of an armed frame before TAA (TERRAIN draws are the terrain: camera motion)
	const int top = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	// Chunk 4 boards: the motion aid (camera only: nothing here; rigid: meshes but no skins, trees or reactive mask)
	const UINT motion = m_taaSettings.motion;
	if (motion == (UINT)REMASTER_TAA_MOTION_CAMERA)
		return;
	const bool full = motion == (UINT)REMASTER_TAA_MOTION_FULL;
	if (m_taaJitterActive && top == (int)REMASTER_PASS_WATER && full)
	{
		if (TaaReactiveAfterDraw(type, indexed, count, start, baseVertex))	// chunk 3f
			++m_taaReactiveDraws;
		return;
	}
	if (m_taaJitterActive && m_taaAfterTranslucent)
	{
		// Chunk 4 boards (point scene): translucent meshes, particles, smoke, fire and the rest until WorldSceneDone have no motion
		// of their own and step at the particle clock: their pixels take at least half of the new frame (the whole quad: the
		// mask has no texture alpha)
		if (full && TaaReactiveAfterDraw(type, indexed, count, start, baseVertex))
			++m_taaSceneReactive;
		return;
	}
	if (!m_taaJitterActive || top != (int)REMASTER_PASS_OPAQUE)
		return;
	if (m_drawLegacyVS)
	{
		if (full && m_drawLegacyVS->entry && m_drawLegacyVS->entry->hash == kTaaTreesVsoHash)
			TaaTreeAfterDraw(type, indexed, count, start, baseVertex);	// chunk 3c
		return;
	}
	if (!m_taaObjectSet)
	{
		if (streams && full)
			TaaDecalAfterDraw(type, indexed, count, start, baseVertex);	// chunk 3g
		return;
	}
	const RemasterTaaObject& o = m_taaObject;
	const bool skin = o.kind == (UINT)REMASTER_TAA_OBJECT_SKIN;
	if (skin && !full)
		return;
	if (skin)
		++m_taaSkinDraws;
	// The mesh's world matrix (or, for a skin, its copy in the arena) this frame (its first draw's) and the previous frame's
	TaaObjectEntry& e = m_taaObjects[o.id];
	if (e.model != o.model || e.vertexCount != o.vertexCount)
	{
		e = TaaObjectEntry();	// a new mesh, or a freed id reused by another: no previous frame
		e.model = o.model;
		e.vertexCount = o.vertexCount;
	}
	const D3DMATRIX& world = Transform(D3DTS_WORLD);
	if (e.frame[0] != m_taaFrames)
	{
		e.world[1] = e.world[0];
		e.frame[1] = e.frame[0];
		e.arenaFloat[1] = e.arenaFloat[0];
		e.strideFloats[1] = e.strideFloats[0];
		e.skinBase[1] = e.skinBase[0];
		e.world[0] = world;
		e.frame[0] = m_taaFrames;
		e.arenaFloat[0] = ~0u;
		if (skin)
			TaaSkinCopy(e, indexed, baseVertex);	// chunk 3b: this frame's deformed vertices, for the next frame
	}
	if (!m_taaHistoryValid)
		return;	// the whole history is new
	// Chunk 3g: a skin without a previous frame (it just appeared or was off screen, or its arena copy is missing) has no vector:
	// its pixels take the new frame only (reactive 1), so a figure walking out of cover leaves no trail
	const bool skinNoCopy = skin && (!indexed || e.arenaFloat[1] == ~0u || e.strideFloats[1] != e.strideFloats[0] || e.strideFloats[1] == 0
		|| m_streamStrides[0] != e.strideFloats[1] * 4u);
	if (e.frame[1] + 1 != m_taaFrames || skinNoCopy)
	{
		if (skin)
		{
			if (e.frame[1] + 1 == m_taaFrames)
				++m_taaRedrawSkipped;
			if (TaaReactiveAfterDraw(type, indexed, count, start, baseVertex, true))
				++m_taaSkinReactive;
		}
		return;	// no previous frame: the camera's reprojection
	}
	else if (!skin && memcmp(&e.world[1], &world, sizeof(world)) == 0)
		return;	// static: the camera's reprojection is exact (a skin's world is identity every frame; its vertices move)
	// The draws that can be matched: projected fixed-function triangles that write the scene's depth
	const DWORD* rs = m_renderStates;
	const DWORD zfunc = rs[D3DRS_ZFUNC];
	if ((type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP) || m_drawLegacyVS || (m_vertexShader & D3DFVF_POSITION_MASK) != D3DFVF_XYZ
		|| !rs[D3DRS_ZENABLE] || !rs[D3DRS_ZWRITEENABLE] || (zfunc != D3DCMP_LESS && zfunc != D3DCMP_LESSEQUAL && zfunc != D3DCMP_EQUAL)
		|| !TaaTargetOk())
	{
		++m_taaRedrawSkipped;
		return;
	}
	if (!TaaEnsureVelocity())
		return;
	double w[16], pw[16];
	ToDouble(skin ? world : e.world[1], w);	// a skin's vertices are in world space (an identity world in both frames)
	Mul(w, m_taaPrevViewProj, pw);
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(m_context->Map(m_taaVelocityCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
	{
		LogOnce("taa.velocity.map", "TAA: Map of the velocity constants failed; that mesh follows the camera only");
		return;
	}
	VelocityConstants* c = static_cast<VelocityConstants*>(mapped.pData);
	for (int i = 0; i < 16; ++i)
		c->prevWvp[i] = (float)pw[i];
	c->motionScale[0] = 0.5f * (float)((m_viewport.Width ? m_viewport.Width : 1) * (double)TaaWidth() / m_pp.BackBufferWidth);	// target pixels (chunk 4: scaled)
	c->motionScale[1] = -0.5f * (float)((m_viewport.Height ? m_viewport.Height : 1) * (double)TaaHeight() / m_pp.BackBufferHeight);
	c->motionScale[2] = c->motionScale[3] = 0.0f;
	c->skin[0] = skin ? (INT)e.arenaFloat[1] : 0;
	c->skin[1] = skin ? (INT)e.strideFloats[1] : 0;
	c->skin[2] = skin ? baseVertex - (INT)e.skinBase[0] : 0;	// SV_VertexID + this -> the vertex within the skin
	c->skin[3] = skin ? (INT)e.vertexCount : 0;
	m_context->Unmap(m_taaVelocityCB, 0);
	if (!m_taaVelocityUsed)
	{
		const UINT zero[4] = {};
		m_context->ClearRenderTargetView(m_taaVelocityRTV, (const float*)zero);	// all bits 0: no tag
		m_taaVelocityUsed = true;
	}
	// The same geometry, viewport (with the jitter), rasteriser state and depth buffer; depth EQUAL, no write
	m_context->OMSetRenderTargets(1, &m_taaVelocityRTV, m_targetDSV);
	m_context->OMSetDepthStencilState(m_taaVelocityDS, 0);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->VSSetShader(skin ? m_taaVelocitySkinVS : m_taaVelocityVS, nullptr, 0);
	m_context->VSSetConstantBuffers(4, 1, &m_taaVelocityCB);
	if (skin)
		m_context->VSSetShaderResources(9, 1, &m_taaArenaSRV[(m_taaFrames - 1) & 1]);
	if (m_bound.gs)
		m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_taaVelocityPS, nullptr, 0);
	// ps_velocity reads g_motionScale from the same buffer: the pixel stage's slot 4 too (unbound it read zeros, so every
	// moving mesh got motion 0 - the 3l self-test's ext.taa.object / ext.taa.skin failure)
	m_context->PSSetConstantBuffers(4, 1, &m_taaVelocityCB);
	ID3D11RasterizerState* const biased = TaaBiasedRaster();
	if (biased)
		m_context->RSSetState(biased);
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	// The draw's own state back
	if (biased)
		m_context->RSSetState(m_bound.raster);
	if (skin)
	{
		ID3D11ShaderResourceView* const none = nullptr;
		m_context->VSSetShaderResources(9, 1, &none);
		++m_taaSkinRedraws;
	}
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	m_context->OMSetDepthStencilState(m_bound.depth, m_bound.stencilRef);
	m_context->OMSetBlendState(m_bound.blend, nullptr, m_bound.sampleMask);
	m_context->VSSetShader(m_bound.vs, nullptr, 0);
	if (m_bound.gs)
		m_context->GSSetShader(m_bound.gs, nullptr, 0);
	m_context->PSSetShader(m_bound.ps, nullptr, 0);
	ID3D11Buffer* const noBuffer = nullptr;
	m_context->PSSetConstantBuffers(4, 1, &noBuffer);	// no D3D8 pixel stage uses slot 4
	++m_taaRedraws;
}

// The bound raster state's twin with kTaaRedrawBias more depth bias toward the camera (one cached; D3D11 shares equal states)
ID3D11RasterizerState* NativeDevice8::TaaBiasedRaster()
{
	D3D11_RASTERIZER_DESC rd;
	if (m_bound.raster)
		m_bound.raster->GetDesc(&rd);
	else
	{
		rd = {};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_BACK;
		rd.DepthClipEnable = TRUE;
	}
	if (m_taaBiasRaster && memcmp(&rd, &m_taaBiasFrom, sizeof(rd)) == 0)
		return m_taaBiasRaster;
	SafeRelease(m_taaBiasRaster);
	m_taaBiasFrom = rd;
	rd.DepthBias -= kTaaRedrawBias;
	if (FAILED(m_device->CreateRasterizerState(&rd, &m_taaBiasRaster)))
	{
		LogOnce("taa.bias.create", "TAA: the redraw's biased raster state could not be created; the redraw uses the draw's own");
		m_taaBiasRaster = nullptr;
	}
	return m_taaBiasRaster;
}

// SelfTestAccess (diagnostics for ext.taa.object / ext.taa.skin): the moving-mesh counters, and the last TAA pass's closest
// depth and kept object motion at (x, y)
bool NativeDevice8::TaaProbe(UINT x, UINT y, std::string& line)
{
	char buf[512];
	snprintf(buf, sizeof(buf), "mesh calls %llu, redrawn %llu (skins %llu), not redrawn %llu, skin draws %llu, skins reactive %llu, tree redraws %llu",
		m_taaObjectCalls, m_taaRedraws, m_taaSkinRedraws, m_taaRedrawSkipped, m_taaSkinDraws, m_taaSkinReactive, m_taaTreeRedraws);
	line = buf;
	if (!m_taaMotion || !m_taaDepth[m_taaCur ^ 1u] || x >= m_taaWidth || y >= m_taaHeight)
	{
		line += "; no TAA pass to read";
		return false;
	}
	std::vector<unsigned char> motion, depth;
	std::string error;
	if (!ReadStaging(m_taaMotion, 0, m_taaWidth * 4u, m_taaHeight, motion, error) || !ReadStaging(m_taaDepth[m_taaCur ^ 1u], 0, m_taaWidth * 4u, m_taaHeight, depth, error))
	{
		line += "; read failed: " + error;
		return false;
	}
	const size_t at = ((size_t)y * m_taaWidth + x) * 4u;
	UINT packed = 0;
	float d = 0.0f;
	memcpy(&packed, motion.data() + at, 4);
	memcpy(&d, depth.data() + at, 4);
	snprintf(buf, sizeof(buf), "; at %u,%u: closest depth %.7f, motion %s", x, y, (double)d, packed ? "" : "none (camera)");
	line += buf;
	if (packed)
	{
		snprintf(buf, sizeof(buf), "%.3f, %.3f px", ((double)(packed & 0xFFFFu) - 32768.0) / 32.0, ((double)(packed >> 16) - 32768.0) / 32.0);
		line += buf;
	}
	return true;
}

// Chunk 3b: a skin's deformed vertices (whole vertices of the bound stream 0, from the draw's base vertex) are copied on the GPU
// into this frame's arena; the next frame's redraw reads its previous positions there. Overflow (8 MB a frame) leaves the skin
// to the camera's reprojection (counted).
void NativeDevice8::TaaSkinCopy(TaaObjectEntry& e, bool indexed, INT baseVertex)
{
	VertexBuffer8* vb = static_cast<VertexBuffer8*>(m_streams[0]);
	const UINT stride = m_streamStrides[0];
	ID3D11Buffer* const source = vb ? vb->Gpu().Buffer() : nullptr;
	if (!indexed || !source || stride == 0 || (stride & 3u) != 0 || e.vertexCount == 0 || !TaaEnsureVelocity() || !TaaEnsureArena())
		return;
	// The skin's vertices start at the draw's base vertex (the dynamic buffer's offset plus the mesh's, DX8Wrapper's index offset;
	// its indices are the mesh's own, from 0)
	if (baseVertex < 0)
		return;
	const UINT first = (UINT)baseVertex;
	const size_t from = (size_t)first * stride, to = from + (size_t)e.vertexCount * stride;
	if (to > vb->Gpu().Data().size())
		return;
	if (m_taaArenaFrame != m_taaFrames)
	{
		m_taaArenaFrame = m_taaFrames;
		m_taaArenaUsed = 0;
	}
	const UINT floats = (UINT)((to - from) / 4);
	if (m_taaArenaUsed + floats > kTaaArenaFloats)
	{
		++m_taaArenaOverflows;
		LogOnce("taa.arena.full", "TAA: the skin arena (8 MB a frame) is full at present %llu; the skins past it move with the camera (counted)", m_presents);
		return;
	}
	const D3D11_BOX box = { (UINT)from, 0, 0, (UINT)to, 1, 1 };
	m_context->CopySubresourceRegion(m_taaArena[m_taaFrames & 1], 0, m_taaArenaUsed * 4u, 0, 0, source, 0, &box);
	e.arenaFloat[0] = m_taaArenaUsed;
	e.strideFloats[0] = stride / 4u;
	e.skinBase[0] = first;
	m_taaArenaUsed += floats;
	if ((unsigned long long)m_taaArenaUsed * 4ull > m_taaArenaPeak)
		m_taaArenaPeak = (unsigned long long)m_taaArenaUsed * 4ull;
}

bool NativeDevice8::TaaEnsureArena()
{
	if (m_taaArenaSRV[1])
		return true;
	HRESULT hr = m_device->CreateVertexShader(g_taa_velocity_skin_vs, sizeof(g_taa_velocity_skin_vs), nullptr, &m_taaVelocitySkinVS);
	for (int i = 0; i < 2 && SUCCEEDED(hr); ++i)
	{
		D3D11_BUFFER_DESC bd = {};
		bd.ByteWidth = kTaaArenaFloats * 4u;
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateBuffer(&bd, nullptr, &m_taaArena[i]);
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
			sd.Format = DXGI_FORMAT_R32_FLOAT;
			sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			sd.Buffer.FirstElement = 0;
			sd.Buffer.NumElements = kTaaArenaFloats;
			hr = m_device->CreateShaderResourceView(m_taaArena[i], &sd, &m_taaArenaSRV[i]);
		}
	}
	if (FAILED(hr))
	{
		LogOnce("taa.arena.create", "TAA: the skin arena could not be created (hr 0x%08lX); skins move with the camera only until the next Reset", (unsigned long)hr);
		TraceNote("unsupported", "taa.arena.create", "arena");
		ReleaseTaaArena();
		m_taaVelocityFailed = true;
		return false;
	}
	Log("D3D8on11: TAA: skin arena made: 2 x %.0f MB", (double)kTaaArenaFloats * 4.0 / (1024.0 * 1024.0));
	return true;
}

void NativeDevice8::ReleaseTaaArena()
{
	for (int i = 0; i < 2; ++i)
	{
		SafeRelease(m_taaArenaSRV[i]);
		SafeRelease(m_taaArena[i]);
	}
	SafeRelease(m_taaVelocitySkinVS);
	m_taaArenaUsed = 0;
	m_taaArenaFrame = 0;
}

// Chunk 3c: a tree draw (Trees.vso) while the sway table differs from the previous frame's is drawn again with the previous
// frame's table into the velocity target (the trees' own sway; their camera motion is the same matrix as the reprojection's).
void NativeDevice8::TaaTreeAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex)
{
	if (m_taaSwayFrame[0] != m_taaFrames)
	{
		memcpy(m_taaSway[1], m_taaSway[0], sizeof(m_taaSway[0]));
		m_taaSwayFrame[1] = m_taaSwayFrame[0];
		memcpy(m_taaSway[0], &m_vsConstants[8][0], sizeof(m_taaSway[0]));
		m_taaSwayFrame[0] = m_taaFrames;
	}
	if (!m_taaHistoryValid || m_taaSwayFrame[1] + 1 != m_taaFrames || memcmp(m_taaSway[0], m_taaSway[1], sizeof(m_taaSway[0])) == 0)
		return;	// no previous table, or the trees did not sway: the camera's reprojection is exact
	if (memcmp(m_taaSway[0], &m_vsConstants[8][0], sizeof(m_taaSway[0])) != 0)
	{
		++m_taaRedrawSkipped;	// another table in the same frame (not expected): left to the camera
		return;
	}
	const DWORD* rs = m_renderStates;
	const DWORD zfunc = rs[D3DRS_ZFUNC];
	if ((type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP) || !rs[D3DRS_ZENABLE] || !rs[D3DRS_ZWRITEENABLE]
		|| (zfunc != D3DCMP_LESS && zfunc != D3DCMP_LESSEQUAL && zfunc != D3DCMP_EQUAL) || m_renderTarget != m_backBuffer
		|| !TaaTargetOk())
	{
		++m_taaRedrawSkipped;
		return;
	}
	if (!TaaEnsureVelocity())
		return;
	if (!m_taaVelocityTreesVS && FAILED(m_device->CreateVertexShader(g_taa_velocity_trees_vs, sizeof(g_taa_velocity_trees_vs), nullptr, &m_taaVelocityTreesVS)))
	{
		LogOnce("taa.trees.create", "TAA: the trees' velocity shader could not be created; trees follow the camera only");
		m_taaVelocityTreesVS = nullptr;
		return;
	}
	// Trees.vso's c4..c7 hold this frame's world x view x projection (transposed); the previous frame's camera is TAA's own
	double w[16], pw[16];
	ToDouble(Transform(D3DTS_WORLD), w);
	Mul(w, m_taaPrevViewProj, pw);
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (FAILED(m_context->Map(m_taaVelocityCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		return;
	VelocityConstants* c = static_cast<VelocityConstants*>(mapped.pData);
	for (int i = 0; i < 16; ++i)
		c->prevWvp[i] = (float)pw[i];
	c->motionScale[0] = 0.5f * (float)((m_viewport.Width ? m_viewport.Width : 1) * (double)TaaWidth() / m_pp.BackBufferWidth);	// target pixels (chunk 4: scaled)
	c->motionScale[1] = -0.5f * (float)((m_viewport.Height ? m_viewport.Height : 1) * (double)TaaHeight() / m_pp.BackBufferHeight);
	c->motionScale[2] = c->motionScale[3] = 0.0f;
	memset(c->skin, 0, sizeof(c->skin));
	memcpy(c->prevSway, m_taaSway[1], sizeof(c->prevSway));
	m_context->Unmap(m_taaVelocityCB, 0);
	if (!m_taaVelocityUsed)
	{
		const UINT zero[4] = {};
		m_context->ClearRenderTargetView(m_taaVelocityRTV, (const float*)zero);
		m_taaVelocityUsed = true;
	}
	m_context->OMSetRenderTargets(1, &m_taaVelocityRTV, m_targetDSV);
	m_context->OMSetDepthStencilState(m_taaVelocityDS, 0);
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->VSSetShader(m_taaVelocityTreesVS, nullptr, 0);
	m_context->VSSetConstantBuffers(4, 1, &m_taaVelocityCB);
	if (m_bound.gs)
		m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetShader(m_taaVelocityPS, nullptr, 0);
	// ps_velocity reads g_motionScale from the same buffer: the pixel stage's slot 4 too (unbound it read zeros, so every
	// moving mesh got motion 0 - the 3l self-test's ext.taa.object / ext.taa.skin failure)
	m_context->PSSetConstantBuffers(4, 1, &m_taaVelocityCB);
	ID3D11RasterizerState* const biased = TaaBiasedRaster();
	if (biased)
		m_context->RSSetState(biased);
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	if (biased)
		m_context->RSSetState(m_bound.raster);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	m_context->OMSetDepthStencilState(m_bound.depth, m_bound.stencilRef);
	m_context->OMSetBlendState(m_bound.blend, nullptr, m_bound.sampleMask);
	m_context->VSSetShader(m_bound.vs, nullptr, 0);
	if (m_bound.gs)
		m_context->GSSetShader(m_bound.gs, nullptr, 0);
	m_context->PSSetShader(m_bound.ps, nullptr, 0);
	ID3D11Buffer* const noBuffer = nullptr;
	m_context->PSSetConstantBuffers(4, 1, &noBuffer);	// no D3D8 pixel stage uses slot 4
	++m_taaTreeRedraws;
}

// ---------------------------------------------------------------------------------------------------
// Chunk 3f: the reactive mask

bool NativeDevice8::TaaEnsureReactive()
{
	if (m_taaReactiveFailed)
		return false;
	if (m_taaReactiveRTV)
		return true;
	const char* what = "shader";
	HRESULT hr = m_device->CreatePixelShader(g_taa_reactive_ps, sizeof(g_taa_reactive_ps), nullptr, &m_taaReactivePS);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_taa_reactive_full_ps, sizeof(g_taa_reactive_full_ps), nullptr, &m_taaReactiveFullPS);	// chunk 3g
	if (SUCCEEDED(hr))	// chunk 3h
		hr = m_device->CreatePixelShader(g_ff_ps_reactive, sizeof(g_ff_ps_reactive), nullptr, &m_taaReactiveFF[0]);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ff_ps_reactive1, sizeof(g_ff_ps_reactive1), nullptr, &m_taaReactiveFF[1]);
	if (SUCCEEDED(hr))
		hr = m_device->CreatePixelShader(g_ff_ps_reactive2, sizeof(g_ff_ps_reactive2), nullptr, &m_taaReactiveFF[2]);
	if (SUCCEEDED(hr))
	{
		what = "blend state";
		D3D11_BLEND_DESC bd = {};
		bd.RenderTarget[0].BlendEnable = TRUE;
		bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
		bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
		bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_MAX;
		bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
		bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
		bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_MAX;
		bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		hr = m_device->CreateBlendState(&bd, &m_taaReactiveMax);
	}
	if (SUCCEEDED(hr))
	{
		what = "depth state";
		D3D11_DEPTH_STENCIL_DESC dd = {};
		dd.DepthEnable = TRUE;
		dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
		hr = m_device->CreateDepthStencilState(&dd, &m_taaReactiveDS);
	}
	if (SUCCEEDED(hr))
	{
		what = "reactive target";
		D3D11_TEXTURE2D_DESC dd = {};
		TaaNoteSize();
		m_taaDepthFor->GetDesc(&dd);	// shares the world's depth buffer: its size and samples
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = dd.Width;
		td.Height = dd.Height;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8_UNORM;
		td.SampleDesc = dd.SampleDesc;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_taaReactive);
		if (SUCCEEDED(hr))
			hr = m_device->CreateRenderTargetView(m_taaReactive, nullptr, &m_taaReactiveRTV);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(m_taaReactive, nullptr, &m_taaReactiveSRV);
		if (SUCCEEDED(hr))
			Log("D3D8on11: TAA: reactive target made: %ux%u R8_UNORM, %u sample(s), %.1f MB", td.Width, td.Height, td.SampleDesc.Count,
				(double)td.Width * td.Height * td.SampleDesc.Count / (1024.0 * 1024.0));
	}
	if (FAILED(hr))
	{
		LogOnce("taa.reactive.create", "TAA: the reactive %s could not be created (hr 0x%08lX); water keeps the normal history until the next Reset", what,
			(unsigned long)hr);
		TraceNote("unsupported", "taa.reactive.create", what);
		ReleaseTaaReactive();
		m_taaReactiveFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ReleaseTaaReactive()
{
	SafeRelease(m_taaReactiveSRV);
	SafeRelease(m_taaReactiveRTV);
	SafeRelease(m_taaReactive);
	SafeRelease(m_taaReactivePS);
	SafeRelease(m_taaReactiveFullPS);
	for (ID3D11PixelShader*& ps : m_taaReactiveFF)
		SafeRelease(ps);
	SafeRelease(m_taaReactiveMax);
	SafeRelease(m_taaReactiveDS);
	m_taaReactiveFailed = false;
	m_taaReactiveUsed = false;
}

// A WATER pass draw (only while a frame is armed, before TAA) is drawn again into the reactive target: the same geometry, vertex
// stage (fixed function, the legacy ports, the water's own), viewport with the jitter and rasteriser state, against the scene's
// depth with LESS_EQUAL and no write (the water writes no depth; a draw that does wrote its own, which EQUAL passes), so only
// what is visible is marked. Fans (never used by the water) are left out, counted.
bool NativeDevice8::TaaReactiveAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex, bool full)
{
	if ((type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP) || !m_renderStates[D3DRS_ZENABLE] || m_renderTarget != m_backBuffer
		|| !TaaTargetOk())
	{
		++m_taaReactiveSkipped;
		return false;
	}
	if (!TaaEnsureReactive())
		return false;
	if (!m_taaReactiveUsed)
	{
		const float zero[4] = {};
		m_context->ClearRenderTargetView(m_taaReactiveRTV, zero);
		m_taaReactiveUsed = true;
	}
	m_context->OMSetRenderTargets(1, &m_taaReactiveRTV, m_targetDSV);
	m_context->OMSetDepthStencilState(m_taaReactiveDS, 0);
	m_context->OMSetBlendState(m_taaReactiveMax, nullptr, 0xFFFFFFFF);
	// Chunk 3h: a fixed-function draw blended by its source alpha (a wake, a decal, an effect) is weighted by its own pixel's alpha
	// (its fully transparent parts keep the normal history). This includes additive SRCALPHA/ONE effects: their transparent texels
	// add nothing either. Anything else (the legacy water shaders, ONE/ONE additive or opaque draws) takes 0.5 over the whole draw
	ID3D11PixelShader* ps = full ? m_taaReactiveFullPS : m_taaReactivePS;
	if (!full && m_renderStates[D3DRS_ALPHABLENDENABLE] && m_renderStates[D3DRS_SRCBLEND] == D3DBLEND_SRCALPHA)
	{
		const int variant = m_bound.ps == m_ffPS ? 0 : (m_bound.ps == m_ffPS1 ? 1 : (m_bound.ps == m_ffPS2 ? 2 : -1));
		if (variant >= 0)
		{
			ps = m_taaReactiveFF[variant];
			++m_taaReactiveAlpha;
		}
	}
	m_context->PSSetShader(ps, nullptr, 0);
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	m_context->OMSetDepthStencilState(m_bound.depth, m_bound.stencilRef);
	m_context->OMSetBlendState(m_bound.blend, nullptr, m_bound.sampleMask);
	m_context->PSSetShader(m_bound.ps, nullptr, 0);
	return true;
}

// Chunk 3g: the moving-decal rule. An OPAQUE draw without a mesh name that blends without writing depth (the decals: the radius
// cursor, the placement and target decals, the units' projected shadows, scorch marks) is keyed by its stage-0 texture and its
// order among this frame's draws with that texture; the hash of its vertices (in index order), world and texture-0 transforms is
// compared with the previous frame's. Changed or new: drawn into the reactive mask (0.5). The decals' vertices are in world
// space, so camera motion alone changes nothing. Read from the CPU copies of stream 0 and the indices; large draws are left out.
void NativeDevice8::TaaDecalAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex)
{
	const DWORD* rs = m_renderStates;
	if (!rs[D3DRS_ALPHABLENDENABLE] || rs[D3DRS_ZWRITEENABLE] || !rs[D3DRS_ZENABLE] || rs[D3DRS_STENCILENABLE] || (rs[D3DRS_COLORWRITEENABLE] & 7u) == 0
		|| (type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP) || count == 0 || count > 6144u)
		return;
	VertexBuffer8* vb = static_cast<VertexBuffer8*>(m_streams[0]);
	const UINT stride = m_streamStrides[0];
	if (!vb || stride == 0)
		return;
	if (m_taaDecalFrame != m_taaFrames)
	{
		if (m_taaDecalFrame + 1 == m_taaFrames)
			m_taaDecalHash[1].swap(m_taaDecalHash[0]);
		else
			m_taaDecalHash[1].clear();
		m_taaDecalHash[0].clear();
		m_taaDecalOrdinal.clear();
		m_taaDecalFrame = m_taaFrames;
	}
	const std::vector<unsigned char>& vd = vb->Gpu().Data();
	unsigned long long h = 1469598103934665603ull;	// FNV-1a style, 8 bytes a step (review INFO: per byte was slow on big batches)
	auto mix = [&h](const void* p, size_t n)
	{
		const unsigned char* b = static_cast<const unsigned char*>(p);
		size_t i = 0;
		for (; i + 8 <= n; i += 8)
		{
			unsigned long long word;
			memcpy(&word, b + i, sizeof(word));
			h = (h ^ word) * 1099511628211ull;
			h ^= h >> 29;
		}
		for (; i < n; ++i)
			h = (h ^ b[i]) * 1099511628211ull;
	};
	double centre[3] = {};	// the vertices' mean position (D3D8 puts the position first): part of the key
	const bool hasPosition = stride >= 12 && (m_vertexShader & D3DFVF_POSITION_MASK) != 0;
	auto vertex = [&](long long v) -> bool
	{
		if (v < 0 || (size_t)(v + 1) * stride > vd.size())
			return false;
		const unsigned char* at = vd.data() + (size_t)v * stride;
		mix(at, stride);
		if (hasPosition)
		{
			float xyz[3];
			memcpy(xyz, at, sizeof(xyz));
			for (int k = 0; k < 3; ++k)
				centre[k] += (double)xyz[k];
		}
		return true;
	};
	if (indexed)
	{
		IndexBuffer8* ib = static_cast<IndexBuffer8*>(m_indices);
		if (!ib)
			return;
		const std::vector<unsigned char>& id = ib->Gpu().Data();
		const bool index32 = ib->Format() == D3DFMT_INDEX32;
		const size_t size = index32 ? 4 : 2;
		if (((size_t)start + count) * size > id.size())
			return;
		for (UINT i = 0; i < count; ++i)
		{
			const size_t at = ((size_t)start + i) * size;
			const unsigned long long index = index32 ? (unsigned long long)*reinterpret_cast<const unsigned int*>(&id[at])
				: (unsigned long long)*reinterpret_cast<const unsigned short*>(&id[at]);
			if (!vertex((long long)baseVertex + (long long)index))
				return;
		}
	}
	else
	{
		for (UINT i = 0; i < count; ++i)
			if (!vertex((long long)start + i))
				return;
	}
	mix(&Transform(D3DTS_WORLD), sizeof(D3DMATRIX));
	mix(&Transform(D3DTS_TEXTURE0), sizeof(D3DMATRIX));
	++m_taaDecalChecks;
	// The key: the stage-0 texture, the vertices' mean position (in 8-unit cells; review pass 11: so one decal appearing or going
	// does not shift every later decal of the same texture) and the order among this frame's draws with both. A decal that moves
	// gets a new key (no previous hash: marked, as before).
	const void* const texture = m_textures[0];
	unsigned long long cell = 0;
	if (hasPosition && count)
		for (int k = 0; k < 3; ++k)
			cell = cell * 0x100000001B3ull + (unsigned long long)(long long)floor(centre[k] / (double)count / 8.0);
	const unsigned long long place = ((unsigned long long)(uintptr_t)texture * 0x9E3779B97F4A7C15ull) ^ (cell * 0xD6E8FEB86659FD93ull);
	const UINT ordinal = m_taaDecalOrdinal[place]++;
	const unsigned long long key = place ^ ((unsigned long long)ordinal * 0xC2B2AE3D27D4EB4Full);
	m_taaDecalHash[0][key] = h;
	if (!m_taaHistoryValid)
		return;
	const auto it = m_taaDecalHash[1].find(key);
	if (it != m_taaDecalHash[1].end() && it->second == h)
		return;	// where it was: the history holds
	if (TaaReactiveAfterDraw(type, indexed, count, start, baseVertex))
		++m_taaDecalReactive;
}

void NativeDevice8::LogTaaSummary()
{
	if (!m_taaSettings.enabled && !m_taaFrames && !m_taaRefused)
		return;
	char buf[1408];
	snprintf(buf, sizeof(buf), "%llu armed frames (%llu refused), %llu TAA passes, %llu skipped, %llu history resets, %llu cuts from the game, %llu camera jumps, "
		"%llu still frames, %llu jittered draws; %llu mesh calls, %llu moving draws redrawn (%llu of them skins), %llu not (state or no copy), %llu skin draws, "
		"skin arena peak %.2f MB (%llu overflows), %llu swaying tree draws redrawn, mesh table peak %llu; %llu water-pass draws marked reactive (%llu not), %llu reactive draws weighted by their alpha, "
		"%llu decal draws checked (%llu moved or new, marked reactive), %llu skin draws without a previous frame marked reactive; point scene: %llu TAA passes "
		"at WorldSceneDone, %llu effect draws marked reactive",
		m_taaFrames, m_taaRefused, m_taaRuns, m_taaSkipped, m_taaResets, m_taaCuts, m_taaAutoCuts, m_taaStillFrames, m_taaJitteredDraws, m_taaObjectCalls, m_taaRedraws,
		m_taaSkinRedraws, m_taaRedrawSkipped, m_taaSkinDraws, (double)m_taaArenaPeak / (1024.0 * 1024.0), m_taaArenaOverflows, m_taaTreeRedraws, m_taaObjectsPeak,
		m_taaReactiveDraws, m_taaReactiveSkipped, m_taaReactiveAlpha, m_taaDecalChecks, m_taaDecalReactive, m_taaSkinReactive, m_taaSceneRuns, m_taaSceneReactive);
	Log("D3D8on11: TAA: %s", buf);
	TraceNote("device", "taa", buf);
}

} // namespace d3d8on11
