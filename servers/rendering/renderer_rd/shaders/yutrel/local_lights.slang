import brdf;
import common;
import pbr;

public struct StandardLocalLightSurface
{
	public float3 N;
	public float3 V;
	public float NoV;
	public float roughness;
	public float3 diffuse_brdf;
	public float3 f0_comp;
	public float3 f90_minus_f0_comp;
};

public StandardLocalLightSurface prepare_standard_local_light_surface(SurfaceData surface, FrameData frame, float3 world, Texture2D<float2> dfg_lut, SamplerState dfg_sampler)
{
	float3 N = surface.normal_ws;
	float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, N);
	float NoV = max(saturate(dot(N, V)), MIN_N_DOT_V);
	float perceptual_roughness = max(surface.roughness, MIN_PERCEPTUAL_ROUGHNESS);
	float roughness = perceptual_roughness * perceptual_roughness;
	float3 f0 = standard_f0(surface.base_color, surface.metallic, surface.specular);
	float f90 = standard_f90(f0);
	float3 diffuse = surface.base_color * (1.0 - surface.metallic);
	float2 dfg = dfg_lut.SampleLevel(dfg_sampler, float2(NoV, perceptual_roughness), 0.0);
	float3 compensation = energy_compensation(f0, dfg.g);
	float3 response = specular_response(dfg, f0, f90, compensation);
	return {
		N,
		V,
		NoV,
		roughness,
		diffuse * saturate(1.0 - response) * Fd_Lambert(),
		f0 * compensation,
		(f90 - f0) * compensation
	};
}

public struct LocalLightData
{
	public float3 position;
	public float inv_range;
	public float3 radiance;
	public float attenuation;
	public float3 direction;
	public float spot_cos_outer;
	public float spot_attenuation, shadow_opacity, range;
	public uint flags;
};

public static const uint IS_SPOT = 1;
public static const uint HAS_SHADOW = 2;
public static const uint MAX_LIGHTS_PER_CLUSTER = 128;
public static const uint CLUSTER_HAS_SHADOW_BIT = 0x80000000u;
public static const uint CLUSTER_COUNT_MASK = 0x7fffffffu;

public uint cluster_light_count(uint2 list) { return list.y & CLUSTER_COUNT_MASK; }
public bool cluster_has_shadowed_light(uint2 list) { return (list.y & CLUSTER_HAS_SHADOW_BIT) != 0; }

public struct ClusterParams
{
	public row_major float4x4 view_matrix, inv_projection;
	public uint3 grid_size;
	public uint light_count;
	public float z_near, z_far, slice_scale;
	public uint is_ortho;
	public float2 viewport_origin, inv_viewport_size;
};

public float evaluate_local_light_attenuation_from_delta(LocalLightData light, float3 to_light, float dist_sq, out float3 L, out float dist)
{
	float inv_dist = rsqrt(dist_sq);
	dist = dist_sq * inv_dist;
	L = to_light * inv_dist;
	float spot_factor = 1.0;
	if ((light.flags & IS_SPOT) != 0)
	{
		float scos = dot(-L, light.direction);
		if (scos <= light.spot_cos_outer)
			return 0;
		float rim = max(1e-4, (1.0 - scos) / max(1.0 - light.spot_cos_outer, 1e-4));
		spot_factor = saturate(1.0 - pow(rim, light.spot_attenuation));
		if (spot_factor <= 0.0)
			return 0;
	}
	float nd2 = dist_sq * (light.inv_range * light.inv_range);
	float nd = max(1.0 - nd2 * nd2, 0.0);
	return nd * nd * pow(max(dist, 0.0001), -light.attenuation) * spot_factor;
}

public float evaluate_local_light_attenuation(LocalLightData light, float3 world, out float3 L, out float dist)
{
	float3 to_light = light.position - world;
	float dist_sq = dot(to_light, to_light);
	L = 0;
	dist = 0;
	if (dist_sq >= light.range * light.range || dist_sq <= 1e-10)
		return 0;
	return evaluate_local_light_attenuation_from_delta(light, to_light, dist_sq, L, dist);
}

public uint cluster_id(uint3 cell, uint3 size)
{
	return (cell.z * size.y + cell.y) * size.x + cell.x;
}

