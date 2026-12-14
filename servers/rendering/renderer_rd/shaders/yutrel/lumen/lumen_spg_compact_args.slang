import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> allocator;
[[vk::binding(1)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;
[shader("compute")]
[numthreads(1, 1, 1)]
void SetupCompactedTracesIndirectArgsCS()
{
	args[0] = dispatch_groups((allocator[0] + 63u) / 64u);
}
