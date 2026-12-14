// Each HWRT entry specializes the cache at compile time. Set 2 contains exactly
// one lookup block. Other passes never bind the inactive backend.
import common;
__exported import lumen_surface_cache;
__exported import lumen_world_cache;
__exported import rt_scene;

[[vk::binding(0, 2)]] public ParameterBlock<LumenSurfaceLookup> surface_cache;
[[vk::binding(0, 2)]] public ParameterBlock<LumenWorldCacheRead> world_cache;

// Only reflections jitter the lookup. Diffuse probes sample the cell itself.
public float3 sample_probe_lighting<let UseWorldCache : bool>(uint instance, float3 world, float3 normal, float bias)
{
	if (UseWorldCache)
		return world_cache.sample_cell(world, normal).lighting;
	LumenSurfaceCacheHit hit = surface_cache.sample_lighting(instance, world, normal, bias);
	return hit.valid ? hit.final_lighting : float3(0);
}

// UE SkipTwoSidedHitDistance / SkipBackFaceHitDistance on short reflection and screen-probe rays.
public bool accept_lumen_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 direction, float t, float min_two_sided_t)
{
	if (!accept_candidate(instance, geometry, primitive, bary, direction, false, true))
		return false;
	if (t >= max(0.05, min_two_sided_t))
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
