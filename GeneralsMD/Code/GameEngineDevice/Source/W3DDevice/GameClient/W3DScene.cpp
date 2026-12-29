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

// FILE: W3DScene.cpp /////////////////////////////////////////////////////////
//
// Scene manger for display using W3DDispaly.  A scene manager can customize
// the rendering process, culling, material passes ...
//
// Author: Colin Day, April 2001
//
///////////////////////////////////////////////////////////////////////////////

// SYSTEM INCLUDES ////////////////////////////////////////////////////////////
#include <stdlib.h>

// USER INCLUDES //////////////////////////////////////////////////////////////
#include "Common/GameUtility.h"
#include "Common/GlobalData.h"
#include "Common/PerfTimer.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "GameLogic/Object.h"
#include "GameLogic/GameLogic.h"
#include "GameClient/Drawable.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/Color.h"
#include "GameClient/Display.h"
#include "GameClient/View.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "W3DDevice/GameClient/W3DDynamicLight.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DShadow.h"
#include "W3DDevice/GameClient/W3DStatusCircle.h"
#include "W3DDevice/GameClient/W3DCustomScene.h"
#include "W3DDevice/GameClient/W3DShroud.h"
#include "W3DDevice/GameClient/W3DRemasterDayNight.h"	// dncore track
#include "W3DDevice/GameClient/W3DRemasterGrass.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"	// 0 Hour Remastered (W1): pass markers
#include "W3DDevice/GameClient/W3DRemasterRain.h"	// 0 Hour Remastered (weather: rain, drawing only)
#include "W3DDevice/GameClient/W3DRemasterWakes.h"	// 0 Hour Remastered (water wakes and splashes, drawing only)
#include "W3DDevice/GameClient/W3DRemasterRotorWash.h"	// 0 Hour Remastered (helicopter rotor wash, drawing only)
#include "WW3D2/camera.h"
#include "WWMath/colmath.h"	// 0 Hour Remastered (W5/F5 chunk 4): CollisionMath::Overlap_Test
#include "WW3D2/dx8renderer.h"
#include "WW3D2/sortingrenderer.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/Renderer.h"
#include "WW3D2/light.h"
#include "WW3D2/matpass.h"
#include "WW3D2/shader.h"
#include "WW3D2/dx8caps.h"
#include "WW3D2/colorspace.h"

#include "WW3D2/shdlib.h"
#include "W3DDevice/GameClient/W3DRemasterWrecks.h"	// 0 Hour Remastered battle scars: wrecks that burn out (drawing only)
#include "GameClient/RemasterPulse.h"	// 0 Hour Remastered (EMP bomb): its classic ball of lightning is not drawn while the new pulse is (drawing only)

///////////////////////////////////////////////////////////////////////////////
// DEFINITIONS ////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///@todo: Remove these globals since we no longer need W3D to call them for us.
extern void PrepareShadows();
extern void DoTrees(RenderInfoClass & rinfo);
extern void DoShadows(RenderInfoClass & rinfo, Bool stencilPass);
extern void DoParticles(RenderInfoClass & rinfo);

// 0 Hour Remastered (drawing only): the disabled tint (-0.5 grey: low power, EMP, hacking) is added to every scene light
// and to the ambient. On a map with a weak sun (Tournament Island: sun 0.39 0.28 0.09, fill lights 0.24 0.20 0.20, ambient
// 0.50 0.40 0.30) every light then falls under LightEnvironmentClass's "almost black" cut-off (0.05) and is dropped, and
// the ambient clamps to 0, so a disabled building drew as a solid black silhouette with only its team colour showing
// (retail code; the same maths gives black in the original game). For a tint that darkens all three channels, each
// channel of each light and of the ambient keeps at least a quarter of its untinted value: dark grey with the detail
// visible. Bright maps keep the retail look (sun 1.0 - 0.5 = 0.5 is above the floor); poisoned / irradiated / selection
// tints (a channel above 0) are untouched. Logic never reads this.
static const Real REMASTER_TINT_FLOOR = 0.25f;
static void RemasterTintFloor(Vector3& tinted, const Vector3& untinted, const Vector3& tint)
{
	for (Int c = 0; c < 3; ++c)
	{
		if (tint[c] < 0.0f && untinted[c] > 0.0f && tinted[c] < untinted[c] * REMASTER_TINT_FLOOR)
			tinted[c] = untinted[c] * REMASTER_TINT_FLOOR;
	}
}

#if defined(GGC_RENDER_BACKEND_BGFX)
// TheSuperHackers @feature bobtista 17/06/2026 Defined in BgfxBackend. Fills dir3 with the clamped
// toward-sun direction (z > 0) and returns the armed flag. Used here to keep only off-camera
// casters whose shadow actually reaches the camera view. (MeshClass::Render uses the companion
// GGC_GetBgfxSunShadowCullBox so those kept meshes are not re-dropped by the per-mesh cull.)
extern "C" int GGC_GetBgfxSunShadowCullBox(float * center3, float * radius);
extern "C" void GGC_BgfxSetShadowCasterPass(int active);
extern "C" int GGC_GetBgfxSunShadowReach(const float * center3, float radius, float * reachCenter3, float * reachRadius);
#endif

// No texturing, no zbuffer reading/writing, primary gradient, no
// blending, no fogging - mostly for use in solid-colored opaque objects.
#define SC_PLAYER_COLOR ( SHADE_CNST(ShaderClass::PASS_ALWAYS, ShaderClass::DEPTH_WRITE_DISABLE, ShaderClass::COLOR_WRITE_ENABLE, \
	ShaderClass::SRCBLEND_ONE, ShaderClass::DSTBLEND_ZERO, ShaderClass::FOG_DISABLE, ShaderClass::GRADIENT_MODULATE, ShaderClass::SECONDARY_GRADIENT_DISABLE, \
	ShaderClass::TEXTURING_DISABLE, ShaderClass::ALPHATEST_DISABLE, ShaderClass::CULL_MODE_ENABLE, \
	ShaderClass::DETAILCOLOR_DISABLE, ShaderClass::DETAILALPHA_DISABLE) )
static Vector3 remasterDayNightSun(const Vector3 &classic);	// dncore track, below
static ShaderClass PlayerColorShader(SC_PLAYER_COLOR);

//=============================================================================
// RTS3DScene::RTS3DScene
//=============================================================================
/** */
//=============================================================================
RTS3DScene::RTS3DScene()
{
	setName("RTS3DScene");
	m_drawTerrainOnly = false;
	m_remasterNumShadowCasters = 0;	// 0 Hour Remastered (W5/F5 chunk 4)
	m_numGlobalLights=0;
	Int i=0;
	for (; i<LightEnvironmentClass::MAX_LIGHTS; i++)
	{
		m_globalLight[i]=nullptr;
		m_infantryLight[i]=NEW_REF( LightClass, (LightClass::DIRECTIONAL) );
	}

	m_scratchLight = NEW_REF( LightClass, (LightClass::DIRECTIONAL) );
//	REF_PTR_SET(m_globalLight[lightIndex], pLight);

#if ENABLE_CONFIGURABLE_SHROUD
	if (TheGlobalData->m_shroudOn)
		m_shroudMaterialPass = NEW_REF(W3DShroudMaterialPassClass,());
	else
		m_shroudMaterialPass = nullptr;
#else
	m_shroudMaterialPass = NEW_REF(W3DShroudMaterialPassClass,());
#endif
	m_objectShroudMaterialPass = NEW_REF(W3DShroudMaterialPassClass,());
	m_objectShroudMaterialPass->enableTransparentObjectPass(TRUE);
	m_objectShroudMaterialPass->Enable_On_Translucent_Meshes(true);

	m_maskMaterialPass = NEW_REF(W3DMaskMaterialPassClass,());
	m_customPassMode = SCENE_PASS_DEFAULT;

	m_heatVisionMaterialPass = NEW_REF(MaterialPassClass,());
	m_heatVisionOnlyPass = NEW_REF(MaterialPassClass,());
	VertexMaterialClass *heatVisionMtl = NEW_REF(VertexMaterialClass,());
	heatVisionMtl->Set_Lighting(true);
	heatVisionMtl->Set_Ambient(0,0,0);
	heatVisionMtl->Set_Diffuse(0.02f,0.01f,0.00f);
	heatVisionMtl->Set_Emissive(0.5f,0.2f,0.0f);
	m_heatVisionMaterialPass->Set_Material(heatVisionMtl);
	ShaderClass heatVisionShader=ShaderClass::_PresetAdditiveSolidShader;
	heatVisionShader.Set_Depth_Compare(ShaderClass::PASS_EQUAL);
	m_heatVisionMaterialPass->Set_Shader(heatVisionShader);
	heatVisionMtl->Release_Ref();
	heatVisionShader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
	heatVisionShader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
	m_heatVisionOnlyPass->Set_Material(heatVisionMtl);
	m_heatVisionOnlyPass->Set_Shader(heatVisionShader);


//	VertexMaterialClass *frenzyMtl = NEW_REF(VertexMaterialClass,());
//	frenzyMtl->Set_Lighting(TRUE);
//	frenzyMtl->Set_Ambient(  0, 0, 0 );
//	frenzyMtl->Set_Diffuse(  1.0f, 0.0f, 0.0f );
//	frenzyMtl->Set_Emissive( 1.0f, 0.0f, 0.0f );
//	m_frenzyMaterialPass = NEW_REF(MaterialPassClass,());
//	m_frenzyMaterialPass->Set_Material(frenzyMtl);
//	frenzyMtl->Release_Ref();
//	ShaderClass frenzyShader=ShaderClass::_PresetMultiplicativeShader;
//	frenzyShader.Set_Depth_Compare(ShaderClass::PASS_EQUAL);
//	frenzyShader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
//	m_frenzyMaterialPass->Set_Shader(frenzyShader);


	//Allocate memory to hold queue of visible render objects that need to be drawn last
	//because they are forced translucent.
	m_translucentObjectsCount = 0;
	if (TheGlobalData->m_maxVisibleTranslucentObjects > 0)
		m_translucentObjectsBuffer = NEW RenderObjClass* [TheGlobalData->m_maxVisibleTranslucentObjects];
	else
		m_translucentObjectsBuffer = nullptr;

	m_numPotentialOccluders=0;
	m_numPotentialOccludees=0;
	m_numNonOccluderOrOccludee=0;
	m_occludedObjectsCount=0;

	if (TheGlobalData->m_maxVisibleOccluderObjects > 0)
		m_potentialOccluders = NEW RenderObjClass* [TheGlobalData->m_maxVisibleOccluderObjects];
	else
		m_potentialOccluders = nullptr;

	if (TheGlobalData->m_maxVisibleOccludeeObjects > 0)
		m_potentialOccludees = NEW RenderObjClass* [TheGlobalData->m_maxVisibleOccludeeObjects];
	else
		m_potentialOccludees = nullptr;

	if (TheGlobalData->m_maxVisibleNonOccluderOrOccludeeObjects > 0)
		m_nonOccludersOrOccludees = NEW RenderObjClass* [TheGlobalData->m_maxVisibleNonOccluderOrOccludeeObjects];
	else
		m_nonOccludersOrOccludees = nullptr;

	//Modify the shader to make occlusion transparent
	ShaderClass shader = PlayerColorShader;
	shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_SRC_ALPHA);
	shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE_MINUS_SRC_ALPHA);

#ifdef USE_NON_STENCIL_OCCLUSION
	for (i=0; i<MAX_PLAYER_COUNT; i++)
	{
		m_occludedMaterialPass[i]=NEW_REF(MaterialPassClass,());
		VertexMaterialClass * vmtl = NEW_REF(VertexMaterialClass,());
		vmtl->Set_Lighting(true);
		vmtl->Set_Ambient(0,0,0);	//we're only using emissive so kill all other lights.
		vmtl->Set_Diffuse(0,0,0);
		m_occludedMaterialPass[i]->Set_Material(vmtl);
		m_occludedMaterialPass[i]->Set_Shader(shader);
		vmtl->Release_Ref();	//material pass is holding the pointer so release ref.
	}
#else
	for (i=0; i<MAX_PLAYER_COUNT; i++)
		m_occludedMaterialPass[i]=nullptr;
#endif

}

//=============================================================================
// RTS3DScene::~RTS3DScene
//=============================================================================
/** */
//=============================================================================
RTS3DScene::~RTS3DScene()
{
	remasterReleaseShadowCasters();	// 0 Hour Remastered (W5/F5 chunk 4)
	Int i=0;
	for (; i<LightEnvironmentClass::MAX_LIGHTS; i++)
	{
		REF_PTR_RELEASE(m_globalLight[i]);
		REF_PTR_RELEASE(m_infantryLight[i]);
	}

	REF_PTR_RELEASE(m_scratchLight);

	REF_PTR_RELEASE(m_shroudMaterialPass);
	REF_PTR_RELEASE(m_objectShroudMaterialPass);

	REF_PTR_RELEASE(m_maskMaterialPass);

	REF_PTR_RELEASE(m_heatVisionMaterialPass);

	REF_PTR_RELEASE(m_heatVisionOnlyPass);

	delete [] m_translucentObjectsBuffer;
	delete [] m_nonOccludersOrOccludees;
	delete [] m_potentialOccludees;
	delete [] m_potentialOccluders;

	for (i=0; i<MAX_PLAYER_COUNT; i++)
	{
		REF_PTR_RELEASE(m_occludedMaterialPass[i]);
	}
}


void	RTS3DScene::setGlobalLight(LightClass *pLight, Int lightIndex)
{
	if (m_numGlobalLights < (lightIndex+1))
		m_numGlobalLights=(lightIndex+1);
	REF_PTR_SET(m_globalLight[lightIndex], pLight);
}

/**Find all objects which need to be drawn in a special way because they are occluded by other
objects.
@todo:  Need some kind of scene subdivision or find way to use Partition manger to speed up the ray
intersection tests.  Maybe truncate the ray to terrain length before using it?
*/
void RTS3DScene::flagOccludedObjects(CameraClass * camera)
{
	Vector3 camPosition=camera->Get_Position();

	//Find which objects are actually occluded
	RenderObjClass **occludee=m_potentialOccludees;
	LineSegClass lineseg;
	CastResultStruct result;
	Bool hit=FALSE;
	Vector3 newEndPoint;
	result.ComputeContactPoint=false;
	RayCollisionTestClass raytest(lineseg,&result,COLL_TYPE_ALL,false,false);
	raytest.CollisionType=COLL_TYPE_ALL;

	m_occludedObjectsCount=0;

	for (Int i=0; i<m_numPotentialOccludees; i++,occludee++)
	{
		raytest.Ray.Set(camPosition,(*occludee)->Get_Position());

		RenderObjClass **occluder=m_potentialOccluders;

		// Remaster perf: 'hit' is never reset per occludee (original behaviour, kept on purpose so the
		// picture stays identical), so once it is TRUE every later occludee is flagged whatever the
		// ray casts below find. Skip the casts in that case; the result is the same.
		const Int numOccluders = hit ? 0 : m_numPotentialOccluders;
		const Real segLength = raytest.Ray.Get_Length();

		//Check this object against all other possible blocking objects
		for (Int j=0; j<numOccluders; j++,occluder++)
		{
			// Do a quick ray-sphere test (Graphics Gems I,  p388)
			RenderObjClass *robj=*occluder;

			const SphereClass *sphere = &robj->Get_Bounding_Sphere();

			// make a vector from the ray origin to the sphere center
			Vector3 sphere_vector(sphere->Center - raytest.Ray.Get_P0());

			// get the dot product between the sphere_vector and the ray vector
			Real Alpha = Vector3::Dot_Product(sphere_vector, raytest.Ray.Get_Dir());

			Real Beta = sphere->Radius * sphere->Radius - (Vector3::Dot_Product(sphere_vector, sphere_vector) - Alpha * Alpha);

			if(Beta < 0.0f)
				continue;	//no intersection

			// Remaster perf: the sphere lies wholly before the camera end or past the occludee end of the
			// segment (with a 1 unit margin), so the segment cannot touch it. Same sphere test as above.
			const Real reach = sphere->Radius + 1.0f;
			if (Alpha < -reach || Alpha > segLength + reach)
				continue;	//no intersection with the segment

			//Do a more accurate test against object geometry
			if (robj->Cast_Ray(raytest))
			{
				//Found an object closer than last closest object
				//Adjust our results and refine search
				raytest.CollidedRenderObj = robj;
				hit=TRUE;
				//reset the result space for next test
				result.StartBad = false;
				result.Fraction = 1.0f;
				break;
			}
		}
		if (hit)
		{
			//occludee was blocked by something so flag it for custom rendering
			DrawableInfo *drawInfo=(DrawableInfo *)(*occludee)->Get_User_Data();
			drawInfo->m_flags |= DrawableInfo::ERF_IS_OCCLUDED;
			m_potentialOccludees[m_occludedObjectsCount++] = *occludee;
		}
	}
}

