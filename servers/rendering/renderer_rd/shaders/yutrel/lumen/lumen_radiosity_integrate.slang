import lumen_radiosity_common;

[[vk::binding(8)]] Texture2D<float4> probe_sh_red_atlas;
[[vk::binding(9)]] Texture2D<float4> probe_sh_green_atlas;
[[vk::binding(10)]] Texture2D<float4> probe_sh_blue_atlas;
[[vk::binding(11)]] RWTexture2D<float4> indirect_lighting;
[[vk::binding(12)]] RWTexture2D<float> radiosity_num_frames;

struct RadiosityQuantizationParams
{
	float3 quantization_error;
	uint padding;
};
[[vk::push_constant]] ConstantBuffer<RadiosityQuantizationParams> params;

groupshared float num_frames_accumulated;
[shader("compute")]
[numthreads(8, 8, 1)]
void LumenRadiosityIntegrateCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	uint i = linear_group(group);
	if (i >= work_count[0])
		return;
	uint tile = work_items[i];
	uint page_index = tile & 0xffffffu;
	LumenCardPageData page = pages[page_index];
	uint2 in_page = tile_coord(tile) * CARD_TILE_SIZE + lane;
	RadiosityTexel texel = load_radiosity_texel(page_index, page, in_page);
	if (index == 0)
	{
		uint2 tile_pixel = texel.pixel / CARD_TILE_SIZE;
		num_frames_accumulated = min(radiosity_num_frames[tile_pixel] * 255.0 + 1.0, float(RADIOSITY_MAX_FRAMES_ACCUMULATED));
		radiosity_num_frames[tile_pixel] = num_frames_accumulated / 255.0;
	}
	GroupMemoryBarrierWithGroupSync();

	float3 irradiance = 0;
	if (texel.valid)
	{
		uint2 full_coord = uint2(max(float2(texel.card_coord) - probe_jitter(texel.temporal), 0.0));
		uint2 base = full_coord >> PROBE_SHIFT;
		float2 f = (float2(full_coord - base * RADIOSITY_PROBE_SPACING) + 1.0) / (RADIOSITY_PROBE_SPACING + 2.0);
		float4 weights = float4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
		float4 red = 0, green = 0, blue = 0;
		float weight_sum = 0;
		[unroll] for (uint j = 0; j < 4; ++j)
		{
			uint2 neighbor;
			float weight = neighbor_weight(page, texel, int2(base + uint2(j & 1, j >> 1)), weights[j], neighbor);
			if (weight > 0)
			{
				red += probe_sh_red_atlas.Load(int3(neighbor, 0)) * weight;
				green += probe_sh_green_atlas.Load(int3(neighbor, 0)) * weight;
				blue += probe_sh_blue_atlas.Load(int3(neighbor, 0)) * weight;
				weight_sum += weight;
			}
		}
		if (weight_sum > 0)
		{
			float4 transfer = two_band_sh_basis(texel.normal);
			transfer.x *= PI;
			transfer.yzw *= 2.0 * PI / 3.0;
			irradiance = max(float3(dot(red, transfer), dot(green, transfer), dot(blue, transfer)), 0.0) / weight_sum;
		}
		float alpha = 1.0 / (1.0 + num_frames_accumulated);
		irradiance = lerp(indirect_lighting[texel.pixel].rgb, irradiance * SURFACE_CACHE_EXPOSURE, alpha);
		irradiance = quantize_for_float_render_target(irradiance, uint3(texel.pixel, texel.temporal + 2), params.quantization_error);
	}
	indirect_lighting[texel.pixel] = float4(irradiance, 0);
}
