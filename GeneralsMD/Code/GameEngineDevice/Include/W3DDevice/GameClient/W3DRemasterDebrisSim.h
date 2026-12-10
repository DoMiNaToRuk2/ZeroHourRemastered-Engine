/*
**	0 Hour Remastered: building break-up (RemasterBuildingDebris) - the CLIENT-ONLY debris simulation and its table format.
**
**	Plain C++ (std only, no engine types) so an offline self-test can compile it on its own
**	(scratchpad\debris\debris_selftest.cpp). Used by W3DRemasterDebris.cpp (draw code only).
**
**	VISUAL ONLY: nothing here is read by the game logic, nothing is saved, no game random numbers (own hash RNG seeded
**	from the object id), no logic objects, no INI. The chunks are plain render objects in the 3D scene with collision off.
**
**	Art and tables come from the debris-art track (tools\w3d\debris_art.py -> GameData\RemasterModels\0HR_Debris.hdbig):
**	  art\w3d\zhr_d*.w3d        one mesh per piece (name = file name, e.g. ZHR_DC01SLM), centred on its own middle, z up
**	  remaster\debris\debris_sets.txt    <set> <chunk> <kind> <size S|M|L> <radius> [<halfHeight>]
**	  remaster\debris\debris_hints.txt   <model> <kind,kind,...>   (optional: faction piece kinds that suit that building)
**	  remaster\debris\debris_table.txt   <model> <set> <factionSet> <sizeClass S|M|L|XL> <pieces> <dustR,G,B>
**	Tokens separated by tabs or spaces, '#' or ';' starts a comment. <model> = the building's W3D model name (any damage /
**	snow / night variant), looked up case-insensitively. A death throws <pieces> chunks from <set> and <factionSet>
**	('-' = none). A building not in the table throws faction pieces by its side (UX / CX / GX, else VX) sized by its footprint.
*/

#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

struct W3DRemasterDebrisPiece
{
	std::string set;
	std::string name;		///< render object (mesh) name, e.g. ZHR_DC01SLM
	std::string kind;		///< slab, wall, roof, girder, ...
	char size = 'M';		///< S, M or L
	float radius = 3.0f;	///< bounding radius about the origin (game units)
	float halfHeight = -1.0f;	///< height of its middle above the ground lying flat (optional 6th column; -1 = unknown)
	bool hero = false;		///< big "hero" piece (fallen wall section ZHR_D...HWL / collapsed deck ZHR_D...HDL): one each per building
};

/// Hero pieces: names ending in HWL (fallen wall section) or HDL (collapsed floor / roof deck).
inline bool W3DRemasterDebrisIsHero(const std::string& name)
{
	if (name.size() < 8)
		return false;
	const char h = (char)std::toupper((unsigned char)name[name.size() - 3]);
	const char k = (char)std::toupper((unsigned char)name[name.size() - 2]);
	const char l = (char)std::toupper((unsigned char)name[name.size() - 1]);
	return h == 'H' && (k == 'W' || k == 'D') && l == 'L';
}

struct W3DRemasterDebrisModelRow
{
	std::string model;
	std::string set;					///< '-' = none
	std::string factionSet;		///< '-' = none
	std::string sizeClass;		///< S, M, L, XL
	int pieces = 14;
	int rgb[3] = { 128, 128, 128 };	///< the building's wall colour (tints the landing dust)
};

inline bool W3DRemasterDebrisEqualNoCase(const std::string& a, const std::string& b)
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); ++i)
		if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
			return false;
	return true;
}

/// Metal piece kinds (they throw a few sparks when they first slam into the ground).
inline bool W3DRemasterDebrisIsMetalKind(const std::string& kind)
{
	static const char* const metal[] = { "girder", "truss", "tin", "pipe", "barrel", "shutter", "gun", "lamp" };
	for (size_t i = 0; i < sizeof(metal) / sizeof(metal[0]); ++i)
		if (W3DRemasterDebrisEqualNoCase(kind, metal[i]))
			return true;
	return false;
}
/// Piece kinds that catch fire naturally (wood, roofing, sacking, fuel barrels, signs); stone / concrete / metal ones burn only
/// when nothing burnable was thrown in the first half of a burst.
inline bool W3DRemasterDebrisIsFlammableKind(const std::string& kind)
{
	static const char* const burns[] = { "wood", "timber", "roof", "eave", "sandbag", "barrel", "sign" };
	for (size_t i = 0; i < sizeof(burns) / sizeof(burns[0]); ++i)
		if (W3DRemasterDebrisEqualNoCase(kind, burns[i]))
			return true;
	return false;
}
inline std::string W3DRemasterDebrisLower(std::string s)
{
	for (size_t i = 0; i < s.size(); ++i)
		s[i] = (char)std::tolower((unsigned char)s[i]);
	return s;
}

