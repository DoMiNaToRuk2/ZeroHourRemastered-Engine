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

// EMP BOMB (part of clouds.hlsl: a BLAST with churn 6; W3DRemasterEmpMath.h sets it up). A short blue-white flash, a pulse of light
// that runs out over the ground, the units and the buildings to the bomb's real reach, a low bubble of energy with lightning crawling
// down it, and forked lightning over everything inside. No marching: the bubble is met by sums, the lightning is made of
// broken lines worked out from hashes, and everything on the solid scene is placed by the scene's own depth, so nothing has a cut edge.

float EmpHash(float2 p)
{
	const float3 q = frac(p.xyx * float3(0.1031, 0.1030, 0.0973));
	const float3 r = q + dot(q, q.yzx + 33.33);
	return frac((r.x + r.y) * r.z);
}

/// A broken line: x: -1..1 along x, with a kink at every whole number, y: how steep it is there
float2 EmpZigzag(float x, float row)
{
	const float i = floor(x);
	const float a = EmpHash(float2(i, row)), b = EmpHash(float2(i + 1.0, row));
	return float2(lerp(a, b, x - i) * 2.0 - 1.0, (b - a) * 2.0);
}

/// Lightning running outwards from the middle: turn = the direction (0..1 round), r = how far out (world units), reach = how far it
/// may go, count = bolts all round, hop = the moment (whole number), want = half width (world units), small = one small pixel there:
/// a line is never thinner than the picture can show (it would break up into dots), only weaker.
/// x: the white-hot line, y: the glow round it
float2 EmpBolts(float turn, float r, float reach, float count, float hop, float want, float small)
{
	const float cell = turn * count;
	const float id = floor(cell);
	const float row = id * 7.0 + hop * 13.0;
	const float wide = r * 6.2831853 / count;	// the room between two bolts here
	const float h0 = EmpHash(float2(row, 3.1)), h1 = EmpHash(float2(row, 8.7)), h2 = EmpHash(float2(row, 5.3));
	const float goes = reach * (0.45 + 0.55 * h1);
	const float sway = min(0.34 * wide, 15.0);
	const float thin = max(want, small * 1.35), weak = 0.35 + 0.65 * saturate(want / thin);
	const float detail = saturate(1.9 - 1.5 * small);	// the finest kinks only where the picture can show them
	const float2 z1 = EmpZigzag(r * 0.055, row), z2 = EmpZigzag(r * 0.17, row + 1.0), z3 = EmpZigzag(r * 0.46, row + 2.0) * detail;
	const float mid = (0.5 + 0.22 * (h0 - 0.5));
	const float path = mid * wide + sway * (0.62 * z1.x + 0.30 * z2.x + 0.12 * z3.x);
	const float at = (cell - id) * wide;
	const float lean = sway * (0.62 * 0.055 * z1.y + 0.30 * 0.17 * z2.y + 0.12 * 0.46 * z3.y);
	const float taper = saturate((goes - r) / (0.30 * reach));
	const float lit = step(0.30, h2) * (0.45 + 0.8 * h0) * weak;	// not every bolt burns at every moment
	const float d = abs(at - path) / (thin * sqrt(1.0 + lean * lean));	// straight across the line, however steep it runs
	float2 v = float2(exp(-d * d), 1.0 / (1.0 + d * d * 0.030)) * (taper * lit);
	// a branch leaves it part of the way out
	const float from = goes * (0.22 + 0.40 * h2);
	const float side = h1 > 0.5 ? 1.0 : -1.0;
	const float2 z4 = EmpZigzag(r * 0.21, row + 4.0);
	const float fork = path + side * min((r - from) * 0.42, 0.40 * wide) + 0.35 * sway * z4.x * saturate((r - from) * 0.1);
	const float leanF = lean + side * 0.42 + 0.35 * sway * 0.21 * z4.y;
	const float e = abs(at - fork) / (thin * sqrt(1.0 + leanF * leanF));
	const float grow = saturate((r - from) * 0.25) * saturate((goes * 0.92 - r) / (0.25 * reach));
	v = max(v, float2(exp(-e * e) * 0.55, 0.45 / (1.0 + e * e * 0.030)) * (grow * lit));
	// the glow ends softly before the next bolt's room begins (no seam between two)
	const float edge = saturate(min(cell - id, 1.0 - (cell - id)) * 7.0);
	return v * float2(1.0, edge);
}

