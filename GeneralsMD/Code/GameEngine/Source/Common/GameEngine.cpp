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

// GameEngine.cpp /////////////////////////////////////////////////////////////////////////////////
// Implementation of the Game Engine singleton
// Author: Michael S. Booth, April 2001

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/ActionManager.h"
#include "Common/AudioAffect.h"
#include "Common/BuildAssistant.h"
#include "Common/CRCDebug.h"
#include "GameClient/RemasterMapPack.h"
#include "GameClient/RemasterReplayControls.h"
#include "Common/FramePacer.h"
#include "Common/Radar.h"
#include "Common/PlayerTemplate.h"
#include "Common/Team.h"
#include "Common/PlayerList.h"
#include "Common/GameAudio.h"
#include "Common/GameEngine.h"
#if defined(GENONLINE)
#include "Common/ExceptionDetails.h"
#include "GameClient/GenOnlineAssetWarmer.h"
#endif
#include "Common/INI.h"
#include "Common/INIException.h"
#include "Common/MessageStream.h"
#include "Common/ThingFactory.h"
#include "Common/file.h"
#include "Common/FileSystem.h"
#include "Common/ArchiveFileSystem.h"
#include "Common/LocalFileSystem.h"
#include "Common/GlobalData.h"
#include "Common/PerfTimer.h"
#include "Common/RandomValue.h"
#include "Common/NameKeyGenerator.h"
#include "Common/ModuleFactory.h"
#include "Common/Debug.h"
#include "Common/GameState.h"
#include "Common/GameStateMap.h"
#include "Common/Science.h"
#include "Common/FunctionLexicon.h"
#include "Common/CommandLine.h"
#include "Common/DamageFX.h"
#include "Common/MultiplayerSettings.h"
#include "Common/Recorder.h"
#include "Common/SpecialPower.h"
#include "Common/TerrainTypes.h"
#include "Common/Upgrade.h"
#include "Common/OptionPreferences.h"
#include "Common/Xfer.h"
#include "Common/XferCRC.h"
#include "Common/GameLOD.h"
#if defined(GENONLINE)
#include "Common/AdaptiveQuality.h"
#endif
#include "Common/Registry.h"
#include "Common/GameCommon.h"	// FOR THE ALLOW_DEBUG_CHEATS_IN_RELEASE #define

#include "GameLogic/Armor.h"
#include "GameLogic/AI.h"
#include "GameLogic/CaveSystem.h"
#include "GameLogic/CrateSystem.h"
#include "GameLogic/Damage.h"
#include "GameLogic/VictoryConditions.h"
#include "GameLogic/ObjectCreationList.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/RankInfo.h"
#include "GameLogic/ScriptEngine.h"
#include "GameLogic/SidesList.h"
#include "GameLogic/TerrainLogic.h"

#include "GameClient/ClientInstance.h"
#include "GameClient/FXList.h"
#include "GameClient/GameClient.h"
#include "GameClient/Keyboard.h"
#include "GameClient/Shell.h"
#include "GameClient/GameText.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/Water.h"
#include "GameClient/TerrainRoads.h"
#include "GameClient/MetaEvent.h"
#include "GameClient/RemasterKeyBindings.h"
#include "GameClient/MapUtil.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GlobalLanguage.h"
#include "GameClient/Drawable.h"
#include "GameClient/GUICallbacks.h"
#include "GameClient/View.h"
#include "GameClient/InGameUI.h"	// 0 Hour Remastered (W5/F5 chunk 5): -remasterPauseSelect
#include "GameLogic/Object.h"	// 0 Hour Remastered (W5/F5 chunk 5): -remasterPauseSelect
#include "GameClient/CommandXlat.h"

#include "GameNetwork/NetworkInterface.h"
#if defined(GENONLINE)
#include "GameNetwork/ConnectionManager.h"
#endif
#include "GameNetwork/LANAPI.h"
#include "GameNetwork/GameSpy/GameResultsThread.h"
#if defined(GENONLINE)
#include "GameNetwork/Online/OnlineProviderFactory.h"
#include "GameNetwork/Online/IOnlineGameHooks.h"
#endif
#if defined(GENONLINE)
#include "GameNetwork/GenOnline/GenOnlineInit.h"
#endif

#include "Common/version.h"

#include "Common/Diagnostic/FpTripwire.h"
#include "Common/Diagnostic/SimulationMathCrc.h"
#if defined(GENONLINE)
#include "../GenOnlineDefines.h"

#include "Common/LocalApiReaders.h"
#include "Common/LocalApiLive.h"
#include "GameNetwork/GenOnline/GenOnlineMemoryLog.h"
#include <chrono>
#include "WW3D2/ww3d.h"
#endif
#include <Utility/algorithm_adapter.h>


//-------------------------------------------------------------------------------------------------

#ifdef DEBUG_CRC
class DeepCRCSanityCheck : public SubsystemInterface
{
public:
	DeepCRCSanityCheck() {}
	virtual ~DeepCRCSanityCheck() {}

	virtual void init() {}
	virtual void reset();
	virtual void update() {}

protected:
};

DeepCRCSanityCheck *TheDeepCRCSanityCheck = nullptr;

void DeepCRCSanityCheck::reset()
{
	static Int timesThrough = 0;
	static UnsignedInt lastCRC = 0;

	AsciiString fname;
	fname.format("%sCRCAfter%dMaps.dat", TheGlobalData->getPath_UserData().str(), timesThrough);
	UnsignedInt thisCRC = TheGameLogic->getCRC( CRC_RECALC, fname );

	DEBUG_LOG(("DeepCRCSanityCheck: CRC is %X", thisCRC));
	DEBUG_ASSERTCRASH(timesThrough == 0 || thisCRC == lastCRC,
		("CRC after reset did not match beginning CRC!\nNetwork games won't work after this.\nOld: 0x%8.8X, New: 0x%8.8X",
		lastCRC, thisCRC));
	lastCRC = thisCRC;

	timesThrough++;
}
#endif // DEBUG_CRC

//-------------------------------------------------------------------------------------------------
/// The GameEngine singleton instance
GameEngine *TheGameEngine = nullptr;

//-------------------------------------------------------------------------------------------------
SubsystemInterfaceList* TheSubsystemList = nullptr;

//-------------------------------------------------------------------------------------------------
template<class SUBSYSTEM>
void initSubsystem(
	SUBSYSTEM*& sysref,
	AsciiString name,
	SUBSYSTEM* sys,
	Xfer *pXfer,
	const char* path1 = nullptr,
	const char* path2 = nullptr)
{
	sysref = sys;
	TheSubsystemList->initSubsystem(sys, path1, path2, pXfer, name);
}

//-------------------------------------------------------------------------------------------------
static void updateTGAtoDDS();

//-------------------------------------------------------------------------------------------------
static void updateWindowTitle()
{
	// TheSuperHackers @tweak Now prints product and version information in the Window title.

	DEBUG_ASSERTCRASH(TheVersion != nullptr, ("TheVersion is null"));
	DEBUG_ASSERTCRASH(TheGameText != nullptr, ("TheGameText is null"));

	UnicodeString title;

#if RTS_REMASTER_PORTABLE
	// 0 Hour Remastered: fixed product title (based on Generals Online / TheSuperHackers code, see README).
	{
		extern HWND ApplicationHWnd;
		if (ApplicationHWnd)
			::SetWindowTextW(ApplicationHWnd, L"Zero Hour Remastered");
		return;
	}
#endif

	if (rts::ClientInstance::getInstanceId() > 1u)
	{
		UnicodeString str;
		str.format(L"Instance:%.2u", rts::ClientInstance::getInstanceId());
		title.concat(str);
	}

	UnicodeString productString = TheVersion->getUnicodeProductString();

	if (!productString.isEmpty())
	{
		if (!title.isEmpty())
			title.concat(L" ");
		title.concat(productString);
	}

#if RTS_GENERALS
	UnicodeString gameTitle = TheGameText->FETCH_OR_SUBSTITUTE("GUI:Command&ConquerGenerals", L"Command and Conquer Generals");
#elif RTS_ZEROHOUR
	UnicodeString gameTitle = TheGameText->FETCH_OR_SUBSTITUTE("GUI:Command&ConquerGenerals", L"Command and Conquer Generals Zero Hour");
#endif

	if (!gameTitle.isEmpty())
	{
		UnicodeString gameTitleFinal;
		UnicodeString gameVersion = TheVersion->getUnicodeVersion();

		if (productString.isEmpty())
		{
			gameTitleFinal = gameTitle;
		}
		else
		{
			UnicodeString gameTitleFormat = TheGameText->FETCH_OR_SUBSTITUTE("Version:GameTitle", L"for %ls");
			gameTitleFinal.format(gameTitleFormat.str(), gameTitle.str());
		}

		if (!title.isEmpty())
			title.concat(L" ");
		title.concat(gameTitleFinal.str());
		title.concat(L" ");
		title.concat(gameVersion.str());
	}

	if (!title.isEmpty())
	{
		AsciiString titleA;
		titleA.translate(title);	//get ASCII version for Win 9x

		extern HWND ApplicationHWnd;  ///< our application window handle
		if (ApplicationHWnd) {
			//Set it twice because Win 9x does not support SetWindowTextW.
			::SetWindowText(ApplicationHWnd, titleA.str());
			::SetWindowTextW(ApplicationHWnd, title.str());
		}
	}
}

//-------------------------------------------------------------------------------------------------
GameEngine::GameEngine()
{
	// initialize to non garbage values
	m_logicTimeAccumulator = 0.0f;
	m_secondsSinceLogicStep = 0.0f;
	m_quitting = FALSE;
	m_isActive = FALSE;
}

