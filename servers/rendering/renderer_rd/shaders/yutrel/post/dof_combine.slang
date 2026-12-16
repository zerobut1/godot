import common;

[[vk::binding(0, 0)]] Texture2D<float4> hdr;
[[vk::binding(1, 0)]] Texture2D<float> coc_full;
[[vk::binding(2, 0)]] Texture2D<float4> near_bokeh;
[[vk::binding(3, 0)]] Texture2D<float4> far_bokeh;
[[vk::binding(4, 0)]] SamplerState linear_clamp;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dest;
[[vk::binding(6, 0)]] Texture2D<float2> bokeh_alpha;
struct Region { int2 origin, size; };
[[vk::push_constant]] ConstantBuffer<Region> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 pixel = int2(tid.xy);
	if (any(pixel >= params.size)) return;
	float4 sharp = hdr.Load(int3(params.origin + pixel, 0));
	float coc = coc_full.Load(int3(pixel, 0));
	// Setup uses a padded 2x2 footprint on the final odd row/column.
	float2 uv = (pixel + 0.5) / float2((params.size + 1) / 2 * 2);
	float4 bg = far_bokeh.SampleLevel(linear_clamp, uv, 0);
	float4 fg = near_bokeh.SampleLevel(linear_clamp, uv, 0);
	float2 ba = bokeh_alpha.SampleLevel(linear_clamp, uv, 0);
	float3 color = sanitize_finite(sharp.rgb);
	float out_alpha = saturate(isfinite(sharp.a) ? sharp.a : 0.0);
	if (bg.a > 0.0)
	{
		float w_bg = smoothstep(0.0, 2.0, coc);
		color = lerp(color, bg.rgb / bg.a, w_bg);
		out_alpha = lerp(out_alpha, saturate(ba.y), w_bg);
	}
	if (fg.a > 0.0)
	{
		float w_fg = max(fg.a, smoothstep(0.0, 2.0, -coc));
		color = lerp(color, fg.rgb / fg.a, w_fg);
		out_alpha = lerp(out_alpha, saturate(ba.x), w_fg);
	}
	dest[pixel] = float4(clamp(sanitize_finite(color), 0.0, 65504.0), out_alpha);
}
