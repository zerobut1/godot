#include "lumen_screen_probe_common.slang"

[[vk::binding(13)]] Texture2D<uint> trace_hit;
[[vk::binding(14)]] RWStructuredBuffer<uint> allocator;
[[vk::binding(15)]] RWStructuredBuffer<uint> trace_data;
[[vk::binding(16)]] RWStructuredBuffer<float> resume_distances;
struct CompactParams { uint for_sky; };
[[vk::push_constant]] ConstantBuffer<CompactParams> params;
groupshared uint compacted[256];
groupshared float distances[256];
groupshared uint group_count, base_index;

[shader("compute")]
[numthreads(16, 16, 1)]
void ScreenProbeCompactTracesCS(uint3 tid : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
		group_count = 0;
	GroupMemoryBarrierWithGroupSync();
	uint2 atlas = tid.xy / sp.tracing_oct_res;
	if (active_probe(atlas) && get_screen_probe_depth(atlas, probe_depth) > 0)
	{
		ProbeRayDistance ray = decode_probe_ray_distance(trace_hit.Load(int3(tid.xy, 0)));
		float limit = params.for_sky != 0 ? 3.402823466e38 : sp.max_trace_distance;
		if (!ray.hit && (!ray.reached_cache || params.for_sky != 0) && ray.distance < limit)
		{
			uint slot;
			InterlockedAdd(group_count, 1, slot);
			compacted[slot] = encode_screen_probe_trace_texel(probe_index(atlas), tid.xy % sp.tracing_oct_res);
			distances[slot] = ray.distance;
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (lane == 0)
		InterlockedAdd(allocator[0], group_count, base_index);
	GroupMemoryBarrierWithGroupSync();
	if (lane < group_count)
	{
		trace_data[base_index + lane] = compacted[lane];
		if (params.for_sky == 0)
			resume_distances[base_index + lane] = distances[lane];
	}
}
