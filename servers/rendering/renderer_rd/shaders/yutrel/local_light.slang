import common;
import gbuffer;
#include "opaque_lighting.slang"
import local_lights;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2, 0)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3, 0)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4, 0)]] Texture2D<float> scene_depth;
[[vk::binding(5, 0)]] Texture2D<float2> dfg_lut;
[[vk::binding(6, 0)]] SamplerState dfg_sampler;
[[vk::binding(7, 0)]] Texture2D<float4> gbuffer_d;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
LightingTargets fragment_main(float4 position : SV_Position)
{
	int3 pixel = int3(int2(position.xy), 0);
	float depth = scene_depth.Load(pixel);
	float4 c = gbuffer_c.Load(pixel);
	if (depth <= 0.0 || c.a == 0.0)
	{
		discard;
	}
	SurfaceData surface = decode_gbuffer(gbuffer_a.Load(pixel), gbuffer_b.Load(pixel), c, gbuffer_d.Load(pixel));
	float3 world = reconstruct_world_position(position.xy, depth, frame);
	ShadingData p = prepare_opaque_shading(surface, frame, world, dfg_lut, dfg_sampler);

#ifdef LOCAL_LIGHT_RT
	float3 Ng = geometric_normal(scene_depth, frame, pixel.xy, int2(round(1 / frame.inv_viewport_size)), depth, world, p.N);
	LocalLightRay shadows = { offset_ray_origin(world, Ng), Ng, 0.002 };
#else
	UnshadowedLocalLights shadows;
#endif
	LightingContribution lighting = shade_cluster(position.xy, world, p, shadows, p.is_subsurface);
	return lighting_targets(lighting, -65504.0);
}
