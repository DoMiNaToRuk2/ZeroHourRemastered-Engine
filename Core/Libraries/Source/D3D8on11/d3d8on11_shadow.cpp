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

// D3D8on11 native renderer, W5/F5 chunk 2 (PLAN.md W5 and F5, docs\DX11_DESIGN.md sections 0.69 and 0.70): the sun shadow
// map (IRemasterD3D11Ext version 12: SetShadowSettings, SetShadowFrame).
//
// Off (the default, RemasterShadowSettings.enabled 0) nothing here runs: SetShadowFrame refuses, no draw is repeated, the
// markers do nothing more, so the picture is the classic one by construction.
//
// On, the game calls SetShadowFrame at the start of each OPAQUE pass of the tactical view with the sun's direction, the map's
// classic shadow colour and the terrain's height range. The renderer then
//   1. fits an orthographic light box around the part of the camera's frustum between the terrain's lowest point and its
//      highest plus the casters' height (every receiver the camera sees and every caster that is drawn lie in it), and
//      clears the shadow map (R32, 4096 x 4096 by default);
//   2. repeats every caster draw of the pass right after it, depth-only, into the map (shaders/shadow.hlsl vs_caster /
//      vs_caster_trees): a triangle draw into the scene with depth test and depth write on, colour written, not blended
//      (alpha-tested draws keep only the texels that pass, from stage 0's texture), the fixed-function vertex path or the
//      ported Trees.vso, and the camera's view (so other cameras' scenes are left out). The vertex data are the draw's own,
//      still bound, so dynamic buffers and the DrawPrimitiveUP ring cannot have changed. The draw's state is put back
//      exactly afterwards (targets, viewport, shaders, rasteriser and depth state);
//   3. at OPAQUE's end multiplies the world drawn so far by the shadow term, sample by sample with MSAA (ps_apply_ms), from the
//      scene depth: water, translucent meshes, particles, the drawables' icon UI and the UI come later and are never darkened.
// The game leaves out the classic shadows the map replaces (the stencil volumes and the shadow decals of units and trees) only
// when SetShadowFrame returned TRUE.
//
// W5/F5 chunk 4 (version 14, docs\DX11_DESIGN.md section 0.72): the game arms the frame at TERRAIN's begin, so the terrain's
// depth is copied at TERRAIN's end only for an armed frame, and with RemasterShadowSettings.terrain the TERRAIN pass's draws cast
// (hills, cliffs, bridges); the length scales the sun's horizontal distance about the ground under the screen's centre; the
// physical model darkens by the light the sun no longer adds (from the frame's ambient and diffuse); SetShadowCasterMode marks
// draws that do not cast (infantry that keep their decal) and draws that only cast (objects just off screen).
//
// W5/F5 chunk 5 (version 15, docs\DX11_DESIGN.md section 0.73): SetShadowLights gives the frame's dynamic point lights (fires,
// explosions); the receivers take away only the sun's share of a pixel's light, so ground lit by a fire is not darkened. The
// physical model darkens by one luminance in the hue of the map's shadow colour, gives the faces turned away from the sun the
// classic volumes' darkening and darkens at least kMinPhysicalDarkening on dim maps; lit faces are never changed.
//
// W5/F5 chunk 5 gates (section 0.74): the light additive OPAQUE draws add (glows, burning decals) is kept unshadowed (the mask,
// ShadowMaskAfterDraw), additive draws never cast, the physical model takes the sun's light from the game's own sun (the length
// moves the shadows only), and a sun that is not a finite number or lies too close to the horizon is refused.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include "shadow_caster_vs.h"
#include "shadow_caster_trees_vs.h"
#include "shadow_caster_alpha_ps.h"
#include "shadow_full_vs.h"
#include "shadow_apply_ps.h"
#include "shadow_apply_ms_ps.h"
#include "shadow_apply_px_ms_all_ps.h"
#include "shadow_apply_px_ms_ps.h"
#include "shadow_min_ps.h"

#include <math.h>
#include <stddef.h>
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

const float kDefaultDepthBias = 0.6f;	///< world units along the light
const float kDefaultNormalBias = 1.5f;	///< shadow-map texels along the receiver's normal
const float kDefaultSlopeBias = 2.0f;	///< the casters' slope-scaled depth bias
const float kDefaultCasterHeight = 200.0f;
const unsigned long long kTreesVsoHash = 0xED7AAC208626763Full;	///< Trees.vso (d3d8on11_legacy.cpp)
// W5/F5 chunk 3: soft and stable
const double kPenumbraPerHeight = 0.005;	///< the penumbra's radius per world unit of (blocker height above the receiver x cot elevation) at softness 1
const double kMaxPenumbraWorld = 3.0;	///< the largest penumbra radius in world units at softness 1 (scaled by the softness, at most 2x)
const double kPcfRadiusWorld = 1.5;	///< filter 1 (pcf): the fixed radius in world units at softness 1
const double kMinRadiusTexels = 0.5;	///< the smallest filter radius in map texels (with the bilinear comparison: an anti-aliased edge about 2 texels wide)
const double kDirectionalSunDistance = 1.0e6;	///< a sun given only by its direction (sunPosition all 0) sits this far from the origin
const double kFitReceiverHeight = 60.0;	///< the stable fit covers receivers up to this far above the terrain under the view
const double kMinPhysicalDarkening = 0.25;	///< W5/F5 chunk 5: the physical model darkens a fully shadowed surface by at least this
                                         	///< luminance fraction (dim and moonlit maps, where the sun adds little), scaled by the sun's share
const double kFitStep = 64.0;	///< the light box's size is a multiple of this (world units on the ground plane), with hysteresis
const float kEdgeStep = 0.005f;	///< MSAA: a pixel whose sample depths differ by more than this fraction of the view distance is shaded per sample
// Version 33: the terrain's soft shadows from its heights (shaders/shadow.hlsl TerrainLit)
const UINT kTerrainCoarse = 8;	///< t10's cells: this many height texels a side
float g_terrainSoft[8] = { 0.02f, 3.0f, 640.0f, 16.0f, 8.0f, 0.3f, 0.0f, 2.0f };	///< penumbra per unit of distance, penumbra floor, reach, taps, taps at Low, height bias, lod bias, taps' spacing power

void TerrainSoftTuning()
{
	static bool read = false;
	if (read)
		return;
	read = true;
	char text[256] = {};
	if (GetEnvironmentVariableA("ZHR_TSOFT", text, sizeof(text)) == 0)
		return;
	float v[8] = {};
	const int n = sscanf(text, "%f,%f,%f,%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
	for (int i = 0; i < n && i < 8; ++i)
		g_terrainSoft[i] = v[i];
}

struct CasterConstants
{
	float worldLight[16];
	float alpha[4];	///< reference (0..1), D3DCMPFUNC, texture coordinate set, unused
};

struct ApplyConstants
{
	float invViewProj[16];
	float light[16];
	float vp[4];
	float depthMap[4];
	float camera[4];
	float sun[4];
	float shade[4];
	float flags[4];	// x: 1 = the terrain's depth was copied (t3 / t4): the terrain is not shadowed where it faces away from the sun;
	               	// y: the filter (0 soft, 1 pcf, 2 hard); z: 1 = the point sun's ground-plane projection, 0 = chunk 2's orthographic box
	float lightPos[4];	// xyz: the point sun
	float soft[4];	// x: penumbra radius per world unit of (height above x cot elevation); y / z: min / max radius in texels; w: pcf radius in texels
	float map[4];	// x: size, y: 1 / size, z: a texel's world size on the ground plane, w: map depth per world unit of height
	float conv[4];	// x: a, y: the box's top z, z: the sun's z (depth = a (top - z) / (sunZ - z))
	float edge[4];	// x: the viewport depth at infinity, y: the relative MSAA edge step (0 = every pixel per sample)
	float phys[4];	// W5/F5 chunk 4: xyz the terrain's shadowed / lit ratio (flat ground), w 1 = the physical model
	float ambient[4];	// xyz the ambient light, w the darkness (physical model)
	float diffuse[4];	// xyz the sun's diffuse light
	float tint[4];	// W5/F5 chunk 5: xyz 1 - the map's shadow colour, w its luminance
	float extra[4];	// W5/F5 chunk 5: x the dynamic lights' count, y the physical model's minimum darkening, z the flat ground's N.L
	float lightA[REMASTER_SHADOW_MAX_LIGHTS][4];	// xyz position, w inner range
	float lightB[REMASTER_SHADOW_MAX_LIGHTS][4];	// xyz diffuse, w outer range
	float lightC[REMASTER_SHADOW_MAX_LIGHTS][4];	// xyz ambient
	float realSun[4];	// W5/F5 chunk 5 gates: xyz towards the game's sun without the length (the physical model's N.L), w 1 = t6 / t7 hold the mask
	float look[4];	// look track (version 21): x the evening colour 0..1, y the cloud shadows' strength 0..1, z 1 / the clouds' size, w unused
	float cloud[4];	// look track: xy the clouds' drift (world units, wrapped), zw unused
	float terrainN[4];	// version 32: xy world x, y of t8's texel (0, 0), z texels per world unit, w 1 = t8 holds the terrain's smooth normals
	float terrainNSize[4];	// xy t8's width and height (texels)
	float terrainH[4];	// version 33: x the lowest height, y the heights' span, z 1 = t9 / t10 hold the heights, w the penumbra per unit of distance
	float terrainH2[4];	// x the penumbra's floor (world units), y the longest reach, z t10's cell (texels), w the taps
	float terrainH3[4];	// x the receiver's height bias, y the mips' lod bias, zw t10's width and height
};

bool Finite(float v)
{
	return v == v && v > -1.0e30f && v < 1.0e30f;
}

void Mul(const double a[16], const double b[16], double out[16])
{
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
		{
			double v = 0.0;
			for (int k = 0; k < 4; ++k)
				v += a[r * 4 + k] * b[k * 4 + c];
			out[r * 4 + c] = v;
		}
}

/// 4 x 4 inverse (Gauss-Jordan with partial pivoting); false when singular
bool Invert(const double m[16], double out[16])
{
	double a[4][8];
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 8; ++c)
			a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
	for (int c = 0; c < 4; ++c)
	{
		int pivot = c;
		for (int r = c + 1; r < 4; ++r)
			if (fabs(a[r][c]) > fabs(a[pivot][c]))
				pivot = r;
		if (fabs(a[pivot][c]) < 1e-30)
			return false;
		if (pivot != c)
			for (int k = 0; k < 8; ++k)
			{
				const double t = a[c][k];
				a[c][k] = a[pivot][k];
				a[pivot][k] = t;
			}
		const double inv = 1.0 / a[c][c];
		for (int k = 0; k < 8; ++k)
			a[c][k] *= inv;
		for (int r = 0; r < 4; ++r)
			if (r != c && a[r][c] != 0.0)
			{
				const double f = a[r][c];
				for (int k = 0; k < 8; ++k)
					a[r][k] -= f * a[c][k];
			}
	}
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			out[r * 4 + c] = a[r][c + 4];
	return true;
}

void ToDouble(const D3DMATRIX& m, double out[16])
{
	const float* f = &m._11;
	for (int i = 0; i < 16; ++i)
		out[i] = f[i];
}

struct V3
{
	double x, y, z;
};

