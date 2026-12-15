import brdf;
import common;

public struct LocalLightData
{
	public float3 position;
	public float inv_range;
	public float3 radiance;
	public float attenuation;
	public float3 direction;
	public float spot_cos_outer;
	public float spot_attenuation, shadow_opacity, range;
	public uint flags;
	public float3 tangent;
	public float half_width;
	public float half_height;
	public uint rect_atlas_uv_offset, rect_atlas_uv_scale;
	public float rect_atlas_max_level;
};

public static const uint IS_SPOT = 1;
public static const uint HAS_SHADOW = 2;
public static const uint IS_RECT = 4;
public static const uint RECT_HAS_TEXTURE = 8;

// Native AreaLight3D emits down -Z. The third row points back towards the emitter.
public struct FRect
{
	public float3 Origin;
	public float3x3 Axis;
	public float2 Extent;
};

public FRect build_rect(LocalLightData light, float3 world)
{
	return { light.position - world, float3x3(light.tangent, cross(light.tangent, light.direction), -light.direction),
			float2(light.half_width, light.half_height) };
}

public float rect_distance_attenuation(LocalLightData light, FRect rect)
{
	float3 p = mul(rect.Axis, rect.Origin);
	if (p.z <= 0.0)
		return 0.0;
	// Godot measures from the closest point. The solid angle already supplies inverse square decay.
	float2 q = max(abs(p.xy) - rect.Extent, 0.0);
	float d2 = dot(q, q) + p.z * p.z;
	float nd2 = d2 * (light.inv_range * light.inv_range);
	if (nd2 >= 1.0)
		return 0.0;
	float window = 1.0 - nd2 * nd2;
	return window * window * pow(max(d2, 1e-8), 1.0 - 0.5 * light.attenuation);
}

public struct FRectTexture
{
	public float2 AtlasUVOffset, AtlasUVScale;
	public float AtlasMaxLevel;
};

float2 unpack_rect_uv(uint packed)
{
	return float2(packed & 65535u, packed >> 16) / 65535.0;
}

public FRectTexture get_rect_texture(LocalLightData light)
{
	return { unpack_rect_uv(light.rect_atlas_uv_offset), unpack_rect_uv(light.rect_atlas_uv_scale),
			(light.flags & RECT_HAS_TEXTURE) != 0 ? light.rect_atlas_max_level : -1.0 };
}

public float3 sample_rect_texture(Texture2D<float4> atlas, SamplerState samp, FRectTexture rt, float2 uv, float level, bool reference = false)
{
	if (rt.AtlasMaxLevel < 0.0)
		return 1.0;
	uint width, height;
	atlas.GetDimensions(width, height);
	float2 size = float2(width, height);
	// Undo UNORM16 quantization before clamping to the coarsest participating mip.
	float2 tile = round(rt.AtlasUVScale * size);
	float2 offset = round(rt.AtlasUVOffset * size);
	float lod = reference ? 0.0 : clamp(level + log2(min(tile.x, tile.y)) - 2.0, 0.0, rt.AtlasMaxLevel);
	float border = 0.5 * exp2(ceil(lod));
	float2 xy = offset + clamp(uv * tile, border, tile - border);
	return atlas.SampleLevel(samp, xy / size, lod).rgb;
}

float2 rect_plane_position(float3 L, FRect rect, out float distance)
{
	distance = dot(rect.Axis[2], rect.Origin) / max(dot(rect.Axis[2], L), 0.001);
	return mul(rect.Axis, L * distance - rect.Origin).xy;
}

public float3 rect_clamp_direction(float3 L, FRect rect)
{
	float d;
	float2 p = clamp(rect_plane_position(L, rect, d), -rect.Extent, rect.Extent);
	return normalize(rect.Origin + rect.Axis[0] * p.x + rect.Axis[1] * p.y);
}

public float3 sample_source_texture(Texture2D<float4> atlas, SamplerState samp, float3 L, FRect rect, FRectTexture rt)
{
	if (rt.AtlasMaxLevel < 0.0)
		return 1.0;
	float d;
	float2 p = rect_plane_position(L, rect, d);
	// area_lights_inc.glsl samples 1 - uv from the (-X, -Y) corner. The atlas blit does not flip V.
	float2 uv = 0.5 - 0.5 * p / max(rect.Extent, 1e-4);
	float level = log2(d * rsqrt(max(1e-4, rect.Extent.x * rect.Extent.y)));
	return sample_rect_texture(atlas, samp, rt, uv, level);
}

