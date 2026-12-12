import common;
import rtao_common;
import rt_shadow_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<uint2> work_surface;
[[vk::binding(2, 0)]] Texture2D<float2> tile_minmax;
[[vk::binding(3, 0)]] Texture2D<float2> input_shadow;
[[vk::binding(4, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> intermediate;
[[vk::binding(5, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> resolved;
[[vk::binding(6, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> tile_visibility;

struct FilterParams
{
	ShadowGrid grid;
	int step_size;
	uint is_final;
	float opacity;
};
[[vk::push_constant]] ConstantBuffer<FilterParams> params;

groupshared uint tile_flags;

// Classify once for all three passes and upsampling. A negative result means
// run the original filter. Skip both exact-zero shadowed regions and exact-one
// lit/sky regions (avoiding FP16 x/x rounding drift below 1.0 on fully lit tiles).
float classify_tile(int2 tile, int2 size, uint lane)
{
	const uint NONZERO_INNER = 1, NONZERO_OUTER = 2, NONONE_INNER = 4, NONONE_OUTER = 8;
	if (lane == 0)
		tile_flags = 0;
	GroupMemoryBarrierWithGroupSync();
	if (lane < 25)
	{
		int2 offset = int2(lane % 5, lane / 5) - 2;
		int2 tap = clamp(tile + offset, 0, (size - 1) / 8);
		float2 bounds = tile_minmax.Load(int3(tap, 0));
		bool inner = all(abs(offset) <= 1);
		uint flags = 0;
		if (bounds.y != 0)
			flags |= inner ? NONZERO_INNER : NONZERO_OUTER;
		if (abs(bounds.x) < 1.0)
			flags |= inner ? NONONE_INNER : NONONE_OUTER;
		InterlockedOr(tile_flags, flags);
	}
	GroupMemoryBarrierWithGroupSync();

	// Final visibility depends on a radius of 1+2+4 = 7 (3x3 tiles).
	// Intermediate radii can influence final pixels up to 6 or 4 texels away.
	// Discard them only when all those pixels are constant too (7+6 <= 16).
	float final_vis = (tile_flags & NONONE_INNER) == 0 ? 1.0 : ((tile_flags & NONZERO_INNER) == 0 ? 0.0 : -1.0);
	float intermediate_vis = (final_vis == 1.0 && (tile_flags & NONONE_OUTER) == 0) ? 1.0
			: ((final_vis == 0.0 && (tile_flags & NONZERO_OUTER) == 0) ? 0.0 : -1.0);
	if (lane == 0)
		tile_visibility[tile] = float2(intermediate_vis, final_vis);
	return intermediate_vis;
}

float2 filter_shadow(int2 center, int2 pixel, int2 size)
{
	float4 nd = load_surface(work_surface, center);
	float depth = nd.w;
	float2 result = input_shadow.Load(int3(center, 0));
	if (depth > 0)
	{
		float3 world = reconstruct_world_position(pixel + 0.5, depth, frame);
		float3 N = nd.xyz;
		float4 plane_c_scaled = surface_plane_coeffs(world, N, frame) * rtao_inv_sigma(world, frame.camera_position.xyz);
		float4 m3 = frame.inv_view_projection[3];
		// Axial and diagonal taps have just two distinct squared distances.
		// Gather each tap once, then evaluate the Gaussian using the neighborhood radius.
		float2 axial = 0, diagonal = 0;
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x)
			{
				int2 tap = center + int2(x, y) * params.step_size;
				if ((x == 0 && y == 0) || any(tap < 0) || any(tap >= size))
					continue;
				float4 tap_nd = load_surface(work_surface, tap);
				if (tap_nd.w <= 0)
					continue;
				int2 p = params.grid.frame_pixel(tap, frame);
				float4 clip = surface_clip(p, tap_nd.w, frame);
				float plane_distance = abs(dot(plane_c_scaled, clip) / dot(m3, clip));
				float2 sample = input_shadow.Load(int3(tap, 0));
				float cosine = saturate(dot(tap_nd.xyz, N));
				if (cosine > 0.9 && plane_distance < 1.33)
					result.g = max(result.g, sample.g);
				float weight = exp(-plane_distance) * pow16(cosine);
				float2 tap_sum = float2(sample.r, 1) * weight;
				if (x == 0 || y == 0)
					axial += tap_sum;
				else
					diagonal += tap_sum;
			}
		float sigma = max(0.35, result.g * 0.5);
		float spatial = exp(-float(params.step_size * params.step_size) / (2 * sigma * sigma));
		float2 total = float2(result.r, 1) + spatial * axial + spatial * spatial * diagonal;
		result.r = saturate(total.x / total.y);
	}
	return result;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	int2 size = params.grid.work_size();
	float uniform_vis;
	if (params.step_size == 1)
		uniform_vis = classify_tile(int2(group.xy), size, lane);
	else
	{
		float2 cached = tile_visibility[group.xy];
		uniform_vis = params.is_final != 0 ? cached.y : cached.x;
	}
	if (any(tid.xy >= uint2(size)))
		return;
	int2 center = int2(tid.xy);
	int2 pixel = params.grid.frame_pixel(center, frame);
	float2 result = float2(uniform_vis, 0);
	if (uniform_vis < 0)
		result = filter_shadow(center, pixel, size);
	if (params.is_final == 0)
		intermediate[center] = result;
	else if (params.grid.pixel_scale == 1)
		resolved[pixel] = lerp(1.0, result.r, params.opacity);
	else
		resolved[center] = result.r;
}
