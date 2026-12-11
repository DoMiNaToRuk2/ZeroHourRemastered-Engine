// 0 Hour Remastered (battle scars): wrecks that burn out. VISUAL ONLY - see W3DRemasterWrecks.h.
#include "W3DDevice/GameClient/W3DRemasterWrecks.h"
#include "W3DDevice/GameClient/W3DRemasterWrecksMath.h"

#include <stdio.h>
#include <vector>

#include "Common/GlobalData.h"
#include "Common/KindOf.h"
#include "Common/DrawModule.h"
#include "Common/NameKeyGenerator.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/LifetimeUpdate.h"
#include "GameLogic/Module/SlowDeathBehavior.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/W3DRemasterBattleScars.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
// ---- tuning ----
const int MAX_WRECKS = 96;	// cap: wrecks watched at once (more are simply drawn as the game draws them)
const int MAX_FX_WRECKS = 16;	// cap: wrecks with embers / smoke at once
const float LINGER_SECONDS = 6.0f;	// the smoke wisp over the scorched patch after the wreck is gone
const float kBudget = 0.60f;	// no new embers / smoke when the scene holds more than this share of the particle cap
const float kStrength = 1.0f;

struct Wreck
{
	DrawableID id;
	UnsignedInt firstFrame;	// logic frame we first saw it
	UnsignedInt dieFrame;	// when its LifetimeUpdate ends (0 = unknown)
	UnsignedInt deathFrame;	// when we saw it dead = sinking phase (0 = not yet)
	UnsignedInt destructFrames, aliveGuess, sinkDelayFrames;	// from its template (read-only)
	UnsignedInt goneFrame;	// when the game removed it (0 = still there)
	Coord3D pos;	// last known position
	float groundZ;
	float radius;	// footprint
	float halfLength;	// half the hull's length on the ground
	float heading;	// which way the hull lies (radians)
	float height;
	float p;	// progress 0..1
	float mul[3], add[3];	// the light right now
	bool seen, scorched, wet, canShow, fx;
	ParticleSystemID sparks, smoke;
};

std::vector<Wreck> s_wrecks;
UnsignedInt s_scanFrame = 0xFFFFFFFFu;
int s_on = -1;
bool s_logAll = false;
int s_logged = 0;
int s_fxCount = 0;

const char* const s_sparkNames[] = { "BurningEmberTrail", nullptr };
// dark, small, rising puffs (EA's own templates; a light-grey smoke would hide the charring)
const char* const s_smokeNames[] = { "ChimneySmokeSmall", "SmolderingSmoke", "SmallLightSmokeColumn", nullptr };

float groundHeight(float x, float y)
{
	return TheTerrainRenderObject ? TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr) : 0.0f;
}

bool particleBudgetOk()
{
	if (TheParticleSystemManager == nullptr || TheGlobalData == nullptr)
		return false;
	const Int maxCount = TheGlobalData->m_maxParticleCount;
	return maxCount > 0 && (float)TheParticleSystemManager->getParticleCount() <= kBudget * (float)maxCount;
}

ParticleSystem* startSystem(const char* const* names, const Coord3D& pos, ParticleSystemID& id)
{
	id = INVALID_PARTICLE_SYSTEM_ID;
	if (TheParticleSystemManager == nullptr)
		return nullptr;
	const ParticleSystemTemplate* tmpl = nullptr;
	for (int i = 0; names[i] != nullptr && tmpl == nullptr; ++i)
		tmpl = TheParticleSystemManager->findTemplate(names[i]);
	if (tmpl == nullptr)
		return nullptr;
	ParticleSystem* sys = TheParticleSystemManager->createParticleSystem(tmpl);
	if (sys == nullptr)
		return nullptr;
	sys->setPosition(&pos);
	sys->setSaveable(FALSE);	// never in save games
	id = sys->getSystemID();
	return sys;
}

ParticleSystem* findSystem(ParticleSystemID& id)
{
	if (id == INVALID_PARTICLE_SYSTEM_ID || TheParticleSystemManager == nullptr)
		return nullptr;
	ParticleSystem* sys = TheParticleSystemManager->findParticleSystem(id);
	if (sys == nullptr)
		id = INVALID_PARTICLE_SYSTEM_ID;	// the manager dropped it (particle cap): forget it
	return sys;
}

