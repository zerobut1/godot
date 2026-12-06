import common;

[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;

struct ShadowDraw
{
	float4 vp[4];
	uint draw_id;
	uint frame_index;
};
[[vk::push_constant]] ConstantBuffer<ShadowDraw> draw;

struct VertexOutput
{
	float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertex_main([[vk::location(0)]] float4 position : POSITION0)
{
	InstanceData instance = instances[draw.draw_id];
	float3 world = mul_3x4(instance.model, float4(unpack_position(position, instance), 1.0));
	VertexOutput output;
	output.position = mul_4x4(draw.vp, float4(world, 1.0));
	// Reverse-Z near plane is z=w. Preserve the silhouette of casters beyond it.
	output.position.z = min(output.position.z, output.position.w);
	return output;
}

[shader("fragment")]
void fragment_main(VertexOutput input)
{
}
