import lumen_screen_probe_common;

[[vk::binding(13)]] Texture2D<float4> in_radiance;
[[vk::binding(14)]] Texture2D<float> hit_distance;
[[vk::binding(15)]] Texture2D<float> probe_moving;
[[vk::binding(16)]] RWTexture2D<float4> out_radiance;
[[vk::binding(17)]] Texture2D<float> probe_disocclusion;
[[vk::binding(48)]] Texture2D<float4> blue_noise;
struct FilterParams { uint pass_index; };
[[vk::push_constant]] ConstantBuffer<FilterParams> params;

void gather_neighbor_radiance(int2 neighbor, uint2 texel, float depth, float center_hit, float3 world, float3 dir,
		bool relax_angle, inout float3 radiance, inout float total_weight)
{
	if (any(neighbor < 0) || any(neighbor >= int2(sp.view_size)))
		return;
	float neighbor_depth = get_screen_probe_depth(uint2(neighbor), probe_depth);
	float relative = abs(neighbor_depth - depth) / max(depth, 1e-4);
	float weight = neighbor_depth > 0.0 ? exp2(-SPG_SPATIAL_FILTER_POSITION_WEIGHT_SCALE * relative * relative) : 0.0;
	if (weight <= 0.0)
		return;
	int3 p = int3(uint2(neighbor) * sp.gather_oct_res + texel, 0);
	float neighbor_hit = decode_probe_hit_distance_for_filtering(hit_distance.Load(p));
	if (neighbor_hit < 0.0)
		return;
	if (!relax_angle)
	{
		if (center_hit >= 0.0)
			neighbor_hit = min(neighbor_hit, center_hit);
		float3 hit_pos = probe_position.Load(int3(neighbor, 0)).xyz + dir * neighbor_hit;
		float3 to_hit = hit_pos - world;
		float len = length(to_hit);
		float angle = len > 1e-5 ? acos_fast(clamp(dot(to_hit, dir) / len, -1.0, 1.0)) : 0.0;
		weight *= 1.0 - saturate(angle / sp.spatial_filter_max_angle);
	}
	radiance += weight * in_radiance.Load(p).rgb;
	total_weight += weight;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeFilterGatherTracesCS(uint3 tid : SV_DispatchThreadID)
{
	uint2 pixel = tid.xy;
	uint2 atlas = pixel / sp.gather_oct_res;
	if (!active_probe(atlas))
		return;
	float depth = get_screen_probe_depth(atlas, probe_depth);
	if (depth <= 0.0)
	{
		out_radiance[pixel] = 0;
		return;
	}
	uint2 texel = pixel % sp.gather_oct_res;
	uint2 tile = screen_tile(probe_pixel(probe_index(atlas)));
	float3 dir = equi_area_spherical_mapping((texel + get_probe_texel_center(tile, blue_noise)) / float(sp.gather_oct_res));
	float3 world = probe_position.Load(int3(atlas, 0)).xyz;
	float center_hit = decode_probe_hit_distance_for_filtering(hit_distance.Load(int3(pixel, 0)));
	float total_weight = center_hit >= 0.0 ? 1.0 : 0.0;
	float3 radiance = center_hit >= 0.0 ? in_radiance.Load(int3(pixel, 0)).rgb : float3(0);
	bool strong_filter = probe_moving.Load(int3(atlas, 0)) > 0.01;
	bool relax_angle = strong_filter || probe_disocclusion.Load(int3(atlas, 0)) > 0.5;
	static const int2 offsets[12] = {
		int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1),
		int2(-2, 0), int2(2, 0), int2(0, -2), int2(0, 2),
		int2(-1, 1), int2(1, 1), int2(-1, -1), int2(1, -1)
	};
	for (uint i = 0; i < (strong_filter ? 12u : 4u); ++i)
		gather_neighbor_radiance(int2(tile) + offsets[i], texel, depth, center_hit, world, dir, relax_angle, radiance, total_weight);

	if (total_weight > 0.0)
		radiance /= total_weight;
	float noise = sample_blue_noise_scalar(blue_noise, pixel, sp.frame_index_mod8 + params.pass_index + 11u);
	out_radiance[pixel] = float4(quantize_for_float_render_target(radiance, noise, sp.quantization_error), 0);
}
