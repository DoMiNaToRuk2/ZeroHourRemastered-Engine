/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: W3DTankDraw.cpp //////////////////////////////////////////////////////////////////////////
// Draw turreted tanks
// Michael S. Booth, October 2001
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include <stdlib.h>
#include <math.h>

#include "Common/Thing.h"
#include "Common/ThingFactory.h"
#include "Common/GameAudio.h"
#include "Common/ThingTemplate.h"
#include "Common/FramePacer.h"
#include "Common/Xfer.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/ScriptEngine.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameClient/Drawable.h"
#include "GameClient/ParticleSys.h"
#include "W3DDevice/GameClient/W3DGameClient.h"
#include "W3DDevice/GameClient/Module/W3DTankDraw.h"
#include "WW3D2/matinfo.h"
#include "WW3D2/htree.h"
#include "WWMath/aabox.h"
#include "Common/GlobalData.h"
#include "GameLogic/Object.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DRemasterRoadWheels.h"
#include "Common/ArchiveFileSystem.h"
#include <vector>
#include "W3DDevice/GameClient/W3DRemasterRoadWheelsDraw.h"
#include "W3DDevice/GameClient/W3DRemasterTankDeaths.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)


class Matrix3D;

// TheSuperHackers @info Is enabled by default and therefore compatible with the Retail INI setups.
#define SHOW_DEFAULT_TANK_DEBRIS (1)

//-------------------------------------------------------------------------------------------------
W3DTankDrawModuleData::W3DTankDrawModuleData()
	: m_treadAnimationRate(0.0f)
	, m_treadPivotSpeedFraction(0.6f)
	, m_treadDriveSpeedFraction(0.3f)
{
	if constexpr (SHOW_DEFAULT_TANK_DEBRIS)
	{
		m_treadDebrisNameLeft = "TrackDebrisDirtLeft"; // TheSuperHackers @todo Remove data particle names from code
		m_treadDebrisNameRight = "TrackDebrisDirtRight";
	}
}

//-------------------------------------------------------------------------------------------------
W3DTankDrawModuleData::~W3DTankDrawModuleData()
{
}

