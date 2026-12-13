import common;
import sky_atmosphere_common;

// Matches VolumetricCloudParamsGPU (128 bytes, 8 x float4).
public struct VolumetricCloudParams
{
	public float4 layer;      // Bottom, thickness, max trace distance, altitude offset (km).
	public float4 shape;      // Coverage, type, extinction (1/m), erosion.
	public float4 scales;     // Base and detail frequencies, weather period (km), custom weather flag.
	public float4 albedo;     // Linear single-scattering albedo, aerial perspective scale.
	public float4 scattering; // Octave contribution, occlusion, eccentricity, powder strength.
	public float4 phase;      // Forward g, backward g, lobe blend, sky ambient intensity.
	public float4 wind;       // Velocity XZ (m/s), ground bounce intensity, time (s).
	public float4 camera;     // World camera position (m), padding.
};

// The sky model places the tangent point directly below the observer. Only
// curvature and optical paths use this frame. Weather stays fixed in world XZ.
float3 cloud_planet_position(float3 origin_m, VolumetricCloudParams p, SkyAtmosphereParams atmo)
{
	float3 pos = origin_m * SKY_M_TO_KM;
	pos.xz -= p.camera.xz * SKY_M_TO_KM;
	pos.y = atmo.ozone_tent_and_planet.y + max(pos.y + p.layer.w, SKY_PLANET_RADIUS_OFFSET);
	return pos;
}

public float2 cloud_interval_m(float3 origin_m, float3 dir, float max_distance_m,
		VolumetricCloudParams p, SkyAtmosphereParams atmo, out float cirrus_m)
{
	float3 pos = cloud_planet_position(origin_m, p, atmo);
	float radius = atmo.ozone_tent_and_planet.y;
	float top = radius + p.layer.x + p.layer.y;
	float limit = min(max_distance_m * SKY_M_TO_KM, p.layer.z);
	float ground = ray_sphere_intersect_nearest(pos, dir, radius);
	if (ground >= 0.0)
	{
		limit = min(limit, ground);
	}

	// Only the procedural map has a cirrus channel. A camera above the
	// cumulus deck may see this shell even when it misses the deck entirely.
	cirrus_m = 0.0;
	if (p.scales.w == 0.0)
	{
		float veil = ray_sphere_intersect_nearest(pos, dir, top + 2.5);
		if (veil > 0.0 && veil <= limit)
			cirrus_m = veil / SKY_M_TO_KM;
	}

	float2 outer = ray_sphere_intersect(pos, dir, top);
	float2 inner = ray_sphere_intersect(pos, dir, radius + p.layer.x);
	float start = max(0.0, outer.x);
	float end = min(outer.y, limit);

	// Below the deck, enter at the inner sphere's exit. Inside the layer
	// or above it, stop at the first encounter with the clear air below.
	if (inner.x > start)
	{
		end = min(end, inner.x);
	}
	else if (inner.y > start)
	{
		start = inner.y;
	}
	return end > start ? float2(start, end) / SKY_M_TO_KM : float2(0.0);
}

float3 sample_weather(float2 xz_km, VolumetricCloudParams p,
		Texture2D<float4> weather, SamplerState linear_repeat)
{
	float3 map = saturate(weather.SampleLevel(linear_repeat, xz_km / p.scales.z, 0.0).rgb);
	if (p.scales.w > 0.0)
	{
		return float3(map.r * p.shape.x, map.g, saturate(map.b + p.shape.y - 0.5));
	}

	float coverage = p.shape.x;
	// Taper the variation at either endpoint so zero is clear and one is overcast.
	coverage += 4.0 * coverage * (1.0 - coverage) * (map.r - 0.5);
	return saturate(float3(coverage, map.g, p.shape.y + (map.b - 0.5) * 0.60));
}

