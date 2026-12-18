// 0 Hour Remastered (battle scars): lasting scorch marks on the ground. VISUAL ONLY.
//
// What it does (switch RemasterBattleScars, Options.ini On|Off, Off when missing; -remasterBattleScars on|off):
//  - every scorch mark the game asks for (shell and rocket hits, explosions, superweapon burns, the marks a map has
//    painted on it) is kept by this file instead of the classic list of 500 that shared one small vertex buffer
//    (about 300 marks in practice, the oldest popping out);
//  - there can be many more (RemasterBattleScarsMax, default 1500), they last far longer (RemasterBattleScarsLife,
//    default 900 seconds of game time) and fade slowly instead of popping out; fresh soot is darkest and settles;
//  - each mark gets one of 16 of our own painted pictures (ZHR_BattleScars, made in code: small shell hits, big blasts
//    with soot rays, wide ragged superweapon burns, the oily patch under a burnt-out vehicle), turned and sized by a
//    hash of where it is, so no two look alike and the same blast always gives the same mark; big blasts also throw a
//    few small splatters around themselves;
//  - explosions whose effect has no scorch mark of its own (structure deaths, SCUD / bomb truck / MOAB / daisy cutter /
//    nuke blasts, vehicles blowing up) get one (decided in FXList.cpp from the effect's name and camera shake);
//  - the marks are thin dark soot blended over the lit ground with the ground's own light level, so sun, shadows and
//    the ground's detail still show through them;
//  - however many marks pile up on one spot, together they never cover more than a fixed share of the ground
//    (stackCapAt, a little different from place to place): a much-shelled place ends up mottled charred dark
//    brown-grey, never lighter than one mark and never flat black.
//
// Rules this file keeps: it only draws. It never changes the height map, pathing, objects or any game logic, it reads
// the logic frame number only as a clock, and it uses no random numbers at all (hashes of positions). With the switch
// off none of it runs and the classic scorch marks are drawn exactly as before. The marks are cut to the ground's own
// triangles and drawn in a few batches (one per 320 x 320 patch of ground that is on screen).
#pragma once

#include "Lib/BaseType.h"

class BaseHeightMapRenderObjClass;
class Vector3;

/// A scorch mark was asked for (BaseHeightMapRenderObjClass::addScorch). Returns TRUE when battle scars are on and this
/// file took it (the classic list must then not add it); FALSE = switch off, do the classic thing.
Bool W3DRemasterBattleScars_AddScorch(BaseHeightMapRenderObjClass* terrain, const Vector3& location, Real radius, Int type);

/// The burnt patch a wreck leaves where it sank (called by W3DRemasterWrecks, drawing side only): soft charred ground
/// about the size of the hull and turned the way the hull lay. halfLength = half the hull's length in world units,
/// angle = the hull's heading in radians. Any fresh blast mark right under it becomes part of it (no doubled dark patch).
void W3DRemasterBattleScars_AddWreckPatch(BaseHeightMapRenderObjClass* terrain, Real x, Real y, Real halfLength, Real angle);

/// Draw the marks (called where the classic scorch marks are drawn, inside the terrain's render).
void W3DRemasterBattleScars_Draw(BaseHeightMapRenderObjClass* terrain);

/// Forget every mark (new map / reset).
void W3DRemasterBattleScars_Clear();

/// The ground's light or shape changed: rebuild the marks' geometry before the next draw.
void W3DRemasterBattleScars_Invalidate();

/// Let go of the vertex buffers and the texture (device reset / map resources freed). The marks are kept.
void W3DRemasterBattleScars_ReleaseResources();

/// While a map loads (W3DTerrainVisual::load): starts painting the picture sheet on a worker thread, once per run of the game.
void W3DRemasterBattleScars_Prepare();
