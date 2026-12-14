/**************************************************************************/
/*  bsdf_standard.cpp                                                     */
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

#include "bsdf_standard.h"

#include "bsdf_character.h"

namespace luisa_pt {

namespace {

// Yutrel stores the Schlick tail integral in R and the directional
// single-scatter albedo in G. Use the analytic GGX energy fit if the
// renderer has no LUT, including on the second skin and clear-coat lobes.
Float2 lookup_dfg(ImageFloat &lut, Expr<bool> has_dfg, Expr<float> nv, Expr<float> roughness) noexcept {
	Float2 dfg;
	$if(has_dfg) {
		dfg = lut.sample(make_float2(nv, roughness), 0.0f, SamplerFilter::LINEAR_POINT, SamplerAddress::EDGE).xy();
	}
	$else {
		auto loss = pow(roughness, nv / roughness) * ((roughness * nv + 0.0266916f) / (0.466495f + nv));
		auto energy = 1.0f - saturate(loss);
		auto tail = pow5(1.0f - nv) * pow(2.36651f * pow(nv, 4.7703f * roughness) + 0.0387332f, roughness);
		dfg = make_float2(min(tail, energy), energy);
	};
	return dfg;
}

Float3 specular_response(Expr<float2> dfg, Expr<float3> f0, Expr<float> f90, Float3 &compensation) noexcept {
	compensation = 1.0f + f0 * (1.0f / max(dfg.y, 1e-4f) - 1.0f);
	return (f0 * dfg.y + (f90 - f0) * dfg.x) * compensation;
}

Float lobe_energy(Expr<float3> c) noexcept {
	return max(c.x, max(c.y, c.z));
}

Float mixture_probability(Expr<float> a, Expr<float> b) noexcept {
	auto p = clamp(a / max(a + b, 1e-8f), 0.05f, 0.95f);
	return ite(a <= 0.0f, 0.0f, ite(b <= 0.0f, 1.0f, p));
}

// Zeltner et al. LTC microfiber fit from cloth_lighting.slang.
// xy define the inverse transform, z is the integrated sheen response.
Float3 sheen_ltc_coefficients(Expr<float> nv, Expr<float> roughness) noexcept {
	auto x = saturate(abs(nv) + 1e-5f);
	auto y = sqrt(clamp(roughness, 0.08f, 1.0f));
	auto a = ((2.58126f * x + 0.813703f * y) * y) / (1.0f + 0.310327f * x * x + 2.60994f * x * y);
	auto b = sqrt(saturate(1.0f - x)) * (y - 1.0f) * y * y * y / (0.0000254053f + 1.71228f * x - 1.71506f * x * y + 1.34174f * y * y);
	auto scale = max(y * (0.0206607f + 1.58491f * y) / (0.0379424f + y * (1.32227f + y)), 1e-4f);
	auto mean = y * (-0.193854f + y * (-1.14885f + y * (1.7932f - 0.95943f * y * y))) / (0.046391f + y);
	auto offset = y * (0.000654023f + (-0.0207818f + 0.119681f * y) * y) / (1.26264f + y * (-1.92021f + y));
	auto t = (x - mean) / scale;
	auto albedo = saturate(exp(-0.5f * t * t) / (scale * 2.506628275f) + offset);
	return make_float3(a, b, albedo);
}

Float3 sheen_tangent(Expr<float3> N, Expr<float3> V) noexcept {
	auto tangent = V - N * dot(V, N);
	auto length_sq = dot(tangent, tangent);
	return ite(length_sq > 1e-8f, tangent * rsqrt(max(length_sq, 1e-8f)), onb_tangent(N));
}

Float sheen_pdf(const SurfaceParams &s, Expr<float3> V, Expr<float3> L, Expr<float> nl) noexcept {
	auto T = sheen_tangent(s.N, V);
	auto wrapped = make_float3(s.sheen_ltc.x * dot(T, L) + s.sheen_ltc.y * nl, s.sheen_ltc.x * dot(cross(s.N, T), L), nl);
	auto j = s.sheen_ltc.x / max(dot(wrapped, wrapped), 1e-6f);
	return kInvPi * nl * j * j;
}

Float3 sample_sheen(const SurfaceParams &s, Expr<float3> V, Expr<float2> u) noexcept {
	auto T = sheen_tangent(s.N, V);
	auto angle = kTwoPi * u.y;
	auto z = sqrt(saturate(1.0f - u.x));
	auto x = sqrt(u.x) * cos(angle) - s.sheen_ltc.y * z;
	auto y = sqrt(u.x) * sin(angle);
	return normalize_or(T * x + cross(s.N, T) * y + s.N * (s.sheen_ltc.x * z), s.N);
}

// VNDF reflection density D(H) G1(V) / (4 NoV). Directions below the
// sampled lobe's hemisphere are null events, even if another lobe sees L.
BSDFEval evaluate_ggx(Expr<float> alpha, Expr<float> nv, Expr<float> nl, Expr<float> nh, Expr<float3> reflected) noexcept {
	auto d = D_GGX(alpha, nh);
	auto smith_v = sqrt(nv * nv + alpha * alpha * saturate(1.0f - nv * nv));
	auto density = 0.5f * d / (nv + smith_v);
	// A normal map can turn a layer away from V. In that case we sample
	// its visible lighting hemisphere directly instead of stretching V.
	auto pdf = ite(nv <= kMinNdotV, nl * kInvPi, ite(nl > 0.0f, density, 0.0f));
	return { reflected * (nl * d * V_SmithGGX(alpha, nv, nl)), pdf };
}

Float3 sample_ggx(Expr<float3> N, Expr<float3> V, Expr<float> nv, Expr<float> alpha, Expr<float2> u) noexcept {
	Float3 L;
	$if(nv <= kMinNdotV) {
		L = sample_cosine(N, u);
	}
	$else {
		auto T = onb_tangent(N);
		auto B = cross(N, T);
		auto h = sample_vndf(make_float3(dot(T, V), dot(B, V), nv), alpha, u);
		L = reflect(-V, T * h.x + B * h.y + N * h.z);
	};
	return L;
}

void prepare_ggx(StandardParams &s, Expr<float3> V, ImageFloat &dfg_lut, Expr<bool> has_dfg,
		Expr<float> metallic, Expr<bool> unit_f90 = false) noexcept {
	s.nv = max(saturate(dot(s.N, V)), kMinNdotV);
	auto roughness = max(s.roughness, kMinPerceptualRoughness);
	s.alpha = roughness * roughness;
	s.f0 = lerp(make_float3(0.08f * s.specular), s.base_color, metallic);
	s.f90 = ite(unit_f90, 1.0f, saturate(dot(s.f0, make_float3(16.5f))));
	auto dfg = lookup_dfg(dfg_lut, has_dfg, s.nv, roughness);
	s.specular_albedo = specular_response(dfg, s.f0, s.f90, s.compensation);
}

Float prepare_diffuse(StandardParams &s, Expr<float> metallic) noexcept {
	s.diffuse = s.base_color * (1.0f - metallic) * saturate(1.0f - s.specular_albedo);
	auto spec_energy = lobe_energy(s.specular_albedo);
	auto diffuse_energy = lobe_energy(s.diffuse);
	s.p_spec = mixture_probability(spec_energy, diffuse_energy);
	return spec_energy + diffuse_energy;
}

struct ReflectionAngles {
	Float nl;
	Float3 H;
	Float nh;
	Float lh;
};

ReflectionAngles reflection_angles(Expr<float3> N, Expr<float3> V, Expr<float3> L) noexcept {
	auto H = normalize_or(V + L, N);
	return { saturate(dot(N, L)), H, saturate(dot(N, H)), saturate(dot(L, H)) };
}

void finish_sample(BSDFSample &sample, const BSDFEval &result) noexcept {
	sample.pdf = result.pdf;
	auto density = ite(result.sample_pdf < 0.0f, result.pdf, result.sample_pdf);
	sample.valid = (density > 0.0f) & any(result.f_cos > 0.0f);
	sample.weight = sanitize_finite(result.f_cos / max(density, 1e-30f));
}

} // namespace

void prepare_standard_only(StandardParams &s, Expr<float3> V, ImageFloat &dfg_lut, Expr<bool> has_dfg) noexcept {
	prepare_ggx(s, V, dfg_lut, has_dfg, s.metallic);
	prepare_diffuse(s, s.metallic);
}

BSDFEval evaluate_standard_only(const StandardParams &s, Expr<float3> V, Expr<float3> L) noexcept {
	auto a = reflection_angles(s.N, V, L);
	auto fresnel = F_Schlick(s.f0, s.f90, a.lh);
	auto spec = evaluate_ggx(s.alpha, s.nv, a.nl, a.nh, fresnel * s.compensation);
	auto diffuse_pdf = a.nl * kInvPi;
	return { spec.f_cos + s.diffuse * diffuse_pdf, lerp(diffuse_pdf, spec.pdf, s.p_spec) };
}

BSDFSample sample_standard_only(const StandardParams &s, Expr<float3> V, UInt &rng) noexcept {
	BSDFSample sample;
	sample.is_specular = random_f(rng) < s.p_spec;
	auto u1 = random_f(rng);
	auto u2 = random_f(rng);
	auto u = make_float2(u1, u2);
	$if(sample.is_specular) {
		sample.L = sample_ggx(s.N, V, s.nv, s.alpha, u);
	}
	$else {
		sample.L = sample_cosine(s.N, u);
	};
	sample.valid = dot(s.N, sample.L) > 0.0f;
	$if(sample.valid) {
		finish_sample(sample, evaluate_standard_only(s, V, sample.L));
	};
	return sample;
}

void prepare_bsdf(SurfaceParams &s, Expr<float3> V, ImageFloat &dfg_lut, Expr<bool> has_dfg) noexcept {
	auto metallic = ite((s.model == kShadingEye) | (s.model == kShadingHair), 0.0f, s.metallic);
	prepare_ggx(s, V, dfg_lut, has_dfg, metallic, s.model == kShadingEye);

	$if(s.model == kShadingSubsurfaceProfile) {
		auto r = max(lerp(s.roughness, s.custom.y, burley_opacity_blend(s.custom.w)), kMinPerceptualRoughness);
		s.secondary_alpha = r * r;
		s.dual_lobe_weight = s.custom.z;
		auto secondary_dfg = lookup_dfg(dfg_lut, has_dfg, s.nv, r);
		auto secondary = specular_response(secondary_dfg, s.f0, s.f90, s.secondary_compensation);
		s.specular_albedo = lerp(s.specular_albedo, secondary, s.dual_lobe_weight);
	};

	auto base_energy = prepare_diffuse(s, metallic);

	$if(s.model == kShadingClearCoat) {
		s.custom_normal = oct_decode(s.custom.zw());
		s.coat_nv = max(saturate(dot(s.custom_normal, V)), kMinNdotV);
		auto r = max(s.custom.y, kMinPerceptualRoughness);
		s.secondary_alpha = r * r;
		auto coat_dfg = lookup_dfg(dfg_lut, has_dfg, s.coat_nv, r);
		auto coat_energy = saturate(specular_response(coat_dfg, make_float3(0.04f), 1.0f, s.secondary_compensation).x);
		s.transmission = (1.0f - coat_energy) * (1.0f - coat_energy);
		auto coverage = s.custom.x;
		s.p_layer = mixture_probability(coverage * coat_energy, base_energy * lerp(1.0f, s.transmission, coverage));
	}
	$elif(s.model == kShadingCloth) {
		s.sheen_ltc = sheen_ltc_coefficients(s.nv, s.aux);
		auto sheen = s.custom.w * s.sheen_ltc.z;
		s.layer_color = s.custom.xyz() * s.custom.xyz() * sheen;
		s.transmission = 1.0f - sheen;
		s.p_layer = mixture_probability(lobe_energy(s.layer_color), base_energy * s.transmission);
	}
	$elif(s.model == kShadingTwoSidedFoliage) {
		s.layer_color = s.custom.xyz() * s.custom.xyz() * s.custom.w;
		s.p_layer = min(0.95f, mixture_probability(lobe_energy(s.layer_color), base_energy));
	}
	$elif(s.model == kShadingEye) {
		prepare_eye(s);
	}
	$elif(s.model == kShadingHair) {
		s.custom_normal = oct_decode(s.custom.xy());
	};
}

Float2 prepare_proposals(SurfaceParams &s, bool split) noexcept {
	// First form the original probabilities, then normalize *within* each
	// stratum. Coat and sheen join GGX, foliage transmission joins diffuse.
	auto foliage = s.model == kShadingTwoSidedFoliage;
	auto fiber = s.model == kShadingHair;
	auto base_spec = (1.0f - s.p_layer) * s.p_spec;
	auto base_diff = (1.0f - s.p_layer) * (1.0f - s.p_spec);
	s.proposal = ite(fiber, make_float3(0.75f, 0.25f, 0.0f), make_float3(base_spec, base_diff, s.p_layer));
	if (split) {
		auto spec = base_spec + ite(foliage, 0.0f, s.p_layer);
		auto diff = base_diff + ite(foliage, s.p_layer, 0.0f);
		auto layer = s.p_layer / max(ite(foliage, diff, spec), 1e-8f);
		auto has_color = any(s.base_color > 0.0f);
		auto has_spec = ite(fiber, has_color | (s.specular > 0.0f), spec > 0.0f);
		auto has_diff = ite(fiber, has_color & (s.custom.z > 0.0f), any(s.diffuse > 0.0f) | (foliage & (s.p_layer > 0.0f)));
		auto rates = make_float2(ite(has_spec, 1.0f, 0.0f), ite(has_diff, 1.0f, 0.0f));
		s.proposal = make_float3(rates.x * ite(foliage, 1.0f, 1.0f - layer),
				rates.y * ite(foliage, 1.0f - layer, 1.0f), layer);
		return rates;
	}
	return make_float2(0.0f, 1.0f);
}

BSDFEval evaluate_standard(const SurfaceParams &s, Expr<float3> V, Expr<float3> L, const BSDFSample *split_sample) noexcept {
	auto [nl, H, nh, lh] = reflection_angles(s.N, V, L);
	auto fresnel = F_Schlick(s.f0, s.f90, lh);
	$if(s.model == kShadingClearCoat) {
		// Snell at the half vector, eta = 1/1.5. Both interfaces attenuate
		// the covered part of the base, then coverage mixes in bare material.
		auto bottom_lh = sqrt(1.0f - (1.0f - lh * lh) / 2.25f);
		auto bottom = F_Schlick(s.f0, s.f90, bottom_lh);
		fresnel = lerp(fresnel, bottom * s.transmission, s.custom.x);
	};

	auto spec = evaluate_ggx(s.alpha, s.nv, nl, nh, fresnel * s.compensation);
	$if(s.dual_lobe_weight > 0.0f) {
		auto second = evaluate_ggx(s.secondary_alpha, s.nv, nl, nh, fresnel * s.secondary_compensation);
		spec.f_cos = lerp(spec.f_cos, second.f_cos, s.dual_lobe_weight);
		spec.pdf = lerp(spec.pdf, second.pdf, s.dual_lobe_weight);
	};

	auto diffuse_pdf = nl * kInvPi;
	BSDFEval diffuse{ s.diffuse * diffuse_pdf, diffuse_pdf };
	$if(s.model == kShadingEye) {
		diffuse = evaluate_eye_diffuse(s, L);
	}
	$elif(s.split_sss) {
		diffuse.sss_f_cos = diffuse.f_cos;
		diffuse.f_cos = make_float3(0.0f);
	}
	$elif(s.model == kShadingClearCoat) {
		diffuse.f_cos *= lerp(1.0f, s.transmission, s.custom.x);
	};

	spec.pdf *= s.proposal.x;
	diffuse.pdf *= s.proposal.y;

	$if(s.model == kShadingClearCoat) {
		auto coat_nl = saturate(dot(s.custom_normal, L));
		auto coat_nh = saturate(dot(s.custom_normal, H));
		auto coat_f = F_Schlick(make_float3(0.04f), 1.0f, lh);
		auto coat = evaluate_ggx(s.secondary_alpha, s.coat_nv, coat_nl, coat_nh, coat_f * s.secondary_compensation);
		spec.f_cos += s.custom.x * coat.f_cos;
		spec.pdf += s.proposal.z * coat.pdf;
	}
	$elif(s.model == kShadingCloth) {
		auto pdf = sheen_pdf(s, V, L, nl);
		spec.f_cos = spec.f_cos * s.transmission + s.layer_color * pdf;
		diffuse.f_cos *= s.transmission;
		spec.pdf += s.proposal.z * pdf;
	}
	$elif(s.model == kShadingTwoSidedFoliage) {
		// Match TwoSidedBxDF's wrapped backlighting. Reflection samples also
		// cover the narrow band where the transmission wraps onto the front.
		auto back = -dot(s.N, L);
		auto wrap_nl = saturate((back + 0.5f) / 2.25f);
		auto scatter = D_GGX(0.6f, saturate(-dot(V, L)));
		diffuse.f_cos += s.layer_color * (wrap_nl * scatter);
		diffuse.pdf += s.proposal.z * saturate(back) * kInvPi;
	};
	BSDFEval result{ spec.f_cos + diffuse.f_cos, spec.pdf + diffuse.pdf };
	result.sss_f_cos = diffuse.sss_f_cos;
	if (split_sample) {
		// Keep the diffuse transport on the longer path. Foliage's wrapped
		// transmission overlaps both hemispheres, so like hair it uses
		// balance MIS between both proposals instead.
		$if(s.model != kShadingTwoSidedFoliage) {
			result.f_cos = ite(split_sample->is_specular, spec.f_cos, diffuse.f_cos);
			result.sss_f_cos = ite(split_sample->is_specular, make_float3(0.0f), diffuse.sss_f_cos);
			result.sample_pdf = ite(split_sample->is_specular, spec.pdf, diffuse.pdf);
		};
	}
	return result;
}

void sample_standard(const SurfaceParams &s, Expr<float3> V, Expr<float> choice, Expr<float2> u,
		Expr<float> p_layer, Expr<float> p_spec, BSDFSample &sample) noexcept {
	$if(choice < p_layer) {
		$if(s.model == kShadingClearCoat) {
			sample.L = sample_ggx(s.custom_normal, V, s.coat_nv, s.secondary_alpha, u);
			sample.is_specular = true;
			sample.valid = dot(s.custom_normal, sample.L) > 0.0f;
		}
		$elif(s.model == kShadingCloth) {
			sample.L = sample_sheen(s, V, u);
			sample.is_specular = true;
		}
		$else {
			sample.L = sample_cosine(-s.N, u);
		};
	}
	$else {
		auto base_choice = min((choice - p_layer) / max(1.0f - p_layer, 1e-8f), 0.99999994f);
		$if(base_choice < p_spec) {
			auto alpha = ite(base_choice < p_spec * s.dual_lobe_weight, s.secondary_alpha, s.alpha);
			sample.L = sample_ggx(s.N, V, s.nv, alpha, u);
			sample.is_specular = true;
			sample.valid = dot(s.N, sample.L) > 0.0f;
		}
		$else {
			auto iris = (s.model == kShadingEye) & (base_choice < p_spec + (1.0f - p_spec) * s.custom.z);
			sample.L = sample_cosine(ite(iris, s.custom_normal, s.N), u);
		};
	};
}

BSDFEval bsdf_evaluate(const SurfaceParams &s, Expr<float3> V, Expr<float3> L, Expr<float> visibility,
		const BSDFSample *split_sample) noexcept {
	BSDFEval result;
	$if(s.diffuse_only) {
		result.pdf = saturate(dot(s.N, L)) * kInvPi;
		result.f_cos = max(s.base_color, 0.0f) * result.pdf;
	}
	$elif(s.model == kShadingHair) {
		result = evaluate_hair(s, V, L, visibility);
	}
	$else {
		result = evaluate_standard(s, V, L, split_sample);
	};
	return result;
}

BSDFSample bsdf_sample(const SurfaceParams &s, Expr<float3> V, Expr<float3> xi, bool split, Expr<bool> specular) noexcept {
	Float choice = xi.z;
	auto u = xi.xy();
	BSDFSample sample;
	sample.valid = true;
	$if(s.diffuse_only) {
		sample.L = sample_cosine(s.N, u);
	}
	$elif(s.model == kShadingHair) {
		if (split) {
			choice = ite(specular, choice * 0.75f, 0.75f);
		}
		sample_hair(s, V, choice, u, sample);
	}
	$else {
		Float layer = s.p_layer;
		Float spec = s.p_spec;
		if (split) {
			layer = ite(specular != (s.model == kShadingTwoSidedFoliage), s.proposal.z, 0.0f);
			spec = ite(specular, 1.0f, 0.0f);
		}
		sample_standard(s, V, choice, u, layer, spec, sample);
	};

	// Both lobes use the same summed density for the sky heuristic. Thus
	// their miss and NEE weights are complementary for each direction.
	$if(sample.valid) {
		auto result = bsdf_evaluate(s, V, sample.L, 1.0f, split ? &sample : nullptr);
		if (split) {
			// Trace one diffuse path with the combined weight for MIS and
			// roulette. Iris and sclera share the same RGB albedo, so the
			// directional ratio is scalar even when some channels are zero.
			result.f_cos += result.sss_f_cos;
			sample.sss_fraction = lobe_energy(result.sss_f_cos) / max(lobe_energy(result.f_cos), 1e-30f);
		}
		finish_sample(sample, result);
	};
	return sample;
}

} // namespace luisa_pt