V3 Sub(const V3& a, const V3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
V3 Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
double Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Normalised(const V3& a)
{
	const double l = sqrt(Dot(a, a));
	return l > 0.0 ? V3{ a.x / l, a.y / l, a.z / l } : V3{ 0.0, 0.0, 1.0 };
}

/// NDC (x, y, z) through the inverse view-projection to world space
V3 Unproject(const double inv[16], double x, double y, double z)
{
	const double in[4] = { x, y, z, 1.0 };
	double o[4] = {};
	for (int c = 0; c < 4; ++c)
		for (int k = 0; k < 4; ++k)
			o[c] += in[k] * inv[k * 4 + c];
	const double w = fabs(o[3]) > 1e-30 ? o[3] : 1e-30;
	return { o[0] / w, o[1] / w, o[2] / w };
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext, version 12

BOOL NativeDevice8::SetShadowSettings(const RemasterShadowSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterShadowSettings))
	{
		++m_shadowSettingsRefused;
		LogOnce("shadow.settings.size", "SetShadowSettings: a wrong size was refused; the settings are unchanged");
		return FALSE;
	}
	bool reservedZero = true;
	for (UINT r : settings->reserved)
		reservedZero = reservedZero && r == 0;
	const UINT size = settings->mapSize;
	const bool sizeOk = size == 0 || size == 1024 || size == 2048 || size == 4096 || size == 8192;
	const bool offsetOk = settings->fitOffset[0] >= -64.0f && settings->fitOffset[0] <= 64.0f && settings->fitOffset[1] >= -64.0f && settings->fitOffset[1] <= 64.0f;
	const bool lengthOk = settings->length == 0.0f || (settings->length >= 0.5f && settings->length <= 2.0f);	// version 14 (NaN fails both)
	if (settings->enabled > 1 || !sizeOk || !(settings->darkness >= 0.0f && settings->darkness <= 1.5f) || !(settings->depthBias >= 0.0f && settings->depthBias <= 16.0f)
		|| !(settings->normalBias >= 0.0f && settings->normalBias <= 8.0f) || !(settings->slopeBias >= 0.0f && settings->slopeBias <= 16.0f) || settings->filter > 2
		|| !(settings->softness >= 0.0f && settings->softness <= 2.0f) || settings->fit > 1 || !offsetOk || !reservedZero || settings->model > 1 || !lengthOk
		|| settings->terrain > 1 || settings->edges > 1)
	{
		++m_shadowSettingsRefused;
		LogOnce("shadow.settings.invalid", "SetShadowSettings: enabled %u, map %u, darkness %g, bias %g / %g / %g, filter %u, softness %g, fit %u, offset %g, %g, model %u, "
			"length %g, terrain %u refused (out of range: enabled 0 or 1, map 0 / 1024 / 2048 / 4096 / 8192, darkness 0..1.5, depth bias 0..16, normal bias 0..8, "
			"slope bias 0..16, filter 0..2, softness 0..2, fit 0 or 1, offset -64..64, model 0 or 1, length 0 or 0.5..2, terrain 0 or 1, reserved 0); the settings are "
			"unchanged", settings->enabled, settings->mapSize, settings->darkness, settings->depthBias, settings->normalBias, settings->slopeBias, settings->filter,
			settings->softness, settings->fit, settings->fitOffset[0], settings->fitOffset[1], settings->model, settings->length, settings->terrain);
		return FALSE;
	}
	if (memcmp(settings, &m_shadowSettings, sizeof(RemasterShadowSettings)) != 0)
	{
		static const char* const filters[3] = { "soft (contact-hardening)", "pcf", "hard" };
		Log("D3D8on11: shadow settings: %s, map %u, darkness %g (%s), length %g, terrain %s, depth bias %g, normal bias %g texels, slope bias %g, filter %s, "
			"softness %g, fit %s, fit offset %g, %g", settings->enabled ? "on" : "off", size ? size : 4096u, settings->darkness, settings->model ? "physical" : "classic",
			settings->length > 0.0f ? settings->length : 1.0f, settings->terrain ? "casts" : "does not cast",
			settings->depthBias > 0.0f ? settings->depthBias : kDefaultDepthBias, settings->normalBias > 0.0f ? settings->normalBias : kDefaultNormalBias,
			settings->slopeBias > 0.0f ? settings->slopeBias : kDefaultSlopeBias, settings->fit == 1 ? "hard (the chunk 2 fit)" : filters[settings->filter],
			settings->softness, settings->fit == 1 ? "chunk 2 (orthographic, refitted every frame)" : "stable (point sun, ground plane, snapped)",
			settings->fitOffset[0], settings->fitOffset[1]);
		m_shadowFitExtent = 0.0;	// the box's size is chosen afresh
	}
	ShadowCasterFlushDeferred(true, true);	// Phase 7 perf (P3): the casters recorded so far with the settings they were drawn under
	const bool rasterChanged = settings->slopeBias != m_shadowSettings.slopeBias;
	m_shadowSettings = *settings;
	if (rasterChanged)
		SafeRelease(m_shadowCasterRS);	// made again with the new bias
	if (!m_shadowSettings.enabled)
		m_shadowArmed = false;
	return TRUE;
}

