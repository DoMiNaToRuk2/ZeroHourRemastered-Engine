/*
**	0 Hour Remastered (ragdolls): a small, self-contained verlet ragdoll for an existing W3D skeleton.
**
**	DRAWING ONLY. Nothing here is ever read by the game logic. The caller (W3DModelDraw) hands in the world matrices of
**	the corpse's bones at the moment the ragdoll takes over from the canned death animation, a velocity per bone and a
**	ground-height callback; each step moves one particle per bone (gravity, damping, bone-length constraints, ground),
**	and pose() turns the particle positions back into one world matrix per bone (the bone's start rotation turned by
**	how its child bones moved). The HTree / bones / animations themselves are never changed.
**
**	No game headers on purpose: the offline self-test (scratchpad\ragdoll\rd_selftest.cpp) compiles this file alone.
**	No random numbers in here (the caller passes any variation in through the start velocities).
*/
#pragma once

#include <math.h>
#include <string.h>

class W3DRemasterRagdollSim
{
public:
	enum { MAX_BONES = 64, MAX_LINKS = 256 };

	struct V3
	{
		float x, y, z;
	};

	// ground height at (x, y), in world units
	typedef float (*GroundFn)(void *ctx, float x, float y);

	W3DRemasterRagdollSim() : m_count(0), m_linkCount(0), m_sleepSteps(0), m_asleep(false) {}

	/// m: world matrices, 12 floats each, rows of a 3x4 matrix (W3D Matrix3D layout: Row[r][c], translation in c = 3).
	/// parent: parent pivot index (-1 for the root). vel: start velocity per bone (world units / second), may be nullptr.
	/// Pivot 0 (the model's root transform) is never simulated. Returns false if the skeleton is unusable.
	bool init(int count, const int *parent, const float (*m)[12], const V3 *vel)
	{
		m_count = 0;
		m_linkCount = 0;
		m_sleepSteps = 0;
		m_asleep = false;
		if (count < 3 || count > MAX_BONES)
			return false;
		m_count = count;
		for (int i = 0; i < count; ++i)
		{
			m_parent[i] = (i == 0) ? -1 : parent[i];
			if (m_parent[i] >= i)
				m_parent[i] = -1;	// W3D lists parents first; anything else is treated as hanging on the root
			memcpy(m_start[i], m[i], sizeof(m_start[i]));
			m_pos[i].x = m[i][3];
			m_pos[i].y = m[i][7];
			m_pos[i].z = m[i][11];
			m_pos0[i] = m_pos[i];
			V3 v = { 0.0f, 0.0f, 0.0f };
			if (vel != nullptr)
				v = vel[i];
			m_vel[i] = v;	// turned into the verlet "previous position" by the first step
			m_firstStep = true;
		}
		// "mover" dummies: bones straight on the root, AT the root, with children (EA's "DUM - MVR") carry no body part;
		// they stay where they are and their children count as hanging on the root
		for (int i = 0; i < count; ++i)
			m_fixed[i] = (i == 0);
		for (int i = 1; i < count; ++i)
		{
			if (m_parent[i] >= 1 || dist(m_pos0[i], m_pos0[0]) > 0.5f)
				continue;
			for (int j = i + 1; j < count; ++j)
				if (m_parent[j] == i) { m_fixed[i] = true; break; }
		}
		// "parked" bones: EA hides unused parts by moving their bones far away (thousands of units). They are no body
		// part: they keep their animated place and are tied to nothing
		for (int i = 1; i < count; ++i)
			if (!m_fixed[i] && dist(m_pos0[i], m_pos0[0]) > FAR_BONE)
			{
				m_fixed[i] = true;
				m_parent[i] = -1;
			}
		for (int i = 1; i < count; ++i)
			if (m_parent[i] >= 1 && m_fixed[m_parent[i]])
				m_parent[i] = -1;
		// direction children: the first and a second (not in line) child with a real distance
		for (int i = 0; i < count; ++i)
		{
			m_child1[i] = -1;
			m_child2[i] = -1;
		}
		for (int i = 1; i < count; ++i)
		{
			int p = m_parent[i];
			if (p < 1)
				continue;
			if (dist(m_pos0[i], m_pos0[p]) < MIN_LEN)
				continue;
			if (m_child1[p] < 0)
				m_child1[p] = i;
			else if (m_child2[p] < 0)
			{
				V3 a = sub(m_pos0[m_child1[p]], m_pos0[p]);
				V3 b = sub(m_pos0[i], m_pos0[p]);
				V3 c = cross(a, b);
				if (len(c) > 0.2f * len(a) * len(b))
					m_child2[p] = i;
			}
		}
		// links: bone-parent (rigid), bone-grandparent (only stops folding through), siblings of one parent (rigid)
		for (int i = 1; i < count; ++i)
		{
			int p = m_parent[i];
			if (p < 1)
				continue;
			addLink(i, p, 0.0f);
			int g = m_parent[p];
			if (g >= 1)
				addLink(i, g, 0.75f);
			for (int j = p + 1; j < i; ++j)
				if (m_parent[j] == p)
					addLink(i, j, 0.0f);
		}
		// bones hanging straight on the root: tie them to the first real bone so nothing floats away
		int firstBone = -1;
		for (int i = 1; i < count; ++i)
			if (m_parent[i] < 1 && !m_fixed[i]) { if (firstBone < 0) firstBone = i; else addLink(i, firstBone, 0.0f); }
		// body thickness: a bone lies this far above the ground (its flesh / gear is around it, not under the terrain).
		// Trunk bones (two or more children: pelvis, chest) are thicker than limbs. Scaled by the skeleton's size
		// (a soldier is about 12 units from head to foot).
		float ext = 0.0f;
		for (int i = 1; i < count; ++i)
			for (int j = i + 1; j < count; ++j)
				if (!m_fixed[i] && !m_fixed[j]) { float d = dist(m_pos0[i], m_pos0[j]); if (d > ext) ext = d; }
		float sz = ext / 12.0f;
		if (sz < 0.5f) sz = 0.5f;
		if (sz > 2.0f) sz = 2.0f;
		for (int i = 0; i < count; ++i)
		{
			int kids = 0;
			for (int j = i + 1; j < count; ++j)
				if (m_parent[j] == i) ++kids;
			m_radius[i] = ((kids >= 2) ? TRUNK_RADIUS : RADIUS) * sz;
		}
		return true;
	}