void endSystem(ParticleSystemID& id)
{
	if (ParticleSystem* sys = findSystem(id))
		sys->destroy();	// stops emitting; existing particles fade out
	id = INVALID_PARTICLE_SYSTEM_ID;
}

void endFx(Wreck& w)
{
	endSystem(w.sparks);
	endSystem(w.smoke);
	if (w.fx)
	{
		w.fx = false;
		--s_fxCount;
	}
}

/// Read-only: the template's timing for this wreck (frames) and, when it has one, the frame its LifetimeUpdate ends.
void readTiming(const Object* obj, Wreck& w)
{
	w.dieFrame = 0;
	w.destructFrames = 8 * LOGICFRAMES_PER_SECOND;
	w.aliveGuess = 3 * LOGICFRAMES_PER_SECOND / 2;
	w.sinkDelayFrames = 3 * LOGICFRAMES_PER_SECOND / 2;
	const ThingTemplate* tmpl = obj->getTemplate();
	if (tmpl != nullptr)
	{
		const ModuleInfo& mi = tmpl->getBehaviorModuleInfo();
		for (Int i = 0; i < mi.getCount(); ++i)
		{
			const AsciiString name = mi.getNthName(i);
			const ModuleData* data = mi.getNthData(i);
			if (data == nullptr)
				continue;
			if (name.compare("SlowDeathBehavior") == 0)
			{
				const SlowDeathBehaviorModuleData* sd = static_cast<const SlowDeathBehaviorModuleData*>(data);
				w.destructFrames = sd->m_destructionDelay + sd->m_destructionDelayVariance / 2;
				w.sinkDelayFrames = sd->m_sinkDelay + sd->m_sinkDelayVariance / 2;
			}
			else if (name.compare("LifetimeUpdate") == 0)
			{
				const LifetimeUpdateModuleData* lt = static_cast<const LifetimeUpdateModuleData*>(data);
				w.aliveGuess = (lt->m_minFrames + lt->m_maxFrames) / 2;
			}
		}
	}
	static NameKeyType key_LifetimeUpdate = NAMEKEY("LifetimeUpdate");
	if (const LifetimeUpdate* lt = static_cast<const LifetimeUpdate*>(obj->findUpdateModule(key_LifetimeUpdate)))
		w.dieFrame = lt->getDieFrame();
	if (w.destructFrames > 120 * LOGICFRAMES_PER_SECOND)
		w.destructFrames = 120 * LOGICFRAMES_PER_SECOND;	// sanity
}

/// Read-only: where the wreck is and how big (its drawn model when it has one, else the object's geometry).
void readPlace(Drawable* d, const Object* obj, Wreck& w)
{
	w.pos = *obj->getPosition();
	float radius = obj->getGeometryInfo().getBoundingCircleRadius();
	DrawModule** dm = d->getDrawModulesNonDirty();	// never applies pending model states (no side effects at all)
	for (; dm != nullptr && *dm != nullptr; ++dm)
	{
		const ObjectDrawInterface* di = (*dm)->getObjectDrawInterface();
		if (di == nullptr)
			continue;
		Coord3D centre;
		Real sphere = 0.0f;
		Matrix3D m;
		if (di->clientOnly_getRenderObjInfo(&centre, &sphere, &m) && sphere * 0.8f > radius)
			radius = sphere * 0.8f;
	}
	if (radius < 4.0f)
		radius = 4.0f;
	if (radius > 40.0f)
		radius = 40.0f;
	w.radius = radius;
	// Half the hull's length for the burnt patch: the object's own shape (a box's long half / a cylinder's radius), kept
	// between half and four fifths of the footprint (the footprint is a circle round the whole model, turret and gun
	// included, so it is wider than the hull itself).
	float half = obj->getGeometryInfo().getMajorRadius();
	if (half < radius * 0.50f)
		half = radius * 0.50f;
	if (half > radius * 0.80f)
		half = radius * 0.80f;
	w.halfLength = half;
	w.heading = obj->getOrientation();
	w.height = radius * 0.45f;
	w.groundZ = groundHeight(w.pos.x, w.pos.y);
	Real waterZ = 0.0f, terrainZ = 0.0f;
	w.wet = TheTerrainLogic != nullptr && TheTerrainLogic->isUnderwater(w.pos.x, w.pos.y, &waterZ, &terrainZ) && waterZ > terrainZ + 1.0f;
}

