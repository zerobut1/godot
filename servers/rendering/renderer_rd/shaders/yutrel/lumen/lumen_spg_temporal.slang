#include "lumen_screen_probe_common.slang"

[[vk::binding(13)]] Texture2D<float4> in_diffuse;
[[vk::binding(14)]] Texture2D<float4> in_rough_specular;
[[vk::binding(15)]] Texture2D<float> in_light_is_moving;
[[vk::binding(16)]] Texture2D<float> prev_scene_depth;
[[vk::binding(17)]] Texture2D<float4> history_diffuse;
[[vk::binding(18)]] Texture2D<float4> history_rough_specular;
[[vk::binding(19)]] Texture2D<float> history_fast_update_num_frames;
[[vk::binding(20)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_diffuse;
[[vk::binding(21)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_rough_specular;
[[vk::binding(22)]] [[vk::image_format(FRAMES_FORMAT)]] RWTexture2D<float> out_fast_update_num_frames;

// High nibble rounds motion upward so that only a stationary sample encodes zero.
float pack_fast_update_and_num_frames(float fast_update, float num_frames)
{
	float fast = ceil(fast_update * 15.0);
	float count = round(saturate(num_frames / min(sp.max_frames_accumulated, 15.0)) * 15.0);
	return (fast * 16.0 + count) / 255.0;
}

void unpack_fast_update_and_num_frames(float packed, out float fast_update, out float num_frames)
{
	uint bits = uint(round(packed * 255.0));
	fast_update = float(bits >> 4) / 15.0;
	uint count = bits & 15u;
	num_frames = count == 15u ? sp.max_frames_accumulated : float(count) / 15.0 * min(sp.max_frames_accumulated, 15.0);
}

float previous_view_depth(float2 uv, float device_z)
{
	float3 world = reconstruct_prev_world_position(uv, device_z, frame);
	return dot(frame.prev_camera_position.xyz - world, sp.prev_camera_forward);
}

void reproject_history(uint2 pixel, ProbeMaterial m, float encoded_moving, float random_scalar,
		inout float3 diffuse, inout float3 specular, inout float out_fast, inout float new_frames)
{
	float2 uv = (float2(pixel) + 0.5) / float2(sp.viewport_size);
	float3 motion = velocity.Load(int3(pixel + sp.viewport_origin, 0)).xyz;
	float2 history_uv = previous_uv(uv, motion);
	float history_device_z = m.device_z + motion.z;
	if (!(all(history_uv >= 0.0) && all(history_uv <= 1.0) && history_device_z > 0.0))
		return;
	float2 coord = history_uv * float2(sp.viewport_size) - 0.5;
	int2 base = int2(floor(coord));
	float2 f = coord - float2(base);
	float4 weights = float4(1.0 - f.x, f.x, 1.0 - f.x, f.x) * float4(1.0 - f.y, 1.0 - f.y, f.y, f.y);
	float depth = previous_view_depth(history_uv, history_device_z);
	float3 v = frame.camera_forward.w != 0.0 ? frame.camera_forward.xyz : normalize_or(frame.camera_position.xyz - m.position, m.normal);
	float threshold = SPG_TEMPORAL_DISTANCE_THRESHOLD * lerp(0.5, 1.5, random_scalar);
	threshold *= max(abs(depth), 0.01) / lerp(0.1, 1.0, saturate(dot(m.normal, v)));

	float3 hist_diffuse = 0, hist_specular = 0;
	float hist_fast = 0, hist_count = 0, weight_sum = 0;
	[unroll] for (uint t = 0; t < 4; ++t)
	{
		int2 tap = clamp(base + int2(t & 1u, t >> 1), int2(0), int2(sp.viewport_size) - 1);
		float tap_z = prev_scene_depth.Load(int3(tap, 0));
		if (tap_z <= 0.0)
			continue;
		if (abs(previous_view_depth((float2(tap) + 0.5) / float2(sp.viewport_size), tap_z) - depth) < threshold)
		{
			float w = weights[t];
			hist_diffuse += history_diffuse.Load(int3(tap, 0)).rgb * w;
			hist_specular += history_rough_specular.Load(int3(tap, 0)).rgb * w;
			float fast, count;
			unpack_fast_update_and_num_frames(history_fast_update_num_frames.Load(int3(tap, 0)), fast, count);
			hist_fast += fast * w;
			hist_count += (count + 1.0) * w;
			weight_sum += w;
		}
	}
	if (weight_sum <= 1e-5)
		return;

	float num_frames = min(hist_count / weight_sum, sp.max_frames_accumulated);
	float fast = saturate(abs(encoded_moving) * sp.inv_fraction_moving);
	out_fast = saturate(min((fast - 0.2) / 0.8, sp.max_fast_update_amount));
	fast = max(out_fast, min(hist_fast / weight_sum, sp.max_fast_update_amount));
	new_frames = min(num_frames, (1.0 - fast) * sp.max_frames_accumulated);
	float alpha = encoded_moving <= 0.0 && new_frames >= 1.0 ? 1.0 / (1.0 + 4.0 * new_frames) : 1.0 / (1.0 + new_frames);
	float exposure_corr = frame.pre_exposure / max(frame.prev_pre_exposure, 1e-6);
	diffuse = lerp(hist_diffuse / weight_sum * exposure_corr, diffuse, alpha);
	specular = lerp(hist_specular / weight_sum * exposure_corr, specular, alpha);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeTemporalReprojectionCS(uint3 tid : SV_DispatchThreadID)
{
	uint2 pixel = tid.xy;
	if (any(pixel >= sp.viewport_size))
		return;
	ProbeMaterial m = read_probe_material(pixel);
	if (!m.valid)
	{
		out_diffuse[pixel] = 0;
		out_rough_specular[pixel] = 0;
		out_fast_update_num_frames[pixel] = 0;
		return;
	}
	float3 diffuse = in_diffuse.Load(int3(pixel, 0)).rgb;
	float3 specular = in_rough_specular.Load(int3(pixel, 0)).rgb;
	float moving = in_light_is_moving.Load(int3(pixel, 0));
	float random_scalar = float(rand3d_pcg16(uint3(pixel, sp.state_frame_index)).x) / 65536.0;
	float fast = 0, count = 0;
	if (sp.temporal_history_valid != 0)
		reproject_history(pixel, m, moving, random_scalar, diffuse, specular, fast, count);
	diffuse = max(sanitize_finite(diffuse), 0.0);
	specular = max(sanitize_finite(specular), 0.0);
	out_diffuse[pixel] = float4(quantize_for_float_render_target(diffuse, random_scalar, sp.quantization_error), 0);
	out_rough_specular[pixel] = float4(quantize_for_float_render_target(specular, random_scalar, sp.quantization_error), 0);
	out_fast_update_num_frames[pixel] = pack_fast_update_and_num_frames(fast, count);
}
