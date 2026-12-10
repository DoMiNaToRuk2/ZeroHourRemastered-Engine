/*
**	0 Hour Remastered: building break-up (RemasterBuildingDebris). Client-only debris chunks.
**
**	When a building's drawable turns to rubble (Drawable::reactToBodyDamageStateChange -> TheRemasterDebris), throw a
**	burst of ZHR_D* piece models outward and up from its footprint. They fly with simple client physics (gravity,
**	bounce on the terrain height, spin), the bigger ones trail a client particle system for a few seconds, then they lie
**	still for 10-18 s and sink into the ground. Count scales with the footprint and is capped (192 alive at once).
**
**	VISUAL ONLY: own hash random numbers (never GameLogicRandom / GameClientRandom), no logic objects, no OCL/FXList,
**	nothing saved, chunks have collision off (never picked, never block anything). The logic building, its rubble and
**	its death timing are untouched. Art + tables (debris-art track, 0HR_Debris.hdbig): see W3DRemasterDebrisSim.h.
*/

#include "W3DDevice/GameClient/W3DRemasterDebris.h"
#include "W3DDevice/GameClient/W3DRemasterDebrisSim.h"

#include <map>
#include <string>
#include <vector>
#include <windows.h>
#include <mmsystem.h>

#include "Common/ArchiveFileSystem.h"
#include "Common/File.h"
#include "Common/FileSystem.h"
#include "Common/GlobalData.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Drawable.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/RemasterDebris.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "GameClient/GameClient.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "W3DDevice/GameClient/Module/W3DModelDraw.h"
#include "Common/DrawModule.h"
#include "WW3D2/rendobj.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{

typedef W3DRemasterDebrisPiece DebrisArt;

struct DebrisSlot
{
	W3DRemasterDebrisChunk c;
	RenderObjClass* robj = nullptr;
	ParticleSystemID trail = INVALID_PARTICLE_SYSTEM_ID;
	float trailLeft = 0.0f;
	bool dust = false;	///< puff dust (TreeBounceDust) where it first hits the ground
	Color dustTint = 0;	///< 0 = untinted, else the building's colour for that dust
	bool heavy = false;	///< a big hero piece: a wider dust burst (3 puffs along it) when it slams down
	float burn = 0.0f;	///< > 0: it catches fire where it first lands, burning this many seconds (FireTankSmall)
	ParticleSystemID fire = INVALID_PARTICLE_SYSTEM_ID;
	float fireLeft = 0.0f;
};

void debrisLog(const char* fmt, const char* a = "", int n1 = 0, int n2 = 0, int n3 = 0)
{
#if defined(GENERALS_ONLINE)
	NetworkLog(ELogVerbosity::LOG_RELEASE, fmt, a, n1, n2, n3);
#else
	(void)fmt; (void)a; (void)n1; (void)n2; (void)n3;
#endif
}

class W3DRemasterDebrisManager : public RemasterDebrisInterface
{
public:
	W3DRemasterDebrisManager() : m_slots(m_tuning.totalMax) {}
	~W3DRemasterDebrisManager() override { reset(); }

	void onBuildingDestroyed(Drawable* draw) override { event(draw, 0); }
	void onBuildingBadlyDamaged(Drawable* draw) override { event(draw, 1); }
	void onBuildingDamaged(Drawable* draw) override { event(draw, 2); }
	void update();
	void reset();
	void demo();	///< testing aid -remasterBuildingDebrisDemo (see GlobalData.h)

private:
	void loadOnce();
	void freeSlot(DebrisSlot& s);
	int burst(Drawable* draw, int mode);	///< mode 0 break-up, 1 a few pieces fall off a badly damaged building (it stays up), 2 one or two bits (first damage); returns pieces placed or a negative skip reason
	void event(Drawable* draw, int mode);	///< burst + the -remasterBuildingDebris log line
	void startFire(DebrisSlot& s, float groundZ);
	DebrisSlot& takeSlot();