float density_height_gradient(float h, float cloud_type)
{
	// Normalized end of the base ramp, shoulder, and top of the layer.
	const float3 stratus = float3(0.09, 0.14, 0.30);
	const float3 cumulus = float3(0.18, 0.37, 0.78);
	const float3 cumulonimbus = float3(0.16, 0.67, 1.0);
	float3 profile = lerp(stratus, cumulus, saturate(cloud_type * 2.0));
	profile = lerp(profile, cumulonimbus, saturate(cloud_type * 2.0 - 1.0));
	return smoothstep(0.0, profile.x, h) * (1.0 - smoothstep(profile.y, profile.z, h));
}

// Fade the two erosion bands to their means as their features become
// subpixel. Scaling the noise also moves its filtering distance.
float2 cloud_detail_weights(float distance_km, VolumetricCloudParams p)
{
	float d = distance_km * p.scales.y;
	return 1.0 - smoothstep(float2(8.0, 2.0), float2(32.0, 9.0), float2(d));
}

// The planet position measures height. The horizontal coordinates already
// include advection and are shared by the primary, shadow, and cubemap rays.
float cloud_extinction(float2 xz_km, float height_km, bool resolve_detail, float2 detail_weights, VolumetricCloudParams p,
		Texture3D<float4> shape_noise, Texture3D<float4> detail_noise, Texture2D<float4> weather,
		SamplerState linear_repeat)
{
	float h = (height_km - p.layer.x) / p.layer.y;
	if (h <= 0.0 || h >= 1.0)
	{
		return 0.0;
	}
	float3 conditions = sample_weather(xz_km, p, weather, linear_repeat);
	float coverage = conditions.r;
	if (coverage <= 0.0 || conditions.g <= 0.0)
	{
		return 0.0;
	}

	const float3 weights = float3(0.55, 0.30, 0.15);
	float2 wind_dir = normalize_or(float3(p.wind.xy, 0.0), float3(1.0, 0.0, 0.0)).xy;
	xz_km += wind_dir * (h * 0.45);
	float3 pos = float3(xz_km.x, height_km, xz_km.y);
	float3 base_uv = pos * (p.scales.x / float3(7.5, 5.5, 7.5));
	float4 base = shape_noise.SampleLevel(linear_repeat, base_uv, 0.0);
	// Vary the condensation level continuously, including under a closed
	// deck. The upper boundary stays anchored to the top of the shell.
	float lift = saturate(0.50 + (0.48 - base.g) * 1.65 + (0.70 - conditions.g));
	float bottom = (0.08 + 0.11 * coverage) * lift;
	float profile = density_height_gradient((h - bottom) / (1.0 - bottom), conditions.b);
	if (profile <= 0.0)
		return 0.0;
	float base_shape = base.r - 0.16 * (1.0 - dot(base.gba, weights))
			+ 0.16 * (base.b - 0.48) + 0.12 * (base.a - 0.48);
	float body = saturate((base_shape - (1.0 - coverage)) / max(coverage, 1e-4));
	float density = body * profile;
	float extinction_scale = 0.80 * conditions.g * p.shape.z;
	if (!resolve_detail || density <= 0.0 || p.shape.w <= 0.0)
	{
		// Erosion only removes material, so this is a conservative skip probe.
		return density * extinction_scale;
	}

	float carve = 0.5;
	if (detail_weights.x > 0.0)
	{
		// Opposing band offsets twist the billows. The independent turbulence
		// channel bends the finer wisps around those larger lobes.
		float3 warped = pos * p.scales.y + 0.12 * (base.bag - base.gba);
		float4 medium = detail_noise.SampleLevel(linear_repeat, warped / 1.2, 0.0);
		float florets = saturate(0.5 + 3.5 * (0.48 - dot(medium.rgb, weights)));
		carve += 0.76 * detail_weights.x * (florets - 0.5);
		if (detail_weights.y > 0.0)
		{
			float3 curl = float3(medium.a - 0.5, medium.r - medium.b, medium.g - medium.a);
			float3 fine_uv = (warped.zxy + 0.095 * curl) / 0.28;
			float4 fine = detail_noise.SampleLevel(linear_repeat, fine_uv, 0.0);
			float wisps = saturate(0.5 + 2.6 * (0.48 - dot(fine.rgb, weights)) + 0.5 * (fine.a - 0.5));
			carve += 0.24 * detail_weights.y * (wisps - 0.5);
		}
	}
	return max(0.0, density - 0.55 * p.shape.w * carve) * extinction_scale;
}