/// Split a table text into rows of tokens (comments and blank lines dropped). lineNos gets each row's line number.
inline void W3DRemasterDebrisTokens(const char* text, size_t size, std::vector<std::vector<std::string> >& out,
	std::vector<int>& lineNos)
{
	size_t pos = 0;
	int lineNo = 0;
	while (pos < size)
	{
		size_t end = pos;
		while (end < size && text[end] != '\n')
			++end;
		std::string line(text + pos, end - pos);
		pos = end + 1;
		++lineNo;
		size_t c = line.find_first_of("#;");
		if (c != std::string::npos)
			line.resize(c);
		std::vector<std::string> tok;
		size_t i = 0;
		while (i < line.size())
		{
			while (i < line.size() && std::isspace((unsigned char)line[i]))
				++i;
			size_t s = i;
			while (i < line.size() && !std::isspace((unsigned char)line[i]))
				++i;
			if (i > s)
				tok.push_back(line.substr(s, i - s));
		}
		if (!tok.empty())
		{
			out.push_back(tok);
			lineNos.push_back(lineNo);
		}
	}
}

/// debris_sets.txt: <set> <chunk> <kind> <size S|M|L> <radius>. Bad rows go to errors and are skipped.
inline void W3DRemasterParseDebrisSets(const char* text, size_t size, const std::string& source,
	std::vector<W3DRemasterDebrisPiece>& pieces, std::vector<std::string>& errors)
{
	std::vector<std::vector<std::string> > rows;
	std::vector<int> lines;
	W3DRemasterDebrisTokens(text, size, rows, lines);
	for (size_t r = 0; r < rows.size(); ++r)
	{
		const std::vector<std::string>& t = rows[r];
		W3DRemasterDebrisPiece p;
		bool ok = t.size() >= 5;
		if (ok)
		{
			p.set = t[0];
			p.name = t[1];
			p.kind = t[2];
			p.size = (char)std::toupper((unsigned char)t[3][0]);
			p.radius = (float)std::atof(t[4].c_str());
			if (t.size() >= 6)
			{
				p.halfHeight = (float)std::atof(t[5].c_str());
				if (!(p.halfHeight > 0.01f && p.halfHeight < 60.0f))
					p.halfHeight = -1.0f;
			}
			p.hero = W3DRemasterDebrisIsHero(p.name);
			ok = p.name.size() > 5 && p.name.size() <= 15 && W3DRemasterDebrisEqualNoCase(p.name.substr(0, 5), "ZHR_D")
				&& p.radius > 0.1f && p.radius < 60.0f && (p.size == 'S' || p.size == 'M' || p.size == 'L');
		}
		if (!ok)
		{
			errors.push_back(source + ":" + std::to_string(lines[r]) + ": bad piece row");
			continue;
		}
		pieces.push_back(p);
	}
}

/// debris_table.txt: <model> <set> <factionSet> <sizeClass> <pieces> [<R,G,B>]. Bad rows go to errors and are skipped.
inline void W3DRemasterParseDebrisTable(const char* text, size_t size, const std::string& source,
	std::vector<W3DRemasterDebrisModelRow>& out, std::vector<std::string>& errors)
{
	std::vector<std::vector<std::string> > rows;
	std::vector<int> lines;
	W3DRemasterDebrisTokens(text, size, rows, lines);
	for (size_t r = 0; r < rows.size(); ++r)
	{
		const std::vector<std::string>& t = rows[r];
		W3DRemasterDebrisModelRow m;
		bool ok = t.size() >= 5;
		if (ok)
		{
			m.model = t[0];
			m.set = t[1];
			m.factionSet = t[2];
			m.sizeClass = t[3];
			m.pieces = std::atoi(t[4].c_str());
			if (t.size() >= 6)
				std::sscanf(t[5].c_str(), "%d,%d,%d", &m.rgb[0], &m.rgb[1], &m.rgb[2]);
			ok = m.pieces >= 0 && m.pieces <= 64 && !(m.set == "-" && m.factionSet == "-");
		}
		if (!ok)
		{
			errors.push_back(source + ":" + std::to_string(lines[r]) + ": bad model row");
			continue;
		}
		out.push_back(m);
	}
}

/// debris_hints.txt (optional): <model> <kind,kind,...>. Returns rows as (lower-case model, lower-case kinds).
inline void W3DRemasterParseDebrisHints(const char* text, size_t size,
	std::vector<std::pair<std::string, std::vector<std::string> > >& out)
{
	std::vector<std::vector<std::string> > rows;
	std::vector<int> lines;
	W3DRemasterDebrisTokens(text, size, rows, lines);
	for (size_t r = 0; r < rows.size(); ++r)
	{
		if (rows[r].size() < 2)
			continue;
		std::vector<std::string> kinds;
		const std::string k = W3DRemasterDebrisLower(rows[r][1]);
		size_t a = 0;
		while (a <= k.size())
		{
			size_t b = k.find(',', a);
			if (b == std::string::npos) b = k.size();
			if (b > a) kinds.push_back(k.substr(a, b - a));
			a = b + 1;
		}
		if (!kinds.empty())
			out.push_back(std::make_pair(W3DRemasterDebrisLower(rows[r][0]), kinds));
	}
}

/// Dust tint from the building's wall colour: its hue at near full brightness (0.5 + 0.5 x channel / max channel), so
/// a sandy GLA building puffs warm dust and grey concrete stays grey-white. 0..255 per channel.
inline void W3DRemasterDebrisDustTint(const int rgb[3], int out[3])
{
	int m = rgb[0];
	if (rgb[1] > m) m = rgb[1];
	if (rgb[2] > m) m = rgb[2];
	for (int i = 0; i < 3; ++i)
	{
		const float f = m > 0 ? 0.5f + 0.5f * (float)(rgb[i] < 0 ? 0 : rgb[i]) / (float)m : 1.0f;
		int v = (int)(255.0f * f + 0.5f);
		out[i] = v < 0 ? 0 : (v > 255 ? 255 : v);
	}
}

