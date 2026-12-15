import common;
import local_light;
import local_light_ray;
import local_lights;
import opaque_lighting;
import rtao_common;

[[vk::binding(9, 0)]] Texture2D<float4> stbn;

struct PrimaryRTLocalLightShadows : ILocalLightShadows
{
	float3 world, Ng, N;
	float cam_dist;
	int2 pixel;

	float local_visibility(LocalLightData light, float3 L, float dist)
	{
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0)
			return 1;
		// The caller already tested both shading normals. Bias a coat-only hit
		// along the geometric normal instead of a base normal facing away.
		float3 bias_normal = dot(N, L) > 0.0 ? N : Ng;
		float avoid_dist = clamp(cam_dist * 0.01, 0.015, 0.04);
		float3 origin = primary_shadow_origin(world, bias_normal, dot(bias_normal, L), cam_dist, frame);
		float t_max = dist - dot(origin - world, L);
		if (t_max > 0.0 && trace_shadow_ray(origin, L, 0.0, t_max, avoid_dist))
			return 1 - light.shadow_opacity;
		return 1;
	}

	float local_visibility_two_sided(LocalLightData light, float3 L, float dist, float3 surface_world)
	{
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0)
			return 1;
		float3 ray_origin = dot(Ng, L) < 0 ? offset_ray_origin(surface_world, -Ng) : primary_shadow_origin(surface_world, N, dot(N, L), cam_dist, frame);
		float t_max = dist - dot(ray_origin - surface_world, L);
		if (t_max > 0.0 && trace_shadow_ray(ray_origin, L, 0.0, t_max, clamp(cam_dist * 0.01, 0.015, 0.04)))
			return 1 - light.shadow_opacity;
		return 1;
	}
};

struct RTLocalLightShadowFactory : ILocalLightShadowFactory
{
	typealias Shadows = PrimaryRTLocalLightShadows;

	static float rect_visibility(Shadows shadows, LocalLightData light, FRect rect, bool two_sided_receiver)
	{
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0.0)
			return 1.0;
		FSphericalRect sphere = build_spherical_rect(rect);
		int2 p = shadows.pixel & 127;
		p.y += int(frame.frame_index & 63u) << 7;
		float2 xi = (stbn.Load(int3(p, 0)).rg * 255.0 + 0.5) / 256.0;
		float sum = 0;
		uint valid_samples = 0;
		for (uint i = 0; i < 2; ++i)
		{
			FSphericalRectSample ray = sample_spherical_rect(frac(xi + i * 0.5), sphere);
			if (!two_sided_receiver && dot(shadows.Ng, ray.Direction) <= 0.0)
				continue;
			++valid_samples;
			if (two_sided_receiver)
				sum += shadows.local_visibility_two_sided(light, ray.Direction, ray.Distance, shadows.world);
			else
				sum += shadows.local_visibility(light, ray.Direction, ray.Distance);
		}
		return valid_samples > 0 ? sum / float(valid_samples) : 1.0;
	}

	static Shadows make(int2 pixel, float depth, float3 world, float3 N, bool has_shadowed)
	{
		if (!has_shadowed)
			return { world, N, N, 1.0, pixel };
		float3 Ng = geometric_normal(scene_depth, frame, pixel, int2(round(1 / frame.inv_viewport_size)), depth, world, N);
		float cam_dist = length(frame.camera_position.xyz - world);
		return { world, Ng, N, cam_dist, pixel };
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