float2 advected_xz_km(float3 origin_m, VolumetricCloudParams p)
{
	return (origin_m.xz - p.wind.xy * p.wind.w) * SKY_M_TO_KM;
}

public float2 cloud_shadow(float3 origin_m, float jitter, VolumetricCloudParams p, SkyAtmosphereParams atmo,
		Texture3D<float4> shape_noise, Texture3D<float4> detail_noise, Texture2D<float4> weather,
		SamplerState linear_repeat)
{
	float3 sun = atmo.sun_direction_cos_half.xyz;
	float cirrus_m;
	float2 bounds = cloud_interval_m(origin_m, sun, p.layer.z / SKY_M_TO_KM, p, atmo, cirrus_m);
	if (bounds.x >= bounds.y || p.shape.x <= 0.0 || p.shape.z <= 0.0)
	{
		return float2(1.0, 0.0);
	}
	float3 planet = cloud_planet_position(origin_m, p, atmo);
	float2 xz = advected_xz_km(origin_m, p);
	const int steps = 32;
	// Cap grazing-sun shadow march distance so step size never explodes into zebra strata.
	float march_m = min(bounds.y - bounds.x, max(p.layer.y * 4.0, 12.0) / SKY_M_TO_KM);
	float dt_m = march_m / float(steps);
	// A slant path can span hundreds of metres per shadow sample. Average
	// out detail smaller than the integration interval to avoid striping.
	float2 filter_width = 1.0 - smoothstep(float2(120.0, 25.0), float2(360.0, 90.0), float2(dt_m * p.scales.y));
	float tau = 0.0;
	for (int i = 0; i < steps && tau < 12.0; ++i)
	{
		float t = (bounds.x + (float(i) + jitter) * dt_m) * SKY_M_TO_KM;
		float height = length(planet + sun * t) - atmo.ozone_tent_and_planet.y;
		tau += dt_m * cloud_extinction(xz + sun.xz * t, height, true, cloud_detail_weights(t, p) * filter_width, p,
				shape_noise, detail_noise, weather, linear_repeat);
	}
	return float2(exp(-tau), tau);
}

float cloud_sun_optical_depth(float3 planet, float2 xz, float2 detail_weights, bool distant,
		VolumetricCloudParams p, SkyAtmosphereParams atmo,
		Texture3D<float4> shape_noise, Texture3D<float4> detail_noise, Texture2D<float4> weather,
		SamplerState linear_repeat)
{
	float3 sun = atmo.sun_direction_cos_half.xyz;
	float radius = atmo.ozone_tent_and_planet.y;
	float exit_km = ray_sphere_intersect(planet, sun, radius + p.layer.x + p.layer.y).y;
	float below = ray_sphere_intersect(planet, sun, radius + p.layer.x).x;
	if (below > 0.0)
		exit_km = min(exit_km, below);

	// Quadratic intervals keep the first two taps close enough to resolve
	// the sunlit fringe. One wider interval covers neighbouring towers.
	float distance_km = clamp(exit_km, 0.0, 1.5);
	int steps = distant ? 4 : 6;
	int count = steps + (exit_km > distance_km ? 1 : 0);
	float tau = 0.0;
	float start = 0.0;
	for (int i = 0; i < count; ++i)
	{
		float u = float(i + 1) / float(steps);
		float end = i < steps ? distance_km * u * u : min(exit_km, distance_km + 2.0);
		float t = (start + end) * 0.5;
		float height = length(planet + sun * t) - radius;
		// Filter out unresolved frequencies as the cone widens.
		float2 lod = detail_weights * (1.0 - smoothstep(float2(0.15, 0.02), float2(0.65, 0.15), float2(t)));
		float extinction = cloud_extinction(xz + sun.xz * t, height, true, lod, p,
				shape_noise, detail_noise, weather, linear_repeat);
		tau += extinction * ((end - start) / SKY_M_TO_KM);
		start = end;
	}
	return tau;
}