/// Faction pieces for a building that is not in the table, from its ThingTemplate default owning side.
inline const char* W3DRemasterDebrisFactionSet(const std::string& side)
{
	std::string s = W3DRemasterDebrisLower(side);
	if (s.size() >= 7 && s.compare(s.size() - 7, 7, "america") == 0) return "UX";
	if (s.size() >= 5 && s.compare(s.size() - 5, 5, "china") == 0) return "CX";
	if (s.size() >= 3 && s.compare(s.size() - 3, 3, "gla") == 0) return "GX";
	return "VX";
}

/// Small own random generator (never the game's logic or client random streams).
struct W3DRemasterDebrisRng
{
	uint32_t s;
	explicit W3DRemasterDebrisRng(uint32_t seed) : s(seed * 2654435761u + 0x9E3779B9u) { if (s == 0) s = 1; }
	uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
	float unit() { return (float)(next() & 0xFFFFFF) / 16777216.0f; }		///< 0..1
	float range(float a, float b) { return a + (b - a) * unit(); }
};

/// The simulation constants (game units: a building is ~40-120 wide, a tile is 10).
struct W3DRemasterDebrisTuning
{
	float gravity = 220.0f;				///< units / s^2
	float bounce = 0.32f;					///< vertical speed kept on a bounce
	float friction = 0.55f;				///< horizontal speed kept on a bounce
	float settleSpeed = 14.0f;		///< below this vertical speed after a bounce the chunk lies still
	float lieMin = 10.0f;					///< seconds a chunk lies on the ground before it sinks (min, max)
	float lieMax = 18.0f;
	float sinkTime = 2.5f;				///< seconds to sink into the ground ("fade")
	int perBuildingMin = 6;
	int perBuildingMax = 30;
	float chunksPer1000Area = 2.2f;	///< base chunk count per 1000 square units of footprint
	int totalMax = 192;						///< all chunks alive at once (perf cap; oldest are reused)
};

struct W3DRemasterDebrisChunk
{
	bool alive = false;
	bool resting = false;
	float pos[3] = { 0, 0, 0 };
	float vel[3] = { 0, 0, 0 };
	float axis[3] = { 0, 0, 1 };
	float angle = 0.0f;
	float spin = 0.0f;						///< radians / s
	float radius = 1.0f;					///< height of its middle above the ground while tumbling
	float restHeight = 0.5f;			///< height of its middle once it lies flat (pieces are made lying flat, z up)
	float yaw = 0.0f;							///< turn about z of the flat resting pose
	float flatten = 0.0f;					///< 0 = tumbling pose, 1 = lying flat (eases in after landing)
	float age = 0.0f;
	float lieTime = 0.0f;					///< seconds lying still so far
	float lieLimit = 12.0f;
	float sink = 0.0f;						///< how far it has sunk
	float restTilt = 0.0f;				///< lying still it is tipped this much (radians) about a level axis at restTiltDir (not quite flat on the ground)
	float restTiltDir = 0.0f;
	float slopeTilt = 0.0f;				///< lying on a hillside: tipped to the ground's slope (radians, about a level axis at slopeDir; eased in with flatten)
	float slopeDir = 0.0f;
	float slideVel[2] = { 0.0f, 0.0f };	///< landed on a steep slope: it slides a little way downhill before it stops
	float slideLeft = 0.0f;
	float sinkRate = 1.0f;				///< sink speed x this (3 = pressed in by a vehicle / hidden in a neighbouring building)
	uint32_t serial = 0;					///< spawn order (to reuse the oldest)
	int bounces = 0;						///< ground hits so far (the first one may puff dust)
};

/// How far a resting chunk sinks before it is gone: its whole height lying flat (plus a little), at least 2 x radius.
inline float W3DRemasterDebrisSinkDepth(const W3DRemasterDebrisChunk& c)
{
	const float a = c.radius * 2.0f, b = c.restHeight * 2.0f + 0.5f;
	return a > b ? a : b;
}

