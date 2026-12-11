import common;
import gbuffer;
import local_lights;
import opaque_lighting;
import pbr;

[[vk::binding(0, 0)]] public ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] public Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(6, 0)]] SamplerState dfg_sampler;
[[vk::binding(7, 0)]] Texture2D<float4> gbuffer_d;
[[vk::binding(8, 0)]] StructuredBuffer<uint> complex_tile_list;
[[vk::binding(0, 2)]] ParameterBlock<ClusteredLocalLights> clustered_lights;

public interface ILocalLightShadowFactory
{
	associatedtype Shadows : ILocalLightShadows;
	static Shadows make(int2 pixel, float depth, float3 world, float3 N, bool has_shadowed);
}

public struct UnshadowedLocalLightFactory : ILocalLightShadowFactory
{
	public typealias Shadows = UnshadowedLocalLights;

	public static Shadows make(int2 pixel, float depth, float3 world, float3 N, bool has_shadowed)
	{
		return UnshadowedLocalLights();
	}
};

public float4 tile_quad_position(uint vertex_id, uint instance_id)
{
	uint packed = complex_tile_list[instance_id];
	uint2 tile = uint2(packed & 0xFFFFu, packed >> 16);
	uint corner = vertex_id < 3u ? vertex_id : (6u - vertex_id);
	float2 px = float2((tile + uint2(corner & 1u, corner >> 1)) * 8u);
	return float4(px * frame.inv_viewport_size * 2.0 - 1.0, 0.0, 1.0);
}

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("vertex")]
float4 vertex_main_tile(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID) : SV_Position
{
	return tile_quad_position(vertex_id, instance_id);
}

public SingleLightingTargets evaluate_local_light_standard<F : ILocalLightShadowFactory>(float4 position)
{
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 c = gbuffer_c.Load(pixel);
	if (depth <= 0.0 || decode_shading_model_id(c.a) != SHADING_STANDARD)
	{
		discard;
	}
	float3 world = reconstruct_world_position(position.xy, depth, frame);
	uint2 list = clustered_lights.cluster_list(position.xy, world);
	if (cluster_light_count(list) == 0)
	{
		discard;
	}
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c);
	StandardLocalLightSurface s = prepare_standard_local_light_surface(surface, frame, world, dfg_lut, dfg_sampler);
	F::Shadows shadows = F::make(pixel.xy, depth, world, s.N, cluster_has_shadowed_light(list));
	float3 lighting = clustered_lights.shade_list_standard(list, world, s, shadows);
	return SingleLightingOutput::pack({ lighting, float3(0.0) }, -65504.0);
}

bool is_helper_invocation()
{
	return spirv_asm { result:$$bool = OpLoad builtin(HelperInvocation:bool); };
}

public Output::Targets evaluate_local_light_complex<Output : IOpaqueLightingOutput, F : ILocalLightShadowFactory>(float4 position)
{
	if (is_helper_invocation())
	{
		return Output::pack({ float3(0.0), float3(0.0) }, 0.0);
	}
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 c = gbuffer_c.Load(pixel);
	uint shading_model_id = decode_shading_model_id(c.a);
	if (depth <= 0.0 || shading_model_id <= SHADING_STANDARD || shading_model_id == SHADING_FORWARD_LIT)
	{
		discard;
	}
	float3 world = reconstruct_world_position(position.xy, depth, frame);
	uint2 list = clustered_lights.cluster_list(position.xy, world);
	if (cluster_light_count(list) == 0)
	{
		discard;
	}
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c, gbuffer_d.Load(pixel));
	ShadingData p = Output::prepare(surface, frame, world, dfg_lut, dfg_sampler);

	F::Shadows shadows = F::make(pixel.xy, depth, world, p.N, cluster_has_shadowed_light(list));
	LightingContribution lighting = clustered_lights.shade_list(list, world, p, shadows, p.is_subsurface);
	return Output::pack(lighting, -65504.0);
}

[shader("fragment")]
SingleLightingTargets fragment_main_standard(float4 position : SV_Position)
{
	return evaluate_local_light_standard<UnshadowedLocalLightFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_standard_sss(float4 position : SV_Position)
{
	return { evaluate_local_light_standard<UnshadowedLocalLightFactory>(position).scene_color, float4(0.0) };
}

[shader("fragment")]
SingleLightingTargets fragment_main_complex(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SingleLightingOutput, UnshadowedLocalLightFactory>(position);
}

[shader("fragment")]
SplitLightingTargets fragment_main_complex_sss(float4 position : SV_Position)
{
	return evaluate_local_light_complex<SplitSSSLightingOutput, UnshadowedLocalLightFactory>(position);
}
