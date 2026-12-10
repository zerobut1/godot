import lumen_common;

[[vk::binding(0, 0)]] StructuredBuffer<uint> allocator;
[[vk::binding(1, 0)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;
struct Params { uint buffer_size; };
[[vk::push_constant]] ConstantBuffer<Params> params;

[shader("compute")]
[numthreads(1, 1, 1)]
void build_indirect_args_cs()
{
	LumenDispatchIndirectArgs dispatch = { (min(allocator[0], params.buffer_size) + 63) / 64, 1, 1 };
	args[0] = dispatch;
}
