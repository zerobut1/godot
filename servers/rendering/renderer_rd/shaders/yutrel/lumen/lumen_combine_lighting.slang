import lumen_common;
import lumen_lighting_common;
#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif
[[vk::binding(0)]] StructuredBuffer<uint> tile_count;
[[vk::binding(1)]] StructuredBuffer<uint> tiles;
[[vk::binding(2)]] StructuredBuffer<LumenCardPageData> pages;
[[vk::binding(3)]] ConstantBuffer<LumenSceneUniforms> scene;
[[vk::binding(4)]] Texture2D<float4> albedo;
[[vk::binding(5)]] Texture2D<float3> emissive;
[[vk::binding(6)]] Texture2D<float3> direct_lighting;
[[vk::binding(7)]] Texture2D<float3> indirect_lighting;
[[vk::binding(8)]] SamplerState bilinear_sampler;
[[vk::binding(9)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> final_lighting;
struct Params { float3 quantization_error; uint frame_index; };
[[vk::push_constant]] ConstantBuffer<Params> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void CombineLumenSceneLightingCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID)
{
	uint i = linear_group(group);
	if (i >= tile_count[0])
		return;
	uint tile = tiles[i];
	uint2 pixel = atlas_origin(pages[tile & 0xffffff], scene.physical_atlas_size) + 8 * tile_coord(tile) + lane;
	float2 uv = (pixel + 0.5) * scene.inv_physical_atlas_size;
	float3 color = combine_final_lighting(albedo.SampleLevel(bilinear_sampler, uv, 0).xyz,
			emissive.SampleLevel(bilinear_sampler, uv, 0), direct_lighting.SampleLevel(bilinear_sampler, uv, 0),
			indirect_lighting.SampleLevel(bilinear_sampler, uv, 0), scene.diffuse_color_boost);
	final_lighting[pixel] = float4(quantize_for_float_render_target(color, uint3(pixel, (params.frame_index & 7) + 2), params.quantization_error), 0);
}
