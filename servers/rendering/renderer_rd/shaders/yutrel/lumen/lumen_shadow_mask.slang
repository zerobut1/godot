#include "lumen_lighting_surface.slang"

[[vk::binding(8)]] StructuredBuffer<uint> counts;
[[vk::binding(9)]] StructuredBuffer<uint> offsets;
[[vk::binding(10)]] StructuredBuffer<uint2> compact_tiles;
[[vk::binding(11)]] StructuredBuffer<uint4> tile_history;
[[vk::binding(12)]] StructuredBuffer<LumenPageLightingState> page_state;
[[vk::binding(13)]] RWStructuredBuffer<uint> shadow_masks;
[[vk::binding(14)]] RWStructuredBuffer<uint> trace_allocator;
[[vk::binding(15)]] RWStructuredBuffer<uint> traces;
struct Params { uint slot; };
[[vk::push_constant]] ConstantBuffer<Params> params;
groupshared uint masks[16], quad_needs_trace[16];
groupshared uint trace_count, trace_offset, local_traces[64];

[shader("compute")]
[numthreads(8, 8, 1)]
void LumenSceneDirectLightingShadowMaskFromLightAttenuationCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint i : SV_GroupIndex)
{
	uint index = linear_group(group);
	if (index >= counts[params.slot])
		return;
	if (i < 16)
	{
		masks[i] = 0;
		quad_needs_trace[i] = 1;
	}
	if (i == 0)
		trace_count = 0;
	GroupMemoryBarrierWithGroupSync();

	index += offsets[params.slot];
	uint2 tile = compact_tiles[index];
	LumenPackedLight light = lights[tile.x];
	uint2 pixel;
	SurfaceCacheData surface = load_surface(tile.y, lane, pixel);
	float3 L;
	float attenuation = light_attenuation(light, surface.world_position, L);
	bool lit = surface.valid && attenuation * saturate(dot(surface.world_normal, L)) > 0.0;
	bool needs_trace = lit && (light.flags & LIGHT_CAST_SHADOWS) != 0;
	uint mask = (lit ? 127 : 0) | (needs_trace ? 0 : 128);
	InterlockedOr(masks[i / 4], mask << (8 * (i % 4)));

	uint history_index = tile_index(pixel, uint(scene.physical_atlas_size.x));
	uint bit = tile.x & 255;
	uint4 bits = tile_history[history_index * 2 + bit / 128];
	bool uniform_visibility = (bits[(bit / 32) & 3] & (1u << (bit & 31))) != 0;
	uint quad = lane.x / 2 + 4 * (lane.y / 2);
	if (!needs_trace)
		InterlockedAnd(quad_needs_trace[quad], 0);
	GroupMemoryBarrierWithGroupSync();
	bool downsample = uniform_visibility && quad_needs_trace[quad] != 0;
	uint subquad = (lane.x & 1) + 2 * (lane.y & 1);
	uint temporal = page_state[tile.y & 0xffffff].direct_lighting_temporal_index;
	if (needs_trace && (!downsample || subquad == (temporal & 3)))
	{
		uint out_index;
		InterlockedAdd(trace_count, 1, out_index);
		local_traces[out_index] = index | (lane.x << 24) | (lane.y << 27) | (uint(downsample) << 30);
	}
	GroupMemoryBarrierWithGroupSync();
	if (i == 0)
		InterlockedAdd(trace_allocator[0], trace_count, trace_offset);
	GroupMemoryBarrierWithGroupSync();
	if (i < trace_count)
		traces[trace_offset + i] = local_traces[i];
	if (i < 16)
		shadow_masks[index * 16 + i] = masks[i];
}