	W3DRemasterDebrisTuning m_tuning;
	std::vector<DebrisSlot> m_slots;
	std::map<std::string, std::vector<DebrisArt> > m_art;	///< upper-case set -> chunk models
	std::map<std::string, W3DRemasterDebrisModelRow> m_rows;	///< lower-case model name -> row
	std::map<std::string, std::vector<std::string> > m_hints;	///< lower-case model name -> preferred faction piece kinds
	bool m_loaded = false;
	uint32_t m_serial = 0;
	DWORD m_lastTime = 0;
	int m_buildings = 0;
	bool m_loggedFirst = false;
	bool m_demoDone = false;
	const ParticleSystemTemplate* m_dustTmpl = nullptr;
	bool m_dustLooked = false;
	const ParticleSystemTemplate* m_fireTmpl = nullptr;
	bool m_fireLooked = false;
	bool m_loggedSpall = false;
	bool m_loggedLight = false;
public:
	bool m_logAll = false;	///< -remasterBuildingDebris log
};

static bool readGameFile(const char* path, std::vector<char>& buf)
{
	if (TheFileSystem == nullptr)
		return false;
	File* f = TheFileSystem->openFile(path, File::READ | File::BINARY);
	if (f == nullptr)
		return false;
	const Int size = f->size();
	buf.assign(size > 0 ? size : 1, 0);
	const Int got = size > 0 ? f->read(&buf[0], size) : 0;
	f->close();
	buf.resize(got > 0 ? got : 0);
	return true;
}

void W3DRemasterDebrisManager::loadOnce()
{
	if (m_loaded)
		return;
	m_loaded = true;

	std::vector<std::string> errors;
	std::vector<char> buf;
	std::vector<W3DRemasterDebrisPiece> pieces;
	if (readGameFile("remaster\\debris\\debris_sets.txt", buf))
		W3DRemasterParseDebrisSets(buf.empty() ? "" : &buf[0], buf.size(), "debris_sets.txt", pieces, errors);
	int missing = 0;
	for (size_t i = 0; i < pieces.size(); ++i)
	{
		// make sure the piece exists (loads art\w3d\<name>.w3d once; the asset manager keeps it)
		RenderObjClass* r = W3DDisplay::m_assetManager->Create_Render_Obj(pieces[i].name.c_str());
		if (r == nullptr)
		{
			++missing;
			continue;
		}
		REF_PTR_RELEASE(r);
		std::string set = pieces[i].set;
		for (size_t k = 0; k < set.size(); ++k) set[k] = (char)toupper((unsigned char)set[k]);
		m_art[set].push_back(pieces[i]);
	}
	std::vector<W3DRemasterDebrisModelRow> rows;
	if (readGameFile("remaster\\debris\\debris_table.txt", buf))
		W3DRemasterParseDebrisTable(buf.empty() ? "" : &buf[0], buf.size(), "debris_table.txt", rows, errors);
	for (size_t i = 0; i < rows.size(); ++i)
		m_rows[W3DRemasterDebrisLower(rows[i].model)] = rows[i];
	std::vector<std::pair<std::string, std::vector<std::string> > > hints;
	if (readGameFile("remaster\\debris\\debris_hints.txt", buf))
		W3DRemasterParseDebrisHints(buf.empty() ? "" : &buf[0], buf.size(), hints);
	for (size_t i = 0; i < hints.size(); ++i)
		m_hints[hints[i].first] = hints[i].second;
	int heroes = 0;
	for (std::map<std::string, std::vector<DebrisArt> >::const_iterator a = m_art.begin(); a != m_art.end(); ++a)
		for (size_t i = 0; i < a->second.size(); ++i)
			heroes += a->second[i].hero ? 1 : 0;
	debrisLog("RemasterBuildingDebris: %s%d pieces in %d sets (%d missing)", "", (int)(pieces.size() - missing),
		(int)m_art.size(), missing);
	debrisLog("RemasterBuildingDebris: %s%d big pieces, %d hint rows", "", heroes, (int)m_hints.size());
	debrisLog("RemasterBuildingDebris: %s%d model rows, %d bad rows", "", (int)m_rows.size(), (int)errors.size());
	for (size_t i = 0; i < errors.size() && i < 10; ++i)
		debrisLog("RemasterBuildingDebris: %s", errors[i].c_str());
}

/// Tumbling pose eased into the flat resting pose (pieces are made lying flat, z up).
static Matrix3D chunkPose(const W3DRemasterDebrisChunk& c)
{
	Matrix3D m(Vector3(0.0f, 0.0f, 1.0f), c.yaw);
	const float tumble = c.angle * (1.0f - c.flatten);
	if (tumble != 0.0f)
	{
		Matrix3D r;
		Matrix3D::Multiply(m, Matrix3D(Vector3(c.axis[0], c.axis[1], c.axis[2]), tumble), &r);
		m = r;
	}
	m.Set_Translation(Vector3(c.pos[0], c.pos[1], c.pos[2]));
	return m;
}