//=============================================================================
// RTS3DScene::castRay
//=============================================================================
/** Does a ray intersection test against objects in our scene.
	By default, it only tests objects determined to be visible to the user.
	Setting testAll forces it to test all objects in the scene.
	CollisionType is used as a mask to ignore certain types of objects.
 */
//=============================================================================
Bool RTS3DScene::castRay(RayCollisionTestClass & raytest, Bool testAll, Int collisionType)
{
// this shouldn't be necessary here, and would be an undesirable performance hit.
// if you ever add or modify code here, it MIGHT become necessary... so do so with caution. (srj)
//#ifdef DIRTY_CONDITION_FLAGS
//	StDrawableDirtyStuffLocker lockDirtyStuff;
//#endif

	//temporary results for each object tested
	CastResultStruct result;
	RayCollisionTestClass tempRayTest(raytest.Ray,&result);
	Vector3 newEndPoint;
	Bool hit=FALSE;

	tempRayTest.CollisionType = COLL_TYPE_ALL;
	//check if a mesh is translucent before colliding with it. Skips headlights, etc.
	tempRayTest.CheckTranslucent = true;

	RefRenderObjListIterator it(&RenderList);

	// select the first object
	it.First();

	while (!it.Is_Done())
	{
		// get the render object
		RenderObjClass * robj = it.Peek_Obj();
		it.Next();

		// only intersect if it was visible or if we must test all
		if(robj->Get_Collision_Type() & collisionType && (testAll || robj->Is_Really_Visible()))
		{
			// Do a quick ray-sphere test (Graphics Gems I,  p388)
			const SphereClass *sphere = &robj->Get_Bounding_Sphere();

			// make a vector from the ray origin to the sphere center
			Vector3 sphere_vector(sphere->Center - tempRayTest.Ray.Get_P0());

			// get the dot product between the sphere_vector and the ray vector
			Real Alpha = Vector3::Dot_Product(sphere_vector, tempRayTest.Ray.Get_Dir());

			Real Beta = sphere->Radius * sphere->Radius - (Vector3::Dot_Product(sphere_vector, sphere_vector) - Alpha * Alpha);

			if(Beta < 0.0f)
				continue;	//no intersection

			//Do a more accurate test against object geometry
			if (robj->Cast_Ray(tempRayTest))
			{
				//Found an object closer than last closest object
				//Adjust our results and refine search
				raytest.CollidedRenderObj = robj;
				hit=TRUE;
				//Refine search by making ray shorter
				tempRayTest.Ray.Compute_Point(tempRayTest.Result->Fraction,&newEndPoint);
				tempRayTest.Ray.Set(raytest.Ray.Get_P0(),newEndPoint);
				//intersection point is at the end of shortened ray, so adjust fraction to 1.0
				tempRayTest.Result->Fraction=1.0f;
			}
		}
	}

	//Store results of ray intersection test including a clipped ray that ends on object.
	raytest.Ray=tempRayTest.Ray;
	return hit;
}

// 0 Hour Remastered (W5/F5 chunk 4): the sun and the length of the main view's last visibility check, for the trees just off screen
static Vector3 s_remasterShadowSun(0.0f, 0.0f, 1.0f);
static Real s_remasterShadowLength = 1.0f;
static bool remasterShadowReachHook(const SphereClass &sphere, const CameraClass *camera);

//=============================================================================
// RTS3DScene::Visibility_Check
//=============================================================================
/** Custom visibility check method for the RTS3DScene, we can put optimized
  * culling methods in here */
//=============================================================================
void RTS3DScene::Visibility_Check(CameraClass * camera)
{
#ifdef DIRTY_CONDITION_FLAGS
	StDrawableDirtyStuffLocker lockDirtyStuff;
#endif

	RefRenderObjListIterator it(&RenderList);
	DrawableInfo *drawInfo = nullptr;
	Drawable	*draw = nullptr;
	RenderObjClass * robj;

	m_numPotentialOccluders=0;
	m_numPotentialOccludees=0;
	m_translucentObjectsCount=0;
	m_numNonOccluderOrOccludee=0;

	Int currentFrame = TheGameLogic ? TheGameLogic->getFrame() : 0;
	if (currentFrame <= TheGlobalData->m_defaultOcclusionDelay)
		currentFrame = TheGlobalData->m_defaultOcclusionDelay+1;	//make sure occlusion is enabled when game starts (frame 0).

	if (ShaderClass::Is_Backface_Culling_Inverted())
	{
		//we are rendering reflections
		///@todo: Have better flag to detect reflection pass
		DX8Wrapper_ShadowReachHook = nullptr;	// 0 Hour Remastered (W5/F5 chunk 4): no off-screen tree casters in a reflection

		// Loop over all top-level RenderObjects in this scene. If the bounding sphere is not in front
		// of all the frustum planes, it is invisible.
		for (it.First(); !it.Is_Done(); it.Next()) {

			robj = it.Peek_Obj();

			draw=nullptr;
			drawInfo = (DrawableInfo *)robj->Get_User_Data();
			if (drawInfo)
				draw=drawInfo->m_drawable;

			if( draw )
			{
				if (robj->Is_Force_Visible()) {
					robj->Set_Visible(true);
				} else {
					robj->Set_Visible(draw->getDrawsInMirror() && !camera->Cull_Sphere(robj->Get_Bounding_Sphere()));
				}
			}
			else
			{
				//perform normal culling on non-drawables
				if (robj->Is_Force_Visible()) {
					robj->Set_Visible(true);
				} else {
					robj->Set_Visible(!camera->Cull_Sphere(robj->Get_Bounding_Sphere()));
				}
			}
		}
	}
	else
	{
		// 0 Hour Remastered (W5/F5 chunk 4, RemasterShadows): with the shadow map on, objects the camera does not draw but whose
		// shadow can reach into the view are collected as shadow-map casters (client drawing only; nothing here changes what the
		// camera draws, and with the map off nothing is collected)
		remasterReleaseShadowCasters();
		Real shadowLength = 1.0f;
		const bool shadowCasters = W3DRemaster_ShadowOffscreenWanted(&shadowLength) && m_customPassMode == SCENE_PASS_DEFAULT
			&& Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE && TheTerrainRenderObject != nullptr && TheW3DShadowManager != nullptr;
		const Vector3 shadowSun = shadowCasters ? remasterDayNightSun(TheW3DShadowManager->getLightPosWorld(0)) : Vector3(0.0f, 0.0f, 1.0f);
		const bool shadowInfantryDecals = W3DRemaster_ShadowInfantryDecalsKept();
		s_remasterShadowSun = shadowSun;
		s_remasterShadowLength = shadowLength;
		DX8Wrapper_ShadowReachHook = shadowCasters ? remasterShadowReachHook : nullptr;	// the trees just off screen (W3DTreeBuffer)

		// Loop over all top-level RenderObjects in this scene. If the bounding sphere is not in front
		// of all the frustum planes, it is invisible.
		for (it.First(); !it.Is_Done(); it.Next()) {

			robj = it.Peek_Obj();

			if (robj->Is_Force_Visible()) {
				robj->Set_Visible(true);
			} else if (robj->Is_Hidden()) {
				robj->Set_Visible(false);
			} else {

				bool isVisible=!camera->Cull_Sphere(robj->Get_Bounding_Sphere());
				if (shadowCasters)
				{
					// off screen: its shadow may still reach into the view; cut by the screen's edge: its meshes outside the
					// view are not drawn (MeshClass::Render's frustum test), so those are cast on their own
					if (!isVisible)
						remasterConsiderShadowCaster(robj, camera, false, shadowSun, shadowLength, shadowInfantryDecals);
					else if (CollisionMath::Overlap_Test(camera->Get_Frustum(), robj->Get_Bounding_Sphere()) != CollisionMath::INSIDE)
						remasterConsiderShadowCaster(robj, camera, true, shadowSun, shadowLength, shadowInfantryDecals);
				}

				if (isVisible)
				{
					//need to keep track of occluders and occludees for subsequent code.
					drawInfo = (DrawableInfo *)robj->Get_User_Data();
					if (drawInfo && (draw=drawInfo->m_drawable) != nullptr)
					{
						if (draw->isDrawableEffectivelyHidden() || draw->getFullyObscuredByShroud())
						{
							isVisible = FALSE;
						  robj->Set_Visible(isVisible);
            }
						//assume normal rendering.
						drawInfo->m_flags = DrawableInfo::ERF_IS_NORMAL;	//clear any rendering flags that may be in effect.

            if ( ! isVisible )
              continue;

						if (draw->getEffectiveOpacity() != 1.0f && m_translucentObjectsCount < TheGlobalData->m_maxVisibleTranslucentObjects)
						{
							drawInfo->m_flags |= DrawableInfo::ERF_IS_TRANSLUCENT;
							m_translucentObjectsBuffer[m_translucentObjectsCount++] = robj;
						}
						if (TheGlobalData->m_enableBehindBuildingMarkers && TheGameLogic && TheGameLogic->getShowBehindBuildingMarkers())
						{
							const Bool isTranslucent = (drawInfo->m_flags & DrawableInfo::ERF_IS_TRANSLUCENT) != 0;
							//visible drawable. Check if it's either an occluder or occludee
							if (draw->isKindOf(KINDOF_STRUCTURE) && m_numPotentialOccluders < TheGlobalData->m_maxVisibleOccluderObjects)
							{
								//object which could occlude other objects that need to be visible.
								//Make sure this object is not translucent so it's not rendered twice (from m_potentialOccluders and m_translucentObjectsBuffer)
								if (!isTranslucent)
									m_potentialOccluders[m_numPotentialOccluders++]=robj;
								drawInfo->m_flags |= DrawableInfo::ERF_POTENTIAL_OCCLUDER;
							}
							else if (draw->getObject() &&
									(draw->isKindOf(KINDOF_SCORE) || draw->isKindOf(KINDOF_SCORE_CREATE) || draw->isKindOf(KINDOF_SCORE_DESTROY) || draw->isKindOf(KINDOF_MP_COUNT_FOR_VICTORY)) &&
									(draw->getObject()->getSafeOcclusionFrame()) <= currentFrame && m_numPotentialOccludees < TheGlobalData->m_maxVisibleOccludeeObjects)
							{
								//object which could be occluded but still needs to be visible.
								//We process translucent units twice (also in m_translucentObjectsBuffer) because we need to see them when occluded.
								m_potentialOccludees[m_numPotentialOccludees++]=robj;
								drawInfo->m_flags |= DrawableInfo::ERF_POTENTIAL_OCCLUDEE;
							}
							else if (drawInfo->m_flags == DrawableInfo::ERF_IS_NORMAL && m_numNonOccluderOrOccludee < TheGlobalData->m_maxVisibleNonOccluderOrOccludeeObjects)
							{
								//regular object with no custom effects but still needs to be delayed to get the occlusion feature to work correctly.
								//Make sure this object is not translucent so it's not rendered twice (from m_nonOccludersOrOccludees and m_translucentObjectsBuffer)
								if (!isTranslucent)
									m_nonOccludersOrOccludees[m_numNonOccluderOrOccludee++]=robj;
								drawInfo->m_flags |= DrawableInfo::ERF_IS_NON_OCCLUDER_OR_OCCLUDEE;
							}
						}
					}
				}

				robj->Set_Visible(isVisible);
			}

			///@todo: We're not using LOD yet so I disabled this code. MW
			// Also, should check how multiple passes (reflections) get along
			// with the LOD manager - we're rendering double the load it thinks we are.
			// Prepare visible objects for LOD:
			//	if (robj->Is_Really_Visible()) {
			//			robj->Prepare_LOD(*camera);
			//		}
		}
	}

   Visibility_Checked = true;
}

//=============================================================================
// 0 Hour Remastered (W5/F5 chunks 2-4, RemasterShadows): the native renderer's sun shadow map
//=============================================================================
/** Called at the Terrain pass's begin (chunk 4; chunks 2-3 at the Opaque pass's begin): the frame of the shadow map for this pass,
  * from the classic shadows' light. Where the renderer accepts it the classic shadows it replaces are left out until the Opaque
  * pass ends (DX8Wrapper_ClassicShadowsReplaced), the terrain can cast (RemasterShadowTerrain) and its depth is copied only then. */
//=============================================================================
/** W5/F5 chunk 4: true when the shadow of sphere (an object the camera does not see) can reach into the camera's view: the sphere
  * swept along its shadow, away from the classic point sun, as far as the sun throws the sphere's top (scaled by the length key,
  * at most 600 units), meets the camera's frustum. Read-only use of the height map. */
static bool remasterShadowReachesView(const SphereClass &sphere, const CameraClass *camera, const Vector3 &sun, Real lengthScale)
{
	const Vector3 &c = sphere.Center;
	const Real r = sphere.Radius > 1.0f ? sphere.Radius : 1.0f;
	const Real top = c.Z + r;
	if (sun.Z <= top + 1.0f || TheTerrainRenderObject == nullptr)
		return false;
	const Real ground = TheTerrainRenderObject->getHeightMapHeight(c.X, c.Y, nullptr);
	const Real height = top - ground;
	if (height <= 0.0f)
		return false;
	Real dx = c.X - sun.X, dy = c.Y - sun.Y;
	const Real dist = sqrtf(dx * dx + dy * dy);
	if (dist < 1.0f)
		return false;
	dx /= dist;
	dy /= dist;
	Real len = height * dist / (sun.Z - top) * lengthScale;
	len = len < 600.0f ? len : 600.0f;
	// a quick test first: one sphere around the whole sweep
	const SphereClass all(Vector3(c.X + dx * len * 0.5f, c.Y + dy * len * 0.5f, (c.Z + ground) * 0.5f), r + len * 0.5f + fabsf(c.Z - ground) * 0.5f);
	if (camera->Cull_Sphere(all))
		return false;
	// W5/F5 chunk 5: up to 16 spheres along the sweep, each widened by half the step between them, so together they cover the
	// whole swept sphere (with at most 8 spheres of radius r, the long shadow of a small object could pass between them and
	// come in late). Chunk 5 gates: from the object's own centre (k = 0), so the first half step is covered too.
	Int steps = (Int)(len / r) + 1;
	steps = steps < 16 ? steps : 16;
	const Real stepLen = sqrtf(len * len + (c.Z - ground) * (c.Z - ground)) / (Real)steps;
	const Real rs = r + 0.5f * stepLen;
	for (Int k = 0; k <= steps; ++k)
	{
		const Real u = (Real)k / (Real)steps;
		const SphereClass s(Vector3(c.X + dx * len * u, c.Y + dy * len * u, c.Z + (ground - c.Z) * u), rs);
		if (!camera->Cull_Sphere(s))
			return true;
	}
	return false;
}

/// dncore track: the classic sun point turned to the day and night cycle's sun or moon (the same point while the cycle is off)
static Vector3 remasterDayNightSun(const Vector3 &classic)
{
	const float c[3] = { classic.X, classic.Y, classic.Z };
	float out[3];
	W3DRemaster_DayNightSunTowards(c, out);
	// a low sun (dawn, dusk, evening maps) threw shadows over twice as long as the object is high, which hid units and distracted: with the
	// recommended shadow look and the shorter ones a shadow is at most as long as its object is high (the sun is raised, its direction
	// stays). The long looks (length above 1.25) are a player's own choice and keep their length.
	Real length = 1.0f;
	W3DRemaster_ShadowOffscreenWanted(&length);
	const Real maxShadow = 1.0f;	// times the object's height
	const Real flat = sqrtf(out[0] * out[0] + out[1] * out[1]);
	if (W3DRemaster_ShadowLengthLimited() && out[2] > 0.0f && flat * length > out[2] * maxShadow)
	{
		const Real oldLen = sqrtf(flat * flat + out[2] * out[2]);
		const Real z = flat * length / maxShadow;
		const Real scale = oldLen / sqrtf(flat * flat + z * z);	// the sun point stays as far away
		return Vector3(out[0] * scale, out[1] * scale, z * scale);
	}
	return Vector3(out[0], out[1], out[2]);
}

