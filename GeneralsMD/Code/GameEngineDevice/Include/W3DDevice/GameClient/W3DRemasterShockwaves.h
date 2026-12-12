/*
**	0 Hour Remastered: SHOCKWAVE RINGS (Options.ini RemasterShockwaves = Off (default, also when missing) / On;
**	-remasterShockwaves on|off). A ring of dust and pressed air runs out over the ground from the really big blasts
**	(nuclear missile, SCUD Storm, MOAB / daisy cutter, nuke cannon shells, the particle cannon's beam landing, buildings
**	coming down). LOOK ONLY: the blast, its damage and its timing, the height map, pathing and everything the game logic
**	reads are never changed; no random numbers (hashes of the place).
*/
#pragma once

#include "Lib/BaseType.h"

class BaseHeightMapRenderObjClass;
class CameraClass;

/// True when the switch is on (reads it the first time; when on, starts listening for blast effects).
Bool W3DRemasterShockwaves_On();

/// Right after the terrain's scorch marks: draws the running rings on the ground (nothing unless on). camera may be null.
void W3DRemasterShockwaves_Draw(BaseHeightMapRenderObjClass* terrain, CameraClass* camera);

/// Forgets every ring (they also go by themselves when another map or game starts).
void W3DRemasterShockwaves_Reset();

/// The ring of bent air above each running ground ring, for a screen distortion pass (the heat haze's): a flat ring lying
/// at height z round (x, y), its middle line at `radius`, `width` wide, strength 0..1 (already faded with age).
struct W3DRemasterShockAirRing
{
	Real x, y, z;
	Real radius, width;
	Real strength;
};

/// Fills out[0 .. max-1] with the rings running at this logic frame and returns how many (0 when off).
Int W3DRemasterShockwaves_AirRings(W3DRemasterShockAirRing* out, Int max);

/// The same rings as soft round patches of shimmering air for the heat haze pass: writes up to `room` patches as
/// x, y, z, radius, strength (0..1 of a full fire), rise - six floats each - and returns how many (0 when off).
Int W3DRemasterShockwaves_AirPatches(float* out6, Int room);
