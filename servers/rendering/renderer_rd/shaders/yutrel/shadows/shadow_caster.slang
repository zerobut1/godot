import common;

[[vk::binding(1, 0)]] StructuredBuffer<InstanceData> instances;
[[vk::binding(4, 0)]] StructuredBuffer<GpuVertexPosition> mega_positions;

struct ShadowDraw
{
	float4 vp[4];
	uint frame_index;
	uint _pad;
};
[[vk::push_constant]] ConstantBuffer<ShadowDraw> draw;

struct VertexOutput
{
	float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertex_main(uint vertex_id : SV_VulkanVertexID, uint draw_id : SV_StartInstanceLocation)
{
	InstanceData instance = instances[draw_id];
	GpuVertexPosition pos = mega_positions[vertex_id];
	float3 world = mul_3x4(instance.model, float4(pos.position, 1.0));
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
