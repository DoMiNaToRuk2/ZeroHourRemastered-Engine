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

// NEUTRON SHELL, richer looks (part of clouds.hlsl: the neutron BLAST with c5.z = 1, 2 or 3; 0 is Neutron() in clouds.hlsl). The same
// blast as the approved one - its low flat yellow-orange fire ring at the same radius and moment, dark puffs, a white-hot heart, the
// rising yellow-orange fireball, grey-brown smoke - but everything is a real volume now:
//   1 "Richer":	boiling fire inside the ring, a molten rim, lumpy lit puffs, a rolling fireball with dark curling billows, a few embers
//   2 "Cinematic":	that, with a low front of dust driven out over the ground, burning scraps on smoke trails, sparks, smoke that lingers
//   3 "Maximum":	that ring crowned with flames, a fireball that mushrooms on a stem of fire, a rain of embers, embers left on the ground
// Constants: c0 = foot, reach; c2 = the dust's colour; c3 = the light of the hour (day and night); c4.x = calm (a dark map needs less light); c7.x = ring radius / reach, c7.z = age in seconds.

#define NL_TAU 6.2831853

float NlSmooth(float a, float b, float x) { return smoothstep(a, b, x); }

float4 NlNoise(float3 p) { return g_noise.SampleLevel(g_wrap, p, 0); }

/// How white the hottest fire is (2 only: its heart, the middle of its ring and fireball glow cream-white, the cooler fire stays gold and orange)
static float s_nlWhite = 0.0;

/// Glowing fire at 0..1: dark red, orange, gold, pale yellow (never flat white: the detail has to stay)
float3 NlFire(float h)
{
	h = saturate(h);
	float3 c = float3(1.0, 0.13 + 0.80 * h * h, 0.012 + 0.40 * h * h * h * h);
	c = lerp(c, float3(1.0, 0.94, 0.84), s_nlWhite * NlSmooth(0.48, 0.88, h));
	return c * (h * (0.30 + 2.60 * h * h));
}

struct NlRay
{
	float3 O, dir;	// from the blast's foot; world units
	float tEnd;		// the solid scene
	float jit;
	float3 sun, sky, dust;	// the light of the hour; the colour of the ground's dust
};

/// How much of the fire's light the ground takes: less where it is pale and colourless (snow must not go white or look like sand)
float NlWarm(float3 dust)
{
	const float hi = max(dust.r, max(dust.g, dust.b)), lo = min(dust.r, min(dust.g, dust.b));
	return lerp(0.50, 1.0, saturate((hi - lo) / hi * 3.5));
}

/// Limits a cover to most, softly
float NlLimit(float cover, float most) { return cover * pow(1.0 + pow(cover / most, 4.0), -0.25); }

/// Items to draw of so many: fewer at a lower cloud quality and when many clouds share the frame's budget
int NlCount(float most, float budget) { return (int)(most * saturate(0.30 + 0.70 * budget / 64.0)); }

