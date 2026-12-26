// 0 Hour Remastered (tank deaths, plan H): client-only tank death effects. VISUAL ONLY - see W3DRemasterTankDeaths.h.
#include "W3DDevice/GameClient/W3DRemasterTankDeaths.h"
#include "W3DDevice/GameClient/W3DRemasterTankDeathsMath.h"
#include "W3DDevice/GameClient/W3DRemasterTankDeathTable.h"
#include "W3DDevice/GameClient/W3DRemasterTankDeathPoints.h"
#include "W3DDevice/GameClient/W3DRemasterTankDeathSkip.h"
#include "W3DDevice/GameClient/W3DRemasterTankDeathScrap.h"

#include <windows.h>
#include <string.h>
#include <vector>

#include "Common/ArchiveFileSystem.h"
#include "Common/FramePacer.h"
#include "Common/GlobalData.h"
#include "Common/KindOf.h"
#include "Common/DrawModule.h"
#include "Common/FileSystem.h"
#include "Common/ThingTemplate.h"
#include "GameClient/ClientRandomValue.h"
#include "GameClient/Display.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/View.h"
#include "GameLogic/Damage.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "WW3D2/rendobj.h"
#include "WW3D2/htree.h"
#include "WW3D2/hlod.h"
#include "WW3D2/mesh.h"
#include "WW3D2/meshmdl.h"
#include "WW3D2/assetmgr.h"
#include "WWMath/aabox.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

namespace
{
// ---- tuning (world units, seconds) ----
const float GRAVITY = 160.0f;
const float TURRET_LIFE = 22.0f;	// then it sinks away over SINK_TIME
const float SINK_TIME = 3.0f;
const float FRAG_LIFE = 12.0f;
const float EMBED = 0.3f;	// a landed piece presses this deep into the ground (hides small bumps under it)
const int MAX_WATCHED = 64;
const int MAX_ACTIVE_DEATHS = 12;	// cap: at most this many deaths with live effects; older ones end early
const int MAX_PIECES = 8;	// meshes cloned per turret
const int MAX_GLOWING = 6;	// cap: only the newest this many burning wrecks flicker light onto the ground
const UnsignedInt WATCH_TIMEOUT_FRAMES = 4 * LOGICFRAMES_PER_SECOND;	// a watched drawable not drawn for this long is forgotten

struct Watched
{
	DrawableID id;
	Int turretBone;
	UnsignedInt lastSeen;	// logic frame
	UnsignedInt lastDrawn;	// logic frame of the last draw (0 = only found by the log scan, never drawn)
	Coord3D pos;
	bool light;	// wheeled vehicle: smaller effects, no turret pop
};

struct Piece
{
	RenderObjClass* robj;	// our clone, in the scene
	Matrix3D rel;	// piece = frame * rel
};

struct Thrown
{
	std::vector<Piece> pieces;
	W3DRemasterTDBody body;
	Matrix3D orient;	// rotation only
	float age, life;
	ParticleSystemID smoke;
	bool landedLogged;
	bool turret;	// the thrown turret (not a fragment): burns where it lands
	ParticleSystemID fire;	// small fire on the landed turret
	float fireEnd;
	bool wet;	// came down in water: no fire, it goes under at once
	std::vector<W3DRemasterTDVec> hull;	// outermost points of the real meshes, in the piece frame
	float centre[3];	// centre of the meshes, in the piece frame
	float radius;	// of the hull, about the frame's origin
	bool settling;	// after the last bounce: toppling onto the side it will lie on
	float settleFrom[3][3], settleAxis[3], settleAngle, settleAt, settleTime, settleX, settleY;
	float drop;	// how far above the ground the toppling starts (EA's own debris; ours starts in contact)
};

struct Pending	// a timed secondary blast
{
	Coord3D pos;
	float at;
};

struct Death
{
	Coord3D pos;
	float age;
	std::vector<Thrown> thrown;
	std::vector<Pending> blasts;
	ParticleSystemID fire, smoke;
	float fireEnd, smokeEnd;
	Coord3D firePos;	// where the wreck burns (engine deck)
	float nextGlow;	// next flicker of the fire's light
	ParticleSystemID ringFire;	// short cook-off flame from the turret ring after a turret pop
	float ringFireEnd;
};

std::vector<Watched> s_watched;
std::vector<Death> s_deaths;
double s_lastTime = -1.0;	// effect clock: game time in seconds (logic frames + the smooth-motion phase)
UnsignedInt s_logged = 0;
int s_on = -1;
bool s_logAll = false;	// -remasterTankDeaths log: testing aid, also logs every vehicle death (frame, template, place)

// Drawables already handled at their destruction. A tank / truck draw module calls us from its own destructor and then
// the W3DModelDraw base destructor calls again (and a drawable can have two W3DModelDraw modules): only the first call counts.
const int HANDLED_RING = 64;
DrawableID s_handled[HANDLED_RING];
int s_handledNext = 0;

bool wasHandled(DrawableID id)
{
	for (int i = 0; i < HANDLED_RING; ++i)
		if (s_handled[i] == id && id != INVALID_DRAWABLE_ID)
			return true;
	return false;
}

void markHandled(DrawableID id)
{
	s_handled[s_handledNext] = id;
	s_handledNext = (s_handledNext + 1) % HANDLED_RING;
}

/// Models drawn by a tank draw module that are not ground tanks (drones over their vehicle, campaign ships, cut-scene
/// props; tankdeath-art's W3DRemasterTankDeathSkip.h): no effects.
bool skippedModel(RenderObjClass* robj)
{
	const char* model = robj ? robj->Get_Name() : nullptr;
	if (model == nullptr)
		return false;
	for (int i = 0; i < s_remasterTankDeathSkipCount; ++i)
		if (_stricmp(s_remasterTankDeathSkipModels[i], model) == 0)
			return true;
	return false;
}

const char* const s_fireNames[] = { "FireTankSmall", "SmolderingFire", "TankFire", nullptr };
const char* const s_smokeNames[] = { "SmokeBurningBarricade01", "SmolderingSmoke", "SmallLightSmokeColumn", nullptr };
const char* const s_landFireNames[] = { "SmolderingFire", "FireTankSmall", nullptr };
const char* const s_trailNames[] = { "SmallLightSmokeColumn", "SmolderingSmoke", nullptr };
const char* const s_blastNames[] = { "BuggyMissileExplosion", "MammothTankSubExplosionSmoke", "HumveeSubExplosionSmoke", nullptr };

const ParticleSystemTemplate* findFirst(const char* const* names)
{
	if (TheParticleSystemManager == nullptr)
		return nullptr;
	for (int i = 0; names[i] != nullptr; ++i)
		if (const ParticleSystemTemplate* t = TheParticleSystemManager->findTemplate(names[i]))
			return t;
	return nullptr;
}

// Particle budget: our extras never crowd out EA's own particles. When the scene already holds more than
// 'share' of the player's particle cap (Options "max particles"), the extra system is simply not started
// (big battles / nukes). Lower shares for the least important extras (dust, trails, landed-turret fire).
// Reads client-only counters; the logic never sees particles.
const float kBudgetMinor = 0.55f;	// dust, smoke trails, fire on the landed turret
const float kBudgetBlast = 0.70f;	// secondary blasts, cook-off flame
const float kBudgetWreck = 0.80f;	// fire + smoke on the wreck (the main effect)
int s_budgetSkips = 0;

bool particleBudgetOk(float share)
{
	if (TheParticleSystemManager == nullptr || TheGlobalData == nullptr)
		return false;
	const Int maxCount = TheGlobalData->m_maxParticleCount;
	if (maxCount <= 0)
		return false;	// particles off
	if ((float)TheParticleSystemManager->getParticleCount() <= share * (float)maxCount)
		return true;
	if (++s_budgetSkips <= 6 || (s_logAll && (s_budgetSkips % 200) == 0))	// perf: the repeats only with -remasterTankDeaths log
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: particle budget full (%u of %d), extra effect skipped (%d skips)",
			TheParticleSystemManager->getParticleCount(), maxCount, s_budgetSkips);
	return false;
}

