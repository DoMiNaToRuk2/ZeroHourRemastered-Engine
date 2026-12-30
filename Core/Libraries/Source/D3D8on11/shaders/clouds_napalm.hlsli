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

// BLACK NAPALM, the enhanced looks (part of clouds.hlsl, shape 7; W3DRemasterNapalmLookMath.h sets it up): one fire standing on burning
// liquid, marched as a volume in the small picture. Violet-blue flames with a pale lilac heart, orange ones among them, gold sparks.
// Look 1: tall licking tongues. Look 2: the splash rolls outward over the ground first. Look 3: a turning fire storm.
// Constants: c7 = fire radius / 100, flame height / 100, look, how hot (0..1.5); c8.xy = share of orange, smoke; c3 = splash strength,
// splash age (s), dust; c2.rgb = burning ground (radius / 100), its strength, scorched ground; c5.xyz = the ground's slope x, y, age (s);
// c4.x = night 0..1, c4.y = embers, c4.z = light on the ground.

/// Black napalm (HDR): indigo, blue-violet, violet, lilac; the very hottest is pale. Never white
float3 NapalmViolet(float h)
{
	const float3 a = float3(0.030, 0.012, 0.120), b = float3(0.200, 0.075, 0.780), c = float3(0.560, 0.235, 1.150), d = float3(1.060, 0.680, 1.380);
	return h < 0.35 ? lerp(a, b, h / 0.35) : (h < 0.68 ? lerp(b, c, (h - 0.35) / 0.33) : lerp(c, d, saturate((h - 0.68) / 0.32)));
}

/// ... and where it burns orange: it cools into the violet, never into red
float3 NapalmOrange(float h)
{
	const float3 a = float3(0.84, 0.470, 0.050), b = float3(1.26, 0.660, 0.060), c = float3(1.60, 1.000, 0.270);
	return h < 0.55 ? lerp(a, b, h / 0.55) : lerp(b, c, saturate((h - 0.55) / 0.45));
}

float3 NapalmColour(float h, float orange)
{
	h = saturate(h);
	return lerp(NapalmViolet(h), NapalmOrange(h), orange * smoothstep(0.20, 0.40, h));
}

/// Gold sparks carried up by the fire (sheets of cells facing the camera). turn: how much they circle (look 3)
float3 NapalmEmbers(float3 O, float3 dir, float tEnd, float R, float top, float amount, float turn, float clock)
{
	float3 sum = 0.0;
	[unroll] for (int i = 0; i < 3; ++i)
	{
		const float t = (dot(float3(0.0, 0.0, 0.35 * top) - O, g_fwd.xyz) + (i - 1) * 0.62 * R) / max(dot(dir, g_fwd.xyz), 0.2);
		const float3 p = O + dir * t;
		const float size = 6.5 + 2.5 * i;
		float2 u = float2(dot(p, g_right.xyz), dot(p, g_up.xyz));
		const float rise = clock * (19.0 + 8.0 * i);
		u.x += turn * (i == 1 ? 0.0 : (i - 1)) * clock * 26.0;
		u.y -= rise;
		u.x += 3.2 * sin(u.y * 0.075 + i * 2.1) + 1.5 * sin(u.y * 0.21 + i);
		const float2 cell = floor(u / size);
		const float2 rnd = frac(sin(float2(dot(cell, float2(127.1, 311.7)), dot(cell, float2(269.5, 183.3))) + i * 17.0) * 43758.5453);
		const float2 v = (u - (cell + 0.25 + 0.5 * rnd) * size);
		const float pick = frac(rnd.x * 7.31 + rnd.y * 3.7);
		const float r = length(p.xy);
		const float win = saturate(1.6 - r / R) * saturate(p.z * 0.15) * saturate((top - p.z) / (0.55 * top)) * (t < tEnd ? 1.0 : 0.0);
		const float on = saturate((pick - lerp(1.0, 0.52, saturate(amount * (0.35 + 0.65 * win)))) * 7.0);
		const float flick = saturate(0.60 + 0.70 * sin(clock * (9.0 + 14.0 * rnd.x) + rnd.y * 40.0));
		const float2 e = v * float2(1.55, 0.62);
		const float core = exp(-dot(e, e) * (0.9 + 1.4 * rnd.x));
		sum += (float3(1.55, 0.68, 0.10) * core + float3(1.1, 0.9, 0.45) * core * core * core) * (on * flick * saturate(win * 2.0));
	}
	return sum;
}

