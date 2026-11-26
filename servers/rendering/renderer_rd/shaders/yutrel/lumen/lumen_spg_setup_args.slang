#include "lumen_screen_probe_common.slang"
[[vk::binding(13)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;

void write_args(uint index, uint2 size, uint group_size)
{
	uint2 groups = (size + group_size - 1u) / group_size;
	LumenDispatchIndirectArgs cmd = { groups.x, groups.y, 1 };
	args[index] = cmd;
}
[shader("compute")]
[numthreads(1, 1, 1)]
void SetupAdaptiveProbeIndirectArgsCS()
{
	uint2 atlas = uint2(sp.view_size.x, (probe_count() + sp.view_size.x - 1u) / sp.view_size.x);
	write_args(0, atlas, 1);
	write_args(1, atlas, 8);
	write_args(2, atlas * sp.tracing_oct_res, 16);
	write_args(3, atlas * sp.tracing_oct_res, 8);
	write_args(4, atlas * sp.gather_oct_res, 8);
	write_args(5, atlas * sp.gather_oct_res_with_border, 8);
}
