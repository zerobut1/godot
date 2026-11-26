import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> tile_count;
[[vk::binding(1)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;
[shader("compute")]
[numthreads(1, 1, 1)]
void InitializeCardTileIndirectArgsCS()
{
	args[0] = dispatch_groups((tile_count[0] + 63) / 64);
	args[1] = dispatch_groups(tile_count[0]);
}
