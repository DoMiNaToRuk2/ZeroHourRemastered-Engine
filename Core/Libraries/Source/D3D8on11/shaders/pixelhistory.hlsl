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

// D3D8on11 testing aid -d3d11PixelHistory x,y (G53, d3d8on11_pixelhistory.cpp): copies every sample of one pixel of the
// current colour target (the back buffer or the world target) into one column of a small R32G32B32A32_FLOAT texture, one
// row per sample. The vertex shader is worldtarget.hlsl's full-screen triangle; the viewport is the column.

cbuffer ProbeConstants : register(b0)
{
	int4 g_probe;	// x, y: the pixel; z: the source's sample count (1 = not multisampled)
};

Texture2D<float4> g_source : register(t0);
Texture2DMS<float4> g_sourceMS : register(t1);

float4 ps_probe(float4 position : SV_Position) : SV_Target
{
	return (int)position.y == 0 ? g_source.Load(int3(g_probe.xy, 0)) : float4(0.0, 0.0, 0.0, 0.0);
}

float4 ps_probe_ms(float4 position : SV_Position) : SV_Target
{
	const int s = (int)position.y;
	return s < g_probe.z ? g_sourceMS.Load(g_probe.xy, s) : float4(0.0, 0.0, 0.0, 0.0);
}
