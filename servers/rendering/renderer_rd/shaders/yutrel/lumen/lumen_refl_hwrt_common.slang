__exported import lumen_refl_common;
__exported import lumen_radiance_cache_common;
__exported import lumen_surface_cache;
__exported import rt_scene;
import ibl_common;

[[vk::binding(8)]] public StructuredBuffer<uint> compact_data;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] public RWTexture2D<float4> ray_buffer;
[[vk::binding(10)]] [[vk::image_format("r16ui")]] public RWTexture2D<uint> ray_trace_distance;
[[vk::binding(11)]] public RWTexture2D<float4> out_trace_radiance;
[[vk::binding(12)]] [[vk::image_format("r32f")]] public RWTexture2D<float> out_trace_hit;
[[vk::binding(26)]] public TextureCube<float4> prefilter_cubemap;
[[vk::binding(27)]] public SamplerState sky_sampler;
[[vk::binding(28)]] public StructuredBuffer<float4> sky_sh;
[[vk::binding(30)]] public ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(31)]] public Texture3D<uint> rc_indirection;
[[vk::binding(32)]] public StructuredBuffer<float4> rc_offsets;
[[vk::binding(33)]] public Texture2D<float3> rc_radiance;
[[vk::binding(34)]] [[vk::image_format("r16ui")]] public Texture2D<uint> rc_depth;
[[vk::binding(35)]] public SamplerState linear_clamp;

[[vk::binding(40)]] public ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(41)]] public StructuredBuffer<LumenMeshCardsData> meshes;
[[vk::binding(42)]] public StructuredBuffer<LumenCardData> cards;
[[vk::binding(43)]] public StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(44)]] public StructuredBuffer<uint2> page_table;
[[vk::binding(45)]] public StructuredBuffer<uint> instance_mapping;
[[vk::binding(46)]] public Texture2D<float> cache_depth;
[[vk::binding(48)]] public SamplerState cache_sampler;
[[vk::binding(49)]] public RWStructuredBuffer<uint> feedback_allocator;
[[vk::binding(50)]] public RWStructuredBuffer<uint2> feedback_data;
[[vk::binding(51)]] public RWStructuredBuffer<uint> last_used;
[[vk::binding(52)]] public RWStructuredBuffer<uint> last_used_hi_res;
[[vk::push_constant]] public ConstantBuffer<LumenFeedbackParams> feedback_params;

public float3 sample_card_lighting(Texture2D<float3> atlas, uint instance, float3 world, float3 normal, uint2 tile, float radius, bool hi_res)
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
	float3 lighting = 0;
	while (next_card_sample(lookup, mesh, world, mesh_pos, axis_weights, bias, hi_res, mask, card, sample, w, weight))
	{
		lighting += weight * gather_lighting(atlas, cache_sampler, sample.atlas_uv, w);
		hit.weight_sum += weight;
		if (weight > best)
		{
			best = weight;
			hit.winning_card = sample;
		}
	}
	if (hit.weight_sum <= 0)
		return 0;
	if (rf.write_feedback != 0)
		write_surface_cache_feedback(feedback_params, tile, hit, cards[hit.winning_card.card_index], radius, hi_res,
			feedback_allocator, feedback_data, last_used, last_used_hi_res);
	return lighting / hit.weight_sum;
}

public bool accept_refl_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 direction, float t, float min_two_sided_t)
{
	if (!accept_candidate(instance, geometry, primitive, bary, direction, false, true))
		return false;
	if (t >= 0.05)
		return true;
	RTInstance inst = rt_scene.instances[instance];
	RTSurface surface = rt_scene.surfaces[inst.first_surface + geometry];
	uint flags = rt_scene.materials[surface.material_id].flags;
	if ((flags & DOUBLE_SIDED) != 0)
		return t >= min_two_sided_t;
	Triangle tri = load_triangle(surface, primitive, bary);
	float area;
	bool front = dot(tri.face_normal(inst, area), direction) < 0;
	return front != ((flags & CULL_FRONT) != 0);
}

