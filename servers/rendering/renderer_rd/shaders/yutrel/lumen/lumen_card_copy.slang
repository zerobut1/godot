import lumen_card_copy_common;

[[vk::push_constant]] ConstantBuffer<CopyParams> params;

[shader("vertex")]
CopyVertex vertex_main(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID)
{
	return copy_vertex(vertex_id, instance_id, params.inv_atlas_size);
}

struct MaterialTargets
{
	float4 albedo : SV_Target0;
	float2 normal : SV_Target1;
	float3 emissive : SV_Target2;
	float depth : SV_Target3;
};

[shader("fragment")]
MaterialTargets fragment_main(CopyVertex input)
{
	CardCopyRect rect = rects[input.rect_index];
	int2 src = rect.src + int2(input.position.xy) - rect.dst;
	CardMaterial material = read_capture(rect, src);
	MaterialTargets output = { material.albedo, material.normal, material.emissive, material.depth };
	return output;
}
