import lumen_rc_update_common;
[[vk::binding(1)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> indirection;
[[vk::binding(2)]] RWStructuredBuffer<uint> probe_allocator;
[[vk::binding(3)]] RWStructuredBuffer<int> free_list_allocator;
[[vk::binding(4)]] StructuredBuffer<uint> free_list;
[[vk::binding(5)]] RWStructuredBuffer<uint> last_used;
[[vk::binding(6)]] RWStructuredBuffer<uint> last_traced;
[[vk::binding(7)]] RWStructuredBuffer<float4> world_offset;
[[vk::binding(8)]] RWStructuredBuffer<uint> priority_histogram;
[[vk::binding(9)]] RWStructuredBuffer<uint> min_new_probe_cost;

[shader("compute")]
[numthreads(4, 4, 4)]
void AllocateUsedProbesCS(uint3 id : SV_DispatchThreadID)
{
	uint encoded = indirection[id];
	if (encoded == INVALID_PROBE_INDEX)
		return;
	ProbeIndirection probe = decode_probe_indirection_allocated(encoded);
	if (encoded == USED_PROBE_INDEX)
	{
		int n;
		InterlockedAdd(free_list_allocator[0], -1, n);
		if (n > 0)
			probe.probe_index = free_list[n - 1];
		else
			InterlockedAdd(probe_allocator[0], 1, probe.probe_index);
		if (probe.probe_index >= MAX_NUM_PROBES)
		{
			indirection[id] = INVALID_PROBE_INDEX;
			return;
		}
		probe.num_adaptive_probes = 0;
		probe.ready = false;
		last_traced[probe.probe_index] = PROBE_FRAME_INDEX_NEVER_TRACED;
		last_used[probe.probe_index] = rc.frame_number;
		world_offset[probe.probe_index] = 0;
		indirection[id] = encode_probe_indirection(probe);
	}
	uint clipmap = id.x / RC_CLIPMAP_GRID_RES;
	float3 center = probe_center(rc, int3(id.x % RC_CLIPMAP_GRID_RES, id.yz), clipmap);
	uint bucket = priority_bucket(last_traced[probe.probe_index], last_used[probe.probe_index], clipmap);
	InterlockedAdd(priority_histogram[bucket], probe_trace_cost(center));
	if (bucket == 0)
		InterlockedAdd(min_new_probe_cost[0], 1);
}