void W3DRemaster_ShadowSunPoint(const float classic[3], float out[3])
{
	const Vector3 sun = remasterDayNightSun(Vector3(classic[0], classic[1], classic[2]));
	out[0] = sun.X;
	out[1] = sun.Y;
	out[2] = sun.Z;
}

static bool remasterShadowReachHook(const SphereClass &sphere, const CameraClass *camera)
{
	return remasterShadowReachesView(sphere, camera, s_remasterShadowSun, s_remasterShadowLength);
}

//=============================================================================
void RTS3DScene::remasterBeginShadowFrame(RenderInfoClass &rinfo)
{
	// dncore track: the shadow map's sun (or moon) follows the day and night cycle (drawing only; the classic shadows keep the map's own)
	const Vector3 lightPos = TheW3DShadowManager ? remasterDayNightSun(TheW3DShadowManager->getLightPosWorld(0)) : Vector3(0.0f, 0.0f, 1.0f);
	const unsigned int shadowColor = TheW3DShadowManager ? TheW3DShadowManager->getShadowColor() : 0x7fa0a0a0;
	const float minZ = TheTerrainRenderObject ? TheTerrainRenderObject->getMinHeight() : 0.0f;
	const float maxZ = TheTerrainRenderObject ? TheTerrainRenderObject->getMaxHeight() : 0.0f;
	// The classic volumes treat the sun as a point SUN_DISTANCE_FROM_GROUND (10000) away and aim each object's shadow
	// from that point, so their direction drifts across the map by up to about 10 degrees; one sun direction aimed at
	// the ground under the middle of the screen matches them where the player looks.
	Vector3 ground = rinfo.Camera.Get_Position();
	const Vector3 forward = -rinfo.Camera.Get_Transform().Get_Z_Vector();
	const float groundZ = 0.5f * (minZ + maxZ);
	if (forward.Z < -0.05f)
		ground += forward * ((groundZ - ground.Z) / forward.Z);
	ground.Z = groundZ;
	Vector3 towards = lightPos - ground;
	if (towards.Length2() < 1.0f)
		towards = lightPos;
	const float sunTowards[3] = { towards.X, towards.Y, towards.Z };
	// W5/F5 chunk 3: the renderer projects from the classic point sun itself, so each shadow points away from it as its
	// classic volume does, and the map's grid stays fixed in the world while the camera moves
	const float sunPosition[3] = { lightPos.X, lightPos.Y, lightPos.Z };
	// W5/F5 chunk 3: the shadow map is fitted to the terrain heights under the view, not the whole map's (a mountain
	// elsewhere on the map would make the box, and so every texel, larger): the heights on a 24 x 24 grid over the view's
	// footprint on the map's lowest plane (read only, client side; only while the shadow map is on)
	float fitMinZ = minZ, fitMaxZ = maxZ;
	// W5/F5 chunk 5 gates: nothing more to do in a pass the shadow map never arms in (the water's mirror, custom passes)
	const bool sceneAllows = m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE
		&& TheTerrainRenderObject != nullptr && !ShaderClass::Is_Backface_Culling_Inverted();
	const bool wanted = sceneAllows && W3DRemaster_ShadowsWanted();
	if (wanted)
	{
		const Vector3* corners = rinfo.Camera.Get_Frustum_Corners();
		Real x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
		for (Int i = 0; i < 4; ++i)
		{
			Vector3 nearPoint = corners[i], farPoint = corners[i + 4];
			if (nearPoint.Z > minZ && farPoint.Z < minZ)
				farPoint = nearPoint + (farPoint - nearPoint) * ((nearPoint.Z - minZ) / (nearPoint.Z - farPoint.Z));
			const Vector3 ends[2] = { nearPoint, farPoint };
			for (Int k = 0; k < 2; ++k)
			{
				x0 = ends[k].X < x0 ? ends[k].X : x0;
				x1 = ends[k].X > x1 ? ends[k].X : x1;
				y0 = ends[k].Y < y0 ? ends[k].Y : y0;
				y1 = ends[k].Y > y1 ? ends[k].Y : y1;
			}
		}
		Real lo = 1e30f, hi = -1e30f;
		const Int steps = 24;
		for (Int j = 0; j <= steps; ++j)
			for (Int i = 0; i <= steps; ++i)
			{
				const Real h = TheTerrainRenderObject->getHeightMapHeight(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * j / steps, nullptr);
				lo = h < lo ? h : lo;
				hi = h > hi ? h : hi;
			}
		if (lo <= hi)
		{
			fitMinZ = lo - 4.0f > minZ ? lo - 4.0f : minZ;
			fitMaxZ = hi + 4.0f < maxZ ? hi + 4.0f : maxZ;
			if (fitMaxZ < fitMinZ)
				fitMaxZ = fitMinZ;
		}
	}
	// W5/F5 chunk 4: at the Terrain pass's begin the camera's view is still pending inside DX8Wrapper (it reaches the device at the
	// first draw), so the renderer would see the previous draw's view: hand it over now (only while the shadow map is on; the
	// next draw sets the same matrix again)
	if (wanted)
	{
		Matrix4x4 view;
		DX8Wrapper::Get_Transform(D3DTS_VIEW, view);
		DX8Wrapper::_Set_DX8_Transform(D3DTS_VIEW, To_D3DMATRIX(view));
	}
	// W5/F5 chunk 4: the objects' lights for the physical model (the scene's ambient and the sun's diffuse, as objects are lit).
	// Chunk 5 gates: the other global lights (fill lights) are not the sun's, so their light on flat ground (their diffuse x their
	// N.L with the ground's up) counts as ambient; and the pair is scaled into 0..1 together (Convert_Color does not clamp: a
	// light above 1 would spill into the next channel), which keeps their ratio.
	Vector3 ambient = Get_Ambient_Light();
	Vector3 diffuse(1.0f, 1.0f, 1.0f);
	if (m_numGlobalLights > 0 && m_globalLight[0] != nullptr)
		m_globalLight[0]->Get_Diffuse(&diffuse);
	for (Int i = 1; i < m_numGlobalLights && i < LightEnvironmentClass::MAX_LIGHTS; ++i)
	{
		if (m_globalLight[i] == nullptr)
			continue;
		Vector3 fill;
		m_globalLight[i]->Get_Diffuse(&fill);
		Vector3 towardsFill = -m_globalLight[i]->Get_Transform().Get_Z_Vector();	// as LightEnvironmentClass lights with it
		const Real len = towardsFill.Length();
		const Real up = len > 1e-6f ? towardsFill.Z / len : 0.0f;
		if (up > 0.0f)
			ambient += fill * up;
	}
	Real largest = 1.0f;
	for (Int k = 0; k < 3; ++k)
	{
		largest = ambient[k] > largest ? ambient[k] : largest;
		largest = diffuse[k] > largest ? diffuse[k] : largest;
	}
	for (Int k = 0; k < 3; ++k)
	{
		const Real a = ambient[k] / largest, d = diffuse[k] / largest;
		ambient[k] = a > 0.0f ? (a < 1.0f ? a : 1.0f) : 0.0f;	// NaN gives 0
		diffuse[k] = d > 0.0f ? (d < 1.0f ? d : 1.0f) : 0.0f;
	}
	W3DRemaster_ShadowPassBegin(sceneAllows, sunTowards, sunPosition, shadowColor, fitMinZ, fitMaxZ, DX8Wrapper::Convert_Color(ambient, 0.0f) & 0xFFFFFFu,
		DX8Wrapper::Convert_Color(diffuse, 0.0f) & 0xFFFFFFu);
	// 0 Hour Remastered (F4 chunk 2): the ambient occlusion's frame, with the same sun and lights (nothing while RemasterSSAO is off)
	const bool aoArmed = W3DRemaster_AoPassBegin(sceneAllows, sunTowards, DX8Wrapper::Convert_Color(ambient, 0.0f) & 0xFFFFFFu,
		DX8Wrapper::Convert_Color(diffuse, 0.0f) & 0xFFFFFFu);
	// W5/F5 chunk 5: the dynamic point lights that reach the view (fires, explosions): the shadow never takes their light away.
	// Read only (the lights are client objects); only while the shadow map is on (F4 chunk 3: or the ambient occlusion is armed,
	// whose ambient model leaves their light alone too).
	const bool fxWanted = sceneAllows && W3DRemaster_FxWanted();	// fx track: the lit particles use the same lights
	if (wanted || aoArmed || fxWanted)
	{
		W3DRemasterShadowLight lights[16];
		Int count = 0;
		Int statTotal = 0, statEnabled = 0, statPoint = 0, statRanged = 0;	// fx track: release-log diagnostics only
		// fx track: every lit point light, not culled (held while the game is paused, then culled against the camera of the moment:
		// the camera may move during a pause, and the held lights must be the ones in the new view, not the old one)
		static W3DRemasterShadowLight s_fxHeld[32];
		static Int s_fxHeldCount = 0;
		W3DRemasterShadowLight fxAll[32];
		Int fxAllCount = 0;
		RefRenderObjListIterator it(&m_dynamicLightList);
		for (it.First(); !it.Is_Done() && (count < 16 || (fxWanted && fxAllCount < 32)); it.Next())
		{
			W3DDynamicLight* light = (W3DDynamicLight*)it.Peek_Obj();
			++statTotal;
			if (!light->isEnabled())
				continue;
			++statEnabled;
			if (light->Get_Type() != LightClass::POINT)
				continue;
			++statPoint;
			double inner = 0.0, outer = 0.0;
			light->Get_Far_Attenuation_Range(inner, outer);
			if (inner < 0.1 || !(outer > 0.0))
				continue;	// as the terrain's dynamic lighting skips them
			inner = W3DDynamicLight_SoftInner((Real)inner, (Real)outer);	// 0 Hour Remastered (glowfix): the terrain's soft round edge
			++statRanged;
			const Vector3 pos = light->Get_Position();
			const bool culled = rinfo.Camera.Cull_Sphere(SphereClass(pos, (Real)outer)) != 0;
			if (culled && !(fxWanted && fxAllCount < 32))
				continue;
			Vector3 lightDiffuse, lightAmbient;
			light->Get_Diffuse(&lightDiffuse);
			light->Get_Ambient(&lightAmbient);
			W3DRemasterShadowLight l;
			l.position[0] = pos.X;
			l.position[1] = pos.Y;
			l.position[2] = pos.Z;
			l.innerRange = (float)inner;
			l.outerRange = (float)outer;
			l.diffuse[0] = lightDiffuse.X;
			l.diffuse[1] = lightDiffuse.Y;
			l.diffuse[2] = lightDiffuse.Z;
			l.ambient[0] = lightAmbient.X;
			l.ambient[1] = lightAmbient.Y;
			l.ambient[2] = lightAmbient.Z;
			if (fxWanted && fxAllCount < 32)
				fxAll[fxAllCount++] = l;
			if (!culled && count < 16)
				lights[count++] = l;
		}
		if (wanted || aoArmed)
			W3DRemaster_ShadowLights(lights, count);
		if (fxWanted)
		{
			W3DRemaster_FxLightStats(statTotal, statEnabled, statPoint, statRanged, count);
			const float sunColor[3] = { diffuse.X, diffuse.Y, diffuse.Z };
			const float ambientColor[3] = { ambient.X, ambient.Y, ambient.Z };
			// fx track: while paused, the game's lights keep fading per drawn frame (or, with steady pulses, stay): use the lights of the
			// last unpaused frame (read-only copies), culled against this frame's camera
			const bool paused = TheGameLogic != nullptr && TheGameLogic->isInGame() && TheGameLogic->isGamePaused();
			if (!paused)
			{
				s_fxHeldCount = fxAllCount;
				for (Int i = 0; i < fxAllCount; ++i)
					s_fxHeld[i] = fxAll[i];
				W3DRemaster_FxSceneLights(true, sunTowards, sunColor, ambientColor, lights, count);
			}
			else
			{
				W3DRemasterShadowLight held[16];
				Int heldCount = 0;
				for (Int i = 0; i < s_fxHeldCount && heldCount < 16; ++i)
				{
					const W3DRemasterShadowLight& h = s_fxHeld[i];
					if (!rinfo.Camera.Cull_Sphere(SphereClass(Vector3(h.position[0], h.position[1], h.position[2]), (Real)h.outerRange)))
						held[heldCount++] = h;
				}
				W3DRemaster_FxSceneLights(true, sunTowards, sunColor, ambientColor, held, heldCount);
			}
		}
	}
	else
		W3DRemaster_FxSceneLights(false, sunTowards, sunTowards, sunTowards, nullptr, 0);
}

/** W5/F5 chunk 4: collects robj (not drawn by the camera, or cut by the screen's edge when onScreen) as a shadow-map caster when
  * its shadow can reach into the view: its bounding sphere swept along its shadow (away from the classic point sun, as far as
  * the sun throws the top of the sphere, at most 600 units) meets the camera's frustum. Hidden, fully shrouded and translucent
  * objects never cast (the same rules as the camera's), nor infantry that keep their decal. Read-only use of the drawables
  * and the height map; nothing the camera draws changes. */
void RTS3DScene::remasterConsiderShadowCaster(RenderObjClass *robj, CameraClass *camera, bool onScreen, const Vector3 &sun, Real lengthScale, bool infantryDecals)
{
	if (m_remasterNumShadowCasters >= REMASTER_MAX_SHADOW_CASTERS)
		return;
	// W5/F5 chunk 4 verification: models only (meshes and their LOD containers). Lines, lasers, particle buffers, spheres, rings and
	// other effects are translucent and never cast, and they defer their draws (the sorting renderer, the static sort lists) past
	// the cast-only batch, so drawing them again here would draw them a second time into the picture.
	const int classId = robj->Class_ID();
	if (classId != RenderObjClass::CLASSID_MESH && classId != RenderObjClass::CLASSID_HLOD && classId != RenderObjClass::CLASSID_DISTLOD)
		return;
	const DrawableInfo *drawInfo = (const DrawableInfo *)robj->Get_User_Data();
	Drawable *draw = drawInfo ? drawInfo->m_drawable : nullptr;
	if (draw != nullptr)
	{
		if (draw->isDrawableEffectivelyHidden() || draw->getFullyObscuredByShroud() || draw->getEffectiveOpacity() != 1.0f)
			return;
		if (infantryDecals && draw->isKindOf(KINDOF_INFANTRY))
			return;
	}
	if (!onScreen && !remasterShadowReachesView(robj->Get_Bounding_Sphere(), camera, sun, lengthScale))
		return;
	robj->Add_Ref();
	m_remasterShadowCasterCut[m_remasterNumShadowCasters] = onScreen;
	m_remasterShadowCasters[m_remasterNumShadowCasters++] = robj;
}

/** W5/F5 chunk 4: in the Opaque pass, after the scene's opaque meshes: the collected objects drawn into the shadow map only (the
  * renderer never draws them into the picture; their translucent meshes are left out; an off-screen object's meshes are not culled
  * against the camera, an edge-cut object's only those the camera left out). Their visible flags are put back exactly afterwards. Nothing when the renderer has no armed frame. */
void RTS3DScene::remasterRenderShadowCasters(RenderInfoClass &rinfo)
{
	if (m_remasterNumShadowCasters <= 0)
		return;
	if (W3DRemaster_ShadowCastOnlyBegin())
	{
		LightEnvironmentClass *lightEnv = rinfo.light_environment;
		rinfo.light_environment = nullptr;	// depth only: the lights do not matter
		static int visible[REMASTER_MAX_SHADOW_CASTERS];
		for (Int i = 0; i < m_remasterNumShadowCasters; ++i)
		{
			RenderObjClass *robj = m_remasterShadowCasters[i];
			visible[i] = robj->Is_Visible();
			if (robj->Peek_Scene() != this)
				continue;
			robj->Set_Visible(true);
			DX8Wrapper_ShadowCastOnlyCulledMeshes = m_remasterShadowCasterCut[i];
			robj->Render(rinfo);
		}
		DX8Wrapper_ShadowCastOnlyCulledMeshes = false;
		TheDX8MeshRenderer.Flush();
		SHD_FLUSH;
		for (Int i = 0; i < m_remasterNumShadowCasters; ++i)
			m_remasterShadowCasters[i]->Set_Visible(visible[i]);
		rinfo.light_environment = lightEnv;
		W3DRemaster_ShadowCastOnlyEnd();
	}
	remasterReleaseShadowCasters();
}

