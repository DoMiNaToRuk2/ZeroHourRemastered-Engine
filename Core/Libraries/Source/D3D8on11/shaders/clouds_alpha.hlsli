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
// look 0 (the game's own particles) never comes here. In every look the game's fireball particles go on burning UNDER this cloud: they
// are its soft outer flames, its height and its size; the cloud is the rolling body inside them. What each look is:
//  1 richer     one clean, compact ball of rolling flame with glowing folds, a few sparks and embers; no dark smoke
//  2 cinematic  lower, finer, more orange fire; a thin complete shock ring, earth thrown up in jets, a dark dust skirt, a thin grey curl
//  3 maximum    big lumps, black soot in the folds with glowing cracks, a short sharp flash, burning fragments on long trails, embers
// Constants: c4.xyz = seconds since the bomb opened, look, night; c5.xy = the ground's slope; c6 = place in the noise.

static const float ALPHA_BLAST = 1.05;	// seconds from the opening until it goes off (the game's own timing)

/// Fire (HDR) at 0..1: dark red, orange, yellow, pale yellow; never flat white
float3 AlphaFire(float h)
{
	h = saturate(h);
	const float3 c = float3(1.0, 0.090 + h * (0.17 + 0.43 * h), 0.004 + 0.20 * h * h * h * h);
	return c * (0.12 * h + 1.38 * h * h);
}

float3 AlphaHash(float i)
{
	return frac(sin(float3(i * 127.1 + 3.7, i * 269.5 + 11.3, i * 113.5 + 7.9)) * float3(43758.5453, 22578.1459, 19642.3490));
}

/// The ball at one moment
struct AlphaBall
{
	float R, z, flat, heat, gone, roll, climb, soot, lean;
};

