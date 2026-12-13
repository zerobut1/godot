import brdf;
import cloth_lighting;
import common;
import eye_lighting;
import hair_lighting;
import shading_models;
import subsurface_common;

public struct ShadingData
{
	public float3 N;
	public float3 V;
	public float NoV;
	public float perceptual_roughness;
	public float roughness;
	public float3 f0;
	public float f90;
	public float3 diffuse;
	public float2 dfg;
	public float3 compensation;
	public float3 primary_response;
	public float3 secondary_response;
	public float3 specular_albedo;
	public bool is_subsurface;
	public uint shading_model_id;
	public float secondary_perceptual_roughness;
	public float secondary_roughness;
	public float dual_lobe_weight;
	public float2 secondary_dfg;
	public float3 secondary_compensation;
	public float3 iris_normal;
	public float3 caustic_normal;
	public float iris_mask;
	public float caustic_inv_z;
	public float3 hair_tangent;
	public float hair_scatter;
	public float hair_backlit;
	public float hair_roughness;
	public float hair_specular;
	public float3 cloth_fuzz_color;
	public float cloth_weight;
	public float cloth_fuzz_roughness;
	public float cloth_dir_albedo;
	public float cloth_transmission;
	public float clear_coat;
	public float clear_coat_perceptual_roughness;
	public float clear_coat_roughness;
	public float3 clear_coat_normal;
	public float clear_coat_NoV;
	public float clear_coat_compensation;
	public float clear_coat_response;
	public float clear_coat_direct_transmission;
	public float3 foliage_subsurface;
};

public float3 specular_response(float2 dfg, float3 f0, float f90, float3 compensation)
{
	// DFG LUT stores R = int(Fc * W) in .x and G = int(W) in .y; Schlick linearity gives F0*G + (F90 - F0)*R.
	return (f0 * dfg.y + (f90 - f0) * dfg.x) * compensation;
}

