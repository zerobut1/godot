[[vk::binding(0)]] RWStructuredBuffer<uint> direct_count;
[[vk::binding(1)]] RWStructuredBuffer<uint> indirect_count;
[[vk::binding(2)]] RWStructuredBuffer<uint> histogram;
[[vk::binding(3)]] RWStructuredBuffer<uint2> max_bucket;
[[vk::binding(4)]] RWStructuredBuffer<uint> tile_allocators;

[shader("compute")]
[numthreads(64, 1, 1)]
void ClearCardUpdateContextCS(uint i : SV_DispatchThreadID)
{
	if (i == 0)
	{
		direct_count[0] = 0;
		indirect_count[0] = 0;
	}
	if (i < 32)
		histogram[i] = 0;
	if (i < 2)
		max_bucket[i] = 0;
	if (i < 4)
		tile_allocators[i] = 0;
}