MarchResult Emp(uint s, float2 px, float tScene, float jit)
{
	MarchResult res;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D);
	const float3 dir = D / lenW;
	const float3 O = g_camPos.xyz - g_c0[s].xyz;	// everything relative to the point on the ground
	const float reach = g_c0[s].w, opacity = g_c1[s].w;
	const float full = g_c7[s].x * reach, front = g_c7[s].y * reach, Rb = g_c7[s].z * reach, age = g_c7[s].w;
	const float front2 = g_c8[s].x * reach, wave2 = g_c8[s].y;
	const float flash = g_c2[s].x, core = g_c2[s].y, shell = g_c2[s].z;
	const float bolts = g_c3[s].x, air = g_c3[s].y, dim = g_c3[s].z;
	const float wave = g_c4[s].x, edge = g_c4[s].y, ripples = g_c4[s].z;
	const float3 off = g_c6[s].xyz;
	const float3 blue = float3(0.05, 0.36, 1.0), violet = float3(0.30, 0.18, 1.0), ice = float3(0.52, 0.82, 1.0);
	const float tEnd = tScene * lenW;
	const float nk = 1.0 / 92.0;
	const float pixel = tEnd < 1e6 ? length(g_k.x * g_right.xyz) * g_low.x * tScene : 1.0;	// one small pixel in world units there

	float3 col = 0.0;
	float T = 1.0, lit = 0.0;
	// the lightning jumps to new places about a dozen times a second; each stroke is bright at once and dies down
	const float beat = age * 13.0 + EmpHash(float2(off.x, 1.7));
	const float hop = floor(beat), fade = 1.0 - 0.72 * frac(beat);
	const float hopB = floor(beat * 0.71 + 0.4), fadeB = 1.0 - 0.72 * frac(beat * 0.71 + 0.4);

	// --- everything solid: ground, units, buildings, by where the ray really hits them
	[branch] if (tScene < 1e8)
	{
		const float3 P = O + dir * tEnd;
		const float pr = length(float3(P.xy, P.z * 0.6));
		[branch] if (pr < full * 1.35)
		{
			const float4 n = g_noise.SampleLevel(g_wrap, P * (nk * 1.05) + off * 0.017 + float3(0.0, 0.0, age * 0.13), 0);
			const float inside = 1.0 - smoothstep(0.95, 1.02, pr / full);
			// the daylight is held back a little inside, so the pulse reads on bright sand and snow
			T = 1.0 - dim * (1.0 - smoothstep(0.80 * front, front, pr)) * (0.75 + 0.25 * n.g);
			// the pulse: sharp ahead, a long wake behind; the second, fainter one when the bubble lets go
			const float w1 = 0.020 * full + 0.030 * front;
			const float x1 = (pr - front * (0.985 + 0.03 * n.r)) / w1, x2 = (pr - front2 * (0.985 + 0.03 * n.r)) / w1;
			const float f1 = (x1 > 0.0 ? exp(-x1 * x1 * 1.9) : 0.55 * exp(x1 * 0.42) + 0.45 * exp(-x1 * x1 * 1.6)) * wave;
			const float f2 = (x2 > 0.0 ? exp(-x2 * x2 * 1.9) : 0.70 * exp(x2 * 0.35) + 0.30 * exp(-x2 * x2 * 1.6)) * wave2;
			const float f = f1 + f2;
			col += (blue * 0.90 + ice * (0.10 + 0.38 * f * f)) * f * (0.35 + 1.25 * n.g);
			// while the bubble stands, thin ripples keep running out from the core
			[branch] if (ripples > 0.004)
			{
				float g = 0.0;
				const float ph = age / 0.45 - 0.75;
				[unroll] for (int j = 0; j < 3; ++j)
				{
					const float a = (frac(ph) + j) / 3.0;	// this ripple's life, 0..1
					const float x = (pr - full * (0.06 + 0.90 * (1.0 - (1.0 - a) * (1.0 - a))) * (0.985 + 0.03 * n.r)) / (0.016 * full);
					g += (x > 0.0 ? exp(-x * x * 1.6) : exp(x * 0.60)) * (1.0 - a) * saturate(a * 9.0) * (floor(ph) >= j ? 1.0 : 0.0);
				}
				col += (blue + ice * 0.35) * (g * ripples * (0.45 + 1.1 * n.g));
				lit += g * ripples * 0.3;
			}
			// how far it reached stays on the ground for a while, breaking up as it goes
			// (long thin stretches and flares: two sizes of noise; sharp outside, a soft wake inside, sparks jumping along it)
			const float big = g_noise.SampleLevel(g_wrap, P * (nk * 0.21) + off * 0.031 + float3(0.0, 0.0, age * 0.10), 0).g;
			const float flare = smoothstep(0.42, 0.66, big);
			const float er = (pr - full * (0.970 + 0.035 * n.r)) / (full * (0.008 + 0.010 * flare));
			const float torn = 0.30 + 0.70 * smoothstep(0.30, 0.65, n.r);
			const float rim = er > 0.0 ? exp(-er * er) : 0.60 * exp(-er * er) + (0.12 + 0.16 * flare) * exp(er * 0.20);
			const float spark = EmpHash(floor(P.xy * 0.22) + hop * 3.0) > 0.93 ? smoothstep(0.55, 0.8, n.b) : 0.0;
			col += (blue + ice * (0.20 + 0.40 * flare)) * (rim * edge * torn * (0.55 + 0.55 * flare)) + ice * (spark * exp(-er * er * 0.12) * edge * fade);
			// forked lightning over the ground and up the hulls
			[branch] if (bolts > 0.004 && pr < full)
			{
				const float turn = atan2(P.y, P.x) * 0.15915494 + 0.5;
				const float small = pixel / max(-dir.z, 0.35);	// (the ground is seen at a slant)
				const float2 a = EmpBolts(turn, pr, min(front, full), 11.0, hop, 0.70, small);
				const float2 b = EmpBolts(frac(turn + 0.031), pr, min(front, full) * 0.82, 17.0, hopB + 40.0, 0.55, small);
				const float2 z = (a * fade + b * (fadeB * 0.65)) * (bolts * inside * smoothstep(0.03 * full, 0.10 * full, pr));
				col += ice * (z.x * 2.4) + lerp(blue, violet, n.g) * (z.y * 0.55);
				lit += z.y * 0.22;
			}
			// static crawls over all of it, and the light of the core and of the flash on the ground
			const float grain = 1.0 - saturate(abs(n.a - 0.5) * 8.5);
			col += lerp(blue, violet, n.r) * (grain * grain * air * inside * 0.30 * (0.3 + 0.7 * fade)) * smoothstep(front, front * 0.9, pr);
			const float glow = (flash * 1.7 + core * 0.55) / (1.0 + 26.0 * pr * pr / (full * full)) * saturate(1.2 - pr / full);
			lit += glow * 0.9;
			col += (blue * 0.35 + ice * 0.08) * glow;
			lit += f * 0.35;
			// where the bubble's skin meets the ground, the hulls and the walls: a soft line that closes the dome
			const float touch = (length(P * float3(1.0, 1.0, 1.0 / 0.72)) - Rb) / (0.045 * Rb);
			const float seam = exp(-touch * touch) + 0.30 * exp(-abs(touch) * 0.55);
			col += (lerp(blue, violet, n.g) + ice * 0.22) * (seam * shell * (0.20 + 0.75 * n.r));
		}
	}

	// --- the bubble: a low dome (a ball in a space stretched upwards)
	[branch] if (shell > 0.004)
	{
		const float3 sq = float3(1.0, 1.0, 1.0 / 0.72);
		const float3 o = O * sq, d = dir * sq;
		const float a = dot(d, d), mid = -dot(o, d) / a;
		const float b = length(o + d * mid), chord2 = Rb * Rb - b * b;
		const float halfT = sqrt(max(chord2, 0.0) / a);
		const float cosT = sqrt(max(chord2, 0.0)) / Rb, outside = max(b - Rb, 0.0) / Rb;
		const float limb = outside > 0.0 ? 0.62 * exp(-outside * outside * 1600.0) + 0.38 * exp(-outside * 13.0) : pow(saturate(1.0 - cosT), 3.6);
		[branch] if (limb + step(outside, 0.0) > 0.003)
		{
			[unroll] for (int k = 0; k < 2; ++k)
			{
				const float tk = mid + (k == 0 ? -halfT : halfT);
				const float3 q = o + d * tk;
				// it thins out where it comes near the ground, a hull or a wall: no cut edge
				const float vis = saturate((tEnd - tk) / (0.12 * Rb)) * smoothstep(0.0, 0.42 * Rb, (tEnd - tk) * max(-dir.z, 0.3)) * smoothstep(-0.30 * Rb, 0.0, q.z) * (tk > 0.5 ? 1.0 : 0.0);
				[branch] if (vis > 0.004)
				{
					const float3 u = q / max(length(q), 1.0);
					const float4 n = g_noise.SampleLevel(g_wrap, u * float3(0.55, 0.55, 0.40) + off * 0.013 + float3(0.0, 0.0, -age * 0.17), 0);
					const float down = acos(clamp(u.z, -1.0, 1.0)) * Rb;	// the way down from the crown along the skin
					const float turn = atan2(u.y, u.x) * 0.15915494 + 0.5;
					const float small = length(g_k.x * g_right.xyz) * g_low.x * (tk / lenW) * 1.15;
					float2 z = EmpBolts(turn, down, 1.75 * Rb, 9.0, hop + 80.0, 0.75, small) * fade;
					z += EmpBolts(frac(turn + 0.047), down, 1.30 * Rb, 13.0, hopB + 120.0, 0.60, small) * (fadeB * 0.6);
					z *= step(outside, 0.0) * smoothstep(0.10 * Rb, 0.62 * Rb, down);
					const float veil = saturate(1.0 - abs(n.a - 0.5) * 9.0);
					const float3 tint = lerp(blue, violet, saturate(n.g * 1.3 - 0.15 + 0.25 * u.z));
					float3 e = tint * (0.085 * (0.5 + n.r) * step(outside, 0.0) + 1.15 * limb * (0.55 + 0.9 * n.r) + 0.24 * veil * veil * step(outside, 0.0)) + ice * (0.45 * limb * limb);
					e += ice * (z.x * 2.1) + tint * (z.y * 0.60);
					col += e * (shell * vis * (k == 0 ? 1.0 : 0.45));
				}
			}
		}
	}

	// --- the core: a small ball of plasma above the ground with a star of light, and the flash
	[branch] if (flash + core > 0.003)
	{
		const float3 C = float3(0.0, 0.0, 0.075 * full);
		const float along = dot(C - O, dir);
		const float3 nr = O + dir * along - C;
		const float r2 = dot(nr, nr), r1 = sqrt(r2);
		const float vis = saturate((tEnd - along) / (0.07 * full) + 0.75);
		const float win = saturate(1.0 - r2 / (reach * reach * 0.9));
		const float2 sc = float2(dot(nr, g_right.xyz), dot(nr, g_up.xyz)) / full;
		const float ray = g_noise.SampleLevel(g_wrap, float3(sc / max(length(sc), 1e-3) * 0.34, age * 0.9) + off * 0.019, 0).g;
		const float rays = ray * ray * ray * 3.0;
		const float rc = 0.028 * full * (0.75 + 0.25 * fade);
		float3 e = (float3(0.90, 0.96, 1.0) * (3.6 * exp(-r2 / (rc * rc))) + ice * (0.95 / (1.0 + r2 / (rc * rc * 2.4))) + blue * (0.75 * exp(-r1 / (0.10 * full)) * (0.45 + rays))) * core;
		const float streak = exp(-abs(sc.y) * 210.0) * exp(-abs(sc.x) * 3.0) + 0.4 * exp(-abs(sc.x) * 260.0) * exp(-abs(sc.y) * 6.5);
		e += (float3(0.86, 0.94, 1.0) * (3.2 * exp(-r2 / (0.0058 * full * full))) + (ice * 0.6 + blue * 0.6) * ((0.40 + 1.4 * rays) * exp(-r1 / (0.17 * full))) + (ice + blue) * (streak * 1.3)) * flash;
		e += (ice + blue) * (streak * 0.35 * core * fade);
		col += e * (win * win * vis);
	}
	res.col = col * opacity;
	res.cover = (1.0 - T) * opacity;
	res.groundKeep = 1.0 + lit * opacity;
	return res;
}
