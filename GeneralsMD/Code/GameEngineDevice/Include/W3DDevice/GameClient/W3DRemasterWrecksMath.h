// 0 Hour Remastered (battle scars - wrecks that burn out): the pure math of a wreck burning out. No engine types, so the
// offline self-test (scratchpad wrecks\wr_selftest.cmd) compiles it alone. Client-only drawing math; never used by logic.
//
// "progress" p runs 0..1 over the life the GAME gives the wreck (read-only): first seen -> its LifetimeUpdate ends ->
// SlowDeathBehavior sinks it -> the game deletes it. We never change that life; we only draw along it.
#pragma once

#include <math.h>

inline float W3DRemasterWrecks_Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline float W3DRemasterWrecks_Smooth(float a, float b, float v)
{
	if (b <= a)
		return v >= b ? 1.0f : 0.0f;
	const float t = W3DRemasterWrecks_Clamp01((v - a) / (b - a));
	return t * t * (3.0f - 2.0f * t);
}

/// How far the wreck is through the life the game gave it (0 = just appeared, 1 = about to be deleted).
/// All in logic frames. firstFrame = when we first saw it; dieFrame = when its LifetimeUpdate will kill it (0 = unknown);
/// deathFrame = when we saw it dead (0 = still "alive", i.e. not sinking yet); destructFrames = the template's
/// DestructionDelay (+ half its variance); aliveGuess = the template's average lifetime (used when dieFrame is unknown).
inline float W3DRemasterWrecks_Progress(unsigned firstFrame, unsigned dieFrame, unsigned deathFrame, unsigned now,
	unsigned destructFrames, unsigned aliveGuess)
{
	if (now < firstFrame)
		return 0.0f;
	const float elapsed = (float)(now - firstFrame);
	float alive;	// frames from first seen to its death
	if (deathFrame != 0 && deathFrame >= firstFrame)
		alive = (float)(deathFrame - firstFrame);	// known for sure once it is dead
	else if (dieFrame > firstFrame)
		alive = (float)(dieFrame - firstFrame);
	else
		alive = (float)aliveGuess;
	if (deathFrame == 0 && elapsed > alive)
		alive = elapsed;	// it lives longer than we guessed: stretch (never run ahead of the game)
	const float total = alive + (float)destructFrames;
	if (total < 1.0f)
		return 1.0f;
	return W3DRemasterWrecks_Clamp01(elapsed / total);
}

/// Charring: 0 = as the game draws it, 1 = fully burnt out. Slow start, most of it done by the middle of the life (the
/// hull is sinking into the ground in the second half, so the change must be visible before that).
inline float W3DRemasterWrecks_Char(float p) { return W3DRemasterWrecks_Smooth(0.03f, 0.55f, p); }

/// Hot-metal glow right after the explosion: 1 at the start, gone by a third of the life.
inline float W3DRemasterWrecks_Heat(float p) { return 1.0f - W3DRemasterWrecks_Smooth(0.0f, 0.35f, p); }

/// The light multiplier of a wreck (r, g, b <= 1, never brighter than the game's own picture) and a small warm glow
/// that is added to the ambient light while the metal is still hot. strength 0..1 scales the whole look.
inline void W3DRemasterWrecks_Light(float p, float strength, float mul[3], float add[3])
{
	// fully charred: dark soot, a touch warmer than neutral grey (burnt paint / rust)
	static const float kChar[3] = { 0.40f, 0.37f, 0.35f };
	static const float kHeat[3] = { 0.085f, 0.030f, 0.004f };
	const float c = W3DRemasterWrecks_Char(p) * W3DRemasterWrecks_Clamp01(strength);
	const float h = W3DRemasterWrecks_Heat(p) * W3DRemasterWrecks_Clamp01(strength);
	for (int i = 0; i < 3; ++i)
	{
		mul[i] = 1.0f + (kChar[i] - 1.0f) * c;
		add[i] = kHeat[i] * h;
	}
}

/// Embers: how many glowing specks (0..1 of the full rate). They come up quickly, are strongest in the first half and
/// die down to a few towards the end.
inline float W3DRemasterWrecks_Embers(float p)
{
	return W3DRemasterWrecks_Smooth(0.0f, 0.10f, p) * (1.0f - 0.8f * W3DRemasterWrecks_Smooth(0.45f, 1.0f, p));
}

/// Smoke thickness 0..1: starts once the first flames are down, full by a third of the life, then thins steadily to a wisp
/// (0.2) at the end. After the game removed the wreck (gone = seconds since then) the wisp fades out over lingerSeconds.
inline float W3DRemasterWrecks_Smoke(float p, float gone, float lingerSeconds)
{
	float s = W3DRemasterWrecks_Smooth(0.08f, 0.30f, p) * (1.0f - 0.8f * W3DRemasterWrecks_Smooth(0.40f, 1.0f, p));
	if (gone > 0.0f)
		s = lingerSeconds > 0.0f ? 0.2f * W3DRemasterWrecks_Clamp01(1.0f - gone / lingerSeconds) : 0.0f;
	return s;
}

/// A particle system that puffs every 'delay' frames at thickness 1 puffs every delay / thickness frames when thinner:
/// the multiplier for the emitter's burst delay (capped so a nearly-out wisp still puffs now and then).
inline float W3DRemasterWrecks_DelayMultiplier(float thickness)
{
	if (thickness <= 0.0f)
		return 8.0f;
	const float m = 1.0f / thickness;
	return m > 8.0f ? 8.0f : (m < 1.0f ? 1.0f : m);
}

/// The scorched patch left on the ground: radius from the wreck's footprint (bounding circle radius, world units),
/// kept inside 9..30 so a bike leaves a small mark and an Overlord a big one.
inline float W3DRemasterWrecks_ScorchRadius(float footprintRadius)
{
	const float r = footprintRadius * 1.15f + 2.0f;
	return r < 9.0f ? 9.0f : (r > 30.0f ? 30.0f : r);
}

/// Repeatable "random" numbers from the wreck's id (so a picture at a given logic frame always shows the same thing and
/// no random-number stream of the game is touched). Returns 0..1.
inline float W3DRemasterWrecks_Hash01(unsigned id, unsigned salt)
{
	unsigned h = id * 2654435761u ^ (salt + 0x9E3779B9u) * 2246822519u;
	h ^= h >> 15;
	h *= 2654435761u;
	h ^= h >> 13;
	h *= 3266489917u;
	h ^= h >> 16;
	return (float)(h & 0xFFFFFFu) / 16777215.0f;
}