//-------------------------------------------------------------------------------------------------
void W3DTankDrawModuleData::buildFieldParse(MultiIniFieldParse& p)
{
  W3DModelDrawModuleData::buildFieldParse(p);

	static const FieldParse dataFieldParse[] =
	{
		{ "TreadDebrisLeft", INI::parseAsciiString, nullptr, offsetof(W3DTankDrawModuleData, m_treadDebrisNameLeft) },
		{ "TreadDebrisRight", INI::parseAsciiString, nullptr, offsetof(W3DTankDrawModuleData, m_treadDebrisNameRight) },
		{ "TreadAnimationRate", INI::parseVelocityReal, nullptr, offsetof(W3DTankDrawModuleData, m_treadAnimationRate) },
		{ "TreadPivotSpeedFraction", INI::parseReal, nullptr, offsetof(W3DTankDrawModuleData, m_treadPivotSpeedFraction) },
		{ "TreadDriveSpeedFraction", INI::parseReal, nullptr, offsetof(W3DTankDrawModuleData, m_treadDriveSpeedFraction) },
		{ nullptr, nullptr, nullptr, 0 }
	};
  p.add(dataFieldParse);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTankDraw::W3DTankDraw( Thing *thing, const ModuleData* moduleData )
: W3DModelDraw( thing, moduleData )
, m_prevRenderObj(nullptr)
, m_treadSmoothFrame(~0u)
, m_treadSmoothValid(false)
{
	std::fill(m_treadDebrisIDs, m_treadDebrisIDs + ARRAY_SIZE(m_treadDebrisIDs), INVALID_PARTICLE_SYSTEM_ID);

	for (Int i=0; i<MAX_TREADS_PER_TANK; i++)
		m_treads[i].m_robj = nullptr;

	m_treadCount=0;
	//Assume all things face along x axis when created.
	m_lastDirection.x=1.0f;
	m_lastDirection.y=0.0f;
	m_lastDirection.z=0.0f;

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTankDraw::tossTreadEmitters()
{
	for (size_t i = 0; i < ARRAY_SIZE(m_treadDebrisIDs); ++i)
	{
		if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_treadDebrisIDs[i]))
		{
			particleSys->attachToObject(nullptr);
			particleSys->destroy();
		}
		m_treadDebrisIDs[i] = INVALID_PARTICLE_SYSTEM_ID;
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
static ParticleSystemID createParticleSystem( const AsciiString &name, const Drawable *drawable )
{
	const ParticleSystemTemplate *sysTemplate = TheParticleSystemManager->findTemplate(name);
	ParticleSystem *particleSys = TheParticleSystemManager->createParticleSystem( sysTemplate );
	if (!particleSys)
		return INVALID_PARTICLE_SYSTEM_ID;

	particleSys->attachToDrawable(drawable);
	// important: mark it as do-not-save, since we'll just re-create it when we reload.
	particleSys->setSaveable(FALSE);
	// they come into being stopped.
	particleSys->stop();

	return particleSys->getSystemID();
}

void W3DTankDraw::createTreadEmitters()
{
	if (getW3DTankDrawModuleData())
	{
		static_assert(ARRAY_SIZE(m_treadDebrisIDs) == 2, "m_treadDebrisIDs array size is expected to be 2");

		if (m_treadDebrisIDs[0] == INVALID_PARTICLE_SYSTEM_ID)
		{
			m_treadDebrisIDs[0] = createParticleSystem(getW3DTankDrawModuleData()->m_treadDebrisNameLeft, getDrawable());
		}
		if (m_treadDebrisIDs[1] == INVALID_PARTICLE_SYSTEM_ID)
		{
			m_treadDebrisIDs[1] = createParticleSystem(getW3DTankDrawModuleData()->m_treadDebrisNameRight, getDrawable());
		}
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTankDraw::~W3DTankDraw()
{
	// TheSuperHackers @fix Mauller 16/04/2025 Delete particle systems
	tossTreadEmitters();

	// 0 Hour Remastered tank deaths: the dying tank is going away (its FINAL moment): client-only effects (does nothing unless watched)
	W3DRemasterTankDeaths_DrawableGone(getDrawable(), getRenderObject());

	m_roadWheels.detach();

	for (Int i=0; i<MAX_TREADS_PER_TANK; i++)
		if (m_treads[i].m_robj)
			REF_PTR_RELEASE(m_treads[i].m_robj);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTankDraw::stopMoveDebris()
{
	for (size_t i = 0; i < ARRAY_SIZE(m_treadDebrisIDs); ++i)
	{
		if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_treadDebrisIDs[i]))
		{
			particleSys->stop();
		}
	}
}

//-------------------------------------------------------------------------------------------------
void W3DTankDraw::setHidden(Bool h)
{
	W3DModelDraw::setHidden(h);
	if (h)
	{
		stopMoveDebris();
	}
}

//-------------------------------------------------------------------------------------------------
void W3DTankDraw::setFullyObscuredByShroud(Bool fullyObscured)
{
	if (fullyObscured != getFullyObscuredByShroud())
	{
		if (fullyObscured)
			stopMoveDebris();
	}
	W3DModelDraw::setFullyObscuredByShroud(fullyObscured);
}

/**Update uv coordinates on each tread object to simulate movement*/
void W3DTankDraw::updateTreadPositions(Real uvDelta)
{
	Real offset_u;
	TreadObjectInfo *pTread=m_treads;

	for (Int i=0; i<m_treadCount; i++)
	{
		if (pTread->m_type == TREAD_LEFT)	//this tread needs to scroll forwards
			offset_u = pTread->m_materialSettings.customUVOffset.X + uvDelta;
		else
		if (pTread->m_type == TREAD_RIGHT)	//this tread needs to scroll backwards
			offset_u = pTread->m_materialSettings.customUVOffset.X - uvDelta;
		else
		{
			DEBUG_CRASH(("Unhandled case in W3DTankDraw::updateTreadPositions"));
			offset_u = 0.0f;
		}

		// ensure coordinates of offset are in [0, 1] range:
		offset_u = offset_u - WWMath::Floor(offset_u);
		pTread->m_materialSettings.customUVOffset.Set(offset_u,0);
		pTread++;
	}
}

/**Grab pointers to the sub-meshes for each tread*/
void W3DTankDraw::updateTreadObjects()
{
	RenderObjClass *robj=getRenderObject();

	//clear all previous tread pointers
	for (Int i=0; i<m_treadCount; i++)
		REF_PTR_RELEASE(m_treads[i].m_robj);
	m_treadCount = 0;

	//Make sure this object has defined a speed for tread scrolling.
	if (getW3DTankDrawModuleData() && getW3DTankDrawModuleData()->m_treadAnimationRate && robj)
	{
		for (Int i=0; i < robj->Get_Num_Sub_Objects() && m_treadCount < MAX_TREADS_PER_TANK; i++)
		{
			RenderObjClass *subObj=robj->Get_Sub_Object(i);
			const char *meshName;
			//Check if subobject name starts with "TREADS".
			if (subObj && subObj->Class_ID() == RenderObjClass::CLASSID_MESH && subObj->Get_Name()
				&& ( (meshName=strchr(subObj->Get_Name(),'.') ) != nullptr && *(meshName++))
				&&_strnicmp(meshName,"TREADS", 6) == 0)
			{	//check if sub-object has the correct material to do texture scrolling.
				MaterialInfoClass *mat=subObj->Get_Material_Info();
				if (mat)
				{	for (Int j=0; j<mat->Vertex_Material_Count(); j++)
					{
						VertexMaterialClass *vmaterial=mat->Peek_Vertex_Material(j);
						LinearOffsetTextureMapperClass *mapper=(LinearOffsetTextureMapperClass *)vmaterial->Peek_Mapper();
						if (mapper && mapper->Mapper_ID() == TextureMapperClass::MAPPER_ID_LINEAR_OFFSET)
						{	mapper->Set_UV_Offset_Delta(Vector2(0,0));	//disable automatic scrolling
							subObj->Add_Ref();	//increase reference since we're storing the pointer
							m_treads[m_treadCount].m_robj=subObj;
							m_treads[m_treadCount].m_type = TREAD_MIDDLE;	//default type
							subObj->Set_User_Data(&m_treads[m_treadCount].m_materialSettings);	//tell W3D about custom material settings
							m_treads[m_treadCount].m_materialSettings.customUVOffset=Vector2(0,0);
							switch (meshName[6])	//check next character after 'TREADS'
							{
								case 'L':
								case 'l':	m_treads[m_treadCount].m_type = TREAD_LEFT;
										break;
								case 'R':
								case 'r':	m_treads[m_treadCount].m_type = TREAD_RIGHT;
										break;
							}
							m_treadCount++;
						}
					}
					REF_PTR_RELEASE(mat);
				}
			}
			REF_PTR_RELEASE(subObj);
		}
	}

	m_prevRenderObj = robj;
	m_treadSmoothValid = false;
}

//-------------------------------------------------------------------------------------------------
/** Smooth treads: draw each tread's scroll between the previous and the current logic frame (the shorter way round). */
//-------------------------------------------------------------------------------------------------
void W3DTankDraw::applySmoothTreads()
{
	const Real t = TheFramePacer->getLogicFramePhase();
	for (Int i=0; i<m_treadCount; i++)
	{
		Real d = m_treadLogicU[i] - m_treadPrevU[i];
		d -= WWMath::Floor(d + 0.5f);
		Real u = m_treadPrevU[i] + d * t;
		u = u - WWMath::Floor(u);
		m_treads[i].m_materialSettings.customUVOffset.Set(u,0);
	}
}

//-------------------------------------------------------------------------------------------------
void W3DTankDraw::onRenderObjRecreated()
{
	updateTreadObjects();
}

//-------------------------------------------------------------------------------------------------
// 0 Hour Remastered: turning road wheels (draw-only, docs\plans\MODELS_AND_UPGRADES.md plan G)
//-------------------------------------------------------------------------------------------------

/// RemasterRoadWheels (Options.ini, default Off) / -remasterRoadWheels on|off.
static Bool remasterRoadWheelsOn()
{
	const AsciiString& sw = TheGlobalData->m_remasterRoadWheelsSwitch;
	if (sw.compareNoCase("on") == 0 || sw.compareNoCase("yes") == 0 || sw.compareNoCase("1") == 0)
		return TRUE;
	if (sw.compareNoCase("off") == 0 || sw.compareNoCase("no") == 0 || sw.compareNoCase("0") == 0)
		return FALSE;
	return TheGlobalData->m_remasterRoadWheels != 0;
}

/// One road-wheel row: tank model -> wheel model, bone, radius. Built once: first the rows the art carries itself (every
/// mounted art\w3d\zhr_rw*.w3d model names its tanks in extra pivots "T:<tank model>" and optionally its bone in "B:<bone>"),
/// then the built-in table s_remasterRoadWheels (W3DRemasterRoadWheels.h). The first row for a model wins.
struct RemasterRoadWheelRow
{
	AsciiString model;
	AsciiString addOn;
	AsciiString bone;
	Real radius;
	Bool missing;	///< art or bone not found: don't look again
	Bool logged;
};

static std::vector<RemasterRoadWheelRow>& remasterRoadWheelRows()
{
	static std::vector<RemasterRoadWheelRow> s_rows;
	static Bool s_built = FALSE;
	if (s_built)
		return s_rows;
	s_built = TRUE;

	FilenameList files;
	if (TheArchiveFileSystem != nullptr)
		TheArchiveFileSystem->getFileListInDirectory("art\\w3d\\", "art\\w3d\\", "zhr_rw*.w3d", files, FALSE);
	Int fromArt = 0;
	for (FilenameListIter it = files.begin(); it != files.end(); ++it)
	{
		// "art\\w3d\\zhr_rwcrus.w3d" -> "zhr_rwcrus"
		AsciiString name = *it;
		const char* slash = strrchr(name.str(), '\\');
		AsciiString base = slash ? AsciiString(slash + 1) : name;
		if (base.endsWithNoCase(".w3d"))
			base.truncateBy(4);
		RenderObjClass* r = W3DDisplay::m_assetManager->Create_Render_Obj(base.str());
		if (r == nullptr)
			continue;
		AsciiString bone;
		std::vector<AsciiString> models;
		for (Int b = 1; b < r->Get_Num_Bones(); ++b)
		{
			const char* bn = r->Get_Bone_Name(b);
			if (bn == nullptr || bn[0] == '\0' || bn[1] != ':')
				continue;
			if (bn[0] == 'T' || bn[0] == 't')
				models.push_back(AsciiString(bn + 2));
			else if (bn[0] == 'B' || bn[0] == 'b')
				bone = bn + 2;
		}
		for (size_t m = 0; m < models.size(); ++m)
		{
			RemasterRoadWheelRow row;
			row.model = models[m];
			row.addOn = r->Get_Name() ? AsciiString(r->Get_Name()) : base;
			row.bone = bone;
			row.radius = 0.0f;
			row.missing = FALSE;
			row.logged = FALSE;
			s_rows.push_back(row);
			++fromArt;
		}
		REF_PTR_RELEASE(r);
	}
	Int builtIn = 0;
	for (Int i = 0; i < s_remasterRoadWheelCount && s_remasterRoadWheels[i].model != nullptr; ++i, ++builtIn)
	{
		RemasterRoadWheelRow row;
		row.model = s_remasterRoadWheels[i].model;
		row.addOn = s_remasterRoadWheels[i].addOn;
		row.bone = s_remasterRoadWheels[i].bone;
		row.radius = s_remasterRoadWheels[i].radius;
		row.missing = FALSE;
		row.logged = FALSE;
		s_rows.push_back(row);
	}
#if defined(GENERALS_ONLINE)
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRoadWheels: table: %d rows from %d zhr_rw*.w3d models, %d built-in rows",
		fromArt, (Int)files.size(), builtIn);
#endif
	return s_rows;
}

void W3DRemasterRoadWheels::detach()
{
	if (m_Model != nullptr && m_Host != nullptr)
		m_Host->Remove_Sub_Object(m_Model);
	REF_PTR_RELEASE(m_Model);
	REF_PTR_RELEASE(m_Host);
	m_Count = 0;
	m_LastValid = false;
}

void W3DRemasterRoadWheels::update(RenderObjClass* robj, const Drawable* drawable, const Matrix3D* transformMtx)
{
	static Int s_on = -1;
	if (s_on < 0)
		s_on = remasterRoadWheelsOn() ? 1 : 0;
	if (!s_on)
		return;

	const Object* obj = drawable->getObject();
	if (robj == nullptr || (obj != nullptr && obj->isEffectivelyDead()))
	{
		// no model, or the unit died: the wheels go
		if (m_Host != nullptr)
			detach();
		return;
	}

	// a new render object (another condition state's model, damage, save load): look it up once
	if (robj != m_Host)
	{
		// the wheel angles of the model we had, so the same wheels on the next model (e.g. the damaged hull) go on turning
		// from where they were instead of jumping back
		const char* prevAddOn = m_AddOn;
		const Int prevCount = m_Count;
		Real prevAngle[MAX_REMASTER_ROAD_WHEELS];
		for (Int i = 0; i < prevCount; ++i)
			prevAngle[i] = m_Angle[i];
		detach();
		m_AddOn = nullptr;
		m_Host = robj;
		robj->Add_Ref();	// so the pointer stays valid for the compare and the detach

		const char* name = robj->Get_Name();
		std::vector<RemasterRoadWheelRow>& rows = remasterRoadWheelRows();
		RemasterRoadWheelRow* found = nullptr;
		for (size_t i = 0; name != nullptr && i < rows.size(); ++i)
		{
			if (rows[i].model.compareNoCase(name) == 0)
			{
				found = &rows[i];
				break;
			}
		}
		if (found != nullptr && !found->missing)
		{
			RemasterRoadWheelRow& e = *found;
			Int bone = 0;
			if (e.bone.isNotEmpty())
				bone = robj->Get_Bone_Index(e.bone.str());
			const Real scale = drawable->getScale();
			RenderObjClass* wheels = (bone > 0 || e.bone.isEmpty())
				? W3DDisplay::m_assetManager->Create_Render_Obj(e.addOn.str(), scale, 0) : nullptr;
			const HTreeClass* tree = wheels ? wheels->Get_HTree() : nullptr;
			if (wheels == nullptr || tree == nullptr)
			{
				e.missing = TRUE;
#if defined(GENERALS_ONLINE)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRoadWheels: %s for %s not used (%s)", e.addOn.str(), e.model.str(),
					wheels == nullptr ? (bone > 0 || e.bone.isEmpty() ?"model not found in GameData\\RemasterModels" : "no such bone") : "not a hierarchy model");
#endif
				REF_PTR_RELEASE(wheels);
			}
			else
			{
				const Matrix3D identity(1);
				for (Int b = 1; b < wheels->Get_Num_Bones() && m_Count < MAX_REMASTER_ROAD_WHEELS; ++b)
				{
					if (remasterRoadWheelSide(wheels->Get_Bone_Name(b)) == 0)
						continue;
					Matrix3D pivot;
					tree->Simple_Evaluate_Pivot(b, identity, &pivot);
					Real radius = e.radius * scale;
					if (radius <= 0.0f && wheels->Get_Num_Sub_Objects_On_Bone(b) > 0)
					{
						// the wheel mesh's own size: half its height
						RenderObjClass* mesh = wheels->Get_Sub_Object_On_Bone(0, b);
						if (mesh != nullptr)
						{
							AABoxClass box;
							mesh->Get_Obj_Space_Bounding_Box(box);
							radius = box.Extent.Z;
							REF_PTR_RELEASE(mesh);
						}
					}
					if (radius <= 0.01f)
						continue;
					const Real angle = (prevAddOn != nullptr && e.addOn.compareNoCase(prevAddOn) == 0 && m_Count < prevCount) ? prevAngle[m_Count] : 0.0f;
					Matrix3D spin(1);
					spin.Rotate_Y(angle);
					wheels->Capture_Bone(b);
					wheels->Control_Bone(b, spin);
					m_Bone[m_Count] = b;
					m_Y[m_Count] = pivot.Get_Translation().Y;
					m_Radius[m_Count] = radius;
					m_Angle[m_Count] = angle;
					++m_Count;
				}
				wheels->Set_Collision_Type(0);	// never clickable
				robj->Add_Sub_Object_To_Bone(wheels, bone);
				m_Model = wheels;	// our own reference, released in remasterRoadWheelsDetach
				m_AddOn = e.addOn.str();	// the row's string (the row table lives for the whole run)
#if defined(GENERALS_ONLINE)
				if (!e.logged)
				{
					e.logged = TRUE;
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRoadWheels: %s attached to %s bone %s, %d turning wheels",
						e.addOn.str(), e.model.str(), e.bone.isNotEmpty() ? e.bone.str() : "(root)", m_Count);
				}
#endif
			}
		}
	}
	if (m_Model == nullptr || m_Count == 0 || transformMtx == nullptr)
		return;

	// how far the DRAWN tank moved and turned since the last draw (so smooth motion gives smooth wheels for free)
	const Vector3 pos = transformMtx->Get_Translation();
	const Vector3 xv = transformMtx->Get_X_Vector();
	const Real len = sqrtf(xv.X * xv.X + xv.Y * xv.Y);
	if (len < 0.0001f)
	{
		m_LastValid = false;
		return;
	}
	const Real fx = xv.X / len;
	const Real fy = xv.Y / len;
	const Real yaw = atan2f(fy, fx);
	if (m_LastValid)
	{
		const Real dx = pos.X - m_LastX;
		const Real dy = pos.Y - m_LastY;
		Real dyaw = yaw - m_LastYaw;
		if (dyaw > PI)
			dyaw -= 2.0f * PI;
		else if (dyaw < -PI)
			dyaw += 2.0f * PI;
		// a jump (teleport, first draw after being off screen) does not spin the wheels
		if (dx * dx + dy * dy < 400.0f && fabs(dyaw) < 0.5f && (dx != 0.0f || dy != 0.0f || dyaw != 0.0f))
		{
			const Real forward = dx * fx + dy * fy;
			for (Int i = 0; i < m_Count; ++i)
			{
				Real a = m_Angle[i] + remasterRoadWheelRoll(forward, dyaw, m_Y[i], m_Radius[i]);
				a -= 2.0f * PI * WWMath::Floor(a / (2.0f * PI));
				m_Angle[i] = a;
				Matrix3D spin(1);
				spin.Rotate_Y(a);
				m_Model->Control_Bone(m_Bone[i], spin);
			}
#if defined(GENERALS_ONLINE)
			// one release-log line once wheels have really turned (the in-game proof for the smoke test)
			static Real s_turned = 0.0f;
			static Bool s_loggedTurn = FALSE;
			if (!s_loggedTurn)
			{
				s_turned += fabs(remasterRoadWheelRoll(forward, dyaw, m_Y[0], m_Radius[0]));
				if (s_turned > 60.0f)
				{
					s_loggedTurn = TRUE;
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRoadWheels: wheels are turning (%s, 60 radians so far)",
						m_Model->Get_Name() ? m_Model->Get_Name() : "?");
				}
			}
#endif
		}
	}
	m_LastX = pos.X;
	m_LastY = pos.Y;
	m_LastYaw = yaw;
	m_LastValid = true;
}

