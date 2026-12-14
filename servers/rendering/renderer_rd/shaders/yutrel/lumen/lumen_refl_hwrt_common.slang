__exported import lumen_refl_common;
__exported import lumen_radiance_cache_common;
__exported import lumen_world_cache_hwrt;
import ibl_common;

[[vk::binding(8)]] public StructuredBuffer<uint> compact_data;
[[vk::binding(9)]] [[vk::image_format("rgba16f")]] public RWTexture2D<float4> ray_buffer;
[[vk::binding(10)]] [[vk::image_format("r16ui")]] public RWTexture2D<uint> ray_trace_distance;
[[vk::binding(11)]] public RWTexture2D<float4> out_trace_radiance;
[[vk::binding(12)]] [[vk::image_format("r32f")]] public RWTexture2D<float> out_trace_hit;
[[vk::binding(26)]] public TextureCube<float4> source_cubemap;
[[vk::binding(27)]] public SamplerState sky_sampler;
[[vk::binding(28)]] public StructuredBuffer<float4> sky_sh;
[[vk::binding(0, 3)]] public ParameterBlock<LumenRadianceCacheRead> rc_read;
[[vk::binding(48)]] public Texture2D<float4> blue_noise;

public RayDesc primary_reflection_ray(uint2 px, out float3 world, out float solid_angle, out float dist, out bool use_rc)
{
	world = world_at(px);
	float3 normal = reflection_lobe_at(px).normal;
	float4 ray_sample = ray_buffer[px];
	solid_angle = ray_sample.w;
	dist = unpack_ray_trace_distance(ray_trace_distance[px], use_rc);
	float tmin = max(out_trace_hit[px], 0.002);
	float tmax = max(dist, 0.002);
	if (tmin < tmax)
		tmin = max(tmin - 0.08, 0.002);
	float3 direction = normalize(ray_sample.xyz);
	RayDesc ray = { world + 0.002 * normal * saturate(dot(normal, direction)), tmin, direction, tmax };
	return ray;
}

public struct ReflectionHit
{
	public uint instance;
	public float t;
	public float3 geom_normal;
	public bool visible;
	public bool is_dynamic;
	public SurfaceData surface;
};

public bool trace_reflection_ray(RayDesc ray, float min_two_sided_t, bool shade_material, float2 ray_cone, out ReflectionHit hit)
{
	hit = {};
	if (ray.TMin >= ray.TMax)
		return false;
	uint ray_flags = ray.TMin < max(0.05, min_two_sided_t) ? RAY_FLAG_FORCE_NON_OPAQUE : RAY_FLAG_NONE;
	RayQuery<RAY_FLAG_NONE> query;
	query.TraceRayInline(rt_scene.tlas, ray_flags, MASK_SURFACE, ray);
	while (query.Proceed())
	{
		if (accept_lumen_candidate(query.CandidateInstanceID(), query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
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
	hit.is_dynamic = (surface.flags & 2u) != 0u;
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

public float3 reflection_miss(float3 world, float3 dir, uint2 px, bool use_rc, out bool is_finite_hit)
{
	is_finite_hit = false;
	if (use_rc && rf.rc_enabled != 0)
	{
		float dither = reflection_rc_dither(px);
		RadianceCacheCoverage coverage = rc_read.coverage_checked(world, dither);
		if (coverage.valid)
		{
			RadianceCacheSample sample = rc_read.sample_interpolated(coverage, world, dir);
			// Keep the ray's traced distance (do not replace with probe-origin hit depth)
			// and do not add skylight_leaking on Radiance Cache fallback (UE6 724e71cf8a95).
			if (sample.trace_hit_distance < 600.0)
				is_finite_hit = true;
			return sample.radiance;
		}
	}
	dir = inverse_sky_rotation(dir, rf.sky_params.y, rf.sky_params.z);
	return source_cubemap.SampleLevel(sky_sampler, dir, 0).rgb * rf.sky_params.x;
}
