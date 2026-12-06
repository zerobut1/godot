[[vk::binding(0, 0)]] StructuredBuffer<uint> src_indices;
[[vk::binding(1, 0)]] StructuredBuffer<uint4> src_data;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint4> dst_data;

struct ScatterParams
{
	uint count;
	uint vec4_per_item;
	uint _pad0;
	uint _pad1;
};

[[vk::push_constant]] ConstantBuffer<ScatterParams> params;

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid_vec : SV_DispatchThreadID)
{
	uint total_vec4 = params.count * params.vec4_per_item;
	uint tid = tid_vec.x;
	if (tid >= total_vec4)
	{
		return;
	}
	uint item = tid / params.vec4_per_item;
	uint elem = tid - item * params.vec4_per_item;
	uint dst_slot = src_indices[item];
	dst_data[dst_slot * params.vec4_per_item + elem] = src_data[tid];
}