/// Step one chunk. groundZ = terrain height under the chunk. Returns false once it has sunk away (free the slot).
inline bool W3DRemasterDebrisStep(W3DRemasterDebrisChunk& c, float dt, float groundZ, const W3DRemasterDebrisTuning& t)
{
	if (!c.alive)
		return false;
	c.age += dt;
	if (!c.resting)
	{
		c.vel[2] -= t.gravity * dt;
		c.pos[0] += c.vel[0] * dt;
		c.pos[1] += c.vel[1] * dt;
		c.pos[2] += c.vel[2] * dt;
		c.angle += c.spin * dt;
		const float floorZ = groundZ + c.radius;
		if (c.pos[2] <= floorZ)
		{
			c.pos[2] = floorZ;
			if (c.vel[2] < 0.0f)
			{
				++c.bounces;
				const float vz = -c.vel[2] * t.bounce;
				c.vel[0] *= t.friction;
				c.vel[1] *= t.friction;
				c.spin *= t.friction;
				if (vz < t.settleSpeed)
				{
					c.vel[0] = c.vel[1] = c.vel[2] = 0.0f;
					c.spin = 0.0f;
					c.resting = true;
				}
				else
					c.vel[2] = vz;
			}
		}
		if (c.age > 20.0f && !c.resting)	// safety: never fly forever (e.g. off the map)
		{
			c.resting = true;
			c.vel[0] = c.vel[1] = c.vel[2] = 0.0f;
		}
		return true;
	}
	if (c.slideLeft > 0.0f)
	{
		// sliding down a steep slope after landing (slowing down; the ground height follows the caller's sample)
		c.pos[0] += c.slideVel[0] * dt;
		c.pos[1] += c.slideVel[1] * dt;
		const float k = 1.0f - 2.5f * dt;
		c.slideVel[0] *= k > 0.0f ? k : 0.0f;
		c.slideVel[1] *= k > 0.0f ? k : 0.0f;
		c.slideLeft -= dt;
	}
	c.flatten += dt / 0.5f;	// ease into the flat resting pose
	if (c.flatten > 1.0f) c.flatten = 1.0f;
	const float rest = c.radius + (c.restHeight - c.radius) * c.flatten;
	c.pos[2] = groundZ + rest - c.sink;	// follow the ground (e.g. a crater appearing under it)
	c.lieTime += dt;
	if (c.lieTime > c.lieLimit)
	{
		const float depth = W3DRemasterDebrisSinkDepth(c);
		c.sink += (depth / t.sinkTime) * c.sinkRate * dt;
		c.pos[2] = groundZ + rest - c.sink;
		if (c.sink >= depth)
		{
			c.alive = false;
			return false;
		}
	}
	return true;
}

/// A bridge deck breaking: one chunk starting at 'at' (on the deck), dropping off it - a small kick up, sideways off the
/// deck (side = unit vector across the bridge) and a little along it, tumbling. Most of them fall into the river below.
inline void W3DRemasterDebrisLaunchDeck(W3DRemasterDebrisChunk& c, W3DRemasterDebrisRng& rng, const float at[3],
	float sideX, float sideY, float radius, float restHeight = -1.0f)
{
	c = W3DRemasterDebrisChunk();
	c.alive = true;
	c.pos[0] = at[0];
	c.pos[1] = at[1];
	c.pos[2] = at[2] + rng.range(0.0f, 4.0f);
	const float side = rng.range(14.0f, 40.0f) * (rng.unit() < 0.5f ? -1.0f : 1.0f);	// clear of the deck, so they land in view beside it
	const float along = rng.range(-8.0f, 8.0f);
	c.vel[0] = sideX * side - sideY * along;
	c.vel[1] = sideY * side + sideX * along;
	c.vel[2] = rng.range(5.0f, 40.0f);
	float ax = rng.range(-1, 1), ay = rng.range(-1, 1), az = rng.range(-1, 1);
	float al = std::sqrt(ax * ax + ay * ay + az * az);
	if (al < 0.01f) { ax = 0; ay = 0; az = 1; al = 1; }
	c.axis[0] = ax / al; c.axis[1] = ay / al; c.axis[2] = az / al;
	c.angle = rng.range(0.0f, 6.2831853f);
	c.spin = rng.range(1.5f, 7.0f) * (rng.unit() < 0.5f ? -1.0f : 1.0f);
	c.radius = radius;
	c.restHeight = restHeight > 0.0f ? restHeight : radius * 0.45f;
	c.yaw = rng.range(0.0f, 6.2831853f);
}

/// How many chunks for a bridge deck of this length (one per ~10 units, 8 .. 30).
inline int W3DRemasterDebrisDeckCount(float length)
{
	int n = (int)(length / 10.0f);
	if (n < 8) n = 8;
	if (n > 30) n = 30;
	return n;
}

/// Water: true when a flying chunk's middle went from above the water surface to at / below it this step.
inline bool W3DRemasterDebrisEntersWater(const W3DRemasterDebrisChunk& c, float prevZ, float waterZ)
{
	return c.alive && !c.resting && prevZ > waterZ && c.pos[2] <= waterZ;
}

/// Size multiplier for the splash (TrainWreckSplashHit grows to ~50-125 units at x1) of a chunk of this radius hitting
/// the water at vertical speed vz (negative = falling): about 6-12 x its radius (reads at RTS zoom), 0.25 .. 0.8.
inline float W3DRemasterDebrisSplashScale(float radius, float vz)
{
	float f = -vz / 150.0f;
	if (f < 0.0f) f = 0.0f;
	if (f > 1.0f) f = 1.0f;
	float k = radius * 0.1f * (0.7f + 0.3f * f);
	if (k < 0.25f) k = 0.25f;
	if (k > 0.8f) k = 0.8f;
	return k;
}

/// Hitting the water surface takes most of a chunk's speed (call once, on entry).
inline void W3DRemasterDebrisWaterImpact(W3DRemasterDebrisChunk& c)
{
	c.vel[0] *= 0.4f;
	c.vel[1] *= 0.4f;
	c.vel[2] *= 0.3f;
	c.spin *= 0.5f;
}

/// Under water a chunk's speed and spin fall off fast (drag), so it drifts down to the bed (end speed ~ gravity / 6).
inline void W3DRemasterDebrisWaterDrag(W3DRemasterDebrisChunk& c, float dt)
{
	const float k = std::exp(-6.0f * dt);
	c.vel[0] *= k;
	c.vel[1] *= k;
	c.vel[2] *= k;
	c.spin *= k;
}

