import lumen_common;
import lumen_surface_cache;
import lumen_lighting_common;

struct ResampleRect
{
	int2 dst, size;
	float4 card_uv;
	uint source_card, flip_x;
	uint2 padding;
};
[[vk::binding(0)]] StructuredBuffer<ResampleRect> rects;
[[vk::binding(1)]] ConstantBuffer<LumenSceneUniforms> old_scene;
[[vk::binding(2)]] StructuredBuffer<LumenCardData> old_cards;
[[vk::binding(3)]] StructuredBuffer<uint2> old_table;
[[vk::binding(4)]] Texture2D<float3> direct_atlas;
[[vk::binding(5)]] StructuredBuffer<uint4> tile_history;
[[vk::binding(6)]] SamplerState bilinear_sampler;
#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif
[[vk::binding(7)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> capture_direct;
[[vk::binding(8)]] RWStructuredBuffer<uint4> capture_history;
[[vk::binding(9)]] StructuredBuffer<uint> resample_tiles;

[[vk::binding(10)]] Texture2D<float3> indirect_atlas;
[[vk::binding(11)]] Texture2D<float> radiosity_frames;
[[vk::binding(12)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> capture_indirect;
#ifndef FRAMES_FORMAT
#define FRAMES_FORMAT "r8"
#endif
[[vk::binding(13)]] [[vk::image_format(FRAMES_FORMAT)]] RWTexture2D<float> capture_radiosity_frames;

groupshared float frames[64];
groupshared uint4 visibility[64];
[shader("compute")]
[numthreads(8, 8, 1)]
void ResampleLightingHistoryToCardCaptureAtlasCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	uint tile = resample_tiles[group.x];
	ResampleRect rect = rects[tile >> 8];
	uint2 coord = 8 * (uint2(tile, tile >> 4) & 15) + lane;
	float2 uv = lerp(rect.card_uv.xy, rect.card_uv.zw, (coord + 0.5) / rect.size);
	if (rect.flip_x != 0)
		uv.x = 1.0 - uv.x;
	LumenCardData card = old_cards[rect.source_card];
	LumenCardSample sample = compute_surface_cache_sample(card, rect.source_card, get_card_local_position(card.world_extent, uv, 0).xy,
			old_table, old_scene.physical_atlas_size, old_scene.inv_physical_atlas_size, true);
	float3 direct = 0, indirect = 0;
	uint2 src_pixel = min(uint2(sample.atlas_uv * old_scene.physical_atlas_size), uint2(old_scene.physical_atlas_size) - 1);
	uint src = 2 * tile_index(src_pixel, uint(old_scene.physical_atlas_size.x));
	if (sample.valid)
	{
		direct = direct_atlas.SampleLevel(bilinear_sampler, sample.atlas_uv, 0);
		indirect = indirect_atlas.SampleLevel(bilinear_sampler, sample.atlas_uv, 0);
	}
	uint2 pixel = uint2(rect.dst) + coord;
	capture_direct[pixel] = float4(direct, 0);
	capture_indirect[pixel] = float4(indirect, 0);
	frames[index] = sample.valid ? radiosity_frames.Load(int3(src_pixel / CARD_TILE_SIZE, 0)) : 0;
	uint dst = 2 * tile_index(pixel, CAPTURE_SIZE);
	for (uint half_index = 0; half_index < 2; ++half_index)
	{
		uint4 bits = sample.valid ? tile_history[src + half_index] : uint4(0);
		GroupMemoryBarrierWithGroupSync();
		visibility[index] = bits;
		for (uint stride = 32; stride > 0; stride >>= 1)
		{
			GroupMemoryBarrierWithGroupSync();
			if (index < stride)
			{
				visibility[index] &= visibility[index + stride];
				if (half_index == 0)
					frames[index] += frames[index + stride];
			}
		}
		if (index == 0)
			capture_history[dst + half_index] = visibility[0];
	}
	if (index == 0)
		capture_radiosity_frames[pixel / CARD_TILE_SIZE] = frames[0] / 64.0;
}
