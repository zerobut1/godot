import common;

public static const float SKY_PI = 3.14159265358979323846;
public static const float SKY_PLANET_RADIUS_OFFSET = 0.001; // 1 meter in km
public static const float SKY_M_TO_KM = 0.001;

// Must match SkyAtmosphereGPUParams in sky_atmosphere_pass.h (240 bytes, 15 x float4).
public struct SkyAtmosphereParams
{
	public float4 rayleigh_scattering_density; // xyz = rayleigh_scattering (1/km), w = -1/H_R
	public float4 mie_scattering_density;      // xyz = mie_scattering (1/km), w = -1/H_M
	public float4 mie_extinction_phase;        // xyz = mie_extinction (1/km), w = mie_anisotropy (g)
	public float4 ozone_absorption_center;     // xyz = ozone_absorption (1/km), w = tent_center_km
	public float4 ozone_tent_and_planet;       // x = 1/tent_width_km, y = bottom_radius_km, z = top_radius_km, w = multi_scattering_factor
	public float4 ground_albedo_altitude;      // xyz = ground_albedo (linear), w = camera_altitude_km (>= 0.001)
	public float4 sky_luminance_intensity;     // xyz = sky_luminance_factor (linear), w = sky_intensity
	public float4 sun_direction_cos_half;      // xyz = dir TO sun (Y-up world), w = cos(half_apex_angle)
	public float4 sun_illuminance_disc;        // xyz = sun outer-space illuminance, w = sun_disc_luminance_scale
	public float4 transmittance_size_inv;      // xy = size, zw = 1/size
	public float4 multiscatter_size_inv;       // xy = size, zw = 1/size
	public float4 skyview_size_inv;            // xy = size, zw = 1/size
	public float4 ap_size_inv;                 // xy = (W, H), zw = (1/W, 1/H)
	public float4 ap_depth_params;             // x = D, y = 1/D, z = slice_len_km, w = 1/slice_len_km
	public float4 ap_control_params;           // x = start_depth_km, y = view_dist_scale, z = camera_planet_y_km, w = sun_disc_enabled
};

public struct AtmosphereMedium
{
	public float3 scattering_ray;
	public float3 scattering_mie;
	public float3 scattering;
	public float3 extinction;
};

public float from_unit_to_sub_uv(float u, float res, float inv_res)
{
	return u * ((res - 1.0) * inv_res) + 0.5 * inv_res;
}

public float from_sub_uv_to_unit(float u, float res, float inv_res)
{
	return (u - 0.5 * inv_res) * (res / max(res - 1.0, 1.0));
}

public float2 from_unit_to_sub_uvs(float2 uv, float4 size_and_inv)
{
	return float2(
		from_unit_to_sub_uv(uv.x, size_and_inv.x, size_and_inv.z),
		from_unit_to_sub_uv(uv.y, size_and_inv.y, size_and_inv.w)
	);
}

public float2 from_sub_uvs_to_unit(float2 uv, float4 size_and_inv)
{
	return float2(
		from_sub_uv_to_unit(uv.x, size_and_inv.x, size_and_inv.z),
		from_sub_uv_to_unit(uv.y, size_and_inv.y, size_and_inv.w)
	);
}

public float2 ray_sphere_intersect(float3 ro, float3 rd, float radius)
{
	float b = dot(ro, rd);
	float c = dot(ro, ro) - radius * radius;
	float disc = b * b - c;
	if (disc < 0.0)
	{
		return float2(-1.0, -1.0);
	}
	float s = sqrt(disc);
	return float2(-b - s, -b + s);
}

public float ray_sphere_intersect_nearest(float3 ro, float3 rd, float radius)
{
	float2 sol = ray_sphere_intersect(ro, rd, radius);
	if (sol.x < 0.0 && sol.y < 0.0)
	{
		return -1.0;
	}
	if (sol.x < 0.0)
	{
		return max(0.0, sol.y);
	}
	if (sol.y < 0.0)
	{
		return max(0.0, sol.x);
	}
	return max(0.0, min(sol.x, sol.y));
}

public bool move_to_top_atmosphere(inout float3 pos, float3 dir, float top_radius)
{
	float view_height = length(pos);
	if (view_height > top_radius)
	{
		float t_top = ray_sphere_intersect_nearest(pos, dir, top_radius);
		if (t_top >= 0.0)
		{
			float3 up = pos / view_height;
			pos = pos + dir * t_top - up * SKY_PLANET_RADIUS_OFFSET;
		}
		else
		{
			return false;
		}
	}
	return true;
}