void W3DRemasterDebrisManager::freeSlot(DebrisSlot& s)
{
	if (s.robj != nullptr)
	{
		if (W3DDisplay::m_3DScene != nullptr)
			W3DDisplay::m_3DScene->Remove_Render_Object(s.robj);
		REF_PTR_RELEASE(s.robj);
	}
	if (s.trail != INVALID_PARTICLE_SYSTEM_ID)
	{
		if (TheParticleSystemManager != nullptr)
		{
			ParticleSystem* sys = TheParticleSystemManager->findParticleSystem(s.trail);
			if (sys != nullptr)
				sys->destroy();
		}
		s.trail = INVALID_PARTICLE_SYSTEM_ID;
	}
	if (s.fire != INVALID_PARTICLE_SYSTEM_ID)
	{
		if (TheParticleSystemManager != nullptr)
		{
			ParticleSystem* sys = TheParticleSystemManager->findParticleSystem(s.fire);
			if (sys != nullptr)
				sys->destroy();
		}
		s.fire = INVALID_PARTICLE_SYSTEM_ID;
	}
	s.fireLeft = 0.0f;
	s.burn = 0.0f;
	s.c.alive = false;
	s.trailLeft = 0.0f;
	s.dust = false;
	s.heavy = false;
}

DebrisSlot& W3DRemasterDebrisManager::takeSlot()
{
	DebrisSlot* oldest = &m_slots[0];
	for (size_t i = 0; i < m_slots.size(); ++i)
	{
		if (!m_slots[i].c.alive && m_slots[i].robj == nullptr)
			return m_slots[i];
		if (m_slots[i].c.serial < oldest->c.serial)
			oldest = &m_slots[i];
	}
	freeSlot(*oldest);
	return *oldest;
}

static std::string upper(std::string s)
{
	for (size_t k = 0; k < s.size(); ++k) s[k] = (char)toupper((unsigned char)s[k]);
	return s;
}

/// The W3D model name the drawable shows now (any damage / snow / night variant), or empty.
static std::string currentModelName(Drawable* draw)
{
	for (DrawModule** dm = draw->getDrawModules(); dm && *dm; ++dm)
	{
		ObjectDrawInterface* odi = (*dm)->getObjectDrawInterface();
		W3DModelDraw* md = odi ? dynamic_cast<W3DModelDraw*>(odi) : nullptr;
		if (md == nullptr || md->getRenderObject() == nullptr || md->getRenderObject()->Get_Name() == nullptr)
			continue;
		return md->getRenderObject()->Get_Name();
	}
	return std::string();
}

void W3DRemasterDebrisManager::startFire(DebrisSlot& s, float groundZ)
{
	const float burn = s.burn;
	s.burn = 0.0f;
	if (TheParticleSystemManager == nullptr)
		return;
	if (m_fireTmpl == nullptr && !m_fireLooked)
	{
		m_fireLooked = true;
		m_fireTmpl = TheParticleSystemManager->findTemplate("FireTankSmall");
		if (m_fireTmpl == nullptr)
			m_fireTmpl = TheParticleSystemManager->findTemplate("SmolderingFire");
	}
	if (m_fireTmpl == nullptr)
		return;
	ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(m_fireTmpl);
	if (sys == nullptr)
		return;
	Coord3D pos;
	pos.set(s.c.pos[0], s.c.pos[1], groundZ + s.c.restHeight);
	sys->setPosition(&pos);
	s.fire = sys->getSystemID();
	s.fireLeft = burn;
}

