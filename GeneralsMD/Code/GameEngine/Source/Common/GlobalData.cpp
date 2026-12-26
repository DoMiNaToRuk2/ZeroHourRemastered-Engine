/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: GlobalData.cpp ///////////////////////////////////////////////////////////////////////////
// The GameLogicData object
// Author: trolfs, Michael Booth, Colin Day, April 2001
///////////////////////////////////////////////////////////////////////////////////////////////////

//#pragma once

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#ifdef _UNIX
#include <filesystem>
#include <stdlib.h>
#endif

#include "WW3D2/ww3d.h"
#include "WW3D2/texturefilter.h"

#include "Common/GlobalData.h"

#define DEFINE_TERRAIN_LOD_NAMES
#define DEFINE_TIME_OF_DAY_NAMES
#define DEFINE_WEATHER_NAMES
#define DEFINE_BODYDAMAGETYPE_NAMES
#define DEFINE_PANNING_NAMES

#include "Common/AddonCompat.h"
#include "Common/crc.h"
#include "Common/file.h"
#include "Common/FileSystem.h"
#include "Common/GameAudio.h"
#include "Common/INI.h"
#include "Common/Registry.h"
#include "Common/OptionPreferences.h"
#include "Common/RemasterComfort.h"	// 0 Hour Remastered: skip intro, master volume
#include "Common/version.h"

#include "GameLogic/AI.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/Module/BodyModule.h"

#include "GameClient/Color.h"
#include "GameClient/Display.h"
#include "GameClient/MapLighting.h"
#include "GameClient/TerrainVisual.h"
#include "GameClient/RemasterBattleScars.h"
#include "GameClient/RemasterCamera.h"
#include "Common/RemasterRules.h"
#include "GameClient/RemasterSharpHUD.h"	// Zero Hour Remastered: sharp interface switch and marker size (drawing only)
#include "GameClient/RemasterCameraShake.h"

#include "GameNetwork/FirewallHelper.h"
#if defined(GENONLINE)
#include "GameNetwork/GenOnline/GenOnlineInit.h"
#endif

// PUBLIC DATA ////////////////////////////////////////////////////////////////////////////////////
GlobalData* TheWritableGlobalData = nullptr;				///< The global data singleton

//-------------------------------------------------------------------------------------------------
GlobalData* GlobalData::m_theOriginal = nullptr;

#if defined(GENONLINE) && defined(_WIN32)
// GenOnline @fix bobtista 03/12/2026 The code page conversion serves only the Windows user data path.
#ifndef WC_NO_BEST_FIT_CHARS
#define WC_NO_BEST_FIT_CHARS 0x00000400
#endif

//-------------------------------------------------------------------------------------------------
// Converts to the process code page that every char* file API uses; fails instead of mangling characters it can't represent
static Bool wideToProcessCodePage(const wchar_t* widePath, AsciiString& out)
{
	const Bool isUtf8 = GetACP() == CP_UTF8;
	const UINT codePage = isUtf8 ? CP_UTF8 : CP_ACP;
	const DWORD flags = isUtf8 ? 0 : WC_NO_BEST_FIT_CHARS;
	BOOL usedDefaultChar = FALSE;
	BOOL* pUsedDefaultChar = isUtf8 ? nullptr : &usedDefaultChar;

	const int len = WideCharToMultiByte(codePage, flags, widePath, -1, nullptr, 0, nullptr, pUsedDefaultChar);
	if (len <= 0 || usedDefaultChar)
		return FALSE;

	char* buffer = new char[len];
	const int written = WideCharToMultiByte(codePage, flags, widePath, -1, buffer, len, nullptr, pUsedDefaultChar);
	if (written > 0 && !usedDefaultChar)
		out = buffer;
	delete[] buffer;
	return written > 0 && !usedDefaultChar;
}

//-------------------------------------------------------------------------------------------------
// Narrow form of a wide path; falls back to the ASCII 8.3 short path when the code page can't hold it (pre UTF-8 Windows)
static AsciiString widePathToFileApiPath(const wchar_t* widePath)
{
	AsciiString path;
	if (wideToProcessCodePage(widePath, path))
		return path;

	wchar_t shortPath[_MAX_PATH + 1];
	const DWORD shortLen = GetShortPathNameW(widePath, shortPath, _MAX_PATH + 1);
	if (shortLen > 0 && shortLen <= _MAX_PATH && wideToProcessCodePage(shortPath, path))
		return path;

	DEBUG_LOG(("Documents path can't be represented in code page %u and has no short name", GetACP()));
	return AsciiString::TheEmptyString;
}

#endif
///////////////////////////////////////////////////////////////////////////////////////////////////
// PRIVATE DATA ///////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////
/*static*/ const FieldParse GlobalData::s_GlobalDataFieldParseTable[] =
{
	{ "Windowed",									INI::parseBool,				nullptr,			offsetof( GlobalData, m_windowed ) },
	{ "XResolution",							INI::parseInt,				nullptr,			offsetof( GlobalData, m_xResolution ) },
	{ "YResolution",							INI::parseInt,				nullptr,			offsetof( GlobalData, m_yResolution ) },
	{ "MapName",									INI::parseAsciiString,nullptr,			offsetof( GlobalData, m_mapName ) },
	{ "MoveHintName",							INI::parseAsciiString,nullptr,			offsetof( GlobalData, m_moveHintName ) },
	{ "UseTrees",									INI::parseBool,				nullptr,			offsetof( GlobalData, m_useTrees ) },
	{ "UseFPSLimit",							INI::parseBool,				nullptr,			offsetof( GlobalData, m_useFpsLimit ) },
	{ "DumpAssetUsage",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_dumpAssetUsage ) },
	{ "FramesPerSecondLimit",			INI::parseInt,				nullptr,			offsetof( GlobalData, m_framesPerSecondLimit ) },
	{ "ChipsetType",							INI::parseInt,				nullptr,			offsetof( GlobalData, m_chipSetType ) },
	{ "MaxShellScreens",					INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxShellScreens ) },
	{ "UseCloudMap",							INI::parseBool,				nullptr,			offsetof( GlobalData, m_useCloudMap ) },
	{ "UseLightMap",							INI::parseBool,				nullptr,			offsetof( GlobalData, m_useLightMap ) },
	{ "BilinearTerrainTex",				INI::parseBool,				nullptr,			offsetof( GlobalData, m_bilinearTerrainTex ) },
	{ "TrilinearTerrainTex",			INI::parseBool,				nullptr,			offsetof( GlobalData, m_trilinearTerrainTex ) },
	{ "MultiPassTerrain",					INI::parseBool,				nullptr,			offsetof( GlobalData, m_multiPassTerrain ) },
	{ "AdjustCliffTextures",			INI::parseBool,				nullptr,			offsetof( GlobalData, m_adjustCliffTextures ) },
	{ "Use3WayTerrainBlends",			INI::parseInt,				nullptr,			offsetof( GlobalData, m_use3WayTerrainBlends ) },
	{ "StretchTerrain",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_stretchTerrain ) },
	{ "UseHalfHeightMap",					INI::parseBool,				nullptr,			offsetof( GlobalData, m_useHalfHeightMap ) },
	{ "UserDataLeafName",					INI::parseQuotedAsciiString,	nullptr,			offsetof( GlobalData, m_userDataLeafName ) },


	{ "DrawEntireTerrain",					INI::parseBool,				nullptr,			offsetof( GlobalData, m_drawEntireTerrain ) },
	{ "TerrainLOD",									INI::parseIndexList,	TerrainLODNames,	offsetof( GlobalData, m_terrainLOD ) },
	{ "TerrainLODTargetTimeMS",			INI::parseInt,				nullptr,			offsetof( GlobalData, m_terrainLODTargetTimeMS ) },
	{ "RightMouseAlwaysScrolls",		INI::parseBool,				nullptr,			offsetof( GlobalData, m_rightMouseAlwaysScrolls ) },
	{ "UseWaterPlane",							INI::parseBool,				nullptr,			offsetof( GlobalData, m_useWaterPlane ) },
	{ "UseCloudPlane",							INI::parseBool,				nullptr,			offsetof( GlobalData, m_useCloudPlane ) },
	{ "DownwindAngle",							INI::parseReal,				nullptr,			offsetof( GlobalData, m_downwindAngle ) },
	{ "UseShadowVolumes",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_useShadowVolumes ) },
	{ "UseShadowDecals",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_useShadowDecals ) },
	{ "TextureReductionFactor",			INI::parseInt,				nullptr,			offsetof( GlobalData, m_textureReductionFactor ) },
	{ "UseBehindBuildingMarker",		INI::parseBool,				nullptr,			offsetof( GlobalData, m_enableBehindBuildingMarkers ) },
	{ "WaterPositionX",							INI::parseReal,				nullptr,			offsetof( GlobalData, m_waterPositionX ) },
	{ "WaterPositionY",							INI::parseReal,				nullptr,			offsetof( GlobalData, m_waterPositionY ) },
	{ "WaterPositionZ",							INI::parseReal,				nullptr,			offsetof( GlobalData, m_waterPositionZ ) },
	{ "WaterExtentX",								INI::parseReal,				nullptr,			offsetof( GlobalData, m_waterExtentX ) },
	{ "WaterExtentY",								INI::parseReal,				nullptr,			offsetof( GlobalData, m_waterExtentY ) },
	{ "WaterType",									INI::parseInt,				nullptr,			offsetof( GlobalData, m_waterType ) },
	{ "FeatherWater",						  	INI::parseInt,				nullptr,			offsetof( GlobalData, m_featherWater ) },
	{ "ShowSoftWaterEdge",					INI::parseBool,				nullptr,			offsetof( GlobalData, m_showSoftWaterEdge ) },

	// nasty ick, we need to save this data with a map and not hard code INI values
	{ "VertexWaterAvailableMaps1",		INI::parseAsciiString,	nullptr,		offsetof( GlobalData, m_vertexWaterAvailableMaps[ 0 ] ) },
	{ "VertexWaterHeightClampLow1",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampLow[ 0 ] ) },
	{ "VertexWaterHeightClampHi1",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampHi[ 0 ] ) },
	{ "VertexWaterAngle1",						INI::parseAngleReal,		nullptr,		offsetof( GlobalData, m_vertexWaterAngle[ 0 ] ) },
	{ "VertexWaterXPosition1",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterXPosition[ 0 ] ) },
	{ "VertexWaterYPosition1",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterYPosition[ 0 ] ) },
	{ "VertexWaterZPosition1",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterZPosition[ 0 ] ) },
	{ "VertexWaterXGridCells1",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterXGridCells[ 0 ] ) },
	{ "VertexWaterYGridCells1",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterYGridCells[ 0 ] ) },
	{ "VertexWaterGridSize1",					INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterGridSize[ 0 ] ) },
	{ "VertexWaterAttenuationA1",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationA[ 0 ] ) },
	{ "VertexWaterAttenuationB1",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationB[ 0 ] ) },
	{ "VertexWaterAttenuationC1",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationC[ 0 ] ) },
	{ "VertexWaterAttenuationRange1",	INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationRange[ 0 ] ) },

	// nasty ick, we need to save this data with a map and not hard code INI values
	{ "VertexWaterAvailableMaps2",		INI::parseAsciiString,	nullptr,		offsetof( GlobalData, m_vertexWaterAvailableMaps[ 1 ] ) },
	{ "VertexWaterHeightClampLow2",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampLow[ 1 ] ) },
	{ "VertexWaterHeightClampHi2",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampHi[ 1 ] ) },
	{ "VertexWaterAngle2",						INI::parseAngleReal,		nullptr,		offsetof( GlobalData, m_vertexWaterAngle[ 1 ] ) },
	{ "VertexWaterXPosition2",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterXPosition[ 1 ] ) },
	{ "VertexWaterYPosition2",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterYPosition[ 1 ] ) },
	{ "VertexWaterZPosition2",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterZPosition[ 1 ] ) },
	{ "VertexWaterXGridCells2",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterXGridCells[ 1 ] ) },
	{ "VertexWaterYGridCells2",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterYGridCells[ 1 ] ) },
	{ "VertexWaterGridSize2",					INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterGridSize[ 1 ] ) },
	{ "VertexWaterAttenuationA2",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationA[ 1 ] ) },
	{ "VertexWaterAttenuationB2",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationB[ 1 ] ) },
	{ "VertexWaterAttenuationC2",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationC[ 1 ] ) },
	{ "VertexWaterAttenuationRange2",	INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationRange[ 1 ] ) },

	// nasty ick, we need to save this data with a map and not hard code INI values
	{ "VertexWaterAvailableMaps3",		INI::parseAsciiString,	nullptr,		offsetof( GlobalData, m_vertexWaterAvailableMaps[ 2 ] ) },
	{ "VertexWaterHeightClampLow3",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampLow[ 2 ] ) },
	{ "VertexWaterHeightClampHi3",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampHi[ 2 ] ) },
	{ "VertexWaterAngle3",						INI::parseAngleReal,		nullptr,		offsetof( GlobalData, m_vertexWaterAngle[ 2 ] ) },
	{ "VertexWaterXPosition3",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterXPosition[ 2 ] ) },
	{ "VertexWaterYPosition3",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterYPosition[ 2 ] ) },
	{ "VertexWaterZPosition3",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterZPosition[ 2 ] ) },
	{ "VertexWaterXGridCells3",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterXGridCells[ 2 ] ) },
	{ "VertexWaterYGridCells3",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterYGridCells[ 2 ] ) },
	{ "VertexWaterGridSize3",					INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterGridSize[ 2 ] ) },
	{ "VertexWaterAttenuationA3",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationA[ 2 ] ) },
	{ "VertexWaterAttenuationB3",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationB[ 2 ] ) },
	{ "VertexWaterAttenuationC3",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationC[ 2 ] ) },
	{ "VertexWaterAttenuationRange3",	INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationRange[ 2 ] ) },

	// nasty ick, we need to save this data with a map and not hard code INI values
	{ "VertexWaterAvailableMaps4",		INI::parseAsciiString,	nullptr,		offsetof( GlobalData, m_vertexWaterAvailableMaps[ 3 ] ) },
	{ "VertexWaterHeightClampLow4",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampLow[ 3 ] ) },
	{ "VertexWaterHeightClampHi4",		INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterHeightClampHi[ 3 ] ) },
	{ "VertexWaterAngle4",						INI::parseAngleReal,		nullptr,		offsetof( GlobalData, m_vertexWaterAngle[ 3 ] ) },
	{ "VertexWaterXPosition4",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterXPosition[ 3 ] ) },
	{ "VertexWaterYPosition4",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterYPosition[ 3 ] ) },
	{ "VertexWaterZPosition4",				INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterZPosition[ 3 ] ) },
	{ "VertexWaterXGridCells4",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterXGridCells[ 3 ] ) },
	{ "VertexWaterYGridCells4",				INI::parseInt,					nullptr,		offsetof( GlobalData, m_vertexWaterYGridCells[ 3 ] ) },
	{ "VertexWaterGridSize4",					INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterGridSize[ 3 ] ) },
	{ "VertexWaterAttenuationA4",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationA[ 3 ] ) },
	{ "VertexWaterAttenuationB4",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationB[ 3 ] ) },
	{ "VertexWaterAttenuationC4",			INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationC[ 3 ] ) },
	{ "VertexWaterAttenuationRange4",	INI::parseReal,					nullptr,		offsetof( GlobalData, m_vertexWaterAttenuationRange[ 3 ] ) },

	{ "SkyBoxPositionZ",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_skyBoxPositionZ ) },
	{ "SkyBoxScale",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_skyBoxScale ) },
	{ "DrawSkyBox",				INI::parseBool,				nullptr,			offsetof( GlobalData, m_drawSkyBox ) },
	{ "ViewportHeightScale", INI::parseReal, nullptr, offsetof( GlobalData, m_viewportHeightScale ) },
	{ "CameraPitch",								INI::parseReal,				nullptr,			offsetof( GlobalData, m_cameraPitch ) },
	{ "CameraYaw",									INI::parseReal,				nullptr,			offsetof( GlobalData, m_cameraYaw ) },
#if PRESERVE_RETAIL_SCRIPTED_CAMERA
	{ "CameraHeight",								INI::parseReal,				nullptr,			offsetof( GlobalData, m_cameraHeight ) },
