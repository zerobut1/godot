#include "lumen_rc_update_common.slang"
import lumen_lighting_common;
#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif
[[vk::binding(1)]] StructuredBuffer<float4> trace_data;
[[vk::binding(2)]] Texture2D<float3> temp_radiance_atlas;
[[vk::binding(3)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> final_radiance_atlas;

[shader("compute")]
[numthreads(8, 8, 1)]
void FixupBordersAndGenerateMipsCS(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= RC_FINAL_PROBE_RESOLUTION))
		return;
	uint index = unpack_probe_trace(trace_data[id.z]).probe_index;
	uint2 wrapped = octahedral_map_wrap_border(id.xy, RC_FINAL_PROBE_RESOLUTION, RC_FINAL_PROBE_BORDER);
	uint2 input_pixel = temp_probe_coord(id.z) * RC_PROBE_RESOLUTION + wrapped;
	float3 lighting = temp_radiance_atlas.Load(int3(input_pixel, 0));
	uint2 final_pixel = probe_atlas_coord(index) * RC_FINAL_PROBE_RESOLUTION + id.xy;
	final_radiance_atlas[final_pixel] = float4(quantize_for_float_render_target(lighting, uint3(input_pixel, rc.frame_index_mod8), rc.quantization_error), 0);
}
