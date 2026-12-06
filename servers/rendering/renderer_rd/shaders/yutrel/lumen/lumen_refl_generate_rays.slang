import lumen_refl_common;
import lumen_radiance_cache_common;
[[vk::binding(8)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_ray_depth;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_ray_buffer;
[[vk::binding(10)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> out_ray_trace_distance;
[[vk::binding(11)]] RWTexture2D<float4> out_trace_radiance;
[[vk::binding(12)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_trace_hit;
[[vk::binding(30)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(31)]] Texture3D<uint> rc_indirection;
[[vk::binding(48)]] Texture2D<float4> blue_noise;

[shader("compute")]
[numthreads(8, 8, 1)]
void generate_rays(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 px = tile_origin(group) + lane.xy;
	if (any(px >= rf.viewport_size))
		return;
	out_trace_radiance[px] = 0;
	out_trace_hit[px] = encode_ray_distance(0, false);
	LumenReflectionLobe lobe = reflection_lobe_at(px);
	if (scene_depth[rf.viewport_origin + px] <= 0.0 || !lobe.traced)
	{
		out_ray_depth[px] = -1;
		return;
	}
	float roughness = lobe.roughness;
	float3 world = world_at(px), n = lobe.normal, v = view_dir(world);
	float2 e = sample_blue_noise_vec2(blue_noise, px, rf.state_frame_index & 1023u);
	float cone;
	float3 direction = sample_reflection_direction(n, v, roughness, e, cone);
	float dist = rf.max_trace_distance;
	bool use_rc = false;
	float rc_roughness = roughness + sample_blue_noise_scalar(blue_noise, px, rf.state_frame_index) * REFLECTION_RC_ROUGHNESS_FADE_LENGTH;
	if (rf.rc_enabled != 0 && rc_roughness > REFLECTION_RC_MIN_ROUGHNESS)
	{
		float dither = lumen_interleaved_gradient_noise(float2(px), rf.frame_index_mod8);
		RadianceCacheCoverage coverage = get_radiance_cache_coverage_with_indirection(rc, rc_indirection, world, dither);
		use_rc = coverage.valid;
		if (use_rc)
		{
			float t = saturate((rc_roughness - REFLECTION_RC_MIN_ROUGHNESS) / (REFLECTION_RC_MAX_ROUGHNESS - REFLECTION_RC_MIN_ROUGHNESS));
			dist = min(dist, max(lerp(REFLECTION_RC_MAX_DIST_M, REFLECTION_RC_MIN_DIST_M, t), coverage.min_trace_distance_before_interpolation));
		}
	}
	out_ray_depth[px] = view_depth(world);
	out_ray_buffer[px] = float4(direction, cone);
	out_ray_trace_distance[px] = pack_ray_trace_distance(dist, use_rc);
}