/// The ring of fire (0 .. 0.7 s): marched through the flat slab it lives in, so it has a near and a far side and real flames in it
void NlRing(NlRay y, float R, float age, float look, float3 off, int steps, inout float3 col, inout float T)
{
	const float rimLife = 1.0 - NlSmooth(0.42, 0.72, age);
	if (rimLife <= 0.003)
		return;
	const float mid = 48.0, big = look > 2.5 ? 1.0 : 0.0;
	const float hLow = 0.12 * R + 3.0, hTop = 0.12 * R + 3.0 + big * (0.075 * R + 1.5) + (look > 1.5 && big < 0.5 ? 0.05 * R : 0.0);
	const float iz = 1.0 / (abs(y.dir.z) > 0.05 ? y.dir.z : -0.05);
	const float ta = (mid + hTop - y.O.z) * iz, tb = (mid - hLow - y.O.z) * iz;
	float t0 = max(min(ta, tb), 0.5), t1 = min(max(ta, tb), y.tEnd);
	// only where the ring can be
	const float2 hd = y.dir.xy;
	const float A = max(dot(hd, hd), 1e-5), B = dot(y.O.xy, hd), Rout = 1.22 * R + 3.0;
	const float disc = B * B - A * (dot(y.O.xy, y.O.xy) - Rout * Rout);
	if (disc <= 0.0)
		return;
	const float sq = sqrt(disc);
	t0 = max(t0, (-B - sq) / A);
	t1 = min(t1, (-B + sq) / A);
	if (t1 <= t0)
		return;
	const float young = 1.0 - NlSmooth(0.10, 0.50, age);	// it fills the ring at first and then burns off from the middle
	const float open = NlSmooth(0.04, 0.50, age);
	const float dt = (t1 - t0) / steps, iR = 1.0 / R;
	const float tube = 0.052 + 0.02 * young + 0.009 * big;
	[loop] for (int k = 0; k < steps && T > 0.03; ++k)
	{
		const float3 p = y.O + y.dir * (t0 + (k + 0.15 + 0.70 * y.jit) * dt);
		const float3 q = float3(p.xy, p.z - mid) * iR;	// (the billows grow with it)
		const float r = length(q.xy);
		const float3 nq = float3(q.xy * (0.50 - 0.10 * age), q.z * 0.62 - age * 0.34) + off * 0.013;
		const float4 n = NlNoise(nq);
		const float4 m = NlNoise(nq * 2.7 + (n.rga - 0.5) * 0.30 + float3(0.0, 0.0, -age * 0.5));
		// the rim: a tube of molten fire, its edge torn by the noise, flames standing on it
		const float wob = (n.a - 0.5) * 0.050 + (m.g - 0.5) * 0.050;
		const float up = max(q.z, 0.0);
		const float tall = 0.10 + 0.03 * (look > 1.5 ? 1.0 : 0.0) + 0.075 * big;
		const float tongue = lerp(0.25 + 1.15 * m.r, 0.18 + 1.60 * NlSmooth(0.42, 0.76, m.r * 0.6 + n.b * 0.4), big);	// (3: single tongues stand up)
		const float dr = r - (0.945 + wob) - up * 0.05, dz = q.z > 0.0 ? q.z * (0.052 / (tall * tongue)) : q.z * 0.85;
		const float dd = length(float2(dr * (dr > 0.0 ? 1.0 : 0.62), dz));
		const float rim = NlSmooth(tube * 1.75, tube * 0.25, dd + (0.5 - m.b) * 0.035);
		// the fire inside: billows with clear air between, thickest at the ring
		const float thick = 0.085 + 0.05 * (n.r - 0.5) + 0.03 * r;
		const float body = NlSmooth(1.0, 0.35, abs(q.z) / thick) * NlSmooth(0.99, 0.90, r + wob);
		const float bil = n.r * 0.50 + m.g * 0.34 + m.b * 0.16;
		const float fill = NlSmooth(0.26 + 0.36 * open, 0.52 + 0.36 * open, bil + 0.42 * (r - 0.60) * (0.4 + open)) * body;
		const float dens = max(rim * 1.25, fill * (0.62 + 0.25 * young));
		// thin glowing air between: the ring is one see-through sheet of light, as it always was
		const float3 air = lerp(lerp(float3(1.0, 0.27, 0.03), float3(1.0, 0.50, 0.06), young), float3(1.0, 0.72, 0.42), s_nlWhite * young);
		col += T * air * (body * rimLife * dt * iR * (0.9 + 1.7 * young) * (0.45 + 0.9 * n.r));
		if (dens > 0.004)
		{
			const float vein = saturate(m.g * 1.5 - 0.35);
			float h = max(rim * (0.72 + 0.22 * m.r + 0.08 * young), fill * (0.42 + 0.42 * vein + 0.14 * young));
			h -= 0.24 * NlSmooth(0.30, 0.68, age) + up * (0.7 - 0.42 * big);	// golden while it is young, orange when it goes
			const float sT = exp(-dens * rimLife * dt * iR * 15.0);
			col += T * (1.0 - sT) * NlFire(h) * 1.18;
			T *= lerp(1.0, sT, 0.55);	// (hot air: what stands in it stays in sight)
		}
	}
}

/// The fireball's outline (before the noise): a ball that rolls over into a cap on a stem
float NlBallField(float3 q, float Rb, float zb, float cap, float stem, out float rho)
{
	const float r = length(q.xy), z = q.z - zb;
	const float ball = length(float3(q.xy, z * 1.06)) - Rb;
	rho = length(float2(r - 0.60 * Rb, z + 0.06 * Rb));
	const float ring = length(float2(r - 0.60 * Rb, (z + 0.06 * Rb) * 1.12)) - 0.47 * Rb;
	const float crown = length(float3(q.xy, (z - 0.02 * Rb) * 1.45)) - 0.80 * Rb;
	float d = lerp(ball, SMin(ring, crown, 0.25 * Rb), cap);
	if (stem > 0.01)
	{
		const float hz = saturate(q.z / max(zb, 1.0)), f = 1.0 - hz;
		const float s = max(r - Rb * stem * (0.26 + 0.42 * f * f * f + 0.14 * hz * hz * hz), q.z - zb);
		d = SMin(d, s, 0.20 * Rb);
	}
	return d;
}

