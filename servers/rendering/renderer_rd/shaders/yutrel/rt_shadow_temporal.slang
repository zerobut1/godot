import common;
import temporal_reprojection;
import rt_shadow_common;
import rtao_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<FrameData> prev_frame;
[[vk::binding(2, 0)]] Texture2D<uint2> curr_surface;
[[vk::binding(3, 0)]] Texture2D<uint2> prev_surface;
[[vk::binding(4, 0)]] Texture2D<float2> raw_shadow;
[[vk::binding(5, 0)]] Texture2D<float4> prev_history;
[[vk::binding(6, 0)]] Texture2D<float2> work_velocity;
[[vk::binding(7, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> curr_history;
[[vk::binding(8, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> tile_minmax;

struct TemporalParams
{
	ShadowGrid grid;
	uint has_history;
	float max_history, dt_scale;
};
[[vk::push_constant]] ConstantBuffer<TemporalParams> params;

float4 accumulate_history(int2 coord, int2 size, float4 nd)
{
	int2 pixel = params.grid.frame_pixel(coord, frame);
	float depth = nd.w;
	float2 raw = raw_shadow.Load(int3(coord, 0));
	float4 result = float4(raw, 1, 0);
	if (depth > 0)
	{
		float3 world = reconstruct_world_position(pixel + 0.5, depth, frame);
		float3 N = nd.xyz;
		float threshold = max(0.02, 0.02 * length(frame.camera_position.xyz - world));
		float4 curr_plane_c = surface_plane_coeffs(world, N, frame);
		float sum = raw.x, sum2 = raw.x * raw.x, taps = 1;
		[unroll] for (int y = -1; y <= 1; ++y)
		{
			[unroll] for (int x = -1; x <= 1; ++x)
			{
				if (x == 0 && y == 0)
					continue;
				int2 tap = coord + int2(x, y);
				if (any(tap < 0) || any(tap >= size))
					continue;
				float4 tap_nd = load_surface(curr_surface, tap);
				if (tap_nd.w <= 0 || dot(N, tap_nd.xyz) <= 0.75)
					continue;
				int2 p = params.grid.frame_pixel(tap, frame);
				if (!plane_compatible(curr_plane_c, frame.inv_view_projection[3], surface_clip(p, tap_nd.w, frame), threshold))
					continue;
				float2 v = raw_shadow.Load(int3(tap, 0));
				result.g = max(result.g, v.g);
				sum += v.x;
				sum2 += v.x * v.x;
				taps++;
			}
		}
		float weight_sum = 0;
		float3 history_sum = 0;
		if (params.has_history != 0)
		{
			float2 vel = work_velocity.Load(int3(params.grid.pixel_scale == 1 ? pixel : coord, 0));
			SurfaceReprojection reproj = reproject_surface(pixel, vel, world, frame, prev_frame);
			history_sum = gather_surface_history(prev_surface, prev_history, reproj, world, N, threshold,
					frame, prev_frame, params.grid.pixel_scale, params.grid.full_size, size, weight_sum).rgb;
		}
		if (weight_sum > 1e-4)
		{
			float3 history = history_sum / weight_sum;
			float count = min(history.z + 1, params.max_history);
			float alpha = 1 - pow(1 - rcp(params.max_history), params.dt_scale);
			if (count < params.max_history)
				alpha = max(alpha, rcp(count));
			float clamp_weight = saturate((taps - 4.0) / 5.0) * 0.25;
			if (count >= 4 && clamp_weight > 0.0)
			{
				float mean = sum / taps;
				float extent = 2 * sqrt(max(0, sum2 / taps - mean * mean));
				history.x = lerp(history.x, clamp(history.x, mean - extent, mean + extent), clamp_weight);
			}
			result = float4(lerp(history.xy, result.rg, alpha), count, 0);
		}
	}
	return result;
}

groupshared uint min_vis, max_vis;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
	{
		min_vis = 0xffffffffu;
		max_vis = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	int2 size = params.grid.work_size();
	if (all(tid.xy < uint2(size)))
	{
		float4 nd = load_surface(curr_surface, int2(tid.xy));
		float4 result = accumulate_history(int2(tid.xy), size, nd);
		curr_history[tid.xy] = result;
		// Nonnegative visibility has the same ordering as its unsigned bits.
		// Sky (1) cannot lower the minimum, but must contribute to the maximum.
		if (nd.w > 0)
			InterlockedMin(min_vis, asuint(result.x));
		InterlockedMax(max_vis, asuint(result.x));
	}
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0)
	{
		// Tag the all-sky (1, 1) range with the sign of the minimum. Both
		// magnitudes round to the same FP16 values as the history image.
		tile_minmax[group.xy] = float2(min_vis == 0xffffffffu ? -1.0 : asfloat(min_vis), asfloat(max_vis));
	}
}
