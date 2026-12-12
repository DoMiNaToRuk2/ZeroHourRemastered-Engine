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


// D3D8on11 F9 (temporal anti-aliasing, docs\plans\F9-TAA.md): our own TAA, written from the published methods (Halton jitter,
// depth reprojection, neighbourhood clip in YCoCg, 5-tap Catmull-Rom history). It runs once per World pass at Translucent's
// begin, on the opaque world (terrain, models, trees, shadows, water) drawn so far; effects, the health bars, text and the UI
// are drawn after it and never enter the history.
//
//   ps_depth / ps_depth_ms: the closest device depth of each pixel (single-sample R32_FLOAT), kept for the next frame too.
//   ps_blend: the camera reprojection (from the depth and the previous frame's view-projection), the disocclusion test,
//             the clip and the blend; writes the new history (R16G16B16A16_FLOAT, in the blend space).
//   ps_write: the history back into the world's target (RGB only; alpha keeps the shore opacity), with the sharpen.
//   vs_velocity / ps_velocity (chunk 3): a moving mesh's draw again into the velocity target (depth EQUAL, so only the samples
//             the draw won): its depth (the tag) and its screen motion from the previous frame, packed.

cbuffer TaaConstants : register(b0)
{
	float4 g_reproj[4];	// rows: previous clip = (dot(r0, v), dot(r1, v), dot(r2, v), dot(r3, v)), v = current NDC (x, y, z, 1)
	float4 g_worldW;	// the homogeneous w of the current NDC's world point: dot(g_worldW, v)
	float4 g_viewport;	// the 3D view's viewport in pixels: x, y, width, height
	float4 g_jitter;	// xy: this frame's jitter in pixels; z: viewport MinZ; w: 1 / (MaxZ - MinZ)
	float4 g_projPrev;	// the previous frame's projection: _33, _34, _43, _44
	float4 g_params;	// x: the new frame's weight; y: 1 = the history is valid; z: 1 = the HDR world (blend in c / (1 + c)); w: samples
	float4 g_params2;	// x: sharpen 0..1; y: clip width (sigma); z: 0 variance clip, 1 clip off, 2 min-max (aabb) clip; w: 1 = bilinear history (testing aid)
	float4 g_size;	// width, height, 1 / width, 1 / height (the back buffer)
	float4 g_params3;	// x: the still weight (1/32); y: 1 = a still frame; z: the clip move (luma) that counts as a change; w: the largest age
	float4 g_debug;	// x: the debug view (1 velocity, 2 history age; testing aids); yz: the vertex stage's half-pixel offset in NDC (1 / D3D8 width, -1 / D3D8 height)
};

Texture2DMS<float> g_depthMS : register(t4);
Texture2D<float> g_depth1 : register(t5);
Texture2DMS<uint2> g_velocityMS : register(t6);	// chunk 3: the velocity target (depth tag, packed motion; 0 = none)
Texture2D<uint2> g_velocity1 : register(t7);
Texture2D<uint> g_motion : register(t8);	// ps_blend: the closest sample's packed motion (0 = camera motion)
Texture2DMS<float> g_reactiveMS : register(t10);	// chunk 3f: the reactive target (the WATER pass's weights; null = none)
Texture2D<float> g_reactiveIn1 : register(t11);
Texture2D<float> g_reactive : register(t12);	// ps_blend / ps_write: the pixel's largest reactive weight

Texture2D<float4> g_current : register(t0);
Texture2D<float> g_curDepth : register(t1);
Texture2D<float> g_prevDepth : register(t2);
Texture2D<float4> g_history : register(t3);

SamplerState g_linear : register(s0);

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// ---------------------------------------------------------------------------------------------------
// The closest depth, and (chunk 3) the object motion of that sample: only where the velocity target's depth tag is the final
// depth (a later static draw in front of a moving one is not drawn into the velocity target, so its pixels keep the tag of the
// moving draw behind; those use camera motion)

