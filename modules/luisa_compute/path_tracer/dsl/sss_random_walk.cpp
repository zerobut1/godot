/**************************************************************************/
/*  sss_random_walk.cpp                                                   */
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

#include "sss_random_walk.h"

#include <memory>

namespace luisa_pt {

namespace {

// Match UE's default MaxSSSBounces. Auxiliary searches must not shorten
// the physical path just because a slab or internal interface was found.
constexpr uint32_t kProgressiveBounces = 256u;
// One entry query, then at most five traversals including nested interfaces.
constexpr uint32_t kInteractiveQueries = 5u;
constexpr float kRelativeIOR = 1.0f / 1.4f;
constexpr float kMaxWeightSum = 6.0f;
constexpr float kInvFourPi = 0.25f * kInvPi;

Float channel_sum(Expr<float3> w) noexcept {
	return w.x + w.y + w.z;
}

// For the classical proposal, sampling channels in proportion to current
// throughput bounds the sum of the new weights by sum(w). Reserve at least
// sum(w)/kMaxWeightSum of the mixture for that proposal at *each* draw.
// This bounds both ratios without clipping rare paths or changing the BSDF.
Float guided_ratio(Expr<float3> w) noexcept {
	return clamp(1.0f - channel_sum(w) / kMaxWeightSum, 0.0f, 0.5f);
}

Float dielectric_fresnel_tir(Expr<float> cos_i, float eta) noexcept {
	auto g2 = eta * eta - 1.0f + cos_i * cos_i;
	Float fresnel = 1.0f;
	$if(g2 >= 0.0f) {
		auto g = sqrt(g2);
		auto c = abs(cos_i);
		auto a = (g - c) / (g + c);
		auto b = (c * (g + c) - 1.0f) / (c * (g - c) + 1.0f);
		fresnel = 0.5f * a * a * (1.0f + b * b);
	};
	return fresnel;
}

Float3 compute_dwivedi_scale(Expr<float3> alpha_ss) noexcept {
	// d'Eon and Křivánek, Zero-Variance Theory for Efficient Subsurface Scattering, Eq. 67.
	auto clamped = clamp(alpha_ss, make_float3(0.001f), make_float3(0.999f));
	return rsqrt(max(1.0f - pow(clamped, 2.44294f - 0.0215813f * clamped + 0.578637f / clamped), make_float3(1e-6f)));
}

Float rescale_rand(Expr<float> u, Expr<float> lo, Expr<float> hi) noexcept {
	return clamp((u - lo) / max(hi - lo, 1e-30f), 0.0f, 1.0f - 1.0f / 16777216.0f);
}

// Reuse the residual uniform variate after choosing a spectral channel and
// slab side. Both distance and phase sampling use this same distribution.
struct SlabSample {
	Bool red;
	Bool green;
	Float sign;
	Float u;

