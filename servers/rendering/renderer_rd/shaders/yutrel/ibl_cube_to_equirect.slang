import brdf;
import common;

[[vk::binding(0, 0)]] TextureCube<float4> source_cube;
[[vk::binding(1, 0)]] SamplerState cube_sampler;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> equirect_out;

struct EquirectOutParams
{
	uint width;
	uint height;
};
[[vk::push_constant]] ConstantBuffer<EquirectOutParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= params.width || id.y >= params.height)
		return;
	// Inverse of ibl_equirect_to_cube.slang: longitude wraps at +Z, center faces -Z, top faces +Y.
	float2 uv = (float2(id.xy) + 0.5) / float2(params.width, params.height);
	float phi = (uv.x - 0.5) * (2.0 * PI);
	float theta = uv.y * PI;
	float sin_theta = sin(theta);
	float3 dir = float3(sin_theta * sin(phi), cos(theta), -sin_theta * cos(phi));
	float3 color = source_cube.SampleLevel(cube_sampler, dir, 0.0).rgb;
	equirect_out[id.xy] = float4(clamp(sanitize_finite(color), 0.0, 65504.0), 1.0);
}