#endif
	{ "MaxCameraHeight",						INI::parseReal,				nullptr,			offsetof( GlobalData, m_maxCameraHeight ) },
	{ "MinCameraHeight",						INI::parseReal,				nullptr,			offsetof( GlobalData, m_minCameraHeight ) },
	{ "TerrainHeightAtEdgeOfMap",					INI::parseReal,				nullptr,			offsetof( GlobalData, m_terrainHeightAtEdgeOfMap ) },
	{ "UnitDamagedThreshold",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_unitDamagedThresh ) },
	{ "UnitReallyDamagedThreshold",	INI::parseReal,				nullptr,			offsetof( GlobalData, m_unitReallyDamagedThresh ) },
	{ "GroundStiffness",					INI::parseReal,				nullptr,				offsetof( GlobalData, m_groundStiffness ) },
	{ "StructureStiffness",					INI::parseReal,				nullptr,				offsetof( GlobalData, m_structureStiffness ) },
	{ "Gravity",									INI::parseAccelerationReal,				nullptr,				offsetof( GlobalData, m_gravity ) },
	{ "StealthFriendlyOpacity",		INI::parsePercentToReal,				nullptr,				offsetof( GlobalData, m_stealthFriendlyOpacity ) },
	{ "DefaultOcclusionDelay",				INI::parseDurationUnsignedInt,				nullptr,			offsetof( GlobalData, m_defaultOcclusionDelay ) },

	{ "PartitionCellSize",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_partitionCellSize ) },

	{ "AmmoPipScaleFactor",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_ammoPipScaleFactor ) },
	{ "ContainerPipScaleFactor",	INI::parseReal,				nullptr,			offsetof( GlobalData, m_containerPipScaleFactor ) },
	{ "AmmoPipWorldOffset",						INI::parseCoord3D,				nullptr,			offsetof( GlobalData, m_ammoPipWorldOffset ) },
	{ "ContainerPipWorldOffset",				INI::parseCoord3D,				nullptr,			offsetof( GlobalData, m_containerPipWorldOffset ) },
	{ "AmmoPipScreenOffset",						INI::parseCoord2D,				nullptr,			offsetof( GlobalData, m_ammoPipScreenOffset ) },
	{ "ContainerPipScreenOffset",				INI::parseCoord2D,				nullptr,			offsetof( GlobalData, m_containerPipScreenOffset ) },

	{ "HistoricDamageLimit",				INI::parseDurationUnsignedInt,				nullptr,			offsetof( GlobalData, m_historicDamageLimit ) },

	{ "MaxTerrainTracks",					INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxTerrainTracks ) },
	{ "TimeOfDay",								INI::parseIndexList,	TimeOfDayNames,			offsetof( GlobalData, m_timeOfDay ) },
	{ "Weather",									INI::parseIndexList,	WeatherNames,			offsetof( GlobalData, m_weather ) },
	{ "MakeTrackMarks",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_makeTrackMarks ) },
	{ "HideGarrisonFlags",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_hideGarrisonFlags ) },
	{ "ForceModelsToFollowTimeOfDay",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_forceModelsToFollowTimeOfDay ) },
	{ "ForceModelsToFollowWeather",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_forceModelsToFollowWeather ) },

	{ "LevelGainAnimationName",		INI::parseAsciiString,	nullptr,	offsetof( GlobalData, m_levelGainAnimationName ) },
	{ "LevelGainAnimationTime",		INI::parseReal,					nullptr, offsetof( GlobalData, m_levelGainAnimationDisplayTimeInSeconds ) },
	{ "LevelGainAnimationZRise",	INI::parseReal,					nullptr, offsetof( GlobalData, m_levelGainAnimationZRisePerSecond ) },

	{ "GetHealedAnimationName",		INI::parseAsciiString,	nullptr,	offsetof( GlobalData, m_getHealedAnimationName ) },
	{ "GetHealedAnimationTime",		INI::parseReal,					nullptr, offsetof( GlobalData, m_getHealedAnimationDisplayTimeInSeconds ) },
	{ "GetHealedAnimationZRise",	INI::parseReal,					nullptr, offsetof( GlobalData, m_getHealedAnimationZRisePerSecond ) },

	{ "TerrainLightingMorningAmbient",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][0].ambient ) },
	{ "TerrainLightingMorningDiffuse",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][0].diffuse ) },
	{ "TerrainLightingMorningLightPos",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][0].lightPos ) },
	{ "TerrainLightingAfternoonAmbient",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][0].ambient ) },
	{ "TerrainLightingAfternoonDiffuse",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][0].diffuse ) },
	{ "TerrainLightingAfternoonLightPos",	INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][0].lightPos ) },
	{ "TerrainLightingEveningAmbient",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][0].ambient ) },
	{ "TerrainLightingEveningDiffuse",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][0].diffuse ) },
	{ "TerrainLightingEveningLightPos",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][0].lightPos ) },
	{ "TerrainLightingNightAmbient",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][0].ambient ) },
	{ "TerrainLightingNightDiffuse",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][0].diffuse ) },
	{ "TerrainLightingNightLightPos",			INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][0].lightPos ) },

	{ "TerrainObjectsLightingMorningAmbient",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][0].ambient ) },
	{ "TerrainObjectsLightingMorningDiffuse",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][0].diffuse ) },
	{ "TerrainObjectsLightingMorningLightPos",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][0].lightPos ) },
	{ "TerrainObjectsLightingAfternoonAmbient",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][0].ambient ) },
	{ "TerrainObjectsLightingAfternoonDiffuse",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][0].diffuse ) },
	{ "TerrainObjectsLightingAfternoonLightPos",	INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][0].lightPos ) },
	{ "TerrainObjectsLightingEveningAmbient",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][0].ambient ) },
	{ "TerrainObjectsLightingEveningDiffuse",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][0].diffuse ) },
	{ "TerrainObjectsLightingEveningLightPos",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][0].lightPos ) },
	{ "TerrainObjectsLightingNightAmbient",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][0].ambient ) },
	{ "TerrainObjectsLightingNightDiffuse",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][0].diffuse ) },
	{ "TerrainObjectsLightingNightLightPos",			INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][0].lightPos ) },

	//Secondary global light
	{ "TerrainLightingMorningAmbient2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][1].ambient ) },
	{ "TerrainLightingMorningDiffuse2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][1].diffuse ) },
	{ "TerrainLightingMorningLightPos2",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][1].lightPos ) },
	{ "TerrainLightingAfternoonAmbient2",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][1].ambient ) },
	{ "TerrainLightingAfternoonDiffuse2",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][1].diffuse ) },
	{ "TerrainLightingAfternoonLightPos2",	INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][1].lightPos ) },
	{ "TerrainLightingEveningAmbient2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][1].ambient ) },
	{ "TerrainLightingEveningDiffuse2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][1].diffuse ) },
	{ "TerrainLightingEveningLightPos2",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][1].lightPos ) },
	{ "TerrainLightingNightAmbient2",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][1].ambient ) },
	{ "TerrainLightingNightDiffuse2",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][1].diffuse ) },
	{ "TerrainLightingNightLightPos2",			INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][1].lightPos ) },

	{ "TerrainObjectsLightingMorningAmbient2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][1].ambient ) },
	{ "TerrainObjectsLightingMorningDiffuse2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][1].diffuse ) },
	{ "TerrainObjectsLightingMorningLightPos2",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][1].lightPos ) },
	{ "TerrainObjectsLightingAfternoonAmbient2",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][1].ambient ) },
	{ "TerrainObjectsLightingAfternoonDiffuse2",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][1].diffuse ) },
	{ "TerrainObjectsLightingAfternoonLightPos2",	INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][1].lightPos ) },
	{ "TerrainObjectsLightingEveningAmbient2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][1].ambient ) },
	{ "TerrainObjectsLightingEveningDiffuse2",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][1].diffuse ) },
	{ "TerrainObjectsLightingEveningLightPos2",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][1].lightPos ) },
	{ "TerrainObjectsLightingNightAmbient2",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][1].ambient ) },
	{ "TerrainObjectsLightingNightDiffuse2",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][1].diffuse ) },
	{ "TerrainObjectsLightingNightLightPos2",			INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][1].lightPos ) },

	//Third global light
	{ "TerrainLightingMorningAmbient3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][2].ambient ) },
	{ "TerrainLightingMorningDiffuse3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][2].diffuse ) },
	{ "TerrainLightingMorningLightPos3",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_MORNING ][2].lightPos ) },
	{ "TerrainLightingAfternoonAmbient3",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][2].ambient ) },
	{ "TerrainLightingAfternoonDiffuse3",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][2].diffuse ) },
	{ "TerrainLightingAfternoonLightPos3",	INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_AFTERNOON ][2].lightPos ) },
	{ "TerrainLightingEveningAmbient3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][2].ambient ) },
	{ "TerrainLightingEveningDiffuse3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][2].diffuse ) },
	{ "TerrainLightingEveningLightPos3",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_EVENING ][2].lightPos ) },
	{ "TerrainLightingNightAmbient3",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][2].ambient ) },
	{ "TerrainLightingNightDiffuse3",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][2].diffuse ) },
	{ "TerrainLightingNightLightPos3",			INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainLighting[ TIME_OF_DAY_NIGHT ][2].lightPos ) },

	{ "TerrainObjectsLightingMorningAmbient3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][2].ambient ) },
	{ "TerrainObjectsLightingMorningDiffuse3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][2].diffuse ) },
	{ "TerrainObjectsLightingMorningLightPos3",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_MORNING ][2].lightPos ) },
	{ "TerrainObjectsLightingAfternoonAmbient3",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][2].ambient ) },
	{ "TerrainObjectsLightingAfternoonDiffuse3",		INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][2].diffuse ) },
	{ "TerrainObjectsLightingAfternoonLightPos3",	INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_AFTERNOON ][2].lightPos ) },
	{ "TerrainObjectsLightingEveningAmbient3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][2].ambient ) },
	{ "TerrainObjectsLightingEveningDiffuse3",			INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][2].diffuse ) },
	{ "TerrainObjectsLightingEveningLightPos3",		INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_EVENING ][2].lightPos ) },
	{ "TerrainObjectsLightingNightAmbient3",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][2].ambient ) },
	{ "TerrainObjectsLightingNightDiffuse3",				INI::parseRGBColor,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][2].diffuse ) },
	{ "TerrainObjectsLightingNightLightPos3",			INI::parseCoord3D,			nullptr,			offsetof( GlobalData, m_terrainObjectsLighting[ TIME_OF_DAY_NIGHT ][2].lightPos ) },


	{ "NumberGlobalLights",								INI::parseInt,				nullptr,			offsetof( GlobalData, m_numGlobalLights)},
	{ "InfantryLightMorningScale",				INI::parseReal,			nullptr,			offsetof( GlobalData, m_infantryLightScale[TIME_OF_DAY_MORNING] ) },
	{ "InfantryLightAfternoonScale",				INI::parseReal,			nullptr,			offsetof( GlobalData, m_infantryLightScale[TIME_OF_DAY_AFTERNOON] ) },
	{ "InfantryLightEveningScale",				INI::parseReal,			nullptr,			offsetof( GlobalData, m_infantryLightScale[TIME_OF_DAY_EVENING] ) },
	{ "InfantryLightNightScale",				INI::parseReal,			nullptr,			offsetof( GlobalData, m_infantryLightScale[TIME_OF_DAY_NIGHT] ) },

	{ "MaxTranslucentObjects",						INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxVisibleTranslucentObjects) },
	{ "OccludedColorLuminanceScale",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_occludedLuminanceScale) },

/* These are internal use only, they do not need file definitions
	{ "TerrainAmbientRGB",				INI::parseRGBColor,		nullptr,			offsetof( GlobalData, m_terrainAmbient ) },
	{ "TerrainDiffuseRGB",				INI::parseRGBColor,		nullptr,			offsetof( GlobalData, m_terrainDiffuse ) },
	{ "TerrainLightPos",					INI::parseCoord3D,		nullptr,			offsetof( GlobalData, m_terrainLightPos ) },
*/
	{ "MaxRoadSegments",						INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxRoadSegments ) },
	{ "MaxRoadVertex",							INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxRoadVertex ) },
	{ "MaxRoadIndex",								INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxRoadIndex ) },
	{ "MaxRoadTypes",								INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxRoadTypes ) },

	{ "ValuePerSupplyBox",					INI::parseInt,				nullptr,			offsetof( GlobalData, m_baseValuePerSupplyBox ) },

	{ "AudioOn",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_audioOn ) },
	{ "MusicOn",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_musicOn ) },
	{ "SoundsOn",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_soundsOn ) },
	{ "Sounds3DOn",									INI::parseBool,				nullptr,			offsetof( GlobalData, m_sounds3DOn ) },
	{ "SpeechOn",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_speechOn ) },
	{ "VideoOn",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_videoOn ) },
	{ "DisableCameraMovements",			INI::parseBool,				nullptr,			offsetof( GlobalData, m_disableCameraMovement ) },

/* These are internal use only, they do not need file definitions
	/// @todo remove this hack
	{ "InGame",											INI::parseBool,				nullptr,			offsetof( GlobalData, m_inGame ) },
*/

	{ "DebugAI",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_debugAI ) },
	{ "DebugAIObstacles",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_debugAIObstacles ) },
	{ "ShowClientPhysics",				INI::parseBool,				nullptr,			offsetof( GlobalData, m_showClientPhysics ) },
	{ "ShowTerrainNormals",				INI::parseBool,				nullptr,			offsetof( GlobalData, m_showTerrainNormals ) },
	{ "ShowObjectHealth",						INI::parseBool,				nullptr,			offsetof( GlobalData, m_showObjectHealth ) },

	{ "ParticleScale",										INI::parseReal,					nullptr,	 offsetof( GlobalData, m_particleScale ) },
	{ "AutoFireParticleSmallPrefix",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoFireParticleSmallPrefix ) },
	{ "AutoFireParticleSmallSystem",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoFireParticleSmallSystem ) },
	{ "AutoFireParticleSmallMax",					INI::parseInt,					nullptr,	 offsetof( GlobalData, m_autoFireParticleSmallMax ) },
	{ "AutoFireParticleMediumPrefix",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoFireParticleMediumPrefix ) },
	{ "AutoFireParticleMediumSystem",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoFireParticleMediumSystem ) },
	{ "AutoFireParticleMediumMax",				INI::parseInt,					nullptr,	 offsetof( GlobalData, m_autoFireParticleMediumMax ) },
	{ "AutoFireParticleLargePrefix",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoFireParticleLargePrefix ) },
	{ "AutoFireParticleLargeSystem",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoFireParticleLargeSystem ) },
	{ "AutoFireParticleLargeMax",					INI::parseInt,					nullptr,	 offsetof( GlobalData, m_autoFireParticleLargeMax ) },
	{ "AutoSmokeParticleSmallPrefix",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoSmokeParticleSmallPrefix ) },
	{ "AutoSmokeParticleSmallSystem",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoSmokeParticleSmallSystem ) },
	{ "AutoSmokeParticleSmallMax",				INI::parseInt,					nullptr,	 offsetof( GlobalData, m_autoSmokeParticleSmallMax ) },
	{ "AutoSmokeParticleMediumPrefix",		INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoSmokeParticleMediumPrefix ) },
	{ "AutoSmokeParticleMediumSystem",		INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoSmokeParticleMediumSystem ) },
	{ "AutoSmokeParticleMediumMax",				INI::parseInt,					nullptr,	 offsetof( GlobalData, m_autoSmokeParticleMediumMax ) },
	{ "AutoSmokeParticleLargePrefix",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoSmokeParticleLargePrefix ) },
	{ "AutoSmokeParticleLargeSystem",			INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoSmokeParticleLargeSystem ) },
	{ "AutoSmokeParticleLargeMax",				INI::parseInt,					nullptr,	 offsetof( GlobalData, m_autoSmokeParticleLargeMax ) },
	{ "AutoAflameParticlePrefix",					INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoAflameParticlePrefix ) },
	{ "AutoAflameParticleSystem",					INI::parseAsciiString,  nullptr,  offsetof( GlobalData, m_autoAflameParticleSystem ) },
	{ "AutoAflameParticleMax",						INI::parseInt,					nullptr,	 offsetof( GlobalData, m_autoAflameParticleMax ) },

