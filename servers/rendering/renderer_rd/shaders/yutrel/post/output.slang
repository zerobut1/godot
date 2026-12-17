import common;
import color_grading_common;

[[vk::binding(0, 0)]] ConstantBuffer<OutputUniforms> params;
[[vk::binding(1, 0)]] Texture2D<float4> external_strip;
[[vk::binding(2, 0)]] SamplerState linear_clamp;
[[vk::binding(3, 0)]] Texture3D<float4> lut;
[[vk::binding(4, 0)]] Texture2D<float4> scene_color;
[[vk::binding(5, 0)]] Texture2D<float4> bloom;
[[vk::binding(6, 0)]] Texture2D<float2> exposure_tex;
[[vk::binding(7, 0)]] Texture2D<float4> alpha_source;
[[vk::binding(8, 0)]] Texture2D<float4> lens_flare;
[[vk::binding(9, 0)]] Texture2D<float4> subject_strip;
[[vk::binding(10, 0)]] Texture3D<float4> subject_lut_3d;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

float ign(float2 pixel)
{
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - params.origin) * params.inv_size;
	int2 hdr_pixel = int2(params.hdr_origin) + int2(position.xy - params.origin);
	float4 sampled = scene_color.Load(int3(hdr_pixel, 0));
	if (params.chromatic_aberration > 0.0)
	{
		// The center load supplies exact green and alpha. Clamp displaced taps
		// to texel centers inside the active rect, even on an atlas texture.
		uint2 extent;
		scene_color.GetDimensions(extent.x, extent.y);
		float2 d = uv - 0.5;
		float2 shift = d * (dot(d, d) * params.chromatic_aberration * 0.03);
		float2 lo = params.hdr_origin + 0.5;
		float2 hi = params.hdr_origin + params.hdr_size - 0.5;
		float2 red = clamp(params.hdr_origin + (uv + shift) * params.hdr_size, lo, hi);
		float2 blue = clamp(params.hdr_origin + (uv - shift) * params.hdr_size, lo, hi);
		sampled.r = scene_color.SampleLevel(linear_clamp, red / extent, 0).r;
		sampled.b = scene_color.SampleLevel(linear_clamp, blue / extent, 0).b;
	}
	float exposure = params.use_auto_exposure != 0 ? exposure_tex.Load(int3(0, 0, 0)).r : params.exposure;
	float3 hdr_linear = min(max(sanitize_finite(sampled.rgb), 0.0) * exposure, 65504.0);
	if (params.bloom_intensity > 0.0)
		hdr_linear += bloom.SampleLevel(linear_clamp, uv, 0).rgb * params.bloom_intensity;
	if (params.lens_flare_intensity > 0.0)
		hdr_linear += lens_flare.SampleLevel(linear_clamp, uv, 0).rgb * params.lens_flare_intensity;

	float raw_mask = isfinite(sampled.a) ? saturate(sampled.a) : 0.0;
	float subject_mask = (params.transparent_bg == 0u && params.subject_lut_mode != 0u)
			? raw_mask * params.subject_lut_intensity
			: 0.0;

	float3 c = hdr_linear;
	if (subject_mask < 1.0 || params.subject_lut_shaper == 0u)
	{
		if (params.use_lut_3d != 0)
			c = lut.SampleLevel(linear_clamp, linear_to_lut_uvw(c), 0).rgb;
		else
		{
			if (params.grade.has_grading != 0)
				c = apply_color_grading(c, params.grade);
			c = apply_tonemap(c, params.grade.tone_mapping);
			c = apply_strip(c, params.grade, external_strip, linear_clamp);
			if (params.grade.tone_mapping == 3 && params.output_linear == 0)
				c = saturate(c);
		}
	}

	if (subject_mask > 0.0)
	{
		float3 u = params.subject_lut_shaper == 1u
				? encode_subject_log2_shaper(hdr_linear, params.subject_log_bias, params.subject_log_scale, params.subject_log_offset)
				: linear_to_srgb(saturate(c));
		float3 subject_rgb = sample_subject_lut(u, params.subject_lut_mode, params.subject_lut_size, subject_strip, subject_lut_3d, linear_clamp);
		c = subject_mask >= 1.0 ? subject_rgb : lerp(c, subject_rgb, subject_mask);
	}
	if (params.vignette_intensity > 0.0)
	{
		float r = length(uv - 0.5) * 1.41421356;
		c *= 1.0 - params.vignette_intensity * smoothstep(1.0 - params.vignette_smoothness, 1.0, r);
	}
	if (params.output_linear == 0)
		c = linear_to_srgb(saturate(c));
	if (params.film_grain_intensity > 0.0)
	{
		float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
		float response = 1.0 - smoothstep(0.65, 1.0, luma);
		response *= smoothstep(0.0, 0.08, luma) * 0.8 + 0.2;
		float2 coord = floor(position.xy / max(params.film_grain_size, 0.5));
		float2 phase = frac(float(params.frame_index) * float2(0.75487766, 0.56984029)) * 128.0;
		float grain = (ign(coord + phase) - 0.5) * 2.0;
		c = clamp(c + grain * params.film_grain_intensity * 0.08 * response, 0.0, params.output_linear == 0 ? 1.0 : 65504.0);
	}
	if (params.output_linear == 0 && params.debanding != 0 && params.grade.tone_mapping != 3)
		c = saturate(c + (ign(position.xy) + ign(position.xy + float2(5.588238, 13.719231)) - 1.0) / 255.0);
	float alpha = 1.0;
	if (params.transparent_bg != 0u)
	{
		float src_a = params.use_alpha_source != 0
				? alpha_source.SampleLevel(linear_clamp, saturate(uv + params.alpha_uv_offset), 0).a
				: sampled.a;
		alpha = isfinite(src_a) ? saturate(src_a) : 0.0;
	}
	return float4(min(c, 65504.0), alpha);
}
