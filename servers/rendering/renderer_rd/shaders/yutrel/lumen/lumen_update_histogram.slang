import lumen_common;
import lumen_update_priority;
[[vk::binding(0)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(1)]] StructuredBuffer<LumenCardData> cards;
[[vk::binding(2)]] StructuredBuffer<LumenPageLightingState> page_state;
[[vk::binding(3)]] StructuredBuffer<uint> high_res_last_used;
[[vk::binding(4)]] RWStructuredBuffer<uint> histogram;
[[vk::push_constant]] ConstantBuffer<PriorityParams> params;

[shader("compute")]
[numthreads(64, 1, 1)]
void BuildPageUpdatePriorityHistogramCS(uint i : SV_DispatchThreadID)
{
	if (i >= params.page_count)
		return;
	LumenCardPageData page = pages[i];
	uint tiles = uint(page.size_in_texels.x * page.size_in_texels.y) / 64;
	if (tiles != 0)
	{
		LumenPageLightingState state = page_state[i];
		LumenCardData card = cards[page.card_index];
		uint direct = priority_bucket(params, page, card, state.last_direct_lighting_update_frame_index, i, high_res_last_used);
		uint indirect = priority_bucket(params, page, card, state.last_indirect_lighting_update_frame_index, i, high_res_last_used);
		InterlockedAdd(histogram[direct], tiles);
		InterlockedAdd(histogram[16 + indirect], tiles);
	}
}
