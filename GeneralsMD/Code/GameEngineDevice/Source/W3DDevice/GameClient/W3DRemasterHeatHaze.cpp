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

// 0 Hour Remastered (heat haze): the collector. The particle drawing code hands over every system it draws; hot ones (fire,
// flame weapons, exhausts: W3DRemasterHeatHazeMath.h) add their on-screen particles to a coarse world grid. The laser drawing
// code hands over every beam it draws. Once per drawn frame the renderer features take the result (W3DRemasterRenderTools.cpp)
// and give it to the native renderer, which bends the finished 3D picture over the sources.
// DRAWING ONLY: everything here is read from client objects while they are being drawn; nothing is written back, no logic
// object is touched, no random numbers are used (GameLogicRandom or any other), nothing is saved or sent.

#include "GameClient/RemasterHeatHaze.h"
#include "W3DDevice/GameClient/W3DRemasterHeatHaze.h"
#include "W3DDevice/GameClient/W3DRemasterHeatHazeMath.h"

#include "GameClient/ParticleSys.h"

#include <unordered_map>
#include <stdio.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

using namespace RemasterHeatHazeMath;

bool g_remasterHeatHazeCollect = false;
bool g_remasterHeatHazeScan = false;

namespace
{

const int kMaxBeamPoints = 24;
const float kBeamStep = 16.0f;

HazeGrid s_grid;
HazeOut s_beams[kMaxBeamPoints];
int s_beamCount = 0;
std::unordered_map<const ParticleSystemTemplate*, unsigned char> s_classes;	///< decided once per template
double s_clock = 0.0;
DWORD s_lastTick = 0;
bool s_haveTick = false;

// testing aid: the whole map's heat in 160 x 160 unit squares (this frame)
const int kScanCells = 96;
const float kScanCell = 160.0f;
struct ScanCell
{
	int ix, iy;
	double w, x, y;
};
ScanCell s_scan[kScanCells];
int s_scanCount = 0;
const char* s_scanTopName = "";	///< testing aid: the system (anywhere on the map) with the most heat this frame
double s_scanTopWeight = 0.0;
const char* s_topName = "";	///< testing aid: the on-screen system that added the most heat this frame
double s_topWeight = 0.0;

/// How much a particle glows, 0..1. A glowing (additive) picture is as bright as its colour: many fade to black with their
/// opacity still 1, and some are drawn black on purpose, so the colour counts. A blended picture is as strong as its opacity.
float hazeGlow(Particle* p, bool additive)
{
	float a = p->getAlpha();
	if (!(a > 0.0f))
		return 0.0f;
	if (a > 1.0f)
		a = 1.0f;
	if (additive)
	{
		const RGBColor* c = p->getColor();
		float m = c->red > c->green ? c->red : c->green;
		if (c->blue > m)
			m = c->blue;
		if (!(m > 0.0f))
			return 0.0f;
		a *= m < 1.0f ? m : 1.0f;
	}
	return a;
}

int hazeClassOf(ParticleSystem* sys)
{
	const ParticleSystemTemplate* tmpl = sys->getTemplate();
	if (tmpl == nullptr)
		return HAZE_NONE;
	const auto it = s_classes.find(tmpl);
	if (it != s_classes.end())
		return it->second;
	int shader = HAZE_SHADER_OTHER;
	if (sys->getShaderType() == ParticleSystemInfo::ADDITIVE)
		shader = HAZE_SHADER_ADDITIVE;
	else if (sys->getShaderType() == ParticleSystemInfo::ALPHA)
		shader = HAZE_SHADER_ALPHA;
	const int type = sys->isUsingParticles() ? HAZE_TYPE_PARTICLE : (sys->isUsingStreak() ? HAZE_TYPE_STREAK : HAZE_TYPE_OTHER);
	const int cls = HazeClassify(tmpl->getName().str(), sys->getParticleTypeName().str(), shader, type);
	s_classes[tmpl] = (unsigned char)cls;
	return cls;
}

} // namespace

void W3DRemasterHeatHaze_Enable(bool on, bool scan)
{
	g_remasterHeatHazeCollect = on;
	g_remasterHeatHazeScan = on && scan;
	s_scanCount = 0;
	s_grid.clear();
	s_beamCount = 0;
	s_haveTick = false;
}

