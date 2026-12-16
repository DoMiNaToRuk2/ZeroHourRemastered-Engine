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
#include "W3DDevice/GameClient/W3DRemasterWakes.h"	// rings and white water at a piece's splash (RemasterWaterWakes)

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
	bool smoulder = false;	///< the flames are out: "fire" is now a thin smoke wisp rising off it for a few seconds
	int nset = -1;			///< its burst's neighbour set (walls to bounce off, vehicles that flatten it), -1 = none
	uint32_t nserial = 0;	///< that set's serial when the piece was thrown (a reused set is ignored)
	float crushCheck = 0.0f;	///< seconds to the next "is a vehicle on top of it?" look while it lies still
	bool wet = false;		///< it fell into a lake / river: splashed, drifts down slowly (water drag), no dust / fire / trail
	bool metal = false;		///< a metal piece (girder, tin sheet, pipe...): a few sparks where it first slams into the ground
	bool metalKind = false;	///< any metal piece (any size): sparks when it hits a wall / a vehicle or comes down hard again (capped)
	int sparksLeft = 0;		///< such extra spark showers it may still make
};

/// The buildings and ground vehicles around one burst (read-only snapshot from the client drawables; drawing only).
struct DebrisNeighbours
{
	uint32_t serial = 0;
	float centre[2] = { 0, 0 };
	float range = 0.0f;
	DrawableID self = INVALID_DRAWABLE_ID;
	std::vector<W3DRemasterDebrisBox> boxes;	///< other buildings: pieces bounce off their walls
	std::vector<DrawableID> vehicles;			///< ground vehicles: a piece they stand on sinks away
	std::vector<DrawableID> infantry;			///< soldiers: a piece landing on one is nudged off him
	std::vector<W3DRemasterDebrisCyl> cyls;	///< vehicles + soldiers as upright cylinders, re-read every draw while pieces use the set
	float refresh = 0.0f;	///< seconds to the next vehicle list refresh
	bool used = false;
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
	void loadOnce();	///< also called while a map loads (W3DRemasterDebris_Prepare)

private:
	void freeSlot(DebrisSlot& s);
	int burst(Drawable* draw, int mode);	///< mode 0 break-up, 1 a few pieces fall off a badly damaged building (it stays up), 2 one or two bits (first damage), 3 late fall (a few more pieces out of the collapse a moment after mode 0); returns pieces placed or a negative skip reason
	void event(Drawable* draw, int mode);	///< burst + the -remasterBuildingDebris log line
	void startFire(DebrisSlot& s, float groundZ);
	DebrisSlot& takeSlot();
	int gatherNeighbours(Drawable* self, const float centre[3], float range);	///< fills the next neighbour set, returns its index
	void gatherVehicles(DebrisNeighbours& n);
	bool vehicleOnTop(const DebrisSlot& s);
	void refreshCyls(DebrisNeighbours& n);	///< live positions of the set's vehicles + soldiers (read-only)
	W3DRemasterDebrisSparkBudget m_sparkBudget;
	int m_unitBounced = 0, m_unitNudged = 0, m_wallSparks = 0, m_hardSparks = 0;	///< for the log
	bool m_loggedUnits = false;

