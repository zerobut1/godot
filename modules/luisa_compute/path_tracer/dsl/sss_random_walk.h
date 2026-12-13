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
	SssExit transmission; // Only the interactive approximation splits direct lighting.
	Float p_transmit = 0.0f; // Conditional probability for the single diffuse continuation.
};

// UE's path tracing bias in meters. The general 256-ULP offset can jump
// across a millimeter-scale wall, or past a nearby occluder on exit.
inline Float3 sss_offset_origin(Expr<float3> world, Expr<float3> normal, Expr<float> distance = 0.0f) noexcept {
	auto p = abs(world);
	auto scale = max(max(p.x, p.y), max(p.z, distance));
	auto offset = as<float>(as<uint>(scale) + 16u) - scale;
	return world + normal * max(offset, 0.01f / 256.0f);
}

SssWalk sss_random_walk(const RTScene &scene, const Var<LcSubsurfaceProfile> &profile, Expr<float3> base_color,
		Expr<float3> world, Expr<float3> view, Expr<float> tolerance, bool progressive, UInt &rng) noexcept;

} // namespace luisa_pt
