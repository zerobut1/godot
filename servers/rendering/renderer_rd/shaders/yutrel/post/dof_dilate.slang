[[vk::binding(0, 0)]] Texture2D<float> source;
[[vk::binding(1, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> dest;
struct DilateParams { int2 axis; int radius; uint pad; };
[[vk::push_constant]] ConstantBuffer<DilateParams> params;

// Cache both margins so even a one-pixel foreground highlight survives
// the full 48 half-resolution pixel search without strided sampling.
groupshared float radii[16][16 + 2 * 48];

[shader("compute")]
[numthreads(16, 16, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint3 local_id : SV_GroupThreadID)
{
	uint2 extent;
	source.GetDimensions(extent.x, extent.y);
	int2 pixel = int2(tid.xy);
	int lane = int(params.axis.x != 0 ? local_id.x : local_id.y);
	int row = int(params.axis.x != 0 ? local_id.y : local_id.x);
	for (int i = lane; i < 16 + 2 * params.radius; i += 16)
	{
		int2 p = pixel + params.axis * (i - lane - params.radius);
		radii[row][i] = source.Load(int3(clamp(p, 0, int2(extent) - 1), 0));
	}
	GroupMemoryBarrierWithGroupSync();
	if (any(tid.xy >= extent)) return;
	float radius = 0;
	for (int j = 0; j <= 2 * params.radius; ++j)
		radius = max(radius, radii[row][lane + j]);
	dest[tid.xy] = radius;
}
