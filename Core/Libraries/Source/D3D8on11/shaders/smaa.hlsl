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

// D3D8on11 F1 (PLAN.md "Next phase", RemasterPostAA = SMAA): SMAA 1x, the three passes of Subpixel Morphological
// Anti-Aliasing (luma edge detection, blending-weight calculation, neighbourhood blending) with the reference's "high"
// preset. The algorithm, its constants and the area and search lookup textures (d3d8on11_smaa_tables.h) are those of the
// SMAA reference implementation, which is under the MIT licence below (THIRD_PARTY.md); this HLSL was written for the
// D3D8on11 post chain after it.
//
// SMAA reference implementation, MIT licence:
//   Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)
//   Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)
//   Copyright (C) 2013 Belen Masia (bmasia@unizar.es)
//   Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)
//   Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
//   rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
//   persons to whom the Software is furnished to do so, subject to the following conditions: The above copyright notice
//   and this permission notice shall be included in all copies or substantial portions of the Software. As clarification,
//   there is no requirement that the copyright notice and permission be included in binary distributions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
//   WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
//   COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
//   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
//
// Input: the world's 8-bit picture as Present would show it (single sample), sampled in its stored (gamma) encoding. A
// pixel without a detected edge on any of its four sides gets blending weights of 0 and is discarded by the last pass:
// it is not written, so it stays bit for bit what it was (with MSAA every one of its samples).

cbuffer PostConstants : register(b0)
{
	float4 g_rt;	// 1 / width, 1 / height, width, height (SMAA_RT_METRICS)
	float4 g_unused;
};

Texture2D<float4> g_colorTex : register(t0);
Texture2D<float4> g_edgesTex : register(t1);	// R8G8: .r = an edge on the pixel's left, .g = on its top
Texture2D<float4> g_areaTex : register(t2);	// R8G8, 160 x 560
Texture2D<float4> g_searchTex : register(t3);	// R8, 64 x 16
Texture2D<float4> g_blendTex : register(t4);	// R8G8B8A8 blending weights
SamplerState g_linear : register(s0);	// bilinear, clamp
SamplerState g_point : register(s1);	// point, clamp

struct PostVSOut
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
};

// The "high" preset
#define SMAA_THRESHOLD 0.1
#define SMAA_MAX_SEARCH_STEPS 16
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
#define SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR 2.0

// Fixed by the lookup textures
#define SMAA_AREATEX_MAX_DISTANCE 16
#define SMAA_AREATEX_MAX_DISTANCE_DIAG 20
#define SMAA_AREATEX_PIXEL_SIZE (1.0 / float2(160.0, 560.0))
#define SMAA_AREATEX_SUBTEX_SIZE (1.0 / 7.0)
#define SMAA_SEARCHTEX_SIZE float2(66.0, 33.0)
#define SMAA_SEARCHTEX_PACKED_SIZE float2(64.0, 16.0)
#define SMAA_CORNER_ROUNDING_NORM (float(SMAA_CORNER_ROUNDING) / 100.0)

#define SampleLinear(tex, coord) tex.SampleLevel(g_linear, coord, 0)
#define SampleLinearOffset(tex, coord, offset) tex.SampleLevel(g_linear, coord, 0, offset)
#define SamplePoint(tex, coord) tex.SampleLevel(g_point, coord, 0)

void Movc(bool2 cond, inout float2 variable, float2 value)
{
	[flatten] if (cond.x) variable.x = value.x;
	[flatten] if (cond.y) variable.y = value.y;
}

