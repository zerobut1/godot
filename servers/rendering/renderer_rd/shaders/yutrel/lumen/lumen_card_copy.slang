import common;
import lumen_surface_cache;

struct CardCopyRect
{
	int2 src, dst, size;
	uint2 padding;
};
[[vk::binding(0, 0)]] StructuredBuffer<CardCopyRect> rects;
[[vk::binding(1, 0)]] Texture2D<float4> capture_albedo;
[[vk::binding(2, 0)]] Texture2D<float4> capture_normal;
[[vk::binding(3, 0)]] Texture2D<float4> capture_emissive;
[[vk::binding(4, 0)]] Texture2D<float> capture_depth;

struct CopyParams { float inv_atlas_size; };
[[vk::push_constant]] ConstantBuffer<CopyParams> params;

struct CopyVertex
{
	float4 position : SV_Position;
	nointerpolation uint rect_index : TEXCOORD0;
};

[shader("vertex")]
CopyVertex vertex_main(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID)
{
	static const uint corners[6] = { 0, 1, 2, 2, 1, 3 };
	uint corner = corners[vertex_id];
	CardCopyRect rect = rects[instance_id];
	float2 pixel = rect.dst + int2(corner & 1, corner >> 1) * rect.size;
	CopyVertex output;
	output.position = float4(pixel * (2.0 * params.inv_atlas_size) - 1.0, 0, 1);
	output.rect_index = instance_id;
	return output;
}

struct MaterialTargets
{
	float4 albedo : SV_Target0;
	float2 normal : SV_Target1;
	float3 emissive : SV_Target2;
	float depth : SV_Target3;
};

[shader("fragment")]
MaterialTargets fragment_main(CopyVertex input)
{
	CardCopyRect rect = rects[input.rect_index];
	int2 src = rect.src + int2(input.position.xy) - rect.dst;
	float4 normal = capture_normal.Load(int3(src, 0));
	MaterialTargets output;
	if (normal.a > 0.5)
	{
		output.albedo = capture_albedo.Load(int3(src, 0));
		output.normal = normal.xy;
		output.emissive = capture_emissive.Load(int3(src, 0)).rgb;
		output.depth = encode_surface_cache_depth(1.0 - capture_depth.Load(int3(src, 0)), true);
		return output;
	}

	// Read exclusively from the original capture. Dilation cannot propagate twice
	// or pick up a texel from the adjacent shelf allocation.
	float3 albedo = 0, n = 0, emission = 0;
	float hw_depth = 0, count = 0;
	[unroll] for (int y = -1; y <= 1; ++y)
	{
		[unroll] for (int x = -1; x <= 1; ++x)
		{
			if (x == 0 && y == 0)
				continue;
			int3 q = int3(clamp(src + int2(x, y), rect.src, rect.src + rect.size - 1), 0);
			float4 neighbor = capture_normal.Load(q);
			if (neighbor.a > 0.5)
			{
				float3 encoded = capture_albedo.Load(q).rgb;
				albedo += encoded * encoded;
				n += decode_surface_cache_card_space_normal(neighbor.xy);
				emission += capture_emissive.Load(q).rgb;
				hw_depth += capture_depth.Load(q);
				count += 1.0;
			}
		}
	}
	float inv = rcp(max(1.0, count));
	output.albedo = float4(sqrt(albedo * inv), count > 0 ? 1.0 : 0.0);
	output.normal = normalize_or(n, float3(0, 0, 1)).xy * 0.5 + 0.5;
	output.emissive = emission * inv;
	output.depth = encode_surface_cache_depth(1.0 - hw_depth * inv, count > 0);
	return output;
}
