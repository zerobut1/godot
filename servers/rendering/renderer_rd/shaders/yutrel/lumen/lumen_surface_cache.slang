import common;
import lumen_common;

public float3 get_card_local_position(float3 extent, float2 card_uv, float depth)
{
	return extent * float3(2.0 * card_uv.x - 1.0, 1.0 - 2.0 * card_uv.y, 1.0 - 2.0 * depth);
}

public float3 card_to_world_vector(LumenCardData card, float3 v)
{
	return v.x * card.world_to_card_x.xyz + v.y * card.world_to_card_y.xyz + v.z * card.world_to_card_z.xyz;
}

public float3 get_card_world_position(LumenCardData card, float2 card_uv, float depth)
{
	return card.world_origin + card_to_world_vector(card, get_card_local_position(card.world_extent, card_uv, depth));
}

public float2 sample_position_to_card_uv(LumenCardData card, float2 local_xy)
{
	return saturate(0.5 + float2(0.5, -0.5) * local_xy / card.world_extent.xy);
}

public float encode_surface_cache_depth(float depth, bool valid)
{
	// Reserve the final R16_UNORM code for uncovered texels, including at the far plane.
	return valid ? clamp(depth, 0.0, (65535.0 - 1.5) / 65535.0) : 1.0;
}

public bool is_surface_cache_depth_valid(float depth)
{
	return depth < 1.0;
}

public float3 decode_surface_cache_card_space_normal(float2 encoded)
{
	float2 xy = 2.0 * encoded - 1.0;
	return float3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0001)));
}

public float3 decode_surface_cache_normal(LumenCardData card, float2 encoded)
{
	return normalize(card_to_world_vector(card, decode_surface_cache_card_space_normal(encoded)));
}

public float3 apply_diffuse_color_boost(float3 albedo, float diffuse_color_boost)
{
	if (diffuse_color_boost < 1.0)
	{
		float lum = dot(albedo, float3(0.2126390059, 0.7151686788, 0.0721923154));
		albedo = min(saturate(albedo * (pow(lum, diffuse_color_boost) / max(lum, 1e-8))), 0.99);
	}
	return albedo;
}

public float3 decode_surface_cache_albedo(float3 encoded, float diffuse_color_boost)
{
	return apply_diffuse_color_boost(encoded * encoded, diffuse_color_boost);
}

public struct LumenCardSample
{
	public uint card_index, page_index;
	public float2 card_uv, atlas_uv;
	public float4 texel_bilinear_weights;
	public bool valid;
};

public LumenCardSample compute_surface_cache_sample(LumenCardData card, uint card_index, float2 local_xy,
		StructuredBuffer<uint2> page_table, float2 phys_atlas_size, float2 inv_phys_atlas_size, bool hi_res)
{
	LumenCardSample result = {};
	result.card_index = card_index;
	result.card_uv = min(sample_position_to_card_uv(card, local_xy), 0.999999);
	uint2 pages = hi_res ? card.hi_res_size_in_pages : card.size_in_pages;
	if (any(pages == 0))
		return result;
	uint2 page = uint2(result.card_uv * pages);
	uint offset = hi_res ? card.hi_res_page_table_offset : card.page_table_offset;
	uint2 entry = page_table[offset + page.x + page.y * pages.x];
	uint2 bias = (uint2(entry.x, entry.x >> 12) & 0xfffu) * MIN_CARD_RESOLUTION;
	uint2 levels = uint2(entry.x >> 24, entry.x >> 28) & 15u;
	if (any(levels == 0))
		return result;

	// The flattened entry can reference a coarser mip than the requested one.
	pages = (1u << max(levels, uint2(SUB_ALLOCATION_RES_LEVEL))) >> SUB_ALLOCATION_RES_LEVEL;
	page = uint2(result.card_uv * pages);
	float2 scale = min(1u << levels, PHYSICAL_PAGE_SIZE);
	float2 lo = select(page == 0, 0.0, 0.5);
	float2 hi = select(page + 1 == pages, 0.0, 0.5);
	const float subtexel = 1.0 / 512.0;
	float2 coord = frac(result.card_uv * pages) * (scale - lo - hi) + lo;
	coord = clamp(coord, 0.5, scale - 0.5 - subtexel);
	result.atlas_uv = (coord + bias) * inv_phys_atlas_size;
	float2 f = frac(result.atlas_uv * phys_atlas_size + 0.5 + subtexel);
	// Vulkan gather order is lower-left, lower-right, upper-right, upper-left.
	result.texel_bilinear_weights = float4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
	result.page_index = entry.y;
	result.valid = true;
	return result;
}