struct DepthOutput
{
	float depth : SV_Target0;
	uint motion : SV_Target1;
	float reactive : SV_Target2;	// chunk 3f: the largest reactive weight of the pixel's samples
};

uint MotionIfTagged(uint2 v, float d)
{
	return (v.x != 0u && abs(asfloat(v.x) - d) <= 2.0e-6) ? v.y : 0u;
}

DepthOutput ps_depth(float4 position : SV_Position)
{
	const int3 p = int3(int2(position.xy), 0);
	DepthOutput o;
	o.depth = g_depth1.Load(p);
	o.motion = MotionIfTagged(g_velocity1.Load(p), o.depth);
	o.reactive = g_reactiveIn1.Load(p);
	return o;
}

DepthOutput ps_depth_ms(float4 position : SV_Position)
{
	const int2 p = int2(position.xy);
	const uint samples = (uint)g_params.w;
	float d = g_depthMS.Load(p, 0);
	float reactive = g_reactiveMS.Load(p, 0);
	uint closest = 0u;
	[unroll] for (uint i = 1; i < 8; ++i)
	{
		if (i < samples)
		{
			const float s = g_depthMS.Load(p, i);
			if (s < d)
			{
				d = s;
				closest = i;
			}
			reactive = max(reactive, g_reactiveMS.Load(p, i));
		}
	}
	DepthOutput o;
	o.depth = d;
	o.motion = MotionIfTagged(g_velocityMS.Load(p, closest), d);
	o.reactive = reactive;
	return o;
}

// ---------------------------------------------------------------------------------------------------
// The velocity redraw (chunk 3). The position is computed exactly as the fixed-function vertex shader computes it (shaders\ff.hlsl
// vs_main: the same constant buffers, the same expression), so the depth matches the draw's bit for bit and the EQUAL test keeps
// only the samples the draw won.

cbuffer FFVSMatricesV : register(b2)
{
	row_major float4x4 g_wvp;	// world * view * projection (this frame, no jitter: the jitter is in the viewport)
	row_major float4x4 g_worldViewUnused;
	row_major float4x4 g_normalMatrixUnused;
};

cbuffer FFVSConstantsV : register(b0)
{
	row_major float4x4 g_texMatrixUnused[8];
	float4 g_rhwScaleUnused;
	float4 g_pixelOffset;	// 1 / viewport width, -1 / viewport height (D3D9 pixel centres), min z, 1 / (max z - min z)
};

cbuffer VelocityConstants : register(b4)
{
	row_major float4x4 g_prevWvp;	// the previous frame's world x view-projection of this mesh
	float4 g_motionScale;	// x: viewport width / 2, y: -viewport height / 2
	int4 g_skin;	// vs_velocity_skin: x: the previous frame's first float of this skin in the arena, y: floats per vertex,
	            	// z: this draw's base vertex - the skin's first vertex, w: the skin's vertex count
	float4 g_prevSway[24];	// vs_velocity_trees: the previous frame's sway table (Trees.vso's c8..c31; the wind uses c9..c29)
};

Buffer<float> g_arena : register(t9);	// vs_velocity_skin: the previous frame's skin positions (whole vertices, R32_FLOAT view)

struct VelocityInput
{
	float4 position : POSITION;
};

struct VelocityOutput
{
	float4 position : SV_Position;
	float4 current : TEXCOORD0;	// this frame's clip position (no half pixel, no jitter)
	float4 previous : TEXCOORD1;	// the previous frame's
};

VelocityOutput vs_velocity(VelocityInput input)
{
	VelocityOutput o;
	const float4 pos = float4(input.position.xyz, 1.0);
	o.position = mul(pos, g_wvp);
	o.current = o.position;
	o.position.xy += g_pixelOffset.xy * o.position.w;
	o.previous = mul(pos, g_prevWvp);
	return o;
}