/* These are internal use only, they do not need file definitions
	{ "LatencyAverage",							INI::parseInt,				nullptr,			offsetof( GlobalData, m_latencyAverage ) },
	{ "LatencyAmplitude",						INI::parseInt,				nullptr,			offsetof( GlobalData, m_latencyAmplitude ) },
	{ "LatencyPeriod",							INI::parseInt,				nullptr,			offsetof( GlobalData, m_latencyPeriod ) },
	{ "LatencyNoise",								INI::parseInt,				nullptr,			offsetof( GlobalData, m_latencyNoise ) },
	{ "PacketLoss",									INI::parseInt,				nullptr,			offsetof( GlobalData, m_packetLoss ) },
*/

	{ "BuildSpeed",									INI::parseReal,				nullptr,			offsetof( GlobalData, m_BuildSpeed ) },
	{ "MinDistFromEdgeOfMapForBuild",	 INI::parseReal,				nullptr,			offsetof( GlobalData, m_MinDistFromEdgeOfMapForBuild ) },
	{ "SupplyBuildBorder",	 INI::parseReal,				nullptr,			offsetof( GlobalData, m_SupplyBuildBorder ) },
	{ "AllowedHeightVariationForBuilding", INI::parseReal,nullptr,			offsetof( GlobalData, m_allowedHeightVariationForBuilding ) },
	{ "MinLowEnergyProductionSpeed",INI::parseReal,				nullptr,			offsetof( GlobalData, m_MinLowEnergyProductionSpeed ) },
	{ "MaxLowEnergyProductionSpeed",INI::parseReal,				nullptr,			offsetof( GlobalData, m_MaxLowEnergyProductionSpeed ) },
	{ "LowEnergyPenaltyModifier",		INI::parseReal,				nullptr,			offsetof( GlobalData, m_LowEnergyPenaltyModifier ) },
	{ "MultipleFactory",						INI::parseReal,				nullptr,			offsetof( GlobalData, m_MultipleFactory ) },
	{ "RefundPercent",							INI::parsePercentToReal,			nullptr,			offsetof( GlobalData, m_RefundPercent ) },

	{ "CommandCenterHealRange",			INI::parseReal,				nullptr,			offsetof( GlobalData, m_commandCenterHealRange ) },
	{ "CommandCenterHealAmount",		INI::parseReal,				nullptr,			offsetof( GlobalData, m_commandCenterHealAmount ) },

	{ "StandardMinefieldDensity",		INI::parseReal,				nullptr,			offsetof( GlobalData, m_standardMinefieldDensity ) },
	{ "StandardMinefieldDistance",		INI::parseReal,				nullptr,			offsetof( GlobalData, m_standardMinefieldDistance ) },

	{ "MaxLineBuildObjects",				INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxLineBuildObjects ) },
	{ "MaxTunnelCapacity",					INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxTunnelCapacity ) },

	{ "MaxParticleCount",						INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxParticleCount ) },
	{ "MaxFieldParticleCount",						INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxFieldParticleCount ) },
	{ "HorizontalScrollSpeedFactor",INI::parseReal,				nullptr,			offsetof( GlobalData, m_horizontalScrollSpeedFactor ) },
	{ "VerticalScrollSpeedFactor",	INI::parseReal,				nullptr,			offsetof( GlobalData, m_verticalScrollSpeedFactor ) },
	{ "ScrollAmountCutoff",					INI::parseReal,				nullptr,			offsetof( GlobalData, m_scrollAmountCutoff ) },
	{ "CameraAdjustSpeed",					INI::parseReal,				nullptr,			offsetof( GlobalData, m_cameraAdjustSpeed ) },
	{ "EnforceMaxCameraHeight",			INI::parseBool,				nullptr,			offsetof( GlobalData, m_enforceMaxCameraHeight ) },
	{ "KeyboardScrollSpeedFactor",	INI::parseReal,				nullptr,			offsetof( GlobalData, m_keyboardScrollFactor ) },
	{ "KeyboardDefaultScrollSpeedFactor",	INI::parseReal,				nullptr,			offsetof( GlobalData, m_keyboardDefaultScrollFactor ) },
	{ "KeyboardCameraRotateSpeed", INI::parseReal, nullptr, offsetof( GlobalData, m_keyboardCameraRotateSpeed ) },
	{ "MovementPenaltyDamageState",	INI::parseIndexList,	TheBodyDamageTypeNames,	 offsetof( GlobalData, m_movementPenaltyDamageState ) },

// you cannot set this; it always has a value of 100%.
//{ "HealthBonus_Regular",				INI::parsePercentToReal, nullptr,	offsetof( GlobalData, m_healthBonus[LEVEL_REGULAR]) },
	{ "HealthBonus_Veteran",				INI::parsePercentToReal, nullptr,	offsetof( GlobalData, m_healthBonus[LEVEL_VETERAN]) },
	{ "HealthBonus_Elite",					INI::parsePercentToReal, nullptr,	offsetof( GlobalData, m_healthBonus[LEVEL_ELITE]) },
	{ "HealthBonus_Heroic",					INI::parsePercentToReal, nullptr,	offsetof( GlobalData, m_healthBonus[LEVEL_HEROIC]) },

	{ "HumanSoloPlayerHealthBonus_Easy",					INI::parsePercentToReal,			nullptr,			offsetof( GlobalData, m_soloPlayerHealthBonusForDifficulty[PLAYER_HUMAN][DIFFICULTY_EASY] ) },
	{ "HumanSoloPlayerHealthBonus_Normal",				INI::parsePercentToReal,			nullptr,			offsetof( GlobalData, m_soloPlayerHealthBonusForDifficulty[PLAYER_HUMAN][DIFFICULTY_NORMAL] ) },
	{ "HumanSoloPlayerHealthBonus_Hard",				INI::parsePercentToReal,			nullptr,			offsetof( GlobalData, m_soloPlayerHealthBonusForDifficulty[PLAYER_HUMAN][DIFFICULTY_HARD] ) },

	{ "AISoloPlayerHealthBonus_Easy",					INI::parsePercentToReal,			nullptr,			offsetof( GlobalData, m_soloPlayerHealthBonusForDifficulty[PLAYER_COMPUTER][DIFFICULTY_EASY] ) },
	{ "AISoloPlayerHealthBonus_Normal",				INI::parsePercentToReal,			nullptr,			offsetof( GlobalData, m_soloPlayerHealthBonusForDifficulty[PLAYER_COMPUTER][DIFFICULTY_NORMAL] ) },
	{ "AISoloPlayerHealthBonus_Hard",				INI::parsePercentToReal,			nullptr,			offsetof( GlobalData, m_soloPlayerHealthBonusForDifficulty[PLAYER_COMPUTER][DIFFICULTY_HARD] ) },

	{ "WeaponBonus",								WeaponBonusSet::parseWeaponBonusSetPtr,	nullptr,	offsetof( GlobalData, m_weaponBonusSet ) },

	{ "DefaultStructureRubbleHeight",	INI::parseReal,			nullptr,			offsetof( GlobalData, m_defaultStructureRubbleHeight ) },

	{ "FixedSeed",									INI::parseInt,				nullptr,			offsetof( GlobalData, m_fixedSeed ) },

	{ "ShellMapName",								INI::parseAsciiString,nullptr,			offsetof( GlobalData, m_shellMapName ) },
	{ "ShellMapOn",									INI::parseBool,				nullptr,			offsetof( GlobalData, m_shellMapOn ) },
	{	"PlayIntro",									INI::parseBool,				nullptr,			offsetof( GlobalData, m_playIntro ) },

	{ "FirewallBehavior",						INI::parseInt,				nullptr,			offsetof( GlobalData, m_firewallBehavior ) },
	{ "FirewallPortOverride",				INI::parseInt,				nullptr,			offsetof( GlobalData, m_firewallPortOverride ) },
	{	"FirewallPortAllocationDelta",INI::parseInt,				nullptr,			offsetof( GlobalData, m_firewallPortAllocationDelta) },

	{	"GroupSelectMinSelectSize",		INI::parseInt,				nullptr,			offsetof( GlobalData, m_groupSelectMinSelectSize ) },
	{	"GroupSelectVolumeBase",			INI::parseReal,				nullptr,			offsetof( GlobalData, m_groupSelectVolumeBase ) },
	{	"GroupSelectVolumeIncrement",	INI::parseReal,				nullptr,			offsetof( GlobalData, m_groupSelectVolumeIncrement ) },
	{	"MaxUnitSelectSounds",				INI::parseInt,				nullptr,			offsetof( GlobalData, m_maxUnitSelectSounds ) },

	{	"SelectionFlashSaturationFactor",	INI::parseReal,		nullptr,			offsetof( GlobalData, m_selectionFlashSaturationFactor ) },
	{	"SelectionFlashHouseColor",	      INI::parseBool,		nullptr,			offsetof( GlobalData, m_selectionFlashHouseColor ) },

	{	"CameraAudibleRadius",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_cameraAudibleRadius ) },
	{ "GroupMoveClickToGatherAreaFactor", INI::parseReal,	nullptr,			offsetof( GlobalData, m_groupMoveClickToGatherFactor ) },

#if ALLOW_MONEY_PER_MINUTE_FOR_PLAYER
	{ "AllowMoneyPerMinuteForPlayer",	INI::parseBool,			nullptr,			offsetof( GlobalData, m_allowMoneyPerMinuteForPlayer ) },
#endif

	{ "ShakeSubtleIntensity",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_shakeSubtleIntensity ) },
	{ "ShakeNormalIntensity",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_shakeNormalIntensity ) },
	{ "ShakeStrongIntensity",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_shakeStrongIntensity ) },
	{ "ShakeSevereIntensity",				INI::parseReal,				nullptr,			offsetof( GlobalData, m_shakeSevereIntensity ) },
	{ "ShakeCineExtremeIntensity",	INI::parseReal,				nullptr,			offsetof( GlobalData, m_shakeCineExtremeIntensity ) },
	{ "ShakeCineInsaneIntensity",		INI::parseReal,				nullptr,			offsetof( GlobalData, m_shakeCineInsaneIntensity ) },
	{ "MaxShakeIntensity",					INI::parseReal,				nullptr,			offsetof( GlobalData, m_maxShakeIntensity ) },
	{ "MaxShakeRange",							INI::parseReal,				nullptr,			offsetof( GlobalData, m_maxShakeRange) },
	{ "SellPercentage",							INI::parsePercentToReal,	nullptr,			offsetof( GlobalData, m_sellPercentage ) },
	{ "BaseRegenHealthPercentPerSecond", INI::parsePercentToReal, nullptr,	offsetof( GlobalData, m_baseRegenHealthPercentPerSecond ) },
	{ "BaseRegenDelay",							INI::parseDurationUnsignedInt, nullptr,offsetof( GlobalData, m_baseRegenDelay ) },

#ifdef ALLOW_SURRENDER
	{ "PrisonBountyMultiplier",			INI::parseReal,				nullptr,			offsetof( GlobalData, m_prisonBountyMultiplier ) },
	{ "PrisonBountyTextColor",			INI::parseColorInt,		nullptr,			offsetof( GlobalData, m_prisonBountyTextColor ) },
#endif

	{ "SpecialPowerViewObject",			INI::parseAsciiString,	nullptr,			offsetof( GlobalData, m_specialPowerViewObjectName ) },

	// TheSuperHackers @feature Customize the opacity (0..1) and shadows of build preview objects. Shadows are enabled by default.
	// Note that disabling shadows loses a fair bit of contrast visually and warrants raising the opacity.
	{ "ObjectPlacementOpacity", INI::parseReal, nullptr, offsetof( GlobalData, m_objectPlacementOpacity ) },
	{ "ObjectPlacementShadows", INI::parseBool, nullptr, offsetof( GlobalData, m_objectPlacementShadows ) },

	{ "StandardPublicBone", INI::parseAsciiStringVectorAppend, nullptr, offsetof(GlobalData, m_standardPublicBones) },
	{ "ShowMetrics",								INI::parseBool,				   nullptr,		offsetof( GlobalData, m_showMetrics ) },
  { "DefaultStartingCash",				Money::parseMoneyAmount, nullptr,		offsetof( GlobalData, m_defaultStartingCash ) },

// NOTE: m_doubleClickTimeMS is still in use, but we disallow setting it from the GameData.ini file. It is now set in the constructor according to the windows parameter.
//	{ "DoubleClickTimeMS",									INI::parseUnsignedInt,			nullptr, offsetof( GlobalData, m_doubleClickTimeMS ) },

	{ "ShroudColor",		INI::parseRGBColor,						nullptr,	offsetof( GlobalData, m_shroudColor) },
	{ "ClearAlpha",			INI::parseUnsignedByte,				nullptr,	offsetof( GlobalData, m_clearAlpha) },
	{ "FogAlpha",				INI::parseUnsignedByte,				nullptr,	offsetof( GlobalData, m_fogAlpha) },
	{ "ShroudAlpha",		INI::parseUnsignedByte,				nullptr,	offsetof( GlobalData, m_shroudAlpha) },

	{ "HotKeyTextColor",										INI::parseColorInt,					nullptr,	offsetof( GlobalData, m_hotKeyTextColor ) },

	{ "PowerBarBase",												INI::parseInt,							nullptr,	offsetof( GlobalData, m_powerBarBase) },
	{ "PowerBarIntervals",									INI::parseReal,							nullptr,	offsetof( GlobalData, m_powerBarIntervals) },
	{ "PowerBarYellowRange",								INI::parseInt,							nullptr,	offsetof( GlobalData, m_powerBarYellowRange) },
	{ "UnlookPersistDuration",							INI::parseDurationUnsignedInt, nullptr, offsetof( GlobalData, m_unlookPersistDuration) },

	{ "NetworkFPSHistoryLength", INI::parseInt, nullptr, offsetof(GlobalData, m_networkFPSHistoryLength) },
	{ "NetworkLatencyHistoryLength", INI::parseInt, nullptr, offsetof(GlobalData, m_networkLatencyHistoryLength) },
	{ "NetworkRunAheadMetricsTime", INI::parseInt, nullptr, offsetof(GlobalData, m_networkRunAheadMetricsTime) },
	{ "NetworkCushionHistoryLength", INI::parseInt, nullptr, offsetof(GlobalData, m_networkCushionHistoryLength) },
	{ "NetworkRunAheadSlack", INI::parseInt, nullptr, offsetof(GlobalData, m_networkRunAheadSlack) },
	{ "NetworkKeepAliveDelay", INI::parseInt, nullptr, offsetof(GlobalData, m_networkKeepAliveDelay) },
	{ "NetworkDisconnectTime", INI::parseInt, nullptr, offsetof(GlobalData, m_networkDisconnectTime) },
	{ "NetworkPlayerTimeoutTime", INI::parseInt, nullptr, offsetof(GlobalData, m_networkPlayerTimeoutTime) },
	{ "NetworkDisconnectScreenNotifyTime", INI::parseInt, nullptr, offsetof(GlobalData, m_networkDisconnectScreenNotifyTime) },

	{ "PlayStats",									INI::parseInt,				nullptr,			offsetof( GlobalData, m_playStats ) },

#if defined(RTS_DEBUG)
	{ "DisableCameraFade",			INI::parseBool,				nullptr,			offsetof( GlobalData, m_disableCameraFade ) },
	{ "DisableScriptedInputDisabling",			INI::parseBool,		nullptr,			offsetof( GlobalData, m_disableScriptedInputDisabling ) },
	{ "DisableMilitaryCaption",			INI::parseBool,				nullptr,			offsetof( GlobalData, m_disableMilitaryCaption ) },
	{ "BenchmarkTimer",			INI::parseInt,				nullptr,			offsetof( GlobalData, m_benchmarkTimer ) },
	{ "CheckMemoryLeaks", INI::parseBool, nullptr, offsetof(GlobalData, m_checkForLeaks) },
	{ "Wireframe",								INI::parseBool,				nullptr,			offsetof( GlobalData, m_wireframe ) },
	{ "StateMachineDebug",				INI::parseBool,				nullptr,			offsetof( GlobalData, m_stateMachineDebug ) },
	{ "UseCameraConstraints",				INI::parseBool,				nullptr,			offsetof( GlobalData, m_useCameraConstraints ) },
	{ "ShroudOn",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_shroudOn ) },
	{ "FogOfWarOn",										INI::parseBool,				nullptr,			offsetof( GlobalData, m_fogOfWarOn ) },
	{ "ShowCollisionExtents",				INI::parseBool,				nullptr,			offsetof( GlobalData, m_showCollisionExtents ) },
  { "ShowAudioLocations",  				INI::parseBool,				nullptr,			offsetof( GlobalData, m_showAudioLocations ) },
	{ "DebugProjectileTileWidth",		INI::parseReal,				nullptr,			offsetof( GlobalData, m_debugProjectileTileWidth) },
	{ "DebugProjectileTileDuration",INI::parseInt,				nullptr,			offsetof( GlobalData, m_debugProjectileTileDuration) },
	{ "DebugProjectileTileColor",		INI::parseRGBColor,		nullptr,			offsetof( GlobalData, m_debugProjectileTileColor) },
	{ "DebugVisibilityTileCount",		INI::parseInt,				nullptr,			offsetof( GlobalData, m_debugVisibilityTileCount) },
	{ "DebugVisibilityTileWidth",		INI::parseReal,				nullptr,			offsetof( GlobalData, m_debugVisibilityTileWidth) },
	{ "DebugVisibilityTileDuration",INI::parseInt,				nullptr,			offsetof( GlobalData, m_debugVisibilityTileDuration) },
	{ "DebugVisibilityTileTargettableColor",INI::parseRGBColor, nullptr,	offsetof( GlobalData, m_debugVisibilityTargettableColor) },
	{ "DebugVisibilityTileDeshroudColor",		INI::parseRGBColor,	nullptr,	offsetof( GlobalData, m_debugVisibilityDeshroudColor) },
	{ "DebugVisibilityTileGapColor",				INI::parseRGBColor,	nullptr,	offsetof( GlobalData, m_debugVisibilityGapColor) },
	{ "DebugThreatMapTileDuration",					INI::parseInt,							nullptr,	offsetof( GlobalData, m_debugThreatMapTileDuration) },
	{ "MaxDebugThreatMapValue",							INI::parseUnsignedInt,			nullptr,	offsetof( GlobalData, m_maxDebugThreat) },
	{ "DebugCashValueMapTileDuration",			INI::parseInt,							nullptr,	offsetof( GlobalData, m_debugCashValueMapTileDuration) },
	{ "MaxDebugCashValueMapValue",					INI::parseUnsignedInt,			nullptr,	offsetof( GlobalData, m_maxDebugValue) },
	{ "VTune", INI::parseBool,	nullptr,			offsetof( GlobalData, m_vTune ) },
	{ "SaveStats",									INI::parseBool,				nullptr,			offsetof( GlobalData, m_saveStats ) },
	{ "UseLocalMOTD",								INI::parseBool,				nullptr,			offsetof( GlobalData, m_useLocalMOTD ) },
	{ "BaseStatsDir",								INI::parseAsciiString,nullptr,			offsetof( GlobalData, m_baseStatsDir ) },
	{ "LocalMOTDPath",							INI::parseAsciiString,nullptr,			offsetof( GlobalData, m_MOTDPath ) },
	{ "ExtraLogging",								INI::parseBool,				nullptr,			offsetof( GlobalData, m_extraLogging ) },
