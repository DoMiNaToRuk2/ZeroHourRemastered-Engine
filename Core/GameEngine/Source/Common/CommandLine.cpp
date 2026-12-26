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


#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/ArchiveFileSystem.h"
#include "Common/CommandLine.h"
#include "Common/CRCDebug.h"
#include "Common/LocalFileSystem.h"
#include "Common/OptionPreferences.h"
#include "Common/Recorder.h"
#include "Common/RemasterAutoTest.h"
#include "Common/RemasterRules.h"
#include "Common/Diagnostic/FpTripwire.h"
#include "Common/Diagnostic/SimulationMathCrc.h"
#include "Common/version.h"
#include "Common/WorkingDirectory.h"
#include "GameClient/ClientInstance.h"
#include "GameClient/TerrainVisual.h" // for TERRAIN_LOD_MIN definition
#include "GameClient/GameText.h"
#include "GameNetwork/NetworkDefs.h"
#if defined(GENONLINE)
#include "GameNetwork/GenOnline/GenOnlineClientDescription.h"
#include "GameNetwork/GenOnline/GenOnlineGameFolder.h"
#include "GameNetwork/Online/OnlineProviderFactory.h"
#endif




Bool TheDebugIgnoreSyncErrors = FALSE;
Bool TheDebugIgnoreReplaySyncErrors = FALSE;
extern Int DX8Wrapper_PreserveFPU;

#ifdef DEBUG_CRC
Int TheCRCFirstFrameToLog = -1;
UnsignedInt TheCRCLastFrameToLog = 0xffffffff;
Bool g_keepCRCSaves = FALSE;
Bool g_saveDebugCRCPerFrame = FALSE;
AsciiString g_saveDebugCRCPerFrameDir;
Bool g_crcModuleDataFromLogic = FALSE;
Bool g_crcModuleDataFromClient = FALSE;
Bool g_verifyClientCRC = FALSE; // verify that GameLogic CRC doesn't change from client
Bool g_clientDeepCRC = FALSE;
Bool g_logObjectCRCs = FALSE;
#endif

#if defined(RTS_DEBUG)
extern Bool g_useStringFile;
#endif

// Retval is number of cmd-line args eaten
typedef Int (*FuncPtr)( char *args[], int num );

static const UnsignedByte F_NOCASE = 1; // Case-insensitive

struct CommandLineParam
{
	const char *name;
	FuncPtr func;
};

static void ConvertShortMapPathToLongMapPath(AsciiString &mapName)
{
	AsciiString path = mapName;
	AsciiString token;
	AsciiString actualpath;

	if (getFirstPathSeparator(path.str()) == nullptr)
	{
		DEBUG_CRASH(("Invalid map name %s", mapName.str()));
		return;
	}
	path.nextToken(&token, "\\/");
	while (!token.endsWithNoCase(".map") && (!token.isEmpty()))
	{
		actualpath.concat(token);
		actualpath.concat('\\');
		path.nextToken(&token, "\\/");
	}

	if (!token.endsWithNoCase(".map"))
	{
		DEBUG_CRASH(("Invalid map name %s", mapName.str()));
		return;
	}
	// remove the .map from the end.
	token.truncateBy(4);

	actualpath.concat(token);
	actualpath.concat('\\');
	actualpath.concat(token);
	actualpath.concat(".map");

	mapName = actualpath;
}

//=============================================================================
//=============================================================================
Int parseNoLogOrCrash(char *args[], int)
{
	DEBUG_CRASH(("-NoLogOrCrash not supported in this build"));
	return 1;
}

//=============================================================================
//=============================================================================
// 0 Hour Remastered (comfort options): notes for the display mode switch (W3DRemasterDisplayMode.cpp). -win / -fullscreen on
// the command line win over Options.ini RemasterDisplayMode; -remasterDisplayMode <Fullscreen|Borderless|Windowed> wins over both.
static Bool s_remasterWindowArgGiven = FALSE;
static char s_remasterDisplayModeSwitch[32] = "";
Bool RemasterDisplayMode_WindowArgGiven() { return s_remasterWindowArgGiven; }
const char* RemasterDisplayMode_SwitchText() { return s_remasterDisplayModeSwitch; }

Int parseRemasterDisplayMode(char *args[], int num)
{
	if (num > 1)
	{
		strlcpy(s_remasterDisplayModeSwitch, args[1], sizeof(s_remasterDisplayModeSwitch));
		return 2;
	}
	return 1;
}

Int parseWin(char *args[], int)
{
	s_remasterWindowArgGiven = TRUE;
	TheWritableGlobalData->m_windowed = true;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseNoMusic(char *args[], int)
{
	TheWritableGlobalData->m_musicOn = false;

	return 1;
}


//=============================================================================
//=============================================================================
Int parseNoVideo(char *args[], int)
{
	TheWritableGlobalData->m_videoOn = false;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseFPUPreserve(char *args[], int argc)
{
	if (argc > 1)
	{
		DX8Wrapper_PreserveFPU = atoi(args[1]);
	}
	return 2;
}

//=============================================================================
//=============================================================================
Int parseUseWaveEditor(char *args[], int num)
{
	TheWritableGlobalData->m_usingWaterTrackEditor = TRUE;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseFullViewport(char *args[], int num)
{
	TheWritableGlobalData->m_viewportHeightScale = 1.0f;

	return 1;
}

#if defined(GENONLINE)
//=============================================================================
//=============================================================================
Int parseOnlineProvider(char *args[], int num)
{
	if (num > 1)
	{
		SetCommandLineOnlineProvider(args[1]);
		return 2;
	}
	return 1;
}

#endif
#if defined(RTS_DEBUG)

//=============================================================================
//=============================================================================
Int parseUseCSF(char *args[], int)
{
	g_useStringFile = FALSE;
	return 1;
}

//=============================================================================
//=============================================================================
Int parseNoInputDisable(char *args[], int)
{
	TheWritableGlobalData->m_disableScriptedInputDisabling = true;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseNoFade(char *args[], int)
{
	TheWritableGlobalData->m_disableCameraFade = true;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseNoMilCap(char *args[], int)
{
	TheWritableGlobalData->m_disableMilitaryCaption = true;

	return 1;
}
#endif // RTS_DEBUG

//=============================================================================
//=============================================================================
Int parseDebugCRCFromFrame(char *args[], int argc)
{
#ifdef DEBUG_CRC
	if (argc > 1)
	{
		TheCRCFirstFrameToLog = atoi(args[1]);
	}
#endif
	return 2;
}

//=============================================================================
//=============================================================================
Int parseDebugCRCUntilFrame(char *args[], int argc)
{
#ifdef DEBUG_CRC
	if (argc > 1)
	{
		TheCRCLastFrameToLog = atoi(args[1]);
	}
#endif
	return 2;
}

//=============================================================================
//=============================================================================
Int parseKeepCRCSave(char *args[], int argc)
{
#ifdef DEBUG_CRC
	g_keepCRCSaves = TRUE;
#endif
	return 1;
}

//=============================================================================
//=============================================================================
Int parseSaveDebugCRCPerFrame(char* args[], int argc)
{
#ifdef DEBUG_CRC
	if (argc > 1)
	{
		g_saveDebugCRCPerFrame = TRUE;
		g_saveDebugCRCPerFrameDir = args[1];
		if (TheCRCFirstFrameToLog == -1)
			TheCRCFirstFrameToLog = 0;
	}
#endif
	return 2;
}

//=============================================================================
//=============================================================================
Int parseCRCLogicModuleData(char *args[], int argc)
{
#ifdef DEBUG_CRC
	g_crcModuleDataFromLogic = TRUE;
#endif
	return 1;
}

//=============================================================================
//=============================================================================
Int parseCRCClientModuleData(char *args[], int argc)
{
#ifdef DEBUG_CRC
	g_crcModuleDataFromClient = TRUE;
#endif
	return 1;
}

//=============================================================================
//=============================================================================
Int parseClientDeepCRC(char *args[], int argc)
{
#ifdef DEBUG_CRC
	g_clientDeepCRC = TRUE;
#endif
	return 1;
}

//=============================================================================
//=============================================================================
Int parseVerifyClientCRC(char *args[], int argc)
{
#ifdef DEBUG_CRC
	g_verifyClientCRC = TRUE;
#endif
	return 1;
}

//=============================================================================
//=============================================================================
Int parseLogObjectCRCs(char *args[], int argc)
{
#ifdef DEBUG_CRC
	g_logObjectCRCs = TRUE;
#endif
	return 1;
}

//=============================================================================
//=============================================================================
Int parseNetCRCInterval(char *args[], int argc)
{
#if defined(DEBUG_CRC) && !RETAIL_COMPATIBLE_NETWORKING
	if (argc > 1)
	{
		NET_CRC_INTERVAL = atoi(args[1]);
	}
#endif
	return 2;
}

//=============================================================================
//=============================================================================
Int parseReplayCRCInterval(char *args[], int argc)
{
#ifdef DEBUG_CRC
	if (argc > 1)
	{
		REPLAY_CRC_INTERVAL = atoi(args[1]);
	}
#endif
	return 2;
}

//=============================================================================
//=============================================================================
Int parseNoDraw(char *args[], int argc)
{
#ifdef DEBUG_CRC
	TheWritableGlobalData->m_noDraw = TRUE;
#endif
	return 1;
}

#if defined(RTS_DEBUG)

//=============================================================================
//=============================================================================
Int parseLogToConsole(char *args[], int)
{
#ifdef ALLOW_DEBUG_UTILS
	DebugSetFlags(DebugGetFlags() | DEBUG_FLAG_LOG_TO_CONSOLE);
#endif
	return 1;
}

#endif // RTS_DEBUG

//=============================================================================
//=============================================================================
Int parseNoAudio(char *args[], int)
{
	TheWritableGlobalData->m_audioOn = false;
	TheWritableGlobalData->m_speechOn = false;
	TheWritableGlobalData->m_soundsOn = false;
	TheWritableGlobalData->m_musicOn = false;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseNoWin(char *args[], int)
{
	s_remasterWindowArgGiven = TRUE;
	TheWritableGlobalData->m_windowed = false;

	return 1;
}

Int parseFullVersion(char *args[], int num)
{
	if (TheVersion && num > 1)
	{
		TheVersion->setShowFullVersion(atoi(args[1]) != 0);
	}
	return 1;
}

Int parseNoShadows(char *args[], int)
{
	TheWritableGlobalData->m_useShadowVolumes = false;
	TheWritableGlobalData->m_useShadowDecals = false;

	return 1;
}

Int parseMapName(char *args[], int num)
{
	if (num == 2)
	{
		TheWritableGlobalData->m_mapName.set( args[ 1 ] );
		ConvertShortMapPathToLongMapPath(TheWritableGlobalData->m_mapName);
	}
	return 1;
}

Int parseHeadless(char *args[], int num)
{
	TheWritableGlobalData->m_headless = TRUE;
	TheWritableGlobalData->m_playIntro = FALSE;
	TheWritableGlobalData->m_playSizzle = FALSE;

	// TheSuperHackers @fix bobtista 03/02/2026 Set DX8Wrapper_IsWindowed to false in headless
	// mode so that ignoringAsserts() works correctly throughout the entire process lifetime,
	// including during shutdown after TheGlobalData has been destroyed.
	extern bool DX8Wrapper_IsWindowed;
	DX8Wrapper_IsWindowed = false;

	return 1;
}

#if defined(GENONLINE)
Int parseExportStats(char *args[], int num)
{
	TheWritableGlobalData->m_exportStats = TRUE;
	return 1;
}

Int parseBotRunner(char *args[], int num)
{
	if (num > 1)
	{
		parseHeadless(args, num);
		TheWritableGlobalData->m_botRunner = TRUE;
		TheWritableGlobalData->m_botRunnerPlaylistId = atoi(args[1]);
		return 2;
	}
	return 1;
}

Int parseStatsUrl(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_statsUrl = args[1];
		return 2;
	}
	return 1;
}

#endif
Int parseReplay(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_simulateReplays.push_back(args[1]);

		TheWritableGlobalData->m_playIntro = FALSE;
		TheWritableGlobalData->m_playSizzle = FALSE;
		TheWritableGlobalData->m_shellMapOn = FALSE;

		// Make replay playback possible while other clients (possible retail) are running
		rts::ClientInstance::setMultiInstance(TRUE);
		rts::ClientInstance::skipPrimaryInstance();

		return 2;
	}
	return 1;
}

Int parseJobs(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_simulateReplayJobs = atoi(args[1]);
		if (TheGlobalData->m_simulateReplayJobs < SIMULATE_REPLAYS_SEQUENTIAL || TheGlobalData->m_simulateReplayJobs == 0)
		{
			printf("Invalid number of jobs: %d\n", TheGlobalData->m_simulateReplayJobs);
			exit(1);
		}
		return 2;
	}
	return 1;
}

// 0 Hour Remastered testing aid (-remasterMultiInstance): run as a secondary instance, like -replay does, so a menu or
// shell-map run for renderer tests works while another Zero Hour build holds the instance mutex. The game then uses the
// Options_InstanceNN.ini of its instance. Without the switch nothing changes.
Int parseRemasterMultiInstance(char *args[], int)
{
	rts::ClientInstance::setMultiInstance(TRUE);
	rts::ClientInstance::skipPrimaryInstance();
	return 1;
}

// 0 Hour Remastered: deterministic headless AI-vs-AI regression harness switches (see RemasterAutoTest.h).
static void prepareRemasterAutoTest()
{
	TheWritableGlobalData->m_playIntro = FALSE;
	TheWritableGlobalData->m_playSizzle = FALSE;
	TheWritableGlobalData->m_shellMapOn = FALSE;

	// Allow several harness runs (and a normal game) at the same time, like -replay does.
	rts::ClientInstance::setMultiInstance(TRUE);
	rts::ClientInstance::skipPrimaryInstance();
}

Int parseRemasterAutoTest(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setMap(args[1]);
		prepareRemasterAutoTest();
		return 2;
	}
	printf("-remasterAutoTest requires a map name\n");
	exit(2);
}

// 0 Hour Remastered (x64 chunk 2) diagnostics; all off unless given.
extern FILE *TheRemasterReplayCRCLog;

Int parseReplayCRCLog(char *args[], int num)
{
	if (num > 1)
	{
		TheRemasterReplayCRCLog = fopen(args[1], "w");
		if (TheRemasterReplayCRCLog == nullptr)
		{
			printf("-replayCRCLog: cannot write %s\n", args[1]);
			exit(2);
		}
		return 2;
	}
	return 1;
}

Int parseFpTripwire(char *args[], int num)
{
	if (num > 1)
	{
		FpTripwire::setOutput(args[1]);
		return 2;
	}
	return 1;
}

Int parseSimMathCrcReport(char *args[], int num)
{
	if (num > 1)
	{
		SimulationMathCrc::requestReport(args[1]);
		return 2;
	}
	return 1;
}

Int parseAutoTestListMaps(char *args[], int num)
{
	RemasterAutoTest::setListMaps();
	prepareRemasterAutoTest();
	return 1;
}

Int parseAutoTestSeed(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setSeed(atoi(args[1]));
		return 2;
	}
	return 1;
}

Int parseAutoTestSetupSeed(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setSetupSeed(atoi(args[1]));
		return 2;
	}
	return 1;
}

