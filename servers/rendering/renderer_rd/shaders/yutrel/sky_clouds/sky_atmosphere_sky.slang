import common;
import sky_atmosphere_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(2, 0)]] Texture2D<float4> transmittance_lut;
[[vk::binding(3, 0)]] Texture2D<float4> multiscatter_lut;
[[vk::binding(4, 0)]] Texture2D<float4> skyview_lut;
[[vk::binding(5, 0)]] SamplerState linear_clamp;
[[vk::binding(6, 0)]] SamplerState skyview_sampler;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

struct SkyTargets
{
	float4 color : SV_Target0;
	float4 velocity : SV_Target1;
};

[shader("fragment")]
[earlydepthstencil]
SkyTargets fragment_main(float4 position : SV_Position)
{
	SkyTargets result;
	result.velocity = float4(0.0);

	float3 ray = -frame.camera_forward.xyz;
	if (frame.camera_forward.w == 0.0)
	{
		float3 world = reconstruct_world_position(position.xy, 0.5, frame);
		ray = normalize_or(world - frame.camera_position.xyz, ray);
		result.velocity = float4(motion_vector(mul_4x4(frame.unjittered_view_projection, float4(ray, 0.0)),
				mul_4x4(frame.prev_unjittered_view_projection, float4(ray, 0.0))), 0.0, 0.0);
	}

	float view_height = atmo.ap_control_params.z;
	float3 cam_pos = float3(0.0, view_height, 0.0);
	float top_r = atmo.ozone_tent_and_planet.z;
	float bottom_r = atmo.ozone_tent_and_planet.y;

	float3 sky_lum = float3(0.0);
	if (view_height < top_r * 1.000002)
	{
		bool intersect_ground = ray_sphere_intersect_nearest(cam_pos, ray, bottom_r) >= 0.0;
		float2 uv = skyview_dir_to_uv(ray, view_height, intersect_ground, atmo);
		sky_lum = skyview_lut.SampleLevel(skyview_sampler, uv, 0.0).rgb;
	}
	else
	{
		// Above atmosphere fallback: direct raymarch to top boundary.
		float3 march_pos = cam_pos;
		if (move_to_top_atmosphere(march_pos, ray, top_r))
		{
			ScatteringIntegration ss = integrate_single_scattering(
				march_pos, ray, 9000000.0,
				false, true, true, true, 8.0, 32.0, 1.0 / 150.0,
				atmo.sun_direction_cos_half.xyz,
				atmo.sun_illuminance_disc.xyz * atmo.sky_luminance_intensity.xyz,
				1.0,
				atmo, transmittance_lut, multiscatter_lut, linear_clamp
			);
			sky_lum = ss.luminance;
		}
	}

	float3 sun_disc = evaluate_sun_disc(cam_pos, ray, atmo, transmittance_lut, linear_clamp);
	float3 total = (sky_lum + sun_disc) * atmo.sky_luminance_intensity.w;
	result.color = float4(clamp(sanitize_finite(total), 0.0, 65504.0), 1.0);
	return result;
}
