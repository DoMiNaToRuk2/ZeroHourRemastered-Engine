/*
**	0 Hour Remastered: upgraded map snow (RemasterSnowFX = 0 off (default) / 1 on).
**	Where a map's weather uses a snow-flake texture (Bitter Winter, Lights Out, the USA03 / CHI05 missions, GC_ChinaBoss),
**	the game's single box of point-sprite flakes round the camera is replaced by three depth layers of lit, soft,
**	wind-drifting flakes (W3DRemasterSnowSim.h). Off = the original snow exactly. Drawing only; never read by logic.
*/
#pragma once

#include "Lib/BaseType.h"

class RenderInfoClass;

/// Is the upgrade on (Options.ini RemasterSnowFX, overridden by -remasterSnowFX <on|off|1|0>)? Cached after the first call.
Bool W3DRemasterSnow_On();

/// Advance the snow clock (called from W3DSnowManager::update). With the -remasterLogicSnow testing aid the clock is
/// the logic frame, so captures of two runs at the same logic frame show the same flakes.
void W3DRemasterSnow_Update(Bool followLogicFrame);

/// Draw the upgraded snow instead of the original. Returns FALSE (draw nothing) when the upgrade is off or the map's
/// weather texture is not a snow flake (rain-textured weather keeps its original look).
Bool W3DRemasterSnow_Render(RenderInfoClass& rinfo, const char* weatherTexture, Real fallSpeed);

/// Device reset / shutdown.
void W3DRemasterSnow_ReleaseResources();
