import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> count;
[[vk::binding(1)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;
[shader("compute")]
[numthreads(1, 1, 1)]
void InitShadowTraceIndirectArgsCS()
{
	args[0] = dispatch_groups((count[0] + 63) / 64);
}
