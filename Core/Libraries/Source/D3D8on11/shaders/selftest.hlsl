// D3D8on11 -d3d8on11SelfTest (milestone M3): reads every texel of one texture level exactly, the way
// point sampling at texel centres would, so the result can be compared with the D3D8 runtime's sampling.
// Compiled at build time with fxc (CMakeLists.txt); no run-time shader compiler is needed.

Texture2D<float4> g_texture : register(t0);

// Full-screen triangle from the vertex id; no vertex buffer or input layout.
float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 ps_main(float4 position : SV_Position) : SV_Target
{
	return g_texture.Load(int3(position.xy, 0));
}
