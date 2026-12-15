/**************************************************************************/
/*  motion_blur_pass.cpp                                                  */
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

#include "motion_blur_pass.h"

#include "screen_space_compute.h"

#include "servers/rendering/rendering_server_globals.h"

namespace yutrel {

namespace {

constexpr int TILE_SIZE = 16;

Size2i tile_extent(Size2i p_size) {
	return (p_size + Size2i(TILE_SIZE - 1, TILE_SIZE - 1)) / TILE_SIZE;
}

} // namespace

void MotionBlurPass::History::clear() {
	if (size == Size2i()) {
		return;
	}
	for (RID *image : { &tile_max, &neighbor_max, &output }) {
		if (image->is_valid()) {
			RD::get_singleton()->free_rid(*image);
			*image = RID();
		}
	}
	size = Size2i();
}

bool MotionBlurPass::History::allocate(Size2i p_size) {
	if (size == p_size) {
		return true;
	}
	clear();
	size = p_size;
	const Size2i tiles = tile_extent(size);
	tile_max = ScreenSpaceCompute::create_image(tiles, RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel Motion Tile Max");
	neighbor_max = ScreenSpaceCompute::create_image(tiles, RD::DATA_FORMAT_R16G16_SFLOAT, "Yutrel Motion Neighbor Max");
	output = ScreenSpaceCompute::create_image(size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel Motion Blur Output");
	if (tile_max.is_null() || neighbor_max.is_null() || output.is_null()) {
		clear();
		return false;
	}
	return true;
}

RID MotionBlurPass::render(History &h, RID p_hdr, Rect2i p_hdr_region, const SceneTextures &p_targets, RID p_frame_buffer, const MotionBlurSettings &p_settings) {
	ERR_FAIL_COND_V(!tile_max.prepare("post/motion_blur_tile_max.slang", nullptr, 0) ||
					!neighbor_max.prepare("post/motion_blur_neighbor_max.slang", nullptr, 0) ||
					!gather.prepare("post/motion_blur_gather.slang", nullptr, 0),
			RID());
	ERR_FAIL_COND_V(!h.allocate(p_hdr_region.size), RID());
	RENDER_TIMESTAMP("Yutrel Motion Blur");
	const ScopedGpuLabel pass_label("Yutrel Motion Blur", Color(0.75, 0.55, 0.9));
	using Uniform = RD::Uniform;
	using ScreenSpaceCompute::dispatch_push;
	struct MotionParams {
		Rect2i hdr_region;
		Size2i render_size;
		float amount, max_px;
		int32_t sample_count;
		uint32_t pad;
	};
	static_assert(sizeof(MotionParams) == 40 && offsetof(MotionParams, sample_count) == 32);
	const MotionParams params = { p_hdr_region, p_targets.region.size, p_settings.amount,
		p_settings.max_velocity_percent * 0.01f * h.size.x, p_settings.sample_count, 0 };
	const Uniform frame(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer);
	const Uniform velocity(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.velocity);
	const Uniform tile_uniforms[] = {
		frame,
		velocity,
		Uniform(RD::UNIFORM_TYPE_IMAGE, 2, h.tile_max),
	};
	// One 16x16 workgroup reduces each complete or partial output tile.
	dispatch_push("Motion Blur Tile Max", tile_max.pipeline, tile_uniforms, params, h.size);

	const Size2i tiles = tile_extent(h.size);
	static_assert(sizeof(Size2i) == 8);
	const Uniform neighbor_uniforms[] = {
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, h.tile_max),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 1, h.neighbor_max),
	};
	dispatch_push("Motion Blur Neighbor Max", neighbor_max.pipeline, neighbor_uniforms, tiles, tiles);

	const Uniform gather_uniforms[] = {
		frame,
		velocity,
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_targets.scene_depth),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, h.neighbor_max),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_hdr),
		Uniform(RD::UNIFORM_TYPE_IMAGE, 5, h.output),
	};
	dispatch_push("Motion Blur Reconstruction", gather.pipeline, gather_uniforms, params, h.size);
	return h.output;
}

} // namespace yutrel
