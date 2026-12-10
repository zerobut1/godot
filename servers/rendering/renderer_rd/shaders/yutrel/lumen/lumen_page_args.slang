import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> direct_count;
[[vk::binding(1)]] StructuredBuffer<uint> indirect_count;
[[vk::binding(2)]] RWStructuredBuffer<LumenDispatchIndirectArgs> direct_args;
[[vk::binding(3)]] RWStructuredBuffer<LumenDispatchIndirectArgs> indirect_args;
[shader("compute")]
[numthreads(1, 1, 1)]
void SetCardPageIndexIndirectArgsCS()
{
	direct_args[0] = dispatch_groups((direct_count[0] + 63) / 64);
	direct_args[1] = dispatch_groups(4 * direct_count[0]);
	indirect_args[0] = dispatch_groups((indirect_count[0] + 63) / 64);
	indirect_args[1] = dispatch_groups(4 * indirect_count[0]);
}
