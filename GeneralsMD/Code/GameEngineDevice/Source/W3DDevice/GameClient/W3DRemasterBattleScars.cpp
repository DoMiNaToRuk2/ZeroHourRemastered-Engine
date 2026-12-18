// 0 Hour Remastered (battle scars): lasting scorch marks on the ground. VISUAL ONLY - see W3DRemasterBattleScars.h.
#include "W3DDevice/GameClient/W3DRemasterBattleScars.h"
#include "W3DDevice/GameClient/W3DRemasterBattleScarsMath.h"
#include "W3DDevice/GameClient/W3DRemasterGrass.h"	// grasstune: test marks burn the grass

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <future>
#include <vector>

#include "Common/GlobalData.h"
#include "Common/GameType.h"
#include "Common/MapObject.h"
#include "GameClient/RemasterBattleScars.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "W3DDevice/GameClient/W3DView.h"
#include "WW3D2/camera.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/dx8fvf.h"
#include "WW3D2/shader.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "WWMath/aabox.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

using namespace RemasterScarsMath;

namespace
{
// ---- tuning ----
const float TILE_SIZE = 320.0f;	// the marks are batched per square patch of ground this wide (world units)
const float LIFT = 0.25f;	// drawn this far above the ground (the classic marks: 0.0625 on the ground's own vertices)
const int MAX_TILE_INDICES = 65532;	// 16-bit index buffers
const int MAX_TILE_VERTICES = 65000;
const float MAX_RADIUS = 420.0f;
const float AUTO_MAX_ABOVE_GROUND = 14.0f;	// an automatic mark only for a blast this close to the ground
const UnsignedInt CHECK_FRAMES = LOGICFRAMES_PER_SECOND / 2;	// how often (logic frames) the count limit and the dead marks are looked at
const UnsignedInt FADE_CHECK_FRAMES = LOGICFRAMES_PER_SECOND;	// how often a patch looks whether one of its marks moved a fade step
const UnsignedInt HURRY_CHECK_FRAMES = LOGICFRAMES_PER_SECOND / 4;	// ... while a mark in it is on its short way out (count limit)
const Int FADE_REBUILDS_PER_FRAME = 1;	// patches rebuilt in one frame because of a fade step (new marks are never held back)
const UnsignedInt ABSORB_FRAMES = 45 * LOGICFRAMES_PER_SECOND;	// a wreck's patch swallows another mark on its spot for this long
const int CPU_MIP = 3;	// the copy of the pictures the stacking limit reads: 32 x 32 a picture
const int CPU_PIXELS = ATLAS_PIXELS >> CPU_MIP, CPU_CELL = CELL_PIXELS >> CPU_MIP;
const UnsignedInt LOG_FRAMES = 30 * LOGICFRAMES_PER_SECOND;	// a statistics line to the log this often (when something changed)
const int DEDUPE_LOOKBACK = 600;	// a new mark is compared with this many of the newest ones
// fpsnight 2026-12-18 (drawing cost):
const float FAINT_ALPHA = 0.02f;	// a mark fainter than this is not drawn: about one step of its fade
const float UNDER_FAINT_ALPHA = 0.004f;	// an older mark under a new one still holds it back down to this (many faint old marks together count)
const unsigned MIN_POLY_ALPHA = 2;	// a piece of a mark whose every corner the stacking limit holds below this (of 255) is not drawn
const float GRID_CELL = 160.0f;	// the lookup grid for "which older marks lie under this one"
const int GRID_MAX_CELLS = 128;	// per side (a bigger map gets bigger cells)
const float SOOT_SKIP = 1.0f * 255.0f;	// a piece whose strongest soot x vertex alpha (both of 255) is below this darkens nothing visibly
const float EXTENT_MARGIN = 0.06f;	// kept past a picture's last soot (of its half width): the blur of the smaller texture copies far away
const UnsignedInt REBUILD_GAP_DRAWS = 8;	// an already drawn patch is cut again at most this often (frames) for its new marks
const UnsignedInt REBUILD_GAP_LOGIC = LOGICFRAMES_PER_SECOND / 10;	// ... and at most every 0.1 s of game time (fast PCs draw many frames a step)
const Int DIRTY_REBUILDS_PER_FRAME = 2;	// ... and at most this many such patches in one frame (a patch not drawn yet never waits)

struct Mark
{
	float x, y;
	float radius;
	float cosA, sinA;
	float strength;
	UnsignedInt birth;	// logic frame
	UnsignedInt aged;	// logic frames it is older than its birth says (testing aid: marks that are already old)
	Int evictFrame;	// logic frame the count limit pushed it out at, -1 = not pushed out
	Int tile;	// tile key
	UnsignedByte variant;
	UnsignedByte kind;
	UnsignedByte permanent;	// painted on the map: never fades, never counted
	UnsignedByte step;	// fade step it was last built with
	UnsignedByte test;	// laid by the testing aid (-remasterBattleScarsFill)
	UnsignedByte hull;	// the burnt patch of a wreck, sized and turned like its hull (W3DRemasterBattleScars_AddWreckPatch)
};

struct Tile
{
	Int key;
	Int marks;	// marks living in it
	Bool dirty;
	UnsignedInt checkFrame;
	UnsignedInt hurryUntil;	// a mark in it is being pushed out: look at its fade more often until this logic frame
	UnsignedInt signature;
	DX8VertexBufferClass* vb;
	DX8IndexBufferClass* ib;
	Int vbCapacity, ibCapacity;
	Int vertexCount, indexCount;
	float minX, minY, maxX, maxY, minZ, maxZ;	// what its marks cover (for culling)
	UnsignedInt builtDraw;	// s_drawCount when it was last cut to the ground
	float area[5];	// statistics: ground its pieces cover by strength (see s_drawnArea)
};

/// Our painted scorch pictures. Applied by itself like the classic ScorchTextureClass, but the mark's fade comes from
/// the vertex alpha (the classic one ignores it).
class ScarTextureClass : public TextureClass
{
public:
	ScarTextureClass() : TextureClass(ATLAS_PIXELS, ATLAS_PIXELS, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_8) {}
	virtual void Apply(unsigned int stage) override
	{
		TextureClass::Apply(stage);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXCOORDINDEX, 0);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ALPHABLENDENABLE, true);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	}
};

std::vector<Mark> s_marks;	// oldest first
std::vector<Tile> s_tiles;
ScarTextureClass* s_texture = nullptr;
std::vector<unsigned char> s_cpuAlpha;	// how much soot each picture has where (a small copy of the sheet's alpha), for the stacking limit
const int MAX_GRID = 32;	// blocks per side of a picture in s_maxGrid
unsigned char s_maxGrid[ATLAS_CELLS * ATLAS_CELLS * MAX_GRID * MAX_GRID];	// per picture and block: its strongest soot (alpha, full-size sheet)
bool s_maxGridReady = false;

/// The strongest soot of picture v anywhere in the local square lx0..lx1, ly0..ly1 (-1..1), one block wider all round
/// (texture filtering reaches a little past a block).
unsigned maxSootIn(int v, float lx0, float lx1, float ly0, float ly1)
{
	if (!s_maxGridReady || v < 0 || v >= ATLAS_CELLS * ATLAS_CELLS)
		return 255;
	int x0 = (int)floorf((lx0 * 0.5f + 0.5f) * (float)MAX_GRID) - 1, x1 = (int)floorf((lx1 * 0.5f + 0.5f) * (float)MAX_GRID) + 1;
	int y0 = (int)floorf((ly0 * 0.5f + 0.5f) * (float)MAX_GRID) - 1, y1 = (int)floorf((ly1 * 0.5f + 0.5f) * (float)MAX_GRID) + 1;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > MAX_GRID - 1) x1 = MAX_GRID - 1;
	if (y1 > MAX_GRID - 1) y1 = MAX_GRID - 1;
	unsigned top = 0;
	const unsigned char* g = s_maxGrid + (size_t)v * MAX_GRID * MAX_GRID;
	for (int y = y0; y <= y1; ++y)
		for (int x = x0; x <= x1; ++x)
			if (g[y * MAX_GRID + x] > top)
				top = g[y * MAX_GRID + x];
	return top;
}

float s_extent[ATLAS_CELLS * ATLAS_CELLS] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };	// per picture: soot reaches this far out (of its half width)
bool s_textureFailed = false;
bool s_settingsRead = false;
UnsignedInt s_lifeFrames = 900 * 30;	// 0 = never fade
Int s_maxMarks = 1500;
UnsignedInt s_lastHousekeeping = 0xFFFFFFFFu;
UnsignedInt s_lastLog = 0;