#endif

	{ nullptr,					nullptr,						nullptr,						0 }

};


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
GlobalData::GlobalData()
{
	Int i, j;

	//
	// we have now instanced a global data instance, if theOriginal is null, this is
	// *the* very first instance and it shall be recorded.  This way, when we load
	// overrides of the global data, we can revert to the common, original data
	// in m_theOriginal
	//
	if( m_theOriginal == nullptr )
		m_theOriginal = this;
	m_next = nullptr;

#if defined(RTS_DEBUG) || defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
	m_specialPowerUsesDelay = TRUE;
#endif
  m_TiVOFastMode = FALSE;

#if defined(RTS_DEBUG) || ENABLE_CONFIGURABLE_SHROUD
	m_shroudOn = TRUE;
#endif

#if defined(RTS_DEBUG)
	m_wireframe = 0;
	m_stateMachineDebug = FALSE;
	m_useCameraConstraints = TRUE;
	m_fogOfWarOn = FALSE;
	m_jabberOn = FALSE;
	m_munkeeOn = FALSE;
	m_showCollisionExtents = FALSE;
  m_showAudioLocations = FALSE;
	m_debugCamera = FALSE;
	m_debugVisibility = FALSE;
	m_debugVisibilityTileCount = 32;	// default to 32.
	m_debugVisibilityTileDuration = LOGICFRAMES_PER_SECOND;
	m_debugProjectilePath = FALSE;
	m_debugProjectileTileWidth = 10;
	m_debugProjectileTileDuration = LOGICFRAMES_PER_SECOND;
	m_debugThreatMap = FALSE;
	m_maxDebugThreat = 5000;
	m_debugThreatMapTileDuration = LOGICFRAMES_PER_SECOND;
	m_debugCashValueMap = FALSE;
	m_maxDebugValue = 10000;
	m_debugCashValueMapTileDuration = LOGICFRAMES_PER_SECOND;
	m_vTune = false;
	m_checkForLeaks = TRUE;
	m_benchmarkTimer = -1;


	m_allowUnselectableSelection = FALSE;
	m_disableCameraFade = false;
	m_disableScriptedInputDisabling = false;
	m_disableMilitaryCaption = false;
	m_latencyAverage = 0;
	m_latencyAmplitude = 0;
	m_latencyPeriod = 0;
	m_latencyNoise = 0;
	m_packetLoss = 0;
	m_saveStats = FALSE;
	m_saveAllStats = FALSE;
	m_useLocalMOTD = FALSE;
	m_baseStatsDir = ".\\";
	m_MOTDPath = "MOTD.txt";
	m_extraLogging = FALSE;
#endif

#ifdef DEBUG_CRASHING
	m_debugIgnoreAsserts = FALSE;
#endif

#ifdef DEBUG_STACKTRACE
	m_debugIgnoreStackTrace = FALSE;
#endif

	m_playStats = -1;
	m_incrementalAGPBuf = FALSE;
	m_mapName.clear();
	m_moveHintName.clear();
	m_useTrees = 0;
	m_useTreeSway = TRUE;
	m_useDrawModuleLOD = FALSE;
	m_useHeatEffects = TRUE;
#if defined(GENONLINE)
	m_adaptiveQualityLevel = 0;
#endif
	m_useFpsLimit = FALSE;
	m_dumpAssetUsage = FALSE;
	m_framesPerSecondLimit = 0;
	m_chipSetType = 0;
	m_headless = FALSE;
#if defined(GENONLINE)
	m_exportStats = FALSE;
	m_botRunner = FALSE;
	m_botRunnerPlaylistId = -1;
#endif
	m_windowed = 0;
	m_xResolution = DEFAULT_DISPLAY_WIDTH;
	m_yResolution = DEFAULT_DISPLAY_HEIGHT;
	m_maxShellScreens = 0;
	m_useCloudMap = FALSE;
	m_use3WayTerrainBlends = 1;
	m_useLightMap = FALSE;
	m_bilinearTerrainTex = FALSE;
	m_trilinearTerrainTex = FALSE;
	m_multiPassTerrain = FALSE;
	m_adjustCliffTextures = FALSE;
	m_stretchTerrain = FALSE;
	m_useHalfHeightMap = FALSE;
	m_terrainLOD = TERRAIN_LOD_AUTOMATIC;
	m_terrainLODTargetTimeMS = 0;
	m_enableDynamicLOD = TRUE;
	m_enableStaticLOD = TRUE;
	m_rightMouseAlwaysScrolls = FALSE;
	m_jpegQuality = DEFAULT_JPEG_QUALITY;
	m_useWaterPlane = FALSE;
	m_useCloudPlane = FALSE;
	m_downwindAngle = ( -0.785f );//Northeast!
	m_useShadowVolumes = FALSE;
	m_useShadowDecals = FALSE;
	m_textureReductionFactor = -1;
	m_enableBehindBuildingMarkers = TRUE;
	m_scriptDebug = FALSE;
	m_particleEdit = FALSE;
	m_displayDebug = FALSE;
	m_winCursors = TRUE;
	m_constantDebugUpdate = FALSE;
	m_showTeamDot = FALSE;
	m_fixedSeed = -1; // disabled
	m_horizontalScrollSpeedFactor = 1.0;
	m_verticalScrollSpeedFactor = 1.0;

	m_waterPositionX = 0.0f;
	m_waterPositionY = 0.0f;
	m_waterPositionZ = 0.0f;
	m_waterExtentX = 0.0f;
	m_waterExtentY = 0.0f;
	m_waterType = 0;
	m_featherWater = FALSE;
	m_showSoftWaterEdge = TRUE;	//display soft water edge
	m_usingWaterTrackEditor = FALSE;
	m_isWorldBuilder = FALSE;

	m_showMetrics = false;

	for( i = 0; i < MAX_WATER_GRID_SETTINGS; i++ )
	{

		m_vertexWaterHeightClampLow[ i ] = 0.0f;
		m_vertexWaterHeightClampHi[ i ] = 0.0f;
		m_vertexWaterAngle[ i ] = 0.0f;
		m_vertexWaterXPosition[ i ] = 0.0f;
		m_vertexWaterYPosition[ i ] = 0.0f;
		m_vertexWaterZPosition[ i ] = 0.0f;
		m_vertexWaterXGridCells[ i ] = 0;
		m_vertexWaterYGridCells[ i ] = 0;
		m_vertexWaterGridSize[ i ] = 0.0f;
		m_vertexWaterAttenuationA[ i ] = 0.0f;
		m_vertexWaterAttenuationB[ i ] = 0.0f;
		m_vertexWaterAttenuationC[ i ] = 0.0f;
		m_vertexWaterAttenuationRange[ i ] = 0.0f;
		m_vertexWaterAvailableMaps[i].clear();
	}

	m_skyBoxPositionZ = 0.0f;
	m_drawSkyBox = FALSE;
	m_skyBoxScale = 4.5f;

	m_historicDamageLimit = 0;
	m_maxTerrainTracks = 0;

	m_levelGainAnimationDisplayTimeInSeconds = 0.0f;
	m_levelGainAnimationZRisePerSecond = 0.0f;

	m_getHealedAnimationDisplayTimeInSeconds = 0.0f;
	m_getHealedAnimationZRisePerSecond = 0.0f;

	m_maxTankTrackEdges=100;
	m_maxTankTrackOpaqueEdges=25;
	m_maxTankTrackFadeDelay=300000;

	m_timeOfDay = TIME_OF_DAY_AFTERNOON;
	m_weather = WEATHER_NORMAL;
	m_makeTrackMarks = FALSE;
	m_hideGarrisonFlags = FALSE;
	m_forceModelsToFollowTimeOfDay = true;
	m_forceModelsToFollowWeather = true;

	m_partitionCellSize = 0.0f;
	m_ammoPipScaleFactor = 1.0f;
	m_containerPipScaleFactor = 1.0f;
	m_ammoPipWorldOffset.zero();
	m_containerPipWorldOffset.zero();
	m_ammoPipScreenOffset.x = m_ammoPipScreenOffset.y = 0;
	m_containerPipScreenOffset.x = m_containerPipScreenOffset.y = 0;

	for (i=0; i<MAX_GLOBAL_LIGHTS; i++)
	{
		m_terrainAmbient[i].red = 0.0f;
		m_terrainAmbient[i].green = 0.0f;
		m_terrainAmbient[i].blue = 0.0f;
		m_terrainDiffuse[i].red = 0.0f;
		m_terrainDiffuse[i].green = 0.0f;
		m_terrainDiffuse[i].blue = 0.0f;
		m_terrainLightPos[i].x = 0.0f;
		m_terrainLightPos[i].y = 0.0f;
		m_terrainLightPos[i].z = -1.0f;

		for (j=0; j<TIME_OF_DAY_COUNT; j++)
		{	m_terrainLighting[ j ][i].ambient.red=0;
			m_terrainLighting[ j ][i].ambient.green=0;
			m_terrainLighting[ j ][i].ambient.blue=0;
			m_terrainLighting[ j ][i].diffuse.red=0;
			m_terrainLighting[ j ][i].diffuse.green=0;
			m_terrainLighting[ j ][i].diffuse.blue=0;
			m_terrainLighting[ j ][i].lightPos.x=0;
			m_terrainLighting[ j ][i].lightPos.y=0;
			m_terrainLighting[ j ][i].lightPos.z=-1.0f;

			m_terrainObjectsLighting[ j ][i].ambient.red=0;
			m_terrainObjectsLighting[ j ][i].ambient.green=0;
			m_terrainObjectsLighting[ j ][i].ambient.blue=0;
			m_terrainObjectsLighting[ j ][i].diffuse.red=0;
			m_terrainObjectsLighting[ j ][i].diffuse.green=0;
			m_terrainObjectsLighting[ j ][i].diffuse.blue=0;
			m_terrainObjectsLighting[ j ][i].lightPos.x=0;
			m_terrainObjectsLighting[ j ][i].lightPos.y=0;
			m_terrainObjectsLighting[ j ][i].lightPos.z=-1.0f;
		}
	}

	for (j=TIME_OF_DAY_FIRST; j<TIME_OF_DAY_COUNT; j++)
		m_infantryLightScale[j] = 1.5f;

	m_scriptOverrideInfantryLightScale = -1.0f;

	m_numGlobalLights = 3;
	m_maxRoadSegments = 0;
	m_maxRoadVertex = 0;
	m_maxRoadIndex = 0;
	m_maxRoadTypes = 0;

	m_baseValuePerSupplyBox = 100;

	m_audioOn = TRUE;
	m_musicOn = TRUE;
	m_soundsOn = TRUE;
	m_sounds3DOn = TRUE;
	m_speechOn = TRUE;
	m_videoOn = TRUE;
	m_disableCameraMovement = FALSE;
	m_maxVisibleTranslucentObjects = 512;
	m_maxVisibleOccluderObjects = 512;
	m_maxVisibleOccludeeObjects = 512;
	m_maxVisibleNonOccluderOrOccludeeObjects = 512;
	m_occludedLuminanceScale = 0.5f;

	m_useFX = TRUE;

//	m_inGame = FALSE;

	m_noDraw = 0;
	m_particleScale = 1.0f;

	m_autoFireParticleSmallMax = 0;
	m_autoFireParticleMediumMax = 0;
	m_autoFireParticleLargeMax = 0;
	m_autoSmokeParticleSmallMax = 0;
	m_autoSmokeParticleMediumMax = 0;
	m_autoSmokeParticleLargeMax = 0;
	m_autoAflameParticleMax = 0;

	m_autoFireParticleSmallPrefix.clear();
	m_autoFireParticleMediumPrefix.clear();
	m_autoFireParticleLargePrefix.clear();
	m_autoSmokeParticleSmallPrefix.clear();
	m_autoSmokeParticleMediumPrefix.clear();
	m_autoSmokeParticleLargePrefix.clear();
	m_autoAflameParticlePrefix.clear();

	m_autoFireParticleSmallSystem.clear();
	m_autoFireParticleMediumSystem.clear();
	m_autoFireParticleLargeSystem.clear();
	m_autoSmokeParticleSmallSystem.clear();
	m_autoSmokeParticleMediumSystem.clear();
	m_autoSmokeParticleLargeSystem.clear();
	m_autoAflameParticleSystem.clear();
	m_levelGainAnimationName.clear();
	m_getHealedAnimationName.clear();
	m_specialPowerViewObjectName.clear();

	m_drawEntireTerrain = FALSE;
	m_maxParticleCount = 0;
	m_maxFieldParticleCount = 30;

	m_debugAI = AI_DEBUG_NONE;
	m_debugSupplyCenterPlacement = FALSE;
	m_debugAIObstacles = FALSE;
	m_showClientPhysics = TRUE;
	m_showTerrainNormals = FALSE;
	m_showObjectHealth = FALSE;

	m_particleEdit = FALSE;

	m_viewportHeightScale = 0.80f; // Default value for the original Control Bar.

	m_cameraPitch = 0.0f;
	m_cameraYaw = 0.0f;
#if PRESERVE_RETAIL_SCRIPTED_CAMERA
	m_cameraHeight = 0.0f;
#endif
	m_minCameraHeight = 100.0f;
	m_maxCameraHeight = 300.0f;
	m_terrainHeightAtEdgeOfMap = 0.0f;

	m_unitDamagedThresh = 0.5f;
	m_unitReallyDamagedThresh = 0.1f;
	m_groundStiffness = 0.5f;
	m_structureStiffness = 0.5f;
	m_gravity = -1.0f;
	m_stealthFriendlyOpacity = 0.5f;
	m_defaultOcclusionDelay = LOGICFRAMES_PER_SECOND * 3;	//default to 3 seconds

	m_preloadAssets = FALSE;
	m_preloadEverything = FALSE;
	m_preloadReport = FALSE;

	m_netMinPlayers = 1; // allowing sandbox mode

	m_defaultIP = 0;

	m_BuildSpeed = 0.0f;
	m_MinDistFromEdgeOfMapForBuild = 0.0f;
	m_SupplyBuildBorder = 0.0f;
	m_allowedHeightVariationForBuilding = 0.0f;
	m_MinLowEnergyProductionSpeed = 0.0f;
	m_MaxLowEnergyProductionSpeed = 0.0f;
	m_LowEnergyPenaltyModifier = 0.0f;
	m_MultipleFactory = 0.0f;
	m_RefundPercent = 0.0f;

	m_commandCenterHealRange = 0.0f;
	m_commandCenterHealAmount = 0.0f;
	m_maxTunnelCapacity = 0;
	m_maxLineBuildObjects = 0;

	m_standardMinefieldDensity = 0.01f;
	m_standardMinefieldDistance = 40.0f;

	m_objectPlacementOpacity = 0.45f;
	m_objectPlacementShadows = TRUE;

	m_groupSelectMinSelectSize = 5;
	m_groupSelectVolumeBase = 0.5f;
	m_groupSelectVolumeIncrement = 0.02f;
	m_maxUnitSelectSounds = 8;

	m_selectionFlashSaturationFactor = 0.5f; /// how colorful should the selection flash be? 0-4
	m_selectionFlashHouseColor = FALSE;  /// skip the house color and just use white.

	m_cameraAudibleRadius = 500.0;
	m_groupMoveClickToGatherFactor = 1.0f;

	m_shakeSubtleIntensity = 0.5f;
	m_shakeNormalIntensity = 1.0f;
	m_shakeStrongIntensity = 2.5f;
	m_shakeSevereIntensity = 5.0f;
	m_shakeCineExtremeIntensity = 8.0f;
	m_shakeCineInsaneIntensity = 12.0f;
	m_maxShakeIntensity = 10.0f;
	m_maxShakeRange = 150.f;

	m_sellPercentage = 1.0f;
	m_baseRegenHealthPercentPerSecond = 0.0f;
	m_baseRegenDelay = 0;

#ifdef ALLOW_SURRENDER
	m_prisonBountyMultiplier = 1.0f;
	m_prisonBountyTextColor = GameMakeColor( 255, 255, 255, 255 );
#endif

	m_hotKeyTextColor = GameMakeColor(255,255,0,255);

  // THis is put ON ice until later
  //  m_cheaterHasBeenSpiedIfMyLowestBitIsTrue = GameMakeColor(255,128,0,0);// orange, to the hacker's eye

	m_shroudColor.setFromInt( 0x00FFFFFF ) ;
	m_clearAlpha = 255;
	m_fogAlpha = 127;
	m_shroudAlpha = 0;

	m_powerBarBase = 7;
	m_powerBarIntervals = 3;
	m_powerBarYellowRange = 5;
	m_displayGamma = 1.0f;	//ramp that does nothing

#if defined(GENONLINE)
	m_standardPublicBones.clear();

	m_antiAliasLevel = WW3D::MultiSampleModeEnum::MULTISAMPLE_MODE_NONE;

#if !defined(GENONLINE_DISABLE_TEXTURE_FILTERING_AND_AA)
	m_textureFilteringMode = TextureFilterClass::TextureFilterMode::TEXTURE_FILTER_BILINEAR;
	m_textureAnisotropyLevel = TextureFilterClass::AnisotropicFilterMode::TEXTURE_FILTER_ANISOTROPIC_2X;
#endif

//	m_languageFilterPref = false;
#else
	m_standardPublicBones.clear();

	m_antiAliasLevel = WW3D::MultiSampleModeEnum::MULTISAMPLE_MODE_NONE;
	m_textureFilteringMode = TextureFilterClass::TextureFilterMode::TEXTURE_FILTER_BILINEAR;
	m_textureAnisotropyLevel = TextureFilterClass::AnisotropicFilterMode::TEXTURE_FILTER_ANISOTROPIC_2X;

//	m_languageFilterPref = false;
#endif
	m_languageFilterPref = true;
	m_firewallBehavior = FirewallHelperClass::FIREWALL_TYPE_UNKNOWN;
	m_firewallPortOverride = 0;
	m_firewallPortAllocationDelta = 0;
	m_loadScreenDemo = FALSE;
	m_disableRender = false;

	m_saveCameraInReplay = FALSE;
	m_useCameraInReplay = FALSE;
	m_enablePlayerObserver = FALSE;

	m_networkLatencyFontSize = 8;
	m_renderFpsFontSize = 8;
	m_remasterSmoothMotion = FALSE;
	m_remasterMaxFPS = 60;
	m_remasterShowLowFPS = FALSE;
	m_remasterVSync = FALSE;
	m_remasterBenchmarkSeconds = 0;
	m_remasterBenchmarkCamera.clear();
	m_remasterFastForwardTo = 0;
	m_remasterPauseAtFrame = 0;
	m_remasterLogicClouds = FALSE;
	m_remasterLogicSnow = FALSE;
	m_remasterSettleCamera = FALSE;
	m_remasterLogicWater = FALSE;
	m_remasterLogicParticles = FALSE;
	m_remasterViewFilter.clear();
	m_remasterStartMission.clear();
	m_remasterPauseScreenshot = FALSE;
	m_remasterDebugView.clear();
	m_remasterSceneDepth = FALSE;
	m_remasterHDR = FALSE;
	m_remasterDropTextureCopies = TRUE;
	m_remasterTextureCopies.clear();
	m_remasterCpuSetsCores = TRUE;
	m_remasterCpuSets.clear();
	m_remasterPostAA = 0;
	m_remasterPostAASwitch.clear();
	m_remasterRenderScale = 1.0f;
	m_remasterRenderScaleSwitch.clear();
	m_remasterRenderScaleLodBias.clear();
	m_remasterRenderScaleSharpen.clear();
	m_remasterTonemap = 0;
	m_remasterTonemapSwitch.clear();
	m_remasterTonemapStrength = -1.0f;	// F3 chunk 5: the curve's default
	m_remasterTonemapStrengthSwitch.clear();
	m_remasterTonemapKnee.clear();
	m_remasterTonemapWhite.clear();
	m_remasterBloom = 0;
	m_remasterBloomSwitch.clear();
	m_remasterBloomStrength = 0.6f;
	m_remasterBloomStrengthSwitch.clear();
	m_remasterBloomThreshold = 1.0f;
	m_remasterBloomThresholdSwitch.clear();
	m_remasterBloomKnee.clear();
	m_remasterBloomRadius.clear();
	m_remasterFilmExposure.clear();
	m_remasterFilmToe.clear();
	m_remasterBloomScatter.clear();
	m_remasterFilmExposureKey = -1000.0f;
	m_remasterFilmToeKey = -1000.0f;
	m_remasterGrade.clear();
	m_remasterGradeKey = 0.0f;
	m_remasterEveningSun.clear();
	m_remasterEveningSunKey = 0.0f;
	m_remasterCloudShadows.clear();
	m_remasterCloudShadowsKey = 0.0f;
	m_remasterCloudTime.clear();
	m_remasterBloomScatterKey = 1.0f;
	m_remasterShadows = 0;	// W5/F5 chunk 2
	m_remasterShadowsSwitch.clear();
	m_remasterShadowQuality = 1;
	m_remasterShadowQualitySwitch.clear();
	m_remasterShadowDarknessKey = 1.0f;
	m_remasterShadowDarkness.clear();
	m_remasterShadowClassic.clear();
	m_remasterShadowBias.clear();
	m_remasterShadowSoftnessKey = 1.0f;	// W5/F5 chunk 3
	m_remasterShadowSoftness.clear();
	m_remasterShadowFilter.clear();
	m_remasterShadowFit.clear();
	m_remasterShadowFitOffset.clear();
	m_remasterShadowModelKey = 0;	// W5/F5 chunk 4
	m_remasterShadowLengthKey = 1.0f;
	m_remasterShadowLength.clear();
	m_remasterShadowInfantryDecalsKey = 0;
	m_remasterShadowInfantryDecals.clear();
	m_remasterShadowTerrainKey = 0;
	m_remasterShadowTerrain.clear();
	m_remasterShadowOffscreen.clear();
	m_remasterPauseSelect = 0;	// W5/F5 chunk 5
	m_remasterCaptureList.clear();
	m_remasterSoftParticles = 0;	// F6
	m_remasterHDTextures = 0;	// Phase 6
	m_remasterHDTexturesSwitch.clear();
	m_remasterHDTexturesDir.clear();
	m_remasterHDTexturesFiles = 0;
	m_remasterSharpHUDArtDir.clear();
	m_remasterSharpHUDArtFiles = 0;
	m_remasterHDTerrainFiles = 0;
	m_remasterHDTerrainFileScale = 0;
	m_remasterHDTerrainScale = 0;
	m_remasterSoftParticlesSwitch.clear();
	m_remasterSoftParticlesFadeKey = 0.5f;
	m_remasterSoftParticlesFade.clear();
	m_remasterSoftParticlesStreaksKey = 1;
	m_remasterSoftParticlesStreaks.clear();
	m_remasterSoftParticlesDistance.clear();
	m_remasterSoftParticlesCurve.clear();
	m_remasterSoftParticlesDepth.clear();
	m_remasterSoftParticlesRange.clear();
	m_remasterSSAO = 0;	// F4 chunk 2
	m_remasterSSAOSwitch.clear();
	m_remasterSSAOStrengthKey = 1.0f;
	m_remasterSSAOStrength.clear();
	m_remasterSSAORadiusKey = 12.0f;
	m_remasterSSAORadius.clear();
	m_remasterSSAOModel.clear();
	m_remasterSSAOSlices.clear();
	m_remasterSSAOSteps.clear();
	m_remasterSSAOFalloff.clear();
	m_remasterSSAOThickness.clear();
	m_remasterSSAODenoise.clear();
	m_remasterSSAOTerrain.clear();
	m_remasterSSAOEdges.clear();
	m_remasterSSAOMultiBounce.clear();	// F4 chunk 3
	m_remasterSSAOEdgeFade.clear();
	m_remasterCaptureDepth = FALSE;
	m_remasterNormalMaps = 0;	// F7 chunk 2
	m_remasterNormalMapsSwitch.clear();
	m_remasterNormalMapStrengthKey = 1.0f;
	m_remasterNormalMapStrength.clear();
	m_remasterNormalMapTest.clear();
	m_remasterNormalMapScale.clear();
	m_remasterNormalMapFlipY = FALSE;
	m_remasterNormalMapDir.clear();
	m_remasterNormalMapTerrain = 1;	// F7 chunk 3
	m_remasterNormalMapTerrainSwitch.clear();
	m_remasterNormalMapSpecularKey = 0.0f;	// F7 chunk 4
	m_remasterNormalMapSpecular.clear();
	m_remasterWater = 0;	// F8
	m_remasterWaterSwitch.clear();
	m_remasterWaterClarityKey = 1.0f;
	m_remasterWaterClarity.clear();
	m_remasterWaterWavesKey = 1.0f;
	m_remasterWaterWaves.clear();
	m_remasterWaterReflectionKey = 1.0f;
	m_remasterWaterReflection.clear();
	m_remasterWaterParts.clear();
	m_remasterWaterFoamKey = 1.0f;	// F8 chunk 3
	m_remasterWaterFoam.clear();
	m_remasterWaterReflectionModeKey = 1;
	m_remasterWaterReflectionMode.clear();
	m_remasterWaterQualityKey = 1;
	m_remasterWaterQuality.clear();
	m_remasterWaterTime.clear();	// F8 chunk 3b
	m_remasterTaa = 0;	// F9
	m_remasterUpgradeParts = 0;	// upgrade parts
	m_remasterUpgradePartsSwitch.clear();
	m_remasterGlowTracers = 0;	// glowing tracers
	m_remasterGlowTracersSwitch.clear();
	m_remasterSkyAmbient = 0;	// sky ambient
	m_remasterSkyAmbientSwitch.clear();
	m_remasterAlphaToCoverage = 0;	// smooth cut-out edges
	m_remasterAlphaToCoverageSwitch.clear();
	m_remasterTeamGlow = 0;	// team colour glow
	m_remasterTeamGlowSwitch.clear();
	m_remasterGroundParticles = 0;	// ground particles
	m_remasterGroundParticlesSwitch.clear();
	m_remasterBlowingSand = 0;	// wind: blowing sand
	m_remasterBlowingSandSwitch.clear();
	m_remasterSmokeShadows = 0;	// smoke shadows
	m_remasterSmokeShadowsSwitch.clear();
	m_remasterSmokeCap = 0;	// extra smoke budget
	m_remasterSmokeCapSwitch.clear();
	m_remasterSkyAmbientStrength.clear();
	m_remasterRoadWheels = 0;	// road wheels
	m_remasterRoadWheelsSwitch.clear();
	m_remasterBuildingDebris = 0;	// building break-up
	m_remasterBuildingDebrisSwitch.clear();
	m_remasterBuildingDebrisDemo.clear();
	m_remasterTankDeaths = 0;	// tank deaths
	m_remasterTankDeathsSwitch.clear();
	m_remasterBattleScars = 0;	// battle scars
	m_remasterBattleScarsSwitch.clear();
	m_remasterSmoothShroud = 0;	// smooth fog-of-war edge
	m_remasterSmoothShroudSwitch.clear();
	m_remasterSharpHUD = 0;	// sharp interface: off
	m_remasterSharpHUDSwitch.clear();
	m_remasterClassicHealthBars = 0;	// old HP bars: off (GO's health bars)
	m_remasterClassicHealthBarsSwitch.clear();
	m_remasterModernMenu = 1;	// modern shell menus: on
	m_remasterModernMenuSwitch.clear();
	m_remasterHUDScale.clear();	// on-unit marker size: 100%
	m_remasterHUDScaleSwitch.clear();
	m_remasterHudDemo = FALSE;	// testing aid, off
	m_remasterBattleScarsLife = 900.0f;
	m_remasterBattleScarsLifeSwitch.clear();
	m_remasterBattleScarsMax = 1500;
	m_remasterBattleScarsMaxSwitch.clear();
	m_remasterRagdolls = 0;	// ragdolls
	m_remasterRagdollsSwitch.clear();
	m_remasterRain = 0;	// weather: rain
	m_remasterRainSwitch.clear();
	m_remasterSnowFX = 0;	// upgraded snow
	m_remasterSnowFXSwitch.clear();
	m_remasterWaterWakes = 0;	// water wakes and splashes
	m_remasterWaterWakesSwitch.clear();
	m_remasterWaterWakesDemo.clear();
	m_remasterRotorWash = 0;	// helicopter rotor wash
	m_remasterRotorWashSwitch.clear();
	m_remasterRotorWashDemo.clear();
	m_remasterWaterRainRipples = 0;	// rain ripples on water
	m_remasterWaterRainRipplesSwitch.clear();
	m_remasterWaterRefraction = 0;	// water refraction
	m_remasterWaterRefractionSwitch.clear();
	m_remasterWaterCaustics = 0;	// underwater light (caustics)
	m_remasterWaterCausticsSwitch.clear();
	m_remasterShoreWaves = 0;	// shoreline waves
	m_remasterShoreWavesSwitch.clear();
	m_remasterModelsFiles = 0;
	m_remasterUpgradePartsForce = FALSE;
	m_remasterTaaSwitch.clear();
	m_remasterTaaStabilityKey = 0.5f;
	m_remasterTaaStability.clear();
	m_remasterTaaSharpenKey = 0.25f;
	m_remasterTaaSharpen.clear();
	m_remasterTaaJitter.clear();
	m_remasterTaaClip.clear();
	m_remasterTaaHistory.clear();
	m_remasterTaaWithPostAA = FALSE;
	m_remasterTaaDebug.clear();
	m_remasterRenderClock = 0;
	m_remasterPausePan.clear();
	m_remasterTaaMotion.clear();
	m_remasterTaaReference.clear();
	m_remasterTaaPoint.clear();
	m_remasterSmoothShading = 0;	// shade (plan B)
	m_remasterSmoothShadingSwitch.clear();
	m_remasterSmoothWheels = 0;	// draw track
	m_remasterSmoothWheelsSwitch.clear();
	m_remasterSmoothAnimations = 0;
	m_remasterSmoothAnimationsSwitch.clear();
	m_remasterSuspensionKey = 1.0f;
	m_remasterSuspension.clear();
	m_remasterLitParticles = 0;	// fx track
	m_remasterLitParticlesSwitch.clear();
	m_remasterLitParticlesStrengthKey = 0.6f;
	m_remasterLitParticlesStrength.clear();
	m_remasterParticleDensityKey = 0.0f;
	m_remasterParticleDensity.clear();
	m_remasterParticleFireLightKey = 1.0f;
	m_remasterParticleFireLight.clear();
	m_remasterSceneLights = 0;
	m_remasterSceneLightsSwitch.clear();
	m_remasterSceneLightsStrengthKey = 1.0f;
	m_remasterSceneLightsStrength.clear();
	m_remasterFogKey = 0.0f;	// fog track
	m_remasterFog.clear();
	m_remasterHeatHaze = 0;	// heat haze
	m_remasterHeatHazeSwitch.clear();
	m_remasterSkyDome = 0;	// sky track
	m_remasterSkyDomeSwitch.clear();
	m_remasterHeatHazeStrength.clear();
	m_remasterAutoTrim = 0;	// smooth track: effect trimming
	m_remasterAutoTrimSwitch.clear();
	m_remasterAutoTrimTarget.clear();
	m_remasterAutoTrimForce.clear();
	m_remasterSceneLightsShadows = 0;
	m_remasterSceneLightsShadowsSwitch.clear();
	m_remasterSteadyLightPulses = 0;
	m_remasterSteadyLightPulsesSwitch.clear();
	m_remasterSceneLightsMax.clear();
	m_remasterHDModels = 0;	// shade (plan E)
	m_remasterHDModelsSwitch.clear();
	m_remasterHDModelsDir.clear();
	m_remasterHDModelsFiles = 0;
	m_remasterHDUnits = 0;	// HD unit models
	m_remasterHDUnitsSwitch.clear();
	m_remasterHDUnitsDir.clear();
	m_remasterHDUnitsFiles = 0;
	m_remasterHDUnitsParts = 0;
	m_remasterWorldTarget.clear();
	m_remasterWorldResolve.clear();
	m_remasterExposure = 1.0f;
	m_remasterPauseSmudge = FALSE;
	m_remasterD3D11Debug = FALSE;
	m_remasterD3D11FrameLatency = 0;
	m_remasterD3D11NoTearing = FALSE;
	m_remasterD3D11SwapBuffers = 0;
	m_remasterD3D11SwapModel = 0;
	m_remasterD3D11MsaaQuality = -1;
	m_remasterD3D11LatencyWaitAtBeginScene = FALSE;
	m_remasterD3D11ProfileSlowMs = 0.0f;
	m_remasterD3D11ForceFail.clear();
	m_remasterD3D11ForceDeviceLost = 0;
	m_remasterD3D11Warp = FALSE;
	m_remasterD3D11Adapter = -1;
	m_systemTimeFontSize = 8;
	m_gameTimeFontSize = 8;
	m_playerInfoListFontSize = 8;

#if defined(GENONLINE)
	m_observerStatsFontSize = 7;
	m_observerNotificationFontSize = 10;
	m_observerNotificationSpecialPowerUsage = TRUE;
	m_observerNotificationSpecialPowerPurchase = TRUE;
	m_observerNotificationMilestone = TRUE;

#endif
	m_showMoneyPerMinute = FALSE;
	m_allowMoneyPerMinuteForPlayer = FALSE;

#if defined(GENONLINE)
	m_gameWindowTransitionSpeedMultiplier = 2.5f;
#else
	m_gameWindowTransitionSpeedMultiplier = 1.0f;
#endif

	m_debugShowGraphicalFramerate = FALSE;

	// By default, show all asserts.

	m_unlookPersistDuration		= 30;

	//-----------------------------------------------------------------------------------------------

	// network timing values.  Having these default to 0 would be bad. - BGC
	m_networkFPSHistoryLength = 30;
	m_networkLatencyHistoryLength = 200;
	m_networkRunAheadMetricsTime = 500;
#if defined(GENONLINE)
	m_networkCushionHistoryLength = 10 * LOGICFRAMES_PER_BASEFRAME; // the 333 ms that retail's 10 frames covered
#else
	m_networkCushionHistoryLength = 10;
#endif
	m_networkRunAheadSlack = 10;
	m_networkKeepAliveDelay = 20;
	m_networkDisconnectTime = 5000;
	m_networkPlayerTimeoutTime = 60000;
	m_networkDisconnectScreenNotifyTime = 15000;

	m_isBreakableMovie = FALSE;
	m_breakTheMovie = FALSE;

	setTimeOfDay( m_timeOfDay );

	m_buildMapCache = FALSE;
	m_initialFile.clear();
	m_pendingFile.clear();

	m_simulateReplays.clear();
	m_simulateReplayJobs = SIMULATE_REPLAYS_SEQUENTIAL;

	for (i = LEVEL_FIRST; i <= LEVEL_LAST; ++i)
		m_healthBonus[i] = 1.0f;

	for (i = 0; i < PLAYERTYPE_COUNT; ++i)
	{
		for (j = 0; j < DIFFICULTY_COUNT; ++j)
		{
			m_soloPlayerHealthBonusForDifficulty[i][j] = 1.0f;
		}
	}

	m_defaultStructureRubbleHeight = 1.0f;
	m_weaponBonusSet = newInstance(WeaponBonusSet);

	m_shellMapName.set("Maps\\ShellMap1\\ShellMap1.map");
	m_shellMapOn =TRUE;
#if defined(GENONLINE)


	m_remasterSkipIntro = 0;	// comfort options: skip the start-up logos
	m_remasterSkipIntroSwitch.clear();
	m_remasterLogoIntro = 0;	// logo intro: our logo movie at game start (off when missing)
	m_remasterLogoIntroSwitch.clear();
	m_remasterMasterVolume = 100;	// comfort options: master volume
	m_remasterMasterVolumeSwitch.clear();
#endif
#if defined(GENONLINE) && defined(_DEBUG)
	m_playIntro = FALSE;
#else
	m_playIntro = TRUE;
#endif
#if defined(GENONLINE)

#endif
	m_playSizzle = TRUE;
	m_loadScreenRender = FALSE;

	m_keyboardDefaultScrollFactor = m_keyboardScrollFactor = 0.5f;
	m_drawScrollAnchor = FALSE;
	m_moveScrollAnchor = FALSE;
	m_scrollAmountCutoff = 10.0f;
	m_cameraAdjustSpeed = 0.1f;
	m_enforceMaxCameraHeight = TRUE;

	m_animateWindows = TRUE;

	m_iniCRC = 0;
	m_exeCRC = 0;

	m_movementPenaltyDamageState = BODY_REALLYDAMAGED;

	m_shouldUpdateTGAToDDS = FALSE;

	// Default DoubleClickTime to System double click time.
	m_doubleClickTimeMS = GetDoubleClickTime(); // Note: This is actual MS, not frames.

#ifdef DUMP_PERF_STATS
	m_dumpPerformanceStatistics = FALSE;
  m_dumpStatsAtInterval = FALSE;
  m_statsInterval = 30;
#endif

	m_forceBenchmark = FALSE;	///<forces running of CPU detection benchmark, even on known cpu's.

	m_keyboardCameraRotateSpeed = 0.1f;
#if defined(GENONLINE)
	m_cameraRotateFactor = 0.5f;
	m_cameraPitchFactor = 0.5f;
	m_cameraZoomFactor = 0.5f;
#endif
	m_remasterCameraPitch.clear();	// camera tilt: classic
	m_remasterCameraPitchSwitch.clear();
	m_remasterScrollSpeed.clear();	// scroll speed: classic
	m_remasterScrollSpeedSwitch.clear();
	m_remasterEvenScroll = 0;	// even scroll speed: off
	m_remasterEvenScrollSwitch.clear();
	m_remasterCameraShake = 0;	// smooth camera shake: off (the classic shake)
	m_remasterCameraShakeSwitch.clear();
	m_remasterCameraShakeStrength.clear();	// 100 percent
	m_remasterCameraShakeStrengthSwitch.clear();
	m_remasterCameraShakeDemoFrame = 0;
	m_remasterCameraShakeDemoLevel = 3;
	m_remasterScrollDemo = FALSE;
	m_remasterScrollDemoStart = 300;

	// The INI is not loaded yet, so this resolves from the registry. The base GameData rebuilds it.
	m_userDataDir = BuildUserDataPath();
	CreateDirectory(m_userDataDir.str(), nullptr);

	//-allAdvice feature
	//m_allAdvice = FALSE;

	m_useAlternateMouse = FALSE;
#if RTS_GENERALS
	// disable mouse scrolling in alternate mouse mode, per Harvard 7/15/03
	m_useRightMouseScrollWithAlternateMouse = FALSE;
#else
	m_useRightMouseScrollWithAlternateMouse = TRUE;
#endif
	m_clientRetaliationModeEnabled = TRUE; //On by default.
	m_doubleClickAttackMove = FALSE;

}


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
GlobalData::~GlobalData()
{
	DEBUG_ASSERTCRASH( TheWritableGlobalData->m_next == nullptr, ("~GlobalData: theOriginal is not original") );

#if defined(GENONLINE)
	if (m_weaponBonusSet)
		deleteInstance(m_weaponBonusSet);
#else
	deleteInstance(m_weaponBonusSet);
#endif

	if( m_theOriginal == this )	{
		m_theOriginal = nullptr;
		TheWritableGlobalData = nullptr;
	}

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Bool GlobalData::setTimeOfDay( TimeOfDay tod )
{
	if( tod >= TIME_OF_DAY_COUNT || tod < TIME_OF_DAY_FIRST )
	{
		return FALSE;
	}

	m_timeOfDay = tod;
	// GenOnline @feature arcticdolphin 18/12/2026 The current terrain lights carry the local view's lighting adjustment, the map's own lighting stays as loaded.
	TerrainLighting adjusted[MAX_GLOBAL_LIGHTS];
	MapLightingApply(m_terrainLighting[ tod ], adjusted, MAX_GLOBAL_LIGHTS);
	for (Int i=0; i<MAX_GLOBAL_LIGHTS; i++)
	{	m_terrainAmbient[i] = adjusted[i].ambient;
		m_terrainDiffuse[i] = adjusted[i].diffuse;
		m_terrainLightPos[i] = adjusted[i].lightPos;
	}

	return TRUE;

}

//-------------------------------------------------------------------------------------------------
/** Create a new global data instance to override the existing data set.  The
	* initial values of the newly created instance will be a copy of the current
	* data (or the most recently created override) */
//-------------------------------------------------------------------------------------------------
GlobalData *GlobalData::newOverride()
{
	// TheSuperHackers @info This copy is not implemented in VS6 builds
	GlobalData *overrideData = NEW GlobalData;

	// copy the data from the latest override (TheWritableGlobalData) to the newly created instance
	DEBUG_ASSERTCRASH( TheWritableGlobalData, ("GlobalData::newOverride() - no existing data") );
	*overrideData = *TheWritableGlobalData;

	//
	// link the override to the previously created one, the link order is important here
	// for the reset function, if you change the way things are linked
	// for overrides make sure you update the reset function
	//
	overrideData->m_next = TheWritableGlobalData;

	// set this new instance as the 'most current override' where we will access all data from
	TheWritableGlobalData = overrideData;

	return overrideData;

}

//-------------------------------------------------------------------------------------------------
void GlobalData::init()
{
	m_exeCRC = generateExeCRC();
}

//-------------------------------------------------------------------------------------------------
/** Reset, remove any override data instances and return to just the initial one
	*/
//-------------------------------------------------------------------------------------------------
void GlobalData::reset()
{
	DEBUG_ASSERTCRASH(this == TheWritableGlobalData, ("calling reset on wrong GlobalData"));

	//
	// delete	any data instances that were loaded as an override and set the original
	// global data instance as the singleton TheWritableGlobalData once again
	//
	while (TheWritableGlobalData != GlobalData::m_theOriginal)
	{

		// get next instance
		GlobalData* next = m_next;

		// delete the head of the global data list (the latest override)
		delete TheWritableGlobalData;

		// set next as top
		TheWritableGlobalData = next;

	}

	//
	// we now have the one single global data in TheWritableGlobalData singleton, lets sanity check
	// some of all that
	//
	DEBUG_ASSERTCRASH( TheWritableGlobalData->m_next == nullptr, ("ResetGlobalData: theOriginal is not original") );
	DEBUG_ASSERTCRASH( TheWritableGlobalData == GlobalData::m_theOriginal, ("ResetGlobalData: oops") );

}

//-------------------------------------------------------------------------------------------------
/** Parse GameData entry */
//-------------------------------------------------------------------------------------------------
void GlobalData::parseGameDataDefinition( INI* ini )
{
	if( TheWritableGlobalData && ini->getLoadType() != INI_LOAD_MULTIFILE)
	{

		//
		// if the type of loading we're doing creates override data, we need to
		// be loading into a new override item
		//
		if( ini->getLoadType() == INI_LOAD_CREATE_OVERRIDES )
			TheWritableGlobalData->newOverride();

	}
	else if (!TheWritableGlobalData)
	{

		// we don't have any global data instance at all yet, create one
		TheWritableGlobalData = NEW GlobalData;

	}
	// If we're multifile, then continue loading stuff into the Global Data as normal.

	// parse the ini weapon definition
	ini->initFromINI( TheWritableGlobalData, s_GlobalDataFieldParseTable );

	if( ini->getLoadType() != INI_LOAD_CREATE_OVERRIDES )
	{
		TheWritableGlobalData->m_userDataDir.clear();
		TheWritableGlobalData->m_userDataDir = TheWritableGlobalData->BuildUserDataPath();
		CreateDirectory(TheWritableGlobalData->m_userDataDir.str(), nullptr);
	}

	// override INI values with user preferences
	OptionPreferences optionPref;
	TheWritableGlobalData->m_useAlternateMouse = optionPref.getAlternateMouseModeEnabled();
	TheWritableGlobalData->m_useRightMouseScrollWithAlternateMouse = optionPref.getRightMouseScrollWithAlternateMouseEnabled();
	TheWritableGlobalData->m_clientRetaliationModeEnabled = optionPref.getRetaliationModeEnabled();
	TheWritableGlobalData->m_doubleClickAttackMove = optionPref.getDoubleClickAttackMoveEnabled();
	TheWritableGlobalData->m_jpegQuality = optionPref.getJpegQuality();
	TheWritableGlobalData->m_keyboardScrollFactor = optionPref.getScrollFactor();
	TheWritableGlobalData->m_drawScrollAnchor = optionPref.getDrawScrollAnchor();
	TheWritableGlobalData->m_moveScrollAnchor = optionPref.getMoveScrollAnchor();
	TheWritableGlobalData->m_defaultIP = optionPref.getLANIPAddress();
	TheWritableGlobalData->m_firewallBehavior = optionPref.getFirewallBehavior();
	TheWritableGlobalData->m_firewallPortAllocationDelta = optionPref.getFirewallPortAllocationDelta();
	TheWritableGlobalData->m_firewallPortOverride = optionPref.getFirewallPortOverride();

	TheWritableGlobalData->m_saveCameraInReplay = optionPref.saveCameraInReplays();
	TheWritableGlobalData->m_useCameraInReplay = optionPref.useCameraInReplays();
	TheWritableGlobalData->m_enablePlayerObserver = optionPref.getPlayerObserverEnabled();

	TheWritableGlobalData->m_networkLatencyFontSize = optionPref.getNetworkLatencyFontSize();
	TheWritableGlobalData->m_renderFpsFontSize = optionPref.getRenderFpsFontSize();
	TheWritableGlobalData->m_remasterSmoothMotion = optionPref.getRemasterSmoothMotion();
	TheWritableGlobalData->m_remasterMaxFPS = optionPref.getRemasterMaxFPS();
	TheWritableGlobalData->m_remasterShowLowFPS = optionPref.getRemasterShowLowFPS();
	TheWritableGlobalData->m_remasterVSync = optionPref.getRemasterVSync();
	TheWritableGlobalData->m_remasterHDR = optionPref.getRemasterHDR();
	TheWritableGlobalData->m_remasterDropTextureCopies = optionPref.getRemasterDropTextureCopies();
	TheWritableGlobalData->m_remasterCpuSetsCores = optionPref.getRemasterCpuSetsCores();
	TheWritableGlobalData->m_remasterPostAA = optionPref.getRemasterPostAA();
	TheWritableGlobalData->m_remasterRenderScale = optionPref.getRemasterRenderScale();
	TheWritableGlobalData->m_remasterTonemap = optionPref.getRemasterTonemap();
	TheWritableGlobalData->m_remasterTonemapStrength = optionPref.getRemasterTonemapStrength();
	TheWritableGlobalData->m_remasterBloom = optionPref.getRemasterBloom();
	TheWritableGlobalData->m_remasterBloomStrength = optionPref.getRemasterBloomStrength();
	TheWritableGlobalData->m_remasterBloomThreshold = optionPref.getRemasterBloomThreshold();
	TheWritableGlobalData->m_remasterFilmExposureKey = optionPref.getRemasterFilmExposure();
	TheWritableGlobalData->m_remasterFilmToeKey = optionPref.getRemasterFilmToe();
	TheWritableGlobalData->m_remasterGradeKey = optionPref.getRemasterGrade();
	TheWritableGlobalData->m_remasterEveningSunKey = optionPref.getRemasterEveningSun();
	TheWritableGlobalData->m_remasterCloudShadowsKey = optionPref.getRemasterCloudShadows();
	TheWritableGlobalData->m_remasterBloomScatterKey = optionPref.getRemasterBloomScatter();
	TheWritableGlobalData->m_remasterShadows = optionPref.getRemasterShadows();	// W5/F5 chunk 2
	TheWritableGlobalData->m_remasterShadowQuality = optionPref.getRemasterShadowQuality();
	TheWritableGlobalData->m_remasterShadowDarknessKey = optionPref.getRemasterShadowDarkness();
	TheWritableGlobalData->m_remasterShadowSoftnessKey = optionPref.getRemasterShadowSoftness();	// W5/F5 chunk 3
	TheWritableGlobalData->m_remasterShadowModelKey = optionPref.getRemasterShadowModel();	// W5/F5 chunk 4
	TheWritableGlobalData->m_remasterShadowLengthKey = optionPref.getRemasterShadowLength();
	TheWritableGlobalData->m_remasterShadowInfantryDecalsKey = optionPref.getRemasterShadowInfantryDecals();
	TheWritableGlobalData->m_remasterShadowTerrainKey = optionPref.getRemasterShadowTerrain();
	TheWritableGlobalData->m_remasterSoftParticles = optionPref.getRemasterSoftParticles();	// F6
	TheWritableGlobalData->m_remasterHDTextures = optionPref.getRemasterHDTextures();	// Phase 6
	TheWritableGlobalData->m_remasterSoftParticlesFadeKey = optionPref.getRemasterSoftParticlesFade();
	TheWritableGlobalData->m_remasterSoftParticlesStreaksKey = optionPref.getRemasterSoftParticlesStreaks();
	TheWritableGlobalData->m_remasterSkipIntro = optionPref.getRemasterSkipIntro();	// comfort options
	TheWritableGlobalData->m_remasterLogoIntro = optionPref.getRemasterLogoIntro();	// logo intro
	TheWritableGlobalData->m_remasterMasterVolume = optionPref.getRemasterMasterVolume();
	TheWritableGlobalData->m_remasterSSAO = optionPref.getRemasterSSAO();	// F4 chunk 2
	TheWritableGlobalData->m_remasterSSAOStrengthKey = optionPref.getRemasterSSAOStrength();
	TheWritableGlobalData->m_remasterSSAORadiusKey = optionPref.getRemasterSSAORadius();
	TheWritableGlobalData->m_remasterNormalMaps = optionPref.getRemasterNormalMaps();	// F7 chunk 2
	TheWritableGlobalData->m_remasterNormalMapStrengthKey = optionPref.getRemasterNormalMapStrength();
	TheWritableGlobalData->m_remasterNormalMapTerrain = optionPref.getRemasterNormalMapTerrain();	// F7 chunk 3
	TheWritableGlobalData->m_remasterNormalMapSpecularKey = optionPref.getRemasterNormalMapSpecular();	// F7 chunk 4
	TheWritableGlobalData->m_remasterWater = optionPref.getRemasterWater();	// F8
	TheWritableGlobalData->m_remasterWaterClarityKey = optionPref.getRemasterWaterClarity();
	TheWritableGlobalData->m_remasterWaterWavesKey = optionPref.getRemasterWaterWaves();
	TheWritableGlobalData->m_remasterWaterReflectionKey = optionPref.getRemasterWaterReflectionStrength();
	TheWritableGlobalData->m_remasterWaterFoamKey = optionPref.getRemasterWaterFoam();	// F8 chunk 3
	TheWritableGlobalData->m_remasterWaterReflectionModeKey = optionPref.getRemasterWaterReflection();
	TheWritableGlobalData->m_remasterWaterQualityKey = optionPref.getRemasterWaterQuality();
	TheWritableGlobalData->m_remasterTaa = optionPref.getRemasterTAA();	// F9
	TheWritableGlobalData->m_remasterSmoothShading = optionPref.getRemasterSmoothShading();	// shade (plan B)
	TheWritableGlobalData->m_remasterHDModels = optionPref.getRemasterHDModels();	// shade (plan E)
	TheWritableGlobalData->m_remasterHDUnits = optionPref.getRemasterHDUnits();	// HD unit models
	TheWritableGlobalData->m_remasterUpgradeParts = optionPref.getRemasterUpgradeParts();	// upgrade parts
	TheWritableGlobalData->m_remasterGlowTracers = optionPref.getRemasterGlowTracers();	// glowing tracers
	TheWritableGlobalData->m_remasterSkyAmbient = optionPref.getRemasterSkyAmbient();	// sky ambient
	TheWritableGlobalData->m_remasterAlphaToCoverage = optionPref.getRemasterAlphaToCoverage();	// smooth cut-out edges
	TheWritableGlobalData->m_remasterTeamGlow = optionPref.getRemasterTeamGlow();	// team colour glow
	TheWritableGlobalData->m_remasterGroundParticles = optionPref.getRemasterGroundParticles();	// ground particles
	TheWritableGlobalData->m_remasterBlowingSand = optionPref.getRemasterBlowingSand();	// wind: blowing sand
	TheWritableGlobalData->m_remasterSmokeShadows = optionPref.getRemasterSmokeShadows();	// smoke shadows
	TheWritableGlobalData->m_remasterSmokeCap = optionPref.getRemasterSmokeCap();	// extra smoke budget
	TheWritableGlobalData->m_remasterRoadWheels = optionPref.getRemasterRoadWheels();	// road wheels
	TheWritableGlobalData->m_remasterBuildingDebris = optionPref.getRemasterBuildingDebris();	// building break-up
	TheWritableGlobalData->m_remasterTankDeaths = optionPref.getRemasterTankDeaths();	// tank deaths
	TheWritableGlobalData->m_remasterBattleScars = optionPref.getRemasterBattleScars();	// battle scars
	TheWritableGlobalData->m_remasterSmoothShroud = optionPref.getRemasterSmoothShroud();	// smooth fog-of-war edge
	TheWritableGlobalData->m_remasterSharpHUD = optionPref.getRemasterSharpHUD();	// sharp interface (drawing only)
	TheWritableGlobalData->m_remasterClassicHealthBars = optionPref.getRemasterClassicHealthBars();	// old HP bars (drawing only)
	TheWritableGlobalData->m_remasterModernMenu = optionPref.getRemasterModernMenu();	// modern shell menus (drawing only)
	TheWritableGlobalData->m_remasterHUDScale = optionPref.getRemasterHUDScale();	// on-unit marker size in percent (drawing only)
	TheWritableGlobalData->m_remasterBattleScarsLife = optionPref.getRemasterBattleScarsLife();
	TheWritableGlobalData->m_remasterBattleScarsMax = optionPref.getRemasterBattleScarsMax();
	TheWritableGlobalData->m_remasterRagdolls = optionPref.getRemasterRagdolls();	// ragdolls
	RemasterRules::setOptionMineFix(optionPref.getRemasterMineFix() != 0);	// mine fix wish for single-player skirmish (RemasterRules decides per match)
	TheWritableGlobalData->m_remasterRain = optionPref.getRemasterRain();	// weather: rain
	TheWritableGlobalData->m_remasterSnowFX = optionPref.getRemasterSnowFX();	// upgraded snow
	TheWritableGlobalData->m_remasterWaterWakes = optionPref.getRemasterWaterWakes();	// water wakes and splashes
	TheWritableGlobalData->m_remasterRotorWash = optionPref.getRemasterRotorWash();	// helicopter rotor wash
	TheWritableGlobalData->m_remasterWaterRainRipples = optionPref.getRemasterWaterRainRipples();	// rain ripples on water
	TheWritableGlobalData->m_remasterWaterRefraction = optionPref.getRemasterWaterRefraction();	// water refraction
	TheWritableGlobalData->m_remasterWaterCaustics = optionPref.getRemasterWaterCaustics();	// underwater light (caustics)
	TheWritableGlobalData->m_remasterShoreWaves = optionPref.getRemasterShoreWaves();	// shoreline waves
	TheWritableGlobalData->m_remasterTaaStabilityKey = optionPref.getRemasterTaaStability();
	TheWritableGlobalData->m_remasterTaaSharpenKey = optionPref.getRemasterTaaSharpen();
	TheWritableGlobalData->m_remasterSmoothWheels = optionPref.getRemasterSmoothWheels();	// draw track
	TheWritableGlobalData->m_remasterSmoothAnimations = optionPref.getRemasterSmoothAnimations();
	TheWritableGlobalData->m_remasterSuspensionKey = optionPref.getRemasterSuspension();
	TheWritableGlobalData->m_remasterLitParticles = optionPref.getRemasterLitParticles();	// fx track
	TheWritableGlobalData->m_remasterLitParticlesStrengthKey = optionPref.getRemasterLitParticlesStrength();
	TheWritableGlobalData->m_remasterParticleDensityKey = optionPref.getRemasterParticleDensity();
	TheWritableGlobalData->m_remasterParticleFireLightKey = optionPref.getRemasterParticleFireLight();
	TheWritableGlobalData->m_remasterSceneLights = optionPref.getRemasterSceneLights();
	TheWritableGlobalData->m_remasterSceneLightsStrengthKey = optionPref.getRemasterSceneLightsStrength();
	TheWritableGlobalData->m_remasterFogKey = optionPref.getRemasterFog();	// fog track
	TheWritableGlobalData->m_remasterHeatHaze = optionPref.getRemasterHeatHaze();	// heat haze
	TheWritableGlobalData->m_remasterSkyDome = optionPref.getRemasterSkyDome();	// sky track
	TheWritableGlobalData->m_remasterAutoTrim = optionPref.getRemasterAutoTrim();	// smooth track: effect trimming
	TheWritableGlobalData->m_remasterSceneLightsShadows = optionPref.getRemasterSceneLightsShadows();
	TheWritableGlobalData->m_remasterSteadyLightPulses = optionPref.getRemasterSteadyLightPulses();
	TheWritableGlobalData->m_remasterRenderer = optionPref.getRemasterRenderer();
	TheWritableGlobalData->m_remasterD3D8Library = optionPref.getRemasterD3D8Library();
	TheWritableGlobalData->m_systemTimeFontSize = optionPref.getSystemTimeFontSize();
	TheWritableGlobalData->m_gameTimeFontSize = optionPref.getGameTimeFontSize();
	TheWritableGlobalData->m_playerInfoListFontSize = optionPref.getPlayerInfoListFontSize();
	TheWritableGlobalData->m_showMoneyPerMinute = optionPref.getShowMoneyPerMinute();
	TheWritableGlobalData->m_gameWindowTransitionSpeedMultiplier = optionPref.getGameWindowTransitionSpeedMultiplier();
#if defined(GENONLINE)
#if defined(GENONLINE)
	TheWritableGlobalData->m_remasterCameraPitch = optionPref.getRemasterCameraPitch();	// camera tilt (view only)
	TheWritableGlobalData->m_remasterScrollSpeed = optionPref.getRemasterScrollSpeed();	// scroll speed (view only)
	TheWritableGlobalData->m_remasterEvenScroll = optionPref.getRemasterEvenScroll();	// even scroll speed (view only)
	TheWritableGlobalData->m_remasterCameraShake = optionPref.getRemasterCameraShake();	// smooth camera shake (drawing camera only)
	TheWritableGlobalData->m_remasterCameraShakeStrength = optionPref.getRemasterCameraShakeStrength();
	// The camera factors and the observer overlay settings come from settings.client.json.
	TheWritableGlobalData->applyGenOnlineClientSettings();
#endif
	TheWritableGlobalData->m_antiAliasLevel = optionPref.getAntiAliasing();

#if !defined(GENONLINE_DISABLE_TEXTURE_FILTERING_AND_AA)
	TheWritableGlobalData->m_textureFilteringMode = optionPref.getTextureFilterMode();
	TheWritableGlobalData->m_textureAnisotropyLevel = optionPref.getTextureAnisotropyLevel();
#endif

	Int val=optionPref.getGammaValue();
#else

	TheWritableGlobalData->m_antiAliasLevel = optionPref.getAntiAliasing();
	TheWritableGlobalData->m_textureFilteringMode = optionPref.getTextureFilterMode();
	TheWritableGlobalData->m_textureAnisotropyLevel = optionPref.getTextureAnisotropyLevel();

	Int val=optionPref.getGammaValue();
#endif
	//generate a value between 0.6 and 2.0.
	if (val < 50)
	{
		//darker gamma
		if (val <= 0)
			TheWritableGlobalData->m_displayGamma = 0.6f;
		else
			TheWritableGlobalData->m_displayGamma=1.0f-(0.4f) * (Real)(50-val)/50.0f;
	}
	else
	if (val > 50)
		TheWritableGlobalData->m_displayGamma=1.0f+(1.0f) * (Real)(val-50)/50.0f;

	Int xres,yres;
	optionPref.getResolution(&xres, &yres);

	TheWritableGlobalData->m_xResolution = xres;
	TheWritableGlobalData->m_yResolution = yres;
}
#if defined(GENONLINE)

#endif
#if defined(GENONLINE)
//-------------------------------------------------------------------------------------------------
void GlobalData::applyGenOnlineClientSettings()
{
	const GenOnlineSettings& genOnlineSettings = GenOnlineServicesManager::Settings;
	m_cameraRotateFactor = genOnlineSettings.Camera_GetRotateFactor();
	m_cameraPitchFactor = genOnlineSettings.Camera_GetPitchFactor();
	m_cameraZoomFactor = genOnlineSettings.Camera_GetZoomFactor();
	m_observerStatsFontSize = genOnlineSettings.Observer_GetStatsFontSize();
	m_observerNotificationFontSize = genOnlineSettings.Observer_GetNotificationFontSize();
	m_observerNotificationSpecialPowerUsage = genOnlineSettings.Observer_NotificationSpecialPowerUsage();
	m_observerNotificationSpecialPowerPurchase = genOnlineSettings.Observer_NotificationSpecialPowerPurchase();
	m_observerNotificationMilestone = genOnlineSettings.Observer_NotificationMilestone();
	// GenOnline @feature arcticdolphin 01/12/2026 The display mode of the Options menu applies before the display exists, a command line choice wins.
	if (TheDisplay == nullptr && genOnlineSettings.Display_HasWindowed() && !GenOnlineSettings::Display_CommandLineChoosesMode())
		m_windowed = genOnlineSettings.Display_Windowed();
}
#endif

void GlobalData::parseCustomDefinition()
{
	if (addon::HasFullviewportDat())
	{
		// TheSuperHackers @tweak xezon 03/08/2025 Force full viewport for 'Control Bar Pro' Addons like GenTool did it.
		m_viewportHeightScale = 1.0f;
	}
}

UnsignedInt GlobalData::generateExeCRC()
{
	DEBUG_ASSERTCRASH(TheFileSystem != nullptr, ("TheFileSystem is null"));

	// lets CRC the executable!  Whee!
	const Int blockSize = 65536;
	CRC exeCRC;
	File *fp;
	// TheSuperHackers @tweak SkyAero/xezon 27/05/2025
	// Simulate the EXE's CRC value to force Network and Replay compatibility with another build.
#if (defined(_MSC_VER) && _MSC_VER < 1300) && RETAIL_COMPATIBLE_CRC

#define GENERALSMD_104_CD_EXE_CRC    0x3b6fb2cfu
#define GENERALSMD_104_STEAM_EXE_CRC 0xf6a4221bu
#define GENERALSMD_104_EAAPP_EXE_CRC 0xc4181eb9u

	exeCRC.set(GENERALSMD_104_CD_EXE_CRC);
	DEBUG_LOG(("Fake EXE CRC is 0x%8.8X", exeCRC.get()));

#else
	{
		Char buffer[ _MAX_PATH ];
		GetModuleFileName( nullptr, buffer, sizeof( buffer ) );
		fp = TheFileSystem->openFile(buffer, File::READ | File::BINARY);
		if (fp != nullptr) {
			unsigned char crcBlock[blockSize];
			Int amtRead = 0;
			while ( (amtRead=fp->read(crcBlock, blockSize)) > 0 )
			{
				exeCRC.computeCRC(crcBlock, amtRead);
			}
			DEBUG_LOG(("EXE CRC is 0x%8.8X", exeCRC.get()));
			fp->close();
			fp = nullptr;
		}
		else {
			DEBUG_CRASH(("Executable file has failed to open"));
		}
	}
#endif

	UnsignedInt version = 0;
	if (TheVersion)
	{
		version = TheVersion->getVersionNumber();
		exeCRC.computeCRC( &version, sizeof(UnsignedInt) );
	}
	// Add in MP scripts to the EXE CRC, since the game will go out of sync if they change
	fp = TheFileSystem->openFile("Data\\Scripts\\SkirmishScripts.scb", File::READ | File::BINARY);
	if (fp != nullptr) {
		unsigned char crcBlock[blockSize];
		Int amtRead = 0;
		while ( (amtRead=fp->read(crcBlock, blockSize)) > 0 )
		{
			exeCRC.computeCRC(crcBlock, amtRead);
		}
		fp->close();
		fp = nullptr;
	}
	fp = TheFileSystem->openFile("Data\\Scripts\\MultiplayerScripts.scb", File::READ | File::BINARY);
	if (fp != nullptr) {
		unsigned char crcBlock[blockSize];
		Int amtRead = 0;
		while ( (amtRead=fp->read(crcBlock, blockSize)) > 0 )
		{
			exeCRC.computeCRC(crcBlock, amtRead);
		}
		fp->close();
		fp = nullptr;
	}

	DEBUG_LOG(("EXE+Version(%d.%d)+SCB CRC is 0x%8.8X", version >> 16, version & 0xffff, exeCRC.get()));

	return exeCRC.get();
}

// 0 Hour Remastered (mods): the saves and the skirmish setup of a mod name its own units and armies, so they are kept in
// UserData\ModData\<mod>\ and the normal game's stay as they are.
AsciiString GlobalData::getRemasterModUserPath(const Char *leaf) const
{
	AsciiString path;
	if (m_remasterModName.isNotEmpty())
	{
		path = getPath_UserData();
		path.concat("ModData");
		CreateDirectory(path.str(), nullptr);
		path.concat('\\');
		path.concat(m_remasterModName);
		CreateDirectory(path.str(), nullptr);
		path.format("ModData\\%s\\", m_remasterModName.str());
	}
	path.concat(leaf);
	return path;
}

// 0 Hour Remastered (glowing tracers): is the switch on? Options.ini RemasterGlowTracers, overridden by -remasterGlowTracers
// on|off. Asked by the tracer drawing code only (W3DTracerDraw); never by game logic. Always off without a picture (headless).
bool RemasterGlowTracers_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterGlowTracersSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterGlowTracers != 0;
}

