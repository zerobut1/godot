[[vk::binding(0, 0)]] Texture2D<float4> src_color;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dst_color;

struct SceneColorCopyParams
{
	uint2 origin;
	uint2 size;
};
[[vk::push_constant]] ConstantBuffer<SceneColorCopyParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 dispatch_id : SV_DispatchThreadID)
{
	if (dispatch_id.x >= params.size.x || dispatch_id.y >= params.size.y)
	{
		return;
	}
	uint2 pixel = params.origin + dispatch_id.xy;
	dst_color[pixel] = src_color.Load(int3(pixel, 0));
}
