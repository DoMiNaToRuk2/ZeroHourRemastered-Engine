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

// 0 Hour Remastered (heat haze): the collector's maths. Pure (no game types, standard C++ only), so the offline self-test
// (scratchpad\haze\hz_selftest.cmd) compiles this very file. Drawing only; no random numbers.
//
// - HazeClassify: which particle systems are hot, decided once per template from its name, its picture and how it is blended.
// - HazeGrid: the frame's hot particles are added into coarse world cells (24 x 24 x 32 units); each cell becomes one heat
//   source at its particles' weighted middle. A big fire is several cells, a row of small fires stays separate, and thousands
//   of particles never become more than HAZE_MAX_OUT sources.

#pragma once

#include <math.h>
#include <string.h>

namespace RemasterHeatHazeMath
{

enum HazeClass
{
	HAZE_NONE = 0,
	HAZE_FIRE,	///< fires, fireballs, burning things
	HAZE_FLAME,	///< flame weapons' streams (flamethrowers, the Dragon tank, napalm)
	HAZE_EXHAUST	///< missile and jet exhausts (only the newest particles, next to the nozzle)
};

enum HazeShader { HAZE_SHADER_ADDITIVE = 0, HAZE_SHADER_ALPHA, HAZE_SHADER_OTHER };
enum HazeParticleType { HAZE_TYPE_PARTICLE = 0, HAZE_TYPE_STREAK, HAZE_TYPE_OTHER };

inline char hazeLower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/// Case-insensitive "does name contain word"
inline bool hazeHas(const char* name, const char* word)
{
	if (name == nullptr || word == nullptr)
		return false;
	const size_t n = strlen(name), w = strlen(word);
	if (w == 0 || w > n)
		return false;
	for (size_t i = 0; i + w <= n; ++i)
	{
		size_t k = 0;
		while (k < w && hazeLower(name[i + k]) == hazeLower(word[k]))
			++k;
		if (k == w)
			return true;
	}
	return false;
}

/// Case-insensitive "does name start with word"
inline bool hazeStarts(const char* name, const char* word)
{
	if (name == nullptr || word == nullptr)
		return false;
	size_t k = 0;
	while (word[k] != 0 && name[k] != 0 && hazeLower(name[k]) == hazeLower(word[k]))
		++k;
	return word[k] == 0;
}

/// Which kind of heat a particle system is (HAZE_NONE for everything that is not hot: smoke, dust, water, sparks, lens flares,
/// toxins, radiation, the microwave tank's own smudges, gun muzzle flashes, cinematics' set dressing).
inline HazeClass HazeClassify(const char* systemName, const char* pictureName, int shader, int type)
{
	if (systemName == nullptr || pictureName == nullptr)
		return HAZE_NONE;
	static const char* const never[] = { "Toxi", "Anthrax", "Chem", "Poison", "Gamma", "Radiat", "Neutron", "Water", "Splash", "Snow", "Microwave", "EMP",
		"MuzzleFlash", "Spark", "Debris", "Heal", "Repair", "Cash", "Hack", "CINE_" };
	for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); ++i)
		if (hazeHas(systemName, never[i]))
			return HAZE_NONE;
	// exhausts by name: missile exhaust trails and jet engine glows, however they are drawn
	if (hazeHas(systemName, "Exhaust") || hazeHas(systemName, "Afterburner") || hazeHas(systemName, "JetLenzflare") || hazeHas(systemName, "EngineFlare"))
		return HAZE_EXHAUST;
	if (type != HAZE_TYPE_PARTICLE || shader == HAZE_SHADER_OTHER)
		return HAZE_NONE;
	// flame weapons: the flamethrower pictures (glowing or blended; the dark smoke ones have "smoke" in the picture's name)
	if (hazeStarts(pictureName, "EXFthrower") && !hazeHas(pictureName, "smoke"))
		return HAZE_FLAME;
	if (hazeStarts(pictureName, "EXSmolderingFire"))
		return HAZE_FIRE;
	if (shader != HAZE_SHADER_ADDITIVE)
		return HAZE_NONE;	// fire glows: it is drawn additively. Blended pictures are smoke and dust.
	if (hazeStarts(pictureName, "EXexplo0") || hazeStarts(pictureName, "EXFire0") || hazeStarts(pictureName, "EXFireball") || hazeStarts(pictureName, "EXHeat"))
		return HAZE_FIRE;
	return HAZE_NONE;
}

struct HazeOut
{
	float x, y, z;
	float radius;
	float strength;
	float rise;
	int cls;
};

const int HAZE_MAX_OUT = 64;
const int HAZE_GRID_CELLS = 512;	///< open-addressed table (a power of two)
const float HAZE_CELL_XY = 24.0f, HAZE_CELL_Z = 32.0f;
/// A cell's weight (sum of opacity x size x size) that gives its class's nominal strength; a camp-fire sized flame is about this
const float HAZE_WEIGHT_REF = 160.0f;
const float HAZE_RADIUS_MIN = 5.0f, HAZE_RADIUS_MAX = 38.0f;
/// An exhaust only heats the air next to the nozzle: its newest particles
const unsigned HAZE_EXHAUST_NEWEST = 10;