/// The scorched patch where the wreck stood: one main mark and a smaller one off to a side, so the outline is uneven.
void leaveScorch(Wreck& w, UnsignedInt frame, const char* when)
{
	if (w.scorched)
		return;
	w.scorched = true;
	const bool onGround = w.pos.z - w.groundZ < 14.0f;
	if (TheGameClient == nullptr || w.wet || !w.canShow || !onGround)
	{
		if (s_logAll)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWrecks: f=%u wreck id %u %s: no scorch (%s)", frame, (unsigned)w.id, when,
				w.wet ? "in water" : (!onGround ? "in the air" : "hidden or under the shroud"));
		return;
	}
	// One soft charred patch, about as big as the hull and lying the way the hull lay (drawing side only; the scorch
	// marks' own long life, slow fade and stacking limit apply to it).
	W3DRemasterBattleScars_AddWreckPatch(TheTerrainRenderObject, w.pos.x, w.pos.y, w.halfLength, w.heading);
	if (s_logged < 40 || s_logAll)
	{
		++s_logged;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWrecks: f=%u wreck id %u %s: scorched patch half-length %.1f (footprint %.1f) heading %.0f deg at %.0f,%.0f", frame,
			(unsigned)w.id, when, w.halfLength, w.radius, w.heading * 57.29578f, w.pos.x, w.pos.y);
	}
}

/// Embers and smoke of one wreck for this logic frame.
void runFx(Wreck& w, UnsignedInt frame)
{
	const float gone = w.goneFrame != 0 ? (float)(frame - w.goneFrame) / (float)LOGICFRAMES_PER_SECOND : 0.0f;
	bool onScreen = false;
	if (TheTacticalView != nullptr)
	{
		ICoord2D s;
		onScreen = TheTacticalView->worldToScreen(&w.pos, &s) ? true : false;
	}
	const bool want = w.canShow && !w.wet;
	if (!want)
	{
		endFx(w);
		return;
	}
	if (!w.fx)
	{
		// a free slot, on screen, still early enough to be worth it, and room in the particle budget
		if (w.goneFrame != 0 || !onScreen || s_fxCount >= MAX_FX_WRECKS || w.p > 0.85f || !particleBudgetOk())
			return;
		w.fx = true;
		++s_fxCount;
	}
	const unsigned id = (unsigned)w.id;
	// the hull's top follows the game's own sinking; nothing of ours goes below the ground
	float topZ = w.pos.z + w.height;
	if (topZ < w.groundZ + 0.6f)
		topZ = w.groundZ + 0.6f;

	// (b) embers: glowing specks scattered over the hull (the emitter hops to a new spot every frame)
	const float e = w.goneFrame != 0 ? 0.0f : W3DRemasterWrecks_Embers(w.p);
	if (e > 0.02f)
	{
		ParticleSystem* sys = findSystem(w.sparks);
		if (sys == nullptr && particleBudgetOk())
		{
			sys = startSystem(s_sparkNames, w.pos, w.sparks);
			if (sys != nullptr)
			{
				sys->setLifetimeRange(7.0f, 11.0f);
				sys->setSizeMultiplier(1.6f);
			}
		}
		if (sys != nullptr)
		{
			const float ang = W3DRemasterWrecks_Hash01(id, frame * 3 + 11) * 6.2831853f;
			const float rad = w.radius * 0.62f * sqrtf(W3DRemasterWrecks_Hash01(id, frame * 3 + 12));
			Coord3D sp;
			sp.x = w.pos.x + cosf(ang) * rad;
			sp.y = w.pos.y + sinf(ang) * rad;
			// between the hull's underside (never below the ground) and its top; lower towards the edges
			const float g = groundHeight(sp.x, sp.y) + 0.5f;
			const float baseZ = w.pos.z > g ? w.pos.z : g;
			const float span = topZ > baseZ ? topZ - baseZ : 0.0f;
			sp.z = baseZ + span * W3DRemasterWrecks_Hash01(id, frame * 3 + 13) * (1.0f - 0.6f * rad / (w.radius * 0.62f + 0.01f));
			sys->setPosition(&sp);
			// the template emits 4 specks per frame: 2 per frame at full strength, then 1, then 1 now and then
			float count = e >= 0.7f ? 0.5f : 0.25f;
			if (e < 0.35f && W3DRemasterWrecks_Hash01(id, frame * 3 + 14) > e / 0.35f)
				count = 0.0f;
			sys->setBurstCountMultiplier(count);
		}
	}
	else
		endSystem(w.sparks);

	// (c) smoke that thins out; a wisp lingers over the patch after the wreck is gone
	const float s = W3DRemasterWrecks_Smoke(w.p, gone, LINGER_SECONDS);
	if (s > 0.02f)
	{
		ParticleSystem* sys = findSystem(w.smoke);
		if (sys == nullptr && w.goneFrame == 0 && particleBudgetOk())
			sys = startSystem(s_smokeNames, w.pos, w.smoke);
		if (sys != nullptr)
		{
			// from a fixed spot towards one end of the hull, just above it (so the puffs do not sit on the hull)
			const float ang = W3DRemasterWrecks_Hash01(id, 21) * 6.2831853f;
			const float off = w.radius * 0.3f * W3DRemasterWrecks_Hash01(id, 22);
			Coord3D sp = w.pos;
			sp.x += cosf(ang) * off;
			sp.y += sinf(ang) * off;
			sp.z = topZ + 1.5f;
			sys->setPosition(&sp);
			sys->setBurstDelayMultiplier(W3DRemasterWrecks_DelayMultiplier(s));
			sys->setSizeMultiplier(0.6f + 0.5f * s);
		}
	}
	else
		endSystem(w.smoke);
}
} // namespace