Int parseAutoTestFrames(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setFrames((UnsignedInt)strtoul(args[1], nullptr, 10));
		return 2;
	}
	return 1;
}

Int parseAutoTestPlayers(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setPlayers(atoi(args[1]));
		return 2;
	}
	return 1;
}

Int parseAutoTestOut(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setOutFile(args[1]);
		return 2;
	}
	return 1;
}

Int parseAutoTestReplay(char *args[], int num)
{
	if (num > 1)
	{
		AsciiString filename = args[1];
		if (!filename.endsWithNoCase(RecorderClass::getReplayExtention()))
		{
			printf("Invalid replay name \"%s\"\n", filename.str());
			exit(2);
		}
		RemasterAutoTest::setReplayName(args[1]);
		return 2;
	}
	return 1;
}

Int parseAutoTestAI(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setAILevels(args[1]);
		return 2;
	}
	return 1;
}

Int parseAutoTestFactions(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setFactions(args[1]);
		return 2;
	}
	return 1;
}

Int parseAutoTestStats(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setStatsFile(args[1]);
		return 2;
	}
	return 1;
}

Int parseAutoTestOldAI(char *args[], int num)
{
	if (num > 1)
	{
		RemasterAutoTest::setOldAISlots(args[1]);
		return 2;
	}
	return 1;
}

Int parseAutoTestNoReplay(char *args[], int num)
{
	RemasterAutoTest::setNoReplay();
	return 1;
}

Int parseUseCwd(char *[], int)
{
	// -useCwd restores the startup working directory.
	rts::WorkingDirectory::setStartupWorkingDirectory();
	return 1;
}

Int parseSetCwd(char *args[], int num)
{
	// -setCwd <path> overrides the working directory.
	if (num > 1)
	{
		rts::WorkingDirectory::setCustomWorkingDirectory(args[1]);
		return 2;
	}
	return 1;
}

#if defined(GENONLINE)
static std::vector<std::string> s_settingsOverlays;

Int parseSettings(char *args[], int num)
{
	if (num > 1)
	{
		s_settingsOverlays.push_back(args[1]);
		return 2;
	}
	return 1;
}

#endif
Int parseDataDir(char* args[], int num)
{
	if (num > 1)
	{
		// An empty folder would load the game folder a second time.
		AsciiString dataDir = args[1];
		if (dataDir.isNotEmpty())
		{
			// The archive loader appends the file mask straight to the folder, so it needs the separator.
			FileSystem::ensureTrailingPathSeparatorInPath(dataDir);
			TheWritableGlobalData->m_dataDirs.push_back(dataDir);
		}

		return 2;
	}

	return 1;
}

// 0 Hour Remastered (mods): -remasterMod <folder>, written by the launcher's Mods choice. The folder holds a mod made for the
// Zero Hour folder: its archives (.big, .gib, .ctr) and loose files (Data, Art, Maps...) go in front of the game's own
// (ArchiveFileSystem::mountRemasterMod). -mod keeps its old meaning.
Int parseRemasterMod(char *args[], int num)
{
	if (num > 1)
	{
		AsciiString dir = args[1];
		while (dir.endsWith("\\") || dir.endsWith("/"))
			dir.truncateBy(1);
		struct _stat statBuf;
		if (dir.getLength() > 3 && dir.getCharAt(1) == ':' && _stat(dir.str(), &statBuf) == 0 && (statBuf.st_mode & _S_IFDIR))
		{
			const Char *name = dir.str();
			for (const Char *c = name; *c; ++c)
				if (*c == '\\' || *c == '/')
					name = c + 1;
			TheWritableGlobalData->m_remasterModName = name;
			dir.concat('\\');
			TheWritableGlobalData->m_remasterModDir = dir;
			TheWritableGlobalData->m_modDir = dir;	// movies and mouse pointers are looked for here first
		}
		else
			std::fprintf(stderr, "-remasterMod: no such folder: %s\n", args[1]);
		return 2;
	}
	return 1;
}

// The mod's own name (its folder in Mods; the files can be some folders deeper): names its folder for saves.
Int parseRemasterModName(char *args[], int num)
{
	if (num > 1)
	{
		const AsciiString name = args[1];
		if (TheGlobalData->m_remasterModDir.isNotEmpty() && name.isNotEmpty() && strpbrk(name.str(), "\\/:") == nullptr
			&& name != "." && name != "..")
			TheWritableGlobalData->m_remasterModName = name;
		return 2;
	}
	return 1;
}

Int parseXRes(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_xResolution = atoi(args[1]);
		return 2;
	}
	return 1;
}

Int parseYRes(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_yResolution = atoi(args[1]);
		return 2;
	}
	return 1;
}

#if defined(RTS_DEBUG)
//=============================================================================
//=============================================================================
Int parseLatencyAverage(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_latencyAverage = atoi(args[1]);
	}
	return 2;
}

//=============================================================================
//=============================================================================
Int parseLatencyAmplitude(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_latencyAmplitude = atoi(args[1]);
	}
	return 2;
}

//=============================================================================
//=============================================================================
Int parseLatencyPeriod(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_latencyPeriod = atoi(args[1]);
	}
	return 2;
}

//=============================================================================
//=============================================================================
Int parseLatencyNoise(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_latencyNoise = atoi(args[1]);
	}
	return 2;
}

//=============================================================================
//=============================================================================
Int parsePacketLoss(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_packetLoss = atoi(args[1]);
	}
	return 2;
}

//=============================================================================
//=============================================================================
Int parseLowDetail(char *args[], int num)
{
	TheWritableGlobalData->m_terrainLOD = TERRAIN_LOD_MIN;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseNoDynamicLOD(char *args[], int num)
{
	TheWritableGlobalData->m_enableDynamicLOD = FALSE;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseNoStaticLOD(char *args[], int num)
{
	TheWritableGlobalData->m_enableStaticLOD = FALSE;

	return 1;
}

//=============================================================================
//=============================================================================
Int parseFPSLimit(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_framesPerSecondLimit = atoi(args[1]);
	}
	return 2;
}

//=============================================================================
Int parseNoViewLimit(char *args[], int)
{
	TheWritableGlobalData->m_useCameraConstraints = FALSE;

	return 1;
}

Int parseWireframe(char *args[], int)
{
	TheWritableGlobalData->m_wireframe = TRUE;

	return 1;
}

Int parseShowCollision(char *args[], int)
{
	TheWritableGlobalData->m_showCollisionExtents = TRUE;

	return 1;
}

Int parseNoShowClientPhysics(char *args[], int)
{
	TheWritableGlobalData->m_showClientPhysics = FALSE;

	return 1;
}

Int parseShowTerrainNormals(char *args[], int)
{
	TheWritableGlobalData->m_showTerrainNormals = TRUE;

	return 1;
}

Int parseStateMachineDebug(char *args[], int)
{
	TheWritableGlobalData->m_stateMachineDebug = TRUE;

	return 1;
}

Int parseJabber(char *args[], int)
{
	TheWritableGlobalData->m_jabberOn = TRUE;

	return 1;
}

Int parseMunkee(char *args[], int)
{
	TheWritableGlobalData->m_munkeeOn = TRUE;

	return 1;
}
#endif // defined(RTS_DEBUG)

Int parseScriptDebug(char *args[], int)
{
	TheWritableGlobalData->m_scriptDebug = TRUE;
	TheWritableGlobalData->m_winCursors = TRUE;

	return 1;
}

Int parseParticleEdit(char *args[], int)
{
	TheWritableGlobalData->m_particleEdit = TRUE;
	TheWritableGlobalData->m_winCursors = TRUE;
	TheWritableGlobalData->m_windowed = TRUE;

	return 1;
}


Int parseBuildMapCache(char *args[], int)
{
	TheWritableGlobalData->m_buildMapCache = true;

	return 1;
}


#if defined(RTS_DEBUG) || defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
Int parsePreload( char *args[], int num )
{
	TheWritableGlobalData->m_preloadAssets = TRUE;

	return 1;
}
#endif


#if defined(RTS_DEBUG)
Int parseDisplayDebug(char *args[], int)
{
	TheWritableGlobalData->m_displayDebug = TRUE;

	return 1;
}

Int parseFile(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_initialFile = args[1];
		ConvertShortMapPathToLongMapPath(TheWritableGlobalData->m_initialFile);
	}
	return 2;
}


Int parsePreloadEverything( char *args[], int num )
{
	TheWritableGlobalData->m_preloadAssets = TRUE;
	TheWritableGlobalData->m_preloadEverything = TRUE;

	return 1;
}

Int parseLogAssets( char *args[], int num )
{
	FILE *logfile=fopen("PreloadedAssets.txt","w");
	if (logfile)	//clear the file
		fclose(logfile);
	TheWritableGlobalData->m_preloadReport = TRUE;

	return 1;
}

/// begin stuff for VTUNE
Int parseVTune ( char *args[], int num )
{
	TheWritableGlobalData->m_vTune = TRUE;

	return 1;
}
/// end stuff for VTUNE

#endif // defined(RTS_DEBUG)

Int parseLoadSave(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_loadSaveGame = args[1];
		TheWritableGlobalData->m_shellMapOn = FALSE;
		TheWritableGlobalData->m_playIntro = FALSE;
		TheWritableGlobalData->m_playSizzle = FALSE;

		return 2;
	}
	return 1;
}

Int parseLoadReplay(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_loadReplayGame = args[1];
		TheWritableGlobalData->m_shellMapOn = FALSE;
		TheWritableGlobalData->m_playIntro = FALSE;
		TheWritableGlobalData->m_playSizzle = FALSE;

		return 2;
	}
	return 1;
}

Int parseIgnoreReplaySyncErrors(char *args[], int)
{
	TheDebugIgnoreReplaySyncErrors = true;

	return 1;
}

//=============================================================================
//=============================================================================

Int parseNoFX(char *args[], int)
{
	TheWritableGlobalData->m_useFX = FALSE;

	return 1;
}

#if defined(RTS_DEBUG) && ENABLE_CONFIGURABLE_SHROUD
Int parseNoShroud(char *args[], int)
{
	TheWritableGlobalData->m_shroudOn = FALSE;

	return 1;
}
#endif

Int parseForceBenchmark(char *args[], int)
{
	TheWritableGlobalData->m_forceBenchmark = TRUE;

	return 1;
}

Int parseNoMoveCamera(char *args[], int)
{
	TheWritableGlobalData->m_disableCameraMovement = true;

	return 1;
}

#if defined(RTS_DEBUG)
Int parseNoCinematic(char *args[], int)
{
	TheWritableGlobalData->m_disableCameraMovement = true;
	TheWritableGlobalData->m_disableMilitaryCaption = true;
	TheWritableGlobalData->m_disableCameraFade = true;
	TheWritableGlobalData->m_disableScriptedInputDisabling = true;

	return 1;
}
#endif

Int parseSync(char *args[], int)
{
	TheDebugIgnoreSyncErrors = true;

	return 1;
}

Int parseNoShellMap(char *args[], int)
{
	TheWritableGlobalData->m_shellMapOn = FALSE;

	return 1;
}

Int parseNoShaders(char *args[], int)
{
	TheWritableGlobalData->m_chipSetType = 1;	//force to a voodoo card which uses least amount of features.

	return 1;
}

Int parseNoLogo(char *args[], int)
{
	TheWritableGlobalData->m_playIntro = FALSE;
	TheWritableGlobalData->m_playSizzle = FALSE;

	return 1;
}

// 0 Hour Remastered (comfort options): -remasterSkipIntro <on|off> overrides RemasterSkipIntro. Client only.
Int parseRemasterSkipIntro(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSkipIntroSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (logo intro): -remasterLogoIntro <on|off> overrides RemasterLogoIntro. Client only.
Int parseRemasterLogoIntro(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterLogoIntroSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (comfort options): -remasterMasterVolume <0..100> overrides RemasterMasterVolume. Sound output only.
Int parseRemasterMasterVolume(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterMasterVolumeSwitch = args[1];
	}
	return 2;
}

Int parseShellMap(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_shellMapName = args[1];
	}
	return 2;
}

Int parseNoWindowAnimation(char *args[], int num)
{
	TheWritableGlobalData->m_animateWindows = FALSE;

	return 1;
}

Int parseWinCursors(char *args[], int num)
{
	TheWritableGlobalData->m_winCursors = TRUE;

	return 1;
}

Int parseQuickStart( char *args[], int num )
{
	parseNoLogo( args, num );
	parseNoShellMap( args, num );
	parseNoWindowAnimation( args, num );
	return 1;
}

Int parseConstantDebug( char *args[], int num )
{
	TheWritableGlobalData->m_constantDebugUpdate = TRUE;

	return 1;
}

#if defined(RTS_DEBUG)
Int parseExtraLogging( char *args[], int num )
{
	TheWritableGlobalData->m_extraLogging = TRUE;

	return 1;
}
#endif

//-allAdvice feature
/*
Int parseAllAdvice( char *args[], int num )
{
	TheWritableGlobalData->m_allAdvice = TRUE;

	return 1;
}
*/

Int parseShowTeamDot( char *args[], int num )
{
	TheWritableGlobalData->m_showTeamDot = TRUE;

	return 1;
}


#if defined(RTS_DEBUG)
Int parseSelectAll( char *args[], int num )
{
	TheWritableGlobalData->m_allowUnselectableSelection = TRUE;

	return 1;
}
#endif


Int parseSeed(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_fixedSeed = atoi(args[1]);
	}
	return 2;
}

Int parseIncrAGPBuf(char *args[], int num)
{
	TheWritableGlobalData->m_incrementalAGPBuf = TRUE;

	return 1;
}

Int parseNetMinPlayers(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_netMinPlayers = atoi(args[1]);
	}
	return 2;
}

Int parsePlayStats(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_playStats  = atoi(args[1]);
	}
	return 2;
}

Int parseDemoLoadScreen(char *args[], int num)
{
	TheWritableGlobalData->m_loadScreenDemo = TRUE;

	return 1;
}

#if defined(RTS_DEBUG)
Int parseSaveStats(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_saveStats = TRUE;
		TheWritableGlobalData->m_baseStatsDir = args[1];
	}
	return 2;
}
#endif

#if defined(RTS_DEBUG)
Int parseSaveAllStats(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_saveStats = TRUE;
		TheWritableGlobalData->m_baseStatsDir = args[1];
		TheWritableGlobalData->m_saveAllStats = TRUE;
	}
	return 2;
}
#endif

