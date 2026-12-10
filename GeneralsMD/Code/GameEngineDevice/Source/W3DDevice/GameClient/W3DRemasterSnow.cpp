/*
**	0 Hour Remastered: upgraded map snow (RemasterSnowFX). See W3DRemasterSnow.h / W3DRemasterSnowSim.h.
**	Drawing only: reads the camera, the client height map and the map's lighting; writes nothing the logic reads.
*/
#include "W3DDevice/GameClient/W3DRemasterSnow.h"
#include "W3DDevice/GameClient/W3DRemasterSnowSim.h"

#include "Common/GlobalData.h"
#include "GameClient/View.h"
#include "GameClient/Display.h"
#include "GameLogic/GameLogic.h"
#include "W3DDevice/GameClient/HeightMap.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/rinfo.h"
#include "WW3D2/camera.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/ww3d.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
const Int kBatch = 2048;	// quads per draw call (index buffer of kBatch * 6 16-bit indices)

Int s_on = -1;
double s_time = 0.0;
DX8IndexBufferClass* s_ib = nullptr;
TextureClass* s_texSoft = nullptr;
TextureClass* s_texCrisp = nullptr;
Bool s_logged = FALSE;
Int s_draws = 0;
Int s_layerCount[3] = { 0, 0, 0 };	// flakes drawn per layer over the first 600 draws (release-log diagnostics)

/// A 32x32 white flake whose alpha falls off from the centre: soft = wide Gaussian (blurred, for the big near flakes),
/// crisp = a small bright core with a soft rim (for the small far flakes). Made in code: no new art files.
TextureClass* makeFlakeTexture(Bool soft)
{
	const Int N = 32;
	SurfaceClass* surf = NEW_REF(SurfaceClass, (N, N, WW3D_FORMAT_A8R8G8B8));
	if (surf == nullptr)
		return nullptr;
	int pitch = 0;
	unsigned char* bits = (unsigned char*)surf->Lock(&pitch);
	if (bits == nullptr)
	{
		REF_PTR_RELEASE(surf);
		return nullptr;
	}
	for (Int y = 0; y < N; ++y)
	{
		UnsignedInt* row = (UnsignedInt*)(bits + y * pitch);
		for (Int x = 0; x < N; ++x)
		{
			float dx = ((float)x + 0.5f) / (float)N * 2.f - 1.f;
			float dy = ((float)y + 0.5f) / (float)N * 2.f - 1.f;
			float r = sqrtf(dx * dx + dy * dy);
			float a;
			if (soft)
				a = expf(-(r * r) / (2.f * 0.30f * 0.30f));
			else
				a = 0.35f * expf(-(r * r) / (2.f * 0.42f * 0.42f)) + 0.65f * ZhrSnow::smooth(0.62f, 0.25f, r);
			a *= ZhrSnow::smooth(1.0f, 0.85f, r);	// exactly 0 at the quad's rim
			UnsignedInt A = (UnsignedInt)(ZhrSnow::clamp01(a) * 255.f + 0.5f);
			row[x] = (A << 24) | 0x00ffffffu;
		}
	}
	surf->Unlock();
	TextureClass* tex = NEW_REF(TextureClass, (surf, MIP_LEVELS_ALL));
	REF_PTR_RELEASE(surf);
	if (tex)
	{
		tex->Get_Filter().Set_Min_Filter(TextureFilterClass::FILTER_TYPE_BEST);
		tex->Get_Filter().Set_Mag_Filter(TextureFilterClass::FILTER_TYPE_BEST);
		tex->Get_Filter().Set_Mip_Mapping(TextureFilterClass::FILTER_TYPE_BEST);
		tex->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		tex->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
	}
	return tex;
}

Bool acquire()
{
	if (s_ib == nullptr)
	{
		s_ib = NEW_REF(DX8IndexBufferClass, (kBatch * 6));
		DX8IndexBufferClass::WriteLockClass lock(s_ib);
		UnsignedShort* ib = lock.Get_Index_Array();
		for (Int i = 0, v = 0; i < kBatch; ++i, v += 4, ib += 6)
		{
			ib[0] = (UnsignedShort)(v + 3); ib[1] = (UnsignedShort)v;       ib[2] = (UnsignedShort)(v + 2);
			ib[3] = (UnsignedShort)(v + 2); ib[4] = (UnsignedShort)v;       ib[5] = (UnsignedShort)(v + 1);
		}
	}
	if (s_texSoft == nullptr)
		s_texSoft = makeFlakeTexture(TRUE);
	if (s_texCrisp == nullptr)
		s_texCrisp = makeFlakeTexture(FALSE);
	return s_ib != nullptr && s_texSoft != nullptr && s_texCrisp != nullptr;
}
} // namespace