// statistics (for the log)
struct Stats
{
	UnsignedInt classic, autoBlast, autoWreck, satellites, refreshed, absorbed, expired, pushedOut, skippedAir, skippedWater, rebuilds, overflow, test, hull, held;
};
Stats s_stats = {};
Stats s_statsLogged = {};
Int s_lastDrawnTiles = 0, s_lastDrawnTris = 0;
bool s_loggedFirstDraw = false;
bool s_logNow = false;

// testing aid: -remasterBattleScarsFill <count> [-remasterBattleScarsFillAt <frame>] [-remasterBattleScarsFillX <x> -remasterBattleScarsFillY <y>]
Int s_fillCount = -1;	// -1 = command line not read yet, 0 = off
unsigned s_minPolyAlpha = MIN_POLY_ALPHA;	// testing aid -remasterBattleScarsMinAlpha <n> (0..64)
float s_sootSkip = SOOT_SKIP;	// testing aid -remasterBattleScarsSootSkip <tenths of a step of 255>, 0 = off
double s_drawnArea[5] = {};	// statistics: ground the patches in view cover (last frame), left out / alpha <8 / 8-15 / 16-31 / 32+ (of 255)
Int commandLineNumber(const char* word);
UnsignedInt s_fillAtFrame = 2;
bool s_fillPlaced = false;
UnsignedInt s_fillFrame = 0;
float s_fillX = 0.0f, s_fillY = 0.0f;
Int s_fillWantX = -1, s_fillWantY = -1;	// the middle from the command line (-1 = where the camera looks)

UnsignedInt nowFrame()
{
	return TheGameLogic ? TheGameLogic->getFrame() : 0;
}

void readSettings()
{
	if (s_settingsRead || TheGlobalData == nullptr)
		return;
	s_settingsRead = true;
	float life = TheGlobalData->m_remasterBattleScarsLife;
	if (TheGlobalData->m_remasterBattleScarsLifeSwitch.isNotEmpty())
		life = (float)atof(TheGlobalData->m_remasterBattleScarsLifeSwitch.str());
	if (!(life > 0.0f))
		life = 0.0f;	// never fade
	else if (life < 5.0f)
		life = 5.0f;	// the command line may go lower than Options.ini's 30 (testing aid)
	else if (life > 7200.0f)
		life = 7200.0f;
	s_lifeFrames = (UnsignedInt)(life * (float)FRAMES_PER_SECOND);
	Int most = TheGlobalData->m_remasterBattleScarsMax;
	if (TheGlobalData->m_remasterBattleScarsMaxSwitch.isNotEmpty())
		most = atoi(TheGlobalData->m_remasterBattleScarsMaxSwitch.str());
	s_maxMarks = most < 10 ? 10 : (most > 4000 ? 4000 : most);
	const Int sootSkip = commandLineNumber("-remasterBattleScarsSootSkip");	// testing aid: x 255 (default 1 step of 255)
	s_sootSkip = sootSkip < 0 ? SOOT_SKIP : (float)sootSkip * 255.0f / 10.0f;
	const Int minAlpha = commandLineNumber("-remasterBattleScarsMinAlpha");
	s_minPolyAlpha = minAlpha < 0 ? MIN_POLY_ALPHA : (minAlpha > 64 ? 64u : (unsigned)minAlpha);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: on (marks last %u s, at most %d, %d pictures)",
		(unsigned)(s_lifeFrames / FRAMES_PER_SECOND), s_maxMarks, ATLAS_CELLS * ATLAS_CELLS);
}

Int tileKeyFor(float x, float y)
{
	const Int tx = (Int)floorf(x / TILE_SIZE) + 512;
	const Int ty = (Int)floorf(y / TILE_SIZE) + 512;
	return (ty << 12) | (tx & 0xFFF);
}

Tile& tileFor(Int key)
{
	for (Tile& t : s_tiles)
		if (t.key == key)
			return t;
	Tile t = {};
	t.key = key;
	t.dirty = TRUE;
	t.minX = t.minY = t.minZ = 1.0e30f;
	t.maxX = t.maxY = t.maxZ = -1.0e30f;
	s_tiles.push_back(t);
	return s_tiles.back();
}

Tile* findTile(Int key)
{
	for (Tile& t : s_tiles)
		if (t.key == key)
			return &t;
	return nullptr;
}

void growTileBounds(Tile& t, const Mark& m)
{
	const float half = m.radius * 1.4143f;
	if (m.x - half < t.minX) t.minX = m.x - half;
	if (m.y - half < t.minY) t.minY = m.y - half;
	if (m.x + half > t.maxX) t.maxX = m.x + half;
	if (m.y + half > t.maxY) t.maxY = m.y + half;
}

int stepOf(const Mark& m, UnsignedInt now)
{
	if (m.permanent)
		return ALPHA_STEPS;
	// the fade maths counts in 30ths of a second; this game's logic may run at another rate (60 a second here)
	const UnsignedInt age = (UnsignedInt)(((unsigned long long)(now >= m.birth ? now - m.birth : 0) + m.aged) * FRAMES_PER_SECOND / LOGICFRAMES_PER_SECOND);
	Int evictAge = -1;
	if (m.evictFrame >= 0)
		evictAge = (Int)now > m.evictFrame ? (Int)(((Int)now - m.evictFrame) * (Int)FRAMES_PER_SECOND / (Int)LOGICFRAMES_PER_SECOND) : 0;
	return fadeStep(age, s_lifeFrames, evictAge);
}

void releaseTileBuffers(Tile& t)
{
	REF_PTR_RELEASE(t.vb);
	REF_PTR_RELEASE(t.ib);
	t.vbCapacity = t.ibCapacity = 0;
	t.vertexCount = t.indexCount = 0;
	t.dirty = TRUE;
}

// fpsnight item 2: the picture sheet is painted on a worker thread when a map starts loading (W3DRemasterBattleScars_Prepare),
// once per run of the game: the next maps only put the kept pixels on the card again. It was painted at the match's first
// scorch mark (a ~275 ms freeze). The worker does pure maths into buffers sized beforehand (no engine calls, no allocation).
const int SHEET_LEVELS = 8;
struct PaintedSheet
{
	std::vector<uint32_t> level[SHEET_LEVELS];	// full size, then each next smaller copy (each pixel the average of 2 x 2)
	float extent[ATLAS_CELLS * ATLAS_CELLS];
	unsigned char maxGrid[ATLAS_CELLS * ATLAS_CELLS * MAX_GRID * MAX_GRID];
};
PaintedSheet s_sheet;
std::future<void> s_sheetJob;
bool s_sheetStarted = false;

void paintSheet(PaintedSheet* sheet)
{
	std::vector<uint32_t>& top = sheet->level[0];
	paintAtlas(top.data());
	// fpsnight: how far out from its middle each picture has any soot at all (the full-size sheet), so the ground beyond it
	// is not cut and blended for nothing
	for (int v = 0; v < ATLAS_CELLS * ATLAS_CELLS; ++v)
	{
		const int col = v % ATLAS_CELLS, row = v / ATLAS_CELLS;
		float most2 = 0.0f;
		for (int py = 0; py < CELL_PIXELS; ++py)
		{
			const uint32_t* line = top.data() + (size_t)(row * CELL_PIXELS + py) * ATLAS_PIXELS + (size_t)col * CELL_PIXELS;
			const float ly = ((float)py + 0.5f) * (2.0f / (float)CELL_PIXELS) - 1.0f;
			for (int px = 0; px < CELL_PIXELS; ++px)
			{
				if ((line[px] >> 24) == 0)
					continue;
				const float lx = ((float)px + 0.5f) * (2.0f / (float)CELL_PIXELS) - 1.0f;
				const float d2 = lx * lx + ly * ly;
				if (d2 > most2)
					most2 = d2;
			}
		}
		const float reach = sqrtf(most2) + EXTENT_MARGIN;
		sheet->extent[v] = reach < 1.0f ? reach : 1.0f;	// never more than before (the circle that fits the square)
		// the strongest soot in each block of the picture (full size), for leaving out pieces that would blend nothing
		const int block = CELL_PIXELS / MAX_GRID;
		for (int by = 0; by < MAX_GRID; ++by)
			for (int bx = 0; bx < MAX_GRID; ++bx)
			{
				unsigned topA = 0;
				for (int py = by * block; py < (by + 1) * block; ++py)
				{
					const uint32_t* line = top.data() + (size_t)(row * CELL_PIXELS + py) * ATLAS_PIXELS + (size_t)col * CELL_PIXELS + (size_t)bx * block;
					for (int px = 0; px < block; ++px)
						if ((line[px] >> 24) > topA)
							topA = line[px] >> 24;
				}
				sheet->maxGrid[(size_t)v * MAX_GRID * MAX_GRID + (size_t)by * MAX_GRID + bx] = (unsigned char)topA;
			}
	}
	int size = ATLAS_PIXELS;
	for (int mip = 1; mip < SHEET_LEVELS && size > 1; ++mip)
	{
		halve(sheet->level[mip - 1].data(), size, sheet->level[mip].data());
		size /= 2;
	}
}

