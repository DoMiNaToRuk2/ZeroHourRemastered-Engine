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

// ALPHA AURORA (part of clouds.hlsl: shape 7; W3DRemasterAlphaMath.h sets it up). TEST LOOKS 1 to 3, picked with -remasterBlastLook;
// look 0 (the game's own particles) never comes here. The stages are the game's: a short first burst, the green-grey mist, a
// white-hot spark in the middle of it, one compact yellow-orange fireball, dark dust, smoke. What each look adds:
//  1 richer     the fireball as a real rolling volume, fire running out through the mist, embers, light on the ground
//  2 cinematic  ... and a thin fast shock ring, earth thrown out in arcs, kicked-up dust, a curl of dark smoke that stays a while
//  3 maximum    ... deeper folds between black soot and glowing fire, burning fragments with long trails, a stronger flash
// Constants: c4.xyz = seconds since the bomb opened, look, night; c5.xy = the ground's slope; c6 = place in the noise.

static const float ALPHA_BLAST = 1.05;	// seconds from the opening until it goes off (the game's own timing)

/// Fire (HDR) at 0..1: dark red, orange, yellow, pale yellow; never flat white
float3 AlphaFire(float h)
{
	h = saturate(h);
	const float3 c = float3(1.0, 0.055 + h * (0.17 + 0.58 * h), 0.004 + 0.30 * h * h * h * h);
	return c * (0.12 * h + 1.38 * h * h);
}

float3 AlphaHash(float i)
{
	return frac(sin(float3(i * 127.1 + 3.7, i * 269.5 + 11.3, i * 113.5 + 7.9)) * float3(43758.5453, 22578.1459, 19642.3490));
}

/// The ball at one moment
struct AlphaBall
{
	float R, z, flat, heat, gone, roll, climb, soot, stem;
};

AlphaBall AlphaAt(float t, float look)
{
	AlphaBall a;
	const float b = t - ALPHA_BLAST;
	a.flat = 0.80;
	a.stem = 0.0;
	a.soot = 0.0;
	if (t < 0.50)
	{
		// the bomb opens: a short burst that throws the mist out
		a.R = 23.0 * (1.0 - exp(-t / 0.045)) + 12.0 * t;
		a.z = 13.0 + 14.0 * t;
		a.heat = 1.02 - 0.72 * smoothstep(0.02, 0.26, t);
		a.gone = smoothstep(0.05, 0.36, t);
		a.roll = 1.2 * t;
		a.climb = 0.5 * t;
		a.soot = 0.45 * smoothstep(0.08, 0.30, t);
		return a;
	}
	const float big = look > 2.5 ? 1.10 : 1.0;
	// the spark swells, then all of it goes at once
	const float swell = smoothstep(0.50, ALPHA_BLAST, t);
	a.R = 3.0 + 17.0 * swell * swell;
	a.heat = 0.90;
	a.gone = 0.0;
	a.z = 10.0 + 6.0 * swell;
	a.roll = 0.0;
	a.climb = 0.0;
	if (b > 0.0)
	{
		const float dying = smoothstep(0.76, 1.42, b);
		a.R = lerp(20.0, 36.0 * big, 1.0 - exp(-b / 0.065)) + 4.0 * smoothstep(0.1, 0.8, b);
		a.R *= 1.0 - (look > 1.5 ? 0.42 : 0.26) * dying - 0.10 * smoothstep(1.4, 4.0, b);
		a.heat = 1.07 - 0.10 * smoothstep(0.0, 0.5, b) - (look > 1.5 ? 0.90 : 0.54) * dying;
		a.z = 16.0 + 10.0 * smoothstep(0.0, 0.7, b) + (look > 1.5 ? 44.0 : 26.0) * (1.0 - exp(-max(b - 0.65, 0.0) / 1.5));
		a.flat = 0.80 + 0.12 * dying;
		a.roll = 1.7 * (1.0 - exp(-b / 0.8)) + 0.16 * b;
		a.climb = 0.55 * (1.0 - exp(-b / 0.5)) + 0.16 * b;
		a.soot = (look > 2.5 ? 0.25 : (look > 1.5 ? 0.17 : 0.10)) * smoothstep(0.05, 0.40, b) + (look > 1.5 ? 0.66 : 0.32) * smoothstep(0.74, 1.60, b);
		a.gone = look > 1.5 ? 0.34 * smoothstep(0.90, 1.55, b) + 0.66 * smoothstep(1.2, look > 2.5 ? 3.0 : 4.2, b) : smoothstep(0.74, 1.62, b);
		a.stem = look > 1.5 ? smoothstep(0.85, 1.6, b) : 0.0;
	}
	return a;
}

