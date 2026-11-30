import brdf;
import common;
import shading_models;

// Concave iris caustic normal matching UE5 EyeBxDF: blends iris normal away from the cornea normal.
public float3 eye_caustic_normal(float3 cornea_normal, float3 iris_normal, float iris_mask, float iris_distance)
{
	float k = saturate(iris_mask) * saturate(iris_distance);
	return normalize_or((1.0 - k) * iris_normal - k * cornea_normal, iris_normal);
}

// Inverse of Z(u) = max(1, (1/pi) * int_{Ni.L > 0} I * Ck(L) dOmega), where u = dot(Ni, Nk).
// Degree-4 Horner fit on [0.45, 1.0] verified against 64x128 Gauss-Legendre quadrature (max error < 2e-5).
public float eye_caustic_inv_z(float u)
{
	if (u <= 0.45)
		return 1.0;
	float t = saturate((u - 0.45) / 0.55);
	float j = (((0.01252036 * t - 0.01972829) * t - 0.07357986) * t + 0.12761489) * t + 0.99435454;
	return rcp(max(1.0, j));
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
