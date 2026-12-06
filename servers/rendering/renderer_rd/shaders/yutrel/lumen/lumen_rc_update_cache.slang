import lumen_radiance_cache_common;
[[vk::binding(0)]] ConstantBuffer<LumenRadianceCacheUniforms> rc;
[[vk::binding(1)]] Texture3D<uint> last_indirection;
[[vk::binding(2)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> curr_indirection;
[[vk::binding(3)]] StructuredBuffer<uint> probe_allocator;
[[vk::binding(4)]] RWStructuredBuffer<int> free_list_allocator;
[[vk::binding(5)]] RWStructuredBuffer<uint> free_list;
[[vk::binding(6)]] RWStructuredBuffer<uint> last_used;

[shader("compute")]
[numthreads(4, 4, 4)]
void UpdateCacheForUsedProbesCS(uint3 id : SV_DispatchThreadID)
{
	ProbeIndirection probe = decode_probe_indirection_allocated(last_indirection.Load(int4(id, 0)));
	if (probe.probe_index == INVALID_PROBE_INDEX)
		return;
	uint clipmap = id.x / RC_CLIPMAP_GRID_RES;
	float4 last_level = rc.last_frame_clipmap_corner_and_cell_size[clipmap];
	float3 position = last_level.xyz + (uint3(id.x % RC_CLIPMAP_GRID_RES, id.yz) + 0.5) * last_level.w;
	int3 coord = int3(floor(probe_coord_float(rc, position, clipmap)));
	if (in_clipmap(coord))
	{
		uint3 target = indirection_coord(coord, clipmap);
		bool used = curr_indirection[target] == USED_PROBE_INDEX;
		int released;
		InterlockedAdd(free_list_allocator[0], 0, released);
		int free_probes = int(MAX_NUM_PROBES) - int(min(probe_allocator[0], MAX_NUM_PROBES)) + max(released, 0);
		uint num_frames_to_keep_heuristic = free_probes < int(rc.num_probes_to_trace_budget) ? min(2u, rc.num_frames_to_keep) : rc.num_frames_to_keep;
		if (used || rc.frame_number - last_used[probe.probe_index] < num_frames_to_keep_heuristic)
		{
			if (used)
				last_used[probe.probe_index] = rc.frame_number;
			curr_indirection[target] = encode_probe_indirection(probe);
			return;
		}
	}
	int slot;
	InterlockedAdd(free_list_allocator[0], 1, slot);
	if (slot >= 0 && slot < int(MAX_NUM_PROBES))
		free_list[slot] = probe.probe_index;
}