/// Glowing sparks floating up out of the fire: two sheets of cells facing the camera
float3 AlphaEmbers(float3 O, float3 dir, float tEnd, float t, float amount, float wide)
{
	float3 sum = 0.0;
	[unroll] for (int i = 0; i < 2; ++i)
	{
		const float dn = max(dot(dir, g_fwd.xyz), 0.2);
		const float tt = (dot(float3(0.0, 0.0, 26.0) - O, g_fwd.xyz) + (i * 2 - 1) * 16.0) / dn;
		const float3 p = O + dir * tt;
		const float size = 7.5 + 2.5 * i;
		float2 u = float2(dot(p, g_right.xyz), dot(p, g_up.xyz));
		u.y -= t * (15.0 + 8.0 * i);
		u.x += 3.0 * sin(u.y * 0.09 + i * 2.1 + t * 1.3) + 1.6 * sin(u.y * 0.23 + i);
		const float2 cell = floor(u / size);
		const float2 rnd = frac(sin(float2(dot(cell, float2(127.1, 311.7)), dot(cell, float2(269.5, 183.3))) + i * 17.0) * 43758.5453);
		const float2 v = u - (cell + 0.28 + 0.44 * rnd) * size;
		const float pick = frac(rnd.x * 7.31 + rnd.y * 3.7);
		const float on = saturate((pick - lerp(1.0, 0.66, saturate(amount))) * 6.0);
		const float flick = saturate(0.6 + 0.7 * sin(t * (9.0 + 14.0 * rnd.x) + rnd.y * 40.0));
		const float win = saturate(1.35 - length(p.xy) / wide) * saturate(p.z * 0.15) * saturate((95.0 - p.z) / 40.0) * (tt < tEnd ? 1.0 : 0.0);
		const float core = exp(-dot(v * float2(1.2, 0.75), v * float2(1.2, 0.75)) * (0.9 + 1.4 * rnd.x));
		sum += (AlphaFire(0.62 + 0.38 * rnd.y) * 1.5 * core) * (on * flick * win);
	}
	return sum;
}

