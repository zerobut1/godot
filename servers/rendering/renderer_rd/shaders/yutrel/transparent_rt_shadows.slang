import common;
import local_lights;
import rt_scene_core;
import surface;
import transparent_csm;
import transparent_lighting;

[[vk::binding(0, 2)]] RaytracingAccelerationStructure rt_tlas;
[[vk::binding(1, 2)]] StructuredBuffer<RTVertex> rt_vertices;
[[vk::binding(2, 2)]] StructuredBuffer<uint> rt_indices;
[[vk::binding(3, 2)]] StructuredBuffer<RTInstance> rt_instances;
[[vk::binding(4, 2)]] StructuredBuffer<RTSurface> rt_surfaces;
[[vk::binding(5, 2)]] StructuredBuffer<MaterialData> rt_materials;
[[vk::binding(6, 2)]] StructuredBuffer<RTMaterialTextures> rt_material_textures;
[[vk::binding(7, 2)]] SamplerState rt_sampler;
[[vk::binding(8, 2)]] Texture2D<float4> rt_textures[2048];

struct TransparentShadowRayTracer : IShadowRayTracer
{
	static bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max)
	{
		RTScene scene = { rt_tlas, rt_vertices, rt_indices, rt_instances, rt_surfaces,
				rt_materials, rt_material_textures, rt_sampler, rt_textures };
		return scene.trace_shadow_ray(origin, dir, t_min, t_max);
	}
};

public struct RayTracedShadows : ITransparentShadows
{
	LocalLightShadowRay<TransparentShadowRayTracer> ray;
	CascadeShadows cascades;

	public float local_visibility(LocalLightData light, float3 L, float dist)
	{
		return ray.local_visibility(light, L, dist);
	}

	public float visibility(TransparentDirectionalLight light, float3 world, float3 normal)
	{
		if (light.shadow_index != 0xffffffffu)
			return cascades.visibility(light, world, normal);
		if (light.shadow_opacity <= 0)
			return 1;
		// A single ray to the sun's center gives a stable shadow on forward-blended surfaces.
		if (dot(ray.normal, light.direction) <= 0 || TransparentShadowRayTracer::trace_shadow(ray.origin, light.direction, ray.t_min, 1e20))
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
