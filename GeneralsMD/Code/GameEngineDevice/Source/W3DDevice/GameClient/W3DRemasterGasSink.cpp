/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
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

// 0 Hour Remastered (gas clouds): adapter to the shared volumetric cloud renderer (cloudcore). Immediate mode: every drawn
// frame each live field is handed over as a FOG cloud; the renderer lights it with the map's sun / sky (night maps get dark
// fog by themselves; the small glow keeps it readable), self-shadows it, blends it softly into the scene and lets the shared
// wind carry the billows (the fog itself stays on the field). DRAWING ONLY.

#include "Common/GlobalData.h"
#include "W3DDevice/GameClient/W3DRemasterGasSink.h"
#include "W3DDevice/GameClient/W3DRemasterGasMath.h"
#include "W3DDevice/GameClient/W3DRemasterClouds.h"
#include "Common/OptionPreferences.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)
#include <string.h>
#include <windows.h>

namespace
{
	int s_density = -1;	///< ZHRGas::Density (Options.ini RemasterGasDensity, -remasterGasDensity low|medium|high|thick)

	bool gasCommandLineValue(const char* name, char* out, size_t outSize)
	{
		const char* cl = GetCommandLineA();
		if (cl == nullptr)
			return false;
		const size_t n = strlen(name);
		for (const char* p = cl; *p != 0; ++p)
		{
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t'))
			{
				p += n;
				while (*p == ' ' || *p == '\t')
					++p;
				size_t i = 0;
				for (; *p != 0 && *p != ' ' && *p != '\t' && i + 1 < outSize; ++p)
					out[i++] = *p;
				out[i] = 0;
				return i > 0;
			}
		}
		return false;
	}

	int gasDensity()
	{
		if (s_density >= 0)
			return s_density;
		int level = ZHRGas::DENSITY_HIGH;	// user picked High (2026-12-19)
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterGasDensity");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				level = ZHRGas::parseDensity(v.str(), level);
			}
		}
		char word[32];
		if (gasCommandLineValue("-remasterGasDensity", word, sizeof(word)))
			level = ZHRGas::parseDensity(word, level);
		static const char* const names[] = { "Low", "Medium", "High", "Thick" };
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterGasClouds: gas density %s", names[level]);
		s_density = level;
		return level;
	}
}

bool W3DRemasterGasSink_Available()
{
	return W3DRemasterClouds_Drawing();
}

void W3DRemasterGasSink_Draw(const W3DRemasterGasCloud& c)
{
	if (c.strength <= 0.001f)
		return;
	W3DRemasterCloudDesc d;
	ZhrCloudsMath::toxinFog(d, c.x, c.y, c.z, c.radius);
	// the renderer's density box reaches 1.08 x radius with a soft edge: keep the visible fog on the field's own circle
	d.radius = c.radius * ZHRGas::FOG_RADIUS;
	d.height = c.height;
	// how thick: RemasterGasDensity (default High, user pick 2026-12-19; clearly thinner than the first 0.85 / 0.55 look, which hid units)
	const ZHRGas::DensityLook look = ZHRGas::densityLook(gasDensity());
	d.opacity = c.strength * look.opacity;
	d.density = look.density;
	// sunlit tops a little paler than the game's colour, shaded parts deep
	d.litColor[0] = c.r * 0.8f + 0.2f;
	d.litColor[1] = c.g * 0.8f + 0.2f;
	d.litColor[2] = c.b * 0.8f + 0.2f;
	d.shadeColor[0] = c.r * 0.3f;
	d.shadeColor[1] = c.g * 0.3f;
	d.shadeColor[2] = c.b * 0.3f;
	// the glow from within: stronger on dark maps (the sun-lit colour is gone there), spread evenly over the whole field
	const RGBColor& sun = TheGlobalData->m_terrainDiffuse[0];
	const float sunMax = sun.red > sun.green ? (sun.red > sun.blue ? sun.red : sun.blue) : (sun.green > sun.blue ? sun.green : sun.blue);
	const float glow = c.glow * ZHRGas::glowForSun(sunMax) / 0.4f * look.glow;
	d.glowColor[0] = c.r * glow;
	d.glowColor[1] = c.g * glow;
	d.glowColor[2] = c.b * glow;
	d.glowRadius = c.radius * 2.0f;
	d.glowZ = c.z + c.height * 0.15f;
	d.noiseScale = ZHRGas::noiseScale(c.radius);	// smaller billows: more lumps across the field (bomb-size fields too)
	d.churn = 1.0f;			// slow, heavy rolling
	d.windDrift = 0.35f;	// drifts a little with the wind; the fog stays on the field
	d.shadow = 0.2f;
	d.seed = (float)(c.seed % 1000u);
	d.shapeParams[0] = 0.35f;	// a firmer top: the billows show as lit heaps
	d.shapeParams[1] = 0.25f;	// soft rim, inside the field
	d.shapeParams[2] = look.heavy;		// thicker at the ground (less so at the thinner levels: units stand in the bottom)
	d.shapeParams[3] = look.seeThrough;	// infantry / vehicles standing in the fog show through it (Medium: at 18 % of the fog)
	d.shapeParams[4] = look.bottomClear;	// the bottom (unit height) thinner still: units / health bars stay visible
	// the ground under the fog (the renderer's grid matches ZHRGas::groundNode): it follows slopes and dips
	static_assert(sizeof(d.ground) == sizeof(c.ground), "ground grid");
	memcpy(d.ground, c.ground, sizeof(d.ground));
	W3DRemasterClouds_Add(d);
}