// Four orders packed in xyzw. Each order multiplies the previous coefficient
// by the current factor, then squares that factor for the next order.
float4 cloud_medium_octaves(float factor)
{
	float f2 = factor * factor;
	float f3 = factor * f2;
	return float4(1.0, factor, f3, f3 * f2 * f2);
}

float4 cloud_phase_octaves(float cos_theta, VolumetricCloudParams p)
{
	float phase = lerp(hg_phase(p.phase.x, cos_theta), hg_phase(p.phase.y, cos_theta), p.phase.z);
	float f = p.scattering.z;
	float4 anisotropy = float4(1.0, f, f * f, f * f * f);
	return lerp(float4(1.0 / (4.0 * SKY_PI)), float4(phase), anisotropy);
}

float3 cloud_sky_ambient(Texture2D<float4> skyview_lut, SamplerState linear_clamp)
{
	// The upper half of the sky-view LUT runs from zenith to horizon.
	// Average over azimuth so a bright forward lobe doesn't light the whole deck.
	float3 zenith = skyview_lut.SampleLevel(linear_clamp, float2(0.5, 0.0), 0.0).rgb;
	float3 horizon = float3(0.0);
	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		horizon += skyview_lut.SampleLevel(linear_clamp, float2((float(i) + 0.5) * 0.25, 0.22), 0.0).rgb;
	}
	return lerp(zenith, horizon * 0.25, 0.45);
}

