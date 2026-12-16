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

// FILE: W3DTruckDraw.cpp
// Draw Trucks.  Actually, this draws rocket buggies.
// Author: John Ahlquist, March 2002

#include <stdlib.h>
#include <math.h>

#include "Common/Thing.h"
#include "Common/ThingFactory.h"
#include "Common/GameAudio.h"
#include "Common/GlobalData.h"
#include "Common/FramePacer.h"
#include "Common/ThingTemplate.h"
#include "Common/Xfer.h"
#include "GameClient/Drawable.h"
#include "GameClient/ParticleSys.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/GameLogic.h"		// for logic frame count
#include "GameLogic/PartitionManager.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/ScriptEngine.h"
#include "W3DDevice/GameClient/W3DGameClient.h"
#include "W3DDevice/GameClient/Module/W3DTruckDraw.h"
#include "W3DDevice/GameClient/W3DRemasterTankDeaths.h"
#include "GameLogic/Object.h"


//-------------------------------------------------------------------------------------------------
W3DTruckDrawModuleData::W3DTruckDrawModuleData()
{
}

//-------------------------------------------------------------------------------------------------
W3DTruckDrawModuleData::~W3DTruckDrawModuleData()
{
}

//-------------------------------------------------------------------------------------------------
void W3DTruckDrawModuleData::buildFieldParse(MultiIniFieldParse& p)
{
  W3DModelDrawModuleData::buildFieldParse(p);

	static const FieldParse dataFieldParse[] =
	{
		{ "Dust", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_dustEffectName) },
		{ "DirtSpray", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_dirtEffectName) },
		{ "PowerslideSpray", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_powerslideEffectName) },

		{ "LeftFrontTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_frontLeftTireBoneName) },
		{ "RightFrontTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_frontRightTireBoneName) },
		{ "LeftRearTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_rearLeftTireBoneName) },
		{ "RightRearTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_rearRightTireBoneName) },
		{ "MidLeftFrontTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_midFrontLeftTireBoneName) },
		{ "MidRightFrontTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_midFrontRightTireBoneName) },
		{ "MidLeftRearTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_midRearLeftTireBoneName) },
		{ "MidRightRearTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_midRearRightTireBoneName) },
		{ "MidLeftMidTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_midMidLeftTireBoneName) },
		{ "MidRightMidTireBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_midMidRightTireBoneName) },

		{ "TireRotationMultiplier", INI::parseReal, nullptr, offsetof(W3DTruckDrawModuleData, m_rotationSpeedMultiplier) },
		{ "PowerslideRotationAddition", INI::parseReal, nullptr, offsetof(W3DTruckDrawModuleData, m_powerslideRotationAddition) },
		{ "CabBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_cabBoneName) },
		{ "TrailerBone", INI::parseAsciiString, nullptr, offsetof(W3DTruckDrawModuleData, m_trailerBoneName) },
		{ "CabRotationMultiplier", INI::parseReal, nullptr, offsetof(W3DTruckDrawModuleData, m_cabRotationFactor) },
		{ "TrailerRotationMultiplier", INI::parseReal, nullptr, offsetof(W3DTruckDrawModuleData, m_trailerRotationFactor) },
		{ "RotationDamping", INI::parseReal, nullptr, offsetof(W3DTruckDrawModuleData, m_rotationDampingFactor) },

		{ nullptr, nullptr, nullptr, 0 }
	};
  p.add(dataFieldParse);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTruckDraw::W3DTruckDraw( Thing *thing, const ModuleData* moduleData ) : W3DModelDraw( thing, moduleData ),
m_effectsInitialized(false), m_wasAirborne(false), m_isPowersliding(false),
m_frontWheelRotation(0), m_rearWheelRotation(0), m_midFrontWheelRotation(0), m_midRearWheelRotation(0),
m_frontRightTireBone(0), m_frontLeftTireBone(0), m_rearLeftTireBone(0),m_rearRightTireBone(0),
m_midFrontRightTireBone(0), m_midFrontLeftTireBone(0), m_midRearLeftTireBone(0),m_midRearRightTireBone(0),
m_midMidRightTireBone(0), m_midMidLeftTireBone(0), m_prevRenderObj(nullptr),
m_smoothLogicFrame(~0u), m_smoothValid(false)
{
	std::fill(m_truckEffectIDs, m_truckEffectIDs + ARRAY_SIZE(m_truckEffectIDs), INVALID_PARTICLE_SYSTEM_ID);

	const AudioEventRTS * event;
	event = thing->getTemplate()->getPerUnitSound("TruckLandingSound");
	if (event) {
		m_landingSound = *event;
	}
	event = thing->getTemplate()->getPerUnitSound("TruckPowerslideSound");
	if (event) {
		m_powerslideSound = *event;
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTruckDraw::~W3DTruckDraw()
{
	tossWheelEmitters();

	// 0 Hour Remastered tank deaths: the dying wheeled vehicle is going away (its FINAL moment): smaller client-only
	// effects (only if watched)
	W3DRemasterTankDeaths_DrawableGone(getDrawable(), getRenderObject(), TRUE);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::tossWheelEmitters()
{
	for (size_t i = 0; i < ARRAY_SIZE(m_truckEffectIDs); ++i)
	{
		if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_truckEffectIDs[i]))
		{
			particleSys->attachToObject(nullptr);
			particleSys->destroy();
		}
		m_truckEffectIDs[i] = INVALID_PARTICLE_SYSTEM_ID;
	}
}

//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::setFullyObscuredByShroud(Bool fullyObscured)
{
	if (fullyObscured != getFullyObscuredByShroud())
	{
		if (fullyObscured)
			tossWheelEmitters();
		else
			createWheelEmitters();
	}
	W3DModelDraw::setFullyObscuredByShroud(fullyObscured);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::createWheelEmitters()
{
	if (getDrawable()->isDrawableEffectivelyHidden())
		return;
	if (getW3DTruckDrawModuleData())
	{
		const AsciiString *effectNames[3];
		static_assert(ARRAY_SIZE(effectNames) == ARRAY_SIZE(m_truckEffectIDs), "Array size must match");
		effectNames[0] = &getW3DTruckDrawModuleData()->m_dustEffectName;
		effectNames[1] = &getW3DTruckDrawModuleData()->m_dirtEffectName;
		effectNames[2] = &getW3DTruckDrawModuleData()->m_powerslideEffectName;

		for (size_t i = 0; i < ARRAY_SIZE(m_truckEffectIDs); ++i)
		{
			if (m_truckEffectIDs[i] == INVALID_PARTICLE_SYSTEM_ID)
			{
				const ParticleSystemTemplate *sysTemplate = TheParticleSystemManager->findTemplate(*effectNames[i]);
				ParticleSystem *particleSys = TheParticleSystemManager->createParticleSystem( sysTemplate );
				if (particleSys)
				{
					particleSys->attachToObject(getDrawable()->getObject());
					// important: mark it as do-not-save, since we'll just re-create it when we reload.
					particleSys->setSaveable(FALSE);
					m_truckEffectIDs[i] = particleSys->getSystemID();
				}
				else
				{
					if (!effectNames[i]->isEmpty()) {
						DEBUG_LOG(("*** ERROR - Missing particle system '%s' in thing '%s'",
							effectNames[i]->str(), getDrawable()->getObject()->getTemplate()->getName().str()));
					}
				}
			}
		}
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::enableWheelEmitters( Bool enable )
{
	// don't check... if we are hidden the first time thru, then we'll never create the emitters.
	// eg, if we are loading a game and the unit is in a tunnel, he'll never get emitteres even when he exits.
	//if (!m_effectsInitialized)
	{
		createWheelEmitters();
		m_effectsInitialized=true;
	}

	if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_truckEffectIDs[DustEffect]))
	{
		if (enable)
			particleSys->start();
		else
			particleSys->stop();
	}

	if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_truckEffectIDs[DirtEffect]))
	{
		if (enable)
			particleSys->start();
		else
			particleSys->stop();
	}

	if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_truckEffectIDs[PowerslideEffect]))
	{
		if (!enable)
			particleSys->stop();
	}
}
//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::updateBones()
{
	if( getW3DTruckDrawModuleData() )
	{
		//Front tires
		if( !getW3DTruckDrawModuleData()->m_frontLeftTireBoneName.isEmpty() )
		{
			m_frontLeftTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_frontLeftTireBoneName.str());
			DEBUG_ASSERTCRASH(m_frontLeftTireBone, ("Missing front-left tire bone %s in model %s", getW3DTruckDrawModuleData()->m_frontLeftTireBoneName.str(), getRenderObject()->Get_Name()));
		}

		if( !getW3DTruckDrawModuleData()->m_frontRightTireBoneName.isEmpty() )
		{
			m_frontRightTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_frontRightTireBoneName.str());
			DEBUG_ASSERTCRASH(m_frontRightTireBone, ("Missing front-right tire bone %s in model %s", getW3DTruckDrawModuleData()->m_frontRightTireBoneName.str(), getRenderObject()->Get_Name()));
		}

		//Rear tires
		if( !getW3DTruckDrawModuleData()->m_rearLeftTireBoneName.isEmpty() )
		{
			m_rearLeftTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_rearLeftTireBoneName.str());
			DEBUG_ASSERTCRASH(m_rearLeftTireBone, ("Missing rear-left tire bone %s in model %s", getW3DTruckDrawModuleData()->m_rearLeftTireBoneName.str(), getRenderObject()->Get_Name()));
		}

		if( !getW3DTruckDrawModuleData()->m_rearRightTireBoneName.isEmpty() )
		{
			m_rearRightTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_rearRightTireBoneName.str());
			DEBUG_ASSERTCRASH(m_rearRightTireBone, ("Missing rear-left tire bone %s in model %s", getW3DTruckDrawModuleData()->m_rearRightTireBoneName.str(), getRenderObject()->Get_Name()));
		}

		//midFront tires
		if( !getW3DTruckDrawModuleData()->m_midFrontLeftTireBoneName.isEmpty() )
		{
			m_midFrontLeftTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_midFrontLeftTireBoneName.str());
			DEBUG_ASSERTCRASH(m_midFrontLeftTireBone, ("Missing mid-front-left tire bone %s in model %s", getW3DTruckDrawModuleData()->m_midFrontLeftTireBoneName.str(), getRenderObject()->Get_Name()));

			m_midFrontRightTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_midFrontRightTireBoneName.str());
			DEBUG_ASSERTCRASH(m_midFrontRightTireBone, ("Missing mid-front-right tire bone %s in model %s", getW3DTruckDrawModuleData()->m_midFrontRightTireBoneName.str(), getRenderObject()->Get_Name()));

			if (!m_midFrontRightTireBone )
			{
				m_midFrontLeftTireBone = 0;
			}
		}

		//midRear tires
		if( !getW3DTruckDrawModuleData()->m_midRearLeftTireBoneName.isEmpty() )
		{
			m_midRearLeftTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_midRearLeftTireBoneName.str());
			DEBUG_ASSERTCRASH(m_midRearLeftTireBone, ("Missing mid-rear-left tire bone %s in model %s", getW3DTruckDrawModuleData()->m_midRearLeftTireBoneName.str(), getRenderObject()->Get_Name()));

			m_midRearRightTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_midRearRightTireBoneName.str());
			DEBUG_ASSERTCRASH(m_midRearRightTireBone, ("Missing mid-rear-right tire bone %s in model %s", getW3DTruckDrawModuleData()->m_midRearRightTireBoneName.str(), getRenderObject()->Get_Name()));

			if (!m_midRearRightTireBone)
			{
				m_midRearLeftTireBone = 0;
			}
		}

		//midMid tires
		if( !getW3DTruckDrawModuleData()->m_midMidLeftTireBoneName.isEmpty() )
		{
			m_midMidLeftTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_midMidLeftTireBoneName.str());
			DEBUG_ASSERTCRASH(m_midMidLeftTireBone, ("Missing mid-mid-left tire bone %s in model %s", getW3DTruckDrawModuleData()->m_midMidLeftTireBoneName.str(), getRenderObject()->Get_Name()));

			m_midMidRightTireBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_midMidRightTireBoneName.str());
			DEBUG_ASSERTCRASH(m_midMidRightTireBone, ("Missing mid-mid-right tire bone %s in model %s", getW3DTruckDrawModuleData()->m_midMidRightTireBoneName.str(), getRenderObject()->Get_Name()));

			if (!m_midMidRightTireBone)
			{
				m_midMidLeftTireBone = 0;
			}
		}

		//Cab
		if( !getW3DTruckDrawModuleData()->m_cabBoneName.isEmpty() )
		{
			m_cabBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_cabBoneName.str());
			DEBUG_ASSERTCRASH(m_cabBone, ("Missing cab bone %s in model %s", getW3DTruckDrawModuleData()->m_cabBoneName.str(), getRenderObject()->Get_Name()));
			m_trailerBone = getRenderObject()->Get_Bone_Index(getW3DTruckDrawModuleData()->m_trailerBoneName.str());
		}
	}

	m_prevRenderObj = getRenderObject();
	m_prevNumBones = m_prevRenderObj->Get_Num_Bones();
}

