import common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;

struct DrawData
{
	uint draw_id;
};
[[vk::push_constant]] ConstantBuffer<DrawData> draw;

struct VertexOutput
{
	precise float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertex_main([[vk::location(0)]] float4 position : POSITION0)
{
	InstanceData instance = instances[draw.draw_id];
	VertexOutput output;
	output.position = clip_position_from_local(unpack_position(position, instance), instance, frame);
	return output;
}

[shader("fragment")]
void fragment_main(VertexOutput input)
{
}