//-------------------------------------------------------------------------------------------------
GameEngine::~GameEngine()
{
#if defined(GENONLINE)
	// stop the stats readers feed before the state it samples is torn down
	LocalApiReadersShutdown();

#endif
	//extern std::vector<std::string>	preloadTextureNamesGlobalHack;
	//preloadTextureNamesGlobalHack.clear();

	delete TheMapCache;
	TheMapCache = nullptr;

//	delete TheShell;
//	TheShell = nullptr;

	TheGameResultsQueue->endThreads();

	// TheSuperHackers @fix helmutbuhler 03/06/2025
	// Reset all subsystems before deletion to prevent crashing due to cross dependencies.
	reset();
#if defined(GENONLINE)
	GenOnlineAssetWarmer::shutdown();
#endif

	TheSubsystemList->shutdownAll();
	delete TheSubsystemList;
	TheSubsystemList = nullptr;

	delete TheSkirmishGameInfo;
	TheSkirmishGameInfo = nullptr;

	delete TheChallengeGameInfo;
	TheChallengeGameInfo = nullptr;

	delete TheNetwork;
	TheNetwork = nullptr;

	delete TheCommandList;
	TheCommandList = nullptr;

	delete TheNameKeyGenerator;
	TheNameKeyGenerator = nullptr;

	delete TheFileSystem;
	TheFileSystem = nullptr;

	delete TheGameLODManager;
	TheGameLODManager = nullptr;
#if defined(GENONLINE)
	// GENERALS ONLINE
	GetOnlineGameHooks()->onEngineShutdown();
#else

#endif
	Drawable::killStaticImages();

#ifdef PERF_TIMERS
	PerfGather::termPerfDump();
#endif
#if defined(GENONLINE)
	// Kill sentry
	GetOnlineGameHooks()->onEngineExit();}
#else
}
#endif

//-------------------------------------------------------------------------------------------------
Bool GameEngine::isTimeFrozen()
{
	// TheSuperHackers @fix The time can no longer be frozen in Network games. It would disconnect the player.
	if (TheNetwork != nullptr)
		return false;

	if (TheTacticalView != nullptr)
	{
		if (TheTacticalView->isTimeFrozen() && !TheTacticalView->isCameraMovementFinished())
			return true;
	}

	if (TheScriptEngine != nullptr)
	{
		if (TheScriptEngine->isTimeFrozenDebug() || TheScriptEngine->isTimeFrozenScript())
			return true;
	}

	return false;
}

//-------------------------------------------------------------------------------------------------
Bool GameEngine::isGameHalted()
{
	if (TheNetwork != nullptr)
	{
		if (TheNetwork->isStalling())
			return true;
	}
	else
	{
		if (TheGameLogic != nullptr && TheGameLogic->isGamePaused())
			return true;
	}

	return false;
}

/** -----------------------------------------------------------------------------------------------
 * Initialize the game engine by initializing the GameLogic and GameClient.
 */
