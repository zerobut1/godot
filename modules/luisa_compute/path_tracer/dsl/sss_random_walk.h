/**************************************************************************/
/*  sss_random_walk.h                                                     */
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

#include "rt_scene.h"

namespace luisa_pt {

struct SssExit {
	Float3 world;
	Float3 normal; // Smooth exit shading normal.
	Float3 geo_normal;
	Float3 weight = make_float3(0.0f);
};

struct SssWalk {
	Bool valid = false; // False keeps the entry BSDF. A valid walk with zero weight was absorbed.
	SssExit diffuse; // The actual progressive exit, or the interactive reflection site.
	Float3 local_normal; // Smooth entry frame for diffuse scattering only.
	Float3 local_weight = make_float3(0.0f); // Interactive reflection retained at the entry.
	SssExit transmission; // Only the interactive approximation splits direct lighting.
	Float3 transmission_phase_weight = make_float3(0.0f); // Part of transmission.weight subject to HG.
	Float p_transmit = 0.0f; // Conditional probability for the single diffuse continuation.
};

constexpr float kSssTransmissionAnisotropy = 0.35f;

// Match subsurface_transmission.slang at the actual light direction. The walk
// already reserved the peak transmission, so use HG(cos theta) / HG(1).
inline Float sss_transmission_phase(Expr<float3> front, Expr<float3> view, Expr<float3> L) noexcept {
	constexpr float eta = 1.0f / 1.55f;
	constexpr float g = kSssTransmissionAnisotropy;
	auto n = ite(dot(front, view) > 0.0f, front, view);
	auto nv = saturate(dot(n, view));
	auto refr_v = eta * view + (sqrt(1.0f - eta * eta * (1.0f - nv * nv)) - eta * nv) * n;
	auto cosine = clamp(dot(-L, refr_v), -1.0f, 1.0f);
	auto inv = rsqrt(1.0f + (2.0f * g / ((1.0f - g) * (1.0f - g))) * (1.0f - cosine));
	auto back = saturate(-5.0f * dot(front, L));
	return back * back * (3.0f - 2.0f * back) * inv * inv * inv;
}

// UE's path tracing bias in meters. The general 256-ULP offset can jump
// across a millimeter-scale wall, or past a nearby occluder on exit.
inline Float3 sss_offset_origin(Expr<float3> world, Expr<float3> normal, Expr<float> distance = 0.0f) noexcept {
	auto p = abs(world);
	auto scale = max(max(p.x, p.y), max(p.z, distance));
	auto offset = as<float>(as<uint>(scale) + 16u) - scale;
	return world + normal * max(offset, 0.01f / 256.0f);
}

SssWalk sss_random_walk(const RTScene &scene, const Var<LcSubsurfaceProfile> &profile, Expr<float3> base_color,
		Expr<float3> world, Expr<float3> view, Expr<float> tolerance, bool progressive, UInt &rng,
		Expr<float2> cone_u, Expr<float2> disk_u) noexcept;

} // namespace luisa_pt