// 0 Hour Remastered (sky ambient): is the switch on? Options.ini RemasterSkyAmbient, overridden by -remasterSkyAmbient on|off. Asked by
// drawing code only; never by game logic. Always off without a picture (headless).
bool RemasterSkyAmbient_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterSkyAmbientSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterSkyAmbient != 0;
}

// 0 Hour Remastered (smooth cut-out edges): is the switch on? Options.ini RemasterAlphaToCoverage, overridden by -remasterAlphaToCoverage on|off. Asked by
// drawing code only; never by game logic. Always off without a picture (headless).
bool RemasterAlphaToCoverage_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterAlphaToCoverageSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterAlphaToCoverage != 0;
}

// 0 Hour Remastered (team colour glow): is the switch on? Options.ini RemasterTeamGlow, overridden by -remasterTeamGlow on|off. Asked by
// drawing code only; never by game logic. Always off without a picture (headless).
bool RemasterTeamGlow_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterTeamGlowSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterTeamGlow != 0;
}

// 0 Hour Remastered (ground particles): is the switch on? Options.ini RemasterGroundParticles, overridden by -remasterGroundParticles on|off. Asked by
// drawing code only; never by game logic. Always off without a picture (headless).
bool RemasterGroundParticles_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterGroundParticlesSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterGroundParticles != 0;
}