//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::setHidden(Bool h)
{
	W3DModelDraw::setHidden(h);
	if (h)
	{
		enableWheelEmitters(false);
	}
}

//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::onRenderObjRecreated()
{
	//DEBUG_LOG(("Old obj %x, newObj %x, new bones %d, old bones %d",
	//	m_prevRenderObj, getRenderObject(), getRenderObject()->Get_Num_Bones(),
	//	m_prevNumBones));
	m_prevRenderObj = nullptr;
	m_frontLeftTireBone = 0;
	m_frontRightTireBone = 0;
	m_rearLeftTireBone = 0;
	m_rearRightTireBone = 0;
	m_midFrontLeftTireBone = 0;
	m_midFrontRightTireBone = 0;
	m_midRearLeftTireBone = 0;
	m_midRearRightTireBone = 0;
	m_midMidLeftTireBone = 0;
	m_midMidRightTireBone = 0;
	m_smoothValid = false;
	updateBones();
}

//-------------------------------------------------------------------------------------------------
/** Set the wheel, cab and trailer bones from one pose (the same bones and order as the GO code). */
//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::applyBonePose(const TruckBonePose& pose)
{
	RenderObjClass* robj = getRenderObject();
	const TWheelInfo* wheelInfo = pose.m_hasWheel ? &pose.m_wheel : nullptr;

	if (m_cabBone && wheelInfo)
	{
		Matrix3D cabXfrm(1);
		cabXfrm.Make_Identity();
		cabXfrm.Rotate_Z(pose.m_cab);
		robj->Capture_Bone( m_cabBone );
		robj->Control_Bone( m_cabBone, cabXfrm );
		if (m_trailerBone && wheelInfo)
		{
			cabXfrm.Make_Identity();
			cabXfrm.Rotate_Z(pose.m_trailer);
			robj->Capture_Bone( m_trailerBone );
			robj->Control_Bone( m_trailerBone, cabXfrm );
		}
	}

	if (m_frontLeftTireBone || m_rearLeftTireBone)
	{
		Matrix3D wheelXfrm(1);

		if (m_frontLeftTireBone && wheelInfo)
		{
			wheelXfrm.Make_Identity();
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_frontLeftHeightOffset);
			wheelXfrm.Rotate_Z(wheelInfo->m_wheelAngle);
			wheelXfrm.Rotate_Y(pose.m_front);
			robj->Capture_Bone( m_frontLeftTireBone );
			robj->Control_Bone( m_frontLeftTireBone, wheelXfrm );

			wheelXfrm.Make_Identity();
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_frontRightHeightOffset);
			wheelXfrm.Rotate_Z(wheelInfo->m_wheelAngle);
			wheelXfrm.Rotate_Y(pose.m_front);
			robj->Capture_Bone( m_frontRightTireBone );
			robj->Control_Bone( m_frontRightTireBone, wheelXfrm );
		}
		if (m_rearLeftTireBone && wheelInfo)
		{
			wheelXfrm.Make_Identity();
			wheelXfrm.Rotate_Y(pose.m_rear);
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_rearLeftHeightOffset);
			robj->Capture_Bone( m_rearLeftTireBone );
			robj->Control_Bone( m_rearLeftTireBone, wheelXfrm );

			wheelXfrm.Make_Identity();
			wheelXfrm.Rotate_Y(pose.m_rear);
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_rearRightHeightOffset);

			//@todo TROUBLE HERE, THE BONE INDICES DO NOT MATCH THE RENDEROBJECTS BONES, SOMETIMES

			robj->Capture_Bone( m_rearRightTireBone );
			robj->Control_Bone( m_rearRightTireBone, wheelXfrm );
		}
		if (m_midFrontLeftTireBone && wheelInfo)
		{
			wheelXfrm.Make_Identity();
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_frontLeftHeightOffset);
			wheelXfrm.Rotate_Z(wheelInfo->m_wheelAngle);
			wheelXfrm.Rotate_Y(pose.m_midFront);
			robj->Capture_Bone( m_midFrontLeftTireBone );
			robj->Control_Bone( m_midFrontLeftTireBone, wheelXfrm );

			wheelXfrm.Make_Identity();
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_frontRightHeightOffset);
			wheelXfrm.Rotate_Z(wheelInfo->m_wheelAngle);
			wheelXfrm.Rotate_Y(pose.m_midFront);
			robj->Capture_Bone( m_midFrontRightTireBone );
			robj->Control_Bone( m_midFrontRightTireBone, wheelXfrm );
		}
		if (m_midRearLeftTireBone && wheelInfo)
		{
			wheelXfrm.Make_Identity();
			wheelXfrm.Rotate_Y(pose.m_midRear);
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_rearLeftHeightOffset);
			robj->Capture_Bone( m_midRearLeftTireBone );
			robj->Control_Bone( m_midRearLeftTireBone, wheelXfrm );

			wheelXfrm.Make_Identity();
			wheelXfrm.Rotate_Y(pose.m_midRear);
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_rearRightHeightOffset);
			robj->Capture_Bone( m_midRearRightTireBone );
			robj->Control_Bone( m_midRearRightTireBone, wheelXfrm );
		}
		if (m_midMidLeftTireBone && wheelInfo)
		{
			wheelXfrm.Make_Identity();
			wheelXfrm.Rotate_Y(pose.m_midRear);
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_rearLeftHeightOffset);
			robj->Capture_Bone( m_midMidLeftTireBone );
			robj->Control_Bone( m_midMidLeftTireBone, wheelXfrm );

			wheelXfrm.Make_Identity();
			wheelXfrm.Rotate_Y(pose.m_midRear);
			wheelXfrm.Adjust_Z_Translation(wheelInfo->m_rearRightHeightOffset);
			robj->Capture_Bone( m_midMidRightTireBone );
			robj->Control_Bone( m_midMidRightTireBone, wheelXfrm );
		}
	}
}