/// The heart, the fireball it becomes and the smoke that is left of it
void NlBall(NlRay y, float age, float look, float3 off, int steps, inout float3 col, inout float T, out float heat)
{
	const float big = look > 2.5 ? 1.0 : 0.0, cine = look > 1.5 ? 1.0 : 0.0;
	const float s = age - 0.34;
	heat = 0.0;
	if (s <= 0.0)
		return;
	// (as big as the game's: still growing 1.4 s after the hit)
	const float Rb = (6.0 + 20.5 * (1.0 - exp(-s / 0.24)) + 9.0 * NlSmooth(0.20, 1.10, s) + 3.0 * NlSmooth(1.2, 2.8, s)) * (1.0 + 0.08 * big);
	const float zb = 47.0 + 8.0 * NlSmooth(0.1, 1.0, s) + (17.0 + 7.0 * cine) * NlSmooth(0.6, 3.2, s) + 11.0 * big * NlSmooth(0.2, 1.1, s);
	const float capA = NlSmooth(0.35, 1.15, s) * (0.55 + 0.20 * cine + 0.25 * big);
	const float stem = NlSmooth(0.25, 0.9, s) * (0.30 + 0.35 * cine + 0.45 * big);
	heat = 1.0 - 0.10 * NlSmooth(0.15, 0.9, s) - 0.86 * NlSmooth(1.10 + 0.06 * big, 1.84 + 0.26 * big, s);
	const float last = look < 1.5 ? 2.5 : (big > 0.5 ? 3.6 : 4.4);	// (seconds after which the last smoke is gone)
	const float gone = NlSmooth(look < 1.5 ? 1.45 : last * 0.42, last, s);
	const float in_ = NlSmooth(0.0, 0.10, s);

	const float side = 1.40 * Rb, top = zb + 1.35 * Rb;
	const float3 mn = float3(-side, -side, stem > 0.01 ? 0.0 : zb - side), mx = float3(side, side, top);
	const float3 inv = 1.0 / (abs(y.dir) > 1e-5 ? y.dir : (y.dir >= 0.0 ? 1e-5 : -1e-5));
	const float3 a = (mn - y.O) * inv, b = (mx - y.O) * inv, lo = min(a, b), hi = max(a, b);
	const float t0 = max(max(max(lo.x, lo.y), lo.z), 0.5), t1 = min(min(min(hi.x, hi.y), hi.z), y.tEnd);
	if (t1 <= t0)
		return;
	const float minStep = 0.085 * Rb, soft = (0.13 + 0.22 * gone) * Rb, amp = 0.44 * Rb, iRb = 1.0 / Rb;
	const float3 fireLight = NlFire(0.30 + 0.45 * heat);
	const float spin = 1.5 * (1.0 - exp(-s * 0.8));
	float t = t0 + y.jit * minStep;
	[loop] for (int k = 0; k < steps && t < t1 && T > 0.02; ++k)
	{
		const float3 q = y.O + y.dir * t;
		float rho;
		const float d0 = NlBallField(q, Rb, zb, capA, stem, rho);
		float step = max(d0 - amp, minStep);
		[branch] if (d0 < amp + soft)
		{
			// the billows roll over: up in the middle, out and down at the sides
			const float r = length(q.xy) + 1e-3, z = q.z - zb;
			const float turn = spin * exp(-rho * rho * iRb * iRb * 2.2) * NlSmooth(0.0, 0.40 * Rb, r);
			float2 v = float2(r - 0.60 * Rb, z + 0.06 * Rb), sc;
			sincos(turn, sc.x, sc.y);
			v = float2(v.x * sc.y - v.y * sc.x, v.x * sc.x + v.y * sc.y);
			float3 nq = float3(q.xy / r * (v.x + 0.60 * Rb), v.y - 0.06 * Rb) * iRb;
			nq.z -= s * 0.30 * (1.0 - capA);
			nq = nq * 0.30 + off * 0.011;
			const float4 n = NlNoise(nq);
			const float bil = n.r * 0.80 + n.g * 0.20;
			float d = d0 - amp * (bil * 2.0 - 0.95);
			step = max(d * 0.6, minStep);
			[branch] if (d < soft * 1.7)
			{
				const float4 f = NlNoise(nq * 2.6 + 0.37 + (n.rga - 0.5) * 0.16);
				const float4 g = NlNoise(nq * 7.3 + 0.11);
				const float fine = f.g * 0.55 + g.g * 0.30 + g.b * 0.15;
				d += (0.5 - fine) * 0.30 * Rb;
				d += gone * Rb * (0.10 + 1.05 * (1.0 - bil));	// it is eaten into wisps
				const float dens = saturate(0.5 - d / soft * 0.5) * NlSmooth(0.0, 11.0, q.z + 5.0 * (fine - 0.5));	// (soft where the stem meets the ground)
				step = dens > 0.004 ? minStep : max(d * 0.6, minStep * 0.6);
				[branch] if (dens > 0.004)
				{
					const bool isStem = z < -0.75 * Rb;
					const float low = saturate(-z * iRb - 0.7);
					const float ext = dens * dens * 15.0 * iRb * (1.0 - gone) * (1.0 - 0.5 * gone) * (1.0 - 0.55 * low);
					// what bulges out has cooled to dark smoke; the cracks between show the fire in it
					const float crack = 1.0 - saturate(bil * 0.78 + fine * 0.84 - 0.29);
					const float inside = saturate(-d0 * iRb * 1.7);
					const float top_ = saturate(z * iRb + 0.15);
					float h = heat * 0.84 + (crack - 0.50) * (1.55 + 0.20 * (1.0 - heat)) + inside * 0.12 - top_ * 0.10 * (1.0 - heat) + 0.02 + 0.20 * exp(-s * 7.0);
					h += low * (0.16 * big * heat - 0.20 * (1.0 - big));
					h *= saturate(heat * 6.0);
					h -= 0.60 * max(h - 0.68, 0.0);	// (not burnt out to white: its billows stay to be seen)
					h = max(h, (crack * 1.45 - 0.66) * (1.0 - NlSmooth(1.2, 2.2 + 0.5 * big, s)));	// embers in the deepest cracks
					// sun, sky, and the fire's own light on the smoke
					float dum;
					const float sd = NlBallField(q + g_sun.xyz * (0.30 * Rb), Rb, zb, capA, stem, dum);
					const float sun = saturate(0.42 + (sd + amp * (0.5 - bil) * 1.7) * iRb * 2.3) * (1.0 - gone) + (0.35 + 0.55 * fine) * gone;
					const float under = saturate(0.55 - z * iRb * 0.5);
					const float3 smoke = lerp(float3(0.165, 0.15, 0.138), float3(0.37, 0.335, 0.30), saturate(0.80 * NlSmooth(0.8, 2.1, s) + 0.2 * fine));	// (grey-brown; it pales slowly)
					const float3 L = smoke * (y.sun * (sun * (1.20 - 0.15 * cine)) + y.sky * (0.30 + 0.45 * fine))
						+ fireLight * (0.17 * (1.0 - gone) * under * (0.4 + 0.9 * crack) * saturate(heat * 3.0)) + NlFire(h) * 1.10;
					const float sT = exp(-ext * minStep * in_);
					col += T * (1.0 - sT) * L;
					T *= sT;
				}
			}
		}
		t += step;
	}
}

