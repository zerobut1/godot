import common;
import brdf;
import hair_lighting;
import ibl_common;
import pbr;
import surface;
import transparent_lighting;
import lumen_tv_sh;
import lumen_radiance_cache_common;

struct LumenTranslucencySampleUniforms
{
	uint3 grid_size;
	uint rc_enabled;
	float3 grid_z_params;
	uint rc_clipmap_bias;
	float indirect_intensity;
	uint padding0, padding1, padding2;
};
[[vk::binding(20, 0)]] ConstantBuffer<LumenTranslucencySampleUniforms> lumen_tv;
[[vk::binding(21, 0)]] Texture3D<float3> lumen_tv_sh0;
[[vk::binding(22, 0)]] Texture3D<float3> lumen_tv_sh1;
[[vk::binding(23, 0)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(24, 0)]] Texture3D<uint> rc_indirection;
[[vk::binding(25, 0)]] StructuredBuffer<float4> rc_offsets;
[[vk::binding(26, 0)]] Texture2D<float3> rc_radiance;

float interleaved_gradient_noise(float2 pixel, uint temporal_index)
{
	pixel += temporal_index * (float2(47, 17) * 0.695);
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float3 sample_volume_sh_irradiance(VolumeSH lighting, float3 N)
{
	float4 transfer = calc_diffuse_transfer_sh2(N);
	return max(float3(dot(lighting.r, transfer), dot(lighting.g, transfer), dot(lighting.b, transfer)) / PI, 0);
}

float3 sample_translucency_irradiance(VolumeSH lighting, float3 N, float fade)
{
	float3 volume = fade > 0 ? sample_volume_sh_irradiance(lighting, N) : float3(0.0);
	float3 sky = float3(0.0);
	if (fade < 1 && draw.has_ibl != 0 && draw.sky_intensity > 0)
		sky = evaluate_sh3(sh, inverse_sky_rotation(N, draw.sky_sin_rot, draw.sky_cos_rot)) * draw.sky_intensity;
	return lerp(sky, volume, fade);
}

float3 sample_translucency_specular(float3 N, float3 V, float perceptual_roughness, float roughness,
		VolumeSH lighting, float fade, float3 world, float2 pixel)
{
	float3 dir = normalize_or(lerp(reflect(-V, N), N, roughness * roughness), N);
	float3 sky_spec = 0;
	if (draw.has_ibl != 0 && draw.sky_intensity > 0)
	{
		float mip = draw.prefilter_max_mip * perceptual_roughness * (2.0 - perceptual_roughness);
		sky_spec = prefilter_cubemap.SampleLevel(cube_sampler, inverse_sky_rotation(dir, draw.sky_sin_rot, draw.sky_cos_rot), mip).rgb * draw.sky_intensity;
	}
	float diffuse_lerp = lumen_rough_reflections_diffuse_lerp(perceptual_roughness);
	if (lumen_tv.rc_enabled != 0)
	{
		bool valid;
		float dither = interleaved_gradient_noise(pixel, frame.frame_index & 7);
		float3 rc_spec = sample_radiance_cache_for_translucency(rc, world, dir, dither, lumen_tv.rc_clipmap_bias,
				rc_indirection, rc_offsets, rc_radiance, linear_clamp, valid);
		if (valid)
			return lerp(rc_spec, sample_translucency_irradiance(lighting, N, fade), diffuse_lerp);
	}
	// Interpolate the raw volume once. The diffuse sky fallback already includes the edge fade.
	float3 volume = sample_volume_sh_irradiance(lighting, N);
	return (draw.has_ibl != 0 && draw.sky_intensity > 0)
			? lerp(sky_spec, volume, fade * diffuse_lerp) : volume * fade;
}

float3 evaluate_translucency_volume(ShadingData p, float material_ao, float3 world, float2 pixel)
{
	float4 clip = mul_4x4(frame.unjittered_view_projection, float4(world, 1));
	float2 uv = clip.xy / clip.w * 0.5 + 0.5;
	float depth = dot(frame.camera_position.xyz - world, frame.camera_forward.xyz);
	float norm_z = log2(max(depth * lumen_tv.grid_z_params.x + lumen_tv.grid_z_params.y, 1.0)) * lumen_tv.grid_z_params.z / lumen_tv.grid_size.z;
	float fade = saturate((1.0 - norm_z) * (lumen_tv.grid_size.z / 0.5));
	VolumeSH lighting = {};
	if (fade > 0)
	{
		float3 uvw = saturate(float3(uv, norm_z));
		lighting = decompress_volume_sh(lumen_tv_sh0.SampleLevel(linear_clamp, uvw, 0), lumen_tv_sh1.SampleLevel(linear_clamp, uvw, 0));
	}
	if (p.shading_model_id == SHADING_HAIR)
	{
		float3 env_L;
		float3 env_weight = evaluate_env_hair(p.diffuse, p.hair_roughness, p.hair_specular, p.hair_scatter, p.hair_tangent, p.N, p.V, env_L);
		// VolumeSH stores 4*PI * Y00 * mean_sphere(L_i) in .x.
		float3 hair_irr = fade > 0 ? max(float3(lighting.r.x, lighting.g.x, lighting.b.x) / (4.0 * PI * 0.282095), 0.0) : float3(0.0);
		if (draw.has_ibl != 0 && draw.sky_intensity > 0)
		{
			if (fade < 1)
			{
				float3 sky_hair = evaluate_sh3(sh, inverse_sky_rotation(env_L, draw.sky_sin_rot, draw.sky_cos_rot)) * draw.sky_intensity;
				hair_irr = lerp(sky_hair, hair_irr, fade);
			}
		}
		else
			hair_irr *= fade;
		return hair_irr * env_weight * (material_ao * lumen_tv.indirect_intensity);
	}

	float3 irradiance = sample_translucency_irradiance(lighting, p.N, fade);

	float3 spec_lighting = sample_translucency_specular(p.N, p.V, p.perceptual_roughness, p.roughness, lighting, fade, world, pixel);
	float specular_ao = saturate(pow(p.NoV + material_ao, exp2(-16.0 * p.roughness - 1.0)) - 1.0 + material_ao);
	float3 specular = spec_lighting * p.primary_response * specular_ao;
	if (p.shading_model_id == SHADING_EYE)
	{
		float3 iris_irr = p.iris_mask > 0.0 ? sample_translucency_irradiance(lighting, p.iris_normal, fade) : float3(0.0);
		float3 transmittance = saturate(1.0 - p.primary_response) * material_ao;
		return route_eye_lighting(specular, iris_irr * transmittance, irradiance * transmittance, p.diffuse, p.iris_mask, false).scene_color * lumen_tv.indirect_intensity;
	}
	if (p.dual_lobe_weight > 0.0)
	{
		float3 sec_spec_lighting = sample_translucency_specular(p.N, p.V, p.secondary_perceptual_roughness, p.secondary_roughness, lighting, fade, world, pixel);
		float sec_specular_ao = saturate(pow(p.NoV + material_ao, exp2(-16.0 * p.secondary_roughness - 1.0)) - 1.0 + material_ao);
		specular = lerp(specular, sec_spec_lighting * p.secondary_response * sec_specular_ao, p.dual_lobe_weight);
	}
	float3 diffuse = irradiance * p.diffuse * saturate(1.0 - p.specular_albedo) * material_ao;
	if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
	{
		float3 back_irr = sample_translucency_irradiance(lighting, -p.N, fade);
		diffuse += back_irr * p.foliage_subsurface * saturate(1.0 - p.specular_albedo) * material_ao;
	}
	if (p.cloth_weight > 0.0)
	{
		specular *= p.cloth_transmission;
		diffuse = diffuse * p.cloth_transmission + irradiance * p.cloth_fuzz_color * (p.cloth_dir_albedo * p.cloth_weight * material_ao);
	}
	if (p.clear_coat > 0.0)
	{
		float3 cc_spec_lighting = sample_translucency_specular(p.clear_coat_normal, p.V, p.clear_coat_perceptual_roughness, p.clear_coat_roughness, lighting, fade, world, pixel);
		float cc_specular_ao = saturate(pow(p.clear_coat_NoV + material_ao, exp2(-16.0 * p.clear_coat_roughness - 1.0)) - 1.0 + material_ao);
		float coat_trans = saturate(1.0 - p.clear_coat_response);
		diffuse *= coat_trans;
		specular = specular * coat_trans + cc_spec_lighting * (p.clear_coat_response * cc_specular_ao);
	}
	return (diffuse + specular) * lumen_tv.indirect_intensity;
}

public struct LumenTransparentIndirect : ITransparentIndirect
{
	public float3 evaluate(ShadingData p, float material_ao, float3 world, float2 pixel)
	{
		return evaluate_translucency_volume(p, material_ao, world, pixel);
	}
};
