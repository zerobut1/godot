/**************************************************************************/
/*  bsdf.h                                                                */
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

#include "math.h"

namespace luisa_pt {

constexpr uint32_t kShadingStandard = 1u;
constexpr uint32_t kShadingSubsurfaceProfile = 2u;
constexpr uint32_t kShadingEye = 3u;
constexpr uint32_t kShadingHair = 4u;
constexpr uint32_t kShadingCloth = 5u;
constexpr uint32_t kShadingClearCoat = 6u;
constexpr uint32_t kShadingTwoSidedFoliage = 7u;

// Local DSL variables only. Prepare once per hit, then share the directional
// albedos and mixture probabilities between all NEE and continuation samples.
struct StandardParams {
	Float3 N;
	Float3 base_color;
	Float roughness;
	Float metallic;
	Float specular;

	Float nv;
	Float alpha;
	Float3 f0;
	Float f90;
	Float3 compensation;
	Float3 specular_albedo;
	Float3 diffuse;
	Float p_spec; // Conditional on selecting the base layer.
};

// Only rasterized primary hits supply the additional material payload.
struct SurfaceParams : StandardParams {
	UInt model = kShadingStandard;
	Float aux; // GBuffer B.a
	Float4 custom; // GBuffer D

	// Expected sample counts for base specular, base diffuse and layer.
	// Their sum can exceed one when both primary proposals are traced.
	Float3 proposal;
	Bool diffuse_only = false;
	Bool split_sss = false;

	Float dual_lobe_weight;
	Float secondary_alpha; // Second skin lobe or clear coat.
	Float3 secondary_compensation;
	Float3 custom_normal; // Coat, iris or fiber tangent.
	Float3 layer_color; // Cloth or foliage.
	Float coat_nv;
	Float transmission = 1.0f;
	Float p_layer;
	Float3 sheen_ltc;
	Float3 caustic_normal;
	Float caustic_inv_z;
};

// f_cos includes each lobe's projected area (already built into the fiber
// model). Densities are per steradian in world space.
struct BSDFEval {
	Float3 f_cos;
	Float pdf;
	Float sample_pdf = -1.0f; // Conditional density when sampling a separate lobe.
	Float3 sss_f_cos = make_float3(0.0f); // Diffuse routed to Burley, with the full material albedo.
};

struct BSDFSample {
	Float3 L;
	Float3 weight; // f_cos divided by the sampling density.
	Float pdf = 0.0f; // Competing density for sky MIS.
	Float sss_fraction = 0.0f; // Share of the path originating in skin or sclera diffuse.
	Bool is_specular = false;
	Bool valid = false;
};

void prepare_bsdf(SurfaceParams &s, Expr<float3> V, ImageFloat &dfg_lut, Expr<bool> has_dfg) noexcept;
BSDFEval bsdf_evaluate(const SurfaceParams &s, Expr<float3> V, Expr<float3> L, Expr<float> visibility = 1.0f,
		const BSDFSample *split_sample = nullptr) noexcept;
Float2 prepare_proposals(SurfaceParams &s, bool split) noexcept;
BSDFSample bsdf_sample(const SurfaceParams &s, Expr<float3> V, Expr<float3> u, bool split, Expr<bool> specular) noexcept;

} // namespace luisa_pt
