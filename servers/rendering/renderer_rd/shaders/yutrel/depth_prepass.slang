import common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;

struct VertexOutput
{
	precise float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint draw_id : SV_StartInstanceLocation)
{
	InstanceData instance = instances[draw_id];
	VertexOutput output;
	output.position = clip_position_from_local(mega_positions[vertex_id].position, instance, frame);
	return output;
}

[shader("fragment")]
void fragment_main(VertexOutput input)
{
}
