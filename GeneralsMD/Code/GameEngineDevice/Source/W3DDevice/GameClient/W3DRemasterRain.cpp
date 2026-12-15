/*
**	0 Hour Remastered: rain (RemasterRain = 0 off (default) / 1 some maps / 2 always; -remasterRain off|some|always).
**
**	Drawing only. Which maps get rain is a pure function of the map's name (W3DRemasterRainPick.h): never on snow maps
**	(the map's own SnowEnabled or a wintry name), at 1 never on desert-looking maps, about 1 map in 3 of the rest.
**	On a rainy map, in the main 3D view only:
**	  - wet ground: after the terrain is drawn, one full-screen 2x-modulate quad (darker near the camera, a little lighter
**	    and cooler towards the top of the screen = the sky's sheen on wet ground); black stays black;
**	  - overcast: before the particles, one full-screen multiply (darker, cooler) and a tiny lift (softer contrast);
**	  - rain: motion-stretched translucent streaks in 3 depth layers around the camera, lit by the map's light, fixed in
**	    the world (wrapped into boxes that follow the camera), slanted by a per-map wind; splash flecks on the ground near
**	    the camera's play area.
**	No random numbers (hashes only), nothing read by the game logic, no object, visibility or shroud change, no audio.
**	Night maps get a much weaker grade so the game stays readable.
*/

#include "W3DDevice/GameClient/W3DRemasterRain.h"
#include "W3DDevice/GameClient/W3DRemasterRainPick.h"

#include <math.h>
#include <string.h>

