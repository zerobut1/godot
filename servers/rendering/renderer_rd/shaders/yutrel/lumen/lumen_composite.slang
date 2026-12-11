/**************************************************************************/
/*  lumen_composite.slang                                                 */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

import brdf;
import common;
import gbuffer;
import hair_lighting;
import ibl_common;
import opaque_lighting;
import pbr;
import lumen_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(6, 0)]] SamplerState linear_clamp;
[[vk::binding(7, 0)]] TextureCube<float4> prefilter_cubemap;
[[vk::binding(8, 0)]] SamplerState cube_sampler;
[[vk::binding(9, 0)]] StructuredBuffer<float4> sky_sh;
[[vk::binding(10, 0)]] Texture2D<float4> diffuse_indirect;
[[vk::binding(11, 0)]] Texture2D<float4> rough_specular_indirect;
[[vk::binding(12, 0)]] Texture2D<uint> short_range_ao;
[[vk::binding(13, 0)]] Texture2D<float4> lumen_reflections;
[[vk::binding(14, 0)]] Texture2D<float4> gbuffer_d;
[[vk::binding(15, 0)]] Texture2D<float4> sp_probe_position;
[[vk::binding(16, 0)]] Texture2D<float4> sp_sh_ambient;
[[vk::binding(17, 0)]] Texture2D<float4> sp_sh_directional;
[[vk::binding(18, 0)]] Texture2D<float4> backface_diffuse_indirect;

struct LumenCompositeParams
{
	YutrelSkyParams sky;
	float prefilter_max_mip;
	float indirect_intensity;
	float reflection_max_roughness;
	float reflection_fade_length;
	uint use_screen_probe_gather;
	uint use_short_range_ao;
	uint use_lumen_reflections;
	uint2 sp_view_size;
	uint2 sp_atlas_size;
	uint sp_downsample_factor;
	uint sp_frame_index_mod8;
};
[[vk::push_constant]] ConstantBuffer<LumenCompositeParams> params;

struct CompositeSH3 { float4 v0, v1; float v2; };

CompositeSH3 composite_diffuse_transfer_sh3(float3 n)
{
	CompositeSH3 sh;
	sh.v0 = float4(0.282095, -0.488603 * n.y, 0.488603 * n.z, -0.488603 * n.x) * (PI * float4(1.0, 2.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0));
	sh.v1 = float4(1.092548 * n.x * n.y, -1.092548 * n.y * n.z, 0.315392 * (3.0 * n.z * n.z - 1.0), -1.092548 * n.x * n.z) * (PI * 0.25);
	sh.v2 = 0.546274 * (n.x * n.x - n.y * n.y) * (PI * 0.25);
	return sh;
}

float composite_dot_sh3(CompositeSH3 a, CompositeSH3 b)
{
	return dot(a.v0, b.v0) + dot(a.v1, b.v1) + a.v2 * b.v2;
}

