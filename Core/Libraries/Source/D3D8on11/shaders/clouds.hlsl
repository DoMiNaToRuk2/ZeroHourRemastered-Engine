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


// D3D8on11 cloudcore track (d3d8on11_clouds.cpp, d3d8on11_cloudsetup.h): volumetric clouds over the complete 3D scene.
//
// One rectangle per cloud (six vertices from SV_VertexID, the rectangle ready in clip space from the CPU), back to front. Each
// pixel follows its view ray through the cloud's box up to the solid scene (the scene's depth), in g_right.w steps (jittered by
// a fixed per-pixel pattern), and adds up a soft density: the cloud's shape (fog layer, mushroom, puff) made billowy by our own
// noise ZHR_CloudNoise. Each step is lit by the sun through the cloud (g_up.w steps towards the sun: self-shadowing), by the sky
// and the ground, and by an optional light inside (a fireball). The result is blended over the scene premultiplied; the second
// output darkens the ground the ray hit where the cloud stands between it and the sun (dual-source blending).

#define CLOUD_MAX 128
#define GROUND_N 6
#define GROUND_VEC 9

cbuffer CloudConstants : register(b0)
{
	float4 g_lin;	// the projection's _33, _34, _43, _44
	float4 g_depthMap;	// x: viewport MinZ, y: 1 / (MaxZ - MinZ), z: samples
	float4 g_k;	// pixel to view slope: x / d = px * k.x + k.y, y / d = py * k.z + k.w
	float4 g_camPos;	// xyz: the camera in the world, w: the clock in seconds
	float4 g_right;	// xyz: the camera's right (world), w: march steps
	float4 g_up;	// xyz: the camera's up, w: light steps
	float4 g_fwd;	// xyz: one unit of view depth along the view (world), w: 1 / noise size
	float4 g_sun;	// xyz: towards the sun (unit)
	float4 g_sunColor;
	float4 g_sky;
	float4 g_ground;
	float4 g_rect[CLOUD_MAX];	// clip space x0, y0, x1, y1
	float4 g_c0[CLOUD_MAX];	// position, radius
	float4 g_c1[CLOUD_MAX];	// height, shape, extinction per world unit at density 1, opacity
	float4 g_c2[CLOUD_MAX];	// lit colour, 1 / noise scale
	float4 g_c3[CLOUD_MAX];	// shade colour, churn
	float4 g_c4[CLOUD_MAX];	// glow colour, 1 / glow radius
	float4 g_c5[CLOUD_MAX];	// glow position, ground shadow
	float4 g_c6[CLOUD_MAX];	// noise offset, density
	float4 g_c7[CLOUD_MAX];	// shape parameters 0..3
	float4 g_c8[CLOUD_MAX];	// shape parameters 4..5, light march length
	float4 g_boxMin[CLOUD_MAX];
	float4 g_boxMax[CLOUD_MAX];
	float4 g_terrain[CLOUD_MAX * GROUND_VEC];	// FOG: the ground minus the foot on a 6 x 6 grid over the box (x fastest)
	// gas2 (cheaper fog): the fog clouds are marched in a smaller picture and scaled up over the scene with the depth
	float4 g_low;	// x, y: target pixels per small pixel, z: the fog's shortest step (x its height), w: ground shadow steps
	float4 g_low2;	// x: steps towards the sun, y: the small picture's width, z: its height, w: 0
	float4 g_fogRect;	// clip space x0, y0, x1, y1: all fog clouds (the small picture's depth and the scale-up pass)
};

Texture2DMS<float> g_depthMS : register(t0);
Texture2D<float> g_depth : register(t1);
Texture3D<float4> g_noise : register(t2);
Texture2D<float> g_lowDepth : register(t3);	// gas2: the view depth each small pixel marches to
Texture2D<float4> g_lowCloud : register(t4);	// gas2: the small picture (premultiplied colour, what of the scene stays)
SamplerState g_wrap : register(s0);

struct CloudVertex
{
	float4 position : SV_Position;
	nointerpolation uint cloud : TEXCOORD0;
};

/// The first cloud of this draw: SV_VertexID counts from 0 in every draw, whatever its start vertex
cbuffer CloudRun : register(b5)
{
	uint4 g_first;
};

CloudVertex vs_main(uint id : SV_VertexID)
{
	static const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1) };
	const uint s = g_first.x + id / 6;
	const float2 c = corners[id % 6];
	const float4 r = g_rect[s];
	CloudVertex o;
	o.position = float4(lerp(r.x, r.z, c.x), lerp(r.y, r.w, c.y), 0.0, 1.0);
	o.cloud = s;
	return o;
}

float RawDepth(int2 p)
{
	const float ms = g_depthMS.Load(p, 0);
	const float single = g_depth.Load(int3(p, 0));
	return g_depthMap.z > 1.0 ? ms : single;
}

float Linearise(float d)
{
	const float ndc = (d - g_depthMap.x) * g_depthMap.y;
	return abs((g_lin.z - ndc * g_lin.w) / (ndc * g_lin.y - g_lin.x));
}

float Remap(float v, float lo0, float hi0, float lo1, float hi1)
{
	return lo1 + (v - lo0) / max(hi0 - lo0, 1e-4) * (hi1 - lo1);
}

