import common;
import gbuffer;
import pbr;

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
	uint hit_source_mode; // 0 = none, 1 = R channel (Lumen), 2 = A channel (RT reflection raw)
	uint pad;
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

	float3 diffuse_albedo;
	float3 specular_albedo;
	if (p.shading_model_id == SHADING_HAIR)
	{
		diffuse_albedo = saturate(p.diffuse);
		specular_albedo = float3(0.04);
	}
	else if (p.cloth_weight > 0.0)
	{
		diffuse_albedo = saturate(p.diffuse * p.cloth_transmission + p.cloth_fuzz_color * (p.cloth_dir_albedo * p.cloth_weight));
		specular_albedo = saturate(p.specular_albedo * p.cloth_transmission);
	}
	else
	{
		diffuse_albedo = saturate(p.diffuse);
		specular_albedo = saturate(p.specular_albedo);
	}

	float3 normal_ws = normalize_or(p.N, float3(0.0, 1.0, 0.0));
	float roughness = clamp(p.perceptual_roughness, 0.0, 1.0);

	float hit_dist = 0.0;
	if (params.hit_source_mode == 1u)
	{
		hit_dist = max(reflection_hit_tex.Load(int3(tid.xy, 0)).r, 0.0);
	}
	else if (params.hit_source_mode == 2u)
	{
		float raw_a = reflection_hit_tex.Load(int3(tid.xy, 0)).a;
		hit_dist = raw_a > 0.0 ? raw_a : 0.0;
	}

	float safe_hit = isfinite(hit_dist) ? min(max(hit_dist, 0.0), 65504.0) : 0.0;
	out_diffuse_albedo[tid.xy] = float4(sanitize_finite(diffuse_albedo), 1.0);
	out_specular_albedo[tid.xy] = float4(sanitize_finite(specular_albedo), 1.0);
	out_normals_roughness[tid.xy] = float4(sanitize_finite(normal_ws), roughness);
	out_specular_hit_distance[tid.xy] = safe_hit;
}
