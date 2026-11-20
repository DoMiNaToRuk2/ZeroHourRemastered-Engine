// D3D8on11 (milestone M9): point-exact copy of a rectangle between two textures whose DXGI formats cannot be copied
// with CopySubresourceRegion, but hold the same D3D8 format (CopyRects from the B8G8R8A8 scene of an X8R8G8B8 back
// buffer into a B8G8R8X8 render-target texture). The viewport is the destination rectangle.

Texture2DArray<float4> g_source : register(t0);

cbuffer BlitConstants : register(b0)
{
	int4 g_offset;	// xy: source position minus destination position
};

// Full-screen triangle from the vertex id; no vertex buffer or input layout.
float4 vs_main(uint id : SV_VertexID) : SV_Position
{
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 ps_main(float4 position : SV_Position) : SV_Target
{
	return g_source.Load(int4(int2(position.xy) + g_offset.xy, 0, 0));
}
