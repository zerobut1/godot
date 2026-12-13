import common;
import lumen_common;
import lumen_surface_cache;
__exported import local_lights;

// VkDispatchIndirectCommand has a 12-byte array stride.
public LumenDispatchIndirectArgs dispatch_groups(uint count)
{
	// Preserve the one-dimensional UE layout up to Vulkan's portable X limit.
	LumenDispatchIndirectArgs args = { min(count, 65535u), max(1u, (count + 65534u) / 65535u), 1 };
	return args;
}

public uint linear_group(uint3 group)
{
	return group.x + 65535u * group.y;
}

public uint2 tile_coord(uint tile)
{
	return uint2(tile >> 24, tile >> 28) & 15;
}

public uint2 atlas_origin(LumenCardPageData page, float2 atlas_size)
{
	return uint2(round(page.physical_atlas_uv_rect.xy * atlas_size));
}

public uint tile_index(uint2 pixel, uint atlas_width)
{
	uint2 tile = pixel / CARD_TILE_SIZE;
	return tile.x + tile.y * (atlas_width / CARD_TILE_SIZE);
}

public float3 world_to_card(LumenCardData card, float3 world)
{
	float3 v = world - card.world_origin;
	return float3(dot(v, card.world_to_card_x.xyz), dot(v, card.world_to_card_y.xyz), dot(v, card.world_to_card_z.xyz));
}

public void card_local_bounds(LumenCardPageData page, LumenCardData card, float2 uv_min, float2 uv_max,
		float2 depth_range, out float3 center, out float3 extent)
{
	float2 lo = lerp(page.card_uv_rect.xw, page.card_uv_rect.zy, uv_min);
	float2 hi = lerp(page.card_uv_rect.xw, page.card_uv_rect.zy, uv_max);
	float3 a = get_card_local_position(card.world_extent, lo, depth_range.y);
	float3 b = get_card_local_position(card.world_extent, hi, depth_range.x);
	center = 0.5 * (b + a);
	extent = 0.5 * (b - a);
}

public struct LumenPackedLight
{
	public LocalLightData light;
	public uint light_type, flags;
	public float spot_sin_outer;
	public uint padding;
};
public static const uint LIGHT_HAS_MASK = 1, LIGHT_STANDALONE = 2, LIGHT_CAST_SHADOWS = 4;

public float light_attenuation(LumenPackedLight light, float3 position, float3 N, out float3 L, out float NoL)
{
	if ((light.light.flags & IS_RECT) != 0)
	{
		FRect rect = build_rect(light.light, position);
		float atten = rect_distance_attenuation(light.light, rect);
		if (atten <= 0)
		{
			L = 0;
			NoL = 0;
			return 0;
		}
		float base;
		L = rect_irradiance_lambert(N, rect, base, NoL);
		return atten * base;
	}
	if (light.light_type == 0)
	{
		L = light.light.direction;
		NoL = saturate(dot(N, L));
		return 1;
	}
	float dist;
	float atten = evaluate_punctual_light_attenuation(light.light, position, L, dist);
	NoL = saturate(dot(N, L));
	return atten;
}

public static const uint CARD_FLAG_TWO_SIDED_FOLIAGE = 4;

public struct SurfaceCacheData
{
	public bool valid;
	public bool two_sided_foliage;
	public float3 world_normal, world_position, albedo, emissive;
};

// Direct-light cosine + hemispherical back-side transmission for Lumen surface cache cards.
// Two-sided foliage cards already fold subsurface_color * opacity into card albedo
// (lumen_card_encoding.slang), so back-lit irradiance uses the wrap-cosine transmission
// lobe normalized to 0.5 at N·L = -1 matching pbr.slang's TwoSidedFoliage BRDF.
public float surface_cache_attenuation(LumenPackedLight light, SurfaceCacheData surface, out float3 L)
{
	float front;
	float atten = light_attenuation(light, surface.world_position, surface.world_normal, L, front);
	if (!surface.two_sided_foliage)
	{
		return atten * front;
	}
	float ndl = dot(surface.world_normal, L);
	const float wrap = 0.5;
	float back = saturate((-ndl + wrap) / ((1.0 + wrap) * (1.0 + wrap))) * 0.75;
	return atten * min(front + back, 1.0);
}

public SurfaceCacheData get_surface_cache_data(LumenCardPageData page, LumenCardData card, uint2 in_page, uint2 pixel,
		Texture2D<float> depths, Texture2D<float2> normals, Texture2D<float4> albedo, Texture2D<float3> emissive, float boost)
{
	SurfaceCacheData data = {};
	float depth = depths.Load(int3(pixel, 0));
	data.valid = is_surface_cache_depth_valid(depth);
	data.two_sided_foliage = (card.flags & CARD_FLAG_TWO_SIDED_FOLIAGE) != 0;
	float2 normal = 0.5;
	if (data.valid)
	{
		normal = normals.Load(int3(pixel, 0));
		data.albedo = decode_surface_cache_albedo(albedo.Load(int3(pixel, 0)).xyz, boost);
		data.emissive = emissive.Load(int3(pixel, 0)).xyz * INV_SURFACE_CACHE_EXPOSURE;
	}
	data.world_position = get_card_world_position(card, page.card_uv_rect.xy + page.card_uv_texel_scale * (in_page + 0.5), depth);
	data.world_normal = decode_surface_cache_normal(card, normal);
	return data;
}

public float3 combine_final_lighting(float3 albedo, float3 emissive, float3 direct, float3 indirect, float boost)
{
	float3 diffuse = decode_surface_cache_albedo(albedo, boost) * (1.0 / 3.141592653589793);
	return max(sanitize_finite((direct + indirect) * diffuse + emissive), 0.0);
}