/// Lumps of dark smoke thrown out by it, in a few clumps (one big, others round it): round, soft, lit by the fire on its side and by
/// the sun; they hang about for a while. keep = what is still seen through them.
void NlPuffs(NlRay y, float R, float age, float look, float calm, float budget, float3 off, inout float3 col, inout float T, out float keep)
{
	const float last = look < 1.5 ? 2.3 : (look > 2.5 ? 3.4 : 4.4);
	const float live = NlSmooth(0.0, 0.05, age) * (1.0 - NlSmooth(last * 0.60, last, age));
	const int clumps = 7, count = NlCount(look > 2.5 ? 30.0 : 28.0, budget);
	const float wide = NlSmooth(0.38, 0.80, age);	// (soft all through once the ring is gone)
	const float grow = 1.0 + 0.80 * NlSmooth(0.15, 1.7, age) + 0.55 * NlSmooth(1.6, 3.8, age);
	const float3 mid = float3(0.0, 0.0, 46.0);
	keep = 1.0;
	if (live <= 0.003 || length(cross(mid - y.O, y.dir)) > 1.3 * R + 30.0)
		return;
	const float ringLit = 1.0 - NlSmooth(0.30, 0.66, age), ballLit = NlSmooth(0.36, 0.5, age) * (1.0 - NlSmooth(1.2, 2.1, age));
	const float old = NlSmooth(1.0, 2.4, age);
	const float2 fwd = normalize(g_fwd.xy + 1e-4);
	float3 c3 = 0.0;
	[loop] for (int i = 0; i < count; ++i)
	{
		const int g = (int)((uint)i % (uint)clumps);
		const float3 h = frac(float3(0.6180, 0.7549, 0.5698) * (i + 1.0) + off * 0.137);
		const float3 hg = frac(float3(0.7549, 0.5698, 0.6180) * (g + 1.0) + off * 0.093);
		const bool lead = i < clumps;
		const float size = (lead ? 9.0 + 5.0 * h.x : 3.6 + 5.6 * h.y * h.y + 1.5 * h.x) * grow * min(R / 60.0, 1.0);
		float sn, cs;
		sincos((g + 0.65 * hg.x) * (NL_TAU / clumps) + off.y + 0.16 * (age - 0.5) * (hg.z - 0.5), sn, cs);
		float2 at = float2(cs, sn) * (0.46 + 0.34 * hg.y);
		if (!lead)	// round its clump's big one
			at += (h.xz - 0.5) * 0.46;
		at *= min(1.0, 0.84 / max(length(at), 0.01));
		const float3 c = float3(at * (R * (1.0 + 0.05 * age)), 24.0 + 9.0 * hg.z + (lead ? 0.0 : 16.0 * (h.y - 0.3)) + age * (5.0 + 8.0 * hg.y));
		const float m = dot(c - y.O, y.dir);
		const float3 e = (y.O + y.dir * m - c) / size;
		const float w = dot(e, e);
		[branch] if (w < 2.4 && m > 1.0)
		{
			// a lumpy ball: its near side is pushed about by the noise
			const float3 on = e - y.dir * sqrt(max(1.0 - w, 0.0)) * 0.9;
			const float3 u = on * lerp(0.0125 * size, 0.13, wide) + h * 2.7 + float3(0.0, 0.0, -age * 0.07);
			const float4 n = NlNoise(u);
			const float4 f = NlNoise(u * 2.8 + (n.rga - 0.5) * 0.2);
			const float lump = lerp(n.g * 0.45 + f.g * 0.38 + f.b * 0.17, n.g * 0.62 + f.g * 0.30 + f.b * 0.08, wide);
			float dens = NlSmooth(1.18, 0.36 - 0.08 * wide - 0.2 * old, sqrt(w) + (0.52 - 0.10 * wide - lump) * (1.0 + 0.4 * old)) * saturate((y.tEnd - m) / size + 0.7);
			dens *= live * (0.95 - 0.45 * old) * saturate(1.1 - 0.75 * ringLit * dot(at, fwd));
			if (dens > 0.003)
			{
				const float3 N = normalize(on + (lump - 0.5) * 0.6 * float3(n.a - 0.5, n.r - 0.5, 0.4));
				const float3 toFire = normalize(float3(0.0, 0.0, 54.0) - c);
				const float facing = saturate(dot(N, toFire) * 0.6 + 0.4);
				const float sun = saturate(dot(N, g_sun.xyz) * 0.6 + 0.4);
				const float thin = 1.0 - dens;	// (its soft edge glows against the fire)
				const float3 smoke = lerp(float3(0.150, 0.168, 0.200), float3(0.24, 0.26, 0.285), old) * (0.50 + 1.0 * lump);
				const float3 lit = float3(1.0, 0.40, 0.065) * (calm * facing * facing * (0.35 + lump) * (0.62 * ringLit * (0.7 + 0.9 * thin) + 0.17 * ballLit * saturate(1.3 - length(at))));
				const float3 L = smoke * (y.sun * (1.35 * sun) + y.sky * (0.45 + 0.35 * N.z)) + lit;
				c3 = lerp(c3, L, dens);
				keep *= 1.0 - dens;
			}
		}
	}
	// never a wall: from 0.6 s on what stands in it stays readable
	const float cover = 1.0 - keep, most = lerp(1.4, 0.64, NlSmooth(0.36, 0.72, age));
	const float thin2 = cover > 1e-3 ? NlLimit(cover, most) / cover : 1.0;
	keep = 1.0 - cover * thin2;
	col += T * c3 * thin2;
	T *= keep;
}