/// How strong a cell of the given weight shimmers: in proportion to the weight (so a fire that lies across two cells adds up
/// to the same as in one; the renderer's mask adds the cells and levels the sum off smoothly), at most HAZE_STRENGTH_MAX
const float HAZE_STRENGTH_MAX = 3.0f;
inline float HazeStrength(float weight, int cls)
{
	if (!(weight > 0.0f))
		return 0.0f;
	const float nominal = cls == HAZE_EXHAUST ? 0.6f : (cls == HAZE_FLAME ? 1.0f : 0.9f);
	const float s = nominal * weight / HAZE_WEIGHT_REF;
	return s < HAZE_STRENGTH_MAX ? s : HAZE_STRENGTH_MAX;
}

/// A beam's strength from its width: thin target painters (under 0.6 units) none, a laser cannon about 0.3, the widest 0.45
inline float HazeBeamStrength(float width)
{
	float t = (width - 0.6f) / 2.4f;
	if (!(t > 0.0f))
		return 0.0f;
	if (t > 1.0f)
		t = 1.0f;
	return 0.45f * t;
}

class HazeGrid
{
public:
	HazeGrid() { clear(); }

	void clear()
	{
		memset(m_cells, 0, sizeof(m_cells));
		m_used = 0;
		m_dropped = 0;
		m_particles = 0;
	}

	/// One hot particle: world position, its size (world units), its opacity 0..1, its class
	void add(float x, float y, float z, float size, float alpha, int cls)
	{
		if (!(alpha > 0.0f) || !(size > 0.0f) || cls == HAZE_NONE)
			return;
		if (alpha > 1.0f)
			alpha = 1.0f;
		if (size > 60.0f)
			size = 60.0f;
		const float gain = cls == HAZE_EXHAUST ? 2.5f : 1.0f;	// exhaust particles are tiny; the air behind a rocket motor is very hot
		const float w = alpha * size * size * gain;
		const int ix = (int)floorf(x / HAZE_CELL_XY), iy = (int)floorf(y / HAZE_CELL_XY), iz = (int)floorf(z / HAZE_CELL_Z);
		unsigned h = ((unsigned)ix * 73856093u) ^ ((unsigned)iy * 19349663u) ^ ((unsigned)iz * 83492791u);
		for (int probe = 0; probe < 16; ++probe, ++h)
		{
			Cell& c = m_cells[h & (HAZE_GRID_CELLS - 1)];
			if (c.w > 0.0 && (c.ix != ix || c.iy != iy || c.iz != iz))
				continue;
			if (!(c.w > 0.0))
			{
				c.ix = ix;
				c.iy = iy;
				c.iz = iz;
				++m_used;
			}
			c.w += w;
			c.x += w * x;
			c.y += w * y;
			c.z += w * z;
			c.sq += w * ((double)x * x + (double)y * y + (double)z * z);
			c.size += w * size;
			if (cls == HAZE_FLAME || (cls == HAZE_FIRE && c.cls != HAZE_FLAME) || c.cls == HAZE_NONE)
				c.cls = cls;
			++m_particles;
			return;
		}
		++m_dropped;
	}

	/// The frame's sources, strongest first; at most max (and HAZE_MAX_OUT)
	int finish(HazeOut* out, int max) const
	{
		if (max > HAZE_MAX_OUT)
			max = HAZE_MAX_OUT;
		int n = 0;
		float weights[HAZE_MAX_OUT];
		for (int i = 0; i < HAZE_GRID_CELLS; ++i)
		{
			const Cell& c = m_cells[i];
			if (!(c.w > 0.0))
				continue;
			HazeOut o;
			o.x = (float)(c.x / c.w);
			o.y = (float)(c.y / c.w);
			o.z = (float)(c.z / c.w);
			double var = c.sq / c.w - ((double)o.x * o.x + (double)o.y * o.y + (double)o.z * o.z);
			if (!(var > 0.0))
				var = 0.0;
			float r = 1.3f * (float)sqrt(var) + 0.8f * (float)(c.size / c.w);
			if (r < HAZE_RADIUS_MIN)
				r = HAZE_RADIUS_MIN;
			if (r > HAZE_RADIUS_MAX)
				r = HAZE_RADIUS_MAX;
			o.radius = r;
			o.cls = c.cls;
			o.strength = HazeStrength((float)c.w, c.cls);
			o.rise = c.cls == HAZE_EXHAUST ? 0.15f : (c.cls == HAZE_FLAME ? 0.45f : 0.9f);
			if (!(o.strength > 0.01f))
				continue;
			// insertion by weight, strongest first; the weakest falls off the end when full
			int at = n;
			while (at > 0 && weights[at - 1] < (float)c.w)
				--at;
			if (at >= max)
				continue;
			const int last = n < max ? n : max - 1;
			for (int k = last; k > at; --k)
			{
				out[k] = out[k - 1];
				weights[k] = weights[k - 1];
			}
			out[at] = o;
			weights[at] = (float)c.w;
			if (n < max)
				++n;
		}
		return n;
	}

	int used() const { return m_used; }
	int dropped() const { return m_dropped; }
	int particles() const { return m_particles; }

private:
	struct Cell
	{
		double w, x, y, z, sq, size;
		int ix, iy, iz, cls;
	};
	Cell m_cells[HAZE_GRID_CELLS];
	int m_used, m_dropped, m_particles;
};

} // namespace RemasterHeatHazeMath
