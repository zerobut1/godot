#include "lumen_refl_common.slang"

[[vk::binding(8)]] Texture2D<float> ray_depth;
[[vk::binding(9)]] Texture2D<float> trace_hit;
[[vk::binding(10)]] RWStructuredBuffer<uint> compact_data;
groupshared uint masks[2];
groupshared uint base_offset;

[shader("compute")]
[numthreads(8, 8, 1)]
void compact(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	if (lane < 2)
		masks[lane] = 0;
	GroupMemoryBarrierWithGroupSync();
	uint x = (lane & 1) | ((lane >> 1) & 2) | ((lane >> 2) & 4);
	uint y = ((lane >> 1) & 1) | ((lane >> 2) & 2) | ((lane >> 3) & 4);
	uint2 px = tile_origin(group) + uint2(x,y);
	bool keep = false;
	if (all(px < rf.viewport_size) && ray_depth[px] > 0)
	{
		bool hit;
		decode_ray_distance(trace_hit[px], hit);
		keep = !hit;
	}
	uint bit = 1u << (lane & 31u);
	if (keep)
		InterlockedOr(masks[lane >> 5], bit);
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0)
		InterlockedAdd(compact_count[0], countbits(masks[0]) + countbits(masks[1]), base_offset);
	GroupMemoryBarrierWithGroupSync();
	if (keep)
	{
		uint prefix = countbits(masks[lane >> 5] & (bit - 1u));
		compact_data[base_offset + prefix + (lane >= 32 ? countbits(masks[0]) : 0)] = pack_coord(px);
	}
}