/// Sparks and embers: thrown out, falling, going out. Streaks that taper while they are fast, dots when they float down.
/// behind = what is seen through the fireball
float3 NlEmbers(NlRay y, float R, float age, float look, float budget, float3 off, float behind)
{
	const bool cine = look > 1.5 && look < 2.5;
	const int count = NlCount(look < 1.5 ? 24.0 : (cine ? 52.0 : 64.0), budget);
	const float3 mid = float3(0.0, 0.0, 45.0);
	float3 sum = 0.0;
	if (length(cross(mid - y.O, y.dir)) > min(118.0, 30.0 + 260.0 * age))
		return sum;
	const float ballT = dot(float3(0.0, 0.0, 58.0) - y.O, y.dir), ballR = 30.0 * NlSmooth(0.34, 1.0, age);
	[loop] for (int i = 0; i < count; ++i)
	{
		const float3 h = frac(float3(0.7548, 0.5698, 0.6180) * (i + 3.0) + off * 0.071 + 0.013 * i * float3(1.0, 2.0, 3.0));
		const bool late = cine ? (i & 1) != 0 : (i & 3) != 0;	// most of them come out of the fireball (2: half of them run out with the ring)
		const float born = late ? 0.40 + 0.55 * h.y * h.y : 0.02 + 0.10 * h.z;
		const float a = age - born, life = (late ? 1.1 : 0.70) + (look > 2.5 ? 1.5 : 0.9) * h.z;
		if (a <= 0.0 || a >= life)
			continue;
		float sn, cs;
		sincos(h.x * NL_TAU, sn, cs);
		const float drag = late ? 1.7 : 4.2, sp = late ? 42.0 + 78.0 * frac(h.y * 5.3) : 375.0 + 95.0 * h.y;	// (the early ones run with the rim, a little past it)
		const float lift = late ? 48.0 + 60.0 * frac(h.z * 3.7) : 42.0 * h.z;
		const float2 aa = float2(a, max(a - (late ? 0.030 : 0.055), 0.0));
		const float2 travel = (1.0 - exp(-aa * drag)) / drag;
		const float2 z = max(50.0 + lift * travel - 34.0 * aa * aa * (late ? 1.0 : 1.5), 1.5);
		const float3 p0 = float3(float2(cs, sn) * (sp * travel.x), z.x), p1 = float3(float2(cs, sn) * (sp * travel.y), z.y);
		// the ray against the streak from where it is to where it was
		const float m = dot(p0 - y.O, y.dir);
		if (m > y.tEnd + 2.0)
			continue;
		const float3 on = y.O + y.dir * m, seg = p1 - p0;
		const float3 sg = seg - y.dir * dot(seg, y.dir), dv = on - p0;
		const float g = saturate(dot(dv, sg) / max(dot(sg, sg), 1e-3));
		const float3 e = dv - sg * g;
		const float size = (0.34 + 0.44 * h.y * frac(h.x * 9.7) + 0.10 * h.z) * (1.0 - 0.65 * g);
		const float d2 = dot(e, e) / (size * size);
		if (d2 > 30.0)
			continue;
		const float x = a / life, glow = (1.0 - x) * (0.65 + 0.35 * sin(age * (17.0 + 20.0 * h.x) + i));
		const float seen = lerp(1.0, behind, NlSmooth(-20.0, 0.0, m - ballT)) * (late ? NlSmooth(0.75, 1.10, length(p0 - float3(0.0, 0.0, 58.0)) / max(ballR, 1.0)) : 1.0);	// (none in or behind the fireball)
		sum += (NlFire(1.0 - 0.45 * x) * (1.5 * exp(-d2 * 1.1)) + float3(1.0, 0.33, 0.04) * (0.12 * exp(-d2 * 0.16))) * (glow * seen * (1.0 - 0.85 * g));
	}
	return sum;
}