/// The fixed per-pixel jitter of the march's start (interleaved gradient noise; no frame index: still pictures stay still)
float Jitter(float2 p)
{
	return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float GroundNode(uint s, int i, int j)
{
	const int g = j * GROUND_N + i;
	return g_terrain[s * GROUND_VEC + (g >> 2)][g & 3];
}

/// FOG: the ground's height above (below) the cloud's foot at q (relative to the foot), bilinear over the 6 x 6 grid that spans the
/// density box (1.08 x radius each side): the fog follows slopes and dips
float GroundAt(uint s, float2 q)
{
	const float span = 1.08 * g_c0[s].w;
	const float2 u = clamp((q / span * 0.5 + 0.5) * (GROUND_N - 1), 0.0, GROUND_N - 1.001);
	const int2 i = (int2)u;
	const float2 f = u - i;
	const float a = lerp(GroundNode(s, i.x, i.y), GroundNode(s, i.x + 1, i.y), f.x);
	const float b = lerp(GroundNode(s, i.x, i.y + 1), GroundNode(s, i.x + 1, i.y + 1), f.x);
	return lerp(a, b, f.y);
}

/// The fog's shape (see ShapeProfile)
float FogProfile(float4 sp, float R, float H, float r, float h, float warp, float bump, float rough, float foot)
{
	// fog: p0 top softness, p1 edge softness, p2 heaviness (thickest at the ground)
	const float edgeSoft = clamp(sp.y, 0.05, 1.0), topSoft = clamp(sp.x, 0.05, 1.0);
	// a ragged rim: the last ~15 % of the radius frays out with the billows
	const float edge = 1.0 - smoothstep(1.0 - max(edgeSoft, 0.15), 1.0, r / R + rough * 0.6);
	// a lumpy top: the big slow warp and the billows lift the top between about 0.45 and 1.5 x the height, so the sun
	// lights rolling heaps with shaded hollows between them instead of one flat sheet
	const float topH = H * clamp(1.0 + 0.4 * warp + 0.9 * bump, 0.45, 1.5);
	const float top = 1.0 - smoothstep(1.0 - topSoft, 1.0, h / topH);
	const float vert = top * lerp(1.0, exp(-1.6 * max(h / H, 0.0)), saturate(sp.z));
	// never past the radius (+ a 5 % feather), whatever the billows do
	return edge * vert * foot * (1.0 - smoothstep(0.95, 1.05, r / R));
}

/// The cloud's shape: 0..1 coverage at q (world, relative to the cloud's foot). warp (-1..1, large and slow) bends the outline,
/// bump (-0.5..0.5, the billows) pushes it in and out: round heaps on the outline instead of a smooth ball.
float ShapeProfile(uint s, float3 q, float warp, float bump)
{
	const float R = g_c0[s].w, H = g_c1[s].x;
	const uint shape = (uint)g_c1[s].y;
	const float4 sp = g_c7[s];
	const float2 sp2 = g_c8[s].xy;
	const float r = length(q.xy);
	const float h = q.z;
	const float foot = smoothstep(-0.04 * H - 2.0, 0.0, h);
	const float rough = warp * 0.22 - bump * 0.55;	// added to a normalised distance (1 = the outline)
	// one exit at the end (fxc's uninitialised-value check trips over the early exits here)
	float res;
	[branch] if (shape == 0)
		res = FogProfile(sp, R, H, r, h, warp, bump, rough, foot);	// (q is already above the ground: GroundRelative)
	else if (shape == 1)
	{
		// mushroom: p0 stem radius, p1 cap centre height, p2 cap half thickness, p3 cap radius, p4 ring radius, p5 ring thickness
		const float stemR = max(sp.x, 0.02) * R, capZ = sp.y * H, capT = max(sp.z, 0.02) * H, capR = max(sp.w, 0.05) * R;
		const float ringR = sp2.x * R, ringT = max(sp2.y, 0.01) * H;
		const float hz = saturate(h / max(capZ, 1.0));
		const float sr = stemR * (1.0 + 0.8 * (1.0 - hz) * (1.0 - hz) * (1.0 - hz) + 0.7 * hz * hz * hz * hz);
		float v = (1.0 - smoothstep(0.55, 1.0, r / sr + rough * 0.8)) * (1.0 - smoothstep(capZ - capT * 0.3, capZ + capT * 0.2, h)) * foot;
		// a stem that has not formed yet (p0 near 0: the GLA nuke and power plant stems start at 2 s) is not drawn at all: the
		// 0.02 floor alone left a thin glowing line under the fireball
		v *= smoothstep(0.004, 0.04, sp.x);
		const float dz = h - capZ;
		const float e = length(float2(r / capR, dz > 0.0 ? dz / capT : dz / (capT * 0.8)));
		v = max(v, 1.0 - smoothstep(0.6, 1.0, e + rough));
		// the rolling ring round the cap's lower edge
		const float tor = length(float2((r - capR * 0.72) / (capR * 0.36), (dz + capT * 0.35) / (capT * 0.62)));
		v = max(v, 1.0 - smoothstep(0.55, 1.0, tor + rough));
		if (ringR > 1.0)
		{
			// the ground surge: a low rolling ring of dust round the foot, thinner inside
			const float rw = max(ringR * 0.32, R * 0.06);
			const float tr = length(float2((r - ringR) / rw, h / ringT));
			const float skirt = (1.0 - smoothstep(0.7, 1.15, r / ringR + rough * 0.3)) * (1.0 - smoothstep(0.0, ringT * 0.8, h + bump * ringT)) * 0.6;
			v = max(v, max(1.0 - smoothstep(0.5, 1.0, tr + rough), skirt) * foot * 0.65);	// thinner than the cloud above
		}
		res = v;
	}
	else if (shape == 3)
	{
		// torus: p0 the ring's middle radius (x radius); the tube reaches the radius sideways and the height up
		const float ringR = clamp(sp.x, 0.05, 0.95) * R;
		const float tube = R - ringR;
		const float hc = H * 0.5;
		const float e = length(float2((r - ringR) / tube, (h - hc) / hc));
		res = 1.0 - smoothstep(0.6, 1.0, e + rough);
	}
	else if (shape == 4)
	{
		// column: radius at the foot, p0 x radius at the top, soft round ends
		const float hn = saturate(h / H);
		const float cr = R * lerp(1.0, clamp(sp.x, 0.05, 4.0), hn);
		const float side = 1.0 - smoothstep(0.6, 1.0, r / cr + rough * 0.8);
		const float ends = smoothstep(-0.02, 0.06, h / H) * (1.0 - smoothstep(0.9, 1.0, h / H + rough * 0.1));
		res = side * ends;
	}
	else
	{
		// puff: a rounded heap standing on its foot
		const float hc = H * 0.5;
		const float e = length(float3(q.xy / R, (h - hc) / hc));
		res = (1.0 - smoothstep(0.6, 1.0, e + rough)) * foot;
	}
	// FOG p4 (0 Hour Remastered gas density): the bottom ~14 units (where units stand) are this much thinner, so units and
	// their health bars stay visible inside the field while the fog above keeps the danger colour (0 = the old even fog).
	// FOG p5 (gas2): the band's top (0 = 14 units); a small field's low fog sets it lower so the fog is not erased whole
	if (shape == 0)
	{
		const float band = sp2.y > 0.0 ? max(sp2.y, 2.0) : 14.0;
		res *= lerp(1.0 - saturate(sp2.x), 1.0, smoothstep(band * (1.0 / 14.0), band, h));
	}
	return res;
}

/// FOG: p moved down by the ground under it, so the fog's shape AND its billows follow slopes and dips (a fog slab cut out of
/// world-fixed billows on a steep slope showed stretched streaks); other shapes: p unchanged
float3 GroundRelative(uint s, float3 p)
{
	[branch] if ((uint)g_c1[s].y == 0u)
		p.z -= GroundAt(s, p.xy - g_c0[s].xy);
	return p;
}

float3 NoisePoint(uint s, float3 p)
{
	const float t = g_camPos.w * g_c3[s].w;
	// the billows roll: the noise drifts slowly up and sideways through the shape (0.25: four billows per noise tile)
	return (p + g_c6[s].xyz) * (g_c2[s].w * 0.25) + float3(0.011, -0.007, -0.017) * t;
}

/// Density at p (world) without the fine detail (the light march's cheap version)
float DensityCoarse(uint s, float3 pw)
{
	const float3 p = GroundRelative(s, pw);
	const float4 n = g_noise.SampleLevel(g_wrap, NoisePoint(s, p), 0);
	const float prof = ShapeProfile(s, p - g_c0[s].xyz, (n.a - 0.5) * 2.0, (n.r - 0.5) * 0.8 + (n.g - 0.5) * 0.35);
	if (prof <= 0.002)
		return 0.0;
	return saturate(prof * (0.55 + 0.9 * n.r)) * g_c6[s].w;
}

/// Density at p with the fine detail eating the edges; prof = the shape's coverage there
float Density(uint s, float3 pw, out float prof)
{
	const float3 p = GroundRelative(s, pw);
	const float3 np = NoisePoint(s, p);
	const float4 n = g_noise.SampleLevel(g_wrap, np, 0);
	prof = ShapeProfile(s, p - g_c0[s].xyz, (n.a - 0.5) * 2.0, (n.r - 0.5) * 0.8 + (n.g - 0.5) * 0.35);
	if (prof <= 0.002)
		return 0.0;
	const float4 dn = g_noise.SampleLevel(g_wrap, np * 3.3 + float3(0.0, 0.0, -0.05 * g_camPos.w * g_c3[s].w), 0);
	const float detail = lerp(dn.g, dn.b, 0.4);
	// the inside stays thick; near the outline the small billows eat the edge
	float d = saturate(prof * (0.55 + 0.9 * n.r));
	d = saturate(Remap(d, (1.0 - detail) * 0.45 * (1.0 - prof), 1.0, 0.0, 1.0));
	if ((uint)g_c1[s].y == 0u)
	{
		// fog: thin gaps where the ground shows through, denser pockets elsewhere
		d = saturate(Remap(d, (1.0 - detail) * 0.35, 1.0, 0.0, 1.15));
	}
	else
	{
		// smoke heaps (not fog): a crisp billow surface - a finer octave on the outer shell and a steep rise from nothing to
		// thick, so the outline reads as rolling cauliflower heaps instead of a blurred blob
		const float shell = saturate(1.0 - prof) * (1.0 - smoothstep(0.0, 0.5, d));
		if (shell > 0.02)
		{
			const float fine = g_noise.SampleLevel(g_wrap, np * 8.7 + float3(0.31, 0.17, -0.09 * g_camPos.w * g_c3[s].w), 0).b;
			d = saturate(d - (1.0 - fine) * 0.3 * shell);
		}
		d = saturate((d - 0.1) * 2.6);
	}
	return d * g_c6[s].w;
}

/// Optical depth from p towards the sun
float SunDepth(uint s, float3 p, int steps)
{
	const float len = g_c8[s].z;
	const float dl = len / steps;
	float sum = 0.0;
	[loop] for (int j = 0; j < steps; ++j)
		sum += DensityCoarse(s, p + g_sun.xyz * (dl * (j + 0.5)));
	return sum * dl * g_c1[s].z;
}

bool BoxSpan(uint s, float3 o, float3 d, out float t0, out float t1)
{
	const float3 inv = 1.0 / (abs(d) > 1e-6 ? d : (d >= 0.0 ? 1e-6 : -1e-6));
	const float3 a = (g_boxMin[s].xyz - o) * inv, b = (g_boxMax[s].xyz - o) * inv;
	const float3 lo = min(a, b), hi = max(a, b);
	t0 = max(max(lo.x, lo.y), lo.z);
	t1 = min(min(hi.x, hi.y), hi.z);
	return t1 > max(t0, 0.0);
}

float Phase(float c)
{
	// Henyey-Greenstein, a little forward scattering, mixed with an even part (the clouds stay readable from every side)
	const float g = 0.35;
	const float hg = (1.0 - g * g) / pow(abs(1.0 + g * g - 2.0 * g * c), 1.5);
	return lerp(1.0, hg, 0.5);
}

struct CloudOut
{
	float4 colour : SV_Target0;	// premultiplied colour, coverage
	float4 keep : SV_Target1;	// how much of the scene stays: (1 - coverage) x the ground shadow
};

struct MarchResult
{
	float3 col;
	float cover;
	float groundKeep;
};

// ---------------------------------------------------------------------------------------------------------------------
// BLAST: a whole nuclear (or very big) explosion in one cheap pass. The shape is a distance field (ball + rolling collar + stem +
// ground ring, made lumpy by the noise), so the ray jumps over empty space and stops as soon as it is inside thick fire: about a
// dozen noise reads a pixel instead of hundreds, in the small picture. The colour is the fire itself: hot cracks between dark
// rolling billows, white -> yellow -> orange -> deep red, and the smoke is lit by the fire far more than by the sky.

/// Fire colour (HDR) at temperature h: 1 = white hot .. 0 = no light
float3 FireColour(float h)
{
	h = saturate(h);
	const float3 c = float3(1.0, 0.10 + h * (0.62 + 0.24 * h), h * h * (0.12 + 0.56 * h));
	return c * (h * h * (0.55 + 3.1 * h * h));
}

struct BlastShape
{
	float Rb, zb, heat, flat, Rs, gone, flash, stem, ring;
	float3 lie;	// (truck bombs) how the ground lies round the foot, else 0
};

/// How far q is over the ground the dust wall runs on
float RingHeight(BlastShape b, float3 q)
{
	return q.z - dot(b.lie, float3(q.xy, dot(q.xy, q.xy)));
}

float SMin(float a, float b, float k)
{
	const float h = saturate(0.5 + 0.5 * (b - a) / k);
	return lerp(b, a, h) - k * h * (1.0 - h);
}

/// Distance to the outline at q (relative to the foot) before the noise; part: 0 = head, 1 = stem, 2 = ground ring
float BlastField(BlastShape b, float3 q, out float part)
{
	const float r = length(q.xy);
	const float dz = q.z - b.zb;
	const float ball = (length(float2(r, dz / b.flat)) - b.Rb) * lerp(b.flat, 1.0, 0.5);
	// the collar rolling round the lower half (only once there is a stem to stand on)
	const float col = length(float2(r - 0.78 * b.Rb, (dz + 0.34 * b.Rb * b.flat) * 1.15)) - 0.40 * b.Rb * (0.55 + 0.45 * b.stem);
	float head = SMin(ball, col, 0.22 * b.Rb);
	float d = head;
	part = 0.0;
	if (b.stem > 0.01)
	{
		const float hz = saturate(q.z / max(b.zb, 1.0));
		const float foot = 1.0 - hz;
		const float sr = b.Rb * b.stem * (0.25 + 0.34 * foot * foot * foot * foot + 0.16 * hz * hz * hz);
		const float st = max(r - sr, q.z - b.zb);
		part = st < head ? 1.0 : 0.0;
		d = SMin(head, st, 0.16 * b.Rb);
	}
	if (b.ring > 0.01)
	{
		// a low rolling wall of dust and a thin skirt inside it
		const float w = 0.20 * b.Rs + 2.0;
		const float qz = RingHeight(b, q);
		const float wall = length(float2(r - b.Rs, qz * 1.9)) - w;
		const float skirt = max(r - b.Rs, abs(qz) - 0.055 * b.Rs);
		const float g = min(wall, skirt);
		if (g < d)
			part = 2.0;
		d = SMin(d, g, 0.10 * b.Rb);
	}
	return d;
}

MarchResult Blast(uint s, float2 px, float tScene, float jit, int stepsMax)
{
	MarchResult res;
	res.col = 0.0;
	res.cover = 0.0;
	res.groundKeep = 1.0;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D);
	const float3 dir = D / lenW;
	const float3 O = g_camPos.xyz - g_c0[s].xyz;	// everything relative to the foot
	const float reach = g_c0[s].w, opacity = g_c1[s].w;
	BlastShape b;
	b.Rb = g_c7[s].x * reach;
	b.zb = g_c7[s].y * g_c1[s].x;
	b.heat = g_c7[s].z;
	b.flat = clamp(g_c7[s].w, 0.2, 1.5);
	b.Rs = g_c8[s].x * reach;
	b.gone = saturate(g_c8[s].y);
	b.flash = g_c3[s].x;
	b.stem = g_c3[s].y;
	b.ring = g_c3[s].z;
	const float wallStays = b.ring > 1.5 ? 1.0 : 0.0;	// (truck bombs) + 2: the dust wall goes by its own strength, not with the ball
	b.ring -= 2.0 * wallStays;
	b.lie = (g_c4[s].xyz - 1.0) * wallStays;
	const float3 C = float3(0.0, 0.0, b.zb);
	const float tEndAll = tScene * lenW;	// world units along dir

	// the solid cloud's own box
	const float side = max(b.Rb * 1.45, b.ring > 0.01 ? b.Rs * 1.3 : 0.0);
	const float3 mn = float3(-side, -side, -4.0 - 26.0 * wallStays), mx = float3(side, side, b.zb + b.Rb * max(b.flat, 0.4) * 1.3);
	const float3 inv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
	const float3 ta = (mn - O) * inv, tb = (mx - O) * inv;
	const float3 lo = min(ta, tb), hi = max(ta, tb);
	const float t0 = max(max(max(lo.x, lo.y), lo.z), 0.5), t1 = min(min(min(hi.x, hi.y), hi.z), tEndAll);

	float T = 1.0;
	float3 col = 0.0;
	const float standing = tScene < 1e8 ? smoothstep(3.0, 9.0, RingHeight(b, O + dir * tEndAll)) : 0.0;	// a unit or a wall there
	const float3 fireLight = FireColour(b.heat * 0.72 + 0.05) * float3(1.0, 0.86, 0.7);	// the light it throws on its own smoke
	[branch] if (t1 > t0)
	{
		const float soft = (0.11 + 0.16 * b.gone) * b.Rb;	// the last wisps are soft
		const float minStep = 0.075 * b.Rb;
		const float nk = g_c2[s].w * 0.25;
		const float3 off = g_c6[s].xyz;
		float t = t0 + jit * minStep;
		[loop] for (int k = 0; k < stepsMax && t < t1 && T > 0.02; ++k)
		{
			const float3 q = O + dir * t;
			float part;
			const float d0 = BlastField(b, q, part);
			// far from it: jump (no noise read); the noise moves the outline by at most ~0.3 Rb
			const float amp = (part > 1.5 ? 0.24 : (part > 0.5 ? 0.16 : 0.30 + 0.06 * wallStays)) * b.Rb;
			float step = max(d0 - amp, minStep);
			[branch] if (d0 <= amp + soft)
			{
			// the billows roll: up through the middle, outwards and down on the outside
			const float r = length(q.xy);
			const float roll = part > 1.5 ? 0.0 : saturate(1.2 - r / b.Rb) * 2.0 - 0.7;
			float3 nq = q + float3(off.xy, off.z * roll);
			if (part > 1.5)
				nq.xy = q.xy * ((2.2 + 1.5 * wallStays) * b.Rb / max(b.Rs, 1.0)) + off.xy;	// the ring's dust spreads out with it
			const float3 np = nq * nk;
			const float4 n = g_noise.SampleLevel(g_wrap, np, 0);
			float bil = n.r * 0.75 + n.g * 0.25;
			if (part > 1.5)
				bil = lerp(bil, 0.60, 0.36 * wallStays);	// (truck bombs) no side of the dust wall is ever missing
			float d = d0 - amp * (bil * 2.0 - 0.95);
			step = max(d * 0.6, minStep);
			[branch] if (d <= soft * 1.6)
			{
			const float4 fn = g_noise.SampleLevel(g_wrap, np * 3.1 + 0.37, 0);
			const float fine = fn.g * 0.65 + fn.b * 0.35;
			d += (0.5 - fine) * 0.16 * b.Rb;
			// it goes by being eaten into wisps, not by fading as a flat sheet
			const float gone = part > 1.5 ? b.gone * (1.0 - wallStays) : b.gone;
			d += gone * b.Rb * (0.15 + 0.75 * (1.0 - bil));
			const float dens = saturate(0.5 - d / soft * 0.5);
			step = dens > 0.004 ? minStep : max(d * 0.6, minStep * 0.6);
			[branch] if (dens > 0.004)
			{
				float ext = dens * dens * (5.5 / b.Rb) * 4.0;
				if (part > 1.5)
				{
					ext *= 0.30 * b.ring;
					// (truck bombs) thinner towards its top, and over anything standing in it, so tanks stay tanks
					ext *= 1.0 - wallStays * (0.55 * saturate(RingHeight(b, q) / (0.36 * b.Rb)) + 0.35 * standing);
				}
				ext *= (1.0 - gone) * (1.0 - 0.6 * gone);
				// raised billows have cooled to smoke, the cracks between them still show the fire inside
				const float crack = 1.0 - saturate(bil * 0.75 + fine * 0.55 - 0.12);
				const float inside = saturate(-d0 / (0.45 * b.Rb));
				const float up = saturate((q.z - b.zb) / (b.Rb * b.flat));	// the top cools first
				float h;
				if (part > 1.5)
					h = 0.0;
				else if (part > 0.5)
					h = b.heat * 1.05 + (crack - 0.55) * 0.75 * (1.0 - 0.5 * b.heat) - 0.05;
				else
					h = b.heat * 0.94 + (crack - 0.55) * (0.95 - 0.45 * b.heat) + inside * 0.10 - up * 0.22 * (1.0 - b.heat);
				// (truck bombs) dark cracks from the first moment, white only in the inner third
				h += wallStays * (part > 1.5 ? 0.0 : (crack - 0.52) * 0.42 * b.heat - 0.10 * smoothstep(0.35, 1.0, length(q - C) / b.Rb));
				h *= saturate(b.heat * 9.0);
				// embers: the deepest cracks keep glowing dark red until it breaks up
				h = max(h, (crack * 1.5 - 0.62) * (1.0 - b.gone) * (part > 1.5 ? 0.0 : 0.85));
				// light on the smoke: sun and sky (one look at the shape towards the sun), and the fire's own
				float dum;
				const float sd = BlastField(b, q + g_sun.xyz * (0.30 * b.Rb), dum);
				const float sun = saturate(0.35 + (sd + amp * (0.5 - bil) * 1.6) / (0.42 * b.Rb));
				const float3 cv = q - C;
				const float dist = length(cv) / b.Rb;
				const float glowAt = part > 1.5 ? lerp(1.0 / (0.35 + 0.42 * dist * dist), saturate(b.heat * 2.2 - 0.5) * (1.0 - 0.9 * b.gone) / (0.45 + 1.1 * dist * dist), wallStays) : 0.35;
				const float top = part > 1.5 ? saturate(0.35 + bil * 0.9) : 1.0 - 0.6 * up;
				const float3 smoke = g_c2[s].rgb * (part > 1.5 ? float3(1.75, 1.65, 1.45) : 1.0);
				const float3 light = g_sunColor.rgb * (sun * 1.1) + g_sky.rgb * (0.30 + 0.35 * bil) + fireLight * (glowAt * top * 0.85);
				const float3 L = smoke * light + FireColour(h);
				const float sT = exp(-ext * minStep);
				col += T * (1.0 - sT) * L;
				T *= sT;
			}
			}
			}
			t += step;
		}
	}

	T = T <= 0.02 ? 0.0 : T;

	// the glow in the air round the ball: soft, wide, gone at the rectangle's edge
	const float along = dot(C - O, dir);
	const float3 near = O + dir * max(along, 0.0) - C;
	const float b2 = dot(near, near);
	const float win = saturate(1.0 - b2 / (reach * reach));
	const float vis = saturate((tEndAll - (along - b.Rb)) / (1.5 * b.Rb));	// something solid in front hides it
	const float g2 = b2 / (b.Rb * b.Rb);
	const float live = b.heat * b.heat * (1.0 - b.gone);
	const float3 halo = fireLight * (0.26 * live * exp(-g2 * 0.42) + 0.075 * live / (1.0 + g2))
		+ float3(1.0, 0.90, 0.72) * (b.flash * (2.6 * exp(-g2 * 0.35) + 1.1 * win));
	col += halo * (win * win * vis);

	// the fire lights the ground and everything standing on it (the scene is brightened, then tinted a little)
	[branch] if (tScene < 1e8 && T > 0.02)
	{
		const float3 P = O + dir * tEndAll - C;
		const float p2 = dot(P, P) / (b.Rb * b.Rb);
		const float lit = win * (live * 1.5 + b.flash * 3.0) / (1.0 + 0.30 * p2);
		res.groundKeep = 1.0 + lit;
		col += T * fireLight * float3(1.0, 0.62, 0.30) * (0.05 * win * live / (1.0 + 0.45 * p2));
	}
	res.col = col * opacity;
	res.cover = (1.0 - T) * opacity;
	res.groundKeep = lerp(1.0, res.groundKeep, opacity);
	return res;
}

