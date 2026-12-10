import lumen_radiance_cache_common;
import lumen_screen_probe_common;

[[vk::binding(30)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(31)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> mark_indirection;

[shader("compute")]
[numthreads(8, 8, 1)]
void MarkRadianceProbesUsedByScreenProbesCS(uint3 tid : SV_DispatchThreadID)
{
	if (all(tid == 0))
		mark_position_used_in_indirection(rc, mark_indirection, rc.camera_position, get_radiance_probe_clipmap(rc, rc.camera_position, 0.5));
	if (active_probe(tid.xy) && get_screen_probe_depth(tid.xy, probe_depth) > 0)
	{
		float3 world = probe_position.Load(int3(tid.xy, 0)).xyz;
		mark_position_used_in_indirection(rc, mark_indirection, world, get_radiance_probe_clipmap(rc, world, 0));
	}
}
