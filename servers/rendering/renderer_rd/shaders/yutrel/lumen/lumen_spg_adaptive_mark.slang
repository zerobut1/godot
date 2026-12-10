import lumen_screen_probe_common;

[[vk::binding(17)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> placement_mask;
groupshared uint masks[2][4];

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeAdaptivePlacementMarkCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 local = lane.xy / uint2(4, 2);
	uint sample_index = (lane.x & 3u) + 4u * (lane.y & 1u);
	if (sample_index == 0)
		masks[local.x][local.y] = 0;
	GroupMemoryBarrierWithGroupSync();
	uint2 tile = group.xy * uint2(2, 4) + local;
	int2 pixel_i = adaptive_sample_coord(tile, sample_index);
	if (all(tile < sp.view_size) && all(pixel_i >= 0) && all(pixel_i < int2(sp.viewport_size)))
	{
		uint2 pixel = uint2(pixel_i);
		ProbeMaterial m = read_probe_material(pixel);
		if (m.valid)
		{
			ProbeSample probes = calculate_uniform_upsample_interpolation_weights(pixel, 0, m, m.is_foliage);
			if (dot(probes.weights, float4(1)) < 0.01)
				InterlockedOr(masks[local.x][local.y], 1u << sample_index);
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (sample_index == 0 && all(tile < sp.view_size))
		placement_mask[tile] = masks[local.x][local.y];
}
