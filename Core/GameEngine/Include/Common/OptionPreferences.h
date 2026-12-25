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
// FILE: OptionPreferences.h
// Author: Matthew D. Campbell, April 2002
// Description: Saving/Loading of option preferences
///////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "WW3D2/ww3d.h"
#include "WW3D2/texturefilter.h"

#include "Common/UserPreferences.h"

typedef UnsignedInt CursorCaptureMode;
typedef UnsignedInt ScreenEdgeScrollMode;

//-----------------------------------------------------------------------------
// OptionsPreferences options menu class
//-----------------------------------------------------------------------------
class OptionPreferences : public UserPreferences
{
public:
	OptionPreferences();
	virtual ~OptionPreferences() override;

	enum AntiAliasingMode CPP_11(: Int)
	{
		AntiAliasingMode_OFF = 0,
		AntiAliasingMode_MSAA_2X,
		AntiAliasingMode_MSAA_4X,
		AntiAliasingMode_MSAA_8X,
		AntiAliasingMode_Count
	};

	Bool loadFromIniFile();

	WW3D::MultiSampleModeEnum getAntiAliasing() const;
	TextureFilterClass::TextureFilterMode getTextureFilterMode() const;
	TextureFilterClass::AnisotropicFilterMode getTextureAnisotropyLevel() const;
	UnsignedInt getLANIPAddress();
	UnsignedInt getOnlineIPAddress();
	void setLANIPAddress(AsciiString IP);
	void setOnlineIPAddress(AsciiString IP);
	void setLANIPAddress(UnsignedInt IP);
	void setOnlineIPAddress(UnsignedInt IP);
	Bool getArchiveReplaysEnabled() const;
	Bool getAlternateMouseModeEnabled();
	Bool getRightMouseScrollWithAlternateMouseEnabled() const;
	Bool getRetaliationModeEnabled();
	Bool getDoubleClickAttackMoveEnabled();
	Int getJpegQuality() const;
	Real getScrollFactor();
	Bool getDrawScrollAnchor();
	Bool getMoveScrollAnchor();
	Bool getCursorCaptureEnabledInWindowedGame() const;
	Bool getCursorCaptureEnabledInWindowedMenu() const;
	Bool getCursorCaptureEnabledInFullscreenGame() const;
	Bool getCursorCaptureEnabledInFullscreenMenu() const;
	CursorCaptureMode getCursorCaptureMode() const;
	Bool getScreenEdgeScrollEnabledInWindowedApp() const;
	Bool getScreenEdgeScrollEnabledInFullscreenApp() const;
	ScreenEdgeScrollMode getScreenEdgeScrollMode() const;
	Int getFirewallBehavior();
	Short getFirewallPortAllocationDelta();
	UnsignedShort getFirewallPortOverride();
	Bool getFirewallNeedToRefresh();
	Bool usesSystemMapDir();
	AsciiString getPreferred3DProvider();
	AsciiString getSpeakerType();
	Real getSoundVolume();
	Real get3DSoundVolume();
	Real getSpeechVolume();
	Real getMusicVolume();
	Real getMoneyTransactionVolume() const;
	Bool getPlayAudioInBackground() const;
	Bool saveCameraInReplays();
	Bool useCameraInReplays();
	Bool getPlayerObserverEnabled() const;
	Int getStaticGameDetail();
	Int getIdealStaticGameDetail();
	Real getGammaValue();
	Int getTextureReduction();
	void getResolution(Int *xres, Int *yres);
	Bool get3DShadowsEnabled();
	Bool get2DShadowsEnabled();
	Bool getCloudShadowsEnabled();
	Bool getLightmapEnabled();
	Bool getSmoothWaterEnabled();
	Bool getTreesEnabled();
	Bool getExtraAnimationsDisabled();
	Bool getUseHeatEffects();
	Bool getDynamicLODEnabled();
	Bool getFPSLimitEnabled();
	Bool getBuildingOcclusionEnabled();
	Int getParticleCap();

	Int getCampaignDifficulty();
	void setCampaignDifficulty(Int diff);

