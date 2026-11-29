import brdf;
import local_lights;
import local_light_ray;
#include "lumen_refl_hwrt_common.slang"

struct DirectionalLight
{
	float4 direction;
	float3 radiance;
	uint has_shadow;
};
[[vk::binding(13)]] StructuredBuffer<DirectionalLight> directional_lights;
[[vk::binding(14)]] Texture2D<float2> dfg_lut;
[[vk::binding(16, 0)]] StructuredBuffer<LocalLightData> local_lights;
[[vk::binding(47)]] Texture2D<float3> indirect_lighting;

float3 direct_lighting_at_hit(float3 hit_pos, LocalLightRay shadow, float3 N, float3 V, float NoV,
		float3 diffuse, float3 f0, float roughness_squared, float3 compensation)
{
	float3 radiance = 0;
	for (uint i = 0; i < rf.directional_light_count; ++i)
	{
		DirectionalLight light = directional_lights[i];
		float3 L = light.direction.xyz;
		float NoL = dot(N, L);
		if (NoL <= 0 || dot(shadow.normal, L) <= 0)
			continue;
		if (light.has_shadow != 0 && trace_shadow_ray(shadow.origin, L, shadow.t_min, rf.max_trace_distance))
			continue;
		float3 H = normalize_or(V + L, N);
		radiance += evaluate_brdf(diffuse, f0, roughness_squared, NoV, NoL, saturate(dot(N, H)), saturate(dot(L, H)), compensation)
				* light.radiance * NoL;
	}
	for (uint i = 0; i < rf.local_light_count; ++i)
	{
		float3 L;
		float NoL;
		float3 incident = shadow.incident_light(local_lights[i], hit_pos, N, L, NoL);
		if (any(incident != 0))
		{
			float3 H = normalize_or(V + L, N);
			radiance += incident * evaluate_brdf(diffuse, f0, roughness_squared, NoV, NoL, saturate(dot(N, H)), saturate(dot(L, H)), compensation);
		}
	}
	return radiance;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_hit_lighting(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint index = linear_group(group) * 64u + lane;
	if (index >= compact_count[0])
		return;
	uint2 px = unpack_coord(compact_data[index]);
	float3 world;
	float solid_angle, first_hit_dist;
	bool use_rc;
	RayDesc ray = primary_reflection_ray(px, world, solid_angle, first_hit_dist, use_rc);
	float2 ray_cone = float2(0.001, clamp(sqrt(solid_angle / PI), 0.001, 0.5));
	float path_roughness = gbuffer_c[px + rf.viewport_origin].r;
	float3 throughput = 1;
	float3 total_radiance = 0;
	bool first_hit = false;
	for (uint bounce = 0; bounce < rf.max_reflection_bounces; ++bounce)
	{
		ReflectionHit hit;
		if (!trace_reflection_ray(ray, bounce == 0 ? 0.01 : 0.005, true, ray_cone, hit))
		{
			float miss_dist = first_hit_dist;
			total_radiance += throughput * reflection_miss(bounce == 0 ? world : ray.Origin, ray.Direction, px, bounce == 0 && use_rc, miss_dist);
			if (bounce == 0)
				first_hit_dist = miss_dist;
			break;
		}
		if (bounce == 0)
		{
			first_hit = true;
			first_hit_dist = hit.t;
		}
		if (!hit.visible)
			break;
		SurfaceData surface = hit.surface;
		if (surface.shading_model_id == SHADING_UNLIT)
		{
			total_radiance += throughput * surface.self_illumination();
			break;
		}

		float3 V = -ray.Direction;
		float3 N = dot(surface.normal_ws, V) > MIN_N_DOT_V ? surface.normal_ws : hit.geom_normal;
		float NoV = max(dot(N, V), MIN_N_DOT_V);
		float roughness = max(MIN_PERCEPTUAL_ROUGHNESS, surface.roughness);
		float3 f0 = standard_f0(surface.base_color, surface.metallic, surface.specular);
		float2 dfg = dfg_lut.SampleLevel(linear_clamp, float2(NoV, roughness), 0);
		float3 comp = energy_compensation(f0, dfg.y);
		float3 spec_response = lerp(dfg.xxx, dfg.yyy, f0) * comp;
		float3 diffuse_albedo = surface.base_color * (1.0 - surface.metallic);
		float3 diffuse_weight = saturate(1.0 - spec_response);

		path_roughness = 1.0 - (1.0 - path_roughness) * (1.0 - surface.roughness);
		float next_alpha = 0;
		if (bounce + 1u < rf.max_reflection_bounces)
			next_alpha = lumen_combine_reflections_alpha(path_roughness, rf.max_roughness_to_trace, rcp(rf.inv_roughness_fade_length));

		float3 hit_pos = ray.Origin + hit.t * ray.Direction;
		float3 hit_origin = offset_ray_origin(hit_pos, hit.geom_normal);
		LocalLightRay shadow = { hit_origin, hit.geom_normal, max(0.002, hit.t * 0.0005) };
		float3 hit_radiance = surface.emissive + direct_lighting_at_hit(hit_pos, shadow, N, V, NoV, diffuse_albedo * diffuse_weight, f0, roughness * roughness, comp);
		ray_cone.x += hit.t * ray_cone.y;
		float3 irradiance = sample_card_lighting(indirect_lighting, hit.instance, hit_pos, hit.geom_normal, px, ray_cone.x, false) * surface.material_ao;
		float3 indirect_diffuse = apply_diffuse_color_boost(diffuse_albedo, scene.diffuse_color_boost) * diffuse_weight;
		float3 rough_spec = spec_response * (1.0 - next_alpha);
		hit_radiance += (indirect_diffuse + rough_spec) * (1.0 / PI) * irradiance;
		hit_radiance += skylight_leaking_for_reflections(hit.geom_normal);
		total_radiance += throughput * hit_radiance;

		if (next_alpha <= 0)
			break;
		throughput *= spec_response * next_alpha;
		if (max(throughput.x, max(throughput.y, throughput.z)) < 0.01)
			break;
		uint2 seed = rand3d_pcg16(uint3(px, rf.state_frame_index * 4u + bounce + 1u)).xy;
		float unused_cone;
		float3 next_dir = sample_reflection_direction(N, V, surface.roughness, seed, unused_cone);
		if (dot(next_dir, hit.geom_normal) <= 0)
			break;
		ray_cone.y = clamp(ray_cone.y + surface.roughness * 0.5, 0.001, 0.5);
		ray = { hit_origin, 0.002, next_dir, rf.max_trace_distance };
	}
	out_trace_radiance[px] = float4(clamp_ray_intensity(total_radiance * frame.pre_exposure), 0);
	out_trace_hit[px] = encode_ray_distance(first_hit_dist, first_hit);
}
