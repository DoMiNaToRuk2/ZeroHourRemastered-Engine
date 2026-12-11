/*
**	0 Hour Remastered: water wakes and splashes (Options.ini RemasterWaterWakes = Off (default) / On, -remasterWaterWakes on|off).
**	Drawing only: foam V-wakes and churned trails behind units moving on or through water, bow spray at speed, splashes and
**	rings where units enter / leave water and where shells, missiles, wrecks and debris hit it, gentle rings round floating
**	units standing still. Unit positions are only read; GameClientRandom only; nothing is read by the game logic.
*/
#pragma once

class RenderInfoClass;

/// Right after the water of the main 3D view is drawn: updates the effects (once per frame) and draws them on the water.
void W3DRemasterWakes_AfterWater(RenderInfoClass &rinfo);

/// A splash at (x, y) on the water surface waterZ (strength 0.2 small .. 1 shell .. 3 wreck). Nothing unless the switch is on.
/// The building-debris pieces call it so their splashes get the same rings and white water.
void W3DRemasterWakes_Splash(float x, float y, float waterZ, float strength);

/// True when the switch is on.
bool W3DRemasterWakes_On();
