[[vk::binding(0, 0)]] StructuredBuffer<uint2> feedback;
[[vk::binding(1, 0)]] StructuredBuffer<uint> indices;
[[vk::binding(2, 0)]] StructuredBuffer<uint> counts;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint2> compacted;
struct Params { uint buffer_size; };
[[vk::push_constant]] ConstantBuffer<Params> params;

[shader("compute")]
[numthreads(64, 1, 1)]
void compact_hash_table_cs(uint3 tid : SV_DispatchThreadID)
{
	uint hits = counts[tid.x];
	if (hits > 0)
	{
		uint offset;
		InterlockedAdd(compacted[0].x, 1, offset);
		uint index = indices[tid.x];
		if (offset < 1023u && index < params.buffer_size)
		{
			uint2 value = feedback[index];
			value.y |= min(hits, 65535u) << 16;
			compacted[offset + 1] = value;
		}
	}
}
