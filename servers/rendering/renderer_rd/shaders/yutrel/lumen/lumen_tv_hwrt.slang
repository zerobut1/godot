import lumen_tv_common;
import lumen_radiance_cache_common;
import rt_scene;
import ibl_common;
import lumen_surface_cache;

[[vk::binding(4)]] Texture2D<float> scene_depth;
[[vk::binding(5)]] RWTexture3D<float4> out_trace_radiance;
[[vk::binding(6)]] StructuredBuffer<uint> visible_count;
[[vk::binding(7)]] StructuredBuffer<uint> visible_froxels;
[[vk::binding(26)]] TextureCube<float4> prefilter_cubemap;
[[vk::binding(27)]] SamplerState sky_sampler;
[[vk::binding(48)]] Texture2D<float4> blue_noise;
[[vk::binding(0, 2)]] ParameterBlock<LumenSurfaceLookup> surface_cache;
[[vk::binding(0, 3)]] ParameterBlock<LumenRadianceCacheRead> rc_read;

struct TraceParams { uint rc_enabled; };
[[vk::push_constant]] ConstantBuffer<TraceParams> trace_params;

float3 sample_card_lighting(uint instance, float3 world, float3 normal, float radius)
{
	LumenSurfaceCacheHit hit = surface_cache.sample_lighting(instance, world, normal, min(radius, 0.10));
	return hit.valid ? hit.final_lighting : float3(0);
}

float3 trace_volume_ray(float3 world, float3 dir, float cone_half_angle)
{
	RadianceCacheCoverage coverage = {};
	if (trace_params.rc_enabled != 0)
	{
		uint finest = get_radiance_probe_clipmap(rc_read.rc, world, 0.5);
		if (finest < RC_NUM_CLIPMAPS)
		{
			uint c = min(finest + tv.rc_clipmap_bias, RC_NUM_CLIPMAPS - 1);
			coverage.clipmap = c;
			coverage.valid = true;
			coverage.min_trace_distance_before_interpolation = rc_read.rc.probe_tmin[c] + rc_read.rc.clipmap_corner_and_cell_size[c].w * sqrt(3.0);
			int3 corner = int3(floor(probe_coord_float(rc_read.rc, world - rc_read.rc.camera_position, c) - 0.5));
			[unroll] for (int z = 0; z < 2; ++z)
			{
				[unroll] for (int y = 0; y < 2; ++y)
				{
					[unroll] for (int x = 0; x < 2; ++x)
					{
						int3 probe = corner + int3(x, y, z);
						if (!in_clipmap(probe) || decode_probe_indirection(rc_read.indirection.Load(int4(indirection_coord(probe, c), 0))).probe_index == INVALID_PROBE_INDEX)
							coverage.valid = false;
					}
				}
			}
		}
	}
	float limit = coverage.valid ? min(tv.max_trace_distance, coverage.min_trace_distance_before_interpolation) : tv.max_trace_distance;
	RayDesc ray = { world, 0.0, dir, limit };
	RayQuery<RAY_FLAG_NONE> query;
	query.TraceRayInline(rt_scene.tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
	while (query.Proceed())
	{
		if (accept_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
				query.CandidateTriangleBarycentrics(), dir, false, true))
			query.CommitNonOpaqueTriangleHit();
	}
	float3 sky_dir = inverse_sky_rotation(dir, tv.sky_params.y, tv.sky_params.z);
	float hit_dist;
	float3 radiance = 0;
	if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
	{
		hit_dist = query.CommittedRayT();
		uint instance = query.CommittedInstanceID();
		RTInstance inst = rt_scene.instances[instance];
		RTSurface surface = rt_scene.surfaces[inst.first_surface + query.CommittedGeometryIndex()];
		Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
		float area;
		float3 normal = tri.face_normal(inst, area);
		uint flags = rt_scene.materials[surface.material_id].flags;
		if ((flags & CULL_FRONT) != 0)
			normal = -normal;
		bool front = dot(normal, dir) < 0;
		if (front || (flags & DOUBLE_SIDED) != 0)
			radiance = sample_card_lighting(instance, world + dir * hit_dist, front ? normal : -normal, max(hit_dist * tan(cone_half_angle), 0.005));
	}
	else if (coverage.valid)
	{
		RadianceCacheSample sample = rc_read.sample_interpolated(coverage, world, dir);
		hit_dist = min(sample.trace_hit_distance, tv.max_trace_distance);
		radiance = sample.radiance;
	}
	else
	{
		hit_dist = tv.max_trace_distance;
		radiance = prefilter_cubemap.SampleLevel(sky_sampler, sky_dir, 0).rgb * tv.sky_params.x;
	}

	if (tv.sky_light_leaking > 0)
	{
		float mip = tv.sky_prefilter_max_mip * 0.3 * (2.0 - 0.3);
		float full_distance = clamp(tv.max_trace_distance, 0.001, 10.0);
		radiance += prefilter_cubemap.SampleLevel(sky_sampler, sky_dir, mip).rgb * tv.sky_params.x * tv.sky_light_leaking * saturate(hit_dist / full_distance);
	}
	return radiance;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void TraceTranslucencyVolumeCS(uint3 tid : SV_DispatchThreadID)
{
	uint idx = tid.x;
	if (idx >= visible_count[0])
		return;
	uint packed = visible_froxels[idx];
	uint3 cell = uint3(packed & 1023u, (packed >> 10) & 1023u, packed >> 20);
	uint dir_idx = tid.y;
	uint2 oct = uint2(dir_idx % TV_OCT_RESOLUTION, dir_idx / TV_OCT_RESOLUTION);
	uint3 write_coord = uint3(cell.xy * TV_OCT_RESOLUTION + oct, cell.z);

	float3 offset = tv.frame_jitter_offset;
	apply_depth_constraints_to_offset(cell, offset, scene_depth);
	float depth;
	float3 world = compute_froxel_world_position(cell, offset, depth);
	float2 jitter = sample_blue_noise_vec2(blue_noise, cell.xy, tv.direction_frame);
	float3 dir = equi_area_spherical_mapping((oct + jitter) / TV_OCT_RESOLUTION);
	float cone = acos(1.0 - 1.0 / (TV_OCT_RESOLUTION * TV_OCT_RESOLUTION));
	float3 radiance = trace_volume_ray(world, dir, cone) * frame.exposure;
	radiance *= TV_MAX_RAY_INTENSITY / max(TV_MAX_RAY_INTENSITY, max(radiance.x, max(radiance.y, radiance.z)));
	out_trace_radiance[write_coord] = float4(quantize_for_float_render_target(radiance, volume_noise_seed(write_coord, write_coord.z), tv.quantization_error), 0);
}
