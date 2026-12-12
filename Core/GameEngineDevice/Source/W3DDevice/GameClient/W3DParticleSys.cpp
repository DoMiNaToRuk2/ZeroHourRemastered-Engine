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

// W3DParticleSys.cpp
// W3D Particle System implementation
// Author: Michael S. Booth, November 2001

#include "Common/GlobalData.h"
#include "GameClient/Color.h"
#include "W3DDevice/GameClient/W3DParticleSys.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/W3DSmudge.h"
#include "W3DDevice/GameClient/W3DSnow.h"
#include "GameClient/RemasterNewFire.h"	// Zero Hour Remastered (new fire): our own pictures on the fire / fireball particles (drawing only)
#include "GameClient/RemasterHeatHaze.h"	// 0 Hour Remastered (heat haze): the drawn fire / flame / exhaust systems are noted (read only)
#include "WW3D2/camera.h"
#include "WW3D2/dx8wrapper.h"


//------------------------------------------------------------------------------ Performance Timers
//#include "Common/PerfMetrics.h"
//#include "Common/PerfTimer.h"

//-------------------------------------------------------------------------------------------------


// 0 Hour Remastered (F6): construction effects (Priority = BUILDUP: the dust, smoke and sparks of a building going up) stay
// classic with soft particles. They are emitted from inside the building's footprint and grow larger than it, so the scene
// depth fades them almost entirely (the orange China build-up dust on the night board); classic they cover the rising model.
static Bool W3DParticle_SoftClassic(const ParticleSystem& system)
{
	return system.getPriority() == BUILDUP;
}

// Zero Hour Remastered (new fire): each fire particle's flipbook moment, next to the manager's own per-particle arrays
// (made the first time the switch is found on; never used while it is off).
static ShareBufferClass<uint8>* s_newFireFrames = nullptr;

