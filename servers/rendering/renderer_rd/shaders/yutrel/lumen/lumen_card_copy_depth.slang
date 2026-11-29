import lumen_card_copy_common;

[[vk::push_constant]] ConstantBuffer<CopyParams> params;

[shader("vertex")]
CopyVertex vertex_main(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID)
{
	return copy_vertex(vertex_id, instance_id, params.inv_atlas_size);
}

[shader("fragment")]
float fragment_main(CopyVertex input) : SV_Target0
{
	CardCopyRect rect = rects[input.rect_index];
	return read_capture(rect, rect.src + int2(input.position.xy) - rect.dst).depth;
}
