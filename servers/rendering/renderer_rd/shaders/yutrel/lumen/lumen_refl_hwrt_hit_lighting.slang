import brdf;
import ibl_common;
import local_lights;
import local_light_ray;
import lumen_refl_hwrt_common;

struct DirectionalLight
{
	float4 direction;
	float3 radiance;
	uint has_shadow;
};
[[vk::binding(13)]] StructuredBuffer<DirectionalLight> directional_lights;
[[vk::binding(14)]] Texture2D<float2> dfg_lut;
[[vk::binding(16, 0)]] StructuredBuffer<LocalLightData> local_lights;

struct ReflectionLightGrid
{
	float3 lower;
	float pad0;
	float3 scale;
	float pad1;
	uint masks[3][32];
};
[[vk::binding(17)]] StructuredBuffer<ReflectionLightGrid> light_grids;
[[vk::binding(18)]] Texture2D<float4> area_light_atlas;

float3 sample_directional_disk(float3 L, float tan_radius, float2 u)
{
	float2 disk = uniform_sample_disk_concentric(u) * tan_radius;
	float3 up = abs(L.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
	float3 right = normalize(cross(up, L));
	float3 bitangent = cross(L, right);
	return normalize(L + right * disk.x + bitangent * disk.y);
}

float3 direct_lighting_at_hit(float3 hit_pos, LocalLightRay shadow, float3 N, float3 V, float NoV,
		float3 diffuse, float3 f0, float roughness_squared, float3 compensation, uint2 px, uint bounce)
{
	float3 radiance = 0;
	for (uint i = 0; i < rf.directional_light_count; ++i)
	{
		DirectionalLight light = directional_lights[i];
		float3 L = light.direction.xyz;
		float NoL = dot(N, L);
		if (NoL <= 0 || dot(shadow.normal, L) <= 0)
			continue;
		float visibility = 1.0;
		if (light.has_shadow != 0)
		{
			float3 shadow_dir = L;
			if (light.direction.w > 0.0)
			{
				float2 sun_u = sample_blue_noise_vec2(blue_noise, px, rf.state_frame_index * 8u + bounce * 2u + i);
				shadow_dir = sample_directional_disk(L, tan(light.direction.w), sun_u);
			}
			bool occluded = dot(shadow.normal, shadow_dir) <= 0.0 ||
					trace_shadow_ray(shadow.origin, shadow_dir, shadow.t_min, rf.max_trace_distance);
			if (occluded)
			{
				visibility = 1.0 - saturate(float(light.has_shadow) / 255.0);
				if (visibility <= 0.0)
					continue;
			}
		}
		float3 H = normalize_or(V + L, N);
		radiance += evaluate_brdf(diffuse, f0, roughness_squared, NoV, NoL, saturate(dot(N, H)), saturate(dot(L, H)), compensation)
				* light.radiance * (NoL * visibility);
	}
	// Conservatively reject 32 lights at a time, even behind the camera.
	// Walk set bits in snapshot order and keep the original exact range test.
	for (uint base = 0; base < rf.local_light_count; base += 32u)
	{
		uint grid = base >> 5u;
		uint3 slab = uint3(clamp((hit_pos - light_grids[grid].lower) * light_grids[grid].scale, 0.0, 31.0));
		uint mask = light_grids[grid].masks[0][slab.x] & light_grids[grid].masks[1][slab.y] & light_grids[grid].masks[2][slab.z];
		while (mask != 0)
		{
			uint i = base + firstbitlow(mask);
			mask &= mask - 1u;
			float3 L;
			float NoL;
			LocalLightData light = local_lights[i];
			float3 incident;
			if ((light.flags & IS_RECT) != 0)
			{
				float2 xi = sample_blue_noise_vec2(blue_noise, px, rf.state_frame_index * 8u + bounce * 2u + i + 1u);
				incident = shadow.incident_rect_light(light, hit_pos, N, area_light_atlas, sky_sampler, L, NoL, xi);
			}
			else
				incident = shadow.incident_light(light, hit_pos, N, L, NoL);
			if (any(incident != 0))
			{
				float3 H = normalize_or(V + L, N);
				radiance += incident * evaluate_brdf(diffuse, f0, roughness_squared, NoV, NoL, saturate(dot(N, H)), saturate(dot(L, H)), compensation);
			}
		}
	}
	return radiance;
}

void trace_hit_lighting<let UseWorldCache : bool>(uint3 group, uint lane)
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
	// Match UE 5.8.4 LumenHardwareRayTracingCommon.ush:997: accumulate path roughness
	// starting at 0 on the already-qualified primary ray so subsequent bounces combine hit roughnesses only.
	float path_roughness = 0.0;
	float3 throughput = 1;
	float3 total_radiance = 0;
	bool first_hit = false;
	for (uint bounce = 0; bounce < rf.max_reflection_bounces; ++bounce)
	{
		ReflectionHit hit;
		if (!trace_reflection_ray(ray, bounce == 0 ? 0.01 : 0.005, true, ray_cone, hit))
		{
			bool miss_finite;
			total_radiance += throughput * reflection_miss(bounce == 0 ? world : ray.Origin, ray.Direction, px, bounce == 0 && use_rc, miss_finite);
			if (bounce == 0)
				first_hit = miss_finite;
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
		float2 dfg = dfg_lut.SampleLevel(rc_read.linear_clamp, float2(NoV, roughness), 0);
		float3 comp = energy_compensation(f0, dfg.y);
		float f90 = standard_f90(f0);
		float3 spec_response = (f0 * dfg.y + (f90 - f0) * dfg.x) * comp;
		float3 diffuse_albedo = surface.base_color * (1.0 - surface.metallic);
		float3 diffuse_weight = saturate(1.0 - spec_response);

		path_roughness = 1.0 - (1.0 - path_roughness) * (1.0 - surface.roughness);
		float next_alpha = 0;
		if (bounce + 1u < rf.max_reflection_bounces)
			next_alpha = lumen_combine_reflections_alpha(path_roughness, rf.max_roughness_to_trace, rcp(rf.inv_roughness_fade_length));

		float3 hit_pos = ray.Origin + hit.t * ray.Direction;
		float3 hit_origin = offset_ray_origin(hit_pos, hit.geom_normal);
		LocalLightRay shadow = { hit_origin, hit.geom_normal, max(0.002, hit.t * 0.0005) };
		float3 hit_radiance = surface.emissive + direct_lighting_at_hit(hit_pos, shadow, N, V, NoV, diffuse_albedo * diffuse_weight, f0, roughness * roughness, comp, px, bounce);
		ray_cone.x += hit.t * ray_cone.y;
		float3 irradiance = 0;
		float diffuse_color_boost;
		if (UseWorldCache)
		{
			// Direct light and emissive are already included above. Use only incoming indirect irradiance.
			irradiance = world_cache.sample_cell(hit_pos, hit.geom_normal).indirect;
			diffuse_color_boost = world_cache.params.diffuse_color_boost;
		}
		else
		{
			diffuse_color_boost = surface_cache.scene.diffuse_color_boost;
			if (hit.is_dynamic)
			{
				// Dynamic skinned/morphed meshes skip static Surface Cache card baking; gather
				// indirect irradiance from Lumen Radiance Cache (with sky SH fallback) so shadowed
				// sides of animated characters in reflections receive accurate ambient/GI.
				float dither = sample_blue_noise_scalar(blue_noise, px, rf.state_frame_index);
				RadianceCacheCoverage cov = rf.rc_enabled != 0 ? rc_read.coverage_checked(hit_origin, dither) : (RadianceCacheCoverage)0;
				if (cov.valid)
				{
					irradiance = rc_read.sample_interpolated(cov, hit_origin, N).radiance * PI;
				}
				else if (rf.has_sky_sh != 0 && rf.sky_params.x > 0.0)
				{
					float3 rotated = inverse_sky_rotation(N, rf.sky_params.y, rf.sky_params.z);
					irradiance = evaluate_sh3(sky_sh, rotated) * (rf.sky_params.x * PI);
				}
			}
			else
			{
				irradiance = sample_probe_lighting<false>(hit.instance, hit_pos, hit.geom_normal, 0.10);
			}
		}
		irradiance *= surface.material_ao;
		float3 rough_spec = spec_response * (1.0 - next_alpha);
		// UE6 fe37688a36e9: combine diffuse and rough specular fallback before applying DiffuseColorBoost.
		float3 combined_albedo = apply_diffuse_color_boost(diffuse_albedo * diffuse_weight + rough_spec, diffuse_color_boost);
		hit_radiance += combined_albedo * (1.0 / PI) * irradiance;
		hit_radiance += skylight_leaking_for_reflections(hit.geom_normal);
		total_radiance += throughput * hit_radiance;

		if (next_alpha <= 0)
			break;
		throughput *= spec_response * next_alpha;
		if (max(throughput.x, max(throughput.y, throughput.z)) < 0.01)
			break;
		float2 bounce_e = sample_blue_noise_vec2(blue_noise, px, rf.state_frame_index * 4u + bounce + 1u);
		float unused_cone;
		float3 next_dir = sample_reflection_direction(N, V, surface.roughness, bounce_e, unused_cone);
		if (dot(next_dir, hit.geom_normal) <= 0)
			break;
		ray_cone.y = clamp(ray_cone.y + surface.roughness * 0.5, 0.001, 0.5);
		ray = { hit_origin, 0.002, next_dir, rf.max_trace_distance };
	}
	out_trace_radiance[px] = float4(clamp_ray_intensity(total_radiance * frame.exposure), 0);
	out_trace_hit[px] = encode_ray_distance(first_hit_dist, first_hit);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_surface_cache(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	trace_hit_lighting<false>(group, lane);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_world_cache(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	trace_hit_lighting<true>(group, lane);
}
