[[vk::binding(0, 0)]] StructuredBuffer<uint> src_indices;
[[vk::binding(1, 0)]] StructuredBuffer<uint> src_data;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint> dst_data;

struct ScatterParams
{
	uint count;
	uint dwords_per_item;
	uint groups_x;
};

[[vk::push_constant]] ConstantBuffer<ScatterParams> params;

[shader("compute")]
[numthreads(64, 1, 1)]
void compute_main(uint3 tid_vec : SV_DispatchThreadID)
{
	uint total_dwords = params.count * params.dwords_per_item;
	uint tid = tid_vec.x + tid_vec.y * (params.groups_x * 64u);
	if (tid >= total_dwords)
	{
		return;
	}
	uint item = tid / params.dwords_per_item;
	uint elem = tid - item * params.dwords_per_item;
	uint dst_slot = src_indices[item];
	dst_data[dst_slot * params.dwords_per_item + elem] = src_data[tid];
}