	bool active() const { return m_count > 0; }
	bool asleep() const { return m_asleep; }
	int count() const { return m_count; }
	const V3 &position(int i) const { return m_pos[i]; }
	bool fixed(int i) const { return m_fixed[i]; }
	/// move the whole body (positions and verlet history together: no speed change); fixed bones stay
	void translate(const V3 &d)
	{
		for (int i = 1; i < m_count; ++i)
			if (!m_fixed[i]) { m_pos[i] = add(m_pos[i], d); m_prev[i] = add(m_prev[i], d); }
	}
	/// average position of the simulated (not fixed) bones
	V3 center() const
	{
		V3 c = { 0.0f, 0.0f, 0.0f };
		int k = 0;
		for (int i = 1; i < m_count; ++i)
			if (!m_fixed[i]) { c = add(c, m_pos[i]); ++k; }
		return (k > 0) ? scale(c, 1.0f / (float)k) : c;
	}

	/// one simulation step. gravity in world units / s^2 (positive = down). floorZ: extra floor (e.g. a bridge deck), or
	/// a very low value for none. shift: added to every particle (used to make the body follow the drawable).
	void step(float dt, float gravity, GroundFn ground, void *ctx, float floorZ, const V3 &shift)
	{
		if (m_count == 0 || dt <= 0.0f)
			return;
		if (m_asleep && len(shift) < 0.01f)
			return;
		if (m_firstStep)
		{
			for (int i = 1; i < m_count; ++i)
				m_prev[i] = m_fixed[i] ? m_pos[i] : sub(m_pos[i], scale(m_vel[i], dt));
			m_firstStep = false;
		}
		const float damp = 0.995f;
		float maxMove = 0.0f;
		for (int i = 1; i < m_count; ++i)
		{
			if (m_fixed[i])
				continue;
			V3 p = m_pos[i];
			V3 v = sub(p, m_prev[i]);
			V3 n;
			n.x = p.x + v.x * damp + shift.x;
			n.y = p.y + v.y * damp + shift.y;
			n.z = p.z + v.z * damp - gravity * dt * dt + shift.z;
			m_prev[i] = add(p, shift);
			m_pos[i] = n;
		}
		for (int it = 0; it < ITERATIONS; ++it)
		{
			for (int k = 0; k < m_linkCount; ++k)
				solveLink(m_link[k]);
			for (int i = 1; i < m_count; ++i)
			{
				if (m_fixed[i])
					continue;
				float gz = ground ? ground(ctx, m_pos[i].x, m_pos[i].y) : -1.0e9f;
				if (floorZ > gz)
					gz = floorZ;
				gz += m_radius[i];
				if (m_pos[i].z < gz)
				{
					m_pos[i].z = gz;
					// ground friction: lose most of the sideways speed while touching
					m_prev[i].x = m_pos[i].x + (m_prev[i].x - m_pos[i].x) * FRICTION;
					m_prev[i].y = m_pos[i].y + (m_prev[i].y - m_pos[i].y) * FRICTION;
					if (m_prev[i].z < m_pos[i].z)
						m_prev[i].z = m_pos[i].z;
				}
			}
		}
		for (int i = 1; i < m_count; ++i)
		{
			float mv = len(sub(m_pos[i], m_prev[i])) / dt;
			if (mv > maxMove)
				maxMove = mv;
		}
		if (maxMove < SLEEP_SPEED)
		{
			if (++m_sleepSteps > SLEEP_STEPS)
				m_asleep = true;
		}
		else
		{
			m_sleepSteps = 0;
			m_asleep = false;
		}
	}

