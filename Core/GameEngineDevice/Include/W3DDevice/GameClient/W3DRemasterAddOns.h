/*
**	0 Hour Remastered: the upgrade-parts table (docs\plans\MODELS_AND_UPGRADES.md sections 3-4).
**
**	Draw-only add-ons: when a unit drawn with `model` has `upgrade`, W3DModelDraw hangs the mesh `addOn` on the
**	model's bone `bone`. Read only by the client draw code (never by logic, never an INI, nothing saved). The art is
**	made by tools\w3d\addons_art.py and mounted from GameData\RemasterModels\*.hdbig (art\w3d\zhr_*.w3d only) when
**	RemasterUpgradeParts = On.
**
**	Name rules: every add-on is named ZHR_<something>, so it can never match a bone or part name the INIs or the
**	draw code look for (FIRE, MUZZLE, MUZZLEFX, TURRET, BARREL, HEADLIGHT, HOUSECOLOR, TREAD, WHEEL, ... with or
**	without 01-99). Keep names under 16 characters (W3D name length).
*/

#pragma once

struct W3DRemasterAddOn
{
	const char* model;			///< W3D model name of a condition state (case-insensitive), e.g. NVGattTank or its damaged NVGattTank_D
	const char* upgrade;		///< upgrade template name, e.g. Upgrade_ChinaChainGuns
	const char* addOn;			///< add-on mesh name = file art\w3d\<addOn>.w3d
	const char* bone;				///< existing bone of `model` the add-on hangs on (never a new bone)
};

static const W3DRemasterAddOn s_remasterAddOns[] =
{
	// China: Chain Guns - ammo can with a brass belt on the Gattling Tank's turret
	{ "NVGattTank",		"Upgrade_ChinaChainGuns",	"ZHR_GATAMMO",	"TURRET01" },
	{ "NVGattTank_D",	"Upgrade_ChinaChainGuns",	"ZHR_GATAMMO",	"TURRET01" },
};

static const int s_remasterAddOnCount = sizeof(s_remasterAddOns) / sizeof(s_remasterAddOns[0]);
