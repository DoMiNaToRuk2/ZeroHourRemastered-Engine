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

// FILE: W3DTracerDraw.cpp ////////////////////////////////////////////////////////////////////////
// Author: Colin Day, December 2001
// Desc:   Tracer drawing
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include <stdlib.h>

#include "Common/FramePacer.h"
#include "Common/Thing.h"
#include "Common/ThingTemplate.h"
#include "Common/Xfer.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameLogic/GameLogic.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/Module/W3DTracerDraw.h"
#include "WW3D2/line3d.h"
#include "W3DDevice/GameClient/W3DScene.h"

// 0 Hour Remastered (RemasterGlowTracers)
#include "W3DDevice/GameClient/Module/W3DRemasterGlowTracersMath.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)
#include "WW3D2/camera.h"
#include "WW3D2/dx8fvf.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/Renderer.h"
#include "WW3D2/rinfo.h"
#include "WW3D2/shader.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/ww3d.h"
#include "Common/ThingFactory.h"
#include "GameClient/View.h"
#include "GameLogic/TerrainLogic.h"

bool RemasterGlowTracers_On();	// GlobalData.cpp: Options.ini RemasterGlowTracers / -remasterGlowTracers on|off

//-------------------------------------------------------------------------------------------------
// 0 Hour Remastered (RemasterGlowTracers): the soft streak of light over a tracer. One small camera-facing strip (20
// corners, 24 triangles, one draw), added to the picture after the solid things, never written to the depth buffer.
// It carries the tracer's own transform; its two ends are places along the tracer's flight line (object x).
// Drawing only: nothing here is read by the game's logic, and no random numbers are used.
//-------------------------------------------------------------------------------------------------
class W3DRemasterTracerGlow : public RenderObjClass
{
	// no W3DMPO_CODE here: that needs a pool entry in the game's memory table (MemoryInit.cpp); the plain operator new is fine

public:

	W3DRemasterTracerGlow() : m_tailX(0.0f), m_noseX(0.0f), m_hotHalf(0.0f), m_glowHalf(0.0f), m_fade(0.0f)
	{
		m_hot.r = m_hot.g = m_hot.b = 1.0f;
		m_glow = m_hot;
	}

	W3DRemasterTracerGlow(const W3DRemasterTracerGlow& src) : RenderObjClass(src), m_tailX(src.m_tailX), m_noseX(src.m_noseX),
		m_hotHalf(src.m_hotHalf), m_glowHalf(src.m_glowHalf), m_fade(src.m_fade), m_hot(src.m_hot), m_glow(src.m_glow)
	{
	}

	virtual RenderObjClass *Clone() const override { return NEW_REF(W3DRemasterTracerGlow, (*this)); }
	virtual int Get_Num_Polys() const override { return RemasterGlowTracers::INDEX_COUNT / 3; }

	virtual void Get_Obj_Space_Bounding_Sphere(SphereClass& sphere) const override
	{
		const Real reach = m_glowHalf * (1.0f + RemasterGlowTracers::NOSE_CAP);
		sphere.Center.Set(0.5f * (m_tailX + m_noseX), 0.0f, 0.0f);
		sphere.Radius = 0.5f * (m_noseX - m_tailX) + reach;
	}

	virtual void Get_Obj_Space_Bounding_Box(AABoxClass& box) const override
	{
		const Real reach = m_glowHalf * (1.0f + RemasterGlowTracers::NOSE_CAP);
		box.Center.Set(0.5f * (m_tailX + m_noseX), 0.0f, 0.0f);
		box.Extent.Set(0.5f * (m_noseX - m_tailX) + reach, reach, reach);
	}

	void setStreak(Real tailX, Real noseX, Real hotHalf, Real glowHalf, const RemasterGlowTracers::Color& hot,
		const RemasterGlowTracers::Color& glow, Real fade)
	{
		m_tailX = tailX;
		m_noseX = noseX;
		m_hotHalf = hotHalf;
		m_glowHalf = glowHalf;
		m_hot = hot;
		m_glow = glow;
		m_fade = fade;
		Invalidate_Cached_Bounding_Volumes();
	}

	virtual void Render(RenderInfoClass& rinfo) override;

	static UnsignedInt s_drawn;	///< streaks drawn so far (for the log line)

protected:

	Real m_tailX, m_noseX;				///< the streak's two ends along the tracer's flight line
	Real m_hotHalf, m_glowHalf;		///< half widths of the white-hot middle and of the whole streak
	Real m_fade;									///< the tracer's own opacity
	RemasterGlowTracers::Color m_hot, m_glow;
};

UnsignedInt W3DRemasterTracerGlow::s_drawn = 0;

void W3DRemasterTracerGlow::Render(RenderInfoClass& rinfo)
{
	if (Is_Not_Hidden_At_All() == false)
		return;

	// like a see-through classic tracer: wait for the pass that draws after the solid things
	if (WW3D::Are_Static_Sort_Lists_Enabled())
	{
		WW3D::Add_To_Static_Sort_List(this, 1);
		return;
	}

	Vector3 tail, nose;
	Matrix3D::Transform_Vector(Transform, Vector3(m_tailX, 0.0f, 0.0f), &tail);
	Matrix3D::Transform_Vector(Transform, Vector3(m_noseX, 0.0f, 0.0f), &nose);
	const Vector3 eye = rinfo.Camera.Get_Position();
	const float tailF[3] = { tail.X, tail.Y, tail.Z };
	const float noseF[3] = { nose.X, nose.Y, nose.Z };
	const float eyeF[3] = { eye.X, eye.Y, eye.Z };

	RemasterGlowTracers::Vertex corners[RemasterGlowTracers::VERTEX_COUNT];
	if (!RemasterGlowTracers::buildStreak(tailF, noseF, eyeF, m_hotHalf, m_glowHalf, m_hot, m_glow, m_fade, corners))
		return;

	// plain colour, added to the picture, depth tested but not written, both faces (the strip always faces the camera)
	ShaderClass shader = ShaderClass::_PresetAdditiveSolidShader;
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, nullptr);
	VertexMaterialClass *vm = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vm);
	REF_PTR_RELEASE(vm);

	// the corners are world places already
	Renderer::Set_Transform(RenderTransform_World, Matrix3D(true));

	DynamicVBAccessClass vb(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, RemasterGlowTracers::VERTEX_COUNT);
	{
		DynamicVBAccessClass::WriteLockClass lock(&vb);
		VertexFormatXYZNDUV2 *v = lock.Get_Formatted_Vertex_Array();
		if (!v)
			return;
		for (Int i = 0; i < RemasterGlowTracers::VERTEX_COUNT; ++i, ++v)
		{
			v->x = corners[i].x;
			v->y = corners[i].y;
			v->z = corners[i].z;
			v->nx = 0.0f;
			v->ny = 0.0f;
			v->nz = 1.0f;
			v->diffuse = corners[i].argb;
			v->u1 = v->v1 = v->u2 = v->v2 = 0.0f;
		}
	}

	DynamicIBAccessClass ib(BUFFER_TYPE_DYNAMIC_DX8, RemasterGlowTracers::INDEX_COUNT);
	{
		DynamicIBAccessClass::WriteLockClass lock(&ib);
		unsigned short *mem = lock.Get_Index_Array();
		if (!mem)
			return;
		RemasterGlowTracers::streakIndices(mem);
	}

	DX8Wrapper::Set_Vertex_Buffer(vb);
	DX8Wrapper::Set_Index_Buffer(ib, 0);
	DX8Wrapper::Draw_Triangles(0, RemasterGlowTracers::INDEX_COUNT / 3, 0, RemasterGlowTracers::VERTEX_COUNT);
	++s_drawn;
}

// The classic box's colour with the switch on: pushed towards white-hot. Off: the colour from the game's data.
static RGBColor remasterTracerCoreColor(const RGBColor& color, Bool glowOn)
{
	if (!glowOn)
		return color;
	const RemasterGlowTracers::Color in = { color.red, color.green, color.blue };
	const RemasterGlowTracers::Color hot = RemasterGlowTracers::hotColor(in);
	RGBColor out;
	out.red = hot.r;
	out.green = hot.g;
	out.blue = hot.b;
	return out;
}