/// Starts painting the sheet on a worker thread (once per run of the game).
void startSheet()
{
	if (s_sheetStarted)
		return;
	s_sheetStarted = true;
	int size = ATLAS_PIXELS;
	for (int mip = 0; mip < SHEET_LEVELS; ++mip)
	{
		s_sheet.level[mip].resize((size_t)size * size);	// sized here (main thread): the worker allocates nothing
		size = size > 1 ? size / 2 : 1;
	}
	try
	{
		s_sheetJob = std::async(std::launch::async, []() { paintSheet(&s_sheet); });
	}
	catch (...)
	{
		s_sheetJob = std::future<void>();
		paintSheet(&s_sheet);	// no worker thread to be had: paint it here
	}
}

void ensureTexture()
{
	if (s_texture != nullptr || s_textureFailed)
		return;
	const DWORD t0 = GetTickCount();
	startSheet();
	if (s_sheetJob.valid())
		s_sheetJob.wait();	// normally long done: the map's loading started it
	const DWORD waited = GetTickCount() - t0;
	s_texture = NEW ScarTextureClass;
	s_texture->Set_Texture_Name("ZHR_BattleScars");
	memcpy(s_extent, s_sheet.extent, sizeof(s_extent));
	memcpy(s_maxGrid, s_sheet.maxGrid, sizeof(s_maxGrid));
	s_maxGridReady = true;
	{
		char line[160] = "";
		for (int v = 0; v < ATLAS_CELLS * ATLAS_CELLS; ++v)
			snprintf(line + strlen(line), sizeof(line) - strlen(line), " %.2f", (double)s_extent[v]);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: picture reach%s", line);
	}
	int size = ATLAS_PIXELS;
	for (unsigned mip = 0; mip < (unsigned)SHEET_LEVELS && size >= 1; ++mip)
	{
		SurfaceClass* surf = s_texture->Get_Surface_Level(mip);
		if (surf == nullptr)
		{
			if (mip == 0)
				s_textureFailed = true;
			break;
		}
		const std::vector<uint32_t>& level = s_sheet.level[mip];
		if (size == CPU_PIXELS)
		{
			s_cpuAlpha.resize((size_t)size * size);
			for (size_t i = 0; i < s_cpuAlpha.size(); ++i)
				s_cpuAlpha[i] = (unsigned char)(level[i] >> 24);
		}
		Int pitch = 0;
		unsigned char* data = (unsigned char*)surf->Lock(&pitch);
		if (data != nullptr)
		{
			for (int row = 0; row < size; ++row)
				memcpy(data + (size_t)row * pitch, level.data() + (size_t)row * size, (size_t)size * 4);
			surf->Unlock();
		}
		else if (mip == 0)
			s_textureFailed = true;
		REF_PTR_RELEASE(surf);
		if (size == 1)
			break;
		size /= 2;
	}
	if (s_textureFailed)
	{
		REF_PTR_RELEASE(s_texture);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: could not make the ZHR_BattleScars texture, marks are not drawn");
	}
	else
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: ZHR_BattleScars texture on the card in %u ms (%u ms of it waiting for the painting)",
			(unsigned)(GetTickCount() - t0), (unsigned)waited);
}

unsigned lightColour()
{
	// the ground's general light level, as the classic marks use it (ambient + half the sun)
	float r = TheGlobalData->m_terrainAmbient[0].red + TheGlobalData->m_terrainDiffuse[0].red * 0.5f;
	float g = TheGlobalData->m_terrainAmbient[0].green + TheGlobalData->m_terrainDiffuse[0].green * 0.5f;
	float b = TheGlobalData->m_terrainAmbient[0].blue + TheGlobalData->m_terrainDiffuse[0].blue * 0.5f;
	const unsigned R = (unsigned)(clamp01(r) * 255.0f), G = (unsigned)(clamp01(g) * 255.0f), B = (unsigned)(clamp01(b) * 255.0f);
	return (R << 16) | (G << 8) | B;
}

std::vector<VertexFormatXYZDUV1> s_buildVerts;
std::vector<unsigned short> s_buildIndices;

/// An older mark lying (partly) under the one being built.
struct Under
{
	float x, y, inv, cosA, sinA, alpha;
	int variant;
};
std::vector<Under> s_under;
std::vector<float> s_markAlpha;	// every mark's strength right now (strength x fade), same order as s_marks
std::vector<float> s_roomGrid;	// per ground corner under the mark being built: how much of its strength the limit leaves (-1 = not worked out yet)

/// How much of the ground at this place the older marks (s_under) already cover, 0..cap (the stacking limit there).
float coveredAt(float x, float y, float cap)
{
	float clear = 1.0f;
	for (const Under& u : s_under)
	{
		const float dx = x - u.x, dy = y - u.y;
		const float lx = (dx * u.cosA + dy * u.sinA) * u.inv;
		if (lx <= -1.0f || lx >= 1.0f)
			continue;
		const float ly = (-dx * u.sinA + dy * u.cosA) * u.inv;
		if (ly <= -1.0f || ly >= 1.0f)
			continue;
		const int px = (u.variant % ATLAS_CELLS) * CPU_CELL + (int)((0.5f + 0.5f * lx) * (float)CPU_CELL);
		const int py = (u.variant / ATLAS_CELLS) * CPU_CELL + (int)((0.5f + 0.5f * ly) * (float)CPU_CELL);
		clear *= 1.0f - u.alpha * (float)s_cpuAlpha[(size_t)py * CPU_PIXELS + px] * (1.0f / 255.0f);
		if (clear <= 1.0f - cap)
			return cap;
	}
	return 1.0f - clear;
}

// fpsnight: what every rebuild of one frame shares, made once a frame (was once per rebuild, and every mark looked through
// all older marks of the map): each mark's strength now, and a grid of the visible marks by the square they cover.
UnsignedInt s_drawCount = 0;	// W3DRemasterBattleScars_Draw calls
UnsignedInt s_frameDataDraw = 0xFFFFFFFFu;	// s_drawCount the data below was made for
std::vector<int> s_gridStart;	// per grid cell: where its marks start in s_gridList (one more entry at the end)
std::vector<int> s_gridList;	// mark numbers, oldest first in every cell
int s_gridW = 0, s_gridH = 0;
float s_gridX0 = 0.0f, s_gridY0 = 0.0f, s_gridCell = GRID_CELL;
std::vector<unsigned> s_seenStamp;	// per mark: the gather it was last taken in (no doubles from marks in several cells)
unsigned s_seenNow = 0;
std::vector<int> s_gathered;

void gridRange(float x, float y, float half, int* gx0, int* gy0, int* gx1, int* gy1)
{
	const float inv = 1.0f / s_gridCell;
	int a = (int)floorf((x - half - s_gridX0) * inv), b = (int)floorf((y - half - s_gridY0) * inv);
	int c = (int)floorf((x + half - s_gridX0) * inv), d = (int)floorf((y + half - s_gridY0) * inv);
	*gx0 = a < 0 ? 0 : (a >= s_gridW ? s_gridW - 1 : a);
	*gy0 = b < 0 ? 0 : (b >= s_gridH ? s_gridH - 1 : b);
	*gx1 = c < 0 ? 0 : (c >= s_gridW ? s_gridW - 1 : c);
	*gy1 = d < 0 ? 0 : (d >= s_gridH ? s_gridH - 1 : d);
}