AlphaBall AlphaAt(float t, int look)
{
	AlphaBall a;
	const float b = t - ALPHA_BLAST;
	a.flat = 0.92;
	a.lean = 0.0;
	a.soot = 0.0;
	a.heat = 0.0;
	a.gone = 1.0;
	a.roll = 0.0;
	a.climb = 0.0;
	a.R = 0.0;
	a.z = 14.0;
	if (b > 0.0)
	{
		const float dying = smoothstep(0.72, 1.45, b), thin = look > 1 ? smoothstep(0.85, 2.2, b) : 0.0;
		a.R = lerp(13.0, look == 2 ? 34.5 : 33.5, 1.0 - exp(-b / 0.095)) + 3.5 * smoothstep(0.1, 0.7, b);
		a.R *= 1.0 - 0.14 * dying - 0.42 * thin;
		a.heat = (look == 2 ? 0.96 : 1.00) - 0.04 * smoothstep(0.0, 0.5, b) - (look == 1 ? 0.30 : 0.38) * dying - 0.30 * smoothstep(1.2, 1.9, b);
		a.z = (look == 2 ? 21.0 : 25.0) + 10.0 * smoothstep(0.0, 0.7, b) + (look == 1 ? 12.0 : 28.0) * (1.0 - exp(-max(b - 0.6, 0.0) / 1.4));
		a.flat = (look == 2 ? 0.84 : 0.95) + 0.85 * thin;
		a.roll = (look == 1 ? 1.5 : (look == 2 ? 1.25 : 1.2)) * (1.0 - exp(-b / 0.8)) + 0.16 * b;
		a.climb = 0.55 * (1.0 - exp(-b / 0.5)) + 0.16 * b;
		a.soot = (look == 3 ? 0.30 : (look == 2 ? 0.12 : 0.04)) * smoothstep(0.04, 0.35, b) + (look == 3 ? 0.60 : (look == 2 ? 0.70 : 0.16)) * smoothstep(0.78, 2.0, b);
		a.gone = look == 1 ? smoothstep(0.62, 1.42, b) : 0.52 * smoothstep(0.62, 1.24, b) + 0.48 * smoothstep(1.2, look == 3 ? 2.6 : 3.4, b);
		a.lean = 0.42 * thin;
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
	const int look = (int)(g_c4[s].y + 0.5);
	const float t = g_c4[s].x, night = g_c4[s].z, b = t - ALPHA_BLAST;
	const float3 off = g_c6[s].xyz * 0.0137 + (g_c4[s].y > 1.5 ? (g_c4[s].y > 2.5 ? float3(0.61, 0.17, 0.43) : float3(0.29, 0.53, 0.71)) : 0.0);	// (every look has its own billows)
	const float3 day = g_sunColor.rgb, sky = g_sky.rgb;
	const float detail = saturate(steps * 0.015625);	// 1 = High
	const float3 P = O + dir * tEnd;
	const float pr = length(P.xy);
	const AlphaBall a = AlphaAt(t, look);
	const float3 C = float3(0.0, 0.0, b > 0.0 ? a.z : 21.0);
	const float win = saturate(1.0 - dot(P, P) / (reach * reach));
	const float flash = b > 0.0 ? exp(-b / (look == 3 ? 0.050 : 0.065)) * (look == 3 ? 1.25 : 0.55) : 0.0;
	const float live = saturate(a.heat * 1.1) * saturate(a.heat * 1.1) * (1.0 - a.gone) * saturate(a.R * 0.045);

	float T = 1.0;
	float3 col = 0.0;
	float tFront = tEnd;	// where the fireball begins on this ray

	// ----------------------------------------------------------------------------------------------- the ball
	const float side = a.R * 1.66, topZ = a.z + a.R * 1.55 * a.flat, footZ = max(a.z - a.R * 1.45 * a.flat, -2.0);
	const float3 inv = 1.0 / (abs(dir) > 1e-5 ? dir : (dir >= 0.0 ? 1e-5 : -1e-5));
	const float lean = a.lean;	// the smoke leans with the wind
	const float3 ta = (float3(-side, -side, footZ) - O) * inv, tb = (float3(side + lean * topZ, side + lean * topZ, topZ) - O) * inv;
	const float3 lo = min(ta, tb), hi = max(ta, tb);
	const float t0 = max(max(max(lo.x, lo.y), lo.z), 0.5), t1 = min(min(min(hi.x, hi.y), hi.z), tEnd);
	[branch] if (t1 > t0 && a.R > 1.0 && a.gone < 0.99)
	{
		// how far the big, middle and small billows reach
		const float a1 = look == 3 ? 0.60 : (look == 2 ? 0.44 : 0.52), a2 = look == 3 ? 0.36 : (look == 2 ? 0.44 : 0.36), a3 = 0.19;
		const float grain = look == 3 ? 0.245 : (look == 2 ? 0.37 : 0.30);
		const float wild = 1.0 + 0.9 * smoothstep(0.85, 1.9, b);	// the smoke loses its round shape
		const float amp = 0.5 * (a1 + a2) * 0.82 * wild + 0.5 * a3 * 0.8;
		const float soft = 0.115 + 0.20 * a.gone, minStep = 0.040;
		const int n = 20 + (int)(steps * 0.45);
		const float last = 1.0 - smoothstep(0.70, 0.99, a.gone);
		// the axis it rolls round leans away from the camera, each look's its own way: no ring round a dark middle
		const float3 ax = look == 1 ? float3(0.36, 0.58, 0.73) : (look == 2 ? float3(-0.62, 0.42, 0.66) : float3(0.12, 0.80, 0.59));
		const float3 ux = normalize(float3(ax.z, 0.0, -ax.x)), uy = cross(ax, ux);
		const float3 vdir = normalize(dir);
		float tk = t0 + jit * minStep * a.R * 0.8;
		[loop] for (int k = 0; k < n && tk < t1 && T > 0.03; ++k)
		{
			float3 q = O + dir * tk;
			q.xy -= lean * q.z;
			const float3 u = float3(q.xy, (q.z - a.z) / a.flat) / a.R;	// 1 = the outline
			const float rr = length(u);
			const float d0 = rr - 1.0;
			float step = max(d0 - amp, minStep);
			[branch] if (d0 < amp + soft)
			{
				// it rolls like a smoke ring round that axis: up in the middle, out over the top, down outside
				const float3 v = float3(dot(u, ux), dot(u, uy), dot(u, ax));
				const float r = max(length(v.xy), 1e-3);
				const float2 m = float2(r - 0.62, v.z + 0.02);
				float sn, cs;
				sincos(a.roll * (0.75 + 0.35 * v.x / r) * exp(-dot(m, m) * 2.6) * smoothstep(0.0, 0.85, r), sn, cs);
				const float2 mr = float2(cs * m.x - sn * m.y, sn * m.x + cs * m.y);
				float3 nq = (ux * (v.x / r) + uy * (v.y / r)) * (0.62 + mr.x) + ax * mr.y;
				nq = nq * grain + off;
				nq.z -= a.climb * grain;
				const float4 n1 = g_noise.SampleLevel(g_wrap, nq, 0);
				const float4 n2 = g_noise.SampleLevel(g_wrap, nq * 2.9 + (n1.rga - 0.5) * 0.12 + 0.37, 0);
				const float4 n3 = g_noise.SampleLevel(g_wrap, nq * float3(6.1, 6.1, 4.2) + (n2.rga - 0.5) * 0.16 + 0.11, 0);
				const float fine = n2.g * 0.50 + n2.b * 0.20 + n3.g * 0.30;
				const float bil = n1.r * 0.60 + n1.g * 0.40;
				float d = d0 - ((n1.r - 0.5) * a1 + (n1.g - 0.5) * a2) * wild - (fine - 0.5) * a3 * (1.0 + 0.8 * saturate(u.z));	// (tongues on top)
				d += a.gone * (0.10 + 1.25 * (1.0 - bil));	// eaten into wisps, not faded
				const float dens = saturate(0.5 - d / soft * 0.5) * saturate((tEnd - tk) * 0.14);	// soft where it meets the ground
				step = dens > 0.004 ? minStep * (0.5 + 0.9 * (1.0 - T) + 1.8 * a.gone) : max(d * 0.62, minStep * 0.45);
				[branch] if (dens > 0.004)
				{
					const float ext = dens * dens * lerp(16.0, look == 3 ? 2.2 : 1.7, saturate(a.gone * 2.2)) * last;
					const float3 nrm = normalize(u + float3(0.0, 0.0, 0.02));
					const float face = saturate(-dot(nrm, vdir));	// 1 = towards the camera
					// light from above on every billow
					const float4 up4 = g_noise.SampleLevel(g_wrap, nq + float3(g_sun.xy * 0.6, 1.0) * 0.022, 0);
					const float relief = saturate(0.42 + 0.30 * nrm.z + (bil - up4.r * 0.60 - up4.g * 0.40) * 2.4 + (fine - 0.5) * 0.9);
					const float lump = n1.g * 0.40 + fine * 0.60;
					const float fold = smoothstep(0.52, 0.26, lump) * 0.75 + smoothstep(0.46, 0.20, bil) * 0.6;	// 1 = deep between two billows
					const float vein = saturate(1.0 - abs(n2.a - 0.5) * 7.0);
					// the fire: a yellow heart, orange flanks and rim, folds that go to dark red
					float h = a.heat * (0.72 + 0.62 * (lump - 0.44) + 0.22 * (relief - 0.5)) - (look == 1 ? 0.38 : 0.34) * fold * saturate(1.2 - flash);
					h += 0.13 * vein * a.heat + (look == 3 ? 0.30 * (n3.r - 0.5) : 0.25 * (n3.r - 0.5)) * a.heat;
					h += (look == 3 ? 0.06 + 0.34 * fine : 0.28) * smoothstep(0.50, 0.78, n1.a) * a.heat * face;	// openings into the hot inside
					h -= (0.13 + 0.10 * smoothstep(0.4, 1.0, b)) * smoothstep(0.80, 0.15, face + 0.35 * (n1.g - 0.5)) * saturate(1.0 - 0.8 * flash);
					h -= 0.10 * saturate(u.z) * smoothstep(0.05, 0.6, b);
					// soot: lies in the folds, passes through dark red; at the end it is all there is
					const float th = 1.04 - 1.04 * a.soot;
					float soot = smoothstep(th - 0.24, th + 0.24, look == 3 ? fold * 0.62 + n1.b * 0.34 + 0.04 : n1.r * 0.50 + n2.r * 0.20 + fold * 0.24);
					soot = max(soot, smoothstep(0.26, 0.06, h));	// burnt out: smoke, not a black hole
					h -= 0.16 * soot * (1.0 - soot) * 4.0 * (look == 3 ? 1.0 : 0.5);
					const float glow = saturate(a.heat * 1.4 + 0.24 * (1.0 - smoothstep(1.2, 2.2, b))) * (1.0 - a.gone);
					const float ember = (look == 3 ? saturate(vein * 1.25 - 0.10) : saturate(fold * 1.15 - 0.10)) * glow;
					const float3 lamp = AlphaFire(0.72) * (live * saturate(0.75 - 0.75 * u.z) * (0.25 + 0.5 * fine));	// lit from below by the fire
					const float3 tint = look == 3 ? float3(0.20, 0.185, 0.175) : float3(0.36, 0.335, 0.31);
					const float3 smoke = tint * (lerp(day, dot(day, float3(0.35, 0.45, 0.20)), 0.6) * (0.16 + 1.35 * relief * relief) + sky * (0.25 + 0.45 * lump)) * (1.0 - 0.50 * fold) * (1.0 - 0.60 * live) + lamp * 0.34;
					const float3 L = lerp(AlphaFire(h) * 1.16, smoke + AlphaFire(ember * 0.80) * 1.0, soot) + float3(1.0, 0.84, 0.52) * (flash * 0.55 * face * face);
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
	const float ign = saturate((t - 0.70) / 0.38), front = 23.0 * pow(ign, 1.3);
	const float mist = smoothstep(0.18, 0.45, t) * (1.0 - smoothstep(0.0, 0.11, b));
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
				const float dd = r + (0.5 - ns.r) * 13.0 + (0.5 - nf.a) * 12.0 - front;	// < 0 = burning
				const float burnt = smoothstep(4.0, -34.0, dd);
				const float ext = body * mist * (0.005 + 0.020 * heap) * (1.0 - 0.7 * burnt);
				const float3 L = float3(0.31, 0.36, 0.24) * (day * (0.25 + 0.75 * heap) + sky * 0.5)
					+ AlphaFire(0.66) * ((0.02 + 0.7 * ign) / (1.0 + max(dd, 0.0) * max(dd, 0.0) * 0.010));	// lit from inside
				const float lick = smoothstep(0.36, 0.86, nf.a * 0.60 + nf.g * 0.45);
				const float3 E = AlphaFire(0.36 + 0.52 * lick) * (body * mist * smoothstep(3.0, -3.0, dd) * smoothstep(-46.0, -4.0, dd) * (0.15 + lick) * lerp(0.050, 0.022, smoothstep(14.0, 30.0, r)));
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
		const float sp = smoothstep(0.42, 0.62, t) * (1.0 - smoothstep(0.0, look == 3 ? 0.13 : 0.09, b)) * (look == 3 ? 1.10 : 1.0);
		[branch] if (sp > 0.003)
		{
			const float along = dot(C - O, dir) / dot(dir, dir);
			const float3 nr = O + dir * along - C;
			const float r2 = dot(nr, nr), rc = 6.0 + 5.0 * ign;
			const float flick = 0.80 + 0.20 * sin(t * 71.0) * sin(t * 43.0 + 1.0);
			const float vis = saturate((tEnd - along) / 12.0 + 0.8);
			const float w = saturate(1.0 - r2 / 3600.0);
			col += (float3(0.98, 0.98, 1.0) * (1.5 * exp(-r2 / (rc * rc))) + float3(1.0, 0.70, 0.36) * (0.26 * exp(-r2 / (rc * rc * 7.0)))) * (sp * flick * vis * w * w);
		}
	}

	// ----------------------------------------------------------------------------------------------- what is thrown out
	const float ringR = 28.0 + 44.0 * (1.0 - exp(-max(b, 0.0) / 0.42));
	[branch] if (look == 2 && b > 0.0 && b < 2.2)
	{
		// dust kicked up over the ground: a low torn skirt, thin enough to see the units in it
		const float dust = smoothstep(0.0, 0.08, b) * (1.0 - smoothstep(0.30, 1.6, b));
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
					const float sT = exp(-dens * dust * 0.150 * dt);
					const float3 L = float3(0.300, 0.250, 0.210) * (day * (0.12 + 1.25 * dn.g * dn.g + 0.35 * saturate(q.z / hw)) + sky * 0.30) + AlphaFire(0.62) * (live * (0.13 - 0.06 * night) * smoothstep(12.0, -22.0, x) * dn.g);
					cd += Td * (1.0 - sT) * L;
					Td *= sT;
				}
				col = cd + Td * col;
				T *= Td;
			}
		}
	}
	// fragments: the last part of every one's path as a few straight pieces, measured on the screen (no plane to be cut by)
	[branch] if (b > 0.0 && b < 1.5)
	{
		const int trails = look == 1 ? 0 : (look == 3 ? 11 : 15), all = trails + (look == 3 ? 24 : 16);
		const float pix = length(g_k.x * g_right.xyz) * g_low.x;	// a small pixel's width at distance 1
		const float fwd = 1.0 / dot(dir, g_fwd.xyz);
		const float2 eye = float2(dot(dir, g_right.xyz), dot(dir, g_up.xyz)) * fwd;
		[loop] for (int i = 0; i < all; ++i)
		{
			const bool spark = i >= trails;
			const float3 rn = AlphaHash(i + floor(off.x * 100.0) * 0.13), rm = AlphaHash(i + 61.0);
			const float life = spark ? 0.40 + 0.75 * rm.x : (look == 3 ? 0.75 + 0.65 * rm.x : 0.70 + 0.60 * rm.x);
			const float age = b - (spark ? 0.0 : 0.10 * rm.y);
			[branch] if (age > 0.0 && age < life)
			{
				const float az = 6.2831853 * rn.x;
				float sa, ca;
				sincos(az, sa, ca);
				const float drag = spark ? 1.7 : (look == 3 ? 1.5 : 1.8), g = spark ? 95.0 : (look == 3 ? 110.0 : 165.0);
				const float vr = spark ? 80.0 + 120.0 * rn.y : (look == 3 ? 100.0 + 95.0 * rn.y : 60.0 + 115.0 * rn.y);
				const float vz = spark ? 50.0 + 150.0 * rn.z : (look == 3 ? 85.0 + 125.0 * rn.z : 160.0 + 170.0 * rn.z * rn.z);
				const float tail = min(spark ? 0.045 : (look == 3 ? 0.38 + 0.34 * rm.z : 0.44 + 0.26 * rm.z), age);
				const int pieces = spark ? 1 : 4;
				float2 prev = 0.0;
				float prevD = 0.0, prevZ = 0.0, best = 1e6, bs = 0.0, bd = 1.0, bz = 0.0;
				[loop] for (int j = 0; j <= pieces; ++j)
				{
					const float tr = age - tail * j / pieces, e = (1.0 - exp(-drag * tr)) / drag;
					const float h = 9.0 + vr * e, z = 14.0 + (vz + g / drag) * e - g * tr / drag + (spark ? 0.0 : 5.0 * (age - tr));
					const float3 v = float3(ca * h, sa * h, z) - O;
					const float dp = dot(v, g_fwd.xyz);
					const float2 c = float2(dot(v, g_right.xyz), dot(v, g_up.xyz)) - eye * dp;
					if (j > 0)
					{
						const float2 ba = c - prev;
						const float f = saturate(-dot(prev, ba) / max(dot(ba, ba), 1e-4)), dist = length(prev + ba * f), sn = (j - 1 + f) / pieces;
						const float w = spark ? 1.0 : (look == 3 ? 0.50 + 0.9 * sn : 0.40 + 1.10 * sn);	// (the nearest piece, by its own width)
						if (dist / w < best)
						{
							best = dist / w;
							bs = sn;
							bd = lerp(prevD, dp, f);
							bz = lerp(prevZ, z, f);
						}
					}
					prev = c;
					prevD = dp;
					prevZ = z;
				}
				const float w1 = spark ? 0.40 : (look == 3 ? 3.6 : 6.6) * (0.60 + 0.7 * rm.y);
				const float w = max(w1, pix * bd * 0.75), x = best / w;
				[branch] if (x < 1.6 && bd > 1.0)
				{
					const float tt = bd * fwd;
					const float open = smoothstep(-1.0, 2.0, bz) * saturate((tEnd - tt) * 0.3 + 0.3) * (1.0 - smoothstep(0.62, 1.0, age / life));
					const float before = tt < tFront ? 1.0 : 0.0, thru = lerp(T, 1.0, before);
					[branch] if (spark)
						col += thru * AlphaFire(0.96 - 0.35 * saturate(b)) * (1.9 * exp(-x * x) * (1.0 - 0.7 * bs) * open * (w1 / w * 0.6 + 0.4));
					else
					{
						const float3 q = O + dir * tt;
						const float4 tn = g_noise.SampleLevel(g_wrap, (q + float3(0.0, 0.0, i * 17.0)) * 0.034 + off, 0);
						const float broken = lerp(1.0, smoothstep(0.30, 0.62, tn.g * 0.7 + tn.b * 0.3), saturate(bs * 1.6 - 0.35));
						const float body = smoothstep(1.0, 0.20, x + (0.5 - tn.g) * (look == 3 ? 1.1 : 1.5) * saturate(bs * 3.0 + 0.1)) * (1.0 - bs * bs * bs) * broken * open;
						// a small bright head, then fire (3) or earth (2), then thin smoke
						const float burn = look == 3 ? saturate(1.25 - 1.35 * bs) * saturate(1.7 - 1.3 * age / life) : saturate(0.55 - 3.5 * bs) * step(0.5, rm.y);
						const float3 earth = (look == 3 ? float3(0.17, 0.150, 0.135) : float3(0.27, 0.205, 0.150)) * (day * (0.22 + 0.95 * tn.g) + sky * 0.30) + AlphaFire(0.62) * (live * (look == 3 ? 0.22 : 0.09) * (1.0 - bs));
						const float3 L = lerp(earth, AlphaFire(0.36 + 0.46 * burn + 0.35 * (tn.g - 0.45) - 0.14 * x) * 1.35, saturate(burn * 1.7 - 0.10 - 0.35 * x));
						const float al = saturate(body * (look == 3 ? 1.0 : 1.5)) * lerp(T, 1.0, before);
						col = lerp(col, L * thru, al);
						T *= 1.0 - al;
					}
				}
			}
		}
	}

	// ----------------------------------------------------------------------------------------------- the shock ring: thin, sharp and fast
	[branch] if (look == 2 && b > 0.0 && b < 0.42)
	{
		const float rs = 34.0 + 62.0 * pow(saturate(b / 0.42), 0.75), fade = smoothstep(0.0, 0.02, b) * (1.0 - smoothstep(0.17, 0.42, b));
		// on the ground and over what stands there
		if (solid)
		{
			const float x = length(float3(P.xy, P.z * 0.7)) - rs;
			const float torn = smoothstep(0.28, 0.72, g_noise.SampleLevel(g_wrap, float3(P.xy / max(length(P.xy), 1.0) * 1.7, b * 1.5) + off, 0).r);
			const float line0 = (x > 0.0 ? exp(-x * x * 0.16) : 0.55 * exp(-x * x * 0.12) + 0.45 * exp(x * 0.13)) * (0.45 + 0.55 * torn);
			res.groundKeep *= 1.0 - 0.18 * fade * exp(-(x + 7.0) * (x + 7.0) * 0.03);
			col += T * float3(1.0, 0.80, 0.58) * (line0 * fade * 0.50 * (0.35 + 0.65 * dot(day, 0.333)));
		}
		// the thin skin of squeezed air over it
		const float A = dot(dir, dir), B = dot(O, dir), mid = -B / A;
		const float near = length(O + dir * mid) / rs;
		const float3 sp = O + dir * mid;
		const float tear = smoothstep(0.30, 0.75, g_noise.SampleLevel(g_wrap, sp / rs * 0.45 + off, 0).r);
		const float skin = exp(-abs(near - 0.97) * (near > 0.97 ? 90.0 : 22.0)) * (0.45 + 0.65 * tear);
		const float above = saturate((O.z + dir.z * mid) * 0.08) * (mid < tEnd ? 1.0 : 0.4);
		col += float3(1.0, 0.93, 0.84) * (skin * fade * above * 0.10);
	}

	// ----------------------------------------------------------------------------------------------- embers, the ground, the light
	const float glowing = smoothstep(0.05, 0.45, b) * (1.0 - smoothstep(look == 3 ? 1.7 : 1.1, look == 3 ? 3.2 : 2.2, b));
	[branch] if (glowing > 0.01 && pr < 230.0)
		col += AlphaEmbers(O, dir, tEnd, t, glowing * (look == 3 ? 1.0 : 0.72), look == 3 ? 62.0 : 52.0) * (0.45 + 0.55 * T);
	[branch] if (solid && T > 0.02)
	{
		[branch] if (b > 0.0 && pr < 60.0)
		{
			// scorched earth with cracks that cool down
			const float4 gn = g_noise.SampleLevel(g_wrap, float3(P.xy, 5.0) * 0.027 + off, 0);
			const float area = saturate((46.0 - pr) / 26.0 + (gn.r - 0.5) * 1.1) * saturate(1.0 - P.z * 0.10);
			const float cool = 1.0 - smoothstep(1.0, 2.9, b);
			res.groundKeep *= 1.0 - 0.45 * area * (1.0 - smoothstep(3.2, 5.6, b));
			col += T * AlphaFire(0.30 + 0.50 * cool) * (area * saturate(1.0 - abs(gn.a - 0.5) * 11.0) * cool * smoothstep(0.38, 0.66, gn.g) * (look == 3 ? 0.50 : 0.28));
		}
		// the fire lights the ground and everything standing there
		const float3 F = P - C;
		const float early = (t < 0.5 ? 0.0 : ign * (b < 0.0 ? 1.0 : 0.0));
		const float lamp = win * win * ((live * (look == 3 ? 1.40 : 1.2) + early * 0.3) / (1.0 + dot(F, F) / (a.R * a.R * 1.6 + 300.0)) + flash * 0.9 * exp(-dot(F, F) / 9000.0));
		res.groundKeep *= 1.0 + 0.60 * lamp / (0.65 + lamp);
		col += T * float3(0.170, 0.058, 0.008) * (lamp * (1.0 + 1.6 * night));
	}
	{
		// the glow in the air
		const float along = max(dot(C - O, dir) / dot(dir, dir), 0.0);
		const float3 nr = O + dir * along - C;
		const float b2 = dot(nr, nr), w = saturate(1.0 - b2 / (reach * reach * 0.8));
		const float vis = saturate((tEnd - (along - a.R)) / (1.5 * a.R));
		col += (AlphaFire(0.62) * (live * 0.12 * exp(-b2 / (a.R * a.R * 2.4))) + float3(1.0, 0.72, 0.36) * (flash * 0.24 * exp(-b2 / 2600.0))) * (w * w * vis);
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
