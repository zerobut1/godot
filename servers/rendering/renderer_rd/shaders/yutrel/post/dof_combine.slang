import common;

[[vk::binding(0, 0)]] Texture2D<float4> hdr;
[[vk::binding(1, 0)]] Texture2D<float> coc_full;
[[vk::binding(2, 0)]] Texture2D<float4> near_bokeh;
[[vk::binding(3, 0)]] Texture2D<float4> far_bokeh;
[[vk::binding(4, 0)]] SamplerState linear_clamp;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dest;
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
	float3 color = sanitize_finite(sharp.rgb);
	if (bg.a > 0.0)
		color = lerp(color, bg.rgb / bg.a, smoothstep(0.0, 2.0, coc));
	if (fg.a > 0.0)
		color = lerp(color, fg.rgb / fg.a, max(fg.a, smoothstep(0.0, 2.0, -coc)));
	dest[pixel] = float4(clamp(sanitize_finite(color), 0.0, 65504.0), sharp.a);
}