ParticleSystemID startSystem(const char* const* names, const Coord3D& pos, float share)
{
	if (!particleBudgetOk(share))
		return INVALID_PARTICLE_SYSTEM_ID;
	const ParticleSystemTemplate* tmpl = findFirst(names);
	if (tmpl == nullptr)
		return INVALID_PARTICLE_SYSTEM_ID;
	ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(tmpl);
	if (sys == nullptr)
		return INVALID_PARTICLE_SYSTEM_ID;
	sys->setPosition(&pos);
	sys->setSaveable(FALSE);	// never in save games
	return sys->getSystemID();
}

void endSystem(ParticleSystemID& id)
{
	if (id == INVALID_PARTICLE_SYSTEM_ID || TheParticleSystemManager == nullptr)
		return;
	if (ParticleSystem* sys = TheParticleSystemManager->findParticleSystem(id))
		sys->destroy();	// stops emitting; existing particles fade out
	id = INVALID_PARTICLE_SYSTEM_ID;
}

void moveSystem(ParticleSystemID id, const Coord3D& pos)
{
	if (id == INVALID_PARTICLE_SYSTEM_ID || TheParticleSystemManager == nullptr)
		return;
	if (ParticleSystem* sys = TheParticleSystemManager->findParticleSystem(id))
		sys->setPosition(&pos);
}

float groundHeight(float x, float y)
{
	return TheTerrainRenderObject ? TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr) : 0.0f;
}

void removeThrown(Thrown& t)
{
	for (Piece& p : t.pieces)
	{
		if (p.robj)
		{
			if (p.robj->Is_In_Scene() && W3DDisplay::m_3DScene != nullptr)
				W3DDisplay::m_3DScene->Remove_Render_Object(p.robj);
			REF_PTR_RELEASE(p.robj);
		}
	}
	t.pieces.clear();
	endSystem(t.smoke);
	endSystem(t.fire);
}

void endDeath(Death& d)
{
	for (Thrown& t : d.thrown)
		removeThrown(t);
	d.thrown.clear();
	endSystem(d.fire);
	endSystem(d.smoke);
	endSystem(d.ringFire);
}

bool isDescendant(const HTreeClass* tree, int bone, int ancestor)
{
	if (tree == nullptr || ancestor <= 0)
		return false;
	for (int guard = 0; bone > 0 && guard < 256; ++guard)
	{
		if (bone == ancestor)
			return true;
		bone = tree->Get_Parent_Index(bone);
	}
	return false;
}

bool skipPieceName(const char* name)
{
	if (name == nullptr)
		return true;
	const char* dot = strrchr(name, '.');
	const char* n = dot ? dot + 1 : name;
	// muzzle flashes and fx cards stay behind
	return strstr(n, "FX") != nullptr || strstr(n, "MUZZLE") != nullptr || strstr(n, "FLASH") != nullptr;
}

/// Is this W3D model in a mounted file (art\w3d\<name>.w3d)? The asset manager only knows models after their first load.
bool modelFileExists(const char* name)
{
	if (TheFileSystem == nullptr || name == nullptr)
		return false;
	char path[96];
	snprintf(path, sizeof(path), "art\\w3d\\%s.w3d", name);
	for (char* c = path; *c; ++c)
		*c = (char)tolower((unsigned char)*c);
	return TheFileSystem->doesFileExist(path) ? true : false;
}

/// Does EA's own death keep or throw the turret? EA's FINAL object creation list runs before the dying tank is deleted, so
/// its new objects already have drawables here (with render objects). Read-only scan of the client's drawables made after
/// the tank, near it: any new model with a TURRET/TURRET01/TURRET02 bone (Crusader/Battlemaster/Dragon/Militia/ECM turret
/// debris; the Overlord hulk keeps its turret) or a big "GenericDebris" piece (radius >= 8.5: the Paladin, Gattling and
/// Inferno turret debris are single meshes) -> we do not pop a second turret. Small EA scrap does not count.
bool eaKeepsTurret(const Coord3D& pos, DrawableID tankId)
{
	if (TheGameClient == nullptr)
		return false;
	static const AsciiString s_turretBones[] = { AsciiString("TURRET"), AsciiString("TURRET01"), AsciiString("TURRET02") };
	for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr; d = d->getNextDrawable())
	{
		if (d->getID() <= tankId)
			continue;	// made before the tank: not this death's
		const Object* obj = d->getObject();
		if (obj == nullptr || obj->getTemplate() == nullptr)
			continue;
		const Coord3D* p = obj->getPosition();
		const float dx = p->x - pos.x, dy = p->y - pos.y;
		if (dx * dx + dy * dy > 40.0f * 40.0f)
			continue;
		// a big EA debris piece (Paladin / Gattling / Inferno turrets are single meshes without a turret name); scrap, wheels and
		// barrels of other tanks are smaller (radius < 8.5)
		const bool genericDebris = obj->getTemplate()->getName().compareNoCase("GenericDebris") == 0;
		DrawModule** dm = d->getDrawModulesNonDirty();	// never applies pending model states (no side effects at all)
		for (; dm != nullptr && *dm != nullptr; ++dm)
		{
			const ObjectDrawInterface* di = (*dm)->getObjectDrawInterface();
			if (di == nullptr)
				continue;
			Matrix3D m;
			for (const AsciiString& bone : s_turretBones)
				if (di->clientOnly_getRenderObjBoneTransform(bone, &m))
					return true;
			Coord3D centre;
			Real radius = 0.0f;
			if (genericDebris && di->clientOnly_getRenderObjInfo(&centre, &radius, &m) && radius >= 8.5f)
				return true;
		}
	}
	return false;
}

/// The tankdeath-art pack's charred turret for this tank model (row whose turret tier is shown), or null.
/// frameWorld = the live transform of the row's root bone. Our own render object (caller adds it to the scene).
RenderObjClass* charredTurret(RenderObjClass* robj, Matrix3D& frameWorld, int& mass)
{
	WW3DAssetManager* am = WW3DAssetManager::Get_Instance();
	const char* model = robj ? robj->Get_Name() : nullptr;
	if (am == nullptr || model == nullptr || TheArchiveFileSystem->isRemasterModModel(model))	// a mod's tank keeps its own turret
		return nullptr;
	HLodClass* hlod = robj->Class_ID() == RenderObjClass::CLASSID_HLOD ? static_cast<HLodClass*>(robj) : nullptr;
	const int lod = hlod ? hlod->Get_LOD_Level() : 0;
	for (int i = 0; i < s_remasterTankDeathTurretCount; ++i)
	{
		const W3DRemasterTankDeathTurretRow& row = s_remasterTankDeathTurrets[i];
		if (_stricmp(row.model, model) != 0)
			continue;
		// this tier's key part must be a shown sub-object of the LOD being drawn
		bool shown = false;
		const int n = hlod ? hlod->Get_Lod_Model_Count(lod) : 0;
		for (int k = 0; k < n && !shown; ++k)
		{
			RenderObjClass* sub = hlod->Peek_Lod_Model(lod, k);
			shown = sub != nullptr && !sub->Is_Hidden() && _stricmp(sub->Get_Name(), row.keyPart) == 0;
		}
		if (!shown)
			continue;
		const int bone = robj->Get_Bone_Index(row.rootBone);
		if (bone <= 0 || !modelFileExists(row.art))
			return nullptr;
		RenderObjClass* art = am->Create_Render_Obj(row.art);
		if (art == nullptr)
			return nullptr;
		frameWorld = robj->Get_Bone_Transform(bone);
		mass = row.mass;
		return art;
	}
	return nullptr;
}

