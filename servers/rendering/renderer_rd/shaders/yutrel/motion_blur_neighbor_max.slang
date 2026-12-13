[[vk::binding(0, 0)]] Texture2D<float2> tile_max;
[[vk::binding(1, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> neighbor_max;
struct TileParams { int2 size; };
[[vk::push_constant]] ConstantBuffer<TileParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 tile = int2(tid.xy);
	if (any(tile >= params.size)) return;
	float2 dominant = tile_max.Load(int3(tile, 0));
	[unroll] for (int y = -1; y <= 1; ++y)
	{
		[unroll] for (int x = -1; x <= 1; ++x)
		{
			int2 p = clamp(tile + int2(x, y), 0, params.size - 1);
			float2 v = tile_max.Load(int3(p, 0));
			if (dot(v, v) > dot(dominant, dominant)) dominant = v;
		}
	}
	neighbor_max[tile] = dominant;
}
