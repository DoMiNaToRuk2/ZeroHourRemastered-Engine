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

// D3D8on11 F3 chunk 2 (docs\DX11_DESIGN.md sections 0.64 and 0.65): the HDR world target's write-back through a tone curve,
// and the scaled HDR world's downsample. Our own code; the filmic variant uses the published ACES fit of K. Narkowicz (2015,
// five constants).
//   ps_tonemap / ps_tonemap_ms: the world (single sample: the 1x intermediate of a scaled world; multisampled: the world
//     target itself, sample by sample, so Present's resolve is unchanged) through the exposure and the curve into the 8-bit
//     back buffer. Variants (g_hdr0.y): 1 the plain clamp, 2 ACES (classic-anchored shoulder), 3 the filmic ACES fit, 4 the
//     shoulder on the largest channel (hue kept), 5 the hdr debug view (worldtarget.hlsl's range colours). The curve's
//     result is blended with the plain clamp by the strength: clamp + s x (curve - clamp), so where the curve is the identity
//     the result is the clamp bit for bit.
//   ps_resolve_ms: the scaled multisampled HDR world, one pixel's samples averaged (in linear light when the MSAA resolve is
//     gamma-correct, as Present's and W4's are) and encoded again, unclamped, into a single-sample float target.
//   ps_down: W4's area-weighted box of the scaled world (renderscale.hlsl) without the clamp, and F2's sharpen limited to
//     the neighbourhood's minimum and maximum, so it never rings above 1 (values above 1 are not sharpened at all).
// F3 chunk 3 (docs\DX11_DESIGN.md section 0.66), the bloom. Our own code after the method J. Jimenez published (SIGGRAPH 2014,
// "Next Generation Post Processing in Call of Duty: Advanced Warfare": a 13-tap downsample, a Karis-weighted first
// downsample, a 3 x 3 tent upsample); no third-party source was copied.
//   ps_bloom_prefilter / _ms: one texel of the half-size R11G11B10_FLOAT level 0 from its 2 x 2 pixels (multisampled: one sample of
//     each, a different one per pixel, F3 chunk 5; the multisampled target itself, no full-size resolve): exposure applied, a soft threshold on the largest channel
//     (Bright), each sample weighted 1 / (1 + luma) (Karis) so a single bright sample cannot dominate its texel (no 60 Hz
//     flicker from sparks).
//   ps_bloom_down: the next level, the 13 bilinear taps (the inner 2 x 2 box 0.5, the four overlapping corner boxes 0.125 each).
//   ps_bloom_up: the 3 x 3 tent of the level below, added (blend ONE + ONE) into this level, so level 0 ends as the sum of
//     every level, each blurred up.
//   ps_bloom_tonemap / _ms: the write-back of ps_tonemap / _ms with the bloom (level 0, bilinear at the pixel's centre, the
//     same for every sample of a pixel) added before the curve: Curve(exposure x hdr + bloom x strength / levels). With the
//     debug views it shows the bloom (or the prefilter) instead.
// F3 chunk 4 (docs\DX11_DESIGN.md section 0.67): ps_bloom_up weights the coarser level by the scatter (g_hdr0.x; 1 = chunk 3), and
// the filmic fit can take a raised linear term (a toe, g_size.x; 0 = the fit's own) with its exposure solved again on the CPU.
// The vertex shader is the world target's full-screen triangle (worldtarget.hlsl vs_main); the viewport limits it.

cbuffer HdrConstants : register(b0)
{
	float4 g_hdr0;	// x: exposure, y: variant, z: strength (0..1), w: knee K
	float4 g_hdr1;	// x: white point W, y: the filmic fit's exposure (mid-grey kept), z, w: unused
	float4 g_scale;	// ps_down: x, y: the scaled size / the destination's; z, w: their reciprocals
	float4 g_size;	// ps_down: x, y: the source's size; z: 1 = average in linear light (sRGB); w: the sharpen (0 = none)
	              	// write-backs (F3 chunk 4): x: the filmic fit's linear term with a toe (0 = the fit's own)
	              	// write-backs (look track, version 21): y: the colour grade's strength (0 = none, the picture of version 20)
};

Texture2D<float4> g_source : register(t0);	// single sample
Texture2DMS<float4> g_sourceMS : register(t1);	// multisampled
Texture2D<float4> g_bloom : register(t2);	// F3 chunk 3: the bloom (level 0) for the write-back
SamplerState g_linear : register(s0);	// F3 chunk 3: bilinear, clamped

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

