import lumen_common;
import lumen_lighting_common;

[[vk::binding(0)]] StructuredBuffer<uint> card_tile_allocator;
[[vk::binding(1)]] StructuredBuffer<uint> radiosity_tile_allocator;
[[vk::binding(2)]] RWStructuredBuffer<LumenDispatchIndirectArgs> card_args;
[[vk::binding(3)]] RWStructuredBuffer<LumenDispatchIndirectArgs> radiosity_args;

[shader("compute")]
[numthreads(1, 1, 1)]
void LumenRadiosityIndirectArgsCS()
{
	uint cards = card_tile_allocator[0];
	uint probes = radiosity_tile_allocator[0];
	uint traces = probes * RADIOSITY_HEMISPHERE_RESOLUTION * RADIOSITY_HEMISPHERE_RESOLUTION;
	card_args[0] = dispatch_groups((cards + 63) / 64);
	card_args[1] = dispatch_groups(cards);
	radiosity_args[0] = dispatch_groups((traces + 63) / 64);
	radiosity_args[1] = dispatch_groups((probes + 63) / 64);
	radiosity_args[2] = dispatch_groups((traces + 63) / 64);
}
