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
#include "PreRTS.h"

#include "Common/FramePacer.h"

#include "GameClient/View.h"

#include "GameLogic/GameLogic.h"
#include "GameLogic/ScriptEngine.h"

#include "GameNetwork/NetworkDefs.h"
#include "GameNetwork/NetworkInterface.h"


FramePacer* TheFramePacer = nullptr;

// 0 Hour Remastered (replay controls, RemasterReplayControls.cpp): the speed a replay is watched at (1 = normal). Only used
// while a replay is watched outside a network game; it changes how many logic steps run per second, never what a step does.
Real TheRemasterReplaySpeed = 1.0f;

static Bool remasterReplaySpeedActive()
{
	return TheRemasterReplaySpeed != 1.0f && TheNetwork == nullptr && TheGameLogic != nullptr
		&& TheGameLogic->isInReplayGame() && !TheGameLogic->isGamePaused();
}

FramePacer::FramePacer()
{
	// Set the time slice size to 1 ms.
	timeBeginPeriod(1);

	m_maxFPS = BaseFps;
	m_logicTimeScaleFPS = LOGICFRAMES_PER_SECOND;
	m_updateTime = 1.0f / (Real)BaseFps; // initialized to something to avoid division by zero on first use
	m_enableFpsLimit = FALSE;
	m_enableLogicTimeScale = FALSE;
	m_isTimeFrozen = FALSE;
	m_isGameHalted = FALSE;
	m_smoothMotion = FALSE;
	m_unitLogicStepScope = FALSE;
	m_logicStepped = TRUE;
	m_logicTicked = TRUE;
	m_smoothMaxFps = 0;
	m_logicFramePhase = 1.0f;
}

FramePacer::~FramePacer()
{
	// Restore the previous time slice for Windows.
	timeEndPeriod(1);
}

void FramePacer::update()
{
	// TheSuperHackers @bugfix xezon 05/08/2025 Re-implements the frame rate limiter
	// with higher resolution counters to cap the frame rate more accurately to the desired limit.
	const UnsignedInt maxFps = getActualFramesPerSecondLimit();// allowFpsLimit ? getFramesPerSecondLimit() : RenderFpsPreset::UncappedFpsValue;
	m_updateTime = m_frameRateLimit.wait(maxFps);
}

void FramePacer::reset()
{
	m_frameRateLimit.reset();
	m_updateTime = 1.0f / (Real)getActualFramesPerSecondLimit();
}

void FramePacer::setFramesPerSecondLimit( Int fps )
{
	DEBUG_LOG(("FramePacer::setFramesPerSecondLimit() - setting max fps to %d (TheGlobalData->m_useFpsLimit == %d)", fps, TheGlobalData->m_useFpsLimit));

	// clamp FPS to at least render at same as logic
#if defined(GENERALS_ONLINE)
	fps = std::max<int>(fps, GENERALS_ONLINE_HIGH_FPS_LIMIT);
#endif

	m_maxFPS = fps;
}

Int FramePacer::getFramesPerSecondLimit()  const
{
	return m_maxFPS;
}

void FramePacer::enableFramesPerSecondLimit( Bool enable )
{
	m_enableFpsLimit = enable;
}

Bool FramePacer::isFramesPerSecondLimitEnabled() const
{
	return m_enableFpsLimit;
}

Bool FramePacer::isActualFramesPerSecondLimitEnabled() const
{
	Bool allowFpsLimit = true;

	if (TheTacticalView != nullptr)
	{
		allowFpsLimit &= TheTacticalView->getTimeMultiplier()<=1 && !TheScriptEngine->isTimeFast();
	}

	if (TheGameLogic != nullptr)
	{
#if defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
		allowFpsLimit &= !(!TheGameLogic->isGamePaused() && TheGlobalData->m_TiVOFastMode);
#else	//always allow this cheat key if we're in a replay game.
		allowFpsLimit &= !(!TheGameLogic->isGamePaused() && TheGlobalData->m_TiVOFastMode && TheGameLogic->isInReplayGame());
#endif
	}

	allowFpsLimit &= TheGlobalData->m_useFpsLimit;
	allowFpsLimit &= isFramesPerSecondLimitEnabled();

	// 0 Hour Remastered replay controls: above 1x the logic steps faster than the display (RemasterReplayControls::skipDraw
	// keeps the draws at the display rate).
	if (TheRemasterReplaySpeed > 1.0f && remasterReplaySpeedActive())
		allowFpsLimit = false;

	return allowFpsLimit;
}

Int FramePacer::getActualFramesPerSecondLimit() const
{
	if (m_smoothMotion)
	{
		// 0 Hour Remastered smooth mode: the render rate is no longer the logic rate, so the render
		// limit is the smooth mode limit. Fast forward still renders uncapped, as in GO, because
		// the logic then steps once per render update.
		if (!isFramesPerSecondLimitEnabled() || isFastForwardActive())
			return RenderFpsPreset::UncappedFpsValue;

		return m_smoothMaxFps > 0 ? m_smoothMaxFps : RenderFpsPreset::UncappedFpsValue;
	}

	return isActualFramesPerSecondLimitEnabled() ? getFramesPerSecondLimit() : RenderFpsPreset::UncappedFpsValue;
}

