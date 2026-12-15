import common;
import rtao_common;
import rt_shadow_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<uint2> work_surface;
[[vk::binding(2, 0)]] Texture2D<float2> tile_minmax;
[[vk::binding(3, 0)]] Texture2D<float4> history;
[[vk::binding(4, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> intermediate;
[[vk::binding(5, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> resolved;
[[vk::binding(6, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> tile_visibility;

struct FilterParams
{
	ShadowGrid grid;
	int step_size;
	float opacity;
};
[[vk::push_constant]] ConstantBuffer<FilterParams> params;

groupshared uint tile_flags;

// Classify once for all three passes and the optional upsample. A final
// pixel depends on 1+2+4 texels. A skipped step-2 tile writes zero weight,
// so even a step-4 consumer just outside it must have constant input over
// its entire kernel. The 7+4 texel border needs two 8x8 tiles per side.
float classify_tile(int2 tile, int2 size, uint lane)
{
	if (lane == 0)
		tile_flags = 0;
	GroupMemoryBarrierWithGroupSync();
	if (lane < 25)
	{
		int2 offset = int2(lane % 5, lane / 5) - 2;
		int2 tap = clamp(tile + offset, 0, (size - 1) / 8);
		float2 bounds = tile_minmax.Load(int3(tap, 0));
		InterlockedOr(tile_flags, (bounds.y > 0 ? 1u : 0u) | (bounds.x < 1 ? 2u : 0u));
	}
	GroupMemoryBarrierWithGroupSync();
	float uniform_vis = tile_flags == 1 ? 1.0 : (tile_flags == 2 ? 0.0 : -1.0);
	if (lane == 0)
		tile_visibility[tile] = uniform_vis;
	return uniform_vis;
}

int2 resolve_coord(int2 texel)
{
	return params.grid.pixel_scale == 1 ? texel + int2(frame.viewport_origin) : texel;
}

float2 filter_input(int2 texel)
{
	if (params.step_size == 1)
		return history.Load(int3(texel, 0)).xy;

	// Step 1 used the scalar output as scratch. Recover its unchanged
	// support from history. Doubling the spacing raises the Gaussian
	// weight to the fourth power at each step.
	float2 v;
	if (params.step_size == 2)
		v = float2(resolved[resolve_coord(texel)], history.Load(int3(texel, 0)).y);
	else
		v = intermediate[texel];
	v.y *= v.y * v.y * v.y;
	return v;
}

float2 filter_shadow(int2 center, int2 pixel, int2 size)
{
	float2 result = filter_input(center);
	float spatial = result.y;
	if (spatial < 1e-4)
		return result;

	float4 nd = load_surface(work_surface, center);
	float3 world = reconstruct_world_position(pixel + 0.5, nd.w, frame);
	float threshold = max(0.001, 0.75 * params.grid.footprint(world, frame));
	float4 plane = surface_plane_coeffs(world, nd.xyz, frame) / threshold;
	float4 m3 = frame.inv_view_projection[3];
	float2 total = float2(result.x, 1);
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x)
		{
			int2 tap = center + int2(x, y) * params.step_size;
			if ((x == 0 && y == 0) || any(tap < 0) || any(tap >= size))
				continue;
			float4 tap_nd = load_surface(work_surface, tap);
			float cosine = saturate(dot(nd.xyz, tap_nd.xyz));
			if (tap_nd.w <= 0 || cosine <= 0.75)
				continue;
			float4 clip = surface_clip(params.grid.frame_pixel(tap, frame), tap_nd.w, frame);
			float alignment = saturate(1.0 - abs(dot(plane, clip) / dot(m3, clip)));
			float2 neighbor = filter_input(tap);
			// SSD bilateral support is bounded by the nearer blocker at either
			// endpoint. Square the axial weight for diagonal taps.
			float w = min(spatial, neighbor.y);
			if (x != 0 && y != 0)
				w *= w;
			float surface = alignment * cosine * cosine;
			total += float2(neighbor.x, 1) * (w * surface * surface);
		}
	result.x = saturate(total.x / total.y);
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
		uniform_vis = tile_visibility[group.xy];
	if (any(tid.xy >= uint2(size)))
		return;
	int2 center = int2(tid.xy);
	int2 pixel = params.grid.frame_pixel(center, frame);
	float2 result = float2(uniform_vis, 0);
	if (uniform_vis < 0)
		result = filter_shadow(center, pixel, size);
	if (params.step_size == 2)
		intermediate[center] = result;
	else
		resolved[resolve_coord(center)] = params.step_size == 4 && params.grid.pixel_scale == 1 ? lerp(1.0, result.x, params.opacity) : result.x;
}
