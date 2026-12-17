import brdf;
import common;
import csm;
import ddgi_common;
import fog_common;
import ibl_common;
import local_lights;
import volumetric_cloud_shadow_common;
import world_gi;

static const float3 VF_TV_LUMINANCE = float3(0.212639, 0.715169, 0.072192);

struct VolFogSH2
{
	float4 r, g, b;
};

float4 vf_sh2_basis(float3 dir)
{
	return float4(0.282095, -0.488603 * dir.y, 0.488603 * dir.z, -0.488603 * dir.x);
}

VolFogSH2 vf_decompress_volume_sh(float3 ambient, float3 directional)
{
	float3 tint = ambient / (dot(ambient, VF_TV_LUMINANCE) + 1e-5);
	VolFogSH2 sh = {
		float4(ambient.r, directional * tint.r),
		float4(ambient.g, directional * tint.g),
		float4(ambient.b, directional * tint.b)
	};
	return sh;
}

public interface IVolFogShadowTracer
{
	bool trace_shadow(float3 origin, float3 dir, float t_min, float t_max);
}

public struct VolFogLumenTVUniforms
{
	public uint3 grid_size;
	public uint rc_enabled;
	public float3 grid_z_params;
	public uint rc_clipmap_bias;
	public float indirect_intensity;
	public uint padding0, padding1, padding2;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<FogUniforms> fog;
[[vk::binding(2, 0)]] Texture2D<float4> stbn;
[[vk::binding(3, 0)]] Texture3D<float4> vbuffer_a;
[[vk::binding(4, 0)]] Texture3D<float4> vbuffer_b;
[[vk::binding(5, 0)]] Texture3D<float4> vbuffer_c;
[[vk::binding(6, 0)]] Texture3D<float> light_function_3d;
[[vk::binding(7, 0)]] Texture3D<float4> history_scatter;
[[vk::binding(8, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> out_scatter;
[[vk::binding(9, 0)]] StructuredBuffer<float4> ibl_sh;
[[vk::binding(10, 0)]] ConstantBuffer<WorldGIUniformData> world_gi_data;
[[vk::binding(11, 0)]] Texture2DArray<float4> ddgi_irradiance;
[[vk::binding(12, 0)]] Texture2DArray<float2> ddgi_distance;
[[vk::binding(13, 0)]] Texture2DArray<float4> ddgi_probe_data;
[[vk::binding(14, 0)]] ConstantBuffer<VolFogLumenTVUniforms> lumen_tv;
[[vk::binding(15, 0)]] Texture3D<float3> lumen_tv_sh0;
[[vk::binding(16, 0)]] Texture3D<float3> lumen_tv_sh1;
[[vk::binding(17, 0)]] StructuredBuffer<CSMShadowData> csm_shadows;
[[vk::binding(18, 0)]] Texture2DArray<float> csm_shadow_array;
[[vk::binding(19, 0)]] SamplerState linear_clamp;
[[vk::binding(20, 0)]] SamplerComparisonState comparison_sampler;
[[vk::binding(21, 0)]] Texture2D<float> furthest_hzb;
[[vk::binding(22, 0)]] Texture2D<float2> cloud_shadow_map;
[[vk::binding(23, 0)]] Texture2D<float4> area_light_atlas;
[[vk::push_constant]] ConstantBuffer<CloudShadowProjection> cloud_projection;

[[vk::binding(0, 1)]] ParameterBlock<ClusteredLocalLights> clustered_lights;

float3 evaluate_volumetric_indirect_sky(float3 view_dir, float phase_g)
{
	if ((fog.grid_size_flags.w & FOG_FLAG_HAS_IBL) == 0u || fog.sun_radiance_and_sky.w <= 0.0)
	{
		return float3(0.0);
	}
	float sin_rot = fog.noise_and_sky_rot.y;
	float cos_rot = fog.noise_and_sky_rot.z;
	float3 dir_fwd = inverse_sky_rotation(view_dir, sin_rot, cos_rot);
	float3 dir_back = inverse_sky_rotation(-view_dir, sin_rot, cos_rot);
	float w_fwd = saturate(0.5 + 0.5 * phase_g);
	float3 sky_rad = evaluate_sh3(ibl_sh, dir_fwd) * w_fwd + evaluate_sh3(ibl_sh, dir_back) * (1.0 - w_fwd);
	return max(sky_rad, 0.0) * fog.sun_radiance_and_sky.w;
}

float3 evaluate_volumetric_indirect(float3 world_pos, float2 uv, float linear_depth, float3 view_dir, float phase_g)
{
	uint flags = fog.grid_size_flags.w;
	float3 sky_rad = evaluate_volumetric_indirect_sky(view_dir, phase_g);

	if ((flags & FOG_FLAG_HAS_LUMEN_TV) != 0u && lumen_tv.grid_size.z > 0u)
	{
		float norm_z = log2(max(linear_depth * lumen_tv.grid_z_params.x + lumen_tv.grid_z_params.y, 1.0)) * lumen_tv.grid_z_params.z / float(lumen_tv.grid_size.z);
		float fade = saturate((1.0 - norm_z) * (float(lumen_tv.grid_size.z) / 0.5));
		float3 lumen_rad = float3(0.0);
		if (fade > 0.0)
		{
			float3 uvw = saturate(float3(uv, norm_z));
			VolFogSH2 sh_vol = vf_decompress_volume_sh(lumen_tv_sh0.SampleLevel(linear_clamp, uvw, 0.0), lumen_tv_sh1.SampleLevel(linear_clamp, uvw, 0.0));
			float g_sh = clamp(phase_g, -0.7, 0.7);
			float4 transfer = vf_sh2_basis(view_dir) * float4(1.0, g_sh, g_sh, g_sh);
			lumen_rad = max(float3(dot(sh_vol.r, transfer), dot(sh_vol.g, transfer), dot(sh_vol.b, transfer)), 0.0);
		}
		return lerp(sky_rad, lumen_rad, fade) * lumen_tv.indirect_intensity;
	}

	if ((flags & FOG_FLAG_HAS_DDGI) != 0u && world_gi_data.active != 0u)
	{
		float blend = ddgi_volume_blend_weight(world_pos, world_gi_data);
		if (blend > 0.0)
		{
			DDGIResources ddgi_res = { ddgi_irradiance, ddgi_distance, ddgi_probe_data, linear_clamp };
			float w_fwd = saturate(0.5 + 0.5 * phase_g);
			float3 e_fwd = ddgi_get_volume_irradiance(world_pos, float3(0.0), view_dir, world_gi_data, ddgi_res);
			float3 e_back = ddgi_get_volume_irradiance(world_pos, float3(0.0), -view_dir, world_gi_data, ddgi_res);
			float3 ddgi_rad = (e_fwd * w_fwd + e_back * (1.0 - w_fwd)) * (world_gi_data.intensity / PI);
			return lerp(sky_rad, ddgi_rad, blend);
		}
	}

	return sky_rad;
}

public void run_volumetric_fog_light<T : IVolFogShadowTracer>(uint3 cell, T tracer)
{
	if (any(cell >= fog.grid_size_flags.xyz))
		return;

	uint flags = fog.grid_size_flags.w;

	if (fog_froxel_is_occluded(cell, frame, fog, furthest_hzb))
	{
		// Invalidate temporal history even though the medium was skipped.
		out_scatter[cell] = float4(0.0);
		return;
	}

	float4 vb_a = vbuffer_a.Load(int4(cell, 0));
	float4 vb_b = vbuffer_b.Load(int4(cell, 0));

	float3 mie = max(vb_a.rgb, 0.0);
	float3 rayleigh = max(vb_b.rgb, 0.0);
	float3 total_scatter = mie + rayleigh;
	if (all(total_scatter <= 1e-6))
	{
		// Mathematically lossless empty-scattering early-out: Stage 3 multiplies lit_rad by
		// (mie + rayleigh), while deterministic extinction & emissive stay intact in vbuffer_a/b/c/emissive.
		out_scatter[cell] = float4(0.0);
		return;
	}

	float4 vb_c = vbuffer_c.Load(int4(cell, 0));
	float phase_g = clamp(vb_a.a, -0.95, 0.95);
	float lf_weight = saturate(vb_b.a);
	float main_light_scale = max(vb_c.a, 0.0);

	// Decouple stochastic lighting radiance from deterministic medium density/emissive:
	// Temporal filtering operates solely on normalized phase-weighted radiance `lit_rad`,
	// while Stage 3 multiplies by exact analytical (mie + rayleigh) and adds exact emissive & extinction.
	float3 safe_scatter = max(total_scatter, float3(1e-7));
	float3 mie_w = select(total_scatter > float3(1e-7), mie / safe_scatter, float3(1.0));
	float3 ray_w = select(total_scatter > float3(1e-7), rayleigh / safe_scatter, float3(0.0));

	float3 jitter = fog_froxel_jitter(cell, fog, stbn);
	float linear_depth;
	float3 world_pos = fog_froxel_world_pos(cell, jitter, fog, linear_depth);
	float3 delta = world_pos - frame.camera_position.xyz;
	float view_dist = length(delta);
	float3 view_dir = view_dist > 1e-6 ? (delta / view_dist) : -frame.camera_forward.xyz;
	float2 uv = (float2(cell.xy) + jitter.xy) * fog.inv_grid_size_dist_scale.xy;

	float3 lit_rad = float3(0.0);
	const float lit_valid = 1.0;

	{
		// 1. Primary directional light (sun) with HWRT RayQuery or CSM shadow + LightFunction.
		if ((flags & FOG_FLAG_HAS_SUN) != 0u && fog.volumetric_intensities.x > 0.0 && main_light_scale > 0.0)
		{
			float3 sun_dir = fog.sun_dir_and_dir_start.xyz;
			float3 sun_rad = fog.sun_radiance_and_sky.xyz;
			float vis = 1.0;
			float shadow_opacity = asfloat(fog.counts_and_ids.z);
			if (shadow_opacity > 0.0)
			{
				if ((flags & FOG_FLAG_HAS_RT_SHADOWS) != 0u)
				{
					if (tracer.trace_shadow(world_pos, sun_dir, 0.02, 1e20))
					{
						vis = 1.0 - shadow_opacity;
					}
				}
				else if ((flags & FOG_FLAG_HAS_CSM) != 0u && fog.counts_and_ids.y != 0xffffffffu)
				{
					CSMShadowData csm = csm_shadows[fog.counts_and_ids.y];
					vis = evaluate_csm_shadow(csm, csm_shadow_array, comparison_sampler,
							select_cascade(csm, linear_depth), world_pos, float3(0.0), float2(cell.xy));
				}
			}
			if ((flags & FOG_FLAG_HAS_LIGHT_FUNCTION) != 0u && vis > 0.0 && lf_weight > 1e-6)
			{
				float lf = light_function_3d.Load(int4(cell, 0));
				vis *= lerp(1.0, saturate(lf), lf_weight);
			}
			vis *= sample_cloud_shadow(world_pos, cloud_projection, cloud_shadow_map, linear_clamp);
			if (vis > 0.0)
			{
				float cos_sun = dot(view_dir, sun_dir);
				float3 phase_eff = mie_w * fog_hg_phase(phase_g, cos_sun) + ray_w * fog_rayleigh_phase(cos_sun);
				lit_rad += sun_rad * (vis * main_light_scale * fog.volumetric_intensities.x) * phase_eff;
			}
		}

		// 2. Clustered local lights. Integrate rect sources separately from the punctual prefix.
		if ((flags & FOG_FLAG_HAS_LOCAL_LIGHTS) != 0u && fog.volumetric_intensities.y > 0.0)
		{
			float2 pixel_xy = frame.viewport_origin + uv / max(frame.inv_viewport_size, float2(1e-6));
			uint2 list = clustered_lights.cluster_list(pixel_xy, world_pos);
			uint count = cluster_punctual_count(list);
			bool rt_shadows = (flags & FOG_FLAG_HAS_RT_SHADOWS) != 0u;
			for (uint i = 0u; i < count; ++i)
			{
				LocalLightData light = clustered_lights.lights[clustered_lights.indices[list.x + i]];
				float3 L;
				float dist;
				float atten = evaluate_punctual_light_attenuation(light, world_pos, L, dist);
				if (atten <= 0.0)
				{
					continue;
				}
				float vis = 1.0;
				if (rt_shadows && (light.flags & HAS_SHADOW) != 0u && light.shadow_opacity > 0.0)
				{
					float max_rad = max(light.radiance.r, max(light.radiance.g, light.radiance.b));
					if (max_rad * atten > 1e-4 && dist > 0.04)
					{
						if (tracer.trace_shadow(world_pos, L, 0.02, dist - 0.02))
						{
							vis = 1.0 - light.shadow_opacity;
						}
					}
				}
				if (vis > 0.0)
				{
					float cos_l = dot(view_dir, L);
					float3 phase_eff = mie_w * fog_hg_phase(phase_g, cos_l) + ray_w * fog_rayleigh_phase(cos_l);
					lit_rad += light.radiance * (atten * vis * fog.volumetric_intensities.y) * phase_eff;
				}
			}
			if (cluster_has_rect_light(list))
			{
				for (uint i = count; i < cluster_light_count(list); ++i)
				{
					LocalLightData light = clustered_lights.lights[clustered_lights.indices[list.x + i]];
					FRect rect = build_rect(light, world_pos);
					float atten = rect_distance_attenuation(light, rect);
					if (atten <= 0.0)
						continue;

					// A volume has no surface cosine. Use the vector irradiance magnitude and
					// evaluate both phase functions at the mean incoming light direction.
					float irradiance, unused_cos;
					float3 L = rect_irradiance_lambert(float3(0.0), rect, irradiance, unused_cos);
					float3 source = sample_source_texture(area_light_atlas, linear_clamp, L, rect, get_rect_texture(light));
					float vis = 1.0;
					if (rt_shadows && (light.flags & HAS_SHADOW) != 0u && light.shadow_opacity > 0.0)
					{
						// Use a different STBN slice from the froxel position jitter.
						uint t = fog.volumetric_emissive_hist.a > 0.0 ? fog.counts_and_ids.w : 0u;
						t = (t + cell.z * 7u + i * 11u + 17u) & 63u;
						float2 xi = stbn.Load(int3(cell.x & 127u, (t << 7u) | (cell.y & 127u), 0)).rg;
						FSphericalRectSample ray = sample_spherical_rect(xi, build_spherical_rect(rect));
						if (ray.Distance > 0.04 && tracer.trace_shadow(world_pos, ray.Direction, 0.02, ray.Distance - 0.02))
							vis -= light.shadow_opacity;
					}
					float cos_l = dot(view_dir, L);
					float3 phase_eff = mie_w * fog_hg_phase(phase_g, cos_l) + ray_w * fog_rayleigh_phase(cos_l);
					lit_rad += light.radiance * source * (irradiance * atten * vis * fog.volumetric_intensities.y) * phase_eff;
				}
			}
		}

		// 3. Indirect GI scattering (Lumen Translucency Volume -> DDGI -> IBL SH3).
		if (fog.volumetric_intensities.z > 0.0)
		{
			float3 indirect_rad = evaluate_volumetric_indirect(world_pos, uv, linear_depth, view_dir, phase_g);
			lit_rad += indirect_rad * fog.volumetric_intensities.z;
		}
	}

	// 4. Irradiance-only temporal reprojection (premultiplied by lit_valid so empty-air/repeller
	// boundaries recover instantly without ghosting or black halos, while static FogVolumes never
	// suffer extinction loss or false density-change rejection during camera motion).
	float hist_weight = fog.volumetric_emissive_hist.a;
	if ((flags & FOG_FLAG_TEMPORAL_VALID) != 0u && hist_weight > 0.0 && lit_valid > 0.0)
	{
		float unjittered_depth;
		float3 center_world = fog_froxel_world_pos(cell, float3(0.5, 0.5, 0.5), fog, unjittered_depth);
		float4 prev_clip = mul_4x4(fog.prev_unjittered_view_projection, float4(center_world, 1.0));
		float prev_depth = dot(fog.prev_camera_position.xyz - center_world, fog.prev_camera_forward.xyz);
		if (prev_clip.w > 1e-5 && prev_depth > fog.prev_froxel_depth_params.x && prev_depth < fog.prev_froxel_depth_params.y)
		{
			float2 prev_uv = prev_clip.xy / prev_clip.w * 0.5 + 0.5;
			float prev_w = fog_depth_to_slice(prev_depth, fog.prev_froxel_depth_params);
			if (all(prev_uv >= 0.0) && all(prev_uv <= 1.0) && prev_w >= 0.0 && prev_w <= 1.0)
			{
				float4 prev_sc = history_scatter.SampleLevel(linear_clamp, float3(prev_uv, prev_w), 0.0);
				float prev_valid = saturate(prev_sc.a);
				if (prev_valid > 1e-3)
				{
					float3 prev_lit = max(prev_sc.rgb, 0.0) / prev_valid;
					float alpha = hist_weight * prev_valid;
					lit_rad = lerp(lit_rad, prev_lit, alpha);
				}
			}
		}
	}

	lit_rad = clamp(sanitize_finite(lit_rad), 0.0, 65504.0);
	out_scatter[cell] = float4(lit_rad * lit_valid, lit_valid);
}