void RTS3DScene::remasterReleaseShadowCasters()
{
	for (Int i = 0; i < m_remasterNumShadowCasters; ++i)
		REF_PTR_RELEASE(m_remasterShadowCasters[i]);
	m_remasterNumShadowCasters = 0;
}

//============================================================================
// RTS3DScene::renderSingleDrawable
//=============================================================================
/** Renders a single drawable entity. */
//=============================================================================
void RTS3DScene::renderSpecificDrawables(RenderInfoClass &rinfo, Int numDrawable, Drawable **theDrawables)
{
#ifdef DIRTY_CONDITION_FLAGS
	StDrawableDirtyStuffLocker lockDirtyStuff;
#endif
	const Int localPlayerIndex = rts::getObservedOrLocalPlayerIndex_Safe();
	RefRenderObjListIterator it(&UpdateList);
	// loop through all render objects in the list:
	for (it.First(&RenderList); !it.Is_Done();)
	{
		RenderObjClass *robj;
		// get the render object
		robj = it.Peek_Obj();

		it.Next();	//advance to next object in case this one gets deleted during renderOneObject().

		DrawableInfo *drawInfo = (DrawableInfo *)robj->Get_User_Data();
		Drawable *draw=nullptr;
		if (drawInfo)
			draw = drawInfo->m_drawable;
		if (!draw) continue;
		Bool match = false;
		for (Int i = 0; i<numDrawable; i++) {
			if (theDrawables[i] == draw) {
				match = true;
				break;
			}
		}
		if (match) {
			renderOneObject(rinfo, robj, localPlayerIndex);
		}
	}
}

//============================================================================
// RTS3DScene::renderOneObject
//=============================================================================
/** Renders a single drawable entity. */
//=============================================================================
void RTS3DScene::renderOneObject(RenderInfoClass &rinfo, RenderObjClass *robj, Int localPlayerIndex)
{
	Drawable *draw = nullptr;
	DrawableInfo *drawInfo = nullptr;
	Bool drawableHidden=FALSE;
	Object* obj = nullptr;
	ObjectShroudStatus ss=OBJECTSHROUD_INVALID;
	Bool doExtraMaterialPop=FALSE;
	Bool doExtraFlagsPop=FALSE;
	LightClass **sceneLights=m_globalLight;

	if (robj->Class_ID() == RenderObjClass::CLASSID_IMAGE3D	)
	{
		robj->Render(rinfo);	//notify decals system that this track is visible
		return;	//decals are not lit by this system yet so skip rest of lighting
	}

	LightEnvironmentClass lightEnv;
	SphereClass sph = robj->Get_Bounding_Sphere();
	drawInfo = (DrawableInfo *)robj->Get_User_Data();
	if (drawInfo)
	{
		draw = drawInfo->m_drawable;
		if (s_remasterPulseCount > 0 && draw && RemasterPulse_HidesModel(draw))
			return;	// 0 Hour Remastered (EMP bomb): the new pulse is drawn in place of the ball (drawing only)
		//If we have a drawInfo but not drawable, we must be dealing with
		//a ghost object which is always fogged.
		if (!draw)
			ss = OBJECTSHROUD_FOGGED;
	}

	// all this ambient business no longer handles the tinting and flashing stuff,
	// but it does still light the drawable explicitly, and can be fudged like this
	// infantry test does, here...
	// the tint has been delegated to the getTint() stuff, below... MLorenzen
	Vector3 ambient = Get_Ambient_Light();
	if (draw && (drawableHidden=draw->isDrawableEffectivelyHidden()) != TRUE)
	{
#ifdef NOT_IN_USE
		const Vector3* drawAmbient = draw->getAmbientLight();
		if (drawAmbient)
			ambient.Add(ambient, *drawAmbient, &ambient);
#endif
		obj = draw->getObject();
		if (obj) {
			ss = obj->getShroudedStatus(localPlayerIndex);
			// For objects like planes, that pop out of the shroud, fire, then head back,
			// we keep drawing them for 2 seconds after they return to the fogged area,
			// so the player can see them and missiles chasing them.  jba.
			if (ss == OBJECTSHROUD_CLEAR) {
				draw->setShroudClearFrame(TheGameLogic->getFrame());
			}	else if (ss >= OBJECTSHROUD_FOGGED && draw->getShroudClearFrame() != InvalidShroudClearFrame) {
				UnsignedInt limit = 2*LOGICFRAMES_PER_SECOND;
				if (obj->isEffectivelyDead()) {
					limit += 3*LOGICFRAMES_PER_SECOND;
				}
				if (TheGameLogic->getFrame() < limit + draw->getShroudClearFrame()) {
					// It's been less than 2 seconds since we could see them clear, so keep showing them.
					ss = OBJECTSHROUD_PARTIAL_CLEAR;
				}
			}
 			if (!robj->Peek_Scene())
 				return;	//this object was removed by the getShroudedStatus() call.
		}
		else
		{
			//drawable with no object so no way to know if it's shrouded.
			ss = OBJECTSHROUD_CLEAR;	//assume not shrouded/fogged.
			//Check to see if there is another unrelated object which controls the shroud status
			//(Hack for prison camps which contain enemy prisoner drawables)
			if (drawInfo->m_shroudStatusObjectID != INVALID_ID)
			{
				Object *shroudObject=TheGameLogic->findObjectByID(drawInfo->m_shroudStatusObjectID);
				if (shroudObject && shroudObject->getShroudedStatus(localPlayerIndex) >= OBJECTSHROUD_FOGGED)
					ss = OBJECTSHROUD_SHROUDED;	//we will assume that drawables without objects are 'particle' like and therefore don't need drawing if fogged/shrouded.
			}
		}

		if (draw->isKindOf(KINDOF_INFANTRY))
		{
			//ambient = m_infantryAmbient;  //has no effect - see comment on m_infantryAmbient
			sceneLights = m_infantryLight;
		}

		// 0 Hour Remastered (battle scars, wrecks that burn out): a wreck (KINDOF_HULK) is lit less and less as it chars
		// (multiplier <= 1 on the ambient and global lights, plus a faint hot-metal glow at first). Drawing only: the
		// lights are put back right after this object's light environment is built.
		float wreckMul[3], wreckAdd[3];
		Vector3 wreckSaved[LightEnvironmentClass::MAX_LIGHTS];
		const Bool wreckLit = draw->isKindOf(KINDOF_HULK) && W3DRemasterWrecks_LightFor(draw, wreckMul, wreckAdd);
		if (wreckLit)
		{
			ambient.Set(ambient.X * wreckMul[0] + wreckAdd[0], ambient.Y * wreckMul[1] + wreckAdd[1], ambient.Z * wreckMul[2] + wreckAdd[2]);
			for (Int globalLightIndex = 0; globalLightIndex < m_numGlobalLights; globalLightIndex++)
			{
				Vector3 diffuse;
				sceneLights[globalLightIndex]->Get_Diffuse( &diffuse );
				wreckSaved[globalLightIndex] = diffuse;
				diffuse.Set(diffuse.X * wreckMul[0], diffuse.Y * wreckMul[1], diffuse.Z * wreckMul[2]);
				sceneLights[globalLightIndex]->Set_Diffuse( diffuse );
			}
		}

		lightEnv.Reset(sph.Center, ambient);


		// HANDLE THE SPECIAL DRAWABLE-LEVEL COLORING SETTINGS FIRST

		const Vector3 *tintColor = nullptr;
		const Vector3 *selectionColor = nullptr;

		tintColor			 = draw->getTintColor();
		selectionColor = draw->getSelectionColor();

		if ( tintColor || selectionColor )
		{
			Vector3 sumTint, temp, restore;

			sumTint.Set(0,0,0);

			if (tintColor)
				Vector3::Add(sumTint, *tintColor, &sumTint);
			if (selectionColor)
				Vector3::Add(sumTint, *selectionColor, &sumTint);

			// 0 Hour Remastered (drawing only): a darkening tint (all three channels below 0) never takes a light to black
			const Bool floorOn = sumTint.X < 0.0f && sumTint.Y < 0.0f && sumTint.Z < 0.0f;
			for (Int globalLightIndex = 0; globalLightIndex < m_numGlobalLights; globalLightIndex++)
			{
				sceneLights[globalLightIndex]->Get_Diffuse( &temp );
				restore = temp;

				Vector3::Add(temp, sumTint, &temp);
				if (floorOn)
					RemasterTintFloor(temp, restore, sumTint);

				sceneLights[globalLightIndex]->Set_Diffuse( temp );
				lightEnv.Add_Light(*sceneLights[globalLightIndex]);
				sceneLights[globalLightIndex]->Set_Diffuse( restore );

			}

			restore = lightEnv.Get_Equivalent_Ambient();
			Vector3::Add(sumTint, restore, &temp );
			if (floorOn)
				RemasterTintFloor(temp, restore, sumTint);

			lightEnv.Set_Output_Ambient( temp );

		}
		else // no funny coloring going on, so just add the lights normally
		{
			for (Int globalLightIndex = 0; globalLightIndex < m_numGlobalLights; globalLightIndex++)
			{
				lightEnv.Add_Light(*sceneLights[globalLightIndex]);
			}
		}

		if (wreckLit)	// 0 Hour Remastered (battle scars): the global lights go back to what they were
		{
			for (Int globalLightIndex = 0; globalLightIndex < m_numGlobalLights; globalLightIndex++)
				sceneLights[globalLightIndex]->Set_Diffuse( wreckSaved[globalLightIndex] );
		}

		//Apply custom render pass for any drawables with heatvision enabled
		if (draw->getSecondMaterialPassOpacity() != 0 )
		{
			rinfo.materialPassEmissiveOverride = draw->getSecondMaterialPassOpacity();

      //if ( draw->testTintStatus( TINT_STATUS_FRENZY ) )
      //{
			//	rinfo.Push_Material_Pass(m_heatVisionMaterialPass);
      //}
			//else
      if (draw->getStealthLook() == STEALTHLOOK_VISIBLE_DETECTED )
			{
			  rinfo.materialPassEmissiveOverride = draw->getSecondMaterialPassOpacity();
				// THIS WILL EXPLICITLY SKIP THE FIRST PASS SO THAT HEATVISION ONLY WILL RENDER
				rinfo.Push_Override_Flags(RenderInfoClass::RINFO_OVERRIDE_ADDITIONAL_PASSES_ONLY);
				rinfo.Push_Material_Pass(m_heatVisionOnlyPass);
        doExtraFlagsPop = TRUE;
			}
			else
			{
				//THIS CALLS FOR THE HEATVISION TO RENDER
			  rinfo.materialPassEmissiveOverride = draw->getSecondMaterialPassOpacity();
				rinfo.Push_Material_Pass(m_heatVisionMaterialPass);
			}

			doExtraMaterialPop = TRUE;
		}
	}
	else
	{
		//either no drawable or it is hidden
		if (drawableHidden)
			return;	//don't bother with anything else

		//Render object without a drawable.  Must be either some fluff/debug object or a ghostObject.
		if (ss == OBJECTSHROUD_FOGGED)
		{
			//Must be ghost object because we don't fog normal things.  Fogged objects always have a predefined
			//lighting environment applied which emulates the look of fog.
			rinfo.light_environment = &m_foggedLightEnv;
			robj->Render(rinfo);
			rinfo.light_environment = nullptr;
			return;
		}
		else
		{
			lightEnv.Reset(sph.Center, ambient);
			for (Int globalLightIndex = 0; globalLightIndex < m_numGlobalLights; globalLightIndex++)
				lightEnv.Add_Light(*m_globalLight[globalLightIndex]);
		}
	}

	if (!drawableHidden)
	{
		//standard scene lights
		RefRenderObjListIterator it2(&LightList);
		for (it2.First(); !it2.Is_Done(); it2.Next())
		{
			LightClass *pLight = (LightClass*)it2.Peek_Obj();
			SphereClass lSph = pLight->Get_Bounding_Sphere();
			Bool cull = (pLight->Get_Type() == LightClass::POINT && !Spheres_Intersect(sph, lSph));
			if (!cull) {
				lightEnv.Add_Light(*pLight);
			}
		}

    if( draw && draw->getReceivesDynamicLights() )
    {
		  // dynamic lights
		  RefRenderObjListIterator dynaLightIt(&m_dynamicLightList);
		  for (dynaLightIt.First(); !dynaLightIt.Is_Done(); dynaLightIt.Next())
		  {
			  W3DDynamicLight* pDyna = (W3DDynamicLight*)dynaLightIt.Peek_Obj();
			  if (!pDyna->isEnabled()) {
				  continue;
			  }
			  // TheSuperHackers @feature bobtista 15/07/2026 Lights that illuminate through the
			  // dedicated shadowed point-light path skip the light environment (see W3DDynamicLight).
			  if (pDyna->getExcludeFromLightEnv()) {
				  continue;
			  }
			  SphereClass lSph = pDyna->Get_Bounding_Sphere();
			  if (pDyna->Get_Type() == LightClass::POINT && !Spheres_Intersect(sph, lSph)) {
				  continue;
			  }
			  lightEnv.Add_Light(*(LightClass*)dynaLightIt.Peek_Obj());
		  }
    }

		lightEnv.Pre_Render_Update(rinfo.Camera.Get_Transform());
		rinfo.light_environment = &lightEnv;

		if (drawInfo)
		{
#if ENABLE_CONFIGURABLE_SHROUD
			if (!TheGlobalData->m_shroudOn)
				ss = OBJECTSHROUD_CLEAR;
#endif

			if (m_customPassMode == SCENE_PASS_DEFAULT)
			{
				if (ss <= OBJECTSHROUD_CLEAR)
				{
					robj->Render(rinfo);
					if (draw && draw->isKindOf(KINDOF_STRUCTURE) && Renderer::Requires_Delayed_Object_Shroud_Pass())
					{
						rinfo.Push_Override_Flags(RenderInfoClass::RINFO_OVERRIDE_ADDITIONAL_PASSES_ONLY);
						rinfo.Push_Material_Pass(m_objectShroudMaterialPass);
						robj->Render(rinfo);
						rinfo.Pop_Material_Pass();
						rinfo.Pop_Override_Flags();
					}
				}
				else if (Renderer::Requires_Delayed_Object_Shroud_Pass())
				{
					robj->Render(rinfo);
					rinfo.Push_Override_Flags(RenderInfoClass::RINFO_OVERRIDE_ADDITIONAL_PASSES_ONLY);
					rinfo.Push_Material_Pass(m_objectShroudMaterialPass);
					robj->Render(rinfo);
					rinfo.Pop_Material_Pass();
					rinfo.Pop_Override_Flags();
				}
				else
				{
					rinfo.Push_Material_Pass(m_shroudMaterialPass);
					robj->Render(rinfo);
					rinfo.Pop_Material_Pass();
				}
			}
			else if (m_maskMaterialPass)
			{
				rinfo.Push_Material_Pass(m_maskMaterialPass);
				rinfo.Push_Override_Flags(RenderInfoClass::RINFO_OVERRIDE_ADDITIONAL_PASSES_ONLY);
				robj->Render(rinfo);
				rinfo.Pop_Override_Flags();
				rinfo.Pop_Material_Pass();
			}
		}
		else
		{
			robj->Render(rinfo);
		}
	}

	rinfo.light_environment = nullptr;
	if (doExtraMaterialPop)	//check if there is an extra material on the stack from the added material effect.
		rinfo.Pop_Material_Pass();
	if (doExtraFlagsPop)
		rinfo.Pop_Override_Flags();	//flags used to disable base pass and only render custom heat vision pass.
}

//DECLARE_PERF_TIMER(translucentRender)