void prepareFrameData(UnsignedInt now)
{
	if (s_frameDataDraw == s_drawCount)
		return;
	s_frameDataDraw = s_drawCount;
	const size_t n = s_marks.size();
	s_markAlpha.resize(n);
	float x0 = 1.0e30f, y0 = 1.0e30f, x1 = -1.0e30f, y1 = -1.0e30f;
	for (size_t i = 0; i < n; ++i)
	{
		const Mark& m = s_marks[i];
		s_markAlpha[i] = clamp01(m.strength * (float)stepOf(m, now) / (float)ALPHA_STEPS);
		const float half = m.radius * 1.4143f;
		if (m.x - half < x0) x0 = m.x - half;
		if (m.y - half < y0) y0 = m.y - half;
		if (m.x + half > x1) x1 = m.x + half;
		if (m.y + half > y1) y1 = m.y + half;
	}
	s_gridList.clear();
	s_gridW = s_gridH = 0;
	if (s_cpuAlpha.empty() || n == 0)
		return;
	s_gridX0 = x0;
	s_gridY0 = y0;
	const float span = (x1 - x0 > y1 - y0) ? x1 - x0 : y1 - y0;
	s_gridCell = GRID_CELL;
	if (span / s_gridCell > (float)(GRID_MAX_CELLS - 1))
		s_gridCell = span / (float)(GRID_MAX_CELLS - 1);
	s_gridW = (int)((x1 - x0) / s_gridCell) + 1;
	s_gridH = (int)((y1 - y0) / s_gridCell) + 1;
	if (s_gridW > GRID_MAX_CELLS) s_gridW = GRID_MAX_CELLS;
	if (s_gridH > GRID_MAX_CELLS) s_gridH = GRID_MAX_CELLS;
	s_gridStart.assign((size_t)s_gridW * s_gridH + 1, 0);
	// two passes (count, then fill): one flat list, no allocations per cell
	for (int pass = 0; pass < 2; ++pass)
	{
		if (pass == 1)
		{
			int sum = 0;
			for (size_t c = 0; c < s_gridStart.size(); ++c)
			{
				const int k = s_gridStart[c];
				s_gridStart[c] = sum;
				sum += k;
			}
			s_gridList.resize((size_t)sum);
		}
		std::vector<int>& fill = s_gathered;	// per cell: next free slot (pass 1)
		if (pass == 1)
			fill.assign(s_gridStart.begin(), s_gridStart.end());
		for (size_t i = 0; i < n; ++i)
		{
			if (s_markAlpha[i] <= UNDER_FAINT_ALPHA)
				continue;
			const Mark& m = s_marks[i];
			int gx0, gy0, gx1, gy1;
			gridRange(m.x, m.y, m.radius * 1.4143f, &gx0, &gy0, &gx1, &gy1);
			for (int gy = gy0; gy <= gy1; ++gy)
				for (int gx = gx0; gx <= gx1; ++gx)
				{
					const size_t c = (size_t)gy * s_gridW + gx;
					if (pass == 0)
						++s_gridStart[c];
					else
						s_gridList[(size_t)fill[c]++] = (int)i;
				}
		}
	}
	s_gathered.clear();
	if (s_seenStamp.size() < n)
		s_seenStamp.resize(n, 0u);
}

/// The older marks under mark number index (they are before it in s_marks; any patch of ground).
void gatherUnder(size_t index)
{
	s_under.clear();
	if (s_cpuAlpha.empty() || s_gridW == 0)
		return;
	const Mark& m = s_marks[index];
	// Two marks closer than their reach (below) cover squares that overlap, so they share a grid cell.
	int gx0, gy0, gx1, gy1;
	gridRange(m.x, m.y, m.radius * 1.4143f, &gx0, &gy0, &gx1, &gy1);
	if (++s_seenNow == 0)
	{
		std::fill(s_seenStamp.begin(), s_seenStamp.end(), 0u);
		s_seenNow = 1;
	}
	s_gathered.clear();
	for (int gy = gy0; gy <= gy1; ++gy)
		for (int gx = gx0; gx <= gx1; ++gx)
		{
			const size_t c = (size_t)gy * s_gridW + gx;
			for (int k = s_gridStart[c], e = s_gridStart[c + 1]; k < e; ++k)
			{
				const int j = s_gridList[(size_t)k];
				if ((size_t)j >= index)
					break;	// oldest first: the rest of the cell is newer
				if (s_seenStamp[(size_t)j] == s_seenNow)
					continue;
				s_seenStamp[(size_t)j] = s_seenNow;
				const Mark& o = s_marks[(size_t)j];
				const float reach = (m.radius + o.radius) * 1.4143f;
				const float dx = o.x - m.x, dy = o.y - m.y;
				if (dx * dx + dy * dy >= reach * reach)
					continue;
				s_gathered.push_back(j);
			}
		}
	std::sort(s_gathered.begin(), s_gathered.end());	// the same order as before (oldest first)
	for (int j : s_gathered)
	{
		const Mark& o = s_marks[(size_t)j];
		Under u;
		u.x = o.x; u.y = o.y; u.inv = 1.0f / o.radius; u.cosA = o.cosA; u.sinA = o.sinA; u.alpha = s_markAlpha[(size_t)j]; u.variant = o.variant;
		s_under.push_back(u);
	}
}