/// One cloud along the ray of the target's pixel px (pixel centre, the full target's pixels), up to the scene's view depth tScene.
/// jit = this pixel's march jitter, jit2 = its ground shadow jitter; steps / lightSteps / shadowSteps: how fine.
/// adaptive: the march takes only as many steps as the ray's length through the box needs (fog: minStep = H x g_low.z).
MarchResult March(uint s, float2 px, float tScene, float jit, float jit2, int stepsMax, int lightSteps, int shadowSteps, bool adaptive)
{
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float3 O = g_camPos.xyz;
	const float opacity = g_c1[s].w;
	const float lenW = length(D);
	const float3 dir = D / lenW;

	float T = 1.0;
	float3 col = 0.0;
	float t0, t1;
	const bool hit = BoxSpan(s, O, D, t0, t1);
	const float tStart = max(t0, 0.5);
	const float tEnd = min(t1, tScene);
	if (hit && tEnd > tStart)
	{
		int steps = stepsMax;
		if (adaptive)
			steps = clamp((int)ceil((tEnd - tStart) * lenW / max(g_c1[s].x * g_low.z, 0.25)), 4, stepsMax);
		const float dt = (tEnd - tStart) / steps;
		const float jitter = jit;
		const float sigma = g_c1[s].z;	// per world unit at density 1
		const float stepW = dt * lenW;
		const float phase = Phase(dot(dir, g_sun.xyz));
		const float H = g_c1[s].x;
		const float footZ = g_c0[s].z;
		const bool isFog = (uint)g_c1[s].y == 0u;
		const float3 lit = g_c2[s].rgb * g_sunColor.rgb * phase;
		const float3 shade = g_c3[s].rgb;
		const float3 glow = g_c4[s].rgb;
		const float glowInv = g_c4[s].w;
		const bool hasGlow = glowInv > 0.0 && dot(glow, glow) > 0.0;
		[loop] for (int k = 0; k < steps; ++k)
		{
			const float3 p = O + D * (tStart + (k + jitter) * dt);
			float prof;
			const float d = Density(s, p, prof);
			if (d > 0.003)
			{
				const float ext = sigma * d;
				const float sunDepth = SunDepth(s, p, lightSteps);
				// Beer's law plus two softer octaves (light scattered many times gets deeper into thick clouds) - a strong
				// sun side and a deep shaded side, so the billows read as round 3D heaps
				const float sunT = exp(-sunDepth) + 0.16 * exp(-sunDepth * 0.3) + 0.04 * exp(-sunDepth * 0.08);
				// "powder": the edges facing the sun are a touch darker than a thin veil would be
				const float powder = 1.0 - 0.5 * exp(-ext * 40.0);
				const float hf = saturate((p.z - footZ - (isFog ? GroundAt(s, p.xy - g_c0[s].xy) : 0.0)) / H);
				// the sky lights the tops more than the undersides; deep inside sees little of it
				const float3 amb = (g_sky.rgb * (0.4 + 0.7 * hf * hf) + g_ground.rgb * (0.3 * (1.0 - hf))) * (0.32 + 0.68 * exp(-sunDepth * 0.45));
				// a strong sunlit side against a darker shaded side (the main 3D cue); a silver lining where the sun is behind
				float3 L = lit * sunT * powder * 1.3 + shade * amb;
				if (hasGlow)
				{
					const float3 gv = (p - g_c5[s].xyz) * glowInv;
					const float g2 = dot(gv, gv);
					// (the gas track sets its fog glow strength and radius itself - one rule for every shape)
					// Split cool rolling billows from the hotter fissures in the cap.
                    [branch] if ((uint)g_c1[s].y == 1u) {
                        const float3 uv = NoisePoint(s,p);
                        const float mottling = g_noise.SampleLevel(g_wrap, uv * 1.74, 0).g;
                        const float coal = smoothstep(.29, .74, mottling + .15*sunT - .07);
                        const float energy = exp(-g2 * 2.37) * (.18 + .82 * exp(-ext * 27.0));
                        L += glow * energy * lerp(.12, 1.92, coal) * float3(1., .55+1.34*coal*coal, 1.);
                    } else {
						// a fire ball (puff, p0 > 0): thin dark veins where the noise crosses its middle and hotter
						// yellow cells between them, so the glowing surface looks turbulent instead of a flat lamp
						float fk = 1.0;
						float3 ft = 1.0;
						const float fm = (uint)g_c1[s].y == 2u ? saturate(g_c7[s].x) : 0.0;
						[branch] if (fm > 0.0)
						{
							const float4 m = g_noise.SampleLevel(g_wrap, NoisePoint(s, p) * 1.6, 0);
							const float vein = smoothstep(0.02, 0.11, abs(m.g - 0.5));
							const float cell = smoothstep(0.35, 0.8, m.b + 0.15 * sunT);
							fk = lerp(1.0, (0.22 + 0.78 * vein) * lerp(0.65, 1.55, cell), fm);
							ft = float3(1.0, lerp(1.0, 0.8 + 0.35 * cell * vein, fm), lerp(1.0, 0.6 + 0.7 * cell * vein, fm));
						}
                        L += glow * ft * fk * exp(-g2 * 2.2) * (0.4 + 0.6 * exp(-ext * 30.0));
                    }
				}
				const float stepT = exp(-ext * stepW);
				col += T * L * (1.0 - stepT);
				T *= stepT;
				if (T < 0.008)
				{
					T = 0.0;
					break;
				}
			}
		}
	}
	// the ground (or unit) the ray hit, in the cloud's shadow
	float groundKeep = 1.0;
	// a weak sun (night, the moon) casts a weaker shadow: no black disc next to a cloud at night
	const float shadowAmount = g_c5[s].w * opacity * saturate(dot(g_sunColor.rgb, float3(0.3, 0.59, 0.11)) * 1.6);
	if (shadowAmount > 0.0 && tScene < 1e8 && shadowSteps > 0)
	{
		const float3 P = O + D * tScene;
		float a0, a1;
		if (BoxSpan(s, P, g_sun.xyz, a0, a1))
		{
			const float b0 = max(a0, 0.0);
			const int n = shadowSteps;
			const float dl = (a1 - b0) / n;
			float sum = 0.0;
			const float sj = jit2;	// jittered steps (TAA smooths them): no stair-steps in the shadow
			[loop] for (int j = 0; j < n; ++j)
				sum += DensityCoarse(s, P + g_sun.xyz * (b0 + dl * (j + sj)));
			// the coarse density has no fine detail eating the thin parts: count it at 0.6, and some sky light always
			// gets under a cloud (never darker than 40 %), so a fading cloud never leaves a black patch behind
			const float depth = sum * dl * g_c1[s].z * 0.6;
			groundKeep = lerp(1.0, lerp(0.4, 1.0, exp(-depth)), shadowAmount);
		}
	}
	float cover = (1.0 - T) * opacity;
	// FOG: a unit (or anything else standing up) in or behind the fog shows through it a little more, so infantry stay readable in a
	// thick field; the ground itself keeps the full fog (the scene point's height above the ground grid tells them apart)
	const float seeThrough = (uint)g_c1[s].y == 0u ? saturate(g_c7[s].w) : 0.0;
	if (seeThrough > 0.0 && tScene < 1e8 && cover > 0.0005)
	{
		const float3 P = O + D * tScene;
		const float standing = P.z - g_c0[s].z - GroundAt(s, P.xy - g_c0[s].xy);
		const float clear = 1.0 - seeThrough * smoothstep(3.0, 9.0, standing);
		cover *= clear;
		col *= clear;
	}
	MarchResult r;
	r.col = col * opacity;
	r.cover = cover;
	r.groundKeep = groundKeep;
	return r;
}

