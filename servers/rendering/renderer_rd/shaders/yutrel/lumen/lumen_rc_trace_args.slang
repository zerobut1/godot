import lumen_common;
[[vk::binding(0)]] StructuredBuffer<uint> tile_allocator;
[[vk::binding(1)]] RWStructuredBuffer<LumenDispatchIndirectArgs> trace_tiles_args;

[shader("compute")]
[numthreads(1, 1, 1)]
void SetupTraceTileIndirectArgsCS()
{
	trace_tiles_args[0] = lumen_dispatch_groups(tile_allocator[0]);
}
