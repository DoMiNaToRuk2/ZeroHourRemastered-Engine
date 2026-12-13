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


// D3D8on11 dncore track (d3d8on11_daynight.cpp): at OPAQUE's end every pixel drawn so far becomes pixel x multiply + add (the
// light of the hour of the day and night cycle). Dual-source blending: target 0 is the lift (ONE), target 1 the multiply (SRC1_COLOR).

cbuffer DayNightConstants : register(b0)
{
	float4 g_multiply;	// rgb: the multiply
	float4 g_add;	// rgb: the lift
};

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

struct DayNightOut
{
	float4 add : SV_Target0;
	float4 keep : SV_Target1;
};

DayNightOut ps_main(float4 position : SV_Position)
{
	DayNightOut o;
	o.add = float4(g_add.rgb, 0.0);
	o.keep = float4(g_multiply.rgb, 1.0);
	return o;
}