//-------------------------------------------------------------------------------------------------
/** Smooth wheels: draw the pose between the previous and the current logic frame. */
//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::applySmoothBonePose()
{
	const Real t = TheFramePacer->getLogicFramePhase();
	const TruckBonePose& a = m_smoothPrev;
	const TruckBonePose& b = m_smoothCur;
	TruckBonePose pose = b;
	pose.m_front = remasterLerp(a.m_front, b.m_front, t);
	pose.m_rear = remasterLerp(a.m_rear, b.m_rear, t);
	pose.m_midFront = remasterLerp(a.m_midFront, b.m_midFront, t);
	pose.m_midRear = remasterLerp(a.m_midRear, b.m_midRear, t);
	pose.m_cab = remasterLerp(a.m_cab, b.m_cab, t);
	pose.m_trailer = remasterLerp(a.m_trailer, b.m_trailer, t);
	if (a.m_hasWheel && b.m_hasWheel)
	{
		pose.m_wheel.m_frontLeftHeightOffset = remasterLerp(a.m_wheel.m_frontLeftHeightOffset, b.m_wheel.m_frontLeftHeightOffset, t);
		pose.m_wheel.m_frontRightHeightOffset = remasterLerp(a.m_wheel.m_frontRightHeightOffset, b.m_wheel.m_frontRightHeightOffset, t);
		pose.m_wheel.m_rearLeftHeightOffset = remasterLerp(a.m_wheel.m_rearLeftHeightOffset, b.m_wheel.m_rearLeftHeightOffset, t);
		pose.m_wheel.m_rearRightHeightOffset = remasterLerp(a.m_wheel.m_rearRightHeightOffset, b.m_wheel.m_rearRightHeightOffset, t);
		pose.m_wheel.m_wheelAngle = remasterLerp(a.m_wheel.m_wheelAngle, b.m_wheel.m_wheelAngle, t);
	}
	applyBonePose(pose);
}

