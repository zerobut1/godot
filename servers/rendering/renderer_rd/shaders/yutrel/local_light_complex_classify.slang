import common;

[[vk::binding(0, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> tile_list;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint> indirect_args;

struct ClassifyParams
{
	int2 origin;
	int2 size;
};
[[vk::push_constant]] ConstantBuffer<ClassifyParams> params;

groupshared uint has_complex;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
		has_complex = 0;
	GroupMemoryBarrierWithGroupSync();

	uint2 local_px = group.xy * 8u + local.xy;
	if (all(local_px < uint2(params.size)))
	{
		int3 coord = int3(params.origin + int2(local_px), 0);
		uint shading_model_id = decode_shading_model_id(gbuffer_c.Load(coord).a);
		if (shading_model_id > SHADING_STANDARD && shading_model_id != SHADING_FORWARD_LIT)
			InterlockedOr(has_complex, 1u);
	}
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0 && has_complex != 0)
	{
		uint index;
		InterlockedAdd(indirect_args[1], 1u, index);
		tile_list[index] = group.x | (group.y << 16);
	}
}
