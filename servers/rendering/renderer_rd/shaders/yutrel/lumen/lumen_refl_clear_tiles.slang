import lumen_refl_common;

[[vk::binding(8)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_ray_depth;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_specular_and_second_moment;
[[vk::binding(10)]] RWTexture2D<float> out_num_frames;
[[vk::binding(11)]] RWTexture2D<float4> out_final_specular;
[[vk::binding(12)]] RWTexture2D<float4> out_resolved_radiance;
[[vk::binding(13)]] [[vk::image_format("r16f")]] RWTexture2D<float> out_resolved_hit_distance;

[shader("compute")]
[numthreads(8, 8, 1)]
void clear_tiles(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 px = tile_origin(group, false) + lane.xy;
	if (any(px >= rf.viewport_size))
		return;
	out_ray_depth[px] = -1.0;
	out_specular_and_second_moment[px] = float4(INVALID_LIGHTING, 0);
	out_num_frames[px] = 0;
	out_final_specular[px] = 0;
	// The temporal neighborhood extends two pixels beyond the active tile.
	out_resolved_radiance[px] = float4(INVALID_LIGHTING, 0);
	out_resolved_hit_distance[px] = 0;
}
