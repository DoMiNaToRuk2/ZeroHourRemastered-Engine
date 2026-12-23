// 0 Hour Remastered (tank deaths, plan H): client-only tank death effects. VISUAL ONLY.
//
// What it adds (switch RemasterTankDeaths, Options.ini On|Off, default Off; -remasterTankDeaths on|off):
//  (a) turret pop-off: when a dying tank's drawable goes away (the FINAL moment, when EA's death explosion plays and the
//      hulk appears) and EA's own death did not already throw a turret (no new "GenericDebris" object near the tank),
//      client-only clones of the tank's turret meshes are thrown up with spin, bounce on the terrain and smoke.
//  (b) burning wreck: extra client fire and smoke at the wreck for ~8-25 s, plus one extra scorch mark.
//  (c) secondary blasts: 2-3 small client explosions (particles + a light pulse, which the fx track's scene lights pick
//      up) 0.3-2.5 s after the FINAL moment.
//  Also: a turret pop comes with an ammo cook-off (light flash + a short flame from the turret ring); the turret puffs dust
//  where it lands (or goes under in water); burning wrecks flicker a soft fire light. Wheeled vehicles (W3DTruckDraw) get
//  a smaller version (shorter fire/smoke, 1-2 blasts) and never a turret pop.
//
// Why logic stays identical: nothing here is read by logic. The game logic objects (dying tank, EA's hulk and debris)
// are only READ (position, template name, isEffectivelyDead). Clones are plain render objects added to the W3D scene
// (never Drawables or Objects); particle systems are client-side and made unsaveable; random numbers come from
// GameClientRandomValue only; nothing runs in headless mode (W3DDisplay::draw returns early there).
#pragma once

#include "Lib/BaseType.h"
#include "Common/GameType.h"

class RenderObjClass;
class Drawable;
class Matrix3D;

/// True when the switch is on (Options.ini RemasterTankDeaths, -remasterTankDeaths overrides).
Bool W3DRemasterTankDeaths_On();

/// Called from W3DTankDraw::doDrawModule every drawn frame while the tank's object is effectively dead.
/// turretBone = the tank's turret bone (0 = none).
/// light = a wheeled vehicle (W3DTruckDraw: Humvee, Technical, trucks, cars): smaller fire / smoke / blasts, no turret pop.
void W3DRemasterTankDeaths_Watch(const Drawable* drawable, RenderObjClass* robj, Int turretBone, Bool light = FALSE);

/// Called from ~W3DTankDraw while the render object still exists. Does nothing unless the drawable was watched.
/// Also catches a vehicle that died and went away before it was drawn dead, if it is on screen now (light = wheeled).
void W3DRemasterTankDeaths_DrawableGone(const Drawable* drawable, RenderObjClass* robj, Bool light = FALSE);

/// Called from ~W3DModelDraw (the base of every model draw module) while the render object still exists. For ground
/// vehicles drawn by the plain model draw (Technical, GLA dozer, civilian cars / trucks / buses, trains) that die on
/// screen: the light (wheeled) effects. Not for boats, water, crushed / fallen / flooded deaths. A drawable already
/// handled by its tank / truck draw module (whose destructor runs first) is ignored.
void W3DRemasterTankDeaths_ModelDrawGone(const Drawable* drawable, RenderObjClass* robj);

/// Once per drawn frame (W3DDisplay::draw): moves turrets, runs timed blasts, ends effects.
void W3DRemasterTankDeaths_Update();

/// Map end / display reset: removes every effect from the scene.
void W3DRemasterTankDeaths_Reset();

/// Smoothness: loads the fragment, scrap and turret models while a map loads (when the feature is on), not at the first
/// tank death of the match. Returns how many models it made. Drawing only.
Int W3DRemasterTankDeaths_Prewarm();

/// EA's own debris (W3DDebrisDraw), every draw: once it lies still ('ready' = its animation is over too), 'out' is where to
/// draw it so that it really lies on the ground. Returns false when it should be drawn where the game has it. Draw only.
Bool W3DRemasterTankDeaths_LieDebris(const Drawable* drawable, RenderObjClass* robj, Bool ready, const Matrix3D& in, Matrix3D& out);

/// Self-test of the pure math (bounce, settle, caps). Returns true when it passes; writes lines with the given printer.
Bool W3DRemasterTankDeaths_SelfTest(void (*print)(const char* line));