// A skin (deformed on the CPU, drawn with an identity world): its previous position is last frame's copy of its vertices
// (SV_VertexID is the index without the draw's base vertex; g_skin.z adds it and takes the skin's first vertex away).
VelocityOutput vs_velocity_skin(VelocityInput input, uint vid : SV_VertexID)
{
	VelocityOutput o;
	const float4 pos = float4(input.position.xyz, 1.0);
	o.position = mul(pos, g_wvp);
	o.current = o.position;
	o.position.xy += g_pixelOffset.xy * o.position.w;
	const int rel = (int)vid + g_skin.z;
	float4 prev = pos;
	if (rel >= 0 && rel < g_skin.w)
	{
		const int at = g_skin.x + rel * g_skin.y;
		prev = float4(g_arena.Load(at), g_arena.Load(at + 1), g_arena.Load(at + 2), 1.0);
	}
	o.previous = mul(prev, g_prevWvp);
	return o;
}

// Trees (Trees.vso, shaders\legacy.hlsl vs_trees; the same constant buffers and the same expression for this frame's position):
// the previous position sways with the previous frame's table.
cbuffer LegacyVSConstantsV : register(b1)
{
	float4 vc[96];
};

struct TreeVelocityInput
{
	float4 v0 : V0;	// position
	float4 v1 : V1;	// x: sway type (index into c8..), y: colour scale, z: z of the base of the tree
};

VelocityOutput vs_velocity_trees(TreeVelocityInput input)
{
	VelocityOutput o;
	float4 r2 = input.v1.wwzw;
	r2 = input.v0 - r2;
	const int a0 = (int)floor(input.v1.x + 0.5);
	const float4 r0 = vc[clamp(a0 + 8, 0, 95)];
	const float4 r1 = r2.zzzw * r0 + input.v0;
	float4 pos = float4(dot(r1, vc[4]), dot(r1, vc[5]), dot(r1, vc[6]), dot(r1, vc[7]));
	o.current = pos;
	pos.xy += g_pixelOffset.xy * pos.w;
	o.position = pos;
	const float4 r0p = g_prevSway[clamp(a0, 0, 23)];
	const float4 r1p = r2.zzzw * r0p + input.v0;
	o.previous = mul(float4(r1p.xyz, 1.0), g_prevWvp);
	return o;
}

// Runs once per sample (SV_SampleIndex): with MSAA the tag must be each sample's own depth, not the pixel centre's (a sloped
// surface differs by more than the tag's tolerance across a pixel).
uint2 ps_velocity(VelocityOutput input, uint sampleIndex : SV_SampleIndex) : SV_Target
{
	if (sampleIndex > 63u)
		discard;	// never: makes the sample rate explicit
	float2 motion = float2(-4096.0, -4096.0);	// behind the previous camera: off screen (history thrown away)
	if (input.previous.w > 1e-6 && abs(input.current.w) > 1e-6)
		motion = (input.previous.xy / input.previous.w - input.current.xy / input.current.w) * g_motionScale.xy;
	// 1/32 pixel steps, +-1023 pixels, never 0 (0 = no object motion)
	const float2 m = clamp(round(motion * 32.0), -32736.0, 32736.0) + 32768.0;
	return uint2(asuint(input.position.z), (uint)m.x | ((uint)m.y << 16));
}

// Chunk 3f: a WATER pass draw again into the reactive target, with the draw's own vertex stage (no inputs, so it links with any
// of them), depth LESS_EQUAL without a write and a MAX blend: the weight of the new frame its pixels take at least.
float ps_reactive() : SV_Target
{
	return 0.5;
}

// Chunk 3g: a skin without a previous frame (just appeared, no arena copy): its pixels take the new frame only
float ps_reactive_full() : SV_Target
{
	return 1.0;
}

// ---------------------------------------------------------------------------------------------------
// The blend

float3 ToBlend(float3 c)
{
	// The HDR world blends in a reversible tone space, so one bright sample cannot dominate an edge; the 8-bit world as is.
	return g_params.z > 0.5 ? c / (1.0 + max(c, 0.0)) : c;
}

