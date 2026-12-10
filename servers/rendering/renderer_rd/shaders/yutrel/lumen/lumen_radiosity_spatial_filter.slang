import lumen_radiosity_common;

[[vk::binding(8)]] Texture2D<float3> trace_radiance_atlas;
[[vk::binding(9)]] RWTexture2D<float4> filtered_trace_radiance_atlas;
[[vk::binding(48)]] Texture2D<float4> blue_noise;

struct RadiosityQuantizationParams
{
	float3 quantization_error;
	uint padding;
};
[[vk::push_constant]] ConstantBuffer<RadiosityQuantizationParams> params;

[shader("compute")]
[numthreads(64, 1, 1)]
void LumenRadiositySpatialFilterProbeRadiance(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	uint trace = linear_group(group) * 64 + lane;
	uint probe = trace / TRACES_PER_PROBE;
	if (probe >= work_count[0])
		return;
	LumenCardPageData page;
	RadiosityTexel center = load_probe(work_items[probe], page);
	uint2 coord = trace_texel_coord(trace);
	uint2 pixel = (center.pixel >> PROBE_SHIFT) * RADIOSITY_HEMISPHERE_RESOLUTION + coord;
	float3 radiance = trace_radiance_atlas.Load(int3(pixel, 0));
	if (center.valid)
	{
		float total_weight = 2.0;
		radiance *= total_weight;
		int2 card_probe = int2(center.card_coord >> PROBE_SHIFT);
		const int2 offsets[4] = { int2(0, 1), int2(1, 0), int2(0, -1), int2(-1, 0) };
		[unroll] for (uint i = 0; i < 4; ++i)
		{
			uint2 neighbor;
			float weight = neighbor_weight(page, center, card_probe + offsets[i], 1.0, neighbor);
			if (weight > 0)
			{
				radiance += trace_radiance_atlas.Load(int3(neighbor * RADIOSITY_HEMISPHERE_RESOLUTION + coord, 0)) * weight;
				total_weight += weight;
			}
		}
		float noise = sample_blue_noise_scalar(blue_noise, pixel, center.temporal + 1u);
		radiance = quantize_for_float_render_target(radiance / total_weight, noise, params.quantization_error);
	}
	filtered_trace_radiance_atlas[pixel] = float4(radiance, 0);
}
