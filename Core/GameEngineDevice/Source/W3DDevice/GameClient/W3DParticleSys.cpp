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
#include "W3DDevice/GameClient/W3DTerrainParticles.h"	// GO: terrain-conforming particles
#include "GameClient/RemasterNewFire.h"	// Zero Hour Remastered (new fire): our own pictures on the fire / fireball particles (drawing only)
#include "GameClient/RemasterPulse.h"	// 0 Hour Remastered (EMP bomb, truck bombs): drawn by the cloud renderer (drawing only)
#include "GameClient/RemasterNukeCloud.h"	// 0 Hour Remastered (nuke clouds): the mushroom drawn as a 3D cloud (drawing only)
#include "GameClient/RemasterHeatHaze.h"	// 0 Hour Remastered (heat haze): the drawn fire / flame / exhaust systems are noted (read only)
#include "WW3D2/camera.h"
#include "WW3D2/dx8wrapper.h"

// 0 Hour Remastered (RemasterGroundParticles): ground particles that follow the shape of the ground. Drawing only.
#include "W3DDevice/GameClient/W3DRemasterGroundParticlesMath.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "GameClient/View.h"
#include "WW3D2/dx8fvf.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/Renderer.h"
#include "WW3D2/shader.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/surfaceclass.h"
#include "WW3D2/texture.h"
#include "W3DDevice/GameClient/W3DRemasterFuelAir.h"	// 0 Hour Remastered: which blast a shared particle system belongs to
#include "W3DDevice/GameClient/W3DRemasterNukeGlowMath.h"	// 0 Hour Remastered (nukeglow): the nuclear ground glow, round and soft
#include <unordered_map>
#include "GameClient/Snow.h"
#include "W3DDevice/GameClient/W3DRemasterSnowSim.h"
#include <math.h>

bool RemasterGroundParticles_On();	// GlobalData.cpp: Options.ini RemasterGroundParticles / -remasterGroundParticles on|off

// 0 Hour Remastered (wind, W3DRemasterWindDrift.cpp): smoke / dust is DRAWN a little downwind (the copy of the position that
// goes to the screen; the game's particles are never moved) and blowing sand wisps near the camera. Drawing only.
bool W3DRemasterWindDrift_FrameBegin();
bool W3DRemasterWindDrift_SystemDrifts(int shader, int priority, bool billboard, bool groundAligned, bool plainParticles);
void W3DRemasterWindDrift_Offset(float x, float y, float ageSeconds, float* ox, float* oy);
int W3DRemasterWindDrift_FillSand(const float cam[3], const float fwd[3], Vector3* pos, Vector4* rgba, float* sizes, unsigned char* angles, int maxCount, TextureClass** texture);

// 0 Hour Remastered (W3DRemasterSmokeShadow.cpp): soft smoke shadows on the ground (RemasterSmokeShadows) and the extra smoke
// budget past the particle cap (RemasterSmokeCap). Drawing only.
void W3DRemasterSmokeShadow_FrameBegin();
int W3DRemasterSmokeShadow_Fill(const float boxCenter[3], const float boxExtent[3], Vector3* pos, Vector4* rgba, float* sizes,
	unsigned char* angles, int maxCount, TextureClass** texture);

// 0 Hour Remastered (W3DRemasterGasClouds.cpp): toxin / anthrax fields drawn as volumetric ground fog by the shared cloud
// renderer (RemasterVolumetricClouds). The field systems are read here; with the clouds on they are not drawn (still simulated).
bool W3DRemasterGas_FrameBegin();
bool W3DRemasterGas_System(ParticleSystem* sys);
void W3DRemasterGas_FrameEnd();


//------------------------------------------------------------------------------ Performance Timers
//#include "Common/PerfMetrics.h"
//#include "Common/PerfTimer.h"

//-------------------------------------------------------------------------------------------------

// GO (terrain-conforming particles): the sprite shader of a particle shader type.
static ShaderClass getParticleShader(ParticleSystemInfo::ParticleShaderType shaderType)
{
	switch (shaderType)
	{
		case ParticleSystemInfo::ADDITIVE:
			return ShaderClass::_PresetAdditiveSpriteShader;
		case ParticleSystemInfo::ALPHA:
			return ShaderClass::_PresetAlphaSpriteShader;
		case ParticleSystemInfo::ALPHA_TEST:
			return ShaderClass::_PresetATestSpriteShader;
		case ParticleSystemInfo::MULTIPLY:
			return ShaderClass::_PresetMultiplicativeSpriteShader;
		default:
			return ShaderClass();
	}
}


// 0 Hour Remastered (F6): construction effects (Priority = BUILDUP: the dust, smoke and sparks of a building going up) stay
// classic with soft particles. They are emitted from inside the building's footprint and grow larger than it, so the scene
// depth fades them almost entirely (the orange China build-up dust on the night board); classic they cover the rising model.
// 0 Hour Remastered (flamethrower): so do the flames of its fire wall - they stand on the ground, their feet are the brightest part.
static Bool s_flameOnGround = false;	// the system being drawn now is such a fire wall
static Bool W3DParticle_SoftClassic(const ParticleSystem& system)
{
	return s_flameOnGround || system.getPriority() == BUILDUP;
}

// 0 Hour Remastered (nukeglow, with RemasterNewFire on): the nuclear ground radiation (nuke, radiation field, Nuke Cannon shell)
// is drawn with the game's own bubbling picture (EXPuddle), a little dimmer in the middle of its field and with the brightness
// of overlapping fields limited together, so big fields stay orange-yellow instead of burning out to white. (Until 23 Dec 2026
// a round soft picture was used: it read as sunlight on the sand and players did not see the radiation.) The particles themselves (number, place, size, colour keys, timing) are the game's and are not touched. See W3DRemasterNukeGlowMath.h.
namespace
{
	struct NukeGlowField
	{
		const ParticleSystem* sys;
		float x, y, radius, share, foot, gain;
	};
	NukeGlowField s_nukeGlow[ZHRNukeGlow::MAX_SYSTEMS];
	Int s_nukeGlowCount = 0;
	std::unordered_map<const ParticleSystemTemplate*, unsigned char> s_nukeGlowKinds;	///< template -> 1 glow / 0 not
	TextureClass* s_nukeGlowTexture = nullptr;
	Bool s_nukeGlowTextureTried = false;
	UnsignedInt s_nukeGlowLogged = 0;
	UnsignedInt s_nukeGlowNextReport = 0;
}

static Bool W3DRemasterNukeGlow_Is(ParticleSystem* sys)
{
	const ParticleSystemTemplate* tmpl = sys->getTemplate();
	if (tmpl == nullptr)
		return false;
	const auto it = s_nukeGlowKinds.find(tmpl);
	if (it != s_nukeGlowKinds.end())
		return it->second != 0;
	Real r = 0.0f, g = 0.0f, b = 0.0f, best = -1.0f;
	for (Int i = 0; i < MAX_KEYFRAMES; ++i)
	{
		const RGBColor& c = sys->m_colorKey[i].color;
		const Real top = c.red > c.green ? (c.red > c.blue ? c.red : c.blue) : (c.green > c.blue ? c.green : c.blue);
		if (top > best)
		{
			best = top;
			r = c.red;
			g = c.green;
			b = c.blue;
		}
	}
	const Bool glow = ZHRNukeGlow::classify(tmpl->getName().str(), sys->getParticleTypeName().str(),
		sys->getShaderType() == ParticleSystemInfo::ADDITIVE, sys->isFieldParticle() != FALSE, r, g, b);
	s_nukeGlowKinds[tmpl] = glow ? 1 : 0;
	if (glow && ++s_nukeGlowLogged <= 8)
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeGlow: system '%s' (picture %s, tint %.2f %.2f %.2f) is drawn with its own picture and a shared brightness limit",
			tmpl->getName().str(), sys->getParticleTypeName().str(), r, g, b);
	return glow;
}

// Render-only track dust. No simulation RNG or emitter changes.
static float DustNoise(float x, float y)
{
	auto value = [](unsigned i, unsigned j) {
		unsigned h = i*0x1f123bb5u ^ j*0x9e3779b9u;
		h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15;
		return float(h & 65535u) / 65535.f;
	};
	const unsigned i = unsigned(x), j = unsigned(y);
	float u = x-i, v = y-j;
	u *= u*(3.f-2.f*u); v *= v*(3.f-2.f*v);
	return (1.f-v)*((1.f-u)*value(i,j)+u*value(i+1,j)) + v*((1.f-u)*value(i,j+1)+u*value(i+1,j+1));
}

// Renderer-only portrait of one soft suspended cloud. Keep the shared
// DaisyExplosionGas wisps on their own path (they also accompany other FX).
static TextureClass* RemasterMistTexture()
{
    static TextureClass* image = nullptr;
    static bool tried = false;
    if (tried) return image;
    tried = true;
    const Int N = 256;
    SurfaceClass* surface = NEW_REF(SurfaceClass, (N, N, WW3D_FORMAT_A8R8G8B8));
    if (!surface) return nullptr;
    int pitch = 0;
    unsigned char* pixels = (unsigned char*)surface->Lock(&pitch);
    if (!pixels) { REF_PTR_RELEASE(surface); return nullptr; }

    auto saturate = [](float f) { return f < 0.f ? 0.f : f > 1.f ? 1.f : f; };
    for (int y=0; y<N; ++y) {
        UnsignedInt* row = (UnsignedInt*)(pixels + y*pitch);
        for (int x=0; x<N; ++x) {
            const float u = (x+.5f)/N, v = (y+.5f)/N;
            const float a = u*2.f-1.f, b = v*2.f-1.f;
            const float envelope = saturate(1.f - a*a - b*b);
            float px = u + .29f*(DustNoise(5.f+4.f*u, 4.f*v)-.5f);
            float py = v + .29f*(DustNoise(4.f*u, 8.f+4.f*v)-.5f);
            float n = 0.f;
            for (float f=4.3f, w=.54f; f<43.f; f*=2.08f,w*=.45f)
            {
                n += w*(DustNoise((2.f+px)*f,(2.f+py)*f)-.5f);
                const float next = .8f*px - .6f*py;
                py = .6f*px+.8f*py;
                px = next;
            }
            // Soft extinction in the hollows and a pale luminous fringe
            // around thinner lobes. The feather reaches zero on every edge.
            const float column = saturate(envelope*.91f+1.7f*n-.10f);
            const float alpha = envelope*(.07f+.93f*column*column*(3.f-2.f*column));
            const float rim = saturate(1.25f-column*.89f+.22f*n);
            const unsigned shade = unsigned(255.f*(.47f+.53f*rim));
            row[x]=(unsigned(alpha*255.f)<<24)|(shade*0x010101u);
        }
    }
    surface->Unlock();
    image=NEW_REF(TextureClass, (surface, MIP_LEVELS_ALL));
    REF_PTR_RELEASE(surface);
    if (image) {
        auto& filter=image->Get_Filter();
        filter.Set_Min_Filter(TextureFilterClass::FILTER_TYPE_BEST);
        filter.Set_Mag_Filter(TextureFilterClass::FILTER_TYPE_BEST);
        filter.Set_Mip_Mapping(TextureFilterClass::FILTER_TYPE_BEST);
        filter.Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
        filter.Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
    }
    return image;
}

