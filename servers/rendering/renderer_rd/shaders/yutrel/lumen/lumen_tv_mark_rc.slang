#include "lumen_tv_common.slang"
#define LUMEN_RC_UNIFORM_BINDING 30
#define LUMEN_RC_MARK_BINDING 31
#include "lumen_radiance_cache_common.slang"

[shader("compute")]
[numthreads(4, 4, 4)]
void MarkTranslucencyVolumeRadianceProbesCS(uint3 cell : SV_DispatchThreadID)
{
	if (any(cell >= tv.grid_size) || !is_froxel_visible(cell))
		return;
	float depth;
	float3 offset = tv.rc_clipmap_bias == 0 ? tv.frame_jitter_offset : float3(0.0);
	float3 world = compute_froxel_world_position(cell, offset, depth);
	uint c = get_radiance_probe_clipmap(world, 0.01);
	if (c < RC_NUM_CLIPMAPS)
		mark_position_used_in_indirection(world, min(c + tv.rc_clipmap_bias, RC_NUM_CLIPMAPS - 1));
}
