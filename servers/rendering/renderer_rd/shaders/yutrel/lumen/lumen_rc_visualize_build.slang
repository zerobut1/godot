#include "lumen_radiance_cache_common.slang"
[[vk::binding(1)]] Texture3D<uint> indirection;
[[vk::binding(2)]] RWStructuredBuffer<uint4> visualize_probes;
[[vk::binding(3)]] RWStructuredBuffer<uint> draw_args;

[shader("compute")]
[numthreads(4, 4, 4)]
void BuildProbeVisualizeBufferCS(uint3 id : SV_DispatchThreadID)
{
	if (decode_probe_indirection(indirection.Load(int4(id, 0))).probe_index != INVALID_PROBE_INDEX)
	{
		uint index;
		InterlockedAdd(draw_args[1], 1, index);
		if (index < MAX_NUM_PROBES)
			visualize_probes[index] = uint4(id.x % RC_CLIPMAP_GRID_RES, id.yz, id.x / RC_CLIPMAP_GRID_RES);
	}
}
