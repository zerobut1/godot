#include "lumen_lighting_surface.slang"

#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif
[[vk::binding(8)]] StructuredBuffer<uint> tile_count;
[[vk::binding(9)]] StructuredBuffer<uint> card_tiles;
[[vk::binding(10)]] StructuredBuffer<uint> offset_num_per_tile;
[[vk::binding(11)]] StructuredBuffer<uint2> lights_per_tile;
[[vk::binding(12)]] StructuredBuffer<uint> shadow_masks;
[[vk::binding(13)]] StructuredBuffer<LumenPageLightingState> page_state;
[[vk::binding(14)]] RWStructuredBuffer<uint4> tile_history;
[[vk::binding(15)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> direct_lighting;
struct Params { float3 quantization_error; };
[[vk::push_constant]] ConstantBuffer<Params> params;
groupshared uint all_visible, all_shadowed;

[shader("compute")]
[numthreads(8, 8, 1)]
void LumenCardBatchDirectLightingCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint i : SV_GroupIndex)
{
	uint index = linear_group(group);
	if (index >= tile_count[0])
		return;
	uint tile = card_tiles[index];
	uint2 pixel;
	SurfaceCacheData surface = load_surface(tile, lane, pixel);
	uint range = offset_num_per_tile[index];
	float3 irradiance = 0;
	uint4 bits[2];
	bits[0] = bits[1] = 0;
	for (uint j = 0; j < (range >> 24); ++j)
	{
		uint2 entry = lights_per_tile[(range & 0xffffff) + j];
		float factor = 1;
		if (surface.valid)
		{
			if (entry.y != 0xffffffffu)
			{
				uint mask = shadow_masks[16 * entry.y + i / 4];
				factor = float((mask >> (8 * (i % 4))) & 127) / 127.0;
			}
			if (factor > 0)
			{
				LumenPackedLight light = lights[entry.x];
				float3 L;
				float attenuation = light_attenuation(light, surface.world_position, L);
				irradiance += light.light.radiance * (saturate(dot(surface.world_normal, L)) * attenuation) * factor;
			}
		}
		if (i == 0)
		{
			all_visible = 1;
			all_shadowed = 1;
		}
		GroupMemoryBarrierWithGroupSync();
		if (surface.valid)
		{
			if (factor > 0.01)
				InterlockedAnd(all_shadowed, 0);
			if (factor < 0.99)
				InterlockedAnd(all_visible, 0);
		}
		GroupMemoryBarrierWithGroupSync();
		if (i == 0 && (all_visible != 0 || all_shadowed != 0))
		{
			uint bit = entry.x & 255;
			bits[bit / 128][(bit / 32) & 3] |= 1u << (bit & 31);
		}
	}
	if (i == 0)
	{
		uint history = 2 * tile_index(pixel, uint(scene.physical_atlas_size.x));
		tile_history[history] = bits[0];
		tile_history[history + 1] = bits[1];
	}
	uint temporal = page_state[tile & 0xffffff].direct_lighting_temporal_index;
	direct_lighting[pixel] = float4(quantize_for_float_render_target(irradiance, uint3(pixel, temporal), params.quantization_error), 0);
}
