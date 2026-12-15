import common;
import ibl_common;

[[vk::binding(0, 0)]] TextureCube<float4> cloud_layer;
[[vk::binding(1, 0)]] SamplerState cube_sampler;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> sky_face;

struct CompositeParams
{
	uint face;
	uint size;
};
[[vk::push_constant]] ConstantBuffer<CompositeParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(tid.xy >= params.size))
		return;

	// Filter premultiplied radiance and transmission across adjacent faces
	// before applying them to the original, full-resolution sky.
	float2 uv = (float2(tid.xy) + 0.5) * (2.0 / float(params.size)) - 1.0;
	float4 cloud = cloud_layer.SampleLevel(cube_sampler, cube_direction(params.face, uv), 0.0);
	float4 sky = sky_face[tid.xy];
	float3 color = cloud.rgb + cloud.a * sky.rgb;
	sky_face[tid.xy] = float4(clamp(sanitize_finite(color), 0.0, 65504.0), sky.a);
}