public uint cluster_index_from_screen(float2 pixel_xy, float linear_z, ClusterParams cp)
{
	float2 uv = saturate((pixel_xy - cp.viewport_origin) * cp.inv_viewport_size);
	float z = cp.is_ortho != 0 ? (linear_z - cp.z_near) * cp.slice_scale :
			log(max(linear_z, cp.z_near) / cp.z_near) * cp.slice_scale;
	return cluster_id(min(uint3(float3(uv * cp.grid_size.xy, max(z, 0.0))), cp.grid_size - 1), cp.grid_size);
}

public interface ILocalLightShadows
{
	float local_visibility(LocalLightData light, float3 L, float dist);
	float local_visibility_two_sided(LocalLightData light, float3 L, float dist, float3 world);
}

public interface IShadowRayTracer
{
	static bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max);
}

public struct LocalLightShadowRay<T : IShadowRayTracer> : ILocalLightShadows
{
	public float3 origin, normal;
	public float t_min;

	public float local_visibility(LocalLightData light, float3 L, float dist)
	{
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0)
			return 1;
		if (dot(normal, L) <= 0 || T::trace_shadow(origin, L, t_min, max(t_min, dist - 0.01)))
			return 1 - light.shadow_opacity;
		return 1;
	}

	public float local_visibility_two_sided(LocalLightData light, float3 L, float dist, float3 world)
	{
		if ((light.flags & HAS_SHADOW) == 0 || light.shadow_opacity <= 0)
			return 1;
		float3 ray_origin = dot(normal, L) < 0 ? (2.0 * world - origin) : origin;
		if (T::trace_shadow(ray_origin, L, t_min, max(t_min, dist - 0.01)))
			return 1 - light.shadow_opacity;
		return 1;
	}
	// Radiance times cosine at a secondary hit, independent of the camera grid.
	public float3 incident_light(LocalLightData light, float3 world, float3 N, out float3 L, out float NoL)
	{
		L = 0;
		NoL = 0;
		float3 to_light = light.position - world;
		float dist_sq = dot(to_light, to_light);
		if (dist_sq >= light.range * light.range || dist_sq <= 1e-10)
			return 0;
		if (dot(N, to_light) <= 0.0)
			return 0;
		float dist;
		float atten = evaluate_local_light_attenuation_from_delta(light, to_light, dist_sq, L, dist);
		if (atten <= 0)
			return 0;
		NoL = saturate(dot(N, L));
		if (NoL <= 0)
			return 0;
		if ((light.flags & HAS_SHADOW) != 0 && light.shadow_opacity > 0)
		{
			float max_rad = max(abs(light.radiance.x), max(abs(light.radiance.y), abs(light.radiance.z)));
			if (max_rad * atten * NoL < 1e-3)
				return 0;
		}
		return light.radiance * (NoL * atten * local_visibility(light, L, dist));
	}
};

public struct UnshadowedLocalLights : ILocalLightShadows
{
	public float local_visibility(LocalLightData light, float3 L, float dist) { return 1; }
	public float local_visibility_two_sided(LocalLightData light, float3 L, float dist, float3 world) { return 1; }
};

public struct ClusteredLocalLights
{
	public StructuredBuffer<LocalLightData> lights;
	public StructuredBuffer<uint2> grid;
	public StructuredBuffer<uint> indices;
	public ConstantBuffer<ClusterParams> params;

	public uint2 cluster_list(float2 pixel, float3 world)
	{
		if (params.light_count == 0)
			return uint2(0, 0);
		float z = -mul(params.view_matrix, float4(world, 1)).z;
		return grid[cluster_index_from_screen(pixel, z, params)];
	}

