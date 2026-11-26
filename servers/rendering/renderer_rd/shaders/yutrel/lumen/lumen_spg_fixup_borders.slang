#include "lumen_screen_probe_common.slang"

[[vk::binding(13)]] Texture2D<float4> probe_radiance;
[[vk::binding(14)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> out_radiance_with_border;

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeFixupBordersCS(uint3 tid : SV_DispatchThreadID)
{
	uint2 pixel = tid.xy;
	uint res = sp.gather_oct_res_with_border;
	uint2 atlas = pixel / res;
	if (!active_probe(atlas))
		return;
	float3 rad = 0;
	if (get_screen_probe_depth(atlas, probe_depth) > 0.0)
	{
		uint2 texel = octahedral_map_wrap_border(pixel % res, res, 1u);
		rad = probe_radiance.Load(int3(atlas * sp.gather_oct_res + texel, 0)).rgb;
	}
	out_radiance_with_border[pixel] = float4(quantize_for_float_render_target(rad, uint3(pixel, sp.frame_index_mod8), sp.quantization_error), 0);
}