// Existing render-side day/night light. No new world clock.
bool W3DRemaster_DayNightActive();
float W3DRemaster_DayNightNight();

// 0 Hour Remastered (fuel spray, drawing only): the Fuel Air Bomb's and the MOAB's gas spray (DaisyExplosionGasSpray,
// MOABExplosionGasSpray: 400 particles thrown out in 1/3 s about 50 units up, burning about 1.3 s later) as liquid fuel: honey-coloured
// spray in thin sheets and droplets that flies out, arcs down and settles, over one wet stain on the ground. Only the DRAWN copy
// changes; no random numbers (each particle's personality gives its variation).
namespace FuelArt {
    static inline float sat(float f) { return f < 0.f ? 0.f : f > 1.f ? 1.f : f; }
    static inline float ramp(float a, float b, float x) { const float t = sat((x - a) / (b - a)); return t * t * (3.f - 2.f * t); }
    static inline unsigned hash(unsigned i, unsigned j) { unsigned h = i*0x1f123bb5u ^ j*0x9e3779b9u; h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; return h; }

    /// spray: streaks and long droplets along the picture's v axis in a thin soft veil. stain: a ragged puddle with a wet sheen and
    /// splashes round it. Alpha is 0 on every edge.
    static TextureClass* makeTexture(bool stain)
    {
        const Int N = 256;
        SurfaceClass* surface = NEW_REF(SurfaceClass, (N, N, WW3D_FORMAT_A8R8G8B8));
        if (!surface) return nullptr;
        int pitch = 0;
        unsigned char* pixels = (unsigned char*)surface->Lock(&pitch);
        if (!pixels) { REF_PTR_RELEASE(surface); return nullptr; }
        for (int y = 0; y < N; ++y) {
            UnsignedInt* row = (UnsignedInt*)(pixels + y*pitch);
            for (int x = 0; x < N; ++x) {
                const float u = (x + .5f) / N, v = (y + .5f) / N;
                const float a = u*2.f - 1.f, b = v*2.f - 1.f, r = sqrtf(a*a + b*b);
                const float edge = ramp(0.f, .30f, 1.f - r);
                float cover, shade;
                if (stain) {
                    const float n = .6f*DustNoise(3.f + 5.f*u, 7.f + 5.f*v) + .4f*DustNoise(9.f + 13.f*u, 2.f + 13.f*v);
                    cover = .92f * ramp(0.f, .16f, .52f + .55f*(n - .5f) - r);
                    // the sky in the wet surface: a few thin broken bands
                    const float w = DustNoise(4.f + 9.f*u + 2.f*n, 6.f + 16.f*v);
                    shade = .20f + .80f * ramp(.70f, .86f, w) * cover;
                } else {
                    const float s1 = DustNoise(3.f + 26.f*u, 5.f + 3.2f*v), s2 = DustNoise(8.f + 61.f*u, 1.f + 5.5f*v);
                    const float streak = ramp(.42f, .85f, .64f*s1 + .36f*s2);
                    cover = .20f + .52f*streak;
                    shade = .26f + .26f*streak;
                }
                // droplets, one per cell in two sizes (longer along v in the spray)
                for (int layer = 0; layer < 2; ++layer) {
                    const float cx = layer ? 22.f : 11.f, cy = stain ? cx : cx*.5f;
                    const int ci = int(u*cx), cj = int(v*cy);
                    for (int j = cj-1; j <= cj+1; ++j) for (int i = ci-1; i <= ci+1; ++i) {
                        const unsigned h = hash(unsigned(i + 7 + 64*layer), unsigned(j + 11 + (stain ? 97 : 0)));
                        if ((h & 255u) > (stain ? 120u : 165u)) continue;
                        const float px = (i + .2f + .6f*float((h >> 8) & 255u)/255.f)/cx, py = (j + .2f + .6f*float((h >> 16) & 255u)/255.f)/cy;
                        const float size = (.13f + .17f*float(h >> 24)/255.f);
                        const float ex = (u - px)*cx/size, ey = (v - py)*cy/size;
                        const float d2 = ex*ex + ey*ey;
                        if (d2 >= 1.f) continue;
                        const float drop = ramp(0.f, .55f, 1.f - d2);
                        if (drop > cover) cover = drop;
                        const float hx = ex + .30f, hy = ey + .34f, hi = 1.f - (hx*hx + hy*hy)*5.f;
                        const float s = .62f + (hi > 0.f ? .38f*hi : 0.f);
                        shade += (s - shade) * drop;
                    }
                }
                const float alpha = sat(cover) * edge;
                row[x] = (unsigned(alpha*255.f) << 24) | (unsigned(255.f*sat(shade)) * 0x010101u);
            }
        }
        surface->Unlock();
        TextureClass* image = NEW_REF(TextureClass, (surface, MIP_LEVELS_ALL));
        REF_PTR_RELEASE(surface);
        if (image) {
            auto& filter = image->Get_Filter();
            filter.Set_Min_Filter(TextureFilterClass::FILTER_TYPE_BEST);
            filter.Set_Mag_Filter(TextureFilterClass::FILTER_TYPE_BEST);
            filter.Set_Mip_Mapping(TextureFilterClass::FILTER_TYPE_BEST);
            filter.Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
            filter.Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
        }
        return image;
    }
    static TextureClass* texture(bool stain)
    {
        static TextureClass* image[2] = { nullptr, nullptr };
        static bool tried[2] = { false, false };
        const int k = stain ? 1 : 0;
        if (!tried[k]) { tried[k] = true; image[k] = makeTexture(stain); }
        return image[k];
    }
    static float night()
    {
        return W3DRemaster_DayNightActive() ? W3DRemaster_DayNightNight() :
            (TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT ? 1.f : 0.f);
    }
    /// particle frames (30 a second) since the particle was made
    static inline float ageOf(const Particle* p)
    {
        const UnsignedInt left = p->getLifetimeLeft();
        return left < p->m_lifetime ? float(p->m_lifetime - left) : 0.f;
    }
    /// 1 while the fuel hangs in the air, 0 once the fire has eaten it (the blast comes at about frame 40)
    static inline float burnt(float age) { return 1.f - ramp(42.f, 68.f, age); }

    /// right, up = the camera's axes in the world (the streaks point along the way the drops fly on the screen)
    static void shade(Particle* p, const Coord3D& c, float dark, const Vector3& right, const Vector3& up,
                      Vector3& pos, Real& radius, Vector4& col, uint8& angle)
    {
        const float age = ageOf(p);
        const unsigned h = p->getPersonality() * 2654435761u;
        const float v = float(h >> 24) * (1.f/255.f), w = float((h >> 16) & 255u) * (1.f/255.f);
        const bool drops = ((h >> 8) & 255u) < 105u;	// about 2 in 5: a burst of heavier droplets, the rest: thin spray
        const float keep = burnt(age);
        col.W *= (drops ? 3.4f : 1.25f + .55f*w) * keep * ramp(100.f, 80.f, age);
        if (col.W > .92f) col.W = .92f;
        if (col.W <= .004f) { col.W = 0.f; radius = 0.f; return; }

        // thrown out, then the drops arc down and settle on the ground
        float dx = pos.X - c.x, dy = pos.Y - c.y, dz = pos.Z - c.z;
        const float d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (d > .5f) { dx /= d; dy /= d; dz /= d; } else { dx = cosf(w*6.2831853f); dy = sinf(w*6.2831853f); dz = 0.f; }
        const float weight = drops ? .85f + .55f*v : .45f + .45f*v;
        const float q = age * (1.f/34.f);
        radius *= drops ? .95f + .35f*w : 1.25f + .40f*w;
        pos.Z -= 46.f * weight * (q < 1.4f ? q*q : 1.96f);
        const float floorZ = TheTerrainRenderObject->getHeightMapHeight(pos.X, pos.Y, nullptr) + 1.5f + .20f*radius;
        const bool down = pos.Z < floorZ;
        if (down) pos.Z = floorZ;

        const float speed = 1.f/(1.f + .16f*age);
        const float vz = down ? .15f*dz*speed : dz*speed - .055f*weight*age;
        const float sx = dx*speed*right.X + dy*speed*right.Y + vz*right.Z;
        const float sy = dx*speed*up.X + dy*speed*up.Y + vz*up.Z;
        if (sx*sx + sy*sy > 1e-6f)
            angle = (uint8)(int)((atan2f(-sx, sy) * (1.f/6.2831853f) + 1.f + .06f*(v - .5f)) * 256.f);

        // honey to amber, deeper where the spray is heavy; a hint of orange just as it catches
        const float lit = (drops ? 1.f : .74f + .24f*v) * (1.f - .52f*dark);
        const float hot = ramp(32.f, 46.f, age);
        col.X = lit * (1.f - .08f*(1.f - hot)) + .25f*hot*dark;
        col.Y = lit * ((drops ? .66f : .47f) + .10f*w - .06f*hot);
        col.Z = lit * ((drops ? .20f : .10f) + .07f*w - .05f*hot);
    }

    /// The wet patch under each spray, laid on the ground before any particle is drawn.
    static void drawStains(ParticleSystemManager::ParticleSystemList& list, Real bcX, Real bcY, Real beX, Real beY);
}