float sphere_horizon_cos_wrap(float NoL, float sin_alpha_sq)
{
	float a = sqrt(max(1e-16, sin_alpha_sq));
	float x = max(NoL + a, 0.0);
	return NoL < a ? x * x / (4.0 * a) : NoL;
}

// RectLight.ush optimized vector irradiance. The diffuse result is in steradians,
// while the LTC edge integral below includes its own cosine PDF normalization.
float3 rect_vector_irradiance(float3 a, float3 b, float3 c, float3 d, bool ltc)
{
	a = normalize(a);
	b = normalize(b);
	c = normalize(c);
	d = normalize(d);
	float4 cosines = float4(dot(a, b), dot(b, c), dot(c, d), dot(d, a));
	float4 w;
	if (ltc)
	{
		float4 x = abs(cosines);
		w = (0.8543985 + (0.4965155 + 0.0145206 * x) * x) / (3.4175940 + (4.1616724 + x) * x);
		w = select(cosines > 0.0, w, 0.5 * rsqrt(max(1.0 - x * x, 1e-4)) - w);
	}
	else
		w = (1.5708 - 0.175 * cosines) * rsqrt(max(cosines + 1.0, 1e-4));
	return cross(b, w.y * c - w.x * a) + cross(d, w.w * a - w.z * c);
}

public float3 rect_irradiance_lambert(float3 N, FRect rect, out float base_irradiance, out float NoL)
{
	float3 p = mul(rect.Axis, rect.Origin);
	float2 lo = p.xy - rect.Extent;
	float2 hi = p.xy + rect.Extent;
	float3 v = rect_vector_irradiance(float3(lo, p.z), float3(hi.x, lo.y, p.z),
			float3(hi, p.z), float3(lo.x, hi.y, p.z), false);
	float3 L = mul(v, rect.Axis);
	base_irradiance = 0.5 * length(L);
	L = normalize_or(L, normalize(rect.Origin));
	NoL = sphere_horizon_cos_wrap(dot(N, L), base_irradiance / PI);
	return L;
}

// Heitz et al. 2016, Real-Time Polygonal-Light Shading with Linearly Transformed Cosines.
struct FRectLTC
{
	float3x3 transform, inverse;
	float3 amplitude;
};

float3 rect_integrate_ltc(FRectLTC ltc, float3 N, float3 V, FRect rect, FRectTexture rt, Texture2D<float4> atlas, SamplerState samp)
{
	float3 T = V - N * dot(N, V);
	if (dot(T, T) < 1e-10)
		T = abs(N.z) < 0.999 ? cross(float3(0, 0, 1), N) : cross(float3(0, 1, 0), N);
	T = normalize(T);
	float3x3 basis = float3x3(T, cross(N, T), N);
	float3x3 m = mul(ltc.transform, basis);
	float3 x = rect.Axis[0] * rect.Extent.x;
	float3 y = rect.Axis[1] * rect.Extent.y;
	float3 v = rect_vector_irradiance(mul(m, rect.Origin - x - y), mul(m, rect.Origin + x - y),
			mul(m, rect.Origin + x + y), mul(m, rect.Origin - x + y), true);
	float len = length(v);
	if (len <= 1e-10)
		return 0;
	v /= len;
	float irradiance = max(0.0, len * sphere_horizon_cos_wrap(v.z, len));
	float3 L = mul(mul(ltc.inverse, v), basis);
	return irradiance * ltc.amplitude * sample_source_texture(atlas, samp, L, rect, rt);
}

public float3 rect_ggx_ltc(float roughness, float3 f0, float3 f90, float3 N, float3 V, FRect rect, FRectTexture rt,
		Texture2D<float4> matrix_lut, Texture2D<float2> amplitude_lut, Texture2D<float4> atlas, SamplerState samp)
{
	float NoV = saturate(abs(dot(N, V)) + 1e-5);
	float2 uv = (float2(roughness, sqrt(1.0 - NoV)) * 63.0 + 0.5) / 64.0;
	float4 m = matrix_lut.SampleLevel(samp, uv, 0);
	float2 amp = amplitude_lut.SampleLevel(samp, uv, 0);
	float4 inv = m / (m.x * m.w - m.y * m.z);
	FRectLTC ltc;
	ltc.transform = float3x3(m.x, 0, m.z, 0, 1, 0, m.y, 0, m.w);
	ltc.inverse = float3x3(inv.w, 0, -inv.z, 0, 1, 0, -inv.y, 0, inv.x);
	ltc.amplitude = f90 * amp.y + (amp.x - amp.y) * f0;
	return rect_integrate_ltc(ltc, N, V, rect, rt, atlas, samp);
}

