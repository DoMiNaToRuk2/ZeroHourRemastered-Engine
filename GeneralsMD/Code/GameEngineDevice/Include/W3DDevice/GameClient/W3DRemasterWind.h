/*
**	Zero Hour Remastered (wind): the ONE shared client wind, used by the tree sway (sway track) and by drifting smoke / dust
**	(drift track). Switches: Options.ini RemasterWind = On|Off (Off when missing) and RemasterWindStrength = 0..100 (50 when
**	missing); command line -remasterWind on|off and -remasterWindStrength <0..100> override them.
**
**	DRAWING ONLY: the wind may move drawn things (tree / shrub vertices, particle positions, dust) but never anything the game
**	logic reads. No random numbers (map-name / time hashes only). Always off without a picture (headless).
**	The maths is in W3DRemasterWindMath.h (namespace ZhrWind; offline self-test tests\..\wind_selftest.cpp in the sway track).
*/

#pragma once

#include "W3DDevice/GameClient/W3DRemasterWindMath.h"

/// The switch (RemasterWind / -remasterWind). Read once; false when headless.
bool W3DRemasterWind_On();

/// The slider (RemasterWindStrength / -remasterWindStrength), 0..100; 50 = the designed look.
int W3DRemasterWind_StrengthPercent();

/// 0..1: how much of the wind look to draw now. 1 while the switch is on; it glides to 0 (over ~2 s) while RemasterAutoTrim
/// is at level 3 or more (and back when it drops below), so trimmed frames get the classic look without a pop. 0 when off.
/// Users blend: drawn = classic + weight x (wind - classic).
float W3DRemasterWind_Weight();

/// Seconds of wind time: advances once per drawn frame by the game's own time step (so it follows the game speed and stands
/// still while the game is paused, like the classic tree sway).
float W3DRemasterWind_Time();

/// The current map's wind (direction, strength from the map name x the slider). Valid when W3DRemasterWind_On().
const ZhrWind::Params& W3DRemasterWind_Params();

/// The wind at world x, y now (direction, strength, gust 0..1, air speed in world units per second).
/// Strength / airSpeed are NOT scaled by W3DRemasterWind_Weight() - do that yourself.
ZhrWind::Sample W3DRemasterWind_Sample(float x, float y);
