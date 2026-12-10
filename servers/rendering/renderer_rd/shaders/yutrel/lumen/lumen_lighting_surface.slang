__exported import lumen_common;
__exported import lumen_lighting_common;

[[vk::binding(0)]] public StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(1)]] public StructuredBuffer<LumenCardData> cards;
[[vk::binding(2)]] public ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(3)]] public Texture2D<float> depths;
[[vk::binding(4)]] public Texture2D<float2> normals;
[[vk::binding(5)]] public Texture2D<float4> albedo;
[[vk::binding(6)]] public Texture2D<float3> emissive;
[[vk::binding(7)]] public StructuredBuffer<LumenPackedLight> lights;

public SurfaceCacheData load_surface(uint tile, uint2 lane, out uint2 pixel)
{
	LumenCardPageData page = pages[tile & 0xffffff];
	uint2 coord = 8 * tile_coord(tile) + lane;
	pixel = atlas_origin(page, scene.physical_atlas_size) + coord;
	return get_surface_cache_data(page, cards[page.card_index], coord, pixel, depths, normals, albedo, emissive, scene.diffuse_color_boost);
}