/// A point of the dying tank in the world (tankdeath-art table W3DRemasterTankDeathPoints.h, model space): which 0 = engine deck,
/// 1 = left track side, 2 = right track side; only if the model is listed. Read-only use of the render object's transform.
/// Sets x, y only; leaves 'out' alone otherwise.
bool modelPoint(RenderObjClass* robj, int which, Coord3D& out)
{
	const char* model = robj ? robj->Get_Name() : nullptr;
	if (model == nullptr || TheArchiveFileSystem->isRemasterModModel(model))
		return false;
	for (int i = 0; i < s_remasterTankDeathPointCount; ++i)
	{
		const W3DRemasterTankDeathPointRow& row = s_remasterTankDeathPoints[i];
		if (_stricmp(row.model, model) != 0)
			continue;
		const float* p = which == 1 ? row.trackL : (which == 2 ? row.trackR : row.engine);
		const Vector3 local(p[0], p[1], p[2]);
		Vector3 world;
		Matrix3D::Transform_Vector(robj->Get_Transform(), local, &world);
		const float dx = world.X - out.x, dy = world.Y - out.y;
		if (dx * dx + dy * dy > 40.0f * 40.0f)
			return false;	// sanity: never far from the tank
		out.x = world.X;
		out.y = world.Y;
		return true;
	}
	return false;
}

void placeThrown(Thrown& t, float sink)
{
	Matrix3D frame = t.orient;
	frame.Set_Translation(Vector3(t.body.pos[0], t.body.pos[1], t.body.pos[2] - sink));
	for (Piece& p : t.pieces)
	{
		Matrix3D m;
		Matrix3D::Multiply(frame, p.rel, &m);
		p.robj->Set_Transform(m);
	}
}

void getOrient(const Thrown& t, float R[3][3])
{
	for (int i = 0; i < 3; ++i)
		for (int k = 0; k < 3; ++k)
			R[i][k] = t.orient[i][k];
}

/// All shown mesh points of a render object, in the space its transform is set in.
void collectPoints(RenderObjClass* robj, std::vector<Vector3>& out)
{
	if (robj == nullptr || robj->Is_Hidden())
		return;
	if (robj->Class_ID() == RenderObjClass::CLASSID_MESH)
	{
		MeshModelClass* model = static_cast<MeshClass*>(robj)->Get_Model();
		if (model == nullptr)
			return;
		const Vector3* v = model->Get_Vertex_Array();
		const Matrix3D m = robj->Get_Transform();
		for (int i = 0; i < model->Get_Vertex_Count(); ++i)
		{
			Vector3 w;
			Matrix3D::Transform_Vector(m, v[i], &w);
			out.push_back(w);
		}
		REF_PTR_RELEASE(model);
		return;
	}
	HLodClass* hlod = robj->Class_ID() == RenderObjClass::CLASSID_HLOD ? static_cast<HLodClass*>(robj) : nullptr;
	const int lod = hlod ? hlod->Get_LOD_Level() : 0;
	const int n = hlod ? hlod->Get_Lod_Model_Count(lod) : robj->Get_Num_Sub_Objects();
	for (int i = 0; i < n; ++i)
	{
		RenderObjClass* sub = hlod ? hlod->Get_Lod_Model(lod, i) : robj->Get_Sub_Object(i);
		if (sub == nullptr)
			continue;
		collectPoints(sub, out);
		sub->Release_Ref();
	}
}

/// Has it a skinned mesh (a body that bends with its bones)? Its mesh points are not where it is drawn.
bool isSkinned(RenderObjClass* robj)
{
	if (robj == nullptr)
		return false;
	if (robj->Class_ID() == RenderObjClass::CLASSID_MESH)
	{
		MeshModelClass* model = static_cast<MeshClass*>(robj)->Peek_Model();
		return model != nullptr && model->Get_Flag(MeshGeometryClass::SKIN) != 0;
	}
	bool skinned = false;
	for (int i = 0; i < robj->Get_Num_Sub_Objects() && !skinned; ++i)
	{
		RenderObjClass* sub = robj->Get_Sub_Object(i);
		skinned = isSkinned(sub);
		REF_PTR_RELEASE(sub);
	}
	return skinned;
}

/// The outermost points of the thrown meshes (their bounding boxes are far bigger once they tumble).
void buildHull(Thrown& t)
{
	std::vector<Vector3> all;
	for (Piece& p : t.pieces)
	{
		p.robj->Set_Transform(p.rel);
		const size_t before = all.size();
		collectPoints(p.robj, all);
		if (all.size() == before)
		{
			const AABoxClass& box = p.robj->Get_Bounding_Box();	// no mesh points: the corners of its box
			for (int c = 0; c < 8; ++c)
				all.push_back(Vector3(box.Center.X + ((c & 1) ? box.Extent.X : -box.Extent.X),
					box.Center.Y + ((c & 2) ? box.Extent.Y : -box.Extent.Y), box.Center.Z + ((c & 4) ? box.Extent.Z : -box.Extent.Z)));
		}
	}
	t.hull.clear();
	t.radius = 0.0f;
	t.centre[0] = t.centre[1] = t.centre[2] = 0.0f;
	if (all.empty())
		return;
	for (const Vector3& v : all)
	{
		t.centre[0] += v.X / (float)all.size();
		t.centre[1] += v.Y / (float)all.size();
		t.centre[2] += v.Z / (float)all.size();
	}
	const int DIRS = 120;
	std::vector<int> used;
	for (int d = 0; d < DIRS; ++d)
	{
		// even spread over the sphere
		const float z = 1.0f - (2.0f * d + 1.0f) / DIRS, r = sqrtf(1.0f - z * z), a = d * 2.3999632f;
		const Vector3 dir(cosf(a) * r, sinf(a) * r, z);
		int best = 0;
		float bestDot = -1.0e9f;
		for (int i = 0; i < (int)all.size(); ++i)
		{
			const float k = Vector3::Dot_Product(all[i], dir);
			if (k > bestDot) { bestDot = k; best = i; }
		}
		bool have = false;
		for (int u : used)
			have = have || u == best;
		if (have)
			continue;
		used.push_back(best);
		W3DRemasterTDVec q = { { all[best].X, all[best].Y, all[best].Z } };
		t.hull.push_back(q);
		const float len = all[best].Length();
		if (len > t.radius)
			t.radius = len;
	}
}

/// How far the lowest point of the real shape is below the ground under it (negative = above the ground).
float penetration(const Thrown& t)
{
	float R[3][3];
	getOrient(t, R);
	float worst = -1.0e9f;
	for (const W3DRemasterTDVec& p : t.hull)
	{
		float q[3];
		W3DRemasterTD_Rotate(R, p.v, q);
		const float k = groundHeight(t.body.pos[0] + q[0], t.body.pos[1] + q[1]) - (t.body.pos[2] + q[2]);
		if (k > worst)
			worst = k;
	}
	return t.hull.empty() ? groundHeight(t.body.pos[0], t.body.pos[1]) - t.body.pos[2] : worst;
}

/// The last bounce is over: find the side it will lie on (on this slope) and start toppling onto it.
void beginSettle(Thrown& t)
{
	getOrient(t, t.settleFrom);
	float c[3];
	W3DRemasterTD_Rotate(t.settleFrom, t.centre, c);
	t.settleX = t.body.pos[0] + c[0];
	t.settleY = t.body.pos[1] + c[1];
	const float e = t.radius > 4.0f ? t.radius * 0.6f : 2.4f;
	float N[3] = { groundHeight(t.settleX - e, t.settleY) - groundHeight(t.settleX + e, t.settleY),
		groundHeight(t.settleX, t.settleY - e) - groundHeight(t.settleX, t.settleY + e), 2.0f * e };
	const float len = sqrtf(W3DRemasterTD_Dot(N, N));
	for (int i = 0; i < 3; ++i)
		N[i] /= len;
	float to[3][3];
	memcpy(to, t.settleFrom, sizeof(to));
	W3DRemasterTD_Settle(to, t.hull.data(), (int)t.hull.size(), t.centre, N);
	t.settleAngle = W3DRemasterTD_TurnBetween(t.settleFrom, to, t.settleAxis);
	t.settleTime = 0.15f + 0.35f * sqrtf(t.settleAngle);
	const float gap = -penetration(t);
	t.drop = gap > 0.5f || gap < -0.5f ? gap : 0.0f;
	const float fall = t.drop > 0.0f ? sqrtf(2.0f * t.drop / GRAVITY) : 0.0f;
	if (t.settleTime < fall)
		t.settleTime = fall;
	t.settleAt = 0.0f;
	t.settling = true;
}