#if defined(RTS_DEBUG)
Int parseLocalMOTD(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_useLocalMOTD = TRUE;
		TheWritableGlobalData->m_MOTDPath = args[1];
	}
	return 2;
}
#endif

#if defined(RTS_DEBUG)
Int parseCameraDebug(char *args[], int num)
{
	TheWritableGlobalData->m_debugCamera = TRUE;

	return 1;
}
#endif

#if defined(RTS_DEBUG)
Int parseBenchmark(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_benchmarkTimer = atoi(args[1]);
		TheWritableGlobalData->m_playStats  = atoi(args[1]);
	}
	return 2;
}
#endif

#if defined(RTS_DEBUG)
#ifdef DUMP_PERF_STATS
Int parseStats(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_dumpStatsAtInterval = TRUE;
		TheWritableGlobalData->m_statsInterval  = atoi(args[1]);
	}
	return 2;
}
#endif
#endif

#ifdef DEBUG_CRASHING
Int parseIgnoreAsserts(char *args[], int num)
{
	if (num > 0)
	{
		TheWritableGlobalData->m_debugIgnoreAsserts = true;
	}
	return 1;
}
#endif

#ifdef DEBUG_STACKTRACE
Int parseIgnoreStackTrace(char *args[], int num)
{
	if (num > 0)
	{
		TheWritableGlobalData->m_debugIgnoreStackTrace = true;
	}
	return 1;
}
#endif

Int parseNoFPSLimit(char *args[], int num)
{
	TheWritableGlobalData->m_useFpsLimit = false;
	TheWritableGlobalData->m_framesPerSecondLimit = 30000;

	return 1;
}

Int parseDumpAssetUsage(char *args[], int num)
{
	TheWritableGlobalData->m_dumpAssetUsage = true;

	return 1;
}

Int parseJumpToFrame(char *args[], int num)
{
	if (num > 1)
	{
		parseNoFPSLimit(args, num);
		TheWritableGlobalData->m_noDraw = atoi(args[1]);
		return 2;
	}
	return 1;
}

Int parseUpdateImages(char *args[], int num)
{
	TheWritableGlobalData->m_shouldUpdateTGAToDDS = TRUE;

	return 1;
}

Int parseMod(char *args[], Int num)
{
	if (num > 1)
	{
		AsciiString modPath = args[1];
		if (strchr(modPath.str(), ':') || modPath.startsWith("/") || modPath.startsWith("\\"))
		{
			// full path passed in.  Don't append base path.
		}
		else
		{
			modPath.format("%s%s", TheGlobalData->getPath_UserData().str(), args[1]);
		}
		DEBUG_LOG(("Looking for mod '%s'", modPath.str()));

		if (!TheLocalFileSystem->doesFileExist(modPath.str()))
		{
			DEBUG_LOG(("Mod does not exist."));
			return 2; // no such file/dir.
		}

		// now check for dir-ness
		struct _stat statBuf;
		if (_stat(modPath.str(), &statBuf) != 0)
		{
			DEBUG_LOG(("Could not _stat() mod."));
			return 2; // could not stat the file/dir.
		}

		if (statBuf.st_mode & _S_IFDIR)
		{
			if (!modPath.endsWith("\\") && !modPath.endsWith("/"))
				modPath.concat('\\');
			DEBUG_LOG(("Mod dir is '%s'.", modPath.str()));
			TheWritableGlobalData->m_modDir = modPath;
		}
		else
		{
			DEBUG_LOG(("Mod file is '%s'.", modPath.str()));
			TheWritableGlobalData->m_modBIG = modPath;
		}

		return 2;
	}
	return 1;
}

#ifdef DEBUG_LOGGING
Int parseSetDebugLevel(char *args[], int num)
{
	if (num > 1)
	{
		AsciiString val = args[1];
		for (Int i=0; i<DEBUG_LEVEL_MAX; ++i)
		{
			if (val == TheDebugLevels[i])
			{
				DebugLevelMask |= 1<<i;
				break;
			}
		}
	}
	return 2;
}

Int parseClearDebugLevel(char *args[], int num)
{
	if (num > 1)
	{
		AsciiString val = args[1];
		for (Int i=0; i<DEBUG_LEVEL_MAX; ++i)
		{
			if (val == TheDebugLevels[i])
			{
				DebugLevelMask &= ~(1<<i);
				break;
			}
		}
	}
	return 2;
}
#endif

