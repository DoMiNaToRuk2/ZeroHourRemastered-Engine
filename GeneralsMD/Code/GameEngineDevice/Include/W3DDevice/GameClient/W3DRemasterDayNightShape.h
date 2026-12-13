/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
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

// dncore track (RemasterDayNight): the day and night cycle's shape. Pure and header-only, so the offline self-test
// (scratchpad dncore\dn_selftest.cpp) checks the same code the game runs. Drawing only: the phase is the renderer's own clock
// (W3DRemasterDayNight.cpp), never TheGlobalData's time of day or anything the logic reads.
//
// The phase runs 0..1 over a full cycle: 0 midnight, 0.25 sunrise, 0.5 noon, 0.75 sunset. A map starts at the phase of its own time
// of day, and everything is worked out RELATIVE to that start: at the start phase every value here is exactly the map's own look
// (multiply 1, the classic sun), so the cycle moves away from the map's own light and comes back to it.

#pragma once

#include <math.h>

/// the map's time of day (TheGlobalData->m_timeOfDay: 1 morning, 2 afternoon, 3 evening, 4 night) -> the phase the cycle starts at
inline float W3DRemaster_DayNightStartPhase(int timeOfDay)
{
	switch (timeOfDay)
	{
		case 1: return 0.30f;	// morning: the sun a little up
		case 3: return 0.72f;	// evening: the golden hour before sunset
		case 4: return 0.94f;	// night: a while before dawn, so the morning comes within the first part of a game
		default: return 0.52f;	// afternoon (and anything unknown): about noon
	}
}

inline float W3DRemaster_DayNightWrap(float p)
{
	p = p - floorf(p);
	return p >= 0.0f && p < 1.0f ? p : 0.0f;	// NaN / inf give 0
}

/// the sun's height: sin of the hour angle, -1 at midnight, 0 at sunrise / sunset, 1 at noon
inline float W3DRemaster_DayNightSunHeight(float phase)
{
	return sinf(6.2831853f * (W3DRemaster_DayNightWrap(phase) - 0.25f));
}

inline float W3DRemaster_DayNightSmooth(float a, float b, float x)
{
	float t = (x - a) / (b - a);
	t = t > 0.0f ? (t < 1.0f ? t : 1.0f) : 0.0f;
	return t * t * (3.0f - 2.0f * t);
}

/// 0 = full day, 1 = full night (from the sun's height: night once the sun is well below the horizon)
inline float W3DRemaster_DayNightNightFactor(float phase)
{
	const float h = W3DRemaster_DayNightSunHeight(phase);
	return 1.0f - W3DRemaster_DayNightSmooth(-0.40f, 0.0f, h);	// dntune: lights come on through a longer twilight
}

/// the light of the hour as a colour on the world (1,1,1 = full day). darkness 0 = Light (the default), 1 = Normal (darker).
/// Keys on the sun's height: night (moonlight, blue, never black) -> blue twilight -> golden low sun -> white day.
inline void W3DRemaster_DayNightLight(float phase, int darkness, float out[3])
{
	const float h = W3DRemaster_DayNightSunHeight(phase);
	// dntune: a longer, brighter warm twilight (dusk was nearly as dark as night: full night now only from a sun 0.55 below the
	// horizon), and a softer golden hour (desert dawn was a strong orange)
	static const float keyH[6] = { -1.0f, -0.55f, -0.22f, 0.06f, 0.36f, 1.0f };
	static const float light[6][3] = {
		{ 0.52f, 0.58f, 0.74f },	// night (Light): moonlight, cool but not saturated blue (0.80 blue was too blue on snow)
		{ 0.52f, 0.58f, 0.74f },
		{ 0.82f, 0.75f, 0.76f },	// twilight: clearly brighter than night, a little warm (0.86 / 0.72 was a strong orange on sand)
		{ 1.00f, 0.87f, 0.73f },	// golden low sun (softer)
		{ 1.00f, 1.00f, 1.00f },	// day
		{ 1.00f, 1.00f, 1.00f } };
	static const float nightNormal[3] = { 0.38f, 0.44f, 0.62f };
	int i = 0;
	while (i < 4 && h > keyH[i + 1])
		++i;
	const float t = W3DRemaster_DayNightSmooth(keyH[i], keyH[i + 1], h);
	for (int k = 0; k < 3; ++k)
	{
		const float a = (darkness == 1 && i <= 1) ? nightNormal[k] : light[i][k];
		const float b = (darkness == 1 && i + 1 <= 1) ? nightNormal[k] : light[i + 1][k];
		out[k] = a + (b - a) * t;
	}
}

/// the multiply for the world drawn so far: the light of the hour over the light of the map's own start phase (1,1,1 at the start).
/// A darker map brightened towards day is held to 1.7 (an 8-bit target would clip more anyway).
inline void W3DRemaster_DayNightMultiply(float phase, float startPhase, int darkness, float out[3])
{
	float now[3], base[3];
	W3DRemaster_DayNightLight(phase, darkness, now);
	W3DRemaster_DayNightLight(startPhase, darkness, base);
	for (int k = 0; k < 3; ++k)
	{
		const float m = base[k] > 0.05f ? now[k] / base[k] : 1.0f;
		out[k] = m > 0.0f ? (m < 1.7f ? m : 1.7f) : 0.0f;	// NaN gives 0... never: base > 0.05 and now > 0
	}
}