void RemasterHeatHaze_NoteParticles(ParticleSystem* sys)
{
	if (!g_remasterHeatHazeCollect || sys == nullptr)
		return;
	const int cls = hazeClassOf(sys);
	if (cls == HAZE_NONE)
		return;
	const bool additive = sys->getShaderType() == ParticleSystemInfo::ADDITIVE;
	double weight = 0.0;
	// an exhaust only heats the air at the nozzle: its newest particles (each new particle's number is one higher)
	UnsignedInt newest = 0;
	if (cls == HAZE_EXHAUST)
	{
		for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
			if (!p->isCulled() && p->getPersonality() > newest)
				newest = p->getPersonality();
	}
	for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
	{
		if (p->isCulled())
			continue;
		if (cls == HAZE_EXHAUST && newest - p->getPersonality() >= HAZE_EXHAUST_NEWEST)
			continue;
		const Coord3D* pos = p->getPosition();
		Real size = p->getSize();
		if (cls == HAZE_EXHAUST && size < 2.0f)
			size = 2.0f;	// streak trails are hair-thin; the hot air round them is not
		const float glow = hazeGlow(p, additive);
		s_grid.add(pos->x, pos->y, pos->z, size, glow, cls);
		weight += glow * (size < 60.0f ? size : 60.0f) * (size < 60.0f ? size : 60.0f);
	}
	if (weight > s_topWeight)
	{
		s_topWeight = weight;
		s_topName = sys->getTemplate()->getName().str();	// the template outlives the frame
	}
}

void RemasterHeatHaze_ScanParticles(ParticleSystem* sys)
{
	if (!g_remasterHeatHazeScan || sys == nullptr)
		return;
	const int cls = hazeClassOf(sys);
	if (cls != HAZE_FIRE && cls != HAZE_FLAME)
		return;
	const bool scanAdditive = sys->getShaderType() == ParticleSystemInfo::ADDITIVE;
	double total = 0.0;
	for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
	{
		const Coord3D* pos = p->getPosition();
		const Real a = hazeGlow(p, scanAdditive);
		Real size = p->getSize();
		if (!(a > 0.0f) || !(size > 0.0f))
			continue;
		if (size > 60.0f)
			size = 60.0f;
		const double w = a * size * size;
		const int ix = (int)floorf(pos->x / kScanCell), iy = (int)floorf(pos->y / kScanCell);
		int k = 0;
		while (k < s_scanCount && (s_scan[k].ix != ix || s_scan[k].iy != iy))
			++k;
		if (k == s_scanCount)
		{
			if (s_scanCount == kScanCells)
				continue;
			s_scan[s_scanCount].ix = ix;
			s_scan[s_scanCount].iy = iy;
			s_scan[s_scanCount].w = s_scan[s_scanCount].x = s_scan[s_scanCount].y = 0.0;
			++s_scanCount;
		}
		s_scan[k].w += w;
		total += w;
		s_scan[k].x += w * pos->x;
		s_scan[k].y += w * pos->y;
	}
	if (total > s_scanTopWeight)
	{
		s_scanTopWeight = total;
		s_scanTopName = sys->getTemplate()->getName().str();
	}
}

void W3DRemasterHeatHaze_ScanText(char* text, int size)
{
	if (text == nullptr || size < 1)
		return;
	text[0] = 0;
	int used = 0;
	for (int n = 0; n < 4; ++n)
	{
		int best = -1;
		for (int k = 0; k < s_scanCount; ++k)
			if (s_scan[k].w > 0.0 && (best < 0 || s_scan[k].w > s_scan[best].w))
				best = k;
		if (best < 0)
			break;
		const int wrote = snprintf(text + used, (size_t)(size - used), "%s%.0f,%.0f(%.0f)", used ? " " : "", s_scan[best].x / s_scan[best].w, s_scan[best].y / s_scan[best].w, s_scan[best].w);
		if (wrote < 0 || wrote >= size - used)
			break;
		used += wrote;
		s_scan[best].w = 0.0;
	}
	if (used > 0 && used < size - 2)
		snprintf(text + used, (size_t)(size - used), " top %s", s_scanTopName);
}