// Recover separate sclera (N) and iris (iris_normal) diffuse irradiance shares on limbus
// transition pixels so SSS splitting never bleeds unblurred iris light into sclera SSS.
void split_eye_probe_irradiance(uint2 local_px, float3 world, float3 sclera_n, float3 iris_n, float iris_mask,
		float3 combined_diffuse, out float3 out_iris_irr, out float3 out_sclera_irr)
{
	out_iris_irr = combined_diffuse;
	out_sclera_irr = combined_diffuse;
	uint ds = max(params.sp_downsample_factor, 1u);
	uint2 jitter = lumen_screen_tile_jitter(params.sp_frame_index_mod8, ds);
	uint2 local = uint2(max(int2(local_px) - int2(jitter), int2(0)));
	uint2 base = min(local / ds, uint2(max(int2(params.sp_view_size) - 2, int2(0))));
	float2 f = (float2(min(local - base * ds, ds)) + 1.0) / float(ds + 2u);
	float4 bilinear = float4(1.0 - f.x, f.x, 1.0 - f.x, f.x) * float4(1.0 - f.y, 1.0 - f.y, f.y, f.y);
	float scene_z = max(dot(frame.camera_position.xyz - world, frame.camera_forward.xyz), 1e-4);

	uint2 coords[4];
	float4 weights = 0.0;
	float4 fallback = 0.0;
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		uint2 coord = min(base + uint2(i & 1u, i >> 1), params.sp_view_size - 1u);
		coords[i] = coord;
		float4 pos_depth = sp_probe_position.Load(int3(coord, 0));
		if (pos_depth.w > 0.0)
		{
			float rel = dot(pos_depth.xyz - world, sclera_n) / scene_z;
			float2 pw = exp2(float2(-10000.0, -1000.0) * (rel * rel)) * bilinear[i];
			weights[i] = pw.x;
			fallback[i] = pw.y;
		}
	}
	if (dot(weights, float4(1.0)) < 0.01)
		weights = fallback;
	float w_sum = dot(weights, float4(1.0));
	if (w_sum < 0.01)
		return;
	weights *= rcp(w_sum);

	CompositeSH3 t_sclera = composite_diffuse_transfer_sh3(sclera_n);
	CompositeSH3 t_iris = composite_diffuse_transfer_sh3(iris_n);
	float3 sclera_sh = 0.0;
	float3 iris_sh = 0.0;
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		float w = weights[i];
		if (w <= 0.0)
			continue;
		uint2 atlas = coords[i];
		float3 ambient = sp_sh_ambient.Load(int3(atlas, 0)).rgb;
		float3 s_irr, i_irr;
		[unroll] for (uint c = 0; c < 3; ++c)
		{
			uint2 p_coord = atlas + uint2(2u * c * params.sp_atlas_size.x, 0);
			float4 lo = sp_sh_directional.Load(int3(p_coord, 0));
			float4 hi = sp_sh_directional.Load(int3(p_coord + uint2(params.sp_atlas_size.x, 0), 0));
			CompositeSH3 ch = { float4(ambient[c], lo.xyz), float4(lo.w, hi.xyz), hi.w };
			s_irr[c] = composite_dot_sh3(ch, t_sclera);
			i_irr[c] = composite_dot_sh3(ch, t_iris);
		}
		sclera_sh += max(s_irr, 0.0) * w;
		iris_sh += max(i_irr, 0.0) * w;
	}

	float m = saturate(iris_mask);
	float3 mix_sh = lerp(sclera_sh, iris_sh, m);
	float3 iris_share = select(mix_sh > 1e-5, saturate((m * iris_sh) / max(mix_sh, 1e-5)), float3(m));
	float3 sclera_share = 1.0 - iris_share;
	out_iris_irr = combined_diffuse * (iris_share * rcp(m));
	out_sclera_irr = combined_diffuse * (sclera_share * rcp(1.0 - m));
}

Output::Targets lumen_lighting_targets<Output : IOpaqueLightingOutput>(DirectLighting lighting, bool split_diffuse, float intensity)
{
	LightingContribution value = route_lighting(lighting, split_diffuse);
	value.scene_color *= intensity;
	value.sss_diffuse *= intensity;
	return Output::pack(value, 0.0);
}

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