	/// world matrix per bone (12 floats, same layout as init). out[0] = the start matrix of pivot 0.
	void pose(float (*out)[12]) const
	{
		float rot[MAX_BONES][9];	// rotation delta per bone (3x3, row major)
		setIdentity(rot[0]);
		memcpy(out[0], m_start[0], sizeof(out[0]));
		for (int i = 1; i < m_count; ++i)
		{
			if (m_fixed[i])
			{
				setIdentity(rot[i]);
				memcpy(out[i], m_start[i], sizeof(out[i]));
				continue;
			}
			int p = m_parent[i];
			const float *pr = (p >= 1) ? rot[p] : rot[0];
			int c1 = m_child1[i];
			int c2 = m_child2[i];
			if (c1 >= 0 && c2 >= 0)
			{
				float b0[9], b1[9];
				if (basis(sub(m_pos0[c1], m_pos0[i]), sub(m_pos0[c2], m_pos0[i]), b0) &&
					basis(sub(m_pos[c1], m_pos[i]), sub(m_pos[c2], m_pos[i]), b1))
					mulABt(b1, b0, rot[i]);	// R = B1 * B0^T
				else
					memcpy(rot[i], pr, sizeof(rot[i]));
			}
			else if (c1 >= 0)
			{
				// turn the parent's delta so this bone points at its child again (keeps the parent's twist)
				V3 d0 = mulV(pr, sub(m_pos0[c1], m_pos0[i]));
				V3 d1 = sub(m_pos[c1], m_pos[i]);
				float arc[9];
				shortestArc(d0, d1, arc);
				mulAB(arc, pr, rot[i]);
			}
			else
			{
				memcpy(rot[i], pr, sizeof(rot[i]));
			}
			// out = delta * start rotation, at the particle position
			const float *s = m_start[i];
			for (int r = 0; r < 3; ++r)
			{
				for (int c = 0; c < 3; ++c)
					out[i][r * 4 + c] = rot[i][r * 3 + 0] * s[0 * 4 + c] + rot[i][r * 3 + 1] * s[1 * 4 + c] + rot[i][r * 3 + 2] * s[2 * 4 + c];
			}
			out[i][3] = m_pos[i].x;
			out[i][7] = m_pos[i].y;
			out[i][11] = m_pos[i].z;
		}
	}

	/// longest bone-parent length error (for the self-test)
	float maxLinkError() const
	{
		float e = 0.0f;
		for (int k = 0; k < m_linkCount; ++k)
		{
			const Link &l = m_link[k];
			if (l.minFactor > 0.0f)
				continue;
			float d = fabsf(dist(m_pos[l.a], m_pos[l.b]) - l.rest);
			if (d > e)
				e = d;
		}
		return e;
	}

	static const int ITERATIONS = 8;
	static constexpr float FAR_BONE = 40.0f;	// a bone this far from the model's root at the take-over is "parked" 
	static constexpr float MIN_LEN = 0.05f;
	static constexpr float RADIUS = 0.45f;	// limbs (x skeleton size / 12)
	static constexpr float TRUNK_RADIUS = 0.75f;	// pelvis / chest
	static constexpr float FRICTION = 0.4f;
	static constexpr float SLEEP_SPEED = 0.6f;
	static const int SLEEP_STEPS = 45;

private:
	struct Link
	{
		int a, b;
		float rest;
		float minFactor;	// 0 = rigid; > 0 = only keep at least minFactor * rest apart
	};

	void addLink(int a, int b, float minFactor)
	{
		if (m_linkCount >= MAX_LINKS)
			return;
		Link &l = m_link[m_linkCount++];
		l.a = a;
		l.b = b;
		l.rest = dist(m_pos0[a], m_pos0[b]);
		l.minFactor = minFactor;
	}

	void solveLink(const Link &l)
	{
		V3 d = sub(m_pos[l.b], m_pos[l.a]);
		float L = len(d);
		float target = l.rest;
		if (l.minFactor > 0.0f)
		{
			target = l.rest * l.minFactor;
			if (L >= target)
				return;
		}
		if (L < 1.0e-6f)
		{
			if (target < 1.0e-6f)
				return;
			d.x = 0.0f; d.y = 0.0f; d.z = 1.0f; L = 1.0f;
			V3 half = scale(d, 0.5f * target);
			m_pos[l.a] = sub(m_pos[l.a], half);
			m_pos[l.b] = add(m_pos[l.b], half);
			return;
		}
		float k = 0.5f * (L - target) / L;
		V3 c = scale(d, k);
		m_pos[l.a] = add(m_pos[l.a], c);
		m_pos[l.b] = sub(m_pos[l.b], c);
	}

