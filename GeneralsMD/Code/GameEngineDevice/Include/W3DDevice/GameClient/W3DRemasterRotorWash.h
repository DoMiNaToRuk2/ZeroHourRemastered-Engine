/*
**	0 Hour Remastered: helicopter rotor wash (Options.ini RemasterRotorWash = Off (default) / On, -remasterRotorWash on|off).
**	Drawing only: dust swirling outward on the ground under helicopters that hover or land low (in the ground's own
**	colour), rings, spray and white water on water (made in the water-wakes pools), stronger the lower the helicopter is.
**	Unit positions are only read; GameClientRandom only; nothing is read by the game logic.
*/
#pragma once

class RenderInfoClass;

/// Right after the water of the main 3D view is drawn and BEFORE W3DRemasterWakes_AfterWater: looks at the helicopters,
/// makes the dust / spray (once per frame) and draws the dust.
void W3DRemasterRotorWash_AfterWater(RenderInfoClass &rinfo);

/// True when the switch is on.
bool W3DRemasterRotorWash_On();
