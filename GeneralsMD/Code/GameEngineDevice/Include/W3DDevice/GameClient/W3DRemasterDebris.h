/*
**	0 Hour Remastered: building break-up (RemasterBuildingDebris = Off (default) / On, -remasterBuildingDebris on|off).
**	Client-only debris chunks thrown from buildings that turn to rubble. Called by W3DDisplay (drawing only).
*/

#pragma once

/// Once per drawn frame (before the particle systems update): creates the debris manager the first time if the
/// switch is on, then moves the chunks. Does nothing when the switch is off.
void W3DRemasterDebris_Update();

/// Drop every chunk (map end / display reset), before the scene is emptied.
void W3DRemasterDebris_Reset();

/// 1 if the switch is on (Options.ini RemasterBuildingDebris, overridden by -remasterBuildingDebris).
int W3DRemasterDebris_IsOn();