public AtmosphereMedium sample_atmosphere_medium(float3 pos_km, SkyAtmosphereParams p)
{
	float bottom_r = p.ozone_tent_and_planet.y;
	float h = max(0.0, length(pos_km) - bottom_r);

	float density_ray = exp(p.rayleigh_scattering_density.w * h);
	float density_mie = exp(p.mie_scattering_density.w * h);
	float density_ozo = max(0.0, 1.0 - abs(h - p.ozone_absorption_center.w) * p.ozone_tent_and_planet.x);

	AtmosphereMedium m;
	m.scattering_ray = density_ray * p.rayleigh_scattering_density.xyz;
	m.scattering_mie = density_mie * p.mie_scattering_density.xyz;
	float3 extinction_mie = density_mie * p.mie_extinction_phase.xyz;
	float3 absorption_ozo = density_ozo * p.ozone_absorption_center.xyz;

	m.scattering = m.scattering_ray + m.scattering_mie;
	m.extinction = m.scattering_ray + extinction_mie + absorption_ozo;
	return m;
}

public float rayleigh_phase(float cos_theta)
{
	return (3.0 / (16.0 * SKY_PI)) * (1.0 + cos_theta * cos_theta);
}

// Forward scattering peaks when cos_theta = dot(light_dir, view_dir) = +1.
public float hg_phase(float g, float cos_theta)
{
	float g2 = g * g;
	float denom = max(1.0 + g2 - 2.0 * g * cos_theta, 1e-4);
	return (1.0 - g2) / (4.0 * SKY_PI * denom * sqrt(denom));
}

// Bruneton 2017 / UE 5.8.4 Transmittance LUT parameterization.
public void uv_to_transmittance_params(float2 uv, float bottom_r, float top_r, out float view_height, out float view_zenith_cos)
{
	float H = sqrt(max(0.0, top_r * top_r - bottom_r * bottom_r));
	float rho = H * uv.y;
	view_height = sqrt(rho * rho + bottom_r * bottom_r);

	float d_min = top_r - view_height;
	float d_max = rho + H;
	float d = d_min + uv.x * (d_max - d_min);
	view_zenith_cos = (d <= 0.0) ? 1.0 : (H * H - rho * rho - d * d) / (2.0 * view_height * d);
	view_zenith_cos = clamp(view_zenith_cos, -1.0, 1.0);
}

public float2 transmittance_params_to_uv(float view_height, float view_zenith_cos, float bottom_r, float top_r)
{
	float H = sqrt(max(0.0, top_r * top_r - bottom_r * bottom_r));
	float rho = sqrt(max(0.0, view_height * view_height - bottom_r * bottom_r));

	float disc = view_height * view_height * (view_zenith_cos * view_zenith_cos - 1.0) + top_r * top_r;
	float d = max(0.0, -view_height * view_zenith_cos + sqrt(max(0.0, disc)));

	float d_min = top_r - view_height;
	float d_max = rho + H;
	float x_mu = (d_max > d_min) ? saturate((d - d_min) / (d_max - d_min)) : 0.0;
	float x_r = (H > 0.0) ? saturate(rho / H) : 0.0;
	return float2(x_mu, x_r);
}

public float3 encode_transmittance(float3 t)
{
	return sqrt(max(t, 0.0));
}

public float3 decode_transmittance(float3 t)
{
	return t * t;
}

public float3 sample_transmittance_lut(
	float view_height, float view_zenith_cos, SkyAtmosphereParams p,
	Texture2D<float4> transmittance_lut, SamplerState linear_clamp)
{
	float bottom_r = p.ozone_tent_and_planet.y;
	float top_r = p.ozone_tent_and_planet.z;
	float2 uv = transmittance_params_to_uv(clamp(view_height, bottom_r, top_r), view_zenith_cos, bottom_r, top_r);
	float3 enc = transmittance_lut.SampleLevel(linear_clamp, uv, 0.0).rgb;
	return decode_transmittance(enc);
}

public float3 get_atmosphere_transmittance(
	float3 pos_km, float3 dir, SkyAtmosphereParams p,
	Texture2D<float4> transmittance_lut, SamplerState linear_clamp)
{
	float bottom_r = p.ozone_tent_and_planet.y;
	float2 sol = ray_sphere_intersect(pos_km, dir, bottom_r);
	if (sol.x > 0.0 || sol.y > 0.0)
	{
		return float3(0.0);
	}
	float h = length(pos_km);
	float cos_zenith = dot(dir, pos_km / max(h, 1e-6));
	return sample_transmittance_lut(h, cos_zenith, p, transmittance_lut, linear_clamp);
}

