/**************************************************************************/
/*  sky_sampling.h                                                        */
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

#include <luisa/runtime/command_list.h>
#include <luisa/runtime/device.h>
#include <luisa/runtime/shader.h>

#include "dsl/math.h"
#include "types.h"

#include <memory>

namespace luisa_pt {

struct PrimarySampler;

// One LC-owned table contains H+1 marginal boundaries followed by H rows
// of W+1 conditional boundaries. Each segment starts at zero and ends at
// its unnormalized mass. A zero marginal total disables sky NEE.
class SkySampling {
	Shader1D<luisa::compute::Image<float>, Buffer<float>> build_rows;
	Shader1D<Buffer<float>, uint2> build_marginal;
	std::shared_ptr<Buffer<float>> cdf;
	std::shared_ptr<Buffer<float>> dummy_cdf;
	std::weak_ptr<luisa::compute::Image<float>> source;
	uint64_t bake_hash = 0;

public:
	bool compile(Device &p_device);
	// The caller retains the bound table until this dispatch retires.
	std::shared_ptr<Buffer<float>> record(Device &p_device, CommandList &r_commands,
			const std::shared_ptr<luisa::compute::Image<float>> &p_sky, uint64_t p_bake_hash, bool p_has_sky);
};

struct SkyLight {
	ImageFloat &equirect;
	BufferFloat &cdf;
	Var<LcPTParams> &params;

	Float3 radiance(Expr<float3> dir) const noexcept;
	Float3 sample_sky_is(UInt &rng, Float &r_pdf, const PrimarySampler *primary, Expr<uint> dimension) const noexcept;
	Float sky_is_pdf(Expr<float3> dir) const noexcept;

private:
	Float2 direction_to_uv(Expr<float3> dir) const noexcept;
	Float texel_pdf(Expr<uint2> size, Expr<uint> x, Expr<uint> y, Expr<float> total) const noexcept;
	UInt invert_cdf(Expr<uint> base, Expr<uint> count, Expr<float> target) const noexcept;
};

} // namespace luisa_pt