	Int getNetworkLatencyFontSize();
	Int getRenderFpsFontSize();
	Bool getRemasterSmoothMotion(); ///< 0 Hour Remastered: RemasterSmoothMotion = yes/no (default no)
	Int getRemasterMaxFPS(); ///< 0 Hour Remastered: RemasterMaxFPS = n (default 60, 0 = uncapped, otherwise at least 60)
	static Int clampRemasterMaxFPS(Int fps); ///< 0 = uncapped, else clamped to [60, 1000]
	Bool getRemasterShowLowFPS(); ///< 0 Hour Remastered: RemasterShowLowFPS = yes/no (default no)
	Bool getRemasterVSync(); ///< 0 Hour Remastered: RemasterVSync = yes/no (default no): the native DX11 renderer waits for the refresh
	Bool getRemasterHDR(); ///< 0 Hour Remastered: RemasterHDR = yes/no (default no): the native DX11 renderer draws the world into a float (HDR) target (W3)
	Int getRemasterPostAA(); ///< 0 Hour Remastered: RemasterPostAA = Off/FXAA/SMAA (default Off; 0/1/2): the native DX11 renderer anti-aliases the world before the UI (F1)
	Int getRemasterTonemap(); ///< 0 Hour Remastered: RemasterTonemap = Off/ACES/Film (default Off; 0/1/2): the native DX11 renderer tone-maps the HDR world before the UI (F3; Film = the filmic look the user picked, "Film 0.5")
	Real getRemasterTonemapStrength(); ///< 0 Hour Remastered: RemasterTonemapStrength = 0..1 (absent: -1 = the curve's default, 1 for ACES, 0.5 for Film): the curve blended with the plain clamp (F3)
	Real getRemasterFilmExposure(); ///< 0 Hour Remastered: RemasterFilmExposure = -2..2 stops (absent: -1000 = the curve's default, +0.3 for Film): the filmic curve's exposure (F3 chunk 5)
	Real getRemasterEveningSun(); ///< 0 Hour Remastered: RemasterEveningSun = 0..1 (absent: 0 = off): the low evening sun (look track, render only)
	Real getRemasterCloudShadows(); ///< 0 Hour Remastered: RemasterCloudShadows = 0..1 (absent: 0 = off): moving cloud shadows (look track, render only)
	Real getRemasterGrade(); ///< 0 Hour Remastered: RemasterGrade = 0..1 (absent: 0 = off): the stronger colour grade after the curve (look track)
	Real getRemasterFilmToe(); ///< 0 Hour Remastered: RemasterFilmToe = 0..1 (absent: -1000 = the curve's default, 0.75 for Film): the filmic curve's toe lift (F3 chunk 5)
	Real getRemasterBloomScatter(); ///< 0 Hour Remastered: RemasterBloomScatter = 0.5..2 (default 1 = neutral): the bloom's weight per coarser level (F3 chunk 5)
	Int getRemasterShadows(); ///< 0 Hour Remastered: RemasterShadows = Off (default) / On: the sun shadow map instead of the classic shadows (W5/F5)
	Int getRemasterShadowQuality(); ///< 0 Hour Remastered: RemasterShadowQuality = Medium / High (default) / Ultra (0 / 1 / 2): the shadow map's size (W5/F5)
	Real getRemasterShadowDarkness(); ///< 0 Hour Remastered: RemasterShadowDarkness = 0..1.5 (default 1): the shadow map's strength (W5/F5)
	Real getRemasterShadowSoftness(); ///< 0 Hour Remastered: RemasterShadowSoftness = 0..2 (default 1): the shadow map's penumbra scale (W5/F5 chunk 3)
	Int getRemasterShadowModel(); ///< 0 Hour Remastered: RemasterShadowDarkness = Physical [0..1.5] gives 1 (the physical model), anything else 0 (W5/F5 chunk 4)
	Real getRemasterShadowLength(); ///< 0 Hour Remastered: RemasterShadowLength = 0.5..2 (default 1): the shadows' length (W5/F5 chunk 4)
	Int getRemasterShadowInfantryDecals(); ///< 0 Hour Remastered: RemasterShadowInfantryDecals = Off (default) / On (W5/F5 chunk 4)
	Int getRemasterShadowTerrain(); ///< 0 Hour Remastered: RemasterShadowTerrain = Off (default) / On: the terrain casts (W5/F5 chunk 4)
	Int getRemasterSkipIntro(); ///< 0 Hour Remastered: RemasterSkipIntro = Off (default, also when missing) / On: no start-up logos. Client only
	Int getRemasterLogoIntro(); ///< 0 Hour Remastered: RemasterLogoIntro = Off (default, also when missing) / On: our logo movie at game start. Client only
	Int getRemasterMasterVolume(); ///< 0 Hour Remastered: RemasterMasterVolume = 0..100 (default 100, also when missing): overall loudness. Sound output only
	Int getRemasterHDTextures(); ///< 0 Hour Remastered: RemasterHDTextures = Off (default) / On: mount the HD texture archives (Phase 6)
	Int getRemasterBuildingDebris(); ///< 0 Hour Remastered: RemasterBuildingDebris = Off (default) / On: client-only debris chunks from destroyed buildings
	Int getRemasterRagdolls(); ///< 0 Hour Remastered: RemasterRagdolls = Off (default) / On: draw-only limp bodies for dying infantry
	Int getRemasterMineFix(); ///< 0 Hour Remastered: RemasterMineFix = No (default) / Yes: mine fix in single-player skirmish (RemasterRules)
	Int getRemasterRain(); ///< 0 Hour Remastered: RemasterRain = 0 off (default) / 1 some maps / 2 always (Off / Some / Always accepted): rain, drawing only
	Int getRemasterSnowFX(); ///< 0 Hour Remastered: RemasterSnowFX = 0 (default) / 1 (also On / Yes): upgraded layered snow where the map snows (drawing only)
	Int getRemasterWaterCaustics(); ///< 0 Hour Remastered: RemasterWaterCaustics = Off (default, also when missing) / On (1 / Yes): sunlight patterns on the bed of shallow water (drawing only)
	Int getRemasterShoreWaves(); ///< 0 Hour Remastered: RemasterShoreWaves = Off (default, also when missing) / On (1 / Yes): small waves rolling onto the shores (drawing only)
	Int getRemasterWaterRefraction(); ///< 0 Hour Remastered: RemasterWaterRefraction = Off (default, also when missing) / On (1 / Yes): the bed and things under the water wobble with the waves (drawing only)
	Int getRemasterWaterWakes(); ///< 0 Hour Remastered: RemasterWaterWakes = Off (default, also when missing) / On (1 / Yes): wakes and splashes on water (drawing only)
	Int getRemasterRotorWash(); ///< 0 Hour Remastered: RemasterRotorWash = Off (default, also when missing) / On (1 / Yes): dust and spray under low helicopters (drawing only)
	Int getRemasterWaterRainRipples(); ///< 0 Hour Remastered: RemasterWaterRainRipples = Off (default, also when missing) / On (1 / Yes): rain rings and splash dots on the new water of rainy maps (drawing only)
	Int getRemasterGlowTracers(); ///< 0 Hour Remastered: RemasterGlowTracers = Off (default, also when missing) / On: glowing bullet tracers (hotter core, soft streak of light). Drawing only
	Int getRemasterSkyAmbient(); ///< 0 Hour Remastered: RemasterSkyAmbient = Off (default, also when missing) / On: sky / ground hemisphere ambient light on lit models. Drawing only
	Int getRemasterAlphaToCoverage(); ///< 0 Hour Remastered: RemasterAlphaToCoverage = Off (default, also when missing) / On: alpha-to-coverage on fences, foliage and other cut-out textures (MSAA). Drawing only
	Int getRemasterTeamGlow(); ///< 0 Hour Remastered: RemasterTeamGlow = Off (default, also when missing) / On: a soft glow of the team colour on team-colour parts, feeding the bloom. Drawing only
	Int getRemasterGroundParticles(); ///< 0 Hour Remastered: RemasterGroundParticles = Off (default, also when missing) / On: ground-aligned particles follow the shape of the terrain. Drawing only
	Int getRemasterBlowingSand(); ///< 0 Hour Remastered (wind): RemasterBlowingSand = Off (default, also when missing) / On: sand (snow) wisps blow along the ground on desert (snow) maps. Drawing only
	Int getRemasterSmokeShadows(); ///< 0 Hour Remastered (smoke shadows): RemasterSmokeShadows = Off (default, also when missing) / On: thick smoke throws soft faint shadows. Drawing only
	Int getRemasterSmokeCap(); ///< 0 Hour Remastered (smoke budget): RemasterSmokeCap = Off (default, also when missing) / On: smoke particles get an extra budget past the particle cap. Client particles only
	Int getRemasterRoadWheels(); ///< 0 Hour Remastered: RemasterRoadWheels = Off (default) / On: draw-only turning road wheels on tanks
	Int getRemasterTankDeaths();  ///< 0 Hour Remastered: RemasterTankDeaths = Off (default) / On: draw-only tank death effects (turret pop-off, burning hulk, secondary blasts)
	Int getRemasterBattleScars(); ///< 0 Hour Remastered: RemasterBattleScars = Off (default, also when missing) / On: lasting scorch marks (many more, slow fade, varied shapes). Drawing only
	Int getRemasterSmoothShroud(); ///< 0 Hour Remastered: RemasterSmoothShroud = Off (default, also when missing) / On: smooth fog-of-war edge. Drawing only
	Int getRemasterSharpHUD();	///< Zero Hour Remastered: RemasterSharpHUD = Off (default, also when missing) / On: sharp, screen-sized on-unit markers and interface art. Drawing only
	Int getRemasterClassicHealthBars();	///< Zero Hour Remastered: RemasterClassicHealthBars = Off (default, also when missing: GO 2026.12.4's unit health bars) / On: our old health bars, pips and chevrons. Drawing only
	Int getRemasterModernMenu();	///< Zero Hour Remastered: RemasterModernMenu = On (default, also when missing) / Off: modern shell menu drawing (sharp buttons, hover fade, grid frame, Bahnschrift). Drawing only
	AsciiString getRemasterHUDScale() const;	///< Zero Hour Remastered: RemasterHUDScale = size of the on-unit markers in percent (50..300, 100 when missing), as written. Drawing only
	Real getRemasterBattleScarsLife(); ///< 0 Hour Remastered: RemasterBattleScarsLife = seconds a scorch mark lasts, 30..7200 (default 900; 0 = never fades)
	Int getRemasterBattleScarsMax(); ///< 0 Hour Remastered: RemasterBattleScarsMax = the most scorch marks kept, 100..4000 (default 1500)
	Int getRemasterUpgradeParts(); ///< 0 Hour Remastered: RemasterUpgradeParts = Off (default) / On: draw-only upgrade parts on units
	Int getRemasterSoftParticles(); ///< 0 Hour Remastered: RemasterSoftParticles = Off (default) / On: particles fade where they meet the scene (F6)
	Real getRemasterSoftParticlesFade(); ///< 0 Hour Remastered: RemasterSoftParticlesFade = 0.05..4 (default 0.5): the fade length per particle size (F6)
	Int getRemasterNormalMaps(); ///< 0 Hour Remastered: RemasterNormalMaps = Off (default) / On: units and buildings lit per pixel with normal maps (F7)
	Real getRemasterNormalMapStrength(); ///< 0 Hour Remastered: RemasterNormalMapStrength = 0..2 (default 1): the normal maps' slope (F7)
	Real getRemasterNormalMapSpecular(); ///< 0 Hour Remastered: RemasterNormalMapSpecular = 0..1 (default 0): the sun's highlights from roughness maps (F7 chunk 4)
	Int getRemasterNormalMapTerrain(); ///< 0 Hour Remastered: RemasterNormalMapTerrain = Off / On (default): with RemasterNormalMaps on, the terrain too (F7 chunk 3)
	Int getRemasterWater(); ///< 0 Hour Remastered: RemasterWater = Off (default) / On (Classic / Enhanced accepted): the new water (F8)
	Real getRemasterWaterClarity(); ///< 0 Hour Remastered: RemasterWaterClarity = 0..2 (default 1): how far one sees into the water (F8)
	Real getRemasterWaterWaves(); ///< 0 Hour Remastered: RemasterWaterWaves = 0..2 (default 1): ripples and refraction (F8)
	Real getRemasterWaterReflectionStrength(); ///< 0 Hour Remastered: RemasterWaterReflectionStrength = 0..2 (default 1): the reflection (F8)
	Real getRemasterWaterFoam(); ///< 0 Hour Remastered: RemasterWaterFoam = 0..2 (default 1): the shore foam (F8 chunk 3)
	Int getRemasterWaterReflection(); ///< 0 Hour Remastered: RemasterWaterReflection = Off | Screen (default) | Planar (= Screen): 0, 1, 2 (F8 chunk 3)
	Int getRemasterWaterQuality(); ///< 0 Hour Remastered: RemasterWaterQuality = Medium | High (default): 0, 1 (F8 chunk 3)
	Int getRemasterTAA(); ///< 0 Hour Remastered: RemasterTAA = Off (default) / On: temporal anti-aliasing of the opaque 3D world (F9)
	Int getRemasterHDModels(); ///< 0 Hour Remastered: RemasterHDModels = Off (default) / On: mount the replacement models in GameData\RemasterModels (shade, plan E)
	Int getRemasterHDUnits(); ///< 0 Hour Remastered: RemasterHDUnits = Off (default) / On: mount the HD unit models GameData\RemasterModels\0HR_HDUnits*.hdbig after the rounder tyres
	Int getRemasterSmoothShading(); ///< 0 Hour Remastered: RemasterSmoothShading = Off (default) / On: smooth normals on round parts at load (shade, plan B)
	Real getRemasterTaaStability(); ///< 0 Hour Remastered: RemasterTaaStability = 0..1 (default 0.5): how much history TAA keeps (F9)
	Int getRemasterSmoothWheels(); ///< 0 Hour Remastered: RemasterSmoothWheels = Off (default) / On: wheels, steering and treads drawn between logic frames in smooth mode (draw track)
	Int getRemasterSmoothAnimations(); ///< 0 Hour Remastered: RemasterSmoothAnimations = Off (default) / On: model animations blended between key frames (draw track)
	Real getRemasterSuspension(); ///< 0 Hour Remastered: RemasterSuspension = 1..3 (default 1): strength of the drawn vehicle suspension (draw track)
	Real getRemasterTaaSharpen(); ///< 0 Hour Remastered: RemasterTaaSharpen = 0..1 (default 0.25): the sharpen after TAA (F9)
	Int getRemasterLitParticles(); ///< 0 Hour Remastered: RemasterLitParticles = Off (default) / On: lit smoke and dust (fx track)
	Real getRemasterLitParticlesStrength(); ///< 0 Hour Remastered: RemasterLitParticlesStrength = 0..1 (default 0.6) (fx track)
	Real getRemasterParticleDensity(); ///< 0 Hour Remastered: RemasterParticleDensity = 0..2 (default 0): thicker smoke and dust (fx track)
	Real getRemasterParticleFireLight(); ///< 0 Hour Remastered: RemasterParticleFireLight = 0..4 (default 1): fire light on smoke (fx track)
	Int getRemasterSceneLights(); ///< 0 Hour Remastered: RemasterSceneLights = Off (default) / On: explosion and fire light on the world (fx track)
	Real getRemasterSceneLightsStrength(); ///< 0 Hour Remastered: RemasterSceneLightsStrength = 0..4 (default 1) (fx track)
	Real getRemasterFog(); ///< 0 Hour Remastered: RemasterFog = 0..1 (default 0 = off) (fog track)
	Int getRemasterSkyDome(); ///< 0 Hour Remastered: RemasterSkyDome = Off (default, also when missing) / On: a sky and far land where the view shows past the map. Drawing only
	Int getRemasterHeatHaze(); ///< 0 Hour Remastered: RemasterHeatHaze = Off (default, also when missing) / On: shimmering air over fires, flame weapons, beams and exhausts. Drawing only
	Int getRemasterAutoTrim(); ///< 0 Hour Remastered: RemasterAutoTrim = Off (default, also when missing) / On: trim visual extras while the frame rate is low. Drawing only
	Int getRemasterSceneLightsShadows(); ///< 0 Hour Remastered: RemasterSceneLightsShadows = Off (default) / On (fx track)
	Int getRemasterSteadyLightPulses(); ///< 0 Hour Remastered: RemasterSteadyLightPulses = Off (default) / On (fx track)
	Int getRemasterSoftParticlesStreaks(); ///< 0 Hour Remastered: RemasterSoftParticlesStreaks = Off / On (default): trails soften too (F6)
	Int getRemasterSSAO(); ///< 0 Hour Remastered: RemasterSSAO = Off (default) / Low / High (0 / 1 / 2): screen-space ambient occlusion (F4)
	Real getRemasterSSAOStrength(); ///< 0 Hour Remastered: RemasterSSAOStrength = 0..2 (default 1) (F4)
	Real getRemasterSSAORadius(); ///< 0 Hour Remastered: RemasterSSAORadius = 4..32 world units (default 12) (F4)
	Int getRemasterBloom(); ///< 0 Hour Remastered: RemasterBloom = Off/On (default Off; 0/1): the native DX11 renderer adds a glow of the HDR world's bright values before the UI (F3)
	Real getRemasterBloomStrength(); ///< 0 Hour Remastered: RemasterBloomStrength = 0..2 (default 0.6; 0 = no bloom passes) (F3)
	Real getRemasterBloomThreshold(); ///< 0 Hour Remastered: RemasterBloomThreshold = 0.1..16 (default 1: only values the 8-bit world clipped) (F3)
	Real getRemasterRenderScale(); ///< 0 Hour Remastered: RemasterRenderScale = 1.0..2.0 (default 1.0 = off): the native DX11 renderer draws the world's 3D scene at that multiple of the window size and downsamples it before the UI (W4/F2)
	Bool getRemasterCpuSetsCores(); ///< 0 Hour Remastered: RemasterCpuSets = Cores/All (default Cores): with the native renderer the game's threads use one logical processor per physical core (W3b, G56)
	Bool getRemasterDropTextureCopies(); ///< 0 Hour Remastered: RemasterTextureCopies = Drop/Keep (default Drop): the native DX11 renderer frees the CPU copy of textures loaded from files once their D3D11 copy exists (Phase 6 prerequisite 2)
	AsciiString getRemasterRenderer(); ///< 0 Hour Remastered: RemasterRenderer = DX11 (native D3D8on11, the default when missing) | DX8 | DGVOODOO, returned lower case (empty when missing)
	AsciiString getRemasterD3D8Library(); ///< 0 Hour Remastered: RemasterD3D8Library = <d3d8.dll path, relative to the game folder> (default empty)
	Int getSystemTimeFontSize();
	Int getGameTimeFontSize();
	Int getPlayerInfoListFontSize();

	Real getResolutionFontAdjustment();

	Bool getShowMoneyPerMinute() const;

	Real getGameWindowTransitionSpeedMultiplier() const;
	AsciiString getRemasterCameraPitch() const;	///< 0 Hour Remastered: RemasterCameraPitch = camera tilt in degrees, 20..85 (text as written; empty when missing = classic). View only
	AsciiString getRemasterScrollSpeed() const;	///< 0 Hour Remastered: RemasterScrollSpeed = scroll speed in percent, 25..400 (text as written; empty when missing = classic). View only
	Int getRemasterEvenScroll();	///< 0 Hour Remastered: RemasterEvenScroll = Off (default, also when missing) / On: same scroll speed in every direction. View only
	Int getRemasterCameraShake();	///< 0 Hour Remastered: RemasterCameraShake = Off (default, also when missing) / On: smooth camera shake from big nearby blasts. Drawing camera only
	AsciiString getRemasterCameraShakeStrength() const;	///< 0 Hour Remastered: RemasterCameraShakeStrength = 0..200 percent (text as written; empty when missing = 100). Drawing camera only
};
