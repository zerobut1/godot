/**************************************************************************/
/*  bsdf_character.cpp                                                    */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "bsdf_character.h"

namespace luisa_pt {

void prepare_eye(SurfaceParams &s) noexcept {
	s.custom_normal = oct_decode(s.custom.xy()); // Refracted iris normal.
	auto depth = s.custom.z * s.custom.w;
	s.caustic_normal = normalize_or((1.0f - depth) * s.custom_normal - depth * s.N, s.custom_normal);

	// Inverse integral of the iris caustic over its visible hemisphere.
	// The fit from eye_lighting.slang saturates at 1 / 0.8 for u <= -0.6.
	auto u = clamp(dot(s.custom_normal, s.caustic_normal), -1.0f, 1.0f);
	auto t = saturate((u + 0.6f) / 1.6f);
	auto integral = (((((-0.57895073f * t + 3.48304401f) * t - 6.40699469f) * t + 4.20245190f) * t - 0.52174790f) * t + 0.06386740f) * t + 0.79994703f;
	s.caustic_inv_z = 1.0f / max(integral, 0.8f);
}

BSDFEval evaluate_eye_diffuse(const SurfaceParams &s, Expr<float3> L) noexcept {
	auto sclera = saturate(dot(s.N, L));
	auto iris = saturate(dot(s.custom_normal, L));
	auto exponent = 12.0f - 11.0f * iris;
	auto nk_l = saturate(dot(s.caustic_normal, L));
	auto peak = ite(nk_l > 0.0f, pow(max(nk_l, 1e-20f), exponent), 0.0f);
	auto focus = (0.8f + 0.2f * (exponent + 1.0f) * peak) * s.caustic_inv_z;
	auto mask = saturate(s.custom.z);
	// prepare_bsdf already removed the directional cornea response from both.
	auto f_cos = s.diffuse * (kInvPi * lerp(sclera, iris * focus, mask));
	BSDFEval result{ f_cos, kInvPi * lerp(sclera, iris, mask) };
	$if(s.split_sss) {
		// The focus term belongs only to the iris. Keep the cosine-mixture
		// PDF above for both terms, even at a partially covered limbus.
		result.f_cos = s.diffuse * (kInvPi * iris * focus * mask);
		result.sss_f_cos = s.diffuse * (kInvPi * sclera * (1.0f - mask));
	};
	return result;
}

namespace {

constexpr float kCuticleShift = 0.035f;

Float hair_gaussian(Expr<float> width, Expr<float> theta) noexcept {
	// Keep the longitudinal width at minimum roughness, while limiting the
	// peak independently as in hair_lighting.slang.
	auto x = theta / max(width, 1e-8f);
	return exp(-0.5f * x * x) / (2.506628275f * max(width, 0.01f));
}

Float hair_fresnel(Expr<float> cosine) noexcept {
	constexpr float eta = (1.0f - 1.55f) / (1.0f + 1.55f);
	constexpr float f0 = eta * eta;
	return f0 + (1.0f - f0) * pow5(1.0f - saturate(cosine));
}

Float3 hair_power(Expr<float3> color, Expr<float> exponent) noexcept {
	auto positive = ite(color > 0.0f, color, make_float3(1.0f));
	return ite(color > 0.0f, pow(positive, make_float3(exponent)), make_float3(0.0f));
}

Float3 kajiya_kay_diffuse(const SurfaceParams &s, Expr<float3> V, Expr<float3> L, Expr<float> visibility) noexcept {
	auto T = s.custom_normal;
	auto kajiya = 1.0f - abs(dot(T, L));
	auto fake_n = normalize_or(V - T * dot(T, V), s.N);
	auto wrap = saturate(0.25f * (dot(fake_n, L) + 1.0f));
	auto scatter = kInvPi * lerp(wrap, kajiya, 0.33f) * s.custom.z;
	auto color = max(s.base_color, 0.0f);
	auto luma = dot(color, make_float3(0.2126390059f, 0.7151686788f, 0.0721923154f));
	auto tint = ite(visibility < 1.0f, hair_power(color / max(luma, 1e-4f), 1.0f - saturate(visibility)), make_float3(1.0f));
	return sqrt(color) * scatter * tint;
}

// Sample the fiber in (azimuth, sin(theta)) coordinates where dOmega =
// dPhi d(sin(theta)). Each of R, TT and TRT has a truncated Cauchy along
// the fiber and a wrapped Cauchy about the view projection. The fourth
// component is uniform over the sphere for multiscatter and grazing paths.
struct HairProposal {
	Float3 center;
	Float3 width;
	Float3 lower;
	Float3 span;
	Float3 rho;
};

HairProposal hair_proposal(Expr<float> sin_v, Expr<float> roughness_sq) noexcept {
	HairProposal p;
	auto shift_r = -3.0f * kCuticleShift * sqrt(saturate(1.0f - sin_v * sin_v));
	p.center = make_float3(shift_r, kCuticleShift, 4.0f * kCuticleShift) - sin_v;
	p.width = max(roughness_sq * make_float3(1.2f, 0.5f, 2.0f), make_float3(0.055f, 0.01f, 0.01f));
	p.lower = atan((-1.0f - p.center) / p.width);
	p.span = atan((1.0f - p.center) / p.width) - p.lower;
	p.rho = make_float3(0.3f, -0.65f, 0.8f);
	return p;
}

Float hair_pdf(const HairProposal &p, Expr<float> sin_l, Expr<float> cos_phi, Expr<float2> counts) noexcept {
	auto delta = sin_l - p.center;
	auto longitudinal = p.width / (p.span * (p.width * p.width + delta * delta));
	auto azimuth = (1.0f - p.rho * p.rho) / (kTwoPi * (1.0f + p.rho * p.rho - 2.0f * p.rho * cos_phi));
	return dot(longitudinal * azimuth, make_float3(counts.x / 3.0f)) + counts.y * (0.25f * kInvPi);
}

} // namespace

BSDFEval evaluate_hair(const SurfaceParams &s, Expr<float3> V, Expr<float3> L, Expr<float> visibility) noexcept {
	auto T = s.custom_normal;
	auto color = max(s.base_color, 0.0f);
	auto roughness = clamp(s.roughness, 1.0f / 255.0f, 1.0f);
	auto r2 = roughness * roughness;
	auto backlit = s.custom.w;

	auto vl = clamp(dot(V, L), -1.0f, 1.0f);
	auto sin_l = clamp(dot(T, L), -1.0f, 1.0f);
	auto sin_v = clamp(dot(T, V), -1.0f, 1.0f);
	auto cos_d = max(cos(0.5f * abs(asin(sin_v) - asin(sin_l))), 1e-4f);
	auto lp = L - T * sin_l;
	auto vp = V - T * sin_v;
	auto cos_phi = clamp(dot(lp, vp) * rsqrt(dot(lp, lp) * dot(vp, vp) + 1e-4f), -1.0f, 1.0f);
	auto cos_half = sqrt(saturate(0.5f + 0.5f * cos_phi));

	// Marschner/Pekelis reflection, transmission, and internal reflection.
	auto sa = sin(Float(-2.0f * kCuticleShift));
	auto ca = cos(Float(-2.0f * kCuticleShift));
	auto shift_r = 2.0f * sa * (ca * cos_half * sqrt(saturate(1.0f - sin_v * sin_v)) + sa * sin_v);
	auto m_r = hair_gaussian(r2 * 1.414213562f * cos_half, sin_l + sin_v - shift_r);
	auto f_r = hair_fresnel(sqrt(saturate(0.5f + 0.5f * vl)));
	auto r = m_r * (0.25f * cos_half) * f_r * (2.0f * saturate(s.specular)) * lerp(1.0f, backlit, saturate(-vl));

	auto m_tt = hair_gaussian(0.5f * r2, sin_l + sin_v - kCuticleShift);
	auto a = 1.0f / (1.19f / cos_d + 0.36f * cos_d);
	auto h = cos_half * (1.0f + a * (0.6f - 0.8f * cos_phi));
	auto f_tt = hair_fresnel(cos_d * sqrt(saturate(1.0f - h * h)));
	auto t_tt = hair_power(color, 0.5f * sqrt(saturate(1.0f - (h * a) * (h * a))) / cos_d);
	auto n_tt = exp(-3.65f * cos_phi - 3.98f);
	auto tt = m_tt * n_tt * (1.0f - f_tt) * (1.0f - f_tt) * t_tt * backlit;

	auto m_trt = hair_gaussian(2.0f * r2, sin_l + sin_v - 4.0f * kCuticleShift);
	auto f_trt = hair_fresnel(cos_d * 0.5f);
	auto t_trt = hair_power(color, 0.8f / cos_d);
	auto n_trt = exp(17.0f * cos_phi - 16.78f);
	auto trt = m_trt * n_trt * (1.0f - f_trt) * (1.0f - f_trt) * f_trt * t_trt;
	auto response = r + tt + trt + kajiya_kay_diffuse(s, V, L, visibility);

	// Use the actual azimuth for the density. The regularized cosine above
	// belongs to the fiber response only.
	auto tangent = normalize_or(vp, onb_tangent(T));
	auto cos_pdf = clamp(dot(tangent, normalize_or(lp, tangent)), -1.0f, 1.0f);
	return { max(sanitize_finite(response), 0.0f), hair_pdf(hair_proposal(sin_v, r2), sin_l, cos_pdf, s.proposal.xy()) };
}

void sample_hair(const SurfaceParams &s, Expr<float3> V, Expr<float> choice, Expr<float2> u, BSDFSample &sample) noexcept {
	auto T = s.custom_normal;
	auto sin_v = clamp(dot(T, V), -1.0f, 1.0f);
	auto tangent = normalize_or(V - T * sin_v, onb_tangent(T));
	auto phi = kTwoPi * u.x;
	auto sin_l = 2.0f * u.y - 1.0f;
	Float rho = 0.0f;
	sample.is_specular = choice < 0.75f;
	$if(sample.is_specular) {
		auto roughness = clamp(s.roughness, 1.0f / 255.0f, 1.0f);
		auto p = hair_proposal(sin_v, roughness * roughness);
		auto pick = ite(choice < 0.25f, make_float3(1.0f, 0.0f, 0.0f),
				ite(choice < 0.5f, make_float3(0.0f, 1.0f, 0.0f), make_float3(0.0f, 0.0f, 1.0f)));
		auto angle = dot(p.lower + u.y * p.span, pick);
		sin_l = clamp(dot(p.center, pick) + dot(p.width, pick) * tan(angle), -1.0f, 1.0f);
		rho = dot(p.rho, pick);
	};
	auto x = (1.0f + rho * rho) * cos(phi) + 2.0f * rho;
	auto y = (1.0f - rho * rho) * sin(phi);
	auto radial = normalize_or(x * tangent + y * cross(T, tangent), tangent);
	sample.L = T * sin_l + radial * sqrt(saturate(1.0f - sin_l * sin_l));
}

} // namespace luisa_pt