/// How many chunks for a building footprint (major/minor radius = half-size along x/y, box or circle).
inline int W3DRemasterDebrisCount(float majorRadius, float minorRadius, float countScale, const W3DRemasterDebrisTuning& t)
{
	const float area = 4.0f * majorRadius * (minorRadius > 0.0f ? minorRadius : majorRadius);
	float n = area / 1000.0f * t.chunksPer1000Area * countScale;
	if (countScale <= 0.0f)
		return 0;
	if (n < (float)t.perBuildingMin) n = (float)t.perBuildingMin;
	if (n > (float)t.perBuildingMax) n = (float)t.perBuildingMax;
	return (int)(n + 0.5f);
}

/// Start one chunk: somewhere in the footprint (local x/y, already rotated by the caller), thrown outwards and up.
/// restHeight = its middle's height lying flat (art halfHeight x scale; <= 0 = guess radius x 0.45).
/// heavy = a hero piece (big wall section / deck): starts low, barely thrown, turns slowly - it falls over and slumps.
inline void W3DRemasterDebrisLaunch(W3DRemasterDebrisChunk& c, W3DRemasterDebrisRng& rng, const float centre[3],
	float majorRadius, float minorRadius, float height, float speedScale, float radius, float restHeight = -1.0f,
	bool heavy = false)
{
	const float ang = rng.range(0.0f, 6.2831853f);
	const float r = heavy ? rng.range(0.35f, 0.75f) : std::sqrt(rng.unit());
	const float lx = std::cos(ang) * r * majorRadius * 0.8f;
	const float ly = std::sin(ang) * r * (minorRadius > 0.0f ? minorRadius : majorRadius) * 0.8f;
	c = W3DRemasterDebrisChunk();
	c.alive = true;
	c.pos[0] = centre[0] + lx;
	c.pos[1] = centre[1] + ly;
	c.pos[2] = centre[2] + height * (heavy ? rng.range(0.15f, 0.35f) : rng.range(0.25f, 0.85f));
	float dx = lx, dy = ly;
	float len = std::sqrt(dx * dx + dy * dy);
	if (len < 0.001f) { dx = std::cos(ang); dy = std::sin(ang); len = 1.0f; }
	const float out = (heavy ? rng.range(6.0f, 14.0f) : rng.range(12.0f, 40.0f)) * speedScale;	// most pieces land near the rubble
	c.vel[0] = dx / len * out;
	c.vel[1] = dy / len * out;
	c.vel[2] = (heavy ? rng.range(15.0f, 35.0f) : rng.range(50.0f, 110.0f)) * speedScale;
	float ax = rng.range(-1, 1), ay = rng.range(-1, 1), az = rng.range(-1, 1);
	float al = std::sqrt(ax * ax + ay * ay + az * az);
	if (al < 0.01f) { ax = 0; ay = 0; az = 1; al = 1; }
	c.axis[0] = ax / al; c.axis[1] = ay / al; c.axis[2] = az / al;
	c.angle = rng.range(0.0f, 6.2831853f);
	c.spin = (heavy ? rng.range(0.8f, 2.0f) : rng.range(3.0f, 11.0f)) * (rng.unit() < 0.5f ? -1.0f : 1.0f);
	if (heavy)
		c.angle = rng.range(0.3f, 0.9f);	// starts only a little tilted, tips over as it falls
	c.radius = radius;
	c.restHeight = restHeight > 0.0f ? restHeight : radius * 0.45f;
	c.yaw = rng.range(0.0f, 6.2831853f);
}

/// Distance from the footprint centre to its edge (ellipse through major/minor radius) along local direction (dx, dy).
inline float W3DRemasterDebrisEdgeDistance(float dx, float dy, float majorRadius, float minorRadius)
{
	const float mn = minorRadius > 0.0f ? minorRadius : majorRadius;
	const float len = std::sqrt(dx * dx + dy * dy);
	if (len < 0.0001f || majorRadius <= 0.0f)
		return majorRadius > 0.0f ? majorRadius : 0.0f;
	const float ux = dx / len / majorRadius, uy = dy / len / mn;
	return 1.0f / std::sqrt(ux * ux + uy * uy);
}

