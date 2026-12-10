import brdf;
import common;
import gbuffer;
import local_lights;
import rt_scene;
import rtao_common;
import shading_models;

struct SubsurfaceProfileGPU
{
	float3 mean_free_path_color;
	float mean_free_path_distance;
	float3 scatter_tint;
	float world_unit_scale;
	float3 transmission_tint;
	float transmission_strength;
};

struct DirectionalLightRecord
{
	float4 direction;
	float3 radiance;
	uint has_shadow;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] Texture2D<float4> gbuffer_d;
[[vk::binding(5, 0)]] Texture2D<float> scene_depth;
[[vk::binding(6, 0)]] StructuredBuffer<uint2> tile_list;
[[vk::binding(7, 0)]] StructuredBuffer<SubsurfaceProfileGPU> profiles;
[[vk::binding(8, 0)]] StructuredBuffer<DirectionalLightRecord> directional_lights;
[[vk::binding(9, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> sss_diffuse;
[[vk::binding(0, 2)]] ParameterBlock<ClusteredLocalLights> clustered_lights;

struct TransmissionParams
{
	int2 origin;
	int2 size;
	uint directional_count;
};
[[vk::push_constant]] ConstantBuffer<TransmissionParams> params;

// UE 5.8.4 BurleyNormalizedSSSCommon.ush:GetPerpendicularScalingFactor3D.
float3 burley_perpendicular_scale(float3 albedo)
{
	float3 v = abs(albedo - 0.8);
	return max(1.85 - albedo + 7.0 * v * v * v, 0.1);
}

// Henyey-Greenstein forward-scattering phase normalized to unit spherical mean.
float hg_phase_normalized(float cos_theta, float g)
{
	float g2 = g * g;
	float denom = max(1.0 + g2 - 2.0 * g * cos_theta, 1e-4);
	return (1.0 - g2) / (denom * sqrt(denom));
}

bool trace_backlit_thickness(float3 world, float3 Ng, float3 L, float light_dist, bool has_shadow, float shadow_opacity,
		float max_dist, float inward_bias, out float thickness_m, out float outer_vis)
{
	thickness_m = max_dist;
	outer_vis = 0.0;
	float mu = -dot(Ng, L);
	if (mu <= 0.0)
		return false;

	// Offset strictly along L so inside_origin stays on the exact light ray (world + t * L),
	// making thickness_m = ray_offset + hit_t geometrically exact on both flat slabs and curved surfaces.
	float ray_offset = min(inward_bias / max(mu, 0.25), max_dist * 0.5);
	float3 inside_origin = world + L * ray_offset;
	float t_min = 0.0002;
	float trace_max = min(max_dist - ray_offset, max(light_dist - ray_offset - 0.005, t_min));
	if (trace_max <= t_min)
		return false;
	float hit_t;
	if (!trace_shadow_ray_distance(inside_origin, L, t_min, trace_max, hit_t))
		return false;

	thickness_m = hit_t + ray_offset;
	outer_vis = 1.0;
	if (has_shadow && shadow_opacity > 0.0)
	{
		float exit_eps = max(0.0015, thickness_m * 0.02);
		float outer_start = hit_t + exit_eps;
		float outer_t_max = light_dist - (ray_offset + outer_start) - 0.01;
		if (outer_t_max > 0.001 && trace_shadow_ray(inside_origin + L * outer_start, L, 0.0, outer_t_max))
			outer_vis = 1.0 - saturate(shadow_opacity);
	}
	return outer_vis > 0.0;
}

float3 evaluate_burley_transmission(float3 L, float3 N, float3 Ng, float3 refr_v, float thickness_m, float max_dist,
		float3 mfp_m, float3 s_perp, float3 sqrt_albedo, SubsurfaceProfileGPU profile, float opacity)
{
	// Through-tissue extinction is steeper than lateral epidermal diffusion (dermis/cartilage/blood).
	float3 r = (thickness_m * 2.4) / mfp_m;
	float3 burley_profile = 0.25 * (exp(-s_perp * r) + 3.0 * exp(-s_perp * r / 3.0));
	float dist_fade = 1.0 - smoothstep(0.65 * max_dist, max_dist, thickness_m);
	float backlit_weight = smoothstep(0.0, 0.20, -dot(Ng, L)) * saturate(-dot(N, L));
	float phase = (1.0 / (4.0 * PI)) * hg_phase_normalized(dot(-L, refr_v), 0.35);
	return sqrt_albedo * burley_profile * profile.transmission_tint * (profile.transmission_strength * opacity * dist_fade * backlit_weight * phase);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
	uint2 local_px = tile_list[group.x] * 8 + local.xy;
	if (any(local_px >= uint2(params.size)))
		return;
	int2 px = params.origin + int2(local_px);
	int3 coord = int3(px, 0);
	float depth = scene_depth.Load(coord);
	float4 c = gbuffer_c.Load(coord);
	if (depth <= 0.0 || decode_shading_model_id(c.a) != SHADING_SUBSURFACE_PROFILE)
		return;

	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(coord), gbuffer_b.Load(coord), c, gbuffer_d.Load(coord));
	SubsurfaceProfileData sss = unpack_subsurface_profile(surface.custom_data);
	SubsurfaceProfileGPU profile = profiles[min(sss.profile_id, 255u)];
	if (sss.opacity <= 0.001 || profile.transmission_strength <= 0.0)
		return;

	float3 diffuse_albedo = surface.base_color * (1.0 - surface.metallic);
	float3 A = clamp(diffuse_albedo, 0.001, 0.999);
	float3 sqrt_albedo = sqrt(max(diffuse_albedo, 0.0));
	float3 s_perp = burley_perpendicular_scale(A);
	float3 mfp_m = max(profile.mean_free_path_color * profile.mean_free_path_distance * 0.01 * profile.world_unit_scale, 1e-6);
	float max_mfp = max(mfp_m.r, max(mfp_m.g, mfp_m.b));
	if (max_mfp <= 1e-6)
		return;
	float max_dist = clamp(3.2 * max_mfp, 0.015, 0.05);

	float2 pixel_center = float2(px) + 0.5;
	float3 world = reconstruct_world_position(pixel_center, depth, frame);
	int2 full_size = int2(round(1.0 / frame.inv_viewport_size));
	float3 N = surface.normal_ws;
	float3 Ng = geometric_normal(scene_depth, frame, px, full_size, depth, world, N);
	float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, N);
	// Guarantee dot(V, -N_refr) < 0 so HLSL refract() never receives a back-facing normal from normal maps.
	float3 N_refr = dot(N, V) > 0.0 ? N : (dot(Ng, V) > 0.0 ? Ng : V);
	float3 refr_v = refract(V, -N_refr, 1.0 / 1.4);
	if (dot(refr_v, refr_v) < 1e-6)
		refr_v = V;
	else
		refr_v = normalize(refr_v);

	float cam_dist = length(frame.camera_position.xyz - world);
	float inward_bias = clamp(cam_dist * 0.0003, 0.0005, 0.0015);

	float3 transmitted = float3(0.0);

	for (uint i = 0; i < params.directional_count; ++i)
	{
		DirectionalLightRecord light = directional_lights[i];
		float3 L = light.direction.xyz;
		float thickness_m;
		float outer_vis;
		float dir_shadow_opacity = saturate(float(light.has_shadow) / 255.0);
		if (trace_backlit_thickness(world, Ng, L, 1e20, light.has_shadow != 0, dir_shadow_opacity, max_dist, inward_bias, thickness_m, outer_vis))
		{
			transmitted += light.radiance * outer_vis * evaluate_burley_transmission(L, N, Ng, refr_v, thickness_m, max_dist, mfp_m, s_perp, sqrt_albedo, profile, sss.opacity);
		}
	}

	if (clustered_lights.params.light_count > 0)
	{
		float z = -mul(clustered_lights.params.view_matrix, float4(world, 1.0)).z;
		uint2 list = clustered_lights.grid[cluster_index_from_screen(pixel_center, z, clustered_lights.params)];
		uint count = cluster_light_count(list);
		for (uint i = 0; i < count; ++i)
		{
			LocalLightData light = clustered_lights.lights[clustered_lights.indices[list.x + i]];
			float3 L;
			float dist;
			float atten = evaluate_local_light_attenuation(light, world, L, dist);
			if (atten <= 0.0)
				continue;
			float thickness_m;
			float outer_vis;
			bool shadowed = (light.flags & HAS_SHADOW) != 0;
			if (trace_backlit_thickness(world, Ng, L, dist, shadowed, light.shadow_opacity, max_dist, inward_bias, thickness_m, outer_vis))
			{
				transmitted += light.radiance * (atten * outer_vis) * evaluate_burley_transmission(L, N, Ng, refr_v, thickness_m, max_dist, mfp_m, s_perp, sqrt_albedo, profile, sss.opacity);
			}
		}
	}

	if (any(transmitted > 0.0))
	{
		float4 prev = sss_diffuse[px];
		prev.rgb = min(prev.rgb + clamp(sanitize_finite(transmitted), 0.0, 65504.0), 65504.0);
		sss_diffuse[px] = prev;
	}
}
