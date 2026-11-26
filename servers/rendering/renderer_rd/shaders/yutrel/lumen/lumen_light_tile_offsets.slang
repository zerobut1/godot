[[vk::binding(0)]] StructuredBuffer<uint> counts;
[[vk::binding(1)]] RWStructuredBuffer<uint> offsets;
struct Params { uint num_slots; };
[[vk::push_constant]] ConstantBuffer<Params> params;

[shader("compute")]
[numthreads(1, 1, 1)]
void ComputeLightTileOffsetsPerLightCS()
{
	uint offset = 0;
	for (uint i = 3; i < params.num_slots; ++i)
	{
		offsets[i] = offset;
		offset += counts[i];
	}
	for (uint i = 0; i < 3; ++i)
	{
		offsets[i] = offset;
		offset += counts[i];
	}
}