// ---------------------------------------------------------------------------------------------------------------------
// NEUTRON SHELL (a BLAST with churn 5; ZHRBlast::neutronAt sets it up): the game's own fire ring as a low lens of hot air, seen
// through: a bright ragged golden rim, orange fire rolling inside that burns off to clear air, soft where it meets the ground and
// the units. Its white-hot heart and the light of the fireball that follows are here too; the fireball and the smoke themselves are
// the game's particles (W3DRemasterFireArtMath.h, neutronPuffs). Constants: c7.x = shell radius, c7.w = dark puffs, c8.xy = height
// of its middle, its half height (all / reach); c2 = fire inside, rim, film; c3 = heart, light round the heart, light at the shell's foot; c5.xy = the
// heart's height and radius.
MarchResult Neutron(uint s, float2 px, float tScene, float jit, int steps)
{
	MarchResult res;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D);
	const float3 dir = D / lenW;
	const float3 O = g_camPos.xyz - g_c0[s].xyz;	// everything relative to the foot
	const float reach = g_c0[s].w, opacity = g_c1[s].w;
	const float R = g_c7[s].x * reach, age = g_c7[s].z;
	const float fire = g_c2[s].x, rimK = g_c2[s].y, film = g_c2[s].z;
	const float heart = g_c3[s].x, fireLight = g_c3[s].y, foot = g_c3[s].z;
	const float3 off = g_c6[s].xyz;
	const float3 gold = float3(1.0, 0.56, 0.10), orange = float3(1.0, 0.30, 0.035);
	const float tEnd = tScene * lenW;	// world units along dir

	// the shell is flatter than a ball: work in a space stretched upwards, where it is one
	const float3 C = float3(0.0, 0.0, g_c8[s].x * reach), sq = float3(1.0, 1.0, g_c7[s].x / g_c8[s].y);
	const float3 o = (O - C) * sq, d = dir * sq;
	const float a = dot(d, d), mid = -dot(o, d) / a;
	const float b = length(o + d * mid), chord2 = R * R - b * b;
	const float halfT = sqrt(max(chord2, 0.0) / a);
	const float t0 = mid - halfT, t1 = mid + halfT;
	const float soft = 0.10 * R + 2.0;
	const float hot = 1.0 - smoothstep(0.22, 0.58, age);	// golden while it is young, orange when it goes
	float3 col = 0.0;
	float T = 1.0, lit = 0.0;

	// --- the fire inside: billows that grow with the shell, torn open from the middle until only air is left
	const float in0 = max(t0, 0.5), in1 = min(t1, tEnd);
	[branch] if (in1 > in0 && fire > 0.003)
	{
		const float len = in1 - in0, dt = len / steps;
		[loop] for (int k = 0; k < steps && T > 0.05; ++k)
		{
			const float3 q = (o + d * (in0 + (k + 0.30 + 0.40 * jit) * dt)) / R;	// 0 = the middle, 1 = the shell
			const float r = length(q);
			const float3 nq = q * (0.42 - 0.10 * age) + off * 0.013 + float3(0.0, 0.0, -age * 0.22);
			const float4 n = g_noise.SampleLevel(g_wrap, nq, 0);
			const float fine = g_noise.SampleLevel(g_wrap, nq * 2.9 + (n.rga - 0.5) * 0.35, 0).g;
			const float bil = n.r * 0.55 + n.g * 0.25 + fine * 0.35;
			const float open = 1.0 - fire;
			// thin flames in streaks, more of them towards the shell (as in the game's ring); what is behind stays in sight
			const float dens = smoothstep(0.44 + 0.30 * open, 0.74 + 0.28 * open, bil + 0.55 * (r - 0.62)) * smoothstep(1.0, 0.90, r);
			const float heat = 0.27 + 0.10 * hot + 0.34 * saturate(fine * 2.2 - 0.75) + 0.20 * r * r * r * hot;
			const float sT = exp(-dens * dt * sqrt(a) / R * (0.30 + 0.54 * fire * fire));	// (measured in the stretched space: as thick however flat it is)
			col += T * (1.0 - sT) * FireColour(heat) * float3(1.9, 1.55, 0.8);
			T *= lerp(1.0, sT, 0.45);
		}
	}

	// --- the shell's skin, where the ray goes in and where it comes out
	const float outside = max(b - R, 0.0), cosT = sqrt(max(chord2, 0.0)) / R;
	[branch] if (rimK > 0.003 && outside < 0.30 * R)
	{
		[unroll] for (int f = 0; f < 2; ++f)
		{
			const float tk = f == 0 ? t0 : t1;
			const float vis = saturate((tEnd - tk) / soft + 0.10) * (tk > 0.5 ? 1.0 : 0.0);
			const float3 u = (o + d * tk) / R;
			const float4 n = g_noise.SampleLevel(g_wrap, u * 0.55 + off * 0.017 + float3(0.0, 0.0, -age * 0.10), 0);
			const float fine = g_noise.SampleLevel(g_wrap, u * 1.7 + (n.rga - 0.5) * 0.3 + off * 0.02, 0).g;
			const float edge = 1.0 - cosT;	// 1 at the outline, 0 face on
			const float ragged = smoothstep(0.42, 0.95, edge + (n.g * 0.5 + fine * 0.5 - 0.5) * 0.75);
			const float lip = outside > 0.0 ? exp(-outside * outside / ((0.0040 - 0.0018 * hot) * R * R)) * (0.30 + 0.95 * n.g) : edge * edge * (0.22 + 0.55 * edge * edge);
			const float glow = outside > 0.0 ? exp(-outside / (0.055 * R)) * 0.22 : 0.0;
			const float3 e = lerp(orange, gold, hot * (0.55 + 0.45 * lip)) * (lip * 1.15 + ragged * (0.16 + 0.75 * fine * fine) * (outside > 0.0 ? 0.0 : 1.0) + glow)
				+ orange * (film * (0.26 - 0.12 * hot + 0.40 * n.g * fine) * (outside > 0.0 ? 0.0 : 1.0));
			col += T * e * (rimK * (0.62 + 0.38 * hot) * vis * (f == 0 ? 0.80 : 0.55));
		}
	}

	// --- dark puffs of smoke thrown out in it, as the game's (its own are drawn before the shell, so they show when this fire goes)
	const float puffs = g_c7[s].w;
	const float3 oR = O - C;	// (round balls: in the world's own space)
	[branch] if (puffs > 0.003 && length(oR - dir * dot(oR, dir)) < 1.45 * R)
	{
		[loop] for (int i = 0; i < 26; ++i)
		{
			const float3 h = frac(float3(0.6180, 0.7549, 0.5698) * (i + 1.0) + off * 0.137);
			const float far_ = 0.15 + 0.80 * sqrt(h.y), size = 0.07 + 0.13 * frac(h.x * 7.31 + h.z);	// (some fly out past the shell)
			const float3 c = float3(cos(h.x * 6.2832) * far_, sin(h.x * 6.2832) * far_, 0.0) * R + float3(0.0, 0.0, 5.0 - 20.0 * h.z);	// (the game's fly 30 to 50 up, most of them lower than the ring: they stand before its near half)
			const float m = dot(c - oR, dir);
			const float3 p = (oR + dir * m - c) / (size * R);	// the ray's nearest point to its middle, 1 = its edge
			const float w = dot(p, p);
			[branch] if (w < 2.6)
			{
				const float3 u = p * 0.085 + h * 2.7 + float3(0.0, 0.0, -age * 0.10);
				const float n = g_noise.SampleLevel(g_wrap, u, 0).g * 0.6 + g_noise.SampleLevel(g_wrap, u * 2.6, 0).g * 0.4;
				const float dens = smoothstep(1.15, 0.25, sqrt(w) + (0.5 - n) * 0.65) * saturate((tEnd - m) / (size * R) + 0.6) * puffs * 0.88
					* saturate(0.85 - 1.5 * dot(c.xy, normalize(g_fwd.xy + 1e-4)) / R);	// (those behind are lost in the flames, as in the game)
				const float3 smoke = float3(0.225, 0.200, 0.185) * (0.35 + 1.15 * n + 0.45 * p.z) + orange * (0.14 * (1.0 - dens) + 0.02);	// (its edge is lit by the fire)
				col = lerp(col, smoke, dens);
				T *= 1.0 - dens;
			}
		}
	}

	// --- the light on the ground and on whatever stands there
	[branch] if (tScene < 1e8)
	{
		const float3 P = O + dir * tEnd;
		const float pr = length(P.xy);	// (R = under the shell's edge)
		const float win = saturate(1.0 - length(P) / reach);
		// its shine on the world below and round it
		const float shine = saturate(1.6 - pr / (1.25 * R));
		lit += foot * shine * 0.12;
		col += T * orange * (foot * shine * 0.03);
		// the fireball's own light
		const float3 F = P - float3(0.0, 0.0, g_c5[s].x);
		const float near = fireLight * win / (1.0 + dot(F, F) / 1500.0);
		lit += near * 1.1;
		col += T * orange * (near * 0.12);
	}

	// --- the white-hot heart: small, its light yellow and then orange round it
	[branch] if (heart > 0.003)
	{
		const float3 H = float3(0.0, 0.0, g_c5[s].x);
		const float along = dot(H - O, dir);
		const float3 nr = O + dir * along - H;
		const float r2 = dot(nr, nr), rh = g_c5[s].y;
		const float vis = saturate((tEnd - along) / rh + 0.9), win = saturate(1.0 - r2 / (reach * reach));
		const float q = r2 / (rh * rh);
		col += (float3(1.0, 0.90, 0.66) * (1.1 * exp(-q * 3.2)) + gold * (0.40 * exp(-q * 0.75)) + orange * (0.42 / (1.0 + q * 0.9))) * (heart * win * win * vis);
	}
	res.col = col * opacity;
	res.cover = (1.0 - T) * opacity;
	res.groundKeep = 1.0 + lit * opacity;
	return res;
}

