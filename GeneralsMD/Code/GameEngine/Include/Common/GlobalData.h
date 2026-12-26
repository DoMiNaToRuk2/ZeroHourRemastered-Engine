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

// FILE: GlobalData.h /////////////////////////////////////////////////////////////////////////////
// Global data used by both the client and logic
// Author: trolfs, Michae Booth, Colin Day, April 2001
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#if defined(GENONLINE)
#include "AdaptiveQualityLevels.h"
#endif
#include "Common/GameCommon.h"	// ensure we get DUMP_PERF_STATS, or not
#include "Common/AsciiString.h"
#include "Common/GameType.h"
#include "Common/GameMemory.h"
#include "Common/SubsystemInterface.h"
#include "GameClient/Color.h"
#include "Common/STLTypedefs.h"
#include "Common/Money.h"

// FORWARD DECLARATIONS ///////////////////////////////////////////////////////////////////////////
struct FieldParse;
#if defined(GENONLINE)
extern "C" int GGC_GetBgfxShadowMapEnabled();
#endif
enum _TerrainLOD CPP_11(: Int);
class CommandLine;
class GlobalData;
class INI;
class WeaponBonusSet;
enum BodyDamageType CPP_11(: Int);
enum AIDebugOptions CPP_11(: Int);

// PUBLIC /////////////////////////////////////////////////////////////////////////////////////////

constexpr const Int MAX_GLOBAL_LIGHTS = 3;
constexpr const Int SIMULATE_REPLAYS_SEQUENTIAL = -1;

//-------------------------------------------------------------------------------------------------
// Command-line parsing state is stored here instead of in CommandLine because
// the parsing result belongs to the GlobalData instance created during startup.
class CommandLineData
{
	friend class CommandLine;
	friend class GlobalData;

	CommandLineData()
		: m_hasParsedCommandLineForStartup(false)
		, m_hasParsedCommandLineForEngineInit(false)
	{}

	Bool m_hasParsedCommandLineForStartup;
	Bool m_hasParsedCommandLineForEngineInit;
	BoolVector m_parsedArguments;
};

//-------------------------------------------------------------------------------------------------
/** Global data container class
  *	Defines all global game data used by the system
	* @todo Change this entire system. Otherwise this will end up a huge class containing tons of variables,
	* and will cause re-compilation dependencies throughout the code base.
  * OOPS -- TOO LATE! :) */
//-------------------------------------------------------------------------------------------------
class GlobalData : public SubsystemInterface
{

public:

	GlobalData();
	virtual ~GlobalData() override;

	virtual void init() override;
	virtual void reset() override;
	virtual void update() override { }

	Bool setTimeOfDay( TimeOfDay tod );		///< Use this function to set the Time of day;

	static void parseGameDataDefinition( INI* ini );
#if defined(GENONLINE)

	// the options with the adaptive quality reduction applied, for the renderers. The bgfx sun shadow map replaces the
	// 3D and 2D shadows, so they are not drawn while it is on.
	Bool drawsHeatEffects() const { return m_useHeatEffects && !AdaptiveQualityLevels::heatEffectsOff(m_adaptiveQualityLevel); }
	Bool drawsShadowVolumes() const { return m_useShadowVolumes && !AdaptiveQualityLevels::shadowVolumesOff(m_adaptiveQualityLevel) && GGC_GetBgfxShadowMapEnabled() == 0; }
	Bool drawsShadowDecals() const { return m_useShadowDecals && !AdaptiveQualityLevels::shadowDecalsOff(m_adaptiveQualityLevel) && GGC_GetBgfxShadowMapEnabled() == 0; }
	Int getEffectiveMaxParticleCount() const { return AdaptiveQualityLevels::particleCap(m_maxParticleCount, m_adaptiveQualityLevel); }
#endif
	void parseCustomDefinition();
#if defined(GENONLINE)
	void applyGenOnlineClientSettings();
#endif

	//-----------------------------------------------------------------------------------------------
	struct TerrainLighting
	{
		RGBColor ambient;
		RGBColor diffuse;
		Coord3D lightPos;
	};

	//-----------------------------------------------------------------------------------------------
	//-----------------------------------------------------------------------------------------------
	//-----------------------------------------------------------------------------------------------

	CommandLineData m_commandLineData;

	AsciiString m_mapName;  ///< hack for now, this whole this is going away
	AsciiString m_moveHintName;
	Bool m_useTrees;
	Bool m_useTreeSway;
	Bool m_useDrawModuleLOD;
	Bool m_useHeatEffects;
#if defined(GENONLINE)
	Int m_adaptiveQualityLevel;	///< client only reduction on top of the options below, set by the adaptive quality and never saved.
#endif
	Bool m_useFpsLimit;
	Bool m_dumpAssetUsage;
	Int m_framesPerSecondLimit;
	Int	m_chipSetType;	///<See W3DShaderManager::ChipsetType for options

	// TheSuperHackers @feature helmutbuhler 11/04/2025
	// Run game without graphics, input or audio.
	Bool m_headless;

#if defined(GENONLINE)
	// Export game stats as JSON alongside replay file.
	Bool m_exportStats;
	Bool m_botRunner;	///< headless client that queues for quick match and plays the playlist given by -botRunner.
	Int m_botRunnerPlaylistId;

	// URL to POST compressed stats JSON after export.
	AsciiString m_statsUrl;

#endif
	Bool m_windowed;
	Int m_xResolution;
	Int m_yResolution;
	Int m_maxShellScreens;  ///< this many shells layouts can be loaded at once
	Bool m_useCloudMap;
	Int  m_use3WayTerrainBlends;	///< 0 is none, 1 is normal, 2 is debug.
	Bool m_useLightMap;
	Bool m_bilinearTerrainTex;
	Bool m_trilinearTerrainTex;
	Bool m_multiPassTerrain;
	Bool m_adjustCliffTextures;
	Bool m_stretchTerrain; // TheSuperHackers @info Legacy, unused
	Bool m_useHalfHeightMap; // TheSuperHackers @info Legacy, unused
	Bool m_drawEntireTerrain;
	_TerrainLOD m_terrainLOD;
	Bool m_enableDynamicLOD;
	Bool m_enableStaticLOD;
	Int m_terrainLODTargetTimeMS;
	Bool m_useAlternateMouse;
	Bool m_useRightMouseScrollWithAlternateMouse; // TheSuperHackers @feature User option for RMB scroll in Alternate Mouse mode.
	Bool m_clientRetaliationModeEnabled;
	Bool m_doubleClickAttackMove;
	Bool m_rightMouseAlwaysScrolls;
	Int m_jpegQuality; // TheSuperHackers @feature Quality for JPEG screenshots.
	Bool m_useWaterPlane;
	Bool m_useCloudPlane;
	Bool m_useShadowVolumes;
	Bool m_useShadowDecals;
	Int  m_textureReductionFactor;	//how much to cut texture resolution: 2 is half, 3 is quarter, etc.
	Bool m_enableBehindBuildingMarkers;
	Real m_waterPositionX;
	Real m_waterPositionY;
	Real m_waterPositionZ;
	Real m_waterExtentX;
	Real m_waterExtentY;
	Int	m_waterType;
	Bool m_showSoftWaterEdge;
	Bool m_usingWaterTrackEditor;
	Bool m_isWorldBuilder;

	Int m_featherWater;