// The Aurora and the large standalone fire effect both create DaisyExplosionSmoke.
// Remember only the children of the Aurora, even after the parent sprite has expired.
// The draw pass borrows no particle pointers across frames.
namespace AuroraArt {
    static std::unordered_map<int,UnsignedInt> children;
    static UnsignedInt lastFrame = 0, nextSweep = 0;
    static void beginFrame()
    {
        const UnsignedInt frame = TheGameLogic ? TheGameLogic->getFrame() : 0;
        if (frame < lastFrame || !frame) { children.clear(); nextSweep = 0; }
        lastFrame = frame;
        if (children.empty() || frame < nextSweep) return;
        nextSweep = frame+30;
        for (auto it=children.begin(); it!=children.end(); ) {
            ParticleSystem* live = TheParticleSystemManager->findParticleSystem(ParticleSystemID(it->first));
            if (!live || live->getStartFrame()!=it->second) it=children.erase(it);
            else ++it;
        }
    }
    static void note(ParticleSystem* parent)
    {
        const auto* src = parent->getTemplate();
        if (!src || _stricmp(src->getName().str(),"AirF_AuroraBombExplosion")) return;
        for (Particle* p=parent->getFirstParticle(); p; p=p->m_systemNext) {
            ParticleSystem* s=p->m_systemUnderControl;
            if (s) children[int(s->getSystemID())]=s->getStartFrame();
        }
    }
    static bool owns(ParticleSystem* s)
    {
        const auto it=children.find(int(s->getSystemID()));
        return it!=children.end() && it->second==s->getStartFrame();
    }
    static float falloff(float t,float a,float b)
    {
        if (t<=a) return 1.f;
        if (t>=b) return 0.f;
        const float q=(t-a)/(b-a);
        return 1.f-q*q*(3.f-2.f*q);
    }
    enum Layer { Ordinary, Hot, Ash, Rim, Mist, AlphaHot, AlphaAsh, AlphaSpark };	///< (Alpha...: only in the Alpha Aurora's own blast, the neutron shell uses the same systems)
    static void shade(Layer layer, Particle* p, Vector4& c, Real& radius, uint8& angle)
    {
        const float age = p->m_lifetime > p->getLifetimeLeft() ? float(p->m_lifetime-p->getLifetimeLeft()) : 0.f;
        switch (layer) {
        case Hot: {
            // Classic additive centre. Keep a short luminous edge but avoid a sheet
            // of multiplying soot from hundreds of overlapping flipbook sprites.
            const float v = float((p->getPersonality()*2654435761u)>>24)*(1.f/255.f);
            const float tail=falloff(age,8.f,32.f+12.f*v);
            const float light=(.35f+.21f*v)*tail;
            radius*=.60f+.14f*v;
            c.X*=light; c.Y*=light*1.05f; c.Z*=light*1.24f;
            c.W*=.23f*tail;
            break;
        }
        case Ash: case AlphaAsh:
            radius*=.70f;
            c.X=.53f; c.Y=.46f; c.Z=.41f;
            c.W*=.070f*falloff(age,11.f,72.f)
                + (layer==AlphaAsh ? .08f*(1.f-falloff(age,18.f,36.f))*falloff(age,38.f,66.f) : 0.f);	// (a little more smoke while the fire dies)
            angle+=uint8(p->getPersonality()*121u);
            break;
        case Rim:
            radius*=.82f;
            c.W*=.44f*falloff(age,13.f,52.f);
            break;
        case Mist:
            c.W*=.58f;
            break;
        case AlphaHot: {
            // The fireball. The particles keep the game's places, sizes and timing. Each one covers part of what burns behind
            // it instead of only adding light: a hundred overlapping balls then stay yellow and orange fire with
            // rolling detail, where they used to add up to a flat white-yellow blob. Some burn darker and redder than others.
            const float v = float((p->getPersonality()*2654435761u)>>24)*(1.f/255.f);
            const float w = float((p->getPersonality()*2246822519u)>>24)*(1.f/255.f);
            const float tail=falloff(age,8.f,32.f+12.f*v);
            const float light=(.525f+.315f*v)*(.844f+.465f*w*w)*tail;
            radius*=.60f+.14f*v;
            c.X*=light; c.Y*=light*(1.14f+.08f*w); c.Z*=light*(1.05f+.16f*w);
            c.W*=1.1f*tail;
            break;
        }
        case AlphaSpark:	// the hot white sparks that light it: a shade less, so that they stay sparks
            c.X*=.80f; c.Y*=.80f; c.Z*=.80f;
            if (W3DRemasterFuelAir_AlphaLook() > 0) { c.X*=.92f; c.Y*=.88f; c.Z*=.84f; }	// (test looks: the cloud adds its own white-hot heart)
            break;
        default: break;
        }
    }
}
// 0 Hour Remastered (MOAB rework, drawing only): the MOAB's blast (WeaponFX_MOAB_Blast) as a fuel-air explosion - a big
// fiery ball and a fire ring on the ground (the new-fire fireball pictures), glowing embers thrown out, a sand-coloured
// base surge rolling out along the ground to about the blast radius, and a low dark smoke pall that stays near the ground.
// The classic MOABMushroomStem rose ~170 units while drawing in towards the middle, which read as a small mushroom cloud;
// its particles are now drawn low and spreading instead. Only the DRAWN copy of each particle changes (place, size,
// colour, angle); emission, counts, lifetimes and every particle's own state stay the game's. No random numbers: each
// particle's personality gives its variation.
namespace MoabArt {
    enum Layer { None, Fireball, FireRing, Embers, Surge, Smoke };
    static inline float ease(float x) { x = x < 0.f ? 0.f : x > 1.f ? 1.f : x; const float q = 1.f - x; return 1.f - q*q*q; }
    static inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
    /// sysAge = seconds since the particle system started (the stem starts 0.5 s after the blast)
    static void shade(Layer layer, Particle* p, const Coord3D& c, float sysAge, Vector3& pos, Real& radius, Vector4& col, uint8& angle)
    {
        const unsigned life = p->m_lifetime > 0 ? p->m_lifetime : 1;
        const unsigned left = p->getLifetimeLeft();
        const float t = left < life ? float(life - left) / float(life) : 0.f;
        const unsigned h = p->getPersonality() * 2654435761u;
        const float v = float(h >> 24) * (1.f / 255.f), w = float((h >> 16) & 255u) * (1.f / 255.f);
        float dx = pos.X - c.x, dy = pos.Y - c.y;
        float d = sqrtf(dx*dx + dy*dy);
        if (d < 0.5f) { const float a = w * 6.2831853f; dx = cosf(a); dy = sinf(a); d = 0.f; }
        else { dx /= d; dy /= d; }
        switch (layer) {
        case Fireball: {
            // the ball billows a little higher and wider; its outer lobes are a deeper orange than the core
            const float outer = d > 55.f ? (d > 120.f ? 1.f : (d - 55.f) / 65.f) : 0.f;
            pos.Z += 14.f * ease(t) * (.6f + .8f * v);
            radius *= .86f + .30f * v;
            // 38 large additive balls overlap: kept below a flat white sheet so the billows stay readable.
            // Our own heat colour: white-yellow core -> orange -> deep red, hotter and cooler lumps per ball; the burnt-out
            // fire fades away instead of staying as a red sheet. The new-fire picture keeps the billows' structure.
            const float heat = 1.12f - 1.00f * t - .28f * outer + .45f * (v - .5f);
            float r, g, b;
            if (heat > .70f) { const float q = heat > 1.f ? 1.f : (heat - .70f) / .30f; r = 1.f; g = lerp(.52f, .88f, q); b = lerp(.14f, .52f, q); }
            else if (heat > .35f) { const float q = (heat - .35f) / .35f; r = lerp(.55f, 1.f, q); g = lerp(.12f, .52f, q); b = lerp(.03f, .14f, q); }
            else { const float q = heat > 0.f ? heat / .35f : 0.f; r = .55f * q; g = .12f * q; b = .03f * q; }
            const float lum = col.X > col.Y ? (col.X > col.Z ? col.X : col.Z) : (col.Y > col.Z ? col.Y : col.Z);
            const float fade = t < .45f ? 1.f : t > .97f ? 0.f : 1.f - (t - .45f) / .52f;
            const float k = .66f * (.48f + 1.04f * w) * (lum < 1.f ? .35f + .65f * lum : 1.f) * fade * fade;
            col.X = r * k; col.Y = g * k; col.Z = b * k;
            break; }
        case FireRing: {
            // the burning fuel front hugs the ground
            if (pos.Z > c.z + 14.f) pos.Z = c.z + 14.f + .25f * (pos.Z - c.z - 14.f);
            radius *= 1.05f + .15f * w;
            break; }
        case Embers: {
            // burning bits thrown out on arcs, cooling from yellow-orange to deep red
            const float r = (25.f + 160.f * v) * ease(t * 1.3f);
            pos.X += dx * r; pos.Y += dy * r;
            pos.Z += (30.f + 110.f * w) * 4.f * t * (1.f - t);
            radius *= .16f + .08f * w;
            const float f = (1.f - t); const float glow = 1.6f * f * sqrtf(f);
            col.X = glow; col.Y = glow * lerp(.62f, .20f, t); col.Z = glow * lerp(.22f, .04f, t);
            angle = (uint8)(angle + (h & 255u));
            break; }
        case Surge: {
            // the base surge: sand and dust thrown out along the ground, out to about the blast radius, low and wide
            const float out = 1.f + 1.25f * ease(t * 1.7f);
            const float r = (d < 12.f ? 12.f + 30.f * v : d) * out;
            pos.X = c.x + dx * r; pos.Y = c.y + dy * r;
            pos.Z = c.z + 3.f + (10.f + 14.f * w) * ease(t * 1.4f);
            radius *= 1.25f + 1.1f * t;
            angle = (uint8)(angle + (h & 255u) + int(t * 40.f * (v - .5f)));
            col.X = .68f + .06f * w; col.Y = .58f + .05f * w; col.Z = .45f + .04f * w;
            col.W *= .85f * (1.f - .45f * t);
            break; }
        case Smoke: {
            // the classic stem's particles: a low dark smoke pall that rolls outwards instead of a rising column
            const float r = 75.f * (.35f + .75f * v) * (1.f + .55f * ease(t));
            pos.X = c.x + dx * r; pos.Y = c.y + dy * r;
            pos.Z = c.z + 6.f + (16.f + 26.f * w) * ease(t * 1.2f);
            radius *= 1.45f + .35f * v;
            angle = (uint8)(angle + (h & 255u) + int(t * 30.f * (w - .5f)));
            // by the system's age (it starts 0.5 s after the blast): lit orange by the fireball while it burns, then dark
            const float hot = sysAge < 1.0f ? 1.f : sysAge > 2.3f ? 0.f : 1.f - (sysAge - 1.0f) / 1.3f;
            const float thin = t > .5f ? (t - .5f) * 2.f : 0.f;
            col.X = lerp(lerp(.23f, .33f, thin), .62f, hot);
            col.Y = lerp(lerp(.20f, .30f, thin), .30f, hot);
            col.Z = lerp(lerp(.18f, .27f, thin), .12f, hot);
            // it thickens as the fireball burns out, so it never sits as a dark patch in front of the fire
            const float in = sysAge < .6f ? 0.f : sysAge > 2.4f ? 1.f : (sysAge - .6f) / 1.8f;
            col.W *= .62f * (.12f + .88f * in * in * (3.f - 2.f * in));
            break; }
        default: break;
        }
    }
}