void GameEngine::init()
{
#if defined(GENONLINE)
	// GenOnline @bugfix arcticdolphin 15/12/2026 The crash of an exception nothing catches says what it was and where it was thrown.
	InstallExceptionThrowRecorder();
#endif
	try {
		//create an INI object to use for loading stuff
		INI ini;

#ifdef DEBUG_LOGGING
		if (TheVersion)
		{
			DEBUG_LOG(("================================================================================"));
			DEBUG_LOG(("Generals version %s", TheVersion->getAsciiVersion().str()));
			DEBUG_LOG(("Build date: %s", TheVersion->getAsciiBuildTime().str()));
			DEBUG_LOG(("Build location: %s", TheVersion->getAsciiBuildLocation().str()));
			DEBUG_LOG(("Build user: %s", TheVersion->getAsciiBuildUser().str()));
			DEBUG_LOG(("Build git revision: %s", TheVersion->getAsciiGitCommitCount().str()));
			DEBUG_LOG(("Build git version: %s", TheVersion->getAsciiGitTagOrHash().str()));
			DEBUG_LOG(("Build git commit time: %s", TheVersion->getAsciiGitCommitTime().str()));
			DEBUG_LOG(("Build git commit author: %s", Version::getGitCommitAuthorName()));
			DEBUG_LOG(("================================================================================"));
		}
#endif

	#if defined(PERF_TIMERS) || defined(DUMP_PERF_STATS)
		DEBUG_LOG(("Calculating CPU frequency for performance timers."));
		InitPrecisionTimer();
	#endif
	#ifdef PERF_TIMERS
		PerfGather::initPerfDump("AAAPerfStats", PerfGather::PERF_NETTIME);
	#endif




	#ifdef DUMP_PERF_STATS////////////////////////////////////////////////////////////
	__int64 startTime64;//////////////////////////////////////////////////////////////
	__int64 endTime64,freq64;///////////////////////////////////////////////////////////
	GetPrecisionTimerTicksPerSec(&freq64);///////////////////////////////////////////////
	GetPrecisionTimer(&startTime64);////////////////////////////////////////////////////
	#endif//////////////////////////////////////////////////////////////////////////////


		TheSubsystemList = MSGNEW("GameEngineSubsystem") SubsystemInterfaceList;

		TheSubsystemList->addSubsystem(this);

		// initialize the random number system
		InitRandom();

		// Create the low-level file system interface
		TheFileSystem = createFileSystem();

		// not part of the subsystem list, because it should normally never be reset!
		TheNameKeyGenerator = MSGNEW("GameEngineSubsystem") NameKeyGenerator;
		TheNameKeyGenerator->init();


    	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheNameKeyGenerator  = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		// not part of the subsystem list, because it should normally never be reset!
		TheCommandList = MSGNEW("GameEngineSubsystem") CommandList;
		TheCommandList->init();

    	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheCommandList  = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		XferCRC xferCRC;
		xferCRC.open("lightCRC");


		initSubsystem(TheLocalFileSystem, "TheLocalFileSystem", createLocalFileSystem(), nullptr);


    	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheLocalFileSystem  = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


#if defined(GENONLINE)
		// GenOnline @feature arcticdolphin 21/11/2026 Settings load before the archives are mounted because they read data.include and data.exclude, and they need TheGlobalData for the user data path.
		GetOnlineGameHooks()->loadSettings();

#endif
		initSubsystem(TheArchiveFileSystem, "TheArchiveFileSystem", createArchiveFileSystem(), nullptr); // this MUST come after TheLocalFileSystem creation

    	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheArchiveFileSystem  = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		DEBUG_ASSERTCRASH(TheWritableGlobalData,("TheWritableGlobalData expected to be created"));
		initSubsystem(TheWritableGlobalData, "TheWritableGlobalData", TheWritableGlobalData, &xferCRC, "Data\\INI\\Default\\GameData", "Data\\INI\\GameData");
		TheWritableGlobalData->parseCustomDefinition();

#if defined(GENONLINE)
		TheWritableGlobalData->applyGenOnlineClientSettings();
#endif
#if defined(GENONLINE) && !RTS_REMASTER_OFFLINE

		// Init sentry ASAP to catch early crashes
		// 0 Hour Remastered: the offline exe never starts Sentry, so no crash report goes to the Generals Online server.
		GetOnlineGameHooks()->onGlobalDataLoaded();
#endif

	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After  TheWritableGlobalData = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////



	#if defined(RTS_DEBUG)
		// If we're in Debug, load the Debug settings as well.
		ini.loadFileDirectory( "Data\\INI\\GameDataDebug", INI_LOAD_OVERWRITE, nullptr );
	#endif

		// special-case: parse command-line parameters after loading global data
		CommandLine::parseCommandLineForEngineInit();

		TheArchiveFileSystem->loadMods();

		// doesn't require resets so just create a single instance here.
		TheGameLODManager = MSGNEW("GameEngineSubsystem") GameLODManager;
		TheGameLODManager->init();

		// after parsing the command line, we may want to perform dds stuff. Do that here.
		if (TheGlobalData->m_shouldUpdateTGAToDDS) {
			// update any out of date targas here.
			updateTGAtoDDS();
		}

		// read the water settings from INI (must do prior to initing GameClient, apparently)
		ini.loadFileDirectory( "Data\\INI\\Default\\Water", INI_LOAD_OVERWRITE, &xferCRC );
		ini.loadFileDirectory( "Data\\INI\\Water", INI_LOAD_OVERWRITE, &xferCRC );
		ini.loadFileDirectory( "Data\\INI\\Default\\Weather", INI_LOAD_OVERWRITE, &xferCRC );
		ini.loadFileDirectory( "Data\\INI\\Weather", INI_LOAD_OVERWRITE, &xferCRC );



	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After water INI's = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


#ifdef DEBUG_CRC
		initSubsystem(TheDeepCRCSanityCheck, "TheDeepCRCSanityCheck", MSGNEW("GameEngineSubystem") DeepCRCSanityCheck, nullptr);
#endif // DEBUG_CRC
		initSubsystem(TheGameText, "TheGameText", CreateGameTextInterface(), nullptr);
		updateWindowTitle();

	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheGameText = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


#if RETAIL_COMPATIBLE_CRC
		if (xferCRC.getCRC() == 0xA1E7F8E6)
			TheNameKeyGenerator->verifyNameKeyID(1);
#endif

		initSubsystem(TheScienceStore,"TheScienceStore", MSGNEW("GameEngineSubsystem") ScienceStore(), &xferCRC, "Data\\INI\\Default\\Science", "Data\\INI\\Science");
		initSubsystem(TheMultiplayerSettings,"TheMultiplayerSettings", MSGNEW("GameEngineSubsystem") MultiplayerSettings(), &xferCRC, "Data\\INI\\Default\\Multiplayer", "Data\\INI\\Multiplayer");
		initSubsystem(TheTerrainTypes,"TheTerrainTypes", MSGNEW("GameEngineSubsystem") TerrainTypeCollection(), &xferCRC, "Data\\INI\\Default\\Terrain", "Data\\INI\\Terrain");
		initSubsystem(TheTerrainRoads,"TheTerrainRoads", MSGNEW("GameEngineSubsystem") TerrainRoadCollection(), &xferCRC, "Data\\INI\\Default\\Roads", "Data\\INI\\Roads");
		initSubsystem(TheGlobalLanguageData,"TheGlobalLanguageData",MSGNEW("GameEngineSubsystem") GlobalLanguage, nullptr); // must be before the game text
		TheGlobalLanguageData->parseCustomDefinition();
	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheGlobalLanguageData = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////
		initSubsystem(TheAudio,"TheAudio", createAudioManager(TheGlobalData->m_headless), nullptr);

#if RTS_ZEROHOUR && RETAIL_COMPATIBLE_CRC
		TheNameKeyGenerator->syncNameKeyID();
#endif

	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheAudio = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		initSubsystem(TheFunctionLexicon,"TheFunctionLexicon", createFunctionLexicon(), nullptr);
		initSubsystem(TheModuleFactory,"TheModuleFactory", createModuleFactory(), nullptr);
		initSubsystem(TheMessageStream,"TheMessageStream", createMessageStream(), nullptr);
		initSubsystem(TheSidesList,"TheSidesList", MSGNEW("GameEngineSubsystem") SidesList(), nullptr);
		initSubsystem(TheCaveSystem,"TheCaveSystem", MSGNEW("GameEngineSubsystem") CaveSystem(), nullptr);
		initSubsystem(TheRankInfoStore,"TheRankInfoStore", MSGNEW("GameEngineSubsystem") RankInfoStore(), &xferCRC, nullptr, "Data\\INI\\Rank");
		initSubsystem(ThePlayerTemplateStore,"ThePlayerTemplateStore", MSGNEW("GameEngineSubsystem") PlayerTemplateStore(), &xferCRC, "Data\\INI\\Default\\PlayerTemplate", "Data\\INI\\PlayerTemplate");
		initSubsystem(TheParticleSystemManager,"TheParticleSystemManager", createParticleSystemManager(TheGlobalData->m_headless), nullptr);

	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheParticleSystemManager = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		initSubsystem(TheFXListStore,"TheFXListStore", MSGNEW("GameEngineSubsystem") FXListStore(), &xferCRC, "Data\\INI\\Default\\FXList", "Data\\INI\\FXList");
		initSubsystem(TheWeaponStore,"TheWeaponStore", MSGNEW("GameEngineSubsystem") WeaponStore(), &xferCRC, nullptr, "Data\\INI\\Weapon");
		initSubsystem(TheObjectCreationListStore,"TheObjectCreationListStore", MSGNEW("GameEngineSubsystem") ObjectCreationListStore(), &xferCRC, "Data\\INI\\Default\\ObjectCreationList", "Data\\INI\\ObjectCreationList");
		initSubsystem(TheLocomotorStore,"TheLocomotorStore", MSGNEW("GameEngineSubsystem") LocomotorStore(), &xferCRC, nullptr, "Data\\INI\\Locomotor");
		initSubsystem(TheSpecialPowerStore,"TheSpecialPowerStore", MSGNEW("GameEngineSubsystem") SpecialPowerStore(), &xferCRC, "Data\\INI\\Default\\SpecialPower", "Data\\INI\\SpecialPower");
		initSubsystem(TheDamageFXStore,"TheDamageFXStore", MSGNEW("GameEngineSubsystem") DamageFXStore(), &xferCRC, nullptr, "Data\\INI\\DamageFX");
		initSubsystem(TheArmorStore,"TheArmorStore", MSGNEW("GameEngineSubsystem") ArmorStore(), &xferCRC, nullptr, "Data\\INI\\Armor");
		initSubsystem(TheBuildAssistant,"TheBuildAssistant", MSGNEW("GameEngineSubsystem") BuildAssistant, nullptr);


	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheBuildAssistant = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////



		initSubsystem(TheThingFactory,"TheThingFactory", createThingFactory(), &xferCRC, "Data\\INI\\Default\\Object", "Data\\INI\\Object");

	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheThingFactory = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


#if RETAIL_COMPATIBLE_CRC
		if (xferCRC.getCRC() == 0x6209AF6E)
			TheNameKeyGenerator->verifyNameKeyID(2265);
#endif

		initSubsystem(TheUpgradeCenter,"TheUpgradeCenter", MSGNEW("GameEngineSubsystem") UpgradeCenter, &xferCRC, "Data\\INI\\Default\\Upgrade", "Data\\INI\\Upgrade");
		initSubsystem(TheGameClient,"TheGameClient", createGameClient(), nullptr);

#if defined(GENONLINE)
		GetOnlineGameHooks()->onDisplayCreated();

#endif

	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheGameClient = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		initSubsystem(TheAI,"TheAI", MSGNEW("GameEngineSubsystem") AI(), &xferCRC,  "Data\\INI\\Default\\AIData", "Data\\INI\\AIData");
		initSubsystem(TheGameLogic,"TheGameLogic", createGameLogic(), nullptr);
		initSubsystem(TheTeamFactory,"TheTeamFactory", MSGNEW("GameEngineSubsystem") TeamFactory(), nullptr);
		initSubsystem(TheCrateSystem,"TheCrateSystem", MSGNEW("GameEngineSubsystem") CrateSystem(), &xferCRC, "Data\\INI\\Default\\Crate", "Data\\INI\\Crate");
		initSubsystem(ThePlayerList,"ThePlayerList", MSGNEW("GameEngineSubsystem") PlayerList(), nullptr);
		initSubsystem(TheRecorder,"TheRecorder", createRecorder(), nullptr);
		initSubsystem(TheRadar,"TheRadar", createRadar(TheGlobalData->m_headless), nullptr);
		initSubsystem(TheVictoryConditions,"TheVictoryConditions", createVictoryConditions(), nullptr);



	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheVictoryConditions = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		AsciiString fname;
		fname.format("Data\\%s\\CommandMap", GetRegistryLanguage().str());
		initSubsystem(TheMetaMap,"TheMetaMap", MSGNEW("GameEngineSubsystem") MetaMap(), nullptr, fname.str(), "Data\\INI\\CommandMap");

#if defined(RTS_DEBUG)
		ini.loadFileDirectory("Data\\INI\\CommandMapDebug", INI_LOAD_MULTIFILE, nullptr);
#endif

#if defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
		ini.loadFileDirectory("Data\\INI\\CommandMapDemo", INI_LOAD_MULTIFILE, nullptr, INI::LoadFlags_SearchSubDirs); // Added in Zero Hour
#endif

		TheMetaMap->generateMetaMap();
		RemasterKeyBindings_Apply(TheMetaMap);	// Zero Hour Remastered (hotkeys): the player's own keys, UserData\ZHR_KeyBindings.ini
		TheMetaMap->verifyMetaMap();


		initSubsystem(TheActionManager,"TheActionManager", MSGNEW("GameEngineSubsystem") ActionManager(), nullptr);
		initSubsystem(TheGameStateMap,"TheGameStateMap", MSGNEW("GameEngineSubsystem") GameStateMap, nullptr );
		initSubsystem(TheGameState,"TheGameState", MSGNEW("GameEngineSubsystem") GameState, nullptr );

#if defined(GENONLINE)
		// The subsystem list owns this instance for the engine lifetime and Online never replaces it.
		OnlineProviderFactory *resultsFactory = nullptr;
		IOnlineResults *results = CreateOnlineResults(&resultsFactory);
		if (results == nullptr)
			RELEASE_CRASH(("Unable to create the selected online results provider."));
		initSubsystem(TheGameResultsQueue,"TheGameResultsQueue", results, nullptr);
		if (!BindOnlineResultsProvider(resultsFactory))
			RELEASE_CRASH(("Unable to bind the selected online results provider."));
#else
		// Create the interface for sending game results
		initSubsystem(TheGameResultsQueue,"TheGameResultsQueue", GameResultsInterface::createNewGameResultsInterface(), nullptr);
#endif


	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheGameResultsQueue = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		xferCRC.close();
		TheWritableGlobalData->m_iniCRC = xferCRC.getCRC();
		DEBUG_LOG(("INI CRC is 0x%8.8X", TheGlobalData->m_iniCRC));

		TheSubsystemList->postProcessLoadAll();

		TheFramePacer->setFramesPerSecondLimit(TheGlobalData->m_framesPerSecondLimit);

		// 0 Hour Remastered: smooth mode is off unless RemasterSmoothMotion=yes or -smoothMotion.
		// When off, the frame pacer behaves exactly as in Generals Online.
		TheFramePacer->setSmoothMotion(TheGlobalData->m_remasterSmoothMotion, TheGlobalData->m_remasterMaxFPS);
		if (TheGlobalData->m_remasterSmoothMotion)
		{
			DEBUG_LOG(("Zero Hour Remastered smooth mode: on, max render fps %d (0 = uncapped)", TheGlobalData->m_remasterMaxFPS));
		}

		// 0 Hour Remastered (draw track): model animations blended between key frames (drawing only).
		{
			const AsciiString& sw = TheGlobalData->m_remasterSmoothAnimationsSwitch;
			const Bool blend = sw.compareNoCase("on") == 0 ? TRUE : sw.compareNoCase("off") == 0 ? FALSE : TheGlobalData->m_remasterSmoothAnimations != 0;
			WW3D::Set_Raw_Anim_Blend(blend != FALSE);
			DEBUG_LOG(("Zero Hour Remastered draw: smooth wheels %s, smooth animations %s, suspension %.2f",
				RemasterSmoothWheelsActive() ? "on" : "off", blend ? "on" : "off", RemasterSuspensionScale()));
		}

		TheAudio->setOn(TheGlobalData->m_audioOn && TheGlobalData->m_musicOn, AudioAffect_Music);
		TheAudio->setOn(TheGlobalData->m_audioOn && TheGlobalData->m_soundsOn, AudioAffect_Sound);
		TheAudio->setOn(TheGlobalData->m_audioOn && TheGlobalData->m_sounds3DOn, AudioAffect_Sound3D);
		TheAudio->setOn(TheGlobalData->m_audioOn && TheGlobalData->m_speechOn, AudioAffect_Speech);

		// We're not in a network game yet, so set the network singleton to nullptr.
		TheNetwork = nullptr;

		//Create a default ini file for options if it doesn't already exist.
		//OptionPreferences prefs( TRUE );

		// If we turn m_quitting to FALSE here, then we throw away any requests to quit that
		// took place during loading. :-\ - jkmcd
		// If this really needs to take place, please make sure that pressing cancel on the audio
		// load music dialog will still cause the game to quit.
		// m_quitting = FALSE;

		// initialize the MapCache
		RemasterMapPack_Install();	// 0 Hour Remastered: the maps that come with the game, into UserData\Maps
		TheMapCache = MSGNEW("GameEngineSubsystem") MapCache;
		TheMapCache->updateCache();


	#ifdef DUMP_PERF_STATS///////////////////////////////////////////////////////////////////////////
	GetPrecisionTimer(&endTime64);//////////////////////////////////////////////////////////////////
	DEBUG_LOG(("----------------------------------------------------------------------------After TheMapCache->updateCache = %f seconds", ((double)(endTime64-startTime64)/(double)(freq64))));////////////////////////////////////////////////////////////////////////////
  startTime64 = endTime64;//Reset the clock ////////////////////////////////////////////////////////
	#endif/////////////////////////////////////////////////////////////////////////////////////////////


		if (TheGlobalData->m_buildMapCache)
		{
			// just quit, since the map cache has already updated
			//populateMapListbox(nullptr, true, true);
			m_quitting = TRUE;
		}

		// load the initial shell screen
		//TheShell->push( "Menus/MainMenu.wnd" );

		// This allows us to run a map from the command line
		if (TheGlobalData->m_initialFile.isEmpty() == FALSE)
		{
			AsciiString fname = TheGlobalData->m_initialFile;
			fname.toLower();

			if (fname.endsWithNoCase(".map"))
			{
				TheWritableGlobalData->m_shellMapOn = FALSE;
				TheWritableGlobalData->m_playIntro = FALSE;
				TheWritableGlobalData->m_pendingFile = TheGlobalData->m_initialFile;

				// shutdown the top, but do not pop it off the stack
	//			TheShell->hideShell();

				// send a message to the logic for a new game
				GameMessage *msg = TheMessageStream->appendMessage( GameMessage::MSG_NEW_GAME );
				msg->appendIntegerArgument(GAME_SINGLE_PLAYER);
				msg->appendIntegerArgument(DIFFICULTY_NORMAL);
				msg->appendIntegerArgument(0);
				InitRandom(0);
			}
		}

		//
		if (TheMapCache && TheGlobalData->m_shellMapOn)
		{
			if (TheMapCache->findMap(TheGlobalData->m_shellMapName) == nullptr)
			{
				TheWritableGlobalData->m_shellMapOn = FALSE;
			}
		}

	}
	catch (ErrorCode ec)
	{
		if (ec == ERROR_INVALID_D3D)
		{
			RELEASE_CRASHLOCALIZED("ERROR:D3DFailurePrompt", "ERROR:D3DFailureMessage");
		}
	}
	catch (INIException e)
	{
		if (e.mFailureMessage)
			RELEASE_CRASH((e.mFailureMessage));
		else
			RELEASE_CRASH(("Uncaught Exception during initialization."));

	}
	catch (...)
	{
#if defined(GENONLINE)
		const std::string reason = "Uncaught Exception during initialization: " + DescribeCurrentException();
		RELEASE_CRASH((reason.c_str()));
#else
		RELEASE_CRASH(("Uncaught Exception during initialization."));
#endif
	}

	resetSubsystems();

	HideControlBar();
#if defined(GENONLINE) && !RTS_REMASTER_OFFLINE
	// 0 Hour Remastered (offline build): no Discord rich presence and no online plugin (anticheat) load.
	GetOnlineGameHooks()->onEngineInitialized();
#endif
}

