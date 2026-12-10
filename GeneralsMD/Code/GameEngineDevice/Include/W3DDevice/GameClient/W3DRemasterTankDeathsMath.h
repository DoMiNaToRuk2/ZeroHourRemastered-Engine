// 0 Hour Remastered (tank deaths): the pure math of a thrown piece (turret / fragment). No engine types, so the offline
// self-test (scratchpad tankdeath\td_selftest.cmd) compiles it alone. Client-only drawing math; never used by logic.
#pragma once

#include <math.h>

struct W3DRemasterTDBody
{
	float pos[3];	///< world position of the piece frame (turret bone)
	float vel[3];	///< world units per second
	float spin[3];	///< radians per second about world X, Y, Z
	int bounces;	///< ground contacts so far
	bool resting;	///< no more motion

	enum { MAX_BOUNCES = 3 };

	void init(const float p[3], const float v[3], const float w[3])
	{
		for (int i = 0; i < 3; ++i) { pos[i] = p[i]; vel[i] = v[i]; spin[i] = w[i]; }
		bounces = 0;
		resting = false;
	}

	/// Free flight for dt seconds under gravity (world units / s^2, positive number).
	void fly(float dt, float gravity)
	{
		if (resting)
			return;
		vel[2] -= gravity * dt;
		for (int i = 0; i < 3; ++i)
			pos[i] += vel[i] * dt;
	}

	/// The lowest point of the piece is 'penetration' units below the ground (> 0). Push it out and bounce:
	/// keep 30% of the downward speed, 55% of the sideways speed and 40% of the spin. After MAX_BOUNCES (or when
	/// slow) the piece rests. Returns true on the contact that made it rest.
	bool hitGround(float penetration)
	{
		if (penetration <= 0.0f)
			return false;
		pos[2] += penetration;
		if (resting)
			return false;
		if (vel[2] < 0.0f)
			vel[2] = -vel[2] * 0.30f;
		vel[0] *= 0.55f;
		vel[1] *= 0.55f;
		for (int i = 0; i < 3; ++i)
			spin[i] *= 0.40f;
		++bounces;
		const float speed2 = vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2];
		if (bounces >= MAX_BOUNCES || speed2 < 16.0f)
		{
			resting = true;
			for (int i = 0; i < 3; ++i) { vel[i] = 0.0f; spin[i] = 0.0f; }
			return true;
		}
		return false;
	}
};

/// Sink a rested piece into the ground over its last 'sinkSeconds' of life: returns how far down (>= 0) to draw it.
inline float W3DRemasterTD_SinkDepth(float age, float life, float sinkSeconds, float depth)
{
	if (sinkSeconds <= 0.0f || age <= life - sinkSeconds)
		return 0.0f;
	float t = (age - (life - sinkSeconds)) / sinkSeconds;
	if (t > 1.0f)
		t = 1.0f;
	return t * depth;
}