	W3DRemasterDebrisTuning m_tuning;
	DebrisNeighbours m_neighbours[32];
	int m_nextNeighbours = 0;
	uint32_t m_neighbourSerial = 0;
	int m_bounced = 0, m_hidden = 0, m_crushed = 0, m_splashed = 0;	///< for the log
	const ParticleSystemTemplate* m_splashTmpl = nullptr;
	bool m_splashLooked = false;
	void splash(const DebrisSlot& s, float waterZ);	///< a small water splash where a piece hits a lake / river
	bool m_loggedNeighbours = false;
	struct PendingPuff { float x, y, delay; Color tint; float ember = 0.0f; float emberRadius = 0.0f; };	///< ember > 0: an ember fountain burning this many seconds, not a dust puff
	const ParticleSystemTemplate* m_emberTmpl = nullptr;
	bool m_emberLooked = false;
	bool m_loggedEmbers = false;
	/// glowing embers drifting up (FireStormMainEmbers, shrunk and made denser; client particles only) for 'seconds'
	void embers(float x, float y, float z, float radius, float seconds, float density);
	const ParticleSystemTemplate* m_sparkTmpl = nullptr;
	bool m_sparkLooked = false;
	bool m_loggedSparks = false;
	/// a short shower of sparks where a metal piece slams into the ground (TankStruckSparks, a few bursts; client particles only)
	void sparks(float x, float y, float z, int level);	///< level 0 small (a wall / vehicle hit, a hard bounce), 1 first landing, 2 a big piece's first landing
	std::vector<PendingPuff> m_puffs;	///< the dust ring rolling out round the base of a building that breaks up
	struct PendingFall { DrawableID id; float delay; std::string model; };
	std::vector<PendingFall> m_falls;	///< late-fall waves due after a break-up (the building's model name before it turned to rubble)
	const std::string* m_modelOverride = nullptr;	///< set while a late fall runs: use this model's row, not the rubble model's
	bool m_loggedLate = false;
	const ParticleSystemTemplate* dustTemplate();
	void puff(float x, float y, float z, Color tint);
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
	const ParticleSystemTemplate* m_smokeTmpl = nullptr;
	bool m_smokeLooked = false;
	bool m_loggedSmoulder = false;
	bool m_loggedSpall = false;
	bool m_loggedLight = false;
	bool m_loggedBridge = false;
	int bridgeBurst(Drawable* draw, const Object* obj, bool late);	///< a bridge deck breaking: concrete slabs / girders drop off it (most into the river); late: a trickle wave a moment after
	bool m_loggedBridgeLate = false;
	bool m_loggedSlope = false;
	bool m_loggedSlide = false;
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
	const float tilt = c.restTilt * c.flatten;	// lying still: tipped a little, not perfectly flat
	if (tilt != 0.0f)
	{
		Matrix3D r;
		Matrix3D::Multiply(Matrix3D(Vector3(cosf(c.restTiltDir), sinf(c.restTiltDir), 0.0f), tilt), m, &r);
		m = r;
	}
	const float tumble = c.angle * (1.0f - c.flatten);
	if (tumble != 0.0f)
	{
		Matrix3D r;
		Matrix3D::Multiply(m, Matrix3D(Vector3(c.axis[0], c.axis[1], c.axis[2]), tumble), &r);
		m = r;
	}
	const float slope = c.slopeTilt * c.flatten;	// lying on a hillside: tipped with the ground
	if (slope != 0.0f)
	{
		Matrix3D r;
		Matrix3D::Multiply(Matrix3D(Vector3(cosf(c.slopeDir), sinf(c.slopeDir), 0.0f), slope), m, &r);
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
	s.smoulder = false;
	s.burn = 0.0f;
	s.c.alive = false;
	s.trailLeft = 0.0f;
	s.dust = false;
	s.heavy = false;
	s.nset = -1;
	s.crushCheck = 0.0f;
	s.wet = false;
	s.metal = false;
	s.metalKind = false;
	s.sparksLeft = 0;
}

const ParticleSystemTemplate* W3DRemasterDebrisManager::dustTemplate()
{
	if (m_dustTmpl == nullptr && !m_dustLooked && TheParticleSystemManager != nullptr)
	{
		m_dustLooked = true;
		m_dustTmpl = TheParticleSystemManager->findTemplate("TreeBounceDust");
	}
	return m_dustTmpl;
}

/// One small client dust burst (TreeBounceDust, ends by itself after 25 frames), tinted for this system only.
void W3DRemasterDebrisManager::puff(float x, float y, float z, Color tint)
{
	const ParticleSystemTemplate* tmpl = dustTemplate();
	if (tmpl == nullptr)
		return;
	ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(tmpl);
	if (sys == nullptr)
		return;
	if (tint != 0)
		sys->tintAllColors(tint);
	Coord3D pos;
	pos.set(x, y, z);
	sys->setPosition(&pos);
}

void W3DRemasterDebrisManager::embers(float x, float y, float z, float radius, float seconds, float density)
{
	if (TheParticleSystemManager == nullptr)
		return;
	if (m_emberTmpl == nullptr && !m_emberLooked)
	{
		m_emberLooked = true;
		m_emberTmpl = TheParticleSystemManager->findTemplate("FireStormMainEmbers");
	}
	if (m_emberTmpl == nullptr)
		return;
	ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(m_emberTmpl);
	if (sys == nullptr)
		return;
	// the firestorm's embers are 5-30 units across and one every 5-200 frames: here small sparks, many more of them
	sys->setSizeMultiplier(0.22f);	// in-game board 2026-12-10: at 0.3 the ember clusters read as orange smudges at RTS zoom
	// the firestorm's embers are a dim brown glow (74,37,0) over a fire: here they must read on their own - bright orange
	// sparks cooling to red then out, living a little longer so they climb higher (this client system's own colours only)
	sys->m_colorKey[0].color.red = 1.0f;  sys->m_colorKey[0].color.green = 0.62f; sys->m_colorKey[0].color.blue = 0.22f; sys->m_colorKey[0].frame = 0;
	sys->m_colorKey[1].color.red = 0.9f;  sys->m_colorKey[1].color.green = 0.38f; sys->m_colorKey[1].color.blue = 0.06f; sys->m_colorKey[1].frame = 18;
	sys->m_colorKey[2].color.red = 0.0f;  sys->m_colorKey[2].color.green = 0.0f;  sys->m_colorKey[2].color.blue = 0.0f;  sys->m_colorKey[2].frame = 44;
	sys->setLifetimeRange(36.0f, 50.0f);
	sys->setBurstDelayMultiplier(density > 0.0f ? 0.06f / density : 0.06f);
	Coord3D vel;
	vel.set(0.6f, 0.6f, 0.6f);
	sys->setVelocityMultiplier(&vel);
	sys->setEmissionVolumeCylinderRadius(radius);
	sys->setInitialDelay(0);
	sys->setSystemLifetime(W3DRemasterDebrisEmberFrames(seconds));
	Coord3D pos;
	pos.set(x, y, z + 2.0f);
	sys->setPosition(&pos);
	if (!m_loggedEmbers)
	{
		m_loggedEmbers = true;
		debrisLog("RemasterBuildingDebris: %sfirst embers rise (radius %d, %d s)", "", (int)radius, (int)(seconds + 0.5f));
	}
}

void W3DRemasterDebrisManager::sparks(float x, float y, float z, int level)
{
	if (TheParticleSystemManager == nullptr)
		return;
	if (m_sparkTmpl == nullptr && !m_sparkLooked)
	{
		m_sparkLooked = true;
		m_sparkTmpl = TheParticleSystemManager->findTemplate("TankStruckSparks");
		if (m_sparkTmpl == nullptr)
			m_sparkTmpl = TheParticleSystemManager->findTemplate("SmallTankStruckSparks");
	}
	if (m_sparkTmpl == nullptr)
		return;
	ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(m_sparkTmpl);
	if (sys == nullptr)
		return;
	sys->setBurstCountMultiplier(level >= 2 ? 4.0f : (level == 1 ? 2.0f : 1.0f));
	sys->setSizeMultiplier(level >= 1 ? 1.5f : 1.0f);
	sys->setSystemLifetime(level >= 2 ? 5 : (level == 1 ? 3 : 2));
	Coord3D pos;
	pos.set(x, y, z + 1.0f);
	sys->setPosition(&pos);
	if (!m_loggedSparks)
	{
		m_loggedSparks = true;
		debrisLog("RemasterBuildingDebris: %sfirst metal piece sparks on the ground", "");
	}
}

void W3DRemasterDebrisManager::gatherVehicles(DebrisNeighbours& n)
{
	n.vehicles.clear();
	n.infantry.clear();
	if (TheGameClient == nullptr)
		return;
	const float r2 = n.range * n.range;
	for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr && (n.vehicles.size() < 24 || n.infantry.size() < 16); d = d->getNextDrawable())
	{
		if (d->getObject() == nullptr || d->isKindOf(KINDOF_AIRCRAFT))
			continue;
		const bool vehicle = d->isKindOf(KINDOF_VEHICLE);
		if (!vehicle && !d->isKindOf(KINDOF_INFANTRY))
			continue;
		const float dx = d->getPosition()->x - n.centre[0], dy = d->getPosition()->y - n.centre[1];
		if (dx * dx + dy * dy > r2)
			continue;
		if (vehicle && n.vehicles.size() < 24)
			n.vehicles.push_back(d->getID());
		else if (!vehicle && n.infantry.size() < 16)
			n.infantry.push_back(d->getID());
	}
}

