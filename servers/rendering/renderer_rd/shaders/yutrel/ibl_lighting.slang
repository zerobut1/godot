import common;
import hair_lighting;
import ibl_common;
import pbr;
import rt_reflection_common;
import world_gi;

public LightingContribution evaluate_ibl(ShadingData p, float material_ao, IBLParams sky, TextureCube<float4> prefilter_cubemap,
		SamplerState cube_sampler, StructuredBuffer<float4> sh, ReflectionLobe lobe, float3 world, WorldGIUniformData gi_data, WorldGIResources gi_res, float4 rt_sample, bool split_diffuse = false)
{
	if (p.shading_model_id == SHADING_HAIR)
	{
		float3 env_L;
		float3 env_weight = evaluate_env_hair(p.diffuse, p.hair_roughness, p.hair_specular, p.hair_scatter, p.hair_tangent, p.N, p.V, env_L);
		float hair_vis;
		float3 hair_gi;
		float3 hair_indirect = sample_world_indirect(world, p.N, env_L, -p.V, 1e20, sky, sh, gi_data, gi_res, hair_vis, hair_gi, false);
		if (sky.indirect_only != 0)
			return { hair_gi * env_weight * material_ao, float3(0.0) };
		return { hair_indirect * env_weight * material_ao, float3(0.0) };
	}
	bool rt_valid = rt_sample.a > 0.0 && lobe.traced;
	float rt_blend = rt_valid && lobe.matches_base
			? 1.0 - smoothstep(sky.fade_start, sky.max_roughness, p.perceptual_roughness) : 0.0;
	bool need_fallback = sky.indirect_only == 0 && rt_blend < 1.0 && sky.intensity > 0.0;
	float visibility;
	float3 gi_diffuse;
	float3 indirect = sample_world_indirect(world, p.N, p.N, -p.V, 1e20, sky, sh, gi_data, gi_res, visibility, gi_diffuse, need_fallback || p.dual_lobe_weight > 0.0 || p.clear_coat > 0.0);
	if (p.shading_model_id == SHADING_EYE)
	{
		float3 iris_gi = float3(0.0);
		float3 iris_indirect = float3(0.0);
		if (p.iris_mask > 0.0)
		{
			float iris_vis;
			iris_indirect = sample_world_indirect(world, p.N, p.iris_normal, -p.V, 1e20, sky, sh, gi_data, gi_res, iris_vis, iris_gi, false);
		}
		if (sky.indirect_only != 0)
			return { lerp(gi_diffuse, iris_gi, p.iris_mask) * p.diffuse * saturate(1.0 - p.primary_response) * material_ao, float3(0.0) };
		float3 response = p.primary_response;
		float3 fallback = float3(0.0);
		if (need_fallback)
		{
			float specular_ao = saturate(pow(p.NoV + material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + material_ao);
			fallback = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, p.N, p.V, p.perceptual_roughness,
					sky.sin_rot, sky.cos_rot, sky.max_mip) * sky.intensity * specular_ao * visibility;
		}
		float3 cornea_spec = lerp(fallback, rt_sample.rgb, rt_blend) * response;
		float3 transmittance = saturate(1.0 - response) * material_ao;
		return route_eye_lighting(cornea_spec, iris_indirect * transmittance, indirect * transmittance, p.diffuse, p.iris_mask, split_diffuse);
	}
	if (sky.indirect_only != 0)
	{
		float3 albedo_weight = p.diffuse * saturate(1.0 - p.specular_albedo) * saturate(1.0 - p.clear_coat_response);
		if (p.cloth_weight > 0.0)
			albedo_weight = albedo_weight * p.cloth_transmission + p.cloth_fuzz_color * (p.cloth_dir_albedo * p.cloth_weight);
		float3 result = gi_diffuse * albedo_weight * material_ao;
		if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
		{
			float back_vis;
			float3 back_gi;
			sample_world_indirect(world, -p.N, -p.N, -p.V, 1e20, sky, sh, gi_data, gi_res, back_vis, back_gi, false);
			result += back_gi * p.foliage_subsurface * saturate(1.0 - p.specular_albedo) * material_ao;
		}
		return { result, 0 };
	}
	float3 fallback = float3(0);
	if (need_fallback)
	{
		float specular_ao = saturate(pow(p.NoV + material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + material_ao);
		fallback = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, p.N, p.V, p.perceptual_roughness,
				sky.sin_rot, sky.cos_rot, sky.max_mip) * sky.intensity * specular_ao * visibility;
	}
	float3 specular = lerp(fallback, rt_sample.rgb, rt_blend) * p.primary_response;
	if (p.dual_lobe_weight > 0.0)
	{
		float sec_rt_blend = rt_valid && lobe.matches_layer
				? 1.0 - smoothstep(sky.fade_start, sky.max_roughness, p.secondary_perceptual_roughness) : 0.0;
		float3 sec_fallback = float3(0);
		if (sec_rt_blend < 1.0 && sky.intensity > 0.0)
		{
			float sec_specular_ao = saturate(pow(p.NoV + material_ao, exp2(-16.0 * p.secondary_roughness - 1.0)) - 1.0 + material_ao);
			sec_fallback = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, p.N, p.V, p.secondary_perceptual_roughness,
					sky.sin_rot, sky.cos_rot, sky.max_mip) * sky.intensity * sec_specular_ao * visibility;
		}
		float3 secondary = lerp(sec_fallback, rt_sample.rgb, sec_rt_blend) * p.secondary_response;
		specular = lerp(specular, secondary, p.dual_lobe_weight);
	}
	float3 diffuse = indirect * p.diffuse * saturate(1 - p.specular_albedo) * material_ao;
	if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
	{
		float back_vis;
		float3 back_gi;
		float3 back_indirect = sample_world_indirect(world, -p.N, -p.N, -p.V, 1e20, sky, sh, gi_data, gi_res, back_vis, back_gi, false);
		diffuse += back_indirect * p.foliage_subsurface * saturate(1 - p.specular_albedo) * material_ao;
	}
	if (p.cloth_weight > 0.0)
	{
		specular *= p.cloth_transmission;
		diffuse = diffuse * p.cloth_transmission + indirect * p.cloth_fuzz_color * (p.cloth_dir_albedo * p.cloth_weight * material_ao);
	}
	if (p.clear_coat > 0.0)
	{
		float cc_rt_blend = rt_valid && lobe.matches_layer
				? 1.0 - smoothstep(sky.fade_start, sky.max_roughness, p.clear_coat_perceptual_roughness)
				: 0.0;
		float3 cc_fallback = float3(0.0);
		if (cc_rt_blend < 1.0 && sky.intensity > 0.0)
		{
			float cc_specular_ao = saturate(pow(p.clear_coat_NoV + material_ao, exp2(-16.0 * p.clear_coat_roughness - 1.0)) - 1.0 + material_ao);
			cc_fallback = sample_prefiltered_specular(prefilter_cubemap, cube_sampler, p.clear_coat_normal, p.V, p.clear_coat_perceptual_roughness,
					sky.sin_rot, sky.cos_rot, sky.max_mip) * sky.intensity * cc_specular_ao * visibility;
		}
		float coat_trans = saturate(1.0 - p.clear_coat_response);
		diffuse *= coat_trans;
		specular = specular * coat_trans + lerp(cc_fallback, rt_sample.rgb, cc_rt_blend) * p.clear_coat_response;
	}
	DirectLighting lighting = { diffuse, specular };
	return route_lighting(lighting, split_diffuse);
}
