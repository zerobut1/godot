import common;
import sky_atmosphere_common;

[[vk::binding(0, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(1, 0)]] Texture2D<float4> transmittance_lut;
[[vk::binding(2, 0)]] Texture2D<float4> multiscatter_lut;
[[vk::binding(3, 0)]] SamplerState linear_clamp;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> skyview_out;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	uint width, height;
	skyview_out.GetDimensions(width, height);
	if (tid.x >= width || tid.y >= height)
	{
		return;
	}

	float2 uv = (float2(tid.xy) + 0.5) * atmo.skyview_size_inv.zw;
	float view_height = atmo.ap_control_params.z; // bottom_radius_km + camera_altitude_km
	float3 world_pos = float3(0.0, view_height, 0.0);
	float3 world_dir = skyview_uv_to_dir(uv, view_height, atmo);

	if (!move_to_top_atmosphere(world_pos, world_dir, atmo.ozone_tent_and_planet.z))
	{
		skyview_out[tid.xy] = float4(0.0, 0.0, 0.0, 1.0);
		return;
	}

	ScatteringIntegration ss = integrate_single_scattering(
		world_pos, world_dir, 9000000.0,
		false, // Matches UE 5.8.4 RenderSkyViewLutCS (Ground = false): clean dark horizon silhouette + atmospheric haze
		true,  // Mie + Rayleigh phase
		true,  // multi-scattering LUT
		true,  // variable quadratic step distribution
		8.0, 32.0, 1.0 / 150.0,
		atmo.sun_direction_cos_half.xyz,
		atmo.sun_illuminance_disc.xyz * atmo.sky_luminance_intensity.xyz,
		1.0,
		atmo, transmittance_lut, multiscatter_lut, linear_clamp
	);

	float mean_transmittance = dot(ss.transmittance, float3(1.0 / 3.0));
	float3 lum = clamp(sanitize_finite(ss.luminance), 0.0, 65504.0);
	skyview_out[tid.xy] = float4(lum, saturate(mean_transmittance));
}
