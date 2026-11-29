#include "lumen_refl_common.slang"

[[vk::binding(8)]] RWStructuredBuffer<uint> args;
[[vk::binding(9)]] RWStructuredBuffer<uint> active_tiles;
[[vk::binding(10)]] RWStructuredBuffer<uint> clear_tiles;
groupshared uint tile_used;

[shader("compute")]
[numthreads(8, 8, 1)]
void classify_tiles(uint3 group : SV_GroupID, uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
		tile_used = 0;
	GroupMemoryBarrierWithGroupSync();
	float roughness;
	if (all(tid.xy < rf.viewport_size) && reflective(tid.xy, roughness))
		InterlockedOr(tile_used, 1u);
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0)
	{
		uint slot;
		if (tile_used != 0)
		{
			InterlockedAdd(args[0], 1u, slot);
			active_tiles[slot] = pack_coord(group.xy);
		}
		else
		{
			InterlockedAdd(args[3], 1u, slot);
			clear_tiles[slot] = pack_coord(group.xy);
		}
	}
}
