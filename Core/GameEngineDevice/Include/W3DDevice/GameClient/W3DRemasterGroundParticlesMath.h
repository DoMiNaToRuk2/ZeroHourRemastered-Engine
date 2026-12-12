// 0 Hour Remastered (RemasterGroundParticles): the sums behind ground particles that follow the shape of the ground.
// Drawing only.
//
// A classic ground-aligned particle (dust rings, scorch smoke, shock rings: IsGroundAligned in the game's data) is one flat
// square lying level at the particle's height. On a slope or over a bump half of it disappears into the ground and the other
// half floats. With the switch on the same square (same place, size, turn, picture and colour - those come from the game and
// are not changed) is cut into a small grid and every grid point is put on the ground under it, keeping the height the
// particle had over the ground at its middle. So on level ground the result is the classic square exactly.
//   - A particle far above or below the ground at its middle (on a bridge, on a roof, in the air) stays the classic flat square.
//   - Over water the grid never sinks below the water (the caller passes the water's height as a floor).
// Plain C++ with no engine headers, so the offline self-test (sv_selftest.cpp) compiles this very file. No random numbers.

#pragma once

#include <math.h>

namespace RemasterGroundParticles
{
	struct Vertex
	{
		float x, y, z;
		float u, v;
	};

	const float CELL = 5.0f;			// world units: the grid's squares are at most this wide (the ground's own squares are 10)
	const int MAX_CELLS = 12;			// per side; a larger particle gets wider squares
	const float MIN_LIFT = 0.4f;		// world units: the grid is never closer to the ground than this (so it does not flicker)
	const float MAX_OFFSET = 10.0f;		// a particle further than this above / below the ground at its middle stays flat
	const int MAX_VERTICES = (MAX_CELLS + 1) * (MAX_CELLS + 1);
	const int MAX_INDICES = MAX_CELLS * MAX_CELLS * 6;

	// how many squares per side the grid of a particle of this size gets (the square's full width is 2 x size)
	inline int cellsFor(float size)
	{
		if (!(size > 0.0f))
			return 1;
		int n = (int)ceilf(2.0f * size / CELL);
		if (n < 1)
			n = 1;
		if (n > MAX_CELLS)
			n = MAX_CELLS;
		return n;
	}

	// does a particle this high over the ground at its middle follow the ground?
	inline bool follows(float particleZ, float groundZ)
	{
		const float offset = particleZ - groundZ;
		return offset >= -MAX_OFFSET && offset <= MAX_OFFSET;
	}

	// the height of one grid point: the ground under it plus the particle's own height over the ground (never less than
	// MIN_LIFT), and never below the floor (the water, when there is any)
	inline float heightAt(float groundHere, float particleZ, float groundAtMiddle, bool hasFloor, float floorZ)
	{
		float lift = particleZ - groundAtMiddle;
		if (lift < MIN_LIFT)
			lift = MIN_LIFT;
		float z = groundHere + lift;
		if (hasFloor && z < floorZ + MIN_LIFT)
			z = floorZ + MIN_LIFT;
		return z;
	}

	// The classic square's corner for (a, b) in -1..1: the same corners, turn and picture as WW3D's point group draws for a
	// particle that is not turned to the camera (corner a=b=1 has u=v=0). orientation is the classic 0..255 turn.
	inline void place(float px, float py, float size, unsigned char orientation, float a, float b, float& x, float& y, float& u, float& v)
	{
		const float angle = (float)orientation / 255.0f * 6.28318530718f;
		const float c = cosf(angle), s = sinf(angle);
		// the classic code turns (1,0,0) into (c,-s) and (0,1,0) into (s,c)
		x = px + (a * c + b * s) * size;
		y = py + (-a * s + b * c) * size;
		u = 0.5f - 0.5f * a;
		v = 0.5f - 0.5f * b;
	}

	// Builds one particle's grid. ground(x, y) gives the drawn ground's height. Returns the squares per side (the grid has
	// (n+1) x (n+1) points, row by row); a particle that does not follow the ground comes back as the classic flat square (n = 1).
	template <class GroundFn>
	inline int build(float px, float py, float pz, float size, unsigned char orientation, GroundFn ground, bool hasFloor, float floorZ, Vertex* out)
	{
		const float middle = ground(px, py);
		const bool follow = follows(pz, middle);
		const int n = follow ? cellsFor(size) : 1;
		for (int j = 0; j <= n; ++j)
		{
			const float b = 1.0f - 2.0f * (float)j / (float)n;
			for (int i = 0; i <= n; ++i)
			{
				const float a = 1.0f - 2.0f * (float)i / (float)n;
				Vertex& vert = *out++;
				place(px, py, size, orientation, a, b, vert.x, vert.y, vert.u, vert.v);
				vert.z = follow ? heightAt(ground(vert.x, vert.y), pz, middle, hasFloor, floorZ) : pz;
			}
		}
		return n;
	}

	// the triangles of a grid with n squares per side whose first point is number base; returns how many indices were written
	inline int indices(int n, unsigned short base, unsigned short* out)
	{
		int count = 0;
		for (int j = 0; j < n; ++j)
		{
			for (int i = 0; i < n; ++i)
			{
				const unsigned short p0 = (unsigned short)(base + j * (n + 1) + i);
				const unsigned short p1 = (unsigned short)(p0 + 1);
				const unsigned short p2 = (unsigned short)(p0 + (n + 1));
				const unsigned short p3 = (unsigned short)(p2 + 1);
				out[count++] = p0;
				out[count++] = p2;
				out[count++] = p3;
				out[count++] = p3;
				out[count++] = p1;
				out[count++] = p0;
			}
		}
		return count;
	}
}

// Hemisphere ambient (RemasterSkyAmbient): the two tints from the map's sun colour. The light bounced off the ground is weaker than
// the classic ambient and takes half of its hue from the sun (warm sun = warm bounce, blue moon = bluish bounce), half from the
// designed warm tint. A wall (half sky, half ground) gets the average of the two, which is the designed SIDE tint: a little darker
// and cooler than the classic ambient (sky fill in the shade). The sky tint is 2 x SIDE - ground, so faces looking up get the cool
// sky light (their red stays at about the classic value: tops are already near white in the sun).
// (Iteration 8: the first design kept the average at exactly the classic ambient; walls then looked identical and the tops are
// clamped at white, so nothing showed.) strength 0 = both 1 (nothing changes), 1 = designed. Results: ground 0..1, sky 0..4.
namespace W3DRemasterSkyAmbientMath
{
	inline void tints(const float sun[3], float strength, float sky[3], float ground[3])
	{
		static const float GROUND[3] = { 0.86f, 0.78f, 0.62f };
		static const float SIDE[3] = { 0.88f, 0.92f, 1.02f };
		float top = sun[0] > sun[1] ? sun[0] : sun[1];
		if (sun[2] > top)
			top = sun[2];
		for (int i = 0; i < 3; ++i)
		{
			const float hue = top > 0.001f && sun[i] > 0.0f ? sun[i] / top : (top > 0.001f ? 0.0f : 1.0f);
			float g = 1.0f + strength * (0.5f * (GROUND[i] + 0.75f * hue) - 1.0f);
			if (!(g > 0.0f))
				g = 0.0f;
			if (g > 1.0f)
				g = 1.0f;
			float side = 1.0f + strength * (SIDE[i] - 1.0f);
			if (!(side > 0.0f))
				side = 0.0f;
			float k = 2.0f * side - g;
			if (!(k > 0.0f))
				k = 0.0f;
			if (k > 4.0f)
				k = 4.0f;
			ground[i] = g;
			sky[i] = k;
		}
	}
}
