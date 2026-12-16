import lumen_refl_common;

[[vk::binding(8)]] RWStructuredBuffer<uint> args;
struct SetupParams { uint mode; uint max_lf_samples; };
[[vk::push_constant]] ConstantBuffer<SetupParams> setup;

void write_args(uint offset, uint groups)
{
	uint stride = rf.max_hwrt_groups_x;
	args[offset] = min(stride, groups);
	args[offset + 1] = max(1u, groups / stride + uint(groups % stride != 0));
	args[offset + 2] = 1;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void setup_args()
{
	if (setup.mode == 1u)
	{
		uint active = args[0];
		compact_count[1] = active;
		write_args(0, active);
		write_args(3, args[3]);
	}
	else if (setup.mode == 2u)
		write_args(9, (min(compact_count[2], setup.max_lf_samples) + 63u) / 64u);
	else
		write_args(6, (compact_count[0] + 63u) / 64u);
}