/// Topple (slow at first, then faster, as things fall over), always touching the ground. Returns true when it lies still.
bool stepSettle(Thrown& t, float dt)
{
	t.settleAt += dt;
	float k = t.settleAt / t.settleTime;
	k = k > 1.0f ? 1.0f : k;
	float R[3][3], c[3];
	memcpy(R, t.settleFrom, sizeof(R));
	W3DRemasterTD_Turn(R, t.settleAxis, t.settleAngle * k * k);
	W3DRemasterTD_Rotate(R, t.centre, c);
	for (int i = 0; i < 3; ++i)
		for (int j = 0; j < 3; ++j)
			t.orient[i][j] = R[i][j];
	t.body.pos[0] = t.settleX - c[0];
	t.body.pos[1] = t.settleY - c[1];
	t.body.pos[2] += penetration(t) - EMBED * k + t.drop * (1.0f - k * k);	// up or down: exactly onto the ground
	if (k < 1.0f)
		return false;
	t.settling = false;
	return true;
}

void stepThrown(Thrown& t, float dt)
{
	t.age += dt;
	if (!t.body.resting || t.settling)
	{
		bool rested = false;
		const int bouncesBefore = t.body.bounces;
		if (t.settling)
			rested = stepSettle(t, dt);
		else
		{
		t.orient.In_Place_Pre_Rotate_X(t.body.spin[0] * dt);
		t.orient.In_Place_Pre_Rotate_Y(t.body.spin[1] * dt);
		t.orient.In_Place_Pre_Rotate_Z(t.body.spin[2] * dt);
		t.orient.Re_Orthogonalize();
		t.body.fly(dt, GRAVITY);
		// high above the ground: no need to look at the shape
		if ((t.body.vel[2] <= 0.0f || t.body.bounces > 0)
			&& t.body.pos[2] - t.radius < groundHeight(t.body.pos[0], t.body.pos[1]) + 20.0f && t.body.hitGround(penetration(t)))
			beginSettle(t);
		}
		if (rested && s_logAll)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: %s lies at (%.1f,%.1f,%.1f), %.2f above the ground, turned %.0f degrees to lie flat, %d hull points",
				t.turret ? "turret" : "piece", t.body.pos[0], t.body.pos[1], t.body.pos[2], -penetration(t), t.settleAngle * 57.3f, (int)t.hull.size());
		if (t.turret && bouncesBefore == 0 && t.body.bounces > 0)
		{
			// first contact: in a lake / river (read-only terrain query) it goes under at once; else a dust puff
			Real waterZ = 0.0f, terrainZ = 0.0f;
			if (TheTerrainLogic != nullptr && TheTerrainLogic->isUnderwater(t.body.pos[0], t.body.pos[1], &waterZ, &terrainZ)
				&& waterZ > terrainZ + 2.0f)
			{
				t.wet = true;
				endSystem(t.smoke);
				if (t.life > t.age + SINK_TIME)
					t.life = t.age + SINK_TIME;
			}
			else
			{
				Coord3D dp;
				dp.x = t.body.pos[0];
				dp.y = t.body.pos[1];
				dp.z = groundHeight(dp.x, dp.y);
				static const char* const s_dustNames[] = { "TreeBounceDust", nullptr };
				ParticleSystemID dust = startSystem(s_dustNames, dp, kBudgetMinor);
				(void)dust;	// one-shot: ends by itself
			}
		}
		if (rested && t.turret && !t.wet && t.fire == INVALID_PARTICLE_SYSTEM_ID)
		{
			// the turret came to rest: a small fire burns on it for a few seconds (its smoke keeps rising)
			Coord3D fp;
			fp.x = t.body.pos[0];
			fp.y = t.body.pos[1];
			fp.z = t.body.pos[2] + 2.0f;
			t.fire = startSystem(s_landFireNames, fp, kBudgetMinor);
			t.fireEnd = t.age + GameClientRandomValueReal(6.0f, 9.0f);
		}
	}
	placeThrown(t, W3DRemasterTD_SinkDepth(t.age, t.life, SINK_TIME, 12.0f));
	Coord3D sp;
	sp.x = t.body.pos[0];
	sp.y = t.body.pos[1];
	sp.z = t.body.pos[2];
	moveSystem(t.smoke, sp);
	if (t.age > t.life - SINK_TIME)
		endSystem(t.smoke);
	if (t.fire != INVALID_PARTICLE_SYSTEM_ID && (t.age >= t.fireEnd || t.age > t.life - SINK_TIME))
		endSystem(t.fire);
}

void throwPieces(Death& d, std::vector<Piece>& pieces, const Matrix3D& frameWorld, float life, float upSpeed, bool turret = false)
{
	if (pieces.empty())
		return;
	Thrown t;
	t.pieces.swap(pieces);
	t.orient = frameWorld;
	t.orient.Set_Translation(Vector3(0, 0, 0));
	const Vector3 p0 = frameWorld.Get_Translation();
	const float pos[3] = { p0.X, p0.Y, p0.Z };
	const float ang = GameClientRandomValueReal(0.0f, 6.2831853f);
	const float side = GameClientRandomValueReal(12.0f, 32.0f);
	const float vel[3] = { cosf(ang) * side, sinf(ang) * side, upSpeed * GameClientRandomValueReal(0.8f, 1.15f) };
	const float spin[3] = { GameClientRandomValueReal(-4.5f, 4.5f), GameClientRandomValueReal(-4.5f, 4.5f), GameClientRandomValueReal(-3.0f, 3.0f) };
	t.body.init(pos, vel, spin);
	t.age = 0.0f;
	t.life = life;
	t.landedLogged = false;
	t.turret = turret;
	t.fire = INVALID_PARTICLE_SYSTEM_ID;
	t.fireEnd = 0.0f;
	t.wet = false;
	t.settling = false;
	buildHull(t);
	Coord3D sp;
	sp.x = p0.X;
	sp.y = p0.Y;
	sp.z = p0.Z;
	t.smoke = startSystem(s_trailNames, sp, kBudgetMinor);
	for (Piece& p : t.pieces)
		W3DDisplay::m_3DScene->Add_Render_Object(p.robj);
	placeThrown(t, 0.0f);
	d.thrown.push_back(t);
}

