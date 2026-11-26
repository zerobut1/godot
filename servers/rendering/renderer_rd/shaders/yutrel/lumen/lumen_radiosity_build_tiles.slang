#include "lumen_radiosity_common.slang"

[[vk::binding(8)]] RWStructuredBuffer<uint> card_tile_allocator;
[[vk::binding(9)]] RWStructuredBuffer<uint> card_tile_data;
[[vk::binding(10)]] RWStructuredBuffer<uint> radiosity_tile_allocator;
[[vk::binding(11)]] RWStructuredBuffer<uint> radiosity_tile_data;

[shader("compute")]
[numthreads(8, 8, 1)]
void BuildRadiosityTilesCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID)
{
	uint block = linear_group(group);
	if (block / 4 >= work_count[0])
		return;
	uint page_index = work_items[block / 4];
	LumenCardPageData page = pages[page_index];
	uint2 tile = 8 * (uint2(block, block >> 1) & 1) + lane;
	if (page.card_index >= scene.num_cards || any(tile >= uint2(page.size_in_texels) / CARD_TILE_SIZE))
		return;

	uint slot;
	InterlockedAdd(card_tile_allocator[0], 1, slot);
	card_tile_data[slot] = page_index | (tile.x << 24) | (tile.y << 28);

	uint2 jitter = probe_jitter(page_state[page_index].indirect_lighting_temporal_index);
	for (uint y = 0; y < TILE_SIZE_IN_PROBES; ++y)
	{
		for (uint x = 0; x < TILE_SIZE_IN_PROBES; ++x)
		{
			uint2 probe = tile * TILE_SIZE_IN_PROBES + uint2(x, y);
			uint2 pixel = atlas_origin(page, scene.physical_atlas_size) + probe * RADIOSITY_PROBE_SPACING + jitter;
			if (is_surface_cache_depth_valid(depths.Load(int3(pixel, 0))))
			{
				InterlockedAdd(radiosity_tile_allocator[0], 1, slot);
				radiosity_tile_data[slot] = pack_radiosity_tile(page_index, probe);
			}
		}
	}
}
