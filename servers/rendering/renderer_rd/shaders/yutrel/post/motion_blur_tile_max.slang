import common;
import camera_post_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] Texture2D<float4> velocity;
[[vk::binding(2, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> tile_max;
[[vk::push_constant]] ConstantBuffer<MotionParams> params;

groupshared float2 velocities[256];

[shader("compute")]
[numthreads(16, 16, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
	int2 pixel = int2(tid.xy);
	float2 v = 0;
	if (all(pixel < params.size))
	{
		int2 p = camera_raster_pixel(pixel, params.size, params.render_size, frame);
		v = shutter_velocity(velocity.Load(int3(p, 0)).xy, params.size, params.amount, params.max_px);
	}
	velocities[lane] = v;
	GroupMemoryBarrierWithGroupSync();
	[unroll] for (uint stride = 128; stride > 0; stride >>= 1)
	{
		if (lane < stride)
		{
			float2 a = velocities[lane], b = velocities[lane + stride];
			if (dot(b, b) > dot(a, a)) velocities[lane] = b;
		}
		GroupMemoryBarrierWithGroupSync();
	}
	if (lane == 0) tile_max[group.xy] = velocities[0];
}