public float3 sample_multiscattering_lut(
	float3 pos_km, float sun_zenith_cos, SkyAtmosphereParams p,
	Texture2D<float4> multiscatter_lut, SamplerState linear_clamp)
{
	float bottom_r = p.ozone_tent_and_planet.y;
	float top_r = p.ozone_tent_and_planet.z;
	float2 unit_uv = saturate(float2(
		sun_zenith_cos * 0.5 + 0.5,
		(length(pos_km) - bottom_r) / max(top_r - bottom_r, 1e-4)
	));
	float2 uv = from_unit_to_sub_uvs(unit_uv, p.multiscatter_size_inv);
	return multiscatter_lut.SampleLevel(linear_clamp, uv, 0.0).rgb;
}

// Hillaire 2020 Y-up Sky-View LUT mapping.
// U wraps seamlessly across azimuth [-PI, PI] via repeat-U sampler; V uses non-linear horizon density with sub-UV clamp.
public float3 skyview_uv_to_dir(float2 pixel_uv, float view_height, SkyAtmosphereParams p)
{
	float bottom_r = p.ozone_tent_and_planet.y;
	float v_unit = saturate(from_sub_uv_to_unit(pixel_uv.y, p.skyview_size_inv.y, p.skyview_size_inv.w));

	float v_horizon = sqrt(max(0.0, view_height * view_height - bottom_r * bottom_r));
	float cos_beta = clamp(v_horizon / max(view_height, 1e-6), -1.0, 1.0);
	float beta = acos(cos_beta);
	float zenith_horizon_angle = SKY_PI - beta;

	float zenith_angle;
	if (v_unit < 0.5)
	{
		float coord = 1.0 - 2.0 * v_unit;
		zenith_angle = zenith_horizon_angle * (1.0 - coord * coord);
	}
	else
	{
		float coord = 2.0 * v_unit - 1.0;
		zenith_angle = zenith_horizon_angle + beta * (coord * coord);
	}

	float cos_zenith = cos(zenith_angle);
	float sin_zenith = sqrt(max(0.0, 1.0 - cos_zenith * cos_zenith));
	float azimuth = pixel_uv.x * (2.0 * SKY_PI) - SKY_PI;

	return float3(sin_zenith * cos(azimuth), cos_zenith, sin_zenith * sin(azimuth));
}

public float2 skyview_dir_to_uv(float3 dir, float view_height, bool intersect_ground, SkyAtmosphereParams p)
{
	float bottom_r = p.ozone_tent_and_planet.y;
	float v_horizon = sqrt(max(0.0, view_height * view_height - bottom_r * bottom_r));
	float cos_beta = clamp(v_horizon / max(view_height, 1e-6), -1.0, 1.0);
	float beta = acos(cos_beta);
	float zenith_horizon_angle = SKY_PI - beta;
	float zenith_angle = acos(clamp(dir.y, -1.0, 1.0));

	float v_unit;
	if (!intersect_ground)
	{
		float coord = saturate(zenith_angle / max(zenith_horizon_angle, 1e-5));
		coord = 1.0 - sqrt(max(0.0, 1.0 - coord));
		v_unit = coord * 0.5;
	}
	else
	{
		float coord = saturate((zenith_angle - zenith_horizon_angle) / max(beta, 1e-5));
		coord = sqrt(coord);
		v_unit = coord * 0.5 + 0.5;
	}

	float u = (atan2(dir.z, dir.x) + SKY_PI) / (2.0 * SKY_PI);
	float v = from_unit_to_sub_uv(v_unit, p.skyview_size_inv.y, p.skyview_size_inv.w);
	return float2(u, v);
}

public struct ScatteringIntegration
{
	public float3 luminance;
	public float3 transmittance;
	public float3 multi_scat_as_1;
};