BOOL NativeDevice8::SetShadowFrame(const RemasterShadowFrame* frame)
{
	ShadowCasterFlushDeferred(false, false);	// Phase 7 perf (P3): an earlier frame's recorded casters (never applied) are dropped
	m_shadowArmed = false;
	if (!m_shadowSettings.enabled)
		return FALSE;
	if (!frame || frame->size != sizeof(RemasterShadowFrame))
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.size", "SetShadowFrame: a wrong size was refused; the classic shadows stay");
		return FALSE;
	}
	const char* why = nullptr;
	if (m_lost || !m_drawReady || !m_context || m_nativeDrawActive)
		why = "the device is not ready";
	else if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)) || m_passDepth <= 0
		|| (m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_OPAQUE && m_passStack[m_passDepth - 1] != (int)REMASTER_PASS_TERRAIN))
		why = "not inside a Terrain or Opaque pass of the World pass";
	else if (!BoundSceneDepth())	// rscale: the automatic depth buffer, or the scaled world's own
		why = "the depth target is not the scene's depth buffer";
	else if (!(frame->sunDirection[2] > 0.0f) || !(frame->groundMaxZ >= frame->groundMinZ))
		why = "the sun is below the horizon or the height range is empty";
	else if (!Finite(frame->sunDirection[0]) || !Finite(frame->sunDirection[1]) || !Finite(frame->sunDirection[2]) || !Finite(frame->sunPosition[0])
		|| !Finite(frame->sunPosition[1]) || !Finite(frame->sunPosition[2]) || !Finite(frame->groundMinZ) || !Finite(frame->groundMaxZ)
		|| !Finite(frame->casterHeight))
		why = "a sun or height that is not a finite number";	// W5/F5 chunk 5 gates
	if (why)
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.refused", "SetShadowFrame refused at present %llu: %s; the classic shadows stay for that pass (counted)", m_presents, why);
		return FALSE;
	}
	if (!EnsureShadowObjects())
	{
		++m_shadowRefused;
		return FALSE;
	}

	// The camera of this pass (applied inside WORLD before OPAQUE, as W2 found)
	const D3DMATRIX& view = Transform(D3DTS_VIEW);
	const D3DMATRIX& proj = Transform(D3DTS_PROJECTION);
	double dv[16], dp[16], vp[16], inv[16], invView[16];
	ToDouble(view, dv);
	ToDouble(proj, dp);
	Mul(dv, dp, vp);
	if (!Invert(vp, inv) || !Invert(dv, invView))
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.singular", "SetShadowFrame: the camera's view-projection cannot be inverted (present %llu); the classic shadows stay", m_presents);
		return FALSE;
	}
	const V3 camera = { invView[12], invView[13], invView[14] };

	// The part of the frustum between the terrain's lowest point and the casters' top: its 12 edges clipped to that slab
	const double zLo = (double)frame->groundMinZ - 2.0;
	const double zHi = (double)frame->groundMaxZ + (frame->casterHeight > 0.0f ? (double)frame->casterHeight : (double)kDefaultCasterHeight);
	// W5/F5 chunk 3: the stable fit covers the receivers the camera can see up to kFitReceiverHeight above the terrain (units,
	// walls, most roofs); casters up to zHi still cast (the map's depth range), and a taller receiver whose shadow point lies
	// beyond the box is lit. Chunk 2's fit keeps the whole slab.
	const double zClip = m_shadowSettings.fit == 1 ? zHi : (double)frame->groundMaxZ + kFitReceiverHeight;
	V3 corner[8];
	for (int i = 0; i < 8; ++i)
		corner[i] = Unproject(inv, (i & 1) ? 1.0 : -1.0, (i & 2) ? 1.0 : -1.0, (i & 4) ? 1.0 : 0.0);
	static const int edges[12][2] = { { 0, 1 }, { 2, 3 }, { 0, 2 }, { 1, 3 }, { 4, 5 }, { 6, 7 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
	V3 points[24];
	int count = 0;
	for (const auto& e : edges)
	{
		const V3 a = corner[e[0]], b = corner[e[1]];
		double t0 = 0.0, t1 = 1.0;
		const double dz = b.z - a.z;
		if (fabs(dz) < 1e-9)
		{
			if (a.z < zLo || a.z > zClip)
				continue;
		}
		else
		{
			double ta = (zLo - a.z) / dz, tb = (zClip - a.z) / dz;
			if (ta > tb)
			{
				const double t = ta;
				ta = tb;
				tb = t;
			}
			t0 = ta > t0 ? ta : t0;
			t1 = tb < t1 ? tb : t1;
			if (t0 > t1)
				continue;
		}
		points[count++] = { a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0, a.z + dz * t0 };
		points[count++] = { a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1, a.z + dz * t1 };
	}
	if (count < 3)
	{
		++m_shadowRefused;
		LogOnce("shadow.frame.empty", "SetShadowFrame: the camera sees nothing between heights %g and %g (present %llu); the classic shadows stay", zLo, zClip, m_presents);
		return FALSE;
	}

	// W5/F5 chunk 4: the length scales the sun's horizontal component (render only; the game's light is unchanged)
	const double lengthScale = m_shadowSettings.length > 0.0f ? (double)m_shadowSettings.length : 1.0;
	const V3 sun = Normalised({ frame->sunDirection[0] * lengthScale, frame->sunDirection[1] * lengthScale, frame->sunDirection[2] });
	const double softness = m_shadowSettings.softness;
	double light[16] = {};
	double texelWorld = 0.0, extentX = 0.0, extentY = 0.0, extentZ = 0.0, depthPerHeight = 0.0;
	V3 sunPoint = { 0.0, 0.0, 0.0 };
	const bool chunk2Fit = m_shadowSettings.fit == 1;
	if (chunk2Fit)
	{
		// Testing aid (fit 1): chunk 2's orthographic box, refitted to the frustum every frame without snapping
		const V3 f = { -sun.x, -sun.y, -sun.z };
		const V3 upRef = fabs(f.z) > 0.99 ? V3{ 1.0, 0.0, 0.0 } : V3{ 0.0, 0.0, 1.0 };
		const V3 r = Normalised(Cross(upRef, f));
		const V3 u = Cross(f, r);
		double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30, z0 = 1e30, z1 = -1e30;
		for (int i = 0; i < count; ++i)
		{
			const double x = Dot(points[i], r), y = Dot(points[i], u), z = Dot(points[i], f);
			x0 = x < x0 ? x : x0;
			x1 = x > x1 ? x : x1;
			y0 = y < y0 ? y : y0;
			y1 = y > y1 ? y : y1;
			z0 = z < z0 ? z : z0;
			z1 = z > z1 ? z : z1;
		}
		x0 += (double)m_shadowSettings.fitOffset[0] - 2.0;
		x1 += (double)m_shadowSettings.fitOffset[0] + 2.0;
		y0 += (double)m_shadowSettings.fitOffset[1] - 2.0;
		y1 += (double)m_shadowSettings.fitOffset[1] + 2.0;
		z0 -= 10.0;
		z1 += 10.0;
		const double sx = 2.0 / (x1 - x0), sy = 2.0 / (y1 - y0), sz = 1.0 / (z1 - z0);
		const double ortho[16] =
		{
			sx * r.x, sy * u.x, sz * f.x, 0.0,
			sx * r.y, sy * u.y, sz * f.y, 0.0,
			sx * r.z, sy * u.z, sz * f.z, 0.0,
			-sx * x0 - 1.0, -sy * y0 - 1.0, -sz * z0, 1.0,
		};
		memcpy(light, ortho, sizeof(light));
		extentX = x1 - x0;
		extentY = y1 - y0;
		extentZ = z1 - z0;
		texelWorld = (extentX > extentY ? extentX : extentY) / (double)m_shadowMapSize;
		depthPerHeight = sz * sun.z;
		m_shadowGridOrigin[0] = m_shadowGridOrigin[1] = 0.0f;
	}
	else
	{
		// The stable fit (W5/F5 chunk 3). The sun is the classic shadows' point light, so every object's shadow points away
		// from the same point as its classic volume. The map holds the central projection from that point onto the ground
		// plane z = zRef: a point P lands at q = L + (P - L) (L.z - zRef) / (L.z - P.z), which is where its shadow falls on
		// that plane, so the map's texel grid is a grid on the ground, fixed in the world, with texels of one size everywhere
		// on it. The box around the camera's view is snapped to whole texels, and its size to steps of kFitStep with
		// hysteresis, so panning moves the box by whole texels only and a texel always covers the same piece of the world.
		sunPoint = { frame->sunPosition[0], frame->sunPosition[1], frame->sunPosition[2] };
		if (Dot(sunPoint, sunPoint) > 0.0 && lengthScale != 1.0)
		{
			// W5/F5 chunk 4: the point sun's horizontal distance scaled about the ground under the screen's centre (where the
			// game aims sunDirection), so the shadows there are lengthScale times as long and keep their direction
			const V3 nearC = Unproject(inv, 0.0, 0.0, 0.0), farC = Unproject(inv, 0.0, 0.0, 1.0);
			const double gz = 0.5 * ((double)frame->groundMinZ + (double)frame->groundMaxZ);
			V3 g = camera;
			if (farC.z < nearC.z - 1e-6 && nearC.z > gz)
			{
				const double t = (nearC.z - gz) / (nearC.z - farC.z);
				g = { nearC.x + (farC.x - nearC.x) * t, nearC.y + (farC.y - nearC.y) * t, gz };
			}
			sunPoint.x = g.x + (sunPoint.x - g.x) * lengthScale;
			sunPoint.y = g.y + (sunPoint.y - g.y) * lengthScale;
		}
		if (Dot(sunPoint, sunPoint) <= 0.0)
			sunPoint = { sun.x * kDirectionalSunDistance, sun.y * kDirectionalSunDistance, sun.z * kDirectionalSunDistance };
		else if (!(sunPoint.z > zHi + 50.0))
		{
			LogOnce("shadow.frame.sunlow", "SetShadowFrame: the sun point (%g, %g, %g) is not above the casters' top %g; a sun far along the direction is used",
				sunPoint.x, sunPoint.y, sunPoint.z, zHi);
			sunPoint = { sun.x * kDirectionalSunDistance, sun.y * kDirectionalSunDistance, sun.z * kDirectionalSunDistance };
		}
		if (!(sunPoint.z > zHi + 50.0))
		{
			// W5/F5 chunk 5 gates: a sun only just above the horizon (far along its direction still not above the casters' top)
			// would divide by about 0 below
			++m_shadowRefused;
			LogOnce("shadow.frame.sunflat", "SetShadowFrame: the sun is too close to the horizon (sun point z %g, casters' top %g; present %llu); the classic "
				"shadows stay", sunPoint.z, zHi, m_presents);
			return FALSE;
		}
		const double zRef = zLo;
		const double planeDist = sunPoint.z - zRef;
		double qx0 = 1e30, qx1 = -1e30, qy0 = 1e30, qy1 = -1e30;
		for (int i = 0; i < count; ++i)
		{
			const double k = planeDist / (sunPoint.z - points[i].z);
			const double qx = sunPoint.x + (points[i].x - sunPoint.x) * k, qy = sunPoint.y + (points[i].y - sunPoint.y) * k;
			qx0 = qx < qx0 ? qx : qx0;
			qx1 = qx > qx1 ? qx : qx1;
			qy0 = qy < qy0 ? qy : qy0;
			qy1 = qy > qy1 ? qy : qy1;
		}
		const double range = (qx1 - qx0) > (qy1 - qy0) ? (qx1 - qx0) : (qy1 - qy0);
		const double margin = 2.0 * (kMaxPenumbraWorld * (softness > 1.0 ? softness : 1.0) + 8.0);	// the filter's reach and a few texels
		const double need = range + margin;
		double extent = m_shadowFitExtent;
		if (!(extent > 0.0 && need <= extent && need >= extent * 0.8))
		{
			extent = ceil(need / kFitStep) * kFitStep;
			if (m_shadowFitExtent > 0.0)
				++m_shadowFitChanges;
			m_shadowFitExtent = extent;
		}
		texelWorld = extent / (double)m_shadowMapSize;
		const double cx = floor(((qx0 + qx1) * 0.5 + (double)m_shadowSettings.fitOffset[0]) / texelWorld + 0.5) * texelWorld;
		const double cy = floor(((qy0 + qy1) * 0.5 + (double)m_shadowSettings.fitOffset[1]) / texelWorld + 0.5) * texelWorld;
		const double h = extent * 0.5;
		const double zTop = zHi + 10.0, zBottom = zLo - 20.0;
		const double a = (sunPoint.z - zBottom) / (zTop - zBottom);
		// clip x = (D x + (cx - Lx) z + Lx zRef - cx Lz) / h, y likewise, z = a (zTop - z), w = Lz - z: x / w and y / w are
		// (q - c) / h, z / w runs from 0 at the box's top to 1 at its bottom along every ray from the sun
		const double persp[16] =
		{
			planeDist / h, 0.0, 0.0, 0.0,
			0.0, planeDist / h, 0.0, 0.0,
			(cx - sunPoint.x) / h, (cy - sunPoint.y) / h, -a, -1.0,
			(sunPoint.x * zRef - cx * sunPoint.z) / h, (sunPoint.y * zRef - cy * sunPoint.z) / h, a * zTop, sunPoint.z,
		};
		memcpy(light, persp, sizeof(light));
		extentX = extentY = extent;
		extentZ = zTop - zBottom;
		depthPerHeight = a * (sunPoint.z - zTop) / (planeDist * planeDist);
		// the map's first texel in world texels, mod 1024 (the filter's rotation is hashed from the world texel)
		const double ox = fmod(floor((cx - h) / texelWorld + 0.5), 1024.0), oy = fmod(floor(-(cy + h) / texelWorld + 0.5), 1024.0);
		m_shadowGridOrigin[0] = (float)(ox < 0.0 ? ox + 1024.0 : ox);
		m_shadowGridOrigin[1] = (float)(oy < 0.0 ? oy + 1024.0 : oy);
		m_shadowConv[0] = (float)a;
		m_shadowConv[1] = (float)zTop;
		m_shadowConv[2] = (float)sunPoint.z;
	}
	for (int i = 0; i < 16; ++i)
	{
		m_shadowLight[i] = (float)light[i];
		m_shadowInvViewProj[i] = (float)inv[i];
	}
	m_shadowPointSun = !chunk2Fit;
	m_shadowSunPoint[0] = (float)sunPoint.x;
	m_shadowSunPoint[1] = (float)sunPoint.y;
	m_shadowSunPoint[2] = (float)sunPoint.z;
	m_shadowCamera[0] = (float)camera.x;
	m_shadowCamera[1] = (float)camera.y;
	m_shadowCamera[2] = (float)camera.z;
	m_shadowSun[0] = (float)sun.x;
	m_shadowSun[1] = (float)sun.y;
	m_shadowSun[2] = (float)sun.z;
	const float darkness = m_shadowSettings.darkness;
	for (int c = 0; c < 3; ++c)
	{
		const float col = frame->shadowColor[c] < 0.0f ? 0.0f : frame->shadowColor[c] > 1.0f ? 1.0f : frame->shadowColor[c];
		float shade = darkness * (1.0f - col);
		m_shadowShade[c] = shade > 1.0f ? 1.0f : shade;
	}
	// W5/F5 chunk 4: the physical model. A shadowed pixel keeps the light the sun does not add: on flat ground (the terrain)
	// A / (A + D sin(elevation)) per channel; objects use their own N.L in the shader
	m_shadowPhysical[3] = m_shadowSettings.model == 1 ? 1.0f : 0.0f;
	// W5/F5 chunk 5 gates: the light the sun adds comes from the game's own sun (the length moves the shadows, not the light)
	const V3 realSun = Normalised({ frame->sunDirection[0], frame->sunDirection[1], frame->sunDirection[2] });
	m_shadowRealSun[0] = (float)realSun.x;
	m_shadowRealSun[1] = (float)realSun.y;
	m_shadowRealSun[2] = (float)realSun.z;
	const double sinE = realSun.z;	// the sun's elevation over the ground under the screen's centre (without the length)
	for (int c = 0; c < 3; ++c)
	{
		const int shift = 16 - 8 * c;
		m_shadowAmbient[c] = (float)((frame->ambient >> shift) & 0xFF) / 255.0f;
		m_shadowDiffuse[c] = (float)((frame->diffuse >> shift) & 0xFF) / 255.0f;
		const double lit = (double)m_shadowAmbient[c] + (double)m_shadowDiffuse[c] * (sinE > 0.0 ? sinE : 0.0);
		m_shadowPhysical[c] = lit > 1e-6 ? (float)((double)m_shadowAmbient[c] / lit) : 1.0f;
	}
	m_shadowTerrainCasts = m_shadowSettings.terrain != 0;
	m_shadowTerrainValid = false;	// chunk 4: copied at this frame's TERRAIN end (armed at TERRAIN's begin), else not at all
	m_shadowDepthPerHeight = (float)depthPerHeight;
	m_shadowTexelWorld = (float)texelWorld;
	m_shadowEdgeInfinity = proj._34 != 0.0f ? m_viewport.MinZ + proj._33 * (m_viewport.MaxZ - m_viewport.MinZ) : 0.0f;
	m_shadowView = view;
	m_shadowViewport = m_viewport;
	m_shadowCasterWorldSerial = ~0ull;
	m_shadowCasterKey = ~0ull;

	m_context->ClearDepthStencilView(m_shadowDSV, D3D11_CLEAR_DEPTH, 1.0f, 0);
	m_shadowLightCount = 0;	// W5/F5 chunk 5: SetShadowLights gives this frame's
	m_shadowTint[3] = 0.0f;
	for (int c = 0; c < 3; ++c)
	{
		const float col = frame->shadowColor[c] < 0.0f ? 0.0f : frame->shadowColor[c] > 1.0f ? 1.0f : frame->shadowColor[c];
		m_shadowTint[c] = 1.0f - col;
	}
	m_shadowTint[3] = 0.2126f * m_shadowTint[0] + 0.7152f * m_shadowTint[1] + 0.0722f * m_shadowTint[2];
	m_shadowSinElevation = (float)(sinE > 0.0 ? sinE : 0.0);
	m_shadowMaskUsed = false;	// W5/F5 chunk 5 gates: cleared at this frame's first additive draw
	m_shadowArmed = true;
	++m_shadowFrames;
	NotePassEvent("shadow-frame");
	if (!m_shadowLoggedFirst)
	{
		m_shadowLoggedFirst = true;
		Log("D3D8on11: shadow map: first frame at present %llu: %ux%u, %s, light box %.1f x %.1f x %.1f units (%.3f units per texel), sun (%.3f, %.3f, %.3f), "
			"sun point (%.1f, %.1f, %.1f), heights %.1f..%.1f, camera (%.1f, %.1f, %.1f), %u sample(s)", m_presents, m_shadowMapSize, m_shadowMapSize,
			chunk2Fit ? "the chunk 2 fit" : "the stable fit", extentX, extentY, extentZ, m_shadowTexelWorld, sun.x, sun.y, sun.z, sunPoint.x, sunPoint.y,
			sunPoint.z, zLo, zClip, camera.x, camera.y, camera.z, m_sampleCount);
	}
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------
// The passes

void NativeDevice8::ShadowAtMarker(RemasterPass pass, BOOL begin)
{
	if (!m_shadowArmed)
		return;
	if (pass == REMASTER_PASS_OPAQUE && !begin)
	{
		ShadowApply();
		m_shadowArmed = false;
		return;
	}
	if (pass == REMASTER_PASS_TERRAIN && !begin)
	{
		ShadowTerrainAtMarker();	// chunk 4: armed at TERRAIN's begin; the frame stays armed until OPAQUE ends
		return;
	}
	if (!begin)
	{
		m_shadowArmed = false;	// another pass ended first (a mismatch): nothing is applied
		ShadowCasterFlushDeferred(false, false);	// Phase 7 perf (P3)
	}
}

BOOL NativeDevice8::SetShadowCasterMode(UINT mode)
{
	if (mode > 3u)
	{
		LogOnce("shadow.castermode", "SetShadowCasterMode: an unknown mode %u was refused; the mode is unchanged", mode);
		return FALSE;
	}
	m_shadowCasterMode = mode;
	ShadowCasterTargetRestore();
	return TRUE;
}

// Version 32: the terrain's smooth normals. The receivers shade terrain pixels by them: the slope rebuilt from the depth buffer is
// one plane per triangle, and the shadow's fade on faces turned from the sun showed every triangle (stair-step lines, square patches).
BOOL NativeDevice8::SetTerrainNormals(const RemasterTerrainNormals* normals)
{
	m_terrainNormalTexels.clear();
	m_terrainNormalTexels.shrink_to_fit();
	m_terrainNormalSize[0] = m_terrainNormalSize[1] = 0;
	m_terrainNormalFailed = false;
	SafeRelease(m_terrainNormalSRV);
	m_terrainHeightTexels.clear();
	m_terrainHeightTexels.shrink_to_fit();
	m_terrainHeightFailed = false;
	SafeRelease(m_terrainHeightSRV);
	SafeRelease(m_terrainHeightMaxSRV);
	if (!normals)
		return TRUE;
	const UINT version32Size = (UINT)offsetof(RemasterTerrainNormals, heights);
	if (normals->size != sizeof(RemasterTerrainNormals) && normals->size != version32Size)
	{
		LogOnce("terrainnormals.size", "SetTerrainNormals: wrong size %u (expected %u); none", normals->size, (unsigned)sizeof(RemasterTerrainNormals));
		return FALSE;
	}
	const RemasterTerrainNormals& t = *normals;
	bool ok = t.texels != nullptr && t.width >= 2 && t.width <= 2048 && t.height >= 2 && t.height <= 2048 && t.texelsPerUnit > 0.0f
		&& t.texelsPerUnit <= 1.0f && Finite(t.origin[0]) && Finite(t.origin[1]) && t.origin[0] >= -100000.0f && t.origin[0] <= 100000.0f
		&& t.origin[1] >= -100000.0f && t.origin[1] <= 100000.0f && t.reserved[0] == 0 && t.reserved[1] == 0;
	const size_t count = ok ? (size_t)t.width * t.height : 0;
	for (size_t i = 0; ok && i < count * 3; ++i)
		ok = t.texels[i] >= -1.001f && t.texels[i] <= 1.001f;	// NaN fails too
	if (!ok)
	{
		LogOnce("terrainnormals.invalid", "SetTerrainNormals: refused (%ux%u, %g texels per unit, origin %g %g); none", t.width, t.height,
			(double)t.texelsPerUnit, (double)t.origin[0], (double)t.origin[1]);
		return FALSE;
	}
	m_terrainNormalTexels.resize(count * 4);
	for (size_t i = 0; i < count; ++i)
	{
		for (int k = 0; k < 3; ++k)
		{
			const float v = t.texels[i * 3 + k];
			m_terrainNormalTexels[i * 4 + k] = (short)lrintf((v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v)) * 32767.0f);
		}
		m_terrainNormalTexels[i * 4 + 3] = 32767;
	}
	m_terrainNormalSize[0] = t.width;
	m_terrainNormalSize[1] = t.height;
	m_terrainNormalOrigin[0] = t.origin[0];
	m_terrainNormalOrigin[1] = t.origin[1];
	m_terrainNormalTexelsPerUnit = t.texelsPerUnit;
	Log("D3D8on11: shadow map: terrain normals %ux%u (%g world units per texel) for the receivers' terrain slope", t.width, t.height,
		1.0 / (double)t.texelsPerUnit);
	// version 33: the heights, for the terrain's soft shadows
	const float* heights = normals->size == sizeof(RemasterTerrainNormals) ? t.heights : nullptr;
	if (heights)
	{
		float lo = 1e30f, hi = -1e30f;
		bool valid = true;
		for (size_t i = 0; valid && i < count; ++i)
		{
			const float h = heights[i];
			valid = h >= -1000.0f && h <= 10000.0f;	// NaN fails too
			lo = h < lo ? h : lo;
			hi = h > hi ? h : hi;
		}
		if (!valid)
		{
			LogOnce("terrainheights.invalid", "SetTerrainNormals: heights out of range (-1000..10000) refused; the height map casts into the shadow map");
			return TRUE;
		}
		const float span = hi - lo > 1.0f ? hi - lo : 1.0f;
		m_terrainHeightTexels.resize(count);
		for (size_t i = 0; i < count; ++i)
			m_terrainHeightTexels[i] = (unsigned short)lrintf((heights[i] - lo) / span * 65535.0f);
		m_terrainHeightRange[0] = lo;
		m_terrainHeightRange[1] = span;
		Log("D3D8on11: shadow map: terrain heights %.1f..%.1f: the terrain's shadows come from its heights (soft)", (double)lo, (double)hi);
	}
	return TRUE;
}

// Version 33: t9 (the heights with mips of the highest height) and t10 (each kTerrainCoarse cell's highest height, with its neighbours' and one
// texel past its edge, so a bilinear sample anywhere in the cell or next to it is never above it)
void NativeDevice8::TerrainHeightTextures()
{
	if (m_terrainHeightSRV || m_terrainHeightFailed || m_terrainHeightTexels.empty() || !m_device)
		return;
	const UINT w = m_terrainNormalSize[0], h = m_terrainNormalSize[1];
	std::vector<std::vector<unsigned short>> mips;
	std::vector<UINT> mw, mh;
	mips.push_back(m_terrainHeightTexels);
	mw.push_back(w);
	mh.push_back(h);
	while (mw.back() > 1 || mh.back() > 1)
	{
		const UINT pw = mw.back(), ph = mh.back();
		const UINT nw = pw > 1 ? pw / 2 : 1, nh = ph > 1 ? ph / 2 : 1;
		const std::vector<unsigned short>& p = mips.back();
		std::vector<unsigned short> n((size_t)nw * nh);
		for (UINT y = 0; y < nh; ++y)
		{
			for (UINT x = 0; x < nw; ++x)
			{
				const UINT x0 = x * 2 < pw ? x * 2 : pw - 1, x1 = x * 2 + 1 < pw ? x * 2 + 1 : pw - 1;
				const UINT y0 = y * 2 < ph ? y * 2 : ph - 1, y1 = y * 2 + 1 < ph ? y * 2 + 1 : ph - 1;
				const unsigned short a = p[(size_t)y0 * pw + x0] > p[(size_t)y0 * pw + x1] ? p[(size_t)y0 * pw + x0] : p[(size_t)y0 * pw + x1];
				const unsigned short b = p[(size_t)y1 * pw + x0] > p[(size_t)y1 * pw + x1] ? p[(size_t)y1 * pw + x0] : p[(size_t)y1 * pw + x1];
				n[(size_t)y * nw + x] = a > b ? a : b;
			}
		}
		mips.push_back(std::move(n));
		mw.push_back(nw);
		mh.push_back(nh);
	}
	const UINT cw = (w + kTerrainCoarse - 1) / kTerrainCoarse, ch = (h + kTerrainCoarse - 1) / kTerrainCoarse;
	std::vector<unsigned short> cell((size_t)cw * ch), coarse((size_t)cw * ch);
	for (UINT cy = 0; cy < ch; ++cy)
	{
		for (UINT cx = 0; cx < cw; ++cx)
		{
			unsigned short m = 0;
			const UINT xa = cx * kTerrainCoarse > 0 ? cx * kTerrainCoarse - 1 : 0, ya = cy * kTerrainCoarse > 0 ? cy * kTerrainCoarse - 1 : 0;
			const UINT xb = (cx + 1) * kTerrainCoarse < w ? (cx + 1) * kTerrainCoarse : w - 1, yb = (cy + 1) * kTerrainCoarse < h ? (cy + 1) * kTerrainCoarse : h - 1;
			for (UINT y = ya; y <= yb; ++y)
				for (UINT x = xa; x <= xb; ++x)
					m = m_terrainHeightTexels[(size_t)y * w + x] > m ? m_terrainHeightTexels[(size_t)y * w + x] : m;
			cell[(size_t)cy * cw + cx] = m;
		}
	}
	for (UINT cy = 0; cy < ch; ++cy)
	{
		for (UINT cx = 0; cx < cw; ++cx)
		{
			unsigned short m = 0;
			for (int dy = -1; dy <= 1; ++dy)
			{
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int x = (int)cx + dx, y = (int)cy + dy;
					if (x >= 0 && y >= 0 && x < (int)cw && y < (int)ch)
						m = cell[(size_t)y * cw + x] > m ? cell[(size_t)y * cw + x] : m;
				}
			}
			coarse[(size_t)cy * cw + cx] = m;
		}
	}
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = w;
	td.Height = h;
	td.MipLevels = (UINT)mips.size();
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R16_UNORM;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_IMMUTABLE;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	std::vector<D3D11_SUBRESOURCE_DATA> init(mips.size());
	for (size_t i = 0; i < mips.size(); ++i)
	{
		init[i].pSysMem = mips[i].data();
		init[i].SysMemPitch = mw[i] * sizeof(unsigned short);
	}
	ID3D11Texture2D* tex = nullptr;
	HRESULT hr = m_device->CreateTexture2D(&td, init.data(), &tex);
	if (SUCCEEDED(hr))
		hr = m_device->CreateShaderResourceView(tex, nullptr, &m_terrainHeightSRV);
	SafeRelease(tex);
	if (SUCCEEDED(hr))
	{
		td.Width = cw;
		td.Height = ch;
		td.MipLevels = 1;
		D3D11_SUBRESOURCE_DATA ci = {};
		ci.pSysMem = coarse.data();
		ci.SysMemPitch = cw * sizeof(unsigned short);
		hr = m_device->CreateTexture2D(&td, &ci, &tex);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(tex, nullptr, &m_terrainHeightMaxSRV);
		SafeRelease(tex);
	}
	if (FAILED(hr) || !m_terrainHeightSRV || !m_terrainHeightMaxSRV)
	{
		LogOnce("shadow.terrainheights", "shadow map: the terrain heights' textures could not be made (hr 0x%08lX); the height map casts into the shadow map",
			(unsigned long)hr);
		SafeRelease(m_terrainHeightSRV);
		SafeRelease(m_terrainHeightMaxSRV);
		m_terrainHeightFailed = true;
		return;
	}
	m_terrainHeightMaxSize[0] = cw;
	m_terrainHeightMaxSize[1] = ch;
}

