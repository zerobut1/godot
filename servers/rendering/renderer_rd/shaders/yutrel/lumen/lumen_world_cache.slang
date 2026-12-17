import brdf;
import common;

// One block of 32 lights in snapshot order, shared by cache paths and reflection hits.
public struct LumenLightGrid
{
	float3 lower;
	float max_radius;
	float3 scale;
	float pad;
	uint masks[3][32];
};

public uint light_grid_mask(StructuredBuffer<LumenLightGrid> grids, uint base, float3 world)
{
	uint grid = base >> 5u;
	float3 scale = grids[grid].scale;
	float3 coord = (world - grids[grid].lower) * scale;
	// Light centers span [0, 32]. Allow the widest light plus one guard
	// slab before clamping, so distant blocks need no mask fetches.
	if (any(abs(coord - 16.0) > 17.0 + grids[grid].max_radius * scale))
		return 0u;
	uint3 slab = uint3(clamp(coord, 0.0, 31.0));
	return grids[grid].masks[0][slab.x] & grids[grid].masks[1][slab.y] & grids[grid].masks[2][slab.z];
}

// World positions in Yutrel are metres. The clipmap exponent is in centimetres
// so the finest shell starts at 2.56 m, as in UE's World Cache.
public struct WorldCacheParams
{
	public float3 camera;
	public float cell_size;
	public uint3 snapped_cell;
	public uint index_shift;
	public float3 camera_in_cell;
	public uint frame_index;
	public float3 previous_camera_offset;
	public uint filter_lookup;
	public float exposure;
	public float max_ray_intensity;
	public float diffuse_color_boost;
	public uint sample_limit;
	public uint max_frames_accumulated;
	public uint max_frames_unused;
	public uint entry_count;
	public uint groups_x;
	public uint3 prev_snapped_cell;
	public uint pad;
};

static const uint MIN_LEVEL = 8;
static const uint PROBES = 4;
static const float POSITION_BIAS = 0.0001;
public static const float WORLD_CACHE_SCALE = 1000.0;

uint clipmap(float3 relative)
{
	return uint(clamp(0.5 * log2(max(dot(relative, relative) * 10000.0, 1.0)), float(MIN_LEVEL), 31.0));
}

uint face_index(float3 normal)
{
	float3 a = abs(normal);
	if (a.x >= max(a.y, a.z))
		return normal.x > 0 ? 0u : 1u;
	if (a.y >= a.z)
		return normal.y > 0 ? 2u : 3u;
	return normal.z > 0 ? 4u : 5u;
}

uint make_key(WorldCacheParams p, float3 relative, uint level, uint face)
{
	// Snapping on the CPU retains the low bits of the cell address away
	// from the origin. Unsigned subtraction/shift also wraps negative cells.
	int3 offset = int3(floor((relative + p.camera_in_cell) / p.cell_size));
	uint3 cell = ((p.snapped_cell + uint3(offset)) >> (level - MIN_LEVEL)) & 255u;
	return cell.x | (cell.y << 8) | (cell.z << 16) | (level << 24) | (face << 29);
}

uint world_key(WorldCacheParams p, float3 world, float3 normal)
{
	float3 relative = (world - p.camera) + POSITION_BIAS;
	return make_key(p, relative, clipmap(relative), face_index(normal));
}

// Reconstruct the full (32 - shift)-bit cell coordinate of an 8-bit wrapped key
// around a reference snapped finest-level camera cell (within [-128, +127] cells).
public uint3 unpack_world_cell(uint3 ref_snapped_cell, uint key)
{
	uint shift = ((key >> 24) & 31u) - MIN_LEVEL;
	uint3 base = ref_snapped_cell >> shift;
	uint3 coord = uint3(key, key >> 8, key >> 16) & 255u;
	int3 rel = int3((coord - base + 128u) & 255u) - 128;
	return (base + uint3(rel)) & (0xffffffffu >> shift);
}

public bool world_key_matches_history(WorldCacheParams p, uint key)
{
	return all(unpack_world_cell(p.prev_snapped_cell, key) == unpack_world_cell(p.snapped_cell, key));
}

public float3 world_key_center(WorldCacheParams p, uint key)
{
	uint level = (key >> 24) & 31u;
	uint shift = level - MIN_LEVEL;
	uint3 coord = uint3(key, key >> 8, key >> 16) & 255u;
	uint3 delta = (coord - (p.snapped_cell >> shift) + 128u) & 255u;
	int3 fine = ((int3(delta) - 128) * int(1u << shift)) - int3(p.snapped_cell & ((1u << shift) - 1u));
	return (float3(fine) + 0.5 * float(1u << shift)) * p.cell_size - p.camera_in_cell;
}