public struct LumenSurfaceLookup
{
	public ConstantBuffer<LumenSceneUniforms> scene;
	public StructuredBuffer<LumenMeshCardsData> meshes;
	public StructuredBuffer<LumenCardData> cards;
	public StructuredBuffer<LumenCardPageData> pages;
	public StructuredBuffer<uint2> page_table;
	public StructuredBuffer<uint> instance_mapping;
	public Texture2D<float> depth;
	public SamplerState point_sampler;
	public Texture2D<float3> lighting;

	public LumenSurfaceCacheHit sample_lighting(uint instance_id, float3 world_pos, float3 world_normal, float bias = 0.10, bool hi_res = false)
	{
		LumenSurfaceCacheHit result = {};
		if (instance_id >= scene.num_scene_instances)
			return result;
		uint mesh_index = instance_mapping[instance_id];
		if (mesh_index >= scene.num_mesh_cards)
			return result;
		LumenMeshCardsData mesh = meshes[mesh_index];
		result.valid_mesh = mesh.card_count > 0;
		if (!result.valid_mesh)
			return result;
		if ((mesh.flags & 1u) != 0)
			bias += 0.50;
		float3 mesh_pos, axis_weights;
		uint mask = mesh_card_mask(mesh, world_pos, world_normal, mesh_pos, axis_weights);
		LumenCardLookupResources lookup = { scene, cards, pages, page_table, depth, point_sampler };
		LumenCardData card;
		LumenCardSample sample;
		float4 w;
		float weight;
		float best = 0;
		while (next_card_sample(lookup, mesh, world_pos, mesh_pos, axis_weights, bias, hi_res, mask, card, sample, w, weight))
		{
			result.final_lighting += weight * gather_lighting(lighting, point_sampler, sample.atlas_uv, w);
			result.weight_sum += weight;
			if (weight > best)
			{
				best = weight;
				result.winning_card = sample;
			}
		}
		if (result.weight_sum > 0)
		{
			result.final_lighting = (result.final_lighting / result.weight_sum) * INV_SURFACE_CACHE_EXPOSURE;
			result.valid = true;
		}
		return result;
	}
};

public struct LumenSurfaceCacheRead
{
	public ConstantBuffer<LumenSceneUniforms> scene;
	public StructuredBuffer<LumenMeshCardsData> meshes;
	public StructuredBuffer<LumenCardData> cards;
	public StructuredBuffer<LumenCardPageData> pages;
	public StructuredBuffer<uint2> page_table;
	public StructuredBuffer<uint> instance_mapping;
	public Texture2D<float> depth;
	public SamplerState point_sampler;
	public Texture2D<float3> final_lighting;
	public Texture2D<float4> albedo;
	public Texture2D<float2> normal;
	public Texture2D<float3> emissive;
	public Texture2D<float3> direct_lighting;
	public Texture2D<float3> indirect_lighting;
};

public struct LumenSurfaceCacheHit
{
	public bool valid_mesh, valid;
	public float weight_sum;
	public float3 albedo, normal, emissive, direct_lighting, final_lighting, indirect_lighting;
	public LumenCardSample winning_card;
};

public float3 gather_lighting(Texture2D<float3> atlas, SamplerState sampler_state, float2 uv, float4 weights)
{
	return float3(dot(atlas.GatherRed(sampler_state, uv), weights), dot(atlas.GatherGreen(sampler_state, uv), weights),
			dot(atlas.GatherBlue(sampler_state, uv), weights));
}

public struct LumenCardLookupResources
{
	public LumenSceneUniforms scene;
	public StructuredBuffer<LumenCardData> cards;
	public StructuredBuffer<LumenCardPageData> pages;
	public StructuredBuffer<uint2> page_table;
	public Texture2D<float> depth;
	public SamplerState point_sampler;
};

