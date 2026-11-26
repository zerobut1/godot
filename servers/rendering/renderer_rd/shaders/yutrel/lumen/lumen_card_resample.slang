import lumen_common;
import lumen_surface_cache;

struct ResampleRect
{
	int2 dst, size;
	float4 card_uv;
	uint source_card, flip_x;
	uint2 padding;
};
[[vk::binding(0, 0)]] StructuredBuffer<ResampleRect> rects;
[[vk::binding(1, 0)]] ConstantBuffer<LumenSceneUniforms> old_scene;
[[vk::binding(2, 0)]] StructuredBuffer<LumenCardData> old_cards;
[[vk::binding(3, 0)]] StructuredBuffer<uint2> old_table;
[[vk::binding(4, 0)]] Texture2D<float4> albedo_atlas;
[[vk::binding(5, 0)]] Texture2D<float2> normal_atlas;
[[vk::binding(6, 0)]] Texture2D<float3> emissive_atlas;
[[vk::binding(7, 0)]] Texture2D<float> depth_atlas;
[[vk::binding(8, 0)]] SamplerState point_sampler;

struct Vertex
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
	nointerpolation uint index : TEXCOORD1;
};

[shader("vertex")]
Vertex vertex_main(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
	static const uint corners[6] = { 0, 1, 2, 2, 1, 3 };
	uint corner = corners[vertex];
	float2 uv = float2(corner & 1, corner >> 1);
	ResampleRect rect = rects[instance];
	float2 pixel = rect.dst + uv * rect.size;
	Vertex output = { float4(pixel * (2.0 / CAPTURE_SIZE) - 1.0, 0, 1), uv, instance };
	return output;
}

struct Targets
{
	float4 albedo : SV_Target0;
	float4 normal : SV_Target1;
	float4 emissive : SV_Target2;
	float depth : SV_Depth;
};

[shader("fragment")]
Targets fragment_main(Vertex input)
{
	Targets output = {};
	output.normal = float4(0.5, 0.5, 0, 0);
	ResampleRect rect = rects[input.index];
	float2 uv = lerp(rect.card_uv.xy, rect.card_uv.zw, input.uv);
	if (rect.flip_x != 0)
		uv.x = 1.0 - uv.x;
	LumenCardData card = old_cards[rect.source_card];
	float2 local = get_card_local_position(card.world_extent, uv, 0).xy;
	LumenCardSample sample = compute_surface_cache_sample(card, rect.source_card, local, old_table,
			old_scene.physical_atlas_size, old_scene.inv_physical_atlas_size, false);
	if (sample.valid)
	{
		uv = sample.atlas_uv;
		float4 depths = depth_atlas.GatherRed(point_sampler, uv);
		float4 w = select(depths < 1.0, sample.texel_bilinear_weights, 0.0);
		float sum = dot(w, float4(1.0));
		if (sum > 0.0)
		{
			w /= sum;
			output.albedo = float4(dot(albedo_atlas.GatherRed(point_sampler, uv), w),
					dot(albedo_atlas.GatherGreen(point_sampler, uv), w), dot(albedo_atlas.GatherBlue(point_sampler, uv), w), 1);
			float nx = dot(normal_atlas.GatherRed(point_sampler, uv), w);
			if (rect.flip_x != 0)
				nx = 1.0 - nx;
			output.normal = float4(nx, dot(normal_atlas.GatherGreen(point_sampler, uv), w), 0, 1);
			output.emissive = float4(dot(emissive_atlas.GatherRed(point_sampler, uv), w),
					dot(emissive_atlas.GatherGreen(point_sampler, uv), w), dot(emissive_atlas.GatherBlue(point_sampler, uv), w), 0);
			output.depth = 1.0 - dot(depths, w);
		}
	}
	return output;
}
