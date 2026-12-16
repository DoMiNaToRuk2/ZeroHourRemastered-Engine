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

///////////////////////////////////////////////////////////////////////////////////////
// FILE: OptionPreferences.cpp
// Author: Matthew D. Campbell, April 2002
// Description: Saving/Loading of option preferences
///////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/AudioSettings.h"
#include "Common/GameAudio.h"
#include "Common/GameLOD.h"
#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "Common/RemasterComfort.h"	// 0 Hour Remastered: skip intro, master volume

#include "GameClient/ClientInstance.h"
#include "GameClient/Display.h"
#include "GameClient/LookAtXlat.h"
#include "GameClient/Mouse.h"

#include "GameLogic/ScriptEngine.h"

#include "GameNetwork/IPEnumeration.h"

OptionPreferences::OptionPreferences()
{
	loadFromIniFile();
}

OptionPreferences::~OptionPreferences()
{
}

Bool OptionPreferences::loadFromIniFile()
{
	if (rts::ClientInstance::getInstanceId() > 1u)
	{
		AsciiString fname;
		fname.format("Options_Instance%.2u.ini", rts::ClientInstance::getInstanceId());
		return load(fname);
	}

	return load("Options.ini");
}

// 0 Hour Remastered: when Options.ini does not set them, the portable build defaults to 4x MSAA and
// 16x anisotropic texture filtering (GO compiles both out). The existing keys still override:
//   AntiAliasing = 0/2/4/8, TextureFilter = None/Point/Bilinear/Trilinear/Anisotropic, AnisotropyLevel = 2/4/8/16.
// The device falls back to what the GPU supports. Rendering only, never gameplay.
#if RTS_REMASTER_PORTABLE
static const WW3D::MultiSampleModeEnum DefaultAntiAliasing = WW3D::MULTISAMPLE_MODE_4X;
static const TextureFilterClass::TextureFilterMode DefaultTextureFilter = TextureFilterClass::TEXTURE_FILTER_ANISOTROPIC;
static const TextureFilterClass::AnisotropicFilterMode DefaultAnisotropyLevel = TextureFilterClass::TEXTURE_FILTER_ANISOTROPIC_16X;
#else
static const WW3D::MultiSampleModeEnum DefaultAntiAliasing = WW3D::MULTISAMPLE_MODE_NONE;
static const TextureFilterClass::TextureFilterMode DefaultTextureFilter = TextureFilterClass::TEXTURE_FILTER_BILINEAR;
static const TextureFilterClass::AnisotropicFilterMode DefaultAnisotropyLevel = TextureFilterClass::TEXTURE_FILTER_ANISOTROPIC_2X;
#endif

WW3D::MultiSampleModeEnum OptionPreferences::getAntiAliasing() const
{
	OptionPreferences::const_iterator it = find("AntiAliasing");
	if (it == end())
		return DefaultAntiAliasing;

	WW3D::MultiSampleModeEnum level = (WW3D::MultiSampleModeEnum)atoi(it->second.str());
	level = clamp(WW3D::MULTISAMPLE_MODE_NONE, level, WW3D::MULTISAMPLE_MODE_8X);
	level = highestBit(level);

	return level;
}

TextureFilterClass::TextureFilterMode OptionPreferences::getTextureFilterMode() const
{
	OptionPreferences::const_iterator it = find("TextureFilter");
	if (it == end())
		return DefaultTextureFilter;

	return TextureFilterClass::getTextureFilterMode(it->second.str());
}

TextureFilterClass::AnisotropicFilterMode OptionPreferences::getTextureAnisotropyLevel() const
{
	OptionPreferences::const_iterator it = find("AnisotropyLevel");
	if (it == end())
		return DefaultAnisotropyLevel;

	TextureFilterClass::AnisotropicFilterMode level = (TextureFilterClass::AnisotropicFilterMode)atoi(it->second.str());
	level = clamp(TextureFilterClass::TEXTURE_FILTER_ANISOTROPIC_2X, level, TextureFilterClass::TEXTURE_FILTER_ANISOTROPIC_16X);
	level = highestBit(level);

	return level;
}

Int OptionPreferences::getCampaignDifficulty()
{
	OptionPreferences::const_iterator it = find("CampaignDifficulty");
	if (it == end())
		return TheScriptEngine->getGlobalDifficulty();

	Int factor = atoi(it->second.str());
	if (factor < DIFFICULTY_EASY)
		factor = DIFFICULTY_EASY;
	if (factor > DIFFICULTY_HARD)
		factor = DIFFICULTY_HARD;

	return factor;
}

Int OptionPreferences::getObserverNotificationFontSize(void)
{
	OptionPreferences::const_iterator it = find("ObserverNotificationFontSize");
	if (it == end())
		return 10;
	Int fontSize = atoi(it->second.str());
	if (fontSize < 0)
	{
		fontSize = 0;
	}
	if (fontSize > 15)
	{
		fontSize = 15;
	}
	return fontSize;
}

