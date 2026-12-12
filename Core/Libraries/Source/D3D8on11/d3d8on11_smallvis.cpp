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

// D3D8on11 native renderer, small visuals track (IRemasterD3D11Ext version 26, D3D8on11Ext.h RemasterSmallVisSettings):
//   - hemisphere sky / ground ambient: the flat ambient of the fixed-function lighting becomes a blend between a sky colour (faces
//     looking up) and a ground colour (faces looking down). No shader changes: the ambient becomes the mean of the two and two
//     directional lights along the world's +z / -z carry +half and -half of the difference, so the classic sum
//     ambient + sum(light x sat(N.L)) gives mean + half-difference x N.z, the hemisphere blend. The normal-mapped pixel twins add
//     the same lights per pixel.
//   - alpha to coverage: see SmallVisAlphaMode (the blend state and the pixel flag are set in d3d8on11_draw.cpp).
// With the settings all zero (the default) nothing here runs.

#include "d3d8on11_device.h"
#include "d3d8on11_trace.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace d3d8on11
{

namespace
{

// must match FFLightConstants of d3d8on11_draw.cpp (shaders/ff.hlsl FFLight)
struct SmallVisLight
{
	float diffuse[4];
	float specular[4];
	float ambient[4];
	float position[4];
	float direction[4];
	float atten[4];
	float spot[4];
};

const UINT SMALLVIS_MAX_LIGHTS = 10;	// MAX_ACTIVE_LIGHTS

bool SmallVisInRange(float v, float lo, float hi)
{
	return v >= lo && v <= hi;	// false for NaN
}

}

BOOL NativeDevice8::SetSmallVisSettings(const RemasterSmallVisSettings* settings)
{
	if (!settings || settings->size != sizeof(RemasterSmallVisSettings))
	{
		LogOnce("smallvis.settings.size", "SetSmallVisSettings: wrong size %u (expected %u); the settings are unchanged", settings ? settings->size : 0u,
			(unsigned)sizeof(RemasterSmallVisSettings));
		return FALSE;
	}
	const RemasterSmallVisSettings& s = *settings;
	bool ok = s.skyAmbient <= 1u && s.alphaToCoverage <= 1u;
	for (int i = 0; i < 3; ++i)
		ok = ok && SmallVisInRange(s.skyScale[i], 0.0f, 4.0f) && SmallVisInRange(s.groundScale[i], 0.0f, 4.0f);
	for (UINT r : s.reserved)
		ok = ok && r == 0;
	if (!ok)
	{
		LogOnce("smallvis.settings.invalid", "SetSmallVisSettings: refused (a value out of range or NaN, or a reserved field not 0); the settings are unchanged");
		return FALSE;
	}
	if (memcmp(&s, &m_smallVis, sizeof(s)) != 0)
	{
		Log("D3D8on11: small visuals: sky ambient %s (up x %.2f %.2f %.2f, down x %.2f %.2f %.2f), alpha to coverage %s", s.skyAmbient ? "on" : "off",
			(double)s.skyScale[0], (double)s.skyScale[1], (double)s.skyScale[2], (double)s.groundScale[0], (double)s.groundScale[1], (double)s.groundScale[2],
			s.alphaToCoverage ? "on" : "off");
		m_smallVis = s;
		// both builders read the settings: build again at the next draw
		++m_vsSerial;
		++m_psSerial;
		m_bound.valid = false;
	}
	return TRUE;
}

UINT NativeDevice8::SmallVisAlphaMode() const
{
	if (!m_smallVis.alphaToCoverage || !m_targetMsaa || !(m_passOpen & (1u << REMASTER_PASS_WORLD)))
		return 0;
	const DWORD* rs = m_renderStates;
	if (!rs[D3DRS_ALPHATESTENABLE] || (rs[D3DRS_ALPHAFUNC] != D3DCMP_GREATER && rs[D3DRS_ALPHAFUNC] != D3DCMP_GREATEREQUAL))
		return 0;
	if (rs[D3DRS_ALPHABLENDENABLE] || !rs[D3DRS_ZWRITEENABLE] || (rs[D3DRS_COLORWRITEENABLE] & 0x7) == 0)
		return 0;
	if ((rs[D3DRS_ALPHAREF] & 0xFF) < 8)
		return 0;	// a reference near 0 only drops the empty texels: nothing to smooth
	return 1;
}

void NativeDevice8::SmallVisCountA2CMiss()
{
	const DWORD* rs = m_renderStates;
	if (!rs[D3DRS_ALPHATESTENABLE])
		return;	// not a cut-out draw
	int why = 5;
	if (!m_targetMsaa)
		why = 0;
	else if (!(m_passOpen & (1u << REMASTER_PASS_WORLD)))
		why = 1;
	else if (rs[D3DRS_ALPHAFUNC] != D3DCMP_GREATER && rs[D3DRS_ALPHAFUNC] != D3DCMP_GREATEREQUAL)
		why = 2;
	else if (rs[D3DRS_ALPHABLENDENABLE])
		why = 3;
	else if (!rs[D3DRS_ZWRITEENABLE] || (rs[D3DRS_COLORWRITEENABLE] & 0x7) == 0)
		why = 4;
	++m_smallVisA2CMiss[why];
}

UINT NativeDevice8::SmallVisSkyAmbient(const D3DMATRIX& view, float* globalAmbient, void* lightsOut, UINT count)
{
	if (count + 2 > SMALLVIS_MAX_LIGHTS)
	{
		++m_smallVisSkySkipLights;
		return count;
	}
	const float a[3] = { globalAmbient[0], globalAmbient[1], globalAmbient[2] };
	if (a[0] <= 0.0f && a[1] <= 0.0f && a[2] <= 0.0f)
	{
		++m_smallVisSkySkipDark;
		return count;	// no ambient: nothing to shape
	}
	for (int i = 0; i < 3; ++i)
		if (a[i] > m_smallVisSkyAmbientMax)
			m_smallVisSkyAmbientMax = a[i];
	SmallVisLight* lights = static_cast<SmallVisLight*>(lightsOut);
	// the world's up (0, 0, 1) in view space
	float ux = view._31, uy = view._32, uz = view._33;
	const float len = sqrtf(ux * ux + uy * uy + uz * uz);
	if (!(len > 0.0f))
		return count;
	ux /= len;
	uy /= len;
	uz /= len;
	SmallVisLight& up = lights[count];
	SmallVisLight& down = lights[count + 1];
	memset(&up, 0, sizeof(up));
	memset(&down, 0, sizeof(down));
	for (int i = 0; i < 3; ++i)
	{
		const float sky = a[i] * m_smallVis.skyScale[i];
		const float ground = a[i] * m_smallVis.groundScale[i];
		globalAmbient[i] = 0.5f * (sky + ground);
		up.diffuse[i] = 0.5f * (sky - ground);	// a face looking up: mean + half the difference = sky
		down.diffuse[i] = -0.5f * (sky - ground);	// a face looking down: mean - half the difference = ground
	}
	up.diffuse[3] = down.diffuse[3] = 1.0f;
	up.position[3] = down.position[3] = 3.0f;	// D3DLIGHT_DIRECTIONAL
	// "direction" is the way the light travels: the up light shines down onto faces looking up
	up.direction[0] = -ux;
	up.direction[1] = -uy;
	up.direction[2] = -uz;
	down.direction[0] = ux;
	down.direction[1] = uy;
	down.direction[2] = uz;
	up.direction[3] = down.direction[3] = FLT_MAX;
	up.atten[0] = down.atten[0] = 1.0f;
	up.spot[0] = down.spot[0] = 1.0f;
	up.spot[1] = down.spot[1] = 1.0f;
	if (++m_smallVisSkyDraws == 1 || m_smallVisSkyDraws == 50000)
		LogSmallVisSummary();	// proof that it runs (first set-up, then once more)
	return count + 2;
}

BOOL NativeDevice8::SetCompanionTeamGlow(IDirect3DBaseTexture8* diffuse, IDirect3DBaseTexture8* glow)
{
	GpuTexture* d = (diffuse && diffuse->GetType() == D3DRTYPE_TEXTURE) ? GetGpuTexture(diffuse) : nullptr;
	if (!d)
	{
		LogOnce("smallvis.glow.diffuse", "SetCompanionTeamGlow: the texture is not a 2D texture of this device; nothing linked");
		return FALSE;
	}
	if (glow)
	{
		GpuTexture* g = glow->GetType() == D3DRTYPE_TEXTURE ? GetGpuTexture(glow) : nullptr;
		const D3DFORMAT f = g ? g->Format() : D3DFMT_UNKNOWN;
		D3DSURFACE_DESC dd = {}, gd = {};
		const bool sized = g && SUCCEEDED(static_cast<IDirect3DTexture8*>(diffuse)->GetLevelDesc(0, &dd))
			&& SUCCEEDED(static_cast<IDirect3DTexture8*>(glow)->GetLevelDesc(0, &gd)) && dd.Width == gd.Width && dd.Height == gd.Height;
		if (!g || g == d || (f != D3DFMT_A8R8G8B8 && f != D3DFMT_X8R8G8B8) || !sized)
		{
			LogOnce("smallvis.glow.format", "SetCompanionTeamGlow: the glow map is not a 2D A8R8G8B8 or X8R8G8B8 texture of this device of the texture's size "
				"(format %d); nothing linked", (int)f);
			return FALSE;
		}
		if (++m_smallVisGlowLinks == 1)
			Log("D3D8on11: small visuals: the first team colour glow map is linked");
	}
	d->SetGlowCompanion(glow);
	++m_psSerial;	// the draws that use this texture rebuild their pixel state
	m_bound.valid = false;
	return TRUE;
}

void NativeDevice8::LogSmallVisSummary()
{
	if (!m_smallVisSkyDraws && !m_smallVisA2CDraws && !m_smallVisGlowDraws && !m_smallVisSkySkipLights && !m_smallVisSkySkipDark
		&& !m_smallVisA2CMiss[0] && !m_smallVisA2CMiss[1] && !m_smallVisA2CMiss[2] && !m_smallVisA2CMiss[3] && !m_smallVisA2CMiss[4] && !m_smallVisA2CMiss[5])
		return;
	char buf[260];
	snprintf(buf, sizeof(buf), "%llu lighting set-ups with the hemisphere ambient, %llu draws with alpha to coverage, %llu pixel set-ups with a team colour glow map "
		"(%llu maps linked)", m_smallVisSkyDraws, m_smallVisA2CDraws, m_smallVisGlowDraws, m_smallVisGlowLinks);
	Log("D3D8on11: small visuals: %s", buf);
	if (m_smallVis.skyAmbient || m_smallVisSkySkipLights || m_smallVisSkySkipDark)
		Log("D3D8on11: small visuals: hemisphere ambient skipped %llu times (too many lights) and %llu times (no ambient); brightest ambient shaped %.3f",
			m_smallVisSkySkipLights, m_smallVisSkySkipDark, m_smallVisSkyAmbientMax);
	if (m_smallVis.alphaToCoverage)
		Log("D3D8on11: small visuals: alpha-tested state set-ups without alpha to coverage: %llu no MSAA target, %llu outside the world pass, "
			"%llu other alpha test, %llu blended, %llu no depth or colour write, %llu reference below 8",
			m_smallVisA2CMiss[0], m_smallVisA2CMiss[1], m_smallVisA2CMiss[2], m_smallVisA2CMiss[3], m_smallVisA2CMiss[4], m_smallVisA2CMiss[5]);
	TraceNote("device", "smallvis", buf);
}

}