/// Burning scraps flung out, each a small hot head on a long trail of dark smoke: some with the ring, most out of the fireball
void NlTrails(NlRay y, float age, float look, float budget, float3 off, inout float3 col, inout float T)
{
	const float fade = 1.0 - NlSmooth(1.5, 3.0, age);
	if (age <= 0.05 || fade <= 0.003 || length(cross(float3(0.0, 0.0, 45.0) - y.O, y.dir)) > min(112.0, 30.0 + 200.0 * age))
		return;
	const int count = NlCount(look > 2.5 ? 10.0 : 11.0, budget);
	const float ballR = 27.0 * NlSmooth(0.34, 0.9, age);
	[loop] for (int i = 0; i < count; ++i)
	{
		const float3 h = frac(float3(0.7548, 0.5698, 0.6180) * (i + 1.0) + off * 0.211);
		const float3 w = frac(h * 7.13 + 0.31);
		const bool early = (i & 3) == 0;
		const float s = age - (early ? 0.05 + 0.06 * w.x : 0.36 + 0.34 * w.x);
		if (s <= 0.0)
			continue;
		float sn, cs;
		sincos(h.x * NL_TAU + off.x, sn, cs);
		const float drag = early ? 2.4 : 1.25, sp = (early ? 200.0 : 52.0) + 62.0 * h.y, lift = (early ? 30.0 : 48.0) + 62.0 * h.z;
		// when it comes down
		const float fall = min(s, 0.85 + 0.75 * h.z);
		float3 prev = float3(0.0, 0.0, 52.0);
		float best = 1e9, bestA = 0.0, bestM = 0.0;
		[loop] for (int k = 1; k <= 6; ++k)
		{
			const float a = fall * k / 6.0;
			const float3 p = float3(float2(cs, sn) * (sp * (1.0 - exp(-a * drag)) / drag), max(52.0 + lift * a - 66.0 * a * a, 1.0));
			// nearest point of this piece of the path to the ray
			const float3 dv = y.O + y.dir * dot(prev - y.O, y.dir) - prev, seg = p - prev;
			const float3 sg = seg - y.dir * dot(seg, y.dir);
			const float g = saturate(dot(dv, sg) / max(dot(sg, sg), 1e-3));
			const float3 e = dv - sg * g;
			const float past = max(s - fall * (k - 1.0 + g) / 6.0, 0.0);	// how long ago it was there
			const float wide = (0.30 + 0.75 * w.y * w.y) + (3.8 + 3.4 * w.y) * (1.0 - exp(-past * 1.5));
			const float d = length(e) / wide;
			if (d < best)
			{
				best = d;
				bestA = past;
				bestM = dot(prev + seg * g - y.O, y.dir);
			}
			prev = p;
		}
		[branch] if (best < 1.7 && bestM < y.tEnd + 1.0)
		{
			const float3 at = y.O + y.dir * bestM;
			const float4 n = NlNoise(at * 0.021 + h * 3.1 + float3(0.0, 0.0, -bestA * 0.05));
			const float4 f = NlNoise(at * 0.066 + h + (n.rga - 0.5) * 0.2);
			const float lump = n.g * 0.5 + f.g * 0.5;
			const float out_ = NlSmooth(0.80, 1.25, length(at - float3(0.0, 0.0, 57.0)) / max(ballR, 1.0));	// (only what has left the fireball)
			const float body = NlSmooth(1.10, 0.25, best + (0.5 - lump) * (1.2 * saturate(bestA * 6.0)));
			const float dens = body * fade * exp(-bestA * 0.80) * 0.82 * out_;
			const float hot = exp(-bestA * 20.0) * (1.0 - NlSmooth(fall * 0.9, fall * 0.9 + 0.35, s));
			const float3 L = float3(0.125, 0.115, 0.108) * (0.45 + 0.9 * lump) * (y.sun + y.sky * 0.5) + NlFire(0.62 + 0.38 * hot) * (hot * 2.3);
			col += T * dens * L;
			T *= 1.0 - dens * (1.0 - 0.6 * hot);
		}
	}
}

