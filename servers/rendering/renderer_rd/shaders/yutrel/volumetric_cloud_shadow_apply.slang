import common;
import volumetric_cloud_shadow_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float> scene_depth;
[[vk::binding(2, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> shadow_mask;
[[vk::binding(3, 0)]] Texture2D<float2> shadow_map;
[[vk::binding(4, 0)]] SamplerState linear_clamp;

struct MaskParams
{
	CloudShadowProjection projection;
	uint2 size;
	uint has_existing_shadow;
	uint padding;
};
[[vk::push_constant]] ConstantBuffer<MaskParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(tid.xy >= params.size))
		return;

	uint2 pixel = tid.xy + uint2(frame.viewport_origin);
	float depth = scene_depth.Load(int3(pixel, 0));
	float visibility = 1.0;
	if (depth > 0.0)
	{
		float3 world = reconstruct_world_position(float2(pixel) + 0.5, depth, frame);
		visibility = sample_cloud_shadow(world, params.projection, shadow_map, linear_clamp);
	}
	if (params.has_existing_shadow != 0u)
		visibility *= shadow_mask[pixel];
	shadow_mask[pixel] = visibility;
}