// The classic-anchored shoulder: x itself up to the knee K; above it the extended Reinhard curve g(u) = u (1 + u / uw^2) / (1 + u)
// in units of the headroom 1 - K (u = (x - K) / (1 - K), uw = (W - K) / (1 - K)), so the slope is 1 at K (C1 with the
// identity), the shoulder spreads over [K, W] and reaches 1 exactly at W; W and above give 1.
float Shoulder(float x, float k, float w)
{
	if (!(x > k))
		return x;
	if (x >= w)
		return 1.0;
	const float h = 1.0 - k;
	const float u = (x - k) / h;
	const float uw = (w - k) / h;
	return k + h * min(u * (1.0 + u / (uw * uw)) / (1.0 + u), 1.0);
}

float3 AcesFit(float3 x)
{
	return saturate(x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14));
}

// F3 chunk 4: the fit with its linear term b raised (a toe: shadows keep more of their level)
float3 AcesFitToe(float3 x, float b)
{
	return saturate(x * (2.51 * x + b) / (x * (2.43 * x + 0.59) + 0.14));
}

float4 CurveOf(float3 x, float a);

// Look track (version 21): the stronger colour grade on top of the curve, in the encoded (display) colour 0..1, strength s 0..1.
// Our own grade: (1) contrast, an S-curve about mid-grey that keeps 0 and 1 fixed and stays monotonic (slope 1 - k at the ends,
// k at most 0.55); (2) darker shadows, the darkest tones pulled down by up to 22 %, nothing above about 0.45 luminance; (3) warmth,
// red up and blue down, weighted towards the mid-tones and highlights so the shadows stay neutral to slightly cool; (4) a little
// more saturation. At s = 0 the result is the input bit for bit (the caller skips it).
float3 Grade(float3 c, float s)
{
	c = saturate(c);
	const float k = 0.55 * s;
	c = c + k * c * (1.0 - c) * (2.0 * c - 1.0);
	const float y0 = dot(c, float3(0.2126, 0.7152, 0.0722));
	const float dark = saturate(1.0 - y0 / 0.45);
	c *= 1.0 - 0.22 * s * dark * dark;
	const float y1 = dot(c, float3(0.2126, 0.7152, 0.0722));
	const float warmW = smoothstep(0.1, 0.7, y1);
	c *= float3(1.0 + 0.07 * s * warmW, 1.0 + 0.015 * s * warmW, 1.0 - 0.09 * s * warmW + 0.02 * s * dark);
	const float y2 = dot(c, float3(0.2126, 0.7152, 0.0722));
	c = y2 + (c - y2) * (1.0 + 0.18 * s);
	return saturate(c);
}

float4 Curve(float4 c)
{
	const float variant = g_hdr0.y;
	if (variant > 4.5)
	{
		// the hdr debug view (worldtarget.hlsl Convert, mode 2): at most 1 in every channel = grey at half its brightness;
		// above 1 = red (just above) through orange and yellow to white (8 and more)
		const float m = max(c.r, max(c.g, c.b));
		if (!(m > 1.0))
		{
			const float y = dot(saturate(c.rgb), float3(0.299, 0.587, 0.114));
			return float4(0.5 * y, 0.5 * y, 0.5 * y, 1.0);
		}
		const float t = saturate(log2(m) / 3.0);
		return float4(1.0, saturate(2.0 * t), saturate(2.0 * t - 1.0), 1.0);
	}
	return CurveOf(c.rgb * g_hdr0.x, c.a);
}

// The curve of x (the exposed colour; F3 chunk 3: with the bloom added), blended with the plain clamp by the strength
float4 CurveOf(float3 x, float a)
{
	const float variant = g_hdr0.y;
	const float3 clamped = saturate(x);
	float3 curve = clamped;
	const float k = g_hdr0.w, w = g_hdr1.x;
	if (variant > 3.5)
	{
		// the shoulder on the largest channel, the channels' ratios kept
		const float m = max(x.r, max(x.g, x.b));
		curve = m > k ? x * (Shoulder(m, k, w) / m) : x;
	}
	else if (variant > 2.5)
	{
		if (g_size.x > 0.0)
			curve = ToSrgb(AcesFitToe(ToLinear(max(x, 0.0)) * g_hdr1.y, g_size.x));	// F3 chunk 4: with a toe
		else
			curve = ToSrgb(AcesFit(ToLinear(max(x, 0.0)) * g_hdr1.y));
	}
	else if (variant > 1.5)
	{
		curve = float3(Shoulder(x.r, k, w), Shoulder(x.g, k, w), Shoulder(x.b, k, w));
	}
	const float3 r = clamped + g_hdr0.z * (curve - clamped);
	return float4(g_size.y > 0.0 ? Grade(r, g_size.y) : r, saturate(a));
}

