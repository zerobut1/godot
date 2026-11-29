__exported import lumen_surface_cache;

public struct CardCopyRect
{
	public int2 src, dst, size;
	public uint dilate, padding;
};
[[vk::binding(0, 0)]] public StructuredBuffer<CardCopyRect> rects;
[[vk::binding(1, 0)]] public Texture2D<float4> capture_albedo;
[[vk::binding(2, 0)]] public Texture2D<float4> capture_normal;
[[vk::binding(3, 0)]] public Texture2D<float4> capture_emissive;
[[vk::binding(4, 0)]] public Texture2D<float> capture_depth;

public struct CopyParams { public float inv_atlas_size; };

public struct CopyVertex
{
	public float4 position : SV_Position;
	public nointerpolation uint rect_index : TEXCOORD0;
};

public CopyVertex copy_vertex(uint vertex_id, uint instance_id, float inv_atlas_size)
{
	static const uint corners[6] = { 0, 1, 2, 2, 1, 3 };
	uint corner = corners[vertex_id];
	CardCopyRect rect = rects[instance_id];
	float2 pixel = rect.dst + int2(corner & 1, corner >> 1) * rect.size;
	CopyVertex output;
	output.position = float4(pixel * (2.0 * inv_atlas_size) - 1.0, 0, 1);
	output.rect_index = instance_id;
	return output;
}

public struct CardMaterial
{
	public float4 albedo;
	public float2 normal;
	public float3 emissive;
	public float depth;
};

public CardMaterial read_capture(CardCopyRect rect, int2 src)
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
