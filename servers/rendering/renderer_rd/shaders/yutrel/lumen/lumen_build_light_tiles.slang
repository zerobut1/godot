import lumen_common;
import lumen_lighting_common;
import lumen_surface_cache;

[[vk::binding(0)]] StructuredBuffer<uint> tile_count;
[[vk::binding(1)]] StructuredBuffer<uint> card_tiles;
[[vk::binding(2)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(3)]] StructuredBuffer<LumenCardData> cards;
[[vk::binding(4)]] StructuredBuffer<uint> depth_ranges;
[[vk::binding(5)]] StructuredBuffer<float4> influence_spheres;
[[vk::binding(6)]] StructuredBuffer<LumenPackedLight> lights;
[[vk::binding(7)]] RWStructuredBuffer<uint> light_tile_allocator;
[[vk::binding(8)]] RWStructuredBuffer<uint2> light_tiles;
[[vk::binding(9)]] RWStructuredBuffer<uint> counts_per_slot;
[[vk::binding(10)]] RWStructuredBuffer<uint> per_card_allocator;
[[vk::binding(11)]] RWStructuredBuffer<uint> offset_num_per_tile;
struct Params { uint num_lights; };
[[vk::push_constant]] ConstantBuffer<Params> params;

bool sphere_intersect_cone(float3 center, float radius, LumenPackedLight spot)
{
	float3 axis = spot.light.direction;
	float cosine = spot.light.spot_cos_outer, sine = max(spot.spot_sin_outer, 1e-4);
	float3 d = center - (spot.light.position - (radius / sine) * axis);
	float e = dot(axis, d);
	if (e > 0 && e * e >= dot(d, d) * cosine * cosine)
	{
		d = center - spot.light.position;
		e = -dot(axis, d);
		if (e > 0 && e * e >= dot(d, d) * sine * sine)
			return dot(d, d) <= radius * radius;
		return true;
	}
	return false;
}

interface IGroupMaxPolicy
{
	static uint wave_size();
	static uint wave_max(uint value);
}

struct WaveGroupMax : IGroupMaxPolicy
{
	static uint wave_size() { return WaveGetLaneCount(); }
	static uint wave_max(uint value) { return WaveActiveMax(value); }
};

struct SharedGroupMax : IGroupMaxPolicy
{
	static uint wave_size() { return 1; }
	static uint wave_max(uint value) { return value; }
};

groupshared uint shared_scratch[64];
uint get_group_max<P : IGroupMaxPolicy>(uint lane, uint value)
{
	uint wave_size = P::wave_size();
	value = P::wave_max(value);
	if (wave_size < 64)
	{
		// Every wave must finish reading the previous iteration before reuse.
		GroupMemoryBarrierWithGroupSync();
		if (lane % wave_size == 0)
			shared_scratch[lane / wave_size] = value;
		for (uint stride = 32 / wave_size; stride > 0; stride >>= 1)
		{
			GroupMemoryBarrierWithGroupSync();
			if (lane < stride)
				shared_scratch[lane] = max(shared_scratch[lane], shared_scratch[lane + stride]);
		}
		GroupMemoryBarrierWithGroupSync();
		value = shared_scratch[0];
	}
	return value;
}

uint pack_light_sample(float weight, uint light_index, uint type, bool has_mask)
{
	return ((asuint(weight) << 1) & 0xfffe0000u) | (has_mask ? 0x10000u : 0u) | (type << 14) | (light_index & 0x3fffu);
}

groupshared uint2 merged[8];
groupshared uint light_offset;

