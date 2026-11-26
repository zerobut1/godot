#define SPG_WRITE_MATERIAL
#include "lumen_screen_probe_common.slang"

[shader("compute")]
[numthreads(8, 8, 1)]
void ScreenProbeDownsampleDepthUniformCS(uint3 tid : SV_DispatchThreadID)
{
	if (all(tid.xy < sp.view_size))
	{
		uint2 pixel = min(tid.xy * sp.downsample_factor + get_screen_tile_jitter(sp.frame_index_mod8), sp.viewport_size - 1u);
		write_probe_material(tid.xy, pixel, read_probe_material(pixel));
	}
}
