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

// D3D8on11 F1 (PLAN.md "Next phase", RemasterPostAA = FXAA): the post chain's full-screen vertex shader and our own
// fast approximate anti-aliasing filter. The filter follows the published technique (Lottes, "FXAA", NVIDIA 2009/2011:
// local luma contrast, the edge's orientation, a search along the edge, a blend across it, plus a sub-pixel term); it is
// written for this project and contains no NVIDIA code (THIRD_PARTY.md).
//
// Input: the world's 8-bit picture as Present would show it (single sample; with MSAA the resolved back buffer), sampled
// in its stored (gamma) encoding. Output: the anti-aliased pixels, written over the back buffer before the UI is drawn. A
// pixel whose neighbourhood has too little contrast, or that has nothing to blend, is discarded: it is not written at all,
// so it stays bit for bit what it was (with MSAA every one of its samples).

cbuffer PostConstants : register(b0)
{
	float4 g_rt;	// 1 / width, 1 / height, width, height (the back buffer)
	float4 g_fxaa;	// x: edge threshold (relative), y: edge threshold minimum (absolute), z: sub-pixel amount, w: unused
};

Texture2D<float4> g_color : register(t0);
SamplerState g_linear : register(s0);	// bilinear, clamp
SamplerState g_point : register(s1);	// point, clamp

struct PostVSOut
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
};

// Full-screen triangle from the vertex id (no vertex buffer, no input layout); uv (0, 0) is the top-left corner.
PostVSOut vs_main(uint id : SV_VertexID)
{
	PostVSOut o;
	const float2 t = float2((id << 1) & 2, id & 2);
	o.position = float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
	o.uv = t;
	return o;
}

float Luma(float4 c)
{
	return dot(c.rgb, float3(0.299, 0.587, 0.114));
}

float LumaAt(float2 uv)
{
	return Luma(g_color.SampleLevel(g_linear, uv, 0));
}

// Steps (in pixels) of the search along the edge: fine near the pixel, coarser further away (12 steps, about 26 pixels).
static const float kSearchSteps[12] = { 1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 };

float4 ps_fxaa(PostVSOut i) : SV_Target
{
	const float2 uv = i.uv;
	const float4 centre = g_color.Load(int3(int2(i.position.xy), 0));
	const float lM = Luma(centre);
	const float lN = Luma(g_color.SampleLevel(g_point, uv, 0, int2(0, -1)));
	const float lS = Luma(g_color.SampleLevel(g_point, uv, 0, int2(0, 1)));
	const float lW = Luma(g_color.SampleLevel(g_point, uv, 0, int2(-1, 0)));
	const float lE = Luma(g_color.SampleLevel(g_point, uv, 0, int2(1, 0)));
	const float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
	const float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
	const float range = lMax - lMin;
	[branch] if (range < max(g_fxaa.y, lMax * g_fxaa.x))
	{
		discard;	// no edge: the pixel is not written (with MSAA its samples stay as they were)
		return centre;
	}

	const float lNW = Luma(g_color.SampleLevel(g_point, uv, 0, int2(-1, -1)));
	const float lNE = Luma(g_color.SampleLevel(g_point, uv, 0, int2(1, -1)));
	const float lSW = Luma(g_color.SampleLevel(g_point, uv, 0, int2(-1, 1)));
	const float lSE = Luma(g_color.SampleLevel(g_point, uv, 0, int2(1, 1)));

	// The edge's orientation: a horizontal edge (running left to right) changes the luma from top to bottom.
	const float edgeH = 2.0 * abs(lN + lS - 2.0 * lM) + abs(lNE + lSE - 2.0 * lE) + abs(lNW + lSW - 2.0 * lW);
	const float edgeV = 2.0 * abs(lW + lE - 2.0 * lM) + abs(lNW + lNE - 2.0 * lN) + abs(lSW + lSE - 2.0 * lS);
	const bool horizontal = edgeH >= edgeV;

	// Which side of the pixel the edge lies on: the neighbour across it with the larger step in luma.
	const float lNeg = horizontal ? lN : lW;
	const float lPos = horizontal ? lS : lE;
	const float gradNeg = abs(lNeg - lM);
	const float gradPos = abs(lPos - lM);
	const bool negSide = gradNeg >= gradPos;
	const float across = (horizontal ? g_rt.y : g_rt.x) * (negSide ? -1.0 : 1.0);
	const float lLocal = 0.5 * (lM + (negSide ? lNeg : lPos));
	const float gradScaled = 0.25 * max(gradNeg, gradPos);

	// Search along the edge, on the line between the pixel and that neighbour, until the luma there leaves the edge's.
	float2 uvEdge = uv;
	if (horizontal)
		uvEdge.y += 0.5 * across;
	else
		uvEdge.x += 0.5 * across;
	const float2 along = horizontal ? float2(g_rt.x, 0.0) : float2(0.0, g_rt.y);
	float2 uv1 = uvEdge - along * kSearchSteps[0];
	float2 uv2 = uvEdge + along * kSearchSteps[0];
	float d1 = LumaAt(uv1) - lLocal;
	float d2 = LumaAt(uv2) - lLocal;
	bool end1 = abs(d1) >= gradScaled;
	bool end2 = abs(d2) >= gradScaled;
	[loop] for (int s = 1; s < 12; ++s)
	{
		if (end1 && end2)
			break;
		if (!end1)
		{
			uv1 -= along * kSearchSteps[s];
			d1 = LumaAt(uv1) - lLocal;
			end1 = abs(d1) >= gradScaled;
		}
		if (!end2)
		{
			uv2 += along * kSearchSteps[s];
			d2 = LumaAt(uv2) - lLocal;
			end2 = abs(d2) >= gradScaled;
		}
	}
	const float dist1 = horizontal ? (uv.x - uv1.x) : (uv.y - uv1.y);
	const float dist2 = horizontal ? (uv2.x - uv.x) : (uv2.y - uv.y);
	const bool nearer1 = dist1 < dist2;
	const float distNear = min(dist1, dist2);
	const float edgeLength = dist1 + dist2;
	// Blend only when the nearer end of the edge turns the way the pixel does (else the pixel is on the edge's flat side).
	const bool centreBelow = lM < lLocal;
	const bool goodEnd = ((nearer1 ? d1 : d2) < 0.0) != centreBelow;
	const float edgeOffset = goodEnd ? (0.5 - distNear / edgeLength) : 0.0;

	// Sub-pixel aliasing (a pixel much brighter or darker than its 3 x 3 neighbourhood), kept moderate (g_fxaa.z).
	const float lAverage = (2.0 * (lN + lS + lW + lE) + (lNW + lNE + lSW + lSE)) / 12.0;
	float sub = saturate(abs(lAverage - lM) / range);
	sub = (-2.0 * sub + 3.0) * sub * sub;
	const float subOffset = sub * sub * g_fxaa.z;

	const float offset = max(edgeOffset, subOffset);
	[branch] if (!(offset > 0.0))
	{
		discard;	// nothing to blend: not written either
		return centre;
	}
	float2 uvFinal = uv;
	if (horizontal)
		uvFinal.y += offset * across;
	else
		uvFinal.x += offset * across;
	const float4 c = g_color.SampleLevel(g_linear, uvFinal, 0);
	return float4(c.rgb, centre.a);
}