public ShadingData prepare_shading(SurfaceData surface, FrameData frame, float3 world, Texture2D<float2> dfg_lut, SamplerState dfg_sampler, bool enable_subsurface = true)
{
	float3 N = surface.normal_ws;
	float3 V = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - world, N);
	float NoV = max(saturate(dot(N, V)), MIN_N_DOT_V);
	float perceptual_roughness = max(surface.roughness, MIN_PERCEPTUAL_ROUGHNESS);
	float roughness = perceptual_roughness * perceptual_roughness;
	float metallic = (surface.shading_model_id == SHADING_EYE || surface.shading_model_id == SHADING_HAIR) ? 0.0 : surface.metallic;
	float3 f0 = standard_f0(surface.base_color, metallic, surface.specular);
	float f90 = surface.shading_model_id == SHADING_EYE ? 1.0 : standard_f90(f0);
	float3 diffuse = surface.base_color * (1.0 - metallic);
	float2 dfg = dfg_lut.SampleLevel(dfg_sampler, float2(NoV, perceptual_roughness), 0.0);
	float3 compensation = energy_compensation(f0, dfg.g);
	float3 primary_response = specular_response(dfg, f0, f90, compensation);
	bool is_sss = enable_subsurface && (surface.shading_model_id == SHADING_SUBSURFACE_PROFILE || surface.shading_model_id == SHADING_EYE);
	ShadingData p = { N, V, NoV, perceptual_roughness, roughness, f0, f90, diffuse, dfg, compensation,
			primary_response, primary_response, primary_response,
			is_sss, surface.shading_model_id, perceptual_roughness, roughness, 0, dfg, compensation, N, N, 0, 1,
			float3(0, 1, 0), 0, 0, 0.35, 0.5,
			float3(0.0), 0.0, perceptual_roughness, 0.0, 1.0,
			0.0, perceptual_roughness, roughness, N, NoV, 1.0, 0.0, 1.0,
			float3(0.0) };
	// Diffusion can be disabled (e.g. indirect-only) while both specular lobes still remove energy from diffuse.
	if (surface.shading_model_id == SHADING_SUBSURFACE_PROFILE)
	{
		SubsurfaceProfileData sss = unpack_subsurface_lobes(surface.custom_data, surface.roughness);
		p.dual_lobe_weight = sss.dual_lobe_weight;
		if (p.dual_lobe_weight > 0.0)
		{
			p.secondary_perceptual_roughness = max(sss.secondary_roughness, MIN_PERCEPTUAL_ROUGHNESS);
			p.secondary_roughness = p.secondary_perceptual_roughness * p.secondary_perceptual_roughness;
			p.secondary_dfg = dfg_lut.SampleLevel(dfg_sampler, float2(NoV, p.secondary_perceptual_roughness), 0.0);
			p.secondary_compensation = energy_compensation(f0, p.secondary_dfg.g);
			p.secondary_response = specular_response(p.secondary_dfg, f0, f90, p.secondary_compensation);
			p.specular_albedo = lerp(p.primary_response, p.secondary_response, p.dual_lobe_weight);
		}
	}
	else if (surface.shading_model_id == SHADING_EYE)
	{
		EyeData eye = unpack_eye(surface.custom_data);
		p.iris_normal = eye.iris_normal_ws;
		p.iris_mask = saturate(eye.iris_mask);
		p.caustic_normal = eye_caustic_normal(N, p.iris_normal, p.iris_mask, saturate(eye.iris_distance));
		p.caustic_inv_z = eye_caustic_inv_z(clamp(dot(p.iris_normal, p.caustic_normal), -1.0, 1.0));
	}
	else if (surface.shading_model_id == SHADING_HAIR)
	{
		HairData hair = unpack_hair(surface.custom_data);
		p.hair_tangent = hair.tangent_ws;
		p.hair_scatter = saturate(hair.scatter);
		p.hair_backlit = saturate(hair.backlit);
		p.hair_roughness = clamp(surface.roughness, 1.0 / 255.0, 1.0);
		p.hair_specular = saturate(surface.specular);
	}
	else if (surface.shading_model_id == SHADING_CLOTH)
	{
		ClothData cloth = unpack_cloth(surface.custom_data);
		p.cloth_fuzz_color = saturate(cloth.fuzz_color);
		p.cloth_weight = saturate(cloth.cloth_weight);
		if (p.cloth_weight > 0.0)
		{
			// ClothSurface already resolves negative inheritance to base roughness before packing GBuffer_B.a.
			p.cloth_fuzz_roughness = clamp(surface.gbuffer_b_aux, CLOTH_MIN_FUZZ_ROUGHNESS, 1.0);
			p.cloth_dir_albedo = sheen_ltc_directional_albedo(NoV, p.cloth_fuzz_roughness);
			p.cloth_transmission = cloth_underlayer_transmission(p.cloth_dir_albedo, p.cloth_weight);
		}
	}
	else if (surface.shading_model_id == SHADING_CLEAR_COAT)
	{
		ClearCoatData cc = unpack_clear_coat(surface.custom_data);
		p.clear_coat = saturate(cc.clear_coat);
		if (p.clear_coat > 0.0)
		{
			p.clear_coat_normal = normalize_or(cc.clear_coat_normal_ws, N);
			p.clear_coat_NoV = max(saturate(dot(p.clear_coat_normal, V)), MIN_N_DOT_V);
			p.clear_coat_perceptual_roughness = max(cc.clear_coat_roughness, MIN_PERCEPTUAL_ROUGHNESS);
			p.clear_coat_roughness = p.clear_coat_perceptual_roughness * p.clear_coat_perceptual_roughness;
			float2 cc_dfg = dfg_lut.SampleLevel(dfg_sampler, float2(p.clear_coat_NoV, p.clear_coat_perceptual_roughness), 0.0);
			float3 cc_f0 = float3(0.04);
			float3 cc_comp = energy_compensation(cc_f0, cc_dfg.g);
			p.clear_coat_compensation = cc_comp.x;
			float coat_energy = saturate(specular_response(cc_dfg, cc_f0, 1.0, cc_comp).x);
			p.clear_coat_response = coat_energy * p.clear_coat;
			// UE ClearCoatBxDF with energy conservation: the covered base crosses both interfaces.
			// Apply coverage after squaring. The environment uses the single integrated response above.
			p.clear_coat_direct_transmission = (1.0 - coat_energy) * (1.0 - coat_energy);
		}
	}
	else if (surface.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
	{
		TwoSidedFoliageData foliage = unpack_two_sided_foliage(surface.custom_data);
		p.foliage_subsurface = saturate(foliage.subsurface_color) * saturate(foliage.opacity);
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

public LightingContribution route_eye_lighting(float3 cornea_specular, float3 iris_irradiance,
		float3 sclera_irradiance, float3 base_color, float iris_mask, bool split_diffuse)
{
	float m = saturate(iris_mask);
	float s = 1.0 - m;
	float3 iris_contrib = m * base_color * iris_irradiance;
	if (split_diffuse)
	{
		float3 sclera_contrib = s * sqrt(max(base_color, 0.0)) * sclera_irradiance;
		return { cornea_specular + iris_contrib, sclera_contrib };
	}
	float3 sclera_contrib = s * base_color * sclera_irradiance;
	return { cornea_specular + iris_contrib + sclera_contrib, float3(0.0) };
}

public bool clear_coat_faces_light(ShadingData p, float3 L)
{
	return p.clear_coat > 0.0 && dot(p.clear_coat_normal, L) > 0.0;
}

// Project each lobe onto its own normal. Callers supply visibility and light falloff only.
public DirectLighting evaluate_direct_lighting(ShadingData p, float3 L, float NoL)
{
	float3 H = normalize_or(p.V + L, p.N);
	float NoH = saturate(dot(p.N, H));
	float LoH = saturate(dot(L, H));
	float3 F = F_Schlick(p.f0, p.f90, LoH);
	if (p.clear_coat > 0.0)
	{
		// Snell's law at the half vector, eta = 1/1.5 (UE RefractClearCoatContext).
		float bottom_LoH = sqrt(1.0 - (1.0 / 2.25) * (1.0 - LoH * LoH));
		float3 bottom_F = F_Schlick(p.f0, p.f90, bottom_LoH);
		F = lerp(F, bottom_F * p.clear_coat_direct_transmission, p.clear_coat);
	}
	float3 specular = D_GGX(p.roughness, NoH) * V_SmithGGXCorrelated(p.roughness, p.NoV, NoL) * F * p.compensation;
	if (p.dual_lobe_weight > 0.0)
	{
		float3 secondary = D_GGX(p.secondary_roughness, NoH) * V_SmithGGXCorrelated(p.secondary_roughness, p.NoV, NoL) * F * p.secondary_compensation;
		specular = lerp(specular, secondary, p.dual_lobe_weight);
	}
	// Energy preservation matching UE5 ComputeEnergyPreservation(1 - E_spec) and IBL/Lumen paths.
	float3 diffuse = p.diffuse * saturate(1.0 - p.specular_albedo) * Fd_Lambert();
	if (p.cloth_weight > 0.0)
	{
		float sheen = sheen_ltc_brdf(p.N, p.V, L, p.NoV, p.cloth_fuzz_roughness);
		diffuse *= p.cloth_transmission;
		specular = specular * p.cloth_transmission + p.cloth_fuzz_color * (p.cloth_weight * sheen);
	}
	diffuse *= NoL;
	specular *= NoL;
	if (p.clear_coat > 0.0)
	{
		diffuse *= lerp(1.0, p.clear_coat_direct_transmission, p.clear_coat);
		float coat_NoL = saturate(dot(p.clear_coat_normal, L));
		if (coat_NoL > 0.0)
		{
			float NoHc = saturate(dot(p.clear_coat_normal, H));
			float Fc = F_Schlick(float3(0.04), 1.0, LoH).x;
			float coat_spec = D_GGX(p.clear_coat_roughness, NoHc)
					* V_SmithGGXCorrelated(p.clear_coat_roughness, p.clear_coat_NoV, coat_NoL)
					* Fc * p.clear_coat_compensation * p.clear_coat * coat_NoL;
			specular += float3(coat_spec);
		}
	}
	return { diffuse, specular };
}

public float3 projected_direct_brdf(ShadingData p, float3 L, float NoL)
{
	DirectLighting lighting = evaluate_direct_lighting(p, L, NoL);
	return lighting.diffuse + lighting.specular;
}

public LightingContribution direct_light_contribution(ShadingData p, float3 L, float NoL, float3 radiance, float attenuation, bool split_diffuse)
{
	LightingContribution value = route_lighting(evaluate_direct_lighting(p, L, NoL), split_diffuse);
	return { value.scene_color * radiance * attenuation, value.sss_diffuse * radiance * attenuation };
}

public LightingContribution evaluate_eye_direct(ShadingData p, float3 L, float3 radiance, float visibility, bool split_diffuse)
{
	float NoL_c = saturate(dot(p.N, L));
	float3 cornea_spec = NoL_c > 0.0 ? eye_cornea_specular(p.N, p.V, p.NoV, p.roughness, p.f0, p.compensation, L, NoL_c) : float3(0.0);
	float3 transmittance = saturate(1.0 - p.primary_response);
	float3 scale = radiance * visibility;
	float iris_ndl = p.iris_mask > 0.0 ? eye_iris_ndl(p.iris_normal, p.caustic_normal, p.caustic_inv_z, L) : 0.0;
	float3 iris_irradiance = scale * (iris_ndl * Fd_Lambert()) * transmittance;
	float3 sclera_irradiance = scale * (NoL_c * Fd_Lambert()) * transmittance;
	return route_eye_lighting(cornea_spec * scale, iris_irradiance, sclera_irradiance, p.diffuse, p.iris_mask, split_diffuse);
}

public LightingContribution evaluate_hair_direct(ShadingData p, float3 L, float3 radiance, float visibility)
{
	float3 bsdf = evaluate_hair_bsdf(p.diffuse, p.hair_roughness, p.hair_specular, p.hair_scatter, p.hair_backlit,
			p.hair_tangent, p.N, p.V, L, visibility);
	return { bsdf * radiance * visibility, float3(0.0) };
}

// Match UE 5.8.4 TwoSidedBxDF (ShadingModels.ush:942-955).
// Yutrel's D_GGX takes alpha (not a2), so alpha = 0.6 matches UE5's D_GGX(0.6 * 0.6, saturate(-VoL)).
public LightingContribution evaluate_two_sided_foliage_direct(ShadingData p, float3 L, float3 radiance, float visibility)
{
	float NoL = saturate(dot(p.N, L));
	float3 front = NoL > 0.0 ? projected_direct_brdf(p, L, NoL) : float3(0.0);

	const float wrap = 0.5;
	float wrap_NoL = saturate((-dot(p.N, L) + wrap) / ((1.0 + wrap) * (1.0 + wrap)));
	float VoL = dot(p.V, L);
	float scatter = D_GGX(0.6, saturate(-VoL));
	float3 transmission = p.foliage_subsurface * (wrap_NoL * scatter);

	return { (front + transmission) * radiance * visibility, float3(0.0) };
}
