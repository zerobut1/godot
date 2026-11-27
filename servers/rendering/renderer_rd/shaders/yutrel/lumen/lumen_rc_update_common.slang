#include "lumen_radiance_cache_common.slang"

uint priority_bucket(uint last_traced, uint last_used, uint clipmap)
{
	if (last_traced == PROBE_FRAME_INDEX_NEVER_TRACED)
		return 0;
	uint frames = last_used > last_traced ? last_used - last_traced : 1;
	return uint(15.0 - clamp(log2(frames / (clipmap + 1.0)), 0.0, 14.0));
}

uint probe_trace_cost_budget()
{
	return min(rc.num_probes_to_trace_budget, 0x3fffffffu) * 4u;
}

uint probe_trace_cost(float3 translated_center)
{
	float distance_sq = dot(translated_center, translated_center);
	if (distance_sq >= rc.downsample_distance_sq)
		return 1;
	return distance_sq < rc.supersample_distance_sq ? 16 : 4;
}

struct ProbeTrace
{
	float3 center;
	uint clipmap, probe_index;
	bool force_downsample;
};

float4 pack_probe_trace(ProbeTrace probe)
{
	uint bits = (probe.clipmap << 24) | probe.probe_index | (uint(probe.force_downsample) << 31);
	return float4(probe.center, asfloat(bits));
}

ProbeTrace unpack_probe_trace(float4 data)
{
	uint bits = asuint(data.w);
	ProbeTrace probe = { data.xyz, (bits >> 24) & 0x7fu, bits & 0xffffffu, (bits >> 31) != 0 };
	return probe;
}

uint2 pack_trace_tile_info(uint2 coord, uint level, uint trace_index)
{
	return uint2(coord.x | (coord.y << 8) | (level << 16), trace_index);
}

void unpack_trace_tile_info(uint2 packed, out uint2 coord, out uint level, out uint trace_index)
{
	coord = uint2(packed.x, packed.x >> 8) & 0xffu;
	level = (packed.x >> 16) & 0xffu;
	trace_index = packed.y;
}
