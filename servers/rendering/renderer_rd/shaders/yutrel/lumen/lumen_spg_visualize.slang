import lumen_spg_irradiance_common;
[[vk::binding(17)]] Texture2D<uint> adaptive_header;
[[vk::binding(18)]] [[vk::image_format("r16ui")]] Texture2D<uint> adaptive_indices;
struct DebugParams { int2 output_origin, output_size; uint linear_output; };
[[vk::push_constant]] ConstantBuffer<DebugParams> params;

[shader("vertex")]
float4 vertex_main(uint vertex : SV_VulkanVertexID) : SV_Position { return fullscreen_position(vertex); }

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - params.output_origin) / float2(params.output_size);
	uint2 pixel = uint2(clamp(uv * sp.viewport_size, 0.0, float2(sp.viewport_size - 1u)));
	ProbeMaterial m = read_probe_material(pixel);
	if (!m.valid)
		return float4(0, 0, 0, 1);
	ProbeSample probes = calculate_upsample_interpolation_weights(adaptive_header, adaptive_indices, pixel, m);
	normalize_probe_weights(probes);
	float3 lighting = 4.0 * evaluate_sh_irradiance(m.normal, 1.0, interpolate_probe_sh(probes));
	float3 color = lighting / (1.0 + lighting);
	uint2 tile = screen_tile(pixel);
	uint count = adaptive_header.Load(int3(tile, 0));
	for (uint j = 0; j < count; ++j)
	{
		uint index = adaptive_indices.Load(int3(adaptive_list_coord(tile, j), 0)) + sp.num_uniform;
		if (all(probe_pixel(index) == pixel))
			color = lerp(color, float3(0.9, 0.75, 0.35), 0.55);
	}
	return float4(params.linear_output != 0 ? color : linear_to_srgb(color), 1);
}
