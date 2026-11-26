#include "lumen_radiance_cache_common.slang"
[[vk::binding(1)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> indirection;

[shader("compute")]
[numthreads(4, 4, 4)]
void ClearProbeIndirectionCS(uint3 id : SV_DispatchThreadID)
{
	indirection[id] = INVALID_PROBE_INDEX;
}
