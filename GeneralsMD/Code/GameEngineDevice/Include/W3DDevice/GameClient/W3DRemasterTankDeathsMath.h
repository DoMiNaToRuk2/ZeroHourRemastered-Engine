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
		if (vel[2] > 0.0f)
			return false;	// still on its way up (a spinning corner touched): pushed out, but not another bounce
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

// ---- how a landed piece comes to lie: it topples onto the side it can rest on ----

struct W3DRemasterTDVec { float v[3]; };

inline float W3DRemasterTD_Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

inline void W3DRemasterTD_Rotate(const float R[3][3], const float p[3], float out[3])
{
	for (int i = 0; i < 3; ++i)
		out[i] = W3DRemasterTD_Dot(R[i], p);
}

/// R = rotation(axis, angle) * R. 'axis' is a unit vector in the world.
inline void W3DRemasterTD_Turn(float R[3][3], const float a[3], float angle)
{
	const float c = cosf(angle), s = sinf(angle), k = 1.0f - c;
	for (int col = 0; col < 3; ++col)
	{
		const float v[3] = { R[0][col], R[1][col], R[2][col] };
		const float d = W3DRemasterTD_Dot(a, v) * k;
		R[0][col] = v[0] * c + (a[1] * v[2] - a[2] * v[1]) * s + a[0] * d;
		R[1][col] = v[1] * c + (a[2] * v[0] - a[0] * v[2]) * s + a[1] * d;
		R[2][col] = v[2] * c + (a[0] * v[1] - a[1] * v[0]) * s + a[2] * d;
	}
}

/// Turn R until the shape (points p, centre of mass c) lies stable on a plane with unit normal N: roll the centre downhill
/// about the point of the contact area nearest to it, until it is above that area. Returns true when it is.
inline bool W3DRemasterTD_Settle(float R[3][3], const W3DRemasterTDVec* p, int n, const float c[3], const float N[3])
{
	enum { MAX_CONTACTS = 48, MAX_STEPS = 600 };
	float eps = 0.25f, step = 0.06f;
	for (int it = 0; it < MAX_STEPS && n > 0; ++it)
	{
		float low = 1.0e9f;
		float lever[MAX_CONTACTS][3];
		int contacts = 0;
		for (int pass = 0; pass < 2; ++pass)
			for (int i = 0; i < n; ++i)
			{
				const float q[3] = { p[i].v[0] - c[0], p[i].v[1] - c[1], p[i].v[2] - c[2] };
				float d[3];
				W3DRemasterTD_Rotate(R, q, d);
				const float h = W3DRemasterTD_Dot(d, N);
				if (pass == 0)
					low = h < low ? h : low;
				else if (h <= low + eps && contacts < MAX_CONTACTS)
				{
					for (int k = 0; k < 3; ++k)
						lever[contacts][k] = d[k] - N[k] * h;	// in the plane, from under the centre
					++contacts;
				}
			}
		// the point of the contact area (convex hull) nearest to the centre
		float m[3] = { lever[0][0], lever[0][1], lever[0][2] };
		for (int g = 0; g < 40; ++g)
		{
			int best = 0;
			float bestDot = 1.0e9f;
			for (int i = 0; i < contacts; ++i)
			{
				const float d = W3DRemasterTD_Dot(m, lever[i]);
				if (d < bestDot) { bestDot = d; best = i; }
			}
			const float mm = W3DRemasterTD_Dot(m, m);
			if (mm - bestDot < 1.0e-4f)
				break;
			const float e[3] = { lever[best][0] - m[0], lever[best][1] - m[1], lever[best][2] - m[2] };
			const float ee = W3DRemasterTD_Dot(e, e);
			if (ee < 1.0e-9f)
				break;
			float t = -W3DRemasterTD_Dot(m, e) / ee;
			t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
			for (int k = 0; k < 3; ++k)
				m[k] += e[k] * t;
		}
		const float len = sqrtf(W3DRemasterTD_Dot(m, m));
		if (len < 0.05f)
		{
			if (eps <= 0.05f)
				return true;
			eps *= 0.5f;	// lies nearly flat: finish with a tighter contact
			step = step > 0.02f ? 0.02f : step;
			continue;
		}
		// turn so that the contact goes up past the centre
		float a[3] = { (m[1] * N[2] - m[2] * N[1]) / len, (m[2] * N[0] - m[0] * N[2]) / len, (m[0] * N[1] - m[1] * N[0]) / len };
		float T[3][3];
		for (;;)
		{
			for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) T[i][k] = R[i][k];
			W3DRemasterTD_Turn(T, a, step);
			float low2 = 1.0e9f;
			for (int i = 0; i < n; ++i)
			{
				const float q[3] = { p[i].v[0] - c[0], p[i].v[1] - c[1], p[i].v[2] - c[2] };
				float d[3];
				W3DRemasterTD_Rotate(T, q, d);
				const float h = W3DRemasterTD_Dot(d, N);
				low2 = h < low2 ? h : low2;
			}
			if (low2 > low)
				break;	// the centre came down
			step *= 0.5f;
			if (step < 0.0004f)
				break;
		}
		if (step < 0.0004f)
		{
			if (eps <= 0.02f)
				return contacts >= 3 && len < 0.4f;	// flat on a side, the centre a hair past its edge: lies well enough
			eps *= 0.5f;
			step = 0.01f;
			continue;
		}
		for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) R[i][k] = T[i][k];
		step = step < 0.04f ? step * 1.6f : step;
	}
	return false;
}

/// The turn (unit axis, angle 0..pi) that takes rotation A to rotation B.
inline float W3DRemasterTD_TurnBetween(const float A[3][3], const float B[3][3], float axis[3])
{
	float D[3][3];	// B * A^T
	for (int i = 0; i < 3; ++i)
		for (int k = 0; k < 3; ++k)
			D[i][k] = W3DRemasterTD_Dot(B[i], A[k]);
	float co = (D[0][0] + D[1][1] + D[2][2] - 1.0f) * 0.5f;
	co = co < -1.0f ? -1.0f : (co > 1.0f ? 1.0f : co);
	const float angle = acosf(co);
	axis[0] = D[2][1] - D[1][2];
	axis[1] = D[0][2] - D[2][0];
	axis[2] = D[1][0] - D[0][1];
	float len = sqrtf(W3DRemasterTD_Dot(axis, axis));
	if (len < 1.0e-3f && angle > 1.0f)
	{
		// half a turn: the axis is the largest column of D + 1
		int b = 0;
		for (int i = 1; i < 3; ++i) if (D[i][i] > D[b][b]) b = i;
		for (int i = 0; i < 3; ++i) axis[i] = D[i][b] + (i == b ? 1.0f : 0.0f);
		len = sqrtf(W3DRemasterTD_Dot(axis, axis));
	}
	if (len < 1.0e-6f)
	{
		axis[0] = 1.0f; axis[1] = axis[2] = 0.0f;
		return 0.0f;
	}
	for (int i = 0; i < 3; ++i) axis[i] /= len;
	return angle;
}
