// 0 Hour Remastered (explosion polish): camera shake from big nearby blasts. CLIENT / VIEW ONLY.
//
// The classic game already shakes the camera: effect lists carry "ViewShake" entries (subtle .. severe, and two cinematic
// strengths) and W3DView::shake turns them into a two-position jitter, once per logic frame, that only counts blasts within
// 150 map units of the middle of the screen. This file does not add a second system beside it: it takes the SAME calls and,
// when RemasterCameraShake is on, draws the push differently:
//   - a smooth, quickly dying sway (a kick, then a few swings), drawn every picture in place of the 30-a-second flip-flop;
//   - scaled by blast size (the effect's own shake strength) and by distance from the point the camera looks at;
//     a big blast is felt from further away than the classic 150 units, a small one is not;
//   - a little up/down movement and a tiny roll with it; several blasts add up to a cap;
//   - RemasterCameraShakeStrength (0 .. 200 percent, 100 when missing) scales all of it; 0 = no shake at all.
// It is used only while the PLAYER has the camera. During cutscene / scripted camera moves and in the menu background map
// the classic shake is drawn exactly as before. With the switch off (or missing) nothing here is used at all.
//
// Options.ini keys:  RemasterCameraShake = On | Off (missing = Off = the classic shake)
//                    RemasterCameraShakeStrength = 0 .. 200 (percent; missing, unreadable or out of range = 100)
// Command line:      -remasterCameraShake on|off, -remasterCameraShakeStrength <0..200>
//
// This header has no engine includes on purpose: the offline self-test (scratchpad\shake\shake_selftest.cpp) compiles it
// alone. Nothing here reads or writes game logic and nothing uses the game's random numbers (directions come from a hash of
// the blast's frame and place). Only the matrix of the 3D drawing camera is moved (W3DView::updateCameraTransform); the
// view's own position, angle, pitch and zoom - what scripts, saves and replays read - are never touched.
#pragma once

#include <stdlib.h>
#include <math.h>

// The two settings as the game sees them (GlobalData.cpp: Options.ini, overridden by the command line). Off / 1 in a
// headless run. Asked by the view (W3DView) only, never by game logic.
bool RemasterCameraShake_On();
float RemasterCameraShake_Strength();	///< 0 .. 2 (percent / 100)

constexpr const float REMASTER_SHAKE_STRENGTH_MAX_PERCENT = 200.0f;
constexpr const int REMASTER_SHAKE_LEVELS = 6;	///< subtle, normal, strong, severe, cine extreme, cine insane (View::CameraShakeType order)
constexpr const int REMASTER_SHAKE_SLOTS = 8;	///< blasts felt at the same time
constexpr const float REMASTER_SHAKE_CAP_UNITS = 5.5f;	///< the largest push at strength 100, in map units (about 12 pixels of a 1600 wide picture at the default zoom)
constexpr const float REMASTER_SHAKE_LOGIC_FPS = 30.0f;
constexpr const float REMASTER_SHAKE_LIFE_IN_DECAYS = 5.0f;	///< a push is dropped after 5 decay times (0.7% left)

/// RemasterCameraShakeStrength text -> multiplier 0 .. 2. Missing, unreadable or out of range = 1 (100 percent).
inline float RemasterCameraShake_StrengthKey(const char* text)
{
	if (text == nullptr)
		return 1.0f;
	while (*text == ' ' || *text == '\t')
		++text;
	if (*text == 0)
		return 1.0f;
	char* endp = nullptr;
	const double v = strtod(text, &endp);
	if (endp == text || !(v == v) || v < 0.0 || v > (double)REMASTER_SHAKE_STRENGTH_MAX_PERCENT)
		return 1.0f;
	while (*endp == ' ' || *endp == '\t')
		++endp;
	return *endp == 0 ? (float)(v / 100.0) : 1.0f;
}

inline int RemasterCameraShake_ClampLevel(int level)
{
	return level < 0 ? 0 : (level >= REMASTER_SHAKE_LEVELS ? REMASTER_SHAKE_LEVELS - 1 : level);
}