	// these are for WATER_TYPE_3 vertex animated water
	enum { MAX_WATER_GRID_SETTINGS = 4 };
	AsciiString m_vertexWaterAvailableMaps[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterHeightClampLow[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterHeightClampHi[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterAngle[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterXPosition[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterYPosition[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterZPosition[ MAX_WATER_GRID_SETTINGS ];
	Int m_vertexWaterXGridCells[ MAX_WATER_GRID_SETTINGS ];
	Int m_vertexWaterYGridCells[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterGridSize[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterAttenuationA[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterAttenuationB[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterAttenuationC[ MAX_WATER_GRID_SETTINGS ];
	Real m_vertexWaterAttenuationRange[ MAX_WATER_GRID_SETTINGS ];

	Real m_downwindAngle;
	Real m_skyBoxPositionZ;
	Real m_drawSkyBox;
	Real m_skyBoxScale;
	Real m_viewportHeightScale; // The height scale of the tactical view ranging 0..1. Used to hide the world behind the Control Bar.
	Real m_cameraPitch;
	Real m_cameraYaw;
#if PRESERVE_RETAIL_SCRIPTED_CAMERA
	Real m_cameraHeight;
#endif
	Real m_maxCameraHeight;
	Real m_minCameraHeight;
	Real m_terrainHeightAtEdgeOfMap;
	Real m_unitDamagedThresh;
	Real m_unitReallyDamagedThresh;
	Real m_groundStiffness;
	Real m_structureStiffness;
	Real m_gravity;	// acceleration due to gravity, in dist/frame^2
	Real m_stealthFriendlyOpacity;
	UnsignedInt m_defaultOcclusionDelay;	///<time to delay building occlusion after object is created.

	Bool m_preloadAssets;
	Bool m_preloadEverything;			///< Preload everything, everywhere (for debugging only)
	Bool m_preloadReport;					///< dump a log of all W3D assets that are being preloaded.

	Real m_partitionCellSize;

	Coord3D m_ammoPipWorldOffset;
	Coord3D m_containerPipWorldOffset;
	Coord2D m_ammoPipScreenOffset;
	Coord2D m_containerPipScreenOffset;
	Real m_ammoPipScaleFactor;
	Real m_containerPipScaleFactor;

	UnsignedInt m_historicDamageLimit;

	//Settings for terrain tracks left by vehicles with treads or wheels
	Int m_maxTerrainTracks; ///<maximum number of objects allowed to generate tracks.
	Int m_maxTankTrackEdges;	///<maximum length of tank track
	Int m_maxTankTrackOpaqueEdges;	///<maximum length of tank track before it starts fading.
	Int m_maxTankTrackFadeDelay;	///<maximum amount of time a tank track segment remains visible.

	AsciiString m_levelGainAnimationName; ///< The animation to play when a level is gained.
	Real m_levelGainAnimationDisplayTimeInSeconds;		///< time to play animation for
	Real m_levelGainAnimationZRisePerSecond;					///< rise animation up while playing

	AsciiString m_getHealedAnimationName; ///< The animation to play when emergency repair does its thing.
	Real m_getHealedAnimationDisplayTimeInSeconds;		///< time to play animation for
	Real m_getHealedAnimationZRisePerSecond;					///< rise animation up while playing

	TimeOfDay	m_timeOfDay;
	Weather m_weather;
	Bool m_makeTrackMarks;
	Bool m_hideGarrisonFlags;
	Bool m_forceModelsToFollowTimeOfDay;
	Bool m_forceModelsToFollowWeather;

	TerrainLighting	m_terrainLighting[TIME_OF_DAY_COUNT][MAX_GLOBAL_LIGHTS];
	TerrainLighting	m_terrainObjectsLighting[TIME_OF_DAY_COUNT][MAX_GLOBAL_LIGHTS];

	//Settings for each global light
	RGBColor m_terrainAmbient[MAX_GLOBAL_LIGHTS];
	RGBColor m_terrainDiffuse[MAX_GLOBAL_LIGHTS];
	Coord3D m_terrainLightPos[MAX_GLOBAL_LIGHTS];

	Real m_infantryLightScale[TIME_OF_DAY_COUNT];
	Real m_scriptOverrideInfantryLightScale;

	Real m_soloPlayerHealthBonusForDifficulty[PLAYERTYPE_COUNT][DIFFICULTY_COUNT];

	Int m_maxVisibleTranslucentObjects;
	Int m_maxVisibleOccluderObjects;
	Int m_maxVisibleOccludeeObjects;
	Int m_maxVisibleNonOccluderOrOccludeeObjects;
	Real m_occludedLuminanceScale;

	Int m_numGlobalLights;	//number of active global lights
	Int m_maxRoadSegments;
	Int m_maxRoadVertex;
	Int m_maxRoadIndex;
	Int m_maxRoadTypes;

	Bool m_audioOn;
	Bool m_musicOn;
	Bool m_soundsOn;
	Bool m_sounds3DOn;
	Bool m_speechOn;
	Bool m_videoOn;
	Bool m_disableCameraMovement;

	Bool m_useFX;									///< If false, don't render effects
	Bool m_showClientPhysics;
	Bool m_showTerrainNormals;

	UnsignedInt m_noDraw;					///< Used to disable drawing, to profile game logic code.
	AIDebugOptions m_debugAI;			///< Used to display AI debug information
	Bool m_debugSupplyCenterPlacement; ///< Dumps to log everywhere it thinks about placing a supply center
	Bool m_debugAIObstacles;			///< Used to display AI obstacle debug information
	Bool m_showObjectHealth;			///< debug display object health
	Bool m_scriptDebug;						///< Should we attempt to load the script debugger window (.DLL)
	Bool m_particleEdit;					///< Should we attempt to load the particle editor (.DLL)
	Bool m_displayDebug;					///< Used to display display debug info
	Bool m_winCursors;						///< Should we force use of windows cursors?
	Bool m_constantDebugUpdate;		///< should we update the debug stats constantly, vs every 2 seconds?
	Bool m_showTeamDot;						///< Shows the little colored team dot representing which team you are controlling.

#ifdef DUMP_PERF_STATS
	Bool m_dumpPerformanceStatistics;
  Bool  m_dumpStatsAtInterval;///< should I automatically dump stats every N frames
  Int   m_statsInterval;       ///< if so, how many is N?
#endif

	Bool m_forceBenchmark;	///<forces running of CPU detection benchmark, even on known cpu's.

	Int m_fixedSeed;							///< fixed random seed for game logic (less than 0 to disable)

	Real m_particleScale;					///< Global size modifier for particle effects.

	AsciiString m_autoFireParticleSmallPrefix;
	AsciiString m_autoFireParticleSmallSystem;
	Int m_autoFireParticleSmallMax;
	AsciiString m_autoFireParticleMediumPrefix;
	AsciiString m_autoFireParticleMediumSystem;
	Int m_autoFireParticleMediumMax;
	AsciiString m_autoFireParticleLargePrefix;
	AsciiString m_autoFireParticleLargeSystem;
	Int m_autoFireParticleLargeMax;
	AsciiString m_autoSmokeParticleSmallPrefix;
	AsciiString m_autoSmokeParticleSmallSystem;
	Int m_autoSmokeParticleSmallMax;
	AsciiString m_autoSmokeParticleMediumPrefix;
	AsciiString m_autoSmokeParticleMediumSystem;
	Int m_autoSmokeParticleMediumMax;
	AsciiString m_autoSmokeParticleLargePrefix;
	AsciiString m_autoSmokeParticleLargeSystem;
	Int m_autoSmokeParticleLargeMax;
	AsciiString m_autoAflameParticlePrefix;
	AsciiString m_autoAflameParticleSystem;
	Int m_autoAflameParticleMax;

	// Latency insertion, packet loss for network debugging
	Int m_netMinPlayers;					///< Min players needed to start a net game

	UnsignedInt m_defaultIP;			///< preferred IP address for LAN
	UnsignedInt m_firewallBehavior;	///< Last detected firewall behavior
	UnsignedInt m_firewallPortOverride;	///< User-specified port to be used
	Short m_firewallPortAllocationDelta; ///< the port allocation delta last detected.

	Int m_baseValuePerSupplyBox;
	Real m_BuildSpeed;
	Real m_MinDistFromEdgeOfMapForBuild;
	Real m_SupplyBuildBorder;
	Real m_allowedHeightVariationForBuilding;  ///< how "flat" is still flat enough to build on
	Real m_MinLowEnergyProductionSpeed;
	Real m_MaxLowEnergyProductionSpeed;
	Real m_LowEnergyPenaltyModifier;
	Real m_MultipleFactory;
	Real m_RefundPercent;

	Real m_commandCenterHealRange;		///< radius in which close by ally things are healed
	Real m_commandCenterHealAmount;   ///< health per logic frame close by things are healed
	Int m_maxLineBuildObjects;				///< line style builds can be no longer than this
	Int m_maxTunnelCapacity;					///< Max people in Player's tunnel network
	Real m_horizontalScrollSpeedFactor;	///< Factor applied to the game screen scrolling speed.
	Real m_verticalScrollSpeedFactor;		///< Separated because of our aspect ratio
	Real m_scrollAmountCutoff;				///< Scroll speed to not adjust camera height
	Real m_cameraAdjustSpeed;					///< Rate at which we adjust camera height
	Bool m_enforceMaxCameraHeight;		///< Enforce max camera height while scrolling?
	Bool m_buildMapCache;
	AsciiString m_initialFile;				///< If this is specified, load a specific map from the command-line
	AsciiString m_pendingFile;				///< If this is specified, use this map at the next game start
	AsciiString m_loadSaveGame;				///< If this is specified, load a save game file from the command-line
	AsciiString m_loadReplayGame;			///< If this is specified, play a replay file from the command-line

	std::vector<AsciiString> m_simulateReplays; ///< If not empty, simulate this list of replays and exit.
	Int m_simulateReplayJobs; ///< Maximum number of processes to use for simulation, or SIMULATE_REPLAYS_SEQUENTIAL for sequential simulation

	Int m_maxParticleCount;						///< maximum number of particles that can exist
	Int m_maxFieldParticleCount;			///< maximum number of field-type particles that can exist (roughly)
	WeaponBonusSet* m_weaponBonusSet;
	Real m_healthBonus[LEVEL_COUNT];			///< global bonuses to health for veterancy.
	Real m_defaultStructureRubbleHeight;	///< for rubbled structures, compress height to this if none specified

	AsciiString m_shellMapName;				///< Holds the shell map name
	Bool m_shellMapOn;								///< User can set the shell map not to load
	Bool m_playIntro;									///< Flag to say if we're to play the intro or not
	Bool m_playSizzle;								///< Flag to say whether we play the sizzle movie after the logo movie.
	Int m_remasterSkipIntro;	///< Options.ini RemasterSkipIntro = Off (default, also when missing) / On: no start-up logo movie or logo screens (client only, never read by logic)
	AsciiString m_remasterSkipIntroSwitch;	///< -remasterSkipIntro <on|off>: overrides RemasterSkipIntro
	Int m_remasterLogoIntro;	///< Options.ini RemasterLogoIntro = Off (default, also when missing) / On: our logo movie once at game start (client only, never read by logic)
	AsciiString m_remasterLogoIntroSwitch;	///< -remasterLogoIntro <on|off>: overrides RemasterLogoIntro
	Int m_remasterMasterVolume;	///< Options.ini RemasterMasterVolume = 0..100 (default 100, also when missing): overall loudness on top of the music / sound / voice levels (sound output only, never read by logic)
	AsciiString m_remasterMasterVolumeSwitch;	///< -remasterMasterVolume <0..100>: overrides RemasterMasterVolume

	Bool m_loadScreenRender;						///< flag to disallow rendering of almost everything during a loadscreen

	Real m_keyboardScrollFactor;			///< Factor applied to game scrolling speed via keyboard scrolling
	Real m_keyboardDefaultScrollFactor;			///< Factor applied to game scrolling speed via keyboard scrolling
	Bool m_drawScrollAnchor;					///< Set that the scroll anchor should be enabled
	Bool m_moveScrollAnchor;					///< set that the scroll anchor should move

	Bool m_animateWindows;						///< Should we animate window transitions?

	Bool m_incrementalAGPBuf;

	UnsignedInt m_iniCRC;							///< CRC of important INI files
	UnsignedInt m_exeCRC;							///< CRC of the executable

	BodyDamageType m_movementPenaltyDamageState;	///< at this body damage state, we have movement penalties

	Int m_groupSelectMinSelectSize;		// min number of units to treat as group select for audio feedback
	Real m_groupSelectVolumeBase;			// base volume for group select sound
	Real m_groupSelectVolumeIncrement;// increment to volume for selecting more units
	Int m_maxUnitSelectSounds;				// max number of select sounds to play per selection

	Real m_selectionFlashSaturationFactor; /// how colorful should the selection flash be? 0-4
	Bool m_selectionFlashHouseColor ;  /// skip the house color and just use white.

	Real m_cameraAudibleRadius;				///< If the camera is being used as the position of audio, then how far can we hear?
#if defined(GENONLINE)
	Real m_groupMoveClickToGatherFactor; /** if you take all the selected units and calculate the smallest possible rectangle
																			 that contains them all, and click within that, all the selected units will break
																			 formation and gather at the point the user clicked (if the value is 1.0). If it's 0.0,
																			 units will always keep their formation. If it's <1.0, then the user must click a
																			 smaller area within the rectangle to order the gather. */

	UnsignedInt m_antiAliasLevel;          ///< value of selected antialias level in the game options

#if !defined(GENONLINE_DISABLE_TEXTURE_FILTERING_AND_AA)
	UnsignedInt m_textureFilteringMode;       ///< value related to TextureFilterClass::TextureFilterModeEnum
	UnsignedInt m_textureAnisotropyLevel;     ///< value related to TextureFilterClass::AnisotropicFilterMode
#endif

	Bool m_languageFilterPref;        ///< Bool if user wants to filter language
#else
	Real m_groupMoveClickToGatherFactor; /** if you take all the selected units and calculate the smallest possible rectangle
																			 that contains them all, and click within that, all the selected units will break
																			 formation and gather at the point the user clicked (if the value is 1.0). If it's 0.0,
																			 units will always keep their formation. If it's <1.0, then the user must click a
																			 smaller area within the rectangle to order the gather. */

	UnsignedInt m_antiAliasLevel;          ///< value of selected antialias level in the game options
	UnsignedInt m_textureFilteringMode;       ///< value related to TextureFilterClass::TextureFilterModeEnum
	UnsignedInt m_textureAnisotropyLevel;     ///< value related to TextureFilterClass::AnisotropicFilterMode

	Bool m_languageFilterPref;        ///< Bool if user wants to filter language
#endif
	Bool m_loadScreenDemo;						///< Bool if true, run the loadscreen demo movie
	Bool m_disableRender;							///< if true, no rendering!

	Bool m_saveCameraInReplay;
	Bool m_useCameraInReplay;

	// TheSuperHackers @feature xezon 09/09/2025 Enable the shroud and everything related for observing individual players in any game mode.
	// Enabling this does have a performance cost because the ghost object manager must keep track of all relevant objects for all players.
	Bool m_enablePlayerObserver;

	// TheSuperHackers @feature L3-M 05/09/2025 allow the network latency counter and render fps counter font size to be set, a size of zero disables them
	Int m_networkLatencyFontSize;
	Int m_renderFpsFontSize;

	// 0 Hour Remastered: smooth mode (Options.ini RemasterSmoothMotion / RemasterMaxFPS, command line -smoothMotion / -maxFPS).
	// Client-side only: the logic stays 60 Hz, the render rate is capped by m_remasterMaxFPS (0 = uncapped).
	Bool m_remasterSmoothMotion;
	Int m_remasterMaxFPS;
	Bool m_remasterVSync;	///< Options.ini RemasterVSync / -remasterVSync: the native DX11 renderer presents on the vertical blank in a window and in fullscreen (default off: DX8's behaviour on this PC)
	Bool m_remasterShowLowFPS;	///< Options.ini RemasterShowLowFPS / -showLowFPS: show the 1% low FPS in the render FPS counter (default off)
	AsciiString m_remasterFrameLogFile;	///< -remasterFrameLog <file>: once per second, log wall time, logic frame and render frames (testing aid)
	Int m_remasterBenchmarkSeconds;	///< -remasterBenchmark <seconds>: built-in benchmark (the launcher's "Run benchmark"): in a replay, once it is out of the fast mode, glide the camera along -remasterBenchmarkCamera for this many seconds, mark the start and end in the -remasterFrameLog file, then quit (client only, 0 = off)
	AsciiString m_remasterBenchmarkCamera;	///< -remasterBenchmarkCamera "x,y,height,angleDeg;...": the benchmark's camera path (points passed at even times; empty = the camera stays where it is)
	UnsignedInt m_remasterFastForwardTo;	///< -remasterFastForwardTo <N>: in a replay, run the replay's fast mode (the F key) until logic frame N, then normal speed (testing aid for late-game frame rates, M10b, 0 = off)
	UnsignedInt m_remasterPauseAtFrame;	///< -remasterPauseAtFrame <N>: pause the game once at logic frame N, for repeatable screenshots (testing aid, 0 = off)
	AsciiString m_remasterPauseCamera;	///< -remasterPauseCamera <x,y,height | startN,height[,dx,dy]>: where -remasterPauseAtFrame points the camera instead of the map centre (testing aid)
	Bool m_remasterLogicClouds;	///< -remasterLogicClouds: the terrain cloud shadows follow the logic frame instead of the render frames/wall clock, for repeatable captures (testing aid, default off)
	Bool m_remasterLogicWater;	///< -remasterLogicWater: the water animation (river flow, bump frame, sky scroll) follows the logic frame instead of the render updates / wall clock, for repeatable captures (testing aid, M10c, default off)
	Bool m_remasterLogicParticles;	///< -remasterLogicParticles: in GO mode the client particle clock steps on every 2nd logic frame (as smooth mode does) instead of the wall clock, for repeatable captures (testing aid, M10c, default off)
	Bool m_remasterSettleCamera;	///< -remasterSettleCamera: in a game, the camera's zoom and ground pivot settle in complete steps (CameraAdjustSpeed 1000, as -remasterPauseCamera does at the pause), so unpaused captures come to rest at the same view on every run and renderer (testing aid, M10c, default off)
	Bool m_remasterLogicSnow;	///< -remasterLogicSnow: the snow flakes follow the logic frame instead of the client updates, for repeatable captures (testing aid, default off)
	AsciiString m_remasterViewFilter;	///< -remasterViewFilter <bw|red|green>: turns on that screen filter when -remasterPauseAtFrame pauses (testing aid for render targets, M9, default off)
	AsciiString m_remasterStartMission;	///< -remasterStartMission <campaign>,<n>: starts mission n of that campaign from the main menu (testing aid for coverage traces, M10c, default off)
	Bool m_remasterPauseSmudge;	///< -remasterPauseSmudge: with -remasterPauseAtFrame, starts a heat-haze (smudge) emitter where the paused camera looks, 30 frames before the pause (testing aid, M9, default off)
	Bool m_remasterPauseScreenshot;	///< -remasterPauseScreenshot: with -remasterPauseAtFrame and -remasterCaptureDir, also takes a PNG screenshot the way the screenshot key does (testing aid, M9, default off)

	// 0 Hour Remastered: renderer selection (client only, see docs\DX11_DESIGN.md). Empty / "dx8" = the GO path (System32 d3d8.dll).
	AsciiString m_remasterRenderer;	///< Options.ini RemasterRenderer / -renderer: empty = dx11 (the default since M10d) | dx8 (System32 d3d8.dll, the GO path) | dx11 (native D3D8on11 on Direct3D 11; alias d3d11native) | dgvoodoo (the dgVoodoo2 wrapper DLL in dx11\) | d3d8proxy (D3D8on11 pass-through, testing)
	AsciiString m_remasterD3D8Library;	///< Options.ini RemasterD3D8Library / -d3d8dll: d3d8.dll to load instead of System32's (relative to the game folder)
	AsciiString m_remasterD3D8TraceFile;	///< -d3d8trace <file>: call statistics CSV of the D3D8on11 renderers (testing aid); d3d11native also writes <file>.log
	Bool m_remasterD3D11Debug;	///< -d3d11debug: create the d3d11native device with the D3D11 debug layer (testing aid)
	AsciiString m_remasterD3D11ProfileFile;	///< -d3d11Profile <file>: d3d11native CPU time per draw/present section, CSV (testing aid)
	Int m_remasterD3D11FrameLatency;	///< -d3d11FrameLatency <n>: d3d11native maximum queued frames (0 = default: 3 since M10b; testing aid)
	Bool m_remasterD3D11NoTearing;	///< -d3d11NoTearing: d3d11native presents without DXGI_PRESENT_ALLOW_TEARING (testing aid, the G25 behaviour)
	Int m_remasterD3D11SwapBuffers;	///< -d3d11SwapBuffers <n>: d3d11native swap-chain buffers (0 = default; testing aid, G46)
	Int m_remasterD3D11MsaaQuality;	///< -d3d11MsaaQuality <n>: d3d11native MSAA quality level of the scene targets (-1 = default: D3D11_STANDARD_MULTISAMPLE_PATTERN; testing aid, G20)
	Int m_remasterD3D11SwapModel;	///< -d3d11SwapModel flip|copy|sequential: d3d11native windowed swap effect (0 = default; testing aid, G46)
	Bool m_remasterD3D11LatencyWaitAtBeginScene;	///< -d3d11LatencyWaitAtBeginScene: frame latency wait before rendering, not after Present (testing aid, G46)
	Real m_remasterD3D11ProfileSlowMs;	///< -d3d11ProfileSlowMs <ms>: -d3d11Profile's slow-frame threshold (0 = 8 ms; testing aid)
	Int m_remasterD3D11ForceDeviceLost;	///< -d3d11ForceDeviceLost <n>: the native renderer's present n acts as if the D3D11 device were removed, so the game's lost-device and Reset path runs (testing aid)
	AsciiString m_remasterD3D11ForceFail;	///< -d3d11ForceFail <stage>: the native renderer fails at that stage (create, featurelevel, device, swapchain, createdevice), to test the automatic DX8 fallback (testing aid)
	Bool m_remasterD3D11Warp;	///< -d3d11Warp: the native renderer draws on the WARP software rasteriser (testing aid for a non-NVIDIA device)
	Int m_remasterD3D11Adapter;	///< -d3d11Adapter <n>: the native renderer draws on DXGI adapter n; -1 (default) = the high-performance GPU
	AsciiString m_remasterDumpCapsFile;	///< -remasterDumpCaps <file>: write the D3D8 caps oracle after device creation (testing aid)
	AsciiString m_remasterSelfTestFile;	///< -d3d8on11SelfTest <file>: run the D3D8on11 resource self-test after device creation, write the report and exit (testing aid)
	AsciiString m_remasterSelfTestReference;	///< -d3d8on11SelfTestRef <file>: D3D8 report the self-test compares its samples with
	AsciiString m_remasterCaptureFrames;	///< -remasterCaptureFrames <f1,f2,...>: save the back buffer after these logic frames (testing aid)
	AsciiString m_remasterCaptureDir;	///< -remasterCaptureDir <dir>: folder for -remasterCaptureFrames images (default UserData\Screenshots\Capture)

	// TheSuperHackers @feature Mauller 21/06/2025 allow the system time and game time font size to be set, a size of zero disables them
	Int m_systemTimeFontSize;
	Int m_gameTimeFontSize;
	// TheSuperHackers @feature L3-M 05/11/2025 allow the player info list font size to be set, a size of zero disables it
	Int m_playerInfoListFontSize;

	// TheSuperHackers @feature L3-M 21/08/2025 toggle the money per minute display, false shows only the original current money
	Bool m_showMoneyPerMinute;
	Bool m_allowMoneyPerMinuteForPlayer;

	// TheSuperHackers @feature bobtista 28/06/2026 user-configurable speed multiplier for game window transitions
	Real m_gameWindowTransitionSpeedMultiplier;

#if defined(GENONLINE)
	// Generals Online @feature 11/01/2026 allow the observer stats font size to be set, a size of zero disables it
	Int m_observerStatsFontSize;

	// Generals Online @feature 16/1/2025 allow the observer notification font size to be set, a size of zero disables it
	Int m_observerNotificationFontSize;
	Bool m_observerNotificationSpecialPowerUsage;
	Bool m_observerNotificationSpecialPowerPurchase;
	Bool m_observerNotificationMilestone;
#endif
	Real m_shakeSubtleIntensity;			///< Intensity for shaking a camera with SHAKE_SUBTLE
	Real m_shakeNormalIntensity;			///< Intensity for shaking a camera with SHAKE_NORMAL
	Real m_shakeStrongIntensity;			///< Intensity for shaking a camera with SHAKE_STRONG
	Real m_shakeSevereIntensity;			///< Intensity for shaking a camera with SHAKE_SEVERE
	Real m_shakeCineExtremeIntensity; ///< Intensity for shaking a camera with SHAKE_CINE_EXTREME
	Real m_shakeCineInsaneIntensity;  ///< Intensity for shaking a camera with SHAKE_CINE_INSANE
	Real m_maxShakeIntensity;					///< The maximum shake intensity we can have
	Real m_maxShakeRange;							///< The maximum shake range we can have

	Real m_sellPercentage;						///< when objects are sold, you get this much of the cost it would take to build it back
	Real m_baseRegenHealthPercentPerSecond;	///< auto healing for bases
	UnsignedInt m_baseRegenDelay;			///< delay in frames we must be damage free before we can auto heal

#ifdef ALLOW_SURRENDER
	Real m_prisonBountyMultiplier;		///< the cost of the unit is multiplied by this and given to the player when prisoners are returned to the a prison with KINDOF_COLLECTS_PRISON_BOUNTY
	Color m_prisonBountyTextColor;		///< color of the text that displays the money acquired at the prison
#endif

	Color m_hotKeyTextColor;					///< standard color for all hotkeys.

  //THis is put on ice until later - M Lorenzen
  //	Int m_cheaterHasBeenSpiedIfMyLowestBitIsTrue; ///< says it all.. this lives near other "colors" cause it is masquerading as one

	AsciiString m_specialPowerViewObjectName;	///< Created when certain special powers are fired so players can watch.

	Real m_objectPlacementOpacity; ///< Sets the opacity of build preview objects.
	Bool m_objectPlacementShadows; ///< Enables or disables shadows of build preview objects.

	std::vector<AsciiString> m_standardPublicBones;

	Real m_standardMinefieldDensity;
	Real m_standardMinefieldDistance;


	Bool  m_showMetrics;								///< whether or not to show the metrics.
	Money m_defaultStartingCash;				///< The amount of cash a player starts with by default.

	Bool m_debugShowGraphicalFramerate;		///< Whether or not to show the graphical framerate bar.

	Int m_powerBarBase;										///< Logarithmic base for the power bar scale
	Real m_powerBarIntervals;							///< how many logarithmic intervals the width will be divided into
	Int m_powerBarYellowRange;						///< Red if consumption exceeds production, yellow if consumption this close but under, green if further under
	Real m_displayGamma;									///<display gamma that's adjusted with "brightness" control on options screen.

	UnsignedInt m_unlookPersistDuration;	///< How long after unlook until the sighting info executes the undo

	Bool m_shouldUpdateTGAToDDS;					///< Should we attempt to update old TGAs to DDS stuff on loadup?

	UnsignedInt m_doubleClickTimeMS;	///< What is the maximum amount of time that can separate two clicks in order
																		///< for us to generate a double click message?

	RGBColor m_shroudColor;						///< What color should the shroud be?  Remember, this is a lighting multiply, not an add
	UnsignedByte m_clearAlpha;				///< 255 means perfect visibility
	UnsignedByte m_fogAlpha;					///< 127 means fog is half as obscuring as shroud
	UnsignedByte m_shroudAlpha;				///< 0 makes this opaque, but they may get fancy

	// network timing values.
	UnsignedInt m_networkFPSHistoryLength;		      	///< The number of fps history entries
	UnsignedInt m_networkLatencyHistoryLength;      	///< The number of ping history entries.
	UnsignedInt m_networkCushionHistoryLength;      	///< The number of cushion values to keep.
	UnsignedInt m_networkRunAheadMetricsTime;	      	///< The number of miliseconds between run ahead metrics things
	UnsignedInt m_networkKeepAliveDelay;			      	///< The number of seconds between when the connections to each player send a keep-alive packet.
	UnsignedInt m_networkRunAheadSlack;				      	///< The amount of slack in the run ahead value. This is the percentage of the calculated run ahead that is added.
	UnsignedInt m_networkDisconnectTime;			      	///< The number of milliseconds between when the game gets stuck on a frame for a network stall and when the disconnect dialog comes up.
	UnsignedInt m_networkPlayerTimeoutTime;		      	///< The number of milliseconds between when a player's last keep alive command was received and when they are considered disconnected from the game.
	UnsignedInt	m_networkDisconnectScreenNotifyTime;  ///< The number of milliseconds between when the disconnect screen comes up and when the other players are notified that we are on the disconnect screen.

	Real				m_keyboardCameraRotateSpeed;    ///< How fast the camera rotates when rotated via keyboard controls.
#if defined(GENONLINE)
	Real				m_cameraRotateFactor;           ///< User scale for keyboard camera rotate speed, camera.rotate_factor of settings.client.json / 100.
	Real				m_cameraPitchFactor;            ///< User scale for keyboard camera pitch speed, camera.pitch_factor of settings.client.json / 100.
	Real				m_cameraZoomFactor;             ///< User scale for keyboard and mouse wheel zoom speed, camera.zoom_factor of settings.client.json / 100.
#endif
	AsciiString m_remasterCameraPitch;	///< 0 Hour Remastered: Options.ini RemasterCameraPitch = camera tilt in degrees, 20..85 (missing = classic). View only, never read by logic
	AsciiString m_remasterCameraPitchSwitch;	///< -remasterCameraPitch <degrees>: overrides RemasterCameraPitch
	AsciiString m_remasterScrollSpeed;	///< 0 Hour Remastered: Options.ini RemasterScrollSpeed = scroll speed in percent, 25..400 (missing = 100 = classic). View only
	AsciiString m_remasterScrollSpeedSwitch;	///< -remasterScrollSpeed <percent>: overrides RemasterScrollSpeed
	Int m_remasterEvenScroll;	///< 0 Hour Remastered: Options.ini RemasterEvenScroll = Off (default, also when missing) / On: same scroll speed in every direction. View only
	AsciiString m_remasterEvenScrollSwitch;	///< -remasterEvenScroll <on|off>: overrides RemasterEvenScroll
	Int m_remasterCameraShake;	///< 0 Hour Remastered: Options.ini RemasterCameraShake = Off (default, also when missing) / On: smooth camera shake from big nearby blasts, drawn in place of the classic one. Drawing camera only, never read by logic
	AsciiString m_remasterCameraShakeSwitch;	///< -remasterCameraShake <on|off>: overrides RemasterCameraShake
	AsciiString m_remasterCameraShakeStrength;	///< 0 Hour Remastered: Options.ini RemasterCameraShakeStrength = 0..200 percent (missing = 100). Drawing camera only
	AsciiString m_remasterCameraShakeStrengthSwitch;	///< -remasterCameraShakeStrength <0..200>: overrides RemasterCameraShakeStrength
	Int m_remasterCameraShakeDemoFrame;	///< testing aid -remasterCameraShakeDemoAt <frame>[,<level 0..5>]: the view is given one test push at that logic frame (0 = none). Drawing camera only
	Int m_remasterCameraShakeDemoLevel;	///< the test push's size (3 = severe)
	Int m_remasterScrollDemoStart;	///< testing aid: the logic frame the scroll demo starts at (300; -remasterScrollDemoAt <frame>)
	Bool m_remasterScrollDemo;	///< testing aid -remasterScrollDemo: in a game the client scrolls the camera by itself round eight directions and logs how far each went. View only
  Int					m_playStats;									///< Int whether we want to log play stats or not, if <= 0 then we don't log

#if defined(RTS_DEBUG) || defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
	Bool m_specialPowerUsesDelay ;
#endif
  Bool m_TiVOFastMode;            ///< When true, the client speeds up the framerate... set by HOTKEY!

#if defined(RTS_DEBUG) || ENABLE_CONFIGURABLE_SHROUD
	Bool m_shroudOn;
#endif

#if defined(RTS_DEBUG)
	Bool m_wireframe;
	Bool m_stateMachineDebug;
	Bool m_useCameraConstraints;
	Bool m_fogOfWarOn;
	Bool m_jabberOn;
	Bool m_munkeeOn;
	Bool m_allowUnselectableSelection;			///< Are we allowed to select things that are unselectable?
	Bool m_disableCameraFade;								///< if true, script commands affecting camera are disabled
	Bool m_disableScriptedInputDisabling;		///< if true, script commands can't disable input
	Bool m_disableMilitaryCaption;					///< if true, military briefings go fast
	Int m_benchmarkTimer;										///< how long to play the game in benchmark mode?
  Bool m_checkForLeaks;
	Bool m_vTune;
	Bool m_debugCamera;						///< Used to display Camera debug information
	Bool m_debugVisibility;						///< Should we actively debug the visibility
	Int m_debugVisibilityTileCount;		///< How many tiles we should show when debugging visibility
	Real m_debugVisibilityTileWidth;	///< How wide should these tiles be?
	Int m_debugVisibilityTileDuration;	///< How long should these tiles stay around, in frames?
	Bool m_debugThreatMap;						///< Should we actively debug the threat map
	UnsignedInt m_maxDebugThreat;			///< This value (and any values greater) will appear full RED.
	Int m_debugThreatMapTileDuration;	///< How long should these tiles stay around, in frames?
	Bool m_debugCashValueMap;					///< Should we actively debug the threat map
	UnsignedInt m_maxDebugValue;			///< This value (and any values greater) will appear full GREEN.
	Int m_debugCashValueMapTileDuration;	///< How long should these tiles stay around, in frames?
	RGBColor m_debugVisibilityTargettableColor;	///< What color should the targettable cells be?
	RGBColor m_debugVisibilityDeshroudColor;			///< What color should the deshrouding cells be?
	RGBColor m_debugVisibilityGapColor;					///< What color should the gap generator cells be?
	Bool m_debugProjectilePath;						///< Should we actively debug the bezier paths on projectiles
	Real m_debugProjectileTileWidth;			///< How wide should these tiles be?
	Int m_debugProjectileTileDuration;		///< How long should these tiles stay around, in frames?
	RGBColor m_debugProjectileTileColor;	///< What color should these tiles be?
	Bool m_showCollisionExtents;	///< Used to display collision extents
  Bool m_showAudioLocations;    ///< Used to display audio markers and ambient sound radii
	Bool m_saveStats;
	Bool m_saveAllStats;
	Bool m_useLocalMOTD;
	AsciiString m_baseStatsDir;
	AsciiString m_MOTDPath;
	Int m_latencyAverage;					///< Average latency to insert
	Int m_latencyAmplitude;				///< Amplitude of sinusoidal modulation of latency
	Int m_latencyPeriod;					///< Period of sinusoidal modulation of latency
	Int m_latencyNoise;						///< Max amplitude of jitter to throw in
	Int m_packetLoss;							///< Percent of packets to drop
	Bool m_extraLogging;					///< More expensive debug logging to catch crashes.
#endif

#ifdef DEBUG_CRASHING
	Bool m_debugIgnoreAsserts;						///< Ignore all asserts.
#endif

#ifdef DEBUG_STACKTRACE
	Bool m_debugIgnoreStackTrace;					///< No stacktraces for asserts.
#endif

	Bool				m_isBreakableMovie;							///< if we enter a breakable movie, set this flag
	Bool				m_breakTheMovie;								///< The user has hit escape!
	AsciiString m_modDir;
	AsciiString m_modBIG;
	AsciiString m_remasterModDir;		///< 0 Hour Remastered: -remasterMod <folder>, the mod the player picked in the launcher (with a trailing backslash); empty = no mod
	AsciiString m_remasterModName;	///< 0 Hour Remastered: the name of that folder
	AsciiString getRemasterModUserPath(const Char *leaf) const;	///< 0 Hour Remastered: leaf, or ModData\<mod>\leaf (relative to the user data folder) while a mod is on, so its saves and skirmish setup stay apart
	std::vector<AsciiString> m_dataDirs;	///< Folders with lower priority .big files, one per -dataDir.

	//-allAdvice feature
	//Bool m_allAdvice;


	// 0 Hour Remastered (W2, W3, Phase 6; G56, W3a): the renderer-feature fields come after every Generals Online field, so
	// those keep the offsets they had in the M10 build.
	AsciiString m_remasterDebugView;	///< -remasterDebugView <depth>: the native renderer draws that intermediate buffer over the world (testing aid, W2, default off; needs the native renderer's extension)
	Bool m_remasterSceneDepth;	///< -remasterSceneDepth: the native renderer makes the readable scene depth every frame without showing it (testing aid for its cost and for identity, W2, default off)
	Bool m_remasterHDR;	///< Options.ini RemasterHDR / -remasterHDR: the native renderer draws the world into an R16G16B16A16_FLOAT target, written to the back buffer through the neutral tonemap before the UI (W3, default off; needs the native renderer's extension)
	Bool m_remasterDropTextureCopies;	///< Options.ini RemasterTextureCopies = Drop (default) / Keep: the native renderer frees the CPU copy of each texture the game loaded from a file once its D3D11 copy exists (Phase 6 prerequisite 2; needs the native renderer's extension version 4)
	AsciiString m_remasterTextureCopies;	///< -remasterTextureCopies <drop|keep>: overrides RemasterTextureCopies (empty = the Options.ini value)
	AsciiString m_remasterWorldTarget;	///< -remasterWorldTarget <backbuffer|ldr|hdr>: the world target regardless of RemasterHDR (testing aid, W3; ldr = a separate B8G8R8A8 target that must give the identical picture)
	AsciiString m_remasterWorldResolve;	///< -remasterWorldResolve <auto|sample|average>: with MSAA, how the world target's samples go to the back buffer (testing aid, W3, default auto)
	Real m_remasterExposure;	///< -remasterExposure <f>: the exposure applied when a separate world target is written to the back buffer (testing aid, W3, default 1)
	AsciiString m_remasterD3D11PixelHistory;	///< -d3d11PixelHistory x,y: d3d11native testing aid (G53), that pixel's history through a settled frame into the -d3d8trace log
	Bool m_remasterCpuSetsCores;	///< Options.ini RemasterCpuSets = Cores (default) / All: with the native renderer the game's threads use one logical processor per physical core, so the main thread and the driver's thread never share a core (W3b, G56)
	AsciiString m_remasterCpuSets;	///< -remasterCpuSets <cores|all>: overrides RemasterCpuSets (empty = the Options.ini value)
	Int m_remasterPostAA;	///< Options.ini RemasterPostAA = Off (default) / FXAA / SMAA (0 / 1 / 2): the native renderer anti-aliases the world's picture before the UI is drawn (F1; needs the native renderer's extension version 5; MSAA unchanged)
	AsciiString m_remasterPostAASwitch;	///< -remasterPostAA <off|fxaa|smaa>: overrides RemasterPostAA (empty = the Options.ini value)
	Real m_remasterRenderScale;	///< Options.ini RemasterRenderScale = 1.0 (default, off) .. 2.0: the native renderer draws the world's 3D scene at that multiple of the window size and downsamples it before the UI (W4; needs the native renderer's extension version 6)
	AsciiString m_remasterRenderScaleSwitch;	///< -remasterRenderScale <s>: overrides RemasterRenderScale (empty = the Options.ini value)
	AsciiString m_remasterRenderScaleLodBias;	///< -remasterRenderScaleLodBias <b>: testing aid (W4), the mip LOD bias of the scaled world (empty = -log2(scale))
	AsciiString m_remasterRenderScaleSharpen;	///< -remasterRenderScaleSharpen <x>: testing aid (F2), the downsample's sharpen 0..1 (empty = min(0.3, 0.4 x (2 - scale)))
	// F3 chunk 2 (tone mapping; after the last remaster member, G56)
	Int m_remasterTonemap;	///< Options.ini RemasterTonemap = Off (default) / ACES / Film (0 / 1 / 2; Film = the filmic fit with the user's look, F3 chunk 5): the native renderer draws the world into the HDR target and writes it back through the tone curve where the 3D scene is complete, before any UI (F3; needs the native renderer's extension version 9)
	AsciiString m_remasterTonemapSwitch;	///< -remasterTonemap <off|neutral|clamp|aces|acesfull|hue>: overrides RemasterTonemap (clamp, acesfull and hue are testing aids; empty = the Options.ini value)
	Real m_remasterTonemapStrength;	///< Options.ini RemasterTonemapStrength = 0..1: the plain clamp (0) blended with the curve (1); F3 chunk 5: -1 = absent, the curve's default (1 for ACES, 0.5 for Film)
	AsciiString m_remasterTonemapStrengthSwitch;	///< -remasterTonemapStrength <0..1>: overrides RemasterTonemapStrength (empty = the Options.ini value)
	AsciiString m_remasterTonemapKnee;	///< -remasterTonemapKnee <0.5..0.99>: testing aid (F3), the curve's knee K (empty = 0.85)
	AsciiString m_remasterTonemapWhite;	///< -remasterTonemapWhite <W>: testing aid (F3), the curve's white point, above 1 up to 64 (empty = 2.5)
	// F3 chunk 3 (bloom; after the last remaster member, G56)
	Int m_remasterBloom;	///< Options.ini RemasterBloom = Off (default) / On (0 / 1): the native renderer adds a glow of the HDR world's values above the threshold before the curve, the 3D world only (F3; needs the native renderer's extension version 10)
	AsciiString m_remasterBloomSwitch;	///< -remasterBloom <on|off>: overrides RemasterBloom (empty = the Options.ini value)
	Real m_remasterBloomStrength;	///< Options.ini RemasterBloomStrength = 0..2 (default 0.6; 0 = the bloom's passes are not run)
	AsciiString m_remasterBloomStrengthSwitch;	///< -remasterBloomStrength <0..2>: overrides RemasterBloomStrength (empty = the Options.ini value)
	Real m_remasterBloomThreshold;	///< Options.ini RemasterBloomThreshold = 0.1..16 (default 1 = only what the 8-bit world clipped glows)
	AsciiString m_remasterBloomThresholdSwitch;	///< -remasterBloomThreshold <0.1..16>: overrides RemasterBloomThreshold (empty = the Options.ini value)
	AsciiString m_remasterBloomKnee;	///< -remasterBloomKnee <0..1>: testing aid (F3), the soft start above the threshold as a fraction of it (empty = 0.5)
	AsciiString m_remasterBloomRadius;	///< -remasterBloomRadius <3..7>: testing aid (F3), the bloom's levels (empty = 6)
	// F3 chunk 4 (tuning; after the last remaster member, G56)
	AsciiString m_remasterFilmExposure;	///< -remasterFilmExposure <-2..2>: testing aid (F3), the filmic curve's (acesfull) exposure compensation in stops (empty = 0)
	AsciiString m_remasterFilmToe;	///< -remasterFilmToe <0..1>: testing aid (F3), the filmic curve's (acesfull) toe lift, shadows keep more of their level (empty = 0)
	AsciiString m_remasterBloomScatter;	///< -remasterBloomScatter <0.5..2>: testing aid (F3), the bloom's weight per coarser level (above 1 = a wider glow; empty = 1)
	// F3 chunk 5 (the Options.ini keys of the tuning; after the last remaster member, G56)
	Real m_remasterFilmExposureKey;	///< Options.ini RemasterFilmExposure = -2..2 stops (-1000 = absent: the curve's default, +0.3 with RemasterTonemap = Film, else 0); -remasterFilmExposure overrides it
	AsciiString m_remasterGrade;	///< -remasterGrade <0..1>: the stronger colour grade (look track; empty = the Options.ini key)
	Real m_remasterGradeKey;	///< Options.ini RemasterGrade = 0..1 (absent = 0, off); -remasterGrade overrides it
	AsciiString m_remasterEveningSun;	///< -remasterEveningSun <0..1>: the low evening sun (look track; empty = the Options.ini key)
	Real m_remasterEveningSunKey;	///< Options.ini RemasterEveningSun = 0..1 (absent = 0, off): golden light, cooler shadows, longer shadows (render only)
	AsciiString m_remasterCloudShadows;	///< -remasterCloudShadows <0..1>: moving cloud shadows (look track; empty = the Options.ini key)
	Real m_remasterCloudShadowsKey;	///< Options.ini RemasterCloudShadows = 0..1 (absent = 0, off): the clouds' strength (render only, the renderer's clock)
	AsciiString m_remasterCloudTime;	///< -remasterCloudTime <seconds>: testing aid, the clouds' clock fixed (repeatable pictures)
	Real m_remasterFilmToeKey;	///< Options.ini RemasterFilmToe = 0..1 (-1000 = absent: the curve's default, 0.75 with RemasterTonemap = Film, else 0); -remasterFilmToe overrides it
	Real m_remasterBloomScatterKey;	///< Options.ini RemasterBloomScatter = 0.5..2 (default 1 = neutral); -remasterBloomScatter overrides it
	// W5/F5 chunk 2 (the sun shadow map; after the last remaster member, G56)
	Int m_remasterShadows;	///< Options.ini RemasterShadows = Off (default) / On (0 / 1): the native renderer draws real sun shadows from a shadow map instead of the classic stencil volumes and shadow decals, the 3D world only (W5/F5; needs the native renderer's extension version 12)
	AsciiString m_remasterShadowsSwitch;	///< -remasterShadows <on|off>: overrides RemasterShadows (empty = the Options.ini value)
	Int m_remasterShadowQuality;	///< Options.ini RemasterShadowQuality = Low / Medium / High (default) / Ultra (3 / 0 / 1 / 2): the shadow map 2048 / 2048 / 4096 / 8192 texels square; Low = simple edges (weak PCs)
	AsciiString m_remasterShadowQualitySwitch;	///< -remasterShadowQuality <medium|high|ultra>: overrides RemasterShadowQuality
	Real m_remasterShadowDarknessKey;	///< Options.ini RemasterShadowDarkness = 0..1.5 (default 1 = the map's classic shadow colour on sunlit flat ground)
	AsciiString m_remasterShadowDarkness;	///< -remasterShadowDarkness <0..1.5>: overrides RemasterShadowDarkness
	AsciiString m_remasterShadowClassic;	///< -remasterShadowClassic <both|off>: testing aid (W5/F5): both = the classic shadows drawn as well as the map (alignment checks); off = no shadows at all (the map off and the classic ones left out)
	AsciiString m_remasterShadowBias;	///< -remasterShadowBias <depth,normal,slope>: testing aid (W5/F5), the biases in world units / texels / slope (empty or 0 = the renderer's defaults 0.6 / 1.5 / 2)
	// W5/F5 chunk 3 (soft and stable shadows; after the last remaster member, G56)
	Real m_remasterShadowSoftnessKey;	///< Options.ini RemasterShadowSoftness = 0..2 (default 1): the penumbra's scale (0 = a thin anti-aliased edge)
	AsciiString m_remasterShadowSoftness;	///< -remasterShadowSoftness <0..2>: overrides RemasterShadowSoftness
	AsciiString m_remasterShadowFilter;	///< -remasterShadowFilter <soft|pcf|hard>: testing aid (W5/F5), the shadow edge filter (default soft, contact-hardening)
	AsciiString m_remasterShadowFit;	///< -remasterShadowFit <stable|chunk2>: testing aid (W5/F5), chunk2 = chunk 2's unsnapped orthographic fit with hard edges (the shimmer comparison)
	AsciiString m_remasterShadowFitOffset;	///< -remasterShadowFitOffset <dx,dy>: testing aid (W5/F5), world units added to the shadow map's placement only (the shimmer test)
	// W5/F5 chunk 4 (tuning; after the last remaster member, G56)
	Int m_remasterShadowModelKey;	///< Options.ini RemasterShadowDarkness = Physical [0..1.5]: 1 = the physical model (the light the sun no longer adds); 0 = classic (a number)
	Real m_remasterShadowLengthKey;	///< Options.ini RemasterShadowLength = 0.5..2 (default 1 = the map's sun): the shadows' length, render only
	AsciiString m_remasterShadowLength;	///< -remasterShadowLength <0.5..2>: overrides RemasterShadowLength
	Int m_remasterShadowInfantryDecalsKey;	///< Options.ini RemasterShadowInfantryDecals = Off (default) / On: infantry keep their classic round decal and cast no map shadow
	AsciiString m_remasterShadowInfantryDecals;	///< -remasterShadowInfantryDecals <on|off>: overrides RemasterShadowInfantryDecals
	Int m_remasterShadowTerrainKey;	///< Options.ini RemasterShadowTerrain = Off (default) / On: the terrain (hills, cliffs) casts shadows too
	AsciiString m_remasterShadowTerrain;	///< -remasterShadowTerrain <on|off>: overrides RemasterShadowTerrain
	AsciiString m_remasterShadowOffscreen;	///< -remasterShadowOffscreen <on|off>: testing aid (W5/F5), objects just off screen cast into the view (default on)
	Int m_remasterPauseSelect;	///< -remasterPauseSelect <n>: testing aid (W5/F5 chunk 5), at the -remasterPauseAtFrame pause select up to n units on screen (0 = none)
	AsciiString m_remasterCaptureList;	///< -remasterCaptureList <file>: testing aid, after the replay or map has loaded, pause at each listed logic frame and capture every view listed for it into a PNG, one launch for many views (W3DRemasterCaptureList.cpp; default empty = off)
	// F6 (soft particles; after the last remaster member, G56)
	Int m_remasterSoftParticles;	///< Options.ini RemasterSoftParticles = Off (default) / On (0 / 1): the native renderer fades particles where they meet the terrain and models, the 3D world only (F6; needs the native renderer's extension version 16)
	AsciiString m_remasterSoftParticlesSwitch;	///< -remasterSoftParticles <on|off|resolveonly>: overrides RemasterSoftParticles (resolveonly is a testing aid: the depth is made, nothing is softened)
	Real m_remasterSoftParticlesFadeKey;	///< Options.ini RemasterSoftParticlesFade = 0.05..4 (default 0.5): the fade length as a fraction of each particle's size
	AsciiString m_remasterSoftParticlesFade;	///< -remasterSoftParticlesFade <0.05..4>: overrides RemasterSoftParticlesFade
	Int m_remasterSoftParticlesStreaksKey;	///< Options.ini RemasterSoftParticlesStreaks = Off / On (default, 1): trails soften too
	AsciiString m_remasterSoftParticlesStreaks;	///< -remasterSoftParticlesStreaks <on|off>: overrides RemasterSoftParticlesStreaks
	AsciiString m_remasterSoftParticlesDistance;	///< -remasterSoftParticlesDistance <units>: testing aid (F6), one constant fade length for every particle (empty = size-aware)
	AsciiString m_remasterSoftParticlesCurve;	///< -remasterSoftParticlesCurve <linear|smooth|contrast>: testing aid (F6), the fade's shape (empty = smooth)
	AsciiString m_remasterSoftParticlesDepth;	///< -remasterSoftParticlesDepth <minmax|closest|farthest>: testing aid (F6), the MSAA depth rule (empty = minmax)
	// Phase 6 (HD textures; after the last remaster member)
	Int m_remasterHDTextures;	///< Options.ini RemasterHDTextures = Off (default) / On (0 / 1): mount the HD texture archives (GameData\RemasterHD\*.hdbig) in front of retail and the Community Patch; image paths under Art\Textures only
	AsciiString m_remasterHDTexturesSwitch;	///< -remasterHDTextures <on|off>: overrides RemasterHDTextures
	AsciiString m_remasterHDTexturesDir;	///< -remasterHDTexturesDir <folder>: testing aid, mount *.hdbig and *.big from this folder instead of GameData\RemasterHD (implies on unless -remasterHDTextures off)
	Int m_remasterHDTerrainFiles;	///< set by ArchiveFileSystem::loadMods: how many of the mounted HD files are terrain tiles (Art\Terrain\*.tga)
	Int m_remasterHDTerrainFileScale;	///< set by ArchiveFileSystem::loadMods: 4 when a mounted HD terrain tile is about 4x its original on a side (manifest sizes), 2 for 2x, 0 = none
	Int m_remasterHDTerrainScale;	///< -remasterHDTerrainScale <1|2|4>: terrain tile atlas scale; 0 = automatic (the HD terrain files' scale, 32-bit at most 2, else 1)
	Int m_remasterHDTexturesFiles;	///< set by ArchiveFileSystem::loadMods: how many HD texture files were mounted (0 = HD textures off or no pack); the 2D renderer allows mips on UI pages when > 0
	// Sharp interface (hud-art track): high-res command-bar art, cameos and emblems. Client drawing only.
	AsciiString m_remasterSharpHUDArtDir;	///< -remasterSharpHUDArtDir <folder>: testing aid, mount *.hdbig and *.big from this folder instead of GameData\RemasterHUD (does NOT turn the switch on)
	Int m_remasterSharpHUDArtFiles;	///< set by ArchiveFileSystem::loadMods: how many high-res interface pages were mounted (0 = switch off, screen not larger than 1080p, or no pack); the 2D renderer allows mips on UI pages when > 0
	AsciiString m_remasterSoftParticlesRange;	///< -remasterSoftParticlesRange <min,max>: testing aid (F6), the shortest and longest fade lengths in world units (empty = 1,40)
	// F4 chunk 2 (screen-space ambient occlusion; after the last remaster member, G56)
	Int m_remasterSSAO;	///< Options.ini RemasterSSAO = Off (default) / Low / High (0 / 1 / 2): the native renderer darkens the 3D world's corners, contacts and crevices by their ambient occlusion (F4; needs the native renderer's extension version 17)
	AsciiString m_remasterSSAOSwitch;	///< -remasterSSAO <off|low|high>: overrides RemasterSSAO (empty = the Options.ini value)
	Real m_remasterSSAOStrengthKey;	///< Options.ini RemasterSSAOStrength = 0..2 (default 1)
	AsciiString m_remasterSSAOStrength;	///< -remasterSSAOStrength <0..2>: overrides RemasterSSAOStrength
	Real m_remasterSSAORadiusKey;	///< Options.ini RemasterSSAORadius = 4..32 world units (default 12): the occlusion's reach
	AsciiString m_remasterSSAORadius;	///< -remasterSSAORadius <4..32>: overrides RemasterSSAORadius
	AsciiString m_remasterSSAOModel;	///< -remasterSSAOModel <multiply|ambient>: testing aid (F4), how the occlusion is applied (default multiply in chunk 2)
	AsciiString m_remasterSSAOSlices;	///< -remasterSSAOSlices <1..8>: testing aid (F4), directions per pixel (empty = the quality's)
	AsciiString m_remasterSSAOSteps;	///< -remasterSSAOSteps <1..16>: testing aid (F4), samples per side of each direction (empty = the quality's)
	AsciiString m_remasterSSAOFalloff;	///< -remasterSSAOFalloff <0..1>: testing aid (F4), the share of the radius over which distant occluders fade (default 0.4)
	AsciiString m_remasterSSAOThickness;	///< -remasterSSAOThickness <0|1..1000>: testing aid (F4), occluders more than this in front of the receiver count less (0 = off, the default)
	AsciiString m_remasterSSAODenoise;	///< -remasterSSAODenoise <0|1|2>: testing aid (F4), passes of the depth-aware filter (default 1)
	AsciiString m_remasterSSAOTerrain;	///< -remasterSSAOTerrain <on|off>: testing aid (F4), whether the terrain receives the occlusion (default on)
	AsciiString m_remasterSSAOEdges;	///< -remasterSSAOEdges <sample|pixel>: testing aid (F4), MSAA edges per sample (default) or the pixel's value in every sample
	AsciiString m_remasterSSAOMultiBounce;	///< -remasterSSAOMultiBounce <on|off>: testing aid (F4 chunk 3), bright surfaces lift their occlusion (default on)
	AsciiString m_remasterSSAOEdgeFade;	///< -remasterSSAOEdgeFade <0..0.25>: testing aid (F4 chunk 3), the share of the screen over which the occlusion fades out at its edges (default 0.02)
	Bool m_remasterCaptureDepth;	///< -remasterCaptureDepth: testing aid (F4 chunk 3), with RemasterSSAO on each capture PNG gets the view-space depth as a .pfm next to it
	// F7 chunk 2 (normal maps on units and buildings; after the last remaster member, G56)
	Int m_remasterNormalMaps;	///< Options.ini RemasterNormalMaps = Off (default) / On (0 / 1): the native renderer lights units and buildings per pixel with normal maps derived from their own textures, the 3D world only (F7; needs the native renderer's extension version 18)
	AsciiString m_remasterNormalMapsSwitch;	///< -remasterNormalMaps <on|off>: overrides RemasterNormalMaps
	Real m_remasterNormalMapStrengthKey;	///< Options.ini RemasterNormalMapStrength = 0..2 (default 1): scales the normal maps' slope
	AsciiString m_remasterNormalMapStrength;	///< -remasterNormalMapStrength <0..2>: overrides RemasterNormalMapStrength
	AsciiString m_remasterNormalMapTest;	///< -remasterNormalMapTest <flat|bumps|derived>: testing aid (F7), where the normal comes from (empty = derived)
	AsciiString m_remasterNormalMapScale;	///< -remasterNormalMapScale <0..64>: testing aid (F7), the derived normals' height scale (empty = 8)
	Bool m_remasterNormalMapFlipY;	///< -remasterNormalMapFlipY: testing aid (F7), the green convention flipped
	AsciiString m_remasterNormalMapDir;	///< -remasterNormalMapDir <folder>: testing aid (F7), link <folder>\<texture>_nrm.dds to each texture loaded (outside GameData; empty = none)
	Int m_remasterNormalMapTerrain;	///< Options.ini RemasterNormalMapTerrain = Off / On (default; 0 / 1): with RemasterNormalMaps on, the terrain too (F7 chunk 3)
	AsciiString m_remasterNormalMapTerrainSwitch;	///< -remasterNormalMapTerrain <on|off>: overrides RemasterNormalMapTerrain
	Real m_remasterNormalMapSpecularKey;	///< Options.ini RemasterNormalMapSpecular = 0..1 (default 0): the sun's highlights from roughness maps (F7 chunk 4)
	AsciiString m_remasterNormalMapSpecular;	///< -remasterNormalMapSpecular <0..1>: overrides RemasterNormalMapSpecular
	// F8 (water; after the last remaster member, G56)
	Int m_remasterWater;	///< Options.ini RemasterWater = Off (default) / On (Classic / Enhanced accepted): the native renderer shades the water with depth colour, ripples, refraction, reflections and a sun glint (F8; needs the native renderer's extension version 19)
	AsciiString m_remasterWaterSwitch;	///< -remasterWater <on|off>: overrides RemasterWater
	Real m_remasterWaterClarityKey;	///< Options.ini RemasterWaterClarity = 0..2 (default 1): how far one sees into the water
	AsciiString m_remasterWaterClarity;	///< -remasterWaterClarity <0..2>: overrides RemasterWaterClarity
	Real m_remasterWaterWavesKey;	///< Options.ini RemasterWaterWaves = 0..2 (default 1): ripple strength and refraction wobble
	AsciiString m_remasterWaterWaves;	///< -remasterWaterWaves <0..2>: overrides RemasterWaterWaves
	Real m_remasterWaterReflectionKey;	///< Options.ini RemasterWaterReflectionStrength = 0..2 (default 1): the Fresnel reflection's strength
	AsciiString m_remasterWaterReflection;	///< -remasterWaterReflectionStrength <0..2>: overrides RemasterWaterReflectionStrength
	AsciiString m_remasterWaterParts;	///< -remasterWaterParts <list>: testing aid (F8), only these parts: depth,refraction,reflection,specular,sparkles,foam,shadow (or none)
	Real m_remasterWaterFoamKey;	///< F8 chunk 3: Options.ini RemasterWaterFoam = 0..2 (default 1): the shore foam band
	AsciiString m_remasterWaterFoam;	///< -remasterWaterFoam <0..2>: overrides RemasterWaterFoam
	Int m_remasterWaterReflectionModeKey;	///< F8 chunk 3: Options.ini RemasterWaterReflection = Off | Screen (default) | Planar (= Screen): 0, 1, 2
	AsciiString m_remasterWaterReflectionMode;	///< -remasterWaterReflection <off|screen|planar>: overrides RemasterWaterReflection
	Int m_remasterWaterQualityKey;	///< F8 chunk 3: Options.ini RemasterWaterQuality = Medium | High (default): 0, 1
	AsciiString m_remasterWaterTime;	///< F8 chunk 3b: -remasterWaterTime <seconds>: testing aid, the new water's ripples, foam and lapping at a fixed phase (boards)
	AsciiString m_remasterWaterQuality;	///< -remasterWaterQuality <medium|high>: overrides RemasterWaterQuality
	// F9 (temporal anti-aliasing; after the last remaster member, G56)
	Int m_remasterTaa;	///< Options.ini RemasterTAA = Off (default) / On (0 / 1): the native renderer's temporal anti-aliasing of the opaque 3D world (F9; needs the extension version 20)
	AsciiString m_remasterTaaSwitch;	///< -remasterTAA <on|off>: overrides RemasterTAA
	Real m_remasterTaaStabilityKey;	///< Options.ini RemasterTaaStability = 0..1 (default 0.5): how much history is kept
	AsciiString m_remasterTaaStability;	///< -remasterTaaStability <0..1>: overrides RemasterTaaStability
	Real m_remasterTaaSharpenKey;	///< Options.ini RemasterTaaSharpen = 0..1 (default 0.25): the sharpen after the blend
	AsciiString m_remasterTaaSharpen;	///< -remasterTaaSharpen <0..1>: overrides RemasterTaaSharpen
	AsciiString m_remasterTaaJitter;	///< -remasterTaaJitter <off|8|16>: testing aid (F9), the jitter sequence (empty = 8)
	AsciiString m_remasterTaaClip;	///< -remasterTaaClip <variance|off>: testing aid (F9), the history clip (empty = variance)
	AsciiString m_remasterTaaHistory;	///< -remasterTaaHistory <catmull|bilinear>: testing aid (F9), the history filter (empty = catmull)
	Bool m_remasterTaaWithPostAA;	///< -remasterTaaWithPostAA: testing aid (F9), F1's FXAA/SMAA still runs after TAA
	AsciiString m_remasterTaaDebug;	///< -remasterTaaDebug <velocity|age>: testing aid (F9 chunk 3), a debug view of the motion or the history's age
	Int m_remasterRenderClock;	///< -remasterRenderClock <fps>: testing aid (F9), smooth mode's logic accumulator adds exactly 1/fps per render update (0 = the measured time)
	AsciiString m_remasterPausePan;	///< -remasterPausePan <dx,dy[,frames]>: testing aid (F9), after -remasterPauseAtFrame's pause the camera scrolls by dx,dy (keyboard scroll units) for the last frames (8) before the capture, each saved
	AsciiString m_remasterTaaMotion;	///< -remasterTaaMotion <camera|rigid|full>: testing aid (F9 chunk 4), which motion TAA follows (empty = full)
	AsciiString m_remasterTaaReference;	///< -remasterTaaReference <n>: testing aid (F9 chunk 4), paused: an equal average of the first n (2..256) jittered frames
	AsciiString m_remasterTaaPoint;	///< -remasterTaaPoint <opaque|scene>: testing aid (F9 chunk 4), where TAA runs (empty = opaque)
	// shade track, plan B (smooth shading on round parts; after the last remaster member, G56)
	Int m_remasterSmoothShading;	///< Options.ini RemasterSmoothShading = Off (default) / On (0 / 1): at load, round parts (wheels, tyres, barrels, drums, round tanks: by mesh name and shape) get smooth vertex normals so they look round in the light; normals only, positions and names unchanged (client only, no renderer extension)
	Int m_remasterHDModels;	///< Options.ini RemasterHDModels = Off (default) / On (0 / 1): mount replacement models (GameData\RemasterModels\*.hdbig, shade track plan E: rounder wheels) in front of retail and the Community Patch; only art\w3d\*.w3d files listed in the archive's 0hr_modelmanifest.txt whose original matches (bytes + CRC) and whose logic-visible chunks (bones, HLOD, animations, mesh names and flags) are byte-identical to it
	AsciiString m_remasterHDModelsSwitch;	///< -remasterHDModels <on|off>: overrides RemasterHDModels
	AsciiString m_remasterHDModelsDir;	///< -remasterHDModelsDir <folder>: testing aid, mount *.hdbig from this folder instead of GameData\RemasterModels (implies on unless -remasterHDModels off)
	Int m_remasterHDModelsFiles;	///< set by ArchiveFileSystem::loadMods: how many replacement models were mounted
	Int m_remasterHDUnits;	///< Options.ini RemasterHDUnits = Off (default, also when missing) / On (0 / 1): "HD unit models", mount GameData\RemasterModels\0HR_HDUnits*.hdbig (replacement models checked like RemasterHDModels' and mounted in front of the rounder-tyre pack, plus their ZHR_ parts and remaster\addons\hd_*.txt table); Common\RemasterHDUnits.h
	AsciiString m_remasterHDUnitsSwitch;	///< -remasterHDUnits <on|off>: overrides RemasterHDUnits
	AsciiString m_remasterHDUnitsDir;	///< -remasterHDUnitsDir <folder>: testing aid, mount 0HR_HDUnits*.hdbig from this folder instead of GameData\RemasterModels (implies on unless -remasterHDUnits off)
	Int m_remasterHDUnitsFiles;	///< set by ArchiveFileSystem::loadMods: how many HD unit models were mounted
	Int m_remasterHDUnitsParts;	///< set by ArchiveFileSystem::loadMods: how many HD unit parts / textures / tables were mounted
	AsciiString m_remasterSmoothShadingSwitch;	///< -remasterSmoothShading <on|off|log>: overrides RemasterSmoothShading (log = on, and each smoothed mesh is written to the release log)
	// Draw track (plan A / G): client drawing only, never read by the logic.
	Int m_remasterSmoothWheels;	///< Options.ini RemasterSmoothWheels = Off (default) / On: in smooth mode, wheel spin, steering, cab turn and tread scroll are drawn between logic frames like the unit itself
	AsciiString m_remasterSmoothWheelsSwitch;	///< -remasterSmoothWheels <on|off>: overrides RemasterSmoothWheels
	Int m_remasterSmoothAnimations;	///< Options.ini RemasterSmoothAnimations = Off (default) / On: model animations (e.g. the Gattling barrels) are drawn between their key frames instead of snapping to the nearest one
	AsciiString m_remasterSmoothAnimationsSwitch;	///< -remasterSmoothAnimations <on|off>: overrides RemasterSmoothAnimations
	Real m_remasterSuspensionKey;	///< Options.ini RemasterSuspension = 1..3 (default 1 = the GO look): strength of the drawn squat, nose dip, lean and rock of ground vehicles
	AsciiString m_remasterSuspension;	///< -remasterSuspension <1..3>: overrides RemasterSuspension
	// fx track (lit particles; after the last remaster member)
	Int m_remasterLitParticles;	///< Options.ini RemasterLitParticles = Off (default) / On: smoke and dust lit by the sun and by fires and explosions (needs the soft particles on)
	AsciiString m_remasterLitParticlesSwitch;	///< -remasterLitParticles <on|off>: overrides RemasterLitParticles
	Real m_remasterLitParticlesStrengthKey;	///< Options.ini RemasterLitParticlesStrength = 0..1 (default 0.6): how much the sun's side of a puff is brighter
	AsciiString m_remasterLitParticlesStrength;	///< -remasterLitParticlesStrength <0..1>: overrides it
	Real m_remasterParticleDensityKey;	///< Options.ini RemasterParticleDensity = 0..2 (default 0): thicker smoke and dust (alpha x (1 + d)), lit particles only
	AsciiString m_remasterParticleDensity;	///< -remasterParticleDensity <0..2>: overrides it
	Real m_remasterParticleFireLightKey;	///< Options.ini RemasterParticleFireLight = 0..4 (default 1): fires and explosions light the smoke near them
	AsciiString m_remasterParticleFireLight;	///< -remasterParticleFireLight <0..4>: overrides it
	Int m_remasterSceneLights;	///< Options.ini RemasterSceneLights = Off (default) / On: explosions and fires light the ground, units and buildings per pixel
	AsciiString m_remasterSceneLightsSwitch;	///< -remasterSceneLights <on|off>: overrides RemasterSceneLights
	Real m_remasterSceneLightsStrengthKey;	///< Options.ini RemasterSceneLightsStrength = 0..4 (default 1)
	AsciiString m_remasterSceneLightsStrength;	///< -remasterSceneLightsStrength <0..4>: overrides it
	Real m_remasterFogKey;	///< Options.ini RemasterFog = 0..1 (default 0 = off): distance and low height haze (fog track)
	AsciiString m_remasterFog;	///< -remasterFog <0..1>: overrides RemasterFog
	Int m_remasterHeatHaze;	///< Options.ini RemasterHeatHaze = Off (default, also when missing) / On: shimmering air over heat sources (client drawing only, never read by logic)
	AsciiString m_remasterHeatHazeSwitch;	///< -remasterHeatHaze <on|off>: overrides RemasterHeatHaze
	Int m_remasterSkyDome;	///< Options.ini RemasterSkyDome = Off (default, also when missing) / On: a sky and far land where the view shows past the map (client drawing only, never read by logic)
	AsciiString m_remasterSkyDomeSwitch;	///< -remasterSkyDome <on|off>: overrides RemasterSkyDome
	AsciiString m_remasterHeatHazeStrength;	///< -remasterHeatHazeStrength <0..4>: testing aid, scales the shimmer (1 = the designed look)
	Int m_remasterAutoTrim;	///< Options.ini RemasterAutoTrim = Off (default, also when missing) / On: while the frame rate stays low, the client drops visual extras step by step and brings them back when it recovers (drawing only, never read by logic)
	AsciiString m_remasterAutoTrimSwitch;	///< -remasterAutoTrim <on|off|log>: overrides RemasterAutoTrim (log = on + a line for every change)
	AsciiString m_remasterAutoTrimTarget;	///< -remasterAutoTrimTarget <fps>: testing aid, the frame rate to hold (empty = 55)
	AsciiString m_remasterAutoTrimForce;	///< -remasterAutoTrimForce <0..4>: testing aid, that trim level all the time (pictures of each level)
	Int m_remasterSceneLightsShadows;	///< Options.ini RemasterSceneLightsShadows = Off (default) / On: things block the scene lights (screen-space shadows)
	AsciiString m_remasterSceneLightsShadowsSwitch;	///< -remasterSceneLightsShadows <on|off>: overrides it
	Int m_remasterSteadyLightPulses;	///< Options.ini RemasterSteadyLightPulses = Off (default) / On: explosion/fire flashes fade per logic frame, not per drawn frame
	AsciiString m_remasterSteadyLightPulsesSwitch;	///< -remasterSteadyLightPulses <on|off>: overrides it
	AsciiString m_remasterSceneLightsMax;	///< -remasterSceneLightsMax <1..16>: testing aid, the most lights used (empty = 16)
	// Upgrade parts (draw-only add-ons, docs\plans\MODELS_AND_UPGRADES.md section 3; after the last remaster member, G56)
	Int m_remasterUpgradeParts;	///< Options.ini RemasterUpgradeParts = Off (default) / On (0 / 1): units show small extra parts for upgrades they have (client only, never read by logic)
	AsciiString m_remasterUpgradePartsSwitch;	///< -remasterUpgradeParts <on|off>: overrides RemasterUpgradeParts
	Int m_remasterGlowTracers;	///< Options.ini RemasterGlowTracers = Off (default, also when missing) / On: glowing bullet tracers (client drawing only, never read by logic)
	AsciiString m_remasterGlowTracersSwitch;	///< -remasterGlowTracers <on|off>: overrides RemasterGlowTracers
	Int m_remasterSkyAmbient;	///< Options.ini RemasterSkyAmbient = Off (default, also when missing) / On: sky / ground hemisphere ambient light on lit models (client drawing only, never read by logic)
	AsciiString m_remasterSkyAmbientSwitch;	///< -remasterSkyAmbient <on|off>: overrides RemasterSkyAmbient
	Int m_remasterAlphaToCoverage;	///< Options.ini RemasterAlphaToCoverage = Off (default, also when missing) / On: alpha-to-coverage on fences, foliage and other cut-out textures (MSAA) (client drawing only, never read by logic)
	AsciiString m_remasterAlphaToCoverageSwitch;	///< -remasterAlphaToCoverage <on|off>: overrides RemasterAlphaToCoverage
	Int m_remasterTeamGlow;	///< Options.ini RemasterTeamGlow = Off (default, also when missing) / On: a soft glow of the team colour on team-colour parts, feeding the bloom (client drawing only, never read by logic)
	AsciiString m_remasterTeamGlowSwitch;	///< -remasterTeamGlow <on|off>: overrides RemasterTeamGlow
	Int m_remasterGroundParticles;	///< Options.ini RemasterGroundParticles = Off (default, also when missing) / On: ground-aligned particles follow the shape of the terrain (client drawing only, never read by logic)
	AsciiString m_remasterGroundParticlesSwitch;	///< -remasterGroundParticles <on|off>: overrides RemasterGroundParticles
	Int m_remasterBlowingSand;	///< Options.ini RemasterBlowingSand = Off (default, also when missing) / On: blowing sand (snow) wisps near the camera on desert (snow) maps (client drawing only, never read by logic)
	AsciiString m_remasterBlowingSandSwitch;	///< -remasterBlowingSand <on|off>: overrides RemasterBlowingSand
	Int m_remasterSmokeShadows;	///< Options.ini RemasterSmokeShadows = Off (default, also when missing) / On: thick smoke throws soft faint shadows on the ground (client drawing only, never read by logic)
	AsciiString m_remasterSmokeShadowsSwitch;	///< -remasterSmokeShadows <on|off|log>: overrides RemasterSmokeShadows
	Int m_remasterSmokeCap;	///< Options.ini RemasterSmokeCap = Off (default, also when missing) / On: smoke particles get an extra budget past the particle cap (client particles only, never read by logic)
	AsciiString m_remasterSmokeCapSwitch;	///< -remasterSmokeCap <on|off>: overrides RemasterSmokeCap
	AsciiString m_remasterSkyAmbientStrength;	///< testing aid -remasterSkyAmbientStrength <0..3> (1 = the designed look)
	Int m_remasterRoadWheels;	///< Options.ini RemasterRoadWheels = Off (default) / On (0 / 1): tanks show turning road wheels (draw-only ZHR_RW add-ons, client only, never read by logic)
	AsciiString m_remasterRoadWheelsSwitch;	///< -remasterRoadWheels <on|off>: overrides RemasterRoadWheels
	Int m_remasterBuildingDebris;	///< Options.ini RemasterBuildingDebris = Off (default) / On (0 / 1): buildings throw client-only debris chunks when they turn to rubble (W3DRemasterDebris, never read by logic)
	AsciiString m_remasterBuildingDebrisSwitch;	///< -remasterBuildingDebris <on|off|log>: overrides RemasterBuildingDebris (log = on + testing aid: one log line per building rubble / damage event)
	AsciiString m_remasterBuildingDebrisDemo;	///< testing aid -remasterBuildingDebrisDemo <frame>[,<start>]: at that logic frame the client breaks up (drawing only) the 3 buildings nearest Player_<start>_Start (default 1), for fixed-frame pictures
	Int m_remasterTankDeaths;	///< Options.ini RemasterTankDeaths = Off (default) / On (0 / 1): client-only tank death effects (turret pop-off, burning hulk, secondary blasts; never read by logic)
	AsciiString m_remasterTankDeathsSwitch;	///< -remasterTankDeaths <on|off>: overrides RemasterTankDeaths
	Int m_remasterBattleScars;	///< Options.ini RemasterBattleScars = Off (default, also when missing) / On: lasting scorch marks (client drawing only, never read by logic)
	AsciiString m_remasterBattleScarsSwitch;	///< -remasterBattleScars <on|off>: overrides RemasterBattleScars
	Int m_remasterSmoothShroud;	///< Options.ini RemasterSmoothShroud = Off (default, also when missing) / On: smooth fog-of-war edge (client drawing only, never read by logic)
	AsciiString m_remasterSmoothShroudSwitch;	///< -remasterSmoothShroud <on|off>: overrides RemasterSmoothShroud
	Int m_remasterSharpHUD;	///< Options.ini RemasterSharpHUD = Off (default, also when missing) / On: sharp, screen-sized on-unit markers and interface art (client drawing only, never read by logic)
	AsciiString m_remasterSharpHUDSwitch;	///< -remasterSharpHUD <on|off>: overrides RemasterSharpHUD
	Int m_remasterClassicHealthBars;	///< Options.ini RemasterClassicHealthBars = Off (default, also when missing: GO's health bars) / On: our old health bars (client drawing only, never read by logic)
	AsciiString m_remasterClassicHealthBarsSwitch;	///< -remasterClassicHealthBars <on|off>: overrides RemasterClassicHealthBars
	Int m_remasterModernMenu;	///< Options.ini RemasterModernMenu = On (default, also when missing) / Off: modern shell menu drawing (client drawing only, never read by logic)
	AsciiString m_remasterModernMenuSwitch;	///< -remasterModernMenu <on|off>: overrides RemasterModernMenu
	AsciiString m_remasterHUDScale;	///< Options.ini RemasterHUDScale = on-unit marker size in percent (50..300, 100 when missing), as written (client drawing only)
	AsciiString m_remasterHUDScaleSwitch;	///< -remasterHUDScale <percent>: overrides RemasterHUDScale
	Bool m_remasterHudDemo;	///< -remasterHudDemo: testing aid for pictures, selected units also show sample rank chevrons, ammo pips and passenger pips (drawing only)
	Real m_remasterBattleScarsLife;	///< Options.ini RemasterBattleScarsLife = seconds a mark lasts (default 900, 0 = never fades)
	AsciiString m_remasterBattleScarsLifeSwitch;	///< -remasterBattleScarsLife <seconds>: overrides it (testing aid)
	Int m_remasterBattleScarsMax;	///< Options.ini RemasterBattleScarsMax = the most marks kept (default 1500)
	AsciiString m_remasterBattleScarsMaxSwitch;	///< -remasterBattleScarsMax <n>: overrides it (testing aid)
	Int m_remasterRagdolls;	///< Options.ini RemasterRagdolls = Off (default) / On (0 / 1): dying infantry go limp (client-side pose only, never read by logic)
	AsciiString m_remasterRagdollsSwitch;	///< -remasterRagdolls <on|off>: overrides RemasterRagdolls
	// 0 Hour Remastered weather (rain): drawing only, never read by logic
	Int m_remasterRain;	///< Options.ini RemasterRain = 0 off (default) / 1 some maps (picked by the map name) / 2 always (never on snow maps): rain streaks, splashes, wet ground and an overcast grade (W3DRemasterRain, drawing only)
	AsciiString m_remasterRainSwitch;	///< -remasterRain <off|some|always>: overrides RemasterRain
	Int m_remasterSnowFX;	///< Options.ini RemasterSnowFX = 0 (default) / 1: upgraded layered snow on maps whose weather snows (drawing only, never read by logic)
	AsciiString m_remasterSnowFXSwitch;	///< -remasterSnowFX <on|off|1|0>: overrides RemasterSnowFX
	Int m_remasterWaterWakes;	///< Options.ini RemasterWaterWakes = Off (default, also when missing) / On: foam wakes, bow spray, splashes and rings on water (W3DRemasterWakes, drawing only, never read by logic)
	AsciiString m_remasterWaterWakesSwitch;	///< -remasterWaterWakes <on|off>: overrides RemasterWaterWakes
	Int m_remasterRotorWash;	///< Options.ini RemasterRotorWash = Off (default, also when missing) / On: dust on the ground and spray on water under low helicopters (W3DRemasterRotorWash, drawing only, never read by logic)
	AsciiString m_remasterRotorWashSwitch;	///< -remasterRotorWash <on|off>: overrides RemasterRotorWash
	AsciiString m_remasterRotorWashDemo;	///< testing aid -remasterRotorWashDemo <frame>[,<mode>[,<start>[,<camera height>]]]: the pause camera looks at a low helicopter (mode 0) or client-only virtual helicopters make the wash (1 ground, 2 water; effects only)
	Int m_remasterWaterRainRipples;	///< Options.ini RemasterWaterRainRipples = Off (default, also when missing) / On: rain rings, splash dots and a rougher surface on the new water while RemasterRain rains on the map (water.hlsl, drawing only, never read by logic)
	Int m_remasterWaterCaustics;	///< Options.ini RemasterWaterCaustics = Off (default, also when missing) / On: flickering sunlight patterns on the bed of shallow water (the new water's shader, drawing only, never read by logic)
	AsciiString m_remasterWaterCausticsSwitch;	///< -remasterWaterCaustics <on|off>: overrides RemasterWaterCaustics
	AsciiString m_remasterWaterRainRipplesSwitch;	///< -remasterWaterRainRipples <on|off>: overrides RemasterWaterRainRipples
	Int m_remasterWaterRefraction;	///< Options.ini RemasterWaterRefraction = Off (default, also when missing) / On: the bed and things under the water wobble with the waves (the new water's shader, drawing only, never read by logic)
	AsciiString m_remasterWaterRefractionSwitch;	///< -remasterWaterRefraction <on|off>: overrides RemasterWaterRefraction
	Int m_remasterShoreWaves;	///< Options.ini RemasterShoreWaves = Off (default, also when missing) / On: small waves rolling onto the shores (the new water's shader, drawing only, never read by logic)
	AsciiString m_remasterShoreWavesSwitch;	///< -remasterShoreWaves <on|off>: overrides RemasterShoreWaves
	AsciiString m_remasterWaterWakesDemo;	///< testing aid -remasterWaterWakesDemo <frame>[,<start>]: from that logic frame a client-only virtual boat circles on the water nearest the camera (effects only, no object)
	Bool m_remasterUpgradePartsForce;	///< -remasterUpgradePartsForce: testing aid, every unit in the add-on table shows its parts whether or not it has the upgrade (picture boards; client only)
	Int m_remasterModelsFiles;	///< set by ArchiveFileSystem::loadMods: how many add-on models (art\w3d\zhr_*.w3d) were mounted from GameData\RemasterModels

	// the trailing '\' is included!
  const AsciiString &getPath_UserData() const { return m_userDataDir; }

private:

	static UnsignedInt generateExeCRC();

	static const FieldParse s_GlobalDataFieldParseTable[];

	// this is private, since we read the info from Windows and cache it for
	// future use. No one is allowed to change it, ever. (srj)
	AsciiString m_userDataDir;

	// just the "leaf name", read from INI. private because no one is ever allowed
	// to look at it directly; they must go thru getPath_UserData().
	AsciiString m_userDataLeafName;
	AsciiString BuildUserDataPath();

	static GlobalData *m_theOriginal;		///< the original global data instance (no overrides)
	GlobalData *m_next;									///< next instance (for overrides)
	virtual GlobalData *newOverride();		/** create a new override, copy data from previous
																			override, and return it */

#if defined(_MSC_VER) && _MSC_VER < 1300
	GlobalData(const GlobalData& that) { DEBUG_CRASH(("unimplemented")); }
	GlobalData& operator=(const GlobalData& that) { DEBUG_CRASH(("unimplemented")); return *this; }
#else
	GlobalData(const GlobalData& that) = delete;
	GlobalData& operator=(const GlobalData& that) = default;
#endif

};

// singleton
extern GlobalData* TheWritableGlobalData;

// use TheGlobalData for all read-only accesses
#if __cplusplus >= 201703L
inline const GlobalData* const& TheGlobalData = TheWritableGlobalData;
#else
#define TheGlobalData ((const GlobalData*)TheWritableGlobalData)
#endif
