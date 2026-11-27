#include "lumen_rc_update_common.slang"
[[vk::binding(1)]] StructuredBuffer<uint> priority_histogram;
[[vk::binding(2)]] RWStructuredBuffer<uint> max_bucket;
[[vk::binding(3)]] RWStructuredBuffer<uint> max_traces_from_bucket;

[shader("compute")]
[numthreads(1, 1, 1)]
void SelectMaxPriorityBucketCS()
{
	uint budget = probe_trace_cost_budget();
	uint sum = 0, bucket = 0, remaining = budget;
	for (; bucket < 16; ++bucket)
	{
		uint cost = priority_histogram[bucket];
		if (sum + cost >= budget)
		{
			remaining = budget - sum;
			break;
		}
		sum += cost;
	}
	max_bucket[0] = bucket;
	max_traces_from_bucket[0] = remaining;
}