struct NapalmShape
{
	float R, H, look, hot, orange, splash, sAge, clock, ringR, ringZ, tube, column;
	float3 off;
};

/// The fire at q: > 0 inside a flame. up: 0..1 how far up its tongue; low: large slow noise
float NapalmField(NapalmShape f, float3 q, out float up, out float low, out float fine, out float streak, out float arms)
{
	const float r = length(q.xy);
	const bool whirl = f.look > 2.5;
	// it sways and curls more the higher it gets
	const float4 w = g_noise.SampleLevel(g_wrap, float3(q.xy, q.z * 0.55 - f.clock * 15.0) * 0.0105 + f.off * 0.01, 0);
	float3 p = q;
	p.xy += (w.ra - 0.5) * (3.0 + 0.62 * q.z);
	low = w.g;
	const bool crown = f.look > 1.5 && !whirl;
	const float lean = crown ? 1.0 / (1.0 + 0.40 * q.z / f.H) : 1.0;	// look 2: the flames lean outward, a crown round the heart
	p.xy *= lean;
	float ribbon = 0.0, eye = 9.0;
	arms = 0.0;
	[branch] if (whirl)
	{
		// the whole fire turns, the higher the further round; its middle is a slim column wound out of ribbons
		const float2 c = float2(sin(f.clock * 1.7 + 0.045 * q.z), cos(f.clock * 1.3 + 0.040 * q.z)) * (2.0 + 0.05 * q.z);
		const float2 d = q.xy + (w.ra - 0.5) * (2.0 + 0.12 * q.z) - c;
		const float rc = (0.22 + 0.12 * exp(-q.z * 0.09)) * f.R + 0.10 * q.z;
		eye = length(d) / rc;
		const float th = atan2(d.y, d.x);
		ribbon = sin(2.0 * th + 0.135 * q.z - f.clock * 9.0) * 0.6 + sin(3.0 * th + 0.21 * q.z - f.clock * 12.5 + 1.0) * 0.4;
		// two walls of flame wind round the whole bed like the arms of a whirlpool
		arms = 0.5 + 0.5 * sin(2.0 * th + 4.6 * r / f.R + 0.050 * q.z - f.clock * 7.0 + (w.b - 0.5) * 2.2);
		float sn, cs;
		sincos(-f.clock * 2.6 - 0.022 * q.z - 1.5 * r / f.R, sn, cs);
		p.xy = float2(cs * p.x - sn * p.y, sn * p.x + cs * p.y);
	}
	// tongues: long in height, drawn upwards; thin sheets and gaps between them
	const float4 n = g_noise.SampleLevel(g_wrap, float3(p.xy * 0.0250, p.z * 0.0052 - f.clock * 0.36) + f.off * 0.013, 0);
	const float4 m = g_noise.SampleLevel(g_wrap, float3(p.yx * 0.0480, p.z * 0.0120 - f.clock * 0.72) + f.off * 0.017, 0);
	fine = m.r;
	streak = 1.0 - abs(m.a * 2.0 - 1.0);
	const float b = n.r * 0.50 + n.a * 0.22 + m.r * 0.20 + m.a * 0.08;
	// how high it may burn here: highest inside, very uneven (single tall tongues), dying to low licks at the rim
	const float e = r * lean / f.R + (w.b - 0.5) * 0.40;
	const float4 u4 = g_noise.SampleLevel(g_wrap, float3(p.xy * 0.0115, f.clock * 0.42) + f.off * 0.021, 0);
	float tall = f.H * (0.32 + 0.68 * smoothstep(1.02, 0.30, e)) * (0.30 + 1.45 * smoothstep(0.35, 0.85, u4.r));
	if (whirl)
		tall *= 0.20 + 1.00 * arms * arms * arms;
	else if (crown)
		tall = f.H * (0.20 - 0.14 * saturate(1.3 - f.clock) + 0.76 * smoothstep(0.30, 0.66, e) * smoothstep(1.10, 0.84, e)) * (0.30 + 1.45 * smoothstep(0.35, 0.85, u4.r));
	up = q.z / max(tall, 1.0);
	float body = b - (0.22 + 0.62 * saturate(up) + 0.60 * saturate(up - 1.0)) - 0.85 * smoothstep(0.70, 1.10, e) - (whirl ? 0.30 * (1.0 - arms) * f.column : 0.0);
	[branch] if (whirl && eye < 1.6)
	{
		const float zt = q.z / (1.08 * f.H);
		const float wind = 0.60 - 0.42 * eye * eye + 0.38 * ribbon + (b - 0.5) * 1.1 - 0.30 * zt - 1.4 * saturate(zt - 0.80) - 1.6 * (1.0 - f.column);
		if (wind > body)
		{
			body = min(wind, 0.27 + 0.20 * ribbon * abs(ribbon) + 0.10 * (b - 0.5));	// (its ribbons stay apart: pale ones and violet ones)
			up = 0.15 + 0.60 * saturate(zt);
			streak = saturate(0.50 + 0.70 * ribbon);
			fine = 0.5 + 0.7 * ribbon;
		}
	}
	// the splash: a roll of fire running outward over the ground
	[branch] if (f.splash > 0.01)
	{
		const float2 d = float2(r - f.ringR, q.z - f.ringZ);
		const float k = length(d * float2(1.0, 1.15)) / f.tube;
		if (k < 1.9)
		{
			float sn, cs;
			sincos(f.sAge * 5.0, sn, cs);
			const float2 a = float2(cs * d.x + sn * d.y, -sn * d.x + cs * d.y);
			const float2 way = q.xy / max(r, 1.0);
			const float4 rn = g_noise.SampleLevel(g_wrap, float3(way * (26.0 + 0.50 * f.ringR + 0.5 * a.x), 0.6 * a.y) * 0.0300 + f.off * 0.019, 0);
			const float roll = f.splash * (0.62 - 0.62 * k * k + (rn.r * 0.65 + rn.g * 0.35 - 0.5) * 1.05);
			if (roll > body)
			{
				body = roll;
				up = 0.15 + 0.35 * saturate(d.y / f.tube * 0.5 + 0.5);
				fine = 0.45 + 0.9 * rn.g;
			}
		}
	}
	return body;
}

