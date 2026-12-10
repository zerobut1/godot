import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> count;
[[vk::binding(1)]] StructuredBuffer<uint2> light_tiles;
[[vk::binding(2)]] StructuredBuffer<uint> offsets;
[[vk::binding(3)]] RWStructuredBuffer<uint> compact_counts;
[[vk::binding(4)]] StructuredBuffer<uint> card_tiles;
[[vk::binding(5)]] StructuredBuffer<uint> offset_num_per_tile;
[[vk::binding(6)]] RWStructuredBuffer<uint2> compact_tiles;
[[vk::binding(7)]] RWStructuredBuffer<uint2> lights_per_card_tile;

[shader("compute")]
[numthreads(64, 1, 1)]
void CompactLightTilesCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint i = linear_group(group) * 64 + lane;
	if (i >= count[0])
		return;
	uint2 tile = light_tiles[i];
	uint light = tile.x & 0x0fffffffu;
	uint type = tile.y >> 30;
	uint card_tile_index = tile.y & 0xffffffu;
	uint slot = type == 0 ? 3 + light : type - 1;
	uint index;
	InterlockedAdd(compact_counts[slot], 1, index);
	index += offsets[slot];
	compact_tiles[index] = uint2(light, card_tiles[card_tile_index]);
	uint culled_index = (tile.y >> 24) & 63;
	uint per_card = (offset_num_per_tile[card_tile_index] & 0xffffffu) + culled_index;
	lights_per_card_tile[per_card] = uint2(light, (tile.x >> 31) != 0 ? index : 0xffffffffu);
}
