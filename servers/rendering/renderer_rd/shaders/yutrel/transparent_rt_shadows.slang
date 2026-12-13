import common;
import local_lights;
import rt_scene_core;
import surface;
import transparent_csm;
import transparent_lighting;

[[vk::binding(0, 2)]] ParameterBlock<RTScene> rt_scene;

struct TransparentShadowRayTracer : IShadowRayTracer
{
	static bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max)
	{
		return rt_scene.trace_shadow_ray(origin, dir, t_min, t_max);
	}
};

public struct RayTracedShadows : ITransparentShadows
{
	LocalLightShadowRay<TransparentShadowRayTracer> ray;
	CascadeShadows cascades;

	public float local_visibility(LocalLightData light, float3 L, float dist)
	{
		// A one-sample rect shadow has no valid visibility estimate below the horizon.
		if ((light.flags & IS_RECT) != 0u && dot(ray.normal, L) <= 0.0)
			return 1.0;
		return ray.local_visibility(light, L, dist);
	}

	public float local_visibility_two_sided(LocalLightData light, float3 L, float dist, float3 world)
	{
		return ray.local_visibility_two_sided(light, L, dist, world);
	}

	public float visibility(TransparentDirectionalLight light, float3 world, float3 normal, bool two_sided = false)
	{
		if (light.shadow_index != 0xffffffffu)
			return cascades.visibility(light, world, normal, two_sided);
		if (light.shadow_opacity <= 0)
			return 1;
		// A single ray to the sun's center gives a stable shadow on forward-blended surfaces.
		float ndl = dot(ray.normal, light.direction);
		if (!two_sided && ndl <= 0)
			return 1 - light.shadow_opacity;
		float3 ray_origin = (two_sided && ndl < 0) ? (2.0 * world - ray.origin) : ray.origin;
		if (TransparentShadowRayTracer::trace_shadow(ray_origin, light.direction, ray.t_min, 1e20))
			return 1 - light.shadow_opacity;
		return 1;
	}
};

public RayTracedShadows make_transparent_rt_shadows(VertexOutput input, float3 world)
{
	// Evaluate primitive derivatives before alpha discard or any material-dependent branch.
	float3 dx = normalize_or(ddx(world), 0);
	float3 dy = normalize_or(ddy(world), 0);
	float3 Ng = normalize_or(cross(dx, dy), normalize_or(input.normal, float3(0, 0, 1)));
	float3 to_camera = frame.camera_position.xyz - world;
	if (dot(Ng, frame.camera_forward.w != 0 ? frame.camera_forward.xyz : to_camera) < 0)
		Ng = -Ng;
	RayTracedShadows shadows;
	shadows.ray = { offset_ray_origin(world, Ng), Ng, max(0.002, length(to_camera) * 0.0005) };
	shadows.cascades = { dot(to_camera, frame.camera_forward.xyz), floor(input.position.xy) };
	return shadows;
}
