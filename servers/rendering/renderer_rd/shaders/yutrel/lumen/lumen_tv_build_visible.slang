import lumen_tv_common;

[[vk::binding(4)]] RWStructuredBuffer<uint> visible_count;
[[vk::binding(5)]] RWStructuredBuffer<uint> visible_froxels;

groupshared uint shared_count;
groupshared uint shared_base;

[shader("compute")]
[numthreads(4, 4, 4)]
void BuildVisibleTranslucencyFroxelsCS(uint3 cell : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
		shared_count = 0;
	GroupMemoryBarrierWithGroupSync();

	bool visible = all(cell < tv.grid_size) && is_froxel_visible(cell);
	uint local_idx = 0;
	if (visible)
		InterlockedAdd(shared_count, 1u, local_idx);
	GroupMemoryBarrierWithGroupSync();

	if (lane == 0 && shared_count > 0)
		InterlockedAdd(visible_count[0], shared_count, shared_base);
	GroupMemoryBarrierWithGroupSync();

	if (visible)
		visible_froxels[shared_base + local_idx] = (cell.z << 20) | (cell.y << 10) | cell.x;
}