// Linear, premultiplied radiance and scalar transmittance. Sky intensity is
// applied by the view shader or by the IBL consumer, never by both.
public float4 trace_clouds(float3 origin_m, float3 dir, float max_distance_m, float jitter, bool distant,
		VolumetricCloudParams p, SkyAtmosphereParams atmo,
		Texture3D<float4> shape_noise, Texture3D<float4> detail_noise, Texture2D<float4> weather,
		SamplerState linear_repeat, Texture2D<float4> transmittance_lut, Texture2D<float4> multiscatter_lut,
		Texture2D<float4> skyview_lut, SamplerState linear_clamp, out float hit_m)
{
	float cirrus_m;
	float2 bounds = cloud_interval_m(origin_m, dir, max_distance_m, p, atmo, cirrus_m);
	// Negative depth excludes blocked taps from the spatial filter. Zero
	// represents a valid ray through a gap in the clouds.
	hit_m = bounds.x >= bounds.y && cirrus_m <= 0.0 ? -1.0 : 0.0;
	if (hit_m < 0.0 || p.shape.x <= 0.0 || p.shape.z <= 0.0)
	{
		return float4(0.0, 0.0, 0.0, 1.0);
	}

	float radius = atmo.ozone_tent_and_planet.y;
	float3 planet_origin = cloud_planet_position(origin_m, p, atmo);
	float2 advected = advected_xz_km(origin_m, p);
	float3 sun = atmo.sun_direction_cos_half.xyz;
	float3 solar = atmo.sun_illuminance_disc.xyz * atmo.sky_luminance_intensity.xyz;
	float cos_theta = clamp(dot(sun, dir), -1.0, 1.0);
	float4 phase = cloud_phase_octaves(cos_theta, p);
	float4 scattering_scales = cloud_medium_octaves(p.scattering.x);
	float4 extinction_scales = cloud_medium_octaves(p.scattering.y);
	// Irradiance of the sky hemisphere (PI * average radiance) scattered
	// isotropically into the view (1 / 4PI). Ground covers the lower 2PI.
	float3 sky = cloud_sky_ambient(skyview_lut, linear_clamp);
	float3 ambient = sky * (0.25 * p.phase.w);
	float3 ground_sun = sample_transmittance_lut(radius + SKY_PLANET_RADIUS_OFFSET, sun.y, atmo,
			transmittance_lut, linear_clamp) * solar * (saturate(sun.y) / SKY_PI);
	float3 bounce = atmo.ground_albedo_altitude.xyz * (ground_sun + sky) * (0.5 * p.wind.z);

	int steps = distant ? 64 : 128;
	float cursor_m = bounds.x;
	int zero_count = bounds.x > 0.0 ? 3 : 0;
	float3 radiance = float3(0.0);
	float transmittance = 1.0;
	float moment = 0.0;
	for (int i = 0; i < steps && cursor_m < bounds.y && transmittance > 0.003; ++i)
	{
		float remaining = bounds.y - cursor_m;
		float dt_m;
		if (distant)
		{
			// A cubemap has no temporal reconstruction. Anchor every midpoint to
			// the shell, never to a density threshold that moves with the wind.
			// The linear ramp integrates to exactly one path length.
			float u = (float(i) + 0.5) / float(steps);
			dt_m = min(remaining, (bounds.y - bounds.x) * (0.7 + 0.6 * u) / float(steps));
		}
		else
		{
			dt_m = min(23.0 + 0.0085 * cursor_m, 240.0);
			// Reserve enough distance to reach the far end of long grazing rays.
			float budget_dt = remaining / float(steps - i);
			dt_m = min(remaining, max(dt_m, budget_dt * saturate(2.0 * float(i) / float(steps))));
		}
		float stride = 2.5 * dt_m;
		bool probe = !distant && zero_count >= 3 && stride < remaining && stride < 850.0;
		float t_m = cursor_m + (probe ? stride : jitter * dt_m);
		float3 planet = planet_origin + dir * (t_m * SKY_M_TO_KM);
		float2 xz = advected + dir.xz * (t_m * SKY_M_TO_KM);
		float height = length(planet) - radius;
		float2 detail_weights = cloud_detail_weights(t_m * SKY_M_TO_KM, p);
		if (distant)
		{
			// Fade erosion bands that the ray interval cannot resolve. This
			// keeps grazing rays stable without randomizing their phase.
			detail_weights *= 1.0 - smoothstep(float2(80.0, 15.0), float2(300.0, 60.0), float2(dt_m * p.scales.y));
		}
		float extinction = cloud_extinction(xz, height, !probe, detail_weights, p,
				shape_noise, detail_noise, weather, linear_repeat);
		if (probe)
		{
			// On a hit, restart one coarse stride behind the probe. Never
			// integrate a coarse sample or retrace an integrated interval.
			if (extinction > 0.0)
				zero_count = 0;
			else
				cursor_m = t_m;
			continue;
		}
		cursor_m += dt_m;
		if (extinction <= 0.0)
		{
			++zero_count;
			continue;
		}
		zero_count = 0;

		// Frostbite's analytic segment integral, independently for each
		// scattering order. All orders share the incident view transmission.
		// The single-scattering albedo is factored out of the march.
		float4 ext_ms = max(extinction * extinction_scales, 1e-6);
		float4 segment = exp(-ext_ms * dt_m);
		float4 integral = extinction * scattering_scales * (1.0 - segment) / ext_ms;
		float3 direct = get_atmosphere_transmittance(planet, sun, atmo, transmittance_lut, linear_clamp) * solar;
		if (any(direct > 0.0))
		{
			float tau = cloud_sun_optical_depth(planet, xz, detail_weights, distant, p, atmo,
					shape_noise, detail_noise, weather, linear_repeat);
			float beer = dot(integral * phase, exp(-tau * extinction_scales));
			float powder = 2.0 * (1.0 - exp(-2.0 * tau));
			direct *= beer * lerp(1.0, powder, p.scattering.w * (0.5 - 0.5 * cos_theta));
		}

		// Probe the material above the sample to distinguish open, skylit
		// flanks from a pocket beneath a tower, even at equal local density.
		float h = saturate((height - p.layer.x) / p.layer.y);
		float up_tau = extinction * 55.0;
		if (!distant)
		{
			up_tau += 120.0 * cloud_extinction(xz, height + 0.09, true, float2(detail_weights.x, 0.0), p,
					shape_noise, detail_noise, weather, linear_repeat);
			up_tau += 205.0 * cloud_extinction(xz, height + 0.30, true, float2(0.0), p,
					shape_noise, detail_noise, weather, linear_repeat);
		}
		else
		{
			up_tau += extinction * 260.0;
		}
		float ao = lerp(0.37, 1.0, exp(-0.75 * up_tau));
		float visibility = lerp(0.32, 1.0, pow(h, 0.7)) * ao;
		float3 indirect = ambient * visibility + bounce * exp(-4.0 * h);
		// Only order zero receives hemisphere lighting and attenuates the view.
		radiance += transmittance * (direct + integral.x * indirect);
		moment += transmittance * (1.0 - segment.x) * t_m;
		transmittance *= segment.x;
	}

	// Do not leak the high-luminance solar disc through a terminated ray.
	if (!distant && transmittance <= 0.003)
		transmittance = 0.0;

	// A single thin, wind-advected cirrus shell. Composite in depth order,
	// including when looking down from above the veil. Its opacity also
	// contributes to the representative depth used for aerial perspective.
	bool veil_in_front = cirrus_m < bounds.x;
	if (cirrus_m > 0.0 && (veil_in_front || transmittance > 0.003))
	{
		float t = cirrus_m * SKY_M_TO_KM;
		float2 coords = (advected + dir.xz * t) / p.scales.z;
		float2 uv = float2(dot(coords, float2(0.80, -0.60)), dot(coords, float2(0.60, 0.80)));
		float fibres = weather.SampleLevel(linear_repeat, uv, 0.0).a;
		if (fibres > 0.0)
		{
			float3 planet = planet_origin + dir * t;
			float slant = 1.0 / max(0.4, abs(dot(dir, normalize(planet))));
			float tau = 0.10 * fibres * p.shape.x * min(p.shape.z / 0.045, 1.5) * slant;
			float veil_opacity = 1.0 - exp(-tau);
			float forward = hg_phase(min(p.phase.x, 0.76), cos_theta);
			float3 light = get_atmosphere_transmittance(planet, sun, atmo, transmittance_lut, linear_clamp);
			float3 veil = solar * light * lerp(1.0 / (4.0 * SKY_PI), forward, 0.60) + ambient;
			float weight = veil_opacity * (veil_in_front ? 1.0 : transmittance);
			float keep = veil_in_front ? 1.0 - veil_opacity : 1.0;
			radiance = radiance * keep + veil * weight;
			moment = moment * keep + cirrus_m * weight;
			transmittance *= 1.0 - veil_opacity;
		}
	}

	float opacity = 1.0 - transmittance;
	if (opacity <= 1e-6)
	{
		return float4(0.0, 0.0, 0.0, 1.0);
	}
	hit_m = clamp(moment / opacity, 0.0, max(bounds.y, cirrus_m));
	radiance *= p.albedo.rgb;
	if (p.albedo.w > 0.0)
	{
		float3 start = planet_origin;
		if (move_to_top_atmosphere(start, dir, atmo.ozone_tent_and_planet.z))
		{
			float length_km = max(0.0, hit_m * SKY_M_TO_KM - length(start - planet_origin));
			float samples = distant ? 4.0 : 8.0;
			ScatteringIntegration air = integrate_single_scattering(start, dir, length_km,
					false, true, true, false, samples, samples, 0.0, sun, solar, p.albedo.w,
					atmo, transmittance_lut, multiscatter_lut, linear_clamp);
			// The transmitted background already contains aerial luminance.
			radiance = radiance * air.transmittance + opacity * air.luminance;
		}
	}
	return float4(clamp(sanitize_finite(radiance), 0.0, 65504.0), transmittance);
}