public RayDesc primary_reflection_ray(uint2 px, out float3 world, out float solid_angle, out float dist, out bool use_rc)
{
	world = world_at(px);
	float3 normal = normal_at(px);
	float4 ray_sample = ray_buffer[px];
	solid_angle = ray_sample.w;
	dist = unpack_ray_trace_distance(ray_trace_distance[px], use_rc);
	float tmin = max(out_trace_hit[px], 0.002);
	float tmax = max(dist, 0.002);
	if (tmin < tmax)
		tmin = max(tmin - 0.08, 0.002);
	RayDesc ray = { world + 0.002 * normal, tmin, normalize(ray_sample.xyz), tmax };
	return ray;
}

public struct ReflectionHit
{
	public uint instance;
	public float t;
	public float3 geom_normal;
	public bool visible;
	public SurfaceData surface;
};

public bool trace_reflection_ray(RayDesc ray, float min_two_sided_t, bool shade_material, float2 ray_cone, out ReflectionHit hit)
{
	hit = {};
	if (ray.TMin >= ray.TMax)
		return false;
	RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
	query.TraceRayInline(rt_scene.tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
	while (query.Proceed())
	{
		if (accept_refl_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
				query.CandidateTriangleBarycentrics(), ray.Direction, query.CandidateTriangleRayT(), min_two_sided_t))
			query.CommitNonOpaqueTriangleHit();
	}
	if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
		return false;
	hit.t = query.CommittedRayT();
	hit.instance = query.CommittedInstanceID();
	RTInstance inst = rt_scene.instances[hit.instance];
	RTSurface surface = rt_scene.surfaces[inst.first_surface + query.CommittedGeometryIndex()];
	Triangle tri = load_triangle(surface, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics());
	MaterialData mat = rt_scene.materials[surface.material_id];
	float area;
	float3 face = tri.face_normal(inst, area);
	float3 n = (mat.flags & CULL_FRONT) != 0 ? -face : face;
	bool front = dot(n, ray.Direction) < 0;
	hit.geom_normal = front ? n : -n;
	hit.visible = front || (mat.flags & DOUBLE_SIDED) != 0;
	if (shade_material && hit.visible)
		hit.surface = evaluate_rt_surface(inst, surface, tri, mat, face, area, ray.Direction, hit.t, ray_cone, dot(face, ray.Direction) < 0, false);
	return true;
}

public float3 skylight_leaking_for_reflections(float3 hit_normal)
{
	if (rf.has_sky_sh == 0 || rf.sky_light_leaking <= 0.0 || rf.sky_params.x <= 0.0)
		return 0;
	float3 rotated = inverse_sky_rotation(hit_normal, rf.sky_params.y, rf.sky_params.z);
	return evaluate_sh3(sky_sh, rotated) * (rf.sky_params.x * rf.sky_light_leaking * REFLECTION_SKYLIGHT_LEAKING_AVERAGE_ALBEDO);
}

public float3 reflection_miss(float3 world, float3 dir, uint2 px, bool use_rc, inout float dist)
{
	if (use_rc && rf.rc_enabled != 0)
	{
		float dither = rand3d_pcg16(uint3(px, rf.state_frame_index)).z / 65536.0;
		RadianceCacheCoverage coverage = get_radiance_cache_coverage(rc, world, dither);
		if (coverage.valid)
		{
			RadianceCacheTextures textures = { rc_radiance, rc_depth, linear_clamp };
			RadianceCacheInterpolation cache = { rc_indirection, rc_offsets, textures };
			RadianceCacheSample sample = sample_radiance_cache_interpolated(rc, coverage, world, dir, cache);
			dist = min(sample.trace_hit_distance, rf.max_trace_distance);
			// Radiance Cache probes omit skylight leaking, and a cache hit has no geometry normal.
			return sample.radiance + skylight_leaking_for_reflections(float3(0.0));
		}
	}
	dir = inverse_sky_rotation(dir, rf.sky_params.y, rf.sky_params.z);
	return prefilter_cubemap.SampleLevel(sky_sampler, dir, 0).rgb * rf.sky_params.x;
}
