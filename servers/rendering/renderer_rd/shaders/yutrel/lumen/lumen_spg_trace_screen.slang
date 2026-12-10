import lumen_spg_trace_common;
import lumen_screen_tracing;

[[vk::binding(13)]] RWTexture2D<float4> out_radiance;
[[vk::binding(14)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_hit;

[[vk::binding(16)]] Texture2D<float4> prev_color;
[[vk::binding(17)]] Texture2D<float> prev_depth;

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeTraceScreenTexturesCS(uint3 tid : SV_DispatchThreadID)
{
	uint2 atlas = tid.xy / sp.tracing_oct_res;
	if (!active_probe(atlas) || get_screen_probe_depth(atlas, probe_depth) <= 0)
		return;
	uint index = probe_index(atlas);
	ProbeRay ray = get_probe_ray(index, tid.xy % sp.tracing_oct_res);
	float3 probe_n = get_screen_probe_normal(atlas);
	uint spd = probe_speed.Load(int3(atlas, 0));
	// Match UE 5.8.4 LumenScreenProbeTracing.usf: skip screen-space HZB trace for backface hemisphere
	// rays on two-sided probes so HWRT traces them directly from t = 0 without depth self-hits.
	if ((decode_screen_probe_is_foliage(spd) || decode_screen_probe_is_hair(spd)) && dot(ray.direction, probe_n) < 0.0)
		return;
	float2 uv = probe_screen_uv(index);
	float z = scene_depth.Load(int3(sp.viewport_origin + pixel_from_uv(uv), 0));
	float3 origin = apply_screen_space_ray_bias(ray.world, probe_n, uv, z);
	float4 clip = mul_4x4(frame.view_projection, float4(origin, 1));
	if (clip.w <= 0 || any(abs(clip.xy) > clip.w))
		return;
	RadianceCacheCoverage coverage = probe_cache_coverage(ray.world);
	float limit = coverage.valid ? min(sp.max_trace_distance, coverage.min_trace_distance_before_interpolation) : sp.max_trace_distance;
	ScreenTraceHit result = trace_hzb(origin, ray.direction, limit, SPG_SCREEN_TRACE_CERTAINTY_STEPS);
	bool hit = result.hit && !result.uncertain;
	float3 hit_world = world_from_uv(result.uvz.xy, result.uvz.z);
	float distance = min(length(ray.world - hit_world) + (!hit && !result.uncertain ? 0.02 : 0), sp.max_trace_distance);
	bool moving = false;
	if (hit)
	{
		int3 hit_px = int3(sp.viewport_origin + pixel_from_uv(result.uvz.xy), 0);
		float surface_z = scene_depth.Load(hit_px);
		float3 motion = velocity.Load(hit_px).xyz;
		LumenHistoryReprojection reproj = lumen_reproject_history_uvz(result.uvz.xy, surface_z, result.uvz.z, motion,
				float2(sp.viewport_origin), float2(sp.viewport_size), frame);
		float2 prev_uv = reproj.uv;
		float prev_z = reproj.device_z;
		float noise = interleaved_gradient_noise(tid.xy + 0.5, sp.frame_index_mod8);
		float vignette = min(compute_hit_vignette_from_screen_pos(result.uvz.xy * 2-1), compute_hit_vignette_from_screen_pos(prev_uv * 2-1));
		hit = reproj.valid && prev_z > 0.0 && vignette >= noise && all(prev_uv >= 0.0) && all(prev_uv <= 1.0);
		if (hit)
			hit = abs(prev_depth.Load(int3(pixel_from_uv(prev_uv), 0)) - prev_z) <
					SPG_HISTORY_DEPTH_THICKNESS * sp.depth_thickness_scale * lerp(0.5, 2.0, noise);
		if (hit)
		{
			float3 lighting = prev_color.Load(int3(pixel_from_uv(prev_uv), 0)).rgb;
			lighting = max(sanitize_finite(lighting), 0.0) * (frame.exposure / max(frame.prev_pre_exposure, 1e-6)) + skylight_leaking(ray.direction, distance) * frame.exposure;
			out_radiance[tid.xy] = float4(quantize_for_float_render_target(lighting, noise, sp.quantization_error), 0);
			moving = is_trace_moving(atlas, get_screen_probe_depth(atlas, probe_depth),
					hit_world - reconstruct_prev_world_position(prev_uv, prev_z, frame));
		}
	}
	out_hit[tid.xy] = encode_probe_ray_distance(distance, hit, moving, coverage.valid && distance >= limit);
}
