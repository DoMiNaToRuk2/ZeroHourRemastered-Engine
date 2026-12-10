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
**
**	More rows (infantry gear, building parts, per-faction files) come from remasterddons\*.txt files, format and
**	options (need=/not= model-condition flags, hide= dead/build/rubble/sold/contained) in W3DRemasterAddOnTable.h.
**	The rows below keep their old behaviour (never hidden by state).
*/

#pragma once

struct W3DRemasterAddOn
{
	const char* model;			///< W3D model name of a condition state (case-insensitive), e.g. NVGattTank or its damaged NVGattTank_D
	const char* upgrade;		///< upgrade template name, e.g. Upgrade_ChinaChainGuns
	const char* addOn;			///< add-on mesh name = file art\w3d\<addOn>.w3d
	const char* bone;				///< existing bone of `model` the add-on hangs on (never a new bone)
	const char* whenShown;	///< nullptr, or a part of `model` that must be visible (e.g. the Quad Cannon's crate-tier turret TURRETUP01)
};

static const W3DRemasterAddOn s_remasterAddOns[] =
{
	// China: Chain Guns - ammo can with a brass belt on the Gattling Tank's turret
	{ "NVGattTank",		"Upgrade_ChinaChainGuns",	"ZHR_GATAMMO",	"TURRET01",	nullptr },
	{ "NVGattTank_D",	"Upgrade_ChinaChainGuns",	"ZHR_GATAMMO",	"TURRET01",	nullptr },
	// China: Uranium Shells - a rack of shells with yellow-green noses on the turret rear (Battlemaster, Overlord)
	{ "NVBtMstr",			"Upgrade_ChinaUraniumShells",	"ZHR_BMURAN",		"TURRET01",	nullptr },
	{ "NVBtMstr_D",		"Upgrade_ChinaUraniumShells",	"ZHR_BMURAND",	"TURRET01",	nullptr },
	{ "NVOvrlrd",			"Upgrade_ChinaUraniumShells",	"ZHR_OLURAN",		"TURRET01",	nullptr },
	{ "NVOvrlrd_d",		"Upgrade_ChinaUraniumShells",	"ZHR_OLURAND",	"TURRET01",	nullptr },
	// China Tank General: AutoLoader - a loader box with a hazard plate and a feed chute on the Battlemaster's turret
	{ "NVBtMstr",			"Tank_Upgrade_ChinaTankAutoLoader",	"ZHR_BMLOAD",		"TURRET01",	nullptr },
	{ "NVBtMstr_D",		"Tank_Upgrade_ChinaTankAutoLoader",	"ZHR_BMLOADD",	"TURRET01",	nullptr },
	// USA: Composite Armor - bolted applique skirt tiles over both treads (Crusader, Paladin, Microwave Tank)
	{ "AVLeopard",		"Upgrade_AmericaCompositeArmor",	"ZHR_CRCOMP",	"CHASSIS",	nullptr },
	{ "AVLeopard_D",	"Upgrade_AmericaCompositeArmor",	"ZHR_CRCOMP",	"CHASSIS",	nullptr },
	{ "AVPaladin",		"Upgrade_AmericaCompositeArmor",	"ZHR_PLCOMP",	"CHASSIS",	nullptr },
	{ "AVPaladin_D",	"Upgrade_AmericaCompositeArmor",	"ZHR_PLCOMP",	"CHASSIS",	nullptr },
	{ "AVTHUNDRBLT",	"Upgrade_AmericaCompositeArmor",	"ZHR_MWCOMP",	"BOX01",		nullptr },
	{ "AVTHUNDRBLT_D",	"Upgrade_AmericaCompositeArmor",	"ZHR_MWCOMPD",	"CHASSIS",	nullptr },
	// GLA: Anthrax Beta - two purple anthrax canisters strapped at the front of the Toxin Tractor's tank
	{ "UVToxinTrk",		"Upgrade_GLAAnthraxBeta",	"ZHR_TXBETA",	"CHASSIS",	nullptr },
	{ "UVToxinTrk_D",	"Upgrade_GLAAnthraxBeta",	"ZHR_TXBETA",	"CHASSIS",	nullptr },
	// USA: Supply Lines - supply crates strapped along both lower flanks of the Chinook
	{ "AVChinook",		"Upgrade_AmericaSupplyLines",	"ZHR_CHCRATE",	"CHASSIS",	nullptr },
	{ "AVChinook_D",	"Upgrade_AmericaSupplyLines",	"ZHR_CHCRATE",	"CHASSIS",	nullptr },
	// USA: Advanced Training - a dark plate with three gold chevrons bolted on the roof (Crusader, Paladin, Tomahawk)
	{ "AVLeopard",		"Upgrade_AmericaAdvancedTraining",	"ZHR_CRCHEV",	"TURRET",		nullptr },
	{ "AVLeopard_D",	"Upgrade_AmericaAdvancedTraining",	"ZHR_CRCHEV",	"TURRET",		nullptr },
	{ "AVPaladin",		"Upgrade_AmericaAdvancedTraining",	"ZHR_PLCHEV",	"TURRET01",	nullptr },
	{ "AVPaladin_D",	"Upgrade_AmericaAdvancedTraining",	"ZHR_PLCHEV",	"TURRET01",	nullptr },
	{ "AVTomahawk",		"Upgrade_AmericaAdvancedTraining",	"ZHR_TMCHEV",	"CHASSIS",	nullptr },
	{ "AVTomahawk_D",	"Upgrade_AmericaAdvancedTraining",	"ZHR_TMCHEV",	"CHASSIS",	nullptr },
	// GLA: AP Bullets - an ammo box with red-tipped belts on the Quad Cannon turret rear; one part per turret tier
	// (the crate upgrades swap TURRET for TURRETUP01 / TURRETUP02), shown only with its tier
	{ "UVQuadCann",		"Upgrade_GLAAPBullets",	"ZHR_QCAP0",		"TURRET",		"TURRET" },
	{ "UVQuadCann_D",	"Upgrade_GLAAPBullets",	"ZHR_QCAP0D",	"TURRET",		"TURRET" },
	{ "UVQuadCann",		"Upgrade_GLAAPBullets",	"ZHR_QCAP1",		"TURRETUP01",	"TURRETUP01" },
	{ "UVQuadCann_D",	"Upgrade_GLAAPBullets",	"ZHR_QCAP1D",	"TURRETUP01",	"TURRETUP01" },
	{ "UVQuadCann",		"Upgrade_GLAAPBullets",	"ZHR_QCAP2",		"TURRETUP02",	"TURRETUP02" },
	{ "UVQuadCann_D",	"Upgrade_GLAAPBullets",	"ZHR_QCAP2D",	"TURRETUP02",	"TURRETUP02" },

	// ---- batch 2 ----
	// China: Nuclear Tanks - a yellow radiation-trefoil plate on each side of the turret
	{ "NVBtMstr",			"Upgrade_ChinaNuclearTanks",	"ZHR_BMNUKE",		"TURRET01",	nullptr },
	{ "NVBtMstr_D",		"Upgrade_ChinaNuclearTanks",	"ZHR_BMNUKED",	"TURRET01",	nullptr },
	{ "NVBtMstrNG",		"Upgrade_ChinaNuclearTanks",	"ZHR_NGNUKE",		"TURRET01",	nullptr },
	{ "NVOvrlrd",			"Upgrade_ChinaNuclearTanks",	"ZHR_OLNUKE",		"TURRET01",	nullptr },
	{ "NVOvrlrd_d",		"Upgrade_ChinaNuclearTanks",	"ZHR_OLNUKED",	"TURRET01",	nullptr },
	// China: Black Napalm - black fuel cylinders with an orange band (Dragon: rear fenders; Inferno: front deck)
	{ "NVDragon",			"Upgrade_ChinaBlackNapalm",	"ZHR_DRNAPALM",		"CHASSIS",	nullptr },
	{ "NVDragon_D",		"Upgrade_ChinaBlackNapalm",	"ZHR_DRNAPALMD",	"CHASSIS",	nullptr },
	{ "NVInferno",		"Upgrade_ChinaBlackNapalm",	"ZHR_INNAPALM",		"CHASSIS",	nullptr },
	{ "NVInferno_D",	"Upgrade_ChinaBlackNapalm",	"ZHR_INNAPALM",		"CHASSIS",	nullptr },
	// GLA: Junk Repair - a spare tyre lashed on the rear deck and a red toolbox (Scorpion, Marauder)
	{ "UVLiteTank",		"Upgrade_GLAJunkRepair",	"ZHR_SCJUNK",	"CHASSIS",	nullptr },
	{ "UVLiteTank_D",	"Upgrade_GLAJunkRepair",	"ZHR_SCJUNK",	"CHASSIS",	nullptr },
	{ "UVMarauder",		"Upgrade_GLAJunkRepair",	"ZHR_MAJUNK",	"CHASSIS",	nullptr },
	{ "UVMarauder_D",	"Upgrade_GLAJunkRepair",	"ZHR_MAJUNK",	"CHASSIS",	nullptr },
	// USA: Countermeasures - a flare dispenser (red-capped tubes) on each flank of the Comanche
	{ "AVComanche",		"Upgrade_AmericaCountermeasures",	"ZHR_COFLARE",	"CHASSIS",	nullptr },
	{ "AVComanche_D",	"Upgrade_AmericaCountermeasures",	"ZHR_COFLARE",	"CHASSIS",	nullptr },
	// USA: Drone Armor - bolted armour plates (Battle Drone: four cheek plates; Scout / Hellfire Drone: roof plate)
	{ "AVBATTLEDR",		"Upgrade_AmericaDroneArmor",	"ZHR_BDARMOR",	"CHASSIS",	nullptr },
	{ "AVBATTLEDR_D",	"Upgrade_AmericaDroneArmor",	"ZHR_BDARMOR",	"CHASSIS",	nullptr },
	{ "AVScoutDr",		"Upgrade_AmericaDroneArmor",	"ZHR_SDARMOR",	"CHASSIS",	nullptr },
	{ "AVHellDrone",	"Upgrade_AmericaDroneArmor",	"ZHR_HDARMOR",	"CHASSIS",	nullptr },
	// China: Subliminal Messaging - a second ring of four loudspeaker horns on the Speaker Tower mast
	// (intact tower only; the damaged model NBPTower_D is a broken, shorter mast)
	{ "NBPTower",			"Upgrade_ChinaSubliminalMessaging",	"ZHR_SPKHORN",	"NBPTOWER",	nullptr },
	// ---- iteration 4: leftovers ----
	// GLA: AP Bullets on the Technical - two olive ammo boxes on the bed beside the gunner and a red-tipped belt
	// (three random bodies; the gunner is a second draw module, the parts hang on the body's CHASSIS)
	{ "UVTechTrck",		"Upgrade_GLAAPBullets",	"ZHR_TTAP",		"CHASSIS",	nullptr },
	{ "UVTechTrck_d",	"Upgrade_GLAAPBullets",	"ZHR_TTAPD",		"CHASSIS",	nullptr },
	{ "UVTechVan",		"Upgrade_GLAAPBullets",	"ZHR_TVAP",		"CHASSIS",	nullptr },
	{ "UVTechVan_d",	"Upgrade_GLAAPBullets",	"ZHR_TVAPD",		"CHASSIS",	nullptr },
	{ "UVTechJeep",		"Upgrade_GLAAPBullets",	"ZHR_TJAP",		"CHASSIS",	nullptr },
	{ "UVTechJeep_d",	"Upgrade_GLAAPBullets",	"ZHR_TJAPD",		"CHASSIS",	nullptr },
	// USA: Advanced Training chevrons on the Humvee hood and the Avenger turret roof
	{ "AVHUMMER",			"Upgrade_AmericaAdvancedTraining",	"ZHR_HMCHEV",		"CHASSIS",	nullptr },
	{ "AVHUMMER_D",		"Upgrade_AmericaAdvancedTraining",	"ZHR_HMCHEVD",	"CHASSIS",	nullptr },
	{ "AVAVNGER",			"Upgrade_AmericaAdvancedTraining",	"ZHR_AVCHEV",		"TURRET01",	nullptr },
	{ "AVAVNGER_D",		"Upgrade_AmericaAdvancedTraining",	"ZHR_AVCHEVD",	"TURRET01",	nullptr },
	// USA: Countermeasures on the Air Force General's Comanche (own model)
	{ "AVComancheAG",		"Upgrade_AmericaCountermeasures",	"ZHR_COFLAREAG",	"CHASSIS",	nullptr },
	{ "AVComancheAG_D",	"Upgrade_AmericaCountermeasures",	"ZHR_COFLAREAG",	"CHASSIS",	nullptr },
};

static const int s_remasterAddOnCount = sizeof(s_remasterAddOns) / sizeof(s_remasterAddOns[0]);