	Float channel(Expr<float3> v) const noexcept {
		return ite(red, v.x, ite(green, v.y, v.z));
	}
};

SlabSample sample_slab(Expr<float> u, Expr<float3> channel_pdf, Expr<float3> prob_t) noexcept {
	auto rg = channel_pdf.x + channel_pdf.y;
	auto total = rg + channel_pdf.z;
	auto q = u * total;
	SlabSample s;
	s.red = q < channel_pdf.x;
	s.green = (q >= channel_pdf.x) & (q < rg);
	auto lo = s.channel(make_float3(0.0f, channel_pdf.x, rg));
	auto hi = s.channel(make_float3(channel_pdf.x, rg, total));
	auto r = rescale_rand(q, lo, hi);
	auto p = s.channel(prob_t);
	auto transmit = r < p;
	s.sign = ite(transmit, -1.0f, 1.0f);
	s.u = ite(transmit, rescale_rand(r, 0.0f, p), rescale_rand(r, p, 1.0f));
	return s;
}

Float sample_guided_spectral_transmittance(Expr<float> u, Expr<float> slab_cos, Expr<float3> scale,
		Expr<float3> sigma_t, Expr<float3> prob_t, Expr<float3> channel_pdf) noexcept {
	auto ratio = guided_ratio(channel_pdf);
	auto guided = u < ratio;
	auto r = ite(guided, rescale_rand(u, 0.0f, ratio), rescale_rand(u, ratio, 1.0f));
	auto s = sample_slab(r, channel_pdf, prob_t);
	auto cosine = ite(guided, slab_cos * s.sign, 0.0f);
	auto sigma = s.channel(sigma_t) * (1.0f - cosine / s.channel(scale));
	return -log(1.0f - s.u) / sigma;
}

// A volume collision uses the free-flight density. At a boundary use its
// integral from the boundary to infinity, with the same mixture weights.
template <bool scatter>
Float3 eval_guided_transmittance(Expr<float> distance, Expr<float> slab_cos, Expr<float3> scale,
		Expr<float3> sigma_t, Expr<float3> prob_t, Expr<float3> channel_pdf) noexcept {
	auto sigma_r = (1.0f - slab_cos / scale) * sigma_t;
	auto sigma_tr = (1.0f + slab_cos / scale) * sigma_t;
	auto classic = exp(-distance * sigma_t);
	auto guided_r = exp(-distance * sigma_r);
	auto guided_t = exp(-distance * sigma_tr);
	if constexpr (scatter) {
		classic *= sigma_t;
		guided_r *= sigma_r;
		guided_t *= sigma_tr;
	}
	// Accumulate the full weighted numerator before division. Even when
	// one wavelength is almost extinct there is no standalone tr / tiny_pdf.
	auto pdf = dot(channel_pdf, lerp(classic, lerp(guided_r, guided_t, prob_t), guided_ratio(channel_pdf)));
	Float3 transport = make_float3(0.0f);
	$if(pdf > 1e-30f) {
		transport = (channel_pdf * classic / pdf) * channel_sum(channel_pdf);
	};
	return transport;
}

Float4 sample_dwivedi_isotropic_phase(Expr<float3> channel_pdf, Expr<float3> scale,
		Expr<float3> prob_t, Expr<float3> slab_normal, UInt &rng) noexcept {
	auto phase_log = log((scale + 1.0f) / (scale - 1.0f));
	auto u = random_f(rng);
	auto phi = kTwoPi * random_f(rng);
	Float cosine;
	Float sign = 1.0f;
	auto ratio = guided_ratio(channel_pdf);
	$if(u < ratio) {
		auto s = sample_slab(rescale_rand(u, 0.0f, ratio), channel_pdf, prob_t);
		auto v = s.channel(scale);
		cosine = clamp(v - (v + 1.0f) * exp(-s.u * s.channel(phase_log)), -1.0f, 1.0f);
		sign = s.sign;
	}
	$else {
		// At g = 0 the classic phase is uniform in any frame.
		cosine = 1.0f - 2.0f * rescale_rand(u, ratio, 1.0f);
	};

	auto cos_z = sign * cosine;
	auto pdf_r = 1.0f / ((scale - cos_z) * phase_log * kTwoPi);
	auto pdf_t = 1.0f / ((scale + cos_z) * phase_log * kTwoPi);
	auto p = channel_pdf / channel_sum(channel_pdf);
	auto guided_pdf = dot(p, lerp(pdf_r, pdf_t, prob_t));
	auto phase_weight = kInvFourPi / lerp(kInvFourPi, guided_pdf, ratio);
	auto sine = sqrt(saturate(1.0f - cosine * cosine));
	auto tangent = onb_tangent(slab_normal);
	auto dir = sine * (cos(phi) * tangent + sin(phi) * cross(slab_normal, tangent)) + cos_z * slab_normal;
	return make_float4(normalize_or(dir, slab_normal), phase_weight);
}

SssExit walk_closed_volume(const RTScene &scene, const TriangleIntersection &entry, Expr<float3> start,
		Expr<float> thickness, Expr<float3> radius, Expr<float3> albedo, UInt &rng) noexcept {
	// Exhaustion, zero remaining energy and roulette all mean absorption.
	// Only an actual exit replaces the initial zero transport weight.
	SssExit result;
	auto alpha_ss = 1.0f - exp(albedo * (-11.43f + albedo * (15.38f - 13.91f * albedo)));
	auto sigma_t = 1.0f / radius;
	// For dark channels the fit can round to exactly one in float32. Keep
	// the phase logarithm and stretched extinction finite at grazing angles.
	auto scale = max(compute_dwivedi_scale(alpha_ss), make_float3(1.00000012f));
	auto slab_limit = 10.0f * max(radius.x, max(radius.y, radius.z));
	Float3 slab_origin = entry.world;
	Float3 slab_normal = entry.face;
	Float slab_thickness = ite(thickness <= slab_limit, thickness, -1.0f);
	Bool do_slab_search = false;
	Int interface_counter = 1;
	Float3 origin = start;
	auto u = random_f(rng);
	Float3 dir = sample_cosine(-entry.face, make_float2(u, random_f(rng)));
	Float3 weight = make_float3(1.0f);

	$for(step, kProgressiveBounces) {
		$if(channel_sum(weight) <= 0.0f) {
			$break;
		};
		$if(do_slab_search) {
			Int probe_iface = interface_counter;
			auto probe = scene.trace_sss_probe(entry, origin, -slab_normal, slab_limit, probe_iface);
			slab_thickness = ite(probe.valid, probe.distance, -1.0f);
			do_slab_search = false;
		};
		auto slab_cos = clamp(dot(dir, slab_normal), -1.0f, 1.0f);
		auto slab_z = clamp(dot(slab_origin - origin, slab_normal), 0.0f, max(slab_thickness, 0.0f));
		auto optical_depth = sigma_t * (slab_thickness - 2.0f * slab_z) / scale;
		auto prob_t = ite(slab_thickness > 0.0f,
				1.0f / (1.0f + exp(clamp(optical_depth, make_float3(-40.0f), make_float3(40.0f)))), make_float3(0.0f));
		auto flight = sample_guided_spectral_transmittance(random_f(rng), slab_cos, scale, sigma_t, prob_t, weight);
		auto hit = scene.trace_sss_probe(entry, origin, dir, flight, interface_counter);
		$if(!hit.valid) {
			origin += dir * flight;
			weight = alpha_ss * eval_guided_transmittance<true>(flight, slab_cos, scale, sigma_t, prob_t, weight);
			$if(channel_sum(weight) <= 0.0f) {
				$break;
			};
			auto phase = sample_dwivedi_isotropic_phase(weight, scale, prob_t, slab_normal, rng);
			dir = phase.xyz();
			weight *= phase.w;
			$if(step >= 3u) {
				auto survival = clamp(max(weight.x, max(weight.y, weight.z)), 0.05f, 1.0f);
				$if(random_f(rng) >= survival) {
					$break;
				};
				weight /= survival;
			};
			$continue;
		};

		weight = eval_guided_transmittance<false>(hit.distance, slab_cos, scale, sigma_t, prob_t, weight);
		auto fresnel = dielectric_fresnel_tir(abs(dot(dir, hit.smooth_normal)), kRelativeIOR);
		$if(random_f(rng) < fresnel) {
			// A smooth normal can reflect through the geometric boundary.
			auto refl = reflect(dir, hit.smooth_normal);
			$if(dot(refl, hit.geo_normal) >= 0.0f) {
				refl = reflect(dir, hit.geo_normal);
				$if(dot(refl, hit.geo_normal) >= 0.0f) {
					refl = -hit.geo_normal;
				};
			};
			dir = normalize_or(refl, -hit.geo_normal);
			origin = sss_offset_origin(hit.world, -hit.geo_normal, hit.distance);
			slab_origin = hit.world;
			slab_normal = hit.smooth_normal;
			do_slab_search = true;
			interface_counter = 1;
			$continue;
		};

		result.world = hit.world;
		result.normal = hit.smooth_normal;
		result.geo_normal = hit.geo_normal;
		result.weight = max(sanitize_finite(weight), make_float3(0.0f));
		$break;
	};
	return result;
}

// Sample one of three normalized Burley disks uniformly. Reuse the residual
// variate to invert its CDF as in subsurface_burley.slang: e^3 + 3e = 4(1-u).
Float3 sample_reflection(const RTScene &scene, const TriangleIntersection &entry, Expr<float3> start,
		Expr<float3> diffusion, UInt &queries_left, Expr<float2> u, SssExit &exit) noexcept {
	auto d = max(diffusion, make_float3(1e-9f));
	auto pick = 3.0f * u.x;
	auto scale = ite(pick < 1.0f, d.x, ite(pick < 2.0f, d.y, d.z));
	auto q = 1.0f - fract(pick);
	auto e = q * (4.0f - q * q) / 3.0f;
	for (int i = 0; i < 3; ++i) {
		e -= (e * (e * e + 3.0f) - 4.0f * q) / (3.0f * (e * e + 1.0f));
	}
	auto r = -3.0f * scale * log(clamp(e, 1e-8f, 1.0f));

	// Radial density p_i = (exp(-r/d_i) + exp(-r/(3d_i))) / (4d_i).
	// The balance estimator p_i / mean(p) is at most three. For the
	// interactive approximation limit the disk to the available energy
	// and retain the exact complement locally. Equal radii keep the full
	// diffusion footprint, and a constant irradiance has zero color noise.
	auto kernel = exp(-r / (3.0f * d));
	auto pdf = kernel * (1.0f + kernel * kernel) / d;
	auto balance = saturate(pdf / max(channel_sum(pdf), 1e-30f));

	// Both segments stay inside the receiver, even on folds. Condition
	// the projection depth on the radius rather than the selected channel.
	$if((r > 1e-6f) & (queries_left >= 2u)) {
		auto phi = kTwoPi * u.y;
		auto t = onb_tangent(entry.face);
		auto radial = cos(phi) * t + sin(phi) * cross(entry.face, t);
		auto offset = r * radial - min(r, dot(balance, d)) * entry.face;
		auto distance = length(offset);
		Int depth = 1;
		$for(leg, 2u) {
			auto project = leg == 1u;
			auto origin = ite(project, start + offset, start);
			auto dir = ite(project, entry.face, offset / distance);
			auto limit = ite(project, distance + length(start - entry.world), distance);
			auto hit = scene.trace_sss_probe(entry, origin, dir, limit, depth, std::addressof(queries_left));
			$if(hit.valid) {
				// A path that runs into the far wall keeps its entry site.
				$if(dot(hit.geo_normal, entry.face) > 0.0f) {
					exit.world = hit.world;
					exit.normal = hit.smooth_normal;
					exit.geo_normal = hit.geo_normal;
				};
				$break;
			};
		};
	};
	return saturate(3.0f * balance);
}

SssWalk walk_interactive(const RTScene &scene, const TriangleIntersection &entry, Expr<float3> start,
		Expr<float3> diffusion, Expr<float3> albedo, const Var<LcSubsurfaceProfile> &profile,
		Expr<float2> cone_u, Expr<float2> disk_u) noexcept {
	SssWalk result;
	UInt queries_left = kInteractiveQueries;
	auto front = ite(dot(entry.smooth_normal, entry.face) < 0.0f, -entry.smooth_normal, entry.smooth_normal);

	// Uniform solid angle in the opposite escape cone. Its footprint grows
	// with depth, filtering the outline of cavities behind the surface. Fold
	// directions below a tilted shading frame back into the geometric shell.
	auto critical_cos = sqrt(def(1.0f - kRelativeIOR * kRelativeIOR));
	auto mu = lerp(critical_cos, 1.0f, cone_u.x);
	auto phi = kTwoPi * cone_u.y;
	auto t = onb_tangent(front);
	auto ray = sqrt(saturate(1.0f - mu * mu)) * (cos(phi) * t + sin(phi) * cross(front, t)) - mu * front;
	auto dir = ray - 2.0f * max(dot(ray, entry.face), 0.0f) * entry.face;
	Int depth = 1;
	auto back = scene.trace_sss_probe(entry, start, dir, 1e20f, depth, std::addressof(queries_left));
	$if(back.valid) {
		result.valid = true;
		// The intrinsic isotropic walk can exit either side even with no
		// artist transmission. Budget the extra forward scattering from the
		// difference between the HG and isotropic masses in the escape cone.
		constexpr float g = kSssTransmissionAnisotropy;
		auto cone = 0.5f * (1.0f - critical_cos);
		auto hg_cone = ((1.0f - g * g) / (2.0f * g)) * (1.0f / (1.0f - g) - rsqrt(1.0f + g * g - 2.0f * g * critical_cos));
		auto facing = saturate(-dot(front, back.smooth_normal));
		auto chord = length(back.world - entry.world);
		// Fade negligible tails to zero before scheduling a back-site NEE.
		auto e = max(exp(-chord / max(3.0f * diffusion, make_float3(1e-9f))) - 1e-3f, make_float3(0.0f));
		auto scatter = saturate(profile.scatter.xyz());
		auto intrinsic = cone * e * scatter;
		// Integrated Burley tail and 5 cm profile cutoff, matching the
		// transmission pass. Evaluate the directional factor at the BSDF.
		auto tail = 0.25f * e * (3.0f + e * e);
		auto fade = saturate(31.0f * (1.0f - chord / 0.05f));
		auto boost = (hg_cone - cone) * clamp(profile.transmission.w, 0.0f, 2.0f) * fade;
		auto forward = boost * saturate(profile.transmission.xyz()) * tail;
		auto fraction = facing * ite(albedo > 0.0f, intrinsic + forward, make_float3(0.0f));

		// Reserve the same share in every channel to preserve the hue of
		// front-lit tissue. The peak at strength 2 is 2*hg_cone - cone < 1.
		auto reserve = max(fraction.x, max(fraction.y, fraction.z));
		result.p_transmit = reserve;
		result.transmission.world = back.world;
		result.transmission.normal = back.smooth_normal;
		result.transmission.geo_normal = back.geo_normal;
		result.transmission.weight = albedo * fraction;
		result.transmission_phase_weight = albedo * facing * forward;
		result.diffuse.world = entry.world;
		result.diffuse.normal = front;
		result.diffuse.geo_normal = entry.face;
		result.local_normal = front;
		// Scatter tint blends with the local response, independently of
		// transmission tint, as in the real-time Burley recombination.
		auto balance = scatter * sample_reflection(scene, entry, start, diffusion, queries_left, disk_u, result.diffuse);
		auto reflection = albedo * (1.0f - reserve);
		result.diffuse.weight = reflection * balance;
		result.local_weight = reflection * (1.0f - balance);
	};
	return result;
}

} // namespace

SssWalk sss_random_walk(const RTScene &scene, const Var<LcSubsurfaceProfile> &profile, Expr<float3> base_color,
		Expr<float3> world, Expr<float3> view, Expr<float> tolerance, bool progressive, UInt &rng,
		Expr<float2> cone_u, Expr<float2> disk_u) noexcept {
	SssWalk result;
	// Profile distances are diffuse mean free paths in centimeters. Convert
	// to world units before applying the Burley collision-radius fit.
	auto dmfp = max(profile.mean_free_path.xyz() * (0.01f * profile.mean_free_path.w * profile.scatter.w), make_float3(0.0f));
	auto A = progressive ? saturate(base_color * profile.scatter.xyz()) : saturate(base_color);
	$if(any(dmfp > 1e-5f) & any(A > 1e-5f)) {
		auto entry = scene.trace_sss_entry(world, view, tolerance);
		$if(entry.valid) {
			auto origin = sss_offset_origin(entry.world, -entry.face);
			auto search_v = A - 0.33f;
			auto diffusion = dmfp / (3.5f + 100.0f * search_v * search_v * search_v * search_v);
			if (progressive) {
				// Require a closed receiver. Its thickness guides the sampling
				// PDFs only and never scales the progressive throughput.
				Int probe_iface = 1;
				auto back = scene.trace_sss_probe(entry, origin, -entry.face, 1e20f, probe_iface);
				$if(back.valid) {
					auto perp_v = abs(A - 0.8f);
					auto perp_s = 1.85f - A + 7.0f * perp_v * perp_v * perp_v;
					auto radius = max(diffusion * (0.6f * perp_s), make_float3(1e-5f));
					result.valid = true;
					result.diffuse = walk_closed_volume(scene, entry, origin, back.distance, radius, A, rng);
				};
			} else {
				result = walk_interactive(scene, entry, origin, diffusion, A, profile, cone_u, disk_u);
			}
		};
	};
	return result;
}

} // namespace luisa_pt