// W5/F5 chunk 5 (version 15): the armed frame's dynamic point lights. Their light is not the sun's, so the receivers take away
// only the sun's share of a pixel's light (shaders/shadow.hlsl DynamicLight).
BOOL NativeDevice8::SetShadowLights(const RemasterShadowLight* lights, UINT count)
{
	const char* why = nullptr;
	if (!m_shadowArmed && !m_aoArmed)	// F4 chunk 3: the ambient occlusion's ambient model takes them too
		why = "no frame is armed";
	else if (count > REMASTER_SHADOW_MAX_LIGHTS)
		why = "more lights than REMASTER_SHADOW_MAX_LIGHTS";
	else if (count && !lights)
		why = "no lights given";
	else
	{
		for (UINT i = 0; i < count && !why; ++i)
		{
			const RemasterShadowLight& l = lights[i];
			bool ok = l.innerRange >= 0.0f && l.outerRange > l.innerRange && l.outerRange <= 100000.0f;
			for (int k = 0; k < 3; ++k)
				ok = ok && l.position[k] >= -1.0e6f && l.position[k] <= 1.0e6f && l.diffuse[k] >= 0.0f && l.diffuse[k] <= 8.0f && l.ambient[k] >= 0.0f
					&& l.ambient[k] <= 8.0f;
			if (!ok)
				why = "a range, position or colour out of range (or NaN)";
		}
	}
	if (why)
	{
		++m_shadowLightsRefused;
		LogOnce("shadow.lights", "SetShadowLights: %u light(s) refused (%s); the frame keeps the lights it had", count, why);
		return FALSE;
	}
	for (UINT i = 0; i < count; ++i)
		m_shadowLights[i] = lights[i];
	m_shadowLightCount = count;
	if (count)
	{
		++m_shadowLightFrames;
		m_shadowLightsGiven += count;
	}
	return TRUE;
}

// W5/F5 chunk 4: a run of cast-only draws keeps the shadow map bound between its draws (one target switch per run instead of two
// per draw); the scene's target and viewport come back here, when the mode changes, at a pass marker and before the receivers.
void NativeDevice8::ShadowCasterTargetRestore()
{
	if (!m_shadowCasterTargetBound)
		return;
	m_shadowCasterTargetBound = false;
	if (!m_context)
		return;
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	m_context->RSSetViewports(1, &m_bound.viewport);
}

bool NativeDevice8::EnsureShadowObjects()
{
	if (m_shadowFailed)
		return false;
	const char* what = nullptr;
	HRESULT hr = S_OK;
	if (!m_shadowCasterVS)
	{
		what = "shaders";
		hr = m_device->CreateVertexShader(g_shadow_caster_vs, sizeof(g_shadow_caster_vs), nullptr, &m_shadowCasterVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_shadow_caster_trees_vs, sizeof(g_shadow_caster_trees_vs), nullptr, &m_shadowTreeVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_caster_alpha_ps, sizeof(g_shadow_caster_alpha_ps), nullptr, &m_shadowAlphaPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreateVertexShader(g_shadow_full_vs, sizeof(g_shadow_full_vs), nullptr, &m_shadowFullVS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_apply_ps, sizeof(g_shadow_apply_ps), nullptr, &m_shadowApplyPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_apply_ms_ps, sizeof(g_shadow_apply_ms_ps), nullptr, &m_shadowApplyMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_apply_px_ms_all_ps, sizeof(g_shadow_apply_px_ms_all_ps), nullptr, &m_shadowApplyPxMSAllPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_apply_px_ms_ps, sizeof(g_shadow_apply_px_ms_ps), nullptr, &m_shadowApplyPxMSPS);
		if (SUCCEEDED(hr))
			hr = m_device->CreatePixelShader(g_shadow_min_ps, sizeof(g_shadow_min_ps), nullptr, &m_shadowMinPS);
		if (SUCCEEDED(hr))
		{
			what = "constant buffers";
			D3D11_BUFFER_DESC bd = {};
			bd.ByteWidth = sizeof(CasterConstants);
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			hr = m_device->CreateBuffer(&bd, nullptr, &m_shadowCasterCB);
			if (SUCCEEDED(hr))
			{
				bd.ByteWidth = (sizeof(ApplyConstants) + 15) / 16 * 16;
				bd.Usage = D3D11_USAGE_DEFAULT;
				bd.CPUAccessFlags = 0;
				hr = m_device->CreateBuffer(&bd, nullptr, &m_shadowApplyCB);
			}
		}
		if (SUCCEEDED(hr))
		{
			what = "states";
			D3D11_DEPTH_STENCIL_DESC dd = {};
			dd.DepthEnable = TRUE;
			dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
			hr = m_device->CreateDepthStencilState(&dd, &m_shadowCasterDS);
			if (SUCCEEDED(hr))
			{
				D3D11_SAMPLER_DESC sd = {};
				sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
				sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
				sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
				sd.MaxLOD = D3D11_FLOAT32_MAX;
				hr = m_device->CreateSamplerState(&sd, &m_shadowCmpSampler);
				if (SUCCEEDED(hr))
				{
					D3D11_SAMPLER_DESC pd = {};
					pd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
					pd.AddressU = pd.AddressV = pd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
					pd.ComparisonFunc = D3D11_COMPARISON_NEVER;
					pd.MaxLOD = D3D11_FLOAT32_MAX;
					hr = m_device->CreateSamplerState(&pd, &m_shadowPointSampler);	// the blocker search's Gather
				}
			}
			if (SUCCEEDED(hr))
			{
				D3D11_BLEND_DESC bd = {};
				bd.RenderTarget[0].BlendEnable = TRUE;
				bd.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR;
				bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
				bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
				bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
				bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				hr = m_device->CreateBlendState(&bd, &m_shadowMultiply);
			}
		}
	}
	if (SUCCEEDED(hr) && !m_shadowCasterRS)
	{
		what = "rasteriser state";
		D3D11_RASTERIZER_DESC rd = {};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		rd.DepthBias = 0;
		rd.SlopeScaledDepthBias = m_shadowSettings.slopeBias > 0.0f ? m_shadowSettings.slopeBias : kDefaultSlopeBias;
		rd.DepthBiasClamp = 0.0f;
		rd.DepthClipEnable = FALSE;	// casters beyond the box's near side are flattened onto it, not lost
		hr = m_device->CreateRasterizerState(&rd, &m_shadowCasterRS);
	}
	const UINT size = m_shadowSettings.mapSize ? m_shadowSettings.mapSize : 4096u;
	if (SUCCEEDED(hr) && m_shadowMap && m_shadowMapSize != size)
	{
		SafeRelease(m_shadowMinMidSRV);
		SafeRelease(m_shadowMinMidRTV);
		SafeRelease(m_shadowMinMid);
		SafeRelease(m_shadowMinSRV);
		SafeRelease(m_shadowMinRTV);
		SafeRelease(m_shadowMinMap);
		SafeRelease(m_shadowSRV);
		SafeRelease(m_shadowDSV);
		SafeRelease(m_shadowMap);
	}
	if (SUCCEEDED(hr) && !m_shadowMap)
	{
		what = "shadow map";
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = td.Height = size;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R32_TYPELESS;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
		hr = m_device->CreateTexture2D(&td, nullptr, &m_shadowMap);
		if (SUCCEEDED(hr))
		{
			D3D11_DEPTH_STENCIL_VIEW_DESC dsd = {};
			dsd.Format = DXGI_FORMAT_D32_FLOAT;
			dsd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
			hr = m_device->CreateDepthStencilView(m_shadowMap, &dsd, &m_shadowDSV);
		}
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
			sd.Format = DXGI_FORMAT_R32_FLOAT;
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
			hr = m_device->CreateShaderResourceView(m_shadowMap, &sd, &m_shadowSRV);
		}
		if (SUCCEEDED(hr))
		{
			// W5/F5 chunk 3: the tile minimum (kMinTile in shaders/shadow.hlsl is 16; the map sizes are multiples of 16)
			what = "shadow map's tile minimum";
			D3D11_TEXTURE2D_DESC md = td;
			md.Width = md.Height = size / 16;
			md.Format = DXGI_FORMAT_R32_FLOAT;
			md.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			hr = m_device->CreateTexture2D(&md, nullptr, &m_shadowMinMap);
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_shadowMinMap, nullptr, &m_shadowMinRTV);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_shadowMinMap, nullptr, &m_shadowMinSRV);
			md.Width = md.Height = size / 4;
			if (SUCCEEDED(hr))
				hr = m_device->CreateTexture2D(&md, nullptr, &m_shadowMinMid);
			if (SUCCEEDED(hr))
				hr = m_device->CreateRenderTargetView(m_shadowMinMid, nullptr, &m_shadowMinMidRTV);
			if (SUCCEEDED(hr))
				hr = m_device->CreateShaderResourceView(m_shadowMinMid, nullptr, &m_shadowMinMidSRV);
		}
		if (SUCCEEDED(hr))
		{
			m_shadowMapSize = size;
			Log("D3D8on11: shadow map made: %ux%u R32, %.1f MB", size, size, (double)size * size * 4.0 / (1024.0 * 1024.0));
		}
	}
	if (SUCCEEDED(hr) && !m_shadowDepthSRV && m_sceneDepth)
	{
		what = "scene depth view";
		D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
		sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		if (m_sampleCount > 1)
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		}
		else
		{
			sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			sd.Texture2D.MipLevels = 1;
		}
		hr = m_device->CreateShaderResourceView(m_sceneDepth, &sd, &m_shadowDepthSRV);
	}
	if (FAILED(hr) || !m_shadowDepthSRV)
	{
		LogOnce("shadow.create", "shadow map: the %s could not be created (hr 0x%08lX); the shadow map is off until the next Reset, the classic shadows stay",
			what ? what : "scene depth view", (unsigned long)hr);
		TraceNote("unsupported", "shadow.create", what ? what : "objects");
		ReleaseShadow();
		m_shadowFailed = true;
		return false;
	}
	return true;
}

