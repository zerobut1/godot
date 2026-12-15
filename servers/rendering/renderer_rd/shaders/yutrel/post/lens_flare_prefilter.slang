import common;

[[vk::binding(0, 0)]] Texture2D<float4> hdr;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dest;
[[vk::binding(2, 0)]] Texture2D<float2> exposure_tex;
struct PrefilterParams
{
	int2 origin, size;
	float exposure, threshold;
	uint use_auto_exposure, pad;
};
[[vk::push_constant]] ConstantBuffer<PrefilterParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	int2 base = int2(tid.xy) * 4;
	if (any(base >= params.size)) return;
	float exposure = params.use_auto_exposure != 0 ? exposure_tex.Load(int3(0, 0, 0)).r : params.exposure;
	float knee = max(0.5 * params.threshold, 1e-5);
	float4 sum = 0;
	[unroll] for (int i = 0; i < 16; ++i)
	{
		int2 pixel = min(base + int2(i & 3, i >> 2), params.size - 1);
		float3 c = hdr.Load(int3(params.origin + pixel, 0)).rgb;
		c = clamp(sanitize_finite(c) * exposure, 0.0, 65504.0);
		float brightness = max(c.r, max(c.g, c.b));
		float soft = clamp(brightness - params.threshold + knee, 0.0, 2.0 * knee);
		soft = soft * soft / (4.0 * knee);
		c *= max(soft, brightness - params.threshold) / max(brightness, 1e-5);
		sum += float4(c, 1.0) / (1.0 + dot(c, float3(0.2126, 0.7152, 0.0722)));
	}
	float2 d = abs((tid.xy + 0.5) / float2((params.size + 3) / 4) - 0.5);
	float fade = (1.0 - smoothstep(0.45, 0.7071, length(d))) * (1.0 - smoothstep(0.45, 0.5, max(d.x, d.y)));
	float3 filtered = min(sum.rgb / sum.a, 65504.0) * fade;
	// Softly roll off extreme sun-disc peaks so point sources stay lush without flooding the frame.
	float luma = max(filtered.r, max(filtered.g, filtered.b));
	filtered *= 1.0 / (1.0 + luma * 0.08);
	dest[tid.xy] = float4(filtered, 1.0);
}