//=============================================================================
// 0 Hour Remastered: smooth mode (high refresh rendering, 60 Hz logic). Overrides Options.ini RemasterSmoothMotion.
Int parseSmoothMotion(char *args[], int num)
{
	TheWritableGlobalData->m_remasterSmoothMotion = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: smooth mode render fps limit (0 = uncapped). Overrides Options.ini RemasterMaxFPS.
Int parseRemasterMaxFPS(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterMaxFPS = OptionPreferences::clampRemasterMaxFPS(atoi(args[1]));
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid, logs wall time / logic frame / render frames once per second.
Int parseRemasterFrameLog(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterFrameLogFile = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered built-in benchmark (the launcher's "Run benchmark"): -remasterBenchmark <seconds 10..600> with a replay,
// -remasterFastForwardTo and -remasterFrameLog; -remasterBenchmarkCamera "x,y,height,angleDeg;..." is the camera path. Client only.
Int parseRemasterBenchmark(char *args[], int num)
{
	if (num > 1)
	{
		Int seconds = atoi(args[1]);
		if (seconds < 0)
			seconds = 0;
		if (seconds > 600)
			seconds = 600;
		TheWritableGlobalData->m_remasterBenchmarkSeconds = seconds;
	}
	return 2;
}

Int parseRemasterBenchmarkCamera(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBenchmarkCamera = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid (M10b), plays a replay in its fast mode (the F key) up to the given logic frame, then at
// normal speed, so that late-game frame rates can be measured without waiting for the whole replay.
Int parseRemasterFastForwardTo(char *args[], int num)
{
	if (num > 1)
	{
		const Int frame = atoi(args[1]);
		TheWritableGlobalData->m_remasterFastForwardTo = frame > 0 ? (UnsignedInt)frame : 0;
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid, pauses the game once at the given logic frame so that two builds
// can be screenshotted at exactly the same simulation state.
Int parseRemasterPauseAtFrame(char *args[], int num)
{
	if (num > 1)
	{
		const Int frame = atoi(args[1]);
		TheWritableGlobalData->m_remasterPauseAtFrame = frame > 0 ? (UnsignedInt)frame : 0;
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid for -remasterPauseAtFrame: where the camera looks when the game pauses
// ("x,y,height" in world units, or "startN,height[,dx,dy]" for the map's Player_N_Start waypoint, moved by dx, dy).
// Client only.
Int parseRemasterPauseCamera(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterPauseCamera = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered (comfort options, camera): -remasterCameraPitch <degrees 20..85 | classic>, -remasterScrollSpeed
// <percent 25..400> and -remasterEvenScroll <on|off> override the Options.ini keys of the same names. View only.
Int parseRemasterCameraPitch(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCameraPitchSwitch = args[1];
	}
	return 2;
}

Int parseRemasterScrollSpeed(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterScrollSpeedSwitch = args[1];
	}
	return 2;
}

Int parseRemasterEvenScroll(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterEvenScrollSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (explosion polish, camera shake): -remasterCameraShake <on|off> and -remasterCameraShakeStrength
// <percent 0..200> override the Options.ini keys of the same names. Drawing camera only.
Int parseRemasterCameraShake(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCameraShakeSwitch = args[1];
	}
	return 2;
}

Int parseRemasterCameraShakeStrength(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCameraShakeStrengthSwitch = args[1];
	}
	return 2;
}

// Testing aid: -remasterCameraShakeDemoAt <frame>[,<level 0..5>] gives the view ONE test push at that logic frame, as if a
// blast of that size (0 subtle .. 3 severe .. 5) had gone off where the camera looks. No effect is shown and nothing in the
// game happens: only the drawing camera moves (and only with RemasterCameraShake on).
Int parseRemasterCameraShakeDemoAt(char *args[], int num)
{
	if (num > 1)
	{
		const Int frame = atoi(args[1]);
		if (frame > 0)
			TheWritableGlobalData->m_remasterCameraShakeDemoFrame = frame;
		const char* comma = strchr(args[1], ',');
		if (comma != nullptr)
		{
			const Int level = atoi(comma + 1);
			if (level >= 0 && level <= 5)
				TheWritableGlobalData->m_remasterCameraShakeDemoLevel = level;
		}
	}
	return 2;
}

// Testing aid: -remasterScrollDemo makes the client scroll the camera by itself (as if the arrow keys were held) round
// eight directions and log how far each leg went. View only.
Int parseRemasterScrollDemo(char *args[], int num)
{
	TheWritableGlobalData->m_remasterScrollDemo = TRUE;
	return 1;
}

// Testing aid: -remasterScrollDemoAt <frame> is -remasterScrollDemo starting at that logic frame (default 300), e.g. after a
// mission's opening film, so the test has "moved the camera" as a player would. View only.
Int parseRemasterScrollDemoAt(char *args[], int num)
{
	TheWritableGlobalData->m_remasterScrollDemo = TRUE;
	if (num > 1)
	{
		const Int frame = atoi(args[1]);
		if (frame >= 1 && frame <= 1000000)
			TheWritableGlobalData->m_remasterScrollDemoStart = frame;
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid, the terrain cloud shadows follow the logic frame (repeatable captures). Client only.
// Used by W3DShaderManager / CloudMapTerrainTextureClass through W3DShaderManager::setRemasterLogicClouds.
Int parseRemasterLogicClouds(char *args[], int num)
{
	TheWritableGlobalData->m_remasterLogicClouds = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid, the snow flakes follow the logic frame (repeatable captures of snow maps, M7). Client only.
// Used by W3DSnowManager::update through W3DSnowManager::setRemasterLogicSnow.
Int parseRemasterLogicSnow(char *args[], int num)
{
	TheWritableGlobalData->m_remasterLogicSnow = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid (M10c), the camera's zoom and ground pivot settle in complete steps during a game, so
// unpaused captures (-remasterCaptureFrames) come to rest at the same view on every run and renderer. Client only: the
// settle steps (W3DView::zoomCameraToDesiredHeight / movePivotToGround) move only the camera.
Int parseRemasterSettleCamera(char *args[], int num)
{
	TheWritableGlobalData->m_remasterSettleCamera = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid (M10c), the water animation follows the logic frame (repeatable captures of water, G23).
// Client only. Used by WaterRenderObjClass through W3DShaderManager::setRemasterLogicWater.
Int parseRemasterLogicWater(char *args[], int num)
{
	TheWritableGlobalData->m_remasterLogicWater = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid (M10c), in GO mode the client particle clock steps on every 2nd logic frame like smooth
// mode instead of on the wall clock (repeatable captures of particles, G24/G29). Client only (GameClient::update).
Int parseRemasterLogicParticles(char *args[], int num)
{
	TheWritableGlobalData->m_remasterLogicParticles = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid (M10c renderer coverage traces): -remasterStartMission <campaign>,<n> starts mission n
// (1 = the first) of that campaign (Campaign.ini name, for example USA, GLA, China) at Normal difficulty once the main menu
// is up, the way the score screen's Continue button starts the next mission (GameEngine::update), so campaign missions
// after the first, with their briefing movies, can be traced; the release menus start only mission 1. Client only.
// 0 Hour Remastered: testing aid (Brutal AI, campaign check): -remasterSoloCrcLog <file>,<frames> writes the logic CRC the engine
// computes in a single player game (campaign, challenge) every 100 frames ("F=<frame> crc=<crc>") and quits at <frames>;
// -remasterStartChallenge <n> starts the Generals Challenge of general n (0 = the first button) from the main menu the way
// its Play button does. Read only; client only; without the switches nothing happens.
extern AsciiString TheRemasterSoloCrcLog;	// GameEngine.cpp
extern Int TheRemasterStartChallenge;	// GameEngine.cpp
Int parseRemasterSoloCrcLog(char *args[], int num)
{
	if (num > 1)
	{
		TheRemasterSoloCrcLog = args[1];
	}
	return 2;
}

// 0 Hour Remastered: -remasterPathEarlyOut off|on|check (AIPathfind.cpp; default on). off = the full search always runs,
// check = both run and differences go to the release log. Every mode gives the same game.
extern Int TheRemasterPathEarlyOut;
Int parseRemasterPathEarlyOut(char *args[], int num)
{
	if (num > 1)
	{
		if (stricmp(args[1], "off") == 0 || strcmp(args[1], "0") == 0)
			TheRemasterPathEarlyOut = 0;
		else if (stricmp(args[1], "check") == 0 || strcmp(args[1], "2") == 0)
			TheRemasterPathEarlyOut = 2;
		else
			TheRemasterPathEarlyOut = 1;
	}
	return 2;
}

// 0 Hour Remastered (rules switch, 2026-12-20; RemasterRules.h): -remasterMineFix on|off overrides Options.ini RemasterMineFix
// (the mine fix only ever applies in a single-player skirmish). -remasterRules original (testing aid) forces original rules
// (mine fix and AI keep-busy off) for every match of this run, replays included; -remasterRules auto = normal.
Int parseRemasterMineFix(char *args[], int num)
{
	if (num > 1)
	{
		RemasterRules::setCommandLineMineFix((stricmp(args[1], "on") == 0 || stricmp(args[1], "yes") == 0 || strcmp(args[1], "1") == 0) ? 1 : 0);
	}
	return 2;
}

Int parseRemasterRules(char *args[], int num)
{
	if (num > 1)
	{
		RemasterRules::setCommandLineOriginal(stricmp(args[1], "original") == 0);
	}
	return 2;
}

Int parseRemasterStartChallenge(char *args[], int num)
{
	if (num > 1)
	{
		TheRemasterStartChallenge = atoi(args[1]);
	}
	return 2;
}

Int parseRemasterStartMission(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterStartMission = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid for -remasterPauseAtFrame (M9 render targets): the screen filter turned on at the pause
// (bw, red or green; the filters render the scene into a texture and need AntiAliasing = 0). Client only.
Int parseRemasterViewFilter(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterViewFilter = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid for -remasterPauseAtFrame (M9): 30 logic frames before the pause, start a heat-haze
// (smudge) emitter where the paused camera will look, so the back buffer copy of W3DSmudgeManager is on screen. Client only.
Int parseRemasterPauseSmudge(char *args[], int num)
{
	TheWritableGlobalData->m_remasterPauseSmudge = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid for -remasterPauseAtFrame with -remasterCaptureDir (M9): also take a PNG screenshot through
// the screenshot key's code (TheDisplay->takeScreenShot) when p<N>.png is saved. Client only.
Int parseRemasterPauseScreenshot(char *args[], int num)
{
	TheWritableGlobalData->m_remasterPauseScreenshot = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid (W2, PLAN.md "Next phase"): -remasterDebugView depth makes the native renderer draw the
// readable scene depth over the world (near light, far dark), so the intermediate buffers of the renderer features can be
// inspected. Client only; on DX8 and after the automatic fallback it is off (one release-log line).
Int parseRemasterDebugView(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterDebugView = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid (W2): the native renderer makes the readable scene depth every frame without showing it,
// to measure its cost and to show that it changes nothing that is drawn. Client only.
Int parseRemasterSceneDepth(char *args[], int num)
{
	TheWritableGlobalData->m_remasterSceneDepth = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered (W3, PLAN.md "Next phase"): the native renderer draws the world into a float (HDR) target, written to the
// back buffer through the neutral tonemap before the UI. Overrides Options.ini RemasterHDR. Client only; on DX8 and after
// the automatic fallback it is off (one release-log line).
Int parseRemasterHDR(char *args[], int num)
{
	TheWritableGlobalData->m_remasterHDR = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid (W3): -remasterWorldTarget backbuffer|ldr|hdr chooses the native renderer's world target
// regardless of RemasterHDR (ldr: a separate B8G8R8A8 target that must give the identical picture). Client only.
Int parseRemasterWorldTarget(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterWorldTarget = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid (W3): -remasterWorldResolve auto|sample|average chooses, with MSAA, whether the world
// target's samples are written to the back buffer one by one or as the pixel's average. Client only.
Int parseRemasterWorldResolve(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterWorldResolve = args[1];
	}
	return 2;
}

// 0 Hour Remastered (Phase 6 prerequisite 2): -remasterTextureCopies drop|keep overrides Options.ini RemasterTextureCopies:
// drop (the default) lets the native renderer free the CPU copy of each texture loaded from a file once its D3D11 copy
// exists; keep keeps every copy, as before. Client only; on DX8 and after the automatic fallback it is off.
Int parseRemasterTextureCopies(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterTextureCopies = args[1];
	}
	return 2;
}

// 0 Hour Remastered (W3b, G56): -remasterCpuSets cores|all overrides Options.ini RemasterCpuSets: cores (the default) lets
// the game's threads use one logical processor per physical core with the native renderer; all leaves every logical
// processor to Windows, as before. Client only; on DX8 and after the automatic fallback it is off.
Int parseRemasterCpuSets(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCpuSets = args[1];
	}
	return 2;
}

// 0 Hour Remastered (F1): -remasterPostAA off|fxaa|smaa overrides Options.ini RemasterPostAA: the native renderer
// anti-aliases the world's picture before the UI is drawn (off, the default, changes nothing). Client only; on DX8 and
// after the automatic fallback it is off.
Int parseRemasterPostAA(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterPostAASwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (W4): -remasterRenderScale <s> overrides Options.ini RemasterRenderScale (1.0 = off .. 2.0): the native
// renderer draws the world's 3D scene at s x the window size and downsamples it before the UI. Client only; on DX8 and after
// the automatic fallback it is off.
Int parseRemasterRenderScale(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRenderScaleSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered: testing aid (W4): -remasterRenderScaleLodBias <b> sets the mip LOD bias of the scaled world (default
// -log2(s)). Client only.
Int parseRemasterRenderScaleLodBias(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRenderScaleLodBias = args[1];
	}
	return 2;
}

// 0 Hour Remastered: testing aid (F2): -remasterRenderScaleSharpen <x> sets the strength of the sharpen after the scaled world's
// downsample (0..1; 0 = the plain area-weighted box; default min(0.3, 0.4 x (2 - s))). Client only.
Int parseRemasterRenderScaleSharpen(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRenderScaleSharpen = args[1];
	}
	return 2;
}

// 0 Hour Remastered (F3 chunk 2): -remasterTonemap off|neutral|clamp|aces|acesfull|hue overrides Options.ini RemasterTonemap:
// the native renderer draws the world into its HDR target and writes it back through the tone curve where the 3D scene is
// complete, before any UI (clamp, acesfull and hue are testing aids). Client only; on DX8 and after the automatic fallback it
// is off.
Int parseRemasterTonemap(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterTonemapSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (F3 chunk 2): -remasterTonemapStrength <0..1> overrides Options.ini RemasterTonemapStrength. Client only.
Int parseRemasterTonemapStrength(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterTonemapStrengthSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered: testing aid (F3 chunk 2): -remasterTonemapKnee <K> sets the curve's knee (0.5..0.99, default 0.85). Client only.
Int parseRemasterTonemapKnee(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterTonemapKnee = args[1];
	}
	return 2;
}

// 0 Hour Remastered: testing aid (F3 chunk 2): -remasterTonemapWhite <W> sets the curve's white point (above 1 up to 64, default
// 2.5). Client only.
Int parseRemasterTonemapWhite(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterTonemapWhite = args[1];
	}
	return 2;
}

// 0 Hour Remastered (F3 chunk 3): -remasterBloom on|off overrides Options.ini RemasterBloom: the native renderer adds a glow of
// the HDR world's values above the threshold before the curve, the 3D world only. Client only; on DX8 and after the automatic
// fallback it is off.
Int parseRemasterBloom(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBloomSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (F3 chunk 3): -remasterBloomStrength <0..2> overrides RemasterBloomStrength. Client only.
Int parseRemasterBloomStrength(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBloomStrengthSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (F3 chunk 3): -remasterBloomThreshold <0.1..16> overrides RemasterBloomThreshold. Client only.
Int parseRemasterBloomThreshold(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBloomThresholdSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered: testing aid (F3 chunk 3): -remasterBloomKnee <0..1> sets the bloom's soft start above the threshold, as a
// fraction of it (default 0.5). Client only.
Int parseRemasterBloomKnee(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBloomKnee = args[1];
	}
	return 2;
}

// 0 Hour Remastered: testing aid (F3 chunk 3): -remasterBloomRadius <3..7> sets the bloom's number of levels (default 6). Client only.
Int parseRemasterBloomRadius(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBloomRadius = args[1];
	}
	return 2;
}

// 0 Hour Remastered: testing aids (F3 chunk 4, tuning): -remasterFilmExposure <-2..2> (stops) and -remasterFilmToe <0..1> shape
// the filmic curve (-remasterTonemap acesfull); -remasterBloomScatter <0.5..2> weights the bloom's coarser levels. Client only.
Int parseRemasterFilmExposure(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterFilmExposure = args[1];
	}
	return 2;
}

// 0 Hour Remastered (look track): -remasterGrade <0..1> overrides RemasterGrade, the stronger colour grade. Client only.
Int parseRemasterGrade(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterGrade = args[1];
	}
	return 2;
}

// 0 Hour Remastered (look track): -remasterEveningSun <0..1> and -remasterCloudShadows <0..1> override RemasterEveningSun and
// RemasterCloudShadows; -remasterCloudTime <seconds> (testing aid) fixes the clouds' clock. Client only (the renderer's lighting).
Int parseRemasterEveningSun(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterEveningSun = args[1];
	}
	return 2;
}

Int parseRemasterCloudShadows(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCloudShadows = args[1];
	}
	return 2;
}

Int parseRemasterCloudTime(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCloudTime = args[1];
	}
	return 2;
}

Int parseRemasterFilmToe(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterFilmToe = args[1];
	}
	return 2;
}

Int parseRemasterBloomScatter(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBloomScatter = args[1];
	}
	return 2;
}

// 0 Hour Remastered (W5/F5 chunk 2): -remasterShadows <on|off> overrides RemasterShadows; -remasterShadowQuality <medium|high|ultra>
// and -remasterShadowDarkness <0..1.5> override their keys; testing aids -remasterShadowClassic <both|off> and
// -remasterShadowBias <depth,normal,slope>. Client only.
Int parseRemasterShadows(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowsSwitch = args[1];
	}
	return 2;
}

Int parseRemasterShadowQuality(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowQualitySwitch = args[1];
	}
	return 2;
}

Int parseRemasterShadowDarkness(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowDarkness = args[1];
	}
	return 2;
}

Int parseRemasterShadowClassic(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowClassic = args[1];
	}
	return 2;
}

Int parseRemasterShadowBias(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowBias = args[1];
	}
	return 2;
}

// 0 Hour Remastered (W5/F5 chunk 3): -remasterShadowSoftness <0..2> overrides RemasterShadowSoftness; testing aids
// -remasterShadowFilter <soft|pcf|hard>, -remasterShadowFit <stable|chunk2> and -remasterShadowFitOffset <dx,dy>. Client only.
Int parseRemasterShadowSoftness(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowSoftness = args[1];
	}
	return 2;
}

Int parseRemasterShadowFilter(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowFilter = args[1];
	}
	return 2;
}

Int parseRemasterShadowFit(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowFit = args[1];
	}
	return 2;
}

Int parseRemasterShadowFitOffset(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowFitOffset = args[1];
	}
	return 2;
}

// 0 Hour Remastered (W5/F5 chunk 4): -remasterShadowLength <0.5..2>, -remasterShadowInfantryDecals <on|off> and
// -remasterShadowTerrain <on|off> override their keys; testing aid -remasterShadowOffscreen <on|off> (objects just off screen cast
// into the view; default on). Client only.
Int parseRemasterShadowLength(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowLength = args[1];
	}
	return 2;
}

Int parseRemasterShadowInfantryDecals(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowInfantryDecals = args[1];
	}
	return 2;
}

Int parseRemasterShadowTerrain(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowTerrain = args[1];
	}
	return 2;
}

Int parseRemasterShadowOffscreen(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShadowOffscreen = args[1];
	}
	return 2;
}

// 0 Hour Remastered testing aid (W5/F5 chunk 5): -remasterPauseSelect <n>: at the -remasterPauseAtFrame pause, select up to n units
// on screen (client-side selection only), so captures show their health bars
Int parseRemasterPauseSelect(char *args[], int num)
{
	if (num > 1)
	{
		const int n = atoi(args[1]);
		TheWritableGlobalData->m_remasterPauseSelect = n > 0 ? (n < 200 ? n : 200) : 0;
	}
	return 2;
}

// 0 Hour Remastered (F4 chunk 2): -remasterSSAO <off|low|high>, -remasterSSAOStrength <0..2> and -remasterSSAORadius <4..32> override
// their keys; testing aids -remasterSSAOModel, -remasterSSAOSlices, -remasterSSAOSteps, -remasterSSAOFalloff, -remasterSSAOThickness,
// -remasterSSAODenoise, -remasterSSAOTerrain and -remasterSSAOEdges. Client only.
Int parseRemasterSSAO(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOSwitch = args[1];
	}
	return 2;
}

Int parseRemasterSSAOStrength(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOStrength = args[1];
	}
	return 2;
}

Int parseRemasterSSAORadius(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAORadius = args[1];
	}
	return 2;
}

Int parseRemasterSSAOModel(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOModel = args[1];
	}
	return 2;
}

Int parseRemasterSSAOSlices(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOSlices = args[1];
	}
	return 2;
}

Int parseRemasterSSAOSteps(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOSteps = args[1];
	}
	return 2;
}

Int parseRemasterSSAOFalloff(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOFalloff = args[1];
	}
	return 2;
}

Int parseRemasterSSAOThickness(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOThickness = args[1];
	}
	return 2;
}

Int parseRemasterSSAODenoise(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAODenoise = args[1];
	}
	return 2;
}

Int parseRemasterSSAOTerrain(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOTerrain = args[1];
	}
	return 2;
}

Int parseRemasterSSAOEdges(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOEdges = args[1];
	}
	return 2;
}

// 0 Hour Remastered (F4 chunk 3): testing aids of the ambient occlusion. Client only.
Int parseRemasterSSAOMultiBounce(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOMultiBounce = args[1];
	}
	return 2;
}

Int parseRemasterSSAOEdgeFade(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSSAOEdgeFade = args[1];
	}
	return 2;
}