MarchResult Napalm(uint s, float2 px, float tScene, float jit, float steps)
{
	const int stepsMax = 14 + (int)(steps * 0.42);
	MarchResult res;
	res.col = 0.0;
	res.cover = 0.0;
	res.groundKeep = 1.0;
	const float3 D = (px.x * g_k.x + g_k.y) * g_right.xyz + (px.y * g_k.z + g_k.w) * g_up.xyz + g_fwd.xyz;
	const float lenW = length(D);
	const float2 slope = g_c5[s].xy;
	float3 O = g_camPos.xyz - g_c0[s].xyz;
	O.z -= dot(O.xy, slope);
	float3 dir = D / lenW;
	dir.z -= dot(dir.xy, slope);
	NapalmShape f;
	f.R = max(g_c7[s].x * 100.0, 2.0);
	f.H = max(g_c7[s].y * 100.0, 1.0);
	f.look = g_c7[s].z;
	f.hot = g_c7[s].w;
	f.orange = g_c8[s].x;
	f.splash = g_c3[s].x;
	f.sAge = g_c3[s].y;
	f.clock = g_c5[s].z;
	f.off = g_c6[s].xyz;
	f.column = smoothstep(0.42, 0.75, f.hot);	// (look 3: only while it burns hot)
	{
		const float go = 1.0 - exp(-f.sAge * 2.6);
		f.ringR = 6.0 + (f.R * 1.02 - 6.0) * go;
		f.tube = (6.0 + 3.5 * go) * (0.70 + 0.30 * f.R / 45.0);
		f.ringZ = 0.62 * f.tube;
	}
	const float smoky = g_c8[s].y, dust = g_c3[s].z, reach = g_c0[s].w, opacity = g_c1[s].w;
	const float poolR = max(g_c2[s].x * 100.0, 1.0), pool = g_c2[s].y, scorch = g_c2[s].z, night = g_c4[s].x;
	const float tEnd = tScene * lenW;
	const bool solid = tScene < 1e8;
	const float flick = 0.88 + 0.12 * sin(f.clock * 11.3) * sin(f.clock * 17.1 + 1.0);

	const float dying = saturate(1.0 - f.hot / 0.42);	// the last flames sink into the ground

	float T = 1.0;
	float3 col = 0.0;

	// --- the ground and what stands there
	const float3 P = O + dir * tEnd;
	const float pr = length(P.xy);
	float3 floorCol = 0.0;
	[branch] if (solid && pr < reach)
	{
		const float win = saturate(1.0 - dot(P, P) / (reach * reach));
		const float4 g = g_noise.SampleLevel(g_wrap, float3(P.xy, 7.0) * 0.0125 + f.off * 0.011, 0);
		const float4 g2 = g_noise.SampleLevel(g_wrap, float3(P.xy, 3.0 + f.clock * 3.0) * 0.0330 + f.off * 0.007, 0);
		const float flat = saturate(1.0 - P.z / 5.0);
		// burning liquid that has run out over the ground: ragged tongues, bright at its edge
		const float edge = pr / poolR + (g.r - 0.5) * 0.62 + (g2.g - 0.5) * 0.20;
		// (look 2: it fades out softly over the ground, without a drawn edge)
		const bool faded = f.look > 1.5 && f.look < 2.5;
		const float softEdge = saturate((1.18 - pr / poolR - (g.r - 0.5) * 0.45) / 0.80);
		const float wet = (faded ? softEdge * softEdge * (3.0 - 2.0 * softEdge) : smoothstep(1.02, 0.90, edge)) * flat;
		const float rim = faded ? 0.0 : exp(-(edge - 0.90) * (edge - 0.90) * 90.0) * flat * smoothstep(0.35, 0.70, g2.r);
		const float vein = saturate(1.0 - abs(g2.a - 0.5) * 7.0);
		res.groundKeep *= 1.0 - scorch * 0.36 * (faded ? softEdge * softEdge : smoothstep(1.16, 0.72, edge)) * (0.7 + 0.3 * g2.r) * flat;
		float crawl = saturate(g2.r * 1.5 - 0.30);
		if (f.look > 2.5)	// the burning liquid is drawn into the same whirl
			crawl *= lerp(1.0, 0.35 + 1.3 * smoothstep(0.2, 0.9, 0.5 + 0.5 * sin(2.0 * atan2(P.y, P.x) + 4.6 * pr / f.R - f.clock * 7.0 + (g.b - 0.5) * 2.2)), f.column);
		floorCol += pool * (wet * (NapalmColour(0.22 + 0.42 * crawl + 0.30 * vein, saturate((g.a - 0.52) * 5.0)) * (0.16 + 0.75 * crawl * crawl + 0.55 * vein * vein))
			+ rim * NapalmColour(0.62 + 0.30 * g2.r, saturate((g.a - 0.40) * 5.0)) * 0.50);
		if (f.look > 1.5 && f.look < 2.5)	// the open crown shows its pale heart: a glowing pool
			floorCol += pool * wet * saturate(f.hot * 1.6 - 0.6) * exp(-pr * pr / (0.30 * f.R * f.R)) * NapalmViolet(0.62 + 0.40 * crawl) * (0.22 + 0.50 * crawl);
		// embers glow on in it when the flames have gone
		const float seed2 = g_noise.SampleLevel(g_wrap, float3(P.xy, 11.0) * 0.0900 + f.off * 0.007, 0).r;
		floorCol += scorch * scorch * dying * smoothstep(0.60, 0.74, seed2) * smoothstep(1.0, 0.6, edge) * flat * (0.6 + 0.4 * sin(f.clock * 5.0 + g.r * 40.0)) * lerp(float3(0.42, 0.18, 0.80), float3(1.10, 0.46, 0.07), smoothstep(0.42, 0.50, g.a)) * 0.8;
		// the fire's light: violet close by, the game's orange further out
		const float away = max(pr - 0.70 * f.R, 0.0) / (0.62 * f.R + 8.0);
		const float lit = win * g_c4[s].z * flick / (1.0 + away * away * 1.4);
		res.groundKeep *= 1.0 + 0.55 * lit / (0.6 + lit);
		const float far = smoothstep(0.35, 1.5, away);
		floorCol += lerp(float3(0.165, 0.085, 0.42), float3(0.200, 0.075, 0.030), far) * (lit * (0.80 + 1.3 * night));
	}

	// --- dust driven out over the ground by the hit: a thin low ring, gone in a second
	[branch] if (dust > 0.01 && solid)
	{
		const float go = 1.0 - exp(-f.sAge * 3.4), dr = 6.0 + 1.30 * f.R * go;
		const float hz = 5.0 + 8.0 * go;
		// grey-brown whatever the light is, dim at night
		const float sunL = dot(g_sunColor.rgb, 0.3333), skyL = dot(g_sky.rgb, 0.3333), dim = 1.0 - 0.45 * night;
		const int nd = 6;
		const float inv = 1.0 / min(dir.z, -0.12);
		const float d0 = max((hz - O.z) * inv, 0.5), d1 = min(-O.z * inv, tEnd);
		const float dt = max(d1 - d0, 0.0) / nd;
		[loop] for (int k = 0; k < nd && dt > 0.0; ++k)
		{
			const float3 q = O + dir * (d0 + (k + 0.5) * dt);
			const float r = max(length(q.xy), 1.0);
			const float4 n = g_noise.SampleLevel(g_wrap, float3(q.xy * (1.0 - 0.45 * dr / r), q.z * 1.3 - f.sAge * 8.0) * 0.017 + f.off * 0.02, 0);
			const float x = r - dr + (0.5 - n.r) * 16.0;
			const float lip = x > 0.0 ? exp(-x * x * 0.022) : exp(-x * x * 0.0028);
			const float puffs = g_noise.SampleLevel(g_wrap, float3(q.xy * 0.0125, 0.2) + f.off * 0.031, 0).g;	// uneven round the ring
			const float dens = lip * saturate(1.35 * (n.r * 0.6 + n.g * 0.6) - 0.10 - 0.75 * q.z / hz) * smoothstep(0.34, 0.60, puffs);
			const float sT = exp(-dens * dust * dt * (0.19 - 0.11 * night));
			const float3 L = float3(0.45, 0.42, 0.40) * ((sunL * (0.30 + 0.75 * n.g) + skyL * 0.45) * dim) + float3(0.20, 0.11, 0.42) * (saturate(-x * 0.055) * f.splash * (0.3 + 0.7 * n.g));
			col += T * (1.0 - sT) * L;
			T *= sT;
		}
	}

	// --- the flames
	const float topZ = f.H * (f.look > 2.5 ? 1.25 : 1.55) + 6.0;
	const float side = max(f.R * (f.look > 1.5 && f.look < 2.5 ? 1.58 : 1.16), f.splash > 0.01 ? f.ringR + 1.7 * f.tube : 0.0);
	float t0, t1;
	FuelLayer(O, dir, topZ, side, tEnd, t0, t1);
	[branch] if (t1 > t0)
	{
		const float minStep = max((t1 - t0) / stepsMax, 1.1) * 0.78;
		float t = t0 + jit * minStep;
		[loop] for (int k = 0; k < stepsMax && t < t1 && T > 0.03; ++k)
		{
			const float3 q = O + dir * t;
			float up, low, fine, streak, arms;
			const float body = NapalmField(f, q, up, low, fine, streak, arms) - 0.36 * (1.0 - saturate(f.hot)) - 1.1 * dying * dying;
			float step = body < -0.30 ? 2.1 * minStep : minStep;
			[branch] if (body > -0.16)
			{
				const float soft = saturate((tEnd - t) * 0.22);
				float skirt = 1.0, veil = 0.13;
				if (f.look > 1.5 && f.look < 2.5)
				{
					// its foot melts into the ground: the lower and the further out, the softer and thinner the flames
					const float foot = exp(-max(q.z, 0.0) / (0.27 * f.H + 4.0)), out_ = length(q.xy) / f.R + (low - 0.5) * 0.40;
					veil = 0.13 + 0.33 * foot * smoothstep(0.35, 0.90, out_);
					skirt = lerp(1.0, smoothstep(1.06, 0.36, out_), foot) * lerp(1.0, saturate(0.25 + q.z / 7.0), smoothstep(0.45, 0.95, out_));
				}
				const float a = smoothstep(0.0, veil, body) * soft * skirt * (f.look > 2.5 ? 1.0 - 0.65 * smoothstep(0.62, 1.10, q.z / f.H) : 1.0);
				[branch] if (a > 0.003)
				{
					const float r = length(q.xy) / f.R;
					// hot at its foot and inside, cooling to the tips; fine dark folds
					float h = 0.12 + 1.35 * body + 0.22 * (fine - 0.5) - 0.30 * up + 0.34 * streak * streak * streak + (f.look > 1.5 ? 0.42 : 0.64) * saturate(1.0 - 1.2 * r * r - 0.5 * r) * saturate(f.hot) * saturate(1.2 - up);
					h *= 0.80 + 0.20 * saturate(f.hot);
					h = min(h, f.look > 2.5 ? 0.84 : 0.92);	// pale lilac at most, its folds stay visible
					// some tongues burn orange low down and turn violet on their way up
					const float4 big = g_noise.SampleLevel(g_wrap, float3(q.xy, q.z * 0.30 - f.clock * 9.0) * 0.0066 + f.off * 0.029, 0);
					const float pick = smoothstep(0.53, 0.64, big.g * 0.72 + low * 0.28 + 0.10 * arms + (f.orange - 0.35) * 0.55 + 0.16 * r - 0.05);
					const float orange = saturate(pick * (1.35 - 1.15 * up) + 0.0);
					const float3 E = NapalmColour(h, orange) * (0.55 + 0.75 * saturate(h));
					const float ext = a * (0.125 + 0.08 * saturate(1.0 - h));
					const float sT = exp(-ext * minStep);
					col += T * (1.0 - sT) * E * (f.look > 2.5 ? 1.40 : 1.50);
					T *= sT;
				}
			}
			// thin dark wisps curl off the tips and stay a little when the fire has gone
			[branch] if (smoky > 0.01)
			{
				const float hz = q.z / topZ, rs = length(q.xy) / (f.R * (0.55 + 0.45 * hz));
				const float4 sn4 = g_noise.SampleLevel(g_wrap, float3(q.xy + float2(6.0, 4.0) * hz * hz * 4.0, q.z * 0.62 - f.clock * 15.0) * 0.0165 + (low - 0.5) * 0.16 + f.off * 0.023, 0);
				const float low0 = lerp(0.45, 0.12, saturate(f.hot * 3.0));	// (left over, it lifts off the ground)
				const float curl = 1.0 - abs(sn4.a * 2.0 - 1.0);
				const float dens = smoky * smoothstep(0.60, 0.96, curl * 0.62 + sn4.r * 0.53) * smoothstep(1.15, 0.45, rs) * smoothstep(low0, low0 + 0.30, hz) * smoothstep(1.0, 0.70, hz);
				const float sT = exp(-dens * 0.066 * step);
				col += T * (1.0 - sT) * (float3(0.165, 0.145, 0.190) * (1.0 + 0.8 * dying) * (g_sunColor.rgb * (0.3 + 0.7 * sn4.g) + g_sky.rgb) + float3(0.200, 0.105, 0.420) * saturate(f.hot) * saturate(1.0 - hz) * (0.4 + 0.9 * curl * curl));
				T *= sT;
			}
			t += step;
		}
	}
	T = T <= 0.03 ? 0.0 : T;
	col += T * floorCol;

	// --- light in the air round it, and the sparks
	const float3 C = float3(0.0, 0.0, 0.40 * f.H);
	const float along = dot(C - O, dir) / dot(dir, dir);
	const float3 nr = O + dir * max(along, 0.0) - C;
	const float b2 = dot(nr, nr) / (f.R * f.R), wide = saturate(1.0 - dot(nr, nr) / (reach * reach));
	const float vis = saturate((tEnd - (along - f.R)) / (1.5 * f.R));
	col += float3(0.150, 0.075, 0.360) * (0.42 * saturate(f.hot) * exp(-b2 * 0.95) * wide * vis * flick);
	const float embers = g_c4[s].y;
	[branch] if (embers > 0.01)
		col += NapalmEmbers(O, dir, tEnd, f.R * 1.15, topZ * 1.25, embers, f.look > 2.5 ? 1.0 : 0.0, f.clock) * (0.45 + 0.55 * T);
	res.col = col * opacity;
	res.cover = (1.0 - T) * opacity;
	res.groundKeep = lerp(1.0, res.groundKeep, opacity);
	return res;
}

CloudOut ps_napalm(CloudVertex input)
{
	const uint s = input.cloud;
	const float2 q = input.position.xy;
	const MarchResult m = Napalm(s, q * g_low.xy, g_lowDepth.Load(int3(int2(q), 0)), Jitter(q), g_c8[s].w > 0.0 ? g_c8[s].w : g_right.w);
	if (m.cover <= 0.0005 && abs(m.groundKeep - 1.0) <= 0.001 && dot(m.col, 1.0) <= 0.0003)
		discard;
	const float keep = (1.0 - m.cover) * m.groundKeep;
	CloudOut o;
	o.colour = float4(m.col, 0.0);
	o.keep = float4(keep, keep, keep, keep);
	return o;
}
