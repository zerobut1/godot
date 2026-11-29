import common;
__exported import rt_scene_core;

[[vk::binding(0, 1)]] public RaytracingAccelerationStructure rt_tlas;
[[vk::binding(1, 1)]] public StructuredBuffer<RTVertex> rt_vertices;
[[vk::binding(2, 1)]] public StructuredBuffer<uint> rt_indices;
[[vk::binding(3, 1)]] public StructuredBuffer<RTInstance> rt_instances;
[[vk::binding(4, 1)]] public StructuredBuffer<RTSurface> rt_surfaces;
[[vk::binding(5, 1)]] public StructuredBuffer<MaterialData> rt_materials;
[[vk::binding(6, 1)]] public StructuredBuffer<RTMaterialTextures> rt_material_textures;
[[vk::binding(7, 1)]] public SamplerState rt_sampler;
[[vk::binding(8, 1)]] public Texture2D<float4> rt_textures[2048];

RTScene get_rt_scene()
{
	return { rt_tlas, rt_vertices, rt_indices, rt_instances, rt_surfaces,
			rt_materials, rt_material_textures, rt_sampler, rt_textures };
}

public Triangle load_triangle(RTSurface s, uint primitive, float2 bary)
{
	return get_rt_scene().load_triangle(s, primitive, bary);
}

public bool accept_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 dir, bool shadow, bool include_backfaces = false, bool include_transparent = false)
{
	return get_rt_scene().accept_candidate(instance, geometry, primitive, bary, dir, shadow, include_backfaces, include_transparent);
}

public bool trace_shadow_ray(float3 origin, float3 dir, float t_min, float t_max)
{
	return get_rt_scene().trace_shadow_ray(origin, dir, t_min, t_max);
}

public bool trace_shadow_ray_distance(float3 origin, float3 dir, float t_min, float t_max, out float hit_t)
{
	return get_rt_scene().trace_shadow_ray_distance(origin, dir, t_min, t_max, hit_t);
}

public SurfaceData evaluate_rt_surface(RTInstance inst, RTSurface s, Triangle tri, MaterialData mat, float3 face, float double_area,
		float3 dir, float hit_t, float2 ray_cone, bool front_face, bool skip_normal_map)
{
	return get_rt_scene().evaluate_rt_surface(inst, s, tri, mat, face, double_area,
			dir, hit_t, ray_cone, front_face, skip_normal_map);
}

public bool trace_surface(float3 origin, float3 dir, float t_min, float t_max, out RTHit hit, bool include_backfaces = false, bool distance_only = false,
		float2 ray_cone = float2(0), bool skip_normal_map = false, bool include_transparent = false)
{
	return get_rt_scene().trace_surface(origin, dir, t_min, t_max, hit, include_backfaces, distance_only,
			ray_cone, skip_normal_map, include_transparent);
}