/// dntune: how far into moonlight (0 day .. 1 full night) by the light curve's own keys (full night from a sun 0.55 below)
inline float W3DRemaster_DayNightMoon(float phase)
{
	return 1.0f - W3DRemaster_DayNightSmooth(-0.55f, -0.22f, W3DRemaster_DayNightSunHeight(phase));
}

/// dntune: the renderer's colour balance for the hour (RemasterDayNightFrame.balance, 0..1): on a warm-coloured map (sand,
/// desert) the renderer turns the scene's measured average colour towards grey by this much, so moonlight reads blue-grey (not
/// brown) and a low sun is not a strong orange on top of the map's own warm colour. Relative to the start phase (0 there).
inline float W3DRemaster_DayNightBalanceAt(float phase)
{
	// 0.85 once the sun is at or below the horizon (twilight and night), easing to 0 as it climbs to 0.30 (the golden hour between)
	return 0.85f * (1.0f - W3DRemaster_DayNightSmooth(-0.05f, 0.30f, W3DRemaster_DayNightSunHeight(phase)));
}

inline float W3DRemaster_DayNightBalance(float phase, float startPhase, int darkness)
{
	(void)darkness;
	const float b = W3DRemaster_DayNightBalanceAt(phase) - W3DRemaster_DayNightBalanceAt(startPhase);
	return b > 0.0f ? (b < 1.0f ? b : 1.0f) : 0.0f;
}

/// towards the sun (or the moon at night) for the shadows: the map's own direction (classicTowards, any length, z > 0) turned round
/// the up axis by a full turn per cycle and raised / lowered with the sun's height; never below minElevation degrees (the moon
/// stands high enough that night shadows stay short), never above 75. At the start phase the map's own direction comes back exactly.
inline void W3DRemaster_DayNightSunTowards(float phase, float startPhase, const float classicTowards[3], float out[3])
{
	const float x = classicTowards[0], y = classicTowards[1], z = classicTowards[2];
	const float len = sqrtf(x * x + y * y + z * z);
	const float flat = sqrtf(x * x + y * y);
	if (!(len > 1e-6f))
	{
		out[0] = out[1] = 0.0f;
		out[2] = 1.0f;
		return;
	}
	const float az0 = flat > 1e-6f ? atan2f(y, x) : 0.0f;
	const float el0 = atan2f(z, flat);
	const float dPhase = W3DRemaster_DayNightWrap(phase - startPhase + 0.5f) - 0.5f;	// -0.5..0.5, 0 at the start
	const float az = az0 + dPhase * 6.2831853f;	// a full turn per cycle (the moon follows on the far side)
	const float dH = W3DRemaster_DayNightSunHeight(phase) - W3DRemaster_DayNightSunHeight(startPhase);
	const float deg = 0.017453293f;
	float el = el0 + dH * 40.0f * deg;
	// dntune: the moon stands higher than the low sun (45 degrees at full night): short, soft-looking night shadows, and the
	// shadow map covers less ground (a 28-degree night sun cost frame rate in a big battle)
	const float moonUp = 1.0f - W3DRemaster_DayNightSmooth(-0.55f, -0.22f, W3DRemaster_DayNightSunHeight(phase));
	const float lo = (28.0f + 17.0f * moonUp) * deg, hi = 75.0f * deg;
	if (el < lo)
		el = el0 < lo ? (el < el0 ? el0 : el) : lo;	// a map whose own sun is lower keeps its own height as the floor
	if (el > hi)
		el = el0 > hi ? el0 : hi;
	out[0] = len * cosf(el) * cosf(az);
	out[1] = len * cosf(el) * sinf(az);
	out[2] = len * sinf(el);
}

/// the sky picture for the hour: two of the sky track's times of day (0 morning, 1 afternoon, 2 evening, 3 night) and the mix
/// between them (0 = all first)
inline void W3DRemaster_DayNightSkyTimes(float phase, int& first, int& second, float& mix)
{
	const float h = W3DRemaster_DayNightSunHeight(phase);
	const bool rising = W3DRemaster_DayNightWrap(phase) < 0.5f;
	const int low = rising ? 0 : 2;	// morning before noon, evening after it
	if (h <= -0.45f)
	{
		first = second = 3;
		mix = 0.0f;
	}
	else if (h < 0.06f)
	{
		first = 3;
		second = low;
		mix = W3DRemaster_DayNightSmooth(-0.45f, 0.06f, h);	// dntune: the longer twilight
	}
	else if (h < 0.40f)
	{
		first = low;
		second = 1;
		mix = W3DRemaster_DayNightSmooth(0.06f, 0.40f, h);
	}
	else
	{
		first = second = 1;
		mix = 0.0f;
	}
}

/// RemasterDayNightLength: the full cycle in minutes (20, 40, 60 or 90; anything else 40)
inline int W3DRemaster_DayNightLengthMinutes(int v)
{
	return (v == 20 || v == 40 || v == 60 || v == 90) ? v : 40;
}