// Reconstruct a previous-frame history key's cell center in current camera-relative space.
public float3 history_key_center_in_current(WorldCacheParams p, uint key)
{
	uint level = (key >> 24) & 31u;
	uint shift = level - MIN_LEVEL;
	uint3 coord = uint3(key, key >> 8, key >> 16) & 255u;
	uint3 delta = (coord - (p.prev_snapped_cell >> shift) + 128u) & 255u;
	int3 fine = ((int3(delta) - 128) * int(1u << shift)) - int3(p.prev_snapped_cell & ((1u << shift) - 1u));
	// (prev_snapped_cell * cell_size) - camera = previous_camera_offset - prev_camera_in_cell;
	// combine via integer fine difference when within range, or direct offset from prev_snapped_cell.
	int3 snap_step = int3(p.prev_snapped_cell - p.snapped_cell);
	return (float3(fine + snap_step) + 0.5 * float(1u << shift)) * p.cell_size - p.camera_in_cell;
}

public bool history_key_within_shell(WorldCacheParams p, uint key)
{
	uint level = (key >> 24) & 31u;
	if (level >= 31u)
		return true;
	float3 centre = history_key_center_in_current(p, key);
	float level_cell_size = p.cell_size * float(1u << (level - MIN_LEVEL));
	float max_radius = 0.01 * exp2(float(level + 1u)) + 1.75 * level_cell_size;
	return dot(centre, centre) <= max_radius * max_radius;
}

// Reproject the cell centre when the camera crosses a shell boundary. The
// density cap keeps all three signed offsets within half the 256-cell period.
public uint previous_world_key(WorldCacheParams p, uint key, out uint3 expected_prev_cell)
{
	uint level = (key >> 24) & 31u;
	float3 centre = world_key_center(p, key);
	uint previous_level = clipmap(centre - p.previous_camera_offset);
	int3 offset = int3(floor((centre + p.camera_in_cell) / p.cell_size));
	uint prev_shift = previous_level - MIN_LEVEL;
	expected_prev_cell = ((p.snapped_cell + uint3(offset)) >> prev_shift) & (0xffffffffu >> prev_shift);
	return previous_level == level ? key : make_key(p, centre, previous_level, key >> 29);
}

// XXH32 for one 32-bit word.
uint first_slot(uint key, uint shift)
{
	uint h = 374761393u + 4u + key * 3266489917u;
	h = ((h << 17) | (h >> 15)) * 668265263u;
	h = (h ^ (h >> 15)) * 2246822519u;
	h = (h ^ (h >> 13)) * 3266489917u;
	return (h ^ (h >> 16)) >> shift;
}

// Each immutable history record holds a key, age/frame count and two RGB9E5
// values. Store scene-linear light so exposure changes need no history rescale.
public uint pack_world_light(float3 value)
{
	value = clamp(sanitize_finite(value), 0.0, 65408.0);
	float peak = max(value.x, max(value.y, value.z));
	uint exponent = uint(clamp(floor(log2(max(peak, exp2(-16.0)))) + 16.0, 0.0, 31.0));
	float scale = exp2(24.0 - float(exponent));
	if (peak * scale >= 511.5 && exponent < 31u)
	{
		exponent++;
		scale *= 0.5;
	}
	uint3 m = uint3(value * scale + 0.5);
	return m.x | (m.y << 9) | (m.z << 18) | (exponent << 27);
}

public float3 unpack_world_light(uint word)
{
	return float3(uint3(word, word >> 9, word >> 18) & 511u) * exp2(float(word >> 27) - 24.0);
}

public struct LumenWorldCacheSample
{
	public bool valid;
	public bool collision;
	public float3 lighting;
	public float3 indirect;
};

public uint find_world_slot_expected(StructuredBuffer<uint4> history, WorldCacheParams p, uint key, uint3 expected_cell, out bool collision)
{
	uint start = first_slot(key, p.index_shift);
	collision = true;
	// Eviction leaves holes. A vacant slot rules out a collision but does
	// not end the search for an existing key later in this probe window.
	for (uint step = 0; step < PROBES; ++step)
	{
		uint slot = (start + step) & (p.entry_count - 1u);
		uint found = history[slot].x;
		if (found == key)
		{
			collision = false;
			if (all(unpack_world_cell(p.prev_snapped_cell, found) == expected_cell))
				return slot;
		}
		if (found == 0)
			collision = false;
	}
	return 0xffffffffu;
}

public uint find_world_slot(StructuredBuffer<uint4> history, WorldCacheParams p, uint key, out bool collision)
{
	return find_world_slot_expected(history, p, key, unpack_world_cell(p.snapped_cell, key), collision);
}

// A ray hit has no screen-space neighbours. Use the same tangent-plane
// footprint for texture gradients and filtered lookups at this clipmap level.
public void world_cache_footprint(WorldCacheParams p, float3 world, float3 normal, out float3 dx, out float3 dy)
{
	float3 axis = abs(normal.z) < 0.999 ? float3(0, 0, 1) : float3(0, 1, 0);
	float size = p.cell_size * float(1u << (clipmap(world - p.camera + POSITION_BIAS) - MIN_LEVEL));
	dx = normalize(cross(axis, normal)) * size;
	dy = cross(normal, dx);
}

