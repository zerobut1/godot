#include "lumen_card_copy_vertex.slang"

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
