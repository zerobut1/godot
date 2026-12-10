import lumen_tv_common;
import lumen_radiance_cache_common;

[[vk::binding(30)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(31)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> mark_indirection;

groupshared uint shared_mark_keys[64];

[shader("compute")]
[numthreads(4, 4, 4)]
void MarkTranslucencyVolumeRadianceProbesCS(uint3 cell : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
	uint key = 0xFFFFFFFFu;
	int3 corner = int3(0);
	uint target_clipmap = RC_NUM_CLIPMAPS;
	if (all(cell < tv.grid_size) && is_froxel_visible(cell))
	{
		float depth;
		float3 offset = tv.rc_clipmap_bias == 0 ? tv.frame_jitter_offset : float3(0.0);
		float3 world = compute_froxel_world_position(cell, offset, depth);
		uint c = get_radiance_probe_clipmap(rc, world, 0.01);
		if (c < RC_NUM_CLIPMAPS)
		{
			target_clipmap = min(c + tv.rc_clipmap_bias, RC_NUM_CLIPMAPS - 1);
			corner = int3(floor(probe_coord_float(rc, world - rc.camera_position, target_clipmap) - 0.5));
			if (all(corner >= -1) && all(corner < int(RC_CLIPMAP_GRID_RES)))
			{
				uint3 shifted = uint3(corner + 1);
				key = (target_clipmap << 24) | (shifted.z << 16) | (shifted.y << 8) | shifted.x;
			}
		}
	}
	shared_mark_keys[lane] = key;
	GroupMemoryBarrierWithGroupSync();
	if (key != 0xFFFFFFFFu && (lane == 0 || (key != shared_mark_keys[0] && key != shared_mark_keys[lane - 1])))
		mark_corner_used_in_indirection(mark_indirection, corner, target_clipmap);
}