/// The push of a blast right under the camera's look-at point, in map units, at strength 100.
inline float RemasterCameraShake_LevelPush(int level)
{
	static const float push[REMASTER_SHAKE_LEVELS] = { 0.40f, 0.85f, 1.75f, 3.20f, 4.30f, 5.00f };
	return push[RemasterCameraShake_ClampLevel(level)];
}

/// How far away a blast is still felt, as a multiple of the classic range (GameData MaxShakeRange, 150).
inline float RemasterCameraShake_LevelRangeFactor(int level)
{
	static const float range[REMASTER_SHAKE_LEVELS] = { 1.0f, 1.25f, 1.75f, 2.5f, 3.2f, 3.7f };
	return range[RemasterCameraShake_ClampLevel(level)];
}

/// The time in seconds in which the sway falls to 37%: small blasts are a short knock, big ones rumble a little longer.
inline float RemasterCameraShake_LevelDecay(int level)
{
	static const float decay[REMASTER_SHAKE_LEVELS] = { 0.14f, 0.18f, 0.26f, 0.40f, 0.50f, 0.58f };
	return decay[RemasterCameraShake_ClampLevel(level)];
}

/// Swings per second: small blasts rattle, big ones heave.
inline float RemasterCameraShake_LevelHz(int level)
{
	static const float hz[REMASTER_SHAKE_LEVELS] = { 11.0f, 10.0f, 8.0f, 6.5f, 5.5f, 5.0f };
	return hz[RemasterCameraShake_ClampLevel(level)];
}

/// 1 at the look-at point, 0 at the edge of the blast's range and beyond; falls a little faster than a straight line.
inline float RemasterCameraShake_DistanceFactor(float distance, float range)
{
	if (range <= 0.0f || !(distance < range))
		return 0.0f;
	if (distance <= 0.0f)
		return 1.0f;
	const float s = 1.0f - distance / range;
	return s * (0.4f + 0.6f * s);
}

/// The whole push of one blast before the cap: size x distance x strength x how close the camera is zoomed in.
///   viewScale   the view's zoom (1 = fully zoomed out). A zoomed-in camera sees less ground, so the same map units
///               would be a bigger jolt on the screen: the push shrinks with the zoom (never below 0.4, never above 1).
inline float RemasterCameraShake_Push(int level, float distance, float classicRange, float strength, float viewScale)
{
	if (strength <= 0.0f)
		return 0.0f;
	if (strength > 2.0f)
		strength = 2.0f;
	const float zoom = viewScale < 0.4f ? 0.4f : (viewScale > 1.0f ? 1.0f : viewScale);
	const float range = classicRange * RemasterCameraShake_LevelRangeFactor(level);
	return RemasterCameraShake_LevelPush(level) * RemasterCameraShake_DistanceFactor(distance, range) * strength * zoom;
}

/// A repeatable number 0 .. 1 from three whole numbers (no game random numbers are used).
inline float RemasterCameraShake_Hash(unsigned int a, unsigned int b, unsigned int c)
{
	unsigned int h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
	h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
	return (float)(h & 0xFFFFFF) / 16777216.0f;
}

struct RemasterCameraShakeOffset
{
	float x, y, z;	///< map units, added to the drawing camera's position
	float roll;	///< radians about the viewing direction
};

/// The blasts being felt right now. One per view (the game has one tactical view).
class RemasterCameraShakeState
{
public:
	RemasterCameraShakeState() { clear(); }

	void clear()
	{
		for (int i = 0; i < REMASTER_SHAKE_SLOTS; ++i)
			m_slot[i].push = 0.0f;
		m_count = 0;
	}

	/// The size the sway of one blast still has at this age (seconds); 0 when it is over or has not started.
	static float envelope(float push, float decay, float age)
	{
		if (push <= 0.0f || age < 0.0f || age > decay * REMASTER_SHAKE_LIFE_IN_DECAYS)
			return 0.0f;
		return push * expf(-age / decay);
	}

	/// The sum of all sways still felt (map units), never above cap.
	float level(int frame, float sub) const
	{
		float sum = 0.0f;
		for (int i = 0; i < REMASTER_SHAKE_SLOTS; ++i)
			sum += envelope(m_slot[i].push, m_slot[i].decay, age(m_slot[i], frame, sub));
		return sum;
	}

