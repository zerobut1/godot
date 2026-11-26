import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> page_count;
[[vk::binding(1)]] StructuredBuffer<uint> page_indices;
[[vk::binding(2)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(3)]] RWStructuredBuffer<uint> tile_count;
[[vk::binding(4)]] RWStructuredBuffer<uint> card_tiles;
groupshared uint count, offset;
groupshared uint tiles[64];

[shader("compute")]
[numthreads(8, 8, 1)]
void SpliceCardPagesIntoTilesCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint block = linear_group(group);
	if (block / 4 >= page_count[0])
		return;
	if (lane == 0)
		count = 0;
	GroupMemoryBarrierWithGroupSync();
	uint page_index = page_indices[block / 4];
	uint2 morton = uint2(lane, lane >> 1);
	morton = (morton & 1) | ((morton >> 1) & 2) | ((morton >> 2) & 4);
	uint2 coord = 8 * (uint2(block, block >> 1) & 1) + morton;
	if (all(coord < uint2(pages[page_index].size_in_texels) / 8))
	{
		uint slot;
		InterlockedAdd(count, 1, slot);
		tiles[slot] = page_index | (coord.x << 24) | (coord.y << 28);
	}
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0 && count > 0)
		InterlockedAdd(tile_count[0], count, offset);
	GroupMemoryBarrierWithGroupSync();
	if (lane < count)
		card_tiles[offset + lane] = tiles[lane];
}