#include "Common/GlobalData.h"
#include "Common/GameType.h"
#include "GameClient/View.h"
#include "GameClient/Snow.h"
#include "GameLogic/GameLogic.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/rinfo.h"
#include "WW3D2/camera.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/ww3d.h"
#include "W3DDevice/GameClient/W3DSnow.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
	int s_mode = -1;					///< the resolved switch: 0 off, 1 some maps, 2 always (-1 = not read yet)
	AsciiString s_lastMap;				///< the map the choice below belongs to
	bool s_rain = false;				///< the current map has rain
	unsigned int s_mapHash = 0;			///< the map name's hash (wind direction)
	bool s_loggedDraw = false;

	int resolveMode()
	{
		int mode = TheGlobalData->m_remasterRain;
		const AsciiString& sw = TheGlobalData->m_remasterRainSwitch;
		if (!sw.isEmpty())
		{
			if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0 || sw.compareNoCase("no") == 0)
				mode = 0;
			else if (sw.compareNoCase("some") == 0 || sw.compareNoCase("1") == 0 || sw.compareNoCase("on") == 0)
				mode = 1;
			else if (sw.compareNoCase("always") == 0 || sw.compareNoCase("2") == 0)
				mode = 2;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRain: unknown -remasterRain '%s' (known: off, some, always); the Options.ini value is used", sw.str());
		}
		if (mode < 0 || mode > 2)
			mode = 0;
		return mode;
	}

	/// Re-decides when the map changes. Main 3D view of a real game only (never the menu's shell map).
	bool rainingNow()
	{
		if (TheGlobalData == nullptr || TheGameLogic == nullptr || TheTacticalView == nullptr || TheTerrainRenderObject == nullptr)
			return false;
		if (s_mode < 0)
			s_mode = resolveMode();
		if (s_mode == 0 || TheGameLogic->isInShellGame())
			return false;
		const AsciiString& map = TheGlobalData->m_mapName;
		if (map.isEmpty())
			return false;
		if (map != s_lastMap)
		{
			s_lastMap = map;
			const bool gameSnow = TheWeatherSetting != nullptr && TheWeatherSetting->m_snowEnabled;
			ZHRRain::Why why;
			s_rain = ZHRRain::pick(s_mode, map.str(), gameSnow, &why);
			char base[260];
			ZHRRain::baseName(map.str(), base, sizeof(base));
			s_mapHash = ZHRRain::nameHash(base);
			s_loggedDraw = false;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRain: map '%s' (RemasterRain = %d): %s", map.str(), s_mode, ZHRRain::whyText(why));
		}
		return s_rain;
	}

	bool mainView(RenderInfoClass &)
	{
		return !ShaderClass::Is_Backface_Culling_Inverted();	// not the water's mirrored pass
	}

	/// The map's current light: brightness (luminance of sun + ambient) and night.
	void mapLight(float& brightness, bool& night)
	{
		const TimeOfDay tod = TheGlobalData->m_timeOfDay;
		const int t = (tod >= TIME_OF_DAY_FIRST && tod < TIME_OF_DAY_COUNT) ? (int)tod : (int)TIME_OF_DAY_AFTERNOON;
		const GlobalData::TerrainLighting& l = TheGlobalData->m_terrainLighting[t][0];
		const float r = l.ambient.red + l.diffuse.red, g = l.ambient.green + l.diffuse.green, b = l.ambient.blue + l.diffuse.blue;
		brightness = 0.299f * r + 0.587f * g + 0.114f * b;
		night = tod == TIME_OF_DAY_NIGHT || brightness < 0.45f;
	}

	inline unsigned int argb(float r, float g, float b, float a)
	{
		auto c = [](float v) -> unsigned int { int i = (int)(v * 255.0f + 0.5f); return (unsigned int)(i < 0 ? 0 : i > 255 ? 255 : i); };
		return (c(a) << 24) | (c(r) << 16) | (c(g) << 8) | c(b);
	}

	/// Seconds for the drops: the renderer's clock, or (testing aid -remasterLogicSnow) the logic frame so two runs paused
	/// at the same frame show the same drops.
	double rainSeconds()
	{
		if (W3DSnowManager::s_remasterLogicSnow && TheGameLogic != nullptr)
			return (double)TheGameLogic->getFrame() / (double)LOGICFRAMES_PER_SECOND;
		return (double)WW3D::Get_Sync_Time() * 0.001;
	}

	void setVertex(VertexFormatXYZNDUV2*& v, float x, float y, float z, unsigned int color)
	{
		v->x = x; v->y = y; v->z = z;
		v->nx = 0.0f; v->ny = 0.0f; v->nz = 0.0f;
		v->diffuse = color;
		v->u1 = 0.0f; v->v1 = 0.0f; v->u2 = 0.0f; v->v2 = 0.0f;
		++v;
	}

	/// A full-screen quad in clip space with a vertical colour gradient (top = far ground, bottom = near ground).
	/// blend: 0 = multiply (dst * src), 1 = 2x modulate (2 * dst * src: 0.5 = unchanged, black stays black), 2 = add.
	void fullScreenQuad(unsigned int top, unsigned int bottom, int blend)
	{
		Matrix4x4 oldView, oldProj;
		DX8Wrapper::Get_Transform(D3DTS_VIEW, oldView);
		DX8Wrapper::Get_Transform(D3DTS_PROJECTION, oldProj);
		Matrix4x4 identity(true);
		DX8Wrapper::Set_Transform(D3DTS_WORLD, identity);
		DX8Wrapper::Set_Transform(D3DTS_VIEW, identity);
		DX8Wrapper::Set_Transform(D3DTS_PROJECTION, identity);

		ShaderClass shader;
		shader.Set_Depth_Compare(ShaderClass::PASS_ALWAYS);
		shader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
		shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
		shader.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
		shader.Set_Fog_Func(ShaderClass::FOG_DISABLE);
		shader.Set_Primary_Gradient(ShaderClass::GRADIENT_MODULATE);
		if (blend == 2)
		{
			shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_ONE);
			shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE);
		}
		else
		{
			shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_ZERO);
			shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_SRC_COLOR);
		}
		DX8Wrapper::Set_Shader(shader);
		DX8Wrapper::Set_Texture(0, nullptr);
		VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
		DX8Wrapper::Set_Material(vmat);
		REF_PTR_RELEASE(vmat);

		DynamicVBAccessClass vb_access(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, 4);
		{
			DynamicVBAccessClass::WriteLockClass lock(&vb_access);
			VertexFormatXYZNDUV2 *v = lock.Get_Formatted_Vertex_Array();
			if (v == nullptr)
			{
				DX8Wrapper::Set_Transform(D3DTS_VIEW, oldView);
				DX8Wrapper::Set_Transform(D3DTS_PROJECTION, oldProj);
				return;
			}
			setVertex(v, -1.0f, 1.0f, 0.5f, top);
			setVertex(v, -1.0f, -1.0f, 0.5f, bottom);
			setVertex(v, 1.0f, -1.0f, 0.5f, bottom);
			setVertex(v, 1.0f, 1.0f, 0.5f, top);
		}
		DynamicIBAccessClass ib_access(BUFFER_TYPE_DYNAMIC_DX8, 6);
		{
			DynamicIBAccessClass::WriteLockClass lockib(&ib_access);
			unsigned short *ib = lockib.Get_Index_Array();
			if (ib == nullptr)
			{
				DX8Wrapper::Set_Transform(D3DTS_VIEW, oldView);
				DX8Wrapper::Set_Transform(D3DTS_PROJECTION, oldProj);
				return;
			}
			ib[0] = 0; ib[1] = 1; ib[2] = 2; ib[3] = 0; ib[4] = 2; ib[5] = 3;
		}
		DX8Wrapper::Set_Index_Buffer(ib_access, 0);
		DX8Wrapper::Set_Vertex_Buffer(vb_access);
		DX8Wrapper::Apply_Render_State_Changes();
		if (blend == 1)
		{
			// 2x modulate: src * dst + dst * src (the fixed shader bits cannot say DESTCOLOR)
			DX8Wrapper::Set_DX8_Render_State(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
			DX8Wrapper::Set_DX8_Render_State(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
		}
		DX8Wrapper::Draw_Triangles(0, 2, 0, 4);
		ShaderClass::Invalidate();	// the next shader sets every blend state again

		DX8Wrapper::Set_Transform(D3DTS_VIEW, oldView);
		DX8Wrapper::Set_Transform(D3DTS_PROJECTION, oldProj);
	}

	struct Layer
	{
		float along;	///< where the layer's box sits on the line camera -> ground point (0 = camera, 1 = ground)
		float size;		///< the box's width as a multiple of the camera's distance to the ground point
		int count;		///< drops
		float length;	///< streak length (world units)
		float speed;	///< fall speed (world units / s)
		float alpha;	///< multiple of the look's streak alpha
		float width;	///< streak width per unit of distance from the camera (about 1.3 pixels at 1080p)
	};

	const Layer s_layers[3] =
	{
		{ 0.30f, 0.45f, 450, 9.0f, 520.0f, 0.55f, 0.0016f },
		{ 0.62f, 0.95f, 900, 16.0f, 600.0f, 0.80f, 0.0014f },
		{ 0.93f, 1.70f, 1500, 22.0f, 680.0f, 1.00f, 0.0013f },
	};

	const int SPLASH_SLOTS = 260;
	const float SPLASH_PERIOD = 0.55f;	///< seconds between a slot's splashes
	const float SPLASH_LIFE = 0.16f;	///< seconds a splash shows
	const int BATCH_QUADS = 2000;		///< quads per draw (x4 vertices < 65536)
}