Int parseRemasterCaptureDepth(char *args[], int num)
{
	TheWritableGlobalData->m_remasterCaptureDepth = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: testing aid (the multi-view capture runner, tools\capture-multi.ps1): -remasterCaptureList <file>. Once
// the replay or map has loaded, the game pauses at each logic frame named in the file and saves every view listed for that
// frame (camera, optional debug view) as a PNG, then resumes to the next frame; many pictures from one launch. Client only:
// the logic is paused or untouched; without the switch nothing happens (W3DRemasterCaptureList.cpp).
Int parseRemasterCaptureList(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCaptureList = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered (upgrade parts): -remasterUpgradeParts <on|off> overrides RemasterUpgradeParts. Client only.
Int parseRemasterUpgradeParts(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterUpgradePartsSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (weather): -remasterRain <off|some|always> overrides RemasterRain. Drawing only.
Int parseRemasterRain(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRainSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (building break-up): -remasterBuildingDebris <on|off> overrides RemasterBuildingDebris. Client only.
Int parseRemasterBuildingDebris(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBuildingDebrisSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (building break-up): testing aid -remasterBuildingDebrisDemo <frame>[,<start>]. Client drawing only.
Int parseRemasterBuildingDebrisDemo(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBuildingDebrisDemo = args[1];
	}
	return 2;
}

// 0 Hour Remastered (weather): -remasterSnowFX <on|off|1|0> overrides RemasterSnowFX. Drawing only.
Int parseRemasterSnowFX(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSnowFXSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (water): -remasterWaterWakes <on|off> overrides RemasterWaterWakes. Drawing only.
Int parseRemasterWaterWakes(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterWaterWakesSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (water): -remasterWaterCaustics <on|off> overrides RemasterWaterCaustics. Drawing only.
Int parseRemasterWaterCaustics(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterWaterCausticsSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (water): -remasterWaterRainRipples <on|off> overrides RemasterWaterRainRipples. Drawing only.
Int parseRemasterWaterRainRipples(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterWaterRainRipplesSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (water): -remasterWaterRefraction <on|off> overrides RemasterWaterRefraction. Drawing only.
Int parseRemasterWaterRefraction(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterWaterRefractionSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (water): -remasterShoreWaves <on|off> overrides RemasterShoreWaves. Drawing only.
Int parseRemasterShoreWaves(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterShoreWavesSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered testing aid (water): -remasterWaterWakesDemo <frame>[,<start>]: a client-only virtual boat (effects only).
Int parseRemasterWaterWakesDemo(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterWaterWakesDemo = args[1];
	}
	return 2;
}

// 0 Hour Remastered (explosion polish): -remasterRotorWash <on|off> overrides RemasterRotorWash. Drawing only.
Int parseRemasterRotorWash(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRotorWashSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered testing aid (rotor wash): -remasterRotorWashDemo <frame>[,<mode>[,<start>[,<camera height>]]] (effects / pause camera only).
Int parseRemasterRotorWashDemo(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRotorWashDemo = args[1];
	}
	return 2;
}

// 0 Hour Remastered (battle scars): -remasterBattleScars <on|off> overrides RemasterBattleScars; -remasterBattleScarsLife
// <seconds> and -remasterBattleScarsMax <n> override the two optional keys (testing aids). Drawing only.
Int parseRemasterBattleScars(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBattleScarsSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (smooth shroud): -remasterSmoothShroud <on|off> overrides RemasterSmoothShroud. Drawing only.
Int parseRemasterSmoothShroud(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSmoothShroudSwitch = args[1];
	}
	return 2;
}

// Zero Hour Remastered (sharp interface): -remasterSharpHUD <on|off> overrides RemasterSharpHUD and -remasterHUDScale
// <percent 50..300> overrides RemasterHUDScale (size of the on-unit markers). Drawing only.
Int parseRemasterSharpHUD(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSharpHUDSwitch = args[1];
	}
	return 2;
}

// Zero Hour Remastered (old HP bars): -remasterClassicHealthBars <on|off> overrides RemasterClassicHealthBars. Drawing only.
Int parseRemasterClassicHealthBars(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterClassicHealthBarsSwitch = args[1];
	}
	return 2;
}

// Zero Hour Remastered (modern menus): -remasterModernMenu <on|off> overrides RemasterModernMenu. Drawing only.
Int parseRemasterModernMenu(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterModernMenuSwitch = args[1];
	}
	return 2;
}

Int parseRemasterHUDScale(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterHUDScaleSwitch = args[1];
	}
	return 2;
}

// Testing aid for pictures: -remasterHudDemo makes selected units also show sample rank chevrons, ammo pips and passenger
// pips (whatever they really have), so one picture shows every on-unit marker. Drawing only; without it nothing happens.
Int parseRemasterHudDemo(char *args[], int num)
{
	TheWritableGlobalData->m_remasterHudDemo = TRUE;
	return 1;
}

Int parseRemasterBattleScarsLife(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBattleScarsLifeSwitch = args[1];
	}
	return 2;
}

Int parseRemasterBattleScarsMax(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBattleScarsMaxSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (tank deaths): -remasterTankDeaths <on|off> overrides RemasterTankDeaths. Client only.
Int parseRemasterTankDeaths(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterTankDeathsSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (glowing tracers): -remasterGlowTracers <on|off> overrides RemasterGlowTracers. Drawing only.
Int parseRemasterGlowTracers(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterGlowTracersSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (sky ambient): -remasterSkyAmbient <on|off> overrides RemasterSkyAmbient. Drawing only.
Int parseRemasterSkyAmbient(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSkyAmbientSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (smooth cut-out edges): -remasterAlphaToCoverage <on|off> overrides RemasterAlphaToCoverage. Drawing only.
Int parseRemasterAlphaToCoverage(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterAlphaToCoverageSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (team colour glow): -remasterTeamGlow <on|off> overrides RemasterTeamGlow. Drawing only.
Int parseRemasterTeamGlow(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterTeamGlowSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (ground particles): -remasterGroundParticles <on|off> overrides RemasterGroundParticles. Drawing only.
Int parseRemasterGroundParticles(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterGroundParticlesSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (wind): -remasterBlowingSand <on|off> overrides RemasterBlowingSand. Drawing only.
Int parseRemasterBlowingSand(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterBlowingSandSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (smoke shadows): -remasterSmokeShadows <on|off|log> overrides RemasterSmokeShadows. Drawing only.
Int parseRemasterSmokeShadows(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSmokeShadowsSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (smoke budget): -remasterSmokeCap <on|off> overrides RemasterSmokeCap. Client particles only.
Int parseRemasterSmokeCap(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSmokeCapSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered testing aid: -remasterSkyAmbientStrength <0..3> (1 = the designed look). Drawing only.
Int parseRemasterSkyAmbientStrength(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSkyAmbientStrength = args[1];
	}
	return 2;
}

// 0 Hour Remastered (road wheels): -remasterRoadWheels <on|off> overrides RemasterRoadWheels. Client only.
Int parseRemasterRoadWheels(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRoadWheelsSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (ragdolls): -remasterRagdolls <on|off> overrides RemasterRagdolls. Client only.
Int parseRemasterRagdolls(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterRagdollsSwitch = args[1];
	}
	return 2;
}
// 0 Hour Remastered (upgrade parts): testing aid -remasterUpgradePartsForce, every unit in the add-on table shows its parts
// whether or not it has the upgrade (picture boards of where the parts sit). Client only.
Int parseRemasterUpgradePartsForce(char *args[], int num)
{
	TheWritableGlobalData->m_remasterUpgradePartsForce = TRUE;
	return 1;
}

// 0 Hour Remastered (Phase 6, HD textures): -remasterHDTextures <on|off> overrides RemasterHDTextures;
// -remasterHDTexturesDir <folder> (testing aid) mounts *.hdbig and *.big from that folder instead of GameData\RemasterHD.
// Read by ArchiveFileSystem::loadMods, which runs after the engine-init command line is parsed.
Int parseRemasterHDTextures(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterHDTexturesSwitch = args[1];
	return 2;
}

// 0 Hour Remastered (sharp interface): -remasterSharpHUD <on|off> overrides RemasterSharpHUD;
// -remasterSharpHUDArtDir <folder> (testing aid) takes the high-res interface pages from that folder instead of
// GameData\RemasterHUD. Read by ArchiveFileSystem::loadMods (after the engine-init command line is parsed).
Int parseRemasterSharpHUDArtDir(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSharpHUDArtDir = args[1];
	return 2;
}

Int parseRemasterHDTexturesDir(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterHDTexturesDir = args[1];
	return 2;
}

// -remasterHDTerrainScale <1|2|4>: scale of the terrain tile atlas (docs\HD_TEXTURES.md sections 10 and 13). Default: the
// scale of the HD Art\Terrain files the archives brought (4 or 2; at most 2 in the 32-bit build), else 1 (classic). Forcing 2 or 4 without HD terrain files upsamples the originals
// (testing aid for the atlas code).
Int parseRemasterHDTerrainScale(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterHDTerrainScale = atoi(args[1]);
	return 2;
}

//=============================================================================
// 0 Hour Remastered (F6, soft particles): -remasterSoftParticles <on|off|resolveonly> overrides RemasterSoftParticles;
// -remasterSoftParticlesFade / -remasterSoftParticlesStreaks override their keys; -remasterSoftParticlesDistance, -Curve, -Depth
// and -Range are testing aids. Client rendering only (W3DRemasterRenderTools.cpp).
Int parseRemasterSoftParticles(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSoftParticlesSwitch = args[1];
	return 2;
}

Int parseRemasterSoftParticlesFade(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSoftParticlesFade = args[1];
	return 2;
}

Int parseRemasterSoftParticlesStreaks(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSoftParticlesStreaks = args[1];
	return 2;
}

Int parseRemasterSoftParticlesDistance(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSoftParticlesDistance = args[1];
	return 2;
}

Int parseRemasterSoftParticlesCurve(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSoftParticlesCurve = args[1];
	return 2;
}

Int parseRemasterSoftParticlesDepth(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSoftParticlesDepth = args[1];
	return 2;
}

Int parseRemasterSoftParticlesRange(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSoftParticlesRange = args[1];
	return 2;
}

//=============================================================================
// 0 Hour Remastered (F7 chunk 2, normal maps): -remasterNormalMaps <on|off> overrides RemasterNormalMaps; -remasterNormalMapStrength
// overrides its key; -remasterNormalMapTest, -remasterNormalMapScale and -remasterNormalMapFlipY are testing aids. Client rendering
// only (W3DRemasterRenderTools.cpp).
Int parseRemasterNormalMaps(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterNormalMapsSwitch = args[1];
	return 2;
}

Int parseRemasterNormalMapStrength(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterNormalMapStrength = args[1];
	return 2;
}

Int parseRemasterNormalMapTest(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterNormalMapTest = args[1];
	return 2;
}

Int parseRemasterNormalMapScale(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterNormalMapScale = args[1];
	return 2;
}

Int parseRemasterNormalMapDir(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterNormalMapDir = args[1];
	return 2;
}

// F7 chunk 3: -remasterNormalMapTerrain <on|off> overrides RemasterNormalMapTerrain
Int parseRemasterNormalMapTerrain(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterNormalMapTerrainSwitch = args[1];
	return 2;
}

// F7 chunk 4: -remasterNormalMapSpecular <0..1> overrides RemasterNormalMapSpecular
Int parseRemasterNormalMapSpecular(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterNormalMapSpecular = args[1];
	return 2;
}

Int parseRemasterNormalMapFlipY(char *args[], int num)
{
	TheWritableGlobalData->m_remasterNormalMapFlipY = TRUE;
	return 1;
}

// 0 Hour Remastered (F8, water): -remasterWater <on|off> overrides RemasterWater; -remasterWaterClarity, -remasterWaterWaves and
// -remasterWaterReflectionStrength override their keys; -remasterWaterParts <list> is a testing aid. Client rendering only
// (W3DRemasterRenderTools.cpp).
Int parseRemasterWater(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterSwitch = args[1];
	return 2;
}

Int parseRemasterWaterClarity(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterClarity = args[1];
	return 2;
}

Int parseRemasterWaterWaves(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterWaves = args[1];
	return 2;
}

Int parseRemasterWaterReflectionStrength(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterReflection = args[1];
	return 2;
}

Int parseRemasterWaterParts(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterParts = args[1];
	return 2;
}

// F8 chunk 3: -remasterWaterFoam <0..2>, -remasterWaterReflection <off|screen|planar>, -remasterWaterQuality <medium|high>
Int parseRemasterWaterFoam(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterFoam = args[1];
	return 2;
}

Int parseRemasterWaterReflection(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterReflectionMode = args[1];
	return 2;
}

Int parseRemasterWaterQuality(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterQuality = args[1];
	return 2;
}

// F8 chunk 3b: -remasterWaterTime <seconds> (testing aid): the new water's own phase (ripples, foam) is fixed
Int parseRemasterWaterTime(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterWaterTime = args[1];
	return 2;
}

//=============================================================================
// 0 Hour Remastered (F9, temporal anti-aliasing): -remasterTAA <on|off> overrides RemasterTAA; -remasterTaaStability and
// -remasterTaaSharpen override their keys; -remasterTaaJitter, -remasterTaaClip, -remasterTaaHistory and -remasterTaaWithPostAA
// are testing aids. Client rendering only (W3DRemasterRenderTools.cpp).
Int parseRemasterTaa(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaSwitch = args[1];
	return 2;
}

Int parseRemasterTaaStability(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaStability = args[1];
	return 2;
}

Int parseRemasterTaaSharpen(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaSharpen = args[1];
	return 2;
}

Int parseRemasterTaaJitter(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaJitter = args[1];
	return 2;
}

Int parseRemasterTaaClip(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaClip = args[1];
	return 2;
}

Int parseRemasterTaaHistory(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaHistory = args[1];
	return 2;
}

Int parseRemasterTaaWithPostAA(char *args[], int num)
{
	TheWritableGlobalData->m_remasterTaaWithPostAA = TRUE;
	return 1;
}

Int parseRemasterTaaDebug(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaDebug = args[1];
	return 2;
}

// F9 chunk 4 testing aids for the boards: -remasterTaaMotion <camera|rigid|full> and -remasterTaaReference <n> (paused: the
// supersampled reference, an equal average of n jittered frames)
Int parseRemasterTaaMotion(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaMotion = args[1];
	return 2;
}

Int parseRemasterTaaReference(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaReference = args[1];
	return 2;
}

// shade (plan B): -remasterSmoothShading <on|off|log> overrides RemasterSmoothShading (log = on + one release-log line per smoothed mesh).
Int parseRemasterSmoothShading(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSmoothShadingSwitch = args[1];
	}
	return 2;
}

// Draw track: -remasterSmoothWheels <on|off> overrides RemasterSmoothWheels; -remasterSuspension <1..3> overrides RemasterSuspension.
Int parseRemasterSmoothWheels(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSmoothWheelsSwitch = args[1];
	return 2;
}

Int parseRemasterSmoothAnimations(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSmoothAnimationsSwitch = args[1];
	return 2;
}

Int parseRemasterSuspension(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSuspension = args[1];
	return 2;
}

// fx track (lit particles): -remasterLitParticles <on|off>, -remasterLitParticlesStrength <0..1>, -remasterParticleDensity <0..2> and
// -remasterParticleFireLight <0..4> override their Options.ini keys. Client rendering only (W3DRemasterRenderTools.cpp).
Int parseRemasterLitParticles(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterLitParticlesSwitch = args[1];
	return 2;
}

Int parseRemasterLitParticlesStrength(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterLitParticlesStrength = args[1];
	return 2;
}

Int parseRemasterParticleDensity(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterParticleDensity = args[1];
	return 2;
}

Int parseRemasterParticleFireLight(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterParticleFireLight = args[1];
	return 2;
}

// 0 Hour Remastered (sky track): -remasterSkyDome <on|off> overrides RemasterSkyDome. Drawing only.
Int parseRemasterSkyDome(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSkyDomeSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (heat haze): -remasterHeatHaze <on|off> overrides RemasterHeatHaze. Drawing only.
Int parseRemasterHeatHaze(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterHeatHazeSwitch = args[1];
	}
	return 2;
}

// 0 Hour Remastered (smooth track): -remasterAutoTrim <on|off|log> overrides RemasterAutoTrim; -remasterAutoTrimTarget <fps>
// and -remasterAutoTrimForce <0..4> are testing aids. Drawing only.
Int parseRemasterAutoTrim(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterAutoTrimSwitch = args[1];
	}
	return 2;
}

Int parseRemasterAutoTrimTarget(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterAutoTrimTarget = args[1];
	}
	return 2;
}

Int parseRemasterAutoTrimForce(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterAutoTrimForce = args[1];
	}
	return 2;
}

// 0 Hour Remastered (heat haze): -remasterHeatHazeStrength <0..4>, a testing aid (1 = the designed look). Drawing only.
Int parseRemasterHeatHazeStrength(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterHeatHazeStrength = args[1];
	}
	return 2;
}

// fog track: -remasterFog <0..1> overrides RemasterFog (0 = off)
Int parseRemasterFog(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterFog = args[1];
	return 2;
}

// fx track (scene lights): -remasterSceneLights <on|off> and -remasterSceneLightsStrength <0..4> override their keys;
// -remasterSceneLightsMax <1..16> is a testing aid.
Int parseRemasterSceneLights(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSceneLightsSwitch = args[1];
	return 2;
}

Int parseRemasterSceneLightsStrength(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSceneLightsStrength = args[1];
	return 2;
}

Int parseRemasterSceneLightsShadows(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSceneLightsShadowsSwitch = args[1];
	return 2;
}

Int parseRemasterSteadyLightPulses(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSteadyLightPulsesSwitch = args[1];
	return 2;
}

Int parseRemasterSceneLightsMax(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterSceneLightsMax = args[1];
	return 2;
}

// shade (plan E): -remasterHDModels <on|off> overrides RemasterHDModels; -remasterHDModelsDir <folder> (testing aid) mounts
// *.hdbig from that folder instead of GameData\RemasterModels.
Int parseRemasterHDModels(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterHDModelsSwitch = args[1];
	}
	return 2;
}

Int parseRemasterHDModelsDir(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterHDModelsDir = args[1];
	}
	return 2;
}

// HD unit models: -remasterHDUnits <on|off> overrides RemasterHDUnits; -remasterHDUnitsDir <folder> (testing aid) mounts
// 0HR_HDUnits*.hdbig from that folder instead of GameData\RemasterModels.
Int parseRemasterHDUnits(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterHDUnitsSwitch = args[1];
	}
	return 2;
}

Int parseRemasterHDUnitsDir(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterHDUnitsDir = args[1];
	}
	return 2;
}

// F9 chunk 4 board aid: -remasterTaaPoint <opaque|scene> (scene: TAA at the end of the 3D scene, effects jittered and reactive)
Int parseRemasterTaaPoint(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterTaaPoint = args[1];
	return 2;
}

// F9 testing aids for repeatable motion: -remasterRenderClock <fps> (smooth mode's logic accumulator advances by exactly 1/fps per
// render update: the logic runs as always, only when relative to drawing becomes fixed) and -remasterPausePan <dx,dy[,frames]>
// (the paused camera scrolls before the capture). Never used in speed tests.
Int parseRemasterRenderClock(char *args[], int num)
{
	if (num > 1)
	{
		const Int fps = atoi(args[1]);
		TheWritableGlobalData->m_remasterRenderClock = (fps >= 10 && fps <= 1000) ? fps : 0;
	}
	return 2;
}

Int parseRemasterPausePan(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterPausePan = args[1];
	return 2;
}

//=============================================================================
// 0 Hour Remastered: testing aid (W3): -remasterExposure <f> multiplies the world's colour when a separate world target is
// written to the back buffer (default 1). Client only.
Int parseRemasterExposure(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterExposure = (Real)atof(args[1]);
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: the native DX11 renderer waits for the vertical blank. Overrides Options.ini RemasterVSync.
// Comfort options: an optional word after it, on / off ("-remasterVSync off" turns an Options.ini On off); no word = on as before.
Int parseRemasterVSync(char *args[], int num)
{
	TheWritableGlobalData->m_remasterVSync = TRUE;
	if (num > 1 && args[1] != nullptr)
	{
		if (stricmp(args[1], "off") == 0 || stricmp(args[1], "no") == 0)
		{
			TheWritableGlobalData->m_remasterVSync = FALSE;
			return 2;
		}
		if (stricmp(args[1], "on") == 0 || stricmp(args[1], "yes") == 0)
			return 2;
	}
	return 1;
}

// 0 Hour Remastered: show the 1% low FPS in the render FPS counter. Overrides Options.ini RemasterShowLowFPS.
Int parseRemasterShowLowFPS(char *args[], int num)
{
	TheWritableGlobalData->m_remasterShowLowFPS = TRUE;
	return 1;
}

//=============================================================================
// 0 Hour Remastered: renderer selection (dx8 | dx11 | dgvoodoo; aliases in W3DDisplay.cpp). Overrides Options.ini RemasterRenderer.
Int parseRemasterRenderer(char *args[], int num)
{
	if (num > 1)
	{
		AsciiString renderer = args[1];
		renderer.trim();
		renderer.toLower();
		TheWritableGlobalData->m_remasterRenderer = renderer;
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered: load this d3d8.dll (relative to the game folder) instead of System32's.
// Overrides Options.ini RemasterD3D8Library.
Int parseRemasterD3D8Library(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterD3D8Library = args[1];
	}
	return 2;
}

//=============================================================================
// 0 Hour Remastered testing aids for renderer work (see docs\DX11_DESIGN.md, milestone M0).
Int parseRemasterDumpCaps(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterDumpCapsFile = args[1];
	}
	return 2;
}

Int parseRemasterCaptureFrames(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCaptureFrames = args[1];
	}
	return 2;
}

Int parseRemasterCaptureDir(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterCaptureDir = args[1];
	}
	return 2;
}

Int parseRemasterD3D8Trace(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterD3D8TraceFile = args[1];
	}
	return 2;
}

Int parseRemasterD3D11Debug(char *args[], int num)
{
	TheWritableGlobalData->m_remasterD3D11Debug = TRUE;
	return 1;
}

Int parseRemasterD3D11Profile(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterD3D11ProfileFile = args[1];
	}
	return 2;
}

Int parseRemasterD3D11FrameLatency(char *args[], int num)
{
	if (num > 1)
	{
		Int n = atoi(args[1]);
		TheWritableGlobalData->m_remasterD3D11FrameLatency = (n < 0) ? 0 : (n > 16 ? 16 : n);
	}
	return 2;
}

Int parseRemasterD3D11NoTearing(char *args[], int num)
{
	TheWritableGlobalData->m_remasterD3D11NoTearing = TRUE;
	return 1;
}

// G46 testing aids: the native renderer's swap chain (buffer count, windowed swap effect, where the frame latency wait is)
Int parseRemasterD3D11SwapBuffers(char *args[], int num)
{
	if (num > 1)
	{
		const Int n = atoi(args[1]);
		TheWritableGlobalData->m_remasterD3D11SwapBuffers = (n < 0) ? 0 : (n > 16 ? 16 : n);
	}
	return 2;
}

Int parseRemasterD3D11SwapModel(char *args[], int num)
{
	if (num > 1)
	{
		AsciiString model = args[1];
		model.toLower();
		if (model == "flip")
			TheWritableGlobalData->m_remasterD3D11SwapModel = 1;
		else if (model == "copy" || model == "discard")
			TheWritableGlobalData->m_remasterD3D11SwapModel = 2;
		else if (model == "sequential")
			TheWritableGlobalData->m_remasterD3D11SwapModel = 3;
		else
			TheWritableGlobalData->m_remasterD3D11SwapModel = 0;
	}
	return 2;
}

Int parseRemasterD3D11LatencyWaitAtBeginScene(char *args[], int num)
{
	TheWritableGlobalData->m_remasterD3D11LatencyWaitAtBeginScene = TRUE;
	return 1;
}

// G53 testing aid: the history of one pixel (x,y) through a settled frame, written into the -d3d8trace log
Int parseRemasterD3D11PixelHistory(char *args[], int num)
{
	if (num > 1)
		TheWritableGlobalData->m_remasterD3D11PixelHistory = args[1];
	return 2;
}

// G20 testing aid: the MSAA quality level of the native renderer's scene targets (-1 = the standard sample pattern)
Int parseRemasterD3D11MsaaQuality(char *args[], int num)
{
	if (num > 1)
	{
		const Int q = atoi(args[1]);
		TheWritableGlobalData->m_remasterD3D11MsaaQuality = (q < -1) ? -1 : (q > 64 ? 64 : q);
	}
	return 2;
}

Int parseRemasterD3D11ProfileSlowMs(char *args[], int num)
{
	if (num > 1)
	{
		const Real ms = (Real)atof(args[1]);
		TheWritableGlobalData->m_remasterD3D11ProfileSlowMs = ms > 0.0f ? ms : 0.0f;
	}
	return 2;
}

// -d3d11Warp / -d3d11Adapter <n>: the GPU the native renderer draws on (testing aids; default: the high-performance GPU)
Int parseRemasterD3D11Warp(char *args[], int num)
{
	TheWritableGlobalData->m_remasterD3D11Warp = TRUE;
	return 1;
}

Int parseRemasterD3D11Adapter(char *args[], int num)
{
	if (num > 1)
	{
		const Int n = atoi(args[1]);
		TheWritableGlobalData->m_remasterD3D11Adapter = n >= 0 ? n : -1;
	}
	return 2;
}

// -d3d11ForceDeviceLost <n>: testing aid for device loss (R8): present n of the native renderer acts as if the device were removed
Int parseRemasterD3D11ForceDeviceLost(char *args[], int num)
{
	if (num > 1)
	{
		const Int n = atoi(args[1]);
		TheWritableGlobalData->m_remasterD3D11ForceDeviceLost = n > 0 ? n : 0;
	}
	return 2;
}

// -d3d11ForceFail <stage>: testing aid for the automatic DX8 fallback (create, featurelevel, device, swapchain, createdevice)
Int parseRemasterD3D11ForceFail(char *args[], int num)
{
	if (num > 1)
	{
		AsciiString stage = args[1];
		stage.trim();
		stage.toLower();
		TheWritableGlobalData->m_remasterD3D11ForceFail = stage;
	}
	return 2;
}

Int parseRemasterSelfTest(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSelfTestFile = args[1];
	}
	return 2;
}