/// Dust driven out over the ground by the blast (2 and 3): a low rolling front with thin dust behind it, lit by the fire
void NlDust(NlRay y, float R, float age, float look, float calm, float3 off, float smokeKeep, int steps, inout float3 col, inout float T)
{
	const float a = age - 0.02;
	const float live = NlSmooth(0.0, 0.10, a) * (1.0 - NlSmooth(1.05, 2.35, a));
	if (live <= 0.003)
		return;
	// (it runs along under the ring of fire, just ahead of it, and then opens into drifting patches)
	const float Rd = R * 1.02 + 2.5, H = 6.0 + (look > 2.5 ? 6.0 : 7.5) * NlSmooth(0.03, 0.4, a) + 6.0 * NlSmooth(0.9, 2.3, a);
	const float open = NlSmooth(0.75, 1.65, a);
	const float iz = 1.0 / (abs(y.dir.z) > 0.05 ? y.dir.z : -0.05);
	const float ta = (H - y.O.z) * iz, tb = (-6.0 - y.O.z) * iz;
	const float t0 = max(min(ta, tb), 0.5), t1 = min(max(ta, tb), y.tEnd);
	if (t1 <= t0)
		return;
	const float3 pm = y.O + y.dir * (0.5 * (t0 + t1));
	if (length(pm.xy) > Rd * 1.22 + 22.0)
		return;
	const float dt = (t1 - t0) / steps;
	const float warm = NlWarm(y.dust);
	float3 c3 = 0.0;
	float t2 = 1.0;
	const float ringLit = NlSmooth(0.0, 0.1, age) * (1.0 - NlSmooth(0.32, 0.70, age)), ballLit = NlSmooth(0.36, 0.55, age) * (1.0 - NlSmooth(1.1, 2.1, age));
	[loop] for (int k = 0; k < steps && T > 0.03; ++k)
	{
		const float3 p = y.O + y.dir * (t0 + (k + y.jit) * dt);
		const float r = length(p.xy) + 1e-3;
		// (carried outwards: the pattern grows with the front; it tumbles over at its head)
		const float3 nq = float3(p.xy * (0.72 / max(Rd, 12.0)), p.z * 0.014 + 0.10 * a - (r / max(Rd, 1.0)) * 0.22) + off * 0.017;
		const float4 n = NlNoise(nq);
		const float4 f = NlNoise(nq * 2.8 + (n.rga - 0.5) * 0.25);
		const float bil = n.r * 0.55 + f.g * 0.30 + f.b * 0.15;
		const float gap = NlSmooth(0.38, 0.66, NlNoise(float3(p.xy * 0.0062, 0.19 + 0.05 * a) + off * 0.023).g);	// (no even circle)
		const float head = lerp(1.0, 0.15 + 0.75 * gap, open) * (0.72 + 0.28 * gap) * exp(-pow(abs(r - Rd * (0.93 + 0.14 * (n.a - 0.5))) / (0.13 * Rd + 3.0), 2.0));
		const float body = NlSmooth(1.06, 0.80, r / Rd + (n.a - 0.5) * 0.22);
		const float high = H * (0.30 + 0.70 * head) * (0.45 + 1.0 * bil);
		const float dens = NlSmooth(1.0, 0.25, p.z / high) * NlSmooth(0.33, 0.80, bil + 0.30 * head - 0.10 * NlSmooth(0.6, 2.6, a)) * (0.95 * head + 0.22 * body * (1.0 - open * (1.0 - gap)));
		if (dens > 0.003)
		{
			const float3 dust = y.dust;
			const float sun = saturate(0.35 + 0.8 * bil * saturate(p.z / high + 0.35));
			const float near = 1.0 / (1.0 + r * r / 2600.0);
			const float3 lit = float3(1.0, 0.44, 0.10) * (calm * warm) * (ringLit * (look > 2.5 ? 0.85 : 1.25) * (1.9 * bil * bil + 0.15) + ballLit * 0.95 * near * (0.4 + bil));
			const float sT = exp(-dens * live * dt * (look > 2.5 ? 0.26 : 0.75));
			c3 += t2 * (1.0 - sT) * (dust * (y.sun * (1.30 * sun) + y.sky * 0.70 + lit * 1.3) + lit * 0.10);
			t2 *= sT;
		}
	}
	// what stands in it stays readable: never thicker than this, the smoke before it counted too
	const float most = 1.0 - max(0.53 - 0.13 * ringLit, min(0.42 / max(smokeKeep, 0.42), 1.0)), cover = 1.0 - t2;
	const float thin = cover > 1e-3 ? NlLimit(cover, most) / cover : 1.0;
	col += T * c3 * thin;
	T *= 1.0 - cover * thin;
}