//-------------------------------------------------------------------------------------------------
/** Rotate and position wheels and other truck parts. */
//-------------------------------------------------------------------------------------------------
void W3DTruckDraw::doDrawModule(const Matrix3D* transformMtx)
{

	W3DModelDraw::doDrawModule(transformMtx);

	// 0 Hour Remastered tank deaths: remember dying wheeled vehicles that are drawn (read-only look at the object; only
	// when the local player can see it: not hidden, not under the shroud). "light" = smaller effects, no turret pop.
	if (getRenderObject() != nullptr && !getFullyObscuredByShroud() && !getDrawable()->isDrawableEffectivelyHidden() && W3DRemasterTankDeaths_On())
	{
		const Object* deadObj = getDrawable()->getObject();
		if (deadObj != nullptr && deadObj->isEffectivelyDead())
			W3DRemasterTankDeaths_Watch(getDrawable(), getRenderObject(), 0, TRUE);
	}

	if (!TheGlobalData->m_showClientPhysics)
		return;

	const W3DTruckDrawModuleData *moduleData = getW3DTruckDrawModuleData();
	if (moduleData==nullptr)
		return; // shouldn't ever happen.

	// 0 Hour Remastered smooth wheels: between logic frames, draw the bones between the last two logic frames' poses.
	const Bool smoothWheels = RemasterSmoothWheelsActive();

	// TheSuperHackers @tweak Update the draw on every WW Sync only.
	// All calculations are originally catered to a 30 fps logic step.
	if (WW3D::Get_Sync_Frame_Time() == 0)
	{
		if (smoothWheels && m_smoothValid && getRenderObject() != nullptr && getRenderObject() == m_prevRenderObj
			&& getDrawable()->getObject() != nullptr)
			applySmoothBonePose();
		return;
	}

	const Real ACCEL_THRESHOLD = 0.01f;
	const Real SIZE_CAP = 2.0f;
	// get object from logic
	Object *obj = getDrawable()->getObject();
	if (obj == nullptr)
		return;

	if (getRenderObject()==nullptr) return;
	if (getRenderObject() != m_prevRenderObj) {
		DEBUG_LOG(("W3DTruckDraw::doDrawModule - shouldn't update bones. jba"));
		updateBones();
	}

	// get object physics state
	PhysicsBehavior *physics = obj->getPhysics();
	if (physics == nullptr)
		return;

	const Coord3D *vel = physics->getVelocity();
	Real speed = physics->getVelocityMagnitude();

	const TWheelInfo *wheelInfo = getDrawable()->getWheelInfo();	// note, can return null!
	AIUpdateInterface *ai = obj->getAI();
	if (m_cabBone && wheelInfo) {
		Real desiredAngle = wheelInfo->m_wheelAngle*moduleData->m_cabRotationFactor;

		// Check goal angle.
		if (ai && ai->getPath())
		{
			Coord3D pointOnPath;
			ai->getPath()->peekCachedPointOnPath(pointOnPath);
			Real angleToGoal = ThePartitionManager->getRelativeAngle2D( obj, &pointOnPath );
			//DEBUG_LOG(("To goal %f, desired %f ", 180*angleToGoal/PI, 180*desiredAngle/PI));
			if (angleToGoal<0) {
				if (desiredAngle<angleToGoal) desiredAngle=angleToGoal;
				if (desiredAngle>0) desiredAngle = 0;
			} else {
				if (desiredAngle>angleToGoal) desiredAngle = angleToGoal;
				if (desiredAngle<0) desiredAngle = 0;
			}
			//DEBUG_LOG(("final desired %f ", 180*desiredAngle/PI));
		}

		Real deltaAngle = desiredAngle - m_curCabRotation;
#if defined(GENONLINE)
		// GenOnline @bugfix arcticdolphin 09/12/2026 The damping is authored per base frame.
		deltaAngle *= 1.0f - ConvertBaseFrameFactorToFrameFactor(1.0f - moduleData->m_rotationDampingFactor);
#else
		deltaAngle *= moduleData->m_rotationDampingFactor;
#endif
		m_curCabRotation += deltaAngle;
		if (m_trailerBone && wheelInfo) {
			desiredAngle = -wheelInfo->m_wheelAngle*moduleData->m_trailerRotationFactor;
			Real deltaAngle = desiredAngle - m_curTrailerRotation;
#if defined(GENONLINE)
			// GenOnline @bugfix arcticdolphin 09/12/2026 The damping is authored per base frame.
			deltaAngle *= 1.0f - ConvertBaseFrameFactorToFrameFactor(1.0f - moduleData->m_rotationDampingFactor);
#else
			deltaAngle *= moduleData->m_rotationDampingFactor;
#endif
			m_curTrailerRotation += deltaAngle;
		}
	}

	if (m_frontLeftTireBone || m_rearLeftTireBone)
	{
		const Real rotationFactor = moduleData->m_rotationSpeedMultiplier;
#if defined(GENONLINE)
		// GenOnline @bugfix arcticdolphin 09/12/2026 The powerslide spin is authored per base frame.
		Real powerslideRotationAddition = moduleData->m_powerslideRotationAddition / (Real)LOGICFRAMES_PER_BASEFRAME * m_isPowersliding;
#else
		Real powerslideRotationAddition = moduleData->m_powerslideRotationAddition * m_isPowersliding;
#endif

		if (ai) {
			Locomotor *loco = ai->getCurLocomotor();
			if (loco) {
				if (loco->isMovingBackwards()) {
					speed = -speed; // rotate wheels backwards.  jba.
					powerslideRotationAddition = -powerslideRotationAddition;
				}
			}
		}

		m_frontWheelRotation += rotationFactor*speed;
		m_rearWheelRotation += rotationFactor*(speed + powerslideRotationAddition);
		m_frontWheelRotation = WWMath::Normalize_Angle(m_frontWheelRotation);
		m_rearWheelRotation = WWMath::Normalize_Angle(m_rearWheelRotation);

		// For now, just use the same values for mid wheels -- may want to do independent calcs later...
		m_midFrontWheelRotation = m_frontWheelRotation;
		m_midRearWheelRotation = m_rearWheelRotation;
	}

	// Set the bones (GO: from this logic frame's values; smooth wheels: blended with the previous logic frame's values).
	{
		TruckBonePose pose;
		pose.m_front = m_frontWheelRotation;
		pose.m_rear = m_rearWheelRotation;
		pose.m_midFront = m_midFrontWheelRotation;
		pose.m_midRear = m_midRearWheelRotation;
		pose.m_cab = m_curCabRotation;
		pose.m_trailer = m_curTrailerRotation;
		pose.m_hasWheel = (wheelInfo != nullptr);
		if (wheelInfo)
			pose.m_wheel = *wheelInfo;
		else
			memset(&pose.m_wheel, 0, sizeof(pose.m_wheel));

		if (smoothWheels)
		{
			const UnsignedInt logicFrame = TheGameLogic->getFrame();
			const Bool hadPrevious = m_smoothValid && (m_smoothLogicFrame + 1u == logicFrame);
			m_smoothPrev = hadPrevious ? m_smoothCur : pose;
			m_smoothCur = pose;
			m_smoothLogicFrame = logicFrame;
			m_smoothValid = true;
			applySmoothBonePose();
		}
		else
		{
			applyBonePose(pose);
		}
	}

	Bool wasPowersliding = m_isPowersliding;
	m_isPowersliding = false;
	if (physics->isMotive() && !obj->isSignificantlyAboveTerrain()) {
		enableWheelEmitters(true);
		Coord3D accel = *physics->getAcceleration();
		accel.z = 0; // ignore gravitational force.
		Bool accelerating = accel.length()>ACCEL_THRESHOLD;
		//DEBUG_LOG(("Accel %f, speed %f", accel.length(), speed));
		if (accelerating)	{
			Real dot = accel.x*vel->x + accel.y*vel->y;
			if (dot<0) {
				accelerating = false;  // decelerating, actually.
			}
		}
		if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_truckEffectIDs[DustEffect])) {
			// Need more dust the faster we go.
			if (speed>SIZE_CAP) {
				speed = SIZE_CAP;
			}
			if (wheelInfo && wheelInfo->m_framesAirborne>3) {
				Real factor = 1 + wheelInfo->m_framesAirborne/16;
				if (factor>2.0) factor = 2.0;
				particleSys->setSizeMultiplier(factor*SIZE_CAP);
				particleSys->trigger();
				m_landingSound.setObjectID(obj->getID());
				TheAudio->addAudioEvent(&m_landingSound);
			} else {
				particleSys->setSizeMultiplier(speed);
			}
		}
		if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_truckEffectIDs[PowerslideEffect])) {
			if (physics->getTurning() == TURN_NONE) {
				particleSys->stop();
			}	else {
				m_isPowersliding = true;
				particleSys->start();
			}
		}
		if (ParticleSystem *particleSys = TheParticleSystemManager->findParticleSystem(m_truckEffectIDs[DirtEffect])) {
			if (!accelerating) {
				particleSys->stop();
			}
		}
	}
	else
		enableWheelEmitters(false);

	m_wasAirborne = obj->isSignificantlyAboveTerrain();

	if(!wasPowersliding && m_isPowersliding) {
		// start sound
		m_powerslideSound.setObjectID(obj->getID());
		m_powerslideSound.setPlayingHandle(TheAudio->addAudioEvent(&m_powerslideSound));
	}	else if (wasPowersliding && !m_isPowersliding) {
		TheAudio->removeAudioEvent(m_powerslideSound.getPlayingHandle());
	}

}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void W3DTruckDraw::crc( Xfer *xfer )
{

	// extend base class
	W3DModelDraw::crc( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void W3DTruckDraw::xfer( Xfer *xfer )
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
void W3DTruckDraw::loadPostProcess()
{

	// extend base class
	W3DModelDraw::loadPostProcess();

	// toss any existing wheel emitters (no need to re-create; we'll do that on demand)
	tossWheelEmitters();

}