int W3DRemasterDebrisManager::burst(Drawable* draw, int mode)
{
	const bool spall = mode != 0;
	if (draw == nullptr || W3DDisplay::m_3DScene == nullptr || W3DDisplay::m_assetManager == nullptr)
		return -1;
	const Object* obj = draw->getObject();
	const ThingTemplate* tmpl = draw->getTemplate();
	if (obj == nullptr || tmpl == nullptr)
		return -1;
	if (!draw->isKindOf(KINDOF_STRUCTURE) || draw->isKindOf(KINDOF_BRIDGE) || draw->isKindOf(KINDOF_BRIDGE_TOWER)
		|| draw->isKindOf(KINDOF_WALK_ON_TOP_OF_WALL))
		return -2;
	if (draw->getFullyObscuredByShroud())
		return -3;	// the player can't see it die
	if (spall && (obj->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION) || obj->testStatus(OBJECT_STATUS_SOLD)
		|| obj->testStatus(OBJECT_STATUS_RECONSTRUCTING) || obj->isEffectivelyDead()))
		return -4;	// a foundation still going up (or being sold) is not "badly damaged"

	loadOnce();
	if (m_art.empty())
		return -5;

	const GeometryInfo& geom = obj->getGeometryInfo();
	float major = geom.getMajorRadius();
	float minor = geom.getMinorRadius();
	if (minor <= 0.0f) minor = major;
	if (major * minor * 4.0f < 200.0f)
		return -6;	// fences, sandbags, tiny props
	float height = geom.getMaxHeightAbovePosition();
	if (height < 10.0f) height = 10.0f;
	if (height > 200.0f) height = 200.0f;

	// which pieces: the table row for the model it shows (its own wall/roof pieces + faction pieces), else faction pieces
	const std::string modelName = currentModelName(draw);
	std::map<std::string, W3DRemasterDebrisModelRow>::const_iterator rowIt = m_rows.find(W3DRemasterDebrisLower(modelName));
	const W3DRemasterDebrisModelRow* row = rowIt != m_rows.end() ? &rowIt->second : nullptr;
	const std::vector<DebrisArt>* own = nullptr;
	const std::vector<DebrisArt>* faction = nullptr;
	std::map<std::string, std::vector<DebrisArt> >::const_iterator f;
	if (row != nullptr && row->set != "-" && (f = m_art.find(upper(row->set))) != m_art.end() && !f->second.empty())
		own = &f->second;
	const std::string factionName = row != nullptr && row->factionSet != "-" ? row->factionSet
		: std::string(W3DRemasterDebrisFactionSet(tmpl->getDefaultOwningSide().str()));
	if ((f = m_art.find(upper(factionName))) != m_art.end() && !f->second.empty())
		faction = &f->second;
	if (own == nullptr && faction == nullptr)
		return -6;
	const std::string trailName = "TsingMaTrailSmoke";
	int count = row != nullptr ? row->pieces : W3DRemasterDebrisCount(major, minor, 1.0f, m_tuning);
	if (count > m_tuning.perBuildingMax)
		count = m_tuning.perBuildingMax;
	if (count <= 0)
		return -6;
	if (mode == 0 && row != nullptr && W3DRemasterDebrisEqualNoCase(row->sizeClass, "XL"))
	{
		// the biggest buildings get a third more pieces (up to 40) while fewer than half the slots are in use
		int alive = 0;
		for (size_t k = 0; k < m_slots.size(); ++k)
			alive += m_slots[k].c.alive ? 1 : 0;
		if (alive < (int)m_slots.size() / 2)
		{
			count += count / 3;
			if (count > 40) count = 40;
		}
	}
	if (mode == 1)
		count = W3DRemasterDebrisSpallCount(count);
	else if (mode == 2)
		count = W3DRemasterDebrisLightCount(count);

	// own random numbers: seeded from the object id and the frame (same burst in a replay, no game random used)
	W3DRemasterDebrisRng rng((uint32_t)obj->getID() * 7919u + (uint32_t)TheGameLogic->getFrame() + (mode == 1 ? 0x9E3779B9u : (mode == 2 ? 0x7F4A7C15u : 0u)));
	const Coord3D* p = draw->getPosition();
	const float centre[3] = { p->x, p->y, p->z };
	const float yaw = draw->getOrientation();
	const float cs = cosf(yaw), sn = sinf(yaw);

	const ParticleSystemTemplate* trailTmpl = nullptr;
	if (TheParticleSystemManager != nullptr && !trailName.empty() && !W3DRemasterDebrisEqualNoCase(trailName, "none"))
		trailTmpl = TheParticleSystemManager->findTemplate(AsciiString(trailName.c_str()));
	int trails = spall ? 0 : count / 5;
	if (trails > 4) trails = 4;
	int burning = spall ? 0 : (count >= 20 ? 2 : 1);	// pieces that catch fire where they land

	// the pick lists: big "hero" pieces of its own set (one each, thrown first), its other own pieces, faction pieces
	// (those of the hinted kinds for this model kept apart so about half the faction picks come from them)
	std::vector<const DebrisArt*> heroes, ownSmall, facAll, facHinted;
	if (own != nullptr)
		for (size_t k = 0; k < own->size(); ++k)
			((*own)[k].hero ? heroes : ownSmall).push_back(&(*own)[k]);
	if (faction != nullptr)
	{
		std::map<std::string, std::vector<std::string> >::const_iterator h = m_hints.find(W3DRemasterDebrisLower(modelName));
		for (size_t k = 0; k < faction->size(); ++k)
		{
			const DebrisArt& a = (*faction)[k];
			if (a.hero)
				continue;
			facAll.push_back(&a);
			if (h != m_hints.end())
				for (size_t j = 0; j < h->second.size(); ++j)
					if (W3DRemasterDebrisEqualNoCase(h->second[j], a.kind))
					{
						facHinted.push_back(&a);
						break;
					}
		}
	}
	if (ownSmall.empty() && facAll.empty() && heroes.empty())
		return -6;
	if ((int)heroes.size() > 2)
		heroes.resize(2);
	if (spall)
		heroes.clear();	// the building is still standing: no whole wall sections
	int heroCount = 0;
	int placed = 0;
	Color dustTint = 0;
	if (row != nullptr)
	{
		int t[3];
		W3DRemasterDebrisDustTint(row->rgb, t);
		dustTint = GameMakeColor((UnsignedByte)t[0], (UnsignedByte)t[1], (UnsignedByte)t[2], 255);
	}

	for (int i = 0; i < count; ++i)
	{
		const DebrisArt* pick = nullptr;
		const bool heavy = i < (int)heroes.size();
		if (heavy)
			pick = heroes[i];
		else if (!ownSmall.empty() && (facAll.empty() || rng.unit() < 0.67f))
			pick = ownSmall[rng.next() % ownSmall.size()];	// about 2 of 3 from the building's own set
		else if (!facAll.empty())
			pick = (!facHinted.empty() && rng.unit() < 0.5f) ? facHinted[rng.next() % facHinted.size()]
				: facAll[rng.next() % facAll.size()];
		else
			continue;
		if (spall && pick->size == 'L')
		{
			// only small and medium bits fall off a standing building: one more try, then skip
			const std::vector<const DebrisArt*>& from = !ownSmall.empty() ? ownSmall : facAll;
			pick = from[rng.next() % from.size()];
			if (pick->size == 'L')
				continue;
		}
		const DebrisArt& art = *pick;
		// pieces are made at game size; shown a bit bigger so they read at RTS zoom (in-game board 2026-12-10);
		// a few scale steps only (the asset manager keeps one copy per name + scale). Hero pieces are already sized
		// to the building: shown as made.
		const float scale = heavy ? 1.0f : 1.0f + 0.2f * (float)(rng.next() % 3);
		RenderObjClass* robj = W3DDisplay::m_assetManager->Create_Render_Obj(art.name.c_str(), scale, 0);
		if (robj == nullptr)
			continue;
		robj->Set_Collision_Type(0);	// never picked by the mouse, never blocks anything
		heroCount += heavy ? 1 : 0;
		++placed;

		DebrisSlot& s = takeSlot();
		if (spall)
			W3DRemasterDebrisLaunchSpall(s.c, rng, centre, major, minor, height, art.radius * scale * 0.35f,
				art.halfHeight > 0.0f ? art.halfHeight * scale : -1.0f);
		else
		{
			W3DRemasterDebrisLaunch(s.c, rng, centre, major, minor, height, 1.0f, art.radius * scale * 0.35f,
				art.halfHeight > 0.0f ? art.halfHeight * scale : -1.0f, heavy);
			// about 3 of 4 flying pieces clear the footprint (inside it the rubble model hides them); the rest pile up
			if (heavy)
				W3DRemasterDebrisHeroToEdge(s.c, rng, centre, major, minor, m_tuning.gravity);
			else if (rng.unit() < 0.75f)
				W3DRemasterDebrisAimOut(s.c, rng, centre, major, minor, m_tuning.gravity);
		}
		// the footprint offsets were made in the building's own axes: turn them with the building
		const float lx = s.c.pos[0] - centre[0], ly = s.c.pos[1] - centre[1];
		s.c.pos[0] = centre[0] + lx * cs - ly * sn;
		s.c.pos[1] = centre[1] + lx * sn + ly * cs;
		const float vx = s.c.vel[0], vy = s.c.vel[1];
		s.c.vel[0] = vx * cs - vy * sn;
		s.c.vel[1] = vx * sn + vy * cs;
		s.c.lieLimit = rng.range(m_tuning.lieMin, m_tuning.lieMax);
		s.c.serial = ++m_serial;
		s.robj = robj;
		s.dust = spall ? i < 2 : (i < 6 + (int)heroes.size() && art.size != 'S');
		s.dustTint = dustTint;
		s.heavy = heavy;
		if (burning > 0 && (heavy || art.size != 'S'))
		{
			--burning;
			s.burn = rng.range(6.0f, 9.0f);	// ends well before it sinks (lies 10-18 s)
		}

		robj->Set_Transform(chunkPose(s.c));
		W3DDisplay::m_3DScene->Add_Render_Object(robj);

		if (!heavy && i < trails + (int)heroes.size() && trailTmpl != nullptr)
		{
			ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(trailTmpl);
			if (sys != nullptr)
			{
				Coord3D pos;
				pos.set(s.c.pos[0], s.c.pos[1], s.c.pos[2]);
				sys->setPosition(&pos);
				s.trail = sys->getSystemID();
				s.trailLeft = 2.5f;
			}
		}
	}
	++m_buildings;
	if (mode == 2)
	{
		if (!m_loggedLight)
		{
			m_loggedLight = true;
			debrisLog("RemasterBuildingDebris: first damaged building lost bits: %s, %d chunks", modelName.empty() ? tmpl->getName().str() : modelName.c_str(), count);
		}
	}
	else if (spall)
	{
		if (!m_loggedSpall)
		{
			m_loggedSpall = true;
			debrisLog("RemasterBuildingDebris: first badly damaged building shed pieces: %s, %d chunks", modelName.empty() ? tmpl->getName().str() : modelName.c_str(), count);
		}
	}
	else if (!m_loggedFirst)
	{
		m_loggedFirst = true;
		debrisLog("RemasterBuildingDebris: first building broke up: %s, %d chunks (%d big), %d trails", modelName.empty() ? tmpl->getName().str() : modelName.c_str(), count, heroCount, trailTmpl ? trails : 0);
	}
	return placed;
}