CloudOut ps_main(CloudVertex input)
{
	const uint s = input.cloud;
	const float2 px = input.position.xy;
	const float raw = RawDepth(int2(px));
	const float tScene = raw >= 0.999999 ? 1e9 : Linearise(raw);
	if ((uint)g_c1[s].y >= 5u)
		discard;	// a blast is drawn in the small picture only (ps_blast)
	const MarchResult m = March(s, px, tScene, Jitter(px), Jitter(px + 17.0), (int)g_right.w, (int)g_up.w, 6, false);
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	CloudOut o;
	o.colour = float4(m.col, m.cover);
	o.keep = float4((1.0 - m.cover) * m.groundKeep.xxx, 1.0);
	return o;
}

// ---------------------------------------------------------------------------------------------------------------------
// gas2: the fog in a smaller picture. 1) ps_lowdepth: each small pixel takes the nearest or the farthest scene depth of the
// target pixels it covers (alternating like a chessboard, so both a unit and the ground behind it are marched); 2) ps_fog:
// every fog cloud marched there (back to front, adaptive steps); 3) ps_upsample: each target pixel takes the 4 small pixels
// round it, plain bilinear where their depths agree with its own, else the one whose depth is nearest (no fog bleeding
// over a unit's outline).

struct FullVertex
{
	float4 position : SV_Position;
};

FullVertex vs_fogrect(uint id : SV_VertexID)
{
	static const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1) };
	const float2 c = corners[id % 6];
	FullVertex o;
	o.position = float4(lerp(g_fogRect.x, g_fogRect.z, c.x), lerp(g_fogRect.y, g_fogRect.w, c.y), 0.0, 1.0);
	return o;
}

float SceneT(int2 p)
{
	const float raw = RawDepth(p);
	return raw >= 0.999999 ? 1e9 : Linearise(raw);
}

float ps_lowdepth(FullVertex input) : SV_Target0
{
	const int2 q = int2(input.position.xy);
	const float2 a = (float2)q * g_low.xy;	// the small pixel's corner in the target's pixels
	const float2 b = a + g_low.xy;
	const int2 lim = int2(g_low2.yz * g_low.xy) - 1;
	const int2 p0 = clamp(int2(a + (b - a) * 0.25), 0, lim), p1 = clamp(int2(a + (b - a) * 0.75), 0, lim);
	const float d0 = SceneT(p0), d1 = SceneT(int2(p1.x, p0.y)), d2 = SceneT(int2(p0.x, p1.y)), d3 = SceneT(p1);
	return ((q.x + q.y) & 1) ? min(min(d0, d1), min(d2, d3)) : max(max(d0, d1), max(d2, d3));
}

CloudOut ps_fog(CloudVertex input)
{
	const uint s = input.cloud;
	const float2 q = input.position.xy;	// the small pixel's centre
	const float tScene = g_lowDepth.Load(int3(int2(q), 0));
	const float2 px = q * g_low.xy;	// the same place in the target's pixels
	const int stepsMax = g_c8[s].w > 0.0 ? (int)g_c8[s].w : (int)g_right.w;
	const MarchResult m = March(s, px, tScene, Jitter(q), Jitter(q + 17.0), stepsMax, (int)g_low2.x, (int)g_low.w, true);
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	const float keep = (1.0 - m.cover) * m.groundKeep;
	CloudOut o;
	o.colour = float4(m.col, 0.0);
	o.keep = float4(keep, keep, keep, keep);
	return o;
}

#include "clouds_emp.hlsli"
#include "clouds_neutron.hlsli"

/// A BLAST in the small picture (its own shader: far shorter than the march's)
CloudOut ps_blast(CloudVertex input)
{
	const uint s = input.cloud;
	const float2 q = input.position.xy;
	const float tScene = g_lowDepth.Load(int3(int2(q), 0));
	const float steps = g_c8[s].w > 0.0 ? g_c8[s].w : g_right.w;	// the frame's budget: half when many clouds overlap
	MarchResult m;
	[branch] if (g_c3[s].w > 5.5)
		m = Emp(s, q * g_low.xy, tScene, Jitter(q));	// the EMP bomb
	else if (g_c3[s].w > 4.5 && g_c5[s].z > 0.5)
		m = NeutronLook(s, q * g_low.xy, tScene, Jitter(q), steps);	// (test looks 1 to 3)
	else if (g_c3[s].w > 4.5)
		m = Neutron(s, q * g_low.xy, tScene, Jitter(q), 5 + (int)(steps * 0.09));
	else
		m = Blast(s, q * g_low.xy, tScene, Jitter(q), 14 + (int)(steps * 0.25));
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	const float keep = (1.0 - m.cover) * m.groundKeep;
	CloudOut o;
	o.colour = float4(m.col, 0.0);
	o.keep = float4(keep, keep, keep, keep);
	return o;
}

// ---------------------------------------------------------------------------------------------------------------------
// FUEL AIR BOMB (shape 6, W3DRemasterFuelAirMath.h): the fuel vapour hangs, thin flames crawl out through it from a spark, a flame
// front runs out, the whole of it burns as one low rolling dome of liquid fire behind a wall of dust, which is then sucked in and up
// into dark oily smoke over burning ground. The same small picture and budget as the BLAST above. Constants: c7 = dome radius, dome
// height (x 100), heat, smoke cover; c8.xy = dust wall radius (x 100; 0 = not gone off yet), dissolved 0..1; c3 = flash, dust, mist,
// roll of the rim (radians); c4 = flame front radius, plume height, plume radius (x 10), 1 / pressure shell radius; c5 = ground slope
// x, y, burning ground; c1.x = 200 x its size (200 = as big as the Fuel Air Bomb; everything below is worked out in that bomb's
// lengths); c5.w = before: reach of the crawling flames (x 80), after: scorched ground; c6.w = stretch of the billows.

/// Burning fuel (HDR) at 0..1: dark red, orange, amber, pale yellow; never white
float3 FuelFire(float h)
{
	h = saturate(h);
	const float3 c = float3(1.0, 0.055 + h * (0.20 + 0.52 * h), 0.01 + 0.30 * h * h * h * h);
	return c * (0.10 * h + 2.1 * h * h);
}

struct FuelShape
{
	float R, H, Rp, zp, rc, zc, tube;
};

float FuelField(FuelShape f, float3 q)
{
	const float r = length(q.xy);
	const float2 e = float2(r, q.z - 0.18 * f.H);
	const float2 ax = float2(f.R, f.H);
	const float k0 = length(e / ax);
	float d = k0 * (k0 - 1.0) / max(length(e / (ax * ax)), 1e-4);
	d = SMin(d, length(float2(r - f.rc, q.z - f.zc)) - f.tube, 0.45 * f.tube);
	// what is drawn in and up: a column under a round curling cap
	const float hz = saturate((q.z - 10.0) / max(f.zp - 10.0, 1.0));
	d = SMin(d, length(float2(r, (q.z - lerp(10.0, f.zp, hz)) * 0.85)) - f.Rp * (0.66 + 0.18 * hz), 0.9 * f.Rp);
	const float cap = length(float2(max(r - 0.55 * f.Rp, 0.0), (q.z - f.zp) * 1.15)) - 0.62 * f.Rp;
	return SMin(d, cap, 0.5 * f.Rp);
}

