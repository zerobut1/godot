import brdf;
import common;
import gbuffer;
import local_lights;
import rt_scene;
import rtao_common;
import shading_models;
import subsurface_common;

static const float MAX_TRANSMISSION_DISTANCE = 0.05; // UE profile cutoff, 5 cm in meters.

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
[[vk::binding(10, 0)]] Texture2D<float4> area_light_atlas;
[[vk::binding(11, 0)]] SamplerState linear_clamp;
[[vk::binding(0, 2)]] ParameterBlock<ClusteredLocalLights> clustered_lights;

struct TransmissionParams
{
	int2 origin;
	int2 size;
	uint directional_count;
	uint use_coverage;
	uint neutral_albedo;
};
[[vk::push_constant]] ConstantBuffer<TransmissionParams> params;

// Henyey-Greenstein normalized over solid angle.
float hg_phase(float cos_theta, float g)
{
	float g2 = g * g;
	float denom = max(1.0 + g2 - 2.0 * g * cos_theta, 1e-4);
	return (1.0 - g2) / (4.0 * PI * denom * sqrt(denom));
}

bool trace_backlit_thickness(float3 world, float3 Ng, float3 L, float light_dist, float shadow_opacity,
		float inward_bias, inout uint receiver_id, out float thickness_m, out float outer_vis)
{
	thickness_m = MAX_TRANSMISSION_DISTANCE;
	outer_vis = 0.0;
	float mu = -dot(Ng, L);
	if (mu <= 0.0)
		return false;

	// Keep both queries on the same ray so hit.t is the full oblique thickness.
	// Surface visibility is independent of the receiver's cast-shadow setting.
	float t_min = inward_bias / max(mu, 0.25);
	float trace_max = min(MAX_TRANSMISSION_DISTANCE, light_dist);
	if (trace_max <= t_min)
		return false;
	RTGeometryHit hit;
	if (!rt_scene.trace_surface_geometry(world, L, t_min, trace_max, hit, true))
		return false;

	// An entering face behind an open sheet cannot be a tissue exit.
	// trace_surface_geometry already corrects mirrored winding.
	RTInstance inst = rt_scene.instances[hit.instance_id];
	RTSurface surface = rt_scene.surfaces[inst.first_surface + hit.geometry_index];
	bool reversed = (rt_scene.materials[surface.material_id].flags & CULL_FRONT) != 0;
	if (hit.is_front_face != reversed)
		return false;

	// A different mesh behind an open surface can also present a back face.
	// Recover the visible instance once, only for pixels with a candidate exit.
	if (receiver_id == 0xffffffffu)
	{
		float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, Ng);
		RTGeometryHit receiver;
		if (!rt_scene.trace_surface_geometry(world + V * inward_bias, -V, 0.0, 2.0 * inward_bias, receiver))
			return false;
		receiver_id = receiver.instance_id;
	}
	if (hit.instance_id != receiver_id)
		return false;

	thickness_m = hit.t;
	outer_vis = 1.0;
	if (shadow_opacity > 0.0)
	{
		// Continue just beyond the same intersection without skipping close occluders.
		float outer_start = hit.t + 1e-5;
		if (outer_start < light_dist && trace_shadow_ray(world, L, outer_start, light_dist))
			outer_vis = 1.0 - saturate(shadow_opacity);
	}
	return outer_vis > 0.0;
}

