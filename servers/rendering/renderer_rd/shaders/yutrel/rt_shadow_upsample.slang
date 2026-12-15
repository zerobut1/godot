import common;
import rt_shadow_common;
import rtao_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> full_normal;
[[vk::binding(2, 0)]] Texture2D<float> full_depth;
[[vk::binding(3, 0)]] Texture2D<float> input_shadow;
[[vk::binding(4, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> shadow_mask;

[[vk::binding(5, 0)]] Texture2D<uint2> half_surface;
[[vk::binding(6, 0)]] Texture2D<float> tile_visibility;

struct UpsampleParams
{
	ShadowGrid grid;
	float opacity;
	uint use_tile_visibility;
};
[[vk::push_constant]] ConstantBuffer<UpsampleParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	int2 full_size = params.grid.full_size;
	int2 pixel = int2(tid.xy) + int2(frame.viewport_origin);
	if (params.grid.pixel_scale == 1)
	{
		if (all(tid.xy < uint2(full_size)))
			shadow_mask[pixel] = lerp(1.0, input_shadow.Load(int3(tid.xy, 0)), params.opacity);
		return;
	}
	int2 tile_origin = int2(group.xy) * 4;
	if (params.use_tile_visibility != 0)
	{
		// The 5x5 half-res cache reads [4g, 4g+4]. Including denoising,
		// [4g-7, 4g+11] fits in the 5x5 temporal tiles around floor(g/2).
		float uniform_vis = tile_visibility.Load(int3(group.xy / 2, 0));
		if (uniform_vis >= 0)
		{
			if (any(tid.xy >= uint2(full_size)))
				return;
			if (uniform_vis == 1)
				shadow_mask[pixel] = 1;
			else
				shadow_mask[pixel] = full_depth.Load(int3(pixel, 0)) > 0 ? lerp(1.0, 0.0, params.opacity) : 1.0;
			return;
		}
	}
	cache_half_visibility(lane, tile_origin, full_size, frame, half_surface, input_shadow);
	if (any(tid.xy >= uint2(full_size)))
		return;
	float depth = full_depth.Load(int3(pixel, 0));
	if (depth <= 0)
	{
		shadow_mask[pixel] = 1;
		return;
	}
	float3 world = reconstruct_world_position(pixel + 0.5, depth, frame);
	float3 N = normalize_or(full_normal.Load(int3(pixel, 0)).rgb * 2 - 1, float3(0, 0, 1));
	float3 Ng = geometric_normal(full_depth, frame, pixel, full_size, depth, world, N);
	float inv_sigma = rcp(max(0.001, 0.75 * params.grid.footprint(world, frame)));
	float filtered = upsample_visibility(int2(tid.xy), tile_origin, world, Ng, depth, inv_sigma, true);
	shadow_mask[pixel] = lerp(1.0, filtered, params.opacity);
}
