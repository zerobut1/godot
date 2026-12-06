__exported import brdf;
__exported import lumen_common;
__exported import lumen_lighting_common;
__exported import lumen_surface_cache;

// The full-resolution radiosity atlas shares the surface cache's texel coordinates.
public static const uint PROBE_SHIFT = 2;
public static const uint TILE_SIZE_IN_PROBES = CARD_TILE_SIZE / RADIOSITY_PROBE_SPACING;
public static const uint TRACES_PER_PROBE = RADIOSITY_HEMISPHERE_RESOLUTION * RADIOSITY_HEMISPHERE_RESOLUTION;

[[vk::binding(0)]] public StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(1)]] public StructuredBuffer<LumenCardData> cards;
[[vk::binding(2)]] public ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(3)]] public Texture2D<float> depths;
[[vk::binding(4)]] public Texture2D<float2> normals;
[[vk::binding(5)]] public StructuredBuffer<LumenPageLightingState> page_state;
[[vk::binding(6)]] public StructuredBuffer<uint> work_count;
[[vk::binding(7)]] public StructuredBuffer<uint> work_items;

public float2 hammersley16(uint index, uint count, uint2 seed)
{
	return float2(frac(float(index) / count + float(seed.x) / 65536.0),
			float((reversebits(index) >> 16) ^ seed.y) / 65536.0);
}

public float2 temporal_sample(uint temporal, uint2 seed)
{
	return hammersley16(temporal % RADIOSITY_MAX_FRAMES_ACCUMULATED, RADIOSITY_MAX_FRAMES_ACCUMULATED, seed);
}

public uint2 probe_jitter(uint temporal)
{
	return uint2(temporal_sample(temporal, uint2(0x4ae4, 0x9bdb)) * RADIOSITY_PROBE_SPACING);
}

public struct RadiosityTexel
{
	public bool valid;
	public uint temporal;
	public uint2 pixel, card_coord;
	public float3 position, normal;
};

public RadiosityTexel load_radiosity_texel(uint page_index, LumenCardPageData page, uint2 in_page)
{
	RadiosityTexel texel = {};
	texel.pixel = atlas_origin(page, scene.physical_atlas_size) + in_page;
	texel.card_coord = uint2(round(page.card_uv_rect.xy * float2(page.res_level_size_in_tiles))) * CARD_TILE_SIZE + in_page;
	texel.temporal = page_state[page_index].indirect_lighting_temporal_index;
	float depth = depths.Load(int3(texel.pixel, 0));
	texel.valid = is_surface_cache_depth_valid(depth);
	if (texel.valid)
	{
		LumenCardData card = cards[page.card_index];
		float2 uv = page.card_uv_rect.xy + page.card_uv_texel_scale * (in_page + 0.5);
		texel.position = get_card_world_position(card, uv, depth);
		texel.normal = decode_surface_cache_normal(card, normals.Load(int3(texel.pixel, 0)));
	}
	return texel;
}

public uint pack_radiosity_tile(uint page_index, uint2 coord)
{
	return page_index | (coord.x << 22) | (coord.y << 27);
}

public RadiosityTexel load_probe(uint packed_tile, out LumenCardPageData page)
{
	uint page_index = packed_tile & 0x003fffffu;
	page = pages[page_index];
	uint2 coord = uint2(packed_tile >> 22, packed_tile >> 27) & 31u;
	uint2 jitter = probe_jitter(page_state[page_index].indirect_lighting_temporal_index);
	return load_radiosity_texel(page_index, page, coord * RADIOSITY_PROBE_SPACING + jitter);
}

public uint2 trace_texel_coord(uint trace_index)
{
	uint index = trace_index % TRACES_PER_PROBE;
	return uint2(index % RADIOSITY_HEMISPHERE_RESOLUTION, index / RADIOSITY_HEMISPHERE_RESOLUTION);
}

public float4 radiosity_ray(RadiosityTexel texel, uint2 trace_coord)
{
	uint2 seed = rand3d_pcg16(uint3(texel.card_coord >> PROBE_SHIFT, 0)).xy;
	// Decouple ray direction temporal sequence (64 phases) from 4-phase probe position jitter
	// so small lights cannot sit permanently in fixed directional blind spots.
	float2 jitter = hammersley16(texel.temporal & 63u, 64u, seed);
	float2 uv = (trace_coord + jitter) / RADIOSITY_HEMISPHERE_RESOLUTION;
	float phi = 2.0 * PI * uv.x;
	float sin_theta = sqrt(1.0 - uv.y * uv.y);
	float3 local = float3(sin_theta * cos(phi), sin_theta * sin(phi), uv.y);
	float3 n = texel.normal;
	float3 x = float3(0, -1, 0), y = float3(-1, 0, 0);
	if (n.z >= -0.9999999)
	{
		float a = 1.0 / (1.0 + n.z);
		float b = -n.x * n.y * a;
		x = float3(1.0 - n.x * n.x * a, b, -n.x);
		y = float3(b, 1.0 - n.y * n.y * a, -n.y);
	}
	return float4(local.x * x + local.y * y + local.z * n, 1.0 / (2.0 * PI));
}

public float4 two_band_sh_basis(float3 d)
{
	return float4(0.282095, -0.488603 * d.y, 0.488603 * d.z, -0.488603 * d.x);
}

public float plane_weight(RadiosityTexel receiver, float3 probe_position)
{
	float distance = abs(dot(receiver.position, receiver.normal) - dot(probe_position, receiver.normal));
	float relative = max(distance / (length(probe_position - receiver.position) + 0.0001), 0.1);
	return exp2(-100.0 * (relative * relative)) > 0.01 ? 1.0 : 0.0;
}

// Both filters resolve neighbors in the virtual card mip, including across physical page seams.
// Each page's probes use the jitter from its own most recent indirect update.
public float neighbor_weight(LumenCardPageData origin, RadiosityTexel receiver, int2 probe_coord, float weight, out uint2 probe_pixel)
{
	probe_pixel = 0;
	uint2 size_in_probes = origin.res_level_size_in_tiles * TILE_SIZE_IN_PROBES;
	if (any(probe_coord < 0) || any(probe_coord >= int2(size_in_probes)))
		return 0;
	uint2 size_in_pages = max(size_in_probes * RADIOSITY_PROBE_SPACING / PHYSICAL_PAGE_SIZE, uint2(1));
	uint2 coord = uint2(probe_coord) * RADIOSITY_PROBE_SPACING;
	uint2 page_coord = coord / PHYSICAL_PAGE_SIZE;
	if (any(page_coord >= size_in_pages))
		return 0;
	uint page_index = origin.res_level_page_table_offset + page_coord.x + page_coord.y * size_in_pages.x;
	if (page_index >= scene.num_card_pages)
		return 0;
	LumenCardPageData page = pages[page_index];
	if (page.size_in_texels.x <= 0 || page_state[page_index].last_indirect_lighting_update_frame_index == 0)
		return 0;
	uint2 in_page = coord - page_coord * PHYSICAL_PAGE_SIZE + probe_jitter(page_state[page_index].indirect_lighting_temporal_index);
	if (any(in_page >= uint2(page.size_in_texels)))
		return 0;
	RadiosityTexel neighbor = load_radiosity_texel(page_index, page, in_page);
	probe_pixel = neighbor.pixel >> PROBE_SHIFT;
	return neighbor.valid ? min(weight, plane_weight(receiver, neighbor.position)) : 0.0;
}
