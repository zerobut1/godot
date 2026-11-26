#include "lumen_card_copy_common.slang"
#include "lumen_card_bc.slang"

[[vk::binding(5, 0)]] [[vk::image_format("rgba32ui")]] RWTexture2D<uint4> blocks;
struct CompressParams { uint layer, clear_atlas; };
[[vk::push_constant]] ConstantBuffer<CompressParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	CardCopyRect rect = rects[tid.z];
	if (any(tid.xy >= uint2(rect.size / 4)))
		return;

	float3 rgb[16];
	float nx[16], ny[16];
	[unroll] for (uint i = 0; i < 16; ++i)
	{
		float3 value = params.layer == 1 ? float3(0.5, 0.5, 0) : float3(0);
		if (params.clear_atlas == 0)
		{
			int2 pixel = rect.src + int2(4 * tid.xy + uint2(i % 4, i / 4));
			CardMaterial material = read_capture(rect, pixel);
			value = params.layer == 0 ? material.albedo.rgb : (params.layer == 1 ? float3(material.normal, 0) : material.emissive);
		}
		rgb[i] = params.layer == 2 ? clamp(value, 0.0, 65504.0) : value;
		nx[i] = value.x;
		ny[i] = value.y;
	}
	uint4 block;
	if (params.layer == 0)
		block = CompressBC7Block(rgb);
	else if (params.layer == 1)
		block = CompressBC5Block(nx, ny);
	else
		block = CompressBC6HBlock(rgb);
	blocks[uint2(rect.src / 4) + tid.xy] = block;
}
