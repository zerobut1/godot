import common;
import ibl_common;
import sky_atmosphere_common;

[[vk::binding(0, 0)]] ConstantBuffer<SkyAtmosphereParams> atmo;
[[vk::binding(1, 0)]] Texture2D<float4> skyview_lut;
[[vk::binding(2, 0)]] Texture2D<float4> transmittance_lut;
[[vk::binding(3, 0)]] SamplerState skyview_sampler;
[[vk::binding(4, 0)]] SamplerState linear_clamp;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> cube_face;

struct CubeBakeParams
{
	uint face;
	uint size;
};
[[vk::push_constant]] ConstantBuffer<CubeBakeParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void compute_main(uint3 tid : SV_DispatchThreadID)
{
	if (tid.x >= params.size || tid.y >= params.size)
	{
		return;
	}

	float2 face_uv = (float2(tid.xy) + 0.5) * (2.0 / float(params.size)) - 1.0;
	float3 dir = normalize(cube_direction(params.face, face_uv));

	// Bake distant sky radiance WITHOUT the sharp sun disc (matching UE 5.8.4 SkyLight
	// to avoid SH3 ringing and specular reflection fireflies).
	float view_height = atmo.ap_control_params.z;
	float3 world_pos = float3(0.0, view_height, 0.0);
	float bottom_r = atmo.ozone_tent_and_planet.y;
	bool intersect_ground = ray_sphere_intersect_nearest(world_pos, dir, bottom_r) >= 0.0;
	float2 uv = skyview_dir_to_uv(dir, view_height, intersect_ground, atmo);
	float4 sky_sample = skyview_lut.SampleLevel(skyview_sampler, uv, 0.0);
	float3 color = sky_sample.rgb;

	// For lower hemisphere rays in the IBL cubemap, add physical Lambertian planet ground bounce
	// attenuated by atmospheric transmittance so underside ambient & reflections are realistic.
	if (intersect_ground)
	{
		float3 sun_dir = atmo.sun_direction_cos_half.xyz;
		float ndotl = saturate(sun_dir.y);
		if (ndotl > 0.0)
		{
			float3 t_sun = sample_transmittance_lut(bottom_r + SKY_PLANET_RADIUS_OFFSET, sun_dir.y, atmo, transmittance_lut, linear_clamp);
			float3 ground_lit = atmo.ground_albedo_altitude.xyz * atmo.sun_illuminance_disc.xyz * atmo.sky_luminance_intensity.xyz * t_sun * (ndotl / SKY_PI);
			color += sky_sample.a * ground_lit;
		}
	}

	cube_face[tid.xy] = float4(clamp(sanitize_finite(color), 0.0, 65504.0), 1.0);
}
