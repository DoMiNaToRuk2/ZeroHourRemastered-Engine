// D3D8on11 (milestone M10): the D3D8 gamma ramp (IDirect3DDevice8::SetGammaRamp). D3D8 applies the ramp in the display
// hardware, and only in fullscreen; the native renderer applies it while copying the finished frame into the swap chain,
// in fullscreen only, so back buffer reads (screenshots, frame captures) stay without it, as on D3D8.

Texture2D<float4> g_scene : register(t0);	// the frame (resolved when multisampled)
Texture2D<float> g_ramp : register(t1);	// 256 x 3, R16_UNORM: the red, green and blue ramps of D3DGAMMARAMP

// Full-screen triangle from the vertex id; no vertex buffer or input layout.
float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 ps_main(float4 position : SV_Position) : SV_Target
{
	const float4 c = g_scene.Load(int3(int2(position.xy), 0));
	// The scene is 8 bits per channel, so each value is exactly one of the ramp's 256 entries.
	const int3 i = int3(c.rgb * 255.0 + 0.5);
	return float4(g_ramp.Load(int3(i.r, 0, 0)), g_ramp.Load(int3(i.g, 1, 0)), g_ramp.Load(int3(i.b, 2, 0)), 1.0);
}
