// 0 Hour Remastered (battle scars): wrecks that burn out. VISUAL ONLY.
//
// What it adds (switch RemasterBattleScars, Options.ini On|Off, default Off; -remasterBattleScars on|off|log):
//  The game decides how long a wreck (a KINDOF_HULK object: the burnt hull a destroyed vehicle or aircraft leaves) stays
//  and how it sinks into the ground. That is NOT changed. Along that life we only draw:
//  (a) charring: the wreck's light is turned down step by step (never brighter than the game's own picture), with a faint
//      warm glow of hot metal in the first moments;
//  (b) embers: small glowing specks on the hull, many at first, a few at the end;
//  (c) smoke that thins out to a wisp, which lingers a few seconds after the wreck is gone;
//  (d) a scorched patch on the ground where it stood (the terrain's scorch-mark system; the patch is put under the hull
//      when it starts to sink, so it never pops in).
//
// Why logic stays identical: nothing here is read by logic. The wreck's Object is only READ (position, template data,
// isEffectivelyDead, the frame its LifetimeUpdate ends). Particle systems are client-side and unsaveable; the "random"
// variety comes from a hash of the drawable id (no random-number stream of the game is used at all); nothing runs in
// headless mode (W3DDisplay::draw returns early there). "log" = on + a release-log line for every wreck (testing aid).
#pragma once

#include "Lib/BaseType.h"

class Drawable;

/// True when the switch is on (Options.ini RemasterBattleScars, -remasterBattleScars overrides).
Bool W3DRemasterWrecks_On();

/// For RTS3DScene::renderOneObject, only called for KINDOF_HULK drawables: the light multiplier (each <= 1) and a small
/// glow to add to the ambient light for this wreck right now. Returns FALSE (and leaves mul / add alone) when the wreck
/// is drawn as the game draws it.
Bool W3DRemasterWrecks_LightFor(const Drawable* drawable, float mul[3], float add[3]);

/// Once per drawn frame (W3DDisplay::draw): watches the wrecks (read-only), runs embers / smoke, leaves the scorch.
void W3DRemasterWrecks_Update();

/// Map end / display reset: forgets everything (no scorch marks are made).
void W3DRemasterWrecks_Reset();

/// Self-test of the pure math. Returns true when it passes; writes lines with the given printer.
Bool W3DRemasterWrecks_SelfTest(void (*print)(const char* line));