/** -----------------------------------------------------------------------------------------------
	* Reset all necessary parts of the game engine to be ready to accept new game data
	*/
void GameEngine::reset()
{

	WindowLayout *background = TheWindowManager->winCreateLayout("Menus/BlankWindow.wnd");
	DEBUG_ASSERTCRASH(background,("We Couldn't Load Menus/BlankWindow.wnd"));
	background->hide(FALSE);
	background->bringForward();
	background->getFirstWindow()->winClearStatus(WIN_STATUS_IMAGE);
	Bool deleteNetwork = false;
	if (TheGameLogic->isInMultiplayerGame())
		deleteNetwork = true;

	resetSubsystems();

	if (deleteNetwork)
	{
		DEBUG_ASSERTCRASH(TheNetwork, ("Deleting null TheNetwork!"));
		delete TheNetwork;
		TheNetwork = nullptr;
	}
	if(background)
	{
		background->destroyWindows();
		deleteInstance(background);
		background = nullptr;
	}
}

/// -----------------------------------------------------------------------------------------------
void GameEngine::resetSubsystems()
{
#if defined(GENONLINE)
	// 0 Hour Remastered: the model loader keeps pointers to things a map.ini made, which the resets below delete.
	GenOnlineAssetWarmer::reset();
#endif
	// TheSuperHackers @fix xezon 09/06/2025 Reset GameLogic first to purge all world objects early.
	// This avoids potentially catastrophic issues when objects and subsystems have cross dependencies.
	TheGameLogic->reset();

	TheSubsystemList->resetAll();
}

/// -----------------------------------------------------------------------------------------------
Bool GameEngine::canUpdateGameLogic(UnsignedInt logicTimeQueryFlags)
{
	// This updates the paused game status of the game logic.
	TheGameLogic->preUpdate();

	TheFramePacer->setTimeFrozen(isTimeFrozen());
	TheFramePacer->setGameHalted(isGameHalted());

	if (TheNetwork != nullptr)
	{
		return canUpdateNetworkGameLogic();
	}
	else
	{
		return canUpdateRegularGameLogic(logicTimeQueryFlags);
	}
}

/// -----------------------------------------------------------------------------------------------
Bool GameEngine::canUpdateNetworkGameLogic()
{
	DEBUG_ASSERTCRASH(TheNetwork != nullptr, ("TheNetwork is null"));

	if (TheNetwork->isFrameDataReady())
	{
		// Important: The Network is definitely no longer stalling.
		TheFramePacer->setGameHalted(false);

		return true;
	}

	return false;
}

static void writeRemasterFrameLog();
static void remasterBenchmarkStep();

/// 0 Hour Remastered built-in benchmark: a line the frame log writes once, as "# benchmark <text> <frameTimesWritten> <logicFrame>
/// <seconds>", after the frame time of the current update (so the frames after a "start" line are the measured ones).
static const char* s_remasterFrameLogNote = nullptr;
static UnsignedInt s_remasterFrameLogNoteFrame = 0;	// the logic frame at the mark (the end mark is taken before the game data is cleared)

/// 0 Hour Remastered testing aid: where -remasterPauseAtFrame points the camera. The map centre, or -remasterPauseCamera
/// "x,y,height" / "startN,height[,dx,dy]" (the start waypoint, moved by dx, dy world units). Reads the terrain logic only.
static void remasterPauseCentre(Coord3D& centre, Real& height)
{
	Region3D extent;
	TheTerrainLogic->getExtent(&extent);
	centre.x = (extent.lo.x + extent.hi.x) * 0.5f;
	centre.y = (extent.lo.y + extent.hi.y) * 0.5f;
	centre.z = 0.0f;
	height = 0.0f;
	const char* spec = TheGlobalData->m_remasterPauseCamera.str();
	if (spec != nullptr && *spec != '\0')
	{
		Int start = 0;
		Real x = 0.0f, y = 0.0f;
		if (sscanf(spec, "start%d,%f,%f,%f", &start, &height, &x, &y) >= 1)
		{
			AsciiString name;
			name.format("Player_%d_Start", start);
			if (Waypoint* way = TheTerrainLogic->getWaypointByName(name))
			{
				centre.x = way->getLocation()->x + x;
				centre.y = way->getLocation()->y + y;
			}
		}
		else if (sscanf(spec, "%f,%f,%f", &x, &y, &height) >= 2)
		{
			centre.x = x;
			centre.y = y;
		}
	}
}

// 0 Hour Remastered testing aid (M10b, G46): with -remasterFrameLog and -d3d11Profile, the time of the client update
// (render and present) and of the logic step of every frame, written next to the frame times as <log>.parts. Timing only.
extern Bool remasterStartCampaignMission(const char* campaign, Int number);	// MainMenu.cpp (-remasterStartMission)
extern Bool remasterStartChallenge(Int general);	// ChallengeMenu.cpp (-remasterStartChallenge)
AsciiString TheRemasterSoloCrcLog;	///< -remasterSoloCrcLog <file>,<frames> (CommandLine.cpp; testing aid, default off)
Int TheRemasterStartChallenge = -1;	///< -remasterStartChallenge <n> (CommandLine.cpp; testing aid, default -1 = off)

/// 0 Hour Remastered testing aid (-remasterCaptureList): the multi-view capture's step, called once per update at the place where
/// -remasterPauseAtFrame pauses (after the logic step), so a list's pause happens at exactly the same point. Set by the device
/// side (W3DRemasterCaptureList.cpp) when its file is linked; null otherwise. Client only.
void (*TheRemasterCaptureListHook)() = nullptr;

static Bool s_remasterFramePartsChecked = FALSE;
static Bool s_remasterFrameParts = FALSE;
static LONGLONG s_remasterClientTicks = 0;
static LONGLONG s_remasterLogicTicks = 0;
/// 0 Hour Remastered (stutter fix, 2026-12-19): the clock time spent in game-logic steps (the main step and the catch-up steps)
/// since the renderer last took it. RemasterAutoTrim leaves it out of a drawn frame's length (trimming the picture cannot
/// shorten a logic step, so a long AI step must not take the clouds, shadows and render scale away) and the long-frame
/// log reports it. Reads the clock only; nothing the logic reads.
LONGLONG TheRemasterLogicTicksSinceDraw = 0;

static Bool remasterFramePartsOn()
{
	if (!s_remasterFramePartsChecked)
	{
		s_remasterFramePartsChecked = TRUE;
		s_remasterFrameParts = !TheGlobalData->m_remasterFrameLogFile.isEmpty() && !TheGlobalData->m_remasterD3D11ProfileFile.isEmpty();
	}
	return s_remasterFrameParts;
}

/// -----------------------------------------------------------------------------------------------
Bool GameEngine::canUpdateRegularGameLogic(UnsignedInt logicTimeQueryFlags)
{
	const Int logicTimeScaleFps = TheFramePacer->getActualLogicTimeScaleFps(logicTimeQueryFlags);

	if (logicTimeScaleFps <= 0)
	{
		return false;
	}

	const Int maxRenderFps = TheFramePacer->getActualFramesPerSecondLimit();

#if defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
	const Bool useFastMode = TheGlobalData->m_TiVOFastMode;
#else	//always allow this cheat key if we're in a replay game.
	const Bool useFastMode = TheGlobalData->m_TiVOFastMode && TheGameLogic->isInReplayGame();
#endif

#if defined(GENONLINE)
	// GenOnline @bugfix arcticdolphin 21/11/2026 A logic rate at or above the render limit stays in lock step, so every drawn frame steps the logic once and
	// the draw modules and particles keep an even rhythm. The time a drawn frame takes beyond its logic frame adds up and the catch-up loop spends it.
	// GenOnline @bugfix arcticdolphin 19/12/2026 The remainder under a whole logic frame is kept, so the logic keeps real time at any render limit.
	const Int catchUpFrames = getCatchUpFrames();
#endif
	if (useFastMode || logicTimeScaleFps >= maxRenderFps)
	{
#if defined(GENONLINE)
		if (catchUpFrames > 1 && logicTimeScaleFps < (Int)RenderFpsPreset::UncappedFpsValue)
		{
			const Real targetFrameTime = 1.0f / logicTimeScaleFps;
			m_logicTimeAccumulator = getLockStepLogicBacklog(m_logicTimeAccumulator, TheFramePacer->getUpdateTime(), targetFrameTime, catchUpFrames);
		}
#endif
		// Logic time scale is uncapped or larger equal Render FPS. Update straight away.
		return true;
	}
	else
	{
		// TheSuperHackers @tweak xezon 06/08/2025
		// The logic time step is now decoupled from the render update.
		const Real targetFrameTime = 1.0f / logicTimeScaleFps;
		// 0 Hour Remastered testing aid (F9, -remasterRenderClock <fps>): exactly 1/fps per render update instead of the measured
		// time, so frame k after a logic step is always the same state at the same phase. Without the switch nothing changes.
		const Real updateTime = TheGlobalData->m_remasterRenderClock > 0 ? 1.0f / (Real)TheGlobalData->m_remasterRenderClock : TheFramePacer->getUpdateTime();
#if defined(GENONLINE)
		// one drawn frame credits up to the catch-up frames of the quality level and the catch-up loop spends the rest
		// the bound only holds a backlog the loop could not spend and never applies at 1
		const Real maxCredit = targetFrameTime * catchUpFrames;
		m_logicTimeAccumulator = std::min(m_logicTimeAccumulator + std::min(updateTime, maxCredit), maxCredit + targetFrameTime);
#else
		m_logicTimeAccumulator += std::min(targetFrameTime, updateTime);
#endif

		if (m_logicTimeAccumulator >= targetFrameTime)
		{
			m_logicTimeAccumulator -= targetFrameTime;
			return true;
		}
	}

	return false;
}

