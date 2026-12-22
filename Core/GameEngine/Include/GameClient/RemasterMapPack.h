#pragma once
// Zero Hour Remastered: the maps that come with the game (CLIENT ONLY, start-up).
//   <exe folder>\RemasterMaps\Maps.hdbig   community maps (a .big under our own extension, tools\maps\make_map_pack.py)
// Every map the player does not have yet is copied once into UserData\Maps, where custom maps belong (LAN and online name a
// custom map by that folder). A map the player deletes stays deleted: UserData\Maps\ZHR_MapPack.txt lists what was given.
// The fly-around map is made here from the player's own menu background map (EA's file, which we do not hand out).

#define REMASTER_FLY_MAP_NAME "Shellmap Fly Around"

/// Call once, before the map cache is built.
void RemasterMapPack_Install();
