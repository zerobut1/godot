[[vk::binding(0, 0)]] Texture2D<float4> source;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> dest;
struct BlurParams { int2 axis; };
[[vk::push_constant]] ConstantBuffer<BlurParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	uint2 size;
	dest.GetDimensions(size.x, size.y);
	if (any(tid.xy >= size)) return;
	const float weights[4] = { 0.270682, 0.216745, 0.111281, 0.036633 };
	float3 color = 0;
	[unroll] for (int i = -3; i <= 3; ++i)
	{
		int2 p = clamp(int2(tid.xy) + params.axis * i, 0, int2(size) - 1);
		color += weights[abs(i)] * source.Load(int3(p, 0)).rgb;
	}
	dest[tid.xy] = float4(min(color, 65504.0), 1.0);
}
