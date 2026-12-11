// Zero Hour Remastered (RemasterSharpHUD): the picture behind the sharp on-unit markers (rank chevrons, passenger pips,
// ammo pips). Our own redraw of the classic shapes, painted by GameClient/RemasterSharpHUD.h for the exact pixel size
// the markers have at this screen size, so they are never stretched. Drawing only; game logic never comes here.
#include "GameClient/RemasterSharpHUD.h"

#include <vector>

#include "Lib/BaseType.h"
#include "Common/GlobalData.h"
#include "GameClient/Display.h"
#include "GameClient/Image.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{

TextureClass* s_texture = nullptr;
Image* s_images[RemasterSharpHUD::MARKER_COUNT] = { nullptr };
float s_scale = -1.0f;		// the marker scale the picture was painted for
bool s_ready = false;
bool s_logged = false;

void rebuild(float scale)
{
	s_scale = scale;
	s_ready = false;
	REF_PTR_RELEASE(s_texture);

	const RemasterSharpHUD::AtlasLayout layout = RemasterSharpHUD::atlasLayout(scale);
	std::vector<unsigned int> pixels((size_t)layout.size * (size_t)layout.size);
	RemasterSharpHUD::paintAtlas(layout, pixels.data());

	s_texture = NEW TextureClass(layout.size, layout.size, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_1);
	if (s_texture == nullptr)
		return;
	s_texture->Set_Texture_Name("ZHR_SharpHudMarkers");
	SurfaceClass* surface = s_texture->Get_Surface_Level(0);
	if (surface == nullptr)
	{
		REF_PTR_RELEASE(s_texture);
		return;
	}
	Int pitch = 0;
	unsigned char* data = (unsigned char*)surface->Lock(&pitch);
	if (data != nullptr)
	{
		for (int row = 0; row < layout.size; ++row)
			memcpy(data + (size_t)row * pitch, pixels.data() + (size_t)row * layout.size, (size_t)layout.size * 4);
		surface->Unlock();
	}
	REF_PTR_RELEASE(surface);
	if (data == nullptr)
	{
		REF_PTR_RELEASE(s_texture);
		return;
	}

	for (int m = 0; m < RemasterSharpHUD::MARKER_COUNT; ++m)
	{
		if (s_images[m] == nullptr)
		{
			s_images[m] = newInstance(Image);
			s_images[m]->setStatus(IMAGE_STATUS_RAW_TEXTURE);
		}
		Region2D uv;
		uv.lo.x = (Real)layout.x[m] / (Real)layout.size;
		uv.lo.y = (Real)layout.y[m] / (Real)layout.size;
		uv.hi.x = (Real)(layout.x[m] + layout.width[m]) / (Real)layout.size;
		uv.hi.y = (Real)(layout.y[m] + layout.height[m]) / (Real)layout.size;
		ICoord2D size;
		size.x = layout.width[m];
		size.y = layout.height[m];
		s_images[m]->setRawTextureData(s_texture);
		s_images[m]->setUV(&uv);
		s_images[m]->setTextureWidth(layout.size);
		s_images[m]->setTextureHeight(layout.size);
		s_images[m]->setImageSize(&size);
	}
	s_ready = true;

	if (!s_logged)
	{
		s_logged = true;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSharpHUD: on (on-unit markers x%.2f at %d lines; chevron %d x %d pixels, own redraw %d x %d)",
			scale, TheDisplay ? (Int)TheDisplay->getHeight() : 0,
			layout.width[RemasterSharpHUD::MARKER_HEROIC], layout.height[RemasterSharpHUD::MARKER_HEROIC], layout.size, layout.size);
	}
}

}	// namespace

/// Our redraw of one marker, painted for this marker scale: its image size is the exact pixel size to draw it at.
/// nullptr when it cannot be made (the caller then draws the classic picture).
const Image* RemasterSharpHUD_MarkerImage(int marker, float scale)
{
	if (marker < 0 || marker >= RemasterSharpHUD::MARKER_COUNT)
		return nullptr;
	if (TheGlobalData == nullptr || TheGlobalData->m_headless)
		return nullptr;
	if (s_scale < 0.0f || fabsf(scale - s_scale) > 0.001f)
		rebuild(scale);
	return s_ready ? s_images[marker] : nullptr;
}
