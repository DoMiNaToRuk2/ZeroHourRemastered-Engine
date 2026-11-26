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

// With MSAA, once per pixel: the plain average of the pixel's converted samples (each clamped as an 8-bit sample would be),
// written into all of its samples. An 8-bit world's object edges come out of the back buffer's resolve as this average on
// this GPU (section 0.39); the float target's samples written one by one would get the gamma-correct resolve instead.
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
