/**************************************************************************/
/*  bsdf_standard.h                                                       */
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

#include "bsdf.h"

namespace luisa_pt {

// Indirect hits carry a single GGX lobe and Lambert diffuse.
void prepare_standard_only(StandardParams &s, Expr<float3> V, ImageFloat &dfg_lut, Expr<bool> has_dfg) noexcept;
BSDFEval evaluate_standard_only(const StandardParams &s, Expr<float3> V, Expr<float3> L) noexcept;
BSDFSample sample_standard_only(const StandardParams &s, Expr<float3> V, UInt &rng) noexcept;

// Standard also supplies the GGX lobes for skin and cornea.
BSDFEval evaluate_standard(const SurfaceParams &s, Expr<float3> V, Expr<float3> L, const BSDFSample *split_sample) noexcept;
void sample_standard(const SurfaceParams &s, Expr<float3> V, Expr<float> choice, Expr<float2> u,
		Expr<float> p_layer, Expr<float> p_spec, BSDFSample &sample) noexcept;

} // namespace luisa_pt
