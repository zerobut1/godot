[[vk::binding(0)]] RWStructuredBuffer<uint> trace_allocator;
[[vk::binding(1)]] RWStructuredBuffer<uint> max_bucket;
[[vk::binding(2)]] RWStructuredBuffer<uint> max_traces_from_bucket;
[[vk::binding(3)]] RWStructuredBuffer<uint> min_new_probe_cost;
[[vk::binding(4)]] RWStructuredBuffer<uint> probes_trace_cost;
[[vk::binding(5)]] RWStructuredBuffer<uint> priority_histogram;

[shader("compute")]
[numthreads(16, 1, 1)]
void ClearRadianceCacheUpdateResourcesCS(uint lane : SV_GroupIndex)
{
	if (lane == 0)
	{
		trace_allocator[0] = 0;
		max_bucket[0] = 0;
		max_traces_from_bucket[0] = 0;
		min_new_probe_cost[0] = 0;
	}
	if (lane < 2)
		probes_trace_cost[lane] = 0;
	priority_histogram[lane] = 0;
}
