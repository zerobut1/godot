import lumen_tv_common;
import lumen_radiance_cache_common;

[[vk::binding(4)]] RWStructuredBuffer<uint> visible_count;
[[vk::binding(5)]] RWStructuredBuffer<uint4> visible_froxels;
[[vk::binding(6)]] Texture2D<float> scene_depth;
[[vk::binding(30)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(31)]] Texture3D<uint> indirection;
struct TraceParams { uint rc_enabled; };
[[vk::push_constant]] ConstantBuffer<TraceParams> trace_params;

groupshared uint shared_count;
groupshared uint shared_base;

[shader("compute")]
[numthreads(4, 4, 4)]
void BuildVisibleTranslucencyFroxelsCS(uint3 cell : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
	if (lane == 0)
		shared_count = 0;
	GroupMemoryBarrierWithGroupSync();

	bool visible = all(cell < tv.grid_size) && is_froxel_visible(cell);
	uint local_idx = 0;
	if (visible)
		InterlockedAdd(shared_count, 1u, local_idx);
	GroupMemoryBarrierWithGroupSync();

	if (lane == 0 && shared_count > 0)
		InterlockedAdd(visible_count[0], shared_count, shared_base);
	GroupMemoryBarrierWithGroupSync();

	if (visible)
	{
		// Do the depth-constrained setup once during compaction. Preserve full
		// precision world coordinates and share the clipmap across all directions.
		float3 offset = tv.frame_jitter_offset;
		apply_depth_constraints_to_offset(cell, offset, scene_depth);
		float depth;
		float3 world = compute_froxel_world_position(cell, offset, depth);
		uint clipmap = RC_NUM_CLIPMAPS;
		if (trace_params.rc_enabled != 0)
		{
			uint finest = get_radiance_probe_clipmap(rc, world, 0.5);
			if (finest < RC_NUM_CLIPMAPS)
			{
				uint c = min(finest + tv.rc_clipmap_bias, RC_NUM_CLIPMAPS - 1u);
				if (radiance_cache_corners_valid(rc, indirection, world, c))
					clipmap = c;
			}
		}
		// The TV grid has at most 40 depth slices, leaving the high bits for coverage.
		uint packed = (clipmap << 28) | (cell.z << 20) | (cell.y << 10) | cell.x;
		visible_froxels[shared_base + local_idx] = uint4(asuint(world), packed);
	}
}
