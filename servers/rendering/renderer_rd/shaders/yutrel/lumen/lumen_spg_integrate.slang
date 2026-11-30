import lumen_spg_irradiance_common;
import brdf;
import shading_models;

[[vk::binding(15)]] Texture2D<float4> gbuffer_a;
[[vk::binding(16)]] Texture2D<float> probe_moving;
[[vk::binding(17)]] Texture2D<uint> adaptive_header;
[[vk::binding(18)]] [[vk::image_format("r16ui")]] Texture2D<uint> adaptive_indices;
[[vk::binding(19)]] Texture2D<float4> radiance_with_border;
[[vk::binding(20)]] SamplerState linear_clamp;
[[vk::binding(21)]] RWTexture2D<float4> out_diffuse;
[[vk::binding(22)]] RWTexture2D<float4> out_rough_specular;
[[vk::binding(23)]] RWTexture2D<float> out_light_is_moving;
[[vk::binding(24)]] Texture2D<uint> raw_short_range_ao;
[[vk::binding(25)]] Texture2D<float4> gbuffer_d;

float2 full_res_jitter(uint2 pixel, ProbeMaterial m)
{
	float fade = saturate((m.scene_z - SPG_FULL_RES_JITTER_FADE_DIST_M) / SPG_FULL_RES_JITTER_FADE_DIST_M);
	float width = sp.full_res_jitter_width * lerp(1.0, 0.5, fade);
	float2 e = float2(rand3d_pcg16(uint3(pixel, sp.state_frame_index)).xy) / 65536.0;
	float2 offset = (e * 2.0 - 1.0) * float(sp.downsample_factor) * width;
	uint2 jittered = uint2(clamp(float2(pixel) + offset, 0.0, float2(sp.viewport_size - 1u)));
	float device_z = scene_depth.Load(int3(jittered + sp.viewport_origin, 0));
	if (device_z > 0.0)
	{
		float3 world = world_from_uv((float2(jittered) + 0.5) / float2(sp.viewport_size), device_z);
		float relative = abs(dot(world - m.position, m.normal)) / max(m.scene_z, 1e-4);
		if (exp2(-1000000.0 * relative * relative) > 0.01)
			return offset;
	}
	return 0;
}

float3 interpolate_from_screen_probes(float3 dir, ProbeSample probes)
{
	float2 offset = inverse_equi_area_spherical_mapping(dir) * sp.sample_radiance_probe_uv_mul + sp.sample_radiance_probe_uv_add;
	float3 rad = 0;
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		float2 uv = probes.coords[i] * sp.sample_radiance_atlas_uv_mul + offset;
		rad += radiance_with_border.SampleLevel(linear_clamp, uv, 0).rgb * probes.weights[i];
	}
	return rad;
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
	float2 xy = sqrt(saturate(1.0 - z * z)) * float2(cos(phi), sin(phi));
	float3 h = float3(xy, z) + vh;
	return normalize(float3(alpha * h.xy, max(0.0, h.z)));
}

float lighting_luminance(float3 c) { return dot(c, float3(0.2126390059, 0.7151686788, 0.0721923154)); }
float3 tonemap_lighting(float3 c) { c = max(c, 0.0); return c / (1.0 + lighting_luminance(c)); }
float3 inverse_tonemap_lighting(float3 c) { return c / max(1.0 - lighting_luminance(c), 1e-4); }