float4 ps_tonemap(float4 position : SV_Position) : SV_Target
{
	return Curve(g_source.Load(int3(int2(position.xy), 0)));
}

float4 ps_tonemap_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	return Curve(g_sourceMS.Load(int2(position.xy), sampleIndex));
}

float4 ps_resolve_ms(float4 position : SV_Position) : SV_Target
{
	uint w, h, n;
	g_sourceMS.GetDimensions(w, h, n);
	const bool srgb = g_size.z > 0.5;
	const int2 p = int2(position.xy);
	float4 sum = 0.0;
	for (uint i = 0; i < n; ++i)
	{
		float4 c = g_sourceMS.Load(p, i);
		if (srgb)
			c.rgb = ToLinear(max(c.rgb, 0.0));
		sum += c;
	}
	float4 r = sum / (float)n;
	if (srgb)
		r.rgb = ToSrgb(r.rgb);
	return r;
}

// renderscale.hlsl BoxAverage: the area-weighted average of the source pixels destination pixel p covers
float4 BoxAverage(int2 pi, bool srgb)
{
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
			const float wgt = wx * wy;
			if (wgt > 0.0)
			{
				float4 c = g_source.Load(int3(min(i0 + int2(x, y), last), 0));
				if (srgb)
					c.rgb = ToLinear(max(c.rgb, 0.0));
				sum += c * wgt;
				weights += wgt;
			}
		}
	}
	return weights > 0.0 ? sum / weights : float4(0.0, 0.0, 0.0, 0.0);
}

float4 BoxEncoded(int2 pi, bool srgb)
{
	float4 r = BoxAverage(pi, srgb);
	if (srgb)
		r.rgb = ToSrgb(r.rgb);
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
	const int2 last = (int2)floor(g_size.xy * g_scale.zw + 0.5) - 1;
	const float3 n = BoxEncoded(int2(p.x, max(p.y - 1, 0)), srgb).rgb;
	const float3 s = BoxEncoded(int2(p.x, min(p.y + 1, last.y)), srgb).rgb;
	const float3 w = BoxEncoded(int2(max(p.x - 1, 0), p.y), srgb).rgb;
	const float3 e = BoxEncoded(int2(min(p.x + 1, last.x), p.y), srgb).rgb;
	const float3 mn = min(c.rgb, min(min(n, s), min(w, e)));
	const float3 mx = max(c.rgb, max(max(n, s), max(w, e)));
	// renderscale.hlsl's gain (0 where the neighbourhood reaches 1 or above), then limited to the neighbourhood's range
	const float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1.0e-5)));
	const float3 wgt = -amp * (min(sharpen, 0.8) * 0.25);
	const float3 r = (c.rgb + wgt * (n + s + w + e)) / (1.0 + 4.0 * wgt);
	return float4(clamp(r, mn, mx), c.a);
}

// ---------------------------------------------------------------------------------------------------
// F3 chunk 3: the bloom. Constants per pass:
//   prefilter: g_hdr0.x exposure, y threshold T, z the soft start's width (knee x T); g_size.xy the world's size
//   down / up: g_scale.xy the texel size of the source level
//   tonemap: g_hdr0 / g_hdr1.xy as ps_tonemap; g_hdr1.z the bloom's scale (strength / levels; 1 for the source view), w the
//     view (0 the picture, 1 the bloom, 2 the prefilter); g_scale.xy 1 / (2 x level 0's size) (a pixel's centre in level 0)

// The part of an exposed colour above the threshold: on the largest channel m, nothing up to T, a quadratic start over the
// soft width k above T (C1), then m - T - k / 2; the colour scaled by it over m, so the bloom keeps the colour's hue.
float3 Bright(float3 c)
{
	const float3 x = min(max(c * g_hdr0.x, 0.0), 256.0);	// 256: no infinity from an overflowed sample
	const float m = max(x.r, max(x.g, x.b));
	const float t = m - g_hdr0.y;
	const float k = g_hdr0.z;
	float part = 0.0;
	if (t > 0.0)
		part = t < k ? t * t / (2.0 * k) : t - 0.5 * k;
	return x * (part / max(m, 1.0e-4));
}

float Luma(float3 c)
{
	return dot(c, float3(0.299, 0.587, 0.114));
}

float4 ps_bloom_prefilter(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy) * 2;
	const int2 last = int2(g_size.xy) - 1;
	float3 sum = 0.0;
	float weights = 0.0;
	[unroll] for (int i = 0; i < 4; ++i)
	{
		const float3 b = Bright(g_source.Load(int3(min(p + int2(i & 1, i >> 1), last), 0)).rgb);
		const float w = 1.0 / (1.0 + Luma(b));
		sum += b * w;
		weights += w;
	}
	return float4(sum / weights, 1.0);
}

