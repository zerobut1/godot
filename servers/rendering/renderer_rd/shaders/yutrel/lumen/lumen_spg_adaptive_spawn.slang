import lumen_screen_probe_common;

[[vk::binding(13)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_depth;
[[vk::binding(14)]] [[vk::image_format("rg8")]] RWTexture2D<float2> out_normal;
[[vk::binding(15)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> out_speed;
[[vk::binding(16)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> out_position;
[[vk::binding(17)]] [[vk::image_format("r16ui")]] Texture2D<uint> placement_mask;
[[vk::binding(18)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_header;
[[vk::binding(19)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> out_indices;
[[vk::binding(20)]] RWStructuredBuffer<uint> out_count;
[[vk::binding(21)]] RWStructuredBuffer<uint> out_data;
groupshared uint group_count, base_index;

bool covered_by_earlier_sample(uint index, uint2 pixel, ProbeMaterial m)
{
	uint2 base = first_corner(uint2(max(int2(pixel) - int2(get_screen_tile_jitter(sp.frame_index_mod8)), int2(0))));
	float4 weights = 0;
	for (uint i = 0; i < 4; ++i)
	{
		uint2 neighbor = corner_coord(base, i);
		uint mask = placement_mask.Load(int3(neighbor, 0));
		while (mask != 0)
		{
			uint earlier = firstbitlow(mask);
			if (earlier >= index)
				break;
			mask &= mask - 1u;
			uint2 other_pixel = uint2(adaptive_sample_coord(neighbor, earlier));
			ProbeMaterial other = read_probe_material(other_pixel);
			float w = get_adaptive_probe_interpolation_weight(pixel, m, other_pixel, other.position, m.is_foliage).x;
			weights[i] = max(weights[i], w);
			if (dot(weights, float4(1)) >= 0.01)
				return true;
		}
	}
	return false;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeAdaptivePlacementSpawnCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	if (all(lane == 0))
		group_count = 0;
	GroupMemoryBarrierWithGroupSync();
	uint2 tile = group.xy * uint2(2, 4) + lane.xy / uint2(4, 2);
	uint index = (lane.x & 3u) + 4u * (lane.y & 1u);
	int2 pixel_i = adaptive_sample_coord(tile, index);
	uint2 pixel = uint2(max(pixel_i, int2(0)));
	bool place = false;
	ProbeMaterial m = {};
	if (all(tile < sp.view_size) && (placement_mask.Load(int3(tile, 0)) & (1u << index)) != 0)
	{
		m = read_probe_material(pixel);
		place = !covered_by_earlier_sample(index, pixel, m);
	}
	uint local = 0;
	if (place)
		InterlockedAdd(group_count, 1, local);
	GroupMemoryBarrierWithGroupSync();
	if (all(lane == 0))
		InterlockedAdd(out_count[0], group_count, base_index);
	GroupMemoryBarrierWithGroupSync();
	uint adaptive = base_index + local;
	if (place && adaptive < sp.max_adaptive)
	{
		out_data[adaptive] = encode_screen_probe_data(pixel + sp.viewport_origin);
		uint slot;
		InterlockedAdd(out_header[tile], 1, slot);
		out_indices[adaptive_list_coord(tile, slot)] = adaptive;
		write_probe_material(out_depth, out_normal, out_speed, out_position, atlas_coord(sp.num_uniform + adaptive), pixel, m);
	}
}
