import brdf;
import common;

public static const float CLOTH_MIN_FUZZ_ROUGHNESS = 0.08;

// Analytic LTC approximation for multiple-scattering microfiber sheen matching
// UE 5.8.4 BRDF.ush:SheenLTC_Cofficients (Zeltner et al. 2022).
// Returns float3(a_inv, b_inv, directional_albedo).
public float3 sheen_ltc_coefficients(float NoV, float roughness)
{
	float x = saturate(abs(NoV) + 1e-5);
	float y = sqrt(clamp(roughness, CLOTH_MIN_FUZZ_ROUGHNESS, 1.0));

	float a_inv = ((2.58126 * x + 0.813703 * y) * y) / (1.0 + 0.310327 * x * x + 2.60994 * x * y);
	float b_inv = sqrt(saturate(1.0 - x)) * (y - 1.0) * y * y * y / (0.0000254053 + 1.71228 * x - 1.71506 * x * y + 1.34174 * y * y);

	float s = y * (0.0206607 + 1.58491 * y) / (0.0379424 + y * (1.32227 + y));
	float m = y * (-0.193854 + y * (-1.14885 + y * (1.7932 - 0.95943 * y * y))) / (0.046391 + y);
	float o = y * (0.000654023 + (-0.0207818 + 0.119681 * y) * y) / (1.26264 + y * (-1.92021 + y));
	float safe_s = max(s, 1e-4);
	float t = (x - m) / safe_s;
	float dir_albedo = saturate(exp(-0.5 * t * t) / (safe_s * sqrt(2.0 * PI)) + o);

	return float3(a_inv, b_inv, dir_albedo);
}

public float sheen_ltc_directional_albedo(float NoV, float roughness)
{
	float x = saturate(abs(NoV) + 1e-5);
	float y = sqrt(clamp(roughness, CLOTH_MIN_FUZZ_ROUGHNESS, 1.0));

	float s = y * (0.0206607 + 1.58491 * y) / (0.0379424 + y * (1.32227 + y));
	float m = y * (-0.193854 + y * (-1.14885 + y * (1.7932 - 0.95943 * y * y))) / (0.046391 + y);
	float o = y * (0.000654023 + (-0.0207818 + 0.119681 * y) * y) / (1.26264 + y * (-1.92021 + y));
	float safe_s = max(s, 1e-4);
	float t = (x - m) / safe_s;
	return saturate(exp(-0.5 * t * t) / (safe_s * sqrt(2.0 * PI)) + o);
}

// Microfiber sheen BRDF f_sheen(V, L) = (SheenLTC_Eval / NoL) * directional_albedo.
// Callers multiply by NoL * visibility, matching UE 5.8.4 SubstrateEvaluation.ush:1087-1089.
public float sheen_ltc_brdf(float3 N, float3 V, float3 L, float NoV, float roughness)
{
	float NoL = dot(N, L);
	if (NoL <= 0.0)
		return 0.0;

	float3 ltc = sheen_ltc_coefficients(NoV, roughness);
	float a_inv = ltc.x;
	float b_inv = ltc.y;
	float dir_albedo = ltc.z;

	float3 t1_raw = V - N * dot(V, N);
	float t1_len2 = dot(t1_raw, t1_raw);
	float3 t1 = t1_len2 > 1e-8
			? t1_raw * rsqrt(t1_len2)
			: normalize(cross(abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0), N));
	float3 t2 = cross(N, t1);

	float3 local_l = float3(dot(t1, L), dot(t2, L), NoL);
	float3 wrapped = float3(a_inv * local_l.x + b_inv * local_l.z, a_inv * local_l.y, local_l.z);
	float inv_len2 = rcp(max(dot(wrapped, wrapped), 1e-6));
	float jacobian = (a_inv * inv_len2) * (a_inv * inv_len2);
	return max((1.0 / PI) * jacobian * dir_albedo, 0.0);
}

// Energy-preserving attenuation for base diffuse/specular layers underneath the microfiber sheen.
public float cloth_underlayer_transmission(float dir_albedo, float cloth_weight)
{
	return lerp(1.0, 1.0 - saturate(dir_albedo), saturate(cloth_weight));
}