/// Sparks torn up from the fire and drawn in to the column: three sheets of cells facing the camera
float3 FuelEmbers(float3 O, float3 dir, float tEnd, float top, float amount)
{
	float3 sum = 0.0;
	[unroll] for (int i = 0; i < 3; ++i)
	{
		const float dn = max(dot(dir, g_fwd.xyz), 0.2);
		const float t = (dot(float3(0.0, 0.0, 35.0) - O, g_fwd.xyz) + (i - 1) * 48.0) / dn;
		const float3 p = O + dir * t;
		const float size = 14.0 + 6.0 * i;
		float2 u = float2(dot(p, g_right.xyz), dot(p, g_up.xyz));
		u.x *= 1.0 + 0.0042 * max(u.y, 0.0);	// drawn in as they climb
		u.y -= g_camPos.w * (34.0 + 15.0 * i);
		u.x += 6.0 * sin(u.y * 0.045 + i * 2.1) + 3.0 * sin(u.y * 0.13 + i);
		const float2 cell = floor(u / size);
		const float2 rnd = frac(sin(float2(dot(cell, float2(127.1, 311.7)), dot(cell, float2(269.5, 183.3))) + i * 17.0) * 43758.5453);
		const float2 v = u - (cell + 0.25 + 0.5 * rnd) * size;
		const float pick = frac(rnd.x * 7.31 + rnd.y * 3.7);
		// fewer and smaller as the fire dies: each goes out by itself
		const float on = saturate((pick - lerp(1.0, 0.62, saturate(amount))) * 8.0);
		const float flick = saturate(0.55 + 0.75 * sin(g_camPos.w * (9.0 + 14.0 * rnd.x) + rnd.y * 40.0));
		const float r = length(p.xy);
		const float win = saturate(1.3 - r / 130.0) * saturate(p.z * 0.1) * saturate((top - p.z) / 60.0) * (t < tEnd ? 1.0 : 0.0);
		const float thin = 0.55 + 1.6 * rnd.x;
		const float core = exp(-dot(v * float2(1.5, 0.42), v * float2(1.5, 0.42)) * thin);
		sum += (FuelFire(0.60 + 0.35 * rnd.y) * core + float3(1.3, 0.85, 0.35) * core * core * core) * (on * flick * win);
	}
	return sum;
}

/// Where the ray is inside a flat round layer on the ground (0 .. top high, radius R): the way in and out; in > out = never
void FuelLayer(float3 O, float3 dir, float top, float R, float tEnd, out float t0, out float t1)
{
	const float inv = 1.0 / (abs(dir.z) > 1e-4 ? dir.z : -1e-4);
	const float a = (top - O.z) * inv, b = (-1.0 - O.z) * inv;
	const float A = max(dot(dir.xy, dir.xy), 1e-6), B = dot(O.xy, dir.xy), C = dot(O.xy, O.xy) - R * R;
	const float disc = B * B - A * C, sq = sqrt(max(disc, 0.0));
	t0 = max(max(min(a, b), (-B - sq) / A), 0.5);
	t1 = disc > 0.0 ? min(min(max(a, b), (-B + sq) / A), tEnd) : -1.0;
}

