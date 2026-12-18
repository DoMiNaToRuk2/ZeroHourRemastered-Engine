/*
**	0 Hour Remastered: battle scars, CRATERS (Options.ini RemasterBattleScars = Off (default) / On, -remasterBattleScars on|off;
**	RemasterBattleScarsCraters = most craters at once, default 96). Crater pictures on the ground where shells, bombs and
**	missiles go off. LOOK ONLY: the height map, pathing and everything the game logic reads are never changed; no random
**	numbers (hashes of the place).
*/
#pragma once

#include "Lib/BaseType.h"

class BaseHeightMapRenderObjClass;
class CameraClass;

/// True when the switch is on (reads it the first time; when on, starts listening for blast effects).
Bool W3DRemasterCraters_On();

/// Right after the terrain's scorch marks: draws the craters on the ground (nothing unless on). camera may be null (no culling).
void W3DRemasterCraters_Draw(BaseHeightMapRenderObjClass* terrain, CameraClass* camera);

/// While a map loads: starts painting the crater pictures for that map's sun on worker threads (they were painted at the
/// first crater of the match, a ~180 ms freeze). Nothing unless on.
void W3DRemasterCraters_Prepare();

/// Forgets every crater (they also go by themselves when another map or game starts).
void W3DRemasterCraters_Reset();

/// How many craters lie on the map right now.
Int W3DRemasterCraters_Count();