public ScatteringIntegration integrate_single_scattering(
	float3 world_pos_km,
	float3 world_dir,
	float t_max_limit,
	bool include_ground,
	bool use_mie_ray_phase,
	bool use_multiscattering,
	bool variable_steps,
	float step_count_min,
	float step_count_max,
	float dist_to_max_inv,
	float3 sun_dir,
	float3 sun_illuminance,
	float distance_scale,
	SkyAtmosphereParams p,
	Texture2D<float4> transmittance_lut,
	Texture2D<float4> multiscatter_lut,
	SamplerState linear_clamp)
{
	ScatteringIntegration result;
	result.luminance = float3(0.0);
	result.transmittance = float3(1.0);
	result.multi_scat_as_1 = float3(0.0);

	float bottom_r = p.ozone_tent_and_planet.y;
	float top_r = p.ozone_tent_and_planet.z;
	if (dot(world_pos_km, world_pos_km) <= bottom_r * bottom_r * 0.999999)
	{
		return result;
	}

	float2 sol_b = ray_sphere_intersect(world_pos_km, world_dir, bottom_r);
	float2 sol_t = ray_sphere_intersect(world_pos_km, world_dir, top_r);

	bool no_bot = sol_b.x < 0.0 && sol_b.y < 0.0;
	bool no_top = sol_t.x < 0.0 && sol_t.y < 0.0;
	if (no_top)
	{
		return result;
	}

	float t_bottom = -1.0;
	float t_max = 0.0;
	if (no_bot)
	{
		t_max = max(sol_t.x, sol_t.y);
	}
	else
	{
		t_bottom = (sol_b.x >= 0.0) ? sol_b.x : max(0.0, sol_b.y);
		t_max = t_bottom;
	}

	bool hit_ground = (!no_bot && t_bottom >= 0.0 && t_bottom <= t_max_limit);
	t_max = min(t_max, t_max_limit);
	if (t_max <= 0.0)
	{
		return result;
	}

	float sample_count = step_count_min;
	float sample_count_floor = step_count_min;
	float t_max_floor = t_max;
	if (variable_steps)
	{
		sample_count = lerp(step_count_min, step_count_max, saturate(t_max * dist_to_max_inv));
		sample_count_floor = floor(sample_count);
		t_max_floor = t_max * sample_count_floor / max(sample_count, 1.0);
	}
	float dt = t_max / max(sample_count, 1.0);

	const float uniform_phase = 1.0 / (4.0 * SKY_PI);
	float cos_theta = dot(sun_dir, world_dir);
	float mie_phase_val = hg_phase(p.mie_extinction_phase.w, cos_theta);
	float ray_phase_val = rayleigh_phase(cos_theta);

	float3 L = float3(0.0);
	float3 throughput = float3(1.0);
	float3 multi_scat_as_1 = float3(0.0);

	const float sample_offset = 0.3;
	for (float i = 0.0; i < sample_count; i += 1.0)
	{
		float t;
		if (variable_steps)
		{
			float t0 = i / max(sample_count_floor, 1.0);
			float t1 = (i + 1.0) / max(sample_count_floor, 1.0);
			t0 = t0 * t0;
			t1 = t1 * t1;
			t0 = t_max_floor * t0;
			t1 = (t1 > 1.0) ? t_max : (t_max_floor * t1);
			t = t0 + (t1 - t0) * sample_offset;
			dt = t1 - t0;
		}
		else
		{
			t = t_max * (i + sample_offset) / max(sample_count, 1.0);
		}

		float3 P = world_pos_km + t * world_dir;
		float p_height = length(P);
		float3 up = P / max(p_height, 1e-6);

		AtmosphereMedium med = sample_atmosphere_medium(P, p);
		float3 sample_optical_depth = med.extinction * (dt * distance_scale);
		float3 sample_transmittance = exp(-sample_optical_depth);

		float sun_zenith_cos = dot(sun_dir, up);
		float3 transmittance_to_sun = sample_transmittance_lut(p_height, sun_zenith_cos, p, transmittance_lut, linear_clamp);

		float3 phase_times_scattering;
		if (use_mie_ray_phase)
		{
			phase_times_scattering = med.scattering_mie * mie_phase_val + med.scattering_ray * ray_phase_val;
		}
		else
		{
			phase_times_scattering = med.scattering * uniform_phase;
		}

		float3 multi_scattered = float3(0.0);
		if (use_multiscattering)
		{
			multi_scattered = sample_multiscattering_lut(P, sun_zenith_cos, p, multiscatter_lut, linear_clamp);
		}

		// Virtual planet shadow test (lift origin by 1m along up to prevent ground-level self-shadowing).
		float t_planet = ray_sphere_intersect_nearest(P + up * SKY_PLANET_RADIUS_OFFSET, sun_dir, bottom_r);
		float planet_shadow = (t_planet >= 0.0) ? 0.0 : 1.0;

		float3 S = sun_illuminance * (planet_shadow * transmittance_to_sun * phase_times_scattering + multi_scattered * med.scattering);

		float3 safe_ext = max(med.extinction, float3(1e-9));
		// Frostbite analytical segment integration (eliminates step-size energy error).
		float3 ms_int = (med.scattering - med.scattering * sample_transmittance) / safe_ext;
		multi_scat_as_1 += throughput * ms_int;

		float3 s_int = (S - S * sample_transmittance) / safe_ext;
		L += throughput * s_int;
		throughput *= sample_transmittance;
	}

	if (include_ground && hit_ground)
	{
		float3 P = world_pos_km + t_bottom * world_dir;
		float p_height = length(P);
		float3 up = P / max(p_height, 1e-6);
		float sun_zenith_cos = dot(sun_dir, up);
		float3 transmittance_to_sun = sample_transmittance_lut(p_height, sun_zenith_cos, p, transmittance_lut, linear_clamp);
		float ndotl = saturate(dot(up, sun_dir));
		float3 ground_albedo = p.ground_albedo_altitude.xyz;
		// Matches UE 5.8.4 SkyAtmosphere.usf:826 exact planet ground bounce.
		L += throughput * ground_albedo * (sun_illuminance * transmittance_to_sun * (ndotl / SKY_PI));
	}

	result.luminance = L;
	result.transmittance = throughput;
	result.multi_scat_as_1 = multi_scat_as_1;
	return result;
}

