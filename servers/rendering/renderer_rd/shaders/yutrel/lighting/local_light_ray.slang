import local_lights;
__exported import rt_scene;

public struct RTSceneShadowRayTracer : IShadowRayTracer
{
	public static bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max)
	{
		return trace_shadow_ray(origin, dir, t_min, t_max);
	}
};

public typealias LocalLightRay = LocalLightShadowRay<RTSceneShadowRayTracer>;
