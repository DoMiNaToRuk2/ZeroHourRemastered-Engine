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

// D3D8on11 W4 (PLAN.md "Next phase", docs\DX11_DESIGN.md section 0.50): render scale. The world's 3D scene is drawn into a
// target of s x the back buffer's size (RemasterWorldSettings.renderScale); these passes move pictures between it and the
// back buffer:
//   ps_down: the scaled world into the back buffer (the scene's end, and a read of the back buffer inside the scaled world).
//     Every back-buffer pixel is the area-weighted average of the scaled pixels its footprint covers (a box filter of s x s
//     scaled pixels; at s = 2 exactly 2 x 2), averaged in linear light when the GPU resolves MSAA gamma-correctly (as
//     NVIDIA's D3D8 driver resolves the back buffer), so an edge is smoothed the way MSAA smooths it. With MSAA the scaled
//     world is resolved first (the same resolve as Present's) and the result is written into every sample of the pixel.
//     F2 (docs\DX11_DESIGN.md section 0.54): with g_size.w > 0 (RemasterWorldSettings.sharpen, the game asks for it at
//     fractional scales such as 1.5, where the box mixes neighbouring window pixels' content and the world is softer than at
//     2, G63) the averages of the pixel and its four neighbours are followed by a contrast-adaptive sharpen of that strength
//     (our own, in the encoded colour; a flat neighbourhood stays exactly flat, the gain falls where the pixel is close to
//     black or white, so edges get no halo). With g_size.w = 0 (s = 2, the twins) it is the plain box above, unchanged.
//   ps_up / ps_up_ms: the back buffer into the scaled world (WORLD's begin when the back buffer holds more than its clear
//     colour, and a D3D8 write into the back buffer inside the scaled world): every scaled pixel takes the back-buffer pixel
//     its centre lies in (nearest), with MSAA sample by sample.
// The vertex shader is the world target's full-screen triangle (worldtarget.hlsl vs_main); the viewport limits it.

cbuffer RenderScaleConstants : register(b0)
{
	float4 g_scale;	// x, y: the scaled size / the back buffer's size; z, w: their reciprocals
	float4 g_size;	// x, y: the source's size in pixels; z: 1 = average in linear light (sRGB); w: ps_down's sharpen (0 = none, F2)
};

Texture2D<float4> g_source : register(t0);	// single sample
Texture2DMS<float4> g_sourceMS : register(t1);	// ps_up_ms: the multisampled back buffer

float3 ToLinear(float3 c)
{
	const float3 lo = c / 12.92;
	const float3 hi = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
	return float3(c.r <= 0.04045 ? lo.r : hi.r, c.g <= 0.04045 ? lo.g : hi.g, c.b <= 0.04045 ? lo.b : hi.b);
}

float3 ToSrgb(float3 l)
{
	const float3 lo = l * 12.92;
	const float3 hi = 1.055 * pow(max(l, 0.0), 1.0 / 2.4) - 0.055;
	return float3(l.r <= 0.0031308 ? lo.r : hi.r, l.g <= 0.0031308 ? lo.g : hi.g, l.b <= 0.0031308 ? lo.b : hi.b);
}

// The area-weighted average of the source pixels destination pixel p covers (in linear light with srgb), not yet encoded.
float4 BoxAverage(int2 pi, bool srgb)
{
	// The destination pixel p covers [p, p + 1) x g_scale of the source: at most 3 source pixels per axis for s <= 2.
	const float2 p = (float2)pi;
	const float2 a = p * g_scale.xy;
	const float2 b = (p + 1.0) * g_scale.xy;
	const int2 i0 = (int2)floor(a);
	const int2 last = (int2)g_size.xy - 1;
	float4 sum = 0.0;
	float weights = 0.0;
	[unroll] for (int y = 0; y < 3; ++y)
	{
		const float y0 = (float)(i0.y + y);
		const float wy = max(0.0, min(y0 + 1.0, b.y) - max(y0, a.y));
		[unroll] for (int x = 0; x < 3; ++x)
		{
			const float x0 = (float)(i0.x + x);
			const float wx = max(0.0, min(x0 + 1.0, b.x) - max(x0, a.x));
			const float w = wx * wy;
			if (w > 0.0)
			{
				float4 c = g_source.Load(int3(min(i0 + int2(x, y), last), 0));
				if (srgb)
					c.rgb = ToLinear(c.rgb);
				sum += c * w;
				weights += w;
			}
		}
	}
	return weights > 0.0 ? sum / weights : float4(0.0, 0.0, 0.0, 0.0);
}

float4 BoxEncoded(int2 pi, bool srgb)
{
	float4 r = BoxAverage(pi, srgb);
	if (srgb)
		r.rgb = ToSrgb(saturate(r.rgb));
	return r;
}

float4 ps_down(float4 position : SV_Position) : SV_Target
{
	const bool srgb = g_size.z > 0.5;
	const int2 p = (int2)floor(position.xy);
	const float4 c = BoxEncoded(p, srgb);
	const float sharpen = g_size.w;
	if (!(sharpen > 0.0))
		return c;
	// F2: the four neighbours (clamped to the destination, whose size is the source's / g_scale), then the sharpen
	const int2 last = (int2)floor(g_size.xy * g_scale.zw + 0.5) - 1;
	const float3 n = BoxEncoded(int2(p.x, max(p.y - 1, 0)), srgb).rgb;
	const float3 s = BoxEncoded(int2(p.x, min(p.y + 1, last.y)), srgb).rgb;
	const float3 w = BoxEncoded(int2(max(p.x - 1, 0), p.y), srgb).rgb;
	const float3 e = BoxEncoded(int2(min(p.x + 1, last.x), p.y), srgb).rgb;
	const float3 mn = min(c.rgb, min(min(n, s), min(w, e)));
	const float3 mx = max(c.rgb, max(max(n, s), max(w, e)));
	const float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1.0e-5)));
	// Each neighbour's weight is at most 0.2 (strengths above 0.8 act as 0.8): at 0.25 the divisor below reaches 0 where amp is 1
	// (a flat neighbourhood darker than mid-grey: 0 / 0) and near it the gain explodes into black and white specks.
	const float3 wgt = -amp * (min(sharpen, 0.8) * 0.25);
	const float3 r = (c.rgb + wgt * (n + s + w + e)) / (1.0 + 4.0 * wgt);
	return float4(saturate(r), c.a);
}

float4 ps_up(float4 position : SV_Position) : SV_Target
{
	const int2 q = min((int2)floor(position.xy * g_scale.zw), (int2)g_size.xy - 1);
	return g_source.Load(int3(q, 0));
}

float4 ps_up_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	const int2 q = min((int2)floor(position.xy * g_scale.zw), (int2)g_size.xy - 1);
	return g_sourceMS.Load(q, sampleIndex);
}
