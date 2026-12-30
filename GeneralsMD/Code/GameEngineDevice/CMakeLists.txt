set(GAMEENGINEDEVICE_SRC
#    Include/MilesAudioDevice/MilesAudioManager.h
#    Include/VideoDevice/Bink/BinkVideoPlayer.h
#    Include/W3DDevice/Common/W3DConvert.h
#    Include/W3DDevice/Common/W3DFunctionLexicon.h
#    Include/W3DDevice/Common/W3DModuleFactory.h
#    Include/W3DDevice/Common/W3DRadar.h
#    Include/W3DDevice/Common/W3DThingFactory.h
#    Include/W3DDevice/GameClient/BaseHeightMap.h
#    Include/W3DDevice/GameClient/camerashakesystem.h
#    Include/W3DDevice/GameClient/FlatHeightMap.h
#    Include/W3DDevice/GameClient/HeightMap.h
#    Include/W3DDevice/GameClient/Module/W3DDebrisDraw.h
#    Include/W3DDevice/GameClient/Module/W3DDefaultDraw.h
#    Include/W3DDevice/GameClient/Module/W3DDependencyModelDraw.h
#    Include/W3DDevice/GameClient/Module/W3DLaserDraw.h
#    Include/W3DDevice/GameClient/Module/W3DModelDraw.h
#    Include/W3DDevice/GameClient/Module/W3DOverlordAircraftDraw.h
#    Include/W3DDevice/GameClient/Module/W3DOverlordTankDraw.h
#    Include/W3DDevice/GameClient/Module/W3DOverlordTruckDraw.h
#    Include/W3DDevice/GameClient/Module/W3DPoliceCarDraw.h
#    Include/W3DDevice/GameClient/Module/W3DProjectileStreamDraw.h
#    Include/W3DDevice/GameClient/Module/W3DPropDraw.h
#    Include/W3DDevice/GameClient/Module/W3DRopeDraw.h
#    Include/W3DDevice/GameClient/Module/W3DScienceModelDraw.h
#    Include/W3DDevice/GameClient/Module/W3DSupplyDraw.h
#    Include/W3DDevice/GameClient/Module/W3DTankDraw.h
#    Include/W3DDevice/GameClient/Module/W3DTankTruckDraw.h
#    Include/W3DDevice/GameClient/Module/W3DTracerDraw.h
#    Include/W3DDevice/GameClient/Module/W3DTreeDraw.h
#    Include/W3DDevice/GameClient/Module/W3DTruckDraw.h
#    Include/W3DDevice/GameClient/TerrainTex.h
#    Include/W3DDevice/GameClient/TileData.h
    Include/W3DDevice/GameClient/W3DAssetManager.h
    Include/W3DDevice/GameClient/W3DBibBuffer.h
    Include/W3DDevice/GameClient/W3DBridgeBuffer.h
    Include/W3DDevice/GameClient/W3DBufferManager.h
    Include/W3DDevice/GameClient/W3DCustomScene.h
#    Include/W3DDevice/GameClient/W3DDebugDisplay.h
#    Include/W3DDevice/GameClient/W3DDebugIcons.h
#    Include/W3DDevice/GameClient/W3DDisplay.h
#    Include/W3DDevice/GameClient/W3DDisplayString.h
#    Include/W3DDevice/GameClient/W3DDisplayStringManager.h
    Include/W3DDevice/GameClient/W3DDynamicLight.h
    Include/W3DDevice/GameClient/W3DFileSystem.h
#    Include/W3DDevice/GameClient/W3DGadget.h
    Include/W3DDevice/GameClient/W3DGameClient.h
#    Include/W3DDevice/GameClient/W3DGameFont.h
#    Include/W3DDevice/GameClient/W3DGameWindow.h
#    Include/W3DDevice/GameClient/W3DGameWindowManager.h
#    Include/W3DDevice/GameClient/W3DGUICallbacks.h
    Include/W3DDevice/GameClient/W3DInGameUI.h
    Include/W3DDevice/GameClient/W3DMirror.h
#    Include/W3DDevice/GameClient/W3DMouse.h
#    Include/W3DDevice/GameClient/W3DParticleSys.h
    Include/W3DDevice/GameClient/W3DPoly.h
    Include/W3DDevice/GameClient/W3DProjectedShadow.h
#    Include/W3DDevice/GameClient/W3DPropBuffer.h
    Include/W3DDevice/GameClient/W3DRemasterBattleScars.h
    Include/W3DDevice/GameClient/W3DRemasterBattleScarsMath.h
    Include/W3DDevice/GameClient/W3DRemasterCaptureList.h
    Include/W3DDevice/GameClient/W3DRemasterHeatHaze.h
    Include/W3DDevice/GameClient/W3DRemasterHeatHazeMath.h
    Include/W3DDevice/GameClient/W3DRemasterDebris.h
    Include/W3DDevice/GameClient/W3DRemasterDebrisSim.h
    Include/W3DDevice/GameClient/W3DRemasterRain.h
    Include/W3DDevice/GameClient/W3DRemasterRainPick.h
    Include/W3DDevice/GameClient/W3DRemasterCraters.h
    Include/W3DDevice/GameClient/W3DRemasterCratersSim.h
    Include/W3DDevice/GameClient/W3DRemasterGasMath.h
    Include/W3DDevice/GameClient/W3DRemasterGasSink.h
    Include/W3DDevice/GameClient/W3DRemasterNewFireMath.h
    Include/W3DDevice/GameClient/W3DRemasterFireArtMath.h
    Include/W3DDevice/GameClient/W3DRemasterNukeCloudMath.h
    Include/W3DDevice/GameClient/W3DRemasterBlastMath.h
    Include/W3DDevice/GameClient/W3DRemasterFuelAir.h
    Include/W3DDevice/GameClient/W3DRemasterFuelAirMath.h
    Include/W3DDevice/GameClient/W3DRemasterNapalmLook.h
    Include/W3DDevice/GameClient/W3DRemasterNapalmLookMath.h
    Include/W3DDevice/GameClient/W3DRemasterEmpMath.h
    Include/W3DDevice/GameClient/W3DRemasterTruckMath.h
    Include/W3DDevice/GameClient/W3DRemasterShockwaves.h
    Include/W3DDevice/GameClient/W3DRemasterShockwavesSim.h
    Include/W3DDevice/GameClient/W3DRemasterWakes.h
    Include/W3DDevice/GameClient/W3DRemasterWakesSim.h
    Include/W3DDevice/GameClient/W3DRemasterRotorWash.h
    Include/W3DDevice/GameClient/W3DRemasterRotorWashSim.h
    Include/W3DDevice/GameClient/W3DRemasterRenderTools.h
    Include/W3DDevice/GameClient/W3DRemasterSnow.h
    Include/W3DDevice/GameClient/W3DRemasterSnowSim.h
    Include/W3DDevice/GameClient/W3DRemasterWind.h
    Include/W3DDevice/GameClient/W3DRemasterWindMath.h
    Include/W3DDevice/GameClient/W3DRemasterClouds.h
    Include/W3DDevice/GameClient/W3DRemasterNightLights.h
    Include/W3DDevice/GameClient/W3DRemasterCloudsMath.h
    Include/W3DDevice/GameClient/W3DRemasterGrass.h
    Include/W3DDevice/GameClient/W3DRemasterDayNight.h
    Include/W3DDevice/GameClient/W3DRemasterDayNightShape.h
    Include/W3DDevice/GameClient/W3DRemasterGrassArt.h
    Include/W3DDevice/GameClient/W3DRemasterGrassMath.h
    Include/W3DDevice/GameClient/W3DRemasterTankDeaths.h
    Include/W3DDevice/GameClient/W3DRemasterTankDeathTable.h
    Include/W3DDevice/GameClient/W3DRemasterTankDeathPoints.h
    Include/W3DDevice/GameClient/W3DRemasterTankDeathsMath.h
    Include/W3DDevice/GameClient/W3DRemasterWrecks.h
    Include/W3DDevice/GameClient/W3DRemasterDisplayMode.h
    Include/W3DDevice/GameClient/W3DRemasterDisplayModeMath.h
    Include/W3DDevice/GameClient/W3DRemasterWrecksMath.h
#    Include/W3DDevice/GameClient/W3DRoadBuffer.h
    Include/W3DDevice/GameClient/W3DScene.h
#    Include/W3DDevice/GameClient/W3DShaderManager.h
    Include/W3DDevice/GameClient/W3DShadow.h
    Include/W3DDevice/GameClient/W3DShroud.h
#    Include/W3DDevice/GameClient/W3DSmudge.h
#    Include/W3DDevice/GameClient/W3DSnow.h
    Include/W3DDevice/GameClient/W3DStatusCircle.h
#    Include/W3DDevice/GameClient/W3DTerrainBackground.h
#    Include/W3DDevice/GameClient/W3DTerrainTracks.h
#    Include/W3DDevice/GameClient/W3DTerrainVisual.h
#    Include/W3DDevice/GameClient/W3DTreeBuffer.h
#    Include/W3DDevice/GameClient/W3DVideoBuffer.h
#    Include/W3DDevice/GameClient/W3DView.h
    Include/W3DDevice/GameClient/W3DVolumetricShadow.h
#    Include/W3DDevice/GameClient/W3DWater.h
#    Include/W3DDevice/GameClient/W3DWaterTracks.h
    Include/W3DDevice/GameClient/W3DWaypointBuffer.h
#    Include/W3DDevice/GameClient/WorldHeightMap.h
    Include/W3DDevice/GameLogic/W3DGameLogic.h
    Include/W3DDevice/GameLogic/W3DGhostObject.h
    Include/W3DDevice/GameLogic/W3DTerrainLogic.h
#    Include/Win32Device/Common/Win32GameEngine.h
#    Include/Win32Device/Common/Win32LocalFile.h
#    Include/Win32Device/Common/Win32LocalFileSystem.h
#    Include/Win32Device/GameClient/Win32DIKeyboard.h
#    Include/Win32Device/GameClient/Win32DIMouse.h
#    Include/Win32Device/GameClient/Win32Mouse.h
#    Source/MilesAudioDevice/MilesAudioManager.cpp
#    Source/VideoDevice/Bink/BinkVideoPlayer.cpp
#    Source/W3DDevice/Common/System/W3DFunctionLexicon.cpp
#    Source/W3DDevice/Common/System/W3DRadar.cpp
#    Source/W3DDevice/Common/Thing/W3DModuleFactory.cpp
#    Source/W3DDevice/Common/Thing/W3DThingFactory.cpp
#    Source/W3DDevice/Common/W3DConvert.cpp
#    Source/W3DDevice/GameClient/BaseHeightMap.cpp
#    Source/W3DDevice/GameClient/camerashakesystem.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DDebrisDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DDefaultDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DDependencyModelDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DLaserDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DModelDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DOverlordAircraftDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DOverlordTankDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DOverlordTruckDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DPoliceCarDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DProjectileStreamDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DPropDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DRopeDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DScienceModelDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DSupplyDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DTankDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DTankTruckDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DTracerDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DTreeDraw.cpp
#    Source/W3DDevice/GameClient/Drawable/Draw/W3DTruckDraw.cpp
#    Source/W3DDevice/GameClient/FlatHeightMap.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DCheckBox.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DComboBox.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DHorizontalSlider.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DListBox.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DProgressBar.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DPushButton.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DRadioButton.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DStaticText.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DTabControl.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DTextEntry.cpp
#    Source/W3DDevice/GameClient/GUI/Gadget/W3DVerticalSlider.cpp
#    Source/W3DDevice/GameClient/GUI/GUICallbacks/W3DControlBar.cpp
#    Source/W3DDevice/GameClient/GUI/GUICallbacks/W3DMainMenu.cpp
#    Source/W3DDevice/GameClient/GUI/W3DGameFont.cpp
#    Source/W3DDevice/GameClient/GUI/W3DGameWindow.cpp
#    Source/W3DDevice/GameClient/GUI/W3DGameWindowManager.cpp
#    Source/W3DDevice/GameClient/HeightMap.cpp
    Source/W3DDevice/GameClient/Shadow/W3DBufferManager.cpp
    Source/W3DDevice/GameClient/Shadow/W3DProjectedShadow.cpp
    Source/W3DDevice/GameClient/Shadow/W3DShadow.cpp
    Source/W3DDevice/GameClient/Shadow/W3DVolumetricShadow.cpp
#    Source/W3DDevice/GameClient/TerrainTex.cpp
#    Source/W3DDevice/GameClient/TileData.cpp
    Source/W3DDevice/GameClient/W3DAssetManager.cpp
    Source/W3DDevice/GameClient/W3DBibBuffer.cpp
    Source/W3DDevice/GameClient/W3DBridgeBuffer.cpp
#    Source/W3DDevice/GameClient/W3DDebugDisplay.cpp
#    Source/W3DDevice/GameClient/W3DDebugIcons.cpp
#    Source/W3DDevice/GameClient/W3DDisplay.cpp
#    Source/W3DDevice/GameClient/W3DDisplayString.cpp
#    Source/W3DDevice/GameClient/W3DDisplayStringManager.cpp
    Source/W3DDevice/GameClient/W3DDynamicLight.cpp
    Source/W3DDevice/GameClient/W3DFileSystem.cpp
    Source/W3DDevice/GameClient/W3DGameClient.cpp
    Source/W3DDevice/GameClient/W3DInGameUI.cpp
#    Source/W3DDevice/GameClient/W3DMouse.cpp
#    Source/W3DDevice/GameClient/W3DParticleSys.cpp
    Source/W3DDevice/GameClient/W3DPoly.cpp
    Source/W3DDevice/GameClient/W3DRemasterCaptureList.cpp
    Source/W3DDevice/GameClient/W3DRemasterDebris.cpp
    Source/W3DDevice/GameClient/W3DRemasterRain.cpp
    Source/W3DDevice/GameClient/W3DRemasterCraters.cpp
    Source/W3DDevice/GameClient/W3DRemasterGasClouds.cpp
    Source/W3DDevice/GameClient/W3DRemasterGasSink.cpp
    Source/W3DDevice/GameClient/W3DRemasterNewFire.cpp
    Source/W3DDevice/GameClient/W3DRemasterFuelAir.cpp
    Source/W3DDevice/GameClient/W3DRemasterNapalmLook.cpp
    Source/W3DDevice/GameClient/W3DRemasterNukeCloud.cpp
    Source/W3DDevice/GameClient/W3DRemasterPulse.cpp
    Source/W3DDevice/GameClient/W3DRemasterShockwaves.cpp
    Source/W3DDevice/GameClient/W3DRemasterWakes.cpp
    Source/W3DDevice/GameClient/W3DRemasterRotorWash.cpp
    Source/W3DDevice/GameClient/W3DRemasterRenderTools.cpp
    Source/W3DDevice/GameClient/W3DRemasterSnow.cpp
    Source/W3DDevice/GameClient/W3DRemasterWind.cpp
    Source/W3DDevice/GameClient/W3DRemasterWindDrift.cpp
    Source/W3DDevice/GameClient/W3DRemasterSmokeShadow.cpp
    Source/W3DDevice/GameClient/W3DRemasterClouds.cpp
    Source/W3DDevice/GameClient/W3DRemasterNightLights.cpp
    Source/W3DDevice/GameClient/W3DRemasterGrass.cpp
    Source/W3DDevice/GameClient/W3DRemasterDayNight.cpp
    Source/W3DDevice/GameClient/W3DRemasterBattleScars.cpp
    Source/W3DDevice/GameClient/W3DRemasterHeatHaze.cpp
    Source/W3DDevice/GameClient/W3DRemasterTankDeaths.cpp
    Source/W3DDevice/GameClient/W3DRemasterWrecks.cpp
    Source/W3DDevice/GameClient/W3DRemasterDisplayMode.cpp
    Source/W3DDevice/GameClient/W3DRemasterSharpHUD.cpp
#    Source/W3DDevice/GameClient/W3DPropBuffer.cpp
#    Source/W3DDevice/GameClient/W3DRoadBuffer.cpp
    Source/W3DDevice/GameClient/W3DScene.cpp
#    Source/W3DDevice/GameClient/W3DShaderManager.cpp
    Source/W3DDevice/GameClient/W3DShroud.cpp
#    Source/W3DDevice/GameClient/W3DSmudge.cpp
#    Source/W3DDevice/GameClient/W3DSnow.cpp
    Source/W3DDevice/GameClient/W3DStatusCircle.cpp
#    Source/W3DDevice/GameClient/W3DTerrainBackground.cpp
#    Source/W3DDevice/GameClient/W3DTerrainTracks.cpp
#    Source/W3DDevice/GameClient/W3DTerrainVisual.cpp
#    Source/W3DDevice/GameClient/W3DTreeBuffer.cpp
#    Source/W3DDevice/GameClient/W3DVideoBuffer.cpp
#    Source/W3DDevice/GameClient/W3DView.cpp
    Source/W3DDevice/GameClient/W3dWaypointBuffer.cpp
#    Source/W3DDevice/GameClient/Water/W3DWater.cpp
#    Source/W3DDevice/GameClient/Water/W3DWaterTracks.cpp
#    Source/W3DDevice/GameClient/WorldHeightMap.cpp
    Source/W3DDevice/GameLogic/W3DGameLogic.cpp
    Source/W3DDevice/GameLogic/W3DGhostObject.cpp
    Source/W3DDevice/GameLogic/W3DTerrainLogic.cpp
#    Source/Win32Device/Common/Win32GameEngine.cpp
#    Source/Win32Device/Common/Win32LocalFile.cpp
#    Source/Win32Device/Common/Win32LocalFileSystem.cpp
#    Source/Win32Device/GameClient/Win32DIKeyboard.cpp
#    #Source/Win32Device/GameClient/Win32DIMouse.cpp
#    Source/Win32Device/GameClient/Win32Mouse.cpp
)