void build_light_tiles<P : IGroupMaxPolicy>(uint3 group, uint lane)
{
	uint tile_index_in_list = linear_group(group);
	if (tile_index_in_list >= tile_count[0])
		return;
	uint tile = card_tiles[tile_index_in_list];
	LumenCardPageData page = pages[tile & 0xffffff];
	LumenCardData card = cards[page.card_index];
	float2 uv_min = tile_coord(tile) * 8.0 / page.size_in_texels;
	float2 uv_max = (tile_coord(tile) + 1) * 8.0 / page.size_in_texels;
	float2 flipped_y = 1.0 - float2(uv_max.y, uv_min.y);
	uv_min.y = flipped_y.x;
	uv_max.y = flipped_y.y;
	uint packed_depth = depth_ranges[tile_index_in_list];
	float3 center, extent;
	card_local_bounds(page, card, uv_min, uv_max, float2(f16tof32(packed_depth & 65535), f16tof32(packed_depth >> 16)), center, extent);
	float3 world_center = card.world_origin + card_to_world_vector(card, center);
	uint2 samples[8]; // UE sort key and full snapshot index.
	[unroll] for (uint j = 0; j < 8; ++j)
		samples[j] = 0;
	for (uint i = lane; i < params.num_lights; i += 64)
	{
		float4 sphere = influence_spheres[i];
		float3 d = max(abs(world_to_card(card, sphere.xyz) - center) - extent, 0);
		if (dot(d, d) >= sphere.w * sphere.w)
			continue;
		LumenPackedLight light = lights[i];
		if ((light.light.flags & IS_RECT) != 0 && dot(world_center - light.light.position, light.light.direction) + length(extent) <= 0)
			continue;
		if (light.light_type == 2)
		{
			float radius = length(extent);
			float axial = dot(world_center - light.light.position, light.light.direction);
			if (!sphere_intersect_cone(world_center, radius, light) || axial + radius <= 0 || axial - radius >= light.light.range)
				continue;
		}
		float3 L;
		float NoL;
		float weight = dot(abs(light.light.radiance), float3(0.2126390059, 0.7151686788, 0.0721923154)) * light_attenuation(light, world_center, 0, L, NoL);
		uint type = (light.flags & LIGHT_STANDALONE) != 0 ? 0 : light.light_type;
		uint2 candidate = uint2(pack_light_sample(weight, i, type, (light.flags & LIGHT_HAS_MASK) != 0), i);
		for (uint j = 0; j < 8; ++j)
		{
			if (candidate.x > samples[j].x)
			{
				uint2 displaced = samples[j];
				samples[j] = candidate;
				candidate = displaced;
				if (candidate.x == 0)
					break;
			}
		}
	}

	uint count = 0, cursor = 0;
	for (; count < 8; ++count)
	{
		uint2 candidate = samples[cursor]; // At most seven earlier selections in this lane.
		uint winner = get_group_max<P>(lane, candidate.x);
		if (winner == 0)
			break;
		if (candidate.x == winner)
		{
			// The low six key bits identify a unique lane even for large light snapshots.
			merged[count] = candidate;
			++cursor;
		}
	}
	if (lane == 0)
	{
		uint offset_num = 0;
		if (count > 0)
		{
			InterlockedAdd(light_tile_allocator[0], count, light_offset);
			uint per_card_offset;
			InterlockedAdd(per_card_allocator[0], count, per_card_offset);
			offset_num = (count << 24) | per_card_offset;
		}
		offset_num_per_tile[tile_index_in_list] = offset_num;
	}
	GroupMemoryBarrierWithGroupSync();
	if (lane < count)
	{
		uint2 sample = merged[lane];
		uint type = (sample.x >> 14) & 3;
		uint mask = (sample.x >> 16) & 1;
		light_tiles[light_offset + lane] = uint2(sample.y | (mask << 31), tile_index_in_list | (lane << 24) | (type << 30));
		uint slot = type == 0 ? 3 + sample.y : type - 1;
		InterlockedAdd(counts_per_slot[slot], 1);
	}
}

[shader("compute")]
[numthreads(64, 1, 1)]
void BuildLightTilesCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	build_light_tiles<WaveGroupMax>(group, lane);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void BuildLightTilesSharedCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	build_light_tiles<SharedGroupMax>(group, lane);
}
