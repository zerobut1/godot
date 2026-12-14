import lumen_common;
import lumen_update_priority;
[[vk::binding(0)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(1)]] StructuredBuffer<LumenCardData> cards;
[[vk::binding(2)]] RWStructuredBuffer<LumenPageLightingState> page_state;
[[vk::binding(3)]] StructuredBuffer<uint> high_res_last_used;
[[vk::binding(4)]] StructuredBuffer<uint2> max_bucket;
[[vk::binding(5)]] RWStructuredBuffer<uint> tile_allocators;
[[vk::binding(6)]] RWStructuredBuffer<uint> direct_count;
[[vk::binding(7)]] RWStructuredBuffer<uint> indirect_count;
[[vk::binding(8)]] RWStructuredBuffer<uint> direct_pages;
[[vk::binding(9)]] RWStructuredBuffer<uint> indirect_pages;
[[vk::binding(10)]] ConstantBuffer<PriorityParams> params;

bool allocate_page(uint c, uint bucket, uint tiles)
{
	uint2 limit = max_bucket[c];
	if (bucket > limit.x)
		return false;
	uint offset;
	if (bucket == limit.x)
	{
		InterlockedAdd(tile_allocators[c * 2 + 1], tiles, offset);
		if (offset + tiles > limit.y)
			return false;
	}
	InterlockedAdd(tile_allocators[c * 2], tiles, offset);
	return offset + tiles <= params.max_tiles[c];
}

[shader("compute")]
[numthreads(64, 1, 1)]
void BuildCardsUpdateListCS(uint i : SV_DispatchThreadID)
{
	if (i >= params.page_count)
		return;
	LumenCardPageData page = pages[i];
	uint tiles = uint(page.size_in_texels.x * page.size_in_texels.y) / 64;
	if (tiles == 0)
		return;
	LumenCardData card = cards[page.card_index];
	LumenPageLightingState state = page_state[i];
	// Match the histogram, which was built from the unmodified page state.
	uint direct = priority_bucket(params, page, card, state.last_direct_lighting_update_frame_index, i, high_res_last_used);
	uint indirect = priority_bucket(params, page, card, state.last_indirect_lighting_update_frame_index, i, high_res_last_used);
	bool changed = params.indirect_history_valid == 0;
	if (changed)
		state.last_indirect_lighting_update_frame_index = 0;
	uint offset;
	if (allocate_page(0, direct, tiles))
	{
		InterlockedAdd(direct_count[0], 1, offset);
		direct_pages[offset] = i;
		state.last_direct_lighting_update_frame_index = params.frame;
		++state.direct_lighting_temporal_index;
		changed = true;
	}
	if (allocate_page(1, indirect, tiles))
	{
		InterlockedAdd(indirect_count[0], 1, offset);
		indirect_pages[offset] = i;
		state.last_indirect_lighting_update_frame_index = params.frame;
		++state.indirect_lighting_temporal_index;
		changed = true;
	}
	if (changed)
		page_state[i] = state;
}
