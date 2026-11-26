import lumen_common;
import lumen_lighting_common;
[[vk::binding(0)]] StructuredBuffer<uint> tile_count;
[[vk::binding(1)]] StructuredBuffer<uint> card_tiles;
[[vk::binding(2)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(3)]] Texture2D<float> depth_atlas;
[[vk::binding(4)]] RWStructuredBuffer<uint> depth_ranges;
struct Params { uint atlas_size; };
[[vk::push_constant]] ConstantBuffer<Params> params;
groupshared uint min_depth, max_depth;

[shader("compute")]
[numthreads(8, 8, 1)]
void CalculateCardTileDepthRangesCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID)
{
	uint index = linear_group(group);
	if (index >= tile_count[0])
		return;
	if (all(lane == 0))
	{
		min_depth = 0xffffffffu;
		max_depth = 0;
	}
	GroupMemoryBarrierWithGroupSync();
	uint tile = card_tiles[index];
	uint2 coord = atlas_origin(pages[tile & 0xffffff], params.atlas_size) + 8 * tile_coord(tile) + lane;
	float depth = depth_atlas.Load(int3(coord, 0));
	if (depth < 1)
	{
		InterlockedMin(min_depth, asuint(depth));
		InterlockedMax(max_depth, asuint(depth));
	}
	GroupMemoryBarrierWithGroupSync();
	if (all(lane == 0))
	{
		bool empty = min_depth == 0xffffffffu;
		float lo = empty ? 0.0 : asfloat(min_depth);
		float hi = empty ? 1.0 : asfloat(max_depth);
		depth_ranges[index] = f32tof16(lo) | (f32tof16(hi) << 16);
	}
}
