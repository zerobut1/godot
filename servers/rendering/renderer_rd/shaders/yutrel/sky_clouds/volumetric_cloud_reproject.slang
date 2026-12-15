import common;
import sky_atmosphere_common;
import volumetric_cloud_common;
import volumetric_cloud_view;

[[vk::binding(0, 0)]] ConstantBuffer<VolumetricCloudParams> clouds;
[[vk::binding(1, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(2, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(3, 0)]] Texture2D<float> scene_depth;
[[vk::binding(4, 0)]] Texture2D<float4> traced;
[[vk::binding(5, 0)]] Texture2D<float> hit_distance;
[[vk::binding(6, 0)]] Texture2D<float4> prev_color;
[[vk::binding(7, 0)]] Texture2D<float> prev_depth;
[[vk::binding(8, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_color;
[[vk::binding(9, 0)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_depth;
[[vk::push_constant]] ConstantBuffer<CloudViewParams> params;

static const float4 CLOUD_CLEAR = float4(0.0, 0.0, 0.0, 1.0);

float4 reproject_cloud(CloudRay ray, float hit_m, float depth, float4 current, float4 lo, float4 hi, float history_weight)
{
	float3 world = ray.origin + ray.dir * hit_m;
	world.xz -= clouds.wind.xy * (frame.time - frame.prev_time);
	float4 clip = mul_4x4(frame.prev_unjittered_view_projection, float4(world, 1.0));
	if (clip.w <= 1e-5)
		return current;

	float2 uv = clip.xy / clip.w * 0.5 + 0.5 + frame.prev_jitter_uv;
	if (any(uv < 0.0) || any(uv > 1.0))
		return current;

	float2 pixel = uv * float2(params.size) - 0.5;
	int2 base = int2(floor(pixel));
	float2 f = frac(pixel);
	float4 history = float4(0.0);
	// Test every bilinear tap before fetching its color. A single newly
	// occluded or disoccluded tap invalidates the history at this pixel.
	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		int2 offset = int2(i & 1, i >> 1);
		int2 tap = clamp(base + offset, int2(0), int2(params.size) - 1);
		float z = prev_depth.Load(int3(tap, 0));
		if ((depth > 0.0) != (z > 0.0))
			return current;
		if (z > 0.0)
		{
			float2 tap_uv = (float2(tap) + 0.5) * frame.inv_viewport_size;
			float3 previous_surface = reconstruct_prev_world_position(tap_uv, z, frame);
			float3 surface = ray.origin + ray.dir * ray.opaque_m;
			if (distance(previous_surface, surface) > max(0.1, ray.opaque_m * 0.02))
				return current;
		}
		float2 w = lerp(1.0 - f, f, float2(offset));
		history += prev_color.Load(int3(tap, 0)) * (w.x * w.y);
	}
	return lerp(current, clamp(history, lo, hi), history_weight);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(tid.xy >= params.size))
		return;

	uint2 pixel = tid.xy + uint2(frame.viewport_origin);
	float depth = scene_depth.Load(int3(pixel, 0));
	out_depth[tid.xy] = depth;
	if (params.scale == 1u && params.history_weight <= 0.0)
	{
		out_color[tid.xy] = traced.Load(int3(tid.xy, 0));
		return;
	}

	CloudRay ray = cloud_view_ray(float2(pixel) + 0.5, depth, frame);
	float cirrus_m;
	float2 interval = cloud_interval_m(ray.origin, ray.dir, ray.opaque_m, clouds, atmo, cirrus_m);
	if (interval.y <= interval.x && cirrus_m <= 0.0)
	{
		// A nearer opaque surface always wins, including on reset and at half width.
		out_color[tid.xy] = CLOUD_CLEAR;
		return;
	}

	int2 center = int2(tid.xy / params.scale);
	uint2 traced_pixel = tid.xy;
	if (params.scale == 2u)
	{
		float traced_depth;
		traced_pixel = cloud_trace_pixel(uint2(center), uint2(frame.viewport_origin), params, scene_depth, traced_depth);
	}
	bool exact = params.scale == 1u || all(tid.xy == traced_pixel);
	float2 location = float2(center) + (float2(tid.xy) - float2(traced_pixel)) / float(params.scale);
	float4 lo = float4(65504.0);
	float4 hi = float4(0.0);
	float4 current = float4(0.0);
	float weight = 0.0;
	float moment = 0.0;
	float opacity = 0.0;
	float current_hit = -1.0;
	// Keep the 3x3 history envelope even for exact samples. Only missing
	// subpixels need interpolation on the current frame's Bayer lattice.
	[unroll]
	for (int y = -1; y <= 1; ++y)
	{
		[unroll]
		for (int x = -1; x <= 1; ++x)
		{
			int2 tap = center + int2(x, y);
			if (any(tap < 0) || any(tap >= int2(params.trace_size)))
				continue;
			float hit_m = hit_distance.Load(int3(tap, 0));
			if (hit_m < 0.0 || hit_m > ray.opaque_m)
				continue;

			float4 value = traced.Load(int3(tap, 0));
			lo = min(lo, value);
			hi = max(hi, value);
			if (exact)
			{
				if (x == 0 && y == 0)
				{
					current = value;
					current_hit = hit_m;
				}
				continue;
			}
			float2 kernel = saturate(1.0 - abs(location - float2(tap)));
			float w = kernel.x * kernel.y;
			current += value * w;
			weight += w;
			moment += hit_m * w * (1.0 - value.a);
			opacity += w * (1.0 - value.a);
		}
	}
	if (exact ? current_hit < 0.0 : weight <= 0.0)
	{
		out_color[tid.xy] = CLOUD_CLEAR;
		return;
	}
	if (!exact)
	{
		current /= weight;
		current_hit = opacity > 1e-5 ? moment / opacity : 0.0;
	}
	if (params.history_weight > 0.0 && lo.a < 1.0)
	{
		float fallback_m = interval.y > interval.x ? 0.5 * (interval.x + interval.y) : cirrus_m;
		float hit_m = current_hit > 0.0 ? current_hit : fallback_m;
		// Each quarter-resolution pixel gets a fresh observation once every
		// four frames. Apply four frames of decay when that sample arrives.
		float history = params.history_weight;
		if (exact && params.scale == 2u)
			history = history * history * history * history;
		current = reproject_cloud(ray, hit_m, depth, current, lo, hi, history);
	}
	out_color[tid.xy] = current;
}