/// Optional art from the tankdeath-art track: small hull fragments named ZHR_TDFRAG01..ZHR_TDFRAG08 (art\w3d\zhr_tdfrag*.w3d in
/// GameData\RemasterModels). Missing models are simply skipped.
void throwFragments(Death& d, RenderObjClass* tank, int minCount, int maxCount, bool wheeled)
{
	WW3DAssetManager* am = WW3DAssetManager::Get_Instance();
	if (am == nullptr)
		return;
	static int s_fragCount = -1;
	if (s_fragCount < 0)
	{
		s_fragCount = 0;
		char name[32];
		for (int i = 1; i <= 8; ++i)
		{
			snprintf(name, sizeof(name), "ZHR_TDFRAG%02d", i);
			if (!modelFileExists(name))
				break;
			s_fragCount = i;
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: %d fragment models (ZHR_TDFRAG01..)", s_fragCount);
	}
	// tankdeath-art's scrap pieces (W3DRemasterTankDeathScrap.h, same pack): tracked vehicles get faction-matched scrap
	// (track links, armour plates, fenders, road wheels, hatches ...) plus the ZHR_TDFRAG pieces; wheeled ones get the
	// wheeled pieces (burnt tyre, bent door, bumper ...). Faction from the stock model name (AV = USA, NV = China, UV = GLA).
	static std::vector<int> s_scrapOk;	// indices of scrap rows whose model file is in the mounted packs
	static bool s_scrapScanned = false;
	if (!s_scrapScanned)
	{
		s_scrapScanned = true;
		for (int i = 0; i < (int)(sizeof(s_remasterTankScrap) / sizeof(s_remasterTankScrap[0])); ++i)
			if (modelFileExists(s_remasterTankScrap[i].name))
				s_scrapOk.push_back(i);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: %d scrap models", (int)s_scrapOk.size());
	}
	const char* model = tank ? tank->Get_Name() : nullptr;
	const char* faction = "any";
	if (model != nullptr && (model[0] == 'A' || model[0] == 'a') && (model[1] == 'V' || model[1] == 'v'))
		faction = "usa";
	else if (model != nullptr && (model[0] == 'N' || model[0] == 'n') && (model[1] == 'V' || model[1] == 'v'))
		faction = "china";
	else if (model != nullptr && (model[0] == 'U' || model[0] == 'u') && (model[1] == 'V' || model[1] == 'v'))
		faction = "gla";
	std::vector<const char*> pool;
	for (int i : s_scrapOk)
	{
		const RemasterTankScrap& s = s_remasterTankScrap[i];
		const bool wheeledPiece = strncmp(s.name, "ZHR_TDWFRAG", 11) == 0;
		if (wheeled != wheeledPiece)
			continue;
		if (wheeled || strcmp(s.faction, "any") == 0 || strcmp(s.faction, faction) == 0)
			pool.push_back(s.name);
	}
	if (s_fragCount == 0 && pool.empty())
		return;
	const int n = pool.empty() ? GameClientRandomValue(minCount, maxCount) : GameClientRandomValue(minCount + 1, maxCount + 1);
	for (int k = 0; k < n; ++k)
	{
		char name[32];
		if (!pool.empty())
			snprintf(name, sizeof(name), "%s", pool[GameClientRandomValue(0, (int)pool.size() - 1)]);
		else
			snprintf(name, sizeof(name), "ZHR_TDFRAG%02d", GameClientRandomValue(1, s_fragCount));
		RenderObjClass* r = am->Create_Render_Obj(name);
		if (r == nullptr)
			continue;
		std::vector<Piece> one(1);
		one[0].robj = r;
		one[0].rel.Make_Identity();
		Matrix3D frame(true);
		frame.Rotate_Z(GameClientRandomValueReal(0.0f, 6.2831853f));
		Coord3D at = d.pos;
		at.x += GameClientRandomValueReal(-6.0f, 6.0f);
		at.y += GameClientRandomValueReal(-6.0f, 6.0f);
		if (k < 2)
			modelPoint(tank, 1 + k, at);	// the first two fly off the track sides (when the model is in the points table)
		frame.Set_Translation(Vector3(at.x, at.y, d.pos.z + 6.0f));
		throwPieces(d, one, frame, FRAG_LIFE, 70.0f);
	}
}
} // namespace

// ---- EA's own debris (turrets, scrap): its physics stops where the model's origin meets the ground, in any pose, so parts
// hang in the air or stand on a barrel. Once it lies still we draw it toppled onto the ground instead. The object itself is
// never touched.
namespace
{
struct Lying
{
	DrawableID id;
	Matrix3D in;	// where the game has it
	double seen, stillSince, stepped;
	bool started;
	bool skip;	// a body: left as it is
	Thrown t;
};
std::vector<Lying> s_lying;
const int MAX_LYING = 96;
}

Bool W3DRemasterTankDeaths_LieDebris(const Drawable* drawable, RenderObjClass* robj, Bool ready, const Matrix3D& in, Matrix3D& out)
{
	if (drawable == nullptr || robj == nullptr || TheGlobalData->m_headless || !W3DRemasterTankDeaths_On() || s_lastTime < 0.0)
		return FALSE;
	const Object* obj = drawable->getObject();
	if (obj == nullptr || obj->getLayer() != LAYER_GROUND || drawable->getInstanceScale() != 1.0f)
		return FALSE;
	const double now = s_lastTime;
	Lying* r = nullptr;
	for (Lying& l : s_lying)
		if (l.id == drawable->getID())
			r = &l;
	if (r == nullptr)
	{
		for (int i = (int)s_lying.size() - 1; i >= 0; --i)
			if (now - s_lying[i].seen > 5.0 || now < s_lying[i].seen)
				s_lying.erase(s_lying.begin() + i);
		if ((int)s_lying.size() >= MAX_LYING)
			return FALSE;
		s_lying.push_back(Lying());
		r = &s_lying.back();
		r->id = drawable->getID();
		r->in = in;
		r->stillSince = now;
		r->started = false;
		r->skip = isSkinned(robj);
	}
	r->seen = now;
	if (r->skip)
		return FALSE;
	const Vector3 a = in.Get_Translation(), b = r->in.Get_Translation();
	float moved = fabsf(a.X - b.X) + fabsf(a.Y - b.Y) + (r->started ? 0.0f : fabsf(a.Z - b.Z));	// lying: it may sink away
	for (int i = 0; i < 3; ++i)
		for (int k = 0; k < 3; ++k)
			moved += fabsf(in[i][k] - r->in[i][k]);
	if (moved > 0.02f)
	{
		r->in = in;
		r->stillSince = now;
		r->started = false;
		return FALSE;
	}
	if (!r->started)
	{
		if (!ready || now - r->stillSince < 0.1)
			return FALSE;
		Thrown& t = r->t;
		t.pieces.resize(1);
		t.pieces[0].robj = robj;	// only borrowed for the measuring
		t.pieces[0].rel.Make_Identity();
		buildHull(t);
		t.pieces.clear();
		t.orient = in;
		t.orient.Set_Translation(Vector3(0, 0, 0));
		const float pos[3] = { a.X, a.Y, a.Z }, zero[3] = { 0, 0, 0 };
		t.body.init(pos, zero, zero);
		const float gap = -penetration(t);
		beginSettle(t);
		r->started = true;
		r->stepped = now;
		if (s_logAll)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: EA debris %s stopped at (%.1f,%.1f,%.1f) with its lowest point %.2f above the ground, turning %.0f degrees to lie flat",
				robj->Get_Name(), a.X, a.Y, a.Z, gap, t.settleAngle * 57.3f);
	}
	if (r->t.settling && now > r->stepped)
		stepSettle(r->t, (float)(now - r->stepped));
	r->stepped = now;
	out = r->t.orient;
	out.Set_Translation(Vector3(r->t.body.pos[0], r->t.body.pos[1], r->t.body.pos[2] + a.Z - b.Z));
	return TRUE;
}

Int W3DRemasterTankDeaths_Prewarm()
{
	WW3DAssetManager* am = WW3DAssetManager::Get_Instance();
	if (am == nullptr || !W3DRemasterTankDeaths_On())
		return 0;
	Int made = 0;
	const auto one = [&](const char* name)
	{
		if (name == nullptr || !modelFileExists(name))
			return;
		RenderObjClass* r = am->Create_Render_Obj(name);
		if (r != nullptr)
		{
			++made;
			REF_PTR_RELEASE(r);
		}
	};
	char name[32];
	for (int i = 1; i <= 8; ++i)
	{
		snprintf(name, sizeof(name), "ZHR_TDFRAG%02d", i);
		one(name);
	}
	for (int i = 0; i < (int)(sizeof(s_remasterTankScrap) / sizeof(s_remasterTankScrap[0])); ++i)
		one(s_remasterTankScrap[i].name);
	for (int i = 0; i < s_remasterTankDeathTurretCount; ++i)
		one(s_remasterTankDeathTurrets[i].art);
	return made;
}

