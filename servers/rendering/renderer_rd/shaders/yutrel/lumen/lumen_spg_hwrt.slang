import lumen_spg_trace_common;
import rt_scene;
import lumen_lighting_common;
import lumen_surface_cache;

[[vk::binding(13)]] RWTexture2D<float4> out_radiance;
[[vk::binding(14)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_hit;

[[vk::binding(22)]] StructuredBuffer<float> resume_distances;
struct PreviousTransform { float4 rows[3]; };
[[vk::binding(23)]] StructuredBuffer<PreviousTransform> previous_transforms;
[[vk::binding(40)]] ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(41)]] StructuredBuffer<LumenMeshCardsData> meshes;
[[vk::binding(42)]] StructuredBuffer<LumenCardData> cards;
[[vk::binding(43)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(44)]] StructuredBuffer<uint2> page_table;
[[vk::binding(45)]] StructuredBuffer<uint> instance_mapping;
[[vk::binding(46)]] Texture2D<float> cache_depth;
[[vk::binding(47)]] Texture2D<float3> final_lighting;
[[vk::binding(48)]] SamplerState cache_sampler;
[[vk::binding(49)]] RWStructuredBuffer<uint> feedback_allocator;
[[vk::binding(50)]] RWStructuredBuffer<uint2> feedback_data;
[[vk::binding(51)]] RWStructuredBuffer<uint> last_used;
[[vk::binding(52)]] RWStructuredBuffer<uint> last_used_hi_res;
[[vk::push_constant]] ConstantBuffer<LumenFeedbackParams> feedback_params;

float3 sample_final_lighting(uint instance, float3 world, float3 normal, uint2 tile, float radius)
{
	if (instance >= scene.num_scene_instances || instance_mapping[instance] >= scene.num_mesh_cards)
		return 0;
	LumenMeshCardsData mesh = meshes[instance_mapping[instance]];
	LumenCardLookupResources lookup = { scene, cards, pages, page_table, cache_depth, cache_sampler };
	float3 mesh_pos, axis_weights;
	uint mask = mesh_card_mask(mesh, world, normal, mesh_pos, axis_weights);
	float bias = 0.10 + ((mesh.flags & 1u) != 0 ? 0.50 : 0.0);
	LumenSurfaceCacheHit hit = {};
	LumenCardData card;
	LumenCardSample sample;
	float4 w;
	float weight, best = 0;
	while (next_card_sample(lookup, mesh, world, mesh_pos, axis_weights, bias, false, mask, card, sample, w, weight))
	{
		hit.final_lighting += weight * gather_lighting(final_lighting, cache_sampler, sample.atlas_uv, w);
		hit.weight_sum += weight;
		if (weight > best)
		{
			best = weight;
			hit.winning_card = sample;
		}
	}
	if (hit.weight_sum <= 0)
		return 0;
	write_surface_cache_feedback(feedback_params, tile, hit, cards[hit.winning_card.card_index], radius, false,
			feedback_allocator, feedback_data, last_used, last_used_hi_res);
	return hit.final_lighting / hit.weight_sum;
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
	RadianceCacheCoverage coverage = probe_cache_coverage(probe.world);
	float limit = coverage.valid ? min(sp.max_trace_distance, coverage.min_trace_distance_before_interpolation) : sp.max_trace_distance;
	const float bias = 0.001;
	float tmin = max(resume_distances[index], bias);
	float tmax = max(limit, bias);
	if (tmin < tmax)
		tmin = max(tmin - 0.08, bias);
	RayDesc ray = { probe.world + 0.001 * get_screen_probe_normal(probe.atlas), tmin, probe.direction, tmax };
	float distance = ray.TMax;
	bool hit = false, moving = false;
	if (ray.TMin < ray.TMax)
	{
		RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
		query.TraceRayInline(rt_scene.tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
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
			moving = is_trace_moving(probe.atlas, get_screen_probe_depth(probe.atlas, probe_depth), world - prev_world);
			float3 lighting = sample_final_lighting(instance, world, normal, probe.tile, tan(probe.cone_half_angle) * distance);
			lighting = (distance >= 0.10 && (front || (flags & DOUBLE_SIDED) != 0) ? lighting : float3(0)) + skylight_leaking(ray.Direction, distance);
			out_radiance[probe.buffer_coord] = float4(quantize_for_float_render_target(lighting * frame.pre_exposure,
					probe.texel_center.y, sp.quantization_error), 0);
		}
	}
	out_hit[probe.buffer_coord] = encode_probe_ray_distance(min(distance, sp.max_trace_distance), hit, moving, coverage.valid);
}
