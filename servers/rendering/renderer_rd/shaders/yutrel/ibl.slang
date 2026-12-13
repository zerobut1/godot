import opaque_lighting;
import pbr;
import common;
import gbuffer;
import ibl_common;
import ibl_lighting;
import rt_reflection_common;
import world_gi;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(6, 0)]] SamplerState linear_clamp;
[[vk::binding(7, 0)]] TextureCube<float4> prefilter_cubemap;
[[vk::binding(8, 0)]] SamplerState cube_sampler;
[[vk::binding(9, 0)]] StructuredBuffer<float4> sh;
[[vk::binding(10, 0)]] ConstantBuffer<WorldGIUniformData> gi_data;
[[vk::binding(11, 0)]] Texture2DArray<float4> probe_irradiance;
[[vk::binding(12, 0)]] Texture2DArray<float2> probe_distance;
[[vk::binding(13, 0)]] Texture2DArray<float4> probe_data;
[[vk::binding(14, 0)]] Texture2D<float> ao_texture;

[[vk::binding(15, 0)]] Texture2D<float4> rt_reflection_texture;
[[vk::binding(16, 0)]] Texture2D<float4> gbuffer_d;

[[vk::push_constant]] ConstantBuffer<IBLParams> params;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

Output::Targets evaluate_ibl_pass<Output : IOpaqueLightingOutput>(float4 position)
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
	ShadingData p = Output::prepare(surface, frame, world, dfg_lut, linear_clamp);
	WorldGIResources gi_res = world_gi_resources(probe_irradiance, probe_distance, probe_data, linear_clamp);
	float ao = surface.material_ao * load_viewport_ao(ao_texture, pixel.xy - int2(frame.viewport_origin));
	ReflectionLobe lobe = resolve_reflection_lobe(p.shading_model_id, surface.roughness, p.N, surface.custom_data, params.max_roughness);
	LightingContribution lighting = evaluate_ibl(p, ao, params, prefilter_cubemap, cube_sampler, sh, lobe,
			world, gi_data, gi_res, load_viewport_reflection(rt_reflection_texture, pixel.xy - int2(frame.viewport_origin)), p.is_subsurface);
	return Output::pack(lighting, 0.0);
}

[shader("fragment")]
SingleLightingTargets fragment_main(float4 position : SV_Position)
{
	return evaluate_ibl_pass<SingleLightingOutput>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_sss(float4 position : SV_Position)
{
	return evaluate_ibl_pass<SplitSSSLightingOutput>(position);
}
