import lumen_common;
import lumen_lighting_common;

public struct PriorityParams
{
	public float4 planes[5];
	public float3 camera;
	public uint feedback_capacity;
	public uint page_count, frame;
	public uint2 max_tiles;
	public uint indirect_history_valid;
	public uint padding0, padding1, padding2;
};

public uint priority_bucket(PriorityParams params, LumenCardPageData page, LumenCardData card, uint last_frame,
		uint page_index, StructuredBuffer<uint> high_res_last_used)
{
	float3 center, extent;
	card_local_bounds(page, card, 0, 1, float2(0, 1), center, extent);
	float3 separation = max(abs(world_to_card(card, params.camera) - center) - extent, 0);
	float speed = 1.0 / (1.0 + max(length(separation) / RC_CLIPMAP0_HALF_EXTENT_M, 0.0));
	float3 world_center = card.world_origin + card.world_to_card_x.xyz * center.x +
			card.world_to_card_y.xyz * center.y + card.world_to_card_z.xyz * center.z;
	float3 world_extent = abs(card.world_to_card_x.xyz) * extent.x + abs(card.world_to_card_y.xyz) * extent.y +
			abs(card.world_to_card_z.xyz) * extent.z;
	bool near_frustum = true;
	[unroll] for (uint i = 0; i < 5; ++i)
	{
		float4 plane = params.planes[i];
		near_frustum = near_frustum && dot(plane, float4(world_center, 1)) <= dot(abs(plane.xyz), world_extent) + 5.0;
	}
	if (near_frustum)
		speed *= 2;
	if (page_index < params.feedback_capacity)
	{
		uint used = high_res_last_used[page_index];
		if (used + 2 >= params.frame && used <= params.frame)
			speed = 4;
	}
	uint age = last_frame == 0 ? 2048u : params.frame - last_frame;
	return uint(15.0 - clamp(log2(max(4.0 * age * speed, 1.0)), 0.0, 15.0));
}
