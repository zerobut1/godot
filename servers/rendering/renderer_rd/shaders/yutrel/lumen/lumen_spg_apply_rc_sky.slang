import lumen_spg_trace_common;
import lumen_lighting_common;

[[vk::binding(13)]] RWTexture2D<float4> out_radiance;
[[vk::binding(14)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_hit;
[[vk::binding(0, 3)]] ParameterBlock<LumenRadianceCacheRead> rc_read;

[shader("compute")]
[numthreads(64, 1, 1)]
void ScreenProbeApplyRadianceCacheAndSkyCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint index = linear_group(group) * 64u + lane;
	if (index >= compact_count[0])
		return;
	ProbeRay ray = get_compacted_ray(index);
	RadianceCacheCoverage coverage = sp.rc_enabled != 0 ? rc_read.coverage_checked(ray.world, 0) : (RadianceCacheCoverage)0;
	float distance = sp.max_trace_distance;
	float3 lighting;
	bool rc_miss = false;
	if (coverage.valid)
	{
		RadianceCacheSample sample = rc_read.sample_interpolated(coverage, ray.world, ray.direction);
		distance = sample.trace_hit_distance;
		// UE's MaxHalfFloat distance threshold (65504 cm = 655.04 m), with tolerance for trilinear rounding.
		rc_miss = distance >= 655.0;
		lighting = sample.radiance;
	}
	else
		lighting = sample_sky(ray.direction, lumen_sky_prefilter_mip(float(ray.trace_resolution)));
	// Match UE 5.8.4 LumenScreenProbeTracing.usf:825-851: apply skylight leaking uniformly across
	// RC hits, RC misses, and direct sky misses (using max_trace_distance when unhit).
	lighting += skylight_leaking(ray.direction, rc_miss ? sp.max_trace_distance : distance);
	out_radiance[ray.buffer_coord] = float4(quantize_for_float_render_target(lighting * frame.pre_exposure,
			uint3(ray.buffer_coord, sp.frame_index_mod8), sp.quantization_error), 0);
	if (rc_miss)
		distance = sp.max_trace_distance;
	out_hit[ray.buffer_coord] = encode_probe_ray_distance(distance, false, false, false);
}