void RemasterHeatHaze_NoteBeam(const Coord3D* start, const Coord3D* end, Real width)
{
	if (!g_remasterHeatHazeCollect || start == nullptr || end == nullptr)
		return;
	const float strength = HazeBeamStrength(width);
	if (!(strength > 0.0f))
		return;
	const float dx = end->x - start->x, dy = end->y - start->y, dz = end->z - start->z;
	const float length = sqrtf(dx * dx + dy * dy + dz * dz);
	if (!(length > 1.0f) || !(length < 20000.0f))
		return;
	int steps = (int)(length / kBeamStep) + 1;
	if (steps > 12)
		steps = 12;
	float radius = width * 2.5f;
	if (radius < 5.0f)
		radius = 5.0f;
	if (radius > 10.0f)
		radius = 10.0f;
	// beams longer than 12 steps keep their shimmer near the far end (where they hit and where the camera usually looks)
	const float span = steps * kBeamStep < length ? steps * kBeamStep : length;
	for (int i = 0; i < steps && s_beamCount < kMaxBeamPoints; ++i)
	{
		const float t = 1.0f - (span * ((float)i + 0.5f) / (float)steps) / length;
		HazeOut& o = s_beams[s_beamCount++];
		o.x = start->x + dx * t;
		o.y = start->y + dy * t;
		o.z = start->z + dz * t;
		o.radius = radius;
		o.strength = strength;
		o.rise = 0.2f;
		o.cls = HAZE_NONE;
	}
}

void RemasterHeatHaze_NoteHeat(float x, float y, float z, float radius, float strength)
{
	if (!g_remasterHeatHazeCollect || s_beamCount >= kMaxBeamPoints || !(strength > 0.0f))
		return;
	HazeOut& o = s_beams[s_beamCount++];
	o.x = x;
	o.y = y;
	o.z = z;
	o.radius = radius;
	o.strength = strength < 1.0f ? strength : 1.0f;
	o.rise = 0.6f;
	o.cls = HAZE_NONE;
}

int W3DRemasterHeatHaze_Take(W3DRemasterHazeSource* out, int max, bool paused, float* seconds, W3DRemasterHazeStats* stats)
{
	// the shimmer's own clock: real time (smooth at any frame rate), standing still while the game is paused; never read by logic
	const DWORD now = timeGetTime();
	if (s_haveTick && !paused)
	{
		DWORD ms = now - s_lastTick;
		if (ms > 100)
			ms = 100;	// a hitch or a loading screen does not jump the pattern
		s_clock += ms * 0.001;
		if (s_clock > 36000.0)
			s_clock -= 36000.0;
	}
	s_lastTick = now;
	s_haveTick = true;
	if (seconds)
		*seconds = (float)s_clock;

	W3DRemasterHazeStats st = {};
	st.particles = s_grid.particles();
	st.dropped = s_grid.dropped();
	int n = 0;
	if (out != nullptr && max > 0)
	{
		HazeOut cells[HAZE_MAX_OUT];
		// beams first get a share of the room (at most a third), the grid's strongest cells the rest
		int beamRoom = max / 3;
		if (beamRoom > s_beamCount)
			beamRoom = s_beamCount;
		const int cellCount = s_grid.finish(cells, max - beamRoom);
		for (int i = 0; i < cellCount + beamRoom && n < max; ++i)
		{
			const HazeOut& o = i < cellCount ? cells[i] : s_beams[i - cellCount];
			W3DRemasterHazeSource& s = out[n++];
			s.x = o.x;
			s.y = o.y;
			s.z = o.z;
			s.radius = o.radius;
			s.strength = o.strength;
			s.rise = o.rise;
			if (i >= cellCount)
				++st.beam;
			else if (o.cls == HAZE_EXHAUST)
				++st.exhaust;
			else if (o.cls == HAZE_FLAME)
				++st.flame;
			else
				++st.fire;
			if (o.strength > st.strongest)
			{
				st.strongest = o.strength;
				st.strongestX = o.x;
				st.strongestY = o.y;
			}
		}
	}
	st.topSystem = s_topName;
	if (stats)
		*stats = st;
	s_topName = "";
	s_topWeight = 0.0;
	s_grid.clear();
	s_beamCount = 0;
	s_scanCount = 0;	// (the test job's scan text, if wanted, was read before this call)
	s_scanTopName = "";
	s_scanTopWeight = 0.0;
	return n;
}
