#define LUMEN_RC_UNIFORM_BINDING 30
#define LUMEN_RC_MARK_BINDING 31
#include "lumen_radiance_cache_common.slang"
#include "lumen_screen_probe_common.slang"

[shader("compute")]
[numthreads(8, 8, 1)]
void MarkRadianceProbesUsedByScreenProbesCS(uint3 tid : SV_DispatchThreadID)
{
	if (all(tid == 0))
		mark_position_used_in_indirection(rc.camera_position, get_radiance_probe_clipmap(rc.camera_position, 0.5));
	if (active_probe(tid.xy) && get_screen_probe_depth(tid.xy, probe_depth) > 0)
	{
		float3 world = probe_position.Load(int3(tid.xy, 0)).xyz;
		mark_position_used_in_indirection(world, get_radiance_probe_clipmap(world, 0));
	}
}
