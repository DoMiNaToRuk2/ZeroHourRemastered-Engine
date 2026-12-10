// 0 Hour Remastered - tank death effects: W3DTankDraw models to SKIP (tools\w3d\tankdeath_art.py codeh). Generated.
// Read-only INI survey of every W3DTankDraw / W3DOverlordTankDraw / W3DTankTruckDraw module: these models are
// drawn by a tank draw module but are not ground tanks (drones flying over their vehicle, campaign ships,
// cut-scene props). Draw-only use: compare the dying render object's name, skip the effect if it matches.
static const char* const s_remasterTankDeathSkipModels[] = {
	"AVGUARDDR", // Guardian Drone (flies over its vehicle)
	"AVREPAIRDR", // Repair Drone (flies over its vehicle)
	"AVBATTLESH", // Battleship (campaign only, sits on water)
	"AVBATTLESH_D", // Battleship damaged (campaign only)
	"AVBATTLESH_D1", // Battleship wreck (campaign only)
	"AVBATTSHIP", // Battleship real (campaign only)
	"AVBATTSHIP_D", // Battleship real damaged (campaign only)
	"AVBATTSHIP_D1", // Battleship real wreck (campaign only)
	"CINE_BTTLMSTR", // cinematic Battlemaster (cut-scene only)
};
static const int s_remasterTankDeathSkipCount = (int)(sizeof(s_remasterTankDeathSkipModels) / sizeof(s_remasterTankDeathSkipModels[0]));
