import lumen_tv_common;
import lumen_radiance_cache_common;

[[vk::binding(30)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(31)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> mark_indirection;

[shader("compute")]
[numthreads(4, 4, 4)]
void MarkTranslucencyVolumeRadianceProbesCS(uint3 cell : SV_DispatchThreadID)
{
	if (any(cell >= tv.grid_size) || !is_froxel_visible(cell))
		return;
	float depth;
	float3 offset = tv.rc_clipmap_bias == 0 ? tv.frame_jitter_offset : float3(0.0);
	float3 world = compute_froxel_world_position(cell, offset, depth);
	uint c = get_radiance_probe_clipmap(rc, world, 0.01);
	if (c < RC_NUM_CLIPMAPS)
		mark_position_used_in_indirection(rc, mark_indirection, world, min(c + tv.rc_clipmap_bias, RC_NUM_CLIPMAPS - 1));
}
