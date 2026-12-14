/**************************************************************************/
/*  lighting.cpp                                                          */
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

#include "lighting.h"

namespace luisa_pt {

namespace {

constexpr uint32_t kLocalLightIsSpot = yutrel::LocalLightData::IS_SPOT;
constexpr uint32_t kLocalLightHasShadow = yutrel::LocalLightData::HAS_SHADOW;
constexpr uint32_t kLocalLightIsRect = yutrel::LocalLightData::IS_RECT;
constexpr uint32_t kRectHasTexture = yutrel::LocalLightData::RECT_HAS_TEXTURE;

Float3 sample_sun_disk(Expr<float3> light_dir, Expr<float> tan_ang, Expr<float2> u) noexcept {
	auto tangent = onb_tangent(light_dir);
	auto angle = kTwoPi * u.y;
	auto r = tan_ang * sqrt(u.x);
	return normalize(light_dir + r * (cos(angle) * tangent + sin(angle) * cross(light_dir, tangent)));
}

// Ureña et al. (2013), matching rect_light_common.slang. Use the same
// endpoint-accurate asin fit to avoid cancellation for distant lights.
Float rect_asin(Expr<float> x) noexcept {
	auto a = saturate(abs(x));
	auto inner = a < 0.5f;
	auto a2 = ite(inner, a * a, 0.5f - 0.5f * a);
	auto r = ((0.100323f * a2 + 0.163288f) * a2 + 1.00011f) * ite(inner, a, sqrt(a2));
	return ite(x < 0.0f, -1.0f, 1.0f) * ite(inner, r, 0.5f * kPi - 2.0f * r);
}

Float2 sample_spherical_rect(Expr<float2> center, Expr<float> z, Expr<float2> extent,
		Expr<float2> xi, Float &inv_pdf) noexcept {
	auto lo = center - extent;
	auto hi = center + extent;
	auto z2 = z * z;
	auto n0 = -lo.y * rsqrt(z2 + lo.y * lo.y);
	auto n1 = hi.x * rsqrt(z2 + hi.x * hi.x);
	auto n2 = hi.y * rsqrt(z2 + hi.y * hi.y);
	auto n3 = -lo.x * rsqrt(z2 + lo.x * lo.x);
	auto k = rect_asin(n2 * n3) + rect_asin(n3 * n0);
	auto omega = rect_asin(n0 * n1) + rect_asin(n1 * n2) + k;
	Float2 point;
	$if(omega > 1e-3f) {
		auto au = xi.x * omega - k;
		auto sa = sin(au);
		auto fu = (cos(au) * n0 + n2) / ite(abs(sa) > 1e-8f, sa, 1e-8f);
		auto cu = rsqrt(max(fu * fu + n0 * n0, 1e-16f)) * ite(fu > 0.0f, 1.0f, -1.0f);
		auto x = clamp(z * cu * rsqrt(max(1.0f - cu * cu, 1e-16f)), lo.x, hi.x);
		auto d2 = x * x + z2;
		auto h0 = lo.y * rsqrt(d2 + lo.y * lo.y);
		auto h1 = hi.y * rsqrt(d2 + hi.y * hi.y);
		auto h = lerp(h0, h1, xi.y);
		auto y = h * sqrt(d2 / max(1.0f - h * h, 1e-16f));
		point = make_float2(x, clamp(y, lo.y, hi.y));
		inv_pdf = omega;
	}
	$else {
		// Tiny solid angles use uniform area sampling with the area-to-solid-angle Jacobian.
		point = lerp(lo, hi, xi);
		auto r2 = dot(point, point) + z2;
		inv_pdf = 4.0f * extent.x * extent.y * z * rsqrt(r2) / r2;
	};
	return point;
}

} // namespace

Float3 Lighting::evaluate_rect_texture(Expr<uint> offset, Expr<uint> scale, Expr<float2> uv) const noexcept {
	auto unpack = [](Expr<uint> v) noexcept {
		return make_float2(cast<float>(v & 65535u), cast<float>(v >> 16u)) * (1.0f / 65535.0f);
	};
	auto size = cast<float2>(area_light_atlas.size());
	auto tile_origin = round(unpack(offset) * size);
	auto tile_size = round(unpack(scale) * size);
	auto pixel_in_tile = clamp(uv * tile_size, make_float2(0.5f), tile_size - 0.5f);
	return area_light_atlas.sample((tile_origin + pixel_in_tile) / size, 0.0f, SamplerFilter::LINEAR_POINT, SamplerAddress::EDGE).xyz();
}

template <bool allow_sky_nee, bool standard_only>
DirectLighting Lighting::evaluate_nee(const std::conditional_t<standard_only, StandardParams, SurfaceParams> &surf,
		Expr<float3> world, Expr<float3> ray_origin, Expr<float3> Ng,
		Expr<float3> V, Expr<bool> has_bsdf_sample, Expr<float> bsdf_probability, UInt &rng,
		const PrimarySampler *primary, Expr<uint> site) const noexcept {
	DirectLighting direct;
	auto dir_count = params.counts.x;
	auto analytic_count = dir_count + params.counts.y;
	auto has_tlas = (params.flags.w & 2u) != 0u;
	UInt light_count = analytic_count;
	if constexpr (allow_sky_nee) {
		light_count += ite((params.flags.w & 1u) != 0u, 1u, 0u);
	}
	Bool two_sided = false;
	if constexpr (!standard_only) {
		two_sided = (surf.model == kShadingTwoSidedFoliage) | (surf.model == kShadingHair);
	}

	// One loop shares a single ray query and BSDF evaluation in the generated
	// shader. Each analytical emitter has exactly one strategy, with weight 1.
	$for(i, light_count) {
		Float3 L;
		Float3 rad;
		Float shadow_opacity = 1.0f;
		Float t_max = 1e20f;
		Float sky_pdf = 0.0f;
		// Reserve 0..15 for BSDF/SSS, 16..31 for sky, then one dimension
		// per emitter and site (surface or progressive volume exit).
		auto light_dimension = 32u + i * 4u + site;
		$if(i < dir_count) {
			auto dl = dir_lights.read(i);
			L = dl.direction.xyz();
			$if(dl.direction.w > 0.0f) {
				auto u = sample_pair(rng, primary, light_dimension);
				L = sample_sun_disk(dl.direction.xyz(), tan(dl.direction.w), u);
			};
			rad = dl.radiance_flags.xyz();
			shadow_opacity = cast<float>(as<uint>(dl.radiance_flags.w)) * (1.0f / 255.0f);
		}
		$elif(i < analytic_count) {
			auto ll = local_lights.read(i - dir_count);
			auto to_light = ll.pos_inv_range.xyz() - world;
			auto l_flags = ll.extra.w;
			auto inv_range = ll.pos_inv_range.w;
			auto is_rect = (l_flags & kLocalLightIsRect) != 0u;
			rad = ll.rad_attenuation.xyz();
			Float dist;
			Float atten;
			$if(is_rect) {
				auto tangent = ll.tangent_half_width.xyz();
				auto normal = ll.dir_spot_cos_outer.xyz();
				auto bitangent = cross(tangent, normal);
				auto center = make_float2(dot(to_light, tangent), dot(to_light, bitangent));
				auto z = -dot(to_light, normal);
				auto extent = make_float2(ll.tangent_half_width.w, as<float>(ll.rect.x));
				auto q = max(abs(center) - extent, make_float2(0.0f));
				auto d2 = z * z + dot(q, q);
				auto nd2 = d2 * inv_range * inv_range;
				$if(z <= 0.0f | nd2 >= 1.0f) {
					$continue;
				};
				auto u = sample_pair(rng, primary, light_dimension);
				Float inv_pdf;
				auto point = sample_spherical_rect(center, z, extent, u, inv_pdf);
				auto delta = point.x * tangent + point.y * bitangent - z * normal;
				dist = length(delta);
				L = delta / dist;
				auto w = 1.0f - nd2 * nd2;
				atten = w * w * pow(max(d2, 1e-8f), 1.0f - 0.5f * ll.rad_attenuation.w) * inv_pdf;
				$if((l_flags & kRectHasTexture) != 0u) {
					// Godot's area atlas maps the +X,+Y corner to the top left.
					auto uv = 0.5f - (point - center) * 0.5f / extent;
					rad *= evaluate_rect_texture(ll.rect.y, ll.rect.z, uv);
				};
			}
			$else {
				auto dist_sq = dot(to_light, to_light);
				auto range = as<float>(ll.extra.z);
				$if(dist_sq >= range * range | dist_sq <= 1e-10f) {
					$continue;
				};
				auto inv_dist = rsqrt(dist_sq);
				dist = dist_sq * inv_dist;
				L = to_light * inv_dist;
				Float spot_factor = 1.0f;
				$if((l_flags & kLocalLightIsSpot) != 0u) {
					auto scos = dot(-L, ll.dir_spot_cos_outer.xyz());
					auto cos_outer = ll.dir_spot_cos_outer.w;
					$if(scos <= cos_outer) {
						$continue;
					};
					auto rim = max(1e-4f, (1.0f - scos) / max(1.0f - cos_outer, 1e-4f));
					spot_factor = saturate(1.0f - pow(rim, as<float>(ll.extra.x)));
				};
				auto nd2 = dist_sq * (inv_range * inv_range);
				auto nd = max(1.0f - nd2 * nd2, 0.0f);
				atten = nd * nd * pow(max(dist, 0.0001f), -ll.rad_attenuation.w) * spot_factor;
			};
			$if(atten <= 0.0f) {
				$continue;
			};
			rad *= atten;
			shadow_opacity = ite((l_flags & kLocalLightHasShadow) != 0u, as<float>(ll.extra.y), 0.0f);
			t_max = max(0.0f, dist - 0.01f);
		}
		$else {
			if constexpr (allow_sky_nee) {
				L = sky.sample_sky_is(rng, sky_pdf, primary, 16u + site * 2u);
				$if(sky_pdf <= 0.0f) {
					$continue;
				};
				rad = sky.radiance(L);
			}
		};

		auto backside = dot(Ng, L) <= 0.0f;
		$if(backside & !two_sided) {
			$continue;
		};
		Float visibility = 1.0f;
		$if(has_tlas & shadow_opacity > 0.0f) {
			Float3 origin = ray_origin;
			if constexpr (!standard_only) {
				origin = ite(backside, wachter_offset_origin(world, -Ng), ray_origin);
			}
			auto occluded = scene.trace_shadow_ray(origin, L, 0.0f, t_max);
			visibility = ite(occluded, 1.0f - shadow_opacity, 1.0f);
			$if(visibility <= 0.0f) {
				$continue;
			};
		};

		BSDFEval eval;
		if constexpr (standard_only) {
			eval = evaluate_standard_only(surf, V, L);
		} else {
			eval = bsdf_evaluate(surf, V, L, visibility);
		}
		if constexpr (allow_sky_nee) {
			$if(i == analytic_count) {
				// Only a sky miss can reach this same emitter. At the depth
				// limit there is no continuation, so sky NEE has full weight.
				auto competitor = ite(has_bsdf_sample, bsdf_probability * eval.pdf, 0.0f);
				visibility *= power_heuristic(sky_pdf, competitor) / sky_pdf;
			};
		}
		direct.scene_color += eval.f_cos * rad * visibility;
		if constexpr (!standard_only) {
			direct.sss_diffuse += eval.sss_f_cos * rad * visibility;
		}
	};
	return direct;
}

template DirectLighting Lighting::evaluate_nee<true, false>(const SurfaceParams &, Expr<float3>, Expr<float3>, Expr<float3>, Expr<float3>, Expr<bool>, Expr<float>, UInt &, const PrimarySampler *, Expr<uint>) const noexcept;
template DirectLighting Lighting::evaluate_nee<false, false>(const SurfaceParams &, Expr<float3>, Expr<float3>, Expr<float3>, Expr<float3>, Expr<bool>, Expr<float>, UInt &, const PrimarySampler *, Expr<uint>) const noexcept;
template DirectLighting Lighting::evaluate_nee<true, true>(const StandardParams &, Expr<float3>, Expr<float3>, Expr<float3>, Expr<float3>, Expr<bool>, Expr<float>, UInt &, const PrimarySampler *, Expr<uint>) const noexcept;
template DirectLighting Lighting::evaluate_nee<false, true>(const StandardParams &, Expr<float3>, Expr<float3>, Expr<float3>, Expr<float3>, Expr<bool>, Expr<float>, UInt &, const PrimarySampler *, Expr<uint>) const noexcept;

} // namespace luisa_pt
