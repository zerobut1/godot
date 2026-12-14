/**************************************************************************/
/*  sky_sampling.cpp                                                      */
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

#include "sky_sampling.h"

#include "dsl/primary_sampler.h"

#include <luisa/dsl/shared.h>

namespace luisa_pt {

namespace {

constexpr uint32_t kRowLanes = 128u;
constexpr uint32_t kLaneItems = 8u;
constexpr uint32_t kTileWidth = kRowLanes * kLaneItems;
constexpr float kLuminanceFloor = 1e-5f;

UInt row_base(Expr<uint2> size, Expr<uint> y) noexcept {
	return size.y + 1u + y * (size.x + 1u);
}

} // namespace

bool SkySampling::compile(Device &p_device) {
	// A workgroup owns a row. Each lane scans a short contiguous run, then
	// shares its subtotal to obtain the offsets of the runs. The current
	// 1024-wide IBL source fits in one tile. Partial tiles are zero padded.
	Kernel1D rows = [](ImageFloat image, BufferFloat table) noexcept {
		set_block_size(kRowLanes);
		auto size = image.size();
		auto y = block_x();
		auto lane = thread_x();
		auto base = row_base(size, y);
		Shared<float> offsets{ kRowLanes };
		Float raw_sum = 0.0f;
		$if(lane == 0u) {
			table.write(base, 0.0f);
		};
		$for(tile, (size.x + kTileWidth - 1u) / kTileWidth) {
			auto start = tile * kTileWidth + lane * kLaneItems;
			Float local[kLaneItems];
			Float sum = 0.0f;
			for (uint32_t i = 0; i < kLaneItems; i++) {
				auto x = start + i;
				// Keep the external VkImage in SHADER_READ_ONLY_OPTIMAL.
				auto uv = (make_float2(make_uint2(x, y)) + 0.5f) / cast<float2>(size);
				auto rgb = image.sample(uv, 0.0f, SamplerFilter::POINT, SamplerAddress::EDGE).xyz();
				auto luma = dot(sanitize_finite(rgb), make_float3(0.2126f, 0.7152f, 0.0722f));
				sum += ite(x < size.x, max(luma, 0.0f), 0.0f);
				local[i] = sum;
			}
			offsets[lane] = sum;
			sync_block();
			$if(lane == 0u) {
				$for(i, kRowLanes) {
					Float run = offsets[i];
					offsets[i] = raw_sum;
					raw_sum += run;
				};
			};
			sync_block();
			Float offset = offsets[lane];
			for (uint32_t i = 0; i < kLaneItems; i++) {
				auto x = start + i;
				$if(x < size.x) {
					table.write(base + x + 1u, offset + local[i] + cast<float>(x + 1u) * kLuminanceFloor);
				};
			}
			sync_block();
		};
		$if(lane == 0u) {
			// Reuse the marginal segment for unpadded row masses until the
			// next dispatch, so a black sky is distinguishable from the floor.
			table.write(y + 1u, raw_sum);
		};
	};

	Kernel1D marginal = [](BufferFloat table, UInt2 size) noexcept {
		Float total = 0.0f;
		Float raw_total = 0.0f;
		table.write(0u, 0.0f);
		$for(y, size.y) {
			auto sin_theta = sin((cast<float>(y) + 0.5f) * (kPi / cast<float>(size.y)));
			auto raw_row = table.read(y + 1u);
			raw_total += raw_row * sin_theta;
			total += (raw_row + cast<float>(size.x) * kLuminanceFloor) * sin_theta;
			table.write(y + 1u, total);
		};
		$if(raw_total <= 1e-8f) {
			table.write(size.y, 0.0f);
		};
	};

	build_rows = p_device.compile(rows);
	build_marginal = p_device.compile(marginal);
	dummy_cdf = std::make_shared<Buffer<float>>(p_device.create_buffer<float>(1u));
	return build_rows && build_marginal && *dummy_cdf;
}

std::shared_ptr<Buffer<float>> SkySampling::record(Device &p_device, CommandList &r_commands,
		const std::shared_ptr<luisa::compute::Image<float>> &p_sky, uint64_t p_bake_hash, bool p_has_sky) {
	if (!p_has_sky) {
		return dummy_cdf;
	}
	const auto size = p_sky->size();
	const size_t elements = size.y + 1u + size_t(size.y) * (size.x + 1u);
	if (!cdf || cdf->size() < elements) {
		cdf = std::make_shared<Buffer<float>>(p_device.create_buffer<float>(elements));
		source.reset();
	}
	// Compare wrappers without keeping stale external VkImages alive. Check
	// in recording order so multiple viewports can share this table safely.
	if (source.lock() != p_sky || bake_hash != p_bake_hash) {
		// The same full buffer is written, read/written, then read by PT.
		// LC tracks both compute dependencies within this one command list.
		r_commands << build_rows(*p_sky, *cdf).dispatch(size.y * kRowLanes);
		r_commands << build_marginal(*cdf, size).dispatch(1u);
		source = p_sky;
		bake_hash = p_bake_hash;
	}
	return cdf;
}

Float2 SkyLight::direction_to_uv(Expr<float3> dir) const noexcept {
	auto s = params.sky_params.y;
	auto c = params.sky_params.z;
	auto x = c * dir.x - s * dir.z;
	auto z = s * dir.x + c * dir.z;
	auto radius = sqrt(x * x + z * z);
	auto u = fract(atan2(x, ite(radius > 0.0f, -z, 1.0f)) / kTwoPi + 0.5f);
	auto v = atan2(radius, clamp(dir.y, -1.0f, 1.0f)) * kInvPi;
	return make_float2(u, saturate(v));
}

Float3 SkyLight::radiance(Expr<float3> dir) const noexcept {
	auto uv = direction_to_uv(dir);
	// Repeat across the seam, clamp the filter footprint at the poles.
	auto edge = 0.5f / cast<float>(equirect.size().y);
	auto coord = make_float2(uv.x, clamp(uv.y, edge, 1.0f - edge));
	return equirect.sample(coord, 0.0f, SamplerFilter::LINEAR_POINT, SamplerAddress::REPEAT).xyz() * params.sky_params.x;
}

UInt SkyLight::invert_cdf(Expr<uint> base, Expr<uint> count, Expr<float> target) const noexcept {
	UInt lo = 0u;
	UInt hi = count;
	$while(hi > lo + 1u) {
		auto mid = (lo + hi) >> 1u;
		$if(cdf.read(base + mid) <= target) {
			lo = mid;
		}
		$else {
			hi = mid;
		};
	};
	return lo;
}

Float SkyLight::texel_pdf(Expr<uint2> size, Expr<uint> x, Expr<uint> y, Expr<float> total) const noexcept {
	auto base = row_base(size, y);
	auto row_mass = cdf.read(y + 1u) - cdf.read(y);
	auto col_mass = cdf.read(base + x + 1u) - cdf.read(base + x);
	auto row_total = cdf.read(base + size.x);
	// Uniform solid angle inside each selected texel. The sine product
	// avoids subtracting nearly equal cosines near the poles.
	auto dtheta = kPi / cast<float>(size.y);
	auto omega = (kTwoPi / cast<float>(size.x)) * 2.0f * sin(0.5f * dtheta) * sin((cast<float>(y) + 0.5f) * dtheta);
	return max(0.0f, row_mass * col_mass) / max(total * row_total * omega, 1e-30f);
}

Float SkyLight::sky_is_pdf(Expr<float3> dir) const noexcept {
	Float pdf = 0.0f;
	auto size = equirect.size();
	auto total = cdf.read(size.y);
	$if(total > 0.0f & params.sky_params.x > 0.0f) {
		auto xy = min(cast<uint2>(direction_to_uv(dir) * cast<float2>(size)), size - 1u);
		pdf = texel_pdf(size, xy.x, xy.y, total);
	};
	return pdf;
}

Float3 SkyLight::sample_sky_is(UInt &rng, Float &r_pdf, const PrimarySampler *primary, Expr<uint> dimension) const noexcept {
	r_pdf = 0.0f;
	Float3 dir = make_float3(0.0f, 1.0f, 0.0f);
	auto size = equirect.size();
	auto total = cdf.read(size.y);
	$if(total > 0.0f & params.sky_params.x > 0.0f) {
		auto select_uv = sample_pair(rng, primary, dimension);
		auto y = invert_cdf(0u, size.y, select_uv.x * total);
		auto base = row_base(size, y);
		auto x = invert_cdf(base, size.x, select_uv.y * cdf.read(base + size.x));
		r_pdf = texel_pdf(size, x, y, total);
		auto jitter = sample_pair(rng, primary, dimension + 1u);
		auto phi = ((cast<float>(x) + jitter.x) / cast<float>(size.x) - 0.5f) * kTwoPi;
		auto dtheta = kPi / cast<float>(size.y);
		auto ct = lerp(cos(cast<float>(y) * dtheta), cos(cast<float>(y + 1u) * dtheta), jitter.y);
		auto st = sqrt(saturate(1.0f - ct * ct));
		// Apply the inverse of direction_to_uv's world-to-sky rotation.
		auto s = params.sky_params.y;
		auto c = params.sky_params.z;
		auto sx = st * sin(phi);
		auto sz = -st * cos(phi);
		dir = make_float3(c * sx + s * sz, ct, -s * sx + c * sz);
	};
	return dir;
}

} // namespace luisa_pt
