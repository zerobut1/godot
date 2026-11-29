import brdf;
import common;
import shading_models;

public struct ShadingData
{
	public float3 N;
	public float3 V;
	public float NoV;
	public float perceptual_roughness;
	public float roughness;
	public float3 f0;
	public float3 diffuse;
	public float2 dfg;
	public float3 compensation;
	public bool is_subsurface;
	public float secondary_perceptual_roughness;
	public float secondary_roughness;
	public float dual_lobe_weight;
	public float2 secondary_dfg;
	public float3 secondary_compensation;
};

public ShadingData prepare_shading(SurfaceData surface, FrameData frame, float3 world, Texture2D<float2> dfg_lut, SamplerState dfg_sampler, bool enable_subsurface = true)
{
	float3 N = surface.normal_ws;
	float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, N);
	float NoV = max(saturate(dot(N, V)), MIN_N_DOT_V);
	float perceptual_roughness = max(surface.roughness, MIN_PERCEPTUAL_ROUGHNESS);
	float roughness = perceptual_roughness * perceptual_roughness;
	float3 f0 = standard_f0(surface.base_color, surface.metallic, surface.specular);
	float3 diffuse = surface.base_color * (1.0 - surface.metallic);
	float2 dfg = dfg_lut.SampleLevel(dfg_sampler, float2(NoV, perceptual_roughness), 0.0);
	float3 compensation = energy_compensation(f0, dfg.g);
	ShadingData p = { N, V, NoV, perceptual_roughness, roughness, f0, diffuse, dfg, compensation,
			enable_subsurface && surface.shading_model_id == SHADING_SUBSURFACE_PROFILE, 0, 0, 0, 0, 0 };
	if (p.is_subsurface)
	{
		SubsurfaceProfileData sss = unpack_subsurface_profile(surface.custom_data);
		p.dual_lobe_weight = sss.dual_lobe_weight;
		if (p.dual_lobe_weight > 0.0)
		{
			p.secondary_perceptual_roughness = max(sss.secondary_roughness, MIN_PERCEPTUAL_ROUGHNESS);
			p.secondary_roughness = p.secondary_perceptual_roughness * p.secondary_perceptual_roughness;
			p.secondary_dfg = dfg_lut.SampleLevel(dfg_sampler, float2(NoV, p.secondary_perceptual_roughness), 0.0);
			p.secondary_compensation = energy_compensation(f0, p.secondary_dfg.g);
		}
	}
	return p;
}

public struct DirectLighting
{
	public float3 diffuse;
	public float3 specular;
};

public struct LightingContribution
{
	public float3 scene_color;
	public float3 sss_diffuse;
};

public LightingContribution route_lighting(DirectLighting lighting, bool split_diffuse)
{
	if (split_diffuse)
		return { lighting.specular, lighting.diffuse };
	return { lighting.diffuse + lighting.specular, 0 };
}

public DirectLighting evaluate_direct_lighting(ShadingData p, float3 L, float NoL)
{
	float3 H = normalize_or(p.V + L, p.N);
	float NoH = saturate(dot(p.N, H));
	float LoH = saturate(dot(L, H));
	float3 F = F_Schlick(p.f0, saturate(dot(p.f0, float3(16.5))), LoH);
	float3 specular = D_GGX(p.roughness, NoH) * V_SmithGGXCorrelated(p.roughness, p.NoV, NoL) * F * p.compensation;
	if (p.dual_lobe_weight > 0.0)
	{
		float3 secondary = D_GGX(p.secondary_roughness, NoH) * V_SmithGGXCorrelated(p.secondary_roughness, p.NoV, NoL) * F * p.secondary_compensation;
		specular = lerp(specular, secondary, p.dual_lobe_weight);
	}
	return { p.diffuse * Fd_Lambert(), specular };
}

public float3 direct_brdf(ShadingData p, float3 L, float NoL)
{
	DirectLighting lighting = evaluate_direct_lighting(p, L, NoL);
	return lighting.diffuse + lighting.specular;
}

public LightingContribution direct_light_contribution(ShadingData p, float3 L, float NoL, float3 radiance, float attenuation, bool split_diffuse)
{
	LightingContribution value = route_lighting(evaluate_direct_lighting(p, L, NoL), split_diffuse);
	return { value.scene_color * radiance * attenuation, value.sss_diffuse * radiance * attenuation };
}

public float3 specular_response(float2 dfg, float3 f0, float3 compensation)
{
	return lerp(dfg.xxx, dfg.yyy, f0) * compensation;
}