void NativeDevice8::ShadowCasterAfterDraw(D3DPRIMITIVETYPE type, bool indexed, UINT count, UINT start, INT baseVertex)
{
	// W5/F5 chunk 4: casters come from OPAQUE, and from TERRAIN when the terrain casts (the frame is armed at TERRAIN's begin;
	// draws between the two passes never cast, as in chunk 3); a NO_CAST draw never casts
	const int top = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	const bool terrainPass = top == (int)REMASTER_PASS_TERRAIN;
	if (!(top == (int)REMASTER_PASS_OPAQUE || (terrainPass && m_shadowTerrainCasts)))
		return;
	if (top == (int)REMASTER_PASS_OPAQUE && m_shadowCasterMode != 2u)
		ShadowMaskAfterDraw(indexed, count, start, baseVertex);	// W5/F5 chunk 5 gates: the light an additive draw adds keeps it
	if (m_shadowCasterMode == 1u || (m_shadowCasterMode == 3u && TerrainHeightShadows()))
	{
		++m_shadowNoCast;
		return;
	}
	if (type != D3DPT_TRIANGLELIST && type != D3DPT_TRIANGLESTRIP)
	{
		++m_shadowSkipType;
		return;
	}
	const DWORD* rs = m_renderStates;
	const DWORD zfunc = rs[D3DRS_ZFUNC];
	if (!rs[D3DRS_ZENABLE] || !rs[D3DRS_ZWRITEENABLE] || !(rs[D3DRS_COLORWRITEENABLE] & 0xF) || (zfunc != D3DCMP_LESS && zfunc != D3DCMP_LESSEQUAL))
	{
		++m_shadowSkipState;
		return;
	}
	const bool alphaTest = rs[D3DRS_ALPHATESTENABLE] != 0 && m_bound.srv[0] != nullptr && (m_textureStageStates[0][D3DTSS_TEXCOORDINDEX] & 0xFFFF0000u) == 0
		&& rs[D3DRS_ALPHAFUNC] != D3DCMP_ALWAYS;
	if (rs[D3DRS_ALPHABLENDENABLE] && !alphaTest)
	{
		++m_shadowSkipBlend;
		return;
	}
	if (rs[D3DRS_ALPHABLENDENABLE] && rs[D3DRS_DESTBLEND] == D3DBLEND_ONE && rs[D3DRS_SRCBLEND] != D3DBLEND_BOTHSRCALPHA
		&& rs[D3DRS_SRCBLEND] != D3DBLEND_BOTHINVSRCALPHA)
	{
		++m_shadowSkipAdditive;	// W5/F5 chunk 5 gates: an additive draw (a glow, a flame) never casts, even when alpha-tested
		return;
	}
	if (!BoundSceneDepth())
	{
		++m_shadowSkipTarget;
		return;
	}
	bool tree = false;
	if (m_drawLegacyVS)
	{
		if (!m_drawLegacyVS->entry || m_drawLegacyVS->entry->hash != kTreesVsoHash)
		{
			++m_shadowSkipShader;
			return;
		}
		tree = true;
	}
	else if ((m_vertexShader & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW)
	{
		++m_shadowSkipShader;
		return;
	}
	if (memcmp(&Transform(D3DTS_VIEW), &m_shadowView, sizeof(D3DMATRIX)) != 0)
	{
		++m_shadowSkipView;
		return;
	}

	// The constants: world x light, the alpha test
	const UINT tcSet = m_textureStageStates[0][D3DTSS_TEXCOORDINDEX] & 7u;
	const unsigned long long key = alphaTest ? (1ull << 40) | ((unsigned long long)(rs[D3DRS_ALPHAREF] & 0xFF) << 16) | ((rs[D3DRS_ALPHAFUNC] & 0xF) << 4) | tcSet : 0ull;
	if (m_shadowCasterWorldSerial != m_worldSerial || m_shadowCasterKey != key)
	{
		double w[16], l[16], wl[16];
		ToDouble(Transform(D3DTS_WORLD), w);
		for (int i = 0; i < 16; ++i)
			l[i] = m_shadowLight[i];
		Mul(w, l, wl);
		float* c = m_shadowCasterConstants;	// CasterConstants: worldLight[16], alpha[4]
		for (int i = 0; i < 16; ++i)
			c[i] = (float)wl[i];
		c[16] = (float)(rs[D3DRS_ALPHAREF] & 0xFF) / 255.0f;
		c[17] = (float)rs[D3DRS_ALPHAFUNC];
		c[18] = (float)tcSet;
		c[19] = 0.0f;
		m_shadowCasterWorldSerial = m_worldSerial;
		m_shadowCasterKey = key;
		m_shadowCasterCBStale = true;
	}

	// Phase 7 perf (P3): a static-buffer fixed-function caster is drawn later, in one run with the map bound
	if (!tree && m_shadowCasterMode != 2u && ShadowCasterDefer(indexed, alphaTest, count, start, baseVertex))
	{
		++m_shadowCasters;
		if (terrainPass)
			++m_shadowTerrainCasters;
		if (alphaTest)
			++m_shadowAlphaCasters;
		return;
	}
	if (m_shadowCasterCBStale)
	{
		static_assert(sizeof(CasterConstants) == sizeof(m_shadowCasterConstants), "CasterConstants layout");
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (FAILED(m_context->Map(m_shadowCasterCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			LogOnce("shadow.cb.map", "shadow map: Map of the caster constants failed; that caster is left out");
			return;
		}
		memcpy(mapped.pData, m_shadowCasterConstants, sizeof(m_shadowCasterConstants));
		m_context->Unmap(m_shadowCasterCB, 0);
		m_shadowCasterCBStale = false;
	}

	const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_shadowMapSize, (float)m_shadowMapSize, 0.0f, 1.0f };
	if (!m_shadowCasterTargetBound)
		m_context->OMSetRenderTargets(0, nullptr, m_shadowDSV);
	m_context->RSSetViewports(1, &vp);
	m_context->RSSetState(m_shadowCasterRS);
	m_context->OMSetDepthStencilState(m_shadowCasterDS, 0);
	m_context->VSSetShader(tree ? m_shadowTreeVS : m_shadowCasterVS, nullptr, 0);
	m_context->VSSetConstantBuffers(6, 1, &m_shadowCasterCB);
	if (m_bound.gs)
		m_context->GSSetShader(nullptr, nullptr, 0);
	if (alphaTest)
	{
		m_context->PSSetShader(m_shadowAlphaPS, nullptr, 0);
		m_context->PSSetConstantBuffers(6, 1, &m_shadowCasterCB);
	}
	else
	{
		m_context->PSSetShader(nullptr, nullptr, 0);
	}
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	// The draw's own state back (a cast-only run keeps the shadow map bound: ShadowCasterTargetRestore)
	if (m_shadowCasterMode == 2u)
	{
		m_shadowCasterTargetBound = true;
	}
	else
	{
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
		m_context->RSSetViewports(1, &m_bound.viewport);
	}
	m_context->RSSetState(m_bound.raster);
	m_context->OMSetDepthStencilState(m_bound.depth, m_bound.stencilRef);
	m_context->VSSetShader(m_bound.vs, nullptr, 0);
	if (m_bound.gs)
		m_context->GSSetShader(m_bound.gs, nullptr, 0);
	m_context->PSSetShader(m_bound.ps, nullptr, 0);
	++m_shadowCasters;
	if (terrainPass)
		++m_shadowTerrainCasters;
	if (alphaTest)
		++m_shadowAlphaCasters;
	if (tree)
		++m_shadowTreeCasters;
}

// Phase 7 perf (PERF-FINDINGS.md P3; device.h ShadowDeferredCaster)
namespace
{
bool StaticBuffer(ID3D11Buffer* b)
{
	D3D11_BUFFER_DESC d;
	b->GetDesc(&d);
	return d.Usage == D3D11_USAGE_DEFAULT || d.Usage == D3D11_USAGE_IMMUTABLE;
}

bool StaticTexture(ID3D11ShaderResourceView* srv)
{
	ID3D11Resource* r = nullptr;
	srv->GetResource(&r);
	if (!r)
		return false;
	D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
	r->GetType(&dim);
	bool ok = false;
	if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
	{
		D3D11_TEXTURE2D_DESC d;
		static_cast<ID3D11Texture2D*>(r)->GetDesc(&d);
		ok = (d.Usage == D3D11_USAGE_DEFAULT || d.Usage == D3D11_USAGE_IMMUTABLE)
			&& !(d.BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS));
	}
	r->Release();
	return ok;
}

template <typename T>
void AddRefIf(T* p)
{
	if (p)
		p->AddRef();
}
} // namespace

bool NativeDevice8::ShadowCasterDefer(bool indexed, bool alphaTest, UINT count, UINT start, INT baseVertex)
{
	static const size_t kMaxDeferred = 16384;	// a safety cap: past it the casters are drawn inline as before
	if (!m_context || m_lost || m_nativeDrawActive || !m_bound.valid || !m_bound.layout || !m_bound.vb || (indexed && !m_bound.ib)
		|| m_shadowDeferred.size() >= kMaxDeferred)
		return false;
	if (!StaticBuffer(m_bound.vb) || (indexed && !StaticBuffer(m_bound.ib)))
	{
		++m_shadowDeferredInlineDynamic;
		return false;
	}
	ID3D11ShaderResourceView* srv = alphaTest ? m_bound.srv[0] : nullptr;
	ID3D11SamplerState* sampler = alphaTest ? m_bound.sampler[0] : nullptr;
	if (alphaTest && (!srv || !sampler || !StaticTexture(srv)))
	{
		++m_shadowDeferredInlineTexture;
		return false;
	}
	ShadowDeferredCaster d;
	d.layout = m_bound.layout;
	d.vb = m_bound.vb;
	d.vbStride = m_bound.vbStride;
	d.vbOffset = m_bound.vbOffset;
	d.ib = indexed ? m_bound.ib : nullptr;
	d.ibFormat = m_bound.ibFormat;
	d.ibOffset = m_bound.ibOffset;
	d.topology = m_bound.topology;
	d.srv = srv;
	d.sampler = sampler;
	memcpy(d.constants, m_shadowCasterConstants, sizeof(d.constants));
	d.count = count;
	d.start = start;
	d.baseVertex = baseVertex;
	AddRefIf(d.layout);
	AddRefIf(d.vb);
	AddRefIf(d.ib);
	AddRefIf(d.srv);
	AddRefIf(d.sampler);
	m_shadowDeferred.push_back(d);
	++m_shadowDeferredDraws;
	return true;
}

void NativeDevice8::ShadowCasterFlushDeferred(bool draw, bool early)
{
	if (m_shadowDeferred.empty())
		return;
	if (!draw || !m_context || m_lost || !m_shadowDSV || !m_shadowCasterCB || !m_shadowCasterRS || !m_shadowCasterDS || !m_shadowCasterVS
		|| !m_shadowAlphaPS)
	{
		m_shadowDeferredDiscarded += m_shadowDeferred.size();
	}
	else
	{
		MsaaRunClose();	// as before any target change (it also ends a cast-only run's binding)
		const D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)m_shadowMapSize, (float)m_shadowMapSize, 0.0f, 1.0f };
		m_context->OMSetRenderTargets(0, nullptr, m_shadowDSV);
		m_context->RSSetViewports(1, &vp);
		m_context->RSSetState(m_shadowCasterRS);
		m_context->OMSetDepthStencilState(m_shadowCasterDS, 0);
		m_context->VSSetShader(m_shadowCasterVS, nullptr, 0);
		m_context->VSSetConstantBuffers(6, 1, &m_shadowCasterCB);
		m_context->PSSetConstantBuffers(6, 1, &m_shadowCasterCB);
		m_context->GSSetShader(nullptr, nullptr, 0);
		const float* uploaded = nullptr;	// the constants m_shadowCasterCB holds in this run
		ID3D11InputLayout* layout = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
		int alpha = -1;
		for (size_t i = 0; i < m_shadowDeferred.size(); ++i)
		{
			const ShadowDeferredCaster& d = m_shadowDeferred[i];
			if (!uploaded || memcmp(uploaded, d.constants, sizeof(d.constants)) != 0)
			{
				D3D11_MAPPED_SUBRESOURCE mapped;
				if (FAILED(m_context->Map(m_shadowCasterCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				{
					LogOnce("shadow.cb.map", "shadow map: Map of the caster constants failed; that caster is left out");
					uploaded = nullptr;
					continue;
				}
				memcpy(mapped.pData, d.constants, sizeof(d.constants));
				m_context->Unmap(m_shadowCasterCB, 0);
				uploaded = d.constants;
			}
			if (d.layout != layout)
			{
				m_context->IASetInputLayout(d.layout);
				layout = d.layout;
			}
			if (d.topology != topology)
			{
				m_context->IASetPrimitiveTopology(d.topology);
				topology = d.topology;
			}
			m_context->IASetVertexBuffers(0, 1, &d.vb, &d.vbStride, &d.vbOffset);
			if (d.srv)
			{
				if (alpha != 1)
					m_context->PSSetShader(m_shadowAlphaPS, nullptr, 0);
				alpha = 1;
				m_context->PSSetShaderResources(0, 1, &d.srv);
				m_context->PSSetSamplers(0, 1, &d.sampler);
			}
			else if (alpha != 0)
			{
				m_context->PSSetShader(nullptr, nullptr, 0);
				alpha = 0;
			}
			if (d.ib)
			{
				m_context->IASetIndexBuffer(d.ib, d.ibFormat, d.ibOffset);
				m_context->DrawIndexed(d.count, d.start, d.baseVertex);
			}
			else
			{
				m_context->Draw(d.count, d.start);
			}
		}
		// The scene's target back; everything else is bound again by the next draw
		m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
		m_context->RSSetViewports(1, &m_bound.viewport);
		InvalidateBoundState();
		m_shadowCasterCBStale = true;
		++m_shadowDeferredRuns;
		if (early)
			++m_shadowDeferredEarlyRuns;
	}
	for (ShadowDeferredCaster& d : m_shadowDeferred)
	{
		SafeRelease(d.layout);
		SafeRelease(d.vb);
		SafeRelease(d.ib);
		SafeRelease(d.srv);
		SafeRelease(d.sampler);
	}
	m_shadowDeferred.clear();
}

// W5/F5 chunk 5 gates (docs\DX11_DESIGN.md section 0.74): the shadow multiplies the world drawn so far at OPAQUE's end, so the
// light an additive draw (a glow, a burning decal, a lit window) added before it would be darkened with the surface under it. Each
// additive OPAQUE draw is drawn again, with its own shaders and coverage, into the mask: the light it added (its source factor,
// added up, RGB). The receivers keep that share of the pixel unshadowed (shaders/shadow.hlsl Masked). Draws that write depth keep
// their own test as LESS_EQUAL, so the repeat passes where the draw did; the repeat writes no depth and no stencil.
bool NativeDevice8::EnsureShadowMask()
{
	ID3D11Texture2D* depth = BoundSceneDepth();	// rscale: the mask has the bound scene depth's size (the scaled world's with a render scale)
	if (m_shadowMaskFailed || !depth)
		return false;
	D3D11_TEXTURE2D_DESC dd = {};
	depth->GetDesc(&dd);
	if (m_shadowMask && (m_shadowMaskWidth != dd.Width || m_shadowMaskHeight != dd.Height || m_shadowMaskSamples != dd.SampleDesc.Count))
	{
		SafeRelease(m_shadowMaskSRV);
		SafeRelease(m_shadowMaskRTV);
		SafeRelease(m_shadowMask);
	}
	if (m_shadowMask)
		return true;
	D3D11_TEXTURE2D_DESC td = {};
	td.Width = dd.Width;
	td.Height = dd.Height;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.SampleDesc = dd.SampleDesc;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_shadowMask);
	if (SUCCEEDED(hr))
		hr = m_device->CreateRenderTargetView(m_shadowMask, nullptr, &m_shadowMaskRTV);
	if (SUCCEEDED(hr))
		hr = m_device->CreateShaderResourceView(m_shadowMask, nullptr, &m_shadowMaskSRV);
	if (FAILED(hr))
	{
		LogOnce("shadow.mask", "shadow map: the additive draws' mask could not be made (hr 0x%08lX); additive draws are shadowed with the surface under them",
			(unsigned long)hr);
		SafeRelease(m_shadowMaskSRV);
		SafeRelease(m_shadowMaskRTV);
		SafeRelease(m_shadowMask);
		m_shadowMaskFailed = true;
		return false;
	}
	m_shadowMaskWidth = dd.Width;
	m_shadowMaskHeight = dd.Height;
	m_shadowMaskSamples = dd.SampleDesc.Count;
	return true;
}

void NativeDevice8::ShadowMaskAfterDraw(bool indexed, UINT count, UINT start, INT baseVertex)
{
	const DWORD* rs = m_renderStates;
	if (!rs[D3DRS_ALPHABLENDENABLE] || rs[D3DRS_DESTBLEND] != D3DBLEND_ONE || !(rs[D3DRS_COLORWRITEENABLE] & 0x7))
		return;
	const DWORD op = rs[D3DRS_BLENDOP];
	if (op != D3DBLENDOP_ADD && op != D3DBLENDOP_MAX && (op >= D3DBLENDOP_ADD && op <= D3DBLENDOP_MAX))
		return;	// subtract: takes light away
	DWORD src = rs[D3DRS_SRCBLEND];
	if (src == D3DBLEND_ZERO || src == D3DBLEND_BOTHSRCALPHA || src == D3DBLEND_BOTHINVSRCALPHA)
		return;	// nothing added, or the BOTH factors (which replace the destination's factor: not additive)
	if (!(src == D3DBLEND_SRCCOLOR || src == D3DBLEND_INVSRCCOLOR || src == D3DBLEND_SRCALPHA || src == D3DBLEND_INVSRCALPHA))
		src = D3DBLEND_ONE;	// the destination's factors would read the mask: counted as ONE (the mask can only keep more light)
	if (!BoundSceneDepth() || !m_targetRTV || !EnsureShadowMask())
		return;
	ID3D11BlendState*& bs = m_shadowMaskBlend[src & 0xF];
	if (!bs)
	{
		D3D11_BLEND_DESC bd = {};
		D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
		t.BlendEnable = TRUE;
		t.SrcBlend = (D3D11_BLEND)src;	// D3DBLEND 1..11 equal D3D11_BLEND ZERO..SRC_ALPHA_SAT
		t.DestBlend = D3D11_BLEND_ONE;
		t.BlendOp = D3D11_BLEND_OP_ADD;
		t.SrcBlendAlpha = D3D11_BLEND_ZERO;
		t.DestBlendAlpha = D3D11_BLEND_ONE;
		t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
		if (FAILED(m_device->CreateBlendState(&bd, &bs)))
			bs = nullptr;
	}
	const bool zTest = m_targetDSV != nullptr && rs[D3DRS_ZENABLE] != D3DZB_FALSE;
	DWORD func = rs[D3DRS_ZFUNC];
	if (!(func >= D3DCMP_NEVER && func <= D3DCMP_ALWAYS))
		func = D3DCMP_ALWAYS;
	if (func == D3DCMP_LESS)
		func = D3DCMP_LESSEQUAL;
	else if (func == D3DCMP_GREATER)
		func = D3DCMP_GREATEREQUAL;
	const UINT dsIndex = zTest ? (UINT)func : 0u;
	ID3D11DepthStencilState*& ds = m_shadowMaskDepth[dsIndex];
	if (!ds)
	{
		D3D11_DEPTH_STENCIL_DESC dd = {};
		dd.DepthEnable = dsIndex ? TRUE : FALSE;
		dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		dd.DepthFunc = dsIndex ? (D3D11_COMPARISON_FUNC)dsIndex : D3D11_COMPARISON_ALWAYS;	// D3DCMPFUNC values equal the D3D11 ones
		dd.StencilEnable = FALSE;
		if (FAILED(m_device->CreateDepthStencilState(&dd, &ds)))
			ds = nullptr;
	}
	if (!bs || !ds)
	{
		LogOnce("shadow.mask.state", "shadow map: a state of the additive draws' mask could not be made; that draw is shadowed with the surface under it");
		return;
	}
	if (!m_shadowMaskUsed)
	{
		const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		m_context->ClearRenderTargetView(m_shadowMaskRTV, zero);
		m_shadowMaskUsed = true;
	}
	m_context->OMSetRenderTargets(1, &m_shadowMaskRTV, m_targetDSV);
	m_context->OMSetBlendState(bs, nullptr, m_bound.sampleMask);
	m_context->OMSetDepthStencilState(ds, 0);
	if (indexed)
		m_context->DrawIndexed(count, start, baseVertex);
	else
		m_context->Draw(count, start);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	m_context->OMSetBlendState(m_bound.blend, nullptr, m_bound.sampleMask);
	m_context->OMSetDepthStencilState(m_bound.depth, m_bound.stencilRef);
	++m_shadowMaskDraws;
}

// TERRAIN's end (only with the shadows on): the depth buffer then holds the terrain alone. The receivers compare it with
// the depth at OPAQUE's end: where nothing was drawn over the terrain the pixel is terrain, whose faces turned away from
// the sun are left to its own (smooth, per vertex) lighting; buildings and units are shadowed there as the classic
// volumes shadow them. A failure leaves every pixel shadowed by the one rule (logged once).
void NativeDevice8::ShadowTerrainAtMarker()
{
	m_shadowTerrainValid = false;
	ID3D11Texture2D* depth = BoundSceneDepth();	// rscale: the automatic depth buffer, or the scaled world's own
	if (m_shadowTerrainFailed || m_lost || !m_context || m_nativeDrawActive || !depth)
		return;
	D3D11_TEXTURE2D_DESC depthDesc = {};
	depth->GetDesc(&depthDesc);
	if (m_shadowTerrainDepth)
	{
		D3D11_TEXTURE2D_DESC have = {};
		m_shadowTerrainDepth->GetDesc(&have);
		if (have.Width != depthDesc.Width || have.Height != depthDesc.Height || have.SampleDesc.Count != depthDesc.SampleDesc.Count)
		{
			SafeRelease(m_shadowTerrainSRV);	// the render scale changed: a copy of the new size is made below
			SafeRelease(m_shadowTerrainDepth);
		}
	}
	if (!m_shadowTerrainDepth)
	{
		D3D11_TEXTURE2D_DESC td = depthDesc;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.CPUAccessFlags = 0;
		td.MiscFlags = 0;
		HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &m_shadowTerrainDepth);
		if (SUCCEEDED(hr))
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
			sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			if (td.SampleDesc.Count > 1)
				sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
			else
			{
				sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				sd.Texture2D.MipLevels = 1;
			}
			hr = m_device->CreateShaderResourceView(m_shadowTerrainDepth, &sd, &m_shadowTerrainSRV);
		}
		if (FAILED(hr) || !m_shadowTerrainSRV)
		{
			LogOnce("shadow.terrain", "shadow map: the terrain depth copy could not be made (hr 0x%08lX); terrain facing away from the sun is shadowed too",
				(unsigned long)hr);
			SafeRelease(m_shadowTerrainSRV);
			SafeRelease(m_shadowTerrainDepth);
			m_shadowTerrainFailed = true;
			return;
		}
	}
	m_context->CopyResource(m_shadowTerrainDepth, depth);
	m_shadowTerrainValid = true;
	++m_shadowTerrainCopies;
}