// Reusable Aerial Perspective Volume sampling helper (also consumed by Phase 2B-2 FogPass).
public float4 sample_aerial_perspective(
	float2 viewport_uv,
	float view_distance_km,
	SkyAtmosphereParams p,
	Texture3D<float4> ap_volume,
	SamplerState linear_clamp)
{
	float start_depth_km = p.ap_control_params.x;
	float t_depth = max(0.0, view_distance_km - start_depth_km);
	if (t_depth <= 0.0 || p.ap_control_params.y <= 0.0)
	{
		return float4(0.0, 0.0, 0.0, 1.0);
	}

	float depth_res = p.ap_depth_params.x;
	float depth_res_inv = p.ap_depth_params.y;
	float slice_len_inv = p.ap_depth_params.w;

	float linear_slice = t_depth * slice_len_inv;
	float linear_w = linear_slice * depth_res_inv;
	float non_lin_w = sqrt(saturate(linear_w));
	float non_lin_slice = non_lin_w * depth_res;

	const float half_slice_depth = 0.7071067811865475; // sqrt(0.5)
	float weight = 1.0;
	if (non_lin_slice < half_slice_depth)
	{
		weight = saturate(non_lin_slice * non_lin_slice * 2.0);
	}
	// Smooth 10cm near fade-out to avoid discontinuity at start_depth_km.
	weight *= saturate(t_depth * 10000.0);

	float3 uvw = float3(saturate(viewport_uv), non_lin_w);
	float4 ap = ap_volume.SampleLevel(linear_clamp, uvw, 0.0);
	ap.rgb *= weight;
	ap.a = 1.0 - weight * (1.0 - ap.a);
	return ap;
}

public float3 evaluate_sun_disc(
	float3 cam_pos_km,
	float3 world_dir,
	SkyAtmosphereParams p,
	Texture2D<float4> transmittance_lut,
	SamplerState linear_clamp)
{
	if (p.ap_control_params.w <= 0.0 || p.sun_illuminance_disc.w <= 0.0)
	{
		return float3(0.0);
	}

	float bottom_r = p.ozone_tent_and_planet.y;
	if (ray_sphere_intersect_nearest(cam_pos_km, world_dir, bottom_r) >= 0.0)
	{
		return float3(0.0);
	}

	float3 sun_dir = p.sun_direction_cos_half.xyz;
	float cos_half_apex = p.sun_direction_cos_half.w;
	float view_dot_sun = dot(world_dir, sun_dir);
	if (view_dot_sun <= cos_half_apex)
	{
		return float3(0.0);
	}

	float3 transmittance = get_atmosphere_transmittance(cam_pos_km, world_dir, p, transmittance_lut, linear_clamp);
	float soft_edge = saturate(2.0 * (view_dot_sun - cos_half_apex) / max(1.0 - cos_half_apex, 1e-7));
	float3 disc_lum = p.sun_illuminance_disc.xyz * p.sun_illuminance_disc.w;
	return min(transmittance * disc_lum * soft_edge, float3(32000.0));
}