MarchResult Alpha(uint s, float2 px, float tScene, float jit, float steps)
{
	MarchResult res;
	res.col = 0.0;
	res.cover = 0.0;
	res.groundKeep = 1.0;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D);
	const float2 slope = g_c5[s].xy;
	float3 O = g_camPos.xyz - g_c0[s].xyz;	// everything relative to the foot, the ground's slope taken out
	O.z -= dot(O.xy, slope);
	float3 dir = D / lenW;
	dir.z -= dot(dir.xy, slope);
	const float reach = g_c0[s].w, opacity = g_c1[s].w;
	const float tEnd = tScene * lenW;	// world units along the ray
	const bool solid = tScene < 1e8;
	{
		// nothing of it lies outside this ball
		const float A0 = dot(dir, dir), B0 = dot(O, dir), disc0 = B0 * B0 - A0 * (dot(O, O) - reach * reach);
		const float sq0 = sqrt(max(disc0, 0.0));
		if (disc0 <= 0.0 || sq0 < B0 || tEnd * A0 < -B0 - sq0)
			return res;
	}
	const float t = g_c4[s].x, look = g_c4[s].y, night = g_c4[s].z, b = t - ALPHA_BLAST;
	const float3 off = g_c6[s].xyz * 0.0137;
	const float3 day = g_sunColor.rgb, sky = g_sky.rgb;
	const float detail = saturate(steps * 0.015625);	// 1 = High
	const float3 P = O + dir * tEnd;
	const float pr = length(P.xy);
	const AlphaBall a = AlphaAt(t, look);
	const float3 C = float3(0.0, 0.0, a.z);
	const float win = saturate(1.0 - dot(P, P) / (reach * reach));
	const float flash = b > 0.0 ? exp(-b / 0.07) * (look > 2.5 ? 1.0 : 0.6) : 0.0;
	const float live = saturate(a.heat) * saturate(a.heat) * (1.0 - a.gone) * saturate(a.R * 0.045);

	float T = 1.0;
	float3 col = 0.0;
	float tFront = tEnd;	// where the fireball begins on this ray

	// ----------------------------------------------------------------------------------------------- the ball
	const float side = a.R * 1.62, topZ = a.z + a.R * 1.45, footZ = a.stem > 0.01 ? -2.0 : max(a.z - a.R * 1.35, -2.0);
	const float3 inv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
	const float lean = 0.16 * a.stem;	// the smoke leans with the wind
	const float3 ta = (float3(-side, -side, footZ) - O) * inv, tb = (float3(side + lean * topZ, side + lean * topZ, topZ) - O) * inv;
	const float3 lo = min(ta, tb), hi = max(ta, tb);
	const float t0 = max(max(max(lo.x, lo.y), lo.z), 0.5), t1 = min(min(min(hi.x, hi.y), hi.z), tEnd);
	[branch] if (t1 > t0 && a.R > 1.0 && a.gone < 0.99)
	{
		const float a1 = look > 2.5 ? 0.62 : 0.52, a2 = look > 2.5 ? 0.44 : 0.34, a3 = 0.17;	// how far the big, middle and small billows reach
		const float wild = 1.0 + 0.9 * smoothstep(0.85, 1.9, b);	// the smoke loses its round shape
		const float amp = 0.5 * (a1 + a2) * 0.82 * wild + 0.5 * a3 * 0.8;
		const float soft = 0.050 + 0.20 * a.gone, minStep = 0.040;
		const int n = 20 + (int)(steps * 0.45);
		const float last = 1.0 - smoothstep(0.70, 0.99, a.gone);
		float tk = t0 + jit * minStep * a.R * 0.8;
		[loop] for (int k = 0; k < n && tk < t1 && T > 0.03; ++k)
		{
			float3 q = O + dir * tk;
			q.xy -= lean * q.z;
			const float3 u = float3(q.xy, (q.z - a.z) / a.flat) / a.R;	// 1 = the outline
			const float r = max(length(u.xy), 1e-3), rr = length(u);
			float d0 = rr - 1.0;
			// the smoke is drawn up on a thin twisting neck
			[branch] if (a.stem > 0.01 && u.z < 0.2)
				d0 = SMin(d0, max(r - (0.30 + 0.10 * u.z * u.z) * a.stem, u.z), 0.25);
			float step = max(d0 - amp, minStep);
			[branch] if (d0 < amp + soft)
			{
				// it rolls like a smoke ring: up in the middle, out over the top, down outside
				const float2 m = float2(r - 0.62, u.z + 0.02);
				float sn, cs;
				sincos(a.roll * exp(-dot(m, m) * 2.6) * smoothstep(0.0, 0.85, r), sn, cs);
				const float2 mr = float2(cs * m.x - sn * m.y, sn * m.x + cs * m.y);
				float3 nq = float3(u.xy / r * (0.62 + mr.x), mr.y) * 0.30;
				nq.z -= a.climb * 0.30;
				nq += off;
				const float4 n1 = g_noise.SampleLevel(g_wrap, nq, 0);
				const float4 n2 = g_noise.SampleLevel(g_wrap, nq * 2.9 + (n1.rga - 0.5) * 0.10 + 0.37, 0);
				const float fine = n2.g * 0.65 + n2.b * 0.35;
				const float bil = n1.r * 0.60 + n1.g * 0.40;
				float d = d0 - ((n1.r - 0.5) * a1 + (n1.g - 0.5) * a2) * wild - (fine - 0.5) * a3;
				d += a.gone * (0.12 + 1.25 * (1.0 - bil));	// eaten into wisps, not faded
				const float dens = saturate(0.5 - d / soft * 0.5) * saturate((tEnd - tk) * 0.20);	// soft where it meets the ground
				step = dens > 0.004 ? minStep * (0.5 + 0.9 * (1.0 - T) + 1.8 * a.gone) : max(d * 0.62, minStep * 0.45);
				[branch] if (dens > 0.004)
				{
					const float ext = dens * dens * lerp(24.0, 3.2, saturate(a.gone * 2.2)) * last;
					const float3 nrm = normalize(u + float3(0.0, 0.0, 0.02));
					const float face = saturate(-dot(nrm, normalize(dir)));	// 1 = towards the camera
					// light from above on every billow
					const float4 up4 = g_noise.SampleLevel(g_wrap, nq + float3(g_sun.xy * 0.6, 1.0) * 0.022, 0);
					const float relief = saturate(0.42 + 0.30 * nrm.z + (bil - up4.r * 0.60 - up4.g * 0.40) * 2.4 + (fine - 0.5) * 0.9);
					const float lump = n1.g * 0.45 + fine * 0.55;
					const float fold = smoothstep(0.50, 0.24, lump) * 0.75 + smoothstep(0.46, 0.20, bil) * 0.6;	// 1 = deep between two billows
					const float vein = saturate(1.0 - abs(n2.a - 0.5) * 7.0);
					// the fire: yellow billows, orange flanks, folds that go to dark red; brighter where one looks into it
					float h = a.heat * (0.70 + 0.55 * (lump - 0.42) + 0.20 * (relief - 0.5) + 0.20 * (face - 0.55)) - (look > 2.5 ? 0.54 : 0.44) * fold * saturate(1.3 - flash);
					h += 0.16 * vein * a.heat * (look > 2.5 ? 1.4 : 1.0);
					h += 0.30 * smoothstep(0.52, 0.80, n1.a) * a.heat * face;	// openings into the hot inside
					h -= 0.12 * saturate(nrm.z) * smoothstep(0.1, 0.8, b);
					// soot: covers the raised billows first, then all of it; the last fire is seen in the folds
					const float th = 1.02 - 0.98 * a.soot;
					float soot = smoothstep(th - 0.10, th + 0.12, n1.r * 0.62 + n2.r * 0.28 + 0.16 * nrm.z + 0.05);
					soot = max(soot, smoothstep(0.34, 0.10, h));	// burnt out: smoke, not a black hole
					const float ember = saturate(fold * 1.15 - 0.10) * saturate(a.heat * 1.5 + 0.30 * (1.0 - smoothstep(1.2, 2.6, b))) * (1.0 - a.gone);
					const float3 lamp = AlphaFire(0.75) * (live * saturate(0.75 - 0.75 * u.z) * (0.25 + 0.5 * fine));	// lit from below by the fire
					const float3 smoke = float3(0.225, 0.212, 0.200) * (lerp(day, dot(day, float3(0.35, 0.45, 0.20)), 0.6) * (0.10 + 1.55 * relief * relief) + sky * (0.25 + 0.45 * lump)) * (1.0 - 0.55 * fold) * (1.0 - 0.60 * live) + lamp * 0.34;
					const float3 L = lerp(AlphaFire(h) * 1.12, smoke + AlphaFire(ember * 0.72) * 0.9, soot) + float3(1.0, 0.86, 0.55) * (flash * 0.45 * face);
					const float sT = exp(-ext * step);
					col += T * (1.0 - sT) * L;
					if (T > 0.5 && T * sT <= 0.5)
						tFront = tk;
					T *= sT;
				}
			}
			tk += step * a.R;
		}
		T = T <= 0.03 ? 0.0 : T;
	}

	// ----------------------------------------------------------------------------------------------- the mist catches fire from the middle
	const float ign = saturate((t - 0.42) / 0.66), front = 35.0 * pow(ign, 1.5);
	const float mist = smoothstep(0.18, 0.45, t) * (1.0 - smoothstep(0.02, 0.24, b));
	[branch] if (mist > 0.01)
	{
		const float Hm = 24.0;
		float m0, m1;
		FuelLayer(O, dir, Hm, 70.0, tEnd, m0, m1);
		[branch] if (m1 > m0)
		{
			const int nm = 5 + (int)(5.0 * detail);
			const float dt = (m1 - m0) / nm;
			float Tm = 1.0;
			float3 cm = 0.0;
			[loop] for (int k = 0; k < nm; ++k)
			{
				const float3 q = O + dir * (m0 + (k + 0.25 + 0.5 * jit) * dt);
				const float r = length(q.xy);
				const float4 ns = g_noise.SampleLevel(g_wrap, float3(q.xy, q.z * 1.4 - t * 9.0) * 0.0085 + off, 0);
				const float4 nf = g_noise.SampleLevel(g_wrap, float3(q.xy, q.z * 0.8 - t * 34.0) * 0.021 + off.yzx, 0);
				const float heap = ns.r * 0.6 + ns.g * 0.4;
				const float body = smoothstep(70.0, 34.0, r + (0.5 - ns.r) * 40.0) * smoothstep(0.0, -10.0, q.z - Hm * (0.35 + 0.95 * heap));
				const float dd = r + (0.5 - ns.r) * 26.0 + (0.5 - nf.a) * 22.0 - front;	// < 0 = burning
				const float burnt = smoothstep(4.0, -34.0, dd);
				const float ext = body * mist * (0.010 + 0.045 * heap) * (1.0 - 0.7 * burnt);
				const float3 L = float3(0.31, 0.36, 0.24) * (day * (0.25 + 0.75 * heap) + sky * 0.5)
					+ AlphaFire(0.78) * ((0.20 + 1.1 * ign) / (1.0 + max(dd, 0.0) * max(dd, 0.0) * 0.006));	// lit from inside
				const float lick = smoothstep(0.36, 0.86, nf.a * 0.60 + nf.g * 0.45);
				const float3 E = AlphaFire(0.36 + 0.52 * lick) * (body * mist * smoothstep(3.0, -3.0, dd) * smoothstep(-46.0, -4.0, dd) * (0.15 + lick) * (look > 2.5 ? 0.080 : 0.056));
				const float sT = exp(-ext * dt);
				cm += Tm * ((1.0 - sT) * L + E * min(dt, 9.0));
				Tm *= sT * exp(-dot(E, 0.25) * min(dt, 9.0));
			}
			// (mostly before the ball: it hides a part of its foot)
			col = cm + col * lerp(1.0, Tm, 0.5) - cm * (1.0 - T) * 0.45;
			T *= Tm;
		}
	}
	// the white-hot spark
	{
		const float sp = smoothstep(0.42, 0.62, t) * (1.0 - smoothstep(0.0, 0.10, b));
		[branch] if (sp > 0.003)
		{
			const float along = dot(C - O, dir) / dot(dir, dir);
			const float3 nr = O + dir * along - C;
			const float r2 = dot(nr, nr), rc = 3.0 + 4.5 * ign * ign;
			const float flick = 0.80 + 0.20 * sin(t * 71.0) * sin(t * 43.0 + 1.0);
			const float vis = saturate((tEnd - along) / 12.0 + 0.8);
			const float w = saturate(1.0 - r2 / 3600.0);
			col += (float3(1.0, 0.94, 0.76) * (1.05 * exp(-r2 / (rc * rc))) + float3(1.0, 0.62, 0.20) * (0.42 * exp(-r2 / (rc * rc * 7.0)))) * (sp * flick * vis * w * w);
		}
	}

	// ----------------------------------------------------------------------------------------------- what is thrown out
	const float ringR = 28.0 + 50.0 * (1.0 - exp(-max(b, 0.0) / 0.42));
	[branch] if (look > 1.5 && look < 2.5 && b > 0.0 && b < 2.0)
	{
		// dust kicked up over the ground: a low torn skirt, thin enough to see the units in it
		const float dust = smoothstep(0.0, 0.08, b) * (1.0 - smoothstep(0.35, 1.7, b));
		[branch] if (dust > 0.01)
		{
			const float hw = 9.0 + 7.0 * saturate(b * 1.6);
			float s0, s1;
			FuelLayer(O, dir, hw * 1.3, ringR + 16.0, min(tEnd, tFront), s0, s1);
			[branch] if (s1 > s0)
			{
				const int nd = 4 + (int)(5.0 * detail);
				const float dt = (s1 - s0) / nd;
				float Td = 1.0;
				float3 cd = 0.0;
				[loop] for (int k = 0; k < nd; ++k)
				{
					const float3 q = O + dir * (s0 + (k + 0.25 + 0.5 * jit) * dt);
					const float r = max(length(q.xy), 1.0);
					const float2 qd = q.xy / r * (52.0 + (r - ringR));
					const float4 dn = g_noise.SampleLevel(g_wrap, float3(qd, q.z * 1.2 - b * 14.0) * 0.016 + off.zxy, 0);
					const float x = r - ringR + (0.5 - dn.r) * 26.0;
					const float lip = exp(-x * x / (x > 0.0 ? 40.0 : 420.0));
					const float zt = hw * (0.25 + 1.15 * dn.g) * (0.35 + 0.65 * lip);
					const float dens = lip * smoothstep(0.0, -0.6 * hw, q.z - zt) * smoothstep(0.22, 0.66, dn.r * 0.65 + dn.g * 0.35);
					const float sT = exp(-dens * dust * 0.17 * dt);
					const float3 L = float3(0.40, 0.33, 0.26) * (day * (0.25 + 0.95 * dn.g) + sky * 0.30) + AlphaFire(0.66) * (live * 0.20 * smoothstep(12.0, -22.0, x) * dn.g);
					cd += Td * (1.0 - sT) * L;
					Td *= sT;
				}
				col = cd + Td * col;
				T *= Td;
			}
		}
	}
	// arcs: each fragment flies in its own upright plane, so where the ray crosses that plane tells how near its path is passed
	[branch] if (b > 0.0 && b < 1.7)
	{
		const int trails = look > 2.5 ? 20 : (look > 1.5 ? 16 : 0), all = trails + (look > 2.5 ? 26 : (look > 1.5 ? 20 : 16));
		const float pix = length(g_k.x * g_right.xyz) * g_low.x;	// a small pixel's width at distance 1
		[loop] for (int i = 0; i < all; ++i)
		{
			const bool spark = i >= trails;
			const float3 rn = AlphaHash(i + floor(off.x * 100.0) * 0.13), rm = AlphaHash(i + 61.0);
			const float az = (i + 0.8 * rn.x) * (spark ? 2.39996 : 6.2831853 / 16.0 * (look > 2.5 ? 0.8 : 1.0));
			float sa, ca;
			sincos(az, sa, ca);
			const float dN = -sa * dir.x + ca * dir.y;
			const float tt = (sa * O.x - ca * O.y) / (abs(dN) > 0.01 ? dN : 0.01);
			const float3 q = O + dir * tt;
			const float r = ca * q.x + sa * q.y - 12.0;
			// its flight: slowed by the air sideways, falling
			const float drag = spark ? 1.6 : 2.0, vr = spark ? 90.0 + 130.0 * rn.y : 90.0 + 95.0 * rn.y, g = spark ? 95.0 : 105.0, vz = spark ? 50.0 + 150.0 * rn.z : 95.0 + 105.0 * rn.z;
			const float rel = 1.0 - r * drag / vr;
			[branch] if (r > 0.5 && rel > 0.02 && tt > 1.0)
			{
				const float tr = -log(rel) / drag;	// when it passed here
				const float since = b - tr;
				const float rise = (vz + g / drag) / vr, zp = 12.0 + rise * r - g * tr / drag;
				const float sl = rise - g / (drag * vr * rel);	// how steep it flies here
				const float3 tangent = float3(ca, sa, sl) / sqrt(1.0 + sl * sl);
				const float facing = smoothstep(0.17, 0.33, abs(dN));	// (one that flies along the line of sight has no clear path on the screen)
				const float across = abs(dN) / max(length(cross(tangent, dir)), 0.05);
				const float dist = abs(q.z - zp) / sqrt(1.0 + sl * sl) * across;
				const float want = spark ? 0.42 : (look > 2.5 ? 2.3 : 1.5) + 6.5 * saturate(since * 1.6) + 2.5 * since;
				const float w = max(want, pix * tt * 0.75);
				[branch] if (since > -0.02 && dist < w * 2.2 && zp > -1.0 && facing > 0.0 && abs(q.z - zp) < 34.0)
				{
					const float open = saturate(since * 40.0 + 0.8) * smoothstep(-1.0, 1.5, zp) * saturate((tEnd - tt) * 0.3 + 0.3) * facing * smoothstep(34.0, 20.0, abs(q.z - zp));
					const float before = tt < tFront ? 1.0 : 0.0;
					[branch] if (spark)
					{
						const float len = exp(-since * 22.0) * exp(-dist * dist / (w * w)) * saturate(1.0 - (b - 0.35 - 0.55 * rm.x) * 3.0) * (want / w * 0.5 + 0.5);
						col += (before + (1.0 - before) * T) * AlphaFire(1.0 - 0.35 * saturate(b)) * (1.7 * len * open);
					}
					else
					{
						const float4 tn = g_noise.SampleLevel(g_wrap, float3(r, q.z - since * 5.0, i * 14.0) * 0.024 + off, 0);
						const float dd = dist / w + (0.5 - tn.g) * 0.9 * saturate(since * 4.0);
						const float body = smoothstep(1.0, 0.25, dd) * open;
						const float old = look > 2.5 ? 1.7 : 1.3;
						const float dens = body * saturate(1.15 - since / old) * (0.55 + 0.6 * tn.r) * (1.0 - smoothstep(0.9, 1.7, b));
						// fire at the head, then earth and smoke
						const float burn = look > 2.5 ? exp(-since * 4.4) * (1.0 - smoothstep(0.75, 1.25, b)) : exp(-since * 11.0) * (rm.y > 0.35 ? 1.0 : 0.15);
						const float3 earth = (look > 2.5 ? float3(0.17, 0.145, 0.13) : float3(0.27, 0.195, 0.14)) * (day * (0.30 + 0.85 * tn.g) + sky * 0.30) + AlphaFire(0.7) * (live * 0.30 * saturate(1.2 - r / 70.0));
						const float3 L = lerp(earth, AlphaFire(0.42 + 0.44 * burn + 0.55 * (tn.g - 0.45)) * 1.25, saturate(burn * 1.6 - 0.12 - 0.5 * dd));
						const float al = saturate(dens * (1.05 + 0.35 * burn));
						col = lerp(col, L * lerp(T, 1.0, before), al * lerp(T, 1.0, before));
						T *= 1.0 - al * lerp(T > 0.0 ? 1.0 : 0.0, 1.0, before);
					}
				}
			}
		}
	}

	// ----------------------------------------------------------------------------------------------- the shock ring: thin, sharp and fast
	[branch] if (look > 1.5 && look < 2.5 && b > 0.0 && b < 0.42)
	{
		const float rs = 34.0 + 66.0 * pow(saturate(b / 0.42), 0.72), fade = (1.0 - b / 0.42);
		// on the ground and over what stands there
		if (solid)
		{
			const float x = length(float3(P.xy, P.z * 0.7)) - rs;
			const float torn = smoothstep(0.28, 0.72, g_noise.SampleLevel(g_wrap, float3(P.xy / max(length(P.xy), 1.0) * 1.1, b * 1.5) + off, 0).r);
			const float line0 = (x > 0.0 ? exp(-x * x * 0.10) : 0.35 * exp(-x * x * 0.06) + 0.65 * exp(x * 0.11)) * (0.12 + 0.88 * torn);
			res.groundKeep *= 1.0 - 0.18 * fade * exp(-(x + 7.0) * (x + 7.0) * 0.03);
			col += T * float3(1.0, 0.86, 0.66) * (line0 * fade * 0.44 * (0.35 + 0.65 * dot(day, 0.333)));
		}
		// the thin skin of squeezed air over it
		const float A = dot(dir, dir), B = dot(O, dir), mid = -B / A;
		const float near = length(O + dir * mid) / rs;
		const float3 sp = O + dir * mid;
		const float tear = smoothstep(0.30, 0.75, g_noise.SampleLevel(g_wrap, sp / rs * 0.45 + off, 0).r);
		const float skin = exp(-abs(near - 0.97) * (near > 0.97 ? 90.0 : 22.0)) * (0.15 + 1.0 * tear);
		const float above = saturate((O.z + dir.z * mid) * 0.08) * (mid < tEnd ? 1.0 : 0.4);
		col += float3(1.0, 0.93, 0.84) * (skin * fade * above * 0.12);
	}

	// ----------------------------------------------------------------------------------------------- embers, the ground, the light
	const float glowing = smoothstep(0.05, 0.45, b) * (1.0 - smoothstep(look > 1.5 ? 1.9 : 1.6, look > 1.5 ? 3.4 : 2.8, b));
	[branch] if (glowing > 0.01 && pr < 230.0)
		col += AlphaEmbers(O, dir, tEnd, t, glowing, look > 1.5 ? 62.0 : 54.0) * (0.45 + 0.55 * T);
	[branch] if (solid && T > 0.02)
	{
		[branch] if (b > 0.0 && pr < 60.0)
		{
			// scorched earth with cracks that cool down
			const float4 gn = g_noise.SampleLevel(g_wrap, float3(P.xy, 5.0) * 0.021 + off, 0);
			const float area = saturate((46.0 - pr) / 26.0 + (gn.r - 0.5) * 1.1) * saturate(1.0 - P.z * 0.10);
			const float cool = 1.0 - smoothstep(1.0, 2.9, b);
			res.groundKeep *= 1.0 - 0.45 * area * (1.0 - smoothstep(3.2, 5.6, b));
			col += T * AlphaFire(0.30 + 0.50 * cool) * (area * saturate(1.0 - abs(gn.a - 0.5) * 11.0) * cool * smoothstep(0.32, 0.62, gn.g) * 0.9);
		}
		// the fire lights the ground and everything standing there
		const float3 F = P - C;
		const float early = (t < 0.5 ? 0.0 : ign * (b < 0.0 ? 1.0 : 0.0));
		const float lamp = win * win * ((live * (look > 1.5 ? 1.35 : 1.15) + early * 0.4) / (1.0 + dot(F, F) / (a.R * a.R * 1.6 + 300.0)) + flash * 0.9 * exp(-dot(F, F) / 9000.0));
		res.groundKeep *= 1.0 + 1.15 * lamp / (0.65 + lamp);
		col += T * float3(0.200, 0.082, 0.014) * (lamp * (1.0 + 1.6 * night));
	}
	{
		// the glow in the air
		const float along = max(dot(C - O, dir) / dot(dir, dir), 0.0);
		const float3 nr = O + dir * along - C;
		const float b2 = dot(nr, nr), w = saturate(1.0 - b2 / (reach * reach * 0.8));
		const float vis = saturate((tEnd - (along - a.R)) / (1.5 * a.R));
		col += (AlphaFire(0.72) * (live * 0.16 * exp(-b2 / (a.R * a.R * 2.4))) + float3(1.0, 0.72, 0.36) * (flash * 0.34 * exp(-b2 / 5200.0))) * (w * w * vis);
	}
	res.col = max(col, 0.0) * opacity;
	res.cover = (1.0 - T) * opacity;
	res.groundKeep = lerp(1.0, res.groundKeep, opacity);
	return res;
}

CloudOut ps_alpha(CloudVertex input)
{
	const uint s = input.cloud;
	const float2 q = input.position.xy;
	const MarchResult m = Alpha(s, q * g_low.xy, g_lowDepth.Load(int3(int2(q), 0)), Jitter(q), g_c8[s].w > 0.0 ? g_c8[s].w : g_right.w);
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	const float keep = (1.0 - m.cover) * m.groundKeep;
	CloudOut o;
	o.colour = float4(m.col, 0.0);
	o.keep = float4(keep, keep, keep, keep);
	return o;
}