Bool OptionPreferences::getObserverNotificationSpecialPowerUsage(void)
{
	OptionPreferences::const_iterator it = find("ObserverNotificationSpecialPowerUsage");
	if (it == end())
		return TheGlobalData->m_observerNotificationSpecialPowerUsage;
	if (stricmp(it->second.str(), "yes") == 0)
	{
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getObserverNotificationSpecialPowerPurchase(void)
{
	OptionPreferences::const_iterator it = find("ObserverNotificationSpecialPowerPurchase");
	if (it == end())
		return TheGlobalData->m_observerNotificationSpecialPowerPurchase;
	if (stricmp(it->second.str(), "yes") == 0)
	{
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getObserverNotificationMilestone(void)
{
	OptionPreferences::const_iterator it = find("ObserverNotificationMilestone");
	if (it == end())
		return TheGlobalData->m_observerNotificationMilestone;
	if (stricmp(it->second.str(), "yes") == 0)
	{
		return TRUE;
	}
	return FALSE;
}

Int OptionPreferences::getObserverStatsFontSize(void)
{
    OptionPreferences::const_iterator it = find("ObserverStatsFontSize");
    if (it == end())
        return 7;
    Int fontSize = atoi(it->second.str());
    if (fontSize < 0)
    {
        fontSize = 0;
    }
	if (fontSize > 15)
	{
		fontSize = 15;
	}
    return fontSize;
}

void OptionPreferences::setCampaignDifficulty(Int diff)
{
	AsciiString prefString;
	prefString.format("%d", diff);
	(*this)["CampaignDifficulty"] = prefString;
}

UnsignedInt OptionPreferences::getLANIPAddress()
{
	AsciiString selectedIP = (*this)["IPAddress"];
	IPEnumeration IPs;
	EnumeratedIP *IPlist = IPs.getAddresses();
	while (IPlist)
	{
		if (selectedIP.compareNoCase(IPlist->getIPstring()) == 0)
		{
			return IPlist->getIP();
		}
		IPlist = IPlist->getNext();
	}
	return TheGlobalData->m_defaultIP;
}

void OptionPreferences::setLANIPAddress(AsciiString IP)
{
	(*this)["IPAddress"] = IP;
}

void OptionPreferences::setLANIPAddress(UnsignedInt IP)
{
	AsciiString tmp;
	tmp.format("%d.%d.%d.%d", PRINTF_IP_AS_4_INTS(IP));
	(*this)["IPAddress"] = tmp;
}

UnsignedInt OptionPreferences::getOnlineIPAddress()
{
	AsciiString selectedIP = (*this)["GameSpyIPAddress"];
	IPEnumeration IPs;
	EnumeratedIP *IPlist = IPs.getAddresses();
	while (IPlist)
	{
		if (selectedIP.compareNoCase(IPlist->getIPstring()) == 0)
		{
			return IPlist->getIP();
		}
		IPlist = IPlist->getNext();
	}
	return TheGlobalData->m_defaultIP;
}

void OptionPreferences::setOnlineIPAddress(AsciiString IP)
{
	(*this)["GameSpyIPAddress"] = IP;
}

void OptionPreferences::setOnlineIPAddress(UnsignedInt IP)
{
	AsciiString tmp;
	tmp.format("%d.%d.%d.%d", PRINTF_IP_AS_4_INTS(IP));
	(*this)["GameSpyIPAddress"] = tmp;
}

Bool OptionPreferences::getArchiveReplaysEnabled() const
{
	OptionPreferences::const_iterator it = find("ArchiveReplays");
	if (it == end())
		return FALSE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getAlternateMouseModeEnabled()
{
	OptionPreferences::const_iterator it = find("UseAlternateMouse");
	if (it == end())
		return TheGlobalData->m_useAlternateMouse;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getRightMouseScrollWithAlternateMouseEnabled() const
{
	OptionPreferences::const_iterator it = find("UseRightMouseScrollWithAlternateMouse");
	if (it == end())
		return TheGlobalData->m_useRightMouseScrollWithAlternateMouse;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getRetaliationModeEnabled()
{
	OptionPreferences::const_iterator it = find("Retaliation");
	if (it == end())
		return TheGlobalData->m_clientRetaliationModeEnabled;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getDoubleClickAttackMoveEnabled()
{
	OptionPreferences::const_iterator it = find("UseDoubleClickAttackMove");
	if( it == end() )
		return TheGlobalData->m_doubleClickAttackMove;

	if( stricmp( it->second.str(), "yes" ) == 0 )
		return TRUE;

	return FALSE;
}

Int OptionPreferences::getJpegQuality() const
{
	OptionPreferences::const_iterator it = find("JpegQuality");
	if (it == end())
		return DEFAULT_JPEG_QUALITY;

	// TheSuperHackers @info bobtista 14/07/2026 Clamp the quality to 50-95: above 95 the file
	// size increases significantly with no visible benefit, below 50 the image degrades visibly.
	const Int quality = atoi(it->second.str());
	return clamp(50, quality, 95);
}

Real OptionPreferences::getScrollFactor()
{
	OptionPreferences::const_iterator it = find("ScrollFactor");
	if (it == end())
		return TheGlobalData->m_keyboardDefaultScrollFactor;

	Int factor = atoi(it->second.str());

	// TheSuperHackers @tweak xezon 11/07/2025
	// No longer caps the upper limit to 100, because the options setting can go beyond that.
	// No longer caps the lower limit to 0, because that would mean standstill.
	if (factor < 1)
		factor = 1;

	return factor/100.0f;
}

Bool OptionPreferences::getDrawScrollAnchor()
{
	OptionPreferences::const_iterator it = find("DrawScrollAnchor");
	// TheSuperHackers @info this default is based on the same variable within InGameUi.ini
	if (it == end())
		return FALSE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getMoveScrollAnchor()
{
	OptionPreferences::const_iterator it = find("MoveScrollAnchor");
	// TheSuperHackers @info this default is based on the same variable within InGameUi.ini
	if (it == end())
		return TRUE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getCursorCaptureEnabledInWindowedGame() const
{
	OptionPreferences::const_iterator it = find("CursorCaptureEnabledInWindowedGame");
	if (it == end())
		return (CursorCaptureMode_Default & CursorCaptureMode_EnabledInWindowedGame) != 0;

	if (stricmp(it->second.str(), "yes") == 0)
		return TRUE;

	return FALSE;
}

Bool OptionPreferences::getCursorCaptureEnabledInWindowedMenu() const
{
	OptionPreferences::const_iterator it = find("CursorCaptureEnabledInWindowedMenu");
	if (it == end())
		return (CursorCaptureMode_Default & CursorCaptureMode_EnabledInWindowedMenu) != 0;

	if (stricmp(it->second.str(), "yes") == 0)
		return TRUE;

	return FALSE;
}

Bool OptionPreferences::getCursorCaptureEnabledInFullscreenGame() const
{
	OptionPreferences::const_iterator it = find("CursorCaptureEnabledInFullscreenGame");
	if (it == end())
		return (CursorCaptureMode_Default & CursorCaptureMode_EnabledInFullscreenGame) != 0;

	if (stricmp(it->second.str(), "yes") == 0)
		return TRUE;

	return FALSE;
}

Bool OptionPreferences::getCursorCaptureEnabledInFullscreenMenu() const
{
	OptionPreferences::const_iterator it = find("CursorCaptureEnabledInFullscreenMenu");
	if (it == end())
		return (CursorCaptureMode_Default & CursorCaptureMode_EnabledInFullscreenMenu) != 0;

	if (stricmp(it->second.str(), "yes") == 0)
		return TRUE;

	return FALSE;
}

CursorCaptureMode OptionPreferences::getCursorCaptureMode() const
{
	CursorCaptureMode mode = 0;
	mode |= getCursorCaptureEnabledInWindowedGame() ? CursorCaptureMode_EnabledInWindowedGame : 0;
	mode |= getCursorCaptureEnabledInWindowedMenu() ? CursorCaptureMode_EnabledInWindowedMenu : 0;
	mode |= getCursorCaptureEnabledInFullscreenGame() ? CursorCaptureMode_EnabledInFullscreenGame : 0;
	mode |= getCursorCaptureEnabledInFullscreenMenu() ? CursorCaptureMode_EnabledInFullscreenMenu : 0;
	return mode;
}

Bool OptionPreferences::getScreenEdgeScrollEnabledInWindowedApp() const
{
	OptionPreferences::const_iterator it = find("ScreenEdgeScrollEnabledInWindowedApp");
	if (it == end())
		return (ScreenEdgeScrollMode_Default & ScreenEdgeScrollMode_EnabledInWindowedApp) != 0;

	if (stricmp(it->second.str(), "yes") == 0)
		return TRUE;

	return FALSE;
}

Bool OptionPreferences::getScreenEdgeScrollEnabledInFullscreenApp() const
{
	OptionPreferences::const_iterator it = find("ScreenEdgeScrollEnabledInFullscreenApp");
	if (it == end())
		return (ScreenEdgeScrollMode_Default & ScreenEdgeScrollMode_EnabledInFullscreenApp) != 0;

	if (stricmp(it->second.str(), "yes") == 0)
		return TRUE;

	return FALSE;
}

ScreenEdgeScrollMode OptionPreferences::getScreenEdgeScrollMode() const
{
	ScreenEdgeScrollMode mode = 0;
	mode |= getScreenEdgeScrollEnabledInWindowedApp() ? ScreenEdgeScrollMode_EnabledInWindowedApp : 0;
	mode |= getScreenEdgeScrollEnabledInFullscreenApp() ? ScreenEdgeScrollMode_EnabledInFullscreenApp : 0;
	return mode;
}

Bool OptionPreferences::usesSystemMapDir()
{
	OptionPreferences::const_iterator it = find("UseSystemMapDir");
	if (it == end())
		return TRUE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::saveCameraInReplays()
{
	OptionPreferences::const_iterator it = find("SaveCameraInReplays");
	if (it == end())
		return TRUE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::useCameraInReplays()
{
	OptionPreferences::const_iterator it = find("UseCameraInReplays");
	if (it == end())
		return TRUE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getPlayerObserverEnabled() const
{
	OptionPreferences::const_iterator it = find("PlayerObserverEnabled");
	if (it == end())
		return TRUE;

	if (stricmp(it->second.str(), "yes") == 0)
		return TRUE;

	return FALSE;
}

Int OptionPreferences::getIdealStaticGameDetail()
{
	OptionPreferences::const_iterator it = find("IdealStaticGameLOD");
	if (it == end())
		return STATIC_GAME_LOD_UNKNOWN;

	return TheGameLODManager->getStaticGameLODIndex(it->second);
}

Int OptionPreferences::getStaticGameDetail()
{
	OptionPreferences::const_iterator it = find("StaticGameLOD");
	if (it == end())
		return TheGameLODManager->getStaticLODLevel();

	return TheGameLODManager->getStaticGameLODIndex(it->second);
}

Bool OptionPreferences::getSendDelay()
{
	OptionPreferences::const_iterator it = find("SendDelay");
	if (it == end())
		return TheGlobalData->m_firewallSendDelay;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Int OptionPreferences::getFirewallBehavior()
{
	OptionPreferences::const_iterator it = find("FirewallBehavior");
	if (it == end())
		return TheGlobalData->m_firewallBehavior;

	Int behavior = atoi(it->second.str());
	if (behavior < 0)
	{
		behavior = 0;
	}
	return behavior;
}

Short OptionPreferences::getFirewallPortAllocationDelta()
{
	OptionPreferences::const_iterator it = find("FirewallPortAllocationDelta");
	if (it == end()) {
		return TheGlobalData->m_firewallPortAllocationDelta;
	}

	Short delta = atoi(it->second.str());
	return delta;
}

UnsignedShort OptionPreferences::getFirewallPortOverride()
{
	OptionPreferences::const_iterator it = find("FirewallPortOverride");
	if (it == end()) {
		return TheGlobalData->m_firewallPortOverride;
	}

	Int portOverride = atoi(it->second.str());
	if (portOverride < 0 || portOverride > 65535)
		portOverride = 0;
	return portOverride;
}

Bool OptionPreferences::getFirewallNeedToRefresh()
{
	OptionPreferences::const_iterator it = find("FirewallNeedToRefresh");
	if (it == end()) {
		return FALSE;
	}

	Bool retval = FALSE;
	AsciiString str = it->second;
	if (str.compareNoCase("TRUE") == 0) {
		retval = TRUE;
	}
	return retval;
}

AsciiString OptionPreferences::getPreferred3DProvider()
{
	OptionPreferences::const_iterator it = find("3DAudioProvider");
	if (it == end())
		return TheAudio->getAudioSettings()->m_preferred3DProvider[MAX_HW_PROVIDERS];
	return it->second;
}

AsciiString OptionPreferences::getSpeakerType()
{
	OptionPreferences::const_iterator it = find("SpeakerType");
	if (it == end())
		return TheAudio->translateUnsignedIntToSpeakerType(TheAudio->getAudioSettings()->m_defaultSpeakerType2D);
	return it->second;
}

Real OptionPreferences::getSoundVolume()
{
	OptionPreferences::const_iterator it = find("SFXVolume");
	if (it == end())
	{
		Real relative = TheAudio->getAudioSettings()->m_relative2DVolume;
		if( relative < 0 )
		{
			Real scale = 1.0f + relative;
			return TheAudio->getAudioSettings()->m_defaultSoundVolume * 100.0f * scale;
		}
		return TheAudio->getAudioSettings()->m_defaultSoundVolume * 100.0f;
	}

	Real volume = (Real) atof(it->second.str());
	if (volume < 0.0f)
	{
		volume = 0.0f;
	}
	return volume;
}

Real OptionPreferences::get3DSoundVolume()
{
	OptionPreferences::const_iterator it = find("SFX3DVolume");
	if (it == end())
	{
		Real relative = TheAudio->getAudioSettings()->m_relative2DVolume;
		if( relative > 0 )
		{
			Real scale = 1.0f - relative;
			return TheAudio->getAudioSettings()->m_default3DSoundVolume * 100.0f * scale;
		}
		return TheAudio->getAudioSettings()->m_default3DSoundVolume * 100.0f;
	}

	Real volume = (Real) atof(it->second.str());
	if (volume < 0.0f)
	{
		volume = 0.0f;
	}
	return volume;
}

Real OptionPreferences::getSpeechVolume()
{
	OptionPreferences::const_iterator it = find("VoiceVolume");
	if (it == end())
		return TheAudio->getAudioSettings()->m_defaultSpeechVolume * 100.0f;

	Real volume = (Real) atof(it->second.str());
	if (volume < 0.0f)
	{
		volume = 0.0f;
	}
	return volume;
}

Bool OptionPreferences::getCloudShadowsEnabled()
{
	OptionPreferences::const_iterator it = find("UseCloudMap");
	if (it == end())
		return TheGlobalData->m_useCloudMap;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getLightmapEnabled()
{
	OptionPreferences::const_iterator it = find("UseLightMap");
	if (it == end())
		return TheGlobalData->m_useLightMap;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getSmoothWaterEnabled()
{
	OptionPreferences::const_iterator it = find("ShowSoftWaterEdge");
	if (it == end())
		return TheGlobalData->m_showSoftWaterEdge;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getTreesEnabled()
{
	OptionPreferences::const_iterator it = find("ShowTrees");
	if (it == end())
		return TheGlobalData->m_useTrees;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getExtraAnimationsDisabled()
{
	OptionPreferences::const_iterator it = find("ExtraAnimations");
	if (it == end())
		return TheGlobalData->m_useDrawModuleLOD;

	if (stricmp(it->second.str(), "yes") == 0) {
		return FALSE;	//we are enabling extra animations, so disabled LOD
	}
	return TRUE;
}

Bool OptionPreferences::getUseHeatEffects()
{
	OptionPreferences::const_iterator it = find("HeatEffects");
	if (it == end())
		return TheGlobalData->m_useHeatEffects;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getDynamicLODEnabled()
{
	OptionPreferences::const_iterator it = find("DynamicLOD");
	if (it == end())
		return TheGlobalData->m_enableDynamicLOD;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getFPSLimitEnabled()
{
	OptionPreferences::const_iterator it = find("FPSLimit");
	if (it == end())
		return TheGlobalData->m_useFpsLimit;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::get3DShadowsEnabled()
{
	OptionPreferences::const_iterator it = find("UseShadowVolumes");
	if (it == end())
		return TheGlobalData->m_useShadowVolumes;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::get2DShadowsEnabled()
{
	OptionPreferences::const_iterator it = find("UseShadowDecals");
	if (it == end())
		return TheGlobalData->m_useShadowDecals;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getBuildingOcclusionEnabled()
{
	OptionPreferences::const_iterator it = find("BuildingOcclusion");
	if (it == end())
		return TheGlobalData->m_enableBehindBuildingMarkers;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Int OptionPreferences::getParticleCap()
{
	OptionPreferences::const_iterator it = find("MaxParticleCount");
	if (it == end())
		return TheGlobalData->m_maxParticleCount;

	Int factor = (Int) atoi(it->second.str());
	if (factor < 100)	//clamp to at least 100 particles.
		factor = 100;

	return factor;
}

Int OptionPreferences::getTextureReduction()
{
	OptionPreferences::const_iterator it = find("TextureReduction");
	if (it == end())
		return -1;	//unknown texture reduction

	Int factor = (Int) atoi(it->second.str());
	if (factor > 2)	//clamp it.
		factor=2;
	return factor;
}

Real OptionPreferences::getGammaValue()
{
	OptionPreferences::const_iterator it = find("Gamma");
	if (it == end())
		return 50.0f;

	Real gamma = (Real) atoi(it->second.str());
	return gamma;
}

void OptionPreferences::getResolution(Int *xres, Int *yres)
{
	*xres = TheGlobalData->m_xResolution;
	*yres = TheGlobalData->m_yResolution;

	OptionPreferences::const_iterator it = find("Resolution");
	if (it == end())
		return;

	Int selectedXRes,selectedYRes;
	if (sscanf(it->second.str(),"%d%d", &selectedXRes, &selectedYRes) != 2)
		return;

	*xres=selectedXRes;
	*yres=selectedYRes;
}

Real OptionPreferences::getMusicVolume()
{
	OptionPreferences::const_iterator it = find("MusicVolume");
	if (it == end())
		return TheAudio->getAudioSettings()->m_defaultMusicVolume * 100.0f;

	Real volume = (Real) atof(it->second.str());
	if (volume < 0.0f)
	{
		volume = 0.0f;
	}
	return volume;
}

Real OptionPreferences::getMoneyTransactionVolume() const
{
	OptionPreferences::const_iterator it = find("MoneyTransactionVolume");
	if (it == end())
		return TheAudio->getAudioSettings()->m_defaultMoneyTransactionVolume * 100.0f;

	Real volume = (Real) atof(it->second.str());
	if (volume < 0.0f)
		volume = 0.0f;

	return volume;
}

Int OptionPreferences::getNetworkLatencyFontSize()
{
	OptionPreferences::const_iterator it = find("NetworkLatencyFontSize");
	if (it == end())
		return 8;

	Int fontSize = atoi(it->second.str());
	if (fontSize < 0)
	{
		fontSize = 0;
	}
	return fontSize;
}

Int OptionPreferences::getRenderFpsFontSize()
{
	OptionPreferences::const_iterator it = find("RenderFpsFontSize");
	if (it == end())
		return 8;

	Int fontSize = atoi(it->second.str());
	if (fontSize < 0)
	{
		fontSize = 0;
	}
	return fontSize;
}

Bool OptionPreferences::getRemasterSmoothMotion()
{
	OptionPreferences::const_iterator it = find("RemasterSmoothMotion");
	if (it == end())
		return FALSE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getRemasterShowLowFPS()
{
	OptionPreferences::const_iterator it = find("RemasterShowLowFPS");
	if (it == end())
		return FALSE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getRemasterVSync()
{
	OptionPreferences::const_iterator it = find("RemasterVSync");
	if (it == end())
		return FALSE;

	// Comfort options: the launcher writes On / Off; "yes" is the older spelling. Anything else (and a missing key) is off.
	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("yes") == 0 || value.compareNoCase("on") == 0) {
		return TRUE;
	}
	return FALSE;
}

Bool OptionPreferences::getRemasterHDR()
{
	OptionPreferences::const_iterator it = find("RemasterHDR");
	if (it == end())
		return FALSE;

	if (stricmp(it->second.str(), "yes") == 0) {
		return TRUE;
	}
	return FALSE;
}

// 0 Hour Remastered (Phase 6 prerequisite 2): RemasterTextureCopies = Drop (default) or Keep. Anything but "keep" (or "no")
// means Drop.
Bool OptionPreferences::getRemasterDropTextureCopies()
{
	OptionPreferences::const_iterator it = find("RemasterTextureCopies");
	if (it == end())
		return TRUE;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("keep") == 0 || value.compareNoCase("no") == 0) {
		return FALSE;
	}
	return TRUE;
}

// 0 Hour Remastered (W3b, G56): RemasterCpuSets = Cores (default) or All. Anything but "all" (or "no") means Cores.
Bool OptionPreferences::getRemasterCpuSetsCores()
{
	OptionPreferences::const_iterator it = find("RemasterCpuSets");
	if (it == end())
		return TRUE;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("all") == 0 || value.compareNoCase("no") == 0) {
		return FALSE;
	}
	return TRUE;
}

// 0 Hour Remastered (F1): RemasterPostAA = Off (default), FXAA or SMAA. Anything else means Off.
Int OptionPreferences::getRemasterPostAA()
{
	OptionPreferences::const_iterator it = find("RemasterPostAA");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("fxaa") == 0) {
		return 1;
	}
	if (value.compareNoCase("smaa") == 0) {
		return 2;
	}
	return 0;
}

// 0 Hour Remastered (F3 chunk 2): RemasterTonemap = Off (default) or ACES; F3 chunk 5: or Film (also ACESFull): the filmic look the
// user picked ("Film 0.5": with no other key, strength 0.5, toe 0.75, +0.3 stops). Anything else means Off.
Int OptionPreferences::getRemasterTonemap()
{
	OptionPreferences::const_iterator it = find("RemasterTonemap");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("aces") == 0) {
		return 1;
	}
	if (value.compareNoCase("film") == 0 || value.compareNoCase("acesfull") == 0) {
		return 2;
	}
	return 0;
}

// 0 Hour Remastered (F3 chunk 2): RemasterTonemapStrength = 0..1: the plain clamp (0) blended with the curve (1). F3 chunk 5: absent,
// empty or not a number = -1, the curve's default (1 for ACES, 0.5 for Film); below 0 means 0, above 1 means 1.
Real OptionPreferences::getRemasterTonemapStrength()
{
	OptionPreferences::const_iterator it = find("RemasterTonemapStrength");
	if (it == end())
		return -1.0f;

	AsciiString value = it->second;
	value.trim();
	if (value.isEmpty())
		return -1.0f;
	char* endp = nullptr;
	const double v = strtod(value.str(), &endp);
	if (endp == value.str() || !(v == v))
		return -1.0f;
	if (v < 0.0)
		return 0.0f;
	if (v > 1.0)
		return 1.0f;
	return (Real)v;
}

// 0 Hour Remastered (F3 chunk 3): RemasterBloom = Off (default) or On. Anything else means Off.
Int OptionPreferences::getRemasterBloom()
{
	OptionPreferences::const_iterator it = find("RemasterBloom");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) {
		return 1;
	}
	return 0;
}

/// F3 chunk 3: a number key in [lo, hi]: not a number means def, below lo means lo, above hi means hi.
static Real remasterRealKey(const OptionPreferences& prefs, const char* key, Real def, Real lo, Real hi)
{
	OptionPreferences::const_iterator it = prefs.find(key);
	if (it == prefs.end())
		return def;

	AsciiString value = it->second;
	value.trim();
	if (value.isEmpty())
		return def;
	char* endp = nullptr;
	const double v = strtod(value.str(), &endp);
	if (endp == value.str() || !(v == v))
		return def;
	if (v < (double)lo)
		return lo;
	if (v > (double)hi)
		return hi;
	return (Real)v;
}

// 0 Hour Remastered (F3 chunk 3): RemasterBloomStrength = 0..2 (default 1; 0 = the bloom's passes are not run).
Real OptionPreferences::getRemasterBloomStrength()
{
	return remasterRealKey(*this, "RemasterBloomStrength", 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F3 chunk 3): RemasterBloomThreshold = 0.1..16 (default 1: only what the 8-bit world clipped glows).
Real OptionPreferences::getRemasterBloomThreshold()
{
	return remasterRealKey(*this, "RemasterBloomThreshold", 1.0f, 0.1f, 16.0f);
}

// 0 Hour Remastered (F3 chunk 5): RemasterFilmExposure = -2..2 stops, the filmic curve's (Film) exposure; absent or not a number =
// -1000, the curve's default (+0.3 for Film).
Real OptionPreferences::getRemasterFilmExposure()
{
	return remasterRealKey(*this, "RemasterFilmExposure", -1000.0f, -2.0f, 2.0f);
}

// 0 Hour Remastered (look track): RemasterGrade = 0..1, the stronger colour grade after the curve (more contrast, darker shadows,
// warmer); absent or not a number = 0, off.
Real OptionPreferences::getRemasterGrade()
{
	return remasterRealKey(*this, "RemasterGrade", 0.0f, 0.0f, 1.0f);
}

// 0 Hour Remastered (look track): RemasterEveningSun = 0..1, the low evening sun (golden light, cooler shadows, longer shadows; the
// shadow map's pass only, the game's lights are unchanged); absent or not a number = 0, off.
Real OptionPreferences::getRemasterEveningSun()
{
	return remasterRealKey(*this, "RemasterEveningSun", 0.0f, 0.0f, 1.0f);
}

// 0 Hour Remastered (look track): RemasterCloudShadows = 0..1, moving cloud shadows over the ground and units (the shadow map's
// pass, the renderer's clock); absent or not a number = 0, off.
Real OptionPreferences::getRemasterCloudShadows()
{
	return remasterRealKey(*this, "RemasterCloudShadows", 0.0f, 0.0f, 1.0f);
}

// 0 Hour Remastered (F3 chunk 5): RemasterFilmToe = 0..1, the filmic curve's (Film) toe lift; absent or not a number = -1000, the
// curve's default (0.75 for Film).
Real OptionPreferences::getRemasterFilmToe()
{
	return remasterRealKey(*this, "RemasterFilmToe", -1000.0f, 0.0f, 1.0f);
}

// 0 Hour Remastered (F3 chunk 5): RemasterBloomScatter = 0.5..2 (default 1 = neutral): the bloom's weight per coarser level (above 1 =
// a wider, softer glow at the same strength).
Real OptionPreferences::getRemasterBloomScatter()
{
	return remasterRealKey(*this, "RemasterBloomScatter", 1.0f, 0.5f, 2.0f);
}

// 0 Hour Remastered (W5/F5 chunk 2): RemasterShadows = Off (default) / On: the native renderer's sun shadow map replaces the classic
// stencil shadows and shadow decals in the 3D world (needs the native renderer's extension version 12; client only).
Int OptionPreferences::getRemasterShadows()
{
	OptionPreferences::const_iterator it = find("RemasterShadows");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) {
		return 1;
	}
	return 0;
}

// 0 Hour Remastered (W5/F5 chunk 2): RemasterShadowQuality = Medium / High (default) / Ultra: the shadow map 2048 / 4096 / 8192 square.
// Low (3, weak PCs, the launcher's Light preset): the Medium map with simple edges (no per-sample shading along outlines).
Int OptionPreferences::getRemasterShadowQuality()
{
	OptionPreferences::const_iterator it = find("RemasterShadowQuality");
	if (it == end())
		return 1;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("medium") == 0) {
		return 0;
	}
	if (value.compareNoCase("ultra") == 0) {
		return 2;
	}
	if (value.compareNoCase("low") == 0) {
		return 3;
	}
	return 1;
}

// 0 Hour Remastered (W5/F5 chunk 4): a number in lo..hi, else (absent, empty, not a number, NaN, out of range) the default.
static Real remasterStrictRealKey(const char* text, Real def, Real lo, Real hi)
{
	if (text == nullptr || *text == 0)
		return def;
	char* endp = nullptr;
	const double v = strtod(text, &endp);
	if (endp == text || !(v == v) || v < (double)lo || v > (double)hi)
		return def;
	while (*endp == ' ' || *endp == '\t')
		++endp;
	return *endp == 0 ? (Real)v : def;
}

// 0 Hour Remastered (W5/F5 chunk 2): RemasterShadowDarkness = 0..1.5 (default 1 = the map's classic shadow colour on sunlit flat ground).
// W5/F5 chunk 4: or Physical, optionally followed by a strength 0..1.5 (default 1): the physical model. W5/F5 chunk 5: anything not
// understood (text after "Physical" that is not a strength in range, such as "Physicalxyz") is the default: classic, 1.
static void remasterShadowDarknessKey(const OptionPreferences& prefs, Int& model, Real& darkness)
{
	model = 0;
	darkness = 1.0f;
	OptionPreferences::const_iterator it = prefs.find("RemasterShadowDarkness");
	if (it == prefs.end())
		return;
	AsciiString value = it->second;
	value.trim();
	const char* text = value.str();
	Int m = 0;
	if (strnicmp(text, "physical", 8) == 0)
	{
		m = 1;
		text += 8;
		while (*text == ' ' || *text == '\t' || *text == ',' || *text == ':')
			++text;
		if (*text == 0)
		{
			model = 1;
			return;
		}
	}
	const Real bad = -1.0f;
	const Real v = remasterStrictRealKey(text, bad, 0.0f, 1.5f);
	if (v == bad)
		return;
	model = m;
	darkness = v;
}

Real OptionPreferences::getRemasterShadowDarkness()
{
	Int model = 0;
	Real darkness = 1.0f;
	remasterShadowDarknessKey(*this, model, darkness);
	return darkness;
}

// 0 Hour Remastered (W5/F5 chunk 4): RemasterShadowDarkness = Physical [strength]: the physical model (1), else the classic one (0).
Int OptionPreferences::getRemasterShadowModel()
{
	Int model = 0;
	Real darkness = 1.0f;
	remasterShadowDarknessKey(*this, model, darkness);
	return model;
}

// 0 Hour Remastered (W5/F5 chunk 4): RemasterShadowLength = 0.5..2 (default 1 = the map's sun): the shadows' length, render only; anything
// not understood or out of range = 1.
Real OptionPreferences::getRemasterShadowLength()
{
	OptionPreferences::const_iterator it = find("RemasterShadowLength");
	if (it == end())
		return 1.0f;
	AsciiString value = it->second;
	value.trim();
	return remasterStrictRealKey(value.str(), 1.0f, 0.5f, 2.0f);
}

// 0 Hour Remastered (W5/F5 chunk 4): an Off (default) / On key; anything but On / Yes is Off.
static Int remasterOnOffKey(const OptionPreferences& prefs, const char* key)
{
	OptionPreferences::const_iterator it = prefs.find(key);
	if (it == prefs.end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (W5/F5 chunk 4): RemasterShadowInfantryDecals = Off (default) / On: with the shadow map on, infantry keep their classic
// round decal and cast no map shadow.
Int OptionPreferences::getRemasterShadowInfantryDecals()
{
	return remasterOnOffKey(*this, "RemasterShadowInfantryDecals");
}

// 0 Hour Remastered (W5/F5 chunk 4): RemasterShadowTerrain = Off (default) / On: with the shadow map on, hills and cliffs cast shadows too.
Int OptionPreferences::getRemasterShadowTerrain()
{
	return remasterOnOffKey(*this, "RemasterShadowTerrain");
}

// 0 Hour Remastered (comfort options): RemasterSkipIntro = Off (default, also when missing) / On: the game goes straight
// to the main menu, without the start-up logo movie and logo screens. Client only.
Int OptionPreferences::getRemasterSkipIntro()
{
	return remasterOnOffKey(*this, "RemasterSkipIntro");
}

// 0 Hour Remastered (logo intro): RemasterLogoIntro = Off (default, also when missing, so old Options.ini files keep the
// classic start) / On: the Zero Hour Remastered logo movie plays once at game start. Client only.
Int OptionPreferences::getRemasterLogoIntro()
{
	return remasterOnOffKey(*this, "RemasterLogoIntro");
}

// 0 Hour Remastered (comfort options): RemasterMasterVolume = 0..100 (default 100, also when missing or not a number):
// one overall loudness on top of the music / sound / voice levels. Sound output only.
Int OptionPreferences::getRemasterMasterVolume()
{
	Int percent = 100;
	OptionPreferences::const_iterator it = find("RemasterMasterVolume");
	if (it != end())
		RemasterMasterVolume_ParsePercent(it->second.str(), percent);
	return percent;
}

// 0 Hour Remastered (Phase 6): RemasterHDTextures = Off (default) / On: mount GameData\RemasterHD\*.hdbig (HD model, effect and UI
// textures) in front of retail and the Community Patch; only image files under Art\Textures are taken from them.
// 0 Hour Remastered (upgrade parts): RemasterUpgradeParts = Off (default) / On: units show small extra parts (ammo cans, armour
// plates, ...) for upgrades they have; the draw code only reads the upgrade state (docs\plans\MODELS_AND_UPGRADES.md section 3).
Int OptionPreferences::getRemasterUpgradeParts()
{
	OptionPreferences::const_iterator it = find("RemasterUpgradeParts");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) {
		return 1;
	}
	return 0;
}

// 0 Hour Remastered (glowing tracers): RemasterGlowTracers = Off (default, also when missing) / On: bullet tracers get a
// white-hot core and a soft streak of light that feeds the bloom. Drawing only: speed, length, life and hits are unchanged.
Int OptionPreferences::getRemasterGlowTracers()
{
	return remasterOnOffKey(*this, "RemasterGlowTracers");
}

// 0 Hour Remastered (sky ambient): RemasterSkyAmbient = Off (default, also when missing) / On: sky / ground hemisphere ambient light on lit models. Drawing only.
Int OptionPreferences::getRemasterSkyAmbient()
{
	return remasterOnOffKey(*this, "RemasterSkyAmbient");
}

// 0 Hour Remastered (smooth cut-out edges): RemasterAlphaToCoverage = Off (default, also when missing) / On: alpha-to-coverage on fences, foliage and other cut-out textures (MSAA). Drawing only.
Int OptionPreferences::getRemasterAlphaToCoverage()
{
	return remasterOnOffKey(*this, "RemasterAlphaToCoverage");
}

// 0 Hour Remastered (team colour glow): RemasterTeamGlow = Off (default, also when missing) / On: a soft glow of the team colour on team-colour parts, feeding the bloom. Drawing only.
Int OptionPreferences::getRemasterTeamGlow()
{
	return remasterOnOffKey(*this, "RemasterTeamGlow");
}

// 0 Hour Remastered (ground particles): RemasterGroundParticles = Off (default, also when missing) / On: ground-aligned particles follow the shape of the terrain. Drawing only.
Int OptionPreferences::getRemasterGroundParticles()
{
	return remasterOnOffKey(*this, "RemasterGroundParticles");
}

// 0 Hour Remastered (wind): RemasterBlowingSand = Off (default, also when missing) / On: sand (snow) wisps blow along the ground on desert (snow) maps. Drawing only.
Int OptionPreferences::getRemasterBlowingSand()
{
	return remasterOnOffKey(*this, "RemasterBlowingSand");
}

// 0 Hour Remastered (smoke shadows): RemasterSmokeShadows = Off (default, also when missing) / On: thick smoke throws soft faint shadows on the ground. Drawing only.
Int OptionPreferences::getRemasterSmokeShadows()
{
	return remasterOnOffKey(*this, "RemasterSmokeShadows");
}

// 0 Hour Remastered (smoke budget): RemasterSmokeCap = Off (default, also when missing) / On: smoke particles get an extra budget past the particle cap. Client particles only.
Int OptionPreferences::getRemasterSmokeCap()
{
	return remasterOnOffKey(*this, "RemasterSmokeCap");
}

// 0 Hour Remastered (road wheels): RemasterRoadWheels = Off (default) / On: tanks show 3D road wheels that turn with the
// tracks (draw-only ZHR_RW add-on models, client only).
Int OptionPreferences::getRemasterRoadWheels()
{
	OptionPreferences::const_iterator it = find("RemasterRoadWheels");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) {
		return 1;
	}
	return 0;
}

// 0 Hour Remastered (building break-up): RemasterBuildingDebris = Off (default) / On: buildings that turn to rubble
// throw client-only ZHR_D* debris pieces (drawing only).
Int OptionPreferences::getRemasterBuildingDebris()
{
	return remasterOnOffKey(*this, "RemasterBuildingDebris");
}

// 0 Hour Remastered (ragdolls): RemasterRagdolls = Off (default) / On: dying infantry go limp and fall onto the terrain
// (client-side pose of the corpse's render object only).
Int OptionPreferences::getRemasterRagdolls()
{
	return remasterOnOffKey(*this, "RemasterRagdolls");
}

// 0 Hour Remastered (weather): RemasterRain = 0 off (default) / 1 some maps (picked by the map name, about 1 in 3, never
// snow or desert-looking maps) / 2 always (never snow maps). Off / Some / Always / On (= 1) accepted. Drawing only.
Int OptionPreferences::getRemasterRain()
{
	OptionPreferences::const_iterator it = find("RemasterRain");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("2") == 0 || value.compareNoCase("always") == 0)
		return 2;
	if (value.compareNoCase("1") == 0 || value.compareNoCase("some") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0)
		return 1;
	return 0;
}

// 0 Hour Remastered (weather): RemasterSnowFX = 0 (default) / 1 (On / Yes also accepted): on maps whose weather snows,
// the snow is drawn as three lit, soft, wind-drifting depth layers (drawing only). Anything else is 0.
Int OptionPreferences::getRemasterSnowFX()
{
	OptionPreferences::const_iterator it = find("RemasterSnowFX");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compare("1") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (water): RemasterWaterWakes = Off (default, also when missing) / On (1 / Yes also accepted): foam wakes
// behind boats / hovercraft / units in water, bow spray, entry / exit and impact splashes, rings. Drawing only.
Int OptionPreferences::getRemasterWaterWakes()
{
	OptionPreferences::const_iterator it = find("RemasterWaterWakes");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compare("1") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (explosion polish): RemasterRotorWash = Off (default, also when missing) / On (1 / Yes also accepted): dust
// swirling on the ground and spray on water under helicopters that hover or land low. Drawing only.
Int OptionPreferences::getRemasterRotorWash()
{
	OptionPreferences::const_iterator it = find("RemasterRotorWash");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compare("1") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (water): RemasterWaterRainRipples = Off (default, also when missing) / On (1 / Yes also accepted): on maps
// where RemasterRain makes it rain, the new water shows small spreading rings, tiny splash dots and a slightly rougher,
// less mirror-like surface. Drawing only (the water's pixel shader).
Int OptionPreferences::getRemasterWaterCaustics()
{
	OptionPreferences::const_iterator it = find("RemasterWaterCaustics");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compare("1") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (water): RemasterWaterRainRipples (see the header). Drawing only.
Int OptionPreferences::getRemasterWaterRainRipples()
{
	OptionPreferences::const_iterator it = find("RemasterWaterRainRipples");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compare("1") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (water): RemasterWaterRefraction = Off (default, also when missing) / On (1 / Yes also accepted): what is
// seen through the new water (the bed, the shore under water, units wading) wobbles with the waves. Drawing only.
Int OptionPreferences::getRemasterWaterRefraction()
{
	OptionPreferences::const_iterator it = find("RemasterWaterRefraction");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compare("1") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (water): RemasterShoreWaves = Off (default, also when missing) / On (1 / Yes also accepted): small waves
// rolling onto the shores of standing water (foam fronts, run-up and backwash in the new water's shader). Drawing only.
Int OptionPreferences::getRemasterShoreWaves()
{
	OptionPreferences::const_iterator it = find("RemasterShoreWaves");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	return (value.compare("1") == 0 || value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) ? 1 : 0;
}

// 0 Hour Remastered (tank deaths): RemasterTankDeaths = Off (default) / On: client-only tank death effects (turret
// pop-off, burning hulk, secondary blasts). Drawing only, never read by logic.
Int OptionPreferences::getRemasterTankDeaths()
{
	OptionPreferences::const_iterator it = find("RemasterTankDeaths");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("on") == 0 || value.compareNoCase("yes") == 0) {
		return 1;
	}
	return 0;
}

Int OptionPreferences::getRemasterHDTextures()
{
	return remasterOnOffKey(*this, "RemasterHDTextures");
}

// 0 Hour Remastered (F6): RemasterSoftParticles = Off (default) / On: with the native renderer, smoke, dust, fire and other particles
// fade out where they meet the terrain and models instead of being cut by a hard line. Anything else is Off.
Int OptionPreferences::getRemasterSoftParticles()
{
	return remasterOnOffKey(*this, "RemasterSoftParticles");
}

// 0 Hour Remastered (F6): RemasterSoftParticlesFade = 0.05..4 (default 0.5): the fade length as a fraction of each particle's size.
Real OptionPreferences::getRemasterSoftParticlesFade()
{
	return remasterRealKey(*this, "RemasterSoftParticlesFade", 0.5f, 0.05f, 4.0f);
}

// 0 Hour Remastered (F7 chunk 2): RemasterNormalMaps = Off (default) / On: with the native renderer, units and buildings are lit per
// pixel with normal maps derived from their own textures (bricks, panels, rivets catch the light). Anything else is Off.
Int OptionPreferences::getRemasterNormalMaps()
{
	return remasterOnOffKey(*this, "RemasterNormalMaps");
}

// 0 Hour Remastered (F7 chunk 2): RemasterNormalMapStrength = 0..2 (default 1): scales the normal maps' slope.
Real OptionPreferences::getRemasterNormalMapStrength()
{
	return remasterRealKey(*this, "RemasterNormalMapStrength", 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F7 chunk 4): RemasterNormalMapSpecular = 0..1 (default 0 = none): with RemasterNormalMaps on, the sun's
// highlights on units and buildings whose textures have roughness maps.
Real OptionPreferences::getRemasterNormalMapSpecular()
{
	return remasterRealKey(*this, "RemasterNormalMapSpecular", 0.0f, 0.0f, 1.0f);
}

// 0 Hour Remastered (F7 chunk 3): RemasterNormalMapTerrain = Off / On (default): with RemasterNormalMaps on, the terrain gets
// normal maps too (sand ripples, rocks and cliff faces catch the low sun). Only Off turns it off; RemasterNormalMaps Off turns
// everything off.
Int OptionPreferences::getRemasterNormalMapTerrain()
{
	OptionPreferences::const_iterator it = find("RemasterNormalMapTerrain");
	if (it == end())
		return 1;
	AsciiString value = it->second;
	value.trim();
	return (value.compareNoCase("off") == 0 || value.compareNoCase("no") == 0) ? 0 : 1;
}

// 0 Hour Remastered (F8): RemasterWater = Off (default) / On: with the native renderer the water gets depth colour, ripples,
// refraction, a sky reflection and a sun glint. "Enhanced" is accepted for On and "Classic" for Off; anything else is Off.
Int OptionPreferences::getRemasterWater()
{
	OptionPreferences::const_iterator it = find("RemasterWater");
	if (it == end())
		return 0;
	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("enhanced") == 0)
		return 1;
	return remasterOnOffKey(*this, "RemasterWater");
}

// 0 Hour Remastered (F8): RemasterWaterClarity = 0..2 (default 1): how far one sees into the water (0 = opaque at once).
Real OptionPreferences::getRemasterWaterClarity()
{
	return remasterRealKey(*this, "RemasterWaterClarity", 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F8): RemasterWaterWaves = 0..2 (default 1): ripple strength and refraction wobble (0 = a flat mirror).
Real OptionPreferences::getRemasterWaterWaves()
{
	return remasterRealKey(*this, "RemasterWaterWaves", 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F8): RemasterWaterReflectionStrength = 0..2 (default 1 = the physical Fresnel term).
Real OptionPreferences::getRemasterWaterReflectionStrength()
{
	return remasterRealKey(*this, "RemasterWaterReflectionStrength", 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F8 chunk 3): RemasterWaterFoam = 0..2 (default 1): the shore foam band (0 = no foam).
Real OptionPreferences::getRemasterWaterFoam()
{
	return remasterRealKey(*this, "RemasterWaterFoam", 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F8 chunk 3): RemasterWaterReflection = Off (the sky only) | Screen (default) | Planar (not built: Screen).
// Returns 0, 1 or 2; anything not understood is Screen.
Int OptionPreferences::getRemasterWaterReflection()
{
	OptionPreferences::const_iterator it = find("RemasterWaterReflection");
	if (it == end())
		return 1;
	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("off") == 0 || value.compareNoCase("sky") == 0)
		return 0;
	if (value.compareNoCase("planar") == 0)
		return 2;
	return 1;
}

// 0 Hour Remastered (F8 chunk 3): RemasterWaterQuality = Medium (16 screen-reflection steps) | High (32, the default).
// Returns 0 or 1; anything not understood is High.
Int OptionPreferences::getRemasterWaterQuality()
{
	OptionPreferences::const_iterator it = find("RemasterWaterQuality");
	if (it == end())
		return 1;
	AsciiString value = it->second;
	value.trim();
	return value.compareNoCase("medium") == 0 ? 0 : 1;
}

// 0 Hour Remastered (F9): RemasterTAA = Off (default) / On: with the native renderer, temporal anti-aliasing of the opaque 3D world
// (terrain, models, trees, shadows, water); effects, health bars, text and the UI are drawn after it. Anything else is Off.
Int OptionPreferences::getRemasterTAA()
{
	return remasterOnOffKey(*this, "RemasterTAA");
}

// 0 Hour Remastered (shade, plan B): RemasterSmoothShading = Off (default) / On: at load, round parts (wheels, barrels, drums) get
// smooth vertex normals; normals only, client only.
Int OptionPreferences::getRemasterSmoothShading()
{
	return remasterOnOffKey(*this, "RemasterSmoothShading");
}

// 0 Hour Remastered (shade, plan E): RemasterHDModels = Off (default) / On: mount GameData\RemasterModels\*.hdbig (rounder wheels);
// only whitelisted models whose bones and names are byte-identical to the original (ArchiveFileSystem::loadRemasterHDModels).
Int OptionPreferences::getRemasterHDModels()
{
	return remasterOnOffKey(*this, "RemasterHDModels");
}

// 0 Hour Remastered: RemasterHDUnits = Off (default, also when missing) / On: "HD unit models", mount
// GameData\RemasterModels\0HR_HDUnits*.hdbig after the rounder-tyre pack (ArchiveFileSystem::loadRemasterHDUnitsCheck / Mount).
Int OptionPreferences::getRemasterHDUnits()
{
	return remasterOnOffKey(*this, "RemasterHDUnits");
}

// 0 Hour Remastered (F9): RemasterTaaStability = 0..1 (default 0.5): how much history TAA keeps (higher = stiller and smoother).
Real OptionPreferences::getRemasterTaaStability()
{
	return remasterRealKey(*this, "RemasterTaaStability", 0.5f, 0.0f, 1.0f);
}

// 0 Hour Remastered (F9): RemasterTaaSharpen = 0..1 (default 0.25): the sharpen of the picture TAA writes (0 = none).
Real OptionPreferences::getRemasterTaaSharpen()
{
	return remasterRealKey(*this, "RemasterTaaSharpen", 0.25f, 0.0f, 1.0f);
}

// 0 Hour Remastered (draw track, plan A): RemasterSmoothWheels = Off (default) / On: in smooth mode the wheel spin, front-wheel
// steering, cab/trailer turn and tread scroll are drawn between the previous and the current logic frame, like the unit itself.
Int OptionPreferences::getRemasterSmoothWheels()
{
	return remasterOnOffKey(*this, "RemasterSmoothWheels");
}

// 0 Hour Remastered (draw track, plan A): RemasterSmoothAnimations = Off (default) / On: model animations (Gattling barrels, radar dishes,
// doors, infantry) are drawn blended between their two nearest key frames instead of snapping to the nearest one.
Int OptionPreferences::getRemasterSmoothAnimations()
{
	return remasterOnOffKey(*this, "RemasterSmoothAnimations");
}

// 0 Hour Remastered (draw track, plan G): RemasterSuspension = 1..3 (default 1 = the GO look): multiplies the drawn squat, nose dip,
// lean and rock of ground vehicles. Drawing only; the Locomotor values and the logic are unchanged.
Real OptionPreferences::getRemasterSuspension()
{
	return remasterRealKey(*this, "RemasterSuspension", 1.0f, 1.0f, 3.0f);
}

// 0 Hour Remastered (fx track): RemasterLitParticles = Off (default) / On: with the native renderer and the soft particles on, smoke and
// dust are lit by the sun (a brighter sun side, a darker far side) and by the fires and explosions near them. Anything else is Off.
Int OptionPreferences::getRemasterLitParticles()
{
	return remasterOnOffKey(*this, "RemasterLitParticles");
}

// 0 Hour Remastered (fx track): RemasterLitParticlesStrength = 0..1 (default 0.6): how much the sun's direction shades the puffs.
Real OptionPreferences::getRemasterLitParticlesStrength()
{
	return remasterRealKey(*this, "RemasterLitParticlesStrength", 0.6f, 0.0f, 1.0f);
}

// 0 Hour Remastered (fx track): RemasterParticleDensity = 0..2 (default 0): thicker smoke and dust (drawn more opaque; no particle more).
Real OptionPreferences::getRemasterParticleDensity()
{
	return remasterRealKey(*this, "RemasterParticleDensity", 0.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (fx track): RemasterParticleFireLight = 0..4 (default 1): how strongly fires and explosions light the smoke near them.
Real OptionPreferences::getRemasterParticleFireLight()
{
	return remasterRealKey(*this, "RemasterParticleFireLight", 1.0f, 0.0f, 4.0f);
}

// 0 Hour Remastered (fx track): RemasterSceneLights = Off (default) / On: with the native renderer, explosions and fires light the ground,
// units and buildings around them per pixel (on top of the classic light they already give). Anything else is Off.
Int OptionPreferences::getRemasterSceneLights()
{
	return remasterOnOffKey(*this, "RemasterSceneLights");
}

// 0 Hour Remastered (fog track): RemasterFog = 0..1 (default 0 = off): with the native renderer, a natural distance and low height
// haze tinted by the map's own light (the play area round the camera's look-at point stays clear). Anything not understood is 0.
Real OptionPreferences::getRemasterFog()
{
	return remasterRealKey(*this, "RemasterFog", 0.0f, 0.0f, 1.0f);
}

// 0 Hour Remastered (sky track): RemasterSkyDome = Off (default, also when missing) / On: with the native renderer, a sky and
// far land are drawn where the view shows past the map (a tilted camera, the map's edges). Drawing only.
Int OptionPreferences::getRemasterSkyDome()
{
	return remasterOnOffKey(*this, "RemasterSkyDome");
}

// 0 Hour Remastered (heat haze): RemasterHeatHaze = Off (default, also when missing) / On: with the native renderer, the air
// shimmers over fires, burning wrecks, flame weapons, laser beams and missile / jet exhausts. Drawing only.
Int OptionPreferences::getRemasterHeatHaze()
{
	return remasterOnOffKey(*this, "RemasterHeatHaze");
}

// 0 Hour Remastered (smooth track): RemasterAutoTrim = Off (default, also when missing) / On: while the frame rate stays
// below the target, the client leaves out visual extras step by step and brings them back when it recovers. Drawing only.
Int OptionPreferences::getRemasterAutoTrim()
{
	return remasterOnOffKey(*this, "RemasterAutoTrim");
}

// 0 Hour Remastered (fx track): RemasterSceneLightsStrength = 0..4 (default 1): how strong that light is.
Real OptionPreferences::getRemasterSceneLightsStrength()
{
	return remasterRealKey(*this, "RemasterSceneLightsStrength", 1.0f, 0.0f, 4.0f);
}

// 0 Hour Remastered (fx track): RemasterSceneLightsShadows = Off (default) / On: with the scene lights on, units and buildings block
// that light, so they throw short shadows away from a fire or an explosion. Anything else is Off.
Int OptionPreferences::getRemasterSceneLightsShadows()
{
	return remasterOnOffKey(*this, "RemasterSceneLightsShadows");
}

// 0 Hour Remastered (fx track): RemasterSteadyLightPulses = Off (default) / On: explosion and fire flashes (the game's light pulses)
// fade once per logic frame instead of once per drawn frame, so they last as long as designed at a high frame rate. Anything else is Off.
Int OptionPreferences::getRemasterSteadyLightPulses()
{
	return remasterOnOffKey(*this, "RemasterSteadyLightPulses");
}

// 0 Hour Remastered (F6): RemasterSoftParticlesStreaks = Off / On (default): missile and jet trails soften too. Only Off turns it off.
Int OptionPreferences::getRemasterSoftParticlesStreaks()
{
	OptionPreferences::const_iterator it = find("RemasterSoftParticlesStreaks");
	if (it == end())
		return 1;
	AsciiString value = it->second;
	value.trim();
	return (value.compareNoCase("off") == 0 || value.compareNoCase("no") == 0) ? 0 : 1;
}

// 0 Hour Remastered (W5/F5 chunk 3): RemasterShadowSoftness = 0..2 (default 1): the penumbra's scale; 0 = a thin anti-aliased edge,
// 1 = soft at the end of long shadows and sharp where objects meet the ground (contact-hardening), 2 = twice as soft.
Real OptionPreferences::getRemasterShadowSoftness()
{
	return remasterRealKey(*this, "RemasterShadowSoftness", 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F4 chunk 2): RemasterSSAO = Off (default) / Low / High: the native renderer's screen-space ambient occlusion
// (needs the native renderer's extension version 17; client only). Anything not understood is Off.
Int OptionPreferences::getRemasterSSAO()
{
	OptionPreferences::const_iterator it = find("RemasterSSAO");
	if (it == end())
		return 0;

	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("low") == 0) {
		return 1;
	}
	if (value.compareNoCase("high") == 0 || value.compareNoCase("on") == 0) {
		return 2;
	}
	return 0;
}

// 0 Hour Remastered (F4 chunk 2): RemasterSSAOStrength = 0..2 (default 1); anything not understood or out of range is the default.
Real OptionPreferences::getRemasterSSAOStrength()
{
	OptionPreferences::const_iterator it = find("RemasterSSAOStrength");
	if (it == end())
		return 1.0f;
	AsciiString value = it->second;
	value.trim();
	return remasterStrictRealKey(value.str(), 1.0f, 0.0f, 2.0f);
}

// 0 Hour Remastered (F4 chunk 2): RemasterSSAORadius = 4..32 world units (default 12): the occlusion's reach; anything not understood
// or out of range is the default.
Real OptionPreferences::getRemasterSSAORadius()
{
	OptionPreferences::const_iterator it = find("RemasterSSAORadius");
	if (it == end())
		return 12.0f;
	AsciiString value = it->second;
	value.trim();
	return remasterStrictRealKey(value.str(), 12.0f, 4.0f, 32.0f);
}

// 0 Hour Remastered (W4/F2): RemasterRenderScale = 1.0 (default, off) .. 2.0: the native DX11 renderer draws the world's 3D
// scene at that multiple of the window size and downsamples it before the UI (supersampling). A value below 1 or one that
// is not a number means 1.0, above 2 means 2.0.
Real OptionPreferences::getRemasterRenderScale()
{
	OptionPreferences::const_iterator it = find("RemasterRenderScale");
	if (it == end())
		return 1.0f;

	Real scale = (Real) atof(it->second.str());
	if (!(scale >= 1.0f))
		return 1.0f;
	if (scale > 2.0f)
		return 2.0f;
	return scale;
}

AsciiString OptionPreferences::getRemasterRenderer()
{
	OptionPreferences::const_iterator it = find("RemasterRenderer");
	if (it == end())
		return AsciiString::TheEmptyString;

	AsciiString renderer = it->second;
	renderer.trim();
	renderer.toLower();
	return renderer;
}

AsciiString OptionPreferences::getRemasterD3D8Library()
{
	OptionPreferences::const_iterator it = find("RemasterD3D8Library");
	if (it == end())
		return AsciiString::TheEmptyString;

	AsciiString path = it->second;
	path.trim();
	return path;
}

Int OptionPreferences::getRemasterMaxFPS()
{
	OptionPreferences::const_iterator it = find("RemasterMaxFPS");
	if (it == end())
		return 60;

	return clampRemasterMaxFPS(atoi(it->second.str()));
}

Int OptionPreferences::clampRemasterMaxFPS(Int fps)
{
	// 0 means uncapped. Anything else is at least the 60 Hz logic rate (a lower render
	// rate would slow the game down) and at most 1000.
	if (fps <= 0)
		return 0;
	if (fps < 60)
		return 60;
	if (fps > 1000)
		return 1000;
	return fps;
}

Int OptionPreferences::getSystemTimeFontSize()
{
	OptionPreferences::const_iterator it = find("SystemTimeFontSize");
	if (it == end())
		return 8;

	Int fontSize = atoi(it->second.str());
	if (fontSize < 0)
	{
		fontSize = 0;
	}
	return fontSize;
}

Int OptionPreferences::getGameTimeFontSize()
{
	OptionPreferences::const_iterator it = find("GameTimeFontSize");
	if (it == end())
		return 8;

	Int fontSize = atoi(it->second.str());
	if (fontSize < 0)
	{
		fontSize = 0;
	}
	return fontSize;
}

Int OptionPreferences::getPlayerInfoListFontSize()
{
	OptionPreferences::const_iterator it = find("PlayerInfoListFontSize");
	if (it == end())
		return 8;

	Int fontSize = atoi(it->second.str());
	if (fontSize < 0)
	{
		fontSize = 0;
	}
	return fontSize;
}

Real OptionPreferences::getResolutionFontAdjustment()
{
	OptionPreferences::const_iterator it = find("ResolutionFontAdjustment");
	if (it == end())
		return -1.0f;

	Real fontScale = (Real)atof(it->second.str()) / 100.0f;
	if (fontScale < 0.0f)
	{
		fontScale = -1.0f;
	}
	return fontScale;
}

Bool OptionPreferences::getShowMoneyPerMinute() const
{
	OptionPreferences::const_iterator it = find("ShowMoneyPerMinute");
	if (it == end())
		return TheGlobalData->m_showMoneyPerMinute;

	if (stricmp(it->second.str(), "yes") == 0)
	{
		return TRUE;
	}
	return FALSE;
}

Real OptionPreferences::getGameWindowTransitionSpeedMultiplier() const
{
	OptionPreferences::const_iterator it = find("GameWindowTransitionSpeedMultiplier");
	if (it == end())
		return 2.5f;

	Real speed = (Real) atof(it->second.str());
	return clamp(1.0f, speed, 1000.0f);
}

Real OptionPreferences::getCameraRotateSpeedMultiplier() const
{
	OptionPreferences::const_iterator it = find("CameraRotateSpeedMultiplier");
	if (it == end())
		return 1.0f;

	Real multiplier = (Real) atof(it->second.str());
	return clamp(0.1f, multiplier, 10.0f);
}

Real OptionPreferences::getCameraPitchSpeedMultiplier() const
{
	OptionPreferences::const_iterator it = find("CameraPitchSpeedMultiplier");
	if (it == end())
		return 1.0f;

	Real multiplier = (Real) atof(it->second.str());
	return clamp(0.1f, multiplier, 10.0f);
}

// 0 Hour Remastered (comfort options, camera): RemasterCameraPitch = camera tilt in degrees (20..85) and
// RemasterScrollSpeed = scroll speed in percent (25..400), handed on as written; GameClient/RemasterCamera.h reads them
// strictly (missing, unreadable or out of range = the classic camera). RemasterEvenScroll = Off (default) / On.
// The view and the scroll code use them; game logic never does.
AsciiString OptionPreferences::getRemasterCameraPitch() const
{
	OptionPreferences::const_iterator it = find("RemasterCameraPitch");
	if (it == end())
		return AsciiString::TheEmptyString;
	AsciiString value = it->second;
	value.trim();
	return value;
}

AsciiString OptionPreferences::getRemasterScrollSpeed() const
{
	OptionPreferences::const_iterator it = find("RemasterScrollSpeed");
	if (it == end())
		return AsciiString::TheEmptyString;
	AsciiString value = it->second;
	value.trim();
	return value;
}

Int OptionPreferences::getRemasterEvenScroll()
{
	return remasterOnOffKey(*this, "RemasterEvenScroll");
}

// 0 Hour Remastered (explosion polish, camera shake): RemasterCameraShake = Off (default, also when missing) / On: big nearby
// blasts push the drawing camera with a smooth, quickly dying sway in place of the classic jitter. RemasterCameraShakeStrength
// = 0..200 percent, handed on as written (GameClient/RemasterCameraShake.h reads it strictly; missing or unreadable = 100).
// Only the view uses them; game logic never does.
Int OptionPreferences::getRemasterCameraShake()
{
	return remasterOnOffKey(*this, "RemasterCameraShake");
}

AsciiString OptionPreferences::getRemasterCameraShakeStrength() const
{
	OptionPreferences::const_iterator it = find("RemasterCameraShakeStrength");
	if (it == end())
		return AsciiString::TheEmptyString;
	AsciiString value = it->second;
	value.trim();
	return value;
}

// 0 Hour Remastered (smooth shroud): RemasterSmoothShroud = Off (default, also when missing) / On: the edge between seen,
// fogged and black shroud is drawn soft and rounded in place of cell squares. Drawing only.
Int OptionPreferences::getRemasterSmoothShroud()
{
	return remasterOnOffKey(*this, "RemasterSmoothShroud");
}

// Zero Hour Remastered (sharp interface): RemasterSharpHUD = Off (default, also when missing) / On: health bars, rank
// chevrons and pips are drawn sharp and sized with the screen. RemasterHUDScale = their size in percent (50..300, 100
// when missing), handed on as written; GameClient/RemasterSharpHUD.h reads it. Drawing only.
Int OptionPreferences::getRemasterSharpHUD()
{
	return remasterOnOffKey(*this, "RemasterSharpHUD");
}

// Zero Hour Remastered (modern menus): RemasterModernMenu = On (default, also when missing) / Off. On: shell menu buttons keep
// their proportions (end caps scale with the button height, middle stretched once), hover fades in, the grid frame
// (image MainMenuRuler) is drawn sharp at screen resolution, and shell button/title text uses Bahnschrift. Drawing only.
Int OptionPreferences::getRemasterModernMenu()
{
	OptionPreferences::const_iterator it = find("RemasterModernMenu");
	if (it == end())
		return 1;
	AsciiString value = it->second;
	value.trim();
	return (value.compareNoCase("off") == 0 || value.compareNoCase("no") == 0 || value.compareNoCase("0") == 0) ? 0 : 1;
}

AsciiString OptionPreferences::getRemasterHUDScale() const
{
	OptionPreferences::const_iterator it = find("RemasterHUDScale");
	if (it == end())
		return AsciiString::TheEmptyString;
	AsciiString value = it->second;
	value.trim();
	return value;
}

// 0 Hour Remastered (battle scars): RemasterBattleScars = Off (default, also when missing) / On: the scorch marks on the
// ground last far longer, fade slowly, there can be many more and their shapes vary with the blast. Drawing only.
Int OptionPreferences::getRemasterBattleScars()
{
	return remasterOnOffKey(*this, "RemasterBattleScars");
}

// 0 Hour Remastered (battle scars): RemasterBattleScarsLife = how many seconds of game time a mark lasts (the last 40% is
// the slow fade), 30..7200, default 900; 0 = marks never fade (only the count limit removes them).
Real OptionPreferences::getRemasterBattleScarsLife()
{
	OptionPreferences::const_iterator it = find("RemasterBattleScarsLife");
	if (it == end())
		return 900.0f;
	const Real v = (Real)atof(it->second.str());
	if (!(v > 0.0f))
		return 0.0f;
	return v < 30.0f ? 30.0f : (v > 7200.0f ? 7200.0f : v);
}

// 0 Hour Remastered (battle scars): RemasterBattleScarsMax = the most marks kept at once, 100..4000, default 1500.
Int OptionPreferences::getRemasterBattleScarsMax()
{
	OptionPreferences::const_iterator it = find("RemasterBattleScarsMax");
	if (it == end())
		return 1500;
	const Int v = atoi(it->second.str());
	return v < 100 ? 100 : (v > 4000 ? 4000 : v);
}