static TextureClass* TrackDustTexture()
{
	static TextureClass* dustImage = nullptr;
	static bool dustImageTried = false;
	if (dustImageTried)
		return dustImage;
	dustImageTried = true;
	const Int N = 512;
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
			// Smooth coverage with irregular billows. White RGB keeps the particle tint.
			const float u = (x + .5f) * (2.f/N) - 1.f, v = (y + .5f) * (2.f/N) - 1.f;
			float n = 0.f, weight = .56f;
			for (float freq = 3.5f; freq < 120.f; freq *= 2.07f, weight *= .48f)
				n += weight * (DustNoise(15.f + (u+1.f)*freq, 8.f + (v+1.f)*freq) - .5f);
			const float radial = 1.f - (u*u+v*v);
			const float edge = radial > 0.f ? radial*radial : 0.f;
			const float density = edge * (.63f + .67f*n);
			row[x] = (UnsignedInt(255.f * (density > 1.f ? 1.f : density)) << 24) | 0x00ffffffu;
		}
	}
	surf->Unlock();
	dustImage = NEW_REF(TextureClass, (surf, MIP_LEVELS_ALL));
	REF_PTR_RELEASE(surf);
	if (dustImage)
	{
		dustImage->Get_Filter().Set_Min_Filter(TextureFilterClass::FILTER_TYPE_BEST);
		dustImage->Get_Filter().Set_Mag_Filter(TextureFilterClass::FILTER_TYPE_BEST);
		dustImage->Get_Filter().Set_Mip_Mapping(TextureFilterClass::FILTER_TYPE_BEST);
		dustImage->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		dustImage->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
	}
	return dustImage;
}

void W3DRemaster_PrepareTrackDust()
{
	TrackDustTexture();
}

static TextureClass* W3DRemasterNukeGlow_Texture()
{
	if (s_nukeGlowTextureTried)
		return s_nukeGlowTexture;
	s_nukeGlowTextureTried = true;
	const Int N = ZHRNukeGlow::TEX;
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
			const UnsignedInt v = (UnsignedInt)(ZHRNukeGlow::texel(x, y) * 255.0f + 0.5f);
			row[x] = (v << 24) | (v << 16) | (v << 8) | v;
		}
	}
	surf->Unlock();
	s_nukeGlowTexture = NEW_REF(TextureClass, (surf, MIP_LEVELS_ALL));
	REF_PTR_RELEASE(surf);
	if (s_nukeGlowTexture)
	{
		s_nukeGlowTexture->Get_Filter().Set_Min_Filter(TextureFilterClass::FILTER_TYPE_BEST);
		s_nukeGlowTexture->Get_Filter().Set_Mag_Filter(TextureFilterClass::FILTER_TYPE_BEST);
		s_nukeGlowTexture->Get_Filter().Set_Mip_Mapping(TextureFilterClass::FILTER_TYPE_BEST);
		s_nukeGlowTexture->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		s_nukeGlowTexture->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeGlow: round soft picture ZHR_NukeGlow %d x %d made in code: %s (embers and flashes)", N, N, s_nukeGlowTexture ? "ok" : "FAILED");
	return s_nukeGlowTexture;
}

/// Once a frame, before drawing: every glow field's middle, radius and light, then the shared brightness limit per place.
/// Uses all the field's particles (also off screen), so the glow does not change as the camera moves.
static void W3DRemasterNukeGlow_FrameBegin(ParticleSystemManager::ParticleSystemList& list)
{
	s_nukeGlowCount = 0;
	for (ParticleSystemManager::ParticleSystemListIt it = list.begin(); it != list.end() && s_nukeGlowCount < ZHRNukeGlow::MAX_SYSTEMS; ++it)
	{
		ParticleSystem* sys = *it;
		if (sys == nullptr || sys->isUsingDrawables() || !sys->isUsingParticles() || sys->getFirstParticle() == nullptr)
			continue;
		if (!W3DRemasterNukeGlow_Is(sys))
			continue;
		Coord3D at;
		sys->getPosition(&at);
		Real mx = 0.0f, my = 0.0f, sizeSum = 0.0f;
		Int n = 0;
		for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
		{
			mx += p->getPosition()->x;
			my += p->getPosition()->y;
			sizeSum += p->getSize();
			++n;
		}
		mx /= (Real)n;
		my /= (Real)n;
		Real radius = sys->getEmisionVolumeType() == ParticleSystemInfo::CYLINDER ? sys->m_emissionVolume.cylinder.radius : 0.0f;
		Real far2 = 0.0f;
		for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
		{
			const Real dx = p->getPosition()->x - mx, dy = p->getPosition()->y - my;
			if (dx * dx + dy * dy > far2)
				far2 = dx * dx + dy * dy;
		}
		if (radius < 1.0f)
			radius = sqrtf(far2) > 1.0f ? sqrtf(far2) : 1.0f;
		// the system's own place is the field's middle, unless it is attached somewhere else (then the particles' mean)
		const Real ddx = at.x - mx, ddy = at.y - my;
		if (ddx * ddx + ddy * ddy > radius * radius)
		{
			at.x = mx;
			at.y = my;
		}
		NukeGlowField& f = s_nukeGlow[s_nukeGlowCount++];
		f.sys = sys;
		f.x = at.x;
		f.y = at.y;
		f.radius = radius;
		f.share = 0.0f;
		for (Particle* p = sys->getFirstParticle(); p; p = p->m_systemNext)
		{
			const Real dx = p->getPosition()->x - f.x, dy = p->getPosition()->y - f.y;
			const Real q = sqrtf(dx * dx + dy * dy) / radius;
			f.share += ZHRNukeGlow::lightShare(p->getColor()->red, ZHRNukeGlow::placeWeight(q), p->getSize());
		}
		f.foot = ZHRNukeGlow::footprint(radius, sizeSum / (Real)n);
		f.gain = 1.0f;
	}
	for (Int i = 0; i < s_nukeGlowCount; ++i)
	{
		Real density = 0.0f;
		for (Int j = 0; j < s_nukeGlowCount; ++j)
			if (ZHRNukeGlow::overlaps(s_nukeGlow[i].x, s_nukeGlow[i].y, s_nukeGlow[i].radius, s_nukeGlow[j].x, s_nukeGlow[j].y, s_nukeGlow[j].radius))
				density += s_nukeGlow[j].share / s_nukeGlow[j].foot;
		s_nukeGlow[i].gain = ZHRNukeGlow::gainFor(density);
	}
	// a line in the log now and then while glow fields are about (every 3 seconds of game time at most)
	if (s_nukeGlowCount > 0 && TheGameLogic != nullptr && TheGameLogic->getFrame() >= s_nukeGlowNextReport)
	{
		s_nukeGlowNextReport = TheGameLogic->getFrame() + 3 * LOGICFRAMES_PER_SECOND;
		Real minGain = 1.0f, density = 0.0f;
		for (Int i = 0; i < s_nukeGlowCount; ++i)
		{
			minGain = s_nukeGlow[i].gain < minGain ? s_nukeGlow[i].gain : minGain;
			density += s_nukeGlow[i].share / s_nukeGlow[i].foot;
		}
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterNukeGlow: f=%u glow fields %d, first at %.0f,%.0f radius %.0f, lowest gain %.2f, summed light %.2f",
			TheGameLogic->getFrame(), s_nukeGlowCount, s_nukeGlow[0].x, s_nukeGlow[0].y, s_nukeGlow[0].radius, minGain, density);
	}
}

/// The field of a glow system this frame (nullptr = not looked at: drawn with gain 1).
static const NukeGlowField* W3DRemasterNukeGlow_Field(const ParticleSystem* sys)
{
	for (Int i = 0; i < s_nukeGlowCount; ++i)
		if (s_nukeGlow[i].sys == sys)
			return &s_nukeGlow[i];
	return nullptr;
}

