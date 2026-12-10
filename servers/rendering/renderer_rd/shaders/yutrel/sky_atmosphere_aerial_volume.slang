import common;
import sky_atmosphere_common;

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> frame;
[[vk::binding(1, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(2, 0)]] Texture2D<float4> transmittance_lut;
[[vk::binding(3, 0)]] Texture2D<float4> multiscatter_lut;
[[vk::binding(4, 0)]] SamplerState linear_clamp;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> ap_volume_out;

[shader("compute")]
[numthreads(4, 4, 4)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	uint w, h, d;
	ap_volume_out.GetDimensions(w, h, d);
	if (tid.x >= w || tid.y >= h || tid.z >= d)
	{
		return;
	}

	if (atmo.ap_control_params.y <= 0.0)
	{
		ap_volume_out[tid] = float4(0.0, 0.0, 0.0, 1.0);
		return;
	}

	float2 uv = (float2(tid.xy) + 0.5) * atmo.ap_size_inv.zw;
	float2 vp_size = 1.0 / max(frame.inv_viewport_size, float2(1e-6));
	float2 pixel = frame.viewport_origin + uv * vp_size;

	float3 world_dir = -frame.camera_forward.xyz;
	if (frame.camera_forward.w == 0.0)
	{
		float3 world_pt = reconstruct_world_position(pixel, 0.5, frame);
		world_dir = normalize_or(world_pt - frame.camera_position.xyz, world_dir);
	}

	// UE 5.8.4 squared slice distribution.
	float slice_norm = (float(tid.z) + 0.5) * atmo.ap_depth_params.y;
	float slice_idx = slice_norm * slice_norm * atmo.ap_depth_params.x;
	float t_max = slice_idx * atmo.ap_depth_params.z;

	float start_depth_km = atmo.ap_control_params.x;
	float3 cam_pos = float3(0.0, atmo.ap_control_params.z, 0.0);
	float3 ray_start = cam_pos + world_dir * start_depth_km;
	float bottom_r = atmo.ozone_tent_and_planet.y;
	float top_r = atmo.ozone_tent_and_planet.z;

	// Clamp voxels that fall below ground to planet surface (matching UE 5.8.4 AP volume handling).
	float3 voxel_pos = ray_start + world_dir * t_max;
	if (length(voxel_pos) < bottom_r)
	{
		voxel_pos = normalize(voxel_pos) * (bottom_r + SKY_PLANET_RADIUS_OFFSET);
		world_dir = normalize_or(voxel_pos - cam_pos, world_dir);
		ray_start = cam_pos + world_dir * start_depth_km;
		t_max = max(0.0, length(voxel_pos - ray_start));
	}

	if (length(ray_start) >= top_r)
	{
		float3 prev_start = ray_start;
		if (!move_to_top_atmosphere(ray_start, world_dir, top_r))
		{
			ap_volume_out[tid] = float4(0.0, 0.0, 0.0, 1.0);
			return;
		}
		float dist_to_top = length(ray_start - prev_start);
		if (t_max < dist_to_top)
		{
			ap_volume_out[tid] = float4(0.0, 0.0, 0.0, 1.0);
			return;
		}
		t_max = max(0.0, t_max - dist_to_top);
	}

	float steps = clamp((float(tid.z) + 1.0) * 1.5, 2.0, 24.0);
	ScatteringIntegration ss = integrate_single_scattering(
		ray_start, world_dir, t_max,
		false, // no virtual planet ground surface in aerial perspective volume
		true,  // Mie + Rayleigh phase
		true,  // multi-scattering LUT
		false, steps, steps, 0.0,
		atmo.sun_direction_cos_half.xyz,
		atmo.sun_illuminance_disc.xyz * atmo.sky_luminance_intensity.xyz,
		atmo.ap_control_params.y, // aerial_perspective_view_distance_scale
		atmo, transmittance_lut, multiscatter_lut, linear_clamp
	);

	float mean_transmittance = dot(ss.transmittance, float3(1.0 / 3.0));
	float3 lum = clamp(sanitize_finite(ss.luminance * atmo.sky_luminance_intensity.w), 0.0, 65504.0);
	ap_volume_out[tid] = float4(lum, saturate(mean_transmittance));
}
