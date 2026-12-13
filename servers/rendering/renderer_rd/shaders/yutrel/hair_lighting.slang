import brdf;
import common;
import shading_models;

public static const uint HAIR_COMPONENT_R = 1u;
public static const uint HAIR_COMPONENT_TT = 2u;
public static const uint HAIR_COMPONENT_TRT = 4u;
public static const uint HAIR_COMPONENT_MULTISCATTER = 8u;
public static const uint HAIR_COMPONENT_ALL = HAIR_COMPONENT_R | HAIR_COMPONENT_TT | HAIR_COMPONENT_TRT | HAIR_COMPONENT_MULTISCATTER;

// Clamped Gaussian longitudinal scattering matching UE 5.8.4 HairBsdf.ush:Hair_g.
float hair_g(float B, float theta)
{
	// Clamp the peak independently of the width. TT at minimum roughness
	// has B = 0.5 / 255^2, and the separable R lobe can be narrower still.
	float theta_over_b = theta / max(B, 1e-8);
	return exp(-0.5 * theta_over_b * theta_over_b) / (sqrt(2.0 * PI) * max(B, 0.01));
}

// Keratin cuticle Schlick Fresnel (IOR = 1.55) matching UE 5.8.4 HairBsdf.ush:Hair_F.
float hair_fresnel(float cos_theta)
{
	const float n = 1.55;
	const float f0 = ((1.0 - n) / (1.0 + n)) * ((1.0 - n) / (1.0 + n));
	return f0 + (1.0 - f0) * pow5(1.0 - saturate(cos_theta));
}

float3 hair_pow_safe(float3 base, float exponent)
{
	// Avoid log(0) without raising the absorption floor of near-black channels.
	float3 positive = select(base > 0.0, base, float3(1.0));
	return select(base > 0.0, pow(positive, exponent), float3(0.0));
}

// Multiple scattering approximation for hair cards matching UE 5.8.4 KajiyaKayDiffuseAttenuation.
public float3 hair_kajiya_kay_diffuse(float3 base_color, float scatter, float3 T, float3 N_fallback, float3 V, float3 L, float shadow)
{
	float kajiya_diffuse = 1.0 - abs(dot(T, L));
	float3 fake_normal = normalize_or(V - T * dot(V, T), N_fallback);
	float no_l = saturate((dot(fake_normal, L) + 1.0) * 0.25);
	float diffuse_scatter = (1.0 / PI) * lerp(no_l, kajiya_diffuse, 0.33) * saturate(scatter);
	float3 c = max(base_color, float3(0.0));
	float luma = dot(c, float3(0.2126390059, 0.7151686788, 0.0721923154));
	float3 base_over_luma = c / max(luma, 1e-4);
	float3 scatter_tint = shadow < 1.0 ? hair_pow_safe(base_over_luma, 1.0 - saturate(shadow)) : float3(1.0);
	return sqrt(c) * diffuse_scatter * scatter_tint;
}

// Marschner / Pekelis fiber scattering matching UE 5.8.4 HairBsdf.ush:HairShading.
// T is the unit fiber tangent pointing toward the hair root.
public float3 evaluate_hair_bsdf(float3 base_color, float roughness, float specular, float scatter, float backlit,
		float3 T, float3 N_fallback, float3 V, float3 L, float shadow, float area = 0.0, uint components = HAIR_COMPONENT_ALL)
{
	float clamped_roughness = clamp(roughness, 1.0 / 255.0, 1.0);
	float3 c = max(base_color, float3(0.0));

	float VoL = clamp(dot(V, L), -1.0, 1.0);
	float sin_theta_l = clamp(dot(T, L), -1.0, 1.0);
	float sin_theta_v = clamp(dot(T, V), -1.0, 1.0);
	float cos_theta_d = max(cos(0.5 * abs(asin(sin_theta_v) - asin(sin_theta_l))), 1e-4);

	float3 lp = L - sin_theta_l * T;
	float3 vp = V - sin_theta_v * T;
	float cos_phi = clamp(dot(lp, vp) * rsqrt(dot(lp, lp) * dot(vp, vp) + 1e-4), -1.0, 1.0);
	float cos_half_phi = sqrt(saturate(0.5 + 0.5 * cos_phi));

	float n_prime = 1.19 / cos_theta_d + 0.36 * cos_theta_d;

	const float shift = 0.035;
	const float alpha_r = -2.0 * shift;
	const float alpha_tt = shift;
	const float alpha_trt = 4.0 * shift;

	float r2 = clamped_roughness * clamped_roughness;
	float b_r = area + r2;
	float b_tt = area + 0.5 * r2;
	float b_trt = area + 2.0 * r2;

	float3 S = float3(0.0);

	if ((components & HAIR_COMPONENT_R) != 0u)
	{
		float sa = sin(alpha_r);
		float ca = cos(alpha_r);
		float shift_r = 2.0 * sa * (ca * cos_half_phi * sqrt(saturate(1.0 - sin_theta_v * sin_theta_v)) + sa * sin_theta_v);
		float mp = hair_g(b_r * sqrt(2.0) * cos_half_phi, sin_theta_l + sin_theta_v - shift_r);
		float np = 0.25 * cos_half_phi;
		float fp = hair_fresnel(sqrt(saturate(0.5 + 0.5 * VoL)));
		S += mp * np * fp * (specular * 2.0) * lerp(1.0, backlit, saturate(-VoL));
	}

	if ((components & HAIR_COMPONENT_TT) != 0u)
	{
		float mp = hair_g(b_tt, sin_theta_l + sin_theta_v - alpha_tt);
		float a = rcp(n_prime);
		float h = cos_half_phi * (1.0 + a * (0.6 - 0.8 * cos_phi));
		float f = hair_fresnel(cos_theta_d * sqrt(saturate(1.0 - h * h)));
		float fp = (1.0 - f) * (1.0 - f);
		float3 tp = hair_pow_safe(c, 0.5 * sqrt(saturate(1.0 - (h * a) * (h * a))) / cos_theta_d);
		float np = exp(-3.65 * cos_phi - 3.98);
		S += mp * np * fp * tp * backlit;
	}

	if ((components & HAIR_COMPONENT_TRT) != 0u)
	{
		float mp = hair_g(b_trt, sin_theta_l + sin_theta_v - alpha_trt);
		float f = hair_fresnel(cos_theta_d * 0.5);
		float fp = (1.0 - f) * (1.0 - f) * f;
		float3 tp = hair_pow_safe(c, 0.8 / cos_theta_d);
		float np = exp(17.0 * cos_phi - 16.78);
		S += mp * np * fp * tp;
	}

	if ((components & HAIR_COMPONENT_MULTISCATTER) != 0u)
	{
		S += hair_kajiya_kay_diffuse(c, scatter, T, N_fallback, V, L, shadow);
	}

	return max(sanitize_finite(S), float3(0.0));
}

// Environment hair reflectance weight and lookup direction matching UE 5.8.4 EvaluateEnvHair.
public float3 evaluate_env_hair(float3 base_color, float roughness, float specular, float scatter,
		float3 T, float3 N_fallback, float3 V, out float3 out_L)
{
	out_L = normalize_or(V - T * dot(V, T), N_fallback);
	float3 bsdf = evaluate_hair_bsdf(base_color, roughness, specular, scatter, 0.0, T, N_fallback, V, out_L, 1.0, 0.2);
	return min(float3(1.0), 2.0 * PI * bsdf);
}
