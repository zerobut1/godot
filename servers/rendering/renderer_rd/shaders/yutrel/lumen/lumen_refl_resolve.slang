import lumen_refl_common;

[[vk::binding(8)]] Texture2D<float> ray_depth;
[[vk::binding(9)]] Texture2D<float4> ray_buffer;
[[vk::binding(10)]] Texture2D<float> trace_hit;
[[vk::binding(11)]] Texture2D<float4> trace_radiance;
[[vk::binding(12)]] RWTexture2D<float4> out_resolved_radiance;
[[vk::binding(13)]] [[vk::image_format("r16f")]] RWTexture2D<float> out_resolved_hit_distance;

float sample_weight(float3 v, float3 n, float3 direction, float inv_pdf, float a2)
{
	float3 h = normalize_or(v + direction, n);
	float NoH = dot(h, n);
	return NoH > 0.0 ? d_ggx(a2, NoH) * inv_pdf : 0.0;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void resolve(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	uint2 px = tile_origin(group) + lane.xy;
	if (any(px >= rf.viewport_size))
		return;
	if (ray_depth[px] <= 0)
	{
		out_resolved_radiance[px] = rf.bypass_denoiser != 0 ? float4(0) : float4(INVALID_LIGHTING, 0);
		out_resolved_hit_distance[px] = 0;
		return;
	}
	if (rf.bypass_denoiser != 0)
	{
		bool is_hit;
		float hit_dist = decode_ray_distance(trace_hit[px], is_hit);
		out_resolved_radiance[px] = float4(max(sanitize_finite(trace_radiance[px].rgb), 0.0), 0.0);
		out_resolved_hit_distance[px] = is_hit ? hit_dist : 65504.0;
		return;
	}
	LumenReflectionLobe lobe = reflection_lobe_at(px);
	float r = lobe.roughness;
	float radius = REFLECTION_RESOLVE_KERNEL_RADIUS * saturate(r * 8.0);
	float3 sum = rgb_to_denoiser_space(trace_radiance[px].rgb);
	float total = 1;
	float center_hit_t = abs(trace_hit[px]), min_hit_t = center_hit_t;
	if (r > 0.05 && radius > 1.0)
	{
		float3 world = world_at(px), n = lobe.normal, v = view_dir(world);
		float a2 = r*r*r*r;
		float4 center = ray_buffer[px];
		total = max(sample_weight(v, n, normalize(center.xyz), center.w, a2), 0.001);
		sum *= total;
		uint2 seed = rand3d_pcg16(uint3(px, rf.frame_index_mod8)).xy;
		for (uint i = 0; i < REFLECTION_RESOLVE_SAMPLES; ++i)
		{
			float2 offset = uniform_sample_disk_concentric(hammersley16(i, REFLECTION_RESOLVE_SAMPLES, seed));
			int2 tap = int2(floor(float2(px) + 0.5 + radius * offset));
			if (any(tap < 0) || any(tap >= int2(rf.viewport_size)) || ray_depth[tap] <= 0)
				continue;
			float4 ray = ray_buffer[tap];
			float t = min(abs(trace_hit[tap]), center_hit_t);
			float3 dir = normalize_or(world_at(tap) - world + normalize(ray.xyz) * t, ray.xyz);
			float weight = sample_weight(v, n, dir, ray.w, a2);
			if (weight > 1e-6)
			{
				sum += rgb_to_denoiser_space(trace_radiance[tap].rgb) * weight;
				total += weight;
				min_hit_t = min(min_hit_t, t);
			}
		}
	}
	out_resolved_radiance[px] = float4(denoiser_space_to_rgb(sum / total), 0);
	out_resolved_hit_distance[px] = min_hit_t;
}