void W3DRemasterDebrisManager::refreshCyls(DebrisNeighbours& n)
{
	n.cyls.clear();
	if (TheGameClient == nullptr)
		return;
	for (int pass = 0; pass < 2; ++pass)
	{
		const std::vector<DrawableID>& ids = pass == 0 ? n.vehicles : n.infantry;
		for (size_t i = 0; i < ids.size(); ++i)
		{
			Drawable* d = TheGameClient->findDrawableByID(ids[i]);
			if (d == nullptr || d->getObject() == nullptr)
				continue;
			const GeometryInfo& g = d->getObject()->getGeometryInfo();
			const Coord3D* p = d->getPosition();
			W3DRemasterDebrisCyl k;
			k.x = p->x;
			k.y = p->y;
			float h = g.getMaxHeightAbovePosition();
			if (pass == 0)
			{
				k.r = g.getBoundingCircleRadius() * 0.8f;	// >= the vehicle press-in test (0.75), so a nudged piece is not pressed in
				if (h < 6.0f) h = 10.0f;
			}
			else
			{
				float r = g.getMajorRadius();
				k.r = r < 2.0f ? 2.0f : (r > 6.0f ? 6.0f : r);
				if (h < 4.0f) h = 8.0f;
			}
			k.top = p->z + h;
			k.solid = pass == 0;
			n.cyls.push_back(k);
		}
	}
}

int W3DRemasterDebrisManager::gatherNeighbours(Drawable* self, const float centre[3], float range)
{
	const int idx = m_nextNeighbours;
	m_nextNeighbours = (m_nextNeighbours + 1) % 32;
	DebrisNeighbours& n = m_neighbours[idx];
	n.serial = ++m_neighbourSerial;
	n.centre[0] = centre[0];
	n.centre[1] = centre[1];
	n.range = range;
	n.self = self ? self->getID() : INVALID_DRAWABLE_ID;
	n.boxes.clear();
	n.refresh = 1.0f;
	n.used = true;
	if (TheGameClient == nullptr)
		return idx;
	for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr && n.boxes.size() < 16; d = d->getNextDrawable())
	{
		const Object* o = d->getObject();
		if (d == self || o == nullptr || !d->isKindOf(KINDOF_STRUCTURE) || d->isKindOf(KINDOF_BRIDGE)
			|| d->isKindOf(KINDOF_BRIDGE_TOWER) || o->isEffectivelyDead())
			continue;
		const GeometryInfo& g = o->getGeometryInfo();
		float hx = g.getMajorRadius(), hy = g.getGeomType() == GEOMETRY_BOX ? g.getMinorRadius() : g.getMajorRadius();
		if (hy <= 0.0f) hy = hx;
		const float h = g.getMaxHeightAbovePosition();
		if (hx < 3.0f || hy < 3.0f || h < 6.0f)
			continue;	// flags, plates, tiny props: pieces may lie over them
		const Coord3D* p = d->getPosition();
		const float dx = p->x - centre[0], dy = p->y - centre[1];
		const float reach = range + (hx > hy ? hx : hy);
		if (dx * dx + dy * dy > reach * reach)
			continue;
		W3DRemasterDebrisBox b;
		b.cx = p->x;
		b.cy = p->y;
		b.cs = cosf(d->getOrientation());
		b.sn = sinf(d->getOrientation());
		b.hx = hx * 0.9f;	// the model's walls sit a little inside the footprint
		b.hy = hy * 0.9f;
		b.top = p->z + h * 0.9f;
		n.boxes.push_back(b);
	}
	gatherVehicles(n);
	refreshCyls(n);	// a reused set never keeps the old burst's units
	if (!m_loggedNeighbours && (!n.boxes.empty() || !n.vehicles.empty()))
	{
		m_loggedNeighbours = true;
		debrisLog("RemasterBuildingDebris: %sfirst neighbours: %d buildings, %d vehicles around a burst", "", (int)n.boxes.size(), (int)n.vehicles.size());
	}
	return idx;
}

