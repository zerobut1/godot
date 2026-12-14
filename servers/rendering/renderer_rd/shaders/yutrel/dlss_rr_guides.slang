import brdf;
import common;
import gbuffer;
import hair_lighting;
import pbr;
import rt_reflection_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float> scene_depth;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(4, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(5, 0)]] Texture2D<float4> gbuffer_d;
[[vk::binding(6, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(7, 0)]] SamplerState linear_sampler;
[[vk::binding(8, 0)]] Texture2D<float4> reflection_hit_tex;
[[vk::binding(9, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> out_diffuse_albedo;
[[vk::binding(10, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> out_specular_albedo;
[[vk::binding(11, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_normals_roughness;
[[vk::binding(12, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> out_specular_hit_distance;

struct GuidesParams
{
	uint2 size;
	uint hit_source_mode; // 0 = none, 1 = Lumen R, 2 = raw RT reflection A, 3 = path tracer R
	float reflection_max_roughness;
};
[[vk::push_constant]] ConstantBuffer<GuidesParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(tid.xy >= params.size))
	{
		return;
	}

	int3 coord = int3(int2(tid.xy) + int2(frame.viewport_origin), 0);
	float depth = scene_depth.Load(coord);
	if (depth <= 0.0)
	{
		// Per NVIDIA DLSS-RR Integration Guide (3.4.1 / 3.4.9): sky defaults to 0.5 diffuse albedo and FP16_MAX hit distance.
		out_diffuse_albedo[tid.xy] = float4(0.5, 0.5, 0.5, 1.0);
		out_specular_albedo[tid.xy] = float4(0.0, 0.0, 0.0, 1.0);
		out_normals_roughness[tid.xy] = float4(0.0);
		out_specular_hit_distance[tid.xy] = 65504.0;
		return;
	}

	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(coord), gbuffer_b.Load(coord), gbuffer_c.Load(coord), gbuffer_d.Load(coord));
	if (surface.shading_model_id == SHADING_UNLIT)
	{
		out_diffuse_albedo[tid.xy] = float4(0.0);
		out_specular_albedo[tid.xy] = float4(0.0);
		out_normals_roughness[tid.xy] = float4(normalize_or(surface.normal_ws, float3(0.0, 1.0, 0.0)), 1.0);
		out_specular_hit_distance[tid.xy] = 0.0;
		return;
	}

	float3 world = reconstruct_world_position(float2(coord.xy) + 0.5, depth, frame);
	ShadingData p = prepare_shading(surface, frame, world, dfg_lut, linear_sampler, true);

	bool path_tracing = params.hit_source_mode == 3u;
	// Match the PT's directional diffuse budget, including the integrated
	// dual-lobe skin response and the cornea above both iris and sclera.
	float3 diffuse_albedo = path_tracing ? p.diffuse * saturate(1.0 - p.specular_albedo) : p.diffuse;
	float3 specular_albedo = p.specular_albedo;
	float3 normal_ws = normalize_or(p.N, float3(0.0, 1.0, 0.0));
	float roughness = clamp(p.dual_lobe_weight > 0.0
			? lerp(p.perceptual_roughness, p.secondary_perceptual_roughness, p.dual_lobe_weight)
			: p.perceptual_roughness, 0.0, 1.0);
	if (p.shading_model_id == SHADING_HAIR)
	{
		float3 env_L = normalize_or(p.V - p.hair_tangent * dot(p.V, p.hair_tangent), p.N);
		float3 hair_spec_bsdf = evaluate_hair_bsdf(p.diffuse, p.hair_roughness, p.hair_specular, p.hair_scatter, 0.0,
				p.hair_tangent, p.N, p.V, env_L, 1.0, 0.2, HAIR_COMPONENT_R | HAIR_COMPONENT_TRT);
		diffuse_albedo = p.diffuse;
		specular_albedo = 2.0 * PI * hair_spec_bsdf;
		roughness = clamp(p.hair_roughness, 0.0, 1.0);
	}
	else if (p.cloth_weight > 0.0)
	{
		diffuse_albedo *= p.cloth_transmission;
		specular_albedo *= p.cloth_transmission;
		float3 sheen = p.cloth_fuzz_color * (p.cloth_dir_albedo * p.cloth_weight);
		if (path_tracing)
			specular_albedo += sheen;
		else
			diffuse_albedo += sheen;
	}
	else if (p.clear_coat > 0.0)
	{
		float coat_trans = path_tracing
				? lerp(1.0, p.clear_coat_direct_transmission, p.clear_coat)
				: saturate(1.0 - p.clear_coat_response);
		float3 base_spec = p.specular_albedo * coat_trans;
		diffuse_albedo *= coat_trans;
		specular_albedo = base_spec + float3(p.clear_coat_response);
		float base_spec_luma = dot(base_spec, float3(0.2126390059, 0.7151686788, 0.0721923154));
		float w_coat = p.clear_coat_response / max(p.clear_coat_response + base_spec_luma, 1e-4);
		normal_ws = normalize_or(lerp(normal_ws, p.clear_coat_normal, w_coat), normal_ws);
		roughness = clamp(lerp(roughness, p.clear_coat_perceptual_roughness, w_coat), 0.0, 1.0);
	}
	else if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
	{
		diffuse_albedo += p.foliage_subsurface * (1.0 / PI);
	}

	float hit_dist = 0.0;
	if (params.hit_source_mode == 1u || path_tracing)
	{
		hit_dist = max(reflection_hit_tex.Load(int3(tid.xy, 0)).r, 0.0);
	}
	else if (params.hit_source_mode == 2u)
	{
		float raw_a = reflection_hit_tex.Load(int3(tid.xy, 0)).a;
		hit_dist = raw_a > 0.0 ? raw_a : 0.0;
	}

	float safe_hit = isfinite(hit_dist) ? min(max(hit_dist, 0.0), 65504.0) : 0.0;
	// PT samples the full specular mixture. Keep its stable blended guides
	// independent of the stochastic lobe choice and reflection cutoffs.
	if (!path_tracing && safe_hit > 0.0 && (p.clear_coat > 0.0 || p.dual_lobe_weight > 0.0))
	{
		// The single hit distance belongs to the traced lobe, even if its
		// contribution is smaller than the untraced layer's environment term.
		ReflectionLobe lobe = resolve_reflection_lobe(p.shading_model_id, surface.roughness, p.N,
				surface.custom_data, params.reflection_max_roughness);
		if (lobe.traced)
		{
			normal_ws = lobe.normal;
			roughness = max(lobe.roughness, MIN_PERCEPTUAL_ROUGHNESS);
		}
	}
	out_diffuse_albedo[tid.xy] = float4(sanitize_finite(saturate(diffuse_albedo)), 1.0);
	out_specular_albedo[tid.xy] = float4(sanitize_finite(saturate(specular_albedo)), 1.0);
	out_normals_roughness[tid.xy] = float4(sanitize_finite(normal_ws), roughness);
	out_specular_hit_distance[tid.xy] = safe_hit;
}