Bool W3DRemasterSnow_On()
{
	if (s_on < 0)
	{
		Bool on = TheGlobalData->m_remasterSnowFX != 0;
		const AsciiString& sw = TheGlobalData->m_remasterSnowFXSwitch;
		if (sw.compareNoCase("on") == 0 || sw.compareNoCase("1") == 0)
			on = TRUE;
		else if (sw.compareNoCase("off") == 0 || sw.compareNoCase("0") == 0)
			on = FALSE;
		s_on = on ? 1 : 0;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSnowFX: %s", on ? "on" : "off");
	}
	return s_on != 0;
}

void W3DRemasterSnow_Update(Bool followLogicFrame)
{
	if (followLogicFrame && TheGameLogic != nullptr)
	{
		s_time = (double)TheGameLogic->getFrame() / (double)LOGICFRAMES_PER_SECOND;
		return;
	}
	s_time += (double)WW3D::Get_Logic_Frame_Time_Seconds();
	if (s_time > 1.0e6)
		s_time = 0.0;
}

void W3DRemasterSnow_ReleaseResources()
{
	REF_PTR_RELEASE(s_ib);
	REF_PTR_RELEASE(s_texSoft);
	REF_PTR_RELEASE(s_texCrisp);
}

Bool W3DRemasterSnow_Render(RenderInfoClass& rinfo, const char* weatherTexture, Real fallSpeed)
{
	if (TheGlobalData == nullptr || TheTacticalView == nullptr || !W3DRemasterSnow_On() || !ZhrSnow::isSnowTexture(weatherTexture))
		return FALSE;
	if (!acquire())
		return FALSE;	// could not make the resources: fall back to the original snow

	using namespace ZhrSnow;

	CameraClass& camera = rinfo.Camera;
	Matrix3D view;
	camera.Get_View_Matrix(&view);
	Vector2 vmin, vmax;
	camera.Get_View_Plane(vmin, vmax);
	const float planeW = (vmax.X - vmin.X) * 0.5f, planeH = (vmax.Y - vmin.Y) * 0.5f;	// half extents at depth 1
	const float cx = (vmax.X + vmin.X) * 0.5f, cy = (vmax.Y + vmin.Y) * 0.5f;
	float screenH = TheDisplay ? (float)TheDisplay->getHeight() : 1080.f;
	if (screenH < 240.f) screenH = 240.f;
	const float pxPerUnit1 = screenH / (vmax.Y - vmin.Y);
	const float minPx = 1.8f;

	Frame f;
	const Coord3D cp = TheTacticalView->get3DCameraPosition();
	f.cam.x = cp.x; f.cam.y = cp.y; f.cam.z = cp.z;
	const Coord3D& lp = TheTacticalView->getPosition();
	f.look.x = lp.x; f.look.y = lp.y;
	f.look.z = TheTerrainRenderObject ? TheTerrainRenderObject->getHeightMapHeight(lp.x, lp.y, nullptr) : lp.z;
	f.t = s_time;
	f.fall = fallSpeed;
	mapWind(TheGlobalData->m_mapName.str(), fallSpeed, f.windX, f.windY);

	// light from the map's current time of day
	const GlobalData::TerrainLighting& tl = TheGlobalData->m_terrainLighting[TheGlobalData->m_timeOfDay][0];
	float amb[3] = { tl.ambient.red, tl.ambient.green, tl.ambient.blue };
	float dif[3] = { tl.diffuse.red, tl.diffuse.green, tl.diffuse.blue };
	float col[3];
	flakeColour(amb, dif, col);
	const UnsignedInt rgb = ((UnsignedInt)(col[0] * 255.f + 0.5f) << 16) | ((UnsignedInt)(col[1] * 255.f + 0.5f) << 8)
		| (UnsignedInt)(col[2] * 255.f + 0.5f);

	// states: alpha blend, depth test on, depth write off, no culling (billboards), lit by the vertex colour only.
	// The quads are built in WORLD space facing the camera (camera right / up axes from the view matrix rows), so the
	// camera's own view transform stays as it is.
	Matrix4x4 identity(true);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, identity);
	const Vector3 camRight(view[0][0], view[0][1], view[0][2]);
	const Vector3 camUp(view[1][0], view[1][1], view[1][2]);
	ShaderClass shader = ShaderClass::_PresetAlphaShader;
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	DX8Wrapper::Set_Shader(shader);
	VertexMaterialClass* vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	DX8Wrapper::Set_Index_Buffer(s_ib, 0);

	static const float offs[4][2] = { { -0.5f, 0.5f }, { -0.5f, -0.5f }, { 0.5f, -0.5f }, { 0.5f, 0.5f } };
	static const float uvs[4][2] = { { 0.f, 0.f }, { 0.f, 1.f }, { 1.f, 1.f }, { 1.f, 0.f } };

	Int total = 0;
	// far to near, so the soft near flakes blend over the far curtain
	for (Int L = kLayers - 1; L >= 0; --L)
	{
		const LayerDef& d = kLayerDefs[L];
		const LayerBox b = layerBox(f, L);
		DX8Wrapper::Set_Texture(0, d.soft ? s_texSoft : s_texCrisp);

		Int ix = b.x0, iy = b.y0, k = 0;
		Bool done = (b.x0 >= b.x1 || b.y0 >= b.y1);
		while (!done)
		{
			DynamicVBAccessClass vb(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, kBatch * 4);
			Int n = 0;
			{
				DynamicVBAccessClass::WriteLockClass lock(&vb);
				VertexFormatXYZNDUV2* v = lock.Get_Formatted_Vertex_Array();
				while (n < kBatch)
				{
					Flake fl;
					if (flake(f, L, b, ix, iy, k, fl))
					{
						Vector3 w(fl.p.x, fl.p.y, fl.p.z), vs;
						Matrix3D::Transform_Vector(view, w, &vs);
						float depth = -vs.Z;
						float size = fl.size, alpha = fl.alpha;
						if (depth > 1.f
							&& fabsf(vs.X / depth - cx) < planeW * 1.1f + size / depth
							&& fabsf(vs.Y / depth - cy) < planeH * 1.1f + size / depth
							&& depthAdjust(L, depth, pxPerUnit1, minPx, size, alpha))
						{
							const UnsignedInt c = ((UnsignedInt)(alpha * 255.f + 0.5f) << 24) | rgb;
							for (Int i = 0; i < 4; ++i, ++v)
							{
								const Vector3 q = w + camRight * (offs[i][0] * size) + camUp * (offs[i][1] * size);
								v->x = q.X;
								v->y = q.Y;
								v->z = q.Z;
								v->nx = 0; v->ny = 0; v->nz = 0;
								v->diffuse = c;
								v->u1 = uvs[i][0]; v->v1 = uvs[i][1];
								v->u2 = 0; v->v2 = 0;
							}
							++n;
						}
					}
					// next flake
					if (++k >= d.perColumn)
					{
						k = 0;
						if (++ix >= b.x1)
						{
							ix = b.x0;
							if (++iy >= b.y1)
							{
								done = TRUE;
								break;
							}
						}
					}
				}
			}
			if (n > 0)
			{
				DX8Wrapper::Set_Vertex_Buffer(vb);
				DX8Wrapper::Draw_Triangles(0, n * 2, 0, n * 4);
				total += n;
				if (s_draws < 600)
					s_layerCount[L] += n;
			}
		}
	}

	++s_draws;
	if (!s_logged)
	{
		s_logged = TRUE;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSnowFX: drawing upgraded snow (weather texture %s, fall %.1f, 3 layers, %d flakes on the first frame)",
			weatherTexture, (double)fallSpeed, total);
	}
	if (s_draws == 600)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSnowFX: draw 600: %d flakes this frame; average per frame near %d, mid %d, far %d (camera %.0f above the look-at point, %.0f away)",
			total, s_layerCount[0] / 600, s_layerCount[1] / 600, s_layerCount[2] / 600, (double)(f.cam.z - f.look.z), (double)ZhrSnow::lookDistance(f));
	}
	return TRUE;
}