/// -remasterBuildingDebris log (testing aid): one line per real rubble / damage event, so a fixed-frame picture of a
/// natural building death can be found ("f=<frame> rubble|badly|damaged <template> id <n> at x,y: <pieces or why not>").
void W3DRemasterDebrisManager::event(Drawable* draw, int mode)
{
	const int n = burst(draw, mode);
	if (!m_logAll || draw == nullptr || TheGameLogic == nullptr || n == -2)
		return;	// units, wrecks, fields, bridges and walls are not logged (only buildings)
	static const char* const kinds[3] = { "rubble", "badly", "damaged" };
	static const char* const why[6] = { "no object", "not a building / bridge / wall", "under shroud", "being built / sold / dead",
		"no art", "too small / no pieces" };
	const Coord3D* p = draw->getPosition();
	char line[320];
	char outcome[64];
	if (n >= 0)
		snprintf(outcome, sizeof(outcome), "%d chunks", n);
	else
		snprintf(outcome, sizeof(outcome), "skipped (%s)", why[(-n - 1) % 6]);
	snprintf(line, sizeof(line), "RemasterBuildingDebris: f=%u %s %s id %u at %.0f,%.0f: %s", (unsigned)TheGameLogic->getFrame(),
		kinds[mode < 0 || mode > 2 ? 0 : mode], draw->getTemplate() ? draw->getTemplate()->getName().str() : "?",
		(unsigned)(draw->getObject() ? draw->getObject()->getID() : 0), p->x, p->y, outcome);
	debrisLog("%s", line);
}