Output::Targets evaluate_lumen_composite<Output : IOpaqueLightingOutput>(float4 position)
{
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 c = gbuffer_c.Load(pixel);
	uint shading_model_id = decode_shading_model_id(c.a);
	if (depth <= 0.0 || !is_deferred_lit_shading_model(shading_model_id))
		discard;

	float3 world = reconstruct_world_position(position.xy, depth, frame);
	if (shading_model_id == SHADING_STANDARD)
	{
		SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c);
		float3 N = surface.normal_ws;
		float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, N);
		float NoV = max(saturate(dot(N, V)), MIN_N_DOT_V);
		float perceptual_roughness = max(surface.roughness, MIN_PERCEPTUAL_ROUGHNESS);
		float roughness = perceptual_roughness * perceptual_roughness;
		float3 f0 = standard_f0(surface.base_color, surface.metallic, surface.specular);
		float f90 = standard_f90(f0);
		float3 base_diffuse = surface.base_color * (1.0 - surface.metallic);
		float2 dfg = dfg_lut.SampleLevel(linear_clamp, float2(NoV, perceptual_roughness), 0.0);
		float3 compensation = energy_compensation(f0, dfg.g);
		float3 response = specular_response(dfg, f0, f90, compensation);
		float material_specular_ao = saturate(pow(NoV + surface.material_ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + surface.material_ao);
		if (params.use_screen_probe_gather != 0)
		{
			int3 local_px = int3(pixel.xy - int2(frame.viewport_origin), 0);
			float3 diffuse_occlusion = float3(1.0);
			float specular_occlusion = 1.0;
			if (params.use_short_range_ao != 0)
			{
				float3 bent_normal = unpack_screen_bent_normal(short_range_ao.Load(local_px));
				float ao = saturate(length(bent_normal));
				diffuse_occlusion = ao_multi_bounce(min(surface.base_color, SPG_MAX_AO_MULTIBOUNCE_ALBEDO), ao);
				specular_occlusion = calculate_specular_occlusion(N, perceptual_roughness, ao, V, bent_normal);
			}
			float3 diffuse = diffuse_indirect.Load(local_px).rgb * saturate(1.0 - response) * diffuse_occlusion * base_diffuse;
			float fade_alpha = params.use_lumen_reflections != 0
					? lumen_combine_reflections_alpha(perceptual_roughness, params.reflection_max_roughness, params.reflection_fade_length)
					: 0.0;
			float3 specular_lighting = float3(0.0);
			if (fade_alpha < 1.0)
				specular_lighting = rough_specular_indirect.Load(local_px).rgb * (specular_occlusion * (1.0 - fade_alpha));
			if (fade_alpha > 0.0)
				specular_lighting += lumen_reflections.Load(local_px).rgb * fade_alpha;
			float3 specular = specular_lighting * response * material_specular_ao;
			// SPG and Lumen Reflections store PreExposed radiance (frame.exposure); convert back to physical HDR.
			float lumen_scale = params.indirect_intensity * rcp(max(frame.exposure, 1e-4));
			return Output::pack({ (diffuse + specular) * lumen_scale, float3(0.0) }, 0.0);
		}
		float3 n = inverse_sky_rotation(N, params.sky.sin_rot, params.sky.cos_rot);
		float3 diffuse = evaluate_sh3(sky_sh, n) * (saturate(1.0 - response) * surface.material_ao) * base_diffuse;
		float3 specular = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, N, V, perceptual_roughness,
				params.sky.sin_rot, params.sky.cos_rot, params.prefilter_max_mip) * response * material_specular_ao;
		return Output::pack({ (diffuse + specular) * (params.sky.intensity * params.indirect_intensity), float3(0.0) }, 0.0);
	}

	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c, gbuffer_d.Load(pixel));
	ShadingData p = Output::prepare(surface, frame, world, dfg_lut, linear_clamp);
	float3 primary_response = p.primary_response;
	float3 secondary_response = p.secondary_response;
	float3 response = p.specular_albedo;
	float material_specular_ao = saturate(pow(p.NoV + surface.material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + surface.material_ao);
	if (params.use_screen_probe_gather != 0)
	{
		int3 local_px = int3(pixel.xy - int2(frame.viewport_origin), 0);
		float3 diffuse_occlusion = float3(1.0);
		float specular_occlusion = 1.0;
		float srao_ao = 1.0;
		float3 srao_bent_normal = p.N;
		if (params.use_short_range_ao != 0)
		{
			srao_bent_normal = unpack_screen_bent_normal(short_range_ao.Load(local_px));
			srao_ao = saturate(length(srao_bent_normal));
			if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
				srao_ao = lerp(1.0, srao_ao, 0.5);
			diffuse_occlusion = ao_multi_bounce(min(surface.base_color, SPG_MAX_AO_MULTIBOUNCE_ALBEDO), srao_ao);
			specular_occlusion = calculate_specular_occlusion(p.N, p.perceptual_roughness, srao_ao, p.V, srao_bent_normal);
		}
		float lumen_scale = params.indirect_intensity * rcp(max(frame.exposure, 1e-4));
		if (p.shading_model_id == SHADING_HAIR)
		{
			float3 env_L;
			float3 env_weight = evaluate_env_hair(p.diffuse, p.hair_roughness, p.hair_specular, p.hair_scatter, p.hair_tangent, p.N, p.V, env_L);
			float3 hair_indirect = diffuse_indirect.Load(local_px).rgb * diffuse_occlusion * env_weight;
			LightingContribution value = { hair_indirect * lumen_scale, float3(0.0) };
			return Output::pack(value, 0.0);
		}
		// Screen probe integration already applied material AO to diffuse irradiance.
		float3 diffuse_tex = diffuse_indirect.Load(local_px).rgb;
		float3 raw_diffuse = diffuse_tex * saturate(1.0 - response) * diffuse_occlusion;
		LumenReflectionLobe refl_lobe = lumen_resolve_reflection_lobe(p.shading_model_id, surface.roughness, p.N, surface.custom_data,
				params.reflection_max_roughness, params.reflection_fade_length);
		bool has_traced_refl = params.use_lumen_reflections != 0 && refl_lobe.traced;
		bool base_uses_refl = has_traced_refl && (!refl_lobe.is_top_coat ||
				(dot(p.N, p.clear_coat_normal) > 0.999 && abs(p.perceptual_roughness - p.clear_coat_perceptual_roughness) < 0.05));
		float fade_alpha = base_uses_refl
				? lumen_combine_reflections_alpha(p.perceptual_roughness, params.reflection_max_roughness, params.reflection_fade_length)
				: 0.0;
		float sec_fade = (has_traced_refl && p.dual_lobe_weight > 0.0)
				? lumen_combine_reflections_alpha(p.secondary_perceptual_roughness, params.reflection_max_roughness, params.reflection_fade_length)
				: 0.0;
		float cc_fade = (has_traced_refl && refl_lobe.is_top_coat && p.clear_coat > 0.0)
				? lumen_combine_reflections_alpha(p.clear_coat_perceptual_roughness, params.reflection_max_roughness, params.reflection_fade_length)
				: 0.0;
		bool need_rough_spec = fade_alpha < 1.0 || (p.dual_lobe_weight > 0.0 && sec_fade < 1.0) || (p.clear_coat > 0.0 && cc_fade < 1.0);
		float3 raw_rough_spec = need_rough_spec ? rough_specular_indirect.Load(local_px).rgb : float3(0.0);
		float3 rough_specular = raw_rough_spec * specular_occlusion;
		float3 reflection = (fade_alpha > 0.0 || sec_fade > 0.0 || cc_fade > 0.0)
				? lumen_reflections.Load(local_px).rgb
				: float3(0.0);
		float3 specular_lighting = rough_specular * (1.0 - fade_alpha) + reflection * fade_alpha;
		float3 specular = specular_lighting * primary_response * material_specular_ao;
		if (p.shading_model_id == SHADING_EYE)
		{
			float3 iris_irr = raw_diffuse;
			float3 sclera_irr = raw_diffuse;
			if (p.is_subsurface && p.iris_mask > 0.0 && p.iris_mask < 1.0 && params.sp_downsample_factor > 0u)
			{
				split_eye_probe_irradiance(uint2(local_px.xy), world, p.N, p.iris_normal, p.iris_mask, raw_diffuse, iris_irr, sclera_irr);
			}
			LightingContribution value = route_eye_lighting(specular, iris_irr, sclera_irr, p.diffuse, p.iris_mask, p.is_subsurface);
			value.scene_color *= lumen_scale;
			value.sss_diffuse *= lumen_scale;
			return Output::pack(value, 0.0);
		}
		float3 diffuse = raw_diffuse * p.diffuse;
		if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
		{
			float3 back_mat_ao = ao_multi_bounce(min(p.foliage_subsurface, SPG_MAX_AO_MULTIBOUNCE_ALBEDO), surface.material_ao);
			float3 back_irr = backface_diffuse_indirect.Load(local_px).rgb * back_mat_ao;
			diffuse += back_irr * saturate(1.0 - response) * diffuse_occlusion * p.foliage_subsurface;
		}
		if (p.dual_lobe_weight > 0.0)
		{
			float3 secondary_lighting = rough_specular * (1.0 - sec_fade) + reflection * sec_fade;
			float sec_spec_ao = saturate(pow(p.NoV + surface.material_ao, exp2(-16.0 * p.secondary_roughness - 1.0)) - 1.0 + surface.material_ao);
			specular = lerp(specular, secondary_lighting * secondary_response * sec_spec_ao, p.dual_lobe_weight);
		}
		if (p.cloth_weight > 0.0)
		{
			float3 cloth_irradiance = diffuse_tex * diffuse_occlusion;
			specular *= p.cloth_transmission;
			diffuse = diffuse * p.cloth_transmission + cloth_irradiance * p.cloth_fuzz_color * (p.cloth_dir_albedo * p.cloth_weight);
		}
		if (p.clear_coat > 0.0)
		{
			float cc_srao = params.use_short_range_ao != 0
					? calculate_specular_occlusion(p.clear_coat_normal, p.clear_coat_perceptual_roughness, srao_ao, p.V, srao_bent_normal)
					: 1.0;
			float cc_spec_ao = saturate(pow(p.clear_coat_NoV + surface.material_ao, exp2(-16.0 * p.clear_coat_roughness - 1.0)) - 1.0 + surface.material_ao);
			float3 cc_lighting = (raw_rough_spec * cc_srao) * (1.0 - cc_fade) + reflection * cc_fade;
			float coat_trans = saturate(1.0 - p.clear_coat_response);
			diffuse *= coat_trans;
			specular = specular * coat_trans + cc_lighting * (p.clear_coat_response * cc_spec_ao);
		}
		DirectLighting lighting = { diffuse, specular };
		return lumen_lighting_targets<Output>(lighting, p.is_subsurface, lumen_scale);
	}
	if (p.shading_model_id == SHADING_HAIR)
	{
		float3 env_L;
		float3 env_weight = evaluate_env_hair(p.diffuse, p.hair_roughness, p.hair_specular, p.hair_scatter, p.hair_tangent, p.N, p.V, env_L);
		float3 sky_irr = evaluate_sh3(sky_sh, inverse_sky_rotation(env_L, params.sky.sin_rot, params.sky.cos_rot)) * surface.material_ao;
		LightingContribution value = { sky_irr * env_weight * (params.sky.intensity * params.indirect_intensity), float3(0.0) };
		return Output::pack(value, 0.0);
	}
	float3 n = inverse_sky_rotation(p.N, params.sky.sin_rot, params.sky.cos_rot);
	float3 transmittance = saturate(1.0 - response) * surface.material_ao;
	float3 sclera_irr = evaluate_sh3(sky_sh, n) * transmittance;

	float3 specular = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, p.N, p.V, p.perceptual_roughness,
			params.sky.sin_rot, params.sky.cos_rot, params.prefilter_max_mip) * primary_response * material_specular_ao;
	if (p.shading_model_id == SHADING_EYE)
	{
		float3 iris_irr = p.iris_mask > 0.0
				? evaluate_sh3(sky_sh, inverse_sky_rotation(p.iris_normal, params.sky.sin_rot, params.sky.cos_rot)) * transmittance
				: float3(0.0);
		LightingContribution value = route_eye_lighting(specular, iris_irr, sclera_irr, p.diffuse, p.iris_mask, p.is_subsurface);
		float scale = params.sky.intensity * params.indirect_intensity;
		value.scene_color *= scale;
		value.sss_diffuse *= scale;
		return Output::pack(value, 0.0);
	}
	float3 diffuse = sclera_irr * p.diffuse;
	if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
	{
		float3 back_n = inverse_sky_rotation(-p.N, params.sky.sin_rot, params.sky.cos_rot);
		diffuse += evaluate_sh3(sky_sh, back_n) * transmittance * p.foliage_subsurface;
	}
	if (p.dual_lobe_weight > 0.0)
	{
		float sec_spec_ao = saturate(pow(p.NoV + surface.material_ao, exp2(-16.0 * p.secondary_roughness - 1.0)) - 1.0 + surface.material_ao);
		float3 secondary = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, p.N, p.V, p.secondary_perceptual_roughness,
				params.sky.sin_rot, params.sky.cos_rot, params.prefilter_max_mip) * secondary_response * sec_spec_ao;
		specular = lerp(specular, secondary, p.dual_lobe_weight);
	}
	if (p.cloth_weight > 0.0)
	{
		float3 sky_irradiance = evaluate_sh3(sky_sh, n) * surface.material_ao;
		specular *= p.cloth_transmission;
		diffuse = diffuse * p.cloth_transmission + sky_irradiance * p.cloth_fuzz_color * (p.cloth_dir_albedo * p.cloth_weight);
	}
	if (p.clear_coat > 0.0)
	{
		float cc_spec_ao = saturate(pow(p.clear_coat_NoV + surface.material_ao, exp2(-16.0 * p.clear_coat_roughness - 1.0)) - 1.0 + surface.material_ao);
		float3 cc_spec = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, p.clear_coat_normal, p.V, p.clear_coat_perceptual_roughness,
				params.sky.sin_rot, params.sky.cos_rot, params.prefilter_max_mip) * (p.clear_coat_response * cc_spec_ao);
		float coat_trans = saturate(1.0 - p.clear_coat_response);
		diffuse *= coat_trans;
		specular = specular * coat_trans + cc_spec;
	}
	DirectLighting lighting = { diffuse, specular };
	return lumen_lighting_targets<Output>(lighting, p.is_subsurface, params.sky.intensity * params.indirect_intensity);
}

[shader("fragment")]
SingleLightingTargets fragment_main(float4 position : SV_Position)
{
	return evaluate_lumen_composite<SingleLightingOutput>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_sss(float4 position : SV_Position)
{
	return evaluate_lumen_composite<SplitSSSLightingOutput>(position);
}