/// Cut one mark to the ground and add its triangles. alpha = its strength now; where older marks lie under it (s_under)
/// it is drawn weaker, so that all of them together never cover more of the ground than the stacking limit of the place (stackCapAt).
/// FALSE = the tile's buffers are full.
bool buildMark(BaseHeightMapRenderObjClass* terrain, WorldHeightMap* map, const Mark& m, float alpha, unsigned light, Tile& t, bool* held)
{
	const Int border = map->getBorderSizeInline();
	const float half = m.radius * (fabsf(m.cosA) + fabsf(m.sinA));
	Int minX = (Int)floorf((m.x - half) / MAP_XY_FACTOR), maxX = (Int)floorf((m.x + half) / MAP_XY_FACTOR);
	Int minY = (Int)floorf((m.y - half) / MAP_XY_FACTOR), maxY = (Int)floorf((m.y + half) / MAP_XY_FACTOR);
	if (minX < -border) minX = -border;
	if (minY < -border) minY = -border;
	if (maxX > map->getXExtent() - border - 2) maxX = map->getXExtent() - border - 2;
	if (maxY > map->getYExtent() - border - 2) maxY = map->getYExtent() - border - 2;
	const unsigned plain = ((unsigned)(alpha * 255.0f + 0.5f) << 24) | light;
	const float reachOf = m.variant < ATLAS_CELLS * ATLAS_CELLS ? s_extent[m.variant] : 1.0f;
	// (a mark with nothing under it is held to the limit of its place too: a pool of marks is never lighter than one mark)
	const bool limited = !s_cpuAlpha.empty() && maxX >= minX && maxY >= minY;
	const Int gridW = maxX - minX + 2;
	if (limited)
		s_roomGrid.assign((size_t)gridW * (size_t)(maxY - minY + 2), -1.0f);
	for (Int j = minY; j <= maxY; ++j)
	{
		for (Int i = minX; i <= maxX; ++i)
		{
			const float x0 = (float)i * MAP_XY_FACTOR, x1 = x0 + MAP_XY_FACTOR;
			const float y0 = (float)j * MAP_XY_FACTOR, y1 = y0 + MAP_XY_FACTOR;
			{
				// every picture is clear outside the circle that fits its square: cells wholly out there are left out
				// (a fifth fewer triangles, which counts for the great burns)
				// fpsnight: the circle is the picture's own soot reach, and a cell counts by its nearest point to the middle
				const float hc = MAP_XY_FACTOR * 0.5f;
				float dx = fabsf(x0 + hc - m.x) - hc, dy = fabsf(y0 + hc - m.y) - hc;
				if (dx < 0.0f) dx = 0.0f;
				if (dy < 0.0f) dy = 0.0f;
				const float reach = m.radius * reachOf;
				if (dx * dx + dy * dy > reach * reach)
					continue;
			}
			const float z00 = (float)terrain->getClipHeight(i + border, j + border) * MAP_HEIGHT_SCALE + LIFT;
			const float z10 = (float)terrain->getClipHeight(i + 1 + border, j + border) * MAP_HEIGHT_SCALE + LIFT;
			const float z01 = (float)terrain->getClipHeight(i + border, j + 1 + border) * MAP_HEIGHT_SCALE + LIFT;
			const float z11 = (float)terrain->getClipHeight(i + 1 + border, j + 1 + border) * MAP_HEIGHT_SCALE + LIFT;
			float tris[2][3][3];
			if (map->getFlipState(i + border, j + border))
			{
				// the ground's own split of this cell (same as the classic marks): corner 10 - 01
				const float a[3][3] = { { x1, y0, z10 }, { x0, y1, z01 }, { x0, y0, z00 } };
				const float b[3][3] = { { x1, y0, z10 }, { x1, y1, z11 }, { x0, y1, z01 } };
				memcpy(tris[0], a, sizeof(a));
				memcpy(tris[1], b, sizeof(b));
			}
			else
			{
				const float a[3][3] = { { x0, y0, z00 }, { x1, y1, z11 }, { x0, y1, z01 } };
				const float b[3][3] = { { x0, y0, z00 }, { x1, y0, z10 }, { x1, y1, z11 } };
				memcpy(tris[0], a, sizeof(a));
				memcpy(tris[1], b, sizeof(b));
			}
			for (int k = 0; k < 2; ++k)
			{
				ClipVertex poly[CLIP_MAX];
				const int n = clipTriangle(tris[k], m.x, m.y, m.radius, m.cosA, m.sinA, poly);
				if (n < 3)
					continue;
				if ((Int)s_buildVerts.size() + n > MAX_TILE_VERTICES || (Int)s_buildIndices.size() + (n - 2) * 3 > MAX_TILE_INDICES)
					return false;
				const unsigned short base = (unsigned short)s_buildVerts.size();
				float room[4] = { 1.0f, 1.0f, 1.0f, 1.0f };	// at this cell's corners 00, 10, 01, 11
				if (limited)
				{
					for (int c = 0; c < 4; ++c)
					{
						float& slot = s_roomGrid[(size_t)(j - minY + (c >> 1)) * gridW + (size_t)(i - minX + (c & 1))];
						if (slot < 0.0f)
						{
							const float px = (c & 1) ? x1 : x0, py = (c >> 1) ? y1 : y0;
							const float cap = stackCapAt(px, py);
							const float covered = coveredAt(px, py, cap);
							slot = capAlpha(alpha, covered, cap) / alpha;
							if (slot < 0.98f && covered > 0.02f)
								*held = true;
						}
						room[c] = slot;
					}
				}
				// fpsnight: where the limit already holds the place full (every corner of this piece), the piece adds nothing to
				// see but would still be blended over the ground: it is left out
				{
					float most = room[0];
					for (int c = 1; c < 4; ++c)
						if (room[c] > most)
							most = room[c];
					const float top = most * alpha * 255.0f + 0.5f;	// the strongest corner, as the vertex colour will carry it
					float area = 0.0f;	// statistics: ground this piece covers, by how strong it is
					for (int v = 0; v < n; ++v)
					{
						const int w = v + 1 < n ? v + 1 : 0;
						area += poly[v].x * poly[w].y - poly[w].x * poly[v].y;
					}
					area = fabsf(area) * 0.5f;
					bool skip = top < (float)s_minPolyAlpha;
					if (!skip)
					{
						// where the picture itself has (next to) no soot under this piece, it darkens the ground by less than
						// one step of 255 at most: left out too (most of a picture's square is such clear or faint ground)
						float lx0 = poly[0].lx, lx1 = poly[0].lx, ly0 = poly[0].ly, ly1 = poly[0].ly;
						for (int v = 1; v < n; ++v)
						{
							if (poly[v].lx < lx0) lx0 = poly[v].lx;
							if (poly[v].lx > lx1) lx1 = poly[v].lx;
							if (poly[v].ly < ly0) ly0 = poly[v].ly;
							if (poly[v].ly > ly1) ly1 = poly[v].ly;
						}
						skip = (float)maxSootIn(m.variant, lx0, lx1, ly0, ly1) * top < s_sootSkip;
					}
					t.area[skip ? 0 : top < 8.0f ? 1 : top < 16.0f ? 2 : top < 32.0f ? 3 : 4] += area;
					if (skip)
						continue;
				}
				for (int v = 0; v < n; ++v)
				{
					VertexFormatXYZDUV1 out;
					out.x = poly[v].x; out.y = poly[v].y; out.z = poly[v].z;
					out.diffuse = plain;
					if (limited)
					{
						const float fx = clamp01((out.x - x0) / MAP_XY_FACTOR), fy = clamp01((out.y - y0) / MAP_XY_FACTOR);
						const float r = (room[0] + (room[1] - room[0]) * fx) * (1.0f - fy) + (room[2] + (room[3] - room[2]) * fx) * fy;
						out.diffuse = ((unsigned)(alpha * r * 255.0f + 0.5f) << 24) | light;
					}
					atlasUV(m.variant, poly[v].lx, poly[v].ly, &out.u1, &out.v1);
					s_buildVerts.push_back(out);
					if (out.z < t.minZ) t.minZ = out.z;
					if (out.z > t.maxZ) t.maxZ = out.z;
				}
				for (int v = 1; v + 1 < n; ++v)
				{
					s_buildIndices.push_back(base);
					s_buildIndices.push_back((unsigned short)(base + v));
					s_buildIndices.push_back((unsigned short)(base + v + 1));
				}
			}
		}
	}
	return true;
}

unsigned tileSignature(const Tile& t, UnsignedInt now)
{
	unsigned sig = 0;
	for (const Mark& m : s_marks)
		if (m.tile == t.key)
			sig = sig * 31u + (unsigned)stepOf(m, now) + 1u;
	return sig;
}

void rebuildTile(BaseHeightMapRenderObjClass* terrain, WorldHeightMap* map, Tile& t, UnsignedInt now)
{
	s_buildVerts.clear();
	s_buildIndices.clear();
	t.minX = t.minY = t.minZ = 1.0e30f;
	t.maxX = t.maxY = t.maxZ = -1.0e30f;
	memset(t.area, 0, sizeof(t.area));
	const unsigned light = lightColour();
	bool full = false;
	prepareFrameData(now);
	// newest first: if the patch of ground is so full that its buffers run out, it is the oldest marks that are left out
	for (size_t i = s_marks.size(); i-- > 0; )
	{
		Mark& m = s_marks[i];
		if (m.tile != t.key)
			continue;
		growTileBounds(t, m);
		m.step = (UnsignedByte)stepOf(m, now);
		if (m.step == 0 || full)
			continue;
		const float alpha = s_markAlpha[i];
		if (alpha <= FAINT_ALPHA)
			continue;
		gatherUnder(i);
		bool held = false;
		const size_t keepV = s_buildVerts.size(), keepI = s_buildIndices.size();
		const bool fits = buildMark(terrain, map, m, alpha, light, t, &held);
		if (held)
			++s_stats.held;
		if (!fits)
		{
			s_buildVerts.resize(keepV);	// no half marks
			s_buildIndices.resize(keepI);
			full = true;
			++s_stats.overflow;
		}
	}
	t.signature = tileSignature(t, now);
	t.checkFrame = now;
	t.dirty = FALSE;
	t.builtDraw = s_drawCount;
	t.vertexCount = (Int)s_buildVerts.size();
	t.indexCount = (Int)s_buildIndices.size();
	++s_stats.rebuilds;
	if (t.indexCount == 0)
		return;
	if (t.minZ > t.maxZ)
		t.minZ = 0.0f, t.maxZ = 0.0f;
	if (t.vb == nullptr || t.vbCapacity < t.vertexCount)
	{
		REF_PTR_RELEASE(t.vb);
		Int cap = t.vertexCount + t.vertexCount / 2 + 256;
		if (cap > MAX_TILE_VERTICES) cap = MAX_TILE_VERTICES;
		t.vb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)cap, DX8VertexBufferClass::USAGE_DEFAULT));
		t.vbCapacity = cap;
	}
	if (t.ib == nullptr || t.ibCapacity < t.indexCount)
	{
		REF_PTR_RELEASE(t.ib);
		Int cap = t.indexCount + t.indexCount / 2 + 768;
		if (cap > MAX_TILE_INDICES) cap = MAX_TILE_INDICES;
		t.ib = NEW_REF(DX8IndexBufferClass, ((unsigned short)cap));
		t.ibCapacity = cap;
	}
	{
		DX8VertexBufferClass::WriteLockClass lock(t.vb);
		memcpy(lock.Get_Vertex_Array(), s_buildVerts.data(), s_buildVerts.size() * sizeof(VertexFormatXYZDUV1));
	}
	{
		DX8IndexBufferClass::WriteLockClass lock(t.ib);
		memcpy(lock.Get_Index_Array(), s_buildIndices.data(), s_buildIndices.size() * sizeof(unsigned short));
	}
}