float3 FromBlend(float3 c)
{
	return g_params.z > 0.5 ? c / max(1.0 - c, 1.0 / 65504.0) : c;
}

float3 ToYCoCg(float3 c)
{
	return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0.0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25)));
}

float3 FromYCoCg(float3 c)
{
	return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

float3 LoadCurrent(int2 p)
{
	p = clamp(p, int2(0, 0), int2(g_size.xy) - 1);
	return ToBlend(g_current.Load(int3(p, 0)).rgb);
}

float LinearPrev(float d)
{
	const float ndc = (d - g_jitter.z) * g_jitter.w;
	const float den = ndc * g_projPrev.y - g_projPrev.x;
	return abs(den) > 1e-12 ? abs((g_projPrev.z - ndc * g_projPrev.w) / den) : 1e30;
}

// The history at uv with a 5-tap Catmull-Rom (four bilinear corners and the centre).
float3 SampleHistoryBilinear(float2 uv)
{
	return g_history.SampleLevel(g_linear, uv, 0).rgb;
}

float3 SampleHistory(float2 uv)
{
	const float2 pos = uv * g_size.xy;
	const float2 centre = floor(pos - 0.5) + 0.5;
	const float2 f = pos - centre;
	const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	const float2 w3 = f * f * (-0.5 + 0.5 * f);
	const float2 w12 = w1 + w2;
	const float2 t0 = (centre - 1.0) * g_size.zw;
	const float2 t3 = (centre + 2.0) * g_size.zw;
	const float2 t12 = (centre + w2 / w12) * g_size.zw;
	float3 c = 0.0;
	float wsum = 0.0;
	float w;
	w = w12.x * w0.y; c += g_history.SampleLevel(g_linear, float2(t12.x, t0.y), 0).rgb * w; wsum += w;
	w = w0.x * w12.y; c += g_history.SampleLevel(g_linear, float2(t0.x, t12.y), 0).rgb * w; wsum += w;
	w = w12.x * w12.y; c += g_history.SampleLevel(g_linear, float2(t12.x, t12.y), 0).rgb * w; wsum += w;
	w = w3.x * w12.y; c += g_history.SampleLevel(g_linear, float2(t3.x, t12.y), 0).rgb * w; wsum += w;
	w = w12.x * w3.y; c += g_history.SampleLevel(g_linear, float2(t12.x, t3.y), 0).rgb * w; wsum += w;
	return max(c / max(wsum, 1e-4), 0.0);
}

// Clips the history towards the neighbourhood's mean, onto the box mean +- extent (YCoCg).
float3 ClipToBox(float3 h, float3 mean, float3 extent)
{
	const float3 d = h - mean;
	const float3 unit = abs(d / max(extent, 1e-5));
	const float m = max(unit.x, max(unit.y, unit.z));
	return m > 1.0 ? mean + d / m : h;
}

float4 ps_blend(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	// The 3x3 neighbourhood: its colour moments and its closest depth (whose vector moves the pixel, so edges move with the
	// surface in front).
	float3 m1 = 0.0, m2 = 0.0;
	float3 lo = 1e30, hi = -1e30;
	float3 centre = 0.0;
	float closest = 2.0;
	int2 closestAt = p;
	[unroll] for (int y = -1; y <= 1; ++y)
	{
		[unroll] for (int x = -1; x <= 1; ++x)
		{
			const int2 q = p + int2(x, y);
			const float3 c = ToYCoCg(LoadCurrent(q));
			m1 += c;
			m2 += c * c;
			lo = min(lo, c);
			hi = max(hi, c);
			if (x == 0 && y == 0)
				centre = c;
			const float d = g_curDepth.Load(int3(clamp(q, int2(0, 0), int2(g_size.xy) - 1), 0));
			if (d < closest)
			{
				closest = d;
				closestAt = q;
			}
		}
	}
	const float3 mean = m1 / 9.0;
	const float3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));

	float weight = g_params.x;
	float age = 0.0;
	float3 result = centre;
	if (g_params.y > 0.5)
	{
		// Camera reprojection of the closest pixel (its jittered position back to the unjittered view)
		// (the vertex stage moves D3D8 geometry by D3D9's half pixel, (1 / width, -1 / height) in NDC: taken out here and put back
		// below, as the shadow map's apply does)
		const float2 pc = float2(closestAt) + 0.5 - g_jitter.xy;
		// Chunk 3: the closest pixel's object motion, where a moving mesh is the visible surface
		const uint packed = g_motion.Load(int3(clamp(closestAt, int2(0, 0), int2(g_size.xy) - 1), 0));
		const float2 halfPixel = g_debug.yz;	// the D3D9 half-pixel offset in NDC: half a D3D8 pixel (chunk 4: also at a render scale)
		const float4 v = float4((pc.x - g_viewport.x) / g_viewport.z * 2.0 - 1.0 - halfPixel.x, 1.0 - (pc.y - g_viewport.y) / g_viewport.w * 2.0 - halfPixel.y,
			(closest - g_jitter.z) * g_jitter.w, 1.0);
		const float4 prevClip = float4(dot(g_reproj[0], v), dot(g_reproj[1], v), dot(g_reproj[2], v), dot(g_reproj[3], v));
		const float ww = dot(g_worldW, v);
		// (v x the inverse is the world point in homogeneous form, w = ww: the previous clip's true w is prevClip.w / ww)
		const float prevW = abs(ww) > 1e-30 ? prevClip.w / ww : 0.0;
		bool valid = prevW > 1e-6;
		float2 prevPixel = 0.0;
		if (packed != 0u)
		{
			// The mesh's own motion (its previous world matrix and the previous camera). No depth test: the history there held
			// this mesh one frame ago; what it no longer matches is clipped.
			const float2 motion = (float2(packed & 0xFFFFu, packed >> 16) - 32768.0) / 32.0;
			prevPixel = position.xy + motion;
			valid = all(prevPixel >= g_viewport.xy) && all(prevPixel <= g_viewport.xy + g_viewport.zw);
		}
		else if (valid)
		{
			const float2 ndc = prevClip.xy / prevClip.w + halfPixel;
			const float2 prevAt = float2(g_viewport.x + (ndc.x + 1.0) * 0.5 * g_viewport.z, g_viewport.y + (1.0 - ndc.y) * 0.5 * g_viewport.w);
			const float2 motion = prevAt - pc;
			prevPixel = position.xy + motion;
			valid = all(prevPixel >= g_viewport.xy) && all(prevPixel <= g_viewport.xy + g_viewport.zw);
			if (valid)
			{
				// Disocclusion: the previous frame's depth around that place must hold this surface (1% plus half a unit)
				const float expected = abs((prevW - g_projPrev.w) / max(abs(g_projPrev.y), 1e-12));
				const int2 b = int2(floor(prevPixel - 0.5));
				float best = 1e30;
				[unroll] for (int j = 0; j < 4; ++j)
				{
					const int2 q = clamp(b + int2(j & 1, j >> 1), int2(0, 0), int2(g_size.xy) - 1);
					best = min(best, abs(LinearPrev(g_prevDepth.Load(int3(q, 0))) - expected));
				}
				valid = best <= expected * 0.01 + 0.5;
			}
		}
		if (valid)
		{
			const float2 uv = prevPixel * g_size.zw;
			const float3 sampled = ToYCoCg(g_params2.w > 0.5 ? SampleHistoryBilinear(uv) : SampleHistory(uv));
			float3 h = sampled;
			if (g_params2.z < 0.5)
				h = ClipToBox(h, mean, sigma * g_params2.y + 1.0 / 1024.0);
			else if (g_params2.z > 1.5)
				h = ClipToBox(h, 0.5 * (lo + hi), 0.5 * (hi - lo) + 1.0 / 1024.0);	// chunk 4 boards: the min-max box
			// The history's age (frames since it was last thrown away, in its alpha): the first frames after a reset are averaged
			// equally (1/2, 1/3, ...) down to the stability's weight; in a still frame (the game paused, the camera still) down to
			// the still weight, unless the clip had to move the history (something changed there).
			const float prevAge = g_history.Load(int3(clamp(int2(prevPixel), int2(0, 0), int2(g_size.xy) - 1), 0)).a;
			const bool clipMoved = abs(h.x - sampled.x) > g_params3.z;
			const float floorWeight = (g_params3.y > 0.5 && !clipMoved) ? g_params3.x : weight;
			weight = max(floorWeight, 1.0 / (prevAge + 2.0));
			// Chunk 3f: reactive pixels (water: it animates in place with no motion of its own) take at least their weight of the
			// new frame, paused or not
			weight = max(weight, g_reactive.Load(int3(p, 0)));
			age = min(prevAge + 1.0, g_params3.w);
			result = lerp(h, centre, weight);
		}
	}
	return float4(max(FromYCoCg(result), 0.0), age);
}

