[[vk::binding(0, 0)]] Texture2D<float4> near_source;
[[vk::binding(1, 0)]] Texture2D<float4> far_source;
[[vk::binding(2, 0)]] Texture2D<float> dilated_near_coc;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> near_bokeh;
[[vk::binding(4, 0)]] SamplerState linear_clamp;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> far_bokeh;
[[vk::binding(6, 0)]] Texture2D<float2> source_alpha;
[[vk::binding(7, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> bokeh_alpha;
struct GatherParams { int blade_count; float rotation; };
[[vk::push_constant]] ConstantBuffer<GatherParams> params;

static const int TAP_COUNT = 37;
groupshared float2 aperture[TAP_COUNT];

float2 aperture_point(int i)
{
	if (i == 0) return 0;
	// Stagger three concentric rings of 6, 12 and 18 samples.
	int ring = i <= 6 ? 1 : (i <= 18 ? 2 : 3);
	int first = 1 + 3 * ring * (ring - 1);
	float theta = 6.28318530718 * (i - first + (ring == 2 ? 0.5 : 0.0)) / (6 * ring);
	float radius = float(ring) / 3.0;
	if (params.blade_count >= 3)
	{
		float sector = 6.28318530718 / float(params.blade_count);
		float angle = (frac((theta - params.rotation) / sector) - 0.5) * sector;
		radius *= cos(0.5 * sector) / cos(angle);
	}
	return radius * float2(cos(theta), sin(theta));
}

float4 karis_sample(float3 color, float weight)
{
	return float4(color, 1.0) * (weight / (1.0 + max(color.r, max(color.g, color.b))));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint index : SV_GroupIndex)
{
	if (index < TAP_COUNT) aperture[index] = aperture_point(int(index));
	GroupMemoryBarrierWithGroupSync();
	uint2 size;
	near_source.GetDimensions(size.x, size.y);
	if (any(tid.xy >= size)) return;
	float2 center = tid.xy + 0.5;
	float2 texel = 1.0 / float2(size);
	float near_radius = dilated_near_coc.Load(int3(tid.xy, 0));
	float far_radius = far_source.Load(int3(tid.xy, 0)).a;
	float4 fg = 0, bg = 0;
	float near_cov = 0, far_cov = 0;
	float coverage = 0;

	if (far_radius > 0.0)
	{
		for (int i = 0; i < TAP_COUNT; ++i)
		{
			float2 offset = aperture[i] * far_radius;
			float2 uv = (center + offset) * texel;
			float4 tap = far_source.SampleLevel(linear_clamp, uv, 0);
			float tap_cov = source_alpha.SampleLevel(linear_clamp, uv, 0).y;
			float reach = saturate(tap.a - length(offset) + 1.0);
			float layer = smoothstep(0.25 * far_radius, 0.75 * far_radius, tap.a);
			float4 ks = karis_sample(tap.rgb, reach * layer);
			bg += ks;
			far_cov += tap_cov * ks.a;
		}
	}
	if (near_radius > 0.0)
	{
		for (int j = 0; j < TAP_COUNT; ++j)
		{
			float2 offset = aperture[j] * near_radius;
			// Keep color and coverage on the same foreground texel at silhouettes.
			int2 p = clamp(int2(center + offset), 0, int2(size) - 1);
			float4 tap = near_source.Load(int3(p, 0));
			float tap_cov = source_alpha.Load(int3(p, 0)).x;
			float weight = saturate(tap.a - length(offset) + 1.0) * smoothstep(0.0, 1.0, tap.a);
			float4 ks = karis_sample(tap.rgb, weight);
			fg += ks;
			near_cov += tap_cov * ks.a;
			coverage += weight;
		}
	}
	// Normalize Karis weights separately from geometric coverage. Premultiply
	// both layers so empty texels do not introduce black bilinear fringes.
	float alpha = coverage / float(TAP_COUNT);
	near_bokeh[tid.xy] = float4(min(fg.rgb / max(fg.a, 1e-8), 65504.0) * alpha, alpha);
	far_bokeh[tid.xy] = float4(min(bg.rgb / max(bg.a, 1e-8), 65504.0), bg.a > 0.0 ? 1.0 : 0.0);
	bokeh_alpha[tid.xy] = float2(
			fg.a > 0.0 ? saturate(near_cov / max(fg.a, 1e-8)) : 0.0,
			bg.a > 0.0 ? saturate(far_cov / max(bg.a, 1e-8)) : 0.0);
}
