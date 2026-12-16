import common;
import camera_post_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> velocity;
[[vk::binding(2, 0)]] Texture2D<float> scene_depth;
[[vk::binding(3, 0)]] Texture2D<float2> neighbor_max;
[[vk::binding(4, 0)]] Texture2D<float4> hdr;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dest;
[[vk::push_constant]] ConstantBuffer<MotionParams> params;

float soft_depth_compare(float a, float b)
{
	return saturate(1.0 - (a - b) / max(0.01, 0.03 * min(a, b)));
}

float cone(float distance_px, float speed)
{
	return saturate(1.0 - distance_px / max(speed, 1e-4));
}

float cylinder(float distance_px, float speed)
{
	return 1.0 - smoothstep(0.95, 1.05, distance_px / max(speed, 1e-4));
}

float2 motion_and_depth(int2 pixel)
{
	int2 p = camera_raster_pixel(pixel, params.size, params.render_size, frame);
	float2 v = shutter_velocity(velocity.Load(int3(p, 0)).xy, params.size, params.amount, params.max_px);
	return float2(length(v), camera_distance(scene_depth.Load(int3(p, 0)), frame));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 pixel = int2(tid.xy);
	if (any(pixel >= params.size)) return;
	float4 center = hdr.Load(int3(params.hdr_origin + pixel, 0));
	float2 dominant = neighbor_max.Load(int3(pixel / 16, 0));
	if (dot(dominant, dominant) < 0.25)
	{
		dest[pixel] = center;
		return;
	}

	float2 center_data = motion_and_depth(pixel);
	float count = float(params.sample_count);
	float2 seed = pixel + 5.588238 * float(frame.frame_index & 63);
	float jitter = frac(52.9829189 * frac(dot(seed, float2(0.06711056, 0.00583715)))) - 0.5;
	float center_weight = max(1.0, count / (1.0 + center_data.x));
	float center_cov = saturate(isfinite(center.a) ? center.a : 0.0);
	float4 sum = float4(sanitize_finite(center.rgb), center_cov) * center_weight;
	float weight_sum = center_weight;
	for (int i = 1; i <= params.sample_count; ++i)
	{
		float2 offset = dominant * ((float(i) - 0.5 + jitter * 0.8) / count);
		float dist = length(offset);
		[unroll] for (int side = -1; side <= 1; side += 2)
		{
			int2 p = clamp(pixel + int2(round(offset * side)), 0, params.size - 1);
			float2 tap = motion_and_depth(p);
			// A closer sample can cover the center only within its own motion
			// cone. A closer stationary center occludes moving background taps.
			float weight = soft_depth_compare(tap.y, center_data.y) * cone(dist, tap.x)
					+ soft_depth_compare(center_data.y, tap.y) * cone(dist, center_data.x)
					+ 2.0 * cylinder(dist, tap.x) * cylinder(dist, center_data.x);
			float4 color = hdr.Load(int3(params.hdr_origin + p, 0));
			float tap_cov = saturate(isfinite(color.a) ? color.a : 0.0);
			sum += float4(sanitize_finite(color.rgb), tap_cov) * weight;
			weight_sum += weight;
		}
	}
	float4 blurred = sum / max(weight_sum, 1e-8);
	dest[pixel] = float4(clamp(sanitize_finite(blurred.rgb), 0.0, 65504.0), saturate(blurred.a));
}
