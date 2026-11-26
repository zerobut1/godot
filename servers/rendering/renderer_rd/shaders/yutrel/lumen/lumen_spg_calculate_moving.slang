#include "lumen_screen_probe_common.slang"

[[vk::binding(13)]] Texture2D<float> trace_moving;
[[vk::binding(14)]] [[vk::image_format(FRAMES_FORMAT)]] RWTexture2D<float> out_probe_moving;
groupshared float moving_sum[64];

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeCalculateMovingCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	uint2 atlas = group.xy;
	if (!active_probe(atlas))
		return;
	if (get_screen_probe_depth(atlas, probe_depth) <= 0.0)
	{
		if (index == 0)
			out_probe_moving[atlas] = 0.0;
		return;
	}
	uint res = sp.gather_oct_res;
	float sum = 0.0;
	for (uint y = lane.y; y < res; y += 8)
	{
		for (uint x = lane.x; x < res; x += 8)
			sum += trace_moving.Load(int3(atlas * res + uint2(x, y), 0));
	}
	moving_sum[index] = sum;
	GroupMemoryBarrierWithGroupSync();
	for (uint stride = 32; stride > 0; stride >>= 1)
	{
		if (index < stride)
			moving_sum[index] += moving_sum[index + stride];
		GroupMemoryBarrierWithGroupSync();
	}
	if (index == 0)
		out_probe_moving[atlas] = saturate(moving_sum[0] / float(res * res));
}
