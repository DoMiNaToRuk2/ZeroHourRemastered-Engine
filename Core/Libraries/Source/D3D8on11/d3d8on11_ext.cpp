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

// D3D8on11 native renderer: the private extension interface IRemasterD3D11Ext and the pass markers (W1, D3D8on11Ext.h,
// docs\DX11_DESIGN.md section 5.6).
//
// The markers only record: which passes are open, whether the world pass started on the back buffer, how often the
// colour target changed and the back buffer was read inside it (a screen filter's render-to-texture, the heat haze's
// CopyRects), and per frame counts. Nothing they do reaches the D3D11 context, so the picture is the same with or
// without them. With -d3d8trace the log gets the pass sequence of every frame, one line per run of frames with the same
// sequence ("passes, presents a-b"), and a summary at device release.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include <stdio.h>
#include <string.h>

namespace d3d8on11
{

namespace
{

const char* const s_passNames[REMASTER_PASS_COUNT] = { "World", "Terrain", "Opaque", "Water", "Translucent", "Particles" };

/// Sequence lines written to the log at most (each is one run of frames with the same sequence)
const unsigned long long MAX_PASS_SEQUENCE_LINES = 5000;

} // namespace

// ---------------------------------------------------------------------------------------------------
// IRemasterD3D11Ext

UINT NativeDevice8::Version()
{
	return REMASTER_D3D11_EXT_VERSION;
}

// prewarm (version 30): the objects the fx, heat haze and night lights tracks make at their first use, made now. Each Ensure is
// the very call the first use would make (same objects, same failure handling), so nothing drawn changes, only when they are made.
BOOL NativeDevice8::PrepareFeatures()
{
	if (m_lost || !m_drawReady || !m_device || !m_context || m_nativeDrawActive)
		return FALSE;
	bool ok = true;
	if (m_fxSettings.litParticles && !m_fxFailed)
		ok = FxEnsureObjects() && ok;
	if (m_fxSettings.sceneLights && !m_fxFailed)
		ok = FxSceneEnsureObjects() && ok;
	if (!m_hazeFailed)
		ok = HazeEnsureObjects() && ok;
	if (!m_nlFailed)
		ok = NightLightEnsureObjects() && ok;
	// prewarm 2 (d3d8on11_warm.cpp): every shader variant the settings can use drawn once into its own 1x1 targets, the game's
	// shader ports made; a failure here changes nothing drawn (the variants are then made at their first use as before)
	WarmPipelines();
	return ok ? TRUE : FALSE;
}

ID3D11Device* NativeDevice8::GetDevice()
{
	return m_device;
}

ID3D11DeviceContext* NativeDevice8::GetContext()
{
	return m_context;
}

void NativeDevice8::MarkPass(RemasterPass pass, BOOL begin)
{
	MsaaRunClose();	// G64 chunk 3: a merged run never crosses a pass marker (the Opaque multiply after the terrain overlaps it)
	ShadowCasterTargetRestore();	// W5/F5 chunk 4: nor does a cast-only run's shadow map binding
	bool accepted;
	{
		ProfileScope prof(m_profile, PROF_PASS_MARK);
		accepted = RecordPass(pass, begin);
	}
	// W2: the scene depth is made at the end of OPAQUE (and shown at the end of WORLD) only while something wants it; with
	// nothing wanting it this is the only extra work of a marker.
	// W5/F5 chunk 2: an armed shadow map is applied at OPAQUE's end; chunk 4: TERRAIN's end copies the depth only for a frame
	// armed at TERRAIN's begin (a refused frame costs nothing). With the shadows off this test is all a marker
	// does more.
	// F4 chunk 2: an armed ambient occlusion runs at OPAQUE's end right after the shadows' multiply; it reads the additive draws'
	// mask and the terrain's depth copy, which the shadows' apply marks as used up, so their state is taken first (only while armed)
	bool aoMask = false, aoTerrain = false;
	if (m_aoArmed)
	{
		aoMask = m_shadowMaskUsed;
		aoTerrain = m_shadowTerrainValid;
	}
	// perf (A7): water's TERRAIN end reuses a terrain depth copy the shadows or the AO made in this very marker call
	m_waterShadowCopiesAtMarker = m_shadowTerrainCopies;
	if (accepted && m_shadowArmed)
		ShadowAtMarker(pass, begin);
	if (accepted && m_aoArmed)
		AoAtMarker(pass, begin, aoMask, aoTerrain);
	// sky track: OPAQUE's end draws an armed sky on the pixels nothing was drawn on (after the shadows' and the ambient occlusion's
	// passes, before the water and everything translucent); WORLD's end disarms. Off, this test is all.
	// dncore track: OPAQUE's end gives the pixels drawn so far the light of the hour (before the sky, which takes its own colours);
	// WORLD's end disarms. Off, this test is all.
	if (accepted && m_dnArmed)
		DayNightAtMarker(pass, begin);
	if (accepted && (m_skyArmed || m_skyEdgeArmed))
		SkyAtMarker(pass, begin);
	if (accepted && SceneDepthWanted())
		SceneDepthAtMarker(pass, begin);
	// F6: PARTICLES' end disarms the soft particles; WORLD's end draws their depth's debug view. Off, this test is all.
	if (accepted && (m_softArmed || m_debugView == REMASTER_DEBUG_VIEW_SOFT_DEPTH))
		SoftAtMarker(pass, begin);
	// fx track: PARTICLES' or WORLD's end disarms the lit particles. Off, this test is all.
	if (m_fxArmed || m_fxSceneArmed)
		FxAtMarker(pass, begin);
	// dnlights track: OPAQUE's end draws the armed night lights (after the explosion light), WORLD's end disarms. Off, this test is all.
	if (m_nlArmed)
		NightLightAtMarker(pass, begin);
	// fog track: WORLD's end disarms a haze WorldSceneDone did not draw (counted). Off, this test is all.
	if (m_fogArmed)
		FogAtMarker(pass, begin);
	// heat haze track: the same
	if (m_hazeArmed)
		HazeAtMarker(pass, begin);
	// cloudcore track: the same
	if (m_cloudArmed)
		CloudAtMarker(pass, begin);
	// F7 chunk 2: OPAQUE's end disarms the normal maps. Off, this test is all.
	if (m_nmArmed)
		NmAtMarker(pass, begin);
	// F8: TERRAIN's end keeps the terrain-only depth of an armed frame; WATER's and WORLD's end disarm. Off, this test is all.
	if (accepted && m_waterArmed)
		WaterAtMarker(pass, begin);
	// F9: OPAQUE's begin keeps the camera, TRANSLUCENT's begin runs TAA, WORLD's end disarms. Off, this test is all.
	if (accepted && m_taaArmed)
		TaaAtMarker(pass, begin);
	// W3: the world target (W4: or the scaled world). With the default settings (the back buffer) this test is all a marker
	// does more.
	if (accepted && pass == REMASTER_PASS_WORLD && (m_worldActive || WorldTargetWanted()))
	{
		ProfileScope prof(m_profile, PROF_WORLD_TARGET);
		WorldTargetAtMarker(begin);
	}
}

bool NativeDevice8::RecordPass(RemasterPass pass, BOOL begin)
{
	++m_passMarkerCalls;
	if ((unsigned)pass >= (unsigned)REMASTER_PASS_COUNT)
	{
		++m_passMismatches;
		LogOnce("pass.unknown", "MarkPass with an unknown pass %d (ignored)", (int)pass);
		return false;
	}
	const UINT bit = 1u << pass;
	if (begin)
	{
		if (m_passOpen & bit)
		{
			++m_passMismatches;
			LogOnce("pass.reopen", "MarkPass: %s begun while it is open (ignored; counted as a mismatch) at present %llu", s_passNames[pass], m_presents);
			return false;
		}
		m_passOpen |= bit;
		m_passStack[m_passDepth++] = pass;	// each pass is open at most once, so the depth stays below REMASTER_PASS_COUNT
		++m_passBegins[pass];
		const bool onBackBuffer = m_renderTarget == m_backBuffer;
		if (pass == REMASTER_PASS_WORLD)
		{
			m_passWorldOnBackBuffer = onBackBuffer;
			m_passWorldSeenThisFrame = true;
			if (!onBackBuffer)
				m_passWorldTextureThisFrame = true;
		}
		else if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
		{
			LogOnce("pass.outsideworld", "MarkPass: %s begun outside the World pass at present %llu (a scene drawn outside W3DDisplay::draw's views)",
				s_passNames[pass], m_presents);
		}
		if (m_passLog && !m_passLogSuspended)
		{
			m_passSeq += s_passNames[pass];
			m_passSeq += onBackBuffer ? "{ " : "{(texture) ";
		}
		return true;
	}
	if (!(m_passOpen & bit))
	{
		++m_passMismatches;
		LogOnce("pass.endwithoutbegin", "MarkPass: %s ended without being begun (ignored; counted as a mismatch) at present %llu", s_passNames[pass], m_presents);
		return false;
	}
	if (m_passStack[m_passDepth - 1] != (int)pass)
	{
		++m_passMismatches;
		LogOnce("pass.nesting", "MarkPass: %s ended while %s, begun inside it, is still open (counted as a mismatch) at present %llu",
			s_passNames[pass], s_passNames[m_passStack[m_passDepth - 1]], m_presents);
	}
	for (int i = 0; i < m_passDepth; ++i)
	{
		if (m_passStack[i] == (int)pass)
		{
			for (int j = i; j + 1 < m_passDepth; ++j)
				m_passStack[j] = m_passStack[j + 1];
			--m_passDepth;
			break;
		}
	}
	m_passOpen &= ~bit;
	if (m_passLog && !m_passLogSuspended)
		m_passSeq += "} ";
	return true;
}

BOOL NativeDevice8::GetPassState(RemasterPassState* state)
{
	if (!state || state->size != sizeof(RemasterPassState))
		return FALSE;
	state->openPasses = m_passOpen;
	state->innermost = m_passDepth > 0 ? m_passStack[m_passDepth - 1] : -1;
	state->worldOnBackBuffer = (m_passOpen & (1u << REMASTER_PASS_WORLD)) && m_passWorldOnBackBuffer ? TRUE : FALSE;
	state->targetIsBackBuffer = m_renderTarget == m_backBuffer ? TRUE : FALSE;
	state->worldTargetChanges = m_passWorldTargetChanges;
	state->worldBackBufferReads = m_passWorldBackBufferReads;
	state->frame = m_presents;
	return TRUE;
}

BOOL NativeDevice8::SetPostSettings(const RemasterPostSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterPostSettings))
		return FALSE;
	if (settings->postAA >= (UINT)REMASTER_POST_AA_COUNT)
	{
		LogOnce("post.settings.invalid", "SetPostSettings: postAA %u refused (unknown); the settings are unchanged", settings->postAA);
		return FALSE;
	}
	if (memcmp(settings, &m_postSettings, sizeof(RemasterPostSettings)) != 0)
	{
		// F1: applied from the next WorldSceneDone (d3d8on11_post.cpp); off gives the objects' memory back.
		static const char* const names[REMASTER_POST_AA_COUNT] = { "off", "FXAA", "SMAA" };
		Log("D3D8on11: post settings: post-process anti-aliasing %s (from the next WORLD pass)", names[settings->postAA]);
		m_postSettings = *settings;
		memset(m_postSettings.reserved, 0, sizeof(m_postSettings.reserved));
		m_postFailed = false;	// try again with the new setting
		if (m_postSettings.postAA == REMASTER_POST_AA_OFF)
			ReleasePostChain();
	}
	return TRUE;
}

