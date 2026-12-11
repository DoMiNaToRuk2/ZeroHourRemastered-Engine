// 0 Hour Remastered (battle scars): shared, header-only bits for the lasting scorch marks. VISUAL ONLY.
//
// Switch RemasterBattleScars (Options.ini On|Off, Off when missing; -remasterBattleScars on|off overrides).
// With the switch off nothing in here is used and the classic scorch marks are drawn exactly as before.
//
// This header has no engine includes on purpose: the offline self-test (scratchpad\scorch\sc_selftest.cpp) compiles it alone.
// Nothing here reads or writes game logic, and nothing uses the logic random numbers (only hashes of positions).
#pragma once

#include <string.h>

/// Scorch "type" codes above the classic ones (SCORCH_1..4, SHADOW_SCORCH). They travel through the ordinary
/// GameClient::addScorch call so no new engine interface is needed; they are only ever sent with the switch on.
enum RemasterScarCode
{
	REMASTER_SCAR_AUTO_BLAST = 1000,	///< a blast whose effect list has no scorch mark of its own (big explosions, superweapons)
	REMASTER_SCAR_AUTO_WRECK = 1001,	///< the burnt patch under a vehicle that blew up / a burning wreck
	REMASTER_SCAR_FIRST = REMASTER_SCAR_AUTO_BLAST,
	REMASTER_SCAR_LAST = REMASTER_SCAR_AUTO_WRECK
};

/// The camera shake strengths of the effect lists, weakest first (same order as View::CameraShakeType).
enum RemasterScarShake
{
	REMASTER_SCAR_SHAKE_NONE = -1,
	REMASTER_SCAR_SHAKE_SUBTLE = 0,
	REMASTER_SCAR_SHAKE_NORMAL,
	REMASTER_SCAR_SHAKE_STRONG,
	REMASTER_SCAR_SHAKE_SEVERE,
	REMASTER_SCAR_SHAKE_CINE_EXTREME,
	REMASTER_SCAR_SHAKE_CINE_INSANE
};

namespace RemasterBattleScars
{

/// Case-insensitive "does name contain word".
inline bool nameHas(const char* name, const char* word)
{
	if (name == nullptr || word == nullptr)
		return false;
	const size_t n = strlen(name), w = strlen(word);
	if (w == 0 || w > n)
		return false;
	for (size_t i = 0; i + w <= n; ++i)
	{
		size_t k = 0;
		for (; k < w; ++k)
		{
			char a = name[i + k], b = word[k];
			if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
			if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
			if (a != b)
				break;
		}
		if (k == w)
			return true;
	}
	return false;
}

/// The automatic mark for an effect list that has NO scorch mark of its own: how big a burn it should leave, in world
/// units (0 = none), and whether it is a wreck's burnt patch. Decided once per effect list from its name and its camera
/// shake (the only hint of blast size an effect list carries). Gun muzzle flashes, damage-state puffs, toxin / EMP effects
/// and anything without a shake leave nothing.
inline float autoRadius(const char* name, int shake, bool hasOwnScorch, bool* wreck)
{
	if (wreck)
		*wreck = false;
	if (hasOwnScorch || shake < REMASTER_SCAR_SHAKE_SUBTLE || name == nullptr)
		return 0.0f;
	static const char* const never[] = { "Muzzle", "TankGun", "BogusGun", "DamageTransition", "CatchFire", "Smoke", "Crushing", "EMP",
		"Goo", "Toxi", "Anthrax", "Bio", "StructureDamaged", "CINE", "Cinematic", "Sneak", "Heal", "Repair" };
	// The anthrax / toxin SCUD and bomb truck warheads still explode: they keep their mark.
	const bool warhead = nameHas(name, "SCUD") || nameHas(name, "BombTruck");
	if (!warhead)
	{
		for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); ++i)
			if (nameHas(name, never[i]))
				return 0.0f;
	}
	static const float byShake[] = { 14.0f, 20.0f, 32.0f, 48.0f, 60.0f, 70.0f };
	float r = byShake[shake > REMASTER_SCAR_SHAKE_CINE_INSANE ? REMASTER_SCAR_SHAKE_CINE_INSANE : shake];
	if (nameHas(name, "MOAB"))
		r *= 3.2f;
	else if (nameHas(name, "DaisyCutter"))
		r *= 2.4f;
	else if ((nameHas(name, "FX_Nuke") || nameHas(name, "BaikonurNuke")) && !nameHas(name, "NukeCannon"))
		r *= 4.5f;	// the missile's ground burn (the neutron missile's own scorch, when it sends one, merges with this)
	else if (nameHas(name, "CommandCenter") || nameHas(name, "LargeStructure") || nameHas(name, "PowerPlant") || nameHas(name, "Factory"))
		r *= 1.4f;
	else if (nameHas(name, "BombTruck"))
		r *= 1.2f;
	const bool building = nameHas(name, "Structure") || nameHas(name, "Factory") || nameHas(name, "PowerPlant") || nameHas(name, "CommandCenter");
	if (building)
		return r < 28.0f ? 28.0f : r;	// a building coming down always scorches the ground around its rubble
	const bool death = nameHas(name, "Death") || nameHas(name, "BlowUp") || nameHas(name, "HitGround") || nameHas(name, "OneInitial");
	if (shake <= REMASTER_SCAR_SHAKE_NORMAL)
	{
		// Small shakes are mostly weapon and damage effects: only something blowing up leaves a mark, and a vehicle
		// dying leaves the oily burnt patch of a wreck.
		if (!death && !nameHas(name, "Explosion") && !nameHas(name, "Explode"))
			return 0.0f;
		if (wreck)
			*wreck = death;
	}
	return r;
}

}	// namespace RemasterBattleScars

/// True when battle scars are on (engine side: Options.ini RemasterBattleScars, -remasterBattleScars overrides). Defined in
/// GlobalData.cpp so both the client effect lists and the W3D drawing code can ask without new dependencies.
bool RemasterBattleScars_On();
