import common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;
[[vk::binding(7, 0)]] StructuredBuffer<uint> visible_instance_slots;

struct VertexOutput
{
	[vk::invariant] precise float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID)
{
	InstanceData instance = instances[visible_instance_slots[instance_id]];
	VertexOutput output;
	output.position = clip_position_from_local(mega_positions[vertex_id].position, instance, frame);
	return output;
}

[shader("fragment")]
void fragment_main(VertexOutput input)
{
}
