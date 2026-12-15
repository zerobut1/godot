import common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> resolved_clouds;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	// The framebuffer loads scene color. RGB is premultiplied, alpha stores transmission.
	return resolved_clouds.Load(int3(int2(position.xy - frame.viewport_origin), 0));
}
