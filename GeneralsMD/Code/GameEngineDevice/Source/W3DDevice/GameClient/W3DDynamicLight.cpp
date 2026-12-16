/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// W3DDynamicLight.cpp
// Class to handle dynamic lights.
// Author: John Ahlquist, April 2001
#include <stdlib.h>

#include "W3DDevice/GameClient/W3DDynamicLight.h"
#include "Common/GlobalData.h"	// 0 Hour Remastered (fx track): RemasterSteadyLightPulses (read only)
#include "GameLogic/GameLogic.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog, the release log

W3DDynamicLight::W3DDynamicLight():
LightClass(LightClass::POINT)
{

	m_priorEnable = false;
	m_enabled = true;
	m_castsShadows = FALSE;
	m_shadowBias = 0.0f;
	m_shadowStrength = 1.0f;
	m_targetShadowStrength = 1.0f;
	m_excludeFromLightEnv = FALSE;
	m_lastFadeLogicFrame = 0xFFFFFFFF;
	m_fadeLogicFrame = 0;

}

W3DDynamicLight::~W3DDynamicLight()
{
}

// 0 Hour Remastered (fx track): RemasterSteadyLightPulses = Off (default) / On, -remasterSteadyLightPulses on|off.
// A light pulse (an explosion's or a fire's flash) grows and fades over a number of LOGIC frames (FXList LightPulse times are
// parsed as logic durations), but the classic code steps it once per DRAWN frame, so at a high frame rate the flash lasts only a
// fraction of its intended time (and it keeps fading while the game is paused). On: the fade steps once per logic frame, so the
// flash lasts as long as designed at any frame rate and holds while paused. Client-side visuals only: the light is a client object,
// the logic frame is read only, nothing in the game logic changes.
static Bool W3DDynamicLight_SteadyPulses()
{
	static Int s_logged = -1;
	if (TheGlobalData == nullptr || TheGameLogic == nullptr)
		return FALSE;
	Bool on = TheGlobalData->m_remasterSteadyLightPulses == 1;
	const char* source = "RemasterSteadyLightPulses";
	const AsciiString& sw = TheGlobalData->m_remasterSteadyLightPulsesSwitch;
	if (!sw.isEmpty())
	{
		if (sw.compareNoCase("on") == 0) { on = TRUE; source = "-remasterSteadyLightPulses"; }
		else if (sw.compareNoCase("off") == 0) { on = FALSE; source = "-remasterSteadyLightPulses"; }
	}
	if (s_logged != (Int)on)
	{
		s_logged = (Int)on;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "Renderer features: steady light pulses %s (%s): explosion and fire flashes fade per %s frame",
			on ? "on" : "off", source, on ? "logic" : "drawn");
	}
	return on;
}

void W3DDynamicLight::On_Frame_Update()
{
	if (!m_enabled) {
		return;
	}
	if (m_decayFrameCount != 0 || m_increaseFrameCount != 0)
	{
		if (W3DDynamicLight_SteadyPulses())
		{
			// step the fade once per logic frame that passed since the last step (several in a fast-forward, none while paused)
			const UnsignedInt now = TheGameLogic->getFrame();
			UnsignedInt steps = now - m_fadeLogicFrame;
			if (now < m_fadeLogicFrame)
				steps = 1;	// a new game restarted the frame counter
			m_fadeLogicFrame = now;
			if (steps > 1000)
				steps = 1000;
			for (UnsignedInt i = 0; i < steps && m_enabled; ++i)
				stepFade();
			return;
		}
	}
	// TheSuperHackers @bugfix bobtista 17/07/2026 Advance a shadow-casting pulse's fade at most once
	// per logic frame so its ramp/decay tracks real time, not render framerate. Without this a
	// load-settle or high-fps burst runs the whole pulse in a handful of render frames, flashing the
	// cast shadow on and off. Vanilla (non-shadow) lights keep their original per-render-frame fade.
	if (m_castsShadows && TheGameLogic != NULL) {
		UnsignedInt logicFrame = TheGameLogic->getFrame();
		if (logicFrame == m_lastFadeLogicFrame) {
			return;
		}
		m_lastFadeLogicFrame = logicFrame;
	}
	stepFade();
}

void W3DDynamicLight::stepFade()
{
	if (!m_enabled) {
		return;
	}
	Real factor = 1.0f;
	if (m_curIncreaseFrameCount>0 && m_increaseFrameCount>0) {
		// increasing
		m_curIncreaseFrameCount--;
		factor = (m_increaseFrameCount-m_curIncreaseFrameCount)/(Real)m_increaseFrameCount;

	}	else if (m_decayFrameCount==0) {
		factor = 1.0;  // never decays,
	}	else {
		m_curDecayFrameCount--;
		if (m_curDecayFrameCount == 0) {
			m_enabled = false;
			return;
		}
		factor = m_curDecayFrameCount/(Real)m_decayFrameCount;
	}
	if (m_decayRange) {
		this->FarAttenEnd = factor*m_targetRange;
		if (FarAttenEnd < FarAttenStart) {
			FarAttenEnd = FarAttenStart;
		}
	}
	if (m_decayColor) {
		this->Ambient = m_targetAmbient*factor;
		this->Diffuse = m_targetDiffuse*factor;
		m_shadowStrength = m_targetShadowStrength*factor;
	}
}

void W3DDynamicLight::setFrameFade(UnsignedInt frameIncreaseTime, UnsignedInt decayFrameTime)
{
	m_decayFrameCount = decayFrameTime;
	m_curDecayFrameCount = decayFrameTime;
	m_curIncreaseFrameCount = frameIncreaseTime;
	m_increaseFrameCount = frameIncreaseTime;
	m_lastFadeLogicFrame = 0xFFFFFFFF;
	m_targetAmbient = Ambient;
	m_targetDiffuse = Diffuse;
	m_targetRange = FarAttenEnd;
	m_fadeLogicFrame = TheGameLogic ? TheGameLogic->getFrame() : 0;	// 0 Hour Remastered (fx track): RemasterSteadyLightPulses
}