Bool W3DRemasterTankDeaths_On()
{
	if (s_on < 0)
	{
		Bool on = TheGlobalData->m_remasterTankDeaths != 0;
		const AsciiString& sw = TheGlobalData->m_remasterTankDeathsSwitch;
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			on = TRUE;
		else if (sw.compareNoCase("log") == 0)
			on = TRUE, s_logAll = true;
		else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			on = FALSE;
		s_on = on ? 1 : 0;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: %s%s", on ? "on" : "off", s_logAll ? " (+ log of every vehicle death)" : "");
	}
	return s_on != 0;
}

void W3DRemasterTankDeaths_Watch(const Drawable* drawable, RenderObjClass* robj, Int turretBone, Bool light)
{
	if (drawable == nullptr || TheGlobalData->m_headless || !W3DRemasterTankDeaths_On() || skippedModel(robj))
		return;
	const UnsignedInt now = TheGameLogic ? TheGameLogic->getFrame() : 0;
	for (Watched& w : s_watched)
	{
		if (w.id == drawable->getID())
		{
			w.lastSeen = now;
			if (robj != nullptr)
			{
				w.lastDrawn = now;
				w.light = light != FALSE;	// the draw module knows (the log scan does not)
			}
			w.pos = *drawable->getPosition();
			if (turretBone > 0)
				w.turretBone = turretBone;
			return;
		}
	}
	if ((int)s_watched.size() >= MAX_WATCHED)
		s_watched.erase(s_watched.begin());
	Watched w;
	w.id = drawable->getID();
	w.light = light != FALSE;
	w.turretBone = turretBone;
	w.lastSeen = now;
	w.lastDrawn = robj != nullptr ? now : 0;
	w.pos = *drawable->getPosition();
	s_watched.push_back(w);
}

/// generic = called from the W3DModelDraw base destructor (vehicles drawn by the plain model draw: Technical, GLA dozer,
/// civilian cars / trucks / buses, trains): only the unwatched path, light effects, extra read-only skips (boats, water,
/// crushed / fallen / flooded deaths - a car flattened by a tank does not burst into flames).
static void drawableGone(const Drawable* drawable, RenderObjClass* robj, Bool light, bool generic)
{
	if (drawable == nullptr || TheGameLogic == nullptr || TheGameLogic->isClearingGameData() || W3DDisplay::m_3DScene == nullptr)
		return;
	if (wasHandled(drawable->getID()) || skippedModel(robj))
		return;
	const UnsignedInt nowFrame = TheGameLogic->getFrame();
	int found = -1;
	for (int i = 0; i < (int)s_watched.size(); ++i)
		if (s_watched[i].id == drawable->getID())
			found = i;
	Watched w;
	if (found >= 0)
	{
		markHandled(drawable->getID());
		w = s_watched[found];
		s_watched.erase(s_watched.begin() + found);
		if (generic || light)
			w.light = true;	// the destructor's draw module knows it is wheeled (a log-scan entry never drawn does not)
	}
	else
	{
		// Not watched: a vehicle that died and went away before it was drawn dead (e.g. a Humvee, destroyed in the same logic
		// frame it died). Read-only checks: switch on, not headless, its object dead (not sold / disguised / contained), a
		// ground vehicle, not hidden or under the shroud, and its position inside the camera view right now.
		if (TheGlobalData->m_headless || !W3DRemasterTankDeaths_On())
			return;
		const Object* obj = drawable->getObject();
		if (obj == nullptr)
		{
			if (generic)
				return;	// every object-less drawable (client-only props, shells ...) passes through ~W3DModelDraw: no log
			static int s_noObjLogged = 0;
			if (s_noObjLogged < 4)
			{
				++s_noObjLogged;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: f=%u id %u gone unwatched, no effects: no object", nowFrame, (unsigned)drawable->getID());
			}
			return;
		}
		if (!obj->isKindOf(KINDOF_VEHICLE) || obj->isKindOf(KINDOF_AIRCRAFT)
			|| obj->isKindOf(KINDOF_HULK) || obj->isKindOf(KINDOF_DRONE) || obj->isKindOf(KINDOF_INERT))
			return;
		markHandled(drawable->getID());
		Drawable* d = const_cast<Drawable*>(drawable);	// the two getters below only read flags
		Coord3D p = *drawable->getPosition();
		ICoord2D s;
		const char* why = nullptr;
		if (!obj->isEffectivelyDead())
			why = "not dead";
		else if (generic && obj->isKindOf(KINDOF_BOAT))
			why = "boat";
		else if (generic)
		{
			// read-only: how it died (crushed / fallen / flooded = no fire) and whether it sits in water
			const BodyModuleInterface* body = obj->getBodyModule();
			const DamageInfo* last = body ? body->getLastDamageInfo() : nullptr;
			const DeathType dt = last ? last->in.m_deathType : DEATH_NORMAL;
			Real waterZ = 0.0f, terrainZ = 0.0f;
			if (dt == DEATH_CRUSHED || dt == DEATH_SPLATTED || dt == DEATH_FLOODED)
				why = "crushed / fallen / flooded";
			else if (TheTerrainLogic != nullptr && TheTerrainLogic->isUnderwater(p.x, p.y, &waterZ, &terrainZ))
				why = "in water";
		}
		if (why == nullptr)
		{
			if (robj == nullptr || TheTacticalView == nullptr)
				why = "no render object / view";
			else if (d->getFullyObscuredByShroud() || d->isDrawableEffectivelyHidden())
				why = "hidden or shrouded";
			else if (!TheTacticalView->worldToScreen(&p, &s))
				why = "off screen";
		}
		if (why != nullptr)
		{
			static int s_whyLogged = 0;
			if (s_whyLogged < 12 && obj->isEffectivelyDead())
			{
				++s_whyLogged;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: f=%u id %u gone unwatched, no effects: %s", nowFrame, (unsigned)drawable->getID(), why);
			}
			return;
		}
		w.id = drawable->getID();
		w.light = light != FALSE;
		w.turretBone = light ? 0 : robj->Get_Bone_Index("TURRET");
		w.lastSeen = nowFrame;
		w.lastDrawn = nowFrame;
		w.pos = p;
	}

	if (nowFrame - w.lastSeen > WATCH_TIMEOUT_FRAMES)
		return;

	if ((int)s_deaths.size() >= MAX_ACTIVE_DEATHS)
	{
		endDeath(s_deaths.front());
		s_deaths.erase(s_deaths.begin());
	}
	s_deaths.push_back(Death());
	Death& d = s_deaths.back();
	d.pos = w.pos;
	d.pos.z = groundHeight(w.pos.x, w.pos.y);
	d.age = 0.0f;
	d.fire = d.smoke = d.ringFire = INVALID_PARTICLE_SYSTEM_ID;
	d.ringFireEnd = 0.0f;
	d.nextGlow = 0.0f;

	// (a) turret pop-off - only when EA's death did not throw one already
	int pieces = 0;
	bool charred = false;
	const bool eaDebris = !w.light && eaKeepsTurret(w.pos, w.id);
	const bool drawnRecently = robj != nullptr && w.lastDrawn != 0 && nowFrame - w.lastDrawn <= WATCH_TIMEOUT_FRAMES;
	const bool canPop = !w.light && !eaDebris && drawnRecently;	// wheeled vehicles never pop a turret
	Matrix3D charredFrame(true);
	int mass = 1;
	RenderObjClass* charredArt = canPop ? charredTurret(robj, charredFrame, mass) : nullptr;
	if (charredArt != nullptr)
	{
		// the tankdeath-art track's charred turret, in its root bone's space: one piece at that bone's live transform
		std::vector<Piece> one(1);
		one[0].robj = charredArt;
		one[0].rel.Make_Identity();
		pieces = 1;
		charred = true;
		throwPieces(d, one, charredFrame, TURRET_LIFE, mass >= 2 ? 80.0f : (mass == 0 ? 105.0f : 95.0f), true);
	}
	else if (canPop && w.turretBone > 0)
	{
		const HTreeClass* tree = robj->Get_HTree();
		const Matrix3D turretWorld = robj->Get_Bone_Transform(w.turretBone);
		Matrix3D inv;
		turretWorld.Get_Orthogonal_Inverse(inv);
		std::vector<Piece> list;
		// only the meshes of the LOD being drawn (an HLOD lists every LOD's meshes as sub-objects)
		HLodClass* hlod = robj->Class_ID() == RenderObjClass::CLASSID_HLOD ? static_cast<HLodClass*>(robj) : nullptr;
		const int lod = hlod ? hlod->Get_LOD_Level() : 0;
		const int n = hlod ? hlod->Get_Lod_Model_Count(lod) : robj->Get_Num_Sub_Objects();
		for (int i = 0; i < n && (int)list.size() < MAX_PIECES; ++i)
		{
			RenderObjClass* sub = hlod ? hlod->Get_Lod_Model(lod, i) : robj->Get_Sub_Object(i);
			if (sub == nullptr)
				continue;
			const int bone = hlod ? hlod->Get_Lod_Model_Bone(lod, i) : robj->Get_Sub_Object_Bone_Index(sub);
			if (sub->Class_ID() == RenderObjClass::CLASSID_MESH && !sub->Is_Hidden() && !skipPieceName(sub->Get_Name())
				&& isDescendant(tree, bone, w.turretBone))
			{
				if (RenderObjClass* clone = sub->Clone())
				{
					Piece p;
					p.robj = clone;
					Matrix3D::Multiply(inv, sub->Get_Transform(), &p.rel);
					list.push_back(p);
				}
			}
			sub->Release_Ref();
		}
		pieces = (int)list.size();
		throwPieces(d, list, turretWorld, TURRET_LIFE, 95.0f, true);
	}

	if (pieces > 0 && !d.thrown.empty())
	{
		// the ammo cooked off: a flash of light and a short flame jet out of the turret ring the turret flew off
		Coord3D ring;
		ring.x = d.thrown.back().body.pos[0];
		ring.y = d.thrown.back().body.pos[1];
		ring.z = d.thrown.back().body.pos[2];
		if (TheDisplay)
		{
			RGBColor c;
			c.red = 1.0f;
			c.green = 0.7f;
			c.blue = 0.35f;
			TheDisplay->createLightPulse(&ring, &c, 22.0f, 55.0f, 2, 20);
		}
		d.ringFire = startSystem(s_fireNames, ring, kBudgetBlast);
		d.ringFireEnd = GameClientRandomValueReal(1.2f, 2.0f);
	}

	// (b) burning wreck
	Coord3D firePos = d.pos;
	modelPoint(robj, 0, firePos);	// over the engine deck (rear of the hull) when the model is in the art table
	firePos.z = groundHeight(firePos.x, firePos.y) + 4.0f;
	d.firePos = firePos;
	d.fire = startSystem(s_fireNames, firePos, kBudgetWreck);
	d.fireEnd = w.light ? GameClientRandomValueReal(5.0f, 8.0f) : GameClientRandomValueReal(7.0f, 10.0f);
	d.smoke = startSystem(s_smokeNames, firePos, kBudgetWreck);
	d.smokeEnd = w.light ? GameClientRandomValueReal(12.0f, 18.0f) : GameClientRandomValueReal(18.0f, 25.0f);
	if (TheGameClient)
		TheGameClient->addScorch(&d.pos, w.light ? GameClientRandomValueReal(12.0f, 16.0f) : GameClientRandomValueReal(18.0f, 24.0f), (Scorches)GameClientRandomValue(SCORCH_1, SCORCH_4));

	// (c) secondary blasts
	const int blasts = w.light ? GameClientRandomValue(1, 2) : GameClientRandomValue(2, 3);
	for (int i = 0; i < blasts; ++i)
	{
		Pending p;
		p.pos = d.pos;
		p.pos.x += GameClientRandomValueReal(-10.0f, 10.0f);
		p.pos.y += GameClientRandomValueReal(-10.0f, 10.0f);
		p.pos.z += GameClientRandomValueReal(3.0f, 9.0f);
		p.at = GameClientRandomValueReal(0.3f, 2.5f);
		d.blasts.push_back(p);
	}

	throwFragments(d, robj, w.light ? 1 : 2, w.light ? 2 : 4, w.light);

	if (s_logged < 20 || s_logAll)
	{
		++s_logged;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: f=%u id %u death at (%.0f,%.0f) turret %s (%d pieces), %d blasts, fire %s, smoke %s, %s, %s",
			nowFrame, (unsigned)w.id, d.pos.x, d.pos.y, eaDebris ? "kept or thrown by EA (ours skipped)" : (pieces ? (charred ? "popped (charred art)" : "popped") : "none"), pieces, blasts,
			d.fire != INVALID_PARTICLE_SYSTEM_ID ? "yes" : "no", d.smoke != INVALID_PARTICLE_SYSTEM_ID ? "yes" : "no",
			drawnRecently ? "drawn" : "not drawn", w.light ? (generic ? "model draw (light)" : "wheeled (light)") : "tracked");
	}
}

