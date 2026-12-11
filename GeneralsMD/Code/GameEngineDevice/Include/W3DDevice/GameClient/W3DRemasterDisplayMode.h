// 0 Hour Remastered (comfort options): live display mode switch (fullscreen / borderless window / window).
// Alt+Enter cycles the mode while the game runs; Options.ini RemasterDisplayMode = Fullscreen | Borderless | Windowed
// (or -remasterDisplayMode <mode>) sets the mode the game starts in. Missing key: as before (-win = window, else
// fullscreen). Live switching and Borderless need the native DX11 renderer. Window and device only: the resolution, the
// camera and the game logic are not touched.

#pragma once

/// Called once from W3DDisplay::init before the render device is created (the game window exists but is still hidden):
/// works out the start mode and prepares the window and the renderer for it. nativeRenderer: -renderer dx11 was chosen.
void W3DRemasterDisplayMode_OnStart(bool nativeRenderer);

/// Alt+Enter (from the window procedure): the next mode is applied at the next W3DRemasterDisplayMode_Update.
void W3DRemasterDisplayMode_RequestCycle();

/// Once per main-loop turn, outside drawing (Win32GameEngine::update): applies a requested switch.
void W3DRemasterDisplayMode_Update();

/// REMASTER_DISPLAY_* (W3DRemasterDisplayModeMath.h)
int W3DRemasterDisplayMode_Get();