/// Throw a launched (non-heavy) chunk far enough out that it lands OUTSIDE the footprint (big buildings: pieces landing
/// inside were hidden by the rubble model): target 1.05-1.45 x the edge distance along its throw direction, flight time
/// from its start height and upward speed (flat ground at centre height). Only ever raises the outward speed, capped at
/// maxOut. Call before the caller turns the local offsets with the building.
inline void W3DRemasterDebrisAimOut(W3DRemasterDebrisChunk& c, W3DRemasterDebrisRng& rng, const float centre[3],
	float majorRadius, float minorRadius, float gravity, float maxOut = 70.0f, float targetMin = 1.05f, float targetMax = 1.45f)
{
	float dx = c.pos[0] - centre[0], dy = c.pos[1] - centre[1];
	float d0 = std::sqrt(dx * dx + dy * dy);
	float hx = c.vel[0], hy = c.vel[1];
	const float h = std::sqrt(hx * hx + hy * hy);
	if (d0 < 0.001f)
	{
		if (h < 0.001f) { dx = 1.0f; dy = 0.0f; } else { dx = hx; dy = hy; }
		d0 = 0.0f;
	}
	const float dl = std::sqrt(dx * dx + dy * dy);
	const float ux = dx / dl, uy = dy / dl;
	const float target = W3DRemasterDebrisEdgeDistance(ux, uy, majorRadius, minorRadius) * rng.range(targetMin, targetMax);
	const float drop = c.pos[2] - (centre[2] + c.radius);	// height above where it touches down
	const float vz = c.vel[2];
	const float g = gravity > 1.0f ? gravity : 1.0f;
	const float t = (vz + std::sqrt(vz * vz + 2.0f * g * (drop > 0.0f ? drop : 0.0f))) / g;
	if (t < 0.05f)
		return;
	float need = (target - d0) / t;
	if (need <= h)
		return;	// already lands far enough out
	if (need > maxOut)
		need = maxOut;
	c.vel[0] = ux * need;
	c.vel[1] = uy * need;
}

/// A big hero piece (wall section / deck) falls off the OUTSIDE of the building instead of inside the rubble: moved out
/// along its direction to 0.8-0.95 x the edge distance (same height) and given just enough outward speed (max 30) to
/// come down 1.0-1.2 x the edge distance away, half over the ruin's edge.
inline void W3DRemasterDebrisHeroToEdge(W3DRemasterDebrisChunk& c, W3DRemasterDebrisRng& rng, const float centre[3],
	float majorRadius, float minorRadius, float gravity)
{
	float dx = c.pos[0] - centre[0], dy = c.pos[1] - centre[1];
	float d = std::sqrt(dx * dx + dy * dy);
	if (d < 0.001f) { dx = 1.0f; dy = 0.0f; d = 1.0f; }
	const float ux = dx / d, uy = dy / d;
	const float r = W3DRemasterDebrisEdgeDistance(ux, uy, majorRadius, minorRadius) * rng.range(0.8f, 0.95f);
	c.pos[0] = centre[0] + ux * r;
	c.pos[1] = centre[1] + uy * r;
	const float h = std::sqrt(c.vel[0] * c.vel[0] + c.vel[1] * c.vel[1]);
	c.vel[0] = ux * h;
	c.vel[1] = uy * h;
	W3DRemasterDebrisAimOut(c, rng, centre, majorRadius, minorRadius, gravity, 30.0f, 1.0f, 1.2f);
}

/// A piece breaking off a badly damaged (still standing) building: starts at the edge of the footprint high up on the
/// wall, only nudged outwards and barely up, so it drops down the side of the building and lands next to it.
inline void W3DRemasterDebrisLaunchSpall(W3DRemasterDebrisChunk& c, W3DRemasterDebrisRng& rng, const float centre[3],
	float majorRadius, float minorRadius, float height, float radius, float restHeight = -1.0f)
{
	W3DRemasterDebrisLaunch(c, rng, centre, majorRadius, minorRadius, height, 1.0f, radius, restHeight, false);
	const float ang = rng.range(0.0f, 6.2831853f);
	const float ca = std::cos(ang), sa = std::sin(ang);
	const float mn = minorRadius > 0.0f ? minorRadius : majorRadius;
	c.pos[0] = centre[0] + ca * majorRadius * 0.95f;
	c.pos[1] = centre[1] + sa * mn * 0.95f;
	c.pos[2] = centre[2] + height * rng.range(0.55f, 0.9f);
	const float out = rng.range(5.0f, 16.0f);
	c.vel[0] = ca * out;
	c.vel[1] = sa * out;
	c.vel[2] = rng.range(8.0f, 30.0f);
	c.spin = rng.range(2.0f, 7.0f) * (rng.unit() < 0.5f ? -1.0f : 1.0f);
}

/// A neighbouring building's footprint box (snapshot taken when the burst starts; read-only, drawing only).
/// Centre cx, cy; turned by (cs, sn) = cos / sin of its orientation; half sizes hx, hy; top = absolute z of its roof.
struct W3DRemasterDebrisBox
{
	float cx = 0, cy = 0, cs = 1, sn = 0, hx = 0, hy = 0, top = 0;
};

/// Is world point (x, y) inside the box grown by margin? Gives its local coordinates.
inline bool W3DRemasterDebrisInBox(const W3DRemasterDebrisBox& b, float x, float y, float margin, float& lx, float& ly)
{
	const float dx = x - b.cx, dy = y - b.cy;
	lx = dx * b.cs + dy * b.sn;
	ly = -dx * b.sn + dy * b.cs;
	return std::fabs(lx) < b.hx + margin && std::fabs(ly) < b.hy + margin;
}