void NativeDevice8::ShadowApply()
{
	ShadowCasterFlushDeferred(true, false);	// Phase 7 perf (P3): the recorded casters, in one run with the map bound
	ShadowCasterTargetRestore();	// W5/F5 chunk 4
	ID3D11ShaderResourceView* depthSRV = m_targetScaled ? m_worldDepthSRV : m_shadowDepthSRV;	// rscale: the scaled world's own depth
	if (m_lost || !m_context || m_nativeDrawActive || !m_targetRTV || !BoundSceneDepth() || !depthSRV)
	{
		++m_shadowApplySkipped;
		LogOnce("shadow.apply.skipped", "shadow map: Opaque ended with another target or depth buffer than it began with (present %llu); not applied (counted)",
			m_presents);
		return;
	}
	ApplyConstants c = {};
	memcpy(c.invViewProj, m_shadowInvViewProj, sizeof(c.invViewProj));
	memcpy(c.light, m_shadowLight, sizeof(c.light));
	const D3DVIEWPORT8& v = m_shadowViewport;
	const float vw = v.Width ? (float)v.Width : 1.0f, vh = v.Height ? (float)v.Height : 1.0f;
	c.vp[0] = (float)v.X;
	c.vp[1] = (float)v.Y;
	if (m_taaJitterActive)
	{
		// F9: the depth was drawn with TAA's jitter; positions rebuilt from it take it back out
		c.vp[0] += m_taaJitter[0];
		c.vp[1] += m_taaJitter[1];
	}
	c.vp[2] = 2.0f / vw;
	c.vp[3] = 2.0f / vh;
	// rscale: inside the scaled world the pixels the shader reads and writes are the scaled world's; the D3D8 viewport is
	// scaled as PrepareDraw scales it (the vertex stage's half-pixel offset stays in the D3D8 viewport's NDC)
	D3D11_VIEWPORT vp = { (float)v.X, (float)v.Y, vw, vh, 0.0f, 1.0f };
	if (m_targetScaled)
	{
		const double sx = (double)m_worldScaledWidth / m_pp.BackBufferWidth, sy = (double)m_worldScaledHeight / m_pp.BackBufferHeight;
		vp.TopLeftX = (float)(v.X * sx);
		vp.TopLeftY = (float)(v.Y * sy);
		vp.Width = (float)(vw * sx);
		vp.Height = (float)(vh * sy);
		c.vp[0] = vp.TopLeftX;
		c.vp[1] = vp.TopLeftY;
		c.vp[2] = 2.0f / vp.Width;
		c.vp[3] = 2.0f / vp.Height;
	}
	c.depthMap[0] = v.MinZ;
	c.depthMap[1] = v.MaxZ > v.MinZ ? 1.0f / (v.MaxZ - v.MinZ) : 1.0f;
	c.depthMap[2] = 1.0f / vw;	// the vertex stage's D3D9 half-pixel offset (shaders/ff.hlsl g_pixelOffset)
	c.depthMap[3] = -1.0f / vh;
	c.camera[0] = m_shadowCamera[0];
	c.camera[1] = m_shadowCamera[1];
	c.camera[2] = m_shadowCamera[2];
	const bool debugView = m_debugView == REMASTER_DEBUG_VIEW_SHADOW;
	c.camera[3] = debugView ? 1.0f : 0.0f;
	c.sun[0] = m_shadowSun[0];
	c.sun[1] = m_shadowSun[1];
	c.sun[2] = m_shadowSun[2];
	c.sun[3] = (m_shadowSettings.normalBias > 0.0f ? m_shadowSettings.normalBias : kDefaultNormalBias) * m_shadowTexelWorld;
	c.shade[0] = m_shadowShade[0];
	c.shade[1] = m_shadowShade[1];
	c.shade[2] = m_shadowShade[2];
	c.flags[0] = m_shadowTerrainValid && m_shadowTerrainSRV ? 1.0f : 0.0f;
	c.shade[3] = m_shadowSettings.depthBias > 0.0f ? m_shadowSettings.depthBias : kDefaultDepthBias;	// world units towards the sun
	const UINT filter = m_shadowSettings.fit == 1 ? 2u : m_shadowSettings.filter;
	c.flags[1] = (float)filter;
	c.flags[2] = m_shadowPointSun ? 1.0f : 0.0f;
	c.lightPos[0] = m_shadowSunPoint[0];
	c.lightPos[1] = m_shadowSunPoint[1];
	c.lightPos[2] = m_shadowSunPoint[2];
	const double texel = m_shadowTexelWorld > 0.0f ? (double)m_shadowTexelWorld : 1.0;
	const double softness = m_shadowSettings.softness;
	c.soft[0] = (float)(kPenumbraPerHeight * softness);
	c.soft[1] = (float)kMinRadiusTexels;
	const double maxRadius = kMaxPenumbraWorld * softness / texel;
	c.soft[2] = (float)(maxRadius > kMinRadiusTexels ? maxRadius : kMinRadiusTexels);
	const double pcfRadius = kPcfRadiusWorld * softness / texel;
	c.soft[3] = (float)(pcfRadius > kMinRadiusTexels ? pcfRadius : kMinRadiusTexels);
	c.map[0] = (float)m_shadowMapSize;
	c.map[1] = 1.0f / (float)m_shadowMapSize;
	c.map[2] = m_shadowTexelWorld;
	c.map[3] = m_shadowDepthPerHeight;
	c.conv[0] = m_shadowConv[0];
	c.conv[1] = m_shadowConv[1];
	c.conv[2] = m_shadowConv[2];
	c.edge[0] = m_shadowEdgeInfinity;
	c.edge[1] = m_shadowEdgeInfinity != 0.0f ? kEdgeStep : 0.0f;
	c.edge[2] = m_shadowGridOrigin[0];
	c.edge[3] = m_shadowGridOrigin[1];
	for (int k = 0; k < 4; ++k)
		c.phys[k] = m_shadowPhysical[k];	// W5/F5 chunk 4
	for (int k = 0; k < 3; ++k)
	{
		c.ambient[k] = m_shadowAmbient[k];
		c.diffuse[k] = m_shadowDiffuse[k];
	}
	c.ambient[3] = m_shadowSettings.darkness;
	// W5/F5 chunk 5: the shadow colour's hue, the minimum darkening, the dynamic lights
	for (int k = 0; k < 4; ++k)
		c.tint[k] = m_shadowTint[k];
	c.extra[0] = (float)m_shadowLightCount;
	c.extra[1] = (float)kMinPhysicalDarkening;
	c.extra[2] = m_shadowSinElevation;
	for (UINT i = 0; i < m_shadowLightCount; ++i)
	{
		const RemasterShadowLight& l = m_shadowLights[i];
		for (int k = 0; k < 3; ++k)
		{
			c.lightA[i][k] = l.position[k];
			c.lightB[i][k] = l.diffuse[k];
			c.lightC[i][k] = l.ambient[k];
		}
		c.lightA[i][3] = l.innerRange;
		c.lightB[i][3] = l.outerRange;
	}
	// W5/F5 chunk 5 gates: the game's own sun (the physical model's light), the additive draws' mask
	for (int k = 0; k < 3; ++k)
		c.realSun[k] = m_shadowRealSun[k];
	const bool mask = m_shadowMaskUsed && m_shadowMaskSRV != nullptr && m_shadowMaskSamples == m_sampleCount;
	c.realSun[3] = mask ? 1.0f : 0.0f;
	// look track (version 21): the evening colour and the moving cloud shadows (0 = version 20's picture)
	c.look[0] = m_lookSettings.evening;
	c.look[1] = m_lookSettings.cloudStrength;
	c.look[2] = 1.0f / (m_lookSettings.cloudSize > 0.0f ? m_lookSettings.cloudSize : 900.0f);
	if (m_lookSettings.cloudStrength > 0.0f)
	{
		double t = m_lookSettings.cloudTime;
		if (t < 0.0)
		{
			LARGE_INTEGER now, freq;
			QueryPerformanceCounter(&now);
			QueryPerformanceFrequency(&freq);
			if (!m_lookClockStart)
				m_lookClockStart = (unsigned long long)now.QuadPart;
			t = (double)((unsigned long long)now.QuadPart - m_lookClockStart) / (double)(freq.QuadPart ? freq.QuadPart : 1);
		}
		// a fixed wind (east-north-east), wrapped every 10 000 clouds' sizes so the float offsets keep their precision
		const double size = m_lookSettings.cloudSize > 0.0f ? m_lookSettings.cloudSize : 900.0;
		const double drift = fmod(t * (double)m_lookSettings.cloudSpeed, size * 10000.0);
		c.cloud[0] = (float)(drift * 0.8);
		c.cloud[1] = (float)(drift * 0.6);
		++m_lookCloudPasses;
	}
	if (m_lookSettings.evening > 0.0f)
		++m_lookEveningPasses;
	// version 32: the terrain's smooth normals (made from the kept copy at the first use, again after a Reset)
	if (!m_terrainNormalSRV && !m_terrainNormalFailed && !m_terrainNormalTexels.empty() && m_device)
	{
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = m_terrainNormalSize[0];
		td.Height = m_terrainNormalSize[1];
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R16G16B16A16_SNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_IMMUTABLE;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA init = {};
		init.pSysMem = m_terrainNormalTexels.data();
		init.SysMemPitch = m_terrainNormalSize[0] * 4 * sizeof(short);
		ID3D11Texture2D* tex = nullptr;
		HRESULT hr = m_device->CreateTexture2D(&td, &init, &tex);
		if (SUCCEEDED(hr))
			hr = m_device->CreateShaderResourceView(tex, nullptr, &m_terrainNormalSRV);
		SafeRelease(tex);
		if (SUCCEEDED(hr) && !m_terrainNormalSampler)
		{
			D3D11_SAMPLER_DESC ld = {};
			ld.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			ld.AddressU = ld.AddressV = ld.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			ld.ComparisonFunc = D3D11_COMPARISON_NEVER;
			ld.MaxLOD = D3D11_FLOAT32_MAX;
			hr = m_device->CreateSamplerState(&ld, &m_terrainNormalSampler);
		}
		if (FAILED(hr) || !m_terrainNormalSRV)
		{
			LogOnce("shadow.terrainnormals", "shadow map: the terrain normals' texture could not be made (hr 0x%08lX); terrain pixels take their triangle's slope",
				(unsigned long)hr);
			SafeRelease(m_terrainNormalSRV);
			SafeRelease(m_terrainNormalSampler);
			m_terrainNormalFailed = true;
		}
	}
	if (m_terrainNormalSRV)
	{
		c.terrainN[0] = m_terrainNormalOrigin[0];
		c.terrainN[1] = m_terrainNormalOrigin[1];
		c.terrainN[2] = m_terrainNormalTexelsPerUnit;
		c.terrainN[3] = 1.0f;
		c.terrainNSize[0] = (float)m_terrainNormalSize[0];
		c.terrainNSize[1] = (float)m_terrainNormalSize[1];
	}
	// version 33: the terrain's soft shadows from its heights (the height map's draws did not cast this frame)
	TerrainSoftTuning();
	if (m_terrainNormalSRV && TerrainHeightShadows())
		TerrainHeightTextures();
	const bool heightShadows = m_terrainNormalSRV && m_terrainHeightSRV && m_terrainHeightMaxSRV && TerrainHeightShadows();
	if (heightShadows)
	{
		const float softness = m_shadowSettings.softness > 0.0f ? m_shadowSettings.softness : 0.0f;
		c.terrainH[0] = m_terrainHeightRange[0];
		c.terrainH[1] = m_terrainHeightRange[1];
		c.terrainH[2] = 1.0f;
		c.terrainH[3] = g_terrainSoft[0] * softness;
		c.terrainH2[0] = g_terrainSoft[1];
		c.terrainH2[1] = g_terrainSoft[2];
		c.terrainH2[2] = (float)kTerrainCoarse;
		c.terrainH2[3] = m_shadowSettings.edges == 1 ? g_terrainSoft[4] : g_terrainSoft[3];
		c.terrainH3[0] = g_terrainSoft[5];
		c.terrainH3[1] = g_terrainSoft[6];
		c.terrainN[3] = 1.0f + g_terrainSoft[7];	// w > 0.5: the normals; w - 1: the taps' spacing power
		c.terrainH3[2] = (float)m_terrainHeightMaxSize[0];
		c.terrainH3[3] = (float)m_terrainHeightMaxSize[1];
	}
	m_context->UpdateSubresource(m_shadowApplyCB, 0, nullptr, &c, 0, 0);

	const bool ms = m_sampleCount > 1;
	ID3D11ShaderResourceView* nulls[16] = {};
	m_context->PSSetShaderResources(0, 16, nulls);
	ID3D11SamplerState* samplers[3] = { m_shadowCmpSampler, m_shadowPointSampler, m_terrainNormalSampler };
	m_context->IASetInputLayout(nullptr);
	m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_context->VSSetShader(m_shadowFullVS, nullptr, 0);
	m_context->GSSetShader(nullptr, nullptr, 0);
	m_context->PSSetConstantBuffers(0, 1, &m_shadowApplyCB);
	m_context->PSSetSamplers(0, m_terrainNormalSampler ? 3 : 2, samplers);
	m_context->RSSetState(nullptr);
	m_context->OMSetDepthStencilState(nullptr, 0);
	ShadowGpuTimer(true);
	// W5/F5 chunk 3 (speed): the smallest depth of each 16 x 16 texel tile; where no tile under a receiver's filter holds a
	// depth below its reference, the receiver is lit and skips the filter (the same result, most of the screen)
	m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	m_context->PSSetShader(m_shadowMinPS, nullptr, 0);
	for (UINT step = 0; step < 2; ++step)	// 4 x 4 twice: size / 4, then size / 16
	{
		const float minSize = (float)(m_shadowMapSize / (step ? 16u : 4u));
		const D3D11_VIEWPORT minVp = { 0.0f, 0.0f, minSize, minSize, 0.0f, 1.0f };
		m_context->OMSetRenderTargets(1, step ? &m_shadowMinRTV : &m_shadowMinMidRTV, nullptr);
		m_context->RSSetViewports(1, &minVp);
		m_context->PSSetShaderResources(0, 1, step ? &m_shadowMinMidSRV : &m_shadowSRV);
		m_context->Draw(3, 0);
		m_context->PSSetShaderResources(0, 1, nulls);
	}
	// F4 chunk 3: while the ambient occlusion is armed with its ambient model, the lit variant also writes the sun's visibility
	// into the occlusion's target (target 1, not blended); otherwise (the shadows alone) exactly the pass as before
	// (rscale: the viewport vp is set above, scaled with the world; AoLitTarget() is null in a scaled world)
	ID3D11RenderTargetView* const litRTV = m_aoArmed ? AoLitTarget() : nullptr;
	if (litRTV)
	{
		ID3D11RenderTargetView* rtvs[2] = { m_targetRTV, litRTV };
		m_context->OMSetRenderTargets(2, rtvs, nullptr);	// the depth buffer is read below
	}
	else
		m_context->OMSetRenderTargets(1, &m_targetRTV, nullptr);	// the depth buffer is read below
	// RemasterShadowQuality = Low (weak PCs): every pixel shaded once by the per-pixel pass, no per-sample pass
	const bool simpleEdges = ms && m_shadowSettings.edges == 1 && (litRTV ? m_aoShadowPxMSAllPS : m_shadowApplyPxMSAllPS) != nullptr;
	if (litRTV)
		m_context->PSSetShader(simpleEdges ? m_aoShadowPxMSAllPS : ms ? m_aoShadowPxMSPS : m_aoShadowPS, nullptr, 0);
	else
		m_context->PSSetShader(simpleEdges ? m_shadowApplyPxMSAllPS : ms ? m_shadowApplyPxMSPS : m_shadowApplyPS, nullptr, 0);
	ID3D11ShaderResourceView* terrain = c.flags[0] > 0.5f ? m_shadowTerrainSRV : nullptr;
	ID3D11ShaderResourceView* maskSRV = mask ? m_shadowMaskSRV : nullptr;
	ID3D11ShaderResourceView* srvs[11] = { m_shadowSRV, ms ? depthSRV : nullptr, ms ? nullptr : depthSRV,
		ms ? terrain : nullptr, ms ? nullptr : terrain, m_shadowMinSRV, ms ? maskSRV : nullptr, ms ? nullptr : maskSRV, m_terrainNormalSRV,
		heightShadows ? m_terrainHeightSRV : nullptr, heightShadows ? m_terrainHeightMaxSRV : nullptr };
	m_context->PSSetShaderResources(0, 11, srvs);
	m_context->RSSetViewports(1, &vp);
	m_context->OMSetBlendState(debugView ? nullptr : (litRTV ? m_aoShadowBlend : m_shadowMultiply), nullptr, 0xFFFFFFFF);
	m_context->Draw(3, 0);
	if (ms && !simpleEdges)
	{
		// W5/F5 chunk 3: the pixels whose samples lie on more than one surface, per sample (the first draw left them out)
		m_context->PSSetShader(litRTV ? m_aoShadowMSPS : m_shadowApplyMSPS, nullptr, 0);
		m_context->Draw(3, 0);
	}
	ShadowGpuTimer(false);
	m_context->PSSetShaderResources(0, 11, nulls);
	m_shadowMaskUsed = false;
	m_shadowTerrainValid = false;
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
	++m_shadowApplies;
	NotePassEvent("shadow-apply");
}