#if defined(GENONLINE)
/// -----------------------------------------------------------------------------------------------
Bool GameEngine::canUpdateGameLogicFromBacklog()
{
	// GenOnline @bugfix arcticdolphin 21/11/2026 The logic already stepped in this drawn frame and preUpdate clears hasUpdated, which the W3D sync and the frame pacer read, so preUpdate only runs before a frame that is due.
	TheFramePacer->setTimeFrozen(isTimeFrozen());
	TheFramePacer->setGameHalted(isGameHalted());
	Bool due = FALSE;
	if (TheNetwork != nullptr)
	{
		due = canUpdateNetworkGameLogic();
	}
	else
	{
		// offline: spend time the drawn frame already credited, never credit it again
		const Int logicTimeScaleFps = TheFramePacer->getActualLogicTimeScaleFps(FramePacer::IgnoreFrozenTime);
		if (logicTimeScaleFps > 0 && logicTimeScaleFps < (Int)RenderFpsPreset::UncappedFpsValue)
		{
			const Real targetFrameTime = 1.0f / logicTimeScaleFps;
			if (m_logicTimeAccumulator >= targetFrameTime)
			{
				m_logicTimeAccumulator -= targetFrameTime;
				due = TRUE;
			}
		}
	}
	if (!due)
	{
		return false;
	}
	TheGameLogic->preUpdate();
	return !isGameHalted();
}

/// -----------------------------------------------------------------------------------------------
Int GameEngine::getCatchUpFrames() const
{
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || TheGameLogic->isInShellGame() || TheGameLogic->isInReplayGame())
	{
		return 1;
	}
	return AdaptiveQuality::get().catchUpFrames();
}

#endif
/// -----------------------------------------------------------------------------------------------
DECLARE_PERF_TIMER(GameEngine_update)

/** -----------------------------------------------------------------------------------------------
 * Update the game engine by updating the GameClient and GameLogic singletons.
 */