// ---------------------------------------------------------------------------------------------------
// The write-back (RGB only, the blend state's write mask keeps alpha)

float4 ps_write(float4 position : SV_Position) : SV_Target
{
	const int2 p = int2(position.xy);
	const int2 hi = int2(g_size.xy) - 1;
	const float3 c = g_history.Load(int3(p, 0)).rgb;
	float3 r = c;
	if (g_params2.x > 0.0)
	{
		const float3 n = g_history.Load(int3(clamp(p + int2(0, -1), int2(0, 0), hi), 0)).rgb;
		const float3 s = g_history.Load(int3(clamp(p + int2(0, 1), int2(0, 0), hi), 0)).rgb;
		const float3 w = g_history.Load(int3(clamp(p + int2(-1, 0), int2(0, 0), hi), 0)).rgb;
		const float3 e = g_history.Load(int3(clamp(p + int2(1, 0), int2(0, 0), hi), 0)).rgb;
		const float3 lo = min(c, min(min(n, s), min(w, e)));
		const float3 up = max(c, max(max(n, s), max(w, e)));
		// A plain unsharp mask of the cross, scaled by the sharpen amount and clamped to the cross's range (no ringing)
		r = clamp(c + (4.0 * c - n - s - w - e) * (0.25 * g_params2.x), lo, up);
	}
	if (g_debug.x > 0.5 && g_debug.x < 1.5)
	{
		// Velocity: object motion as colour (8 px = full), camera-only pixels as the world dimmed
		const uint packed = g_motion.Load(int3(p, 0));
		if (packed != 0u)
		{
			const float2 m = (float2(packed & 0xFFFFu, packed >> 16) - 32768.0) / 32.0;
			r = float3(0.5 + 0.5 * clamp(m.x / 8.0, -1.0, 1.0), 0.5 + 0.5 * clamp(m.y / 8.0, -1.0, 1.0), 0.9);
		}
		else
			r = c * 0.25;
	}
	else if (g_debug.x > 2.5)
	{
		// Chunk 3f: the reactive mask as blue (full = the new frame only), the world dimmed elsewhere
		const float reactive = g_reactive.Load(int3(p, 0));
		r = reactive > 0.0 ? float3(0.1, 0.2 + 0.3 * reactive, 0.4 + 0.6 * reactive) : c * 0.25;
	}
	else if (g_debug.x > 1.5)
	{
		// The history's age: grey (white = 32 frames), red where it was thrown away this frame
		const float age = g_history.Load(int3(p, 0)).a;
		r = age < 0.5 ? float3(0.9, 0.1, 0.1) : (age / g_params3.w).xxx * 0.9;
	}
	return float4(FromBlend(r), 0.0);
}
