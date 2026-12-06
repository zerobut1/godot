import common;
__exported import surface_geometry;

[[vk::binding(0, 0)]] public ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] public StructuredBuffer<InstanceData> instances;
[[vk::binding(2, 0)]] public StructuredBuffer<RasterMaterialData> materials;

public VertexOutput transform_vertex(VertexInput input, uint draw_id)
{
	InstanceData instance = instances[draw_id];
	float3 local = unpack_position(input.position, instance);
	VertexOutput output = transform_geometry(input, instance, local);
	output.position = clip_position_from_local(local, instance, frame);
	output.curr_clip = mul_4x4(frame.unjittered_view_projection, float4(output.world_pos, 1));
	output.prev_clip = mul_4x4(frame.prev_unjittered_view_projection, float4(mul_3x4(instance.prev_model, float4(local, 1.0)), 1));
	return output;
}

public uint material_blend_mode(uint id) { return materials[id].blend_mode; }