/// steps: the quality's march steps, or half of them when the frame's budget is spent (64 = High, all of everything)
MarchResult FuelAir(uint s, float2 px, float tScene, float jit, float steps)
{
	const int stepsMax = 16 + (int)(steps * 0.28);
	const float detail = saturate(steps * 0.015625);	// the fixed loops: 12, 12 and 17 steps on High, fewer below
	MarchResult res;
	res.col = 0.0;
	res.cover = 0.0;
	res.groundKeep = 1.0;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D);
	const float2 slope = g_c5[s].xy;
	// everything relative to the foot, the ground's slope taken out
	const float size = g_c1[s].x * 0.005;
	float3 O = (g_camPos.xyz - g_c0[s].xyz) / size;
	O.z -= dot(O.xy, slope);
	float3 dir = D / lenW;
	dir.z -= dot(dir.xy, slope);
	const float reach = g_c0[s].w / size, opacity = g_c1[s].w;
	const float heat = g_c7[s].z, cover = g_c7[s].w, gone = saturate(g_c8[s].y);
	const float flash = g_c3[s].x, mist = g_c3[s].z, roll = g_c3[s].w, burn = g_c5[s].z, front = g_c4[s].x * 10.0;
	const float ringR = g_c8[s].x * 100.0, ring = g_c3[s].y;
	const bool lit = ringR > 1.0;
	const float crawl = lit ? 0.0 : g_c5[s].w * 80.0, scorch = lit ? g_c5[s].w : 0.0;
	const float clock = g_camPos.w;
	FuelShape f;
	f.R = max(g_c7[s].x * 100.0, 1.0);
	f.H = max(g_c7[s].y * 100.0, 1.0);
	f.zp = g_c4[s].y * 10.0;
	f.Rp = g_c4[s].z * 10.0;
	f.tube = 0.36 * f.H + 0.05 * f.R;
	f.rc = max(f.R - 0.75 * f.tube, 1.0);
	f.zc = 0.75 * f.tube;
	const float tEnd = tScene * lenW / size;
	const bool solid = tScene < 1e8;
	{
		// nothing of it lies outside this ball (its light ends at reach; the dust and the dome are always inside)
		const float A0 = dot(dir, dir), B0 = dot(O, dir), R0 = reach + 40.0;
		const float disc0 = B0 * B0 - A0 * (dot(O, O) - R0 * R0);
		const float sq0 = sqrt(max(disc0, 0.0));
		if (disc0 <= 0.0 || sq0 < B0 || tEnd * A0 < -B0 - sq0)
			return res;
	}
	const float3 P = O + dir * tEnd;
	const float pr = length(P.xy);
	const float nk = g_c2[s].w * 0.25;
	const float3 off = g_c6[s].xyz;
	const float flatRay = smoothstep(-0.42, -0.24, dir.z);	// > 0 = a camera lower than the game's own: long ways through the flat layers, so their steps are scattered
	const float fresh = smoothstep(3.0, 26.0, front);	// the front's own light comes up as it sets off: no step
	const float flicker = 0.86 + 0.14 * sin(clock * 11.0) * sin(clock * 17.3 + 1.0);

	float T = 1.0;
	float3 col = 0.0;
	const float3 fireLight = FuelFire(heat * 0.62) * float3(1.0, 0.80, 0.62);

	// the hanging vapour and the flame front running out through it (its own few even steps: thin and soft)
	[branch] if (mist > 0.004)
	{
		const float Rm = 122.0, Hm = 46.0;
		const float3 mn = float3(-Rm, -Rm, 0.0), mx = float3(Rm, Rm, Hm);
		const float3 inv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
		const float3 a = (mn - O) * inv, b = (mx - O) * inv;
		const float3 lo = min(a, b), hi = max(a, b);
		const float m0 = max(max(max(lo.x, lo.y), lo.z), 0.5), m1 = min(min(min(hi.x, hi.y), hi.z), tEnd);
		[branch] if (m1 > m0)
		{
			const int n = 5 + (int)(7.0 * detail);
			const float dt = (m1 - m0) / n;
			const float3 day = g_sunColor.rgb;
			const float glowR = 10.0 + 0.55 * crawl;
			[loop] for (int k = 0; k < n && T > 0.03; ++k)
			{
				const float3 q = O + dir * (m0 + (k + 0.25 + 0.5 * jit) * dt);
				const float r = length(q.xy);
				// slowly rolling heaps
				const float3 np = float3(q.xy + off.xy, q.z * 1.5 - clock * 4.0) * (nk * 1.15) + float3(0.016, 0.010, 0.0) * clock;
				const float4 ns = g_noise.SampleLevel(g_wrap, np, 0);
				const float heap = ns.r * 0.65 + ns.g * 0.35;
				const float edge = smoothstep(1.04, 0.66, r / Rm + (0.5 - ns.r) * 0.24);
				const float topZ = Hm * (0.34 + 0.72 * heap) * (0.45 + 0.55 * edge);
				const float body = edge * smoothstep(0.0, -9.0, q.z - topZ);
				const float dd = length(float3(q.xy, q.z * 1.5 - 18.0)) + ((ns.g - 0.5) * 34.0 + (ns.r - 0.5) * 22.0) * saturate(front * 0.06) - front;	// < 0: already burnt
				const float left = front > 0.02 ? smoothstep(-6.0, 4.0, dd + 10.0 * (1.0 - saturate(front * 0.1))) : 1.0;
				const float ext = body * left * mist * (0.020 + 0.050 * heap);
				const float sT = exp(-ext * dt);
				// a cold sheen on the heaps, dark oily folds between them
				const float sheen = saturate((heap - 0.20) * 1.6) * saturate(0.35 + q.z / max(topZ, 1.0) * 0.75);
				float3 L = lerp(float3(0.052, 0.054, 0.040), float3(0.40, 0.41, 0.36), sheen * sheen) * (dot(day, float3(0.35, 0.45, 0.2)) * 0.65 + day * 0.35 + g_sky.rgb * 0.55);
				float3 E = 0.0;
				[branch] if (crawl > 0.5)
					L += FuelFire(0.66) * (0.55 * flicker * (0.4 + 0.9 * heap) / (1.0 + r * r / (glowR * glowR)));	// lit from inside
				[branch] if (front > 0.02)
				{
					const float shell = exp(-dd * dd * (dd > 0.0 ? 0.030 : 0.006)) * saturate(1.2 - r / Rm) * saturate(1.2 - q.z / Hm);
					E = saturate(front * 0.08) * (FuelFire(0.26 + 0.62 * ns.b * (0.5 + heap)) * (0.060 * shell) + float3(0.08, 0.24, 1.0) * (0.030 * shell * saturate(dd * 0.2)));
					L += FuelFire(0.70) * (0.9 * fresh / (1.0 + dd * dd * 0.0016));
				}
				col += T * ((1.0 - sT) * L + E * min(dt, 12.0));
				T *= sT * exp(-dot(E, 0.14) * dt);
			}
		}
		// its shadow
		if (solid)
			res.groundKeep *= 1.0 - 0.45 * mist * saturate(1.35 - pr / 100.0) * lerp(1.0, smoothstep(-20.0, 10.0, pr - front), fresh);
		// thin flames feeling their way out from the spark: worked out on two level sheets, no march
		[branch] if (crawl > 0.5)
		{
			[unroll] for (int k = 0; k < 2; ++k)
			{
				const float tj = (9.0 + 11.0 * k - O.z) / (abs(dir.z) > 0.004 ? dir.z : -0.004);
				const float3 q = O + dir * tj;
				const float r0 = length(q.xy);
				if (tj > 1.0 && tj < tEnd && r0 < 95.0)
				{
					const float4 w = g_noise.SampleLevel(g_wrap, float3(q.xy + off.xy, 31.0 * k + clock * 9.0) * 0.0075, 0);
					const float2 qw = q.xy + (w.ra - 0.5) * (6.0 + 0.32 * r0);
					const float r = max(length(qw), 0.5);
					const float4 fn = g_noise.SampleLevel(g_wrap, float3(qw / r * 0.52, r * 0.0016 + clock * 0.10 + 0.37 * k + off.x * 0.01), 0);
					const float far = crawl * (0.45 + 1.0 * fn.g);
					const float vein = abs(fn.a - 0.5) * (6.0 + 0.55 * r);
					const float line0 = exp(-vein * vein * 0.9) + 0.40 * exp(-vein * 0.9);
					const float in1 = smoothstep(far, far * 0.72, r);
					const float tip = in1 * smoothstep(far * 0.45, far * 0.95, r);
					const float live1 = saturate(0.75 + 0.6 * sin(clock * 23.0 + w.a * 9.0));
					const float3 c = lerp(FuelFire(0.62 + 0.25 * w.b) * (0.35 + 0.65 * exp(-r * 0.03)), float3(0.16, 0.42, 1.30), tip * 0.55);
					col += c * (line0 * in1 * live1 * smoothstep(0.004, 0.04, abs(dir.z)) * (k == 0 ? 0.85 : 0.55) * mist);
				}
			}
			// the spark itself
			const float3 S = float3(0.0, 0.0, 12.0);
			const float ts = dot(S - O, dir) / dot(dir, dir);
			const float3 sr = O + dir * ts - S;
			const float s2 = dot(sr, sr), core = 2.0 + 0.055 * crawl;
			if (ts < tEnd + 20.0)
				col += (float3(1.9, 1.5, 0.85) * exp(-s2 / (core * core)) + FuelFire(0.8) * 0.45 * exp(-s2 / (core * core * 12.0)) + FuelFire(0.55) * 0.35 * exp(-s2 / (120.0 + crawl * crawl * 0.5))) * flicker;
		}
	}

	// the wall of dust the pressure drives out: a low torn lip, its own few even steps through a flat slab
	float dustT = 1.0;
	float3 dustC = 0.0;
	float dustNear = 0.0;	// 1 = this side of the fire, 0 = behind it
	[branch] if (ring > 0.01)
	{
		const float hw = (15.0 + 0.075 * ringR) * (0.55 + 0.45 * ring);
		float s0, s1;
		FuelLayer(O, dir, hw * 1.25, ringR + 26.0, tEnd, s0, s1);
		const float3 A = O + dir * s0, B = O + dir * s1;
		const float ra = length(A.xy), rb = length(B.xy);
		[branch] if (s1 > s0 && max(ra, rb) > ringR - 78.0 && min(ra, rb) < ringR + 26.5)
		{
			dustNear = smoothstep(18.0, -30.0, dot(A.xy + B.xy, normalize(dir.xy + 1e-5)) * 0.5);
			const int n = 6 + (int)(6.0 * detail);	// (the same for every pixel: no pattern)
			const float dt = (s1 - s0) / n;
			const float3 day = lerp(g_sunColor.rgb, dot(g_sunColor.rgb, float3(0.35, 0.50, 0.15)), 0.45);
			[loop] for (int k = 0; k < n; ++k)
			{
				const float3 q = O + dir * (s0 + (k + lerp(0.5, jit, flatRay)) * dt);
				const float r = max(length(q.xy), 1.0);
				const float x = r - ringR;
				const float4 n0 = g_noise.SampleLevel(g_wrap, float3(q.xy / r * (170.0 + 0.45 * x), q.z * 1.2 - clock * 9.0) * (nk * 1.9) + off.yxz * 0.002, 0);
				const float tear = n0.r * 0.42 + n0.g * 0.34 + n0.b * 0.24;
				const float4 n1 = g_noise.SampleLevel(g_wrap, float3(q.xy / r * 95.0, ringR * 0.25) * nk + off.yxz * 0.002, 0);
				const float xe = x + (0.5 - tear) * 13.0 + (n1.a - 0.5) * 30.0;	// runs further here than there
				// steep outside, a long thin tail inside
				const float lip = exp(-(xe + 10.0) * (xe + 10.0) / (xe > -10.0 ? 110.0 : 420.0));
				const float zt = hw * (0.16 + 0.84 * lip) * (0.34 + 1.25 * tear) * (0.80 + 0.5 * n1.g);
				const float dens = smoothstep(5.0, -4.0, xe) * (0.10 * smoothstep(-60.0, -15.0, xe) + 0.90 * lip) * smoothstep(0.0, -0.45 * hw, q.z - zt) * smoothstep(f.R * 0.88, f.R * 1.06, r);
				if (dens > 0.003)
				{
					const float ext = dens * ring * (0.05 + 0.17 * tear);
					const float inner = smoothstep(2.0, -18.0, xe);	// the fire shines on its inner face
					const float rel = 0.12 + 1.15 * saturate((tear - 0.30) * 2.2) * saturate(0.15 + 1.1 * q.z / max(zt, 1.0));
					const float3 L = float3(0.62, 0.52, 0.40) * (day * rel * lerp(0.50, 0.9, inner) + g_sky.rgb * 0.30)
						+ float3(1.0, 0.40, 0.11) * ((0.05 + 0.95 * inner) * (0.10 + 1.3 * tear * tear) * 0.80 * heat * saturate(1.5 - max(r - f.R, 0.0) / 95.0));
					const float sT = exp(-ext * dt);
					dustC += dustT * (1.0 - sT) * L;
					dustT *= sT;
				}
			}
			// (shared out between before and behind where the two meet: no cut)
			const float nearT = pow(max(dustT, 1e-3), dustNear);
			dustC /= max(1.0 - dustT, 1e-3);
			col += T * (1.0 - nearT) * dustC;
			T *= nearT;
			dustT = dustT / nearT;
		}
	}

	const float topZ = max(f.H * 1.25, f.zp + 0.62 * f.Rp) + 16.0;
	const float lean = 0.10 + 0.32 * gone;	// the smoke leans over with the wind as it thins
	const float side = max(f.R * 1.16 + 8.0, f.Rp * 1.2 + 24.0) + lean * 60.0;
	const float3 bmn = float3(-side, -side, -3.0), bmx = float3(side, side, topZ);
	const float3 binv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
	const float3 ta = (bmn - O) * binv, tb = (bmx - O) * binv;
	const float3 tlo = min(ta, tb), thi = max(ta, tb);
	const float t0 = max(max(max(tlo.x, tlo.y), tlo.z), 0.5), t1 = min(min(min(thi.x, thi.y), thi.z), tEnd);
	[branch] if (t1 > t0 && f.R > 8.0 && gone < 0.995 && T > 0.03)
	{
		const float unit = 0.5 * (f.H + min(f.R, 2.0 * f.H));	// how thick the dome is
		const float soft = (0.055 + 0.20 * gone) * unit;
		const float minStep = max(0.070 * unit, 1.5);
		const float amp = 0.42 * unit;
		const float last = 1.0 - smoothstep(0.62, 0.985, gone);	// what is left thins to nothing before it is dropped
		const float Tin = T;
		float t = t0 + jit * 0.25 * minStep;
		[loop] for (int k = 0; k < stepsMax && t < t1 && T > 0.07 * Tin; ++k)
		{
			float3 q = O + dir * t;
			// past the dome's top on the way out: nothing more to come
			if (dir.z > 0.0 && q.z > topZ - 4.0)
				break;
			const float up = saturate(q.z / topZ);
			q.xy -= float2(0.80, 0.60) * (lean * up * up * topZ * 0.55);
			const float d0 = FuelField(f, q);
			float step = max(d0 - amp * 0.92, minStep);
			[branch] if (d0 <= amp * 0.94 + soft * 0.6)
			{
				const float r = max(length(q.xy), 1e-3);
				// the rim rolls like a smoke ring: up inside, out over the top, down outside
				const float pr0 = max(f.rc, 104.0);
				const float2 m = float2(r - pr0, q.z - f.zc);
				float sn, cs;
				sincos(roll * exp(-dot(m, m) / 5600.0) * smoothstep(0.0, 0.55, r / pr0), sn, cs);
				const float2 mr = float2(cs * m.x - sn * m.y, sn * m.x + cs * m.y);
				// and the column over the middle turns as it is drawn up
				float sw, cw;
				sincos(off.z * 0.0045 * exp(-r * r / 5200.0), sw, cw);
				const float2 qt = float2(cw * q.x - sw * q.y, sw * q.x + cw * q.y);
				float3 nq = float3(qt / r * (pr0 + mr.x), f.zc + mr.y) * g_c6[s].w;
				// it boils: the whole pattern climbs through the dome, so new billows swell out of it and swallow the old ones (all at one
				// speed, a little quicker in the middle: nothing is smeared)
				nq.z += off.z * (0.72 + 0.28 * exp(-r * r / 9000.0));
				const float3 np = (nq + float3(off.xy, 0.0)) * nk;
				const float4 n = g_noise.SampleLevel(g_wrap, np, 0);
				const float bil = n.r * 0.62 + n.g * 0.38;
				// (steeper outside: a billow stays on the dome, no loose scraps)
				float d = d0 * (d0 > 0.0 ? 1.36 + 0.5 * up : 1.0) - amp * (bil * 1.5 + n.a * 0.7 - 1.05);
				step = max(d * 0.60, minStep * 0.30);
				[branch] if (d <= soft * 2.0)
				{
					const float4 fn = g_noise.SampleLevel(g_wrap, np * 3.3 + 0.37 + float3(0.0, 0.0, off.z * nk * 1.1), 0);
					const float fine = fn.g * 0.40 + fn.b * 0.25 + fn.a * 0.35;
					d += (0.5 - fine) * 0.20 * unit;
					// torn off from below, the head last
					const float torn = saturate(gone * 1.75 - 0.75 * up);
					d += torn * unit * (0.10 + 1.25 * (1.0 - bil));
					const float dens = saturate(0.5 - d / soft * 0.5) * saturate((tEnd - t) * 0.16);	// no hard line where it meets the ground
					step = dens > 0.004 ? minStep * (1.15 - 0.80 * T) : max(d * 0.65, minStep * 0.25);	// fine steps at the surface: no pattern
					[branch] if (dens > 0.004)
					{
						const float ext = dens * dens * (15.0 / unit) * (1.0 - torn * 0.90) * last;
						// the light side of every billow
						const float4 sn4 = g_noise.SampleLevel(g_wrap, np + g_sun.xyz * (8.0 * nk), 0);
						// ... and of the whole of it, so it is round
						const float3 nrm = normalize(float3(q.xy, (q.z - 0.40 * topZ) * 0.8) + float3(0.0, 0.0, 0.01));
						const float side0 = 0.5 + 0.5 * dot(nrm, g_sun.xyz);
						const float relief = saturate(0.06 + 0.52 * side0 + (bil - sn4.r * 0.62 - sn4.g * 0.38) * 1.9 + (fine - 0.5) * 1.9);
						const float ridge = 1.0 - abs(fn.g * 2.0 - 1.0);	// thin bright veins
						const float crack = 1.0 - (bil * 0.72 + fine * 0.28);
						const float rim = smoothstep(0.55, 1.10, r / f.R);
						float hot = heat * (lerp(0.36, 1.0, smoothstep(0.26, 0.70, crack)) + 0.26 * (ridge - 0.6) + 0.12 * (relief - 0.5) - 0.16 * rim);
						// the foot of the column keeps burning while it sucks the air in
						const float base = burn * (1.0 - gone) * cover * saturate(1.25 - q.z / (0.7 * f.H + 26.0));
						hot = max(hot, base * (0.30 + 0.85 * smoothstep(0.28, 0.66, crack) + 0.22 * (ridge - 0.6)));
						// soot covers the raised billows first; the fire stays in the folds
						const float th = lerp(1.12, 0.08, cover) + 0.60 * base * saturate(crack * 2.6 - 0.75);
						const float soot = smoothstep(th - 0.13, th + 0.09, bil * 0.66 + fine * 0.34 + 0.10 * (up - 0.4) + 0.12 * rim);
						const float ember = saturate(crack * 2.5 - 0.92 - 0.35 * up) * (1.0 - gone) * saturate(0.45 + heat * 1.3);
						// oily smoke: a lit crown, a grey middle, folds that go to black
						const float fold = saturate(1.25 - 1.15 * crack);
						const float3 sun = lerp(g_sunColor.rgb, dot(g_sunColor.rgb, float3(0.35, 0.45, 0.2)), 0.55);
						const float3 sky = lerp(g_sky.rgb, dot(g_sky.rgb, 0.3333), 0.4);
						const float low = saturate(1.0 - 1.6 * up);
						const float3 smoke = g_c2[s].rgb * (sun * (0.30 + 1.50 * relief + 1.9 * relief * relief * relief) * (0.50 + 0.50 * fold) * (0.60 + 0.40 * up)
							+ sky * (0.24 + 0.50 * fold * (0.4 + 0.6 * up)))
							+ (fireLight * 0.17 + float3(0.95, 0.36, 0.08) * (0.12 * burn * (1.0 - gone) * flicker)) * (low * low * (0.35 + 1.5 * crack));
						const float3 L = lerp(FuelFire(hot), smoke, soot) + FuelFire(ember * 0.74) * soot;
						const float sT = exp(-ext * step);
						col += T * (1.0 - sT) * L;
						T *= sT;
					}
				}
			}
			t += step;
		}
		T = T <= 0.07 * Tin ? 0.0 : T;
	}
	col += T * (1.0 - dustT) * dustC;
	T *= dustT;

	const float r2 = 1.0 / max(f.R * f.R, 400.0);
	const float live = heat * heat * (1.0 - gone) * saturate(f.R * 0.02);

	// burning ground: a wide scorched patch, cracks that go on glowing, low flames that stand up from it (level sheets, the same
	// for every pixel: no pattern)
	[branch] if (solid && scorch > 0.01 && T > 0.03 && pr < 150.0)
	{
		const float3 gp = float3(P.xy + off.yx, 11.0) * nk;
		const float4 g = g_noise.SampleLevel(g_wrap, gp * 1.15, 0);
		const float4 g2 = g_noise.SampleLevel(g_wrap, gp * 2.7, 0);
		const float flat = saturate(1.0 - P.z / 14.0);
		const float area = saturate((138.0 - pr) / 62.0 + (g.r - 0.5) * 0.7);
		const float black = saturate(area * 1.5) * (0.62 + 0.38 * g2.r) * flat;
		res.groundKeep *= 1.0 - 0.74 * scorch * black;
		const float vein = abs(g2.a - 0.5) * 2.0;
		const float glow = saturate(1.0 - vein * 6.0) * smoothstep(0.36, 0.66, g.g + 0.25 * area - 0.12) * area * flat;
		col += T * glow * FuelFire(0.18 + 0.52 * saturate(burn + 0.55 * scorch) * (0.75 + 0.25 * sin(clock * 3.0 + g.a * 30.0))) * scorch * 0.8;
		[branch] if (burn > 0.01)
		{
			// each flame is a tongue on a surface that leans back from its foot: fine steps, cut to what the ray can see
			const int n = 8 + (int)(9.0 * detail);
			const float hf = 25.0;
			float ta, tz;
			FuelLayer(O, dir, hf, 126.0, tEnd, ta, tz);
			const float dt = (tz - ta) / n;
			[loop] for (int j = 0; j < n && dt > 0.0; ++j)
			{
				const float3 q = O + dir * (ta + (j + lerp(0.5, jit, flatRay)) * dt);
				const float4 pn = g_noise.SampleLevel(g_wrap, float3(q.xy + off.yx, 11.0) * (nk * 1.7), 0);
				const float pool = smoothstep(0.50, 0.70, pn.g * 0.40 + pn.a * 0.70) * saturate((124.0 - length(q.xy)) / 50.0);	// scattered pools
				[branch] if (pool > 0.01)
				{
					const float4 fl = g_noise.SampleLevel(g_wrap, float3(q.xy, q.z * 0.30 - clock * 17.0) * 0.022, 0);
					const float body = fl.r * 0.80 + fl.g * 0.42 + pool * 0.45 - 0.70 - q.z * 0.027 - 0.45 * (1.0 - burn);
					const float a = smoothstep(0.0, 0.40, body) * pool;
					const float sT = exp(-a * dt * 0.16);
					col += T * (1.0 - sT) * 1.25 * FuelFire(0.40 + 0.70 * saturate(body * 1.5) - 0.012 * q.z);
					T *= lerp(1.0, sT, 0.8);
				}
			}
		}
	}

	// the fire's own light in the air, on the ground and on everything standing there
	const float3 C = float3(0.0, 0.0, 0.45 * f.H);
	const float along = dot(C - O, dir) / dot(dir, dir);
	const float3 nr = O + dir * max(along, 0.0) - C;
	const float b2 = dot(nr, nr);
	const float win = saturate(1.0 - b2 / (reach * reach));
	const float vis = saturate((tEnd - (along - f.R)) / (1.5 * f.R));
	col += (fireLight * (live * (0.075 * exp(-b2 * r2 * 0.9) + 0.035 / (1.0 + b2 * r2)))
		+ float3(1.0, 0.60, 0.24) * (flash * (0.42 * exp(-b2 * r2 * 1.2) + 0.12 * win))) * (win * win * vis);
	[branch] if (solid && T > 0.02)
	{
		const float gw = saturate(1.0 - dot(P, P) / (reach * reach));
		const float away = max(pr - 0.75 * f.R, 0.0) / (0.60 * f.R + 26.0);
		const float glow = gw * (live * 0.95 + flash * 0.7 + burn * 0.62 * flicker) / (1.0 + away * away);
		const float early = mist > 0.004 ? mist * gw * (0.6 * fresh / (1.0 + pow(max(pr - front, 0.0) / 28.0, 2.0)) + (crawl > 0.5 ? (1.0 - fresh) * 0.35 * flicker / (1.0 + pr * pr / (200.0 + crawl * crawl)) : 0.0)) : 0.0;
		// (raised only so far: what stands there keeps its own markings, the rest comes as orange)
		const float lift = glow + early;
		res.groundKeep *= 1.0 + 0.40 * lift / (0.50 + lift);
		// (in the dark there is little of the ground's own colour to raise)
		const float darkness = saturate(1.0 - dot(g_sunColor.rgb, float3(0.35, 0.45, 0.20)) * 1.6);
		col += T * float3(0.150, 0.050, 0.005) * (lift * (1.0 + 3.0 * darkness));
	}
	[branch] if (burn > 0.01 && b2 < 270.0 * 270.0)	// (sparks fly within 170 of the middle, 200 up)
		col += FuelEmbers(O, dir, tEnd, 90.0 + 110.0 * cover, saturate(burn * 1.5)) * (0.35 + 0.65 * T);

	// the pressure wave: a thin shell of squeezed air
	if (g_c4[s].w > 0.0)
	{
		const float Ra = 1.0 / g_c4[s].w, Ri = Ra * 0.955;
		const float strength = 0.55 * saturate(1.0 - Ra / 330.0);
		const float A = dot(dir, dir), B = dot(O, dir), c0 = dot(O, O);
		const float da = B * B - A * (c0 - Ra * Ra), di = B * B - A * (c0 - Ri * Ri);
		if (da > 0.0)
		{
			const float sa = sqrt(da), si = sqrt(max(di, 0.0));
			const float outer = max(min((-B + sa) / A, tEnd) - (-B - sa) / A, 0.0);
			const float inner = di > 0.0 ? max(min((-B + si) / A, tEnd) - (-B - si) / A, 0.0) : 0.0;
			const float a = saturate((outer - inner) / (0.62 * Ra)) * strength;
			col = col * (1.0 - a * 0.5) + a * 0.45 * (g_sunColor.rgb * 0.7 + g_sky.rgb * 0.5 + fireLight * 0.35);
			T *= 1.0 - 0.45 * a;
		}
	}
	res.col = col * opacity;
	res.cover = (1.0 - T) * opacity;
	res.groundKeep = lerp(1.0, res.groundKeep, opacity);
	return res;
}

