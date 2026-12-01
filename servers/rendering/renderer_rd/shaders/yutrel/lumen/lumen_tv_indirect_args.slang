import lumen_tv_common;

[[vk::binding(0)]] StructuredBuffer<uint> visible_count;
[[vk::binding(1)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;

[shader("compute")]
[numthreads(1, 1, 1)]
void SetupTranslucencyTraceIndirectArgsCS()
{
	LumenDispatchIndirectArgs out_args = { (visible_count[0] + 63u) / 64u, TV_OCT_RESOLUTION * TV_OCT_RESOLUTION, 1u };
	args[0] = out_args;
}