// 0 Hour Remastered (wind): blowing sand on? Options.ini RemasterBlowingSand, overridden by -remasterBlowingSand on|off. Asked by
// drawing code only; never by game logic. Always off without a picture (headless).
bool RemasterBlowingSand_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterBlowingSandSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterBlowingSand != 0;
}

// 0 Hour Remastered (smoke shadows): Options.ini RemasterSmokeShadows, overridden by -remasterSmokeShadows on|off|log (log = on +
// a count line every 10 s). Returns 0 off, 1 on, 2 on with log. Asked by drawing code only; never by game logic. Off headless.
int RemasterSmokeShadows_Mode()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return 0;
	const AsciiString& sw = TheGlobalData->m_remasterSmokeShadowsSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("log") == 0)
			return 2;
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return 1;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return 0;
	}
	return TheGlobalData->m_remasterSmokeShadows != 0 ? 1 : 0;
}

// 0 Hour Remastered (extra smoke budget): Options.ini RemasterSmokeCap, overridden by -remasterSmokeCap on|off. Asked by drawing
// code only (it sets the budget the client particle code uses); never by game logic. Off headless.
bool RemasterSmokeCap_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterSmokeCapSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterSmokeCap != 0;
}

static Bool isValidUserDataLeafName(const AsciiString& name)
{
	if (name.isEmpty() || strcmp(name.str(), ".") == 0 || strstr(name.str(), "..") != nullptr)
	{
		return FALSE;
	}

	// skip the trail byte of a double byte character, it can be 0x5C
	for (const unsigned char* c = (const unsigned char*)name.str(); *c != '\0'; ++c)
	{
		if (IsDBCSLeadByte(*c) && c[1] != '\0')
		{
			++c;
		}
		else if (*c == '\\' || *c == '/' || *c == ':')
		{
			return FALSE;
		}
	}

	return TRUE;
}