Int parseRemasterSelfTestReference(char *args[], int num)
{
	if (num > 1)
	{
		TheWritableGlobalData->m_remasterSelfTestReference = args[1];
	}
	return 2;
}

// Initial Params are parsed before Windows Creation.
// Note that except for TheGlobalData, no other global objects exist yet when these are parsed.
static CommandLineParam paramsForStartup[] =
{
	{ "-win", parseWin },
	{ "-fullscreen", parseNoWin },

	// TheSuperHackers @feature helmutbuhler 11/04/2025
	// This runs the game without a window, graphics, input and audio. You can combine this with -replay
	{ "-headless", parseHeadless },

	// TheSuperHackers @feature helmutbuhler 13/04/2025
	// Play back a replay. Pass the filename including .rep afterwards.
	// You can pass this multiple times to play back multiple replays.
	// You can also include wildcards. The file must be in the replay folder or in a subfolder.
	{ "-replay", parseReplay },

	// TheSuperHackers @feature helmutbuhler 23/05/2025
	// Simulate each replay in a separate process and use 1..N processes at the same time.
	// (If you have 4 cores, call it with -jobs 4)
	// If you do not call this, all replays will be simulated in sequence in the same process.
	{ "-jobs", parseJobs },

#if defined(GENONLINE) && !RTS_REMASTER_OFFLINE
	// 0 Hour Remastered (offline build): no stats export/POST and no bot runner, whose login and uploads use Generals Online's
	// services and the player's credentials.
	// Export game stats as JSON alongside replay file.
	{ "-exportStats", parseExportStats },

	// URL to POST compressed stats JSON after export.
	{ "-statsUrl", parseStatsUrl },

	// Headless bot client that queues for quick match on the playlist id given afterwards.
	{ "-botRunner", parseBotRunner },

#endif
	// TheSuperHackers @feature CryoTheRenegade 14/08/2026
	// Use the current working directory as provided by the OS, or an explicit path.
	// The last successful selection wins; otherwise use the executable directory.
	{ "-setCwd", parseSetCwd },
	{ "-useCwd", parseUseCwd },

	// TheSuperHackers @feature CryoTheRenegade 17/10/2026
	// Load .big files from this folder after the game folder. Repeat it for more folders. Earlier folders take priority.
	// In Zero Hour, the Generals InstallPath registry folder loads after them. Relative paths are resolved from the working directory.
	{ "-dataDir", parseDataDir },
	{ "-remasterMod", parseRemasterMod },
	{ "-remasterModName", parseRemasterModName },
#if defined(GENONLINE)

	// GenOnline @feature arcticdolphin 11/11/2026 Select the online service provider by name. The default is GenOnline in GenOnline builds and GameSpy otherwise.
	{ "-onlineProvider", parseOnlineProvider },

	// GenOnline @feature arcticdolphin 21/11/2026 A settings overlay on settings.client.json, a file path or inline JSON, repeatable. A save leaves the overlay keys out of settings.client.json.
	{ "-settings", parseSettings },
#endif

	// 0 Hour Remastered: deterministic headless AI-vs-AI regression harness. Use together with -headless.
	// -remasterAutoTest <map> starts a skirmish with every slot filled by a Hard AI, -autoTestSeed <n> sets the
	// game seed (factions and start positions are derived from it unless -autoTestSetupSeed <n> is given),
	// -autoTestFrames <N> the logic frames to run,
	// -autoTestOut <file> the CRC/stats log, -autoTestPlayers <n> limits the AI count, -autoTestReplay <name.rep>
	// names the replay that is written (default AutoTest\AutoTest_<map>_s<seed>_f<N>.rep), -autoTestNoReplay
	// skips it. -autoTestListMaps lists the multiplayer maps.
	{ "-remasterAutoTest", parseRemasterAutoTest },
	{ "-remasterMultiInstance", parseRemasterMultiInstance },
	{ "-autoTestListMaps", parseAutoTestListMaps },
	{ "-autoTestSeed", parseAutoTestSeed },
	{ "-autoTestSetupSeed", parseAutoTestSetupSeed },
	{ "-autoTestFrames", parseAutoTestFrames },
	{ "-autoTestPlayers", parseAutoTestPlayers },
	{ "-autoTestOut", parseAutoTestOut },
	{ "-autoTestReplay", parseAutoTestReplay },
	{ "-autoTestNoReplay", parseAutoTestNoReplay },
	// -autoTestAI easy|medium|hard (or a comma list per slot), -autoTestFactions <template,...>, -autoTestStats <file>
	// (per-player build/army log for the skirmish AI work; read only, the CRC log is unchanged)
	{ "-autoTestAI", parseAutoTestAI },
	{ "-autoTestFactions", parseAutoTestFactions },
	{ "-autoTestStats", parseAutoTestStats },
	{ "-autoTestOldAI", parseAutoTestOldAI },	// A/B tests: listed slots play the skirmish AI without keep-busy

	// 0 Hour Remastered (Phase 5, x64 chunk 2) diagnostics, all off by default:
	// -replayCRCLog <file> writes every replay CRC check (frame, in-game CRC, replay CRC);
	// -fpTripwire <file> records x87/SSE exception flags raised by each logic frame (written at exit);
	// -simMathCrcReport <file> writes per-function maths hashes once the engine is up, then quits.
	{ "-replayCRCLog", parseReplayCRCLog },
	{ "-fpTripwire", parseFpTripwire },
	{ "-simMathCrcReport", parseSimMathCrcReport },
};

