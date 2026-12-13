import common;
import ibl_common;
import sky_atmosphere_common;
import volumetric_cloud_common;

[[vk::binding(0, 0)]] ConstantBuffer<VolumetricCloudParams> clouds;
[[vk::binding(1, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(2, 0)]] Texture3D<float4> shape_noise;
[[vk::binding(3, 0)]] Texture3D<float4> detail_noise;
[[vk::binding(4, 0)]] Texture2D<float4> weather;
[[vk::binding(5, 0)]] SamplerState linear_repeat;
[[vk::binding(6, 0)]] Texture2D<float4> transmittance_lut;
[[vk::binding(7, 0)]] Texture2D<float4> multiscatter_lut;
[[vk::binding(8, 0)]] Texture2D<float4> skyview_lut;
[[vk::binding(9, 0)]] SamplerState linear_clamp;
[[vk::binding(10, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> cube_face;

struct CubeParams
{
	uint face;
	uint size;
	float sin_rot;
	float cos_rot;
};
[[vk::push_constant]] ConstantBuffer<CubeParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(tid.xy >= params.size))
		return;

	float2 uv = (float2(tid.xy) + 0.5) * (2.0 / float(params.size)) - 1.0;
	// Consumers rotate the sky texture. Undo that rotation for world-anchored clouds.
	float3 dir = inverse_sky_rotation(normalize(cube_direction(params.face, uv)), -params.sin_rot, params.cos_rot);
	VolumetricCloudParams p = clouds;
	// A distant capture has a fixed horizontal origin. Only the same altitude
	// bucket used by SkyAtmosphere participates in its key.
	p.camera.xyz = float3(0.0, (atmo.ground_albedo_altitude.w - p.layer.w) * 1000.0, 0.0);
	float hit;
	// Capture premultiplied radiance and transmission. The complete cube
	// is filtered across face boundaries before combining it with the sky.
	cube_face[tid.xy] = trace_clouds(p.camera.xyz, dir, p.layer.z * 1000.0, 0.5, true, p, atmo,
			shape_noise, detail_noise, weather, linear_repeat, transmittance_lut,
			multiscatter_lut, skyview_lut, linear_clamp, hit);
}
