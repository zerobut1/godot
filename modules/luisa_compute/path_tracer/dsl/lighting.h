/**************************************************************************/
/*  lighting.h                                                            */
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

#include "bsdf_standard.h"
#include "primary_sampler.h"
#include "rt_scene.h"

#include "../sky_sampling.h"

#include <type_traits>

namespace luisa_pt {

struct DirectLighting {
	Float3 scene_color = make_float3(0.0f);
	Float3 sss_diffuse = make_float3(0.0f);
};

struct Lighting {
	const RTScene &scene;
	const SkyLight &sky;
	BufferVar<LcDirectionalLight> &dir_lights;
	BufferVar<LcLocalLight> &local_lights;
	ImageFloat &area_light_atlas;
	Var<LcPTParams> &params;

	// Specialize while building the kernel so secondary hits need neither
	// the sky distribution nor any of the primary material payload.
	template <bool allow_sky_nee = true, bool standard_only = false>
	DirectLighting evaluate_nee(const std::conditional_t<standard_only, StandardParams, SurfaceParams> &surf,
			Expr<float3> world, Expr<float3> ray_origin, Expr<float3> Ng,
			Expr<float3> V, Expr<bool> has_bsdf_sample, Expr<float> bsdf_probability, UInt &rng,
			const PrimarySampler *primary = nullptr, Expr<uint> site = 0u) const noexcept;

private:
	Float3 evaluate_rect_texture(Expr<uint> offset, Expr<uint> scale, Expr<float2> uv) const noexcept;
};

} // namespace luisa_pt