if(NOT WIN32)
    list(REMOVE_ITEM GAMEENGINEDEVICE_SRC
        Include/Win32Device/Common/Win32GameEngine.h
        Source/Win32Device/Common/Win32GameEngine.cpp
        Source/Win32Device/Common/Win32OSDisplay.cpp
    )
endif()

if(SAGE_USE_SDL3)
    list(APPEND GAMEENGINEDEVICE_SRC
        Include/SDL3GameEngine.h
        Include/SDL3Device/GameClient/SDL3Keyboard.h
        Include/SDL3Device/GameClient/SDL3Mouse.h
        Source/SDL3GameEngine.cpp
        Source/SDL3Device/GameClient/SDL3Keyboard.cpp
        Source/SDL3Device/GameClient/SDL3Mouse.cpp
    )
endif()

add_library(z_gameenginedevice STATIC)

target_sources(z_gameenginedevice PRIVATE ${GAMEENGINEDEVICE_SRC})

target_include_directories(z_gameenginedevice PUBLIC
    Include
)

# Force the win32 compat shims to
# the front of the include path so our stub <dinput.h> wins over the dx8 SDK
# version that ships with d3d8lib (the SDK header references CLSID_*/IID_*
# symbols that don't exist on non-Win and unconditionally fail to parse).
if(NOT WIN32)
    target_include_directories(z_gameenginedevice BEFORE PRIVATE
        ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/compat/win32_shims
    )
