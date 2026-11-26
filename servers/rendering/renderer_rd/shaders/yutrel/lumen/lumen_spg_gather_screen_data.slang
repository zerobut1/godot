#include "lumen_screen_probe_common.slang"
[[vk::binding(13)]] RWStructuredBuffer<float> brdf_pdf_sh;
groupshared SH3 samples[64];
groupshared uint sample_count;

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeGatherScreenDataCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	if (!active_probe(group.xy) || get_screen_probe_depth(group.xy, probe_depth) <= 0)
		return;
	if (index == 0)
		sample_count = 0;
	GroupMemoryBarrierWithGroupSync();
	float2 uv = probe_screen_uv(probe_index(group.xy));
	float2 offset = ((lane.xy + 0.5) / 8.0 * 2.0 - 1.0) * sp.downsample_factor;
	bool center = all(lane.xy == 4u);
	float2 pixel_center = clamp(uv * sp.viewport_size + (center ? float2(0) : offset), 0.0, float2(sp.viewport_size - 1u));
	ProbeMaterial m = read_probe_material(uint2(pixel_center));
	float relative = dot(probe_position.Load(int3(group.xy, 0)).xyz - m.position, m.normal) / get_screen_probe_depth(group.xy, probe_depth);
	if (m.valid && (exp2(-10000.0 * relative * relative) > 0.01 || center))
	{
		uint dst;
		InterlockedAdd(sample_count, 1, dst);
		samples[dst] = calc_diffuse_transfer_sh3(m.normal);
	}
	GroupMemoryBarrierWithGroupSync();
	uint count = sample_count;
	for (uint stride = 32; stride > 0; stride >>= 1)
	{
		if (index < stride && index + stride < count)
			samples[index] = add_sh3(samples[index], samples[index + stride]);
		GroupMemoryBarrierWithGroupSync();
	}
	if (index < 9)
	{
		SH3 sum = samples[0];
		float coefficient = index < 4 ? sum.v0[index & 3u] : (index < 8 ? sum.v1[index & 3u] : sum.v2);
		brdf_pdf_sh[probe_index(group.xy) * 9u + index] = count > 0 ? coefficient / count : 0;
	}
}
