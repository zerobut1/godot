import common;
import gbuffer;
import lumen_common;

struct DebugParams
{
	int2 viewport_origin, viewport_size, output_origin, output_size;
	uint linear_output, reflections_ready;
	float max_roughness, fade_length;
};
[[vk::push_constant]] ConstantBuffer<DebugParams> params;
[[vk::binding(0)]] Texture2D<float> scene_depth;
[[vk::binding(1)]] Texture2D<float4> gbuffer_a;
[[vk::binding(2)]] Texture2D<float4> gbuffer_b;
[[vk::binding(3)]] Texture2D<float4> gbuffer_c;
[[vk::binding(4)]] Texture2D<float4> lumen_reflections;

[shader("vertex")]
float4 vertex_main(uint vertex : SV_VulkanVertexID) : SV_Position { return fullscreen_position(vertex); }

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - params.output_origin) / float2(params.output_size);
	int2 px = clamp(int2(uv * params.viewport_size), int2(0), params.viewport_size - 1);
	int2 pos = px + params.viewport_origin;
	float4 a = gbuffer_a[pos], b = gbuffer_b[pos];
	SurfaceData surface = decode_gbuffer(a, b, gbuffer_c[pos]);
	if (params.reflections_ready == 0 || scene_depth[pos] <= 0 || a.a == 0 || !all(isfinite(b.rgb)) ||
			lumen_combine_reflections_alpha(surface.roughness, params.max_roughness, params.fade_length) <= 0)
		return float4(0,0,0,1);
	float3 rad = lumen_reflections[px].rgb;
	float3 color = rad / (1.0 + rad);
	return float4(params.linear_output != 0 ? color : linear_to_srgb(color), 1);
}
