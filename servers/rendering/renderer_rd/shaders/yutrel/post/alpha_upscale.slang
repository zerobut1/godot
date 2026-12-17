import common;

[[vk::binding(0, 0)]] Texture2D<float4> scene_color;
[[vk::binding(1, 0)]] Texture2D<float> scene_depth;
[[vk::binding(2, 0)]] Texture2D<float4> velocity_tex;
[[vk::binding(3, 0)]] Texture2D<float> reactive_tex;
[[vk::binding(4, 0)]] Texture2D<float> prev_alpha_tex;
[[vk::binding(5, 0)]] SamplerState linear_clamp;
[[vk::binding(6, 0)]] [[vk::image_format("r8")]] RWTexture2D<float> next_alpha_tex;
[[vk::binding(7, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> upscaled_color;

struct AlphaUpscaleParams
{
	int2 render_origin;
	int2 render_size;
	int2 display_size;
	float2 jitter_px;
	uint reset_history;
	uint has_reactive;
};
[[vk::push_constant]] ConstantBuffer<AlphaUpscaleParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 out_px = int2(tid.xy);
	if (any(out_px >= params.display_size))
	{
		return;
	}

	float2 uv = (float2(out_px) + 0.5) / float2(params.display_size);
	float2 render_pos = uv * float2(params.render_size) + params.jitter_px;
	int2 center_r = clamp(int2(floor(render_pos)), int2(0, 0), params.render_size - 1);
	float2 sub_delta = render_pos - (float2(center_r) + 0.5);

	float sum_a = 0.0;
	float sum_w = 0.0;
	float m1 = 0.0;
	float m2 = 0.0;
	float a_min = 1.0;
	float a_max = 0.0;
	float closest_depth = -1.0;
	int2 closest_px = center_r;

	[unroll]
	for (int dy = -1; dy <= 1; ++dy)
	{
		[unroll]
		for (int dx = -1; dx <= 1; ++dx)
		{
			int2 r_local = clamp(center_r + int2(dx, dy), int2(0, 0), params.render_size - 1);
			int2 r_px = params.render_origin + r_local;
			float raw_a = scene_color.Load(int3(r_px, 0)).a;
			float tap_a = saturate(isfinite(raw_a) ? raw_a : 0.0);

			float2 d = (float2(r_local) + 0.5) - render_pos;
			float w = exp(-2.29 * dot(d, d));
			sum_a += tap_a * w;
			sum_w += w;

			m1 += tap_a;
			m2 += tap_a * tap_a;
			a_min = min(a_min, tap_a);
			a_max = max(a_max, tap_a);

			// Reverse-Z: larger depth is closer to camera (dilates foreground silhouette velocity).
			float tap_z = scene_depth.Load(int3(r_px, 0));
			if (tap_z > closest_depth)
			{
				closest_depth = tap_z;
				closest_px = r_local;
			}
		}
	}

	float curr_alpha = sum_w > 1e-6 ? saturate(sum_a / sum_w) : 0.0;
	m1 *= (1.0 / 9.0);
	float variance = max(m2 * (1.0 / 9.0) - m1 * m1, 0.0);
	float sigma = sqrt(variance);
	float box_min = max(a_min, m1 - 1.25 * sigma);
	float box_max = min(a_max, m1 + 1.25 * sigma);

	float resolved = curr_alpha;
	if (params.reset_history == 0u)
	{
		float2 vel = velocity_tex.Load(int3(params.render_origin + closest_px, 0)).xy;
		if (all(isfinite(vel)) && max(abs(vel.x), abs(vel.y)) <= 5.0)
		{
			float2 prev_uv = uv + vel;
			if (all(prev_uv >= 0.0) && all(prev_uv <= 1.0))
			{
				float hist_a = saturate(prev_alpha_tex.SampleLevel(linear_clamp, prev_uv, 0.0));
				float clamped_hist = clamp(hist_a, box_min, box_max);
				float reactive = params.has_reactive != 0u
						? saturate(reactive_tex.Load(int3(params.render_origin + center_r, 0)))
						: 0.0;
				float scale_ratio = saturate(float(params.render_size.x * params.render_size.y) / max(float(params.display_size.x * params.display_size.y), 1.0));
				float sample_proximity = exp(-3.0 * dot(sub_delta, sub_delta));
				float base_weight = clamp(0.16 * scale_ratio + 0.14 * sample_proximity, 0.05, 0.30);
				float alpha_blend = lerp(base_weight, 0.85, reactive);
				resolved = saturate(lerp(clamped_hist, curr_alpha, alpha_blend));
			}
		}
	}

	next_alpha_tex[out_px] = resolved;
	float4 dst = upscaled_color[out_px];
	upscaled_color[out_px] = float4(dst.rgb, resolved);
}
