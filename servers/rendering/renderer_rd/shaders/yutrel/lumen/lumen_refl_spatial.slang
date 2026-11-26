#include "lumen_refl_common.slang"

[[vk::binding(8)]] Texture2D<float4> specular_and_second_moment;
[[vk::binding(9)]] Texture2D<float> num_frames;
[[vk::binding(10)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_final_specular;

[shader("compute")]
[numthreads(8, 8, 1)]
void spatial(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 px = tile_origin(group) + lane.xy;
	if (any(px >= rf.viewport_size))
		return;
	float4 sample = specular_and_second_moment[px];
	if (!is_lighting_valid(sample.rgb))
	{
		out_final_specular[px] = 0;
		return;
	}
	float3 center = rgb_to_denoiser_space(sample.rgb);
	float lum = luma(center), std_dev = sqrt(max(sample.w - lum * lum, 0.0));
	float roughness = gbuffer_c[px + rf.viewport_origin].r;
	float radius = REFLECTION_SPATIAL_KERNEL_RADIUS * saturate(roughness * 8.0);
	float max_frames = get_max_frames_accumulated(REFLECTION_TEMPORAL_MAX_FRAMES, roughness);
	float disocclusion = max_frames > 1 ? 1.0 - saturate(unpack_num_frames(num_frames[px]) / REFLECTION_SPATIAL_MAX_DISOCCLUSION_FRAMES) : 0;
	if (radius > 1.0 && (std_dev / max(lum, 0.1) > 0.5 || disocclusion > 0.01))
	{
		float3 sum = center / (1.0 + disocclusion * lum);
		float total = 1;
		float3 world = world_at(px), n = normal_at(px);
		float depth = max(view_depth(world), 1e-5);
		float angle = clamp((get_specular_lobe_half_angle(roughness) + 0.01) * lerp(1.0, 4.0, disocclusion), 0.01, 1.57079633);
		uint count = uint(lerp(float(REFLECTION_SPATIAL_SAMPLES), 2.0 * REFLECTION_SPATIAL_SAMPLES, disocclusion) + 0.5);
		uint2 seed = rand3d_pcg16(uint3(px % 2u, rf.frame_index_mod8)).xy;
		for (uint i = 0; i < count; ++i)
		{
			float2 offset = uniform_sample_disk_concentric(hammersley16(i, count, seed));
			int2 tap = int2(floor(float2(px) + 0.5 + offset * radius));
			if (any(tap < 0) || any(tap >= int2(rf.viewport_size)))
				continue;
			float3 neighbor = specular_and_second_moment[tap].rgb;
			if (!is_lighting_valid(neighbor))
				continue;
			neighbor = rgb_to_denoiser_space(neighbor);
			float rel_depth = dot(world_at(tap) - world, n) / depth;
			float weight = exp2(-REFLECTION_SPATIAL_DEPTH_WEIGHT_SCALE * rel_depth * rel_depth);
			weight *= 1.0 - saturate(acos(saturate(dot(n, normal_at(tap)))) / angle);
			float neighbor_luma = luma(neighbor);
			weight *= lerp(exp2(-abs(neighbor_luma - lum) / max(std_dev, 0.001)), 1.0, disocclusion);
			sum += neighbor * (weight / (1.0 + disocclusion * neighbor_luma));
			total += weight;
		}
		center = sum / max(total - disocclusion * luma(sum), 1e-5);
	}
	float3 color = max(sanitize_finite(denoiser_space_to_rgb(center)), 0.0);
	out_final_specular[px] = float4(quantize_for_float_render_target(color, uint3(px, rf.frame_index_mod8), rf.quantization_error), 0);
}
