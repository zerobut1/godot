import common;
import local_light;
import local_light_ray;
import local_lights;
import opaque_lighting;
import rtao_common;

struct PrimaryRTLocalLightShadows : ILocalLightShadows
{
	float3 world, Ng, N;
	float cam_dist;

	float local_visibility(LocalLightData light, float3 L, float dist)
	{
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0)
			return 1;
		float NoL = dot(N, L);
		if (NoL <= -0.35)
			return 1 - light.shadow_opacity;
		float t_min = max(0.002, cam_dist * 0.0005);
		float avoid_dist = clamp(cam_dist * 0.01, 0.015, 0.04);
		float grazing = 1.0 - saturate(NoL);
		float normal_bias = lerp(max(0.0005, cam_dist * 0.0001), max(0.004, cam_dist * 0.001), grazing * grazing * grazing);
		if (NoL < 0.0)
		{
			float wrap_t = saturate(-NoL / 0.35);
			float scale = max(1.0, cam_dist * 0.4);
			normal_bias += 0.012 * scale * wrap_t;
			t_min += 0.016 * scale * wrap_t;
		}
		float3 origin = offset_ray_origin(world + N * normal_bias, N);
		if (trace_shadow_ray(origin, L, t_min, max(t_min, dist - 0.01), avoid_dist))
			return 1 - light.shadow_opacity;
		return 1;
	}

	float local_visibility_two_sided(LocalLightData light, float3 L, float dist, float3 surface_world)
	{
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0)
			return 1;
		float t_min = max(0.002, cam_dist * 0.0005);
		float3 ray_origin = dot(Ng, L) < 0 ? offset_ray_origin(surface_world, -Ng) : offset_ray_origin(surface_world, Ng);
		if (trace_shadow_ray(ray_origin, L, t_min, max(t_min, dist - 0.01), clamp(cam_dist * 0.01, 0.015, 0.04)))
			return 1 - light.shadow_opacity;
		return 1;
	}
};

struct RTLocalLightShadowFactory : ILocalLightShadowFactory
{
	typealias Shadows = PrimaryRTLocalLightShadows;

	static Shadows make(int2 pixel, float depth, float3 world, float3 N, bool has_shadowed)
	{
		if (!has_shadowed)
			return { world, N, N, 1.0 };
		float3 Ng = geometric_normal(scene_depth, frame, pixel, int2(round(1 / frame.inv_viewport_size)), depth, world, N);
		float cam_dist = length(frame.camera_position.xyz - world);
		return { world, Ng, N, cam_dist };
	}
};

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("vertex")]
float4 vertex_main_tile(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID) : SV_Position
{
	return tile_quad_position(vertex_id, instance_id);
}

[shader("fragment")]
SingleLightingTargets fragment_main_standard(float4 position : SV_Position)
{
	return evaluate_local_light_standard<RTLocalLightShadowFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_standard_sss(float4 position : SV_Position)
{
	return { evaluate_local_light_standard<RTLocalLightShadowFactory>(position).scene_color, float4(0.0) };
}

[shader("fragment")]
SingleLightingTargets fragment_main_complex(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SingleLightingOutput, RTLocalLightShadowFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_complex_sss(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SplitSSSLightingOutput, RTLocalLightShadowFactory>(position);
}