// These Params are parsed during Engine Init before INI data is loaded
static CommandLineParam paramsForEngineInit[] =
{
	{ "-nologo", parseNoLogo }, // TheSuperHackers @tweak Is now available in Release builds.
	{ "-noshellmap", parseNoShellMap },
	{ "-remasterSkipIntro", parseRemasterSkipIntro },
	{ "-remasterLogoIntro", parseRemasterLogoIntro },
	{ "-remasterMasterVolume", parseRemasterMasterVolume },
	{ "-noShellAnim", parseNoWindowAnimation }, // TheSuperHackers @tweak Is now available in Release builds.
	{ "-xres", parseXRes },
	{ "-yres", parseYRes },
	{ "-fullVersion", parseFullVersion },
	{ "-particleEdit", parseParticleEdit },
	{ "-scriptDebug", parseScriptDebug },
	{ "-playStats", parsePlayStats },
	{ "-mod", parseMod },
	{ "-noshaders", parseNoShaders },
	{ "-quickstart", parseQuickStart },
	{ "-useWaveEditor", parseUseWaveEditor },

	// TheSuperHackers @feature bobtista 22/07/2026 Load a save game file from the command line.
	{ "-loadsave", parseLoadSave },

	// TheSuperHackers @feature bobtista 08/08/2026 Play a replay file from the command line.
	{ "-loadreplay", parseLoadReplay },

	// TheSuperHackers @feature bobtista 08/08/2026 Continue replay playback on CRC mismatches and only log them.
	{ "-ignoreReplaySyncErrors", parseIgnoreReplaySyncErrors },

	// TheSuperHackers @feature xezon 03/08/2025 Force full viewport for 'Control Bar Pro' Addons like GenTool did it.
	{ "-forcefullviewport", parseFullViewport },

	// 0 Hour Remastered: smooth mode (see FramePacer::setSmoothMotion).
	{ "-smoothMotion", parseSmoothMotion },
	{ "-maxFPS", parseRemasterMaxFPS },
	{ "-remasterFrameLog", parseRemasterFrameLog },
	{ "-remasterFastForwardTo", parseRemasterFastForwardTo },
	{ "-remasterBenchmark", parseRemasterBenchmark },
	{ "-remasterBenchmarkCamera", parseRemasterBenchmarkCamera },
	{ "-remasterPauseAtFrame", parseRemasterPauseAtFrame },
	{ "-remasterPauseCamera", parseRemasterPauseCamera },
	{ "-remasterCameraPitch", parseRemasterCameraPitch },
	{ "-remasterScrollSpeed", parseRemasterScrollSpeed },
	{ "-remasterEvenScroll", parseRemasterEvenScroll },
	{ "-remasterScrollDemo", parseRemasterScrollDemo },
	{ "-remasterScrollDemoAt", parseRemasterScrollDemoAt },
	{ "-remasterCameraShake", parseRemasterCameraShake },
	{ "-remasterCameraShakeStrength", parseRemasterCameraShakeStrength },
	{ "-remasterCameraShakeDemoAt", parseRemasterCameraShakeDemoAt },
	{ "-remasterLogicClouds", parseRemasterLogicClouds },
	{ "-remasterLogicSnow", parseRemasterLogicSnow },
	{ "-remasterSettleCamera", parseRemasterSettleCamera },
	{ "-remasterLogicWater", parseRemasterLogicWater },
	{ "-remasterLogicParticles", parseRemasterLogicParticles },
	{ "-remasterStartMission", parseRemasterStartMission },
	{ "-remasterSoloCrcLog", parseRemasterSoloCrcLog },
	{ "-remasterPathEarlyOut", parseRemasterPathEarlyOut },
	{ "-remasterMineFix", parseRemasterMineFix },
	{ "-remasterRules", parseRemasterRules },
	{ "-remasterStartChallenge", parseRemasterStartChallenge },
	{ "-remasterViewFilter", parseRemasterViewFilter },
	{ "-remasterPauseScreenshot", parseRemasterPauseScreenshot },
	{ "-remasterPauseSmudge", parseRemasterPauseSmudge },
	{ "-remasterDebugView", parseRemasterDebugView },
	{ "-remasterSceneDepth", parseRemasterSceneDepth },
	{ "-remasterHDR", parseRemasterHDR },
	{ "-remasterWorldTarget", parseRemasterWorldTarget },
	{ "-remasterExposure", parseRemasterExposure },
	{ "-remasterWorldResolve", parseRemasterWorldResolve },
	{ "-remasterTextureCopies", parseRemasterTextureCopies },
	{ "-remasterCpuSets", parseRemasterCpuSets },
	{ "-remasterPostAA", parseRemasterPostAA },
	{ "-remasterRenderScale", parseRemasterRenderScale },
	{ "-remasterRenderScaleLodBias", parseRemasterRenderScaleLodBias },
	{ "-remasterRenderScaleSharpen", parseRemasterRenderScaleSharpen },
	{ "-remasterTonemap", parseRemasterTonemap },
	{ "-remasterTonemapStrength", parseRemasterTonemapStrength },
	{ "-remasterTonemapKnee", parseRemasterTonemapKnee },
	{ "-remasterTonemapWhite", parseRemasterTonemapWhite },
	{ "-remasterBloom", parseRemasterBloom },
	{ "-remasterBloomStrength", parseRemasterBloomStrength },
	{ "-remasterBloomThreshold", parseRemasterBloomThreshold },
	{ "-remasterBloomKnee", parseRemasterBloomKnee },
	{ "-remasterBloomRadius", parseRemasterBloomRadius },
	{ "-remasterFilmExposure", parseRemasterFilmExposure },
	{ "-remasterFilmToe", parseRemasterFilmToe },
	{ "-remasterGrade", parseRemasterGrade },
	{ "-remasterEveningSun", parseRemasterEveningSun },
	{ "-remasterCloudShadows", parseRemasterCloudShadows },
	{ "-remasterCloudTime", parseRemasterCloudTime },
	{ "-remasterBloomScatter", parseRemasterBloomScatter },
	{ "-remasterShadows", parseRemasterShadows },
	{ "-remasterShadowQuality", parseRemasterShadowQuality },
	{ "-remasterShadowDarkness", parseRemasterShadowDarkness },
	{ "-remasterShadowClassic", parseRemasterShadowClassic },
	{ "-remasterShadowBias", parseRemasterShadowBias },
	{ "-remasterShadowSoftness", parseRemasterShadowSoftness },
	{ "-remasterShadowFilter", parseRemasterShadowFilter },
	{ "-remasterShadowFit", parseRemasterShadowFit },
	{ "-remasterShadowFitOffset", parseRemasterShadowFitOffset },
	{ "-remasterShadowLength", parseRemasterShadowLength },
	{ "-remasterShadowInfantryDecals", parseRemasterShadowInfantryDecals },
	{ "-remasterShadowTerrain", parseRemasterShadowTerrain },
	{ "-remasterShadowOffscreen", parseRemasterShadowOffscreen },
	{ "-remasterPauseSelect", parseRemasterPauseSelect },
	{ "-remasterCaptureList", parseRemasterCaptureList },
	{ "-remasterSoftParticles", parseRemasterSoftParticles },
	{ "-remasterHDTextures", parseRemasterHDTextures },
	{ "-remasterUpgradeParts", parseRemasterUpgradeParts },
	{ "-remasterUpgradePartsForce", parseRemasterUpgradePartsForce },
	{ "-remasterGlowTracers", parseRemasterGlowTracers },
	{ "-remasterSkyAmbient", parseRemasterSkyAmbient },
	{ "-remasterAlphaToCoverage", parseRemasterAlphaToCoverage },
	{ "-remasterTeamGlow", parseRemasterTeamGlow },
	{ "-remasterGroundParticles", parseRemasterGroundParticles },
	{ "-remasterBlowingSand", parseRemasterBlowingSand },
	{ "-remasterSmokeShadows", parseRemasterSmokeShadows },
	{ "-remasterSmokeCap", parseRemasterSmokeCap },
	{ "-remasterSkyAmbientStrength", parseRemasterSkyAmbientStrength },
	{ "-remasterRoadWheels", parseRemasterRoadWheels },
	{ "-remasterTankDeaths", parseRemasterTankDeaths },
	{ "-remasterBattleScars", parseRemasterBattleScars },
	{ "-remasterSmoothShroud", parseRemasterSmoothShroud },
	{ "-remasterSharpHUD", parseRemasterSharpHUD },
	{ "-remasterClassicHealthBars", parseRemasterClassicHealthBars },
	{ "-remasterModernMenu", parseRemasterModernMenu },
	{ "-remasterHUDScale", parseRemasterHUDScale },
	{ "-remasterHudDemo", parseRemasterHudDemo },
	{ "-remasterBattleScarsLife", parseRemasterBattleScarsLife },
	{ "-remasterBattleScarsMax", parseRemasterBattleScarsMax },
	{ "-remasterSnowFX", parseRemasterSnowFX },
	{ "-remasterWaterWakes", parseRemasterWaterWakes },
	{ "-remasterWaterWakesDemo", parseRemasterWaterWakesDemo },
	{ "-remasterRotorWash", parseRemasterRotorWash },
	{ "-remasterRotorWashDemo", parseRemasterRotorWashDemo },
	{ "-remasterWaterRainRipples", parseRemasterWaterRainRipples },
	{ "-remasterWaterCaustics", parseRemasterWaterCaustics },
	{ "-remasterShoreWaves", parseRemasterShoreWaves },
	{ "-remasterWaterRefraction", parseRemasterWaterRefraction },
	{ "-remasterBuildingDebris", parseRemasterBuildingDebris },
	{ "-remasterBuildingDebrisDemo", parseRemasterBuildingDebrisDemo },
	{ "-remasterRagdolls", parseRemasterRagdolls },
	{ "-remasterRain", parseRemasterRain },
	{ "-remasterHDTexturesDir", parseRemasterHDTexturesDir },
	{ "-remasterSharpHUDArtDir", parseRemasterSharpHUDArtDir },
	{ "-remasterHDTerrainScale", parseRemasterHDTerrainScale },
	{ "-remasterSoftParticlesFade", parseRemasterSoftParticlesFade },
	{ "-remasterSoftParticlesStreaks", parseRemasterSoftParticlesStreaks },
	{ "-remasterSoftParticlesDistance", parseRemasterSoftParticlesDistance },
	{ "-remasterSoftParticlesCurve", parseRemasterSoftParticlesCurve },
	{ "-remasterSoftParticlesDepth", parseRemasterSoftParticlesDepth },
	{ "-remasterSoftParticlesRange", parseRemasterSoftParticlesRange },
	{ "-remasterSSAO", parseRemasterSSAO },
	{ "-remasterSSAOStrength", parseRemasterSSAOStrength },
	{ "-remasterSSAORadius", parseRemasterSSAORadius },
	{ "-remasterSSAOModel", parseRemasterSSAOModel },
	{ "-remasterSSAOSlices", parseRemasterSSAOSlices },
	{ "-remasterSSAOSteps", parseRemasterSSAOSteps },
	{ "-remasterSSAOFalloff", parseRemasterSSAOFalloff },
	{ "-remasterSSAOThickness", parseRemasterSSAOThickness },
	{ "-remasterSSAODenoise", parseRemasterSSAODenoise },
	{ "-remasterSSAOTerrain", parseRemasterSSAOTerrain },
	{ "-remasterSSAOEdges", parseRemasterSSAOEdges },
	{ "-remasterSSAOMultiBounce", parseRemasterSSAOMultiBounce },
	{ "-remasterSSAOEdgeFade", parseRemasterSSAOEdgeFade },
	{ "-remasterCaptureDepth", parseRemasterCaptureDepth },
	{ "-remasterNormalMaps", parseRemasterNormalMaps },
	{ "-remasterNormalMapStrength", parseRemasterNormalMapStrength },
	{ "-remasterNormalMapTest", parseRemasterNormalMapTest },
	{ "-remasterNormalMapScale", parseRemasterNormalMapScale },
	{ "-remasterNormalMapFlipY", parseRemasterNormalMapFlipY },
	{ "-remasterNormalMapDir", parseRemasterNormalMapDir },
	{ "-remasterNormalMapTerrain", parseRemasterNormalMapTerrain },
	{ "-remasterNormalMapSpecular", parseRemasterNormalMapSpecular },
	{ "-remasterWater", parseRemasterWater },
	{ "-remasterWaterClarity", parseRemasterWaterClarity },
	{ "-remasterWaterWaves", parseRemasterWaterWaves },
	{ "-remasterWaterReflectionStrength", parseRemasterWaterReflectionStrength },
	{ "-remasterWaterParts", parseRemasterWaterParts },
	{ "-remasterWaterFoam", parseRemasterWaterFoam },
	{ "-remasterWaterReflection", parseRemasterWaterReflection },
	{ "-remasterWaterQuality", parseRemasterWaterQuality },
	{ "-remasterWaterTime", parseRemasterWaterTime },
	{ "-remasterTAA", parseRemasterTaa },
	{ "-remasterTaaStability", parseRemasterTaaStability },
	{ "-remasterTaaSharpen", parseRemasterTaaSharpen },
	{ "-remasterTaaJitter", parseRemasterTaaJitter },
	{ "-remasterTaaClip", parseRemasterTaaClip },
	{ "-remasterTaaHistory", parseRemasterTaaHistory },
	{ "-remasterTaaWithPostAA", parseRemasterTaaWithPostAA },
	{ "-remasterTaaDebug", parseRemasterTaaDebug },
	{ "-remasterTaaMotion", parseRemasterTaaMotion },
	{ "-remasterTaaReference", parseRemasterTaaReference },
	{ "-remasterTaaPoint", parseRemasterTaaPoint },
	{ "-remasterSmoothShading", parseRemasterSmoothShading },
	{ "-remasterSmoothWheels", parseRemasterSmoothWheels },
	{ "-remasterSuspension", parseRemasterSuspension },
	{ "-remasterSmoothAnimations", parseRemasterSmoothAnimations },
	{ "-remasterLitParticles", parseRemasterLitParticles },
	{ "-remasterLitParticlesStrength", parseRemasterLitParticlesStrength },
	{ "-remasterParticleDensity", parseRemasterParticleDensity },
	{ "-remasterParticleFireLight", parseRemasterParticleFireLight },
	{ "-remasterSceneLights", parseRemasterSceneLights },
	{ "-remasterSceneLightsStrength", parseRemasterSceneLightsStrength },
	{ "-remasterFog", parseRemasterFog },
	{ "-remasterHeatHaze", parseRemasterHeatHaze },
	{ "-remasterSkyDome", parseRemasterSkyDome },
	{ "-remasterHeatHazeStrength", parseRemasterHeatHazeStrength },
	{ "-remasterAutoTrim", parseRemasterAutoTrim },
	{ "-remasterAutoTrimTarget", parseRemasterAutoTrimTarget },
	{ "-remasterAutoTrimForce", parseRemasterAutoTrimForce },
	{ "-remasterSceneLightsMax", parseRemasterSceneLightsMax },
	{ "-remasterSceneLightsShadows", parseRemasterSceneLightsShadows },
	{ "-remasterHDModels", parseRemasterHDModels },
	{ "-remasterHDModelsDir", parseRemasterHDModelsDir },
	{ "-remasterHDUnits", parseRemasterHDUnits },
	{ "-remasterHDUnitsDir", parseRemasterHDUnitsDir },
	{ "-remasterSteadyLightPulses", parseRemasterSteadyLightPulses },
	{ "-remasterRenderClock", parseRemasterRenderClock },
	{ "-remasterPausePan", parseRemasterPausePan },
	{ "-showLowFPS", parseRemasterShowLowFPS },
	{ "-remasterVSync", parseRemasterVSync },
	{ "-remasterDisplayMode", parseRemasterDisplayMode },

	// 0 Hour Remastered: renderer selection (see docs\DX11_DESIGN.md). Default: the GO path (System32 d3d8.dll).
	{ "-renderer", parseRemasterRenderer },
	{ "-d3d8dll", parseRemasterD3D8Library },
	{ "-remasterDumpCaps", parseRemasterDumpCaps },
	{ "-remasterCaptureFrames", parseRemasterCaptureFrames },
	{ "-remasterCaptureDir", parseRemasterCaptureDir },
	{ "-d3d8trace", parseRemasterD3D8Trace },
	{ "-d3d11debug", parseRemasterD3D11Debug },
	{ "-d3d11Profile", parseRemasterD3D11Profile },
	{ "-d3d11FrameLatency", parseRemasterD3D11FrameLatency },
	{ "-d3d11NoTearing", parseRemasterD3D11NoTearing },
	{ "-d3d11SwapBuffers", parseRemasterD3D11SwapBuffers },
	{ "-d3d11SwapModel", parseRemasterD3D11SwapModel },
	{ "-d3d11LatencyWaitAtBeginScene", parseRemasterD3D11LatencyWaitAtBeginScene },
	{ "-d3d11MsaaQuality", parseRemasterD3D11MsaaQuality },
	{ "-d3d11PixelHistory", parseRemasterD3D11PixelHistory },
	{ "-d3d11ProfileSlowMs", parseRemasterD3D11ProfileSlowMs },
	{ "-d3d11ForceFail", parseRemasterD3D11ForceFail },
	{ "-d3d11ForceDeviceLost", parseRemasterD3D11ForceDeviceLost },
	{ "-d3d11Warp", parseRemasterD3D11Warp },
	{ "-d3d11Adapter", parseRemasterD3D11Adapter },
	{ "-d3d8on11SelfTest", parseRemasterSelfTest },
	{ "-d3d8on11SelfTestRef", parseRemasterSelfTestReference },

#if defined(RTS_DEBUG)
	{ "-noaudio", parseNoAudio },
	{ "-map", parseMapName },
	{ "-nomusic", parseNoMusic },
	{ "-novideo", parseNoVideo },
	{ "-noLogOrCrash", parseNoLogOrCrash },
	{ "-FPUPreserve", parseFPUPreserve },
	{ "-benchmark", parseBenchmark },
#ifdef DUMP_PERF_STATS
	{ "-stats", parseStats },
#endif
	{ "-saveStats", parseSaveStats },
	{ "-localMOTD", parseLocalMOTD },
	{ "-UseCSF", parseUseCSF },
	{ "-NoInputDisable", parseNoInputDisable },
#endif
#ifdef DEBUG_CRC
	// TheSuperHackers @info helmutbuhler 04/09/2025
	// The following arguments are useful for CRC debugging.
	// Note that you need to have a debug or internal configuration build in order to use this.
	// Release configuration also works if RELEASE_DEBUG_LOGGING is defined in Debug.h
	// Also note that all players need to play in the same configuration, otherwise mismatch will
	// occur almost immediately.
	// Try this if you want to play the game and have useful debug information in case mismatch occurs:
	// -ignoreAsserts -DebugCRCFromFrame 0 -VerifyClientCRC -LogObjectCRCs -NetCRCInterval 1
	// After mismatch occurs, you can examine the logfile and also reproduce the crc from the replay with this (and diff that with the log):
	// -ignoreAsserts -DebugCRCFromFrame xxx -LogObjectCRCs -SaveDebugCRCPerFrame crc

	// After which frame to log crc logging. Call with 0 to log all frames and with -1 to log none (default).
	{ "-DebugCRCFromFrame", parseDebugCRCFromFrame },

	// Last frame to log
	{ "-DebugCRCUntilFrame", parseDebugCRCUntilFrame },

	// Save data involving CRC calculation to a binary file. (This isn't that useful.)
	{ "-KeepCRCSaves", parseKeepCRCSave },

	// TheSuperHackers @feature helmutbuhler 04/09/2025
	// Store CRC Debug Logging into a separate file for each frame.
	// Pass the foldername after this where those files are to be stored.
	// This is useful for replay analysis.
	// Note that the passed folder is deleted if it already exists for every started game.
	{ "-SaveDebugCRCPerFrame", parseSaveDebugCRCPerFrame },

	{ "-CRCLogicModuleData", parseCRCLogicModuleData },
	{ "-CRCClientModuleData", parseCRCClientModuleData },

	// Verify that Game Logic CRC doesn't change during client update.
	// Client update is only for visuals and not supposed to change the crc.
	// (This is implemented using CRCVerification class in GameEngine::update)
	{ "-VerifyClientCRC", parseVerifyClientCRC },

	// Write out binary crc data pre and post client update to "clientPre.crc" and "clientPost.crc"
	{ "-ClientDeepCRC", parseClientDeepCRC },

	// Log CRC of Objects and Weapons (See Object::crc and Weapon::crc)
	{ "-LogObjectCRCs", parseLogObjectCRCs },

	// Number of frames between each CRC check between all players in multiplayer games
	// (if not all crcs are equal, mismatch occurs).
	{ "-NetCRCInterval", parseNetCRCInterval },

	// Number of frames between each CRC that is written to replay files in singleplayer games.
	{ "-ReplayCRCInterval", parseReplayCRCInterval },
#endif
#if defined(RTS_DEBUG)
	{ "-saveAllStats", parseSaveAllStats },
	{ "-noDraw", parseNoDraw },
	{ "-nomilcap", parseNoMilCap },
	{ "-nofade", parseNoFade },
	{ "-nomovecamera", parseNoMoveCamera },
	{ "-nocinematic", parseNoCinematic },
	{ "-packetloss", parsePacketLoss },
	{ "-latAvg", parseLatencyAverage },
	{ "-latAmp", parseLatencyAmplitude },
	{ "-latPeriod", parseLatencyPeriod },
	{ "-latNoise", parseLatencyNoise },
	{ "-noViewLimit", parseNoViewLimit },
	{ "-lowDetail", parseLowDetail },
	{ "-noDynamicLOD", parseNoDynamicLOD },
	{ "-noStaticLOD", parseNoStaticLOD },
	{ "-fps", parseFPSLimit },
	{ "-wireframe", parseWireframe },
	{ "-showCollision", parseShowCollision },
	{ "-noShowClientPhysics", parseNoShowClientPhysics },
	{ "-showTerrainNormals", parseShowTerrainNormals },
	{ "-stateMachineDebug", parseStateMachineDebug },
	{ "-jabber", parseJabber },
	{ "-munkee", parseMunkee },
	{ "-displayDebug", parseDisplayDebug },
	{ "-file", parseFile },

//	{ "-preload", parsePreload },

	{ "-preloadEverything", parsePreloadEverything },
	{ "-logAssets", parseLogAssets },
	{ "-netMinPlayers", parseNetMinPlayers },
	{ "-DemoLoadScreen", parseDemoLoadScreen },
	{ "-cameraDebug", parseCameraDebug },
	{ "-logToCon", parseLogToConsole },
	{ "-vTune", parseVTune },
	{ "-selectTheUnselectable", parseSelectAll },
#if ENABLE_CONFIGURABLE_SHROUD
	{ "-noshroud", parseNoShroud },
#endif
	{ "-forceBenchmark", parseForceBenchmark },
	{ "-buildmapcache", parseBuildMapCache },
	{ "-noshadowvolumes", parseNoShadows },
	{ "-nofx", parseNoFX },
	{ "-ignoresync", parseSync },
	{ "-shellmap", parseShellMap },
	{ "-winCursors", parseWinCursors },
	{ "-constantDebug", parseConstantDebug },
	{ "-seed", parseSeed },
	{ "-noagpfix", parseIncrAGPBuf },
	{ "-noFPSLimit", parseNoFPSLimit },
	{ "-dumpAssetUsage", parseDumpAssetUsage },
	{ "-jumpToFrame", parseJumpToFrame },
	{ "-updateImages", parseUpdateImages },
	{ "-showTeamDot", parseShowTeamDot },
	{ "-extraLogging", parseExtraLogging },
#endif

#ifdef DEBUG_LOGGING
	{ "-setDebugLevel", parseSetDebugLevel },
	{ "-clearDebugLevel", parseClearDebugLevel },
#endif

#ifdef DEBUG_CRASHING
	{ "-ignoreAsserts", parseIgnoreAsserts },
#endif

#ifdef DEBUG_STACKTRACE
	{ "-ignoreStackTrace", parseIgnoreStackTrace },
#endif

	//-allAdvice feature
	//{ "-allAdvice", parseAllAdvice },

#if defined(RTS_DEBUG) || defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
	{ "-preload", parsePreload },
#endif


};

