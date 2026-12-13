import lumen_refl_common;

[[vk::binding(8)]] Texture2D<float4> resolved_radiance;
[[vk::binding(9)]] Texture2D<float> resolved_hit_distance;
[[vk::binding(10)]] Texture2D<float4> velocity;
[[vk::binding(11)]] Texture2D<float> prev_scene_depth;
[[vk::binding(12)]] Texture2D<float4> history_specular;
[[vk::binding(13)]] Texture2D<float> history_frames;
[[vk::binding(14)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_specular_and_second_moment;
[[vk::binding(15)]] RWTexture2D<float> out_num_frames;

groupshared float4 shared_ycocg[12][12];
struct HistorySample
{
	float3 ycocg;
	float moment, frames;
	bool valid;
};
float previous_view_depth(float2 uv, float z)
{
	float3 world = reconstruct_prev_world_position(uv, z, frame);
	return dot(frame.prev_camera_position.xyz - world, rf.prev_camera_forward);
}
HistorySample gather_history(float2 uv, bool test_depth, float expected_depth, float tolerance)
{
	HistorySample result = {};
	if (!all(uv >= 0 && uv < 1))
		return result;
	float2 coord = uv * rf.viewport_size - 0.5;
	int2 base = int2(floor(coord));
	float2 f = frac(coord);
	float total = 0, max_weight = 0;
	float3 denoised = 0;
	float exposure = frame.exposure / max(frame.prev_exposure, 1e-6);
	bool rescaled = abs(exposure - 1.0) > 1e-5;
	for (uint i = 0; i < 4; ++i)
	{
		int2 offset = int2(i & 1u, i >> 1);
		int2 tap = clamp(base + offset, int2(0), int2(rf.viewport_size) - 1);
		if (test_depth)
		{
			float z = prev_scene_depth[tap];
			if (z <= 0 || abs(previous_view_depth(pixel_uv(tap), z) - expected_depth) >= tolerance)
				continue;
		}
		float4 sample = history_specular[tap];
		if (!is_lighting_valid(sample.rgb))
			continue;
		float2 w = select(offset != 0, f, 1.0 - f);
		float weight = w.x * w.y;
		float3 sample_denoised = rgb_to_denoiser_space(sample.rgb * exposure);
		float moment_scale = 1.0;
		if (rescaled)
		{
			float old_luma = luma(rgb_to_denoiser_space(sample.rgb));
			moment_scale = old_luma > 1e-6
					? luma(sample_denoised) / old_luma
					: exposure / (1.0 + sqrt(max(sample.w, 0.0)) * exposure * rf.one_over_tonemap_range);
		}
		denoised += sample_denoised * weight;
		result.moment += sample.w * (moment_scale * moment_scale) * weight;
		result.frames += unpack_num_frames(history_frames[tap]) * weight;
		total += weight;
		max_weight = max(max_weight, weight);
	}
	if (max_weight > 0.01 && total > 0.01)
	{
		result.ycocg = rgb_to_ycocg(denoised / total);
		result.moment /= total;
		result.frames /= total;
		result.valid = true;
	}
	return result;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void temporal(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	uint2 origin = tile_origin(group);
	for (uint i = index; i < 144u; i += 64u)
	{
		int2 local = int2(i % 12u, i / 12u);
		int2 tap = int2(origin) + local - 2;
		float4 sample = 0;
		if (all(tap >= 0) && all(tap < int2(rf.viewport_size)))
		{
			float3 color = resolved_radiance[tap].rgb;
			if (is_lighting_valid(color))
				sample = float4(rgb_to_ycocg(rgb_to_denoiser_space(color)), 1);
		}
		shared_ycocg[local.y][local.x] = sample;
	}
	GroupMemoryBarrierWithGroupSync();
	uint2 px = origin + lane.xy;
	if (any(px >= rf.viewport_size))
		return;
	float4 center = shared_ycocg[lane.y + 2][lane.x + 2];
	if (center.w == 0)
	{
		out_specular_and_second_moment[px] = float4(INVALID_LIGHTING, 0);
		out_num_frames[px] = 0;
		return;
	}
	float3 spec = ycocg_to_rgb(center.xyz);
	// Match UE 5.8.4 LumenReflectionDenoiserTemporal.usf:348: disoccluded pixels start at 0 frames
	// so the spatial filter gets the full 2-frame disocclusion boost window.
	float moment = luma(spec) * luma(spec), frames = 0;
	if (rf.history_valid != 0)
	{
		uint2 pos = rf.viewport_origin + px;
		float z = scene_depth[pos];
		float2 uv = pixel_uv(px);
		float3 world = world_from_uv(uv, z), v = view_dir(world);
		float3 motion = velocity[pos].xyz;
		ReflectionLobe lobe = reflection_lobe_at(px);
		float roughness = lobe.roughness;
		HistorySample surface = {}, hit = {};
		LumenHistoryReprojection surf_reproj = lumen_reproject_history_uvz(uv, z, z, motion,
				float2(rf.viewport_origin), float2(rf.viewport_size), frame);
		if (surf_reproj.valid && surf_reproj.device_z > 0.0)
		{
			float depth = previous_view_depth(surf_reproj.uv, surf_reproj.device_z);
			float noise = lumen_interleaved_gradient_noise(float2(px), rf.frame_index_mod8);
			float tolerance = depth * REFLECTION_HISTORY_DISTANCE_THRESHOLD * lerp(0.5, 1.5, noise) / clamp(dot(lobe.normal, v), 0.1, 1.0);
			surface = gather_history(surf_reproj.uv, true, depth, tolerance);
		}
		float hit_dist = resolved_hit_distance[px];
		if (get_specular_dominant_dir_factor(roughness) > 0.5 && hit_dist > 0)
		{
			LumenHistoryReprojection hit_reproj = lumen_reproject_virtual_hit_uv(uv, z, world, hit_dist, motion,
					float2(rf.viewport_origin), float2(rf.viewport_size), frame);
			if (hit_reproj.valid)
				hit = gather_history(hit_reproj.uv, false, 0, 0);
		}
		if (hit.valid || surface.valid)
		{
			float3 m1 = 0, m2 = 0;
			float count = 0;
			for (uint y = 0; y < 5; ++y)
				for (uint x = 0; x < 5; ++x)
				{
					if ((x == 0 || x == 4) && (y == 0 || y == 4))
						continue;
					float4 tap = shared_ycocg[lane.y + y][lane.x + x];
					m1 += tap.xyz;
					m2 += tap.xyz * tap.xyz;
					count += tap.w;
				}
			m1 /= count;
			float3 extent = REFLECTION_TEMPORAL_CLAMP_SCALE * sqrt(max(m2 / count - m1 * m1, 0.0));
			float surface_alpha = !hit.valid ? 1.0 : 0.0;
			if (hit.valid && surface.valid && length(m1 - hit.ycocg) > length(m1 - surface.ycocg) + 0.01)
				surface_alpha = 0.8;
			float3 original = lerp(hit.ycocg, surface.ycocg, surface_alpha);
			float3 bounded = lerp(clamp(hit.ycocg, m1 - extent, m1 + extent), clamp(surface.ycocg, m1 - extent, m1 + extent), surface_alpha);
			float confidence = 0.75 * saturate(1.0 - length((bounded - original) / max(extent, 0.1))) + 0.25;
			float hist_frames = surface_alpha > 0.5 ? surface.frames : hit.frames;
			frames = min(hist_frames * confidence + 1.0, get_max_frames_accumulated(REFLECTION_TEMPORAL_MAX_FRAMES, roughness));
			spec = lerp(ycocg_to_rgb(bounded), spec, rcp(frames));
			moment = lerp(lerp(hit.moment, surface.moment, surface_alpha), moment, rcp(frames));
		}
	}
	out_specular_and_second_moment[px] = float4(min(denoiser_space_to_rgb(spec), 63000.0), clamp(moment, 0.0, 65504.0));
	out_num_frames[px] = pack_num_frames(frames);
}