	static V3 add(const V3 &a, const V3 &b) { V3 r = { a.x + b.x, a.y + b.y, a.z + b.z }; return r; }
	static V3 sub(const V3 &a, const V3 &b) { V3 r = { a.x - b.x, a.y - b.y, a.z - b.z }; return r; }
	static V3 scale(const V3 &a, float s) { V3 r = { a.x * s, a.y * s, a.z * s }; return r; }
	static float dot(const V3 &a, const V3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	static V3 cross(const V3 &a, const V3 &b) { V3 r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; return r; }
	static float len(const V3 &a) { return sqrtf(dot(a, a)); }
	static float dist(const V3 &a, const V3 &b) { return len(sub(a, b)); }
	static void setIdentity(float *m) { for (int i = 0; i < 9; ++i) m[i] = (i % 4 == 0) ? 1.0f : 0.0f; }
	static V3 mulV(const float *m, const V3 &v)
	{
		V3 r = { m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z, m[6] * v.x + m[7] * v.y + m[8] * v.z };
		return r;
	}
	static void mulAB(const float *a, const float *b, float *o)
	{
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 3; ++c)
				o[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c] + a[r * 3 + 1] * b[1 * 3 + c] + a[r * 3 + 2] * b[2 * 3 + c];
	}
	static void mulABt(const float *a, const float *b, float *o)
	{
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 3; ++c)
				o[r * 3 + c] = a[r * 3 + 0] * b[c * 3 + 0] + a[r * 3 + 1] * b[c * 3 + 1] + a[r * 3 + 2] * b[c * 3 + 2];
	}
	/// orthonormal basis as COLUMNS e1 = a, e3 = a x b, e2 = e3 x e1
	static bool basis(const V3 &a, const V3 &b, float *m)
	{
		float la = len(a);
		V3 c = cross(a, b);
		float lc = len(c);
		if (la < 1.0e-6f || lc < 1.0e-6f)
			return false;
		V3 e1 = scale(a, 1.0f / la);
		V3 e3 = scale(c, 1.0f / lc);
		V3 e2 = cross(e3, e1);
		m[0] = e1.x; m[1] = e2.x; m[2] = e3.x;
		m[3] = e1.y; m[4] = e2.y; m[5] = e3.y;
		m[6] = e1.z; m[7] = e2.z; m[8] = e3.z;
		return true;
	}
	/// rotation turning direction a onto direction b
	static void shortestArc(const V3 &a, const V3 &b, float *m)
	{
		float la = len(a), lb = len(b);
		setIdentity(m);
		if (la < 1.0e-6f || lb < 1.0e-6f)
			return;
		V3 u = scale(a, 1.0f / la);
		V3 v = scale(b, 1.0f / lb);
		V3 axis = cross(u, v);
		float s = len(axis);
		float c = dot(u, v);
		if (s < 1.0e-6f)
		{
			if (c > 0.0f)
				return;
			// opposite: turn 180 degrees about any axis at right angles to u
			V3 t = (fabsf(u.x) < 0.9f) ? V3{ 1.0f, 0.0f, 0.0f } : V3{ 0.0f, 1.0f, 0.0f };
			axis = cross(u, t);
			s = len(axis);
			axis = scale(axis, 1.0f / s);
			s = 0.0f;
			c = -1.0f;
		}
		else
		{
			axis = scale(axis, 1.0f / s);
		}
		float t = 1.0f - c;
		float x = axis.x, y = axis.y, z = axis.z;
		m[0] = t * x * x + c;     m[1] = t * x * y - s * z; m[2] = t * x * z + s * y;
		m[3] = t * x * y + s * z; m[4] = t * y * y + c;     m[5] = t * y * z - s * x;
		m[6] = t * x * z - s * y; m[7] = t * y * z + s * x; m[8] = t * z * z + c;
	}

	int m_count;
	int m_linkCount;
	int m_sleepSteps;
	bool m_asleep;
	bool m_firstStep;
	bool m_fixed[MAX_BONES];
	int m_parent[MAX_BONES];
	int m_child1[MAX_BONES];
	int m_child2[MAX_BONES];
	float m_start[MAX_BONES][12];
	V3 m_pos0[MAX_BONES];
	V3 m_pos[MAX_BONES];
	V3 m_prev[MAX_BONES];
	V3 m_vel[MAX_BONES];
	float m_radius[MAX_BONES];
	Link m_link[MAX_LINKS];
};