public uint mesh_card_mask(LumenMeshCardsData mesh, float3 world_pos, float3 world_normal, out float3 mesh_pos, out float3 axis_weights)
{
	float3 mesh_normal;
	[unroll] for (int i = 0; i < 3; ++i)
	{
		mesh_pos[i] = dot(world_pos - mesh.world_origin, mesh.world_to_local_rotation[i].xyz);
		mesh_normal[i] = dot(world_normal, mesh.world_to_local_rotation[i].xyz);
	}
	axis_weights = mesh_normal * mesh_normal;
	uint mask = 0;
	[unroll] for (uint axis = 0; axis < 3; ++axis)
	{
		if (axis_weights[axis] > 0)
			mask |= mesh.card_lookup[2 * axis + (mesh_normal[axis] < 0 ? 0 : 1)];
	}
	return mask;
}

public bool next_card_sample(LumenCardLookupResources cache, LumenMeshCardsData mesh, float3 world_pos, float3 mesh_pos,
		float3 axis_weights, float bias, bool hi_res, inout uint mask, out LumenCardData card, out LumenCardSample sample,
		out float4 w, out float weight)
{
	card = {};
	sample = {};
	w = 0;
	weight = 0;
	while (mask != 0)
	{
		uint bit = firstbitlow(mask);
		mask &= mask - 1;
		uint index = mesh.first_card + bit;
		if (bit >= mesh.card_count || index >= cache.scene.num_cards)
			continue;
		card = cache.cards[index];
		if ((card.flags & 1) == 0 || any(abs(mesh_pos - card.mesh_cards_origin) > card.mesh_cards_extent + 0.5 * bias))
			continue;
		float3 d = world_pos - card.world_origin;
		float3 local = float3(dot(d, card.world_to_card_x.xyz), dot(d, card.world_to_card_y.xyz), dot(d, card.world_to_card_z.xyz));
		if (any(abs(local) > card.world_extent + 0.5 * bias))
			continue;
		sample = compute_surface_cache_sample(card, index, local.xy, cache.page_table,
				cache.scene.physical_atlas_size, cache.scene.inv_physical_atlas_size, hi_res);
		if (!sample.valid || sample.page_index >= cache.scene.num_card_pages)
			continue;
		if (cache.pages[sample.page_index].card_index != index)
			continue;

		float4 depths = cache.depth.GatherRed(cache.point_sampler, sample.atlas_uv);
		float hit_depth = 0.5 - 0.5 * local.z / card.world_extent.z;
		float threshold = bias / card.world_extent.z;
		float4 visibility = 1.0 - saturate((abs(hit_depth - depths) - threshold) / max(0.25 * threshold, 1e-8));
		w = select(depths < 1.0, visibility, 0.0) * sample.texel_bilinear_weights;
		float sum = dot(w, float4(1.0));
		weight = sum * axis_weights[card.axis_aligned_dir / 2];
		if (weight <= 0)
			continue;
		w /= sum;
		return true;
	}
	return false;
}

