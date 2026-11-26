import common;
import lumen_common;

struct DebugParams
{
	int2 viewport_origin, viewport_size;
	int2 output_origin, output_size;
	uint linear_output, srao_active;
};
[[vk::push_constant]] ConstantBuffer<DebugParams> params;
[[vk::binding(0)]] Texture2D<float> scene_depth;
[[vk::binding(1)]] Texture2D<uint> short_range_ao;

[shader("vertex")]
float4 vertex_main(uint vertex : SV_VulkanVertexID) : SV_Position { return fullscreen_position(vertex); }

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 uv = (position.xy - params.output_origin) / float2(params.output_size);
	int2 pixel = clamp(int2(uv * params.viewport_size), int2(0), params.viewport_size - 1);
	if (scene_depth.Load(int3(pixel + params.viewport_origin, 0)) <= 0.0)
		return float4(0, 0, 0, 1);
	float ao = 1.0;
	if (params.srao_active != 0)
		ao = saturate(length(unpack_screen_bent_normal(short_range_ao.Load(int3(pixel, 0)))));
	float3 color = float3(ao);
	return float4(params.linear_output != 0 ? color : linear_to_srgb(color), 1);
}
