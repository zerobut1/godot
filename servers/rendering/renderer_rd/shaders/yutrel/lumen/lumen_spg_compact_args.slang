import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> allocator;
[[vk::binding(1)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;
[shader("compute")]
[numthreads(1, 1, 1)]
void SetupCompactedTracesIndirectArgsCS()
{
	[unroll] for (uint i = 0; i < 2; ++i)
	{
		args[2*i] = dispatch_groups((allocator[i] + 63u) / 64u);
		args[2*i+1] = dispatch_groups((allocator[i] + 31u) / 32u);
	}
}
