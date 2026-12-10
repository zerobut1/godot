import lumen_spg_trace_common;

[[vk::binding(13)]] RWTexture2D<float4> out_radiance;
[[vk::binding(14)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_hit;

[shader("compute")]
[numthreads(8, 8, 1)]
void ClearTracesCS(uint3 tid : SV_DispatchThreadID)
{
	if (all(tid.xy < sp.atlas_size * sp.tracing_oct_res))
	{
		out_radiance[tid.xy] = 0;
		out_hit[tid.xy] = encode_probe_ray_distance(0, false, false, false);
	}
}
