import lumen_screen_probe_common;

[[vk::binding(13)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> out_depth;
[[vk::binding(14)]] [[vk::image_format("rg8")]] RWTexture2D<float2> out_normal;
[[vk::binding(15)]] [[vk::image_format("r16ui")]] RWTexture2D<uint> out_speed;
[[vk::binding(16)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> out_position;

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeDownsampleDepthUniformCS(uint3 tid : SV_DispatchThreadID)
{
	if (all(tid.xy < sp.view_size))
	{
		uint2 pixel = min(tid.xy * sp.downsample_factor + get_screen_tile_jitter(sp.frame_index_mod8), sp.viewport_size - 1u);
		write_probe_material(out_depth, out_normal, out_speed, out_position, tid.xy, pixel, read_probe_material(pixel));
	}
}