Bool FramePacer::isFastForwardActive() const
{
	// Same conditions under which GO disables the fps limit (see isActualFramesPerSecondLimitEnabled).
	if (TheTacticalView != nullptr && TheScriptEngine != nullptr)
	{
		if (TheTacticalView->getTimeMultiplier() > 1 || TheScriptEngine->isTimeFast())
			return TRUE;
	}

	if (TheGameLogic != nullptr)
	{
#if defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
		if (!TheGameLogic->isGamePaused() && TheGlobalData->m_TiVOFastMode)
			return TRUE;
#else
		if (!TheGameLogic->isGamePaused() && TheGlobalData->m_TiVOFastMode && TheGameLogic->isInReplayGame())
			return TRUE;
#endif
	}

	// 0 Hour Remastered replay controls: 2x, 4x, 8x step the logic faster than the display, like the fast mode.
	if (TheRemasterReplaySpeed > 1.0f && remasterReplaySpeedActive())
		return TRUE;

	return FALSE;
}

void FramePacer::setSmoothMotion(Bool enable, Int maxFps)
{
	m_smoothMotion = enable;
	m_smoothMaxFps = std::max<Int>(maxFps, 0);
	m_logicFramePhase = 1.0f;
	m_unitLogicStepScope = FALSE;
}

void FramePacer::setLogicFramePhase(Real phase)
{
	if (phase < 0.0f)
		phase = 0.0f;
	else if (phase > 1.0f)
		phase = 1.0f;
	m_logicFramePhase = phase;
}

Real FramePacer::getUpdateTime()  const
{
	return m_updateTime;
}

Real FramePacer::getUpdateFps()  const
{
	return 1.0f / m_updateTime;
}

Real FramePacer::getBaseOverUpdateFpsRatio(Real minUpdateFps)
{
	// Update fps is floored to default 5 fps, 200 ms.
	// Useful to prevent insane ratios on frame spikes/stalls.
	return (Real)BaseFps / std::max(getUpdateFps(), minUpdateFps);
}

void FramePacer::setTimeFrozen(Bool frozen)
{
	m_isTimeFrozen = frozen;
}

void FramePacer::setGameHalted(Bool halted)
{
	m_isGameHalted = halted;
}

Bool FramePacer::isTimeFrozen() const
{
	return m_isTimeFrozen;
}

Bool FramePacer::isGameHalted() const
{
	return m_isGameHalted;
}

void FramePacer::setLogicTimeScaleFps( Int fps )
{
	m_logicTimeScaleFPS = fps;
}

Int FramePacer::getLogicTimeScaleFps() const
{
	return m_logicTimeScaleFPS;
}

void FramePacer::enableLogicTimeScale( Bool enable )
{
	m_enableLogicTimeScale = enable;
}

Bool FramePacer::isLogicTimeScaleEnabled() const
{
	return m_enableLogicTimeScale;
}

Int FramePacer::getActualLogicTimeScaleFps(LogicTimeQueryFlags flags) const
{
	if (m_isTimeFrozen && (flags & IgnoreFrozenTime) == 0)
	{
		return 0;
	}

	if (m_isGameHalted && (flags & IgnoreHaltedGame) == 0)
	{
		return 0;
	}

	if (TheNetwork != nullptr)
	{
		return TheNetwork->getFrameRate();
	}

	// 0 Hour Remastered replay controls: a replay watched at 0.5x / 2x / 4x / 8x (not in the replay fast mode).
	if (remasterReplaySpeedActive() && !TheGlobalData->m_TiVOFastMode)
	{
		return (Int)((Real)LOGICFRAMES_PER_SECOND * TheRemasterReplaySpeed + 0.5f);
	}

	if (isLogicTimeScaleEnabled())
	{
		// 0 Hour Remastered smooth mode: the logic time scale can slow the game down, but never
		// run it faster than the GO logic rate.
		if (m_smoothMotion)
			return std::min<Int>(getLogicTimeScaleFps(), LOGICFRAMES_PER_SECOND);

		return getLogicTimeScaleFps();
	}

	// 0 Hour Remastered smooth mode: the logic runs on its own fixed 60 Hz clock, independent of
	// the render rate (except in fast forward, which keeps the GO behavior below).
	if (m_smoothMotion && !isFastForwardActive())
	{
		return LOGICFRAMES_PER_SECOND;
	}

	// Returns uncapped value to align with the render update as per the original game behavior.
	return RenderFpsPreset::UncappedFpsValue;
}

Real FramePacer::getActualLogicTimeScaleRatio(LogicTimeQueryFlags flags) const
{
	return (Real)getActualLogicTimeScaleFps(flags) / LOGICFRAMES_PER_SECONDS_REAL;
}

Real FramePacer::getActualLogicTimeScaleOverFpsRatio(LogicTimeQueryFlags flags) const
{
	// 0 Hour Remastered smooth mode: code that is run once per logic frame sees a full logic step.
	if (m_unitLogicStepScope)
		return 1.0f;

	// TheSuperHackers @info Clamps ratio to min 1, because the logic
	// frame rate is currently capped by the render frame rate.
	return min(1.0f, (Real)getActualLogicTimeScaleFps(flags) / getUpdateFps());
}

Real FramePacer::getLogicTimeStepSeconds(LogicTimeQueryFlags flags) const
{
	return SECONDS_PER_LOGICFRAME_REAL * getActualLogicTimeScaleOverFpsRatio(flags);
}

Real FramePacer::getLogicTimeStepMilliseconds(LogicTimeQueryFlags flags) const
{
	return MSEC_PER_LOGICFRAME_REAL * getActualLogicTimeScaleOverFpsRatio(flags);
}