///////////////////////////////////////////////////////////////////////////////////////////////////
// PUBLIC FUNCTIONS ///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTracerDraw::W3DTracerDraw( Thing *thing, const ModuleData* moduleData ) : DrawModule( thing, moduleData )
{

	// set opacity
	m_opacity = 1.0f;
	m_length = 20.0f;
	m_width = 0.5f;
	m_color.red = 0.9f;
	m_color.green = 0.8f;
	m_color.blue = 0.7f;
	m_speedInDistPerFrame = 1.0f;
	m_theTracer = nullptr;

	// 0 Hour Remastered (RemasterGlowTracers): asked once per tracer; drawing only
	m_glow = nullptr;
	m_travelled = 0.0f;
	m_glowOn = RemasterGlowTracers_On();

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTracerDraw::setTracerParms(Real speed, Real length, Real width, const RGBColor& color, Real initialOpacity)
{
	m_speedInDistPerFrame = speed;
	m_length = length;
	m_width = width;
	m_color = color;
	m_opacity = initialOpacity;
	if (m_theTracer)
	{
		Vector3 start( 0.0f, 0.0f, 0.0f );
		Vector3 stop( m_length, 0.0f, 0.0f );
		m_theTracer->Reset(start, stop, m_width);
		const RGBColor core = remasterTracerCoreColor(m_color, m_glowOn);	// 0 Hour Remastered: white-hot when glowing, else m_color itself
		m_theTracer->Re_Color(core.red, core.green, core.blue);
		m_theTracer->Set_Opacity( m_opacity );
		// these calls nuke the internal transform, so re-set it here
		m_theTracer->Set_Transform( *getDrawable()->getTransformMatrix() );
		if (m_glow)
			m_glow->Set_Transform( *getDrawable()->getTransformMatrix() );
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
W3DTracerDraw::~W3DTracerDraw()
{
	// remove tracer from the scene and delete
	if( m_theTracer )
	{
		W3DDisplay::m_3DScene->Remove_Render_Object( m_theTracer );
		REF_PTR_RELEASE( m_theTracer );
	}
	if( m_glow )
	{
		W3DDisplay::m_3DScene->Remove_Render_Object( m_glow );
		REF_PTR_RELEASE( m_glow );
	}
}

//-------------------------------------------------------------------------------------------------
void W3DTracerDraw::reactToTransformChange( const Matrix3D *oldMtx,
																							 const Coord3D *oldPos,
																							 Real oldAngle )
{
	if( m_theTracer )
		m_theTracer->Set_Transform( *getDrawable()->getTransformMatrix() );
	if( m_glow )
		m_glow->Set_Transform( *getDrawable()->getTransformMatrix() );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void W3DTracerDraw::doDrawModule(const Matrix3D* transformMtx)
{

	// create tracer
	if( m_theTracer == nullptr )
	{

		Vector3 start( 0.0f, 0.0f, 0.0f );
		Vector3 stop( m_length, 0.0f, 0.0f );

		// create tracer render object for us to manipulate
		// poolify
		const RGBColor core = remasterTracerCoreColor(m_color, m_glowOn);	// 0 Hour Remastered: white-hot when glowing, else m_color itself
		m_theTracer = NEW Line3DClass( start,
																	 stop,
																	 m_width,  // width
																	 core.red,  // red
																	 core.green,  // green
																	 core.blue,  // blue
																	 m_opacity );  // transparency
		W3DDisplay::m_3DScene->Add_Render_Object( m_theTracer );

		// set the transform for the tracer to that of the drawable
		m_theTracer->Set_Transform( *transformMtx );

	}

	// 0 Hour Remastered smooth mode: the tracer moves and fades by the logic time of this render
	// update, so it keeps the GO speed (one logic frame per render update) but moves smoothly.
	const Real timeScale = TheFramePacer->isSmoothMotion() ? TheFramePacer->getActualLogicTimeScaleOverFpsRatio() : 1.0f;

#if defined(GENONLINE)
	// GenOnline @bugfix arcticdolphin 09/12/2026 The fade and the travel are per logic frame, so the tracer advances once per logic frame.
	// (0 Hour Remastered smooth mode scales the step by the logic time instead, see timeScale above.)
	if (!TheFramePacer->isSmoothMotion() && WW3D::Get_Sync_Frame_Time() == 0)
		return;
#endif
	UnsignedInt expDate = getDrawable()->getExpirationDate();
	if (expDate != 0)
	{
		Real decay = m_opacity / (expDate - TheGameLogic->getFrame());
		if (TheFramePacer->isSmoothMotion())
			decay *= timeScale;
		m_opacity -= decay;
		m_theTracer->Set_Opacity( m_opacity );
	}

	// set the position for the tracer
	if (m_speedInDistPerFrame != 0.0f)
	{
		Matrix3D pos = m_theTracer->Get_Transform();
		if (TheFramePacer->isSmoothMotion())
			pos.Translate( Vector3( m_speedInDistPerFrame * timeScale, 0.0f, 0.0 ) );
		else
			pos.Translate( Vector3( m_speedInDistPerFrame, 0.0f, 0.0 ) );
		m_theTracer->Set_Transform( pos );
		if (m_glowOn)
			m_travelled += TheFramePacer->isSmoothMotion() ? m_speedInDistPerFrame * timeScale : m_speedInDistPerFrame;
	}

	// 0 Hour Remastered (RemasterGlowTracers): the soft streak of light rides on the classic tracer. It copies the
	// tracer's place and opacity after the classic code above has moved and faded it, and changes neither.
	if (m_glowOn)
	{
		static Bool s_said = false;
		static UnsignedInt s_made = 0, s_saidMade = 0, s_nextSay = 0;
		if (!s_said)
		{
			s_said = true;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGlowTracers: on (white-hot core, soft streak %.1f tracer lengths long, %.1f to %.1f wide, feeds the bloom)",
				RemasterGlowTracers::GLOW_LENGTH, 2.0f * RemasterGlowTracers::GLOW_HALF_WIDTH_MIN, 2.0f * RemasterGlowTracers::GLOW_HALF_WIDTH_MAX);
		}
		if (m_glow == nullptr)
		{
			m_glow = NEW_REF( W3DRemasterTracerGlow, () );
			W3DDisplay::m_3DScene->Add_Render_Object( m_glow );
			++s_made;
		}
		const RemasterGlowTracers::Color in = { m_color.red, m_color.green, m_color.blue };
		const Real streak = RemasterGlowTracers::streakLength(m_length, m_travelled);
		static_cast<W3DRemasterTracerGlow *>(m_glow)->setStreak(m_length - streak, m_length,
			RemasterGlowTracers::hotHalfWidth(m_width), RemasterGlowTracers::glowHalfWidth(m_width),
			RemasterGlowTracers::hotColor(in), RemasterGlowTracers::glowColor(in), m_opacity);
		m_glow->Set_Transform( m_theTracer->Get_Transform() );

		// a count for the log, at most every 30 seconds of game time and only when tracers were made (testing aid
		// -remasterGlowTracersLog: every 2 seconds, so a picture job can find when and where the guns fire)
		static Int s_every = 0;
		if (s_every == 0)
			s_every = (strstr(GetCommandLineA(), "-remasterGlowTracersLog") != nullptr ? 2 : 30) * LOGICFRAMES_PER_SECOND;
		const UnsignedInt frame = TheGameLogic->getFrame();
		if (s_made != s_saidMade && (frame >= s_nextSay || frame + 2 * s_every < s_nextSay))
		{
			const Coord3D *at = getDrawable()->getPosition();
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGlowTracers: f=%u glowing tracers made %u (+%u), streaks drawn %u, last at %d,%d",
				frame, s_made, s_made - s_saidMade, W3DRemasterTracerGlow::s_drawn, (Int)at->x, (Int)at->y);
			s_saidMade = s_made;
			s_nextSay = frame + s_every;
		}
	}

}

//-------------------------------------------------------------------------------------------------
// 0 Hour Remastered testing aid (-remasterGlowTracersDemo, read straight from the command line): every 4th game frame a row
// of six test tracers (white, red and tan machine gun, the Comanche's grey, a tank shell's streak, the gunship's gatling)
// is fired across the middle of the view, made exactly the way the game's own effects make a tracer. It works with the
// glow on or off, so pictures can compare the two. Drawing only (client drawables, like every tracer); no random numbers.
//-------------------------------------------------------------------------------------------------
void W3DRemasterGlowTracers_Demo()
{
	static Int s_demo = -1;
	if (s_demo < 0)
		s_demo = strstr(GetCommandLineA(), "-remasterGlowTracersDemo") != nullptr ? 1 : 0;
	if (s_demo == 0 || TheGameLogic == nullptr || TheTacticalView == nullptr || TheThingFactory == nullptr || TheTerrainLogic == nullptr)
		return;
	if (!TheGameLogic->isInGame() || TheGameLogic->isInShellGame())
		return;
	// While the game is paused (the picture jobs pause it) the classic tracers still fly on with every drawn frame and
	// never run out, so there the test fire goes by drawn frames instead: a new row every 4th drawn frame, each taken
	// away again after 15 drawn frames. Any paused picture then shows the same steady stream as a running game.
	static UnsignedInt s_lastFrame = 0, s_drawnFrames = 0;
	static DrawableID s_heldId[64];
	static UnsignedInt s_heldBorn[64];
	static Int s_held = 0;
	const UnsignedInt frame = TheGameLogic->getFrame();
	const Bool paused = TheGameLogic->isGamePaused();
	++s_drawnFrames;
	for (Int h = 0; h < s_held; )
	{
		if (!paused || s_drawnFrames - s_heldBorn[h] >= 15)
		{
			Drawable *old = TheGameClient->findDrawableByID(s_heldId[h]);
			if (old != nullptr)
				TheGameClient->destroyDrawable(old);
			--s_held;
			s_heldId[h] = s_heldId[s_held];
			s_heldBorn[h] = s_heldBorn[s_held];
		}
		else
			++h;
	}
	if (paused)
	{
		if ((s_drawnFrames % 4) != 0)
			return;
	}
	else
	{
		if (frame == s_lastFrame || (frame % 4) != 0)
			return;
		s_lastFrame = frame;
	}

	struct Style { Real length, width, speed, r, g, b; };
	static const Style styles[6] =
	{
		{ 10.0f, 0.3f, 10.0f, 1.0f, 1.0f, 1.0f },			// machine gun, white
		{ 10.0f, 0.3f, 10.0f, 1.0f, 0.2f, 0.15f },		// machine gun, red (veteran)
		{ 10.0f, 0.3f, 10.0f, 0.9f, 0.8f, 0.7f },			// machine gun, tan
		{ 10.0f, 0.3f, 10.0f, 0.5f, 0.5f, 0.5f },			// Comanche, grey
		{ 20.0f, 0.5f, 10.0f, 0.9f, 0.8f, 0.7f },			// tank shell's streak
		{ 20.0f, 0.6f, 40.0f, 1.0f, 1.0f, 1.0f },			// gunship gatling
	};
	const ThingTemplate *tmpl = TheThingFactory->findTemplate("GenericTracer");
	if (tmpl == nullptr)
		return;
	const Coord3D mid = TheTacticalView->getPosition();
	for (Int i = 0; i < 6; ++i)
	{
		Coord3D from, to;
		from.x = mid.x - 75.0f + 30.0f * i;
		from.y = mid.y - 70.0f;
		from.z = TheTerrainLogic->getGroundHeight(from.x, from.y) + 8.0f;
		to.x = from.x + 20.0f;
		to.y = mid.y + 90.0f;
		to.z = TheTerrainLogic->getGroundHeight(to.x, to.y) + 4.0f;
		Drawable *tracer = TheThingFactory->newDrawable(tmpl);
		if (tracer == nullptr)
			continue;
		Matrix3D tracerMtx;
		Vector3 pos(from.x, from.y, from.z);
		Vector3 dir(to.x - from.x, to.y - from.y, to.z - from.z);
		const Real dist = dir.Length();
		dir.Normalize();
		tracerMtx.buildTransformMatrix(pos, dir);
		tracer->setTransformMatrix(&tracerMtx);
		tracer->setPosition(&from);
		RGBColor color;
		color.red = styles[i].r;
		color.green = styles[i].g;
		color.blue = styles[i].b;
		for (DrawModule **d = tracer->getDrawModules(); *d; ++d)
		{
			TracerDrawInterface *tdi = (*d)->getTracerDrawInterface();
			if (tdi != nullptr)
				tdi->setTracerParms(styles[i].speed, styles[i].length, styles[i].width, color, 1.0f);
		}
		if (paused)
		{
			if (s_held < 64)
			{
				s_heldId[s_held] = tracer->getID();
				s_heldBorn[s_held] = s_drawnFrames;
				++s_held;
			}
			else
				TheGameClient->destroyDrawable(tracer);
		}
		else
		{
			const Real frames = (dist - styles[i].length) / styles[i].speed;
			tracer->setExpirationDate(frame + (frames > 1.0f ? REAL_TO_INT_CEIL(frames) : 1));
		}
	}
}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void W3DTracerDraw::crc( Xfer *xfer )
{

	// extend base class
	DrawModule::crc( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void W3DTracerDraw::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 1;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	// extend base class
	DrawModule::xfer( xfer );

	// no data to save here, nobody will ever notice

}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void W3DTracerDraw::loadPostProcess()
{

	// extend base class
	DrawModule::loadPostProcess();

}
