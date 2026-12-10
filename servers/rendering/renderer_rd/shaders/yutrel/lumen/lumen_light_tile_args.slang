import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> count;
[[vk::binding(1)]] StructuredBuffer<uint> counts_per_slot;
[[vk::binding(2)]] RWStructuredBuffer<LumenDispatchIndirectArgs> args;
[[vk::binding(3)]] RWStructuredBuffer<LumenDispatchIndirectArgs> slot_args;
struct Params { uint num_slots; };
[[vk::push_constant]] ConstantBuffer<Params> params;
[shader("compute")]
[numthreads(64, 1, 1)]
void InitializeLightTileIndirectArgsCS(uint slot : SV_DispatchThreadID)
{
	if (slot == 0)
	{
		args[0] = dispatch_groups(count[0]);
		args[1] = dispatch_groups((count[0] + 63) / 64);
	}
	if (slot < params.num_slots)
		slot_args[slot] = dispatch_groups(counts_per_slot[slot]);
}
