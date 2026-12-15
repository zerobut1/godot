[[vk::binding(0, 0)]] Texture2D<float> src_depth;
[[vk::binding(1, 0)]] RWTexture2D<float> dst_depth;

struct SceneDepthCopyParams
{
	uint2 origin;
	uint2 size;
};
[[vk::push_constant]] ConstantBuffer<SceneDepthCopyParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 dispatch_id : SV_DispatchThreadID)
{
	if (dispatch_id.x >= params.size.x || dispatch_id.y >= params.size.y)
	{
		return;
	}
	uint2 pixel = params.origin + dispatch_id.xy;
	dst_depth[pixel] = src_depth.Load(int3(pixel, 0));
}
