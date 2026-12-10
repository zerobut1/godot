[[vk::binding(0)]] StructuredBuffer<uint> histogram;
[[vk::binding(1)]] RWStructuredBuffer<uint2> max_bucket;
struct Params { uint2 budget; };
[[vk::push_constant]] ConstantBuffer<Params> params;

[shader("compute")]
[numthreads(64, 1, 1)]
void SelectMaxUpdateBucketCS(uint c : SV_GroupID, uint lane : SV_GroupIndex)
{
	if (lane != 0)
		return;
	uint sum = 0, bucket = 0, limit = params.budget[c];
	for (; bucket < 16; ++bucket)
	{
		uint count = histogram[c * 16 + bucket];
		if (sum + count >= params.budget[c])
		{
			limit -= sum;
			break;
		}
		sum += count;
	}
	max_bucket[c] = uint2(bucket, limit);
}
