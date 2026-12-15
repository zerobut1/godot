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
[[vk::binding(6, 0)]] Texture2D<float4> velocity;
[[vk::binding(7, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> curr_history;
[[vk::binding(8, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> tile_minmax;

struct TemporalParams
{
	ShadowGrid grid;
	uint has_history, samples;
	float max_history;
};
[[vk::push_constant]] ConstantBuffer<TemporalParams> params;

groupshared float4 tile_surface[10][10];
groupshared float2 tile_raw[10][10];
groupshared uint min_vis, max_vis;

// Encode the blocker radius as the Gaussian weight one work texel away.
// The three passes add variance, so keep compact penumbrae narrow. Only
// wide penumbrae can use the full kernel. With subpixel jitter, bilinear
// reprojection already provides part of the spatial filtering.
float blocker_weight(float radius)
{
	float scale = lerp(0.15, 0.25, smoothstep(11.0, 19.0, radius));
	if (any(frame.jitter_uv != 0))
		scale *= 0.8;
	float sigma = min(5.0, radius * scale * rsqrt(sqrt(float(params.samples))));
	return sigma > 0.2 ? exp(-0.5 / (sigma * sigma)) : 0.0;
}

// History stores unfiltered visibility, stabilized blocker weight, the
// effective frame count and the local mean for detecting motion.
float4 accumulate_history(int2 coord, int2 local, int2 size)
{
	float4 nd = tile_surface[local.y][local.x];
	if (nd.w <= 0)
		return float4(1, 0, 1, 1);

	int2 pixel = params.grid.frame_pixel(coord, frame);
	float3 world = reconstruct_world_position(pixel + 0.5, nd.w, frame);
	float threshold = max(0.001, 0.75 * params.grid.footprint(world, frame));
	float4 plane = surface_plane_coeffs(world, nd.xyz, frame);
	float2 raw = tile_raw[local.y][local.x];
	float radius = raw.y;
	float sum = raw.x, sum2 = raw.x * raw.x, taps = 1;
	[unroll] for (int y = -1; y <= 1; ++y)
	{
		[unroll] for (int x = -1; x <= 1; ++x)
		{
			if (x == 0 && y == 0)
				continue;
			int2 q = local + int2(x, y);
			float4 tap_nd = tile_surface[q.y][q.x];
			if (tap_nd.w <= 0 || dot(nd.xyz, tap_nd.xyz) <= 0.75)
				continue;
			int2 p = params.grid.frame_pixel(coord + int2(x, y), frame);
			if (!plane_compatible(plane, frame.inv_view_projection[3], surface_clip(p, tap_nd.w, frame), threshold))
				continue;
			float2 v = tile_raw[q.y][q.x];
			// Like SSD's closest occluder, extend support onto misses once.
			// A distant blocker can never enlarge a contact radius.
			radius = min(radius, v.y);
			sum += v.x;
			sum2 += v.x * v.x;
			taps++;
		}
	}
	float mean = sum / taps;
	float visibility = raw.x, count = 1;
	float local_mean = mean;
	// A miss is not a zero-distance hit. Use modest support until the
	// neighborhood has seen a blocker. Never reproject the miss sentinel.
	float spatial = radius == SHADOW_MISS ? exp(-0.5 / (0.75 * 0.75)) : blocker_weight(radius);
	if (params.has_history != 0)
	{
		float3 motion = velocity.Load(int3(pixel, 0)).xyz;
		SurfaceReprojection reproj = reproject_surface(pixel, motion.xy, world, frame, prev_frame);
		// A receiver can move along the view ray with negligible 2D velocity.
		float4 prev_clip = mul_4x4(prev_frame.unjittered_view_projection, float4(world, 1));
		float dz = prev_clip.z / max(prev_clip.w, 1e-6) - nd.w;
		reproj.moving = reproj.moving || abs(motion.z - dz) > max(1e-5, 0.002 * abs(dz));
		float3 previous_world = world;
		if (reproj.moving)
		{
			float prev_z = nd.w + motion.z;
			reproj.visible = reproj.visible && prev_z > 0 && prev_z <= 1;
			if (reproj.visible)
				previous_world = reconstruct_world_position(prev_frame.viewport_origin + reproj.prev_uv / prev_frame.inv_viewport_size, prev_z, prev_frame);
		}
		float weight_sum;
		float4 history_sum = gather_surface_history(prev_surface, prev_history, reproj, previous_world, nd.xyz, threshold,
				frame, prev_frame, params.grid.pixel_scale, params.grid.full_size, size, weight_sum, true);
		if (weight_sum > 1e-4)
		{
			float4 history = history_sum / weight_sum;
			// A moving shadow may have no corresponding receiver velocity.
			// Compare like-sized neighborhoods so a sharp static edge is not
			// mistaken for motion. Leave room for a uniform 1-spp draw in a tail.
			float variance = max(0, sum2 / taps - mean * mean);
			float uncertainty = rsqrt(taps * params.samples);
			float extent = 1.5 * sqrt(variance) + uncertainty;
			float clipped = clamp(history.x, mean - extent, mean + extent);
			float change = max(abs(clipped - history.x), abs(history.w - mean) - uncertainty);
			float rejection = smoothstep(0.05, 0.45, change);
			float limit = reproj.moving ? min(4.0, params.max_history) : params.max_history;
			// Bilinear reprojection adds about 1/6 texel squared per frame.
			// Keep the old sharp-edge limit and extend past 16 frames only
			// where the accumulated diffusion fits inside a wide penumbra.
			if (any(abs(motion.xy + prev_frame.jitter_uv - frame.jitter_uv) > 0.01 * frame.inv_viewport_size))
			{
				limit = min(limit, 2.0 + radius * radius);
				limit = min(limit, max(16.0, 0.1 * radius * radius));
			}
			count = min(limit, 1.0 + min(history.z, limit) * saturate(weight_sum) * (1.0 - rejection));
			visibility = lerp(lerp(history.x, clipped, rejection), raw.x, rcp(count));
			local_mean = lerp(history.w, mean, rcp(count));
			// Near 1 the EMA update can round back to the same FP16 value
			// indefinitely. Let fully uncovered neighborhoods reach uniform lit.
			if (mean == 1.0)
			{
				float2 next_lit = min(1.0, history.xw + 1.0 / 2048.0);
				visibility = max(visibility, next_lit.x);
				local_mean = max(local_mean, next_lit.y);
			}

			// Reuse support across all-miss draws in the bright tail. A new
			// nearer blocker contracts it immediately. Smooth only increases,
			// and let the first hit after a fully lit history set it directly.
			if (count > 1.0 && history.w < 1.0)
			{
				if (radius == SHADOW_MISS)
					spatial = history.y;
				else
					spatial = min(spatial, lerp(history.y, spatial, max(0.25, rcp(count))));
			}
		}
	}
	return float4(saturate(visibility), spatial, count, local_mean);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
	{
		min_vis = asuint(1.0);
		max_vis = 0;
	}
	int2 size = params.grid.work_size();
	for (uint i = lane; i < 100; i += 64)
	{
		int2 q = int2(i % 10, i / 10);
		int2 tap = int2(group.xy) * 8 + q - 1;
		if (all(tap >= 0) && all(tap < size))
		{
			tile_surface[q.y][q.x] = load_surface(curr_surface, tap);
			tile_raw[q.y][q.x] = raw_shadow.Load(int3(tap, 0));
		}
		else
			tile_surface[q.y][q.x] = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	if (all(tid.xy < uint2(size)))
	{
		float4 result = accumulate_history(int2(tid.xy), int2(local.xy) + 1, size);
		curr_history[tid.xy] = result;
		// Visibility is nonnegative, including sky (1), so uint ordering works.
		InterlockedMin(min_vis, asuint(result.x));
		InterlockedMax(max_vis, asuint(result.x));
	}
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0)
		tile_minmax[group.xy] = float2(asfloat(min_vis), asfloat(max_vis));
}
