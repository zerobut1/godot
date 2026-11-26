#include "lumen_card_copy_common.slang"

struct CopyParams { float inv_atlas_size; };
[[vk::push_constant]] ConstantBuffer<CopyParams> params;

struct CopyVertex
{
	float4 position : SV_Position;
	nointerpolation uint rect_index : TEXCOORD0;
};

[shader("vertex")]
CopyVertex vertex_main(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_VulkanInstanceID)
{
	static const uint corners[6] = { 0, 1, 2, 2, 1, 3 };
	uint corner = corners[vertex_id];
	CardCopyRect rect = rects[instance_id];
	float2 pixel = rect.dst + int2(corner & 1, corner >> 1) * rect.size;
	CopyVertex output;
	output.position = float4(pixel * (2.0 * params.inv_atlas_size) - 1.0, 0, 1);
	output.rect_index = instance_id;
	return output;
}