	public LightingContribution shade_list<S : ILocalLightShadows>(uint2 list, float3 world, ShadingData p, S shadows, bool split_diffuse = false)
	{
		LightingContribution sum = {};
		uint count = cluster_light_count(list);
		bool two_sided_model = p.shading_model_id == SHADING_HAIR
				|| p.shading_model_id == SHADING_EYE
				|| p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE;
		for (uint i = 0; i < count; ++i)
		{
			LocalLightData light = lights[indices[list.x + i]];
			float3 to_light = light.position - world;
			float dist_sq = dot(to_light, to_light);
			if (dist_sq >= light.range * light.range || dist_sq <= 1e-10)
				continue;
			if (!two_sided_model && dot(p.N, to_light) <= 0.0)
				continue;
			float3 L;
			float dist;
			float atten = evaluate_local_light_attenuation_from_delta(light, to_light, dist_sq, L, dist);
			if (atten <= 0)
				continue;
			float NoL = saturate(dot(p.N, L));
			if (p.shading_model_id == SHADING_EYE)
			{
				if (NoL > 0 || (p.iris_mask > 0 && dot(p.iris_normal, L) > 0))
				{
					float vis = atten * shadows.local_visibility_two_sided(light, L, dist, world);
					LightingContribution value = evaluate_eye_direct(p, L, light.radiance, vis, split_diffuse);
					sum.scene_color += value.scene_color;
					sum.sss_diffuse += value.sss_diffuse;
				}
			}
			else if (p.shading_model_id == SHADING_HAIR)
			{
				float shadow_vis = shadows.local_visibility_two_sided(light, L, dist, world);
				LightingContribution value = evaluate_hair_direct(p, L, light.radiance * atten, shadow_vis);
				sum.scene_color += value.scene_color;
			}
			else if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
			{
				float shadow_vis = shadows.local_visibility_two_sided(light, L, dist, world);
				LightingContribution value = evaluate_two_sided_foliage_direct(p, L, light.radiance * atten, shadow_vis);
				sum.scene_color += value.scene_color;
			}
			else if (NoL > 0)
			{
				if ((light.flags & HAS_SHADOW) != 0 && light.shadow_opacity > 0)
				{
					float max_rad = max(abs(light.radiance.x), max(abs(light.radiance.y), abs(light.radiance.z)));
					if (max_rad * atten * NoL < 5e-4)
						continue;
				}
				float attenuation = NoL * atten * shadows.local_visibility(light, L, dist);
				LightingContribution value = direct_light_contribution(p, L, NoL, light.radiance, attenuation, split_diffuse);
				sum.scene_color += value.scene_color;
				sum.sss_diffuse += value.sss_diffuse;
			}
		}
		return sum;
	}

	public float3 shade_list_standard<S : ILocalLightShadows>(uint2 list, float3 world, StandardLocalLightSurface s, S shadows)
	{
		float3 sum = 0;
		uint count = cluster_light_count(list);
		for (uint i = 0; i < count; ++i)
		{
			LocalLightData light = lights[indices[list.x + i]];
			float3 to_light = light.position - world;
			float dist_sq = dot(to_light, to_light);
			if (dist_sq >= light.range * light.range || dist_sq <= 1e-10)
				continue;
			if (dot(s.N, to_light) <= 0.0)
				continue;
			float3 L;
			float dist;
			float atten = evaluate_local_light_attenuation_from_delta(light, to_light, dist_sq, L, dist);
			if (atten <= 0)
				continue;
			float NoL = saturate(dot(s.N, L));
			if (NoL <= 0)
				continue;
			if ((light.flags & HAS_SHADOW) != 0 && light.shadow_opacity > 0)
			{
				float max_rad = max(abs(light.radiance.x), max(abs(light.radiance.y), abs(light.radiance.z)));
				if (max_rad * atten * NoL < 5e-4)
					continue;
			}
			float attenuation = NoL * atten * shadows.local_visibility(light, L, dist);
			float3 H = normalize_or(s.V + L, s.N);
			float NoH = saturate(dot(s.N, H));
			float LoH = saturate(dot(L, H));
			float dv = D_GGX(s.roughness, NoH) * V_SmithGGXCorrelated(s.roughness, s.NoV, NoL);
			float3 spec = dv * (s.f0_comp + s.f90_minus_f0_comp * pow5(1.0 - LoH));
			sum += (s.diffuse_brdf + spec) * (light.radiance * attenuation);
		}
		return sum;
	}

	public LightingContribution shade<S : ILocalLightShadows>(float2 pixel, float3 world, ShadingData p, S shadows, bool split_diffuse = false)
	{
		uint2 list = cluster_list(pixel, world);
		if (cluster_light_count(list) == 0)
			return {};
		return shade_list(list, world, p, shadows, split_diffuse);
	}
};