/**Draw everything that was submitted from this scene*/
void RTS3DScene::Flush(RenderInfoClass & rinfo)
{
	// TheSuperHackers @bugfix Now always prepares shadows to guarantee correct state before doing any
	// shadow draw calls. Originally just drawing shadows for trees would not properly prepare shadows.
	PrepareShadows();

	// 0 Hour Remastered (W1): pass markers for the native renderer's features (nothing without its extension).
	// Opaque: shadow decals, opaque meshes, occluded objects, shader meshes, trees, stencil shadows.
	W3DRemaster_MarkPass(W3DREMASTER_PASS_OPAQUE, true);
	// 0 Hour Remastered (grasscore track): ground cover, right after the terrain (nothing while RemasterGrass is off)
	if (m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
		W3DRemasterGrass_Draw(rinfo.Camera);

	// 0 Hour Remastered (W5/F5 chunk 4): the sun shadow map's frame is armed at the Terrain pass's begin (remasterBeginShadowFrame)

	//don't draw shadows in this mode because they interfere with destination alpha or are invisible (wireframe)
	if (m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
		DoShadows(rinfo, false);	//draw all non-stencil shadows (decals) since they fall under other objects.

	TheDX8MeshRenderer.Flush();	//draw all non-translucent objects.

	// 0 Hour Remastered (W5/F5 chunk 4): objects just off screen whose shadow reaches into the view, into the shadow map only
	remasterRenderShadowCasters(rinfo);

	//draw all non-translucent objects which were separated because they are hidden and need custom rendering.
#ifdef USE_NON_STENCIL_OCCLUSION
	flushOccludedObjects(rinfo);
#else
	if (Renderer::Has_Stencil())
		flushOccludedObjectsIntoStencil(rinfo);
#endif

	// (gth) CNC3 Flush the shader meshes
	SHD_FLUSH;

	// Draw the trees last so they alpha blend onto everything correctly.
	DoTrees(rinfo);

	//don't draw shadows in this mode because they interfere with destination alpha
	if (m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
		DoShadows(rinfo, true);	//draw all stencil shadows

	W3DRemaster_ShadowPassEnd();	// 0 Hour Remastered (W5/F5 chunk 2)
	W3DRemaster_MarkPass(W3DREMASTER_PASS_OPAQUE, false);

	W3DRemaster_MarkPass(W3DREMASTER_PASS_WATER, true);
	WW3D::Render_And_Clear_Static_Sort_Lists(rinfo);	//draws things like water
	W3DRemaster_MarkPass(W3DREMASTER_PASS_WATER, false);
	// 0 Hour Remastered (RemasterWaterWakes): wakes, spray, splashes and rings on the water just drawn (nothing unless on)
	// (RemasterRotorWash first: dust under low helicopters is drawn here, its spray on water goes into the wakes' pools)
	if (m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
	{
		W3DRemasterRotorWash_AfterWater(rinfo);
		W3DRemasterWakes_AfterWater(rinfo);
	}

	W3DRemaster_MarkPass(W3DREMASTER_PASS_TRANSLUCENT, true);
	if (m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
		flushTranslucentObjects(rinfo);	//draw all translucent meshes which don't need per-polygon sorting.
	W3DRemaster_MarkPass(W3DREMASTER_PASS_TRANSLUCENT, false);

	{
		//USE_PERF_TIMER(translucentRender)
		W3DRemasterPassScope particlesPass(W3DREMASTER_PASS_PARTICLES);	// 0 Hour Remastered (W1)

		// 0 Hour Remastered (weather: RemasterRain): overcast grade, rain streaks and splashes (nothing unless the map has rain)
		if (m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
			W3DRemasterRain_BeforeParticles(rinfo);
		//don't draw transparent in this mode because they interfere with destination alpha
		if (m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
			DoParticles(rinfo);	//queue up particles for rendering.

		SortingRendererClass::Flush();	//draw sorted translucent polygons like particles.
	}
	TheDX8MeshRenderer.Clear_Pending_Delete_Lists();
}

/**Generate a predefined light environment(s) that will be applied to many objects.  Useful for things like totally fogged
objects and most generic map objects that are not lit by dynamic lights.*/
void RTS3DScene::updateFixedLightEnvironments(RenderInfoClass & rinfo)
{
	//Figure out how dimly lit fogged objects should be compared to fully lit.
	Real foggedLightFrac = (Real)TheGlobalData->m_fogAlpha/(Real)TheGlobalData->m_clearAlpha;
	Real infantryLightScale;
	if( TheGlobalData->m_scriptOverrideInfantryLightScale != -1.0f )
		infantryLightScale = TheGlobalData->m_scriptOverrideInfantryLightScale;
	else
		infantryLightScale = TheGlobalData->m_infantryLightScale[TheGlobalData->m_timeOfDay];

	//Generate the default light environment
	m_defaultLightEnv.Reset(Vector3(0,0,0), Get_Ambient_Light());
	m_foggedLightEnv.Reset(Vector3(0,0,0), Get_Ambient_Light()*foggedLightFrac);

	Vector3 oldDiffuse, oldAmbient;
	for (Int globalLightIndex = 0; globalLightIndex < m_numGlobalLights; globalLightIndex++)
	{
		m_defaultLightEnv.Add_Light(*m_globalLight[globalLightIndex]);
		//copy default lighting for infantry so we can tweak it.
		*m_infantryLight[globalLightIndex]=*m_globalLight[globalLightIndex];
		m_infantryLight[globalLightIndex]->Set_Transform(m_globalLight[globalLightIndex]->Get_Transform());

		m_globalLight[globalLightIndex]->Get_Diffuse(&oldDiffuse);
		m_globalLight[globalLightIndex]->Get_Ambient(&oldAmbient);
    oldDiffuse *= infantryLightScale;
    oldAmbient *= infantryLightScale;
    static Vector3 id (1.0f, 1.0f, 1.0f);
    oldDiffuse.Cap_Absolute_To(id);
    oldAmbient.Cap_Absolute_To(id);
		m_infantryLight[globalLightIndex]->Set_Ambient(oldAmbient);//CLAMPED
		m_infantryLight[globalLightIndex]->Set_Diffuse(oldDiffuse);//CLAMPED

		//copy the normal light for fog so we can modify it
		m_scratchLight->Set_Transform(m_globalLight[globalLightIndex]->Get_Transform());
		//modify light with attenuated value to adjust for fog.
		m_globalLight[globalLightIndex]->Get_Diffuse(&oldDiffuse);
		m_scratchLight->Set_Diffuse(oldDiffuse*foggedLightFrac);
		m_globalLight[globalLightIndex]->Get_Ambient(&oldAmbient);
		m_scratchLight->Set_Ambient(oldAmbient*foggedLightFrac);
		m_foggedLightEnv.Add_Light(*m_scratchLight);
	}

	m_defaultLightEnv.Pre_Render_Update(rinfo.Camera.Get_Transform());
	m_foggedLightEnv.Pre_Render_Update(rinfo.Camera.Get_Transform());

	m_infantryAmbient = Get_Ambient_Light();// * infantryLightScale;	//for now don't adjust ambient so that we don't lose directional lighting.
}

/**Generate custom rendering passes for each potential player color.  This is currently only used
to render occluded objects using the color of the player*/
void RTS3DScene::updatePlayerColorPasses()
{
#ifdef USE_NON_STENCIL_OCCLUSION
	Vector3 hsv,rgb;

	if (TheGlobalData->m_enableBehindBuildingMarkers && TheGameLogic->getShowBehindBuildingMarkers())
	{
		Int numPlayers=ThePlayerList->getPlayerCount();

		for (Int i=0; i<numPlayers; i++)
		{	Player *player=ThePlayerList->getNthPlayer(i);
			Int playerIndex=player->getPlayerIndex();
			Real red,green,blue,alpha;
			GameGetColorComponentsReal(player->getPlayerColor(),&red,&green,&blue,&alpha);
			RGB_To_HSV(hsv,Vector3(red,green,blue));
			hsv.Z*=TheGlobalData->m_occludedLuminanceScale;
			HSV_To_RGB(rgb,hsv);
			VertexMaterialClass *vmat=m_occludedMaterialPass[playerIndex]->Peek_Material();
			vmat->Set_Emissive(rgb);
		}
	}
#endif
}

#define ZBias 0.0001f

//DECLARE_PERF_TIMER(NonTerrainRender)
void RTS3DScene::Render(RenderInfoClass & rinfo)
{
	//USE_PERF_TIMER(NonTerrainRender)
	Renderer::Set_Fog(FogEnabled, FogColor, FogStart, FogEnd);

	//Override the behind building selection if it's not available on current hardware (needs stencil).
	TheWritableGlobalData->m_enableBehindBuildingMarkers = TheWritableGlobalData->m_enableBehindBuildingMarkers && Renderer::Has_Stencil();

	if (Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
	{
		if (m_customPassMode == SCENE_PASS_DEFAULT)
		{
			//Regular rendering pass with no effects
			updatePlayerColorPasses();///@todo: this probably doesn't need to be done each frame.
			updateFixedLightEnvironments(rinfo);
			Customized_Render(rinfo);
			Flush(rinfo);
		}
		else if (m_customPassMode == SCENE_PASS_ALPHA_MASK)
		{
			//a projected alpha texture which will later be used to determine where
			//wireframe should be visible.
			///@todo: Clearing to black may not be needed if the scene already did the clear.
			Renderer::Set_Color_Write_Mask(RenderColorWrite_Alpha);
			Renderer::Set_Z_Bias(0);
			//Since all objects will be rendered with same material, disable resetting until all are done.
			m_maskMaterialPass->setAllowUninstall(FALSE);

			Customized_Render(rinfo);	//render mask into alpha channel and fill z-buffer with depth values.
			Flush(rinfo);
			m_maskMaterialPass->setAllowUninstall(TRUE);
			m_maskMaterialPass->UnInstall_Materials();

			Renderer::Set_Color_Write_Mask(RenderColorWrite_RGB);

			ShaderClass::Invalidate();
		}
	}
	else
	{
		Bool old_enable=WW3D::Is_Texturing_Enabled();
		if (Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_CLEAR_LINE)
		{
			//render scene with solid black color but have destination alpha store
			//a projected alpha texture which will later be used to determine where
			//wireframe should be visible.
			///@todo: Clearing to black may not be needed if the scene already did the clear.
			Renderer::Clear(true, false, Vector3(0.0f,0.0f,0.0f),1.0f);	// Clear color but not z
			Renderer::Set_Color_Write_Mask(RenderColorWrite_Alpha);
			Renderer::Set_Z_Bias(0);

			//We're only filling the z-buffer so ignore normal textures and state changes to speed things up.
			m_customPassMode = SCENE_PASS_ALPHA_MASK;
			m_maskMaterialPass->setAllowUninstall(FALSE);

			Customized_Render(rinfo);	//render mask into alpha channel and fill z-buffer with depth values.
			Flush(rinfo);

			m_maskMaterialPass->setAllowUninstall(TRUE);
			m_maskMaterialPass->UnInstall_Materials();

			Renderer::Set_Color_Write_Mask(RenderColorWrite_RGB);
			WW3D::Enable_Coloring(0xff008000);
			WW3D::Enable_Texturing(false);
			Renderer::Set_Fill_Mode(RenderFillMode_Wireframe);

			//Move maximum z-buffer value in a little to shift all z-values closer
			//and thus forcing line to appear on top of previous pass.
			Real nearZ,farZ;
			rinfo.Camera.Get_Zbuffer_Range(nearZ, farZ);
			rinfo.Camera.Set_Zbuffer_Range(nearZ, farZ-ZBias);
			rinfo.Camera.Apply();

//			DX8Wrapper::Set_DX8_Render_State (D3DRS_ZBIAS, 4);
			Customized_Render(rinfo);	//render wireframe where z-test passes
			Flush(rinfo);
			Renderer::Set_Fill_Mode(RenderFillMode_Solid);

			rinfo.Camera.Set_Zbuffer_Range(nearZ, farZ);
			rinfo.Camera.Apply();

//			DX8Wrapper::Set_DX8_Render_State (D3DRS_ZBIAS, 0);
			WW3D::Enable_Texturing(old_enable);
			WW3D::Enable_Coloring(0);

			ShaderClass::Invalidate();
		}
		else
		{
			//old W3D custom rendering code.

			//Disable writes to color buffer to save memory bandwidth - we only need Z.
			Renderer::Set_Color_Write_Mask(RenderColorWrite_None);
			Renderer::Set_Z_Bias(0);
			Customized_Render(rinfo);
			Flush(rinfo);
			//Re-enable writes to color buffer.
			Renderer::Set_Color_Write_Mask(RenderColorWrite_RGB);

			switch (Get_Extra_Pass_Polygon_Mode()) {
			case EXTRA_PASS_LINE:
				WW3D::Enable_Texturing(false);
				Renderer::Set_Fill_Mode(RenderFillMode_Wireframe);
				Renderer::Set_Z_Bias(7);
				Customized_Render(rinfo);
				break;
			case EXTRA_PASS_CLEAR_LINE:
				Renderer::Clear(true, false, Vector3(0.0f,0.0f,0.0f), 0.0f);	// Clear color but not z
				WW3D::Enable_Texturing(false);
				WW3D::Enable_Coloring(0xff008000);
				Renderer::Set_Fill_Mode(RenderFillMode_Wireframe);
				Renderer::Set_Z_Bias(7);
				Customized_Render(rinfo);
				break;
			}
			Flush(rinfo);
			Renderer::Set_Fill_Mode(RenderFillMode_Solid);
			Renderer::Set_Z_Bias(0);
			WW3D::Enable_Texturing(old_enable);
			WW3D::Enable_Coloring(0);
			ShaderClass::Invalidate();
		}
	}
}

//=============================================================================
// RTS3DScene::Customized_Renderer
//=============================================================================
/** Custom render method for the RTS3DScene, custom render properties for our
  * particular game go here */
//=============================================================================
void RTS3DScene::Customized_Render( RenderInfoClass &rinfo )
{
#ifdef DIRTY_CONDITION_FLAGS
	StDrawableDirtyStuffLocker lockDirtyStuff;
#endif

	RenderObjClass *terrainObject=nullptr,*robj;
	m_translucentObjectsCount = 0;	//start of new frame so no translucent objects
	m_occludedObjectsCount = 0;

	const Int localPlayerIndex = rts::getObservedOrLocalPlayerIndex_Safe();

#define USE_LIGHT_ENV 1

   if (!Visibility_Checked) {
      // set the visibility bit in all render objects in all layers.
	   Visibility_Check(&rinfo.Camera);
#ifdef USE_NON_STENCIL_OCCLUSION
	   flagOccludedObjects(&rinfo.Camera);
#endif
   }
   Visibility_Checked = false;


	RefRenderObjListIterator it(&UpdateList);
	// allow all objects in the update list to do their "every frame" processing
	for (it.First(); !it.Is_Done(); it.Next()) {
		RenderObjClass * robj = it.Peek_Obj();
		if (robj->Class_ID() == RenderObjClass::CLASSID_TILEMAP)
			terrainObject=robj;	//found terrain object, store for later.
		if (!ShaderClass::Is_Backface_Culling_Inverted()) {
			// If we are doing water mirror, we draw with backface culling inverted.  In this case,
			// we only want to call On_Frame_Update if we aren't drawing water, as otherwise
			// we get 2 frame updates per frame, and it screws up the particle emitters.
			it.Peek_Obj()->On_Frame_Update();
		}
	}

	//terrain needs to be rendered first
	if (terrainObject)	// Don't check visibility - terrain is always visible. jba.
	{
		// 0 Hour Remastered (W1): the Terrain pass marker for the native renderer (nothing without its extension)
		W3DRemasterPassScope terrainPass(W3DREMASTER_PASS_TERRAIN);
		remasterBeginShadowFrame(rinfo);	// 0 Hour Remastered (W5/F5 chunk 4): the sun shadow map's frame, so the terrain can cast
		W3DRemaster_WaterSceneBegin(rinfo.Camera, m_customPassMode == SCENE_PASS_DEFAULT);	// 0 Hour Remastered (F8 chunk 3): the water's frame when water is in view
		robj=terrainObject;
		rinfo.light_environment = nullptr;		// Terrain is self lit.
		rinfo.Camera.Set_User_Data(this);	//pass the scene to terrain via user data.
		if (m_customPassMode == SCENE_PASS_DEFAULT && m_shroudMaterialPass)
		{
			rinfo.Push_Material_Pass(m_shroudMaterialPass);
			robj->Render(rinfo);
			rinfo.Pop_Material_Pass();
		}
		else if (m_customPassMode == SCENE_PASS_ALPHA_MASK && m_maskMaterialPass)
		{
			rinfo.Push_Material_Pass(m_maskMaterialPass);
			robj->Render(rinfo);
			rinfo.Pop_Material_Pass();
		}
		else
		robj->Render(rinfo);
	}
	// 0 Hour Remastered (weather: RemasterRain): wet ground over the terrain just drawn (nothing unless the map has rain)
	if (terrainObject && m_customPassMode == SCENE_PASS_DEFAULT && Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
		W3DRemasterRain_AfterTerrain(rinfo);

	if (m_drawTerrainOnly) {
		return;
	}
#ifdef EXTENDED_STATS
	if (DX8Wrapper::stats.m_disableObjects) {
		return;
	}
#endif

	// loop through all render objects in the list:
	for (it.First(&RenderList); !it.Is_Done();)
	{
		// get the render object
		robj = it.Peek_Obj();
 		it.Next();	//advance to next object in case this one gets deleted during renderOneObject().

		if (robj->Class_ID() == RenderObjClass::CLASSID_TILEMAP)
			continue;	//we already rendered terrain

		if (robj->Is_Really_Visible()) {
			DrawableInfo *drawInfo = (DrawableInfo *)robj->Get_User_Data();
			Drawable *draw=nullptr;
			if (drawInfo)
				draw = drawInfo->m_drawable;
#ifdef USE_NON_STENCIL_OCCLUSION
			if (!(draw && drawInfo->m_flags & DrawableInfo::ERF_DELAYED_RENDER))	//model rendering is delayed for some reason until end of normal scene
#else
			if (!(draw && drawInfo->m_flags & (DrawableInfo::ERF_DELAYED_RENDER|DrawableInfo::ERF_POTENTIAL_OCCLUDER|DrawableInfo::ERF_IS_NON_OCCLUDER_OR_OCCLUDEE)))	//in this mode we delay almost all objects in order to do correct sorting with stencil.
#endif
				renderOneObject(rinfo, robj, localPlayerIndex);
		}
	}

#if defined(GGC_RENDER_BACKEND_BGFX)
	// TheSuperHackers @feature bobtista 18/06/2026 Render off-camera sun-shadow casters here:
	// the color view GPU-clips them (no visible pixels) but the shadow-map piggyback still
	// fans them into the sun shadow map, so their ground shadows stay in the visible footprint.
	if (!ShaderClass::Is_Backface_Culling_Inverted() &&
		Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
	{
		float shCullC[3] = { 0.0f, 0.0f, 0.0f };
		float shCullR = 0.0f;
		if (GGC_GetBgfxSunShadowCullBox(shCullC, &shCullR) != 0 && shCullR > 0.0f)
		{
			GGC_BgfxSetShadowCasterPass(1);
			RefRenderObjListIterator castIt(&RenderList);
			for (castIt.First(); !castIt.Is_Done(); castIt.Next())
			{
				RenderObjClass *crobj = castIt.Peek_Obj();
				if (crobj->Class_ID() == RenderObjClass::CLASSID_TILEMAP)
				{
					continue;
				}
				DrawableInfo *cdi = (DrawableInfo *)crobj->Get_User_Data();
				Drawable *cdraw = cdi ? cdi->m_drawable : nullptr;
				if (cdraw == nullptr
					|| cdraw->isDrawableEffectivelyHidden()
					|| cdraw->getFullyObscuredByShroud())
				{
					continue;
				}
				const SphereClass &cbs = crobj->Get_Bounding_Sphere();
				if (!rinfo.Camera.Cull_Sphere(cbs))
				{
					continue;
				}
				const float sdx = cbs.Center.X - shCullC[0];
				const float sdy = cbs.Center.Y - shCullC[1];
				const float sdz = cbs.Center.Z - shCullC[2];
				const float sreach = shCullR + cbs.Radius;
				if ((sdx * sdx + sdy * sdy + sdz * sdz) > sreach * sreach)
				{
					continue;
				}
				// GenOnline @performance bobtista 16/12/2026 An object whose shadow cannot reach the camera view casts nothing visible.
				const float casterCenter[3] = { cbs.Center.X, cbs.Center.Y, cbs.Center.Z };
				float reachCenter[3];
				float reachRadius = 0.0f;
				if (GGC_GetBgfxSunShadowReach(casterCenter, cbs.Radius, reachCenter, &reachRadius) != 0
					&& rinfo.Camera.Cull_Sphere(SphereClass(Vector3(reachCenter[0], reachCenter[1], reachCenter[2]), reachRadius)))
				{
					continue;
				}
				crobj->Render(rinfo);
			}
			GGC_BgfxSetShadowCasterPass(0);
		}
	}
#endif

	//Tell shadow manager to render shadows at the end of this frame
	//Don't draw shadows if there is no terrain present.
	if (TheW3DShadowManager && terrainObject && !ShaderClass::Is_Backface_Culling_Inverted() &&
		Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
	{
		TheW3DShadowManager->queueShadows(TRUE);
	}

	// only render particles once per frame
	if (terrainObject != nullptr && TheParticleSystemManager != nullptr &&
		Get_Extra_Pass_Polygon_Mode() == EXTRA_PASS_DISABLE)
	{
		TheParticleSystemManager->queueParticleRender();
	}
}

/**Convert a player index to a color index, we use this because color indices are
assigned in left-right binary flipped fashion so as not to occupy lower bits unless
necessary.  This is used because lower bits are free for use by stencil shadow
rendering*/
#define NUMBER_PLAYER_COLOR_BITS 4	//need 4 bits to encode 8 players because indices start at 1 (not 0).
Int playerIndexToColorIndex(Int playerIndex)
{
	Int tmp=playerIndex;
	Int result=0;
	Int flippedPosition;

	//Player index is stored in 4 bits
	for (Int i=0; i<NUMBER_PLAYER_COLOR_BITS; i++)
	{
		flippedPosition = NUMBER_PLAYER_COLOR_BITS-1-i;	//correct position of bit after it's flipped left/right

		if (flippedPosition > i)
		{
			//shifting left
			result |= (tmp & (1<<i))<<(flippedPosition-i);
		}
		else
		{
			//shifting right
			result |= (tmp & (1<<i))>>(i-flippedPosition);
		}
	}
	return result;
}

/**Utility function used to render a full screen quad with the specified color and
stencil mask*/
void renderStenciledPlayerColor( UnsignedInt color, UnsignedInt stencilRef, Bool clear=FALSE)
{
	struct _TRANSLITVERTEX {
	    Vector4 p;
		DWORD color;   // diffuse color
	} v[4];

	Int xpos, ypos, width, height;

	TheTacticalView->getOrigin(&xpos,&ypos);
	width=TheTacticalView->getWidth();
	height=TheTacticalView->getHeight();

    v[0].p.Set(xpos+width, ypos+height, 0.0f, 1.0f );
    v[1].p.Set(xpos+width, 0, 0.0f, 1.0f );
    v[2].p.Set(xpos, ypos+height, 0.0f, 1.0f );
    v[3].p.Set(xpos,  0, 0.0f, 1.0f );
    v[0].color = color;
    v[1].color = color;
    v[2].color = color;
    v[3].color = color;

	Renderer::Set_Shader(PlayerColorShader);
	VertexMaterialClass *vmat=VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	Renderer::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	Renderer::Apply_Render_State_Changes();	//force update all render states

	LPDIRECT3DDEVICE8 m_pDev=DX8Wrapper::_Get_D3D_Device8();

	if (!m_pDev && !Renderer::Has_Shader_Pipeline())
		return;	//need device to render anything.

	//draw polygons like this is very inefficient but for only 2 triangles, it's
	//not worth bothering with index/vertex buffers.
	Renderer::Set_Vertex_Shader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);

	// Set stencil states
	Renderer::Set_Stencil_Enable(true);
	Renderer::Set_Depth_Test_Enable(true);
	DWORD	oldColorWriteEnable=0x12345678;
	if (clear)
	{
		//we want to clear the stencil buffer to some known value wherever a player index is stored
		Int occludedMask=TheW3DShadowManager->getStencilShadowMask();
		Renderer::Set_Stencil_Ref(0x80808080);
		Renderer::Set_Stencil_Mask(occludedMask);	//isolate bits containing occluder|playerIndex
		Renderer::Set_Stencil_Write_Mask(0xffffffff);
		Renderer::Set_Stencil_Compare(RenderCompare_Less);	//only draw to pixels that match the reference value
		Renderer::Set_Stencil_ZFail_Op(RenderStencilOp_Replace);
		Renderer::Set_Stencil_Pass_Op(RenderStencilOp_Replace);	//pixels which had occluded player colors, get MSB set.
		Renderer::Set_Stencil_Fail_Op(RenderStencilOp_Zero);	//pixels which had no occluded player colors are cleared.
		Renderer::Set_Depth_Compare(RenderCompare_Never);	//fail all access to the frame buffer to improve memory bandwidth

		//disable writes to color buffer
		if (Renderer::Supports_Color_Write_Mask())
		{
			oldColorWriteEnable = Renderer::Get_Color_Write_Mask();
			Renderer::Set_Color_Write_Mask(RenderColorWrite_None);
		}
		else
		{
			//device does not support disabling writes to color buffer so fake it through alpha blending
			Renderer::Set_Alpha_Blend_Enable(true);
			Renderer::Set_Blend_Factors(RenderBlend_Zero, RenderBlend_One);
		}
	}
	else
	{
		Renderer::Set_Stencil_Ref(stencilRef);
		Renderer::Set_Stencil_Mask(0xffffffff);
		Renderer::Set_Stencil_Write_Mask(0xffffffff);
		Renderer::Set_Stencil_Compare(RenderCompare_Equal);
		Renderer::Set_Stencil_ZFail_Op(RenderStencilOp_Keep);
		Renderer::Set_Stencil_Pass_Op(RenderStencilOp_Keep);
		Renderer::Set_Stencil_Fail_Op(RenderStencilOp_Keep);

		//Make occluded pixels transparent
		Renderer::Set_Alpha_Blend_Enable(true);
		Renderer::Set_Blend_Factors(RenderBlend_SrcAlpha, RenderBlend_InvSrcAlpha);
	}

	if (Renderer::Is_Triangle_Draw_Enabled())
	{
		if (Renderer::Has_Shader_Pipeline())
		{
			Renderer::Begin_Effect_Overlay();

			Matrix4x4 view,proj;
			Matrix4x4 identity(true);

			Renderer::Get_Transform(RenderTransform_View,view);
			Renderer::Get_Transform(RenderTransform_Projection,proj);
			Renderer::Set_World_Identity();
			Renderer::Set_View_Identity();
			Renderer::Set_Transform(RenderTransform_Projection,identity);

			const Real displayHalfWidth = (Real)TheDisplay->getWidth() * 0.5f;
			const Real displayHalfHeight = (Real)TheDisplay->getHeight() * -0.5f;

			DynamicVBAccessClass vb(BUFFER_TYPE_DYNAMIC_DX8,dynamic_fvf_type,4);
			{
				DynamicVBAccessClass::WriteLockClass lock(&vb);
				VertexFormatXYZNDUV2 *verts=lock.Get_Formatted_Vertex_Array();
				if (verts != nullptr)
				{
					for (Int i=0; i<4; i++)
					{
						verts[i].x=(v[i].p.X / displayHalfWidth) - 1.0f;
						verts[i].y=(v[i].p.Y / displayHalfHeight) + 1.0f;
						verts[i].z=0.0f;
						verts[i].nx=0.0f;
						verts[i].ny=0.0f;
						verts[i].nz=1.0f;
						verts[i].diffuse=v[i].color;
						verts[i].u1=0.0f;
						verts[i].v1=0.0f;
						verts[i].u2=0.0f;
						verts[i].v2=0.0f;
					}
				}
			}

			DynamicIBAccessClass ib(BUFFER_TYPE_DYNAMIC_DX8,6);
			{
				DynamicIBAccessClass::WriteLockClass lock(&ib);
				unsigned short *indices=lock.Get_Index_Array();
				if (indices != nullptr)
				{
					indices[0]=0;
					indices[1]=1;
					indices[2]=2;
					indices[3]=2;
					indices[4]=1;
					indices[5]=3;
				}
			}

			Renderer::Set_Vertex_Buffer(vb);
			Renderer::Set_Index_Buffer(ib,0);
			Renderer::Draw_Triangles(0,2,0,4);
			Renderer::Set_Transform(RenderTransform_View,view);
			Renderer::Set_Transform(RenderTransform_Projection,proj);

			Renderer::End_Effect_Overlay();
		}
		else
		{
			m_pDev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(_TRANSLITVERTEX));
		}
	}

	// turn off the stencil buffer
	Renderer::Set_Stencil_Enable(false);
	Renderer::Set_Alpha_Blend_Enable(false);	//restore shader state
	Renderer::Set_Blend_Factors(RenderBlend_One, RenderBlend_Zero);
	Renderer::Set_Depth_Compare(RenderCompare_Always);

	if (oldColorWriteEnable != 0x12345678)
		Renderer::Set_Color_Write_Mask(oldColorWriteEnable);

}

#define MAX_VISIBLE_OCCLUDED_PLAYER_OBJECTS	512 //maximum number of occluded objects permitted per player
void RTS3DScene::flushOccludedObjectsIntoStencil(RenderInfoClass & rinfo)
{
	RenderObjClass *robj;
	Drawable *draw;
	RenderObjClass *playerObjects[MAX_PLAYER_COUNT][MAX_VISIBLE_OCCLUDED_PLAYER_OBJECTS];
	RenderObjClass **lastPlayerObject[MAX_PLAYER_COUNT];
	Int playerColorIndex[MAX_PLAYER_COUNT];
	Int visiblePlayerColors[MAX_PLAYER_COUNT];	///<color assigned to each of the visible players
	Int numObjects;
	Vector3 hsv,rgb;

	Int usedPlayerColorIndex=1;
	Int numVisiblePlayerColors=0;

	//Clear pointers into temporary arrays where each player's objects will be stored.
	//We do this so that all objects are sorted by color which reduces the number of
	//state changes needed when drawing them.
	for (Int i=0; i<MAX_PLAYER_COUNT; i++)
	{
		lastPlayerObject[i]=&playerObjects[i][0];
		playerColorIndex[i]=-1;
	}

	//Assume no player colors are visible and all stencil bits are free for use by shadows.
	TheW3DShadowManager->setStencilShadowMask(0);

	const Int localPlayerIndex = rts::getObservedOrLocalPlayerIndex_Safe();

	if (m_numPotentialOccludees && m_numPotentialOccluders)
	{
		//bucket sort all possibly occluded objects by player index/color.
		Int k=0;
		for (; k<m_numPotentialOccludees; k++)
		{
			robj=m_potentialOccludees[k];

			draw = ((DrawableInfo *)robj->Get_User_Data())->m_drawable;
			Object *object=draw->getObject();

			Int index=object->getControllingPlayer()->getPlayerIndex();

			if ((lastPlayerObject[index]-&playerObjects[index][0]) >= MAX_VISIBLE_OCCLUDED_PLAYER_OBJECTS)
			{
				DEBUG_CRASH(("Exceeded Maximum Number of potentially occluded models"));
				continue;
			}

			*lastPlayerObject[index] = robj;
			lastPlayerObject[index]++;	//increment to next object
		}

		Renderer::Set_Stencil_Enable(true);
		Renderer::Set_Depth_Test_Enable(true);
		Renderer::Set_Stencil_Mask(0xffffffff);
		Renderer::Set_Stencil_Write_Mask(0xffffffff);
		//Always store player index into stencil unless it is occluded by another
		//player's potentially occluded objects.
		Renderer::Set_Stencil_Compare(RenderCompare_Always);
		Renderer::Set_Stencil_ZFail_Op(RenderStencilOp_Keep);
		Renderer::Set_Stencil_Fail_Op(RenderStencilOp_Keep);
		Renderer::Set_Stencil_Pass_Op(RenderStencilOp_Replace);

		//Find out which player indices are actually used and remap them to
		//a color index.  Render all objects using the same color index at once.
		//We render potential occludees first because this allows them to z-sort correctly
		//when they are behind an occluder.
		for (k=0; k<MAX_PLAYER_COUNT; k++)
		{
			if ((numObjects=lastPlayerObject[k]-&playerObjects[k][0]) != 0)
			{
				//this player has some objects so draw them using his color index.
				if (playerColorIndex[k]==-1)	//color index not assigned yet?
				{
					//assign a new color index to this player
					playerColorIndex[k]=playerIndexToColorIndex(usedPlayerColorIndex++);
					//assign a color to this index by copying it from the controlling player
					//of all objects in this list.
					draw = ((DrawableInfo *)playerObjects[k][0]->Get_User_Data())->m_drawable;
					Object *object=draw->getObject();

					Int color=object->getControllingPlayer()->getPlayerColor();
					RGB_To_HSV(hsv,Vector3(((color>>16)&0xff)/255.0f,((color>>8)&0xff)/255.0f,(color &0xff)/255.0f));
					hsv.Z*=TheGlobalData->m_occludedLuminanceScale;
					HSV_To_RGB(rgb,hsv);
					visiblePlayerColors[numVisiblePlayerColors++]=DX8Wrapper::Convert_Color(rgb,0.5f);
				}

				Int thisPlayerColorIndex=playerColorIndex[k];

				//Store this object's color index into bits 3-6 of stencil buffer
				Renderer::Set_Stencil_Ref(thisPlayerColorIndex<<3);

				//Render all of this player's objects for which we care when they are occluded.
				RenderObjClass **renderList=&playerObjects[k][0];
				for (Int j=0; j<numObjects; j++)
				{
					DrawableInfo *drawInfo=((DrawableInfo *)(*renderList)->Get_User_Data());
					if (drawInfo->m_flags & DrawableInfo::ERF_IS_TRANSLUCENT)
					{
						// TheSuperHackers @info This only draws the occlusion of translucent objects.
						TheDX8MeshRenderer.Flush();	//render all the submitted meshes using current stencil function
						SHD_FLUSH;
						//Disable writing to color buffer since translucent objects are rendered at end of frame.
						Renderer::Set_Stencil_Compare(RenderCompare_Never);	//never allow frame buffer writes.
						Renderer::Set_Stencil_Fail_Op(RenderStencilOp_Replace);	//always replace existing stencil value
						renderOneObject(rinfo, (*renderList), localPlayerIndex);
						TheDX8MeshRenderer.Flush();	//render all the submitted meshes using current stencil function
						SHD_FLUSH;
						Renderer::Set_Stencil_Fail_Op(RenderStencilOp_Keep);
						Renderer::Set_Stencil_Compare(RenderCompare_Always);
					}
					else
					{
						renderOneObject(rinfo, (*renderList), localPlayerIndex);
					}
					renderList++;	//advance to next object
				}

				TheDX8MeshRenderer.Flush();	//render all the submitted meshes using current stencil function
			}
		}
		//Stencil buffer is now filled with color indices of potentially occluded objects.  We now draw
		//non-occluder or occludee objects such as small rocks, shrubs, etc. which we don't care about
		//but need to render here so that they don't interfere with building occlusion.
		Renderer::Set_Stencil_Enable(false);	//these objects are not stored in stencil
		RenderObjClass **nonOccluderOrOccludeeList=m_nonOccludersOrOccludees;
		for (k=0; k<m_numNonOccluderOrOccludee; k++)
		{
			renderOneObject(rinfo, (*nonOccluderOrOccludeeList), localPlayerIndex);
			nonOccluderOrOccludeeList++;	//advance to next one
		}
		TheDX8MeshRenderer.Flush();	//render all the submitted meshes using current stencil function

		//Stencil buffer is now filled with color indices of potentially occluded objects.  We now draw
		//occluder objects so they cover up and modify stencil MSB wherever they are in front of other objects.
		Renderer::Set_Stencil_Enable(true);
		Renderer::Set_Depth_Test_Enable(true);
		Renderer::Set_Stencil_Ref(0xffffffff);
		Renderer::Set_Stencil_Mask(0xffffffff);	//isolate lowest player color
		Renderer::Set_Stencil_Write_Mask(0x80);	//only write to MSB
		Renderer::Set_Stencil_Compare(RenderCompare_Always);	//check if player colors stored in pixel
		Renderer::Set_Stencil_ZFail_Op(RenderStencilOp_Keep);
		Renderer::Set_Stencil_Fail_Op(RenderStencilOp_Keep);
		Renderer::Set_Stencil_Pass_Op(RenderStencilOp_Replace);

		//Render all potential occluders on top of already rendered potential occludees.
		RenderObjClass **occluderList=m_potentialOccluders;
		for (k=0; k<m_numPotentialOccluders; k++)
		{
			renderOneObject(rinfo, (*occluderList), localPlayerIndex);
			occluderList++;	//advance to next one
		}

		TheDX8MeshRenderer.Flush();	//render all the submitted meshes using current stencil function

		//We now have a stencil buffer where pixels that are occluded have a bit pattern of 1INDX000.
		//INDX contains the occluded player's color index.  We walk through all the player colors and
		//draw them wherever the stencil matches the color's index.
		Int usedPlayerColorBits=0;
		for (k=0; k<numVisiblePlayerColors; k++)
		{
			Int color=visiblePlayerColors[k];
			Int stencilRef=(playerIndexToColorIndex(k+1)<<3)|0x80;
			renderStenciledPlayerColor(color,stencilRef);
			usedPlayerColorBits |= stencilRef;	//keep track of all bits used for occlusion/player colors.
		}

		TheW3DShadowManager->setStencilShadowMask(usedPlayerColorBits);
		if (numVisiblePlayerColors >= 8 && TheGlobalData->m_useShadowVolumes)
		{
			//for cases where we have 8 or more visible players, we're only left with 3 bits to store
			//stencil shadows.  That's probably not enough since it will only allow 7 overlapping shadows.
			//So we clear the stencil buffer, leaving only the MSB set on any occluded player pixels so that
			//shadow code knows not to overwrite these pixels.
			renderStenciledPlayerColor(0,0, TRUE);
			TheW3DShadowManager->setStencilShadowMask(0x80808080);	//msb indicates occluded player pixels so ignore it when filling screen with shadow
		}

		Renderer::Set_Stencil_Enable(false);
	}
	else
	if (m_numNonOccluderOrOccludee || m_numPotentialOccluders || m_numPotentialOccludees)
	{
		//no occluded objects so don't need to render anything special.  Just draw the queued up
		//objects like normal because they were skipped in the main scene traversal.

		RenderObjClass **occludeeList=m_potentialOccludees;
		Int k=0;
		for (; k<m_numPotentialOccludees; k++)
		{
			// TheSuperHackers @bugfix xezon 18/10/2025 No longer draws translucent objects
			// as non-translucent ones here. They are drawn in another pass.
			DrawableInfo *drawInfo = static_cast<DrawableInfo *>((*occludeeList)->Get_User_Data());
			if ((drawInfo->m_flags & DrawableInfo::ERF_IS_TRANSLUCENT) == 0)
			{
				renderOneObject(rinfo, (*occludeeList), localPlayerIndex);
			}
			occludeeList++;	//advance to next one
		}

		RenderObjClass **occluderList=m_potentialOccluders;
		for (k=0; k<m_numPotentialOccluders; k++)
		{
			renderOneObject(rinfo, (*occluderList), localPlayerIndex);
			occluderList++;	//advance to next one
		}

		RenderObjClass **nonOccluderOrOccludeeList=m_nonOccludersOrOccludees;
		for (k=0; k<m_numNonOccluderOrOccludee; k++)
		{
			renderOneObject(rinfo, (*nonOccluderOrOccludeeList), localPlayerIndex);
			nonOccluderOrOccludeeList++;	//advance to next one
		}
		TheDX8MeshRenderer.Flush();	//render all the submitted meshes using current stencil function
	}

	//Reset scene ambient because we sometimes mess around with it to make objects
	//glow, etc. when processing drawables.  This is a good place to do it because this
	//function gets called right after we flush regular render objects.
#if defined(GGC_RENDER_BACKEND_BGFX)
	// GenOnline @bugfix bobtista 13/12/2026 The legacy render state cache is never written on bgfx and would drop a black ambient.
	Renderer::Set_Ambient(this->Get_Ambient_Light());
#else
	DX8Wrapper::Set_DX8_Render_State(D3DRS_AMBIENT,DX8Wrapper::Convert_Color(this->Get_Ambient_Light(),0.0f));
#endif
}

/*Version which does not require stencil buffer*/
void RTS3DScene::flushOccludedObjects(RenderInfoClass & rinfo)
{
	RenderObjClass *robj;
	Drawable *draw;

	TheW3DShadowManager->setStencilShadowMask(0);

	if (m_occludedObjectsCount)
	{
		const Int localPlayerIndex = rts::getObservedOrLocalPlayerIndex_Safe();

		if (Renderer::Has_Stencil())	//just in case we have shadows, disable them over occluded pixels.
		{
			//Set all stencil pixels of potentially occluded objects to 128.
			Renderer::Set_Stencil_Enable(true);
			Renderer::Set_Depth_Test_Enable(true);
			Renderer::Set_Stencil_Ref(128);
			Renderer::Set_Stencil_Mask(0xffffffff);
			Renderer::Set_Stencil_Write_Mask(0xffffffff);
			Renderer::Set_Stencil_ZFail_Op(RenderStencilOp_Keep);
			Renderer::Set_Stencil_Fail_Op(RenderStencilOp_Keep);
			Renderer::Set_Stencil_Pass_Op(RenderStencilOp_Replace);
			Renderer::Set_Stencil_Compare(RenderCompare_Always);
		}

		//First draw all the solid colored models
		///@todo: Optimize this so that the extra passes don't actually install the material since it's all the same.
		rinfo.Push_Override_Flags(RenderInfoClass::RINFO_OVERRIDE_ADDITIONAL_PASSES_ONLY);	//disable textures
		Int i=0;
		for (; i<m_occludedObjectsCount; i++)
		{
			robj=m_potentialOccludees[i];

			draw = ((DrawableInfo *)robj->Get_User_Data())->m_drawable;
			Object *object=draw->getObject();

			Int index=object->getControllingPlayer()->getPlayerIndex();

			rinfo.Push_Material_Pass(m_occludedMaterialPass[index]);
			robj->Render(rinfo);
			rinfo.Pop_Material_Pass();
		}
		rinfo.Pop_Override_Flags();
		TheDX8MeshRenderer.Flush();

		//Now draw the normal models so they cover up the colored models on any pixels that

		//Now draw the normal models so they cover up the colored models on any pixels that
		//Normal models will clear stencil value from 128 back to 0 where the object pixels are
		//not occluded but will leave  128 in stencil where still occluded.
		if (Renderer::Has_Stencil())
			Renderer::Set_Stencil_Ref(0);

		for (i=0; i<m_occludedObjectsCount; i++)
		{
			robj=m_potentialOccludees[i];
			renderOneObject(rinfo, robj, localPlayerIndex);//WW3D::Render(*robj,rinfo);
		}

		//Flush all the submitted translucent objects.
		TheDX8MeshRenderer.Flush();
		m_occludedObjectsCount = 0;
		Renderer::Set_Stencil_Enable(false);
		TheW3DShadowManager->setStencilShadowMask(0x80808080);	//upper MSB always contains flag indicating occluded player color.
	}

	//Reset scene ambient because we sometimes mess around with it to make objects
	//glow, etc. when processing drawables.  This is a good place to do it because this
	//function gets called right after we flush regular render objects.
#if defined(GGC_RENDER_BACKEND_BGFX)
	// GenOnline @bugfix bobtista 13/12/2026 The legacy render state cache is never written on bgfx and would drop a black ambient.
	Renderer::Set_Ambient(this->Get_Ambient_Light());
#else
	DX8Wrapper::Set_DX8_Render_State(D3DRS_AMBIENT,DX8Wrapper::Convert_Color(this->Get_Ambient_Light(),0.0f));
#endif
}

void RTS3DScene::flushTranslucentObjects(RenderInfoClass & rinfo)
{
	RenderObjClass *robj;
	Drawable *draw;

	if (m_translucentObjectsCount)
	{
		const Int localPlayerIndex = rts::getObservedOrLocalPlayerIndex_Safe();

		for (Int i=0; i<m_translucentObjectsCount; i++)
		{
			robj=m_translucentObjectsBuffer[i];
			draw = ((DrawableInfo *)robj->Get_User_Data())->m_drawable;

			rinfo.alphaOverride = draw->getEffectiveOpacity();

			renderOneObject(rinfo, robj, localPlayerIndex);//WW3D::Render(*robj,rinfo);
		}

		//Flush all the submitted translucent objects.
		TheDX8MeshRenderer.Flush();
		WW3D::Render_And_Clear_Static_Sort_Lists(rinfo);	//draws things like water
		rinfo.alphaOverride = 1.0f;	//disable forced alpha
		m_translucentObjectsCount = 0;
	}

	//Reset scene ambient because we sometimes mess around with it to make objects
	//glow, etc. when processing drawables.  This is a good place to do it because this
	//function gets called right after we flush regular render objects.
#if defined(GGC_RENDER_BACKEND_BGFX)
	// GenOnline @bugfix bobtista 13/12/2026 The legacy render state cache is never written on bgfx and would drop a black ambient.
	Renderer::Set_Ambient(this->Get_Ambient_Light());
#else
	DX8Wrapper::Set_DX8_Render_State(D3DRS_AMBIENT,DX8Wrapper::Convert_Color(this->Get_Ambient_Light(),0.0f));
#endif
}

//=============================================================================
// RTS3DScene::addDynamicLight
//=============================================================================
/** Adds a dynamic light. */
//=============================================================================
void RTS3DScene::addDynamicLight(W3DDynamicLight * obj)
{
	m_dynamicLightList.Add(obj);
	UpdateList.Add(obj);
}

//=============================================================================
// RTS3DScene::addDynamicLight
//=============================================================================
/** Adds a dynamic light. */
//=============================================================================
W3DDynamicLight * RTS3DScene::getADynamicLight()
{
	RefRenderObjListIterator dynaLightIt(&m_dynamicLightList);
	W3DDynamicLight *pLight;
	for (dynaLightIt.First(); !dynaLightIt.Is_Done(); dynaLightIt.Next())
	{
		pLight = (W3DDynamicLight*)dynaLightIt.Peek_Obj();
		if (!pLight->isEnabled()) {
			// TheSuperHackers @bugfix bobtista 17/07/2026 Reset the shadow-related fields on
			// recycle. The nuke/beam shadow producers set them but other claimants (police
			// coplight, searchlights) only fill color/position, so a recycled ex-shadow light
			// stayed excluded from every light environment and competed for a shadow slot.
			pLight->setCastsShadows(false);
			pLight->setExcludeFromLightEnv(false);
			pLight->setShadowBias(0.0f);
			pLight->setShadowStrength(0.0f);
			pLight->setEnabled(true);
			return(pLight);
		}
	}
	pLight = NEW_REF(W3DDynamicLight, ());
	addDynamicLight( pLight );
	pLight->Release_Ref();
	pLight->setEnabled(true);
	return(pLight);
}

//=============================================================================
// RTS3DScene::getStrongestShadowCastingDynamicLight
//=============================================================================
// TheSuperHackers @feature bobtista 23/06/2026 Returns the brightest enabled CastsShadows
// dynamic light (by current diffuse magnitude), or NULL. Drives the single point-shadow map.
//=============================================================================
W3DDynamicLight * RTS3DScene::getStrongestShadowCastingDynamicLight(const W3DDynamicLight *exclude)
{
	W3DDynamicLight *best = NULL;
	Real bestMag = 0.0f;
	RefRenderObjListIterator dynaLightIt(&m_dynamicLightList);
	for (dynaLightIt.First(); !dynaLightIt.Is_Done(); dynaLightIt.Next())
	{
		W3DDynamicLight *light = (W3DDynamicLight *)dynaLightIt.Peek_Obj();
		if (light == NULL || light == exclude || !light->isEnabled() || !light->getCastsShadows())
		{
			continue;
		}
		Vector3 diffuse;
		light->Get_Diffuse(&diffuse);
		const Real mag = diffuse.X + diffuse.Y + diffuse.Z;
		if (mag > bestMag)
		{
			bestMag = mag;
			best = light;
		}
	}
	return best;
}

#if defined(GGC_RENDER_BACKEND_BGFX)
// TheSuperHackers @feature bobtista 23/06/2026 Engine accessor mirroring the GGC_GetBgfx* family:
// the bgfx backend (Core) calls this to find the strongest shadow-casting dynamic light in the live
// scene so it can render a perspective shadow map from that light's POV. Fills outPosRange with the
// light's world position (xyz) and far-attenuation range (w), and outDiffuseBias with its current
// diffuse magnitude (x) and shadow bias (y). Returns 1 when an active caster light exists, 0 otherwise.
// TheSuperHackers @bugfix bobtista 15/07/2026 The persistent tracking light (particle-cannon
// beam) always owns the primary slot when it is an active caster. Picking purely by brightness
// let a transient flash pulse steal the slot for its 8-frame life, flickering the beam's cast
// shadows every flash.
static W3DDynamicLight * ggcGetPrimaryPointShadowLight(RTS3DScene *scene)
{
	W3DDisplay *display = static_cast<W3DDisplay *>(TheDisplay);
	if (display != NULL)
	{
		W3DDynamicLight *tracking = display->getTrackingLight();
		if (tracking != NULL && tracking->isEnabled() && tracking->getCastsShadows())
		{
			return tracking;
		}
	}
	return scene->getStrongestShadowCastingDynamicLight();
}

// TheSuperHackers @tweak bobtista 09/08/2026 outIsTrackingLight reports whether the light is the
// persistent particle-cannon tracking light rather than a transient blast light, so the backend can
// keep the beam's hand-tuned scene dim while scaling a nuke's dim to the size of its own light.
extern "C" int GGC_GetBgfxPointShadowLight(float * outPosRange, float * outDiffuseBias, float * outShadowStrength,
	int * outIsTrackingLight)
{
	if (outIsTrackingLight != NULL)
	{
		*outIsTrackingLight = 0;
	}
	RTS3DScene *scene = W3DDisplay::m_3DScene;
	if (scene == NULL)
	{
		return 0;
	}
	W3DDynamicLight *light = ggcGetPrimaryPointShadowLight(scene);
	if (light == NULL)
	{
		return 0;
	}
	if (outIsTrackingLight != NULL)
	{
		W3DDisplay *display = static_cast<W3DDisplay *>(TheDisplay);
		*outIsTrackingLight = (display != NULL && display->isTrackingLight(light)) ? 1 : 0;
	}

	const Vector3 pos = light->Get_Position();
	double farStart = 0.0;
	double farEnd = 0.0;
	light->Get_Far_Attenuation_Range(farStart, farEnd);
	Vector3 diffuse;
	light->Get_Diffuse(&diffuse);

	if (outPosRange != NULL)
	{
		outPosRange[0] = pos.X;
		outPosRange[1] = pos.Y;
		outPosRange[2] = pos.Z;
		outPosRange[3] = static_cast<float>(farEnd);
	}
	// outDiffuseBias: rgb = the light's current diffuse colour (drives the dedicated
	// shadowed point-light term in fs_uber), w = shadow depth bias.
	if (outDiffuseBias != NULL)
	{
		outDiffuseBias[0] = diffuse.X;
		outDiffuseBias[1] = diffuse.Y;
		outDiffuseBias[2] = diffuse.Z;
		outDiffuseBias[3] = light->getShadowBias();
	}
	// Per-light shadow strength: 0 = glow only (no shadow map), >0 = casts a shadow that darkens
	// occluded surfaces by that amount. Lets a nuke shadow and a particle-cannon glow coexist.
	if (outShadowStrength != NULL)
	{
		*outShadowStrength = light->getShadowStrength();
	}
	return 1;
}

// TheSuperHackers @feature bobtista 14/07/2026 Second-strongest shadow-casting dynamic light for
// the second point-shadow slot: transient lightning-flash pulses cast their own brief shadow
// while the beam's primary shadow stays put. Same output layout as GGC_GetBgfxPointShadowLight.
extern "C" int GGC_GetBgfxPointShadowLight2(float * outPosRange, float * outDiffuseBias, float * outShadowStrength)
{
	RTS3DScene *scene = W3DDisplay::m_3DScene;
	if (scene == NULL)
	{
		return 0;
	}
	W3DDynamicLight *first = ggcGetPrimaryPointShadowLight(scene);
	if (first == NULL)
	{
		return 0;
	}
	// TheSuperHackers @bugfix bobtista 16/07/2026 Reserve the two shadow slots for the persistent
	// beam tracking lights so both cannons cast stable shadows simultaneously (no snap/promotion).
	// A transient flash pulse only takes slot 2 when there is no second beam - otherwise a pulse
	// brighter than the second beam would displace it for a frame, snapping that shadow's
	// direction and reading as glitching.
	W3DDisplay *display = static_cast<W3DDisplay *>(TheDisplay);
	W3DDynamicLight *light = (display != NULL) ? display->getTrackingLight(first) : NULL;
	if (light == NULL)
	{
		light = scene->getStrongestShadowCastingDynamicLight(first);
	}
	if (light == NULL)
	{
		return 0;
	}

	const Vector3 pos = light->Get_Position();
	double farStart = 0.0;
	double farEnd = 0.0;
	light->Get_Far_Attenuation_Range(farStart, farEnd);
	Vector3 diffuse;
	light->Get_Diffuse(&diffuse);

	if (outPosRange != NULL)
	{
		outPosRange[0] = pos.X;
		outPosRange[1] = pos.Y;
		outPosRange[2] = pos.Z;
		outPosRange[3] = static_cast<float>(farEnd);
	}
	if (outDiffuseBias != NULL)
	{
		outDiffuseBias[0] = diffuse.X;
		outDiffuseBias[1] = diffuse.Y;
		outDiffuseBias[2] = diffuse.Z;
		outDiffuseBias[3] = light->getShadowBias();
	}
	if (outShadowStrength != NULL)
	{
		// TheSuperHackers @bugfix bobtista 16/07/2026 Only persistent beam lights darken their
		// occluded surfaces (matching the primary slot, so a second cannon's shadows exist from
		// ignition instead of popping in on promotion). Transient flash pulses stay adds-only:
		// their shadows read as the absence of the brightening, never active darkness.
		W3DDisplay *display = static_cast<W3DDisplay *>(TheDisplay);
		const Bool isBeam = (display != NULL && display->isTrackingLight(light));
		*outShadowStrength = isBeam ? light->getShadowStrength() : 0.0f;
	}
	return 1;
}
#endif

//=============================================================================
// RTS3DScene::removeDynamicLight
//=============================================================================
/** Removes a dynamic light. */
//=============================================================================
void RTS3DScene::removeDynamicLight(W3DDynamicLight * obj)
{
	m_dynamicLightList.Remove(obj);
}

//=============================================================================
// RTS3DScene::doRender
//=============================================================================
/** Render the scene */
//=============================================================================
void RTS3DScene::doRender( CameraClass * cam )
{
	m_camera = cam;
	DRAW();
	m_camera = nullptr;

}

//=============================================================================
// RTS3DScene::draw
//=============================================================================
/** Customized render for the 2d scene management */
//=============================================================================
void RTS3DScene::draw()
{
	if (m_camera == nullptr) {
		DEBUG_CRASH(("Null m_camera in RTS3DScene::draw"));
		return;
	}
	WW3D::Render( this, m_camera );
}


///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

//=============================================================================
// RTS2DScene::RTS2DScene
//=============================================================================
/** */
//=============================================================================
RTS2DScene::RTS2DScene()
{
	setName("RTS2DScene");
	m_status = NEW_REF( W3DStatusCircle, () );
	Add_Render_Object( m_status );
}

//=============================================================================
// RTS2DScene::~RTS2DScene
//=============================================================================
/** */
//=============================================================================
RTS2DScene::~RTS2DScene()
{
	this->Remove_Render_Object(m_status);
	REF_PTR_RELEASE(m_status);
}

//=============================================================================
// RTS2DScene::Custimized_Render
//=============================================================================
/** Customized render for the 2d scene management */
//=============================================================================
void RTS2DScene::Customized_Render( RenderInfoClass &rinfo )
{
	// call simple scene class renderer
	SimpleSceneClass::Customized_Render( rinfo );
}

//=============================================================================
// RTS2DScene::doRender
//=============================================================================
/** Render the scene */
//=============================================================================
void RTS2DScene::doRender( CameraClass * cam )
{
	m_camera = cam;
	DRAW();
	m_camera = nullptr;
}

//=============================================================================
// RTS2DScene::draw
//=============================================================================
/** Customized render for the 2d scene management */
//=============================================================================
void RTS2DScene::draw()
{
	if (m_camera == nullptr) {
		DEBUG_CRASH(("Null m_camera in RTS2DScene::draw"));
		return;
	}
	WW3D::Render( this, m_camera );
}



///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

//=============================================================================
// RTS3DInterfaceScene::RTS3DInterfaceScene
//=============================================================================
/** */
//=============================================================================
RTS3DInterfaceScene::RTS3DInterfaceScene()
{
}

//=============================================================================
// RTS3DInterfaceScene::~RTS3DInterfaceScene
//=============================================================================
/** */
//=============================================================================
RTS3DInterfaceScene::~RTS3DInterfaceScene()
{
}

//=============================================================================
// RTS3DInterfaceScene::Custimized_Render
//=============================================================================
/** Customized render for the 3d interface scene management */
//=============================================================================
void RTS3DInterfaceScene::Customized_Render( RenderInfoClass &rinfo )
{
	// call simple scene class renderer
	SimpleSceneClass::Customized_Render( rinfo );
}



/// The following is an :archive" of a partial attempt at detecting the mapshroud hack
/*
 *

void RTS3DScene::Visibility_Check(CameraClass * camera)
{
#ifdef DIRTY_CONDITION_FLAGS
	StDrawableDirtyStuffLocker lockDirtyStuff;
#endif

	RefRenderObjListIterator it(&RenderList);
	DrawableInfo *drawInfo = nullptr;
	Drawable	*draw = nullptr;
	RenderObjClass * robj;

	m_numPotentialOccluders=0;
	m_numPotentialOccludees=0;
	m_translucentObjectsCount=0;
	m_numNonOccluderOrOccludee=0;

	Int currentFrame=0;
	if (TheGameLogic) currentFrame = TheGameLogic->getFrame();
	if (currentFrame <= TheGlobalData->m_defaultOcclusionDelay)
		currentFrame = TheGlobalData->m_defaultOcclusionDelay+1;	//make sure occlusion is enabled when game starts (frame 0).


	if (ShaderClass::Is_Backface_Culling_Inverted())
	{
		//we are rendering reflections
		///@todo: Have better flag to detect reflection pass

		// Loop over all top-level RenderObjects in this scene. If the bounding sphere is not in front
		// of all the frustum planes, it is invisible.
		for (it.First(); !it.Is_Done(); it.Next()) {

			robj = it.Peek_Obj();

			draw=nullptr;
			drawInfo = (DrawableInfo *)robj->Get_User_Data();
			if (drawInfo)
				draw=drawInfo->m_drawable;

			if( draw )
			{
				if (robj->Is_Force_Visible()) {
					robj->Set_Visible(true);
				} else {
					robj->Set_Visible(draw->getDrawsInMirror() && !camera->Cull_Sphere(robj->Get_Bounding_Sphere()));
				}
			}
			else
			{
				//perform normal culling on non-drawables
				if (robj->Is_Force_Visible()) {
					robj->Set_Visible(true);
				} else {
					robj->Set_Visible(!camera->Cull_Sphere(robj->Get_Bounding_Sphere()));
				}
			}
		}
	}
	else
	{

		// Loop over all top-level RenderObjects in this scene. If the bounding sphere is not in front
		// of all the frustum planes, it is invisible.
		for (it.First(); !it.Is_Done(); it.Next()) {

			robj = it.Peek_Obj();

			if (robj->Is_Force_Visible()) {
				robj->Set_Visible(true);
			} else if (robj->Is_Hidden()) {
				robj->Set_Visible(false);
			} else {

				UnsignedByte isVisible = 0;


        //Cheater Foil
        isVisible |= (UnsignedByte)(camera->Cull_Sphere(robj->Get_Bounding_Sphere()) == FALSE);
        isVisible |= (UnsignedByte)(draw->isDrawableEffectivelyHidden());
        isVisible |= (draw->getFullyObscuredByShroudWithCheatSpy());
				robj->Set_VisibleWithCheatSpy(isVisible);
				if (robj->Is_VisibleWithCheatSpy())//this will clear for the bit set above

				{
					//need to keep track of occluders and ocludees for subsequent code.
					drawInfo = (DrawableInfo *)robj->Get_User_Data();
					if (drawInfo && (draw=drawInfo->m_drawable) != nullptr)
					{

//            now handled above in the cheater foil <<<<<<<<<<<<
//						if (draw->isDrawableEffectivelyHidden() || draw->getFullyObscuredByShroud())
//						{	robj->Set_Visible(false);
//							continue;
//						}
						//assume normal rendering.
						drawInfo->m_flags = DrawableInfo::ERF_IS_NORMAL;	//clear any rendering flags that may be in effect.


						if (draw->getEffectiveOpacity() != 1.0f && m_translucentObjectsCount < TheGlobalData->m_maxVisibleTranslucentObjects)
						{	drawInfo->m_flags |= DrawableInfo::ERF_IS_TRANSLUCENT;	//object is translucent
							m_translucentObjectsBuffer[m_translucentObjectsCount++] = robj;
						}
						if (TheGlobalData->m_enableBehindBuildingMarkers && TheGameLogic->getShowBehindBuildingMarkers())
						{
							//visible drawable. Check if it's either an occluder or occludee
							if (draw->isKindOf(KINDOF_STRUCTURE) && m_numPotentialOccluders < TheGlobalData->m_maxVisibleOccluderObjects)
							{
								//object which could occlude other objects that need to be visible.
								//Make sure this object is not translucent so it's not rendered twice (from m_potentialOccluders and m_translucentObjectsBuffer)
								if (drawInfo->m_flags ^ DrawableInfo::ERF_IS_TRANSLUCENT)
									m_potentialOccluders[m_numPotentialOccluders++]=robj;
								drawInfo->m_flags |= DrawableInfo::ERF_POTENTIAL_OCCLUDER;
							}
							else
							if (draw->getObject() &&
									(draw->isKindOf(KINDOF_SCORE) || draw->isKindOf(KINDOF_SCORE_CREATE) || draw->isKindOf(KINDOF_SCORE_DESTROY) || draw->isKindOf(KINDOF_MP_COUNT_FOR_VICTORY)) &&
									(draw->getObject()->getSafeOcclusionFrame()) <= currentFrame && m_numPotentialOccludees < TheGlobalData->m_maxVisibleOccludeeObjects)
							{
								//object which could be occluded but still needs to be visible.
								//We process transucent units twice (also in m_translucentObjectsBuffer) because we need to see them when occluded.
								m_potentialOccludees[m_numPotentialOccludees++]=robj;
								drawInfo->m_flags |= DrawableInfo::ERF_POTENTIAL_OCCLUDEE;
							}
							else
							if (drawInfo->m_flags == DrawableInfo::ERF_IS_NORMAL && m_numNonOccluderOrOccludee < TheGlobalData->m_maxVisibleNonOccluderOrOccludeeObjects)
							{
								//regular object with no custom effects but still needs to be delayed to get the occlusion feature to work correctly.
								//Make sure this object is not translucent so it's not rendered twice (from m_potentialOccluders and m_translucentObjectsBuffer)
								if (drawInfo->m_flags ^ DrawableInfo::ERF_IS_TRANSLUCENT)	//make sure not translucent
									m_nonOccludersOrOccludees[m_numNonOccluderOrOccludee++]=robj;
								drawInfo->m_flags |= DrawableInfo::ERF_IS_NON_OCCLUDER_OR_OCCLUDEE;
							}
						}


					}
				}

//				robj->Set_Visible(isVisible); //now handled above in the cheater foil
			}

			///@todo: We're not using LOD yet so I disabled this code. MW
			// Also, should check how multiple passes (reflections) get along
			// with the LOD manager - we're rendering double the load it thinks we are.
			// Prepare visible objects for LOD:
			//	if (robj->Is_Really_Visible()) {
			//			robj->Prepare_LOD(*camera);
			//		}
		}
	}

   Visibility_Checked = true;
}


 *
 */