void W3DRemasterTankDeaths_DrawableGone(const Drawable* drawable, RenderObjClass* robj, Bool light)
{
	drawableGone(drawable, robj, light, false);
}

void W3DRemasterTankDeaths_ModelDrawGone(const Drawable* drawable, RenderObjClass* robj)
{
	// every W3DModelDraw goes through here when it is destroyed: leave at once unless the switch is on
	if (drawable == nullptr || robj == nullptr || TheGlobalData == nullptr || TheGlobalData->m_headless || !W3DRemasterTankDeaths_On())
		return;
	drawableGone(drawable, robj, TRUE, true);
}

void W3DRemasterTankDeaths_Update()
{
	if (TheGameLogic == nullptr || TheGlobalData == nullptr || !W3DRemasterTankDeaths_On())
		return;
	// The effect clock follows the game (logic frames + the smooth-motion phase): it stops in a pause, runs fast in a
	// fast replay, and a picture at a given logic frame always shows the same moment of the effect.
	const UnsignedInt frame = TheGameLogic->getFrame();
	const Real phase = (TheFramePacer != nullptr && TheFramePacer->isSmoothMotion()) ? TheFramePacer->getLogicFramePhase() : 1.0f;
	const double now = ((double)frame - 1.0 + (double)phase) / (double)LOGICFRAMES_PER_SECOND;
	float dt = s_lastTime >= 0.0 ? (float)(now - s_lastTime) : 0.0f;
	s_lastTime = now;
	if (dt < 0.0f)
		dt = 0.0f;	// a new game / a loaded save
	if (dt > 1.0f)
		dt = 1.0f;

	if (s_logAll && TheGameClient != nullptr)
	{
		// testing aid: every dying vehicle, seen or not (read-only scan)
		static UnsignedInt s_scanFrame = 0;
		if (frame != s_scanFrame)
		{
			s_scanFrame = frame;
			for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr; d = d->getNextDrawable())
			{
				const Object* obj = d->getObject();
				if (obj == nullptr || !obj->isEffectivelyDead() || !obj->isKindOf(KINDOF_VEHICLE))
					continue;
				bool known = false;
				for (const Watched& w : s_watched)
					known = known || w.id == d->getID();
				if (known)
					continue;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterTankDeaths: f=%u dying %s id %u at %.0f,%.0f", frame,
					obj->getTemplate() ? obj->getTemplate()->getName().str() : "?", (unsigned)d->getID(), obj->getPosition()->x, obj->getPosition()->y);
				W3DRemasterTankDeaths_Watch(d, nullptr, 0);
			}
		}
	}

	// forget watched drawables that were not drawn for a while
	for (int i = (int)s_watched.size() - 1; i >= 0; --i)
		if (frame - s_watched[i].lastSeen > 4 * WATCH_TIMEOUT_FRAMES)
			s_watched.erase(s_watched.begin() + i);

	if (dt <= 0.0f || s_deaths.empty())
		return;
	// physics in steps of at most 1/30 s
	const int steps = (int)(dt * 30.0f) + 1;
	const float sub = dt / (float)steps;
	for (int i = (int)s_deaths.size() - 1; i >= 0; --i)
	{
		Death& d = s_deaths[i];
		d.age += dt;
		for (int b = (int)d.blasts.size() - 1; b >= 0; --b)
		{
			if (d.age < d.blasts[b].at)
				continue;
			const Coord3D bp = d.blasts[b].pos;
			ParticleSystemID id = startSystem(s_blastNames, bp, kBudgetBlast);
			(void)id;	// one-shot systems end by themselves
			if (TheDisplay)
			{
				RGBColor c;
				c.red = 1.0f;
				c.green = 0.62f;
				c.blue = 0.25f;
				TheDisplay->createLightPulse(&bp, &c, 18.0f, 40.0f, 2, 14);
			}
			d.blasts.erase(d.blasts.begin() + b);
		}
		for (Thrown& t : d.thrown)
			for (int k = 0; k < steps; ++k)
				stepThrown(t, sub);
		for (int k = (int)d.thrown.size() - 1; k >= 0; --k)
		{
			if (d.thrown[k].age >= d.thrown[k].life)
			{
				removeThrown(d.thrown[k]);
				d.thrown.erase(d.thrown.begin() + k);
			}
		}
		if (d.ringFire != INVALID_PARTICLE_SYSTEM_ID && d.age >= d.ringFireEnd)
			endSystem(d.ringFire);
		if (d.fire != INVALID_PARTICLE_SYSTEM_ID && d.age >= d.nextGlow && i >= (int)s_deaths.size() - MAX_GLOWING && TheDisplay)
		{
			// the wreck fire flickers a soft orange light onto the ground and nearby units (dims as the fire dies down)
			const float k = GameClientRandomValueReal(0.55f, 1.0f) * (d.age < d.fireEnd - 2.0f ? 1.0f : 0.6f);
			RGBColor c;
			c.red = 0.85f * k;
			c.green = 0.42f * k;
			c.blue = 0.12f * k;
			Coord3D lp = d.firePos;
			lp.z += 6.0f;
			TheDisplay->createLightPulse(&lp, &c, GameClientRandomValueReal(8.0f, 12.0f), 24.0f, 3, 12);
			d.nextGlow = d.age + GameClientRandomValueReal(0.18f, 0.4f);
		}
		if (d.age >= d.fireEnd)
			endSystem(d.fire);
		if (d.age >= d.smokeEnd)
			endSystem(d.smoke);
		if (d.thrown.empty() && d.blasts.empty() && d.fire == INVALID_PARTICLE_SYSTEM_ID && d.smoke == INVALID_PARTICLE_SYSTEM_ID
			&& d.ringFire == INVALID_PARTICLE_SYSTEM_ID)
			s_deaths.erase(s_deaths.begin() + i);
	}
}

