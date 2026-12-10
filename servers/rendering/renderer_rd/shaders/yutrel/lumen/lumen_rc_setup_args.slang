import lumen_radiance_cache_common;
[[vk::binding(0)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(1)]] RWStructuredBuffer<uint> probe_allocator;
[[vk::binding(2)]] RWStructuredBuffer<int> free_list_allocator;
[[vk::binding(3)]] StructuredBuffer<uint> trace_allocator;
[[vk::binding(4)]] RWStructuredBuffer<uint> tile_allocator;
[[vk::binding(5)]] RWStructuredBuffer<LumenDispatchIndirectArgs> generate_tiles_args;
[[vk::binding(6)]] RWStructuredBuffer<LumenDispatchIndirectArgs> filter_probes_args;
[[vk::binding(7)]] RWStructuredBuffer<LumenDispatchIndirectArgs> fixup_borders_args;

[shader("compute")]
[numthreads(1, 1, 1)]
void SetupProbeIndirectArgsCS()
{
	probe_allocator[0] = min(probe_allocator[0], MAX_NUM_PROBES);
	free_list_allocator[0] = clamp(free_list_allocator[0], 0, int(MAX_NUM_PROBES));
	tile_allocator[0] = 0;
	uint count = min(trace_allocator[0], rc.max_probes_to_trace);
	LumenDispatchIndirectArgs generate = { (count + 63) / 64, 1, 1 };
	LumenDispatchIndirectArgs filter_args = { 4, 4, count };
	LumenDispatchIndirectArgs border_args = { 5, 5, count };
	generate_tiles_args[0] = generate;
	filter_probes_args[0] = filter_args;
	fixup_borders_args[0] = border_args;
}