void W3DRemasterDebrisManager::update()
{
	const DWORD now = timeGetTime();
	float dt = m_lastTime == 0 ? 0.0f : (float)(now - m_lastTime) / 1000.0f;
	m_lastTime = now;
	if (dt > 0.1f) dt = 0.1f;
	if (dt < 0.0f) dt = 0.0f;
	if (TheGameLogic != nullptr && TheGameLogic->isGamePaused())
		dt = 0.0f;
	if (TheTerrainLogic == nullptr)
		return;

	for (size_t i = 0; i < m_slots.size(); ++i)
	{
		DebrisSlot& s = m_slots[i];
		if (!s.c.alive)
		{
			if (s.robj != nullptr || s.trail != INVALID_PARTICLE_SYSTEM_ID || s.fire != INVALID_PARTICLE_SYSTEM_ID)
				freeSlot(s);
			continue;
		}
		const float ground = TheTerrainLogic->getGroundHeight(s.c.pos[0], s.c.pos[1]);
		const int bouncesBefore = s.c.bounces;
		const bool restingBefore = s.c.resting;
		if (!W3DRemasterDebrisStep(s.c, dt, ground, m_tuning))
		{
			freeSlot(s);
			continue;
		}
		if ((bouncesBefore == 0 && s.c.bounces > 0) || (!restingBefore && s.c.resting))
		{
			// landed in a lake / river (read-only terrain query): no dust, and it goes under at once instead of lying there
			Real waterZ = 0.0f, terrainZ = 0.0f;
			if (TheTerrainLogic->isUnderwater(s.c.pos[0], s.c.pos[1], &waterZ, &terrainZ) && waterZ > terrainZ + s.c.restHeight)
			{
				s.dust = false;
				s.burn = 0.0f;
				if (s.c.resting && s.c.lieLimit > 0.2f)
					s.c.lieLimit = 0.2f;
			}
		}
		if (s.dust && bouncesBefore == 0 && s.c.bounces > 0)
		{
			// a small dust burst where a bigger piece first hits the ground (system ends by itself after 25 frames)
			s.dust = false;
			if (m_dustTmpl == nullptr && !m_dustLooked && TheParticleSystemManager != nullptr)
			{
				m_dustLooked = true;
				m_dustTmpl = TheParticleSystemManager->findTemplate("TreeBounceDust");
			}
			if (m_dustTmpl != nullptr)
			{
				const int puffs = s.heavy ? 3 : 1;
				const float spread = s.c.radius * 1.2f;	// along the piece's resting direction
				for (int k = 0; k < puffs; ++k)
				{
					ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(m_dustTmpl);
					if (sys == nullptr)
						break;
					if (s.dustTint != 0)
						sys->tintAllColors(s.dustTint);	// this one client dust system only
					const float off = (float)(k - (puffs - 1) / 2) * spread;
					Coord3D pos;
					pos.set(s.c.pos[0] + cosf(s.c.yaw) * off, s.c.pos[1] + sinf(s.c.yaw) * off, ground);
					sys->setPosition(&pos);
				}
			}
		}
		if (s.burn > 0.0f && bouncesBefore == 0 && s.c.bounces > 0)
			startFire(s, ground);	// it caught fire: burns where it landed for 6-9 s
		if (s.fire != INVALID_PARTICLE_SYSTEM_ID)
		{
			s.fireLeft -= dt;
			ParticleSystem* sys = TheParticleSystemManager ? TheParticleSystemManager->findParticleSystem(s.fire) : nullptr;
			if (sys == nullptr)
				s.fire = INVALID_PARTICLE_SYSTEM_ID;
			else if (s.fireLeft <= 0.0f || s.c.sink > 0.0f)
			{
				sys->destroy();	// stop emitting; the flames already out die down by themselves
				s.fire = INVALID_PARTICLE_SYSTEM_ID;
			}
			else
			{
				Coord3D pos;
				pos.set(s.c.pos[0], s.c.pos[1], ground + s.c.restHeight);
				sys->setPosition(&pos);
			}
		}
		if (s.robj != nullptr)
		{
			s.robj->Set_Transform(chunkPose(s.c));
		}
		if (s.trail != INVALID_PARTICLE_SYSTEM_ID)
		{
			s.trailLeft -= dt;
			ParticleSystem* sys = TheParticleSystemManager ? TheParticleSystemManager->findParticleSystem(s.trail) : nullptr;
			if (sys == nullptr)
				s.trail = INVALID_PARTICLE_SYSTEM_ID;
			else if (s.trailLeft <= 0.0f || s.c.resting)
			{
				sys->destroy();	// stop emitting; the puffs already out fade by themselves
				s.trail = INVALID_PARTICLE_SYSTEM_ID;
			}
			else
			{
				Coord3D pos;
				pos.set(s.c.pos[0], s.c.pos[1], s.c.pos[2]);
				sys->setPosition(&pos);
			}
		}
	}
}

