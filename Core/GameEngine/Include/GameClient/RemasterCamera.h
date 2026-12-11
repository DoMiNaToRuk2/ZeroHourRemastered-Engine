// 0 Hour Remastered (comfort options, camera): camera tilt and scroll speed. CLIENT / VIEW ONLY.
//
// Options.ini keys (all optional; a missing or unreadable key = the classic camera, exactly as before):
//   RemasterCameraPitch = 20 .. 85   camera tilt in degrees while YOU control the camera (classic 37.5; smaller = flatter,
//                                    more of the horizon; larger = more top-down). -remasterCameraPitch <degrees> overrides.
//   RemasterScrollSpeed = 25 .. 400  map scroll speed in percent, on top of the game's own scroll speed slider
//                                    (classic 100). -remasterScrollSpeed <percent> overrides.
//   RemasterEvenScroll  = On | Off   same map speed in every direction (classic: up/down and sideways use two different
//                                    factors and diagonals are about 1.4x faster). -remasterEvenScroll on|off overrides.
//
// This header has no engine includes on purpose: the offline self-test (scratchpad\camera\cam_selftest.cpp) compiles it
// alone. Nothing here reads or writes game logic and nothing uses random numbers: the tilt is added only where the 3D
// camera is built for drawing (W3DView::buildCameraPosition), so the view's own pitch value - the one the game stores,
// saves and writes into replays - stays the classic one.
#pragma once

#include <stdlib.h>
#include <math.h>

// The three settings as the game sees them (GlobalData.cpp: Options.ini, overridden by the command line). Classic values
// (0 degrees = classic tilt, speed 1, even off) in a headless run. Asked by the view / scroll code only, never by game logic.
float RemasterCamera_PitchDegrees();
float RemasterCamera_ScrollSpeed();
bool RemasterCamera_EvenScroll();

constexpr const float REMASTER_CAMERA_PITCH_MIN_DEG = 20.0f;
constexpr const float REMASTER_CAMERA_PITCH_MAX_DEG = 85.0f;
constexpr const float REMASTER_CAMERA_PITCH_FLOOR_DEG = 12.0f;	///< the built camera never looks flatter than this
constexpr const float REMASTER_CAMERA_PITCH_CEIL_DEG = 89.9f;	///< the game's own upper limit
constexpr const float REMASTER_SCROLL_MIN_PERCENT = 25.0f;
constexpr const float REMASTER_SCROLL_MAX_PERCENT = 400.0f;

/// A number text in lo..hi (spaces around it allowed), else def. "37.5abc", "", "nan" and out-of-range give def.
inline float RemasterCamera_StrictNumber(const char* text, float def, float lo, float hi)
{
	if (text == nullptr)
		return def;
	while (*text == ' ' || *text == '\t')
		++text;
	if (*text == 0)
		return def;
	char* endp = nullptr;
	const double v = strtod(text, &endp);
	if (endp == text || !(v == v) || v < (double)lo || v > (double)hi)
		return def;
	while (*endp == ' ' || *endp == '\t')
		++endp;
	return *endp == 0 ? (float)v : def;
}

/// RemasterCameraPitch text -> degrees, or 0 = classic (missing, unreadable, out of range).
inline float RemasterCamera_PitchKey(const char* text)
{
	return RemasterCamera_StrictNumber(text, 0.0f, REMASTER_CAMERA_PITCH_MIN_DEG, REMASTER_CAMERA_PITCH_MAX_DEG);
}

/// RemasterScrollSpeed text -> multiplier (percent / 100), or exactly 1 = classic.
inline float RemasterCamera_ScrollKey(const char* text)
{
	const float percent = RemasterCamera_StrictNumber(text, 100.0f, REMASTER_SCROLL_MIN_PERCENT, REMASTER_SCROLL_MAX_PERCENT);
	return percent == 100.0f ? 1.0f : percent / 100.0f;
}

/// The pitch (radians) the 3D camera is built with.
///   viewPitch          the view's own pitch (classic value; the pitch keys change it)
///   wantedDegrees      RemasterCameraPitch, 0 = classic
///   classicDegrees     the game's default pitch (GameData.ini CameraPitch, 37.5)
///   userControlled     false while a script / cutscene drives the camera, and in the menu background map
/// Classic (wantedDegrees 0), scripted cameras and a setting equal to the classic default return viewPitch untouched.
inline float RemasterCamera_BuildPitch(float viewPitch, float wantedDegrees, float classicDegrees, bool userControlled)
{
	if (wantedDegrees <= 0.0f || !userControlled || wantedDegrees == classicDegrees)
		return viewPitch;
	const float degToRad = 3.14159265358979323846f / 180.0f;
	const float lo = REMASTER_CAMERA_PITCH_FLOOR_DEG * degToRad;
	const float hi = REMASTER_CAMERA_PITCH_CEIL_DEG * degToRad;
	float pitch = viewPitch + (wantedDegrees - classicDegrees) * degToRad;
	if (pitch < lo)
		pitch = lo;
	if (pitch > hi)
		pitch = hi;
	return pitch;
}

/// Terrain window (HeightMap.cpp, steep cameras): the search for visible ground starts with min = map size and max = 0
/// and widens the box with every ground point it sees. A box still inside out afterwards = it saw no ground at all.
inline bool RemasterCamera_TerrainSearchFoundNothing(int visMinX, int visMinY, int visMaxX, int visMaxY)
{
	return visMaxX < visMinX || visMaxY < visMinY;
}

/// Changes one frame's scroll step (screen units, x = sideways, y = up/down) after the classic code has built it.
///   horizontalFactor / verticalFactor   GameData.ini HorizontalScrollSpeedFactor / VerticalScrollSpeedFactor
///   speed          RemasterScrollSpeed multiplier (1 = classic)
///   even           RemasterEvenScroll
///   digital        keyboard / screen-edge scrolling (each axis fully on or off); false = right-mouse-drag scrolling
/// With speed 1 and even off the step is left untouched, bit for bit.
inline void RemasterCamera_AdjustScroll(float& x, float& y, float horizontalFactor, float verticalFactor, float speed, bool even, bool digital)
{
	if (even && horizontalFactor > 0.0f && verticalFactor > 0.0f)
	{
		// one factor for both axes (the mean, so the overall feel stays), ...
		const float common = 0.5f * (horizontalFactor + verticalFactor);
		x = x / horizontalFactor * common;
		y = y / verticalFactor * common;
		// ... and a diagonal is no faster than a straight line (the mouse-drag vector is a circle already)
		if (digital && x != 0.0f && y != 0.0f)
		{
			const float ax = fabsf(x);
			const float ay = fabsf(y);
			const float straight = ax > ay ? ax : ay;
			const float length = sqrtf(x * x + y * y);
			if (length > 0.0f)
			{
				x *= straight / length;
				y *= straight / length;
			}
		}
	}
	if (speed != 1.0f)
	{
		x *= speed;
		y *= speed;
	}
}