endif()

# Make the precompiled header
# unconditional. <windows.h> resolves to the win32 compat shim on macOS/Linux
# (compat/win32_shims is on core_wwvegas's INTERFACE include path), so the same
# PCH list works everywhere.
target_precompile_headers(z_gameenginedevice PRIVATE
    [["Precompiled/BasePrecomp.h"]] # Must be first
    <windows.h>
    [["Common/STLTypedefs.h"]]
    [["Common/SubsystemInterface.h"]]
    [["WWLib/INI.h"]]
    [["WWLib/WWCommon.h"]]
)

target_link_libraries(z_gameenginedevice PRIVATE
    corei_gameenginedevice_private
    zi_always
    zi_main
)

target_link_libraries(z_gameenginedevice PUBLIC
    corei_gameenginedevice_public
    z_gameengine
)

# GameEngine calls back into GameEngineDevice. GNU ld scans
# each static archive once, in order, so declare the cycle and CMake repeats both archives on the link line.
if(UNIX AND NOT APPLE)
    target_link_libraries(z_gameengine INTERFACE z_gameenginedevice)
endif()

if(SAGE_USE_SDL3)
    target_link_libraries(z_gameenginedevice PUBLIC sdl3lib)
endif()

# 0 Hour Remastered: opt-in D3D8on11 renderers (-renderer dx11 / d3d8proxy)
if(RTS_BUILD_OPTION_REMASTER_D3D11)
    target_link_libraries(z_gameenginedevice PRIVATE d3d8on11)
    target_compile_definitions(z_gameenginedevice PRIVATE RTS_REMASTER_D3D11=1)
endif()
