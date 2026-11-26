#define SPG_WRITE_TRACE
#include "lumen_spg_trace_common.slang"

[shader("compute")]
[numthreads(64, 1, 1)]
void ScreenProbeApplyRadianceCacheAndSkyCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint index = linear_group(group) * 64u + lane;
	if (index >= compact_count[0])
		return;
	ProbeRay ray = get_compacted_ray(index);
	RadianceCacheCoverage coverage = probe_cache_coverage(ray.world);
	float distance = sp.max_trace_distance;
	float3 lighting;
	if (coverage.valid)
	{
		RadianceCacheSample sample = interpolate_cache(coverage, ray.world, ray.direction);
		distance = sample.trace_hit_distance;
		lighting = sample.radiance + skylight_leaking(ray.direction, distance);
	}
	else
		lighting = sample_sky(ray.direction, 0);
	out_radiance[ray.buffer_coord] = float4(quantize_for_float_render_target(lighting * frame.pre_exposure,
			uint3(ray.buffer_coord, sp.frame_index_mod8), sp.quantization_error), 0);
	// UE's MaxHalfFloat distance threshold, converted from centimeters.
	if (distance >= 655.04)
		distance = sp.max_trace_distance;
	out_hit[ray.buffer_coord] = encode_probe_ray_distance(distance, false, false, false);
}