Bool W3DRemasterWrecks_On()
{
	if (s_on < 0)
	{
		if (TheGlobalData == nullptr)
			return FALSE;
		Bool on = TheGlobalData->m_remasterBattleScars != 0;
		const AsciiString& sw = TheGlobalData->m_remasterBattleScarsSwitch;
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			on = TRUE;
		else if (sw.compareNoCase("log") == 0)
			on = TRUE, s_logAll = true;
		else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			on = FALSE;
		s_on = on ? 1 : 0;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWrecks: %s%s (wrecks that burn out; part of RemasterBattleScars)", on ? "on" : "off",
			s_logAll ? " (+ log of every wreck)" : "");
	}
	return s_on != 0;
}

Bool W3DRemasterWrecks_LightFor(const Drawable* drawable, float mul[3], float add[3])
{
	if (s_on <= 0 || drawable == nullptr || s_wrecks.empty())
		return FALSE;
	const DrawableID id = drawable->getID();
	for (const Wreck& w : s_wrecks)
	{
		if (w.id != id)
			continue;
		if (w.goneFrame != 0 || (w.mul[0] > 0.996f && w.add[0] < 0.002f))
			return FALSE;
		for (int i = 0; i < 3; ++i)
		{
			mul[i] = w.mul[i];
			add[i] = w.add[i];
		}
		return TRUE;
	}
	return FALSE;
}