public LumenSurfaceCacheHit sample_lumen_mesh_cards(LumenSurfaceCacheRead cache, uint mesh_index,
		float3 world_pos, float3 world_normal, float bias, bool hi_res)
{
	LumenSurfaceCacheHit result = {};
	if (mesh_index >= cache.scene.num_mesh_cards)
		return result;
	LumenMeshCardsData mesh = cache.meshes[mesh_index];
	result.valid_mesh = mesh.card_count > 0;
	if (!result.valid_mesh)
		return result;
	if ((mesh.flags & 1) != 0)
		bias += 0.50;
	float3 mesh_pos, axis_weights;
	uint mask = mesh_card_mask(mesh, world_pos, world_normal, mesh_pos, axis_weights);
	LumenCardLookupResources lookup = { cache.scene, cache.cards, cache.pages, cache.page_table, cache.depth, cache.point_sampler };
	LumenCardData card;
	LumenCardSample sample;
	float4 w;
	float weight;
	float best = 0;
	while (next_card_sample(lookup, mesh, world_pos, mesh_pos, axis_weights, bias, hi_res, mask, card, sample, w, weight))
	{
		float2 uv = sample.atlas_uv;
		float3 albedo = float3(dot(cache.albedo.GatherRed(cache.point_sampler, uv), w),
				dot(cache.albedo.GatherGreen(cache.point_sampler, uv), w), dot(cache.albedo.GatherBlue(cache.point_sampler, uv), w));
		float2 normal = float2(dot(cache.normal.GatherRed(cache.point_sampler, uv), w), dot(cache.normal.GatherGreen(cache.point_sampler, uv), w));
		float3 emission = float3(dot(cache.emissive.GatherRed(cache.point_sampler, uv), w),
				dot(cache.emissive.GatherGreen(cache.point_sampler, uv), w), dot(cache.emissive.GatherBlue(cache.point_sampler, uv), w));
		result.albedo += weight * decode_surface_cache_albedo(albedo, cache.scene.diffuse_color_boost);
		result.normal += weight * decode_surface_cache_normal(card, normal);
		result.emissive += weight * emission;
		result.direct_lighting += weight * gather_lighting(cache.direct_lighting, cache.point_sampler, uv, w);
		result.indirect_lighting += weight * gather_lighting(cache.indirect_lighting, cache.point_sampler, uv, w);
		result.final_lighting += weight * gather_lighting(cache.final_lighting, cache.point_sampler, uv, w);
		result.weight_sum += weight;
		if (weight > best)
		{
			best = weight;
			result.winning_card = sample;
		}
	}
	if (result.weight_sum > 0)
	{
		result.albedo /= result.weight_sum;
		result.emissive = (result.emissive / result.weight_sum) * INV_SURFACE_CACHE_EXPOSURE;
		result.direct_lighting = (result.direct_lighting / result.weight_sum) * INV_SURFACE_CACHE_EXPOSURE;
		result.indirect_lighting = (result.indirect_lighting / result.weight_sum) * INV_SURFACE_CACHE_EXPOSURE;
		result.final_lighting = (result.final_lighting / result.weight_sum) * INV_SURFACE_CACHE_EXPOSURE;
		result.normal = normalize_or(result.normal, world_normal);
		result.valid = true;
	}
	return result;
}

public LumenSurfaceCacheHit evaluate_surface_cache_hit(LumenSurfaceCacheRead cache, uint instance_id,
		float3 world_pos, float3 world_normal, float bias, bool hi_res = false)
{
	uint mesh = 0xffffffffu;
	if (instance_id < cache.scene.num_scene_instances)
		mesh = cache.instance_mapping[instance_id];
	return sample_lumen_mesh_cards(cache, mesh, world_pos, world_normal, bias, hi_res);
}

public struct LumenFeedbackParams
{
	public uint tile_wrap_mask, jitter_x, jitter_y;
	public float res_level_bias;
	public uint buffer_size, update_frame_index;
};

public uint2 compute_surface_cache_feedback(LumenCardData card, LumenCardSample sample, float sample_radius, float res_level_bias)
{
	float resolution = max(card.world_extent.x, card.world_extent.y) / max(sample_radius, 0.01);
	uint level = uint(clamp(log2(resolution) + res_level_bias, float(MIN_RES_LEVEL), float(MAX_RES_LEVEL)));
	uint2 levels = uint2(max(int2(level) - int2(card.res_level_xy_bias), int2(SUB_ALLOCATION_RES_LEVEL)));
	uint2 local_page = uint2(sample.card_uv * ((1u << levels) >> SUB_ALLOCATION_RES_LEVEL));
	return uint2(sample.card_index | (level << 24), local_page.x | (local_page.y << 8));
}

public void write_surface_cache_feedback(LumenFeedbackParams params, uint2 dither_coord, LumenSurfaceCacheHit hit,
		LumenCardData card, float sample_radius, bool hi_res, RWStructuredBuffer<uint> allocator,
		RWStructuredBuffer<uint2> feedback, RWStructuredBuffer<uint> last_used, RWStructuredBuffer<uint> hi_res_last_used)
{
	if (all((dither_coord & params.tile_wrap_mask) == uint2(params.jitter_x, params.jitter_y)) && params.buffer_size > 0 && hit.weight_sum > 0.1)
	{
		if (hi_res)
		{
			uint offset;
			InterlockedAdd(allocator[0], 1, offset);
			if (offset < params.buffer_size)
				feedback[offset] = compute_surface_cache_feedback(card, hit.winning_card, sample_radius, params.res_level_bias);
			InterlockedMax(hi_res_last_used[hit.winning_card.page_index], params.update_frame_index);
		}
		else
			InterlockedMax(last_used[hit.winning_card.page_index], params.update_frame_index);
	}
}
