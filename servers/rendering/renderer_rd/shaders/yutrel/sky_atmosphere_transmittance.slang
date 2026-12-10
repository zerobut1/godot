import common;
import sky_atmosphere_common;

[[vk::binding(0, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> transmittance_out;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	uint width, height;
	transmittance_out.GetDimensions(width, height);
	if (tid.x >= width || tid.y >= height)
	{
		return;
	}

	float2 uv = (float2(tid.xy) + 0.5) * atmo.transmittance_size_inv.zw;
	float bottom_r = atmo.ozone_tent_and_planet.y;
	float top_r = atmo.ozone_tent_and_planet.z;

	float view_height;
	float view_zenith_cos;
	uv_to_transmittance_params(uv, bottom_r, top_r, view_height, view_zenith_cos);

	float sin_zenith = sqrt(max(0.0, 1.0 - view_zenith_cos * view_zenith_cos));
	float3 pos = float3(0.0, view_height, 0.0);
	float3 dir = float3(0.0, view_zenith_cos, sin_zenith);

	float t_max = ray_sphere_intersect_nearest(pos, dir, top_r);
	float3 optical_depth = float3(0.0);
	if (t_max > 0.0)
	{
		const uint STEPS = 40;
		float dt = t_max / float(STEPS);
		for (uint i = 0; i < STEPS; ++i)
		{
			float t = (float(i) + 0.3) * dt;
			float3 P = pos + dir * t;
			AtmosphereMedium med = sample_atmosphere_medium(P, atmo);
			optical_depth += med.extinction * dt;
		}
	}

	float3 transmittance = exp(-optical_depth);
	transmittance_out[tid.xy] = float4(encode_transmittance(sanitize_finite(transmittance)), 1.0);
}
