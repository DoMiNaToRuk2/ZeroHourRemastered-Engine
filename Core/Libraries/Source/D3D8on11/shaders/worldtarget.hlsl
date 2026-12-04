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

// D3D8on11 W3 (PLAN.md "Next phase"): the one conversion blit between the back buffer and the world target. The world
// (the WORLD pass) can be drawn into its own target (B8G8R8A8, or R16G16B16A16_FLOAT with RemasterHDR); this pass copies
// the back buffer into it when WORLD begins, gives the back buffer the world's 8-bit picture when the game reads the back
// buffer inside WORLD, and writes the world back through the exposure and the tonemap when WORLD ends. The source and the
// destination always have the same size and sample count; with MSAA the pass runs once per sample (SV_SampleIndex), so
// every sample is converted by itself and the MSAA resolve at Present stays what it was.

cbuffer WorldConstants : register(b0)
{
	float4 g_params;	// x: exposure, y: mode (0 copy, 1 exposure + neutral tonemap, 2 the hdr debug view), z, w: unused
};

Texture2D<float4> g_source : register(t0);	// without MSAA
Texture2DMS<float4> g_sourceMS : register(t1);	// with MSAA

// Full-screen triangle from the vertex id; no vertex buffer or input layout. The viewport limits it to a rectangle, and
// SV_Position is the destination pixel, which is also the source pixel.
float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 Convert(float4 c)
{
	if (g_params.y < 0.5)
	{
		// A copy: an 8-bit destination clamps to 0..1 and rounds exactly as the 8-bit back buffer would have stored the
		// colour, and an 8-bit value goes into a float16 target and back unchanged.
		return c;
	}
	if (g_params.y < 1.5)
	{
		// The neutral tonemap: the exposure, then the clamp the 8-bit back buffer applies. With exposure 1 this is the copy.
		return float4(saturate(c.rgb * g_params.x), saturate(c.a));
	}
	// The hdr debug view: at most 1 in every channel = grey at half its brightness; above 1 = red (just above) through
	// orange and yellow to white (8 and more), by the base-2 logarithm of the largest channel.
	const float m = max(c.r, max(c.g, c.b));
	if (!(m > 1.0))
	{
		const float y = dot(saturate(c.rgb), float3(0.299, 0.587, 0.114));
		return float4(0.5 * y, 0.5 * y, 0.5 * y, 1.0);
	}
	const float t = saturate(log2(m) / 3.0);
	return float4(1.0, saturate(2.0 * t), saturate(2.0 * t - 1.0), 1.0);
}

float4 ps_copy(float4 position : SV_Position) : SV_Target
{
	return Convert(g_source.Load(int3(int2(position.xy), 0)));
}

float4 ps_copy_ms(float4 position : SV_Position, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	return Convert(g_sourceMS.Load(int2(position.xy), sampleIndex));
}

// With MSAA, once per pixel (testing aid -remasterWorldResolve average): the plain average of the pixel's converted samples
// (each clamped as an 8-bit sample would be), written into all of its samples. The default writes each sample by itself,
// which the back buffer's gamma-correct resolve then treats as it treats an 8-bit world (section 0.39).
float4 ps_average_ms(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	const uint samples = (uint)g_params.z;
	float4 sum = saturate(Convert(g_sourceMS.Load(p, 0)));
	[unroll] for (uint i = 1; i < 8; ++i)
	{
		if (i < samples)
			sum += saturate(Convert(g_sourceMS.Load(p, i)));
	}
	return sum / (float)samples;
}

// W3c (G53, d3d8on11_world.cpp WorldMsaaBlendAfterDraw): with MSAA, after a blended D3D8 draw into the HDR world target the
// 8-bit target's rule is applied: a pixel whose samples all pass the draw (coverage, depth, stencil) gets the average of its
// samples after the draw (for a blend that is linear in the destination that is the 8-bit target's single blend from the
// pixels' average); partly covered pixels keep the hardware's per-sample blend. G64 chunk 2 (docs\DX11_DESIGN.md section
// 0.60): three more draws of the same primitives, with the draw's vertex shader, viewport and rasteriser, whose cost follows
// the draw's area:
//   1. ps_msaacover, with the draw's depth/stencil state (the draw writes neither), writes this fix-up's ID (1..255) into
//      every sample it covers of an R8_UINT target of the world's samples (cleared only when the ID wraps and at World
//      begin), so "every sample of the pixel holds the ID" is "the draw covered and passed every sample";
//   2. ps_msaaaverage, single-sample, no depth buffer, into the scratch (RGBA16F) and "valid" (R8_UINT) targets: where every
//      stamp holds the ID and the world target's samples are not all bit-identical, their plain average and the ID; else
//      discard (identical samples already are their average);
//   3. ps_msaablend, unblended into the world target with the draw's depth/stencil state and write mask: where valid holds
//      the ID, the scratch's average into the covered samples; else discard (a pixel whose centre pass 2 missed, a gap or a
//      T-junction in the mesh, stays per sample rather than taking stale scratch).
// G64 chunk 3: passes 2 and 3 accept the IDs z..w (one ID for a single fix-up); for a merged run of the Terrain pass they
// are drawn once over the run's viewport, without the draws' primitives or depth buffer.
// G64 chunk 3 (section 0.61): consecutive fix-ups of the Terrain pass are merged into a run. Pass 1 still runs once per
// draw with its own ID; one full-viewport pass 2 and pass 3 then cover the run's IDs first..last (z..w). A single fix-up is
// a run of one (z = w = x) drawn with the draw's own primitives as in chunk 2.
cbuffer MsaaStamp : register(b5)
{
	uint4 g_stamp;	// x: this draw's ID (1..255, pass 1), y: the world target's sample count, z..w: the IDs passes 2 and 3 accept
};

