#define SPG_WRITE_TRACE
#include "lumen_spg_trace_common.slang"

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