AsciiString GlobalData::BuildUserDataPath()
{
#if RTS_REMASTER_PORTABLE
	// 0 Hour Remastered portable mode: Options.ini, replays, saves, maps and Generals Online data
	// live in <exe folder>\UserData, never in the retail/GO "Documents\...Zero Hour Data" folder.
	// Both callers (the constructor and the base GameData) create the folder.
	{
		AsciiString portableDir = GetRemasterExeDirectory();
		portableDir.concat("UserData\\");
		return portableDir;
	}
#else
#ifdef _UNIX
	// GenOnline @feature bobtista 28/04/2026 Non-Windows user data
	// directory. Adapted from fbraz3/GeneralsX (Bender 01/04/2026).
	//   macOS: ~/Library/Application Support/Command and Conquer Generals Zero Hour Data/
	//   Linux: $XDG_DATA_HOME/Command and Conquer Generals Zero Hour Data/
	//          (falls back to ~/.local/share/...)
	// GenOnline @fix bobtista 05/12/2026 Pick the leaf like Windows: INI first, then registry, then the default.
	AsciiString leafName = m_userDataLeafName;
	if (!isValidUserDataLeafName(leafName))
	{
		if (!GetStringFromRegistry("", "UserDataLeafName", leafName) || !isValidUserDataLeafName(leafName))
		{
			leafName = "Command and Conquer Generals Zero Hour Data";
		}
	}

	std::filesystem::path basePath;
	const char *home = getenv("HOME");

#ifdef __APPLE__
	if (home != nullptr && home[0] != '\0')
	{
		basePath = std::filesystem::path(home) / "Library" / "Application Support";
	}
#else
	const char *xdgDataHome = getenv("XDG_DATA_HOME");
	if (xdgDataHome != nullptr && xdgDataHome[0] != '\0')
	{
		basePath = std::filesystem::path(xdgDataHome);
	}
	else if (home != nullptr && home[0] != '\0')
	{
		basePath = std::filesystem::path(home) / ".local" / "share";
	}
#endif

	if (basePath.empty())
	{
		basePath = ".";
	}

	std::filesystem::path fullPath = basePath / leafName.str();
	std::error_code ec;
	std::filesystem::create_directories(fullPath, ec);

	AsciiString userDataDir = fullPath.string().c_str();
	if (!userDataDir.endsWith("/"))
	{
		userDataDir.concat('/');
	}

	return userDataDir;
#else
#if defined(_MSC_VER) && (_MSC_VER < 1300)
	// VC6 lacks FOLDERID_Documents and KF_FLAG_DEFAULT
	const GUID FOLDERID_Documents = { 0xFDD39AD0, 0x238F, 0x46AF, 0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7 };
	const DWORD KF_FLAG_DEFAULT = 0;
#endif

	typedef HRESULT(WINAPI* PFN_SHGetKnownFolderPath)(const GUID& rfid, DWORD dwFlags, HANDLE hToken, PWSTR* ppszPath);

	AsciiString myDocumentsDirectory;
	HMODULE shell32module = GetModuleHandleA("shell32.dll");
	PFN_SHGetKnownFolderPath pSHGetKnownFolderPath = nullptr;

	// TheSuperHackers @bugfix Mauller 20/03/2026 Fix the handling of folder redirection
	// OneDrive and Group Policy folder redirection is better supported by SHGetKnownFolderPath()
	// SHGetKnownFolderPath() is only supported in windows Vista onwards so we check for it being available
	if (shell32module) {
		pSHGetKnownFolderPath = (PFN_SHGetKnownFolderPath)GetProcAddress(shell32module, "SHGetKnownFolderPath");
	}

	if (pSHGetKnownFolderPath) {
		PWSTR pszPath = nullptr;
		HRESULT hr = pSHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &pszPath);

		if (SUCCEEDED(hr) && pszPath) {
#if defined(GENONLINE)
			myDocumentsDirectory = widePathToFileApiPath(pszPath);
#else
			myDocumentsDirectory.translate(pszPath);
#endif
			CoTaskMemFree(pszPath);
		}
	}
	else {
#if defined(GENONLINE)
		wchar_t temp[_MAX_PATH + 1];
		if (SHGetSpecialFolderPathW(nullptr, temp, CSIDL_PERSONAL, true)) {
			myDocumentsDirectory = widePathToFileApiPath(temp);
#else
		char temp[_MAX_PATH + 1];
		if (SHGetSpecialFolderPath(nullptr, temp, CSIDL_PERSONAL, true)) {
			myDocumentsDirectory = temp;
#endif
		}
	}

	if (!myDocumentsDirectory.isEmpty()) {
		// Now build the full path string
		if (!myDocumentsDirectory.endsWith("\\"))
			myDocumentsDirectory.concat('\\');

		// INI first, then registry, then the default
		AsciiString leafName = m_userDataLeafName;
		if (!isValidUserDataLeafName(leafName))
		{
			if (!GetStringFromRegistry("", "UserDataLeafName", leafName) || !isValidUserDataLeafName(leafName))
			{
				// Use something, anything
				// [MH] had to remove this, otherwise mapcache build step won't run... DEBUG_CRASH( ( "Could not find registry key UserDataLeafName; defaulting to \"Command and Conquer Generals Zero Hour Data\" " ) );
				leafName = "Command and Conquer Generals Zero Hour Data";
			}
		}

		myDocumentsDirectory.concat(leafName);
		if (!myDocumentsDirectory.endsWith("\\"))
			myDocumentsDirectory.concat('\\');
	}

	return myDocumentsDirectory;
#endif // _UNIX
#endif // RTS_REMASTER_PORTABLE
}