// Zero Hour Remastered (new fire): each fire particle's flipbook moment, next to the manager's own per-particle arrays
// (made the first time the switch is found on; never used while it is off).
static ShareBufferClass<uint8>* s_newFireFrames = nullptr;
static Vector4* s_flamePlanes = nullptr;	// 0 Hour Remastered (flamethrower): what each of the jets' points is laid back on
static Bool s_flameLaid = false;			// the batch being drawn uses them
static Vector3* s_flameAxes = nullptr;	// 0 Hour Remastered (flamethrower): how each point is stretched (only read for its own pictures)
// 0 Hour Remastered (RemasterGroundParticles): draws a batch of ground-aligned particles as small grids laid on the drawn
// ground, in place of the point group's flat squares. Same texture, blending, colours, places, sizes and turns as the classic
// draw; only the height of the squares' inner points differs. Reads the drawn height map and the water's height; changes
// nothing in the game. Returns false (nothing drawn) when it cannot run, so the caller falls back to the classic draw.
static Bool W3DRemaster_DrawGroundParticles(TextureClass *texture, ParticleSystemInfo::ParticleShaderType shaderType,
	const Vector3 *pos, const Vector4 *rgba, const Real *sizes, const uint8 *angles, UnsignedInt count, Bool quiet = false)
{
	if (TheTerrainRenderObject == nullptr || count == 0)
		return false;

	ShaderClass shader;
	switch (shaderType)
	{
		case ParticleSystemInfo::ADDITIVE: shader = ShaderClass::_PresetAdditiveSpriteShader; break;
		case ParticleSystemInfo::ALPHA: shader = ShaderClass::_PresetAlphaSpriteShader; break;
		case ParticleSystemInfo::ALPHA_TEST: shader = ShaderClass::_PresetATestSpriteShader; break;
		case ParticleSystemInfo::MULTIPLY: shader = ShaderClass::_PresetMultiplicativeSpriteShader; break;
		default: return false;
	}
	// as PointGroupClass::Render sets them
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	shader.Set_Primary_Gradient(ShaderClass::GRADIENT_MODULATE);
	shader.Set_Texturing(texture ? ShaderClass::TEXTURING_ENABLE : ShaderClass::TEXTURING_DISABLE);

	static UnsignedInt s_followed = 0, s_flat = 0, s_saidFollowed = 0, s_nextSay = 0;
	static Int s_every = 0;
	static Bool s_said = false;
	if (!s_said && !quiet)	// (smoke shadows draw quietly: not counted as the game's ground particles)
	{
		s_said = true;
		s_every = (strstr(GetCommandLineA(), "-remasterGroundParticlesLog") != nullptr ? 2 : 30) * LOGICFRAMES_PER_SECOND;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGroundParticles: on (ground-aligned particles are laid on the ground in squares of at most %.0f units, up to %d per side; further than %.0f units from the ground they stay flat)",
			RemasterGroundParticles::CELL, RemasterGroundParticles::MAX_CELLS, RemasterGroundParticles::MAX_OFFSET);
	}

	struct Ground
	{
		Real operator()(Real x, Real y) const { return TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr); }
	};
	const Ground ground;

	const UnsignedInt MAX_VERTS = 2048;	// per draw, as the point group
	static RemasterGroundParticles::Vertex s_grid[RemasterGroundParticles::MAX_VERTICES];
	Vector3 lastPos(0.0f, 0.0f, 0.0f);

	VertexMaterialClass *vm = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);

	UnsignedInt next = 0;
	while (next < count)
	{
		// how many particles fit this draw
		UnsignedInt last = next, verts = 0, inds = 0;
		while (last < count)
		{
			// the worst case for this particle (a flat one needs less; the buffers are simply not filled then)
			const Int n = RemasterGroundParticles::cellsFor(sizes[last]);
			const UnsignedInt v = (UnsignedInt)((n + 1) * (n + 1));
			if (verts + v > MAX_VERTS)
				break;
			verts += v;
			inds += (UnsignedInt)(n * n * 6);
			++last;
		}
		if (last == next)
			break;	// cannot happen (one particle needs at most 169 points)

		DynamicVBAccessClass vb(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, (unsigned short)verts);
		DynamicIBAccessClass ib(BUFFER_TYPE_DYNAMIC_DX8, (unsigned short)inds);
		UnsignedInt usedVerts = 0, usedInds = 0;
		{
			DynamicVBAccessClass::WriteLockClass vlock(&vb);
			DynamicIBAccessClass::WriteLockClass ilock(&ib);
			VertexFormatXYZNDUV2 *v = vlock.Get_Formatted_Vertex_Array();
			unsigned short *mem = ilock.Get_Index_Array();
			if (!v || !mem)
			{
				REF_PTR_RELEASE(vm);
				return next != 0;	// nothing drawn yet: the caller draws the classic squares
			}
			for (UnsignedInt p = next; p < last; ++p)
			{
				const Vector3& at = pos[p];
				const Real size = sizes[p];
				// the water under the particle's middle and corners (the highest found): the grid never sinks below it
				Bool hasFloor = false;
				Real floorZ = 0.0f;
				if (TheTerrainLogic != nullptr)
				{
					static const Real probe[5][2] = { { 0.0f, 0.0f }, { 1.0f, 1.0f }, { 1.0f, -1.0f }, { -1.0f, -1.0f }, { -1.0f, 1.0f } };
					for (Int k = 0; k < 5; ++k)
					{
						Real waterZ = 0.0f;
						if (TheTerrainLogic->isUnderwater(at.X + probe[k][0] * size, at.Y + probe[k][1] * size, &waterZ))
						{
							if (!hasFloor || waterZ > floorZ)
								floorZ = waterZ;
							hasFloor = true;
						}
					}
				}
				const Int n = RemasterGroundParticles::build(at.X, at.Y, at.Z, size, angles[p], ground, hasFloor, floorZ, s_grid);
				const Int made = (n + 1) * (n + 1);
				const unsigned int color = DX8Wrapper::Convert_Color_Clamp(rgba[p]);
				for (Int i = 0; i < made; ++i, ++v)
				{
					v->x = s_grid[i].x;
					v->y = s_grid[i].y;
					v->z = s_grid[i].z;
					v->nx = 0.0f;
					v->ny = 0.0f;
					v->nz = 1.0f;
					v->diffuse = color;
					v->u1 = s_grid[i].u;
					v->v1 = s_grid[i].v;
					v->u2 = v->v2 = 0.0f;
				}
				usedInds += (UnsignedInt)RemasterGroundParticles::indices(n, (unsigned short)usedVerts, mem + usedInds);
				usedVerts += (UnsignedInt)made;
				if (quiet)
					;
				else if (RemasterGroundParticles::follows(at.Z, ground(at.X, at.Y)))
					++s_followed;
				else
					++s_flat;
				lastPos = at;
			}
		}

		DX8Wrapper::Set_Material(vm);
		DX8Wrapper::Set_Shader(shader);
		DX8Wrapper::Set_Texture(0, texture);
		Renderer::Set_Transform(RenderTransform_World, Matrix3D(true));	// the points are world places already
		DX8Wrapper::Set_Vertex_Buffer(vb);
		DX8Wrapper::Set_Index_Buffer(ib, 0);
		DX8Wrapper::Draw_Triangles(0, usedInds / 3, 0, usedVerts);
		next = last;
	}
	REF_PTR_RELEASE(vm);

	// a count for the log, at most every 30 seconds of game time (testing aid -remasterGroundParticlesLog: every 2 seconds,
	// so a picture job can find when and where ground particles are drawn)
	if (TheGameLogic != nullptr && !quiet)
	{
		const UnsignedInt frame = TheGameLogic->getFrame();
		if (s_followed != s_saidFollowed && (frame >= s_nextSay || frame + 2 * s_every < s_nextSay))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGroundParticles: f=%u particle draws laid on the ground %u (+%u), kept flat %u, last at %d,%d size %d",
				frame, s_followed, s_followed - s_saidFollowed, s_flat, (Int)lastPos.X, (Int)lastPos.Y, (Int)sizes[count - 1]);
			s_saidFollowed = s_followed;
			s_nextSay = frame + s_every;
		}
	}
	return true;
}

namespace FuelArt {
static void drawStains(ParticleSystemManager::ParticleSystemList& list, Real bcX, Real bcY, Real beX, Real beY)
{
	const AsciiString daisyName("DaisyExplosionGasSpray"), moabName("MOABExplosionGasSpray");
	const ParticleSystemTemplate* const daisy = TheParticleSystemManager->findTemplate(daisyName);
	const ParticleSystemTemplate* const moab = TheParticleSystemManager->findTemplate(moabName);
	const Int MAX_STAINS = 8;
	Vector3 pos[MAX_STAINS];
	Vector4 rgba[MAX_STAINS];
	Real sizes[MAX_STAINS];
	uint8 angles[MAX_STAINS];
	Int n = 0;
	for (ParticleSystemManager::ParticleSystemListIt it = list.begin(); it != list.end() && n < MAX_STAINS; ++it)
	{
		ParticleSystem* sys = *it;
		if (!sys)
			continue;
		const ParticleSystemTemplate* const tmpl = sys->getTemplate();
		if (tmpl == nullptr || (tmpl != daisy && tmpl != moab))
			continue;
		const Particle* const oldest = sys->getFirstParticle();	// the list runs from the first made to the last
		if (!oldest)
			continue;
		const float age = ageOf(oldest);
		const float strength = .80f * ramp(9.f, 28.f, age) * burnt(age);
		Coord3D c;
		sys->getPosition(&c);
		const float size = 34.f + 62.f * ramp(6.f, 44.f, age);
		if (strength <= .004f || fabsf(c.x - bcX) > beX + size || fabsf(c.y - bcY) > beY + size)
			continue;
		const float lit = 1.f - .55f * night();
		pos[n].Set(c.x, c.y, TheTerrainRenderObject->getHeightMapHeight(c.x, c.y, nullptr));
		rgba[n].Set(.92f * lit, .58f * lit, .20f * lit, strength);
		sizes[n] = size;
		angles[n] = (uint8)((int)(c.x * .37f + c.y * .73f) & 255);
		++n;
	}
	TextureClass* const image = n > 0 ? texture(true) : nullptr;
	if (image == nullptr)
		return;
	DX8Wrapper_SoftParticleClass = 0;
	W3DRemaster_DrawGroundParticles(image, ParticleSystemInfo::ALPHA, pos, rgba, sizes, angles, (UnsignedInt)n, true);
}
}

W3DParticleSystemManager::W3DParticleSystemManager()
{
	m_batchBillboard = true;
	m_batchShaderType = ParticleSystemInfo::INVALID_SHADER;
	m_batchParticleAlignment = ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD;
	m_batchSoftClassic = false;

	m_pointGroup = nullptr;
	m_streakLine = nullptr;
	m_terrainParticles = nullptr;
	m_posBuffer = nullptr;
	m_RGBABuffer = nullptr;
	m_sizeBuffer = nullptr;
	m_angleBuffer = nullptr;
	m_readyToRender = false;

	m_onScreenParticleCount = 0;

	m_pointGroup = NEW PointGroupClass();
	//m_streakLine = nullptr;
	m_streakLine = NEW StreakLineClass();
	m_terrainParticles = NEW W3DTerrainParticles();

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

	delete m_terrainParticles;
	m_terrainParticles = nullptr;

	REF_PTR_RELEASE(m_posBuffer);
	REF_PTR_RELEASE(m_RGBABuffer);
	REF_PTR_RELEASE(m_sizeBuffer);
	REF_PTR_RELEASE(m_angleBuffer);
	REF_PTR_RELEASE(s_newFireFrames);	// Zero Hour Remastered (new fire)
}