Int countedMarks()
{
	Int n = 0;
	for (const Mark& m : s_marks)
		if (!m.permanent && m.evictFrame < 0)
			++n;
	return n;
}

/// Keep to the count limit: the oldest marks over it start their short fade-out.
void pushOutOldest(UnsignedInt now)
{
	Int over = countedMarks() - s_maxMarks;
	for (size_t i = 0; over > 0 && i < s_marks.size(); ++i)
	{
		Mark& m = s_marks[i];
		if (m.permanent || m.evictFrame >= 0)
			continue;
		m.evictFrame = (Int)now;
		if (Tile* t = findTile(m.tile))
			t->hurryUntil = now + EVICT_FRAMES * LOGICFRAMES_PER_SECOND / FRAMES_PER_SECOND + LOGICFRAMES_PER_SECOND;
		++s_stats.pushedOut;
		--over;
	}
}

/// Drop the marks that have faded to nothing.
void sweep(UnsignedInt now)
{
	size_t keep = 0;
	for (size_t i = 0; i < s_marks.size(); ++i)
	{
		const Mark& m = s_marks[i];
		if (stepOf(m, now) == 0)
		{
			if (Tile* t = findTile(m.tile))
			{
				--t->marks;
				t->dirty = TRUE;
			}
			++s_stats.expired;
			continue;
		}
		if (keep != i)
			s_marks[keep] = m;
		++keep;
	}
	s_marks.resize(keep);
}

void logStats(UnsignedInt now)
{
	if (!s_logNow && now - s_lastLog < LOG_FRAMES && now >= s_lastLog)
		return;
	s_logNow = false;
	s_lastLog = now;
	if (memcmp(&s_stats, &s_statsLogged, sizeof(s_stats)) == 0)
		return;
	s_statsLogged = s_stats;
	// where the ground is most scarred (the middle of the marks of the fullest patch): a place for the test pictures to look at
	const Tile* busiest = nullptr;
	for (const Tile& t : s_tiles)
		if (busiest == nullptr || t.marks > busiest->marks)
			busiest = &t;
	double bx = 0.0, by = 0.0;
	Int bn = 0;
	if (busiest != nullptr)
	{
		for (const Mark& m : s_marks)
			if (m.tile == busiest->key)
				bx += m.x, by += m.y, ++bn;
	}
	if (bn > 0)
		bx /= bn, by /= bn;
	// the three fullest patches (their middles), for test pictures
	char top[160] = "";
	{
		const Tile* done[3] = { nullptr, nullptr, nullptr };
		for (int k = 0; k < 3; ++k)
		{
			const Tile* best = nullptr;
			for (const Tile& t : s_tiles)
				if (t.marks > 0 && &t != done[0] && &t != done[1] && (best == nullptr || t.marks > best->marks))
					best = &t;
			if (best == nullptr)
				break;
			done[k] = best;
			double tx = 0.0, ty = 0.0;
			Int tn = 0;
			for (const Mark& m : s_marks)
				if (m.tile == best->key)
					tx += m.x, ty += m.y, ++tn;
			if (tn > 0)
				snprintf(top + strlen(top), sizeof(top) - strlen(top), " %d,%d(%d)", (int)(tx / tn), (int)(ty / tn), (int)tn);
		}
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: f=%u marks %d (classic %u, blast %u, wreck %u, hull patch %u, splatter %u, test %u, refreshed %u, "
		"merged %u, faded %u, pushed out %u, in air %u, on water %u) drawn patches %d tris %d, rebuilds %u (marks held back by the stacking limit %u), full patches %u, "
		"busiest patch at %d,%d (%d marks), top patches%s",
		(unsigned)now, (int)s_marks.size(), s_stats.classic, s_stats.autoBlast, s_stats.autoWreck, s_stats.hull, s_stats.satellites, s_stats.test, s_stats.refreshed,
		s_stats.absorbed, s_stats.expired, s_stats.pushedOut, s_stats.skippedAir, s_stats.skippedWater, s_lastDrawnTiles, s_lastDrawnTris, s_stats.rebuilds,
		s_stats.held, s_stats.overflow, (int)bx, (int)by, (int)bn, top);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: ground of the patches in view (k units^2): left out %.0f (alpha < %u), alpha <8 %.0f, 8-15 %.0f, 16-31 %.0f, 32+ %.0f",
		s_drawnArea[0] / 1000.0, s_minPolyAlpha, s_drawnArea[1] / 1000.0, s_drawnArea[2] / 1000.0, s_drawnArea[3] / 1000.0, s_drawnArea[4] / 1000.0);
}

Mark* addMark(float x, float y, float blastRadius, int kind, bool permanent, UnsignedInt now, bool satellite)
{
	const Pick p = pick(x, y, blastRadius, kind);
	const int pickedKind = kindOfVariant(p.variant);
	// the same spot hit again by the same sort of blast: the mark there becomes fresh again instead of stacking up
	const size_t first = s_marks.size() > (size_t)DEDUPE_LOOKBACK ? s_marks.size() - DEDUPE_LOOKBACK : 0;
	for (size_t i = s_marks.size(); i-- > first; )
	{
		Mark& m = s_marks[i];
		const float limit = p.radius * 0.30f;
		if (fabsf(m.x - x) < limit && fabsf(m.y - y) < limit && m.radius > p.radius * 0.75f && m.radius < p.radius * 1.34f
			&& kindOfVariant(m.variant) == pickedKind)
		{
			if (!m.permanent)
			{
				// fresh soot again: its life starts over
				m.birth = now;
				m.evictFrame = -1;
				if (Tile* t = findTile(m.tile))
					t->dirty = TRUE;
			}
			++s_stats.refreshed;
			return nullptr;
		}
		// A wreck's burnt patch and another mark on the same spot within a short while are one burn (a vehicle's death blast,
		// then the patch its hull leaves when it is gone): the first one stays and takes the bigger size, no doubled dark patch.
		if (!satellite && !permanent && !m.permanent && !m.test && (pickedKind == KIND_WRECK || m.kind == KIND_WRECK) && pickedKind != KIND_BURN
			&& m.kind != KIND_BURN && now >= m.birth && now - m.birth < ABSORB_FRAMES && m.evictFrame < 0)
		{
			const float reach = (m.radius > p.radius ? m.radius : p.radius) * 0.45f;
			const float dx = m.x - x, dy = m.y - y;
			if (dx * dx + dy * dy < reach * reach && p.radius > m.radius * 0.4f && p.radius < m.radius * 2.5f)
			{
				if (p.radius > m.radius && !m.hull)	// a hull's patch keeps the hull's size
					m.radius = p.radius > MAX_RADIUS ? MAX_RADIUS : p.radius;
				if (Tile* t = findTile(m.tile))
					t->dirty = TRUE;
				++s_stats.absorbed;
				return nullptr;
			}
		}
	}
	Mark m = {};
	m.x = x;
	m.y = y;
	m.radius = p.radius > MAX_RADIUS ? MAX_RADIUS : p.radius;
	m.cosA = cosf(p.angle);
	m.sinA = sinf(p.angle);
	m.strength = p.strength;
	m.birth = now;
	m.evictFrame = -1;
	m.tile = tileKeyFor(x, y);
	m.variant = (UnsignedByte)p.variant;
	m.kind = (UnsignedByte)pickedKind;
	m.permanent = permanent ? 1 : 0;
	m.step = (UnsignedByte)ALPHA_STEPS;
	s_marks.push_back(m);
	Tile& t = tileFor(m.tile);
	++t.marks;
	t.dirty = TRUE;
	growTileBounds(t, m);
	if (satellite)
		++s_stats.satellites;
	return &s_marks.back();
}

/// The number after a word on the game's command line (testing aids only; -1 = the word is not there).
Int commandLineNumber(const char* word)
{
	const char* line = GetCommandLineA();
	const size_t n = strlen(word);
	for (const char* at = line; at != nullptr && (at = strstr(at, word)) != nullptr; at += n)
	{
		const char end = at[n];
		if ((at == line || at[-1] == ' ' || at[-1] == '"') && (end == ' ' || end == '"'))
		{
			const char* v = at + n;
			while (*v == ' ' || *v == '"')
				++v;
			return (*v >= '0' && *v <= '9') ? atoi(v) : -1;
		}
	}
	return -1;
}