void Movc(bool4 cond, inout float4 variable, float4 value)
{
	Movc(cond.xy, variable.xy, value.xy);
	Movc(cond.zw, variable.zw, value.zw);
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass 1: luma edge detection

float4 ps_edges(PostVSOut i) : SV_Target
{
	const float2 uv = i.uv;
	const float4 offset0 = mad(g_rt.xyxy, float4(-1.0, 0.0, 0.0, -1.0), uv.xyxy);
	const float4 offset1 = mad(g_rt.xyxy, float4(1.0, 0.0, 0.0, 1.0), uv.xyxy);
	const float4 offset2 = mad(g_rt.xyxy, float4(-2.0, 0.0, 0.0, -2.0), uv.xyxy);
	const float3 weights = float3(0.2126, 0.7152, 0.0722);
	const float L = dot(SamplePoint(g_colorTex, uv).rgb, weights);
	const float Lleft = dot(SamplePoint(g_colorTex, offset0.xy).rgb, weights);
	const float Ltop = dot(SamplePoint(g_colorTex, offset0.zw).rgb, weights);
	float4 delta;
	delta.xy = abs(L - float2(Lleft, Ltop));
	float2 edges = step(SMAA_THRESHOLD, delta.xy);
	[branch] if (dot(edges, float2(1.0, 1.0)) == 0.0)
		return float4(0.0, 0.0, 0.0, 0.0);
	const float Lright = dot(SamplePoint(g_colorTex, offset1.xy).rgb, weights);
	const float Lbottom = dot(SamplePoint(g_colorTex, offset1.zw).rgb, weights);
	delta.zw = abs(L - float2(Lright, Lbottom));
	float2 maxDelta = max(delta.xy, delta.zw);
	const float Lleftleft = dot(SamplePoint(g_colorTex, offset2.xy).rgb, weights);
	const float Ltoptop = dot(SamplePoint(g_colorTex, offset2.zw).rgb, weights);
	delta.zw = abs(float2(Lleft, Ltop) - float2(Lleftleft, Ltoptop));
	maxDelta = max(maxDelta.xy, delta.zw);
	const float finalDelta = max(maxDelta.x, maxDelta.y);
	// Local contrast adaptation: an edge much weaker than the strongest one around it is dropped.
	edges.xy *= step(finalDelta, SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta.xy);
	return float4(edges, 0.0, 0.0);
}

// Perf P2 (docs\plans\PERF-FINDINGS.md): ps_edges, but a pixel without an edge is not written (the target was cleared
// to 0, the value ps_edges writes there), so the stencil the pass writes marks the pixels the weights pass has work for
// (ps_edges's body with its two "no edge" results turned into discards)
float4 ps_edges_masked(PostVSOut i) : SV_Target
{
	const float2 uv = i.uv;
	const float4 offset0 = mad(g_rt.xyxy, float4(-1.0, 0.0, 0.0, -1.0), uv.xyxy);
	const float4 offset1 = mad(g_rt.xyxy, float4(1.0, 0.0, 0.0, 1.0), uv.xyxy);
	const float4 offset2 = mad(g_rt.xyxy, float4(-2.0, 0.0, 0.0, -2.0), uv.xyxy);
	const float3 weights = float3(0.2126, 0.7152, 0.0722);
	const float L = dot(SamplePoint(g_colorTex, uv).rgb, weights);
	const float Lleft = dot(SamplePoint(g_colorTex, offset0.xy).rgb, weights);
	const float Ltop = dot(SamplePoint(g_colorTex, offset0.zw).rgb, weights);
	float4 delta;
	delta.xy = abs(L - float2(Lleft, Ltop));
	float2 edges = step(SMAA_THRESHOLD, delta.xy);
	if (dot(edges, float2(1.0, 1.0)) == 0.0)
		discard;
	const float Lright = dot(SamplePoint(g_colorTex, offset1.xy).rgb, weights);
	const float Lbottom = dot(SamplePoint(g_colorTex, offset1.zw).rgb, weights);
	delta.zw = abs(L - float2(Lright, Lbottom));
	float2 maxDelta = max(delta.xy, delta.zw);
	const float Lleftleft = dot(SamplePoint(g_colorTex, offset2.xy).rgb, weights);
	const float Ltoptop = dot(SamplePoint(g_colorTex, offset2.zw).rgb, weights);
	delta.zw = abs(float2(Lleft, Ltop) - float2(Lleftleft, Ltoptop));
	maxDelta = max(maxDelta.xy, delta.zw);
	const float finalDelta = max(maxDelta.x, maxDelta.y);
	edges.xy *= step(finalDelta, SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta.xy);
	if (edges.x == 0.0 && edges.y == 0.0)
		discard;
	return float4(edges, 0.0, 0.0);
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass 2: blending weights. Diagonal search

float2 DecodeDiagBilinearAccess(float2 e)
{
	e.r = e.r * abs(5.0 * e.r - 5.0 * 0.75);
	return round(e);
}

float4 DecodeDiagBilinearAccess(float4 e)
{
	e.rb = e.rb * abs(5.0 * e.rb - 5.0 * 0.75);
	return round(e);
}

float2 SearchDiag1(float2 texcoord, float2 dir, out float2 e)
{
	float4 coord = float4(texcoord, -1.0, 1.0);
	const float3 t = float3(g_rt.xy, 1.0);
	e = float2(0.0, 0.0);
	[loop] while (coord.z < float(SMAA_MAX_SEARCH_STEPS_DIAG - 1) && coord.w > 0.9)
	{
		coord.xyz = mad(t, float3(dir, 1.0), coord.xyz);
		e = SampleLinear(g_edgesTex, coord.xy).rg;
		coord.w = dot(e, float2(0.5, 0.5));
	}
	return coord.zw;
}

float2 SearchDiag2(float2 texcoord, float2 dir, out float2 e)
{
	float4 coord = float4(texcoord, -1.0, 1.0);
	coord.x += 0.25 * g_rt.x;	// the bilinear access below reads two pixels at once (the reference's optimisation)
	const float3 t = float3(g_rt.xy, 1.0);
	e = float2(0.0, 0.0);
	[loop] while (coord.z < float(SMAA_MAX_SEARCH_STEPS_DIAG - 1) && coord.w > 0.9)
	{
		coord.xyz = mad(t, float3(dir, 1.0), coord.xyz);
		e = SampleLinear(g_edgesTex, coord.xy).rg;
		e = DecodeDiagBilinearAccess(e);
		coord.w = dot(e, float2(0.5, 0.5));
	}
	return coord.zw;
}

float2 AreaDiag(float2 dist, float2 e, float offset)
{
	float2 texcoord = mad(float2(SMAA_AREATEX_MAX_DISTANCE_DIAG, SMAA_AREATEX_MAX_DISTANCE_DIAG), e, dist);
	texcoord = mad(SMAA_AREATEX_PIXEL_SIZE, texcoord, 0.5 * SMAA_AREATEX_PIXEL_SIZE);
	texcoord.x += 0.5;	// the diagonal areas are the right half of the texture
	texcoord.y += SMAA_AREATEX_SUBTEX_SIZE * offset;
	return SampleLinear(g_areaTex, texcoord).rg;
}

float2 CalculateDiagWeights(float2 texcoord, float2 e, float4 subsampleIndices)
{
	float2 weights = float2(0.0, 0.0);
	float4 d;
	float2 end;
	if (e.r > 0.0)
	{
		d.xz = SearchDiag1(texcoord, float2(-1.0, 1.0), end);
		d.x += float(end.y > 0.9);
	}
	else
	{
		d.xz = float2(0.0, 0.0);
	}
	d.yw = SearchDiag1(texcoord, float2(1.0, -1.0), end);

	[branch] if (d.x + d.y > 2.0)
	{
		const float4 coords = mad(float4(-d.x + 0.25, d.x, d.y, -d.y - 0.25), g_rt.xyxy, texcoord.xyxy);
		float4 c;
		c.xy = SampleLinearOffset(g_edgesTex, coords.xy, int2(-1, 0)).rg;
		c.zw = SampleLinearOffset(g_edgesTex, coords.zw, int2(1, 0)).rg;
		c.yxwz = DecodeDiagBilinearAccess(c.xyzw);
		float2 cc = mad(float2(2.0, 2.0), c.xz, c.yw);
		Movc(bool2(step(0.9, d.zw)), cc, float2(0.0, 0.0));
		weights += AreaDiag(d.xy, cc, subsampleIndices.z);
	}

	d.xz = SearchDiag2(texcoord, float2(-1.0, -1.0), end);
	if (SampleLinearOffset(g_edgesTex, texcoord, int2(1, 0)).r > 0.0)
	{
		d.yw = SearchDiag2(texcoord, float2(1.0, 1.0), end);
		d.y += float(end.y > 0.9);
	}
	else
	{
		d.yw = float2(0.0, 0.0);
	}

	[branch] if (d.x + d.y > 2.0)
	{
		const float4 coords = mad(float4(-d.x, -d.x, d.y, d.y), g_rt.xyxy, texcoord.xyxy);
		float4 c;
		c.x = SampleLinearOffset(g_edgesTex, coords.xy, int2(-1, 0)).g;
		c.y = SampleLinearOffset(g_edgesTex, coords.xy, int2(0, -1)).r;
		c.zw = SampleLinearOffset(g_edgesTex, coords.zw, int2(1, 0)).gr;
		float2 cc = mad(float2(2.0, 2.0), c.xz, c.yw);
		Movc(bool2(step(0.9, d.zw)), cc, float2(0.0, 0.0));
		weights += AreaDiag(d.xy, cc, subsampleIndices.w).gr;
	}
	return weights;
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass 2: horizontal and vertical search

float SearchLength(float2 e, float offset)
{
	float2 scale = SMAA_SEARCHTEX_SIZE * float2(0.5, -1.0);
	float2 bias = SMAA_SEARCHTEX_SIZE * float2(offset, 1.0);
	scale += float2(-1.0, 1.0);
	bias += float2(0.5, -0.5);
	scale *= 1.0 / SMAA_SEARCHTEX_PACKED_SIZE;
	bias *= 1.0 / SMAA_SEARCHTEX_PACKED_SIZE;
	return SampleLinear(g_searchTex, mad(scale, e, bias)).r;
}

float SearchXLeft(float2 texcoord, float end)
{
	float2 e = float2(0.0, 1.0);
	[loop] while (texcoord.x > end && e.g > 0.8281 && e.r == 0.0)
	{
		e = SampleLinear(g_edgesTex, texcoord).rg;
		texcoord = mad(-float2(2.0, 0.0), g_rt.xy, texcoord);
	}
	const float offset = mad(-(255.0 / 127.0), SearchLength(e, 0.0), 3.25);
	return mad(g_rt.x, offset, texcoord.x);
}

float SearchXRight(float2 texcoord, float end)
{
	float2 e = float2(0.0, 1.0);
	[loop] while (texcoord.x < end && e.g > 0.8281 && e.r == 0.0)
	{
		e = SampleLinear(g_edgesTex, texcoord).rg;
		texcoord = mad(float2(2.0, 0.0), g_rt.xy, texcoord);
	}
	const float offset = mad(-(255.0 / 127.0), SearchLength(e, 0.5), 3.25);
	return mad(-g_rt.x, offset, texcoord.x);
}

float SearchYUp(float2 texcoord, float end)
{
	float2 e = float2(1.0, 0.0);
	[loop] while (texcoord.y > end && e.r > 0.8281 && e.g == 0.0)
	{
		e = SampleLinear(g_edgesTex, texcoord).rg;
		texcoord = mad(-float2(0.0, 2.0), g_rt.xy, texcoord);
	}
	const float offset = mad(-(255.0 / 127.0), SearchLength(e.gr, 0.0), 3.25);
	return mad(g_rt.y, offset, texcoord.y);
}

float SearchYDown(float2 texcoord, float end)
{
	float2 e = float2(1.0, 0.0);
	[loop] while (texcoord.y < end && e.r > 0.8281 && e.g == 0.0)
	{
		e = SampleLinear(g_edgesTex, texcoord).rg;
		texcoord = mad(float2(0.0, 2.0), g_rt.xy, texcoord);
	}
	const float offset = mad(-(255.0 / 127.0), SearchLength(e.gr, 0.5), 3.25);
	return mad(-g_rt.y, offset, texcoord.y);
}

float2 Area(float2 dist, float e1, float e2, float offset)
{
	float2 texcoord = mad(float2(SMAA_AREATEX_MAX_DISTANCE, SMAA_AREATEX_MAX_DISTANCE), round(4.0 * float2(e1, e2)), dist);
	texcoord = mad(SMAA_AREATEX_PIXEL_SIZE, texcoord, 0.5 * SMAA_AREATEX_PIXEL_SIZE);
	texcoord.y = mad(SMAA_AREATEX_SUBTEX_SIZE, offset, texcoord.y);
	return SampleLinear(g_areaTex, texcoord).rg;
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass 2: corner detection

void DetectHorizontalCornerPattern(inout float2 weights, float4 texcoord, float2 d)
{
	const float2 leftRight = step(d.xy, d.yx);
	float2 rounding = (1.0 - SMAA_CORNER_ROUNDING_NORM) * leftRight;
	rounding /= leftRight.x + leftRight.y;
	float2 factor = float2(1.0, 1.0);
	factor.x -= rounding.x * SampleLinearOffset(g_edgesTex, texcoord.xy, int2(0, 1)).r;
	factor.x -= rounding.y * SampleLinearOffset(g_edgesTex, texcoord.zw, int2(1, 1)).r;
	factor.y -= rounding.x * SampleLinearOffset(g_edgesTex, texcoord.xy, int2(0, -2)).r;
	factor.y -= rounding.y * SampleLinearOffset(g_edgesTex, texcoord.zw, int2(1, -2)).r;
	weights *= saturate(factor);
}

void DetectVerticalCornerPattern(inout float2 weights, float4 texcoord, float2 d)
{
	const float2 leftRight = step(d.xy, d.yx);
	float2 rounding = (1.0 - SMAA_CORNER_ROUNDING_NORM) * leftRight;
	rounding /= leftRight.x + leftRight.y;
	float2 factor = float2(1.0, 1.0);
	factor.x -= rounding.x * SampleLinearOffset(g_edgesTex, texcoord.xy, int2(1, 0)).g;
	factor.x -= rounding.y * SampleLinearOffset(g_edgesTex, texcoord.zw, int2(1, 1)).g;
	factor.y -= rounding.x * SampleLinearOffset(g_edgesTex, texcoord.xy, int2(-2, 0)).g;
	factor.y -= rounding.y * SampleLinearOffset(g_edgesTex, texcoord.zw, int2(-2, 1)).g;
	weights *= saturate(factor);
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass 2: blending-weight calculation

float4 ps_weights(PostVSOut i) : SV_Target
{
	const float2 texcoord = i.uv;
	const float4 subsampleIndices = float4(0.0, 0.0, 0.0, 0.0);	// SMAA 1x
	const float2 pixcoord = texcoord * g_rt.zw;
	float4 offset[3];
	offset[0] = mad(g_rt.xyxy, float4(-0.25, -0.125, 1.25, -0.125), texcoord.xyxy);
	offset[1] = mad(g_rt.xyxy, float4(-0.125, -0.25, -0.125, 1.25), texcoord.xyxy);
	offset[2] = mad(g_rt.xxyy, float4(-2.0, 2.0, -2.0, 2.0) * float(SMAA_MAX_SEARCH_STEPS), float4(offset[0].xz, offset[1].yw));

	float4 weights = float4(0.0, 0.0, 0.0, 0.0);
	float2 e = SampleLinear(g_edgesTex, texcoord).rg;

	[branch] if (e.g > 0.0)	// an edge at the top
	{
		weights.rg = CalculateDiagWeights(texcoord, e, subsampleIndices);
		[branch] if (weights.r == -weights.g)	// no diagonal: the horizontal pattern
		{
			float2 d;
			float3 coords;
			coords.x = SearchXLeft(offset[0].xy, offset[2].x);
			coords.y = offset[1].y;
			d.x = coords.x;
			const float e1 = SampleLinear(g_edgesTex, coords.xy).r;
			coords.z = SearchXRight(offset[0].zw, offset[2].y);
			d.y = coords.z;
			d = abs(round(mad(g_rt.zz, d, -pixcoord.xx)));
			const float2 sqrtD = sqrt(d);
			const float e2 = SampleLinearOffset(g_edgesTex, coords.zy, int2(1, 0)).r;
			weights.rg = Area(sqrtD, e1, e2, subsampleIndices.y);
			coords.y = texcoord.y;
			DetectHorizontalCornerPattern(weights.rg, coords.xyzy, d);
		}
		else
		{
			e.r = 0.0;	// a diagonal was found: skip the vertical pattern
		}
	}

	[branch] if (e.r > 0.0)	// an edge on the left
	{
		float2 d;
		float3 coords;
		coords.y = SearchYUp(offset[1].xy, offset[2].z);
		coords.x = offset[0].x;
		d.x = coords.y;
		const float e1 = SampleLinear(g_edgesTex, coords.xy).g;
		coords.z = SearchYDown(offset[1].zw, offset[2].w);
		d.y = coords.z;
		d = abs(round(mad(g_rt.ww, d, -pixcoord.yy)));
		const float2 sqrtD = sqrt(d);
		const float e2 = SampleLinearOffset(g_edgesTex, coords.xz, int2(0, 1)).g;
		weights.ba = Area(sqrtD, e1, e2, subsampleIndices.x);
		coords.x = texcoord.x;
		DetectVerticalCornerPattern(weights.ba, coords.xyxz, d);
	}
	return weights;
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass 3: neighbourhood blending

float4 ps_blend(PostVSOut i) : SV_Target
{
	const float2 texcoord = i.uv;
	const float4 centre = g_colorTex.Load(int3(int2(i.position.xy), 0));
	const float4 offset = mad(g_rt.xyxy, float4(1.0, 0.0, 0.0, 1.0), texcoord.xyxy);
	float4 a;
	a.x = SampleLinear(g_blendTex, offset.xy).a;	// right
	a.y = SampleLinear(g_blendTex, offset.zw).g;	// bottom
	a.wz = SampleLinear(g_blendTex, texcoord).xz;	// top / left
	[branch] if (dot(a, float4(1.0, 1.0, 1.0, 1.0)) < 1e-5)
	{
		discard;	// no edge around the pixel: not written (with MSAA its samples stay as they were)
		return centre;
	}
	const bool h = max(a.x, a.z) > max(a.y, a.w);	// max(horizontal) > max(vertical)
	float4 blendingOffset = float4(0.0, a.y, 0.0, a.w);
	float2 blendingWeight = a.yw;
	Movc(bool4(h, h, h, h), blendingOffset, float4(a.x, 0.0, a.z, 0.0));
	Movc(bool2(h, h), blendingWeight, a.xz);
	blendingWeight /= dot(blendingWeight, float2(1.0, 1.0));
	const float4 blendingCoord = mad(blendingOffset, float4(g_rt.xy, -g_rt.xy), texcoord.xyxy);
	float4 color = blendingWeight.x * SampleLinear(g_colorTex, blendingCoord.xy);
	color += blendingWeight.y * SampleLinear(g_colorTex, blendingCoord.zw);
	return float4(color.rgb, centre.a);
}
