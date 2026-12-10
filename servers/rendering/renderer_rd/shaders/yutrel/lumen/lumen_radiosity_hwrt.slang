import lumen_radiosity_common;
import common;
import rt_scene;
import ibl_common;

[[vk::binding(17)]] TextureCube<float4> sky_cube;
[[vk::binding(18)]] SamplerState sky_sampler;
[[vk::binding(19)]] RWTexture2D<float4> trace_radiance_atlas;
[[vk::binding(48)]] Texture2D<float4> blue_noise;
[[vk::binding(0, 2)]] ParameterBlock<LumenSurfaceLookup> surface_cache;

struct TraceParams { YutrelSkyParams sky; float max_trace_distance; float max_ray_intensity; };
[[vk::push_constant]] ConstantBuffer<TraceParams> params;

float3 trace_radiosity(RadiosityTexel texel, float3 direction)
{
	RayDesc ray = { texel.position + texel.normal * 0.001, 0.001, direction, params.max_trace_distance };
	RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
	query.TraceRayInline(rt_scene.tlas, RAY_FLAG_NONE, MASK_SURFACE, ray);
	bool sample_hit = false;
	float3 hit_normal = 0;
	while (query.Proceed())
	{
		uint instance_id = query.CandidateInstanceID();
		uint geometry = query.CandidateGeometryIndex();
		uint primitive = query.CandidatePrimitiveIndex();
		float2 bary = query.CandidateTriangleBarycentrics();
		// Keep distant single-sided backs as black occluders. Apply the RT scene's
		// visibility and alpha filters before the radiosity any-hit distance test.
		if (!accept_candidate(instance_id, geometry, primitive, bary, direction, false, true))
			continue;
		RTInstance instance = rt_scene.instances[instance_id];
		RTSurface surface = rt_scene.surfaces[instance.first_surface + geometry];
		uint flags = rt_scene.materials[surface.material_id].flags;
		Triangle tri = load_triangle(surface, primitive, bary);
		float area;
		float3 face = tri.face_normal(instance, area);
		bool two_sided = (flags & DOUBLE_SIDED) != 0;
		if ((flags & CULL_FRONT) != 0)
			face = -face;
		bool front = dot(face, direction) < 0;
		float t = query.CandidateTriangleRayT();
		if ((two_sided && t < 0.01) || (!two_sided && !front && t < 0.05))
			continue;

		query.CommitNonOpaqueTriangleHit();
		sample_hit = (front || two_sided) && t >= 0.10;
		hit_normal = front ? face : -face;
	}
	if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
	{
		float sky_mip = lumen_sky_prefilter_mip(float(RADIOSITY_HEMISPHERE_RESOLUTION));
		return sky_cube.SampleLevel(sky_sampler, inverse_sky_rotation(direction, params.sky.sin_rot, params.sky.cos_rot), sky_mip).rgb * params.sky.intensity;
	}
	if (!sample_hit)
		return 0;

	float3 position = ray.Origin + query.CommittedRayT() * direction;
	LumenSurfaceCacheHit hit = surface_cache.sample_lighting(query.CommittedInstanceID(), position, hit_normal);
	return hit.valid ? hit.final_lighting : float3(0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void LumenRadiosityHardwareRayTracingCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint trace = linear_group(group) * 64 + lane;
	uint probe = trace / TRACES_PER_PROBE;
	if (probe >= work_count[0])
		return;
	LumenCardPageData page;
	RadiosityTexel texel = load_probe(work_items[probe], page);
	uint2 coord = trace_texel_coord(trace);
	float3 radiance = 0;
	if (texel.valid)
	{
		radiance = trace_radiosity(texel, radiosity_ray(texel, coord, blue_noise).xyz);
		float peak = max(radiance.x, max(radiance.y, radiance.z));
		if (peak > params.max_ray_intensity)
			radiance *= params.max_ray_intensity / peak;
	}
	uint2 pixel = (texel.pixel >> PROBE_SHIFT) * RADIOSITY_HEMISPHERE_RESOLUTION + coord;
	trace_radiance_atlas[pixel] = float4(sanitize_finite(radiance * SURFACE_CACHE_EXPOSURE), 0);
}
