import lumen_common;
[[vk::binding(0)]] RWStructuredBuffer<uint> probe_allocator;
[[vk::binding(1)]] RWStructuredBuffer<int> free_list_allocator;
[[vk::binding(2)]] RWStructuredBuffer<uint> free_list;
[[vk::binding(3)]] RWStructuredBuffer<uint> last_used;
[[vk::binding(4)]] RWStructuredBuffer<uint> last_traced;
[[vk::binding(5)]] RWStructuredBuffer<float4> world_offset;

[shader("compute")]
[numthreads(64, 1, 1)]
void ClearProbeFreeListCS(uint index : SV_DispatchThreadID)
{
	if (index == 0)
	{
		probe_allocator[0] = 0;
		free_list_allocator[0] = 0;
	}
	if (index < RC_ATLAS_PROBES_X * RC_ATLAS_PROBES_Y)
	{
		free_list[index] = 0;
		last_used[index] = 0;
		last_traced[index] = 0;
		world_offset[index] = 0;
	}
}