void GameEngine::update()
{
	// 0 Hour Remastered (x64 chunk 2): -simMathCrcReport writes its report on the first update, then quits.
	if (SimulationMathCrc::runRequestedReport())
	{
		setQuitting(TRUE);
	}

	USE_PERF_TIMER(GameEngine_update)
	{
#if defined(GENONLINE)
		// keeps the stats readers feed up so a reader can connect from the shell
		LocalApiReadersStart();
		LocalApiLiveTick();
		// GenOnline @feature arcticdolphin 13/12/2026 The log holds the memory use over time, which a crash from a full address space leaves no other trace of
		GenOnlineMemoryLogTick();

#endif
		{
			// VERIFY CRC needs to be in this code block.  Please to not pull TheGameLogic->update() inside this block.
			VERIFY_CRC

#if defined(GENONLINE)
			// GENONLINE_NOTE: Lock the shellmap to 30fps until its issues are fixed
			Int matchFpsLimit = 0;
			if (GetOnlineGameHooks()->getMatchFrameRateLimit(matchFpsLimit) && TheGameLogic->isInGame() && !TheShell->isShellActive())
			{
				// GenOnline @bugfix arcticdolphin 27/11/2026 The online limit applies only during the match and offline games keep the render limit of the player.
				TheFramePacer->setMatchFramesPerSecondLimit(matchFpsLimit);
			}
			else
			{
				TheFramePacer->endMatchFramesPerSecondLimit();
			}
#endif
#if defined(GENONLINE)
			
				TheRadar->UPDATE();
#else
			TheRadar->UPDATE();
#endif

			/// @todo Move audio init, update, etc, into GameClient update

			TheAudio->UPDATE();
#if !defined(GENONLINE)
			TheGameClient->UPDATE();
			TheMessageStream->propagateMessages();

			if (TheNetwork != nullptr)
#endif
			{
#if defined(GENONLINE)
				const long long aqClientStart = AdaptiveQuality::now();
				if (remasterFramePartsOn())
				{
					LARGE_INTEGER a, b;
					QueryPerformanceCounter(&a);
					TheGameClient->UPDATE();
					QueryPerformanceCounter(&b);
					s_remasterClientTicks = b.QuadPart - a.QuadPart;
				}
				else
				{
					TheGameClient->UPDATE();
				}
				TheFramePacer->setCaughtUpLogicFrames(0);
				AdaptiveQuality::get().addOwn(AdaptiveQuality::now() - aqClientStart);
#else
				TheNetwork->UPDATE();
#endif
			}
#if defined(GENONLINE)
			LocalApiLiveCamera();
			TheMessageStream->propagateMessages();

            if (TheNetwork != nullptr)
            {
                TheNetwork->UPDATE();
            }

			GetOnlineGameHooks()->onEngineUpdate();
			// GenOnline @performance arcticdolphin 17/12/2026 Models load between logic frames, so the first object of a type does not stall the logic frame.
			GenOnlineAssetWarmer::update();
#endif
		}
#if defined(GENONLINE)

#endif
#if defined(GENONLINE)
		if (TheNetwork != nullptr && TheNetwork->isGameExitPending()) {
			// Teardown can delete Network and must not run another gameplay update.
			TheGameLogic->processPendingGameExit();
			return;
		}
#endif

		// 0 Hour Remastered testing aid (-remasterFastForwardTo <N>, M10b): in a replay, use the replay's own fast mode (the F
		// key: the logic runs as fast as the PC allows, the display draws every 30th frame) until logic frame N, then turn it
		// off once, so late-game frame rates can be measured without waiting for the whole replay. The fast mode is the
		// game's own feature; it changes how often the logic is stepped, never what a step does (the replay's CRCs check it).
		if (TheGlobalData->m_remasterFastForwardTo != 0 && TheGameLogic->isInReplayGame() && TheGameLogic->isInGame())
		{
			static Bool s_fastForwardDone = FALSE;
			if (!s_fastForwardDone)
			{
				if (TheGameLogic->getFrame() >= TheGlobalData->m_remasterFastForwardTo)
				{
					s_fastForwardDone = TRUE;
					TheWritableGlobalData->m_TiVOFastMode = FALSE;
				}
				else
				{
					TheWritableGlobalData->m_TiVOFastMode = TRUE;
				}
			}
		}

		// 0 Hour Remastered replay controls (RemasterReplayControls): pause, speed and seek of a watched replay. Client only;
		// changes when the logic is stepped, never what a step does. Nothing without the switch.
		RemasterReplayControls::update();

		// TheSuperHackers @info Ignores frozen time because the script engine needs updating in the logic update regardless.
		const Bool canUpdateLogic = canUpdateGameLogic(FramePacer::IgnoreFrozenTime);
		s_remasterLogicTicks = 0;
		LARGE_INTEGER remasterLogicStart = {};
		if (canUpdateLogic)
		{
			QueryPerformanceCounter(&remasterLogicStart);
#if defined(GENONLINE)
			const long long aqLogicStart = AdaptiveQuality::now();
#endif
			if (remasterFramePartsOn())
			{
				LARGE_INTEGER a, b;
				QueryPerformanceCounter(&a);
				FpTripwire::beforeLogicUpdate();
				TheGameLogic->UPDATE();
				FpTripwire::afterLogicUpdate(TheGameLogic->getFrame());
				QueryPerformanceCounter(&b);
				s_remasterLogicTicks = b.QuadPart - a.QuadPart;
			}
			else
			{
				FpTripwire::beforeLogicUpdate();
				TheGameLogic->UPDATE();
				FpTripwire::afterLogicUpdate(TheGameLogic->getFrame());
			}

			if (!TheFramePacer->isTimeFrozen())
			{
				TheGameClient->step();
			}
#if defined(GENONLINE)

			const long long aqCatchUpStart = AdaptiveQuality::now();
			Int caughtUp = 0;
			const Int catchUpFrames = getCatchUpFrames();
			static LARGE_INTEGER s_catchUpFrequency = {};
			if (s_catchUpFrequency.QuadPart == 0)
			{
				QueryPerformanceFrequency(&s_catchUpFrequency);
			}
			for (Int i = 1; i < catchUpFrames; ++i)
			{
				// frame 1 runs from the main step, whose frame tick lets the network leave pregame
				if (TheGameLogic->getFrame() <= 1)
				{
					break;
				}
				// later catch-up frames only run while the logic of this drawn frame has time left, so a slow machine still draws
				if (i >= 2)
				{
					const double logicMs = (double)(AdaptiveQuality::now() - aqLogicStart) * 1000.0 / (double)s_catchUpFrequency.QuadPart;
					if (logicMs >= AdaptiveQuality::get().catchUpBudgetMs())
					{
						break;
					}
				}
				// hands on what the last logic frame queued (its CRC), so it reaches the same frame as without catch-up
				TheMessageStream->propagateMessages();
				if (TheNetwork != nullptr)
				{
					TheNetwork->UPDATE();
					if (TheNetwork->isGameExitPending())
					{
						TheGameLogic->processPendingGameExit();
						return;
					}
				}
				if (!canUpdateGameLogicFromBacklog())
				{
					break;
				}
				// 0 Hour Remastered: the FP tripwire checks every logic step, catch-up steps included (diagnostics only).
				FpTripwire::beforeLogicUpdate();
				TheGameLogic->UPDATE();
				FpTripwire::afterLogicUpdate(TheGameLogic->getFrame());
				if (!TheFramePacer->isTimeFrozen())
				{
					TheGameClient->step();
				}
				++caughtUp;
			}
			AdaptiveQuality::get().addLogic(aqCatchUpStart - aqLogicStart);
			AdaptiveQuality::get().addCatchUp(AdaptiveQuality::now() - aqCatchUpStart, caughtUp);
			TheFramePacer->setCaughtUpLogicFrames(caughtUp);
			{
				LARGE_INTEGER remasterLogicEnd;
				QueryPerformanceCounter(&remasterLogicEnd);
				TheRemasterLogicTicksSinceDraw += remasterLogicEnd.QuadPart - remasterLogicStart.QuadPart;
			}
		}
		else if (TheNetwork != nullptr && TheNetwork->isStalling())
		{
			AdaptiveQuality::get().noteNetworkWait();
#endif
		}

		// 0 Hour Remastered smooth mode: compute how far the next draw is between the previous and the
		// current logic frame. Nothing here feeds back into the logic.
		if (TheFramePacer->isSmoothMotion())
		{
			TheFramePacer->setLogicTicked(canUpdateLogic);
			updateSmoothLogicFramePhase();
		}

		// 0 Hour Remastered testing aid (-remasterSettleCamera, M10c): the camera's zoom and ground pivot settle in steps of
		// CameraAdjustSpeed times the frame-time ratio and stop within a threshold (W3DView::zoomCameraToDesiredHeight and
		// movePivotToGround), so an unpaused view comes to rest at a position that depends on the frame times, and two runs
		// or renderers differ by a fraction of a pixel everywhere. A factor >= 1 makes every step complete, as
		// -remasterPauseCamera does at the pause. Only the camera moves (no logic reads it); without the switch nothing changes.
		if (TheGlobalData->m_remasterSettleCamera && TheGlobalData->m_cameraAdjustSpeed != 1000.0f)
			TheWritableGlobalData->m_cameraAdjustSpeed = 1000.0f;

		// 0 Hour Remastered testing aid (-remasterPauseAtFrame <N>): pause once at logic frame N and centre
		// the camera on the map, so that screenshots of two builds show the same simulation state and view.
		if (TheGlobalData->m_remasterPauseAtFrame != 0)
		{
			// -remasterPauseSmudge (M9): 30 logic frames before the pause, a heat-haze emitter (the microwave tank's
			// MicrowaveEmitter, whose particles are drawn by W3DSmudgeManager from a copy of the back buffer) is started where
			// the paused camera will look. Its system and particle lifetimes are made endless, so it is still on screen at the
			// capture. Client only: particle systems are client objects and the logic never reads them.
			static Bool s_smudgeStarted = FALSE;
			if (TheGlobalData->m_remasterPauseSmudge && !s_smudgeStarted && TheGameLogic->isInGame() && TheParticleSystemManager != nullptr
				&& TheTerrainLogic != nullptr && TheGameLogic->getFrame() + 30 >= TheGlobalData->m_remasterPauseAtFrame)
			{
				s_smudgeStarted = TRUE;
				Coord3D centre;
				Real height;
				remasterPauseCentre(centre, height);
				if (const ParticleSystemTemplate* tmpl = TheParticleSystemManager->findTemplate("MicrowaveEmitter"))
				{
					if (ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(tmpl))
					{
						centre.z = TheTerrainLogic->getGroundHeight(centre.x, centre.y) + 10.0f;
						sys->setPosition(&centre);
						sys->setSystemLifetime(1000000);	// frames; 0 would stop a system whose template has a lifetime
						sys->setLifetimeRange(100000.0f, 100000.0f);
					}
				}
			}
			static Bool s_pausedAtFrame = FALSE;
			if (!s_pausedAtFrame && TheGameLogic->isInGame() && TheGameLogic->getFrame() >= TheGlobalData->m_remasterPauseAtFrame)
			{
				s_pausedAtFrame = TRUE;
				TheGameLogic->setGamePaused(TRUE);
				if (TheTacticalView != nullptr && TheTerrainLogic != nullptr)
				{
					Coord3D centre;
					Real height;
					remasterPauseCentre(centre, height);
					// With -remasterPauseCamera: the view settles towards the desired zoom and moves its pivot to the ground
					// in steps of CameraAdjustSpeed times the frame-time ratio, and stops within a threshold, so the settled
					// camera depended on the frame times and two runs differed by a fraction of a pixel everywhere. A factor
					// >= 1 makes every step complete, so the settled view is the same in every run. Testing aid only (the
					// game stays paused); without the switch nothing changes.
					const char* spec = TheGlobalData->m_remasterPauseCamera.str();
					if (spec != nullptr && *spec != '\0')
						TheWritableGlobalData->m_cameraAdjustSpeed = 1000.0f;
					TheTacticalView->lookAt(&centre);
					if (height > 0.0f)
						TheTacticalView->setHeightAboveGround(height);
				}
				// -remasterViewFilter bw|red|green (M9): turn that screen filter on, as the script action / demo keys do. The filters
				// render the scene into a texture and exist only with AntiAliasing = 0. Client only; the logic is paused.
				const char* filter = TheGlobalData->m_remasterViewFilter.str();
				if (TheTacticalView != nullptr && filter != nullptr && *filter != '\0')
				{
					FilterModes mode = FM_NULL_MODE;
					if (stricmp(filter, "bw") == 0)
						mode = FM_VIEW_BW_BLACK_AND_WHITE;
					else if (stricmp(filter, "red") == 0)
						mode = FM_VIEW_BW_RED_AND_WHITE;
					else if (stricmp(filter, "green") == 0)
						mode = FM_VIEW_BW_GREEN_AND_WHITE;
					if (mode != FM_NULL_MODE)
					{
						TheTacticalView->setViewFilterMode(mode);
						TheTacticalView->setViewFilter(FT_VIEW_BW_FILTER);
						TheTacticalView->setFadeParameters(30, 1);
					}
				}
			}
		}

		// 0 Hour Remastered testing aid (-remasterPauseSelect <n>, W5/F5 chunk 5): 10 updates after the -remasterPauseAtFrame pause (the
		// paused camera has been drawn by then), select up to n units on screen through InGameUI (the client's selection: health bars;
		// no message reaches the logic, which is paused), so the shadow captures can show that bars stay unshadowed.
		if (TheGlobalData->m_remasterPauseSelect > 0 && TheGlobalData->m_remasterPauseAtFrame != 0 && TheGameLogic->isInGame()
			&& TheGameLogic->getFrame() >= TheGlobalData->m_remasterPauseAtFrame && TheInGameUI != nullptr && TheTacticalView != nullptr
			&& TheGameClient != nullptr)
		{
			static Int s_selectUpdates = 0;
			if (s_selectUpdates < 10 && ++s_selectUpdates == 10)
			{
				Int left = TheGlobalData->m_remasterPauseSelect;
				for (Drawable* draw = TheGameClient->firstDrawable(); draw != nullptr && left > 0; draw = draw->getNextDrawable())
				{
					const Object* obj = draw->getObject();
					if (obj == nullptr || obj->isEffectivelyDead() || !obj->isSelectable() || obj->isKindOf(KINDOF_STRUCTURE))
						continue;
					ICoord2D screen;
					if (!TheTacticalView->worldToScreen(draw->getPosition(), &screen))
						continue;
					TheInGameUI->selectDrawable(draw);
					--left;
				}
			}
		}

		// 0 Hour Remastered testing aid (-remasterCaptureList <file>): pauses at each listed frame, moves the camera between the
		// listed views and resumes, at the same point of the update as the -remasterPauseAtFrame pause above. Without the switch
		// nothing happens.
		if (TheRemasterCaptureListHook != nullptr && TheGlobalData->m_remasterCaptureList.isNotEmpty())
			TheRemasterCaptureListHook();

		// 0 Hour Remastered testing aid (-remasterStartMission <campaign>,<n>, M10c): once the main menu is up and idle (from 120
		// updates on, tried every update), start mission n (1 = the first) of that campaign at Normal difficulty through the main menu's own path (as
		// choosing a campaign and a difficulty does: the fade, the loading screen with the mission's briefing movie, then the
		// mission), so campaign missions after the first can be traced; the release menus start only mission 1. Client only;
		// without the switch nothing happens.
		if (TheGlobalData->m_remasterStartMission.isNotEmpty())
		{
			static Bool s_missionStarted = FALSE;
			static Int s_shellUpdates = 0;
			if (!s_missionStarted && TheShell != nullptr && TheShell->isShellActive() && !TheGameLogic->isInGame() && ++s_shellUpdates >= 120)
			{
				char campaign[64] = {};
				Int number = 1;
				sscanf(TheGlobalData->m_remasterStartMission.str(), "%63[^,],%d", campaign, &number);
				// tried every update until the menu takes it (it refuses while its intro runs); given up after a minute
				if (remasterStartCampaignMission(campaign, number) || s_shellUpdates > 3600)
					s_missionStarted = TRUE;
			}
		}

		// 0 Hour Remastered testing aid (-remasterStartChallenge <n>): as -remasterStartMission, for the Generals Challenge.
		if (TheRemasterStartChallenge >= 0)
		{
			static Bool s_challengeStarted = FALSE;
			static Int s_challengeShellUpdates = 0;
			if (!s_challengeStarted && TheShell != nullptr && TheShell->isShellActive() && !TheGameLogic->isInGame() && ++s_challengeShellUpdates >= 120)
			{
				if (remasterStartChallenge(TheRemasterStartChallenge) || s_challengeShellUpdates > 3600)
					s_challengeStarted = TRUE;
			}
		}

		// 0 Hour Remastered testing aid (-remasterSoloCrcLog <file>,<frames>): the CRC the engine computed itself (every 100
		// frames in a single player game, GameLogic::update) is read after that frame's update, so the line for frame N holds
		// the CRC of frame N whatever the client's update rate. Read only.
		if (TheRemasterSoloCrcLog.isNotEmpty() && TheGameLogic->isInGame() && !TheGameLogic->isInShellGame())
		{
			static FILE *s_soloCrcFile = nullptr;
			static UnsignedInt s_soloCrcNext = 101;
			static UnsignedInt s_soloCrcQuit = 0;
			static Bool s_soloCrcDone = FALSE;
			if (!s_soloCrcDone)
			{
				if (s_soloCrcFile == nullptr)
				{
					char path[_MAX_PATH] = {};
					Int frames = 0;
					sscanf(TheRemasterSoloCrcLog.str(), "%259[^,],%d", path, &frames);
					s_soloCrcQuit = frames > 0 ? (UnsignedInt)frames : 0;
					s_soloCrcFile = fopen(path, "w");
					if (s_soloCrcFile != nullptr)
						fprintf(s_soloCrcFile, "# Zero Hour Remastered solo CRC log\nmap=%s\nmode=%d\n", TheGlobalData->m_mapName.str(), (Int)TheGameLogic->getGameMode());
				}
				const UnsignedInt frame = TheGameLogic->getFrame();
				while (s_soloCrcFile != nullptr && frame >= s_soloCrcNext)
				{
					fprintf(s_soloCrcFile, "F=%06u crc=%08X\n", s_soloCrcNext - 1, TheGameLogic->getCRC(CRC_CACHED));
					s_soloCrcNext += 100;
					if (frame >= s_soloCrcNext)
						fprintf(s_soloCrcFile, "# frames skipped before %u\n", s_soloCrcNext - 1);
				}
				if (s_soloCrcQuit != 0 && frame >= s_soloCrcQuit)
				{
					if (s_soloCrcFile != nullptr)
					{
						fprintf(s_soloCrcFile, "END frame=%u\n", frame);
						fclose(s_soloCrcFile);
						s_soloCrcFile = nullptr;
					}
					s_soloCrcDone = TRUE;
					TheGameEngine->setQuitting(TRUE);
				}
				else if (s_soloCrcFile != nullptr)
					fflush(s_soloCrcFile);
			}
		}

		// 0 Hour Remastered built-in benchmark (-remasterBenchmark <seconds>): camera path, start / end marks, then quit.
		if (TheGlobalData->m_remasterBenchmarkSeconds > 0)
			remasterBenchmarkStep();

		if (TheGlobalData->m_remasterFrameLogFile.isNotEmpty())
		{
			writeRemasterFrameLog();
		}
	}
}

