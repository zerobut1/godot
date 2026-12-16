import common;

[[vk::binding(0, 0)]] Texture2D<float4> hdr;
[[vk::binding(1, 0)]] Texture2D<float> coc_full;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> near_source;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> far_source;
[[vk::binding(4, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> near_coc;
[[vk::binding(5, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> source_alpha;
struct Region { int2 origin, size; };
[[vk::push_constant]] ConstantBuffer<Region> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 base = int2(tid.xy) * 2;
	if (any(base >= params.size)) return;
	float4 fg = 0, bg = 0;
	float fg_cov = 0, bg_cov = 0;
	float near_radius = 0, far_radius = 0;
	[unroll] for (int i = 0; i < 4; ++i)
	{
		int2 pixel = min(base + int2(i & 1, i >> 1), params.size - 1);
		float4 raw = hdr.Load(int3(params.origin + pixel, 0));
		float3 color = clamp(sanitize_finite(raw.rgb), 0.0, 65504.0);
		float cov = saturate(isfinite(raw.a) ? raw.a : 0.0);
		float coc = 0.5 * coc_full.Load(int3(pixel, 0));
		float wn = max(-coc, 0.0);
		float wf = max(coc, 0.0) / (1.0 + dot(color, float3(0.2126, 0.7152, 0.0722)));
		fg += float4(color, 1.0) * wn;
		bg += float4(color, 1.0) * wf;
		fg_cov += cov * wn;
		bg_cov += cov * wf;
		near_radius = max(near_radius, wn);
		far_radius += max(coc, 0.0) * wf;
	}
	near_source[tid.xy] = float4(fg.rgb / max(fg.a, 1e-8), near_radius);
	far_source[tid.xy] = float4(bg.rgb, far_radius) / max(bg.a, 1e-8);
	source_alpha[tid.xy] = float2(fg_cov / max(fg.a, 1e-8), bg_cov / max(bg.a, 1e-8));
	near_coc[tid.xy] = near_radius;
}
