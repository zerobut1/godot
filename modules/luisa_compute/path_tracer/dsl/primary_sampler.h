/**************************************************************************/
/*  primary_sampler.h                                                     */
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

// Vector (.rg) and scalar (.b) STBN in the renderer's stacked 128x128x64
// texture. A dimension names a sampling decision, independent of which
// other paths, materials, or lights were visited by this pixel.
struct PrimarySampler {
	ImageFloat &blue_noise;
	Expr<uint2> pixel;
	Expr<uint> sample_index;
	Expr<bool> available;

	Float3 next3(UInt &rng, Expr<uint> dimension) const noexcept {
		Float3 u;
		$if(available) {
			// R2 translations in 32-bit fixed point keep each dimension on a
			// continuous temporal sequence. Rescramble after every full cycle.
			auto index = dimension ^ ((sample_index >> 6u) * 0x9e3779b9u);
			auto x = (pixel.x + ((index * 0xc13fa9a9u) >> 25u)) & 127u;
			auto y = (pixel.y + ((index * 0x91e10da5u) >> 25u)) & 127u;
			auto texel = blue_noise.read(make_uint2(x, y + ((sample_index & 63u) << 7u))).xyz();

			// Preserve the high eight blue-noise bits and jitter inside each
			// bin. This resolves narrow CDF intervals and keeps log inputs open.
			auto bits = cast<uint>(random_f(rng) * 16777216.0f);
			auto jitter = make_uint3(bits & 255u, (bits >> 8u) & 255u, bits >> 16u);
			u = (round(texel * 255.0f) * 256.0f + cast<float3>(jitter) + 0.5f) * (1.0f / 65536.0f);
		}
		$else {
			auto x = random_f(rng);
			auto y = random_f(rng);
			auto z = random_f(rng);
			u = make_float3(x, y, z);
		};
		return u;
	}

	Float2 next2(UInt &rng, Expr<uint> dimension) const noexcept {
		return next3(rng, dimension).xy();
	}
};

// Progressive and secondary paths retain the original PCG sequence.
inline Float2 sample_pair(UInt &rng, const PrimarySampler *primary, Expr<uint> dimension) noexcept {
	if (primary) {
		return primary->next2(rng, dimension);
	}
	auto x = random_f(rng);
	auto y = random_f(rng);
	return make_float2(x, y);
}

} // namespace luisa_pt