// 0 Hour Remastered (comfort options): skip the start-up logos? Options.ini RemasterSkipIntro, overridden by
// -remasterSkipIntro on|off. Asked once by the intro screen code (Intro); never by game logic.
bool RemasterSkipIntro_On()
{
	if (TheGlobalData == nullptr)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterSkipIntroSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterSkipIntro != 0;
}

// 0 Hour Remastered (logo intro): play our logo movie once at game start? Options.ini RemasterLogoIntro, overridden by
// -remasterLogoIntro on|off. Asked once by the intro screen code (Intro); never by game logic.
bool RemasterLogoIntro_On()
{
	if (TheGlobalData == nullptr)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterLogoIntroSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterLogoIntro != 0;
}

// 0 Hour Remastered (comfort options): the master volume, 0..100. Options.ini RemasterMasterVolume, overridden by
// -remasterMasterVolume <0..100>. Asked by the sound output code only (OpenAL listener, movie sound); never by game logic.
int RemasterMasterVolume_Percent()
{
	if (TheGlobalData == nullptr)
		return 100;
	int percent = TheGlobalData->m_remasterMasterVolume;
	const AsciiString& sw = TheGlobalData->m_remasterMasterVolumeSwitch;
	if (sw.isNotEmpty())
		RemasterMasterVolume_ParsePercent(sw.str(), percent);
	return percent < 0 ? 0 : (percent > 100 ? 100 : percent);
}

float RemasterMasterVolume_Gain()
{
	return RemasterMasterVolume_GainFromPercent(RemasterMasterVolume_Percent());
}

// 0 Hour Remastered (comfort options, camera): the camera tilt, scroll speed and even-scroll settings. Options.ini
// RemasterCameraPitch / RemasterScrollSpeed / RemasterEvenScroll, each overridden by its command line switch when that
// is readable. Asked by the view (W3DView) and the scroll code (LookAtXlat) only; never by game logic.
float RemasterCamera_PitchDegrees()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return 0.0f;
	if (TheGlobalData->m_remasterCameraPitchSwitch.isNotEmpty())
	{
		const AsciiString& sw = TheGlobalData->m_remasterCameraPitchSwitch;
		if (sw.compareNoCase("classic") == 0 || sw.compareNoCase("off") == 0)
			return 0.0f;
		const float fromSwitch = RemasterCamera_PitchKey(sw.str());
		if (fromSwitch > 0.0f)
			return fromSwitch;
	}
	return RemasterCamera_PitchKey(TheGlobalData->m_remasterCameraPitch.str());
}

float RemasterCamera_ScrollSpeed()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return 1.0f;
	if (TheGlobalData->m_remasterScrollSpeedSwitch.isNotEmpty())
	{
		// an unreadable switch gives -1 here and falls through to the Options.ini value
		const float percent = RemasterCamera_StrictNumber(TheGlobalData->m_remasterScrollSpeedSwitch.str(), -1.0f,
			REMASTER_SCROLL_MIN_PERCENT, REMASTER_SCROLL_MAX_PERCENT);
		if (percent > 0.0f)
			return RemasterCamera_ScrollKey(TheGlobalData->m_remasterScrollSpeedSwitch.str());
	}
	return RemasterCamera_ScrollKey(TheGlobalData->m_remasterScrollSpeed.str());
}

bool RemasterCamera_EvenScroll()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterEvenScrollSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterEvenScroll != 0;
}

// 0 Hour Remastered (explosion polish, camera shake): is the smooth shake on, and how strong? Options.ini RemasterCameraShake /
// RemasterCameraShakeStrength, each overridden by its command line switch when that is readable. Asked by the view
// (W3DView) only; never by game logic. Off in a headless run.
bool RemasterCameraShake_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterCameraShakeSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterCameraShake != 0;
}

float RemasterCameraShake_Strength()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return 1.0f;
	const AsciiString& sw = TheGlobalData->m_remasterCameraShakeStrengthSwitch;
	if (sw.isNotEmpty())
	{
		// an unreadable switch falls through to the Options.ini value
		const char* text = sw.str();
		char* endp = nullptr;
		const double v = strtod(text, &endp);
		if (endp != text && *endp == 0 && v >= 0.0 && v <= (double)REMASTER_SHAKE_STRENGTH_MAX_PERCENT)
			return RemasterCameraShake_StrengthKey(text);
	}
	return RemasterCameraShake_StrengthKey(TheGlobalData->m_remasterCameraShakeStrength.str());
}

// 0 Hour Remastered (smooth shroud): is the switch on? Options.ini RemasterSmoothShroud, overridden by -remasterSmoothShroud
// on|off. Asked by the shroud drawing code only (W3DShroud); never by game logic.
bool RemasterSmoothShroud_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterSmoothShroudSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterSmoothShroud != 0;
}

// Zero Hour Remastered (sharp interface): is the switch on, and how large are the on-unit markers (percent)? Options.ini
// RemasterSharpHUD / RemasterHUDScale, each overridden by -remasterSharpHUD on|off / -remasterHUDScale <percent>. Asked by
// client drawing code only (health bars, chevrons, pips, cursor, interface art); never by game logic.
bool RemasterSharpHUD_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	return RemasterSharpHUD::parseOnOff(TheGlobalData->m_remasterSharpHUDSwitch.str(), TheGlobalData->m_remasterSharpHUD != 0);
}

// Zero Hour Remastered (old HP bars): is the switch on? Options.ini RemasterClassicHealthBars (Off when missing), overridden
// by -remasterClassicHealthBars on|off. Off = Generals Online 2026.12.4's unit health bars, pips and chevrons; On = ours
// from before the merge. Asked by client drawing code only (Drawable.cpp, InGameUI.cpp); never by game logic.
bool RemasterClassicHealthBars_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	return RemasterSharpHUD::parseOnOff(TheGlobalData->m_remasterClassicHealthBarsSwitch.str(), TheGlobalData->m_remasterClassicHealthBars != 0);
}

// Zero Hour Remastered (modern menus): is the switch on? Options.ini RemasterModernMenu (On when missing), overridden by
// -remasterModernMenu on|off. Asked by the shell menu drawing code only (push buttons, grid frame, panel borders, the
// "Generals" face of menu WNDs); never by game logic.
bool RemasterModernMenu_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterModernMenuSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("yes") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0 || sw.compareNoCase("no") == 0)
			return false;
	}
	return TheGlobalData->m_remasterModernMenu != 0;
}

int RemasterSharpHUD_ScalePercent()
{
	if (TheGlobalData == nullptr)
		return RemasterSharpHUD::SCALE_DEFAULT_PERCENT;
	const int fromFile = RemasterSharpHUD::parseScalePercent(TheGlobalData->m_remasterHUDScale.str());
	return RemasterSharpHUD::parseScalePercent(TheGlobalData->m_remasterHUDScaleSwitch.str(), fromFile);
}

// 0 Hour Remastered (sky track): is the switch on? Options.ini RemasterSkyDome, overridden by -remasterSkyDome on|off.
// Asked by the renderer features' set-up only (client drawing); never by game logic.
bool RemasterSkyDome_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterSkyDomeSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterSkyDome != 0;
}

// 0 Hour Remastered (heat haze): is the switch on? Options.ini RemasterHeatHaze, overridden by -remasterHeatHaze on|off.
// Asked by the renderer features' set-up only (client drawing); never by game logic.
bool RemasterHeatHaze_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterHeatHazeSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("log") == 0)	// log: on, with the test jobs' extra log lines
			return true;
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterHeatHaze != 0;
}

// 0 Hour Remastered (battle scars): is the switch on? Options.ini RemasterBattleScars, overridden by -remasterBattleScars
// on|off. Asked by client drawing code only (effect lists, terrain scorch drawing); never by game logic. Not cached: both
// values are set before the first effect plays, and a string compare per call is nothing.
bool RemasterBattleScars_On()
{
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return false;
	const AsciiString& sw = TheGlobalData->m_remasterBattleScarsSwitch;
	if (sw.isNotEmpty())
	{
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("log") == 0)
			return true;	// "log" = on (the other battle scar parts use it for extra log lines)
		if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			return false;
	}
	return TheGlobalData->m_remasterBattleScars != 0;
}