	bool active(int frame, float sub) const { return level(frame, sub) > 0.004f; }

	/// A blast was shown. push = RemasterCameraShake_Push(...). cap = REMASTER_SHAKE_CAP_UNITS x strength: what is
	/// already being felt plus the new push never exceeds it. Returns the push actually taken (0 = nothing).
	float add(int level, float push, float cap, int frame, unsigned int seed)
	{
		if (push <= 0.003f || cap <= 0.0f)
			return 0.0f;
		const float felt = this->level(frame, 0.0f);
		if (felt + push > cap)
			push = cap - felt;
		if (push <= 0.003f)
			return 0.0f;
		// a free place, or the weakest one
		int best = 0;
		float bestEnv = 1.0e30f;
		for (int i = 0; i < REMASTER_SHAKE_SLOTS; ++i)
		{
			const float env = envelope(m_slot[i].push, m_slot[i].decay, age(m_slot[i], frame, 0.0f));
			if (env < bestEnv)
			{
				bestEnv = env;
				best = i;
			}
		}
		if (bestEnv >= push)
			return 0.0f;	// eight stronger blasts are already being felt
		Slot& s = m_slot[best];
		s.push = push;
		s.decay = RemasterCameraShake_LevelDecay(level);
		s.hz = RemasterCameraShake_LevelHz(level);
		s.startFrame = frame;
		const float angle = 6.2831853f * RemasterCameraShake_Hash((unsigned int)frame, seed, m_count);
		s.dirX = cosf(angle);
		s.dirY = sinf(angle);
		s.phaseSide = 6.2831853f * RemasterCameraShake_Hash(seed, m_count, 17u);
		s.phaseUp = 6.2831853f * RemasterCameraShake_Hash(m_count, (unsigned int)frame, 31u);
		s.rollSign = RemasterCameraShake_Hash(seed, (unsigned int)frame, 53u) < 0.5f ? -1.0f : 1.0f;
		++m_count;
		return push;
	}

	/// Where the drawing camera is right now, relative to rest. frame + sub = the logic time being drawn.
	/// Every part starts at exactly 0 (no jump on the blast's own frame) and dies away with the same envelope.
	RemasterCameraShakeOffset sample(int frame, float sub) const
	{
		RemasterCameraShakeOffset o = { 0.0f, 0.0f, 0.0f, 0.0f };
		for (int i = 0; i < REMASTER_SHAKE_SLOTS; ++i)
		{
			const Slot& s = m_slot[i];
			const float t = age(s, frame, sub);
			const float env = envelope(s.push, s.decay, t);
			if (env <= 0.0f)
				continue;
			const float w = 6.2831853f * s.hz * t;
			const float main = sinf(w);
			// the smaller side and up/down swings fade in over the first 50 ms so that they too start at 0
			const float ease = t < 0.05f ? t / 0.05f : 1.0f;
			const float side = 0.35f * ease * sinf(1.7f * w + s.phaseSide);
			const float up = 0.45f * ease * sinf(1.31f * w + s.phaseUp);
			o.x += env * (s.dirX * main - s.dirY * side);
			o.y += env * (s.dirY * main + s.dirX * side);
			o.z += env * up;
			o.roll += env * 0.0011f * s.rollSign * sinf(0.83f * w);	// 3.2 units -> at most 0.2 degrees
		}
		return o;
	}

	unsigned int count() const { return m_count; }

	/// A new game began (the logic frame went back): forget everything.
	void forgetIfBefore(int frame)
	{
		for (int i = 0; i < REMASTER_SHAKE_SLOTS; ++i)
			if (m_slot[i].push > 0.0f && m_slot[i].startFrame > frame)
				m_slot[i].push = 0.0f;
	}

private:
	struct Slot
	{
		float push, decay, hz, dirX, dirY, phaseSide, phaseUp, rollSign;
		int startFrame;
	};
	static float age(const Slot& s, int frame, float sub)
	{
		return ((float)(frame - s.startFrame) + sub) / REMASTER_SHAKE_LOGIC_FPS;
	}
	Slot m_slot[REMASTER_SHAKE_SLOTS];
	unsigned int m_count;
};
