import lumen_spg_trace_common;
import lumen_lighting_common;
import lumen_world_cache_hwrt;

[[vk::binding(13)]] RWTexture2D<float4> out_radiance;
[[vk::binding(14)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_hit;

[[vk::binding(22)]] StructuredBuffer<float> resume_distances;
struct PreviousTransform { float4 rows[3]; uint geometry_changed; uint padding[3]; };
[[vk::binding(23)]] StructuredBuffer<PreviousTransform> previous_transforms;

void LumenScreenProbeGatherHardwareRayTracingCS<let UseWorldCache : bool>(uint3 group, uint lane)
{
	uint index = linear_group(group) * 64u + lane;
	if (index >= compact_count[0])
		return;
	ProbeRay probe = get_compacted_ray(index);
	RadianceCacheCoverage coverage = unpack_probe_coverage(probe.coverage);
	float limit = coverage.valid ? min(sp.max_trace_distance, coverage.min_trace_distance_before_interpolation) : sp.max_trace_distance;
	const float bias = 0.001;
	float tmin = max(resume_distances[index], bias);
	float tmax = max(limit, bias);
	if (tmin < tmax)
		tmin = max(tmin - 0.08, bias);
	float3 probe_n = get_screen_probe_normal(probe.atlas);
	uint spd = probe.speed;
	if ((decode_screen_probe_is_foliage(spd) || decode_screen_probe_is_hair(spd)) && dot(probe.direction, probe_n) < 0.0)
		probe_n = -probe_n;
	RayDesc ray = { probe.world + 0.001 * probe_n, tmin, probe.direction, tmax };
	float distance = ray.TMax;
	bool hit = false, moving = false;
	if (ray.TMin < ray.TMax)
	{
		// Match UE5 AVOID_SELF_INTERSECTIONS_MODE_AHS: only force any-hit callbacks when TMin < 0.05m.
		uint ray_flags = ray.TMin < 0.05 ? RAY_FLAG_FORCE_NON_OPAQUE : RAY_FLAG_NONE;
		RayQuery<RAY_FLAG_NONE> query;
		query.TraceRayInline(rt_scene.tlas, ray_flags, MASK_SURFACE, ray);
		while (query.Proceed())
		{
			if (accept_lumen_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
					query.CandidateTriangleBarycentrics(), ray.Direction, query.CandidateTriangleRayT(), 0.01))
				query.CommitNonOpaqueTriangleHit();
		}
		hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
		if (hit)
		{
			distance = query.CommittedRayT();
			uint instance = query.CommittedInstanceID();
			RTInstance inst = rt_scene.instances[instance];
			RTSurface surface = rt_scene.surfaces[inst.first_surface + query.CommittedGeometryIndex()];
			Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
			float area;
			float3 normal = tri.face_normal(inst, area);
			uint flags = rt_scene.materials[surface.material_id].flags;
			if ((flags & CULL_FRONT) != 0)
				normal = -normal;
			bool front = dot(normal, ray.Direction) < 0;
			if (!front)
				normal = -normal;
			float3 world = ray.Origin + ray.Direction * distance;
			float3 local = tri.a.position * tri.weights.x + tri.b.position * tri.weights.y + tri.c.position * tri.weights.z;
			PreviousTransform previous = previous_transforms[instance];
			float3 prev_world = mul_3x4(previous.rows, float4(local, 1));
			moving = previous.geometry_changed != 0 || is_trace_moving(probe.speed, probe.depth, world - prev_world);
			float3 lighting = sample_probe_lighting<UseWorldCache>(instance, world, normal, 0.10);
			lighting = (distance >= 0.10 && (front || (flags & DOUBLE_SIDED) != 0) ? lighting : float3(0)) + skylight_leaking(ray.Direction, distance);
			out_radiance[probe.buffer_coord] = float4(quantize_for_float_render_target(lighting * frame.exposure,
					probe.texel_center.y, sp.quantization_error), 0);
		}
	}
	out_hit[probe.buffer_coord] = encode_probe_ray_distance(min(distance, sp.max_trace_distance), hit, moving, coverage.valid);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_surface_cache(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	LumenScreenProbeGatherHardwareRayTracingCS<false>(group, lane);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_world_cache(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	LumenScreenProbeGatherHardwareRayTracingCS<true>(group, lane);
}