void removeTestMarks()
{
	size_t keep = 0;
	for (size_t i = 0; i < s_marks.size(); ++i)
	{
		const Mark& m = s_marks[i];
		if (m.test)
		{
			if (Tile* t = findTile(m.tile))
			{
				--t->marks;
				t->dirty = TRUE;
			}
			continue;
		}
		if (keep != i)
			s_marks[keep] = m;
		++keep;
	}
	s_marks.resize(keep);
}

/// Testing aid (-remasterBattleScarsFill <count>, optional -remasterBattleScarsFillAt <frame> and -remasterBattleScarsFillX <x>
/// -remasterBattleScarsFillY <y>): from that logic frame the ground round that place (without one: round the place the camera
/// looks at) carries <count> marks of every kind, size and age, as after a long battle.
/// For pictures and frame-rate runs. Drawing only like everything else here: hashes, no random numbers.
void fillForTesting(WorldHeightMap* map, UnsignedInt now)
{
	if (s_fillCount < 0)
	{
		const Int n = commandLineNumber("-remasterBattleScarsFill");
		s_fillCount = n <= 0 ? 0 : (n > 4000 ? 4000 : n);
		const Int at = commandLineNumber("-remasterBattleScarsFillAt");
		s_fillAtFrame = at > 2 ? (UnsignedInt)at : 2;
		s_fillWantX = commandLineNumber("-remasterBattleScarsFillX");
		s_fillWantY = commandLineNumber("-remasterBattleScarsFillY");
	}
	if (s_fillCount == 0 || now < s_fillAtFrame || TheTacticalView == nullptr)
		return;
	Coord3D look = TheTacticalView->getPosition();
	const bool fixedPlace = s_fillWantX >= 0 && s_fillWantY >= 0;
	if (fixedPlace)
		look.x = (float)s_fillWantX, look.y = (float)s_fillWantY;
	if (s_fillPlaced)
	{
		// laid already; only while the game stands still on the frame it was laid in (a test picture's pause) does it follow
		// a camera that was put somewhere else after the marks were laid
		if (fixedPlace || now != s_fillFrame || fabsf(look.x - s_fillX) + fabsf(look.y - s_fillY) < 100.0f)
			return;
		removeTestMarks();
	}
	s_fillPlaced = true;
	s_fillFrame = now;
	s_fillX = look.x;
	s_fillY = look.y;
	const Int border = map->getBorderSizeInline();
	const float maxX = (float)(map->getXExtent() - 2 * border - 1) * MAP_XY_FACTOR, maxY = (float)(map->getYExtent() - 2 * border - 1) * MAP_XY_FACTOR;
	// oldest first, so the list stays in order of age (the count limit pushes out from the front)
	std::vector<Int> order((size_t)s_fillCount);
	std::vector<float> ages((size_t)s_fillCount);
	for (Int i = 0; i < s_fillCount; ++i)
		order[(size_t)i] = i, ages[(size_t)i] = fillMark(i, s_fillCount).age;
	for (size_t i = 1; i < order.size(); ++i)	// insertion sort by age, oldest first (a few thousand at most, once)
	{
		const Int o = order[i];
		size_t j = i;
		for (; j > 0 && ages[(size_t)order[j - 1]] < ages[(size_t)o]; --j)
			order[j] = order[j - 1];
		order[j] = o;
	}
	std::vector<Mark> real;	// the real marks are the youngest: they go back on top of the list afterwards
	real.swap(s_marks);
	for (Tile& t : s_tiles)
		t.marks = 0, t.dirty = TRUE;
	Int made = 0, water = 0, off = 0;
	const UnsignedInt lifeLogic = s_lifeFrames > 0 ? (UnsignedInt)((unsigned long long)s_lifeFrames * LOGICFRAMES_PER_SECOND / FRAMES_PER_SECOND) : 900u * LOGICFRAMES_PER_SECOND;
	for (size_t k = 0; k < order.size(); ++k)
	{
		const FillMark f = fillMark(order[k], s_fillCount);
		const float x = look.x + f.dx, y = look.y + f.dy;
		if (x < 0.0f || y < 0.0f || x > maxX || y > maxY)
		{
			++off;
			continue;
		}
		if (TheTerrainLogic && TheTerrainLogic->isUnderwater(x, y))
		{
			++water;
			continue;
		}
		const size_t before = s_marks.size();
		Mark* m = addMark(x, y, f.blastRadius, f.wreck ? KIND_WRECK : -1, false, now, false);
		if (m == nullptr || s_marks.size() == before)
			continue;
		m->test = 1;
		m->aged = (UnsignedInt)(f.age * (float)lifeLogic);
		++made;
		W3DRemasterGrass_AddScorch(x, y, f.blastRadius);	// grasstune: the test marks burn the ground cover too, as real ones do (picture aid)
	}
	for (const Mark& m : real)
	{
		s_marks.push_back(m);
		++tileFor(m.tile).marks;
	}
	s_stats.test = (UnsignedInt)made;
	s_logNow = true;
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: test battlefield: %d marks laid within %.0f of %.0f,%.0f at f=%u (%d on water, %d off the map left out)",
		made, (double)fillSpread(s_fillCount), (double)look.x, (double)look.y, (unsigned)now, water, off);
}

}	// namespace

Bool W3DRemasterBattleScars_AddScorch(BaseHeightMapRenderObjClass* terrain, const Vector3& location, Real radius, Int type)
{
	if (!RemasterBattleScars_On())
		return FALSE;
	readSettings();
	if (!(radius > 0.5f) || terrain == nullptr)
		return TRUE;
	const UnsignedInt now = nowFrame();
	int kind = -1;	// by size
	bool automatic = false;
	if (type == REMASTER_SCAR_AUTO_WRECK)
		kind = KIND_WRECK, automatic = true;
	else if (type == REMASTER_SCAR_AUTO_BLAST)
		automatic = true;
	else if (type == SHADOW_SCORCH)
		kind = KIND_SOFT;
	if (automatic)
	{
		// only a blast on (or just above) dry ground burns the ground
		const float ground = terrain->getHeightMapHeight(location.X, location.Y, nullptr);
		if (location.Z - ground > AUTO_MAX_ABOVE_GROUND)
		{
			++s_stats.skippedAir;
			return TRUE;
		}
		if (TheTerrainLogic && TheTerrainLogic->isUnderwater(location.X, location.Y))
		{
			++s_stats.skippedWater;
			return TRUE;
		}
		if (type == REMASTER_SCAR_AUTO_WRECK)
			++s_stats.autoWreck;
		else
			++s_stats.autoBlast;
	}
	else
		++s_stats.classic;
	// marks asked for while the map loads (frame 0) are the ones painted on the map: they stay as they are
	const bool permanent = !automatic && now == 0;
	addMark(location.X, location.Y, radius, kind, permanent, now, false);
	if (!permanent && radius >= 45.0f && kind != KIND_SOFT)
	{
		// a big blast throws a few small splatters of soot around itself
		const uint32_t h = hashPlace(location.X, location.Y, 77u);
		const int count = 3 + (int)(h % 3u);
		for (int i = 0; i < count; ++i)
		{
			const uint32_t hi = hash32(h + (uint32_t)i * 0x9E3779B9u);
			const float ang = 6.2831853f * unit(hi);
			const float dist = radius * (0.80f + 0.45f * unit(hash32(hi ^ 0x51ED270Bu)));
			const float r = radius * (0.14f + 0.16f * unit(hash32(hi ^ 0x2545F491u)));
			addMark(location.X + cosf(ang) * dist, location.Y + sinf(ang) * dist, r < 7.0f ? 7.0f : r, r < 28.0f ? KIND_SHELL : KIND_BLAST, false, now, true);
		}
	}
	pushOutOldest(now);
	return TRUE;
}