CloudOut ps_fuelair(CloudVertex input)
{
	const uint s = input.cloud;
	const float2 q = input.position.xy;
	const MarchResult m = FuelAir(s, q * g_low.xy, g_lowDepth.Load(int3(int2(q), 0)), Jitter(q), g_c8[s].w > 0.0 ? g_c8[s].w : g_right.w);
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	const float keep = (1.0 - m.cover) * m.groundKeep;
	CloudOut o;
	o.colour = float4(m.col, 0.0);
	o.keep = float4(keep, keep, keep, keep);
	return o;
}

#include "clouds_napalm.hlsli"
#include "clouds_alpha.hlsli"

float4 ps_upsample(FullVertex input) : SV_Target0
{
	const float2 px = input.position.xy;
	const float tFull = SceneT(int2(px));
	const float2 u = px / g_low.xy - 0.5;
	const int2 i0 = (int2)floor(u);
	const float2 f = u - (float2)i0;
	const int2 lim = int2(g_low2.yz) - 1;
	float4 c[4];
	float rel[4];
	float best = 1e30;
	int bestK = 0;
	[unroll] for (int k = 0; k < 4; ++k)
	{
		const int2 t = clamp(i0 + int2(k & 1, k >> 1), 0, lim);
		c[k] = g_lowCloud.Load(int3(t, 0));
		const float d = g_lowDepth.Load(int3(t, 0));
		rel[k] = abs(d - tFull) / max(min(d, tFull), 1.0);
		if (rel[k] < best)
		{
			best = rel[k];
			bestK = k;
		}
	}
	const float worst = max(max(rel[0], rel[1]), max(rel[2], rel[3]));
	float4 r;
	if (worst < 0.04)
		r = lerp(lerp(c[0], c[1], f.x), lerp(c[2], c[3], f.x), f.y);
	else
		r = c[bestK];
	if (abs(r.a - 1.0) <= 0.0005 && dot(r.rgb, 1.0) < 0.0003)
		discard;
	return r;
}