/// After a step: a flying piece that moved from outside into a neighbouring building's walls (below its roof) bounces
/// off that wall (the wall's normal speed reversed and damped, put back where it was) instead of flying through it.
/// A piece that lies still inside a neighbour (fell through its roof, or started over it) is hidden in that building:
/// returns 2 so the caller lets it sink at once. Returns 1 on a wall bounce, else 0. Drawing only.
inline int W3DRemasterDebrisCollideBoxes(W3DRemasterDebrisChunk& c, float prevX, float prevY,
	const W3DRemasterDebrisBox* boxes, int n, float keep = 0.35f)
{
	const float m = c.radius * 0.5f;
	for (int i = 0; i < n; ++i)
	{
		const W3DRemasterDebrisBox& b = boxes[i];
		if (c.pos[2] - c.radius * 0.5f >= b.top)
			continue;	// over its roof
		float lx, ly;
		if (!W3DRemasterDebrisInBox(b, c.pos[0], c.pos[1], m, lx, ly))
			continue;
		if (c.resting)
			return 2;
		float px, py;
		if (W3DRemasterDebrisInBox(b, prevX, prevY, m, px, py))
			continue;	// was already inside (came through the roof): hidden by the building, lies there and sinks
		// which wall it crossed: the side it came from
		float vlx = c.vel[0] * b.cs + c.vel[1] * b.sn;
		float vly = -c.vel[0] * b.sn + c.vel[1] * b.cs;
		if (std::fabs(px) >= b.hx + m)
			vlx = -vlx * keep;
		else
			vly = -vly * keep;
		c.vel[0] = vlx * b.cs - vly * b.sn;
		c.vel[1] = vlx * b.sn + vly * b.cs;
		c.pos[0] = prevX;
		c.pos[1] = prevY;
		c.spin *= 0.6f;
		return 1;
	}
	return 0;
}

/// A standing unit near a burst (tank, truck, soldier): an upright cylinder round its drawable's position, read each
/// draw from the client drawable (read-only, drawing only). r = footprint radius, top = absolute z of its top.
/// solid = a vehicle (flying pieces bounce off it); not solid = a soldier (only pieces lying on him are nudged away).
struct W3DRemasterDebrisCyl
{
	float x = 0, y = 0, r = 0, top = 0;
	bool solid = true;
};

/// After a step: keep a piece out of standing units so it is never drawn through them (drawing only).
/// Flying, solid unit: a piece that moved from outside into it (below its top) bounces off it (its speed towards the
/// unit reversed x keep, put back where it was): returns 1. A flying piece already inside a solid unit (dropped onto it
/// from above, or the unit moved into it) is pushed out sideways to the unit's edge: 3. Lying still and inside any
/// unit (landed by a parked tank / soldier): nudged outward by at most maxStep this step (slides out from under it): 4.
/// Else 0. n is capped by the caller (cheap: one distance test per unit).
inline int W3DRemasterDebrisCollideUnits(W3DRemasterDebrisChunk& c, float prevX, float prevY,
	const W3DRemasterDebrisCyl* u, int n, float maxStep, float keep = 0.35f)
{
	const float m = c.radius * 0.5f;
	for (int i = 0; i < n; ++i)
	{
		const W3DRemasterDebrisCyl& k = u[i];
		if (!c.resting && !k.solid)
			continue;
		const float bottom = c.resting ? c.pos[2] - c.restHeight : c.pos[2] - c.radius * 0.5f;
		if (bottom >= k.top)
			continue;	// above it
		const float rr = k.r + m;
		float dx = c.pos[0] - k.x, dy = c.pos[1] - k.y;
		const float d2 = dx * dx + dy * dy;
		if (d2 >= rr * rr)
			continue;
		float dist = std::sqrt(d2);
		float ux, uy;
		if (dist > 0.001f) { ux = dx / dist; uy = dy / dist; }
		else
		{
			// dead centre: out the way it came from (else +x)
			float px = prevX - k.x, py = prevY - k.y;
			float pl = std::sqrt(px * px + py * py);
			if (pl < 0.001f) { px = 1.0f; py = 0.0f; pl = 1.0f; }
			ux = px / pl; uy = py / pl; dist = 0.0f;
		}
		if (c.resting)
		{
			const float need = rr - dist;
			const float step = need < maxStep ? need : maxStep;
			c.pos[0] += ux * step;
			c.pos[1] += uy * step;
			return 4;
		}
		const float vr = c.vel[0] * ux + c.vel[1] * uy;	// < 0: moving into it
		const float pdx = prevX - k.x, pdy = prevY - k.y;
		if (pdx * pdx + pdy * pdy >= rr * rr)
		{
			if (vr < 0.0f)
			{
				c.vel[0] -= ux * vr * (1.0f + keep);
				c.vel[1] -= uy * vr * (1.0f + keep);
			}
			c.pos[0] = prevX;
			c.pos[1] = prevY;
			c.spin *= 0.6f;
			return 1;
		}
		c.pos[0] = k.x + ux * rr;
		c.pos[1] = k.y + uy * rr;
		if (vr < 0.0f)
		{
			c.vel[0] -= ux * vr * (1.0f + keep);
			c.vel[1] -= uy * vr * (1.0f + keep);
		}
		return 3;
	}
	return 0;
}

/// Cap on spark showers (metal pieces hitting walls / units / the ground hard): a token bucket, 'rate' per second
/// up to 'cap' saved, so a big burst against a wall makes a few showers, not dozens (perf + look).
struct W3DRemasterDebrisSparkBudget
{
	float tokens = 6.0f;
	float rate = 6.0f;
	float cap = 6.0f;
	void refill(float dt) { tokens += rate * dt; if (tokens > cap) tokens = cap; }
	bool take() { if (tokens < 1.0f) return false; tokens -= 1.0f; return true; }
};

