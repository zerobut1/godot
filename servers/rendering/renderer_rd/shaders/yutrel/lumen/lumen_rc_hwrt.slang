import lumen_rc_update_common;
import common;
import ibl_common;
import lumen_lighting_common;
import lumen_world_cache_hwrt;

[[vk::binding(1)]] StructuredBuffer<uint> tile_allocator;
[[vk::binding(2)]] StructuredBuffer<uint2> tile_data;
[[vk::binding(3)]] StructuredBuffer<float4> trace_data;
[[vk::binding(4)]] StructuredBuffer<float4> world_offset;
[[vk::binding(5)]] TextureCube<float4> sky_cube;
[[vk::binding(6)]] SamplerState sky_sampler;
[[vk::binding(7)]] RWTexture2D<float4> radiance_probe_atlas;
[[vk::binding(8)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> depth_probe_atlas;

float3 trace_probe_ray<let UseWorldCache : bool>(RayDesc ray, uint resolution, out ProbeDepth depth)
{
	RayQuery<RAY_FLAG_NONE> query;
	query.TraceRayInline(rt_scene.tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
	while (query.Proceed())
	{
		if (accept_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
				query.CandidateTriangleBarycentrics(), ray.Direction, false, true))
			query.CommitNonOpaqueTriangleHit();
	}
	depth = {};
	depth.hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
	float3 sky_dir = inverse_sky_rotation(ray.Direction, rc.sky_params.y, rc.sky_params.z);
	float3 radiance = 0;
	if (depth.hit)
	{
		uint instance_id = query.CommittedInstanceID();
		RTInstance inst = rt_scene.instances[instance_id];
		RTSurface surface = rt_scene.surfaces[inst.first_surface + query.CommittedGeometryIndex()];
		uint flags = rt_scene.materials[surface.material_id].flags;
		Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
		float area;
		float3 face = tri.face_normal(inst, area);
		if ((flags & CULL_FRONT) != 0)
			face = -face;
		depth.hit_distance = query.CommittedRayT();
		depth.frontface = dot(face, ray.Direction) < 0;
		depth.two_sided = (flags & DOUBLE_SIDED) != 0;
		if (depth.frontface || depth.two_sided)
		{
			float3 position = ray.Origin + ray.Direction * depth.hit_distance;
			radiance = sample_probe_lighting<UseWorldCache>(instance_id, position, depth.frontface ? face : -face, 0.10);
		}
	}
	else
	{
		depth.hit_distance = ray.TMax;
		radiance = sky_cube.SampleLevel(sky_sampler, sky_dir, lumen_sky_prefilter_mip(float(resolution))).rgb * rc.sky_params.x;
	}
	if (depth.hit && rc.sky_light_leaking > 0)
		radiance += sky_cube.SampleLevel(sky_sampler, sky_dir, 4).rgb * rc.sky_params.x * rc.sky_light_leaking * saturate(depth.hit_distance / 20.0);
	return radiance;
}

void LumenRadianceCacheHardwareRayTracingCS<let UseWorldCache : bool>(uint3 group, uint3 lane)
{
	uint tile_index = linear_group(group);
	if (tile_index >= tile_allocator[0])
		return;
	uint2 tile;
	uint level, trace_index;
	unpack_trace_tile_info(tile_data[tile_index], tile, level, trace_index);
	ProbeTrace probe = unpack_probe_trace(trace_data[trace_index]);
	uint resolution = (RC_PROBE_RESOLUTION / 2) << level;
	uint2 texel = tile * 8 + lane.xy;
	float3 direction = equi_area_spherical_mapping((texel + 0.5) / float(resolution));
	float tmin = rc.probe_tmin[probe.clipmap];
	RayDesc ray = { rc.camera_position + (probe.center + world_offset[probe.probe_index].xyz), tmin, direction, max(rc.max_trace_distance, tmin) };
	ProbeDepth depth;
	float3 radiance = trace_probe_ray<UseWorldCache>(ray, resolution, depth);
	uint scale = RC_PROBE_RESOLUTION / resolution;
	uint2 base = probe_atlas_coord(probe.probe_index) * RC_PROBE_RESOLUTION + texel * scale;
	float3 lighting = quantize_for_float_render_target(radiance * SURFACE_CACHE_EXPOSURE, uint3(base / scale, rc.frame_index_mod8), rc.quantization_error);
	uint encoded_depth = encode_probe_depth(depth);
	for (uint y = 0; y < scale; ++y)
		for (uint x = 0; x < scale; ++x)
		{
			radiance_probe_atlas[base + uint2(x, y)] = float4(lighting, 0);
			depth_probe_atlas[base + uint2(x, y)] = encoded_depth;
		}
}

[shader("compute")]
[numthreads(8, 8, 1)]
void trace_surface_cache(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	LumenRadianceCacheHardwareRayTracingCS<false>(group, lane);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void trace_world_cache(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
	LumenRadianceCacheHardwareRayTracingCS<true>(group, lane);
}