bool W3DRemasterRain_Active()
{
	return s_rain;
}

void W3DRemasterRain_AfterTerrain(RenderInfoClass &rinfo)
{
	if (!rainingNow() || !mainView(rinfo))
		return;
	float brightness;
	bool night;
	mapLight(brightness, night);
	ZHRRain::Look look;
	ZHRRain::look(brightness, night, look);
	fullScreenQuad(argb(look.wetFar[0], look.wetFar[1], look.wetFar[2], 1.0f), argb(look.wetNear[0], look.wetNear[1], look.wetNear[2], 1.0f), 1);
	// The projection is restored immediately, but the view is deferred.
	// Flush it before the opaque pass snapshots the camera for sky and fog.
	DX8Wrapper::Apply_Render_State_Changes();
}

void W3DRemasterRain_BeforeParticles(RenderInfoClass &rinfo)
{
	if (!rainingNow() || !mainView(rinfo))
		return;
	float brightness;
	bool night;
	mapLight(brightness, night);
	ZHRRain::Look look;
	ZHRRain::look(brightness, night, look);

	// the overcast: darker and cooler, then a tiny lift (softer contrast)
	const unsigned int oc = argb(look.overcast[0], look.overcast[1], look.overcast[2], 1.0f);
	fullScreenQuad(oc, oc, 0);
	if (look.lift > 0.0f)
	{
		const unsigned int lift = argb(look.lift * 0.9f, look.lift * 0.95f, look.lift * 1.1f, 1.0f);
		fullScreenQuad(lift, lift, 2);
	}

	// the camera and the ground point it looks at
	const Matrix3D& camTm = rinfo.Camera.Get_Transform();
	const Vector3 cam = camTm.Get_Translation();
	Vector3 fwd = -camTm.Get_Z_Vector();
	fwd.Normalize();
	const Coord3D& pivot2 = TheTacticalView->getPosition();
	const float groundZ = TheTerrainRenderObject->getHeightMapHeight(pivot2.x, pivot2.y, nullptr);
	float dist = 400.0f;
	if (fwd.Z < -0.05f)
		dist = (groundZ - cam.Z) / fwd.Z;
	if (!(dist > 20.0f))
		dist = 20.0f;
	if (dist > 3000.0f)
		dist = 3000.0f;

	const double secs = rainSeconds();
	// per-map wind: a fixed slant
	const float windAngle = ZHRRain::unit(s_mapHash ^ 0x5bd1e995u) * 6.2831853f;
	const float windSlant = 0.10f + 0.14f * ZHRRain::unit(s_mapHash ^ 0x27d4eb2fu);
	Vector3 fall(cosf(windAngle) * windSlant, sinf(windAngle) * windSlant, -1.0f);
	fall.Normalize();

	ShaderClass shader;
	shader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
	shader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	shader.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
	shader.Set_Fog_Func(ShaderClass::FOG_DISABLE);
	shader.Set_Primary_Gradient(ShaderClass::GRADIENT_MODULATE);
	shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_SRC_ALPHA);
	shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE_MINUS_SRC_ALPHA);

	Matrix4x4 identity(true);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, identity);
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, nullptr);
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);

	const unsigned int tailColor = argb(look.streak[0], look.streak[1], look.streak[2], 0.0f);
	int totalQuads = 0;
	for (int li = 0; li < 3; ++li)
		totalQuads += s_layers[li].count;
	totalQuads += SPLASH_SLOTS;

	// Build every quad into batches of BATCH_QUADS
	int layer = 0, index = 0, splash = 0;
	bool streaksDone = false;
	while (!(streaksDone && splash >= SPLASH_SLOTS))
	{
		DynamicVBAccessClass vb_access(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, BATCH_QUADS * 4);
		DynamicIBAccessClass ib_access(BUFFER_TYPE_DYNAMIC_DX8, BATCH_QUADS * 6);
		int quads = 0;
		{
			DynamicVBAccessClass::WriteLockClass lock(&vb_access);
			VertexFormatXYZNDUV2 *v = lock.Get_Formatted_Vertex_Array();
			DynamicIBAccessClass::WriteLockClass lockib(&ib_access);
			unsigned short *ib = lockib.Get_Index_Array();
			if (v == nullptr || ib == nullptr)
				return;
			while (quads < BATCH_QUADS)
			{
				if (!streaksDone)
				{
					const Layer& L = s_layers[layer];
					const float S = L.size * dist;
					const float H = S * 0.8f;
					const Vector3 c = cam + fwd * (dist * L.along);
					const unsigned int seed = (unsigned int)(layer * 100003 + index) * 2654435761u;
					// fixed in the world, wrapped into the box that follows the camera
					const float hx = ZHRRain::unit(seed + 1u) * 4096.0f, hy = ZHRRain::unit(seed + 2u) * 4096.0f;
					const float ph = ZHRRain::unit(seed + 3u);
					const float spd = L.speed * (0.85f + 0.3f * ZHRRain::unit(seed + 4u));
					float drop = (float)fmod((double)ph * H + secs * spd, (double)H);
					const float top = c.Z + H * 0.5f;
					// the wind carries the drop sideways as it falls (it jumps back only at the wrap, where it is faded out)
					const float drift = drop / -fall.Z;
					Vector3 head(ZHRRain::wrapInto(hx + fall.X * drift, c.X - S * 0.5f, S), ZHRRain::wrapInto(hy + fall.Y * drift, c.Y - S * 0.5f, S), top - drop);
					Vector3 tail = head - fall * L.length;
					Vector3 toCam = head - cam;
					const float d = toCam.Length();
					Vector3 side; Vector3::Cross_Product(fall, toCam, &side);
					const float sl = side.Length();
					if (sl > 1e-4f)
					{
						const float w = d * L.width * 0.5f;
						side *= w / sl;
						// fade the drops at the box's top and bottom so the wrap is never seen
						const float f = drop / H;
						const float edge = f < 0.1f ? f / 0.1f : (f > 0.9f ? (1.0f - f) / 0.1f : 1.0f);
						const float a = look.streakAlpha * L.alpha * edge * (0.7f + 0.3f * ZHRRain::unit(seed + 5u));
						const unsigned int headColor = argb(look.streak[0], look.streak[1], look.streak[2], a);
						setVertex(v, head.X - side.X, head.Y - side.Y, head.Z - side.Z, headColor);
						setVertex(v, head.X + side.X, head.Y + side.Y, head.Z + side.Z, headColor);
						setVertex(v, tail.X + side.X, tail.Y + side.Y, tail.Z + side.Z, tailColor);
						setVertex(v, tail.X - side.X, tail.Y - side.Y, tail.Z - side.Z, tailColor);
						const unsigned short b = (unsigned short)(quads * 4);
						*ib++ = b; *ib++ = (unsigned short)(b + 1); *ib++ = (unsigned short)(b + 2);
						*ib++ = b; *ib++ = (unsigned short)(b + 2); *ib++ = (unsigned short)(b + 3);
						++quads;
					}
					if (++index >= L.count)
					{
						index = 0;
						if (++layer >= 3)
							streaksDone = true;
					}
					continue;
				}
				if (splash >= SPLASH_SLOTS)
					break;
				// splash flecks on the ground near the camera's play area
				const int s = splash++;
				const float S = 0.9f * dist;
				const double t = secs + (double)ZHRRain::unit((unsigned int)s * 747796405u + 11u) * SPLASH_PERIOD;
				const unsigned int cycle = (unsigned int)(long long)floor(t / SPLASH_PERIOD);
				const float age = (float)(t - (double)cycle * SPLASH_PERIOD);
				if (age > SPLASH_LIFE)
					continue;
				const unsigned int seed = ((unsigned int)s * 2246822519u) ^ (cycle * 3266489917u);
				const float px = ZHRRain::wrapInto(ZHRRain::unit(seed + 7u) * 4096.0f, pivot2.x - S * 0.5f, S);
				const float py = ZHRRain::wrapInto(ZHRRain::unit(seed + 8u) * 4096.0f, pivot2.y - S * 0.5f, S);
				const float pz = TheTerrainRenderObject->getHeightMapHeight(px, py, nullptr) + 0.3f;
				const float k = age / SPLASH_LIFE;	// 0..1
				const float w = 1.2f + 3.2f * k, h = 0.6f + 1.6f * k;
				const float a = look.streakAlpha * 1.4f * (1.0f - k);
				Vector3 p(px, py, pz);
				Vector3 toCam = p - cam;
				Vector3 side; Vector3::Cross_Product(Vector3(0.0f, 0.0f, 1.0f), toCam, &side);
				const float sl = side.Length();
				if (sl < 1e-4f)
					continue;
				side *= (w * 0.5f) / sl;
				const unsigned int base = argb(look.streak[0] * 1.15f, look.streak[1] * 1.15f, look.streak[2] * 1.15f, a);
				const unsigned int tip = argb(look.streak[0] * 1.15f, look.streak[1] * 1.15f, look.streak[2] * 1.15f, 0.0f);
				setVertex(v, p.X - side.X, p.Y - side.Y, p.Z, base);
				setVertex(v, p.X + side.X, p.Y + side.Y, p.Z, base);
				setVertex(v, p.X + side.X * 0.6f, p.Y + side.Y * 0.6f, p.Z + h, tip);
				setVertex(v, p.X - side.X * 0.6f, p.Y - side.Y * 0.6f, p.Z + h, tip);
				const unsigned short b = (unsigned short)(quads * 4);
				*ib++ = b; *ib++ = (unsigned short)(b + 1); *ib++ = (unsigned short)(b + 2);
				*ib++ = b; *ib++ = (unsigned short)(b + 2); *ib++ = (unsigned short)(b + 3);
				++quads;
			}
		}
		if (quads > 0)
		{
			DX8Wrapper::Set_Index_Buffer(ib_access, 0);
			DX8Wrapper::Set_Vertex_Buffer(vb_access);
			DX8Wrapper::Draw_Triangles(0, quads * 2, 0, quads * 4);
		}
	}
	if (!s_loggedDraw)
	{
		s_loggedDraw = true;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterRain: first rain frame: %d quads (3 streak layers + %d splash slots), camera distance %.0f, light %.2f%s",
			totalQuads, SPLASH_SLOTS, (double)dist, (double)brightness, night ? " (night: weaker grade)" : "");
	}
}
