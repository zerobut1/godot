import lumen_screen_probe_common;
[[vk::binding(13)]] RWStructuredBuffer<float> brdf_pdf_sh;
groupshared SH3 samples[64];
groupshared uint sample_count;

void accumulate_probe_sample(float2 uv, float4 probe_pos_depth, uint2 sample_lane, inout SH3 acc_sh, inout uint acc_count)
{
	float2 offset = ((float2(sample_lane) + 0.5) * (2.0 / 8.0) - 1.0) * float(sp.downsample_factor);
	bool center = all(sample_lane == 4u);
	float2 pixel_center = clamp(uv * float2(sp.viewport_size) + (center ? float2(0.0) : offset), 0.0, float2(sp.viewport_size - 1u));
	ProbeMaterial m = read_probe_material(uint2(pixel_center));
	float relative = dot(probe_pos_depth.xyz - m.position, m.normal) * rcp(probe_pos_depth.w);
	// exp2(-10000.0 * r^2) > 0.01 <=> r^2 < log2(100) / 10000 = 6.64385619e-4
	if (m.valid && (relative * relative < 6.64385619e-4 || center))
	{
		acc_sh = add_sh3(acc_sh, calc_diffuse_transfer_sh3(m.normal));
		acc_count += 1u;
	}
}

// Single-wave (32-thread) reduction: 0 B groupshared, 0 barriers, 0 atomics.
[shader("compute")]
[numthreads(8, 4, 1)]
void ScreenProbeGatherScreenDataWave32CS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	float4 probe_pos_depth = probe_position.Load(int3(group.xy, 0));
	if (!active_probe(group.xy) || probe_pos_depth.w <= 0.0)
		return;
	uint pidx = probe_index(group.xy);
	float2 uv = probe_screen_uv(pidx);
	SH3 acc = { float4(0.0), float4(0.0), 0.0 };
	uint acc_count = 0u;
	accumulate_probe_sample(uv, probe_pos_depth, lane.xy, acc, acc_count);
	accumulate_probe_sample(uv, probe_pos_depth, lane.xy + uint2(0u, 4u), acc, acc_count);

	uint count = WaveActiveSum(acc_count);
	float4 sum_v0 = WaveActiveSum(acc.v0);
	float4 sum_v1 = WaveActiveSum(acc.v1);
	float sum_v2 = WaveActiveSum(acc.v2);
	if (index < 9u)
	{
		float coefficient = index < 4u ? sum_v0[index & 3u] : (index < 8u ? sum_v1[index & 3u] : sum_v2);
		brdf_pdf_sh[pidx * 9u + index] = count > 0u ? coefficient * rcp(float(count)) : 0.0;
	}
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeGatherScreenDataCS(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	float4 probe_pos_depth = probe_position.Load(int3(group.xy, 0));
	if (!active_probe(group.xy) || probe_pos_depth.w <= 0.0)
		return;
	if (index == 0)
		sample_count = 0;
	GroupMemoryBarrierWithGroupSync();
	uint pidx = probe_index(group.xy);
	float2 uv = probe_screen_uv(pidx);
	float2 offset = ((lane.xy + 0.5) / 8.0 * 2.0 - 1.0) * sp.downsample_factor;
	bool center = all(lane.xy == 4u);
	float2 pixel_center = clamp(uv * sp.viewport_size + (center ? float2(0) : offset), 0.0, float2(sp.viewport_size - 1u));
	ProbeMaterial m = read_probe_material(uint2(pixel_center));
	float relative = dot(probe_pos_depth.xyz - m.position, m.normal) / probe_pos_depth.w;
	if (m.valid && (relative * relative < 6.64385619e-4 || center))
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
		brdf_pdf_sh[pidx * 9u + index] = count > 0 ? coefficient / count : 0;
	}
}
