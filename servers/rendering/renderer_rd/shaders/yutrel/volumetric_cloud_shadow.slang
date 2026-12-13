import volumetric_cloud_shadow_common;
import sky_atmosphere_common;
import volumetric_cloud_common;

[[vk::binding(0, 0)]] ConstantBuffer<VolumetricCloudParams> clouds;
[[vk::binding(1, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(2, 0)]] Texture3D<float4> shape_noise;
[[vk::binding(3, 0)]] Texture3D<float4> detail_noise;
[[vk::binding(4, 0)]] Texture2D<float4> weather;
[[vk::binding(5, 0)]] SamplerState linear_repeat;
[[vk::binding(6, 0)]] [[vk::image_format("rg16f")]] RWTexture2D<float2> shadow_map;
[[vk::push_constant]] ConstantBuffer<CloudShadowProjection> projection;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	uint w, h;
	shadow_map.GetDimensions(w, h);
	if (tid.x >= w || tid.y >= h)
		return;

	float2 offset = (float2(tid.xy) + 0.5) / float2(w, h) - 0.5;
	float2 xz = projection.footprint.xy + offset / projection.footprint.z;
	float3 origin = float3(xz.x, min(0.0, projection.slope_layer.z), xz.y);
	// Deterministic IGN per shadow texel eliminates grazing-sun step banding.
	float jitter = frac(52.9829189 * frac(dot(float2(tid.xy), float2(0.06711056, 0.00583715))));
	shadow_map[tid.xy] = cloud_shadow(origin, jitter, clouds, atmo, shape_noise, detail_noise, weather, linear_repeat);
}