// F3 chunk 5 (section 0.68, the cost trim): one sample per pixel instead of every sample, a different one in each of the
// 2 x 2 pixels (sample i x n / 4 of pixel i: at MSAA 4 the four sample positions once each, at MSAA 8 every second one), so the
// texel still sees the pixels' spread of sample positions while reading a quarter (MSAA 4) or an eighth (MSAA 8) of the samples.
// The bloom is a wide blur of this level, so the picture changes by a level or two at most (measured in section 0.68).
float4 ps_bloom_prefilter_ms(float4 position : SV_Position) : SV_Target
{
	uint w, h, n;
	g_sourceMS.GetDimensions(w, h, n);
	const int2 p = int2(position.xy) * 2;
	const int2 last = int2(w, h) - 1;
	float3 sum = 0.0;
	float weights = 0.0;
	[unroll] for (int i = 0; i < 4; ++i)
	{
		const int2 q = min(p + int2(i & 1, i >> 1), last);
		const float3 b = Bright(g_sourceMS.Load(q, ((uint)i * n) / 4u).rgb);
		const float wt = 1.0 / (1.0 + Luma(b));
		sum += b * wt;
		weights += wt;
	}
	return float4(sum / weights, 1.0);
}

float3 Tap(float2 uv)
{
	return g_source.SampleLevel(g_linear, uv, 0.0).rgb;
}

float4 ps_bloom_down(float4 position : SV_Position) : SV_Target
{
	// this texel's centre is the corner of 2 x 2 source texels: uv = 2 x position x the source's texel size
	const float2 t = g_scale.xy;
	const float2 uv = position.xy * 2.0 * t;
	const float3 a = Tap(uv + t * float2(-2.0, -2.0)), b = Tap(uv + t * float2(0.0, -2.0)), c = Tap(uv + t * float2(2.0, -2.0));
	const float3 d = Tap(uv + t * float2(-1.0, -1.0)), e = Tap(uv + t * float2(1.0, -1.0));
	const float3 f = Tap(uv + t * float2(-2.0, 0.0)), g = Tap(uv), hh = Tap(uv + t * float2(2.0, 0.0));
	const float3 i = Tap(uv + t * float2(-1.0, 1.0)), j = Tap(uv + t * float2(1.0, 1.0));
	const float3 k = Tap(uv + t * float2(-2.0, 2.0)), l = Tap(uv + t * float2(0.0, 2.0)), m = Tap(uv + t * float2(2.0, 2.0));
	const float3 r = (d + e + i + j) * (0.5 / 4.0) + ((a + b + f + g) + (b + c + g + hh) + (f + g + k + l) + (g + hh + l + m)) * (0.125 / 4.0);
	return float4(r, 1.0);
}

float4 ps_bloom_up(float4 position : SV_Position) : SV_Target
{
	// this texel's centre in the level below: uv = position / 2 x that level's texel size
	const float2 t = g_scale.xy;
	const float2 uv = position.xy * 0.5 * t;
	float3 r = Tap(uv) * 4.0;
	r += (Tap(uv + float2(t.x, 0.0)) + Tap(uv - float2(t.x, 0.0)) + Tap(uv + float2(0.0, t.y)) + Tap(uv - float2(0.0, t.y))) * 2.0;
	r += Tap(uv + t) + Tap(uv - t) + Tap(uv + float2(t.x, -t.y)) + Tap(uv + float2(-t.x, t.y));
	return float4(r * (1.0 / 16.0) * g_hdr0.x, 1.0);	// F3 chunk 4: g_hdr0.x the scatter (1 = chunk 3's sum)
}

float4 BloomOut(float4 c, float2 position)
{
	const float3 b = g_bloom.SampleLevel(g_linear, position * g_scale.xy, 0.0).rgb * g_hdr1.z;
	if (g_hdr1.w > 0.5)
		return float4(saturate(b), 1.0);	// the debug views: the bloom (or the prefilter) alone
	return CurveOf(c.rgb * g_hdr0.x + b, c.a);
}

float4 ps_bloom_tonemap(float4 position : SV_Position) : SV_Target
{
	return BloomOut(g_source.Load(int3(int2(position.xy), 0)), position.xy);
}

float4 ps_bloom_tonemap_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	return BloomOut(g_sourceMS.Load(int2(position.xy), sampleIndex), position.xy);
}
