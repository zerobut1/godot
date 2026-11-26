[[vk::binding(0, 0)]] StructuredBuffer<uint> allocator;
[[vk::binding(1, 0)]] StructuredBuffer<uint2> feedback;
[[vk::binding(2, 0)]] RWStructuredBuffer<uint> keys;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> indices;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> counts;
struct Params { uint buffer_size; };
[[vk::push_constant]] ConstantBuffer<Params> params;

uint murmur_mix(uint h)
{
	h ^= h >> 16;
	h *= 0x85ebca6bu;
	h ^= h >> 13;
	h *= 0xc2b2ae35u;
	return h ^ (h >> 16);
}

uint murmur_add(uint h, uint k)
{
	k *= 0xcc9e2d51u;
	k = (k << 15) | (k >> 17);
	h ^= k * 0x1b873593u;
	return ((h << 13) | (h >> 19)) * 5 + 0xe6546b64u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void build_hash_table_cs(uint3 tid : SV_DispatchThreadID)
{
	if (tid.x >= min(allocator[0], params.buffer_size))
		return;
	uint2 value = feedback[tid.x];
	uint key = max(murmur_add(murmur_mix(value.x), value.y), 1u);
	uint bucket = 0;
	bool found = false;
	for (uint step = 0; step < 32; ++step)
	{
		bucket = (key + step) & 2047u;
		uint stored = keys[bucket];
		if (stored == key)
		{
			found = true;
			break;
		}
		if (stored != 0)
			continue;
		InterlockedCompareExchange(keys[bucket], 0, key, stored);
		if (stored == 0)
		{
			indices[bucket] = tid.x;
			found = true;
			break;
		}
		if (stored == key)
		{
			found = true;
			break;
		}
	}
	if (found)
		InterlockedAdd(counts[bucket], 1);
}
