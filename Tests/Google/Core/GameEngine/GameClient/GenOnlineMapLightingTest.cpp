#include <gtest/gtest.h>

#include "GameClient/MapLighting.h"

namespace
{

GlobalData::TerrainLighting light(Real ar, Real ag, Real ab, Real dr, Real dg, Real db)
{
	GlobalData::TerrainLighting result;
	result.ambient.red = ar;
	result.ambient.green = ag;
	result.ambient.blue = ab;
	result.diffuse.red = dr;
	result.diffuse.green = dg;
	result.diffuse.blue = db;
	result.lightPos.x = 0.1f;
	result.lightPos.y = 0.2f;
	result.lightPos.z = -0.9f;
	return result;
}

// Sets the adjustment for one test and puts the neutral one back after it.
struct ScopedAdjust
{
	explicit ScopedAdjust(const MapLightingAdjust& adjust) { MapLightingSet(adjust); }
	~ScopedAdjust() { MapLightingSet(MapLightingAdjust()); }
};

}

TEST(GenOnlineMapLighting, NeutralKeepsTheMapLightsExactly)
{
	const GlobalData::TerrainLighting in[2] = { light(0.3f, 0.2f, 0.5f, 0.7f, 0.6f, 0.9f), light(0.0f, 0.0f, 0.0f, 0.1f, 0.2f, 0.3f) };
	GlobalData::TerrainLighting out[2];
	MapLightingApply(in, out, 2);
	for (Int i = 0; i < 2; ++i)
	{
		EXPECT_EQ(out[i].ambient.red, in[i].ambient.red);
		EXPECT_EQ(out[i].ambient.blue, in[i].ambient.blue);
		EXPECT_EQ(out[i].diffuse.green, in[i].diffuse.green);
		EXPECT_EQ(out[i].lightPos.z, in[i].lightPos.z);
	}
}

TEST(GenOnlineMapLighting, MapColorZeroGivesGreyOfTheSameLuminance)
{
	MapLightingAdjust adjust;
	adjust.mapColor = 0.0f;
	ScopedAdjust scoped(adjust);

	const GlobalData::TerrainLighting in = light(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
	GlobalData::TerrainLighting out;
	MapLightingApply(&in, &out, 1);
	EXPECT_FLOAT_EQ(out.diffuse.red, 0.299f);
	EXPECT_FLOAT_EQ(out.diffuse.green, 0.299f);
	EXPECT_FLOAT_EQ(out.diffuse.blue, 0.299f);
}

TEST(GenOnlineMapLighting, ShadowFillLiftsOnlyTheSunAmbient)
{
	MapLightingAdjust adjust;
	adjust.shadowFill = 1.0f;
	ScopedAdjust scoped(adjust);

	const GlobalData::TerrainLighting in[2] = { light(0.1f, 0.1f, 0.1f, 0.8f, 0.6f, 0.4f), light(0.1f, 0.1f, 0.1f, 0.8f, 0.6f, 0.4f) };
	GlobalData::TerrainLighting out[2];
	MapLightingApply(in, out, 2);
	EXPECT_FLOAT_EQ(out[0].ambient.red, 0.5f);
	EXPECT_FLOAT_EQ(out[0].ambient.green, 0.4f);
	EXPECT_FLOAT_EQ(out[0].ambient.blue, 0.3f);
	EXPECT_FLOAT_EQ(out[1].ambient.red, 0.1f);
	EXPECT_FLOAT_EQ(out[0].diffuse.red, 0.8f);
}

TEST(GenOnlineMapLighting, BrightnessScalesAmbientAndDiffuseButNotTheDirection)
{
	MapLightingAdjust adjust;
	adjust.brightness = 1.5f;
	ScopedAdjust scoped(adjust);

	const GlobalData::TerrainLighting in = light(0.2f, 0.2f, 0.2f, 0.4f, 0.6f, 0.8f);
	GlobalData::TerrainLighting out;
	MapLightingApply(&in, &out, 1);
	EXPECT_FLOAT_EQ(out.ambient.red, 0.3f);
	EXPECT_FLOAT_EQ(out.diffuse.blue, 1.2f);
	EXPECT_EQ(out.lightPos.x, in.lightPos.x);
	EXPECT_EQ(out.lightPos.z, in.lightPos.z);
}