bool W3DRemasterDebrisManager::vehicleOnTop(const DebrisSlot& s)
{
	if (s.nset < 0 || TheGameClient == nullptr)
		return false;
	const DebrisNeighbours& n = m_neighbours[s.nset];
	if (n.serial != s.nserial)
		return false;
	for (size_t i = 0; i < n.vehicles.size(); ++i)
	{
		Drawable* d = TheGameClient->findDrawableByID(n.vehicles[i]);
		if (d == nullptr || d->getObject() == nullptr)
			continue;
		const Coord3D* p = d->getPosition();
		if (p->z > s.c.pos[2] + 12.0f)
			continue;	// in the air above it
		const float r = d->getObject()->getGeometryInfo().getBoundingCircleRadius() * 0.75f + s.c.radius * 0.5f;
		const float dx = p->x - s.c.pos[0], dy = p->y - s.c.pos[1];
		if (dx * dx + dy * dy < r * r)
			return true;
	}
	return false;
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
	// a few sparks drift up off the burning piece while it burns
	embers(pos.x, pos.y, pos.z, 2.0f, burn, 0.5f);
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
	if (draw->isKindOf(KINDOF_BRIDGE) && !draw->isKindOf(KINDOF_BRIDGE_TOWER))
		return mode == 0 || mode == 3 ? bridgeBurst(draw, obj, mode == 3) : -2;	// only a bridge that breaks (no bits off a damaged one); 3 = trickle wave
	if (!draw->isKindOf(KINDOF_STRUCTURE) || draw->isKindOf(KINDOF_BRIDGE) || draw->isKindOf(KINDOF_BRIDGE_TOWER)
		|| draw->isKindOf(KINDOF_WALK_ON_TOP_OF_WALL))
		return -2;
	if (draw->getFullyObscuredByShroud())
		return -3;	// the player can't see it die
	if (spall && mode != 3 && (obj->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION) || obj->testStatus(OBJECT_STATUS_SOLD)
		|| obj->testStatus(OBJECT_STATUS_RECONSTRUCTING) || obj->isEffectivelyDead()))
		return -4;	// a foundation still going up (or being sold) is not "badly damaged"

	loadOnce();
	if (m_art.empty())
		return -5;

	const GeometryInfo& geom = obj->getGeometryInfo();
	float major = geom.getMajorRadius();
	// a round footprint (cylinder / sphere) has no minor radius of its own: the INI's (often 1) would squeeze the throw
	// into a thin strip (GLA tunnel network, in-game demo 2026-12-10)
	float minor = geom.getGeomType() == GEOMETRY_BOX ? geom.getMinorRadius() : major;
	if (minor <= 0.0f) minor = major;
	float height = geom.getMaxHeightAbovePosition();
	if (height < 10.0f) height = 10.0f;
	if (height > 200.0f) height = 200.0f;

	// which pieces: the table row for the model it shows (its own wall/roof pieces + faction pieces), else faction pieces
	const std::string modelName = m_modelOverride != nullptr ? *m_modelOverride : currentModelName(draw);
	std::map<std::string, W3DRemasterDebrisModelRow>::const_iterator rowIt = m_rows.find(W3DRemasterDebrisLower(modelName));
	const W3DRemasterDebrisModelRow* row = rowIt != m_rows.end() ? &rowIt->second : nullptr;
	if (row == nullptr && major * minor * 4.0f < 200.0f)
		return -6;	// fences, sandbags, tiny props (a small building with its own table row, e.g. a Patriot battery, still breaks up)
	if (major < 6.0f) major = 6.0f;	// a tiny footprint: the pieces still need a little room to fly out of
	if (minor < 6.0f) minor = 6.0f;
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
	// a building destroyed while still going up (read-only status / percent): pieces in proportion to how far it got
	const bool unfinished = mode == 0 && obj->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION);
	if (unfinished)
	{
		float built = obj->getConstructionPercent() / 100.0f;
		if (built < 0.25f) built = 0.25f;
		if (built > 1.0f) built = 1.0f;
		count = (int)(count * built + 0.5f);
		if (count < 3) count = 3;
	}
	const int fullCount = count;
	if (mode == 1)
		count = W3DRemasterDebrisSpallCount(count);
	else if (mode == 3)
		count = W3DRemasterDebrisLateFallCount(count);
	else if (mode == 2)
		count = W3DRemasterDebrisLightCount(count);

	// own random numbers: seeded from the object id and the frame (same burst in a replay, no game random used)
	W3DRemasterDebrisRng rng((uint32_t)obj->getID() * 7919u + (uint32_t)TheGameLogic->getFrame() + (mode == 1 ? 0x9E3779B9u : (mode == 2 ? 0x7F4A7C15u : (mode == 3 ? 0x51ED270Bu : 0u))));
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
	if (spall || (unfinished && obj->getConstructionPercent() < 60.0f))
		heroes.clear();	// the building is still standing (or was barely up): no whole wall sections
	int heroCount = 0;
	int placed = 0;
	Color dustTint = 0;
	if (row != nullptr)
	{
		int t[3];
		W3DRemasterDebrisDustTint(row->rgb, t);
		dustTint = GameMakeColor((UnsignedByte)t[0], (UnsignedByte)t[1], (UnsignedByte)t[2], 255);
	}
	// the buildings (walls to bounce off) and ground vehicles (they flatten pieces) around it
	const int nset = gatherNeighbours(draw, centre, (major > minor ? major : minor) * 1.6f + 60.0f);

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
		if (spall && placed == 1)
			puff(s.c.pos[0], s.c.pos[1], s.c.pos[2], dustTint);	// a puff of the building's dust where the first bit breaks off the wall (late fall: dust spilling out with it)
		s.c.lieLimit = rng.range(m_tuning.lieMin, m_tuning.lieMax);
		s.c.restTilt = heavy ? rng.range(-0.05f, 0.05f) : rng.range(-0.14f, 0.14f);	// up to ~3 / 8 degrees off flat
		s.c.restTiltDir = rng.range(0.0f, 6.2831853f);
		s.c.serial = ++m_serial;
		s.robj = robj;
		s.nset = nset;
		s.nserial = m_neighbours[nset].serial;
		s.crushCheck = 0.0f;
		s.dust = spall ? i < 2 : (i < 6 + (int)heroes.size() && art.size != 'S');
		s.dustTint = dustTint;
		s.heavy = heavy;
		s.metal = art.size != 'S' && W3DRemasterDebrisIsMetalKind(art.kind);
		s.metalKind = W3DRemasterDebrisIsMetalKind(art.kind);
		s.sparksLeft = s.metalKind ? 2 : 0;
		// burnable pieces (wood, roofing, sacking, fuel barrels...) catch fire first; any bigger piece only late in the burst
		if (burning > 0 && (heavy || art.size != 'S') && (W3DRemasterDebrisIsFlammableKind(art.kind) || i >= count / 2))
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
	if (mode == 0 && placed > 0)
	{
		// a ring of the building's dust rolling out round its base just after the blast (6-14 puffs on the footprint edge)
		const int ring = W3DRemasterDebrisRingCount(major, minor);
		for (int k = 0; k < ring && m_puffs.size() < 96; ++k)
		{
			const float a = (k + rng.range(-0.3f, 0.3f)) * 6.2831853f / (float)ring;
			const float e = rng.range(1.0f, 1.15f);
			const float lx = cosf(a) * major * e, ly = sinf(a) * minor * e;
			PendingPuff pp;
			pp.x = centre[0] + lx * cs - ly * sn;
			pp.y = centre[1] + lx * sn + ly * cs;
			pp.delay = rng.range(0.15f, 0.6f);
			pp.tint = dustTint;
			m_puffs.push_back(pp);
		}
		// a bigger building: the dust hangs over its rubble a while (2-4 late puffs inside the footprint, 1.2-3.5 s)
		const int haze = W3DRemasterDebrisHazeCount(fullCount);
		for (int k = 0; k < haze && m_puffs.size() < 96; ++k)
		{
			const float lx = rng.range(-0.6f, 0.6f) * major, ly = rng.range(-0.6f, 0.6f) * minor;
			PendingPuff pp;
			pp.x = centre[0] + lx * cs - ly * sn;
			pp.y = centre[1] + lx * sn + ly * cs;
			pp.delay = rng.range(1.2f, 3.5f);
			pp.tint = dustTint;
			m_puffs.push_back(pp);
		}
		// embers: 1-3 patches of glowing sparks drift up out of the rubble for 6-10 s (medium and big buildings)
		const int emberPatches = W3DRemasterDebrisEmberCount(fullCount);
		for (int k = 0; k < emberPatches && m_puffs.size() < 96; ++k)
		{
			const float lx = rng.range(-0.45f, 0.45f) * major, ly = rng.range(-0.45f, 0.45f) * minor;
			PendingPuff pp;
			pp.x = centre[0] + lx * cs - ly * sn;
			pp.y = centre[1] + lx * sn + ly * cs;
			pp.delay = rng.range(0.4f, 1.8f);
			pp.tint = 0;
			pp.ember = rng.range(6.0f, 10.0f);
			const float shortSide = major < minor ? major : minor;
			pp.emberRadius = shortSide * 0.3f < 4.0f ? 4.0f : (shortSide * 0.3f > 25.0f ? 25.0f : shortSide * 0.3f);
			m_puffs.push_back(pp);
		}
	}
	if (mode == 0 && placed > 0 && !unfinished)
	{
		// the collapse goes on: 1-2 waves of a few more pieces drop out of it 0.4-1.6 s later (see update)
		const int waves = W3DRemasterDebrisLateFallWaves(fullCount);
		for (int k = 0; k < waves && m_falls.size() < 16; ++k)
		{
			PendingFall pf;
			pf.id = draw->getID();
			pf.delay = k == 0 ? rng.range(0.4f, 0.8f) : rng.range(1.0f, 1.6f);
			pf.model = modelName;
			m_falls.push_back(pf);
		}
	}
	++m_buildings;
	if (mode == 3)
	{
		if (!m_loggedLate)
		{
			m_loggedLate = true;
			debrisLog("RemasterBuildingDebris: first late fall out of a collapse: %s, %d chunks", modelName.empty() ? tmpl->getName().str() : modelName.c_str(), placed);
		}
	}
	else if (mode == 2)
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

