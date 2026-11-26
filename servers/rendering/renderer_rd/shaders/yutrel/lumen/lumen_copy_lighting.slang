import lumen_common;
import lumen_lighting_common;

#ifndef LIGHTING_FORMAT
#define LIGHTING_FORMAT "r11g11b10f"
#endif
struct CaptureRect
{
	int2 src, dst, size;
	uint dilate, has_history;
};
[[vk::binding(0)]] StructuredBuffer<CaptureRect> rects;
[[vk::binding(1)]] Texture2D<float4> capture_albedo;
[[vk::binding(2)]] Texture2D<float3> capture_emissive;
[[vk::binding(3)]] Texture2D<float4> capture_direct;
[[vk::binding(4)]] StructuredBuffer<uint4> capture_history;
[[vk::binding(5)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> direct_atlas;
[[vk::binding(6)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> final_atlas;
[[vk::binding(7)]] RWStructuredBuffer<uint4> tile_history;
[[vk::binding(8)]] Texture2D<float3> capture_indirect;
[[vk::binding(9)]] Texture2D<float> capture_radiosity_frames;
[[vk::binding(10)]] [[vk::image_format(LIGHTING_FORMAT)]] RWTexture2D<float4> indirect_atlas;
#ifndef FRAMES_FORMAT
#define FRAMES_FORMAT "r8"
#endif
[[vk::binding(11)]] [[vk::image_format(FRAMES_FORMAT)]] RWTexture2D<float> radiosity_frames;
struct Params { uint atlas_width; float boost; };
[[vk::push_constant]] ConstantBuffer<Params> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void CopyCardCaptureLightingToAtlasCS(uint3 group : SV_GroupID, uint2 lane : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	CaptureRect rect = rects[group.z];
	uint2 coord = 8 * group.xy + lane;
	if (any(coord >= uint2(rect.size)))
		return;
	uint2 src = uint2(rect.src) + coord;
	uint2 dst = uint2(rect.dst) + coord;
	float3 direct = rect.has_history != 0 ? capture_direct.Load(int3(src, 0)).xyz : float3(0);
	float3 indirect = rect.has_history != 0 ? capture_indirect.Load(int3(src, 0)) : float3(0);
	float3 albedo = capture_albedo.Load(int3(src, 0)).xyz;
	float3 emissive = capture_emissive.Load(int3(src, 0)).xyz;
	direct_atlas[dst] = float4(direct, 0);
	indirect_atlas[dst] = float4(indirect, 0);
	final_atlas[dst] = float4(combine_final_lighting(albedo, emissive, direct, indirect, params.boost), 0);
	if (index == 0)
		radiosity_frames[dst / CARD_TILE_SIZE] = rect.has_history != 0 ? capture_radiosity_frames.Load(int3(src / CARD_TILE_SIZE, 0)) : 0;
	if (index < 2)
		tile_history[2 * tile_index(dst, params.atlas_width) + index] = rect.has_history != 0 ?
				capture_history[2 * tile_index(src, CAPTURE_SIZE) + index] : uint4(0);
}
