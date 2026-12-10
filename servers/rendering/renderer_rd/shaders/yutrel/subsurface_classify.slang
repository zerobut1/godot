import common;

[[vk::binding(0, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(1, 0)]] Texture2D<float> scene_depth;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint2> tile_list;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> indirect_args;
[[vk::binding(4, 0)]] Texture2D<float4> gbuffer_d;

struct ClassifyParams
{
	int2 origin;
	int2 size;
	uint first_tile_row;
};
[[vk::push_constant]] ConstantBuffer<ClassifyParams> params;

groupshared uint has_sss;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
		has_sss = 0;
	GroupMemoryBarrierWithGroupSync();

	uint2 tile = group.xy + uint2(0, params.first_tile_row);
	uint2 local_px = tile * 8 + local.xy;
	if (all(local_px < uint2(params.size)))
	{
		int3 coord = int3(params.origin + int2(local_px), 0);
		if (scene_depth.Load(coord) > 0)
		{
			uint model = decode_shading_model_id(gbuffer_c.Load(coord).a);
			if (model == SHADING_SUBSURFACE_PROFILE || (model == SHADING_EYE && gbuffer_d.Load(coord).b < 1.0))
				InterlockedOr(has_sss, 1u);
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0 && has_sss != 0)
	{
		uint index;
		InterlockedAdd(indirect_args[0], 1u, index);
		tile_list[index] = tile;
	}
}