BOOL NativeDevice8::BeginNativeDraw()
{
	MsaaRunClose();	// G64 chunk 3
	if (m_nativeDrawActive)
	{
		LogOnce("nativedraw.nested", "BeginNativeDraw inside another BeginNativeDraw is refused");
		return FALSE;
	}
	if (m_lost || !m_drawReady || !m_context)
		return FALSE;
	ShadowCasterFlushDeferred(true, true);	// Phase 7 perf (P3): recorded casters drawn before the native pass binds its own state
	m_nativeDrawActive = true;
	// A D3D8 draw before EndNativeDraw (a caller error) then binds the renderer's whole state again too.
	InvalidateBoundState();
	return TRUE;
}

void NativeDevice8::EndNativeDraw()
{
	if (!m_nativeDrawActive)
	{
		LogOnce("nativedraw.endwithoutbegin", "EndNativeDraw without BeginNativeDraw (ignored)");
		return;
	}
	m_nativeDrawActive = false;
	++m_nativeDraws;
	// The D3D8 draw path binds its state lazily and keeps what it bound in m_bound; after a native draw that cache no
	// longer describes the context. Invalidating it makes the next D3D8 draw bind everything again (input layout, vertex
	// defaults, constant buffers, shaders, topology, viewport, blend/depth/raster states, textures and samplers, targets).
	// What the D3D8 path never sets is put back to the defaults it relies on: no texture bound outside its stages, no
	// hull/domain/compute shader, no stream output, no scissor rectangles, no predicate.
	ID3D11ShaderResourceView* nullViews[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
	m_context->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
	m_context->VSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
	m_context->GSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
	m_context->HSSetShader(nullptr, nullptr, 0);
	m_context->DSSetShader(nullptr, nullptr, 0);
	m_context->CSSetShader(nullptr, nullptr, 0);
	m_context->SOSetTargets(0, nullptr, nullptr);
	m_context->RSSetScissorRects(0, nullptr);
	m_context->SetPredication(nullptr, FALSE);
	m_context->OMSetRenderTargets(1, &m_targetRTV, m_targetDSV);
	InvalidateBoundState();
}

// ---------------------------------------------------------------------------------------------------
// Pass bookkeeping

void NativeDevice8::NotePassEvent(const char* token)
{
	if (m_passLog && !m_passLogSuspended)
	{
		m_passSeq += token;
		m_passSeq += ' ';
	}
}

void NativeDevice8::NotePassTargetChange()
{
	if (m_passOpen & (1u << REMASTER_PASS_WORLD))
	{
		++m_passWorldTargetChanges;
		if (m_renderTarget != m_backBuffer)
			m_passWorldTextureThisFrame = true;
	}
	if (m_passLog && !m_passLogSuspended)
		NotePassEvent(m_renderTarget == m_backBuffer ? "target:backbuffer" : "target:texture");
}

void NativeDevice8::NotePassBackBufferRead()
{
	m_phReadThisFrame = true;	// testing aid -d3d11PixelHistory: this frame's history is written
	if (m_passOpen & (1u << REMASTER_PASS_WORLD))
		++m_passWorldBackBufferReads;
	if (m_passLog && !m_passLogSuspended)
		NotePassEvent("backbuffer-read");
}

void NativeDevice8::NotePassFrame()
{
	if (m_passOpen)
	{
		++m_passMismatches;
		char open[96] = "";
		for (int i = 0; i < m_passDepth; ++i)
		{
			strncat(open, s_passNames[m_passStack[i]], sizeof(open) - strlen(open) - 2);
			strncat(open, " ", sizeof(open) - strlen(open) - 1);
		}
		LogOnce("pass.openatpresent", "Present with passes still open (%s) at present %llu (closed; counted as a mismatch)", open, m_presents);
		NotePassEvent("(open-at-present)");
		m_passOpen = 0;
		m_passDepth = 0;
	}
	if (m_passWorldSeenThisFrame)
		++m_passFramesWithWorld;
	if (m_passWorldTextureThisFrame)
		++m_passFramesWorldToTexture;
	m_passWorldTargetChangesTotal += m_passWorldTargetChanges;
	m_passWorldBackBufferReadsTotal += m_passWorldBackBufferReads;
	m_passWorldSeenThisFrame = false;
	m_passWorldTextureThisFrame = false;
	m_passWorldTargetChanges = 0;
	m_passWorldBackBufferReads = 0;

	if (!m_passLog || m_passLogSuspended)
		return;
	// One log line per run of frames with the same sequence, written when the run ends (and at device release), so the
	// log gives the sequence of every frame without a line per frame.
	if (m_passSeq.empty())
		m_passSeq = "(no passes)";
	if (m_presents == 0 || m_passSeq != m_passSeqPrev)
	{
		if (m_presents > m_passSeqFirst)	// (presents dropped while the device is lost do not count)
		{
			++m_passSeqChanges;
			if (m_passSeqLines < MAX_PASS_SEQUENCE_LINES)
			{
				++m_passSeqLines;
				Log("D3D8on11: passes, presents %llu-%llu (%llu frames): %s", m_passSeqFirst, m_presents - 1, m_presents - m_passSeqFirst, m_passSeqPrev.c_str());
				if (m_passSeqLines == MAX_PASS_SEQUENCE_LINES)
					Log("D3D8on11: passes: %llu sequence lines written; later runs are only counted", MAX_PASS_SEQUENCE_LINES);
			}
		}
		m_passSeqPrev.swap(m_passSeq);
		m_passSeqFirst = m_presents;
	}
	m_passSeq.clear();
}

void NativeDevice8::LogPassSummary()
{
	if (m_passLog && m_presents > m_passSeqFirst && m_passSeqLines < MAX_PASS_SEQUENCE_LINES)
		Log("D3D8on11: passes, presents %llu-%llu (%llu frames): %s", m_passSeqFirst, m_presents - 1, m_presents - m_passSeqFirst,
			m_passSeqPrev.empty() ? "(no passes)" : m_passSeqPrev.c_str());
	char buf[768];
	snprintf(buf, sizeof(buf), "%llu marker calls, begins: World %llu, Terrain %llu, Opaque %llu, Water %llu, Translucent %llu, Particles %llu; "
		"%llu frames with World (%llu drew the world into a texture), %llu target changes and %llu back-buffer reads inside World, "
		"%llu mismatches, %llu sequence changes; extension: %llu queries, %llu native draws, post settings postAA %u",
		m_passMarkerCalls, m_passBegins[REMASTER_PASS_WORLD], m_passBegins[REMASTER_PASS_TERRAIN], m_passBegins[REMASTER_PASS_OPAQUE],
		m_passBegins[REMASTER_PASS_WATER], m_passBegins[REMASTER_PASS_TRANSLUCENT], m_passBegins[REMASTER_PASS_PARTICLES],
		m_passFramesWithWorld, m_passFramesWorldToTexture, m_passWorldTargetChangesTotal, m_passWorldBackBufferReadsTotal,
		m_passMismatches, m_passSeqChanges, m_extQueries, m_nativeDraws, m_postSettings.postAA);
	Log("D3D8on11: pass markers: %s", buf);
	TraceNote("device", "passes", buf);
}

} // namespace d3d8on11