void W3DRemasterDebrisManager::demo()
{
	if (m_demoDone || TheGlobalData == nullptr || TheGlobalData->m_remasterBuildingDebrisDemo.isEmpty()
		|| TheGameLogic == nullptr || TheGameClient == nullptr || TheTerrainLogic == nullptr)
		return;
	int frame = 0, start = 1;
	if (sscanf(TheGlobalData->m_remasterBuildingDebrisDemo.str(), "%d,%d", &frame, &start) < 1 || frame <= 0)
		return;
	if ((int)TheGameLogic->getFrame() < frame)
		return;
	m_demoDone = true;
	AsciiString wp;
	wp.format("Player_%d_Start", start);
	Waypoint* w = TheTerrainLogic->getWaypointByName(wp);
	if (w == nullptr)
	{
		debrisLog("RemasterBuildingDebris: demo: no waypoint %s", wp.str());
		return;
	}
	const Coord3D* at = w->getLocation();
	// the 3 nearest break up; the next 3 shed a few pieces as if badly damaged (both looks in one picture)
	Drawable* best[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
	float bestD[6] = { 1e30f, 1e30f, 1e30f, 1e30f, 1e30f, 1e30f };
	for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr; d = d->getNextDrawable())
	{
		if (d->getObject() == nullptr || !d->isKindOf(KINDOF_STRUCTURE) || d->isKindOf(KINDOF_WALK_ON_TOP_OF_WALL))
			continue;
		const float dx = d->getPosition()->x - at->x, dy = d->getPosition()->y - at->y;
		const float dd = dx * dx + dy * dy;
		for (int k = 0; k < 6; ++k)
		{
			if (dd < bestD[k])
			{
				for (int j = 5; j > k; --j) { best[j] = best[j - 1]; bestD[j] = bestD[j - 1]; }
				best[k] = d; bestD[k] = dd;
				break;
			}
		}
	}
	int n = 0, ns = 0;
	for (int k = 0; k < 6; ++k)
		if (best[k] != nullptr)
		{
			burst(best[k], k >= 3 ? 1 : 0);
			++(k >= 3 ? ns : n);
		}
	debrisLog("RemasterBuildingDebris: demo at frame %s%d: %d buildings near start %d", "", (int)TheGameLogic->getFrame(), n, start);
	debrisLog("RemasterBuildingDebris: demo: %s%d more shed pieces as if badly damaged", "", ns);
}

