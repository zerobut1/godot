import common;
__exported import rt_scene_core;

[[vk::binding(0, 1)]] public ParameterBlock<RTScene> rt_scene;

// UE ApplyCameraRelativeDepthBias, in meters. Use a biased origin with TMin=0
// so direct lighting still sees thin blockers in contact with the receiver.
public float3 primary_shadow_origin(float3 world, float3 N, float NoL, float cam_dist, FrameData frame)
{
	float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, N);
	float bias = max(0.001, cam_dist * 1e-4);
	return world + V * bias + N * lerp(bias, 0.0001, saturate(NoL));
}

public Triangle load_triangle(RTSurface s, uint primitive, float2 bary)
{
	return rt_scene.load_triangle(s, primitive, bary);
}

public bool accept_candidate(uint instance, uint geometry, uint primitive, float2 bary, float3 dir, bool shadow, bool include_backfaces = false, bool include_transparent = false)
{
	return rt_scene.accept_candidate(instance, geometry, primitive, bary, dir, shadow, include_backfaces, include_transparent);
}

public bool trace_shadow_ray(float3 origin, float3 dir, float t_min, float t_max, float avoid_self_dist = 0.0)
{
	return rt_scene.trace_shadow_ray(origin, dir, t_min, t_max, avoid_self_dist);
}

public bool trace_card_shadow_ray(float3 origin, float3 dir, float t_min, float t_max)
{
	return rt_scene.trace_card_shadow_ray(origin, dir, t_min, t_max);
}

public bool trace_shadow_ray_distance(float3 origin, float3 dir, float t_min, float t_max, out float hit_t, float avoid_self_dist = 0.0)
{
	return rt_scene.trace_shadow_ray_distance(origin, dir, t_min, t_max, hit_t, avoid_self_dist);
}

public SurfaceData evaluate_rt_surface(RTInstance inst, RTSurface s, Triangle tri, MaterialData mat, float3 face, float double_area,
		float3 dir, float hit_t, float2 ray_cone, bool front_face, bool skip_normal_map)
{
	return rt_scene.evaluate_rt_surface(inst, s, tri, mat, face, double_area,
			dir, hit_t, ray_cone, front_face, skip_normal_map);
}

public bool trace_surface(float3 origin, float3 dir, float t_min, float t_max, out RTHit hit, bool include_backfaces = false, bool distance_only = false,
		float2 ray_cone = float2(0), bool skip_normal_map = false, bool include_transparent = false)
{
	return rt_scene.trace_surface(origin, dir, t_min, t_max, hit, include_backfaces, distance_only,
			ray_cone, skip_normal_map, include_transparent);
}