public struct LumenWorldCacheRead
{
	public ConstantBuffer<WorldCacheParams> params;
	public StructuredBuffer<uint4> history;

	public LumenWorldCacheSample sample_cell(float3 world, float3 normal)
	{
		LumenWorldCacheSample result = (LumenWorldCacheSample)0;
		uint index = find_world_slot(history, params, world_key(params, world, normal), result.collision);
		if (index != 0xffffffffu)
		{
			uint4 entry = history[index];
			result.valid = true;
			result.lighting = unpack_world_light(entry.z);
			result.indirect = unpack_world_light(entry.w) * PI;
		}
		return result;
	}

	public float3 sample_lighting(float3 world, float3 normal, float2 random)
	{
		if (params.filter_lookup != 0)
		{
			float3 dx, dy;
			world_cache_footprint(params, world, normal, dx, dy);
			float3 offset = (random.x - 0.5) * dx + (random.y - 0.5) * dy;
			LumenWorldCacheSample jittered = sample_cell(world + offset, normal);
			if (jittered.valid)
				return jittered.lighting;
		}
		return sample_cell(world, normal).lighting;
	}
};

// Optional work list between path tracing and the per-material compute passes.
// One reservoir winner per vertex, independent of the number of suns.
public struct WorldCacheLightQueue
{
	public uint count;
	public uint light_mask;
	public uint group_offset;
	public uint groups_x;
};

public struct WorldCacheLightSample
{
	public float3 world;
	public uint slot;
	public float3 sunlight;
	public uint light_index;
	public float3 emissive;
	public uint packed_normal;
};

uint3 world_fixed_point(WorldCacheParams params, float3 radiance)
{
	float3 value = max(sanitize_finite(radiance * params.exposure), 0.0);
	float peak = max(value.x, max(value.y, value.z));
	value *= params.max_ray_intensity / max(params.max_ray_intensity, peak);
	return uint3(value * WORLD_CACHE_SCALE + 0.5);
}

public void accumulate_world_lighting(WorldCacheParams params, RWStructuredBuffer<uint4> sums, uint slot, float3 lighting)
{
	uint3 v = world_fixed_point(params, lighting);
	if (v.x != 0) InterlockedAdd(sums[slot].x, v.x);
	if (v.y != 0) InterlockedAdd(sums[slot].y, v.y);
	if (v.z != 0) InterlockedAdd(sums[slot].z, v.z);
}

public struct LumenWorldCacheWrite
{
	public ConstantBuffer<WorldCacheParams> params;
	public StructuredBuffer<uint4> history;
	public RWStructuredBuffer<uint> keys;
	public RWStructuredBuffer<uint4> sums;
	public RWStructuredBuffer<uint> indirect_sums;

	public float3 sample_lighting(float3 world, float3 normal)
	{
		bool collision;
		uint slot = find_world_slot(history, params, world_key(params, world, normal), collision);
		if (slot == 0xffffffffu)
			return 0;
		return unpack_world_light(history[slot].z);
	}

	public uint insert(float3 world, float3 normal)
	{
		uint key = world_key(params, world, normal);
		bool collision;
		uint slot = find_world_slot(history, params, key, collision);
		if (slot == 0xffffffffu && !collision)
		{
			uint start = first_slot(key, params.index_shift);
			for (uint step = 0; step < PROBES; ++step)
			{
				uint index = (start + step) & (params.entry_count - 1u);
				uint old;
				InterlockedCompareExchange(keys[index], 0u, key, old);
				if (old == 0u || old == key)
				{
					slot = index;
					break;
				}
			}
		}
		if (slot != 0xffffffffu)
		{
			// A reservation covers a direct and a continuation sample. Bound
			// both sums even when every ray hits a single low-density cell.
			uint previous;
			InterlockedAdd(sums[slot].w, 1u, previous);
			if (previous >= params.sample_limit)
				return 0xffffffffu;
		}
		return slot;
	}

	public void accumulate(uint slot, float3 lighting)
	{
		accumulate_world_lighting(params, sums, slot, lighting);
	}

	public void accumulate_indirect(uint slot, float3 albedo, float3 incoming)
	{
		accumulate(slot, albedo * incoming);
		// Reflection hit lighting re-evaluates the BRDF and direct light.
		// Keep incident diffuse separately to avoid counting either twice.
		uint3 v = world_fixed_point(params, incoming);
		if (v.x != 0) InterlockedAdd(indirect_sums[3u * slot], v.x);
		if (v.y != 0) InterlockedAdd(indirect_sums[3u * slot + 1u], v.y);
		if (v.z != 0) InterlockedAdd(indirect_sums[3u * slot + 2u], v.z);
	}
};
