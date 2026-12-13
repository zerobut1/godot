import common;
import volumetric_cloud_view;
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
[[vk::binding(10, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(11, 0)]] Texture2D<float> scene_depth;
[[vk::binding(12, 0)]] Texture2D<float4> stbn;
[[vk::binding(13, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> out_clouds;
[[vk::binding(14, 0)]] [[vk::image_format("r32f")]] RWTexture2D<float> out_hit_m;
[[vk::push_constant]] ConstantBuffer<CloudViewParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (any(tid.xy >= params.trace_size))
		return;

	uint2 origin = uint2(frame.viewport_origin);
	float depth;
	uint2 pixel = cloud_trace_pixel(tid.xy, origin, params, scene_depth, depth);
	CloudRay ray = cloud_view_ray(float2(pixel + origin) + 0.5, depth, frame);
	uint2 noise_pixel = tid.xy & 127u;
	noise_pixel.y += (params.noise_frame & 63u) << 7u;
	float jitter = (stbn.Load(int3(noise_pixel, 0)).r * 255.0 + 0.5) / 256.0;
	float hit_m;
	float4 result = trace_clouds(ray.origin, ray.dir, ray.opaque_m, jitter, false, clouds, atmo,
			shape_noise, detail_noise, weather, linear_repeat, transmittance_lut,
			multiscatter_lut, skyview_lut, linear_clamp, hit_m);
	result.rgb = min(result.rgb * atmo.sky_luminance_intensity.w, 65504.0);
	out_clouds[tid.xy] = result;
	out_hit_m[tid.xy] = hit_m;
}
