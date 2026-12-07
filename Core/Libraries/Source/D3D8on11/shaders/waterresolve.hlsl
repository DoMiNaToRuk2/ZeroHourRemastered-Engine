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


// D3D8on11 F8 (water, docs\plans\F8-water.md): the depths the water shader reads. At the first marked water draw of an armed
// WATER pass, the scene's depth buffer (terrain, opaque models, F5's shadows already applied) and the terrain-only copy made at
// TERRAIN's end are turned into one single-sample R32G32_FLOAT texture of view-space depth: x the scene's closest sample, y the
// terrain's closest sample. Where x < y something other than the terrain is under the water (the visibility clamp).

cbuffer WaterResolveConstants : register(b0)
{
	float4 g_proj;	// the D3D8 projection's z and w columns: _33, _34, _43, _44
	float4 g_viewport;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples, w: unused
};

Texture2DMS<float> g_sceneMS : register(t0);
Texture2DMS<float> g_terrainMS : register(t1);
Texture2D<float> g_scene : register(t2);
Texture2D<float> g_terrain : register(t3);

float4 vs_resolve(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float Linearise(float d)
{
	const float ndc = (d - g_viewport.x) * g_viewport.y;
	const float z = (g_proj.z - ndc * g_proj.w) / (ndc * g_proj.y - g_proj.x);
	return abs(z);
}

float2 ps_resolve(float4 position : SV_Position) : SV_Target
{
	const int3 p = int3(int2(position.xy), 0);
	return float2(Linearise(g_scene.Load(p)), Linearise(g_terrain.Load(p)));
}

float2 ps_resolve_ms(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	const uint samples = (uint)g_viewport.z;
	float s = g_sceneMS.Load(p, 0);
	float t = g_terrainMS.Load(p, 0);
	[unroll] for (uint i = 1; i < 8; ++i)
	{
		if (i < samples)
		{
			s = min(s, g_sceneMS.Load(p, i));
			t = min(t, g_terrainMS.Load(p, i));
		}
	}
	return float2(Linearise(s), Linearise(t));
}
