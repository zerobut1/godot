import lumen_world_cache;

[[vk::binding(0)]] ConstantBuffer<WorldCacheParams> params;
[[vk::binding(1)]] StructuredBuffer<uint4> history;
[[vk::binding(2)]] RWStructuredBuffer<uint> keys;
[[vk::binding(3)]] RWStructuredBuffer<uint4> sums;
[[vk::binding(4)]] RWStructuredBuffer<uint> indirect_sums;
[[vk::binding(5)]] RWStructuredBuffer<uint4> resolved;

// History is immutable until the next frame. Neither reprojected reads nor
// path continuations can observe partial resolves or concurrent evictions.
[shader("compute")]
[numthreads(64, 1, 1)]
void LumenWorldCacheUpdateCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint index = (group.y * params.groups_x + group.x) * 64u + lane;
	if (index >= params.entry_count)
		return;
	uint key = keys[index];
	if (key == 0)
	{
		resolved[index] = 0;
		return;
	}
	uint4 entry = history[index];
	uint4 sum = sums[index];
	if (sum.w == 0)
	{
		uint age = (entry.y & 255u) + 1u;
		if (age >= params.max_frames_unused)
		{
			keys[index] = 0;
			entry = 0;
		}
		else
			entry.y += 1u;
		resolved[index] = entry;
		return;
	}

	if (any(params.previous_camera_offset != 0.0))
	{
		uint old_key = previous_world_key(params, key);
		if (old_key != key)
		{
			bool collision;
			uint slot = find_world_slot(history, params, old_key, collision);
			if (slot != 0xffffffffu)
				entry = history[slot];
		}
	}
	uint frames = min((entry.y >> 8) + 1u, params.max_frames_accumulated);
	float scale = rcp(float(min(sum.w, params.sample_limit)) * WORLD_CACHE_SCALE * params.exposure);
	float3 lighting = float3(sum.xyz) * scale;
	uint base = index * 3u;
	float3 incoming = float3(indirect_sums[base], indirect_sums[base + 1u], indirect_sums[base + 2u]) * scale;
	if (frames > 1u)
	{
		lighting = lerp(unpack_world_light(entry.z), lighting, rcp(float(frames)));
		incoming = lerp(unpack_world_light(entry.w), incoming, rcp(float(frames)));
	}
	resolved[index] = uint4(key, frames << 8, pack_world_light(lighting), pack_world_light(incoming));
	sums[index] = 0;
	indirect_sums[base] = 0;
	indirect_sums[base + 1u] = 0;
	indirect_sums[base + 2u] = 0;
}
