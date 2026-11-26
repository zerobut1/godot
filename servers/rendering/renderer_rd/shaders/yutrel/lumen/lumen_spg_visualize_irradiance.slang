#include "lumen_screen_probe_common.slang"
[[vk::binding(13)]] Texture2D<float3> trace_radiance;
[[vk::binding(14)]] RWStructuredBuffer<float4> irradiance;
groupshared float4 values[64];

// Each equal-area parent covers four times the solid angle of one subdivided child.
[shader("compute")]
[numthreads(8, 8, 1)]
void VisualizeProbeIrradianceCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint lane_index : SV_GroupIndex)
{
	uint2 atlas = group.xy;
	if (!active_probe(atlas))
		return;
	uint index = probe_index(atlas);
	uint res = sp.tracing_oct_res;
	float4 sum = 0;
	if (get_screen_probe_depth(atlas, probe_depth) > 0)
	{
		float2 center = get_probe_texel_center(screen_tile(probe_pixel(index)));
		float3 normal = get_screen_probe_normal(atlas);
		for (uint y = lane.y; y < res; y += 8)
			for (uint x = lane.x; x < res; x += 8)
			{
				uint2 coord = atlas * res + uint2(x, y);
				uint info = ray_infos.Load(int3(coord, 0));
				float angle;
				float3 dir = equi_area_spherical_mapping(get_probe_tracing_uv(info, center, angle));
				float w = max(dot(normal, dir), 0.0) * float(1u << (2u * (info >> 12)));
				sum += float4(trace_radiance.Load(int3(coord, 0)), 1) * w;
			}
	}
	values[lane_index] = sum;
	GroupMemoryBarrierWithGroupSync();
	for (uint stride = 32; stride > 0; stride >>= 1)
	{
		if (lane_index < stride)
			values[lane_index] += values[lane_index + stride];
		GroupMemoryBarrierWithGroupSync();
	}
	if (lane_index == 0)
		irradiance[index] = float4(values[0].xyz / max(values[0].w, 1e-8), 1);
}