//-------------------------------------------------------------------------------------------------
/** Map behavior states into W3D animations. */
//-------------------------------------------------------------------------------------------------
void W3DTankDraw::doDrawModule(const Matrix3D* transformMtx)
{
	W3DModelDraw::doDrawModule(transformMtx);

	// 0 Hour Remastered road wheels: every drawn frame, from the drawn matrix (before the WW-sync early return below)
	m_roadWheels.update(getRenderObject(), getDrawable(), transformMtx);

	// 0 Hour Remastered tank deaths: remember dying tanks that are drawn (read-only look at the object)
	// (only when the local player can see it: not hidden, not under the shroud)
	if (getRenderObject() != nullptr && !getFullyObscuredByShroud() && !getDrawable()->isDrawableEffectivelyHidden() && W3DRemasterTankDeaths_On())
	{
		const Object* deadObj = getDrawable()->getObject();
		if (deadObj != nullptr && deadObj->isEffectivelyDead())
		{
			Int turretBone = 0;
			if (const ModelConditionInfo* state = getCurState())
				turretBone = state->m_turrets[0].m_turretAngleBone;
			if (turretBone <= 0)
				turretBone = getRenderObject()->Get_Bone_Index("TURRET");
			W3DRemasterTankDeaths_Watch(getDrawable(), getRenderObject(), turretBone);
		}
	}

	// 0 Hour Remastered smooth treads: between logic frames, draw the scroll between the last two logic frames.
	const Bool smoothTreads = RemasterSmoothWheelsActive();

	// TheSuperHackers @tweak Update the draw on every WW Sync only.
	// All calculations are originally catered to a 30 fps logic step.
	if (WW3D::Get_Sync_Frame_Time() == 0)
	{
		if (smoothTreads && m_treadSmoothValid && getRenderObject() != nullptr && getRenderObject() == m_prevRenderObj)
			applySmoothTreads();
		return;
	}

	const Real DEBRIS_THRESHOLD = 0.00001f;

	if (getRenderObject()==nullptr) return;
	if (getRenderObject() != m_prevRenderObj) {
		updateTreadObjects();
	}

	// get object from logic
	Object *obj = getDrawable()->getObject();
	if (obj == nullptr)
		return;

	// get object physics state
	PhysicsBehavior *physics = obj->getPhysics();
	if (physics == nullptr)
		return;

	const Coord3D *vel = physics->getVelocity();

	// if tank is moving, kick up dust and debris
	Real velMag = vel->x*vel->x + vel->y*vel->y;		// only care about moving on the ground

	const Bool doStartMoveDebris = velMag > DEBRIS_THRESHOLD && !getDrawable()->isDrawableEffectivelyHidden() && !getFullyObscuredByShroud();

	// kick debris higher the faster we move
	Coord3D velMult;
	velMag = (Real)sqrt( velMag );

	velMult.x = 0.5f * velMag + 0.1f;
	if (velMult.x > 1.0f)
		velMult.x = 1.0f;

	velMult.y = velMult.x;

	velMult.z = velMag + 0.1f;
	if (velMult.z > 1.0f)
		velMult.z = 1.0f;

	// TheSuperHackers @bugfix stephanmeesters 18/04/2026 Delay emitter creation until draw, to ensure that the particle
	// systems are not created before ParticleManager has xfer-loaded.
	createTreadEmitters();

	for (size_t i = 0; i < ARRAY_SIZE(m_treadDebrisIDs); ++i)
	{
		if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_treadDebrisIDs[i]))
		{
			if (doStartMoveDebris)
				particleSys->start();
			else
				particleSys->stop();

			particleSys->setVelocityMultiplier( &velMult );
			particleSys->setBurstCountMultiplier( velMult.z );
		}
	}

	// 0 Hour Remastered smooth treads: continue from the logic frame's scroll, not from the drawn (blended) one.
	if (smoothTreads && m_treadSmoothValid)
	{
		for (Int i=0; i<m_treadCount; i++)
			m_treads[i].m_materialSettings.customUVOffset.Set(m_treadLogicU[i],0);
	}

	//Update movement of treads
	if (m_treadCount)
	{
		PhysicsTurningType turn=physics->getTurning();
		Real offset_u;
		Real treadScrollSpeed=getW3DTankDrawModuleData()->m_treadAnimationRate;
		TreadObjectInfo *pTread=m_treads;
		Real maxSpeed=obj->getAIUpdateInterface()->getCurLocomotorSpeed();

		//For optimization sake, we only do complex tread scrolling when tank
		//is mostly stationary and turning
		if (turn != TURN_NONE && physics->getVelocityMagnitude()/maxSpeed < getW3DTankDrawModuleData()->m_treadPivotSpeedFraction)
		{
				//Check if we have turned enough since last draw to require animation
				Coord3D dir;
				obj->getUnitDirectionVector2D(dir);
				Real angleToGoal = dir.x * m_lastDirection.x + dir.y * m_lastDirection.y;

				if (fabs(1.0f-angleToGoal) > 0.00001f)	//check if difference in angle cosines is greater than some cutoff.
				{
					if (turn == TURN_NEGATIVE)	//turning right
						updateTreadPositions(-treadScrollSpeed);
					else	//turning left
						updateTreadPositions(treadScrollSpeed);
				}
				m_lastDirection=dir;	//update for next frame
		}
		else
		if (physics->isMotive() && physics->getVelocityMagnitude()/maxSpeed >= getW3DTankDrawModuleData()->m_treadDriveSpeedFraction)
		{	//do simple scrolling based only on speed when tank is moving straight at high speed.
			//we stop scrolling when tank slows down to reduce the appearance of sliding
			//tread scrolling speed was not directly tied into tank velocity because it looked odd
			//under certain situations when tank moved sideways.
			for (Int i=0; i<m_treadCount; i++)
			{
				offset_u = pTread->m_materialSettings.customUVOffset.X - treadScrollSpeed;
				// ensure coordinates of offset are in [0, 1] range:
				offset_u = offset_u - WWMath::Floor(offset_u);
				pTread->m_materialSettings.customUVOffset.Set(offset_u,0);
				pTread++;
			}
		}
	}
	// 0 Hour Remastered smooth treads: remember this logic frame's scroll and draw the blend.
	if (smoothTreads && m_treadCount)
	{
		const UnsignedInt logicFrame = TheGameLogic->getFrame();
		const Bool hadPrevious = m_treadSmoothValid && (m_treadSmoothFrame + 1u == logicFrame);
		for (Int i=0; i<m_treadCount; i++)
		{
			const Real u = m_treads[i].m_materialSettings.customUVOffset.X;
			m_treadPrevU[i] = hadPrevious ? m_treadLogicU[i] : u;
			m_treadLogicU[i] = u;
		}
		m_treadSmoothFrame = logicFrame;
		m_treadSmoothValid = true;
		applySmoothTreads();
	}
}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void W3DTankDraw::crc( Xfer *xfer )
{

	// extend base class
	W3DModelDraw::crc( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void W3DTankDraw::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 1;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	// extend base class
	W3DModelDraw::xfer( xfer );

	// John A and Mark W say there is no data to save here

}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void W3DTankDraw::loadPostProcess()
{

	// extend base class
	W3DModelDraw::loadPostProcess();

}
