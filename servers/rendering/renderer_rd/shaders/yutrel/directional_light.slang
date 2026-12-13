import common;
import gbuffer;
import opaque_lighting;
import pbr;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(6, 0)]] SamplerState dfg_sampler;

[[vk::binding(7, 0)]] Texture2D<float> shadow_mask;
[[vk::binding(8, 0)]] Texture2D<float4> gbuffer_d;

struct DirectionalLightParams
{
	float4 direction;
	float3 radiance;
	uint has_shadow;
};
[[vk::push_constant]] ConstantBuffer<DirectionalLightParams> light;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

Output::Targets evaluate_directional_light<Output : IOpaqueLightingOutput>(float4 position)
{
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 c = gbuffer_c.Load(pixel);
	if (depth <= 0.0 || !is_deferred_lit_shading_model(decode_shading_model_id(c.a)))
	{
		discard;
	}
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c, gbuffer_d.Load(pixel));
	float3 world = reconstruct_world_position(position.xy, depth, frame);
	ShadingData p = Output::prepare(surface, frame, world, dfg_lut, dfg_sampler);

	LightingContribution lighting = {};
	float3 L = light.direction.xyz;
	float NoL = saturate(dot(p.N, L));
	if (p.shading_model_id == SHADING_EYE)
	{
		if (NoL > 0.0 || (p.iris_mask > 0.0 && dot(p.iris_normal, L) > 0.0))
		{
			float visibility = light.has_shadow != 0 ? shadow_mask.Load(pixel) : 1.0;
			lighting = evaluate_eye_direct(p, L, light.radiance, visibility, p.is_subsurface);
		}
	}
	else if (p.shading_model_id == SHADING_HAIR)
	{
		float visibility = light.has_shadow != 0 ? shadow_mask.Load(pixel) : 1.0;
		lighting = evaluate_hair_direct(p, L, light.radiance, visibility);
	}
	else if (p.shading_model_id == SHADING_TWO_SIDED_FOLIAGE)
	{
		float visibility = light.has_shadow != 0 ? shadow_mask.Load(pixel) : 1.0;
		lighting = evaluate_two_sided_foliage_direct(p, L, light.radiance, visibility);
	}
	else if (NoL > 0.0 || clear_coat_faces_light(p, L))
	{
		float visibility = light.has_shadow != 0 ? shadow_mask.Load(pixel) : 1.0;
		lighting = direct_light_contribution(p, L, NoL, light.radiance, visibility, p.is_subsurface);
	}
	return Output::pack(lighting, -65504.0);
}

[shader("fragment")]
SingleLightingTargets fragment_main(float4 position : SV_Position)
{
	return evaluate_directional_light<SingleLightingOutput>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_sss(float4 position : SV_Position)
{
	return evaluate_directional_light<SplitSSSLightingOutput>(position);
}