public float3 rect_sheen_ltc(float roughness, float3 N, float3 V, FRect rect, FRectTexture rt,
		Texture2D<float4> sheen_lut, Texture2D<float4> atlas, SamplerState samp, out float directional_albedo)
{
	float NoV = saturate(abs(dot(N, V)) + 1e-5);
	float2 uv = (float2(sqrt(roughness), saturate(NoV + 1e-5)) * 31.0 + 0.5) / 32.0;
	float3 coeff = sheen_lut.SampleLevel(samp, uv, 0).xyz;
	directional_albedo = coeff.z;
	float a = max(coeff.x, 1e-6);
	float b = coeff.y;
	FRectLTC ltc;
	ltc.transform = float3x3(a, 0, b, 0, a, 0, 0, 0, 1);
	ltc.inverse = float3x3(1.0 / a, 0, -b / a, 0, 1.0 / a, 0, 0, 0, 1);
	ltc.amplitude = coeff.z;
	// rect_integrate_ltc already integrates (1/pi) * cos_theta' * directional_albedo over the polygon,
	// matching sheen_ltc_brdf and rect_ggx_ltc energy conservation (no extra 2*PI factor).
	return rect_integrate_ltc(ltc, N, V, rect, rt, atlas, samp);
}

// Ureña et al. 2013, An Area-Preserving Parametrization for Spherical Rectangles.
public struct FSphericalRect
{
	public float3x3 Axis;
	public float2 lo, hi;
	public float z0, b0, b1, k, SolidAngle;
};

float spherical_rect_asin(float x)
{
	float a = saturate(abs(x));
	bool inner = a < 0.5;
	float a2 = inner ? a * a : 0.5 - 0.5 * a;
	float r = ((0.100323 * a2 + 0.163288) * a2 + 1.00011) * (inner ? a : sqrt(a2));
	return sign(x) * (inner ? r : 0.5 * PI - 2.0 * r);
}

public FSphericalRect build_spherical_rect(FRect rect)
{
	FSphericalRect s;
	s.Axis = rect.Axis;
	float3 p = mul(rect.Axis, rect.Origin);
	s.lo = p.xy - rect.Extent;
	s.hi = p.xy + rect.Extent;
	s.z0 = -abs(p.z);
	s.Axis[2] *= p.z > 0.0 ? -1.0 : 1.0;
	float4 n = float4(-s.lo.y, s.hi.x, s.hi.y, -s.lo.x);
	n *= rsqrt(p.z * p.z + n * n);
	s.b0 = n.x;
	s.b1 = n.z;
	s.k = spherical_rect_asin(n.z * n.w) + spherical_rect_asin(n.w * n.x);
	s.SolidAngle = spherical_rect_asin(n.x * n.y) + spherical_rect_asin(n.y * n.z) + s.k;
	return s;
}

public struct FSphericalRectSample
{
	public float3 Direction;
	public float Distance;
	public float2 UV;
	public float InvPdf;
};

public FSphericalRectSample sample_spherical_rect(float2 xi, FSphericalRect s)
{
	float2 xy;
	bool solid = s.SolidAngle > 1e-3;
	if (solid)
	{
		float au = xi.x * s.SolidAngle - s.k;
		float sa = sin(au);
		float fu = (cos(au) * s.b0 + s.b1) / (abs(sa) > 1e-8 ? sa : 1e-8);
		float cu = clamp(rsqrt(max(fu * fu + s.b0 * s.b0, 1e-16)) * (fu > 0.0 ? 1.0 : -1.0), -1.0, 1.0);
		xy.x = clamp(-cu * s.z0 * rsqrt(max(1.0 - cu * cu, 1e-16)), s.lo.x, s.hi.x);
		float d2 = xy.x * xy.x + s.z0 * s.z0;
		float2 y = float2(s.lo.y, s.hi.y);
		float2 h = y * rsqrt(d2 + y * y);
		float hv = lerp(h.x, h.y, xi.y);
		xy.y = clamp(hv * sqrt(d2 / max(1.0 - hv * hv, 1e-16)), s.lo.y, s.hi.y);
	}
	else
		xy = lerp(s.lo, s.hi, xi);
	float2 extent = s.hi - s.lo;
	float dist_sq = dot(xy, xy) + s.z0 * s.z0;
	float3 L = mul(float3(xy, s.z0), s.Axis) * rsqrt(dist_sq);
	float inverse_pdf = solid ? s.SolidAngle : extent.x * extent.y * abs(dot(L, s.Axis[2])) / dist_sq;
	return { L, sqrt(dist_sq), (xy - s.lo) / extent, inverse_pdf };
}
