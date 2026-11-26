#include "lumen_rc_update_common.slang"
[[vk::binding(1)]] StructuredBuffer<uint> trace_allocator;
[[vk::binding(2)]] StructuredBuffer<float4> trace_data;
[[vk::binding(3)]] RWStructuredBuffer<uint> tile_allocator;
[[vk::binding(4)]] RWStructuredBuffer<uint2> tile_data;

[shader("compute")]
[numthreads(64, 1, 1)]
void GenerateUniformProbeTraceTilesCS(uint index : SV_DispatchThreadID)
{
	if (index >= min(trace_allocator[0], rc.max_probes_to_trace))
		return;
	ProbeTrace probe = unpack_probe_trace(trace_data[index]);
	uint level = dot(probe.center, probe.center) >= rc.downsample_distance_sq || probe.force_downsample ? 0 : 1;
	uint side = (RC_PROBE_RESOLUTION / 8 / 2) << level;
	uint start;
	InterlockedAdd(tile_allocator[0], side * side, start);
	for (uint tile = 0; tile < side * side; ++tile)
		tile_data[start + tile] = pack_trace_tile_info(uint2(tile % side, tile / side), level, index);
}