void W3DRemasterDebrisManager::reset()
{
	for (size_t i = 0; i < m_slots.size(); ++i)
		freeSlot(m_slots[i]);
	m_lastTime = 0;
}

W3DRemasterDebrisManager* s_manager = nullptr;
int s_checked = -1;	///< -1 = not decided yet, 0 = off, 1 = on

} // namespace

int W3DRemasterDebris_IsOn()
{
	if (TheGlobalData == nullptr)
		return 0;
	Bool on = TheGlobalData->m_remasterBuildingDebris != 0;
	const AsciiString& sw = TheGlobalData->m_remasterBuildingDebrisSwitch;
	if (sw.compareNoCase("on") == 0 || sw.compareNoCase("yes") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("log") == 0)
		on = TRUE;
	else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("no") == 0 || sw.compareNoCase("0") == 0)
		on = FALSE;
	return on ? 1 : 0;
}

void W3DRemasterDebris_Update()
{
	if (s_checked < 0)
	{
		s_checked = W3DRemasterDebris_IsOn();
		if (s_checked)
		{
			s_manager = new W3DRemasterDebrisManager();
			TheRemasterDebris = s_manager;
			s_manager->m_logAll = TheGlobalData->m_remasterBuildingDebrisSwitch.compareNoCase("log") == 0;
			debrisLog("RemasterBuildingDebris: on%s", "");
		}
	}
	if (s_manager != nullptr)
	{
		s_manager->demo();
		s_manager->update();
	}
}

void W3DRemasterDebris_Reset()
{
	if (s_manager != nullptr)
		s_manager->reset();
}