void W3DRemasterBattleScars_AddWreckPatch(BaseHeightMapRenderObjClass* terrain, Real x, Real y, Real halfLength, Real angle)
{
	if (terrain == nullptr || !RemasterBattleScars_On() || !(halfLength > 0.5f))
		return;
	readSettings();
	const UnsignedInt now = nowFrame();
	const float radius = wreckPatchRadius(halfLength);
	// One burn, not two: a fresh small blast mark right under the hull (the vehicle's own death blast, a last shell) goes
	// away quietly (the short fade of the count limit) instead of sitting under the patch as a black disc; another hull's
	// patch on the very same spot is simply made fresh again.
	const size_t first = s_marks.size() > (size_t)DEDUPE_LOOKBACK ? s_marks.size() - DEDUPE_LOOKBACK : 0;
	for (size_t i = s_marks.size(); i-- > first; )
	{
		Mark& m = s_marks[i];
		if (m.permanent || m.test || m.evictFrame >= 0 || now < m.birth)
			continue;
		const float dx = m.x - x, dy = m.y - y;
		const float d2 = dx * dx + dy * dy;
		if (m.hull)
		{
			if (d2 < radius * radius * 0.09f)
			{
				m.birth = now;
				if (Tile* t = findTile(m.tile))
					t->dirty = TRUE;
				++s_stats.refreshed;
				return;
			}
			continue;
		}
		if ((m.kind == KIND_SHELL || m.kind == KIND_WRECK) && now - m.birth < ABSORB_FRAMES && d2 < radius * radius * 0.30f && m.radius < radius * 1.8f)
		{
			m.evictFrame = (Int)now;
			if (Tile* t = findTile(m.tile))
			{
				t->hurryUntil = now + EVICT_FRAMES * LOGICFRAMES_PER_SECOND / FRAMES_PER_SECOND + LOGICFRAMES_PER_SECOND;
				t->dirty = TRUE;
			}
			++s_stats.absorbed;
		}
	}
	const Pick p = pick(x, y, radius, KIND_WRECK);	// which of the wreck pictures and how strong, from the place
	Mark m = {};
	m.x = x;
	m.y = y;
	m.radius = radius;
	m.cosA = cosf(angle);
	m.sinA = sinf(angle);
	m.strength = p.strength;
	m.birth = now;
	m.evictFrame = -1;
	m.tile = tileKeyFor(x, y);
	m.variant = (UnsignedByte)p.variant;
	m.kind = (UnsignedByte)KIND_WRECK;
	m.step = (UnsignedByte)ALPHA_STEPS;
	m.hull = 1;
	s_marks.push_back(m);
	Tile& t = tileFor(m.tile);
	++t.marks;
	t.dirty = TRUE;
	growTileBounds(t, m);
	++s_stats.hull;
	pushOutOldest(now);
}

void W3DRemasterBattleScars_Draw(BaseHeightMapRenderObjClass* terrain)
{
	if (terrain == nullptr || !RemasterBattleScars_On())
		return;
	WorldHeightMap* map = terrain->getMap();
	if (map == nullptr)
		return;
	readSettings();
	++s_drawCount;
	const UnsignedInt now = nowFrame();
	fillForTesting(map, now);
	if (s_marks.empty())
		return;
	if (now < s_lastHousekeeping || now - s_lastHousekeeping >= CHECK_FRAMES)
	{
		s_lastHousekeeping = now;
		pushOutOldest(now);
		sweep(now);
	}
	ensureTexture();
	if (s_texture == nullptr)
		return;
	CameraClass* camera = TheTacticalView ? static_cast<W3DView*>(TheTacticalView)->get3DCamera() : nullptr;
	Int drawnTiles = 0, drawnTris = 0;
	double frameArea[5] = {};
	Int fadeBudget = FADE_REBUILDS_PER_FRAME;
	Int dirtyBudget = DIRTY_REBUILDS_PER_FRAME;
	bool statesSet = false;
	for (Tile& t : s_tiles)
	{
		if (t.marks <= 0 && t.indexCount == 0)
			continue;
		if (camera != nullptr && t.minX <= t.maxX)
		{
			// a patch not yet built has no heights: use a tall box
			const float z0 = t.minZ <= t.maxZ ? t.minZ - 1.0f : -200.0f, z1 = t.minZ <= t.maxZ ? t.maxZ + 1.0f : 2000.0f;
			AABoxClass box;
			box.Init_Min_Max(Vector3(t.minX, t.minY, z0), Vector3(t.maxX, t.maxY, z1));
			if (camera->Cull_Box(box))
				continue;
		}
		// A fade step somewhere in the patch means cutting all its marks to the ground again: looked at once a second
		// (four times while a mark is on its short way out), and at most one patch a frame, so a scarred battlefield
		// never costs more than one small rebuild in any frame. New marks set dirty themselves.
		// fpsnight: a full patch looks less often (up to every 8 s at 448+ marks): with hundreds of marks one of them is always a
		// step further, so it was cut again every second, the big rebuilds that made the slow frames of a long battle. A step is
		// 1/64 of a mark's strength, so a mark still fades one step at a time, only the steps of a full patch come together.
		UnsignedInt fadeCheck = FADE_CHECK_FRAMES;
		if (t.marks > 64)
			fadeCheck = FADE_CHECK_FRAMES * (UnsignedInt)(t.marks >= 448 ? 8 : t.marks / 64 + 1);
		if (!t.dirty && fadeBudget > 0 && (now < t.checkFrame || now - t.checkFrame >= (now < t.hurryUntil ? HURRY_CHECK_FRAMES : fadeCheck)))
		{
			t.checkFrame = now;
			if (tileSignature(t, now) != t.signature)
			{
				t.dirty = TRUE;
				--fadeBudget;
			}
		}
		if (t.dirty)
		{
			// fpsnight: a patch that is already drawn keeps its old picture a few frames while a barrage lands in it (the blast
			// hides it), so a busy patch is cut to the ground again every few frames instead of every frame, and only a few patches a frame
			const bool drawn = t.indexCount > 0 && t.vb != nullptr && t.ib != nullptr;
			if (!drawn)
				rebuildTile(terrain, map, t, now);
			else if (dirtyBudget > 0 && s_drawCount - t.builtDraw >= REBUILD_GAP_DRAWS && (now < t.checkFrame || now - t.checkFrame >= REBUILD_GAP_LOGIC))
			{
				--dirtyBudget;
				rebuildTile(terrain, map, t, now);
			}
		}
		if (t.indexCount == 0 || t.vb == nullptr || t.ib == nullptr)
			continue;
		DX8Wrapper::Set_Index_Buffer(t.ib, 0);
		DX8Wrapper::Set_Vertex_Buffer(t.vb);
		if (!statesSet)
		{
			DX8Wrapper::Set_Shader(ShaderClass::_PresetAlphaShader);
			DX8Wrapper::Set_Texture(0, s_texture);
			statesSet = true;
		}
		DX8Wrapper::Draw_Triangles(0, t.indexCount / 3, 0, t.vertexCount);
		++drawnTiles;
		drawnTris += t.indexCount / 3;
		for (int b = 0; b < 5; ++b)
			frameArea[b] += t.area[b];
	}
	s_lastDrawnTiles = drawnTiles;
	memcpy(s_drawnArea, frameArea, sizeof(frameArea));
	s_lastDrawnTris = drawnTris;
	if (!s_loggedFirstDraw && drawnTris > 0)
	{
		s_loggedFirstDraw = true;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: first drawn at f=%u: %d marks on the map, %d patches / %d triangles in view",
			(unsigned)now, (int)s_marks.size(), drawnTiles, drawnTris);
	}
	logStats(now);
}

void W3DRemasterBattleScars_Clear()
{
	if (!s_marks.empty())
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterBattleScars: cleared %d marks", (int)s_marks.size());
	s_marks.clear();
	for (Tile& t : s_tiles)
		releaseTileBuffers(t);
	s_tiles.clear();
	s_lastHousekeeping = 0xFFFFFFFFu;
	s_lastLog = 0;
	s_settingsRead = false;	// Options.ini may have changed between games
	s_loggedFirstDraw = false;
	s_logNow = false;
	s_fillPlaced = false;
	memset(&s_stats, 0, sizeof(s_stats));
	memset(&s_statsLogged, 0, sizeof(s_statsLogged));
}

void W3DRemasterBattleScars_Invalidate()
{
	for (Tile& t : s_tiles)
		t.dirty = TRUE;
}

void W3DRemasterBattleScars_Prepare()
{
	if (RemasterBattleScars_On())
		startSheet();
}

void W3DRemasterBattleScars_ReleaseResources()
{
	for (Tile& t : s_tiles)
		releaseTileBuffers(t);
	REF_PTR_RELEASE(s_texture);
	s_textureFailed = false;
}