static void parseCommandLine(const CommandLineParam* params, int numParams, BoolVector &parsedArguments)
{
	// Startup parsing can run from static constructors, before WinMain.
	int argc = __argc;
	char **argv = __argv;
	if (argc > 0)
	{
		// Skip the first argument which is the executable file name.
		argc -= 1;
		argv += 1;
	}
	// Preserve arguments recorded by the earlier parsing phase.
	parsedArguments.resize(argc, FALSE);

#ifdef DEBUG_LOGGING
	DEBUG_LOG(("Command-line args:"));
	int debugFlags = DebugGetFlags();
	DebugSetFlags(debugFlags & ~DEBUG_FLAG_PREPEND_TIME); // turn off timestamps
	for (int debugArg = 0; debugArg < argc; ++debugArg)
	{
		DEBUG_LOG((" %s", argv[debugArg]));
	}
	DEBUG_LOG_RAW(("\n"));
	DebugSetFlags(debugFlags); // turn timestamps back on iff they were on before
#endif // DEBUG_LOGGING

	// Match complete option names without case sensitivity. Each handler returns
	// the number of arguments consumed, including the option itself.
	for (int parsedArgCount, arg = 0; arg < argc; arg += parsedArgCount)
	{
		parsedArgCount = 1;
		// Skip when already parsed by another pass.
		if (parsedArguments[arg])
			continue;

		for (int param = 0; param < numParams; ++param)
		{
			if (stricmp(argv[arg], params[param].name) != 0)
				continue;

			parsedArgCount = params[param].func(argv + arg, argc - arg);
			for (int i = 0; i < parsedArgCount && arg + i < argc; ++i)
				parsedArguments[arg + i] = TRUE;
			break;
		}
	}
}

bool CommandLine::wasCommandLineArgumentParsed(int argIndex)
{
	if (TheGlobalData == nullptr)
		return false;

	const BoolVector &parsedArguments = TheGlobalData->m_commandLineData.m_parsedArguments;
	return argIndex >= 0 && argIndex < static_cast<int>(parsedArguments.size()) && parsedArguments[argIndex];
}

void createGlobalData()
{
	if (TheGlobalData == nullptr)
		TheWritableGlobalData = NEW GlobalData;
}

#if defined(GENONLINE)
static bool hasCommandLineArgument(const char *name)
{
	for (int arg = 1; arg < __argc; ++arg)
	{
		if (stricmp(__argv[arg], name) == 0)
			return true;
	}
	return false;
}

#endif
void CommandLine::parseCommandLineForStartup()
{
#if defined(GENONLINE)
	// -describe exits before GlobalData creates the user data folders.
	// _exit skips the static destructors because the engine is not initialized yet.
	if (hasCommandLineArgument("-describe"))
		_exit(GenOnlineWriteClientDescription() ? 0 : 1);

#endif
	// We need the GlobalData initialized before parsing the command line.
	// Note that this function is potentially called multiple times and only initializes the first time.
	createGlobalData();

	if (TheGlobalData->m_commandLineData.m_hasParsedCommandLineForStartup)
		return;
	TheWritableGlobalData->m_commandLineData.m_hasParsedCommandLineForStartup = true;

	parseCommandLine(paramsForStartup, ARRAY_SIZE(paramsForStartup),
		TheWritableGlobalData->m_commandLineData.m_parsedArguments);

	if (!rts::WorkingDirectory::hasSetWorkingDirectory())
	{
#if defined(GENONLINE)
		// GenOnline @feature arcticdolphin 01/12/2026 The client lives outside the game folder, so a start without -setCwd finds the game folder itself.
		if (GenOnlineGameFolder::ChooseWorkingDirectory() != nullptr)
			return;
		if (!TheGlobalData->m_headless)
		{
#if defined(__linux__)
			const wchar_t* message = L"The Zero Hour game folder was not found.\n\nInstall Command & Conquer Generals Zero Hour with Steam,\nput this program into the game folder,\nor start it with -setCwd \"/path/to/the/game\".";
#elif RTS_REMASTER_PORTABLE
			const wchar_t* message = L"Zero Hour Remastered cannot find its game folder.\n\nStart the game from the Zero Hour Remastered launcher, or install it again.";
#elif RTS_ZEROHOUR
			const wchar_t* message = L"Generals Online cannot find the Zero Hour game folder.\n\nStart the game from the Generals Online launcher, or choose the game folder there.";
#else
			const wchar_t* message = L"Generals Online cannot find the Generals game folder.\n\nStart the game from the Generals Online launcher, or choose the game folder there.";
#endif
#if RTS_REMASTER_PORTABLE
			MessageBoxW(nullptr, message, L"Zero Hour Remastered", MB_OK | MB_ICONERROR);
#else
			MessageBoxW(nullptr, message, L"Generals Online", MB_OK | MB_ICONERROR);
#endif
			_exit(1);
		}
#endif
		rts::WorkingDirectory::setExecutableWorkingDirectory();
	}
}

#if defined(GENONLINE)
const std::vector<std::string>& CommandLine::getSettingsOverlays()
{
	return s_settingsOverlays;
}

#endif
void CommandLine::parseCommandLineForEngineInit()
{
	createGlobalData();

	DEBUG_ASSERTCRASH(TheGlobalData->m_commandLineData.m_hasParsedCommandLineForStartup,
		("parseCommandLineForStartup is expected to be called before parseCommandLineForEngineInit\n"));
	DEBUG_ASSERTCRASH(!TheGlobalData->m_commandLineData.m_hasParsedCommandLineForEngineInit,
		("parseCommandLineForEngineInit is expected to be called once only\n"));
	TheWritableGlobalData->m_commandLineData.m_hasParsedCommandLineForEngineInit = true;

	parseCommandLine(paramsForEngineInit, ARRAY_SIZE(paramsForEngineInit),
		TheWritableGlobalData->m_commandLineData.m_parsedArguments);
}
