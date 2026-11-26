#include "lumen_rc_update_common.slang"
[[vk::binding(1)]] Texture3D<uint> indirection;
[[vk::binding(2)]] StructuredBuffer<uint> last_used;
[[vk::binding(3)]] RWStructuredBuffer<uint> last_traced;
[[vk::binding(4)]] StructuredBuffer<uint> max_bucket;
[[vk::binding(5)]] StructuredBuffer<uint> max_traces_from_bucket;
[[vk::binding(6)]] RWStructuredBuffer<uint> probes_trace_cost;
[[vk::binding(7)]] RWStructuredBuffer<uint> min_new_probe_cost;
[[vk::binding(8)]] RWStructuredBuffer<uint> trace_allocator;
[[vk::binding(9)]] RWStructuredBuffer<float4> trace_data;

[shader("compute")]
[numthreads(4, 4, 4)]
void AllocateProbeTracesCS(uint3 id : SV_DispatchThreadID)
{
	uint index = decode_probe_indirection(indirection.Load(int4(id, 0))).probe_index;
	if (index >= MAX_NUM_PROBES)
		return;
	uint clipmap = id.x / RC_CLIPMAP_GRID_RES;
	uint bucket = priority_bucket(last_traced[index], last_used[index], clipmap);
	if (bucket > max_bucket[0])
		return;
	float3 center = probe_center(int3(id.x % RC_CLIPMAP_GRID_RES, id.yz), clipmap);
	uint cost = probe_trace_cost(center);
	bool downsample = false;
	if (bucket == max_bucket[0] && bucket > 0)
	{
		uint previous;
		InterlockedAdd(probes_trace_cost[1], cost, previous);
		if (previous + cost > max_traces_from_bucket[0])
			return;
	}
	else if (bucket == 0)
	{
		uint previous;
		InterlockedAdd(min_new_probe_cost[0], cost - 1, previous);
		downsample = previous + cost - 1 > rc.num_probes_to_trace_budget * 4;
	}
	InterlockedAdd(probes_trace_cost[0], cost);
	uint trace_index;
	InterlockedAdd(trace_allocator[0], 1, trace_index);
	if (trace_index < rc.max_probes_to_trace)
	{
		ProbeTrace probe = { center, clipmap, index, downsample };
		trace_data[trace_index] = pack_probe_trace(probe);
		last_traced[index] = rc.frame_number;
	}
}