Texture2DMS<uint> g_stamps : register(t16);	// pass 2
Texture2DMS<float4> g_worldMS : register(t17);	// pass 2
Texture2D<float4> g_scratch : register(t18);	// pass 3
Texture2D<uint> g_valid : register(t19);	// pass 3
Texture2DMS<float> g_overlapCount : register(t20);	// testing aid -d3d11MsaaOverlap: the run's pass-1 writes per sample

uint ps_msaacover(float4 position : SV_Position) : SV_Target
{
	return g_stamp.x;
}

// x rounded to the nearest FP16 value (a tie to the larger magnitude), whatever f32tof16's own rounding: from the FP16
// value at or next to x and its neighbour away from zero, the closer one. ResolveSubresource rounds ties the same way on
// this GPU: G64 chunk 4's self-test case rt_world.blendrule.average.midpoint (2,080 averages exactly between two FP16
// values, 1,248 of them where rounding to even would differ) is bit-identical at MSAA 4 and 8.
float4 NearestHalf(float4 x)
{
	const uint4 h = f32tof16(x);
	const float4 a = f16tof32(h);
	const float4 b = f16tof32(h + 1);	// the next FP16 magnitude (same sign)
	const float4 c = f16tof32(h - 1);
	float4 r = a;
	r = abs(b - x) <= abs(r - x) ? b : r;
	r = abs(c - x) < abs(r - x) ? c : r;
	return r;
}

struct MsaaAverageOut
{
	float4 average : SV_Target0;
	uint valid : SV_Target1;
};

MsaaAverageOut ps_msaaaverage(float4 position : SV_Position)
{
	const int2 p = int2(position.xy);
	const uint n = g_stamp.y;
	// every stamp the same ID of the accepted range (the draw that covered and passed every sample of the pixel)
	const uint id = g_stamps.Load(p, 0);
	bool covered = id >= g_stamp.z && id <= g_stamp.w;
	for (uint i = 1; i < n && covered; ++i)
		covered = g_stamps.Load(p, i) == id;
	if (!covered)
		discard;
	const float4 first = g_worldMS.Load(p, 0);
	const uint4 firstBits = asuint(first);
	float4 sum = first;
	bool same = true;
	for (uint j = 1; j < n; ++j)
	{
		const float4 v = g_worldMS.Load(p, j);
		same = same && all(asuint(v) == firstBits);
		sum += v;
	}
	if (same)
		discard;
	MsaaAverageOut o;
	// Rounded to the nearest FP16 value here, as ResolveSubresource rounds: on this GPU the target's own float32 -> float16
	// conversion truncates (1 FP16 ULP below the resolve on 1,556 of 2,292 self-test pixels at MSAA 4), and so does
	// f32tof16 (the same 1,556); with NearestHalf all 2,292 are bit-identical (rt_world.blendrule.average).
	o.average = NearestHalf(sum / (float)n);
	o.valid = id;
	return o;
}

float4 ps_msaablend(float4 position : SV_Position) : SV_Target
{
	const int3 p = int3(int2(position.xy), 0);
	const uint v = g_valid.Load(p);
	if (v < g_stamp.z || v > g_stamp.w)
		discard;
	return g_scratch.Load(p);
}

// Testing aid -d3d11MsaaOverlap (G64 chunk 3): pass 1 of a merged run also adds 1/255 to an R8_UNORM target of the world's
// samples (additive blend), so a sample written by two draws of the run holds 2/255 or more.
struct MsaaCoverCountOut
{
	uint stamp : SV_Target0;
	float count : SV_Target1;
};

MsaaCoverCountOut ps_msaacover_count(float4 position : SV_Position)
{
	MsaaCoverCountOut o;
	o.stamp = g_stamp.x;
	o.count = 1.0 / 255.0;
	return o;
}

// ... and at the run's end, full viewport into a single-sample R8_UINT target: per pixel the number of samples two or more
// draws of the run wrote (0 everywhere proves the merge exact for that run: no two of its draws share a sample).
uint ps_msaaoverlap(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	uint twice = 0;
	for (uint i = 0; i < g_stamp.y; ++i)
		twice += g_overlapCount.Load(p, i) > 1.5 / 255.0 ? 1 : 0;
	return twice;
}