// -d3d11Profile (W5/F5 chunk 3): two timestamps around the receivers' pass, read back a few applies later without waiting;
// the frequency comes from the frame timers' disjoint query (the pass lies inside their frame)
void NativeDevice8::ShadowGpuTimer(bool begin)
{
	if (!m_profile.enabled || !m_device || !m_context)
		return;
	if (begin)
	{
		for (int i = 0; i < SHADOW_GPU_TIMERS; ++i)
		{
			if (!m_shadowGpuPending[i])
				continue;
			UINT64 t0 = 0, t1 = 0;
			if (m_context->GetData(m_shadowGpuBegin[i], &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
				|| m_context->GetData(m_shadowGpuEnd[i], &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
				continue;
			m_shadowGpuPending[i] = false;
			if (m_gpuFrequency && t1 >= t0)
			{
				m_shadowGpuMs += (double)(t1 - t0) * 1000.0 / (double)m_gpuFrequency;
				++m_shadowGpuSamples;
			}
		}
		const int k = m_shadowGpuNext;
		if (!m_shadowGpuBegin[k])
		{
			D3D11_QUERY_DESC qd = {};
			qd.Query = D3D11_QUERY_TIMESTAMP;
			m_device->CreateQuery(&qd, &m_shadowGpuBegin[k]);
			m_device->CreateQuery(&qd, &m_shadowGpuEnd[k]);
		}
		if (!m_shadowGpuBegin[k] || !m_shadowGpuEnd[k])
			return;
		m_shadowGpuPending[k] = false;	// not back after SHADOW_GPU_TIMERS applies: dropped
		m_context->End(m_shadowGpuBegin[k]);
		m_shadowGpuOpen = true;
		return;
	}
	if (!m_shadowGpuOpen)
		return;
	const int k = m_shadowGpuNext;
	m_context->End(m_shadowGpuEnd[k]);
	m_shadowGpuPending[k] = true;
	m_shadowGpuOpen = false;
	m_shadowGpuNext = (k + 1) % SHADOW_GPU_TIMERS;
}

void NativeDevice8::ReleaseShadowGpuTimers()
{
	for (int i = 0; i < SHADOW_GPU_TIMERS; ++i)
	{
		SafeRelease(m_shadowGpuBegin[i]);
		SafeRelease(m_shadowGpuEnd[i]);
		m_shadowGpuPending[i] = false;
	}
	m_shadowGpuOpen = false;
}

void NativeDevice8::ReleaseShadow()
{
	ShadowCasterFlushDeferred(false, false);	// Phase 7 perf (P3): their references released
	m_shadowCasterCBStale = true;
	m_shadowArmed = false;
	m_shadowCasterTargetBound = false;	// W5/F5 chunk 5 gates (the game keeps its own caster mode; it returns it to 0 at each pass's end)
	SafeRelease(m_shadowMaskSRV);
	SafeRelease(m_shadowMaskRTV);
	SafeRelease(m_shadowMask);
	m_shadowMaskWidth = m_shadowMaskHeight = m_shadowMaskSamples = 0;
	m_shadowMaskFailed = false;
	m_shadowMaskUsed = false;
	for (ID3D11BlendState*& b : m_shadowMaskBlend)
		SafeRelease(b);
	for (ID3D11DepthStencilState*& d : m_shadowMaskDepth)
		SafeRelease(d);
	SafeRelease(m_shadowDepthSRV);
	SafeRelease(m_shadowTerrainSRV);
	SafeRelease(m_shadowTerrainDepth);
	m_shadowTerrainValid = false;
	m_shadowTerrainFailed = false;
	SafeRelease(m_terrainNormalSRV);	// version 32: made again from the kept copy at the next receivers' pass
	SafeRelease(m_terrainNormalSampler);
	m_terrainNormalFailed = false;
	SafeRelease(m_terrainHeightSRV);	// version 33: made again from the kept heights at the next receivers' pass
	SafeRelease(m_terrainHeightMaxSRV);
	m_terrainHeightFailed = false;
	SafeRelease(m_shadowMinMidSRV);
	SafeRelease(m_shadowMinMidRTV);
	SafeRelease(m_shadowMinMid);
	SafeRelease(m_shadowMinSRV);
	SafeRelease(m_shadowMinRTV);
	SafeRelease(m_shadowMinMap);
	SafeRelease(m_shadowSRV);
	SafeRelease(m_shadowDSV);
	SafeRelease(m_shadowMap);
	m_shadowMapSize = 0;
	SafeRelease(m_shadowCasterVS);
	SafeRelease(m_shadowTreeVS);
	SafeRelease(m_shadowAlphaPS);
	SafeRelease(m_shadowFullVS);
	SafeRelease(m_shadowApplyPS);
	SafeRelease(m_shadowApplyMSPS);
	SafeRelease(m_shadowApplyPxMSAllPS);
	SafeRelease(m_shadowApplyPxMSPS);
	SafeRelease(m_shadowMinPS);
	SafeRelease(m_shadowPointSampler);
	ReleaseShadowGpuTimers();
	m_shadowFitExtent = 0.0;
	SafeRelease(m_shadowCasterCB);
	SafeRelease(m_shadowApplyCB);
	SafeRelease(m_shadowCasterRS);
	SafeRelease(m_shadowCasterDS);
	SafeRelease(m_shadowCmpSampler);
	SafeRelease(m_shadowMultiply);
	m_shadowFailed = false;	// a new size or device tries again
}

void NativeDevice8::LogShadowSummary()
{
	if (!m_shadowSettings.enabled && !m_shadowFrames && !m_shadowSettingsRefused)
		return;
	char buf[2048];
	snprintf(buf, sizeof(buf), "%s, map %u: %llu frames armed, %llu applied (%llu skipped), %llu refused; %llu caster draws (%llu alpha-tested, %llu trees); "
		"left out: %llu by depth/colour state, %llu blended, %llu other vertex shaders or XYZRHW, %llu other views, %llu not triangles, %llu other targets; "
		"%llu terrain depth copies; %llu settings refused; the light box's size changed %llu times (now %.0f units); receivers' pass GPU %.4f ms (%llu timed)%s; "
		"chunk 4: %llu terrain-pass casters, %llu cast-only draws, %llu no-cast draws, model %s, length %g, terrain %s; chunk 5: %llu frames with "
		"dynamic lights (%llu lights), %llu light lists refused; gates: %llu additive draws into the mask, %llu additive draws kept from casting",
		m_shadowSettings.enabled ? "on" : "off", m_shadowMapSize, m_shadowFrames, m_shadowApplies, m_shadowApplySkipped,
		m_shadowRefused, m_shadowCasters, m_shadowAlphaCasters, m_shadowTreeCasters, m_shadowSkipState, m_shadowSkipBlend, m_shadowSkipShader,
		m_shadowSkipView, m_shadowSkipType, m_shadowSkipTarget, m_shadowTerrainCopies, m_shadowSettingsRefused, m_shadowFitChanges, m_shadowFitExtent,
		m_shadowGpuSamples ? m_shadowGpuMs / (double)m_shadowGpuSamples : 0.0, m_shadowGpuSamples, m_shadowFailed ? ", its objects failed" : "",
		m_shadowTerrainCasters, m_shadowCastOnly, m_shadowNoCast, m_shadowSettings.model ? "physical" : "classic",
		m_shadowSettings.length > 0.0f ? (double)m_shadowSettings.length : 1.0, m_shadowSettings.terrain ? "casts" : "off", m_shadowLightFrames,
		m_shadowLightsGiven, m_shadowLightsRefused, m_shadowMaskDraws, m_shadowSkipAdditive);
	Log("D3D8on11: shadow map: %s", buf);
	Log("D3D8on11: shadow map: %llu caster draws recorded and drawn in %llu runs (%llu runs before Opaque's end for a resource write or a settings "
		"change), %llu dropped with an unused frame; inline: %llu dynamic buffers, %llu target or dynamic alpha textures; %llu resource writes inside a draw's "
		"preparation (expected 0)", m_shadowDeferredDraws, m_shadowDeferredRuns, m_shadowDeferredEarlyRuns, m_shadowDeferredDiscarded,
		m_shadowDeferredInlineDynamic, m_shadowDeferredInlineTexture, m_shadowDeferredUnsafeWrites);
	TraceNote("device", "shadow", buf);
	if (m_lookSettings.evening > 0.0f || m_lookSettings.cloudStrength > 0.0f || m_lookRefused || m_lookCloudPasses || m_lookEveningPasses)
	{
		snprintf(buf, sizeof(buf), "evening %g (%llu shadow passes), clouds %g, size %g, speed %g (%llu shadow passes), %llu settings refused",
			m_lookSettings.evening, m_lookEveningPasses, m_lookSettings.cloudStrength, m_lookSettings.cloudSize > 0.0f ? m_lookSettings.cloudSize : 900.0f,
			m_lookSettings.cloudSpeed, m_lookCloudPasses, m_lookRefused);
		Log("D3D8on11: look: %s", buf);
		TraceNote("device", "look", buf);
	}
}

// ---------------------------------------------------------------------------------------------------
// Look track (IRemasterD3D11Ext version 21): the low evening sun's colour and moving cloud shadows, both applied in the receivers'
// pass above (shaders/shadow.hlsl EveningTint, CloudLight). The game's lights and sun are never changed.

BOOL NativeDevice8::SetLookSettings(const RemasterLookSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterLookSettings))
	{
		++m_lookRefused;
		LogOnce("look.settings.size", "SetLookSettings: a wrong size was refused; the settings are unchanged");
		return FALSE;
	}
	const RemasterLookSettings& s = *settings;
	const bool ok = s.evening >= 0.0f && s.evening <= 1.0f && s.cloudStrength >= 0.0f && s.cloudStrength <= 1.0f
		&& (s.cloudSize == 0.0f || (s.cloudSize >= 200.0f && s.cloudSize <= 5000.0f)) && s.cloudSpeed >= 0.0f && s.cloudSpeed <= 200.0f
		&& (s.cloudTime < 0.0f || s.cloudTime <= 100000.0f) && s.cloudTime == s.cloudTime && s.cloudTime > -1.0e30f && !s.reserved[0] && !s.reserved[1];
	if (!ok)
	{
		++m_lookRefused;
		LogOnce("look.settings.invalid", "SetLookSettings: evening %g, clouds %g, size %g, speed %g, time %g refused (out of range: evening and clouds 0..1, "
			"size 0 or 200..5000, speed 0..200, time below 0 or up to 100000; reserved 0); the settings are unchanged", s.evening, s.cloudStrength,
			s.cloudSize, s.cloudSpeed, s.cloudTime);
		return FALSE;
	}
	if (s.evening != m_lookSettings.evening || s.cloudStrength != m_lookSettings.cloudStrength || s.cloudSize != m_lookSettings.cloudSize
		|| s.cloudSpeed != m_lookSettings.cloudSpeed || s.cloudTime != m_lookSettings.cloudTime)
		Log("D3D8on11: look: evening %g, clouds %g (size %g, speed %g, %s) (from the next shadow map pass)", s.evening, s.cloudStrength,
			s.cloudSize > 0.0f ? s.cloudSize : 900.0f, s.cloudSpeed, s.cloudTime < 0.0f ? "the renderer's clock" : "a fixed time (testing aid)");
	m_lookSettings = s;
	return TRUE;
}

} // namespace d3d8on11