float3 integrate_rough_specular(uint2 pixel, ProbeMaterial m, float roughness, ProbeSample probes, float ao, float3 bent_normal)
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
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		float2 e = hammersley16(i, 4u, seed);
		e.y = (e.y - 0.5) * 0.9 + 0.5;
		float3 tangent_h = importance_sample_visible_ggx(e, alpha, tangent_v);
		float3 h = normalize(tangent * tangent_h.x + bitangent * tangent_h.y + n * tangent_h.z);
		float3 l = normalize(2.0 * dot(v, h) * h - v);
		sum += tonemap_lighting(interpolate_from_screen_probes(l, probes) * occlusion);
	}
	return inverse_tonemap_lighting(sum * 0.25);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeIntegrateCS(uint3 tid : SV_DispatchThreadID)
{
	uint2 pixel = tid.xy;
	if (any(pixel >= sp.viewport_size))
		return;
	int3 p = int3(pixel + sp.viewport_origin, 0);
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(p), gbuffer_b.Load(p), gbuffer_c.Load(p), gbuffer_d.Load(p));
	ProbeMaterial m = make_probe_material((float2(pixel) + 0.5) / float2(sp.viewport_size), scene_depth.Load(p), surface);
	if (!m.valid)
	{
		out_diffuse[pixel] = 0;
		out_rough_specular[pixel] = 0;
		out_light_is_moving[pixel] = 0;
		return;
	}

	ProbeSample probes = calculate_upsample_interpolation_weights(adaptive_header, adaptive_indices, pixel, full_res_jitter(pixel, m), m);
	bool valid = normalize_probe_weights(probes);
	float3 albedo = surface.base_color * (1.0 - surface.metallic);
	float ao = 1.0;
	float3 lighting_normal = m.normal, bent_normal = m.normal;
	if (sp.srao_enabled != 0 && sp.srao_apply_during_integration != 0)
	{
		bent_normal = unpack_screen_bent_normal(raw_short_range_ao.Load(int3(pixel, 0)));
		ao = saturate(length(bent_normal));
		float3 unit_bent = ao > 1e-4 ? bent_normal / ao : m.normal;
		lighting_normal = normalize_or(lerp(unit_bent, m.normal, ao), m.normal);
	}
	ProbeLightingSH probe_sh = interpolate_probe_sh(probes);
	float3 diffuse;
	if (surface.shading_model_id == SHADING_HAIR)
	{
		// Uniform spherical radiance average matching UE5 SampleHairBxDF (L0 band / Y00 eliminates L2 bias).
		float3 sphere_avg = max(float3(probe_sh.channel[0].v0.x, probe_sh.channel[1].v0.x, probe_sh.channel[2].v0.x) / 0.282095, 0.0);
		diffuse = sphere_avg * (PI * ao);
	}
	else if (surface.shading_model_id == SHADING_EYE)
	{
		EyeData eye = unpack_eye(surface.custom_data);
		float3 sclera_irr = 4.0 * PI * evaluate_sh_irradiance(lighting_normal, ao, probe_sh);
		float iris_mask = saturate(eye.iris_mask);
		if (iris_mask > 0.0)
		{
			float3 iris_irr = 4.0 * PI * evaluate_sh_irradiance(eye.iris_normal_ws, ao, probe_sh);
			diffuse = lerp(sclera_irr, iris_irr, iris_mask);
		}
		else
		{
			diffuse = sclera_irr;
		}
	}
	else
	{
		diffuse = 4.0 * PI * evaluate_sh_irradiance(lighting_normal, ao, probe_sh);
	}
	diffuse *= ao_multi_bounce(min(albedo, SPG_MAX_AO_MULTIBOUNCE_ALBEDO), surface.material_ao);
	diffuse /= PI;

	float moving = 0.0;
	[unroll] for (uint i = 0; i < 4; ++i)
		moving += probe_moving.Load(int3(probes.coords[i], 0)) * probes.weights[i];
	float3 specular = diffuse;
	float diffuse_lerp = lumen_rough_reflections_diffuse_lerp(surface.roughness);
	if (diffuse_lerp < 1.0)
	{
		float roughness = max(surface.roughness, SPG_ROUGH_SPECULAR_MIN_ROUGHNESS);
		specular = lerp(integrate_rough_specular(pixel, m, roughness, probes, ao, bent_normal), diffuse, diffuse_lerp);
	}
	uint3 seed = uint3(pixel, sp.frame_index_mod8);
	out_diffuse[pixel] = float4(quantize_for_float_render_target(diffuse, seed, sp.quantization_error), 0);
	out_rough_specular[pixel] = float4(quantize_for_float_render_target(specular, seed, sp.quantization_error), 0);
	out_light_is_moving[pixel] = valid ? max(moving, 0.004) : 0.0;
}