void W3DParticleSystemManager::reset()
{
	// (GO resets its particle texture atlas here; this build has no atlas, see W3DParticleSys.h)
	ParticleSystemManager::reset();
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
	m_currentBoundingBox = bbox;

	//@todo lorenzen sez: put these in registers for sure
	Real bcX = bbox.Center.X;
	Real bcY = bbox.Center.Y;
	Real bcZ = bbox.Center.Z;
	Real beX = bbox.Extent.X;
	Real beY = bbox.Extent.Y;
	Real beZ = bbox.Extent.Z;

	unsigned int personalities[MAX_POINTS_PER_GROUP];


	m_fieldParticleCount = 0;

#if defined(GENONLINE)
	const Bool drawSmudge = TheSmudgeManager && TheSmudgeManager->getHardwareSupport() && TheGlobalData->drawsHeatEffects();
#else
	const Bool drawSmudge = TheSmudgeManager && TheSmudgeManager->getHardwareSupport() && TheGlobalData->m_useHeatEffects;
#endif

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
	{
		s_newFireFrames = NEW_REF( ShareBufferClass<uint8>, (MAX_POINTS_PER_GROUP, "W3DParticleSystemManager::s_newFireFrames") );
		static Vector3 s_axes[MAX_POINTS_PER_GROUP];
		s_flameAxes = s_axes;
		static Vector4 s_planes[MAX_POINTS_PER_GROUP];
		s_flamePlanes = s_planes;
	}
	if (newFire)
	{
		const Matrix3D& cameraTm = rinfo.Camera.Get_Transform();
		const Vector3 cameraRight = cameraTm.Get_X_Vector(), cameraUp = cameraTm.Get_Y_Vector(), cameraEye = cameraTm.Get_Translation();
		RemasterNewFire_FlameBegin(&cameraRight.X, &cameraUp.X, &cameraEye.X, DX8Wrapper_SoftParticleClassHook != nullptr);
	}

	// 0 Hour Remastered (wind): off (or missing) = one test here and one per system below
	// 0 Hour Remastered (nuke clouds): moves the mushroom clouds on (off / no renderer = classic, nothing drawn)
	RemasterNukeCloud_FrameBegin();
	RemasterPulse_FrameBegin();	// (the EMP bomb and the truck bombs)

	const Bool windDrift = W3DRemasterWindDrift_FrameBegin();

	// 0 Hour Remastered (smoke shadows / smoke budget): the budget for the particle code; the soft shadow spots of the smoke
	// in view are laid on the ground BEFORE any particle is drawn (so the smoke is never darkened by its own shadow), with the
	// shared buffers while they are still empty. Off = one test and nothing drawn.
	W3DRemasterSmokeShadow_FrameBegin();
	{
		TextureClass *spotTexture = nullptr;
		const float boxC[3] = { bcX, bcY, bcZ }, boxE[3] = { beX, beY, beZ };
		const Int spots = W3DRemasterSmokeShadow_Fill(boxC, boxE, m_posBuffer->Get_Array(), m_RGBABuffer->Get_Array(), m_sizeBuffer->Get_Array(),
			m_angleBuffer->Get_Array(), MAX_POINTS_PER_GROUP, &spotTexture);
		if (spots > 0 && spotTexture != nullptr)
		{
			DX8Wrapper_SoftParticleClass = 0;
			W3DRemaster_DrawGroundParticles(spotTexture, ParticleSystemInfo::ALPHA, m_posBuffer->Get_Array(), m_RGBABuffer->Get_Array(),
				m_sizeBuffer->Get_Array(), m_angleBuffer->Get_Array(), (UnsignedInt)spots, true);
		}
	}

	// 0 Hour Remastered (gas clouds): off / trimmed / no renderer = the classic puddles (one test per field system)
	W3DRemasterGas_FrameBegin();

	ParticleSystemManager::ParticleSystemList &particleSysList = TheParticleSystemManager->getAllParticleSystems();

	// 0 Hour Remastered (nukeglow): the glow fields' shared brightness limit (only with RemasterNewFire on; off = nothing)
	s_nukeGlowCount = 0;
	if (newFire)
		W3DRemasterNukeGlow_FrameBegin(particleSysList);
	if (newFire) AuroraArt::beginFrame();
	if (newFire) RemasterNewFire_ShareBegin(particleSysList, bcX, bcY, beX, beY);	// fire art: the light stacked flares and toxin puddles share
	if (newFire && TheTerrainRenderObject != nullptr)
		FuelArt::drawStains(particleSysList, bcX, bcY, beX, beY);	// fuel spray: the wet patch on the ground

	for( ParticleSystemManager::ParticleSystemListIt it = particleSysList.begin(); it != particleSysList.end(); ++it)
	{
		ParticleSystem *sys = (*it);
		if (!sys) {
			continue;
		}

		if (newFire) AuroraArt::note(sys);
		// 0 Hour Remastered (nuke clouds): notes nuke systems; while the new cloud is drawn the classic cap / stem / rolling ring
		// systems are not (they still run as before)
		if (RemasterNukeCloud_SkipSystem(sys) || RemasterPulse_SkipSystem(sys))
			continue;
		if (newFire && RemasterNewFire_StrikeOwns(sys))	// 0 Hour Remastered (fire art): the Aurora's bomb is drawn our way
			continue;
		// 0 Hour Remastered (neutron shell): its flat light on the ground is 1300 units wide, far too wide for the 12 x 12 grid other
		// ground particles are laid on (the land stuck out of it in dark hard-edged patches): it is laid on every square of the land
		const Int neutronPart = RemasterNukeCloud_NeutronPart(sys);
		const Bool laidFlare = (neutronPart == REMASTER_NEUTRON_FLARE || neutronPart == REMASTER_NEUTRON_LAIDFLARE)
			&& sys->getFirstParticle() != nullptr && sys->getFirstParticle()->getSize() > 30.0f;	// (as long as it is small the grid is the finer one)
		const Real scraps = RemasterPulse_ScrapGain(sys);	// 0 Hour Remastered (truck bombs): what it throws out burns out sooner
		if (scraps <= 0.0f)
			continue;
		const Bool empFlare = TheTerrainRenderObject != nullptr && RemasterPulse_IsClassicFlare(sys);

		// only look at particle/point style systems
		if (sys->isUsingDrawables())
			continue;

		// 0 Hour Remastered (flamethrower): a stream system's shot is noted; its jet is drawn after this loop
		Int flameRole = 0;
		Bool flameJet = false;
		if (newFire && RemasterNewFire_KindOf(sys) >= REMASTER_FLAME_KIND_FIRST)
		{
			flameRole = RemasterNewFire_FlameRole(sys);
			flameJet = RemasterNewFire_FlameNote(sys, flameRole);
		}
		s_flameOnGround = flameRole != 0 && RemasterNewFire_FlameOnGround(flameRole);

		// 0 Hour Remastered (gas clouds): a toxin / anthrax field system is followed (also off screen); drawn as fog instead
		if (W3DRemasterGas_System(sys))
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

		if (flameJet)	// 0 Hour Remastered (flamethrower): drawn as the jet
		{
			m_onScreenParticleCount += particleCount;
			continue;
		}

		// Handle smudge type particles (GO / TheSuperHackers #3162: the smudge type is identified when the template is parsed)
		if (sys->isUsingSmudge())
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
		// 0 Hour Remastered (nukeglow): a nuclear ground glow system keeps its own picture; its brightness is limited below
		const NukeGlowField *glowField = nullptr;
		Bool nukeGlow = false;
		if (newFire && canBatch && W3DRemasterNukeGlow_Is(sys))
		{
			// the game's own bubbling picture stays (EXPuddle); only the brightness of overlapping fields is limited below
			nukeGlow = true;
			glowField = W3DRemasterNukeGlow_Field(sys);
		}

		const Int share = newFire && canBatch ? RemasterNewFire_ShareOf(sys) : 0;	// 0 Hour Remastered (fire art)
		Int fireKind = 0;
		if (!nukeGlow && newFire && canBatch && s_newFireFrames != nullptr)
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
		// Remaster large explosion particles. Keep the original game emitters and timings.
        bool fuel = false;	// the Fuel Air Bomb's / MOAB's spray (FuelArt)
        Coord3D fuelCentre = { 0.f, 0.f, 0.f };
        float fuelNight = 0.f;
        Vector3 fuelRight(1.f, 0.f, 0.f), fuelUp(0.f, 0.f, 1.f);
        auto aurora = AuroraArt::Ordinary;
        int bloom = 0;
        auto moab = MoabArt::None;
        Coord3D moabCentre = { 0.f, 0.f, 0.f };
        float moabAge = 0.f;
        if (newFire && canBatch && sys->getTemplate()) {
            const auto fx = sys->getTemplate()->getName();
            const char* tag=fx.str();
            // 0 Hour Remastered (perf): every name below starts with D, M or A (any case), so the ~20 compares run only
            // for those systems; the result is the same as testing them all (the names are all different).
            const char first = (char)(tag[0] | 0x20);
            if (first == 'd') {
                if (!_stricmp(tag,"DaisyExplosionGasSpray")) fuel=true;
                else if (!_stricmp(tag,"DaisyExplosionGas")) bloom=1;
                else if (!_stricmp(tag,"DaisyFlameShockwaveSmoke")) bloom=2;
                else if (!_stricmp(tag,"DaisyExplosionSmoke")) { bloom=2; if (AuroraArt::owns(sys)) aurora=W3DRemasterFuelAir_IsAlphaAurora(sys) ? AuroraArt::AlphaAsh : AuroraArt::Ash; }
                else if (!_stricmp(tag,"DaisyExplosionScatter")) bloom=6;
            } else if (first == 'm') {
                // 0 Hour Remastered (MOAB rework): the MOAB's own systems get their own drawn look (MoabArt above). Its
                // fireball (ExplosionArms) and fire ring keep the new-fire fireball pictures; no rising column.
                if (!_stricmp(tag,"MOABExplosionGasSpray")) fuel=true;
                else if (!_stricmp(tag,"MOABMushroomStem")) moab=MoabArt::Smoke;
                else if (!_stricmp(tag,"MOABDustWave")) moab=MoabArt::Surge;
                else if (!_stricmp(tag,"MOABsparks")) moab=MoabArt::Embers;
                else if (!_stricmp(tag,"MOABExplosionArms")) moab=MoabArt::Fireball;
                else if (!_stricmp(tag,"MOABRing")) moab=MoabArt::FireRing;
                else if (!_stricmp(tag,"MOABstarburst")) bloom=5;
                if (moab != MoabArt::None) {
                    sys->getPosition(&moabCentre);
                    const UnsignedInt now = TheGameLogic ? TheGameLogic->getFrame() : 0;
                    moabAge = now > sys->getStartFrame() ? float(now - sys->getStartFrame()) / float(LOGICFRAMES_PER_SECOND) : 0.f;
                }
            } else if (first == 'a') {
                if (!_stricmp(tag,"AirF_AuroraBombExplosion")) aurora=W3DRemasterFuelAir_IsAlphaAurora(sys) ? AuroraArt::AlphaHot : AuroraArt::Hot;
                else if (!_stricmp(tag,"AirF_AuroraBombScatterIgnite2") || !_stricmp(tag,"AirF_AuroraBombScatterIgnite1")) { if (W3DRemasterFuelAir_IsAlphaAurora(sys)) aurora=AuroraArt::AlphaSpark; }
                else if (!_stricmp(tag,"AirF_AuroraDustRing")) aurora=AuroraArt::Rim;
                else if (!_stricmp(tag,"AirF_AuroraBombGas1") || !_stricmp(tag,"AirF_AuroraBombGas")) aurora=AuroraArt::Mist;
            }
            // 0 Hour Remastered (Alpha Aurora, test looks 1-3): the cloud is its fireball and smoke; its mist, dust and (dimmer) sparks stay
            if ((aurora == AuroraArt::AlphaHot || aurora == AuroraArt::AlphaAsh) && W3DRemasterFuelAir_AlphaLook() > 0)
                continue;
              TextureClass* soft = nullptr;
            if (fuel) {
                soft = FuelArt::texture(false);
                fuel = soft != nullptr;
                if (fuel) {
                    sys->getPosition(&fuelCentre);
                    fuelNight = FuelArt::night();
                    const Matrix3D& camera = rinfo.Camera.Get_Transform();
                    fuelRight = camera.Get_X_Vector();
                    fuelUp = camera.Get_Y_Vector();
                }
            }
            if (!soft && moab == MoabArt::Surge) soft = TrackDustTexture();
            if (!soft && moab == MoabArt::Smoke) soft = RemasterMistTexture();
            if (!soft && moab == MoabArt::Embers) soft = W3DRemasterNukeGlow_Texture();
            if (!soft) soft = bloom>=1 && bloom<=3 ? TrackDustTexture() :
                (bloom==4 || bloom==5 ? W3DRemasterNukeGlow_Texture() : nullptr);
            if (soft) {
                soft->Add_Ref();
                texture.Assign_No_Add_Ref(soft);
                fireKind=0;
            }
        }
        bool trackDust = false, snowyTrail = false;
		if (canBatch && DX8Wrapper_SoftParticleClassHook && sys->getTemplate() && sys->getShaderType() == ParticleSystemInfo::ALPHA)
		{
			const auto name = sys->getTemplate()->getName();
			const char first = (char)(name.str()[0] | 0x20);	// 0 Hour Remastered (perf): the names start with T or R
			if ((first == 't' || first == 'r') && (!_stricmp(name.str(), "TrackDebrisDirtLeft") || !_stricmp(name.str(), "TrackDebrisDirtRight") || !_stricmp(name.str(), "RocketBuggyDust")))
			{
				if (TextureClass* dust = TrackDustTexture())
				{
					dust->Add_Ref();
					texture.Assign_No_Add_Ref(dust);
					trackDust = true;
					snowyTrail = TheWeatherSetting && TheWeatherSetting->m_snowEnabled
						&& ZhrSnow::isSnowTexture(TheWeatherSetting->m_snowTexture.str());
				}
			}
		}
		const auto alignment = laidFlare ? ParticleSystemInfo::PARTICLE_ALIGNMENT_CONFORMING : sys->getParticleAlignment();
		const Bool batchDone = finishedBatch(*sys, texture, alignment);
		if (!canBatch || batchDone)
		{
			flushParticleBatch(rinfo, pointCount);
		}

		// setup a new particle batch texture if prior batch was flushed.
		if (canBatch && m_batchTexture == nullptr)
		{
			initializeBatch(*sys, texture, alignment);
		}

		UnsignedInt startCount = pointCount;

		// 0 Hour Remastered (wind): does this system's smoke / dust drift downwind? (drawn copy only)
		const Bool drifts = windDrift && W3DRemasterWindDrift_SystemDrifts((int)sys->getShaderType(), (int)sys->getPriority(),
			sys->shouldBillboard() != FALSE, sys->isFieldParticle() != FALSE, !sys->isUsingStreak() && !sys->isUsingDrawables());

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

			m_fieldParticleCount += ( sys->getPriority() == AREA_EFFECT && sys->isFieldParticle() );

			//@todo lorenzen sez: use pointer arithmetic for these arrays
			personalities[pointCount] = p->getPersonality();

			posArray[pointCount].X = pos->x;
			posArray[pointCount].Y = pos->y;
			posArray[pointCount].Z = pos->z;

			if (drifts)	// 0 Hour Remastered (wind): drawn downwind by the particle's age (the particle itself stays where it is)
			{
				const UnsignedInt left = p->getLifetimeLeft();
				const Real age = (p->m_lifetime > left ? (Real)(p->m_lifetime - left) : 0.0f) * (1.0f / (Real)LOGICFRAMES_PER_SECOND);
				Real ox = 0.0f, oy = 0.0f;
				W3DRemasterWindDrift_Offset(pos->x, pos->y, age, &ox, &oy);
				posArray[pointCount].X += ox;
				posArray[pointCount].Y += oy;
			}

			sizeArray[pointCount] = psize;

			color = p->getColor();
			RGBAArray[pointCount].X = color->red;
			RGBAArray[pointCount].Y = color->green;
			RGBAArray[pointCount].Z = color->blue;
			RGBAArray[pointCount].W = p->getAlpha();

			angleArray[pointCount] = (uint8)(p->getAngle() * 255.0f / (2.0f * PI));

			if (fuel)
				FuelArt::shade(p, fuelCentre, fuelNight, fuelRight, fuelUp, posArray[pointCount], sizeArray[pointCount], RGBAArray[pointCount], angleArray[pointCount]);
			if (bloom && aurora!=AuroraArt::Ash && aurora!=AuroraArt::AlphaAsh) {
                Vector4& c = RGBAArray[pointCount];
                if (bloom<=3) {
                    c.W *= bloom==3 ? .28f : .53f;
                    sizeArray[pointCount] *= 1.23f;
                    angleArray[pointCount] += (uint8)(p->getPersonality()*121u);
                    if (bloom==1) {c.X=.82f;c.Y=.61f;c.Z=.34f;}
                    if (bloom==3) {c.X=.55f;c.Y=.37f;c.Z=.26f;}
                } else if(bloom==6) {
                    c.W *= .1f;
                } else {
                    c.X *= .39f; c.Y *= .26f; c.Z *= .16f;
                    sizeArray[pointCount] *= .82f;
                }
            }
            if (trackDust)
			{
				// Break up repeated stamps without changing particle state. On winter maps
				// mix in the colour of disturbed snow instead of bright yellow sand.
				angleArray[pointCount] += (uint8)(p->getPersonality() * 149u);
				sizeArray[pointCount] *= 1.12f;
				Vector4& tint = RGBAArray[pointCount];
				tint.W *= snowyTrail ? .24f : .35f;
				const Real grey = .25f*color->red + .6f*color->green + .15f*color->blue;
				const Real amount = snowyTrail ? .86f : .22f;
				tint.X += amount * (grey - tint.X);
				tint.Y += amount * (grey - tint.Y);
				tint.Z += amount * (grey - tint.Z);
			}

			if (nukeGlow)	// 0 Hour Remastered (nukeglow): dimmer in the middle of the field, the shared limit
			{
				Real k = ZHRNukeGlow::SCALE;
				if (glowField != nullptr)
				{
					const Real dx = pos->x - glowField->x, dy = pos->y - glowField->y;
					k *= glowField->gain * ZHRNukeGlow::placeWeight(sqrtf(dx * dx + dy * dy) / glowField->radius);
				}
				RGBAArray[pointCount].X *= k;
				RGBAArray[pointCount].Y *= k * ZHRNukeGlow::GREEN;	// keeps it orange-yellow
				RGBAArray[pointCount].Z *= k * ZHRNukeGlow::BLUE;
				sizeArray[pointCount] = psize * ZHRNukeGlow::SIZE_SCALE;
			}

			if (flameRole && fireKind >= REMASTER_FLAME_KIND_FIRST)	// 0 Hour Remastered (flamethrower): hit, drops, glow, fire wall
			{
				if (!RemasterNewFire_FlameParticle(fireKind, flameRole, p, &posArray[pointCount].X, &sizeArray[pointCount], &RGBAArray[pointCount].X,
					&s_newFireFrames->Get_Array()[pointCount], &angleArray[pointCount], &s_flameAxes[pointCount].X))
					continue;
			}
			else if (fireKind)	// Zero Hour Remastered (new fire): the colour to draw and the flipbook moment for the particle's age
				RemasterNewFire_Particle(fireKind, color, p->m_lifetime, p->getLifetimeLeft(), p->getPersonality(),
					&RGBAArray[pointCount].X, &s_newFireFrames->Get_Array()[pointCount], &angleArray[pointCount]);

			// 0 Hour Remastered (EMP bomb, 3D clouds off): the flat flare ends near the bomb's real reach and lies on the ground,
			// instead of growing 5000 units wide and being cut by every rise in the land (W3DRemasterPulse.cpp)
			if (empFlare)
			{
				if (sizeArray[pointCount] > 230.0f)
					sizeArray[pointCount] = 230.0f;
				posArray[pointCount].Z = TheTerrainRenderObject->getHeightMapHeight(pos->x, pos->y, nullptr) + 2.0f;
			}

			if (neutronPart == REMASTER_NEUTRON_FLAME || neutronPart == REMASTER_NEUTRON_FLARE || neutronPart == REMASTER_NEUTRON_LENS)
			{
				// the first flame stays under white however many of its sheets lie over each other; the light on the ground is the fire's
				static const Real gain[2][3] = { { 0.85f, 0.70f, 0.42f }, { 1.00f, 0.90f, 0.72f } };
				for (Int c = 0; c < 3; ++c)
					RGBAArray[pointCount][c] *= gain[neutronPart == REMASTER_NEUTRON_FLAME ? 0 : 1][c];
			}

			if (scraps < 1.0f)
			{
				const Bool additive = sys->getShaderType() == ParticleSystemInfo::ADDITIVE;
				for (Int c = additive ? 0 : 3; c < (additive ? 3 : 4); ++c)
					RGBAArray[pointCount][c] *= scraps;
			}

			if (share)	// 0 Hour Remastered (fire art): stacked SCUD fire, flares and toxin puddles share the brightness of their place
				RemasterNewFire_Share(share, p, &RGBAArray[pointCount].X, &sizeArray[pointCount]);

			if (moab != MoabArt::None)
				MoabArt::shade(moab, p, moabCentre, moabAge, posArray[pointCount], sizeArray[pointCount], RGBAArray[pointCount], angleArray[pointCount]);

			if (aurora!=AuroraArt::Ordinary)
                  AuroraArt::shade(aurora,p,RGBAArray[pointCount],sizeArray[pointCount],angleArray[pointCount]);
  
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
				initializeBatch(*sys, texture, alignment);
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
				m_pointGroup->Set_Billboard(sys->getParticleAlignment() == ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD);

				/// @todo Support animated texture particles
				/// @todo lorenzen sez: unimplemented code wastes cpu cycles
				m_pointGroup->Set_Point_Frame( 0 );

				//RENDER IT!
				// 0 Hour Remastered (F6): camera-facing, not alpha-tested draws are marked as soft particles (volume layers as their
				// own class); ground-aligned ones (scorch rings, shock waves) stay classic. A client render flag only.
				DX8Wrapper_SoftParticleClass = (sys->shouldBillboard() && sys->getShaderType() != ParticleSystemInfo::ALPHA_TEST && !W3DParticle_SoftClassic(*sys))
					? ((sys->isUsingVolumeParticles() && sys->getVolumeParticleDepth() > DEFAULT_VOLUME_PARTICLE_DEPTH) ? 3u : 1u) : 0u;
				// GO / TheSuperHackers #3188: only volume particle systems are drawn in volume layers
				if( sys->isUsingVolumeParticles() && sys->getVolumeParticleDepth() > DEFAULT_VOLUME_PARTICLE_DEPTH )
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

	s_flameOnGround = false;
	// TheSuperHackers @info Flush the last batch if one is pending.
	flushParticleBatch(rinfo, pointCount);

	// 0 Hour Remastered (flamethrower): the jets, all tanks together (one batch per picture)
	if (newFire && s_newFireFrames != nullptr)
	{
		// the ground lit by the fire walls (one batch, only while one burns): on the ground, so units stand in front of it
		Int glows = 0;
		TextureClass *glowTexture = RemasterNewFire_FlameGround(MAX_POINTS_PER_GROUP, &m_posBuffer->Get_Array()->X, m_sizeBuffer->Get_Array(),
			&m_RGBABuffer->Get_Array()->X, m_angleBuffer->Get_Array(), &glows);
		if (glows > 0 && glowTexture != nullptr)
		{
			glowTexture->Add_Ref();
			m_batchTexture.Assign_No_Add_Ref(glowTexture);
			m_batchShaderType = ParticleSystemInfo::ADDITIVE;
			m_batchParticleAlignment = ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD;	// (its own flat drawing below, not the terrain-conforming one)
			m_batchBillboard = false;
			m_batchSoftClassic = true;
			pointCount = (UnsignedInt)glows;
			flushParticleBatch(rinfo, pointCount);
		}

		const Real boxC[3] = { bcX, bcY, bcZ }, boxE[3] = { beX, beY, beZ };
		const Int kinds = REMASTER_FLAME_KIND_END - REMASTER_FLAME_KIND_FIRST;
		for (Int pass = 0; pass < 2 * kinds; ++pass)	// first what is laid on the ground around soldiers (only while some stand in the fire)
		{
			const Int kind = REMASTER_FLAME_KIND_FIRST + pass % kinds;
			const Bool laid = pass < kinds;
			for (Int first = 0; ; first += MAX_POINTS_PER_GROUP)
			{
				const Int n = RemasterNewFire_FlameJets(kind, laid, first, MAX_POINTS_PER_GROUP, boxC, boxE, &m_posBuffer->Get_Array()->X,
					m_sizeBuffer->Get_Array(), &m_RGBABuffer->Get_Array()->X, s_newFireFrames->Get_Array(), m_angleBuffer->Get_Array(), &s_flameAxes->X, &s_flamePlanes->X);
				if (n > 0)
				{
					TextureClass *jetTexture = RemasterNewFire_Texture(kind);
					jetTexture->Add_Ref();
					m_batchTexture.Assign_No_Add_Ref(jetTexture);
					m_batchShaderType = ParticleSystemInfo::ADDITIVE;
					m_batchParticleAlignment = ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD;
					m_batchBillboard = true;
					m_batchSoftClassic = kind != REMASTER_FLAME_KIND_END - 1;	// a jet a few units over the ground is not to fade against it (fire art: smoke and dust do)
					pointCount = (UnsignedInt)n;
					s_flameLaid = laid;
					flushParticleBatch(rinfo, pointCount);
					s_flameLaid = false;
				}
				if (n < MAX_POINTS_PER_GROUP)
					break;
			}
		}
	}

	// 0 Hour Remastered (gas clouds): fade the fields we follow and hand them to the cloud renderer
	W3DRemasterGas_FrameEnd();

	// 0 Hour Remastered testing aid (-remasterGroundParticlesDemo, read straight from the command line): a 3 x 3 block of test
	// ground particles around the middle of the view, drawn with the pictures and blending of the game's own ground-aligned
	// effects (the shock wave ring and the toxin puddle). It works with RemasterGroundParticles on or off, so pictures can
	// compare the two. Drawing only: nothing is added to the game's particle lists; no random numbers.
	{
		static Int s_demo = -1;
		if (s_demo < 0)
		{
			s_demo = strstr(GetCommandLineA(), "-remasterGroundParticlesDemo") != nullptr ? 1 : 0;
			if (s_demo)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGroundParticles: demo on (9 test particles around the middle of the view)");
		}
		if (s_demo == 1 && TheTacticalView != nullptr && TheTerrainRenderObject != nullptr && TheGameLogic != nullptr
			&& TheGameLogic->isInGame() && !TheGameLogic->isInShellGame())
		{
			const Coord3D middle = TheTacticalView->getPosition();
			Vector3 *posArray = m_posBuffer->Get_Array();
			Real *sizeArray = m_sizeBuffer->Get_Array();
			Vector4 *RGBAArray = m_RGBABuffer->Get_Array();
			uint8 *angleArray = m_angleBuffer->Get_Array();
			static const Real demoSize[9] = { 16.0f, 34.0f, 22.0f, 40.0f, 46.0f, 28.0f, 20.0f, 36.0f, 26.0f };
			for (Int pass = 0; pass < 2; ++pass)
			{
				RefCountPtr<TextureClass> texture;
				texture.Assign_No_Add_Ref(W3DDisplay::m_assetManager->Get_Texture(pass == 0 ? "EXShockWav.tga" : "EXPuddle.tga"));
				UnsignedInt n = 0;
				for (Int k = 0; k < 9; ++k)
				{
					if ((k & 1) != pass)
						continue;
					const Real x = middle.x + 95.0f * (Real)(k % 3 - 1), y = middle.y + 95.0f * (Real)(k / 3 - 1);
					posArray[n].Set(x, y, TheTerrainRenderObject->getHeightMapHeight(x, y, nullptr) + 1.0f);
					sizeArray[n] = demoSize[k];
					if (pass == 0)
						RGBAArray[n].Set(1.0f, 0.85f, 0.6f, 1.0f);
					else
						RGBAArray[n].Set(0.35f, 1.0f, 0.25f, 1.0f);
					angleArray[n] = (uint8)(k * 23);
					++n;
				}
				m_batchTexture = texture;
				m_batchShaderType = ParticleSystemInfo::ADDITIVE;
				m_batchBillboard = false;
				m_batchParticleAlignment = ParticleSystemInfo::PARTICLE_ALIGNMENT_XYPLANAR;
				m_batchSoftClassic = false;
				flushParticleBatch(rinfo, n);
			}
		}
	}

	// 0 Hour Remastered (wind): blowing sand (snow) wisps lying just over the ground near the camera, downwind. Not part of
	// the game's particle lists; drawn with the shared buffers after every batch was flushed. Drawing only.
	if (windDrift)
	{
		TextureClass *sandTexture = nullptr;
		// the camera this frame is drawn with (the wisps go where the picture looks, whoever placed the camera)
		const Matrix3D& camTm = rinfo.Camera.Get_Transform();
		const Vector3 camAt = camTm.Get_Translation();
		const Vector3 camFwd = -camTm.Get_Z_Vector();
		const float cam3[3] = { camAt.X, camAt.Y, camAt.Z }, fwd3[3] = { camFwd.X, camFwd.Y, camFwd.Z };
		const Int n = W3DRemasterWindDrift_FillSand(cam3, fwd3, m_posBuffer->Get_Array(), m_RGBABuffer->Get_Array(), m_sizeBuffer->Get_Array(),
			m_angleBuffer->Get_Array(), MAX_POINTS_PER_GROUP, &sandTexture);
		// laid on the drawn ground with the ground-particle grid (follows slopes); the flat point-group squares only if
		// that cannot run
		if (n > 0 && sandTexture != nullptr && W3DRemaster_DrawGroundParticles(sandTexture, ParticleSystemInfo::ALPHA,
			m_posBuffer->Get_Array(), m_RGBABuffer->Get_Array(), m_sizeBuffer->Get_Array(), m_angleBuffer->Get_Array(), (UnsignedInt)n))
		{
		}
		else if (n > 0 && sandTexture != nullptr && m_pointGroup != nullptr)
		{
			m_pointGroup->Set_Texture(sandTexture);
			m_pointGroup->Set_Shader(ShaderClass::_PresetAlphaSpriteShader);
			m_pointGroup->Set_Flag(PointGroupClass::TRANSFORM, true);
			m_pointGroup->Set_Point_Mode(PointGroupClass::QUADS);
			m_pointGroup->Set_Arrays(m_posBuffer, m_RGBABuffer, nullptr, m_sizeBuffer, m_angleBuffer, nullptr, n);
			m_pointGroup->Set_Billboard(false);	// laid flat, turned along the wind
			m_pointGroup->Set_Point_Frame(0);
			DX8Wrapper_SoftParticleClass = 0;
			m_pointGroup->Render(rinfo);
		}
	}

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

Bool W3DParticleSystemManager::finishedBatch(const ParticleSystem& system, const RefCountPtr<TextureClass>& texture, ParticleSystemInfo::ParticleAlignmentType alignment)
{
	return texture.Peek() != m_batchTexture.Peek() ||
		system.getShaderType() != m_batchShaderType ||
		alignment != m_batchParticleAlignment ||	// GO: billboard / flat / terrain-conforming batches apart
		// 0 Hour Remastered (F6): only while soft particles are on, so the classic batches are unchanged
		(DX8Wrapper_SoftParticleClassHook != nullptr && W3DParticle_SoftClassic(system) != m_batchSoftClassic);
}

void W3DParticleSystemManager::initializeBatch(const ParticleSystem& system, const RefCountPtr<TextureClass>& texture, ParticleSystemInfo::ParticleAlignmentType alignment)
{
	m_batchTexture = texture;
	m_batchShaderType = system.getShaderType();
	m_batchParticleAlignment = alignment;
	m_batchBillboard = (m_batchParticleAlignment == ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD);
	m_batchSoftClassic = W3DParticle_SoftClassic(system);
}

void W3DParticleSystemManager::flushParticleBatch(RenderInfoClass& rinfo, UnsignedInt& pointCount)
{
	// 0 Hour Remastered (RemasterGroundParticles): a batch of ground-aligned particles is laid on the ground (drawing only;
	// off = one test and the classic draw below)
	static const Bool s_groundParticles = RemasterGroundParticles_On();
	// (merge of new fire + ground particles: a batch that uses one of our fire flipbook pictures keeps the point-group draw
	// below - the ground grid shows the whole picture, which for a flipbook would be all 16 moments at once)
	const Bool fireBatch = s_newFireFrames != nullptr && RemasterNewFire_KindOfTexture(m_batchTexture.Peek()) != 0;
	// GO (TheSuperHackers #3245): terrain-conforming particles are drawn by W3DTerrainParticles
	if (pointCount > 0 && m_batchParticleAlignment == ParticleSystemInfo::PARTICLE_ALIGNMENT_CONFORMING && !fireBatch && m_terrainParticles != nullptr)
	{
		m_terrainParticles->setTexture(m_batchTexture.Peek());
		m_terrainParticles->setShader(getParticleShader(m_batchShaderType));
		m_terrainParticles->setArrays(m_posBuffer, m_RGBABuffer, m_sizeBuffer, m_angleBuffer, pointCount);
		m_terrainParticles->setBoundingBox(m_currentBoundingBox);
		DX8Wrapper_SoftParticleClass = 0;
		m_terrainParticles->render();
		pointCount = 0;
	}
	if (pointCount > 0 && s_groundParticles && !m_batchBillboard && !fireBatch
		&& W3DRemaster_DrawGroundParticles(m_batchTexture.Peek(), m_batchShaderType, m_posBuffer->Get_Array(), m_RGBABuffer->Get_Array(),
			m_sizeBuffer->Get_Array(), m_angleBuffer->Get_Array(), pointCount))
	{
		pointCount = 0;
	}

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
			m_pointGroup->Set_Frame_Row_Column_Count_Log2(fireKind >= REMASTER_FLAME_KIND_FIRST ? 3 : 2);
			m_pointGroup->Set_Point_Axes(fireKind >= REMASTER_FLAME_KIND_FIRST ? s_flameAxes : nullptr);
			m_pointGroup->Set_Point_Planes(s_flameLaid ? s_flamePlanes : nullptr);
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
		{
			m_pointGroup->Set_Frame_Row_Column_Count_Log2(0);
			m_pointGroup->Set_Point_Axes(nullptr);
			m_pointGroup->Set_Point_Planes(nullptr);
		}

		pointCount = 0;
	}

	m_batchTexture.Clear();
	m_batchBillboard = false;
	m_batchParticleAlignment = ParticleSystemInfo::PARTICLE_ALIGNMENT_BILLBOARD;
	m_batchShaderType = ParticleSystemInfo::INVALID_SHADER;
	m_batchSoftClassic = false;
}