W3DParticleSystemManager::W3DParticleSystemManager()
{
	m_batchBillboard = true;
	m_batchShaderType = ParticleSystemInfo::INVALID_SHADER;
	m_batchSoftClassic = false;

	m_pointGroup = nullptr;
	m_streakLine = nullptr;
	m_posBuffer = nullptr;
	m_RGBABuffer = nullptr;
	m_sizeBuffer = nullptr;
	m_angleBuffer = nullptr;
	m_readyToRender = false;

	m_onScreenParticleCount = 0;

	m_pointGroup = NEW PointGroupClass();
	//m_streakLine = nullptr;
	m_streakLine = NEW StreakLineClass();

	m_posBuffer = NEW_REF( ShareBufferClass<Vector3>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_posBuffer") );
	m_RGBABuffer = NEW_REF( ShareBufferClass<Vector4>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_RGBABuffer") );
	m_sizeBuffer = NEW_REF( ShareBufferClass<float>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_sizeBuffer") );
	m_angleBuffer = NEW_REF( ShareBufferClass<uint8>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::m_angleBuffer") );
}

W3DParticleSystemManager::~W3DParticleSystemManager()
{
	delete m_pointGroup;

//	W3DDisplay::m_3DScene->Remove_Render_Object( m_streakLine );

	if (m_streakLine)
	{
		REF_PTR_RELEASE(m_streakLine);
	}

	REF_PTR_RELEASE(m_posBuffer);
	REF_PTR_RELEASE(m_RGBABuffer);
	REF_PTR_RELEASE(m_sizeBuffer);
	REF_PTR_RELEASE(m_angleBuffer);
	REF_PTR_RELEASE(s_newFireFrames);	// Zero Hour Remastered (new fire)
}

/**
 * Hack because DoParticles is called from Flush(), which is called
 * multiple times per frame.  We only want to render once.
 * @todo Clean up the flag/Flush hack.
 */
void W3DParticleSystemManager::queueParticleRender()
{
	m_readyToRender = true;
}

/**
 * Nasty hack to render particles last. Called directly by WW3D::Flush()
 */
void DoParticles( RenderInfoClass &rinfo )
{
	if (TheParticleSystemManager)
		TheParticleSystemManager->doParticles(rinfo);
}

void W3DParticleSystemManager::doParticles(RenderInfoClass &rinfo)
{

	if (m_readyToRender == false)
		return;

	// external mechanism must tell us when it's OK to render again...
	m_readyToRender = false;

	//reset each frame
	/// @todo lorenzen sez: this should be debug only:
	m_onScreenParticleCount = 0;

 	const FrustumClass & frustum = rinfo.Camera.Get_Frustum();
	AABoxClass bbox;

	//Get a bounding box around our visible universe.  Bounded by terrain and the sky
	//so much tighter fitting volume than what's actually visible.  This will cull
	//particles falling under the ground.

 	TheTerrainRenderObject->getMaximumVisibleBox(frustum, &bbox, TRUE);

	//@todo lorenzen sez: put these in registers for sure
	Real bcX = bbox.Center.X;
	Real bcY = bbox.Center.Y;
	Real bcZ = bbox.Center.Z;
	Real beX = bbox.Extent.X;
	Real beY = bbox.Extent.Y;
	Real beZ = bbox.Extent.Z;

	unsigned int personalities[MAX_POINTS_PER_GROUP];


	m_fieldParticleCount = 0;

	const Bool drawSmudge = TheSmudgeManager && TheSmudgeManager->getHardwareSupport() && TheGlobalData->m_useHeatEffects;

	if (drawSmudge)
	{
		TheSmudgeManager->resetDraw();
	}

	// Number of particles/points being rendered.
	UnsignedInt pointCount = 0;

	// Zero Hour Remastered (new fire): off (or missing) = one test here and nothing else of it runs
	RemasterNewFire_Demo();	// testing aid: nothing without -remasterNewFireDemo
	const Bool newFire = RemasterNewFire_On();
	if (newFire && s_newFireFrames == nullptr)
		s_newFireFrames = NEW_REF( ShareBufferClass<uint8>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::s_newFireFrames") );

	ParticleSystemManager::ParticleSystemList &particleSysList = TheParticleSystemManager->getAllParticleSystems();
	for( ParticleSystemManager::ParticleSystemListIt it = particleSysList.begin(); it != particleSysList.end(); ++it)
	{
		ParticleSystem *sys = (*it);
		if (!sys) {
			continue;
		}

		// only look at particle/point style systems
		if (sys->isUsingDrawables())
			continue;

		// TheSuperHackers @performance Mauller 16/08/2026 Skip processing particle system if no particles are in view.
		UnsignedInt particleCount = 0;
		for (Particle* vp = sys->getFirstParticle(); vp; vp = vp->m_systemNext)
		{
			const Coord3D* pos = vp->getPosition();
			const Real psize = vp->getSize();

			//Test if particle is at the screen or terrain edges.
			if (WWMath::Fabs(pos->x - bcX) > (beX + psize) ||
				WWMath::Fabs(pos->y - bcY) > (beY + psize) ||
				WWMath::Fabs(pos->z - bcZ) > (beZ + psize))
			{
				vp->setIsCulled(true);
				continue;
			}

			vp->setIsCulled(false);
			particleCount++;
		}

		// 0 Hour Remastered (heat haze, testing aid -remasterHeatHaze log): where on the map the hot systems are (read only)
		if (g_remasterHeatHazeScan)
			RemasterHeatHaze_ScanParticles(sys);

		// Particle system has no particles on screen
		if (particleCount == 0)
			continue;

		// 0 Hour Remastered (heat haze): a hot system's on-screen particles are noted for the shimmer (read only; off = one test)
		if (g_remasterHeatHazeCollect)
			RemasterHeatHaze_NoteParticles(sys);

		//temporary hack that checks if texture name starts with "SMUD" - if so, we can assume it's a smudge type
		// 0 Hour Remastered: GO detects smudge systems by texture name, kept as is.
		if (/*sys->isUsingSmudge()*/ *((DWORD *)sys->getParticleTypeName().str()) == 0x44554D53)
		{
			if (drawSmudge)
			{
				for (Particle *p = sys->getFirstParticle(); p; p = p->m_systemNext)
				{
					if (p->isCulled())
						continue;

					if (Smudge *smudge = TheSmudgeManager->findSmudge(p))
					{
						// The particle is in view. Draw the smudge!
						smudge->m_draw = true;
					}
				}
			}
			continue;
		}

		// TheSuperHackers @performance Ronin/Mauller 09/08/2026 Implement batched rendering for similar particles.
		// Particles with the same properties will now be batched onto a single texture surface before being drawn.
		// If a different particle type appears before the batch is filled, the previous batch will be drawn first.
		RefCountPtr<TextureClass> texture;
		texture.Assign_No_Add_Ref(W3DDisplay::m_assetManager->Get_Texture(sys->getParticleTypeName().str()));

		const Bool canBatch = sys->isUsingParticles();

		// Zero Hour Remastered (new fire): a fire / fireball system is drawn with our flipbook picture instead of its own.
		// Only the picture and the colours change - the particles are the game's.
		Int fireKind = 0;
		if (newFire && canBatch && s_newFireFrames != nullptr)
		{
			fireKind = RemasterNewFire_KindOf(sys);
			TextureClass *fireTexture = fireKind ? RemasterNewFire_Texture(fireKind) : nullptr;
			if (fireTexture != nullptr)
			{
				fireTexture->Add_Ref();
				texture.Assign_No_Add_Ref(fireTexture);
			}
			else
				fireKind = 0;
		}
		const Bool batchDone = finishedBatch(*sys, texture);
		if (!canBatch || batchDone)
		{
			flushParticleBatch(rinfo, pointCount);
		}

		// setup a new particle batch texture if prior batch was flushed.
		if (canBatch && m_batchTexture == nullptr)
		{
			initializeBatch(*sys, texture);
		}

		UnsignedInt startCount = pointCount;

		// build W3D particle buffer
		Vector3 *posArray = m_posBuffer->Get_Array();
		Real *sizeArray = m_sizeBuffer->Get_Array();
		Vector4 *RGBAArray = m_RGBABuffer->Get_Array();
		uint8 *angleArray = m_angleBuffer->Get_Array();
		const Coord3D *pos;
		const RGBColor *color;
		Real psize;



		//set-up all the per-particle
		for (Particle *p = sys->getFirstParticle(); p; p = p->m_systemNext)
		{
			if (p->isCulled())
				continue;

			pos = p->getPosition();
			psize = p->getSize();

			m_fieldParticleCount += ( sys->getPriority() == AREA_EFFECT && sys->m_isGroundAligned != FALSE );

			//@todo lorenzen sez: use pointer arithmetic for these arrays
			personalities[pointCount] = p->getPersonality();

			posArray[pointCount].X = pos->x;
			posArray[pointCount].Y = pos->y;
			posArray[pointCount].Z = pos->z;

			sizeArray[pointCount] = psize;

			color = p->getColor();
			RGBAArray[pointCount].X = color->red;
			RGBAArray[pointCount].Y = color->green;
			RGBAArray[pointCount].Z = color->blue;
			RGBAArray[pointCount].W = p->getAlpha();

			angleArray[pointCount] = (uint8)(p->getAngle() * 255.0f / (2.0f * PI));

			if (fireKind)	// Zero Hour Remastered (new fire): the colour to draw and the flipbook moment for the particle's age
				RemasterNewFire_Particle(fireKind, color, p->m_lifetime, p->getLifetimeLeft(), p->getPersonality(),
					&RGBAArray[pointCount].X, &s_newFireFrames->Get_Array()[pointCount], &angleArray[pointCount]);

			if (++pointCount == MAX_POINTS_PER_GROUP)
			{
				if (!canBatch)
				{
					break;
				}

				// TheSuperHackers @info The Buffer is full mid-system so draw what we have and carry on with the SAME system.
				// This prevents particles being dropped. Bank the stats first as the flush resets count to 0.
				m_onScreenParticleCount += (pointCount - startCount);
				flushParticleBatch(rinfo, pointCount);
				initializeBatch(*sys, texture);
				startCount = 0;
			}
		}

		if (pointCount == startCount)
		{
			continue;	//this system has no particles to render
		}

		// Batched point particles are drawn later by flushParticleBatch().
		if (canBatch)
		{
			m_onScreenParticleCount += (pointCount - startCount);
			continue;
		}

		// Non batched systems: the batch was flushed above, so this system's points start at 0.
		const Int count = (Int)pointCount;

		if ( m_streakLine && sys->isUsingStreak() && (count >= 2) )
		{
			m_streakLine->Reset_Line();

			m_streakLine->Set_Texture( texture.Peek() );
			switch( sys->getShaderType() )
			{
				case ParticleSystemInfo::ADDITIVE:
					m_streakLine->Set_Shader( ShaderClass::_PresetAdditiveSpriteShader );
					break;
				case ParticleSystemInfo::ALPHA:
					m_streakLine->Set_Shader( ShaderClass::_PresetAlphaSpriteShader );
					break;
				case ParticleSystemInfo::ALPHA_TEST:
					m_streakLine->Set_Shader( ShaderClass::_PresetATestSpriteShader );
					break;
				case ParticleSystemInfo::MULTIPLY:
					m_streakLine->Set_Shader( ShaderClass::_PresetMultiplicativeSpriteShader );
					break;
			}

			//UPDATE THE STREAK'S ARRAYS
			m_streakLine->Set_LocsWidthsColors(
				count,
				m_posBuffer->Get_Array(),
				m_sizeBuffer->Get_Array(),
				m_RGBABuffer->Get_Array(),
				&personalities[0]
				);

			//WWASSERT( m_streakLine->Get_Num_Points() == count );

			// This is the happy place for this!
			RGBAArray[0].X = 0;//eliminates the scissor edge on the trailing edge of the streak
			RGBAArray[0].Y = 0;
			RGBAArray[0].Z = 0;
			RGBAArray[0].W = 0;


			//RENDER STREAK!
			// 0 Hour Remastered (F6): the streak's draws are marked as soft particles (client render flag only)
			DX8Wrapper_SoftParticleClass = (sys->getShaderType() != ParticleSystemInfo::ALPHA_TEST && !W3DParticle_SoftClassic(*sys)) ? 2u : 0u;
			m_streakLine->Render( rinfo );
			DX8Wrapper_SoftParticleClass = 0;

		}
		else
		{

			WWASSERT( m_pointGroup );

			if ( m_pointGroup ) // this catches the particle and volumeparticle cases
			{
				// render all the systems' particles
				m_pointGroup->Set_Texture( texture.Peek() );
				m_pointGroup->Set_Flag( PointGroupClass::TRANSFORM, true );	// transform to screen space

				switch( sys->getShaderType() )
				{
					case ParticleSystemInfo::ADDITIVE:
						m_pointGroup->Set_Shader( ShaderClass::_PresetAdditiveSpriteShader );
						break;
					case ParticleSystemInfo::ALPHA:
						m_pointGroup->Set_Shader( ShaderClass::_PresetAlphaSpriteShader );
						break;
					case ParticleSystemInfo::ALPHA_TEST:
						m_pointGroup->Set_Shader( ShaderClass::_PresetATestSpriteShader );
						break;
					case ParticleSystemInfo::MULTIPLY:
						m_pointGroup->Set_Shader( ShaderClass::_PresetMultiplicativeSpriteShader );
						break;
				}

				/// @todo Use both QUADS and TRIS for particles
				m_pointGroup->Set_Point_Mode( PointGroupClass::QUADS );
				m_pointGroup->Set_Arrays( m_posBuffer, m_RGBABuffer, nullptr, m_sizeBuffer, m_angleBuffer, nullptr, count );
				m_pointGroup->Set_Billboard(sys->shouldBillboard());

				/// @todo Support animated texture particles
				/// @todo lorenzen sez: unimplemented code wastes cpu cycles
				m_pointGroup->Set_Point_Frame( 0 );

				//RENDER IT!
				// 0 Hour Remastered (F6): camera-facing, not alpha-tested draws are marked as soft particles (volume layers as their
				// own class); ground-aligned ones (scorch rings, shock waves) stay classic. A client render flag only.
				DX8Wrapper_SoftParticleClass = (sys->shouldBillboard() && sys->getShaderType() != ParticleSystemInfo::ALPHA_TEST && !W3DParticle_SoftClassic(*sys))
					? (sys->getVolumeParticleDepth() > 1 ? 3u : 1u) : 0u;
				if( sys->getVolumeParticleDepth() > 1 )
				{
					m_pointGroup->RenderVolumeParticle( rinfo, sys->getVolumeParticleDepth() );
				}
				else
					m_pointGroup->Render( rinfo );
				DX8Wrapper_SoftParticleClass = 0;

			}
		}


		/// @todo lorenzen sez: this should be debug only:
		//add particle count to total
		m_onScreenParticleCount += count;

		// the non batched system was drawn, the shared point buffer is free again
		pointCount = 0;

	/*
		// draw the wind vector for this particle system on the screen
		UnsignedInt width = TheDisplay->getWidth();
		UnsignedInt height = TheDisplay->getHeight();
		Coord3D worldStart, worldEnd;
		ICoord2D pixelStart, pixelEnd;
		sys->getPosition( &worldStart );
		worldEnd.x = Cos( sys->getWindAngle() ) * 50.0f + worldStart.x;
		worldEnd.y = Sin( sys->getWindAngle() ) * 50.0f + worldStart.y;
		worldEnd.z = worldStart.z;
		TheTacticalView->worldToScreen( &worldStart, &pixelStart );
		TheTacticalView->worldToScreen( &worldEnd, &pixelEnd );
		Color colorStart = GameMakeColor( 255, 255, 255, 255 );
		Color colorEnd = GameMakeColor( 255, 128, 128, 255 );
		TheDisplay->drawLine( pixelStart.x, pixelStart.y, pixelEnd.x, pixelEnd.y, 1.0f, colorStart, colorEnd );
	*/


	}

	// TheSuperHackers @info Flush the last batch if one is pending.
	flushParticleBatch(rinfo, pointCount);

		/// @todo lorenzen sez: this should be debug only:
	TheParticleSystemManager->setOnScreenParticleCount(m_onScreenParticleCount);

	//Draw any particles belonging to weather effects
	if (TheSnowManager)
		((W3DSnowManager *)TheSnowManager)->render(rinfo);

	//Now process screen smudges which are particles that distort the background behind them.
	if(TheSmudgeManager)
	{
		((W3DSmudgeManager *)TheSmudgeManager)->render(rinfo);
	}
}

Bool W3DParticleSystemManager::finishedBatch(const ParticleSystem& system, const RefCountPtr<TextureClass>& texture)
{
	return texture.Peek() != m_batchTexture.Peek() ||
		system.getShaderType() != m_batchShaderType ||
		system.shouldBillboard() != m_batchBillboard ||
		// 0 Hour Remastered (F6): only while soft particles are on, so the classic batches are unchanged
		(DX8Wrapper_SoftParticleClassHook != nullptr && W3DParticle_SoftClassic(system) != m_batchSoftClassic);
}

void W3DParticleSystemManager::initializeBatch(const ParticleSystem& system, const RefCountPtr<TextureClass>& texture)
{
	m_batchTexture = texture;
	m_batchShaderType = system.getShaderType();
	m_batchBillboard = system.shouldBillboard();
	m_batchSoftClassic = W3DParticle_SoftClassic(system);
}

void W3DParticleSystemManager::flushParticleBatch(RenderInfoClass& rinfo, UnsignedInt& pointCount)
{
	if (pointCount > 0)
	{
		m_pointGroup->Set_Texture(m_batchTexture.Peek());

		switch (m_batchShaderType)
		{
		case ParticleSystemInfo::ADDITIVE:
			m_pointGroup->Set_Shader(ShaderClass::_PresetAdditiveSpriteShader);
			break;
		case ParticleSystemInfo::ALPHA:
			m_pointGroup->Set_Shader(ShaderClass::_PresetAlphaSpriteShader);
			break;
		case ParticleSystemInfo::ALPHA_TEST:
			m_pointGroup->Set_Shader(ShaderClass::_PresetATestSpriteShader);
			break;
		case ParticleSystemInfo::MULTIPLY:
			m_pointGroup->Set_Shader(ShaderClass::_PresetMultiplicativeSpriteShader);
			break;
		}

		// Zero Hour Remastered (new fire): a batch that uses one of our pictures is drawn "glow plus cover" (the picture's
		// colour adds light, its alpha covers what is behind) with a flipbook moment per particle. Every other batch: as before.
		const Int fireKind = s_newFireFrames != nullptr ? RemasterNewFire_KindOfTexture(m_batchTexture.Peek()) : 0;
		if (fireKind)
		{
			ShaderClass fireShader = ShaderClass::_PresetAlphaSpriteShader;
			fireShader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_ONE);
			m_pointGroup->Set_Shader(fireShader);
			m_pointGroup->Set_Frame_Row_Column_Count_Log2(2);
			RemasterNewFire_NoteDrawn(fireKind, pointCount);
		}

		m_pointGroup->Set_Flag(PointGroupClass::TRANSFORM, true);
		m_pointGroup->Set_Point_Mode(PointGroupClass::QUADS);
		m_pointGroup->Set_Arrays(m_posBuffer, m_RGBABuffer, nullptr, m_sizeBuffer, m_angleBuffer, fireKind ? s_newFireFrames : nullptr, pointCount);
		m_pointGroup->Set_Billboard(m_batchBillboard);
		m_pointGroup->Set_Point_Frame(0);
		// 0 Hour Remastered (F6): camera-facing, not alpha-tested batches are marked as soft particles (client render flag only)
		DX8Wrapper_SoftParticleClass = (m_batchBillboard && m_batchShaderType != ParticleSystemInfo::ALPHA_TEST && !m_batchSoftClassic) ? 1u : 0u;
		m_pointGroup->Render(rinfo);
		DX8Wrapper_SoftParticleClass = 0;

		if (fireKind)	// Zero Hour Remastered (new fire): back to whole-picture particles for everything else
			m_pointGroup->Set_Frame_Row_Column_Count_Log2(0);

		pointCount = 0;
	}

	m_batchTexture.Clear();
	m_batchBillboard = false;
	m_batchShaderType = ParticleSystemInfo::INVALID_SHADER;
	m_batchSoftClassic = false;
}