void W3DRemasterTankDeaths_Reset()
{
	s_lying.clear();
	for (Death& d : s_deaths)
	{
		for (Thrown& t : d.thrown)
			removeThrown(t);
		d.thrown.clear();
		// particle systems: the particle manager resets itself with the map; just forget the ids
	}
	s_deaths.clear();
	s_watched.clear();
	for (int i = 0; i < HANDLED_RING; ++i)
		s_handled[i] = INVALID_DRAWABLE_ID;
	s_lastTime = -1.0;
}

Bool W3DRemasterTankDeaths_SelfTest(void (*print)(const char* line))
{
	bool ok = true;
	char line[200];
	// a turret thrown up at 95 u/s lands and rests within 3 bounces, never below the ground
	W3DRemasterTDBody b;
	const float p[3] = { 0, 0, 10 }, v[3] = { 20, 0, 95 }, w[3] = { 3, 2, 1 };
	b.init(p, v, w);
	float t = 0.0f, peak = 0.0f;
	for (int i = 0; i < 2000 && !b.resting; ++i)
	{
		b.fly(1.0f / 60.0f, GRAVITY);
		if (b.pos[2] > peak)
			peak = b.pos[2];
		if (b.pos[2] < 0.0f)
			b.hitGround(-b.pos[2]);
		t += 1.0f / 60.0f;
	}
	ok = ok && b.resting && b.bounces <= W3DRemasterTDBody::MAX_BOUNCES && b.pos[2] >= 0.0f && peak > 30.0f && peak < 50.0f && t < 4.0f;
	snprintf(line, sizeof(line), "tankdeaths.body: rest=%d bounces=%d peak=%.1f time=%.2f z=%.2f %s", b.resting ? 1 : 0, b.bounces, peak, t,
		b.pos[2], ok ? "PASS" : "FAIL");
	if (print)
		print(line);
	const bool sinkOk = W3DRemasterTD_SinkDepth(10.0f, 22.0f, 3.0f, 12.0f) == 0.0f && W3DRemasterTD_SinkDepth(22.0f, 22.0f, 3.0f, 12.0f) == 12.0f
		&& W3DRemasterTD_SinkDepth(20.5f, 22.0f, 3.0f, 12.0f) > 5.9f && W3DRemasterTD_SinkDepth(20.5f, 22.0f, 3.0f, 12.0f) < 6.1f;
	snprintf(line, sizeof(line), "tankdeaths.sink: %s", sinkOk ? "PASS" : "FAIL");
	if (print)
		print(line);
	// a turret with a barrel, dropped in many poses on flat and sloping ground, always finds a side it can lie on
	W3DRemasterTDVec hull[12];
	int n = 0;
	for (int i = 0; i < 8; ++i, ++n)
	{
		hull[n].v[0] = (i & 1) ? 7.0f : -7.0f;
		hull[n].v[1] = (i & 2) ? 5.0f : -5.0f;
		hull[n].v[2] = (i & 4) ? 5.0f : 0.0f;
	}
	for (int i = 0; i < 4; ++i, ++n)
	{
		hull[n].v[0] = 24.0f;
		hull[n].v[1] = (i & 1) ? 0.6f : -0.6f;
		hull[n].v[2] = (i & 2) ? 3.6f : 2.4f;
	}
	const float centre[3] = { 1.5f, 0.0f, 2.5f };
	int stable = 0, tries = 0;
	for (int i = 0; i < 200; ++i, ++tries)
	{
		float R[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
		const float ax[3] = { 1, 0, 0 }, ay[3] = { 0, 1, 0 }, az[3] = { 0, 0, 1 };
		W3DRemasterTD_Turn(R, ax, i * 0.731f);
		W3DRemasterTD_Turn(R, ay, i * 1.137f);
		W3DRemasterTD_Turn(R, az, i * 0.377f);
		const float slope = (i % 4) * 0.15f;
		const float N[3] = { sinf(slope), 0.0f, cosf(slope) };
		stable += W3DRemasterTD_Settle(R, hull, n, centre, N) ? 1 : 0;
	}
	const bool settleOk = stable == tries;
	snprintf(line, sizeof(line), "tankdeaths.settle: %d of %d lie stable %s", stable, tries, settleOk ? "PASS" : "FAIL");
	if (print)
		print(line);
	return (ok && sinkOk && settleOk) ? TRUE : FALSE;
}