/// -----------------------------------------------------------------------------------------------
/// 0 Hour Remastered built-in benchmark (the launcher's "Run benchmark"; -remasterBenchmark <seconds>, -remasterBenchmarkCamera).
/// In a replay, once it is in game and out of the fast mode (-remasterFastForwardTo), the camera rests on the first point for
/// 2 seconds (the first frames after the fast mode are not typical), then glides through the points (Catmull-Rom curve, the
/// points passed at even times, by the wall clock so the path is the same at any frame rate) while the frames are measured;
/// the frame log gets "# benchmark start" and "# benchmark end" lines; then the game quits as the original game's own
/// benchmark timer did. Only the camera (a client object the logic never reads) moves; the replay plays as it always does.
static void remasterBenchmarkStep()
{
	enum { MAX_POINTS = 32 };
	static Int s_state = 0;	// 0 waiting for the replay, 1 settling, 2 measuring, 3 done
	static LARGE_INTEGER s_freq, s_t0;
	static Int s_count = -1;
	static Real s_pts[MAX_POINTS][4];

	if (s_state == 3)
		return;
	if (s_count < 0)
	{
		s_count = 0;
		const char* spec = TheGlobalData->m_remasterBenchmarkCamera.str();
		while (spec != nullptr && *spec != '\0' && s_count < MAX_POINTS)
		{
			Real x = 0.0f, y = 0.0f, h = 0.0f, a = 0.0f;
			const Int n = sscanf(spec, "%f,%f,%f,%f", &x, &y, &h, &a);
			if (n >= 2)
			{
				s_pts[s_count][0] = x;
				s_pts[s_count][1] = y;
				s_pts[s_count][2] = n >= 3 ? h : 0.0f;
				s_pts[s_count][3] = n >= 4 ? a : 0.0f;
				++s_count;
			}
			spec = strchr(spec, ';');
			if (spec != nullptr)
				++spec;
		}
		QueryPerformanceFrequency(&s_freq);
	}

	const Bool inReplay = TheGameLogic->isInGame() && TheGameLogic->isInReplayGame();
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	if (s_state == 0)
	{
		if (!inReplay || TheGlobalData->m_TiVOFastMode || TheGameLogic->getFrame() < TheGlobalData->m_remasterFastForwardTo)
			return;
		s_state = 1;
		s_t0 = now;
		// complete camera steps, as -remasterPauseCamera does: the view is where the path says in every frame
		TheWritableGlobalData->m_cameraAdjustSpeed = 1000.0f;
	}
	Real t = (Real)((double)(now.QuadPart - s_t0.QuadPart) / (double)s_freq.QuadPart);
	if (s_state == 1 && t >= 2.0f)
	{
		s_state = 2;
		s_t0 = now;
		t = 0.0f;
		s_remasterFrameLogNote = "start";
		s_remasterFrameLogNoteFrame = TheGameLogic->getFrame();
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBenchmark: start at logic frame %u, %d seconds, %d camera points", TheGameLogic->getFrame(),
			TheGlobalData->m_remasterBenchmarkSeconds, s_count);
	}
	else if (s_state == 1)
	{
		t = 0.0f;
	}
	const Real total = (Real)TheGlobalData->m_remasterBenchmarkSeconds;
	if (s_state == 2 && (t >= total || !inReplay))
	{
		s_state = 3;
		s_remasterFrameLogNote = inReplay ? "end" : "end-replay-over";
		s_remasterFrameLogNoteFrame = TheGameLogic->getFrame();
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBenchmark: end at logic frame %u after %.1f s", TheGameLogic->getFrame(), (double)t);
		if (TheGameLogic->isInGame())
		{
			if (TheRecorder->getMode() == RECORDERMODETYPE_RECORD)
				TheRecorder->stopRecording();
			TheGameLogic->clearGameData();
		}
		TheGameEngine->setQuitting(TRUE);
		return;
	}

	if (s_count == 0 || TheTacticalView == nullptr)
		return;
	// where on the path: segment i, fraction f (Catmull-Rom through the points, ends held)
	Real pos = s_count > 1 ? (t / total) * (Real)(s_count - 1) : 0.0f;
	if (pos < 0.0f)
		pos = 0.0f;
	if (pos > (Real)(s_count - 1))
		pos = (Real)(s_count - 1);
	Int i = (Int)pos;
	if (i > s_count - 2)
		i = s_count > 1 ? s_count - 2 : 0;
	const Real f = s_count > 1 ? pos - (Real)i : 0.0f;
	const Int i0 = i > 0 ? i - 1 : 0, i1 = i, i2 = s_count > 1 ? i + 1 : 0, i3 = (i + 2 < s_count) ? i + 2 : (s_count - 1);
	Real v[4];
	for (Int k = 0; k < 4; ++k)
	{
		const Real p0 = s_pts[i0][k], p1 = s_pts[i1][k], p2 = s_pts[i2][k], p3 = s_pts[i3][k];
		v[k] = 0.5f * ((2.0f * p1) + (-p0 + p2) * f + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * f * f + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * f * f * f);
	}
	Coord3D centre;
	centre.x = v[0];
	centre.y = v[1];
	centre.z = 0.0f;
	TheTacticalView->lookAt(&centre);
	if (v[2] > 0.0f)
		TheTacticalView->setHeightAboveGround(v[2]);
	TheTacticalView->setAngle(v[3] * 0.0174532925f);
}

/// -----------------------------------------------------------------------------------------------
/// 0 Hour Remastered testing aid (-remasterFrameLog <file>): once per wall-clock second, writes the
/// wall time, the logic frame and the number of render updates, to compare the real-time game speed
/// and the render rate of GO mode and smooth mode.
/// M10b: also writes the time of every render update, in microseconds, one per line, to <file>.frametimes, and the number
/// of lines written so far as column 11 of the per-second line, so that tools\frame-rate.ps1 can compute frame-time
/// percentiles (1% and 0.1% low FPS) for any window of seconds. Column 12 is 1 while the replay fast mode is on; columns
/// 13 to 15 are the particles, particle systems and particles drawn (client state, which follows the frame timing).
extern UnsignedInt TheRemasterInterpolatedDrawCount; // Drawable.cpp