void W3DRemasterWrecks_Update()
{
	if (TheGameLogic == nullptr || TheGlobalData == nullptr || TheGameClient == nullptr || !W3DRemasterWrecks_On())
		return;
	if (TheGameLogic->isClearingGameData())
		return;
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (frame == s_scanFrame)
		return;	// once per logic frame is plenty (a paused game changes nothing)
	if (s_scanFrame != 0xFFFFFFFFu && frame < s_scanFrame)
		W3DRemasterWrecks_Reset();	// a new game / a loaded save: start again, no scorch marks
	s_scanFrame = frame;

	for (Wreck& w : s_wrecks)
		w.seen = false;

	// read-only scan of the client's drawables for wrecks (a flag test per drawable)
	for (Drawable* d = TheGameClient->firstDrawable(); d != nullptr; d = d->getNextDrawable())
	{
		if (!d->isKindOf(KINDOF_HULK))
			continue;
		const Object* obj = d->getObject();
		if (obj == nullptr)
			continue;
		Wreck* w = nullptr;
		for (Wreck& k : s_wrecks)
			if (k.id == d->getID() && k.goneFrame == 0)
				w = &k;
		if (w == nullptr)
		{
			if ((int)s_wrecks.size() >= MAX_WRECKS)
				continue;
			s_wrecks.push_back(Wreck());
			w = &s_wrecks.back();
			w->id = d->getID();
			w->firstFrame = frame;
			w->deathFrame = 0;
			w->goneFrame = 0;
			w->p = 0.0f;
			w->scorched = w->wet = w->canShow = w->fx = false;
			w->sparks = w->smoke = INVALID_PARTICLE_SYSTEM_ID;
			readTiming(obj, *w);
			readPlace(d, obj, *w);
			if (s_logged < 40 || s_logAll)
			{
				++s_logged;
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWrecks: f=%u wreck %s id %u at %.0f,%.0f footprint %.1f, the game keeps it about %u + %u frames",
					frame, obj->getTemplate() ? obj->getTemplate()->getName().str() : "?", (unsigned)w->id, w->pos.x, w->pos.y, w->radius,
					w->dieFrame > frame ? w->dieFrame - frame : w->aliveGuess, w->destructFrames);
			}
		}
		w->seen = true;
		// position: it can still slide / fall / sink (the game moves it; we follow)
		w->pos = *obj->getPosition();
		if ((frame & 7) == ((unsigned)w->id & 7))
			readPlace(d, obj, *w);
		w->canShow = !d->getFullyObscuredByShroud() && !d->isDrawableEffectivelyHidden();
		if (w->deathFrame == 0 && obj->isEffectivelyDead())
		{
			w->deathFrame = frame;
			if (s_logAll)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWrecks: f=%u wreck id %u starts to go (sinks in about %u frames, gone in about %u)", frame,
					(unsigned)w->id, w->sinkDelayFrames, w->destructFrames);
		}
		w->p = W3DRemasterWrecks_Progress(w->firstFrame, w->dieFrame, w->deathFrame, frame, w->destructFrames, w->aliveGuess);
		W3DRemasterWrecks_Light(w->p, kStrength, w->mul, w->add);
		// (d) the scorched patch goes under the hull when it starts to sink (hidden by the hull, so it never pops in)
		if (!w->scorched && w->deathFrame != 0 && frame >= w->deathFrame + w->sinkDelayFrames)
			leaveScorch(*w, frame, "sinking");
	}

	const UnsignedInt lingerFrames = (UnsignedInt)(LINGER_SECONDS * LOGICFRAMES_PER_SECOND);
	for (int i = (int)s_wrecks.size() - 1; i >= 0; --i)
	{
		Wreck& w = s_wrecks[i];
		if (!w.seen && w.goneFrame == 0)
		{
			// the game removed it
			w.goneFrame = frame;
			leaveScorch(w, frame, "gone");
			if (s_logAll)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterWrecks: f=%u wreck id %u gone after %u frames (burn-out reached %.2f)", frame, (unsigned)w.id,
					frame - w.firstFrame, w.p);
		}
		runFx(w, frame);
		if (w.goneFrame != 0 && (frame - w.goneFrame > lingerFrames || !w.fx))
		{
			endFx(w);
			s_wrecks.erase(s_wrecks.begin() + i);
		}
	}
}

void W3DRemasterWrecks_Reset()
{
	// particle systems: the particle manager resets itself with the map; just forget the ids
	s_wrecks.clear();
	s_fxCount = 0;
	s_scanFrame = 0xFFFFFFFFu;
}

Bool W3DRemasterWrecks_SelfTest(void (*print)(const char* line))
{
	bool all = true;
	char line[220];
	// progress follows the game's own clock: Crusader hulk = 45 frames alive + 240 to destruction
	const float p0 = W3DRemasterWrecks_Progress(1000, 1045, 0, 1000, 240, 45);
	const float pDie = W3DRemasterWrecks_Progress(1000, 1045, 1045, 1045, 240, 45);
	const float pEnd = W3DRemasterWrecks_Progress(1000, 1045, 1045, 1285, 240, 45);
	bool ok = p0 == 0.0f && pDie > 0.15f && pDie < 0.17f && pEnd == 1.0f;
	all = all && ok;
	snprintf(line, sizeof(line), "wrecks.progress: start %.2f death %.3f end %.2f %s", p0, pDie, pEnd, ok ? "PASS" : "FAIL");
	if (print)
		print(line);
	float mul[3], add[3];
	W3DRemasterWrecks_Light(1.0f, 1.0f, mul, add);
	ok = mul[0] < 0.45f && mul[0] > 0.3f && add[0] == 0.0f;
	all = all && ok;
	snprintf(line, sizeof(line), "wrecks.char: end light %.2f %.2f %.2f %s", mul[0], mul[1], mul[2], ok ? "PASS" : "FAIL");
	if (print)
		print(line);
	return all ? TRUE : FALSE;
}
