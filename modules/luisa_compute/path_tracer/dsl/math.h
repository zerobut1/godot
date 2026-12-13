/**************************************************************************/
/*  math.h                                                                */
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

#pragma once

#include <luisa/dsl/func.h>
#include <luisa/dsl/rtx/accel.h>
#include <luisa/dsl/sugar.h>

namespace luisa_pt {

using namespace luisa::compute;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kInvPi = 1.0f / kPi;
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kMinNdotV = 1e-4f;
constexpr float kMinPerceptualRoughness = 0.045f;

inline Float3 normalize_or(Expr<float3> v, Expr<float3> fallback) noexcept {
	auto len_sq = dot(v, v);
	return ite(len_sq > 1e-12f, v * rsqrt(max(len_sq, 1e-12f)), fallback);
}

inline Float3 sanitize_finite(Expr<float3> c) noexcept {
	auto bad_x = luisa::compute::dsl::isnan(c.x) | luisa::compute::dsl::isinf(c.x);
	auto bad_y = luisa::compute::dsl::isnan(c.y) | luisa::compute::dsl::isinf(c.y);
	auto bad_z = luisa::compute::dsl::isnan(c.z) | luisa::compute::dsl::isinf(c.z);
	return make_float3(
			ite(bad_x, 0.0f, c.x),
			ite(bad_y, 0.0f, c.y),
			ite(bad_z, 0.0f, c.z));
}

inline Float3 srgb_to_linear(Expr<float3> c) noexcept {
	return ite(c <= 0.04045f, c / 12.92f, pow(max((c + 0.055f) / 1.055f, 0.0f), make_float3(2.4f)));
}

inline Float3 mul_3x4(Expr<float4> r0, Expr<float4> r1, Expr<float4> r2, Expr<float4> v) noexcept {
	return make_float3(dot(r0, v), dot(r1, v), dot(r2, v));
}

inline Float3 mul_normal_3x3(Expr<float4> r0, Expr<float4> r1, Expr<float4> r2, Expr<float3> v) noexcept {
	auto v4 = make_float4(v, 0.0f);
	return make_float3(dot(r0, v4), dot(r1, v4), dot(r2, v4));
}

inline Float3 wachter_offset_origin(Expr<float3> p, Expr<float3> n) noexcept {
	auto steps = make_int3(256.0f * n);
	auto off_i = as<int3>(p) + ite(p < 0.0f, -steps, steps);
	auto off = as<float3>(off_i);
	return ite(abs(p) < (1.0f / 32.0f), p + n * (1.0f / 65536.0f), off);
}

inline Float random_f(UInt &rng) noexcept {
	rng = rng * 747796405u + 2891336453u;
	auto word = ((rng >> ((rng >> 28u) + 4u)) ^ rng) * 277803737u;
	return cast<float>(((word >> 22u) ^ word) >> 8u) * (1.0f / 16777216.0f);
}

inline Float pow5(Expr<float> x) noexcept {
	auto x2 = x * x;
	return x2 * x2 * x;
}

inline Float3 F_Schlick(Expr<float3> f0, Expr<float> f90, Expr<float> lh) noexcept {
	return lerp(f0, make_float3(f90), pow5(saturate(1.0f - lh)));
}

inline Float D_GGX(Expr<float> alpha, Expr<float> nh) noexcept {
	auto a = nh * alpha;
	auto k = alpha / max(1.0f - nh * nh + a * a, 1e-8f);
	return k * k * kInvPi;
}

inline Float V_SmithGGX(Expr<float> alpha, Expr<float> nv, Expr<float> nl) noexcept {
	auto a2 = alpha * alpha;
	auto gv = nl * sqrt((nv - a2 * nv) * nv + a2);
	auto gl = nv * sqrt((nl - a2 * nl) * nl + a2);
	return 0.5f / max(gv + gl, 1e-8f);
}

inline Float3 sample_vndf(Expr<float3> v, Expr<float> alpha, Expr<float2> u) noexcept {
	auto vh = normalize(make_float3(alpha * v.xy(), v.z));
	auto t = normalize_or(make_float3(-vh.y, vh.x, 0.0f), make_float3(1.0f, 0.0f, 0.0f));
	auto angle = kTwoPi * u.y;
	auto r = sqrt(u.x);
	auto disk_x = r * cos(angle);
	auto disk_y = r * sin(angle);
	disk_y = lerp(sqrt(saturate(1.0f - disk_x * disk_x)), disk_y, 0.5f * (1.0f + vh.z));
	auto h = t * disk_x + cross(vh, t) * disk_y + vh * sqrt(saturate(1.0f - disk_x * disk_x - disk_y * disk_y));
	return normalize_or(make_float3(alpha * h.xy(), max(h.z, 0.0f)), make_float3(0.0f, 0.0f, 1.0f));
}

inline Float3 oct_decode(Expr<float2> encoded) noexcept {
	auto e = encoded * 2.0f - 1.0f;
	auto z = 1.0f - abs(e.x) - abs(e.y);
	auto xy = e - max(-z, 0.0f) * ite(e < 0.0f, make_float2(-1.0f), make_float2(1.0f));
	return normalize(make_float3(xy, z));
}

inline Float3 onb_tangent(Expr<float3> n) noexcept {
	auto up = ite(abs(n.z) < 0.99f, make_float3(0.0f, 0.0f, 1.0f), make_float3(0.0f, 1.0f, 0.0f));
	return normalize_or(cross(up, n), make_float3(1.0f, 0.0f, 0.0f));
}

inline Float3 sample_cosine(Expr<float3> n, Expr<float2> u) noexcept {
	auto t = onb_tangent(n);
	auto phi = kTwoPi * u.y;
	return sqrt(u.x) * (t * cos(phi) + cross(n, t) * sin(phi)) + n * sqrt(saturate(1.0f - u.x));
}

inline Float power_heuristic(Expr<float> a, Expr<float> b) noexcept {
	// Scale first, including for tiny densities near a black texel.
	auto scale = max(max(a, b), 1e-30f);
	auto x = a / scale;
	auto y = b / scale;
	return x * x / max(x * x + y * y, 1e-30f);
}

inline Float burley_opacity_blend(Expr<float> opacity) noexcept {
	return saturate((opacity - 0.1f) * 10.0f);
}

} // namespace luisa_pt
