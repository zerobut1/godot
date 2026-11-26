import lumen_surface_cache;

struct CardCopyRect
{
	int2 src, dst, size;
	uint dilate, padding;
};
[[vk::binding(0, 0)]] StructuredBuffer<CardCopyRect> rects;
[[vk::binding(1, 0)]] Texture2D<float4> capture_albedo;
[[vk::binding(2, 0)]] Texture2D<float4> capture_normal;
[[vk::binding(3, 0)]] Texture2D<float4> capture_emissive;
[[vk::binding(4, 0)]] Texture2D<float> capture_depth;

struct CardMaterial
{
	float4 albedo;
	float2 normal;
	float3 emissive;
	float depth;
};

CardMaterial read_capture(CardCopyRect rect, int2 src)
{
	int3 coord = int3(src, 0);
	float4 normal = capture_normal.Load(coord);
	CardMaterial result;
	result.albedo = capture_albedo.Load(coord);
	result.normal = normal.xy;
	result.emissive = capture_emissive.Load(coord).rgb;
	float depth = capture_depth.Load(coord);
	bool valid = normal.a > 0.5;
	if (rect.dilate != 0)
	{
		float4 albedo_sum = 0;
		float3 normal_sum = 0;
		float depth_sum = 0, count = 0;
		for (int y = -1; y <= 1; ++y)
		{
			for (int x = -1; x <= 1; ++x)
			{
				int2 q = src + int2(x, y);
				if (any(q < rect.src) || any(q >= rect.src + rect.size) || (valid && (x != 0 || y != 0)))
					continue;
				float4 n = capture_normal.Load(int3(q, 0));
				if (n.a > 0.5)
				{
					float4 a = capture_albedo.Load(int3(q, 0));
					a.rgb *= a.rgb;
					albedo_sum += float4(uint4((a + 1.0 / 512.0) * 255.0)) / 255.0;
					float3 encoded = saturate(decode_surface_cache_card_space_normal(n.xy) * 0.5 + 0.5);
					normal_sum += float3(uint3((encoded + 1.0 / 2048.0) * 1023.0)) * (2.0 / 1023.0) - 1.0;
					depth_sum += capture_depth.Load(int3(q, 0));
					count += 1;
				}
			}
		}
		albedo_sum /= max(count, 1.0);
		result.albedo = float4(sqrt(albedo_sum.rgb), albedo_sum.a);
		if (!valid && count > 0)
			normal_sum = dot(normal_sum, normal_sum) > 1e-8 ? normalize(normal_sum) : float3(0, 0, 1);
		result.normal = saturate(normal_sum.xy * 0.5 + 0.5);
		depth = depth_sum / max(count, 1.0);
		valid = count > 0;
	}
	result.depth = encode_surface_cache_depth(1.0 - depth, valid);
	return result;
}