static void writeRemasterFrameLog()
{
	static FILE* s_file = nullptr;
	static FILE* s_times = nullptr;
	static UnsignedInt s_phaseBetween = 0;
	static Bool s_failed = FALSE;
	static LARGE_INTEGER s_freq;
	static LARGE_INTEGER s_start;
	static LARGE_INTEGER s_previous;
	static Real s_lastLogSeconds = 0.0f;
	static UnsignedInt s_renderUpdates = 0;
	static UnsignedInt s_timesWritten = 0;

	if (s_failed)
		return;

	if (s_file == nullptr)
	{
		s_file = fopen(TheGlobalData->m_remasterFrameLogFile.str(), "w");
		if (s_file == nullptr)
		{
			s_failed = TRUE;
			return;
		}
		AsciiString timesName = TheGlobalData->m_remasterFrameLogFile;
		timesName.concat(".frametimes");
		s_times = fopen(timesName.str(), "w");
		if (s_times != nullptr)
			setvbuf(s_times, nullptr, _IOFBF, 1 << 16);
		QueryPerformanceFrequency(&s_freq);
		QueryPerformanceCounter(&s_start);
		s_previous = s_start;
		fprintf(s_file, "# seconds logicFrame renderUpdates smooth maxRenderFps inGame paused particleClock phaseBetweenUpdates interpolatedDraws frameTimesWritten fastForward particles particleSystems onScreenParticles\n");
	}

	++s_renderUpdates;
	if (TheFramePacer->isSmoothMotion() && TheFramePacer->getLogicFramePhase() > 0.0f && TheFramePacer->getLogicFramePhase() < 1.0f)
		++s_phaseBetween;

	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	const Real seconds = (Real)((double)(now.QuadPart - s_start.QuadPart) / (double)s_freq.QuadPart);
	if (s_times != nullptr)
	{
		// The time since the previous render update (the first line: since the log was opened)
		const double us = (double)(now.QuadPart - s_previous.QuadPart) * 1000000.0 / (double)s_freq.QuadPart;
		fprintf(s_times, "%u\n", (unsigned)(us + 0.5));
		++s_timesWritten;
		// the built-in benchmark's start / end mark (a comment line: tools\frame-rate.ps1 skips lines starting with #)
		if (s_remasterFrameLogNote != nullptr)
		{
			fprintf(s_file, "# benchmark %s %u %u %.3f\n", s_remasterFrameLogNote, s_timesWritten, s_remasterFrameLogNoteFrame, seconds);
			fflush(s_file);
			fflush(s_times);
			s_remasterFrameLogNote = nullptr;
		}
		// -remasterFrameLog with -d3d11Profile: "<frame us> <client update us> <logic step us>" per frame (G46 testing aid)
		static FILE* s_parts = nullptr;
		static Bool s_partsTried = FALSE;
		if (!s_partsTried)
		{
			s_partsTried = TRUE;
			if (remasterFramePartsOn())
			{
				AsciiString partsName = TheGlobalData->m_remasterFrameLogFile;
				partsName.concat(".parts");
				s_parts = fopen(partsName.str(), "w");
				if (s_parts != nullptr)
					setvbuf(s_parts, nullptr, _IOFBF, 1 << 16);
			}
		}
		if (s_parts != nullptr)
		{
			const double toUs = 1000000.0 / (double)s_freq.QuadPart;
			fprintf(s_parts, "%u %u %u\n", (unsigned)(us + 0.5), (unsigned)((double)s_remasterClientTicks * toUs + 0.5),
				(unsigned)((double)s_remasterLogicTicks * toUs + 0.5));
		}
	}
	s_previous = now;

	if (seconds - s_lastLogSeconds >= 1.0f)
	{
		const Int limit = TheFramePacer->getActualFramesPerSecondLimit();
		const UnsignedInt particleClock = TheGameClient->getFrame();	// GO 2026.12.4 removed the legacy client frame
		fprintf(s_file, "%.3f %u %u %d %d %d %d %u %u %u %u %d %u %u %d\n",
			seconds,
			TheGameLogic->getFrame(),
			s_renderUpdates,
			TheFramePacer->isSmoothMotion() ? 1 : 0,
			limit == RenderFpsPreset::UncappedFpsValue ? 0 : limit,
			TheGameLogic->isInGame() ? 1 : 0,
			TheGameLogic->isGamePaused() ? 1 : 0,
			particleClock,
			s_phaseBetween,
			TheRemasterInterpolatedDrawCount,
			s_timesWritten,
			TheGlobalData->m_TiVOFastMode ? 1 : 0,
			TheParticleSystemManager ? TheParticleSystemManager->getParticleCount() : 0u,
			TheParticleSystemManager ? TheParticleSystemManager->getParticleSystemCount() : 0u,
			TheParticleSystemManager ? TheParticleSystemManager->getOnScreenParticleCount() : 0);
		fflush(s_file);
		if (s_times != nullptr)
			fflush(s_times);
		s_lastLogSeconds = seconds;
		s_renderUpdates = 0;
		s_phaseBetween = 0;
		TheRemasterInterpolatedDrawCount = 0;
	}
}

/// -----------------------------------------------------------------------------------------------
void GameEngine::updateSmoothLogicFramePhase()
{
	const Bool logicStepped = TheGameLogic->hasUpdated();
	TheFramePacer->setLogicStepped(logicStepped);

	if (TheNetwork != nullptr)
	{
		// Network games keep the GO network pacing. The phase is the render time since the last
		// network logic step, in logic frames.
		if (logicStepped)
			m_secondsSinceLogicStep = 0.0f;
		else
			m_secondsSinceLogicStep += TheFramePacer->getUpdateTime();

		const Int networkFps = TheNetwork->getFrameRate();
		TheFramePacer->setLogicFramePhase(networkFps > 0 ? m_secondsSinceLogicStep * (Real)networkFps : 1.0f);
		return;
	}

	m_secondsSinceLogicStep = 0.0f;

	const Int logicTimeScaleFps = TheFramePacer->getActualLogicTimeScaleFps(FramePacer::IgnoreFrozenTime);
	if (logicTimeScaleFps <= 0)
	{
		// Paused or halted: keep the phase, so the picture stands still.
		return;
	}

	const Int maxRenderFps = TheFramePacer->getActualFramesPerSecondLimit();

#if defined(_ALLOW_DEBUG_CHEATS_IN_RELEASE)
	const Bool useFastMode = TheGlobalData->m_TiVOFastMode;
#else
	const Bool useFastMode = TheGlobalData->m_TiVOFastMode && TheGameLogic->isInReplayGame();
#endif

	if (useFastMode || logicTimeScaleFps >= maxRenderFps)
	{
		// The logic steps once per render update, as in GO. Draw the latest logic frame.
		TheFramePacer->setLogicFramePhase(1.0f);
	}
	else
	{
		// Fixed time step accumulator of canUpdateRegularGameLogic: the remainder is the time
		// already spent in the current logic frame.
		TheFramePacer->setLogicFramePhase(m_logicTimeAccumulator * (Real)logicTimeScaleFps);
	}
}

// Horrible reference, but we really, really need to know if we are windowed.
extern bool DX8Wrapper_IsWindowed;
extern HWND ApplicationHWnd;

/** -----------------------------------------------------------------------------------------------
 * The "main loop" of the game engine. It will not return until the game exits.
 */
void GameEngine::execute()
{
#if defined(RTS_DEBUG)
	DWORD startTime = timeGetTime() / 1000;
#endif

	// pretty basic for now
	while( !m_quitting )
	{

		//if (TheGlobalData->m_vTune)
		{
#ifdef PERF_TIMERS
			PerfGather::resetAll();
#endif
		}

		{

#if defined(RTS_DEBUG)
			{
				// enter only if in benchmark mode
				if (TheGlobalData->m_benchmarkTimer > 0)
				{
					DWORD currentTime = timeGetTime() / 1000;
					if (TheGlobalData->m_benchmarkTimer < currentTime - startTime)
					{
						if (TheGameLogic->isInGame())
						{
							if (TheRecorder->getMode() == RECORDERMODETYPE_RECORD)
							{
								TheRecorder->stopRecording();
							}
							TheGameLogic->clearGameData();
						}
						TheGameEngine->setQuitting(TRUE);
					}
				}
			}
#endif

			{
#if defined(GENONLINE)
				AdaptiveQuality::get().frameBegin();
#endif
				try
				{
					// compute a frame
					update();
				}
				catch (INIException e)
				{
					// Release CRASH doesn't return, so don't worry about executing additional code.
					if (e.mFailureMessage)
						RELEASE_CRASH((e.mFailureMessage));
					else
						RELEASE_CRASH(("Uncaught Exception in GameEngine::update"));
				}
				catch (...)
				{
#if defined(GENONLINE)
					// the cleanup below can throw and record its own exception, so the details are read first
					const std::string reason = "Uncaught Exception in GameEngine::update: " + DescribeCurrentException();
#endif
					// try to save info off
					try
					{
						if (TheRecorder && TheRecorder->getMode() == RECORDERMODETYPE_RECORD && TheRecorder->isMultiplayer())
							TheRecorder->cleanUpReplayFile();
					}
					catch (...)
					{
					}
#if defined(GENONLINE)
					RELEASE_CRASH((reason.c_str()));
#else
					RELEASE_CRASH(("Uncaught Exception in GameEngine::update"));
#endif
				}
			}

#if defined(GENONLINE)
			AdaptiveQuality::get().workEnd();
#endif
			TheFramePacer->update();
#if defined(GENONLINE)
			AdaptiveQuality::get().frameEnd();
#endif
		}

#ifdef PERF_TIMERS
		if (!m_quitting && TheGameLogic->isInGame() && !TheGameLogic->isInShellGame() && !TheGameLogic->isGamePaused())
		{
			PerfGather::dumpAll(TheGameLogic->getFrame());
			PerfGather::displayGraph(TheGameLogic->getFrame());
			PerfGather::resetAll();
		}
#endif

	}
}

/** -----------------------------------------------------------------------------------------------
	* Factory for the message stream
	*/
MessageStream *GameEngine::createMessageStream()
{
	// if you change this update the tools that use the engine systems
	// like GUIEdit, it creates a message stream to run in "test" mode
	return MSGNEW("GameEngineSubsystem") MessageStream;
}

//-------------------------------------------------------------------------------------------------
FileSystem *GameEngine::createFileSystem()
{
	return MSGNEW("GameEngineSubsystem") FileSystem;
}

//-------------------------------------------------------------------------------------------------
Bool GameEngine::isMultiplayerSession()
{
	return TheRecorder->isMultiplayer();
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
#define CONVERT_EXEC1	"..\\Build\\nvdxt -list buildDDS.txt -dxt5 -full -outdir Art\\Textures > buildDDS.out"

void updateTGAtoDDS()
{
	// Here's the scoop. We're going to traverse through all of the files in the Art\Textures folder
	// and determine if there are any .tga files that are newer than associated .dds files. If there
	// are, then we will re-run the compression tool on them.

	File *fp = TheLocalFileSystem->openFile("buildDDS.txt", File::WRITE | File::CREATE | File::TRUNCATE | File::TEXT);
	if (!fp) {
		return;
	}

	FilenameList files;
	TheLocalFileSystem->getFileListInDirectory("Art\\Textures\\", "", "*.tga", files, TRUE);
	FilenameList::iterator it;
	for (it = files.begin(); it != files.end(); ++it) {
		AsciiString filenameTGA = *it;
		AsciiString filenameDDS = *it;
		FileInfo infoTGA;
		TheLocalFileSystem->getFileInfo(filenameTGA, &infoTGA);

		// skip the water textures, since they need to be NOT compressed
		filenameTGA.toLower();
		if (strstr(filenameTGA.str(), "caust"))
		{
			continue;
		}
		// and the recolored stuff.
		if (strstr(filenameTGA.str(), "zhca"))
		{
			continue;
		}

		// replace tga with dds
		filenameDDS.truncateBy(3); // tga
		filenameDDS.concat("dds");

		Bool needsToBeUpdated = FALSE;
		FileInfo infoDDS;
		if (TheFileSystem->doesFileExist(filenameDDS.str())) {
			TheFileSystem->getFileInfo(filenameDDS, &infoDDS);
			if (infoTGA.timestampHigh > infoDDS.timestampHigh ||
					(infoTGA.timestampHigh == infoDDS.timestampHigh &&
					 infoTGA.timestampLow > infoDDS.timestampLow)) {
				needsToBeUpdated = TRUE;
			}
		} else {
			needsToBeUpdated = TRUE;
		}

		if (!needsToBeUpdated) {
			continue;
		}

		filenameTGA.concat("\n");
		fp->write(filenameTGA.str(), filenameTGA.getLength());
	}

	fp->close();

	system(CONVERT_EXEC1);
}
