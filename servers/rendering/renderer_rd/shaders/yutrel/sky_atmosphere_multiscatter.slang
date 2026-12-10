import common;
import sky_atmosphere_common;

[[vk::binding(0, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(1, 0)]] Texture2D<float4> transmittance_lut;
[[vk::binding(2, 0)]] SamplerState linear_clamp;
[[vk::binding(3, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> multiscatter_out;

groupshared float3 gs_luminance[64];
groupshared float3 gs_fms[64];

// 64-direction Fibonacci sphere uniform sampling (UE 5.8.4 high-quality multi-scattering).
float3 fibonacci_sphere_dir(uint index, uint count)
{
	const float golden_angle = 2.39996322972865332;
	float y = 1.0 - (2.0 * (float(index) + 0.5)) / float(count);
	float r = sqrt(max(0.0, 1.0 - y * y));
	float theta = golden_angle * float(index);
	return float3(cos(theta) * r, y, sin(theta) * r);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 group_id : SV_GroupID, uint group_index : SV_GroupIndex)
{
	uint width, height;
	multiscatter_out.GetDimensions(width, height);
	if (group_id.x >= width || group_id.y >= height)
	{
		return;
	}

	float2 uv = (float2(group_id.xy) + 0.5) * atmo.multiscatter_size_inv.zw;
	float2 unit_uv = saturate(from_sub_uvs_to_unit(uv, atmo.multiscatter_size_inv));

	float bottom_r = atmo.ozone_tent_and_planet.y;
	float top_r = atmo.ozone_tent_and_planet.z;
	float cos_sun = unit_uv.x * 2.0 - 1.0;
	float sin_sun = sqrt(max(0.0, 1.0 - cos_sun * cos_sun));
	float3 sun_dir = float3(0.0, cos_sun, sin_sun);

	float view_height = bottom_r + max(unit_uv.y * (top_r - bottom_r), SKY_PLANET_RADIUS_OFFSET);
	float3 pos = float3(0.0, view_height, 0.0);
	float3 dir = fibonacci_sphere_dir(group_index, 64);

	ScatteringIntegration r = integrate_single_scattering(
		pos, dir, 9000000.0,
		true,  // include ground albedo bounce
		false, // isotropic phase
		false, // do not read multiscatter LUT while building it
		false, 20.0, 20.0, 0.0,
		sun_dir, float3(1.0), 1.0,
		atmo, transmittance_lut, transmittance_lut, linear_clamp
	);

	gs_luminance[group_index] = sanitize_finite(r.luminance);
	gs_fms[group_index] = sanitize_finite(r.multi_scat_as_1);
	GroupMemoryBarrierWithGroupSync();

	[unroll]
	for (uint stride = 32; stride > 0; stride >>= 1)
	{
		if (group_index < stride)
		{
			gs_luminance[group_index] += gs_luminance[group_index + stride];
			gs_fms[group_index] += gs_fms[group_index + stride];
		}
		GroupMemoryBarrierWithGroupSync();
	}

	if (group_index == 0)
	{
		// Integral over sphere * isotropic phase = (4*PI / 64) * (1 / (4*PI)) = 1 / 64.
		float3 L_2nd = gs_luminance[0] * (1.0 / 64.0);
		float3 f_ms = min(gs_fms[0] * (1.0 / 64.0), float3(0.99));
		float3 psi = L_2nd / max(float3(1.0) - f_ms, float3(0.001));
		float3 out_val = clamp(sanitize_finite(psi * atmo.ozone_tent_and_planet.w), 0.0, 65504.0);
		multiscatter_out[group_id.xy] = float4(out_val, 1.0);
	}
}
