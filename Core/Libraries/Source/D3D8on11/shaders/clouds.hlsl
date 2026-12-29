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

CloudVertex vs_main(uint id : SV_VertexID)
{
	static const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1) };
	const uint s = id / 6;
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
};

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
		const float wall = length(float2(r - b.Rs, q.z * 1.9)) - w;
		const float skirt = max(r - b.Rs, abs(q.z) - 0.055 * b.Rs);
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
	const float3 C = float3(0.0, 0.0, b.zb);
	const float tEndAll = tScene * lenW;	// world units along dir

	// the solid cloud's own box
	const float side = max(b.Rb * 1.45, b.ring > 0.01 ? b.Rs * 1.3 : 0.0);
	const float3 mn = float3(-side, -side, -4.0), mx = float3(side, side, b.zb + b.Rb * max(b.flat, 0.4) * 1.3);
	const float3 inv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
	const float3 ta = (mn - O) * inv, tb = (mx - O) * inv;
	const float3 lo = min(ta, tb), hi = max(ta, tb);
	const float t0 = max(max(max(lo.x, lo.y), lo.z), 0.5), t1 = min(min(min(hi.x, hi.y), hi.z), tEndAll);

	float T = 1.0;
	float3 col = 0.0;
	const float3 fire = FireColour(b.heat);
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
			const float amp = (part > 1.5 ? 0.24 : (part > 0.5 ? 0.16 : 0.30)) * b.Rb;
			float step = max(d0 - amp, minStep);
			[branch] if (d0 <= amp + soft)
			{
			// the billows roll: up through the middle, outwards and down on the outside
			const float r = length(q.xy);
			const float roll = part > 1.5 ? 0.0 : saturate(1.2 - r / b.Rb) * 2.0 - 0.7;
			float3 nq = q + float3(off.xy, off.z * roll);
			if (part > 1.5)
				nq.xy = q.xy * (2.2 * b.Rb / max(b.Rs, 1.0)) + off.xy;	// the ring's dust spreads out with it
			const float3 np = nq * nk;
			const float4 n = g_noise.SampleLevel(g_wrap, np, 0);
			const float bil = n.r * 0.75 + n.g * 0.25;
			float d = d0 - amp * (bil * 2.0 - 0.95);
			step = max(d * 0.6, minStep);
			[branch] if (d <= soft * 1.6)
			{
			const float4 fn = g_noise.SampleLevel(g_wrap, np * 3.1 + 0.37, 0);
			const float fine = fn.g * 0.65 + fn.b * 0.35;
			d += (0.5 - fine) * 0.16 * b.Rb;
			// it goes by being eaten into wisps, not by fading as a flat sheet
			d += b.gone * b.Rb * (0.15 + 0.75 * (1.0 - bil));
			const float dens = saturate(0.5 - d / soft * 0.5);
			step = dens > 0.004 ? minStep : max(d * 0.6, minStep * 0.6);
			[branch] if (dens > 0.004)
			{
				float ext = dens * dens * (5.5 / b.Rb) * 4.0;
				if (part > 1.5)
					ext *= 0.30 * b.ring;
				ext *= (1.0 - b.gone) * (1.0 - 0.6 * b.gone);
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
				h *= saturate(b.heat * 9.0);
				// embers: the deepest cracks keep glowing dark red until it breaks up
				h = max(h, (crack * 1.5 - 0.62) * (1.0 - b.gone) * (part > 1.5 ? 0.0 : 0.85));
				// light on the smoke: sun and sky (one look at the shape towards the sun), and the fire's own
				float dum;
				const float sd = BlastField(b, q + g_sun.xyz * (0.30 * b.Rb), dum);
				const float sun = saturate(0.35 + (sd + amp * (0.5 - bil) * 1.6) / (0.42 * b.Rb));
				const float3 cv = q - C;
				const float dist = length(cv) / b.Rb;
				const float glowAt = part > 1.5 ? 1.0 / (0.35 + 0.42 * dist * dist) : 0.35;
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

/// A BLAST in the small picture (its own shader: far shorter than the march's)
CloudOut ps_blast(CloudVertex input)
{
	const uint s = input.cloud;
	const float2 q = input.position.xy;
	const float tScene = g_lowDepth.Load(int3(int2(q), 0));
	const MarchResult m = Blast(s, q * g_low.xy, tScene, Jitter(q), 14 + (int)(g_right.w * 0.25));
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	const float keep = (1.0 - m.cover) * m.groundKeep;
	CloudOut o;
	o.colour = float4(m.col, 0.0);
	o.keep = float4(keep, keep, keep, keep);
	return o;
}

// ---------------------------------------------------------------------------------------------------------------------
// FUEL AIR BOMB (shape 6, W3DRemasterFuelAirMath.h): the fuel mist hangs, a flame front runs out through it, the whole mist burns as
// one low rolling dome of liquid fire, which is then sucked in and up into dark oily smoke over burning ground. The same small
// picture and budget as the BLAST above. Constants: c7 = dome radius, dome height (x 100), heat, smoke cover; c8.xy = dust wall
// radius (x 100), dissolved 0..1; c3 = flash, dust, mist, roll of the rim (radians); c4 = flame front radius, plume height, plume
// radius (x 10), 1 / pressure shell radius; c5 = ground slope x, y, burning ground; c6.w = stretch of the billows.

/// Burning fuel (HDR) at 0..1: dark red, orange, amber, pale yellow; never white
float3 FuelFire(float h)
{
	h = saturate(h);
	const float3 c = float3(1.0, 0.055 + h * (0.20 + 0.52 * h), 0.01 + 0.30 * h * h * h * h);
	return c * (0.10 * h + 2.1 * h * h);
}

struct FuelShape
{
	float R, H, Rp, zp, Rs, ring, rc, zc, tube;
};

float FuelField(FuelShape f, float3 q, out float part)
{
	const float r = length(q.xy);
	const float2 e = float2(r, q.z - 0.18 * f.H);
	const float2 ax = float2(f.R, f.H);
	const float k0 = length(e / ax);
	float d = k0 * (k0 - 1.0) / max(length(e / (ax * ax)), 1e-4);
	d = SMin(d, length(float2(r - f.rc, q.z - f.zc)) - f.tube, 0.45 * f.tube);
	// what is drawn in and up: a leaning-in column, widest at its head
	const float hz = saturate((q.z - 10.0) / max(f.zp - 10.0, 1.0));
	d = SMin(d, length(float2(r, (q.z - lerp(10.0, f.zp, hz)) * 0.85)) - f.Rp * (0.60 + 0.40 * hz), 0.9 * f.Rp);
	part = 0.0;
	if (f.ring > 0.01)
	{
		// the dust wall: a low curling lip, thin behind it
		const float w = 4.0 + 0.045 * f.Rs;
		const float wall = length(float2((r - f.Rs) * 0.75, q.z - 0.5 * w)) - w;
		if (wall < d)
		{
			part = 1.0;
			d = wall;
		}
	}
	return d;
}

/// Sparks blown up from the fire: three sheets of cells facing the camera
float3 FuelEmbers(float3 O, float3 dir, float tEnd, float top, float amount)
{
	float3 sum = 0.0;
	[unroll] for (int i = 0; i < 3; ++i)
	{
		const float dn = max(dot(dir, g_fwd.xyz), 0.2);
		const float t = (dot(float3(0.0, 0.0, 35.0) - O, g_fwd.xyz) + (i - 1) * 48.0) / dn;
		const float3 p = O + dir * t;
		const float size = 13.0 + 5.0 * i;
		float2 u = float2(dot(p, g_right.xyz), dot(p, g_up.xyz) - g_camPos.w * (26.0 + 11.0 * i));
		u.x += 5.0 * sin(u.y * 0.045 + i * 2.1) + 2.5 * sin(u.y * 0.13 + i);
		const float2 cell = floor(u / size);
		const float2 rnd = frac(sin(float2(dot(cell, float2(127.1, 311.7)), dot(cell, float2(269.5, 183.3))) + i * 17.0) * 43758.5453);
		const float2 v = u - (cell + 0.25 + 0.5 * rnd) * size;
		const float on = step(0.60, frac(rnd.x * 7.31 + rnd.y * 3.7));
		const float flick = 0.55 + 0.45 * sin(g_camPos.w * (7.0 + 9.0 * rnd.x) + rnd.y * 40.0);
		const float r = length(p.xy);
		const float win = saturate(1.3 - r / 130.0) * saturate(p.z * 0.1) * saturate((top - p.z) / 60.0) * (t < tEnd ? 1.0 : 0.0);
		sum += FuelFire(0.55 + 0.4 * rnd.y) * (on * flick * win * exp(-dot(v * float2(1.0, 0.62), v * float2(1.0, 0.62)) * (1.6 + 2.5 * rnd.x)));
	}
	return sum * amount;
}

MarchResult FuelAir(uint s, float2 px, float tScene, float jit, int stepsMax)
{
	MarchResult res;
	res.groundKeep = 1.0;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D);
	const float2 slope = g_c5[s].xy;
	// everything relative to the foot, the ground's slope taken out
	float3 O = g_camPos.xyz - g_c0[s].xyz;
	O.z -= dot(O.xy, slope);
	float3 dir = D / lenW;
	dir.z -= dot(dir.xy, slope);
	const float reach = g_c0[s].w, opacity = g_c1[s].w;
	const float heat = g_c7[s].z, cover = g_c7[s].w, gone = saturate(g_c8[s].y);
	const float flash = g_c3[s].x, mist = g_c3[s].z, roll = g_c3[s].w, burn = g_c5[s].z, front = g_c4[s].x * 10.0;
	const float clock = g_camPos.w;
	FuelShape f;
	f.R = max(g_c7[s].x * 100.0, 1.0);
	f.H = max(g_c7[s].y * 100.0, 1.0);
	f.zp = g_c4[s].y * 10.0;
	f.Rp = g_c4[s].z * 10.0;
	f.Rs = g_c8[s].x * 100.0;
	f.ring = g_c3[s].y;
	f.tube = 0.36 * f.H + 0.05 * f.R;
	f.rc = max(f.R - 0.75 * f.tube, 1.0);
	f.zc = 0.75 * f.tube;
	const float tEnd = tScene * lenW;
	const float nk = g_c2[s].w * 0.25;
	const float3 off = g_c6[s].xyz;

	float T = 1.0;
	float3 col = 0.0;
	const float3 fireLight = FuelFire(heat * 0.62) * float3(1.0, 0.80, 0.62);

	// the hanging mist and the flame front running out through it (its own few even steps: thin and soft)
	[branch] if (mist > 0.004)
	{
		const float Rm = 104.0, Hm = 40.0;
		const float3 mn = float3(-Rm, -Rm, 0.0), mx = float3(Rm, Rm, Hm);
		const float3 inv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
		const float3 a = (mn - O) * inv, b = (mx - O) * inv;
		const float3 lo = min(a, b), hi = max(a, b);
		const float m0 = max(max(max(lo.x, lo.y), lo.z), 0.5), m1 = min(min(min(hi.x, hi.y), hi.z), tEnd);
		[branch] if (m1 > m0)
		{
			const int n = 12;
			const float dt = (m1 - m0) / n;
			[loop] for (int k = 0; k < n; ++k)
			{
				const float3 q = O + dir * (m0 + (k + jit) * dt);
				const float4 ns = g_noise.SampleLevel(g_wrap, float3(q.xy + off.xy, q.z * 1.6 - clock * 3.0) * (nk * 1.3) + float3(0.012, 0.008, 0.0) * clock, 0);
				const float r = length(q.xy);
				const float body = saturate(1.35 - length(float2(r / Rm, q.z / Hm)) * 1.35) * smoothstep(0.30, 0.75, ns.r * 0.7 + ns.g * 0.3);
				const float dd = length(float3(q.xy, q.z * 1.5 - 18.0)) + (ns.g - 0.5) * 34.0 + (ns.r - 0.5) * 22.0 - front;	// < 0: already burnt
				const float left = front > 0.5 ? smoothstep(-6.0, 4.0, dd) : 1.0;
				const float ext = body * left * mist * 0.085;
				const float sT = exp(-ext * dt);
				float3 L = g_c2[s].rgb * float3(3.2, 2.7, 1.55) * (g_sunColor.rgb * 0.75 + g_sky.rgb * 0.5);
				float3 E = 0.0;
				[branch] if (front > 0.5)
				{
					const float shell = exp(-dd * dd * (dd > 0.0 ? 0.030 : 0.006)) * saturate(1.2 - r / Rm) * saturate(1.2 - q.z / Hm);
					E = FuelFire(0.62 + 0.35 * ns.b) * (0.085 * shell) + float3(0.10, 0.28, 1.0) * (0.030 * shell * saturate(dd * 0.2));
					L += FuelFire(0.75) * (1.6 / (1.0 + dd * dd * 0.0016));
				}
				col += T * ((1.0 - sT) * L + E * min(dt, 12.0));
				T *= sT * exp(-dot(E, 0.12) * dt);
			}
		}
	}

	const float topZ = max(f.H * 1.25, f.zp + f.Rp) + 14.0;
	const float side = max(f.R * 1.16 + 8.0, f.Rp + 24.0);
	const float3 bmn = float3(-side, -side, -3.0), bmx = float3(side, side, topZ);
	const float3 binv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
	const float3 ta = (bmn - O) * binv, tb = (bmx - O) * binv;
	const float3 tlo = min(ta, tb), thi = max(ta, tb);
	float t0 = max(max(max(tlo.x, tlo.y), tlo.z), 0.5), t1 = min(min(min(thi.x, thi.y), thi.z), tEnd);
	[branch] if (f.ring > 0.01)
	{
		// the dust wall is wide but low: only the rays through its own flat box look for it
		const float w = f.Rs * 1.07 + 14.0, wz = 20.0 + 0.08 * f.Rs;
		const float3 da = (float3(-w, -w, -3.0) - O) * binv, db = (float3(w, w, wz) - O) * binv;
		const float3 dlo = min(da, db), dhi = max(da, db);
		const float d0 = max(max(max(dlo.x, dlo.y), dlo.z), 0.5), d1 = min(min(min(dhi.x, dhi.y), dhi.z), tEnd);
		if (d1 > d0)
		{
			const bool both = t1 > t0;
			t0 = both ? min(t0, d0) : d0;
			t1 = both ? max(t1, d1) : d1;
		}
	}
	[branch] if (t1 > t0 && (f.R > 8.0 || f.ring > 0.01))
	{
		const float unit = 0.5 * (f.H + min(f.R, 2.0 * f.H));	// how thick the dome is
		const float soft = (0.055 + 0.20 * gone) * unit;
		const float minStep = max(0.070 * unit, 1.5);
		float t = t0 + jit * 0.5 * minStep;
		[loop] for (int k = 0; k < stepsMax && t < t1 && T > 0.04; ++k)
		{
			const float3 q = O + dir * t;
			float part;
			const float d0 = FuelField(f, q, part);
			const float amp = part > 0.5 ? 13.0 : 0.42 * unit;
			// past the dome's top on the way out: nothing more to come
			if (dir.z > 0.0 && q.z > topZ - 4.0)
				break;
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
				sincos(off.z * 0.010 * exp(-r * r / 5200.0), sw, cw);
				const float2 qt = float2(cw * q.x - sw * q.y, sw * q.x + cw * q.y);
				float3 nq = float3(qt / r * (pr0 + mr.x), f.zc + mr.y) * g_c6[s].w;
				nq.z += off.z * exp(-r * r / 9000.0);
				if (part > 0.5)
					nq = float3(q.xy / r * (150.0 + 0.40 * (r - f.Rs)), q.z * 1.3 + clock * 5.0) * 1.5;	// streaks blown outwards
				const float3 np = (nq + float3(off.xy, 0.0)) * nk;
				const float4 n = g_noise.SampleLevel(g_wrap, np, 0);
				const float bil = n.r * 0.62 + n.g * 0.38;
				// (steeper outside: a billow stays on the dome, no loose scraps)
				float d = (part > 0.5 ? d0 : d0 * (d0 > 0.0 ? 1.22 : 1.0)) - amp * (part > 0.5 ? bil * 2.4 - 1.05 : bil * 1.5 + n.a * 0.7 - 1.05);
				step = max(d * 0.60, minStep * 0.35);
				[branch] if (d <= soft * 2.0)
				{
					const float4 fn = g_noise.SampleLevel(g_wrap, np * 3.3 + 0.37 + float3(0.0, 0.0, -0.05 * clock), 0);
					const float fine = fn.g * 0.6 + fn.b * 0.4;
					d += (0.5 - fine) * (part > 0.5 ? 6.0 : 0.20 * unit);
					d += gone * unit * (0.10 + 1.15 * (1.0 - bil));
					float dens = saturate(0.5 - d / soft * 0.5) * saturate((tEnd - t) * 0.16);	// no hard line where it meets the ground
					step = dens > 0.004 ? minStep * (1.15 - 0.76 * T) : max(d * 0.65, minStep * 0.30);	// fine steps at the surface: no pattern
					[branch] if (dens > 0.004)
					{
						float3 L;
						float ext;
						[branch] if (part > 0.5)
						{
							ext = dens * (0.010 + 0.190 * fine * fine * bil) * f.ring * smoothstep(-34.0, 4.0, r - f.Rs);
							const float away = max(r - f.R, 0.0) / 60.0;
							const float3 dust = float3(0.66, 0.58, 0.46);
							// (the light's colour mostly taken out: blue moonlight made it glow like gas)
							const float3 day = lerp(g_sunColor.rgb, dot(g_sunColor.rgb, float3(0.35, 0.50, 0.15)), 0.75) * (0.15 + 0.95 * fine * bil * 1.5)
								+ dot(g_sky.rgb, 0.3333) * 0.40;
							L = dust * (day + fireLight * (0.30 / (1.0 + away * away)));
						}
						else
						{
							ext = dens * dens * (15.0 / unit) * (1.0 - gone * 0.92);
							// the light side of every billow
							const float4 sn4 = g_noise.SampleLevel(g_wrap, np + g_sun.xyz * (7.0 * nk), 0);
							const float relief = saturate(0.42 + (bil - sn4.r * 0.62 - sn4.g * 0.38) * 3.0 + (fine - 0.5) * 1.1);
							const float up = saturate(q.z / topZ);
							const float ridge = 1.0 - abs(fn.g * 2.0 - 1.0);	// thin bright veins
							const float crack = 1.0 - (bil * 0.60 + fine * 0.40);
							const float rim = smoothstep(0.55, 1.10, r / f.R);
							float hot = heat * (lerp(0.40, 1.0, smoothstep(0.26, 0.70, crack)) + 0.24 * (ridge - 0.6) + 0.18 * (relief - 0.5) - 0.16 * rim);
							// the foot of the column keeps burning while it sucks the air in
							const float base = burn * (1.0 - gone) * cover * saturate(1.25 - q.z / (0.7 * f.H + 26.0));
							hot = max(hot, base * (0.30 + 0.85 * smoothstep(0.28, 0.66, crack) + 0.22 * (ridge - 0.6)));
							// soot covers the raised billows first; the fire stays in the folds
							const float th = lerp(1.12, 0.08, cover) + 0.60 * base * saturate(crack * 2.6 - 0.75);
							const float soot = smoothstep(th - 0.13, th + 0.09, bil * 0.66 + fine * 0.34 + 0.10 * (up - 0.4) + 0.12 * rim);
							const float ember = saturate(crack * 2.5 - 0.92 - 0.35 * up) * (1.0 - gone) * saturate(0.45 + heat * 1.3);
							const float3 smoke = g_c2[s].rgb * (g_sunColor.rgb * (relief * relief * 2.2) + g_sky.rgb * (0.22 + 0.50 * up)
								+ (fireLight * (0.8 + 1.8 * crack) + float3(0.95, 0.40, 0.10) * (burn * (1.0 - gone))) * pow(1.0 - 0.75 * up, 2.0));
							L = lerp(FuelFire(hot), smoke, soot) + FuelFire(ember * 0.74) * soot;
						}
						const float sT = exp(-ext * step);
						col += T * (1.0 - sT) * L;
						T *= sT;
					}
				}
			}
			t += step;
		}
	}
	T = T <= 0.04 ? 0.0 : T;

	const float r2 = 1.0 / max(f.R * f.R, 400.0);
	const float live = heat * heat * (1.0 - gone) * saturate(f.R * 0.02);
	const float3 P = O + dir * tEnd;
	const float pr = length(P.xy);
	const bool solid = tScene < 1e8;

	// burning ground: scorched earth, low flames that stand up from it (a few samples up the ray)
	[branch] if (solid && burn > 0.01 && T > 0.03 && pr < 135.0)
	{
		const float area = saturate((128.0 - pr) / 60.0);
		const float4 g = g_noise.SampleLevel(g_wrap, float3(P.xy + off.yx, 11.0) * (nk * 1.15), 0);
		res.groundKeep *= 1.0 - 0.55 * saturate(burn * 1.4) * area * saturate(0.35 + g.r) * saturate(1.0 - P.z / 14.0);
		const float down = min(dir.z, -0.15);
		[loop] for (int j = 0; j < 6; ++j)
		{
			const float z = 0.5 + (j + jit * 0.8) * 3.7;
			const float tj = (z - O.z) / down;
			if (tj < tEnd)
			{
				const float3 q = O + dir * tj;
				const float4 pn = g_noise.SampleLevel(g_wrap, float3(q.xy + off.yx, 11.0) * (nk * 1.7), 0);
				const float patch = smoothstep(0.46, 0.68, pn.g * 0.55 + pn.a * 0.55) * area;	// scattered pools, none past the blast
				const float4 fl = g_noise.SampleLevel(g_wrap, float3(q.xy, q.z * 0.30 - clock * 19.0) * 0.030, 0);
				const float tongue = saturate((fl.r * 0.80 + fl.g * 0.40 + patch * 0.40 - 0.70 - z * 0.034) * 4.5) * patch;
				const float a = saturate(tongue * burn);
				col += T * a * 0.60 * FuelFire(0.50 + 0.42 * tongue - 0.014 * z);
				T *= 1.0 - 0.45 * a;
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
	col += (fireLight * (live * (0.13 * exp(-b2 * r2 * 0.9) + 0.05 / (1.0 + b2 * r2)))
		+ float3(1.0, 0.72, 0.38) * (flash * (0.9 * exp(-b2 * r2 * 1.2) + 0.25 * win))) * (win * win * vis);
	[branch] if (solid && T > 0.02)
	{
		const float gw = saturate(1.0 - dot(P, P) / (reach * reach));
		const float away = max(pr - 0.75 * f.R, 0.0) / (0.55 * f.R + 20.0);
		const float lit = gw * (live * 1.35 + flash * 1.6 + burn * 0.22) / (1.0 + away * away);
		const float early = front > 0.5 ? mist * 0.8 * gw / (1.0 + pow(max(pr - front, 0.0) / 28.0, 2.0)) : 0.0;
		res.groundKeep *= 1.0 + lit + early;
		// (in the dark there is little of the ground's own colour to raise)
		const float darkness = saturate(1.0 - dot(g_sunColor.rgb, float3(0.35, 0.45, 0.20)) * 1.6);
		col += T * float3(0.085, 0.034, 0.006) * ((lit + early) * (1.0 + 2.2 * darkness));
	}
	if (burn > 0.01)
		col += FuelEmbers(O, dir, tEnd, 90.0 + 110.0 * cover, 1.25 * saturate(burn * 1.5) * (0.35 + 0.65 * T));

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
	const MarchResult m = FuelAir(s, q * g_low.xy, g_lowDepth.Load(int3(int2(q), 0)), Jitter(q), 16 + (int)(g_right.w * 0.28));
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	const float keep = (1.0 - m.cover) * m.groundKeep;
	CloudOut o;
	o.colour = float4(m.col, 0.0);
	o.keep = float4(keep, keep, keep, keep);
	return o;
}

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