float3 evaluate_burley_transmission(float3 world, float3 L, float back_cos, float3 Ng, float3 refr_v,
		float light_dist, float shadow_opacity, float inward_bias, float3 d, inout uint receiver_id)
{
	float backlit_weight = smoothstep(0.0, 0.20, -dot(Ng, L)) * back_cos;
	if (backlit_weight <= 0.0)
		return 0.0;
	float thickness_m, outer_vis;
	if (!trace_backlit_thickness(world, Ng, L, light_dist, shadow_opacity, inward_bias, receiver_id, thickness_m, outer_vis))
		return 0.0;

	// UE ComputeTransmissionProfileBurley uses SearchLight DMFP and white
	// albedo. Its integrated tail is 1 - CDF(h/d), with the last LUT tap black.
	float3 e = exp(-thickness_m / (3.0 * max(d, 1e-9)));
	float3 burley_profile = 0.25 * e * (3.0 + e * e);
	float dist_fade = saturate(31.0 * (1.0 - thickness_m / MAX_TRANSMISSION_DISTANCE));
	float phase = hg_phase(dot(-L, refr_v), 0.35);
	return burley_profile * (outer_vis * dist_fade * backlit_weight * phase);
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
	float opacity = burley_opacity_blend(sss.opacity);
	if (params.use_coverage != 0)
		opacity *= sss_diffuse[px].a;
	if (opacity <= 0.0 || profile.transmission_strength <= 0.0)
		return;

	float3 diffuse_albedo = surface.base_color * (1.0 - surface.metallic);
	if (params.neutral_albedo != 0)
		diffuse_albedo = 0.5;
	float3 d = burley_diffusion_length(profile, diffuse_albedo);
	if (!any(d > 0.0))
		return;

	float2 pixel_center = float2(px) + 0.5;
	float3 world = reconstruct_world_position(pixel_center, depth, frame);
	int2 full_size = int2(round(1.0 / frame.inv_viewport_size));
	float3 N = surface.normal_ws;
	float3 Ng = geometric_normal(scene_depth, frame, px, full_size, depth, world, N);
	float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, N);
	// Guarantee dot(V, -N_refr) < 0 so HLSL refract() never receives a back-facing normal from normal maps.
	float3 N_refr = dot(N, V) > 0.0 ? N : (dot(Ng, V) > 0.0 ? Ng : V);
	float3 refr_v = refract(V, -N_refr, 1.0 / 1.55);
	if (dot(refr_v, refr_v) < 1e-6)
		refr_v = V;
	else
		refr_v = normalize(refr_v);

	// Allow for world reconstruction precision, including orthographic depth
	// quantization, without discarding sub-millimeter slabs at close range.
	float world_scale = max(length(frame.camera_position.xyz - world), length(world));
	float inward_bias = max(5e-5, world_scale * 1e-6);
	if (frame.camera_forward.w != 0.0)
		inward_bias = max(inward_bias, (frame.z_far - frame.z_near) * 1.1920929e-7);

	uint receiver_id = 0xffffffffu;
	float3 transmitted = float3(0.0);

	for (uint i = 0; i < params.directional_count; ++i)
	{
		DirectionalLightRecord light = directional_lights[i];
		float dir_shadow_opacity = saturate(float(light.has_shadow) / 255.0);
		transmitted += light.radiance * evaluate_burley_transmission(world, light.direction.xyz, saturate(-dot(N, light.direction.xyz)), Ng, refr_v,
				1e20, dir_shadow_opacity, inward_bias, d, receiver_id);
	}

	if (clustered_lights.params.light_count > 0)
	{
		float z = -mul(clustered_lights.params.view_matrix, float4(world, 1.0)).z;
		uint2 list = clustered_lights.grid[cluster_index_from_screen(pixel_center, z, clustered_lights.params)];
		uint count = cluster_punctual_count(list);
		for (uint i = 0; i < count; ++i)
		{
			LocalLightData light = clustered_lights.lights[clustered_lights.indices[list.x + i]];
			float3 L;
			float dist;
			float atten = evaluate_punctual_light_attenuation(light, world, L, dist);
			if (atten <= 0.0)
				continue;
			float shadow_opacity = (light.flags & HAS_SHADOW) != 0 ? light.shadow_opacity : 0.0;
			transmitted += light.radiance * atten * evaluate_burley_transmission(world, L, saturate(-dot(N, L)), Ng, refr_v,
					dist, shadow_opacity, inward_bias, d, receiver_id);
		}
		if (cluster_has_rect_light(list))
		{
			for (uint i = count; i < cluster_light_count(list); ++i)
			{
				LocalLightData light = clustered_lights.lights[clustered_lights.indices[list.x + i]];
				FRect rect = build_rect(light, world);
				float atten = rect_distance_attenuation(light, rect);
				if (atten <= 0.0)
					continue;
				float irradiance, back_cos;
				float3 L = rect_irradiance_lambert(-Ng, rect, irradiance, back_cos);
				if (back_cos <= 0.0)
					continue;
				float dist = dot(rect.Axis[2], rect.Origin) / max(dot(rect.Axis[2], L), 1e-5);
				float3 source = sample_source_texture(area_light_atlas, linear_clamp, L, rect, get_rect_texture(light));
				float shadow_opacity = (light.flags & HAS_SHADOW) != 0 ? light.shadow_opacity : 0.0;
				transmitted += light.radiance * source * (atten * irradiance) * evaluate_burley_transmission(
						world, L, back_cos, Ng, refr_v, dist, shadow_opacity, inward_bias, d, receiver_id);
			}
		}
	}

	if (any(transmitted != 0.0))
	{
		// Recombination supplies the other sqrt(A). An explicit artist tint
		// multiplies the spectral profile once, independently of scatter tint.
		transmitted *= sqrt(max(diffuse_albedo, 0.0)) * profile.transmission_tint * (profile.transmission_strength * opacity);
		float4 prev = sss_diffuse[px];
		prev.rgb = clamp(prev.rgb + sanitize_finite(transmitted), -65504.0, 65504.0);
		sss_diffuse[px] = prev;
	}
}