int W3DRemasterDebrisManager::bridgeBurst(Drawable* draw, const Object* obj, bool late)
{
	if (draw->getFullyObscuredByShroud())
		return -3;	// the player can't see it break
	loadOnce();
	if (m_art.empty() || TheTerrainLogic == nullptr)
		return -5;
	// the terrain's bridge record for this bridge object (read-only: its ends, width and deck height)
	Bridge* br = nullptr;
	for (Bridge* b = TheTerrainLogic->getFirstBridge(); b != nullptr; b = b->getNext())
		if (b->peekBridgeInfo()->bridgeObjectID == obj->getID())
		{
			br = b;
			break;
		}
	if (br == nullptr)
		return -6;
	const BridgeInfo* bi = br->peekBridgeInfo();
	// pieces: generic concrete slabs / wall bits (civilian VC set) and steel girders / trusses / slabs (USA pieces)
	std::vector<const DebrisArt*> pool;
	// (snow-dusted copies VCS / UXS on a snowy map, when the pack has them)
	const bool snowy = TheGlobalData != nullptr && TheGlobalData->m_weather == WEATHER_SNOWY;
	static const char* const sets[2] = { "VC", "UX" };
	for (int k = 0; k < 2; ++k)
	{
		std::map<std::string, std::vector<DebrisArt> >::const_iterator f = m_art.end();
		if (snowy)
			f = m_art.find(std::string(sets[k]) + "S");
		if (f == m_art.end() || f->second.empty())
			f = m_art.find(sets[k]);
		if (f == m_art.end())
			continue;
		for (size_t j = 0; j < f->second.size(); ++j)
		{
			const DebrisArt& a = f->second[j];
			if (a.hero)
				continue;
			if (W3DRemasterDebrisEqualNoCase(a.kind, "slab") || W3DRemasterDebrisEqualNoCase(a.kind, "wall")
				|| W3DRemasterDebrisEqualNoCase(a.kind, "girder") || W3DRemasterDebrisEqualNoCase(a.kind, "truss"))
				pool.push_back(&a);
		}
	}
	if (pool.empty())
		return -5;
	const float dx = bi->to.x - bi->from.x, dy = bi->to.y - bi->from.y;
	const float len = sqrtf(dx * dx + dy * dy);
	if (len < 1.0f)
		return -6;
	const float ux = dx / len, uy = dy / len;
	const float sideX = -uy, sideY = ux;
	const float width = bi->bridgeWidth > 1.0f ? bi->bridgeWidth : 30.0f;
	const int deckCount = W3DRemasterDebrisDeckCount(len);
	const int count = late ? W3DRemasterDebrisDeckLateCount(deckCount) : deckCount;
	W3DRemasterDebrisRng rng((uint32_t)obj->getID() * 7919u + (uint32_t)TheGameLogic->getFrame() + (late ? 0x2545F491u : 0x51ED270Bu));
	const ParticleSystemTemplate* trailTmpl = TheParticleSystemManager != nullptr ? TheParticleSystemManager->findTemplate("TsingMaTrailSmoke") : nullptr;
	const Color dustTint = GameMakeColor(150, 146, 140, 255);	// concrete grey
	int placed = 0;
	for (int i = 0; i < count; ++i)
	{
		const float t = rng.range(0.08f, 0.92f);
		const float across = rng.range(-0.4f, 0.4f) * width;
		Coord3D pt;
		pt.set(bi->from.x + dx * t + sideX * across, bi->from.y + dy * t + sideY * across, 0.0f);
		float deck = br->getBridgeHeight(&pt, nullptr);
		const float ground = TheTerrainLogic->getGroundHeight(pt.x, pt.y);
		if (!(deck > ground + 1.0f))
			deck = (bi->from.z + (bi->to.z - bi->from.z) * t > ground + 1.0f) ? bi->from.z + (bi->to.z - bi->from.z) * t : ground + 10.0f;
		const DebrisArt& art = *pool[rng.next() % pool.size()];
		const float scale = 1.3f + 0.2f * (float)(rng.next() % 3);	// a bridge is big: pieces a size up so they read from RTS zoom
		RenderObjClass* robj = W3DDisplay::m_assetManager->Create_Render_Obj(art.name.c_str(), scale, 0);
		if (robj == nullptr)
			continue;
		robj->Set_Collision_Type(0);	// never picked by the mouse, never blocks anything
		++placed;
		DebrisSlot& s = takeSlot();
		const float at[3] = { pt.x, pt.y, deck };
		if (late && placed == 1)
			puff(pt.x, pt.y, deck, dustTint);	// a trickle wave: a puff of concrete dust where it crumbles off the deck
		W3DRemasterDebrisLaunchDeck(s.c, rng, at, sideX, sideY, art.radius * scale * 0.35f,
			art.halfHeight > 0.0f ? art.halfHeight * scale : -1.0f);
		s.c.lieLimit = rng.range(m_tuning.lieMin, m_tuning.lieMax);
		s.c.restTilt = rng.range(-0.14f, 0.14f);
		s.c.restTiltDir = rng.range(0.0f, 6.2831853f);
		s.c.serial = ++m_serial;
		s.robj = robj;
		s.nset = -1;
		s.crushCheck = 0.0f;
		s.dust = (late ? i < 2 : i < 8) && art.size != 'S';
		s.dustTint = dustTint;
		s.heavy = false;
		s.metal = art.size != 'S' && W3DRemasterDebrisIsMetalKind(art.kind);
		s.metalKind = W3DRemasterDebrisIsMetalKind(art.kind);
		s.sparksLeft = s.metalKind ? 2 : 0;
		robj->Set_Transform(chunkPose(s.c));
		W3DDisplay::m_3DScene->Add_Render_Object(robj);
		if (!late && i < 3 && trailTmpl != nullptr)
		{
			ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(trailTmpl);
			if (sys != nullptr)
			{
				Coord3D pos;
				pos.set(s.c.pos[0], s.c.pos[1], s.c.pos[2]);
				sys->setPosition(&pos);
				s.trail = sys->getSystemID();
				s.trailLeft = 2.0f;
			}
		}
	}
	if (late)
	{
		if (!m_loggedBridgeLate && placed > 0)
		{
			m_loggedBridgeLate = true;
			debrisLog("RemasterBuildingDebris: first bridge trickle: %s, %d chunks", draw->getTemplate() ? draw->getTemplate()->getName().str() : "?", placed);
		}
		return placed;
	}
	if (placed > 0)
	{
		// the deck keeps crumbling: 2-3 smaller waves of slabs trickle off it 0.5-2.8 s after the main drop (see update)
		const int waves = W3DRemasterDebrisDeckLateWaves(deckCount);
		for (int k = 0; k < waves && m_falls.size() < 16; ++k)
		{
			PendingFall pf;
			pf.id = draw->getID();
			pf.delay = k == 0 ? rng.range(0.5f, 0.9f) : (k == 1 ? rng.range(1.2f, 1.8f) : rng.range(2.0f, 2.8f));
			m_falls.push_back(pf);
		}
	}
	++m_buildings;
	if (!m_loggedBridge)
	{
		m_loggedBridge = true;
		debrisLog("RemasterBuildingDebris: first bridge broke: %s, %d chunks along %d units", draw->getTemplate() ? draw->getTemplate()->getName().str() : "?", placed, (int)len);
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

	// vehicles move: refresh each live neighbour set's vehicle list once a second
	for (int k = 0; k < 32; ++k)
	{
		DebrisNeighbours& n = m_neighbours[k];
		if (!n.used)
			continue;
		n.used = false;	// set again below while a piece still uses it
		n.refresh -= dt;
		if (n.refresh <= 0.0f)
		{
			n.refresh = 1.0f;
			gatherVehicles(n);
		}
		refreshCyls(n);	// where its vehicles / soldiers stand this draw (read-only; <= 40 lookups)
	}
	m_sparkBudget.refill(dt);
	const int unitBouncedBefore = m_unitBounced, unitNudgedBefore = m_unitNudged, wallSparksBefore = m_wallSparks, hardSparksBefore = m_hardSparks;
	const int bouncedBefore = m_bounced, hiddenBefore = m_hidden, crushedBefore = m_crushed, splashedBefore = m_splashed;

	// the dust ring puffs whose moment has come (none on water)
	for (size_t k = 0; k < m_puffs.size(); )
	{
		m_puffs[k].delay -= dt;
		if (m_puffs[k].delay > 0.0f)
		{
			++k;
			continue;
		}
		Real waterZ = 0.0f, terrainZ = 0.0f;
		if (!TheTerrainLogic->isUnderwater(m_puffs[k].x, m_puffs[k].y, &waterZ, &terrainZ))
		{
			const float gz = TheTerrainLogic->getGroundHeight(m_puffs[k].x, m_puffs[k].y);
			if (m_puffs[k].ember > 0.0f)
				embers(m_puffs[k].x, m_puffs[k].y, gz, m_puffs[k].emberRadius, m_puffs[k].ember, 1.5f);
			else
				puff(m_puffs[k].x, m_puffs[k].y, gz, m_puffs[k].tint);
		}
		m_puffs[k] = m_puffs.back();
		m_puffs.pop_back();
	}

	// late-fall waves whose moment has come (the building's drawable - now its rubble - must still be there)
	for (size_t k = 0; k < m_falls.size(); )
	{
		m_falls[k].delay -= dt;
		if (m_falls[k].delay > 0.0f)
		{
			++k;
			continue;
		}
		const PendingFall pf = m_falls[k];
		m_falls[k] = m_falls.back();
		m_falls.pop_back();
		Drawable* d = TheGameClient != nullptr ? TheGameClient->findDrawableByID(pf.id) : nullptr;
		if (d != nullptr)
		{
			m_modelOverride = &pf.model;
			burst(d, 3);
			m_modelOverride = nullptr;
		}
	}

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
		const float prevX = s.c.pos[0], prevY = s.c.pos[1], prevZ = s.c.pos[2], prevVz = s.c.vel[2];
		if (!W3DRemasterDebrisStep(s.c, dt, ground, m_tuning))
		{
			freeSlot(s);
			continue;
		}
		if (!s.wet && !restingBefore && dt > 0.0f)
		{
			// flying into a lake / river (read-only terrain query): a splash at the surface, then it drifts down slowly
			Real waterZ = 0.0f, terrainZ = 0.0f;
			if (TheTerrainLogic->isUnderwater(s.c.pos[0], s.c.pos[1], &waterZ, &terrainZ) && waterZ > terrainZ
				&& W3DRemasterDebrisEntersWater(s.c, prevZ, waterZ))
			{
				s.wet = true;
				s.dust = false;
				s.burn = 0.0f;
				s.metal = false;
				s.metalKind = false;
				s.trailLeft = 0.0f;	// the smoke trail stops (destroyed below)
				DebrisSlot at = s;
				at.c.vel[2] = prevVz;
				splash(at, waterZ);
				W3DRemasterDebrisWaterImpact(s.c);
				++m_splashed;
			}
		}
		if (s.wet && !s.c.resting)
			W3DRemasterDebrisWaterDrag(s.c, dt);
		DebrisNeighbours* nb = s.nset >= 0 && m_neighbours[s.nset].serial == s.nserial ? &m_neighbours[s.nset] : nullptr;
		if (nb != nullptr)
		{
			nb->used = true;
			if (!nb->boxes.empty() && dt > 0.0f && s.c.sink <= 0.0f)
			{
				const float vx = s.c.vel[0], vy = s.c.vel[1];
				const int hit = W3DRemasterDebrisCollideBoxes(s.c, prevX, prevY, &nb->boxes[0], (int)nb->boxes.size());
				if (hit == 1)
				{
					++m_bounced;	// bounced off a neighbouring building's wall instead of flying through it
					// metal against the wall: a small shower of sparks (capped per piece and per second)
					if (s.metalKind && s.sparksLeft > 0 && W3DRemasterDebrisHardHit(sqrtf(vx * vx + vy * vy), true) && m_sparkBudget.take())
					{
						--s.sparksLeft;
						sparks(prevX, prevY, s.c.pos[2] - 1.0f, 0);
						++m_wallSparks;
					}
				}
				else if (hit == 2 && s.c.lieLimit > s.c.lieTime)
				{
					s.c.lieLimit = s.c.lieTime;	// lies inside a neighbour (came through its roof): sink away now
					s.c.sinkRate = 3.0f;
					s.burn = 0.0f;
					++m_hidden;
				}
			}
			// standing units: flying pieces bounce off vehicles, a piece that lands by a parked tank or a soldier is nudged
			// out from under it in its first 1.5 s on the ground (never drawn through them); later a vehicle driving onto
			// it still presses it into the ground (below)
			if (!nb->cyls.empty() && dt > 0.0f && s.c.sink <= 0.0f && !s.wet && (!s.c.resting || s.c.lieTime < 1.5f))
			{
				const float vx = s.c.vel[0], vy = s.c.vel[1];
				const int hit = W3DRemasterDebrisCollideUnits(s.c, prevX, prevY, &nb->cyls[0], (int)nb->cyls.size(), 40.0f * dt);
				if (hit == 1 || hit == 3)
				{
					++m_unitBounced;
					if (hit == 1 && s.metalKind && s.sparksLeft > 0 && W3DRemasterDebrisHardHit(sqrtf(vx * vx + vy * vy), true) && m_sparkBudget.take())
					{
						--s.sparksLeft;
						sparks(prevX, prevY, s.c.pos[2] - 1.0f, 0);
						++m_wallSparks;
					}
				}
				else if (hit == 4)
					++m_unitNudged;
			}
			if (s.c.resting && s.c.sink <= 0.0f && s.c.lieTime >= 1.5f && !nb->vehicles.empty() && dt > 0.0f)
			{
				s.crushCheck -= dt;
				if (s.crushCheck <= 0.0f)
				{
					s.crushCheck = 0.25f;
					if (vehicleOnTop(s) && s.c.lieLimit > s.c.lieTime)
					{
						s.c.lieLimit = s.c.lieTime;	// a tank / truck stands on it: pressed into the ground
						s.c.sinkRate = 3.0f;
						++m_crushed;
					}
				}
			}
		}
		if (!restingBefore && s.c.resting && !s.wet)
		{
			// came to rest: lie along the ground's slope (read-only terrain normal), not level on a hillside
			Coord3D n;
			n.set(0.0f, 0.0f, 1.0f);
			TheTerrainLogic->getGroundHeight(s.c.pos[0], s.c.pos[1], &n);
			W3DRemasterDebrisSlope(n.x, n.y, n.z, s.c.slopeTilt, s.c.slopeDir);
			if (W3DRemasterDebrisStartSlide(s.c, n.x, n.y, n.z) && !m_loggedSlide)
			{
				m_loggedSlide = true;
				debrisLog("RemasterBuildingDebris: first piece slides down a slope%s");
			}
			if (s.c.slopeTilt > 0.0f && !m_loggedSlope)
			{
				m_loggedSlope = true;
				debrisLog("RemasterBuildingDebris: first piece lies on a slope%s (%d degrees)", "", (int)(s.c.slopeTilt * 57.29578f + 0.5f));
			}
		}
		if ((bouncesBefore == 0 && s.c.bounces > 0) || (!restingBefore && s.c.resting))
		{
			// landed in a lake / river (read-only terrain query): no dust, and it goes under at once instead of lying there
			Real waterZ = 0.0f, terrainZ = 0.0f;
			if (TheTerrainLogic->isUnderwater(s.c.pos[0], s.c.pos[1], &waterZ, &terrainZ) && waterZ > terrainZ + s.c.restHeight)
			{
				s.dust = false;
				s.burn = 0.0f;
				s.metal = false;
				s.metalKind = false;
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
		if (s.metal && bouncesBefore == 0 && s.c.bounces > 0)
		{
			s.metal = false;
			sparks(s.c.pos[0], s.c.pos[1], ground + s.c.restHeight, s.heavy ? 2 : 1);
		}
		else if (s.metalKind && !s.wet && s.c.bounces > bouncesBefore && s.sparksLeft > 0
			&& W3DRemasterDebrisHardHit(-prevVz, false) && m_sparkBudget.take())
		{
			// any metal piece coming down hard again (a later bounce, or a small piece's first): a small shower
			--s.sparksLeft;
			sparks(s.c.pos[0], s.c.pos[1], ground + s.c.restHeight, 0);
			++m_hardSparks;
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
				if (!s.smoulder && s.c.sink <= 0.0f)
				{
					// the flames are out: a thin smoke wisp rises off the charred piece for 3-4 s more
					s.smoulder = true;
					if (m_smokeTmpl == nullptr && !m_smokeLooked)
					{
						m_smokeLooked = true;
						m_smokeTmpl = TheParticleSystemManager->findTemplate("TsingMaTrailSmoke");
					}
					ParticleSystem* smoke = m_smokeTmpl != nullptr ? TheParticleSystemManager->createParticleSystem(m_smokeTmpl) : nullptr;
					if (smoke != nullptr)
					{
						Coord3D pos;
						pos.set(s.c.pos[0], s.c.pos[1], ground + s.c.restHeight);
						smoke->setPosition(&pos);
						s.fire = smoke->getSystemID();
						s.fireLeft = 3.0f + 0.25f * (float)(s.c.serial % 5);
						if (!m_loggedSmoulder)
						{
							m_loggedSmoulder = true;
							debrisLog("RemasterBuildingDebris: %sfirst burning piece went out and smoulders", "");
						}
					}
				}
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
	const unsigned frame = TheGameLogic ? (unsigned)TheGameLogic->getFrame() : 0u;
	if (bouncedBefore == 0 && m_bounced > 0)
		debrisLog("RemasterBuildingDebris: %sfirst piece bounced off a neighbouring building at frame %d", "", (int)frame);
	if (hiddenBefore == 0 && m_hidden > 0)
		debrisLog("RemasterBuildingDebris: %sfirst piece hidden inside a neighbouring building sank at frame %d", "", (int)frame);
	if (crushedBefore == 0 && m_crushed > 0)
		debrisLog("RemasterBuildingDebris: %sfirst piece pressed into the ground by a vehicle at frame %d", "", (int)frame);
	if (splashedBefore == 0 && m_splashed > 0)
		debrisLog("RemasterBuildingDebris: %sfirst piece splashed into water at frame %d", "", (int)frame);
	if (unitBouncedBefore == 0 && m_unitBounced > 0)
		debrisLog("RemasterBuildingDebris: %sfirst piece bounced off a vehicle at frame %d", "", (int)frame);
	if (unitNudgedBefore == 0 && m_unitNudged > 0)
		debrisLog("RemasterBuildingDebris: %sfirst piece nudged out from under a unit at frame %d", "", (int)frame);
	if (wallSparksBefore == 0 && m_wallSparks > 0)
		debrisLog("RemasterBuildingDebris: %sfirst metal piece sparks off a wall / vehicle at frame %d", "", (int)frame);
	if (hardSparksBefore == 0 && m_hardSparks > 0)
		debrisLog("RemasterBuildingDebris: %sfirst metal piece sparks on a hard bounce at frame %d", "", (int)frame);
	if (!m_loggedUnits && (m_unitBounced > 0 || m_unitNudged > 0) && TheGameLogic && (TheGameLogic->getFrame() % 300) == 0)
	{
		m_loggedUnits = true;
		debrisLog("RemasterBuildingDebris: %sunits so far: %d bounced, %d nudged, %d wall/vehicle sparks", "", m_unitBounced, m_unitNudged, m_wallSparks);
	}
}

void W3DRemasterDebrisManager::splash(const DebrisSlot& s, float waterZ)
{
	if (TheParticleSystemManager == nullptr)
		return;
	if (m_splashTmpl == nullptr && !m_splashLooked)
	{
		m_splashLooked = true;
		m_splashTmpl = TheParticleSystemManager->findTemplate("TrainWreckSplashHit");
	}
	if (m_splashTmpl == nullptr)
		return;
	ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(m_splashTmpl);
	if (sys == nullptr)
		return;
	// a client-only copy of the train-wreck splash shrunk to the piece: one burst of ~14-27 drops
	const float k = W3DRemasterDebrisSplashScale(s.c.radius, s.c.vel[2]);
	sys->setSizeMultiplier(k);
	sys->setBurstCountMultiplier(0.3f + k);
	Coord3D v;
	const float vk = 0.35f + k;
	v.set(vk, vk, vk);
	sys->setVelocityMultiplier(&v);
	sys->setSystemLifetime(2);
	Coord3D pos;
	pos.set(s.c.pos[0], s.c.pos[1], waterZ);
	sys->setPosition(&pos);
	W3DRemasterWakes_Splash(s.c.pos[0], s.c.pos[1], waterZ, 0.15f + 0.8f * k);	// RemasterWaterWakes: the same rings / white water as other splashes
}

void W3DRemasterDebrisManager::demo()
{
	if (m_demoDone || TheGlobalData == nullptr || TheGlobalData->m_remasterBuildingDebrisDemo.isEmpty()
		|| TheGameLogic == nullptr || TheGameClient == nullptr || TheTerrainLogic == nullptr)
		return;
	int frame = 0, start = 1, bridge = 0;
	char prefix[32] = "";
	// <frame>[,<start>[,<bridge 0/1>[,<template name prefix, e.g. GLA>]]]: with a prefix only buildings whose template name
	// starts with it are picked (nearest to the start), so a picture of one faction's break-up needs no natural death
	if (sscanf(TheGlobalData->m_remasterBuildingDebrisDemo.str(), "%d,%d,%d,%31[^,]", &frame, &start, &bridge, prefix) < 1 || frame <= 0)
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
		if (prefix[0] != 0 && (d->getTemplate() == nullptr || _strnicmp(d->getTemplate()->getName().str(), prefix, strlen(prefix)) != 0
			|| d->isKindOf(KINDOF_BRIDGE) || d->isKindOf(KINDOF_BRIDGE_TOWER)))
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
			const int got = burst(best[k], k >= 3 ? 1 : 0);
			++(k >= 3 ? ns : n);
			char line[320];
			const std::string model = currentModelName(best[k]);
			const GeometryInfo& gi = best[k]->getObject()->getGeometryInfo();
			snprintf(line, sizeof(line), "RemasterBuildingDebris: demo: %s %s at %.0f,%.0f,%.0f: %d chunks (model %s, radius %.0f x %.0f, row %s)", k >= 3 ? "shed" : "building",
				best[k]->getTemplate() ? best[k]->getTemplate()->getName().str() : "?",
				best[k]->getPosition()->x, best[k]->getPosition()->y, best[k]->getPosition()->z, got, model.empty() ? "-" : model.c_str(),
				gi.getMajorRadius(), gi.getMinorRadius(), m_rows.count(W3DRemasterDebrisLower(model)) ? "yes" : "no");
			debrisLog("%s", line);
		}
	debrisLog("RemasterBuildingDebris: demo at frame %s%d: %d buildings near start %d", "", (int)TheGameLogic->getFrame(), n, start);
	if (prefix[0] != 0)
		debrisLog("RemasterBuildingDebris: demo: only templates starting with %s", prefix);
	debrisLog("RemasterBuildingDebris: demo: %s%d more shed pieces as if badly damaged", "", ns);
	if (bridge == 1)
	{
		// third field 1: the bridge nearest the start breaks too (its deck pieces drop; the bridge itself is untouched)
		Drawable* bd = nullptr;
		float bdd = 1e30f;
		for (Bridge* b = TheTerrainLogic->getFirstBridge(); b != nullptr; b = b->getNext())
		{
			Object* o = TheGameLogic->findObjectByID(b->peekBridgeInfo()->bridgeObjectID);
			Drawable* d = o != nullptr ? o->getDrawable() : nullptr;
			if (d == nullptr)
				continue;
			const float dx = d->getPosition()->x - at->x, dy = d->getPosition()->y - at->y;
			if (dx * dx + dy * dy < bdd)
			{
				bdd = dx * dx + dy * dy;
				bd = d;
			}
		}
		if (bd == nullptr)
			debrisLog("RemasterBuildingDebris: demo: %sno bridge on this map", "");
		else
		{
			const int nb = burst(bd, 0);
			// the deck midpoint (the bridge object sits at one end on some maps): the camera spot for pictures
			Coord3D mid = *bd->getPosition();
			for (Bridge* b = TheTerrainLogic->getFirstBridge(); b != nullptr; b = b->getNext())
				if (b->peekBridgeInfo()->bridgeObjectID == bd->getObject()->getID())
				{
					const BridgeInfo* bi = b->peekBridgeInfo();
					mid.set((bi->from.x + bi->to.x) * 0.5f, (bi->from.y + bi->to.y) * 0.5f, (bi->from.z + bi->to.z) * 0.5f);
					break;
				}
			char line[200];
			snprintf(line, sizeof(line), "RemasterBuildingDebris: demo: bridge %s at %.0f,%.0f,%.0f: %d chunks (deck middle %.0f,%.0f)", bd->getTemplate() ? bd->getTemplate()->getName().str() : "?",
				bd->getPosition()->x, bd->getPosition()->y, bd->getPosition()->z, nb, mid.x, mid.y);
			debrisLog("%s", line);
		}
	}
}

void W3DRemasterDebrisManager::reset()
{
	for (size_t i = 0; i < m_slots.size(); ++i)
		freeSlot(m_slots[i]);
	m_puffs.clear();
	m_falls.clear();
	for (int k = 0; k < 32; ++k)
	{
		m_neighbours[k].used = false;
		m_neighbours[k].boxes.clear();
		m_neighbours[k].vehicles.clear();
		m_neighbours[k].infantry.clear();
		m_neighbours[k].cyls.clear();
	}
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

static void W3DRemasterDebris_Create()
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
}

void W3DRemasterDebris_Prepare()
{
	if (TheGlobalData != nullptr && TheGlobalData->m_headless)
		return;	// headless: no asset manager to load models with, and nothing is drawn
	W3DRemasterDebris_Create();
	if (s_manager != nullptr)
		s_manager->loadOnce();
}

void W3DRemasterDebris_Update()
{
	W3DRemasterDebris_Create();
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
