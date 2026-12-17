import lumen_spg_irradiance_common;
import brdf;
import shading_models;
import subsurface_common;

[[vk::binding(15)]] Texture2D<float4> gbuffer_a;
[[vk::binding(16)]] Texture2D<float> probe_moving;
[[vk::binding(17)]] Texture2D<uint> adaptive_header;
[[vk::binding(18)]] [[vk::image_format("r16ui")]] Texture2D<uint> adaptive_indices;
[[vk::binding(19)]] Texture2D<float4> radiance_with_border;
[[vk::binding(20)]] SamplerState linear_clamp;
[[vk::binding(21)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2D<float3> out_diffuse;
[[vk::binding(22)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2D<float3> out_rough_specular;
[[vk::binding(23)]] RWTexture2D<float> out_light_is_moving;
[[vk::binding(24)]] Texture2D<uint> raw_short_range_ao;
[[vk::binding(25)]] Texture2D<float4> gbuffer_d;
[[vk::binding(26)]] [[vk::image_format("r11f_g11f_b10f")]] RWTexture2D<float3> out_backface_diffuse;
[[vk::binding(48)]] Texture2D<float4> blue_noise;

float2 full_res_jitter(uint2 pixel, ProbeMaterial m, float2 e)
{
	float fade = saturate((m.scene_z - SPG_FULL_RES_JITTER_FADE_DIST_M) / SPG_FULL_RES_JITTER_FADE_DIST_M);
	float width = sp.full_res_jitter_width * lerp(1.0, 0.5, fade);
	float2 offset = (e * 2.0 - 1.0) * float(sp.downsample_factor) * width;
	uint2 jittered = uint2(clamp(float2(pixel) + offset, 0.0, float2(sp.viewport_size - 1u)));
	float device_z = scene_depth.Load(int3(jittered + sp.viewport_origin, 0));
	if (device_z > 0.0)
	{
		float3 world = world_from_uv((float2(jittered) + 0.5) / float2(sp.viewport_size), device_z);
		float relative = dot(world - m.position, m.normal) / max(m.scene_z, 1e-4);
		// exp2(-1e6 * r^2) > 0.01 <=> r^2 < log2(100) / 1e6; foliage tolerates curved/vein-mapped leaf planes.
		float max_r2 = m.is_foliage ? 2.65754248e-5 : 6.64385619e-6;
		if (relative * relative < max_r2)
			return offset;
	}
	return 0;
}

float3 sample_screen_probe(float3 dir, uint2 probe_coord)
{
	float2 uv = probe_coord * sp.sample_radiance_atlas_uv_mul
			+ inverse_equi_area_spherical_mapping(dir) * sp.sample_radiance_probe_uv_mul
			+ sp.sample_radiance_probe_uv_add;
	return radiance_with_border.SampleLevel(linear_clamp, uv, 0).rgb;
}

float3 importance_sample_visible_ggx(float2 e, float2 alpha, float3 v)
{
	float3 vh = normalize(float3(alpha * v.xy, v.z));
	float a = saturate(min(alpha.x, alpha.y));
	float s = 1.0 + length(v.xy);
	float a2 = a * a, s2 = s * s;
	float k = (s2 - a2 * s2) / (s2 + a2 * v.z * v.z);
	float z = lerp(1.0, -k * vh.z, e.y);
	float phi = 2.0 * PI * e.x;
	float sin_phi, cos_phi;
	sincos(phi, sin_phi, cos_phi);
	float2 xy = sqrt(saturate(1.0 - z * z)) * float2(cos_phi, sin_phi);
	float3 h = float3(xy, z) + vh;
	return normalize(float3(alpha * h.xy, max(0.0, h.z)));
}

float lighting_luminance(float3 c) { return dot(c, float3(0.2126390059, 0.7151686788, 0.0721923154)); }
float3 tonemap_lighting(float3 c) { c = max(c, 0.0); return c * rcp(1.0 + lighting_luminance(c)); }
float3 inverse_tonemap_lighting(float3 c) { return c * rcp(max(1.0 - lighting_luminance(c), 1e-4)); }

float3 integrate_rough_specular(uint2 pixel, ProbeMaterial m, float roughness, ProbeSample probes, float ao, float3 bent_normal, float rand_p)
{
	float3 v = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - m.position, m.normal);
	float3 n = m.normal;
	float sign_z = n.z >= 0.0 ? 1.0 : -1.0;
	float a = -1.0 / (sign_z + n.z);
	float b = n.x * n.y * a;
	float3 tangent = float3(1.0 + sign_z * a * n.x * n.x, sign_z * b, -sign_z * n.x);
	float3 bitangent = float3(b, sign_z + a * n.y * n.y, -n.y);
	float3 tangent_v = float3(dot(tangent, v), dot(bitangent, v), max(dot(n, v), 1e-4));
	uint2 seed = rand3d_pcg16(uint3(pixel, sp.frame_index_mod8)).xy;
	float2 alpha = float2(roughness * roughness);
	float3 sum = 0;
	float occlusion = 1.0;
	if (sp.srao_enabled != 0 && sp.srao_apply_during_integration != 0)
		occlusion = calculate_specular_occlusion(n, roughness, ao, v, bent_normal);
	float w0 = probes.weights.x;
	float w01 = w0 + probes.weights.y;
	float w012 = w01 + probes.weights.z;
	// Stratified stochastic probe pick across the 4 GGX samples (UE5 StochasticInterpolation).
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		float2 e = hammersley16(i, 4u, seed);
		e.y = (e.y - 0.5) * 0.9 + 0.5;
		float3 tangent_h = importance_sample_visible_ggx(e, alpha, tangent_v);
		float3 h = normalize(tangent * tangent_h.x + bitangent * tangent_h.y + n * tangent_h.z);
		float3 l = normalize(2.0 * dot(v, h) * h - v);
		float u = frac((float(i) + rand_p) * 0.25);
		uint2 probe_coord = u < w0 ? probes.coords[0] : (u < w01 ? probes.coords[1] : (u < w012 ? probes.coords[2] : probes.coords[3]));
		sum += tonemap_lighting(sample_screen_probe(l, probe_coord) * occlusion);
	}
	return inverse_tonemap_lighting(sum * 0.25);
}

groupshared uint has_two_sided_foliage;

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeIntegrateCS(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0u)
		has_two_sided_foliage = 0u;
	GroupMemoryBarrierWithGroupSync();

	uint2 pixel = tid.xy;
	bool in_bounds = all(pixel < sp.viewport_size);
	int3 p = int3(pixel + sp.viewport_origin, 0);
	float device_z = in_bounds ? scene_depth.Load(p) : 0.0;
	float4 gc = (in_bounds && device_z > 0.0) ? gbuffer_c.Load(p) : float4(0.0);
	uint shading_model_id = decode_shading_model_id(gc.a);
	bool lit_pixel = device_z > 0.0 && is_lit_shading_model(shading_model_id);
	bool layered = shading_model_id == SHADING_SUBSURFACE_PROFILE || shading_model_id == SHADING_CLEAR_COAT;
	bool uses_backface = lit_pixel && (shading_model_id == SHADING_TWO_SIDED_FOLIAGE || shading_model_id == SHADING_EYE || layered);
	if (uses_backface)
		has_two_sided_foliage = 1u;
	GroupMemoryBarrierWithGroupSync();
	bool tile_has_backface = has_two_sided_foliage != 0u;

	// Temporal reads these transient images only at this pixel, with the same
	// lit and secondary-diffuse predicates. Its persistent history still needs explicit zeros.
	if (!lit_pixel)
		return;
	SurfaceData surface = decode_gbuffer(float4(0), gbuffer_b.Load(p), gc);
	ProbeMaterial m = make_probe_material((float2(pixel) + 0.5) / float2(sp.viewport_size), device_z, surface);

	float3 noise = sample_blue_noise(blue_noise, pixel, sp.state_frame_index);
	ProbeSample probes = calculate_upsample_interpolation_weights(adaptive_header, adaptive_indices, pixel, full_res_jitter(pixel, m, noise.rg), m);
	bool valid = normalize_probe_weights(probes);
	float ao = 1.0;
	float3 lighting_normal = m.normal, bent_normal = m.normal;
	if (sp.srao_enabled != 0 && sp.srao_apply_during_integration != 0)
	{
		uint2 srao_px = min(pixel / max(sp.srao_downsample_factor, 1u), max(sp.srao_size, uint2(1u)) - 1u);
		bent_normal = unpack_screen_bent_normal(raw_short_range_ao.Load(int3(srao_px, 0)));
		ao = saturate(length(bent_normal));
		if (m.is_foliage)
			ao = lerp(1.0, ao, 0.5);
		float3 unit_bent = ao > 1e-4 ? bent_normal / ao : m.normal;
		lighting_normal = normalize_or(lerp(unit_bent, m.normal, ao), m.normal);
	}
	float3 diffuse = 0;
	float3 backface_diffuse = 0;
	if (valid)
	{
		if (shading_model_id == SHADING_HAIR)
		{
			// Uniform spherical radiance average matching UE5 SampleHairBxDF (L0 band / Y00 eliminates L2 bias).
			float3 sphere_avg = evaluate_probes_ambient(probes) * (1.0 / 0.282095);
			diffuse = sphere_avg * ao;
		}
		else if (tile_has_backface && shading_model_id == SHADING_EYE)
		{
			// Keep both irradiances unmasked through temporal reprojection. The
			// backface target is available here because eye and foliage are exclusive.
			ProbeLightingSH probe_sh = interpolate_probe_sh(probes);
			EyeData eye = unpack_eye(gbuffer_d.Load(p));
			diffuse = 4.0 * evaluate_sh_irradiance(lighting_normal, ao, probe_sh);
			backface_diffuse = 4.0 * evaluate_sh_irradiance(eye.iris_normal_ws, ao, probe_sh);
		}
		else if (tile_has_backface && shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
		{
			// Match UE 5.9 LumenScreenProbeGather.usf:988, 1002-1003 so backface indirect
			// uses the same jittered & adaptive-probe-interpolated SH and full temporal filter.
			ProbeLightingSH probe_sh = interpolate_probe_sh(probes);
			diffuse = 4.0 * evaluate_sh_irradiance(lighting_normal, ao, probe_sh);
			backface_diffuse = 4.0 * evaluate_sh_irradiance(-m.normal, 1.0, probe_sh);
		}
		else
		{
			diffuse = 4.0 * evaluate_probes_sh_irradiance(lighting_normal, ao, probes);
		}
	}
	float3 raw_diffuse = diffuse;

	float moving = 0.0;
	if (valid)
	{
		[unroll] for (uint i = 0; i < 4; ++i)
			if (probes.weights[i] > 0.0)
				moving += probe_moving.Load(int3(probes.coords[i], 0)) * probes.weights[i];
	}
	// Keep out_rough_specular free of material_ao; lumen_composite applies material_specular_ao once.
	float3 specular = raw_diffuse;
	float diffuse_lerp = lumen_rough_reflections_diffuse_lerp(surface.roughness);
	if (valid && diffuse_lerp < 1.0)
	{
		float roughness = max(surface.roughness, SPG_ROUGH_SPECULAR_MIN_ROUGHNESS);
		specular = lerp(integrate_rough_specular(pixel, m, roughness, probes, ao, bent_normal, noise.b), raw_diffuse, diffuse_lerp);
	}
	// These models have no backface or iris irradiance. Reuse the second history
	// for the other GGX convolution so either lobe can fall back independently.
	if (tile_has_backface && valid && layered)
	{
		float4 data = gbuffer_d.Load(p);
		float secondary;
		float weight;
		ProbeMaterial layer = m;
		if (shading_model_id == SHADING_CLEAR_COAT)
		{
			ClearCoatData coat = unpack_clear_coat(data);
			secondary = coat.clear_coat_roughness;
			weight = coat.clear_coat;
			layer.normal = coat.clear_coat_normal_ws;
		}
		else
		{
			SubsurfaceProfileData sss = unpack_subsurface_lobes(data, surface.roughness);
			secondary = sss.secondary_roughness;
			weight = sss.dual_lobe_weight;
		}
		backface_diffuse = specular;
		if (weight > 0.0 && (secondary != surface.roughness || any(layer.normal != m.normal)))
		{
			float mix_diffuse = lumen_rough_reflections_diffuse_lerp(secondary);
			float3 layer_diffuse = raw_diffuse;
			if (shading_model_id == SHADING_CLEAR_COAT && mix_diffuse > 0.0)
				layer_diffuse = 4.0 * evaluate_probes_sh_irradiance(layer.normal, ao, probes);
			backface_diffuse = layer_diffuse;
			if (mix_diffuse < 1.0)
			{
				float r = max(secondary, SPG_ROUGH_SPECULAR_MIN_ROUGHNESS);
				backface_diffuse = lerp(integrate_rough_specular(pixel, layer, r, probes, ao, bent_normal, noise.b), layer_diffuse, mix_diffuse);
			}
		}
	}
	// Keep albedo and material AO out of the live set during SH and GGX evaluation.
	float4 ga = gbuffer_a.Load(p);
	float3 albedo = ga.rgb * (1.0 - surface.metallic);
	float3 material_ao = ao_multi_bounce(min(albedo, SPG_MAX_AO_MULTIBOUNCE_ALBEDO), ga.a);
	diffuse *= material_ao;
	if (shading_model_id == SHADING_EYE)
		backface_diffuse *= material_ao;
	float random_scalar = sample_blue_noise_scalar(blue_noise, pixel, sp.frame_index_mod8);
	out_diffuse[pixel] = quantize_for_float_render_target(diffuse, random_scalar, sp.quantization_error);
	if (tile_has_backface && uses_backface)
		out_backface_diffuse[pixel] = quantize_for_float_render_target(backface_diffuse, random_scalar, sp.quantization_error);
	out_rough_specular[pixel] = quantize_for_float_render_target(specular, random_scalar, sp.quantization_error);
	out_light_is_moving[pixel] = valid ? max(moving, 0.004) : 0.0;
}
