import brdf;
import common;
import shading_models;

// Concave iris caustic normal matching UE5 EyeBxDF: blends iris normal away from the cornea normal.
public float3 eye_caustic_normal(float3 cornea_normal, float3 iris_normal, float iris_mask, float iris_distance)
{
	float k = saturate(iris_mask) * saturate(iris_distance);
	return normalize_or((1.0 - k) * iris_normal - k * cornea_normal, iris_normal);
}

// Inverse of Z(u) = (1/pi) * int_{Ni.L > 0} (Ni.L) * Ck(L) dOmega, where u = dot(Ni, Nk) in [-1, 1].
// For u <= -0.6, the caustic lobe lies outside the iris hemisphere so Z(u) = 0.8 (err < 7e-4).
// Degree-6 Horner fit on [-0.6, 1.0] verified against 128x128 quadrature (max error < 7.2e-4).
public float eye_caustic_inv_z(float u)
{
	if (u <= -0.6)
		return 1.25;
	float t = saturate((u + 0.6) / 1.6);
	float j = (((((-0.57895073 * t + 3.48304401) * t - 6.40699469) * t + 4.20245190) * t - 0.52174790) * t + 0.06386740) * t + 0.79994703;
	return rcp(max(j, 0.8));
}

// Energy-normalized caustic iris irradiance factor: (Ni.L) * Ck(L) / Z(Ni.Nk).
public float eye_iris_ndl(float3 iris_normal, float3 caustic_normal, float caustic_inv_z, float3 L)
{
	float NoL_i = saturate(dot(iris_normal, L));
	if (NoL_i <= 0.0)
		return 0.0;
	float power = 12.0 - 11.0 * NoL_i;
	float nk_l = saturate(dot(caustic_normal, L));
	float caustic_peak = nk_l > 0.0 ? pow(nk_l, power) : 0.0;
	float ck = 0.8 + 0.2 * (power + 1.0) * caustic_peak;
	return NoL_i * ck * caustic_inv_z;
}

// Dielectric cornea GGX lobe with explicit F90 = 1.0 matching the DFG LUT specular response.
public float3 eye_cornea_specular(float3 N, float3 V, float NoV, float roughness, float3 f0, float3 compensation, float3 L, float NoL_c)
{
	float3 H = normalize_or(V + L, N);
	float NoH = saturate(dot(N, H));
	float LoH = saturate(dot(L, H));
	float3 F = F_Schlick(f0, 1.0, LoH);
	return (NoL_c * D_GGX(roughness, NoH) * V_SmithGGXCorrelated(roughness, NoV, NoL_c)) * F * compensation;
}
