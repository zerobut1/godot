import lumen_spg_trace_common;
import rt_scene;
import lumen_lighting_common;
import lumen_surface_cache;

[[vk::binding(13)]] RWTexture2D<float4> out_radiance;
[[vk::binding(14)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_hit;

[[vk::binding(22)]] StructuredBuffer<float> resume_distances;
struct PreviousTransform { float4 rows[3]; };
[[vk::binding(23)]] StructuredBuffer<PreviousTransform> previous_transforms;
[[vk::binding(0, 2)]] ParameterBlock<LumenSurfaceLookup> surface_cache;
[[vk::binding(49)]] RWStructuredBuffer<uint> feedback_allocator;
[[vk::binding(50)]] RWStructuredBuffer<uint2> feedback_data;
[[vk::binding(51)]] RWStructuredBuffer<uint> last_used;
[[vk::binding(52)]] RWStructuredBuffer<uint> last_used_hi_res;
[[vk::push_constant]] ConstantBuffer<LumenFeedbackParams> feedback_params;

float3 sample_final_lighting(uint instance, float3 world, float3 normal, uint2 tile, float radius)
{
	LumenSurfaceCacheHit hit = surface_cache.sample_lighting(instance, world, normal);
	if (!hit.valid)
		return 0;
	write_surface_cache_feedback(feedback_params, tile, hit, surface_cache.cards[hit.winning_card.card_index], radius, false,
			feedback_allocator, feedback_data, last_used, last_used_hi_res);
	return hit.final_lighting;
}

// Inline any-hit self-intersection rejection (UE SkipTwoSidedHitDistance and SkipBackFaceHitDistance).
bool accept_probe_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 direction, float t)
{
	if (!accept_candidate(instance, geometry, primitive, bary, direction, false, true))
		return false;
	if (t >= 0.05)
		return true;
	RTInstance inst = rt_scene.instances[instance];
	RTSurface surface = rt_scene.surfaces[inst.first_surface + geometry];
	uint flags = rt_scene.materials[surface.material_id].flags;
	if ((flags & DOUBLE_SIDED) != 0)
		return t >= 0.01;
	Triangle tri = load_triangle(surface, primitive, bary);
	float area;
	bool front = dot(tri.face_normal(inst, area), direction) < 0;
	return front != ((flags & CULL_FRONT) != 0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void LumenScreenProbeGatherHardwareRayTracingCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint index = linear_group(group) * 64u + lane;
	if (index >= compact_count[0])
		return;
	ProbeRay probe = get_compacted_ray(index);
	RadianceCacheCoverage coverage = unpack_probe_coverage(probe.coverage, false);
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
			if (accept_probe_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
					query.CandidateTriangleBarycentrics(), ray.Direction, query.CandidateTriangleRayT()))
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
			float3 prev_world = mul_3x4(previous_transforms[instance].rows, float4(local, 1));
			moving = is_trace_moving(probe.speed, probe.depth, world - prev_world);
			uint2 tile = screen_tile(probe_pixel(probe_index(probe.atlas)));
			float3 lighting = sample_final_lighting(instance, world, normal, tile, tan(probe.cone_half_angle) * distance);
			lighting = (distance >= 0.10 && (front || (flags & DOUBLE_SIDED) != 0) ? lighting : float3(0)) + skylight_leaking(ray.Direction, distance);
			out_radiance[probe.buffer_coord] = float4(quantize_for_float_render_target(lighting * frame.exposure,
					probe.texel_center.y, sp.quantization_error), 0);
		}
	}
	out_hit[probe.buffer_coord] = encode_probe_ray_distance(min(distance, sp.max_trace_distance), hit, moving, coverage.valid);
}