MarchResult NeutronLook(uint s, float2 px, float tScene, float jit, float budget)
{
	MarchResult res;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D), reach = g_c0[s].w, opacity = g_c1[s].w;
	NlRay y;
	y.O = g_camPos.xyz - g_c0[s].xyz;
	y.dir = D / lenW;
	y.tEnd = tScene * lenW;
	y.jit = jit;
	y.sun = g_sunColor.rgb * g_c3[s].rgb;
	y.sky = g_sky.rgb * g_c3[s].rgb;
	y.dust = g_c2[s].rgb;
	const float look = g_c5[s].z, age = g_c7[s].z, R = g_c7[s].x * reach, calm = g_c4[s].x;
	const float big = look > 2.5 ? 1.0 : 0.0, cine = look > 1.5 ? 1.0 : 0.0;
	const float3 off = g_c6[s].xyz;
	const float white = cine * (1.0 - big);
	s_nlWhite = 0.66 * white;
	const float3 orange = float3(1.0, 0.36, 0.045), gold = float3(1.0, 0.60, 0.14);
	float3 col = 0.0;
	float T = 1.0, lit = 0.0, heat;

		NlBall(y, age, look, off, 12 + (int)(budget * 0.40), col, T, heat);
	const float3 embers = NlEmbers(y, R, age, look, budget, off, T);
	if (look > 1.5)
		NlTrails(y, age, look, budget, off, col, T);
	float smokeKeep;
	NlPuffs(y, R, age, look, calm, budget, off, col, T, smokeKeep);
	NlRing(y, R, age, look, off, (int)(budget * (look > 2.5 ? 0.40 : 0.31)), col, T);
	if (look > 1.5)
		NlDust(y, R, age, look, calm, off, smokeKeep, 4 + (int)(budget * 0.08), col, T);

	// --- the light on the ground and on whatever stands there
	const float warm = NlWarm(y.dust);
	const float ringLight = NlSmooth(0.0, 0.08, age) * (1.0 - NlSmooth(0.34, 0.72, age)) * calm * warm;
	const float flicker = 1.0 + 0.10 * sin(age * 31.0) + 0.06 * sin(age * 53.0 + 1.0);
	const float ballLight = NlSmooth(0.34, 0.50, age) * heat * calm * flicker * (0.4 + 0.6 * warm);
	[branch] if (tScene < 1e8 && T > 0.02)
	{
		const float3 P = y.O + y.dir * y.tEnd;
		const float pr = length(P.xy), win = saturate(1.0 - length(P) / reach);
		const float under = exp(-pow(max(abs(pr - 0.80 * R) - 0.10 * R, 0.0) / (0.26 * R + 6.0), 2.0)) + 0.55 * saturate(1.3 - pr / R);
		const float edge = win * (2.0 - win);
		lit += ringLight * under * edge * 0.20;
		col += T * orange * (ringLight * under * edge * 0.07);
		const float3 F = P - float3(0.0, 0.0, 52.0);
		const float near = ballLight * edge / (1.0 + dot(F, F) / 2600.0);
		lit += near * (1.15 + 0.25 * big);
		col += T * orange * (near * 0.18);
		// 3: scraps still glow on the ground where it stood
		[branch] if (big > 0.5 && pr < 62.0)
		{
			const float g = NlSmooth(0.45, 0.8, age) * (1.0 - NlSmooth(1.9, 3.7, age));
			const float4 n = NlNoise(float3(P.xy * 0.021, 0.3) + off * 0.01);
			const float4 f = NlNoise(float3(P.xy * 0.060, 0.7 + age * 0.05) + off * 0.01);
			const float spot = NlSmooth(0.60, 0.92, n.g * 0.5 + f.g * 0.62) * NlSmooth(62.0, 14.0, pr);
			col += T * NlFire(0.42 + 0.40 * f.b) * (spot * g * (0.8 + 0.2 * sin(age * 11.0 + n.a * 40.0)));
		}
	}

	// --- the white-hot heart: small, golden light round it
	const float heart = NlSmooth(0.30, 0.46, age) * (1.0 - 0.80 * NlSmooth(0.58, 0.90, age) - 0.20 * NlSmooth(1.2, 2.0, age)) * calm;
	[branch] if (heart > 0.003)
	{
		const float3 H = float3(0.0, 0.0, 50.0 + 6.0 * NlSmooth(0.5, 1.5, age));
		const float along = dot(H - y.O, y.dir);
		const float3 nr = y.O + y.dir * along - H;
		const float r2 = dot(nr, nr), q = r2 / 210.0;
		const float vis = saturate((y.tEnd - along) / 14.0 + 0.9), win = saturate(1.0 - r2 / (reach * reach));
		const float core = 1.0 - NlSmooth(0.55 + 0.15 * white, 0.95 + 0.30 * white, age);
		col += (lerp(float3(1.0, 0.90, 0.64), float3(1.0, 0.95, 0.86), white) * ((1.0 + 0.40 * white) * core * exp(-q * (3.4 - 1.2 * white))) + gold * (0.28 * exp(-q * 0.8)) + orange * (0.26 / (1.0 + q * 0.8))) * (heart * win * win * vis);
	}
	col += embers;
	res.col = col * opacity;
	res.cover = (1.0 - T) * opacity;
	res.groundKeep = 1.0 + lit * opacity;
	return res;
}