/// Does a metal piece throw sparks at this impact? Wall / unit hit: horizontal impact speed >= 15; a later ground
/// bounce (the first one always sparks for medium / large metal) when it comes down at >= 45 units/s ("lands hard").
inline bool W3DRemasterDebrisHardHit(float impactSpeed, bool wall)
{
	return impactSpeed >= (wall ? 15.0f : 45.0f);
}

/// Dust ring round the base of a building that breaks up: one puff per ~30 units of its footprint edge, 6..14.
inline int W3DRemasterDebrisRingCount(float majorRadius, float minorRadius)
{
	const float mn = minorRadius > 0.0f ? minorRadius : majorRadius;
	const float perimeter = 6.2831853f * std::sqrt((majorRadius * majorRadius + mn * mn) * 0.5f);
	const int n = (int)(perimeter / 30.0f + 0.5f);
	return n < 6 ? 6 : (n > 14 ? 14 : n);
}

/// How many pieces break off a badly damaged building: about a quarter of its break-up count, 3..6.
inline int W3DRemasterDebrisSpallCount(int breakUpCount)
{
	int n = breakUpCount / 4;
	return n < 3 ? 3 : (n > 6 ? 6 : n);
}

/// Late fall: a moment after a building breaks up a few more pieces drop out of the collapse (one wave for most
/// buildings, two for big ones, see W3DRemasterDebrisLateFallWaves): about an eighth of the break-up count each, 2..4.
inline int W3DRemasterDebrisLateFallCount(int breakUpCount)
{
	int n = breakUpCount / 8;
	return n < 2 ? 2 : (n > 4 ? 4 : n);
}

/// How many late-fall waves follow a break-up of breakUpCount pieces: none below 8, one, two from 20.
inline int W3DRemasterDebrisLateFallWaves(int breakUpCount)
{
	return breakUpCount < 8 ? 0 : (breakUpCount >= 20 ? 2 : 1);
}

/// Bridges: after the deck's main drop more slabs keep trickling off it - deckCount/4 pieces per wave (2-6).
inline int W3DRemasterDebrisDeckLateCount(int deckCount)
{
	int n = deckCount / 4;
	return n < 2 ? 2 : (n > 6 ? 6 : n);
}

/// Bridge trickle waves: two, three on a long bridge (main drop of 20+ pieces).
inline int W3DRemasterDebrisDeckLateWaves(int deckCount)
{
	return deckCount >= 20 ? 3 : 2;
}

/// Dust haze over the rubble of a bigger building: none below 14 pieces, 2, 3 from 22, 4 from 30.
inline int W3DRemasterDebrisHazeCount(int breakUpCount)
{
	return breakUpCount < 14 ? 0 : (breakUpCount >= 30 ? 4 : (breakUpCount >= 22 ? 3 : 2));
}

/// Ember fountains left glowing in the rubble after a break-up of this many pieces: none for small buildings
/// (under 8 pieces), 1 for medium, 2 from 14, 3 from 24.
inline int W3DRemasterDebrisEmberCount(int breakUpCount)
{
	return breakUpCount < 8 ? 0 : (breakUpCount >= 24 ? 3 : (breakUpCount >= 14 ? 2 : 1));
}

/// Seconds -> particle-system lifetime frames (30 per second), clamped to 1..600 (20 s).
inline unsigned W3DRemasterDebrisEmberFrames(float seconds)
{
	const float f = seconds * 30.0f + 0.5f;
	return f < 1.0f ? 1u : (f > 600.0f ? 600u : (unsigned)f);
}

/// A piece coming to rest on a slope: the tilt (radians, max 0.6) and level axis direction that turn its 'up' (0,0,1)
/// onto the ground normal (nx,ny,nz) for a rotation about (cos dir, sin dir, 0) - up' = (sin t sin d, -sin t cos d, cos t).
inline void W3DRemasterDebrisSlope(float nx, float ny, float nz, float& tilt, float& dir)
{
	const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
	tilt = 0.0f;
	dir = 0.0f;
	if (!(len > 1e-6f) || nz <= 0.0f)
		return;
	const float c = nz / len;
	tilt = std::acos(c > 1.0f ? 1.0f : c);
	if (tilt < 0.02f) { tilt = 0.0f; return; }	// flat enough
	if (tilt > 0.6f) tilt = 0.6f;
	dir = std::atan2(nx, -ny);
}

/// A piece that just came to rest on ground with normal (nx,ny,nz): steeper than ~20 degrees it slides downhill (the
/// normal leans downhill) for 0.8 s at up to 14 units/s, slowing; gentler ground: no slide. Returns true if it slides.
inline bool W3DRemasterDebrisStartSlide(W3DRemasterDebrisChunk& c, float nx, float ny, float nz)
{
	const float h = std::sqrt(nx * nx + ny * ny);
	const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
	if (!(len > 1e-6f) || nz <= 0.0f || h / len < 0.34f)
		return false;
	const float speed = 14.0f * (h / len);
	c.slideVel[0] = nx / h * speed;
	c.slideVel[1] = ny / h * speed;
	c.slideLeft = 0.8f;
	return true;
}

/// First hits (pristine -> damaged): one bit falls off, two from bigger buildings (break-up count >= 14).
inline int W3DRemasterDebrisLightCount(int breakUpCount)
{
	return breakUpCount >= 14 ? 2 : 1;
}
