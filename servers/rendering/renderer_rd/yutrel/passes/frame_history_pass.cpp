/**************************************************************************/
/*  frame_history_pass.cpp                                                */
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

#include "frame_history_pass.h"

#include "screen_space_compute.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace RendererSceneRenderImplementation {

void FrameHistoryPass::History::clear() {
	if (view.prev_scene_color.is_valid()) {
		RD::get_singleton()->free_rid(view.prev_scene_color);
	}
	if (view.prev_scene_depth.is_valid()) {
		RD::get_singleton()->free_rid(view.prev_scene_depth);
	}
	view = {};
}

bool FrameHistoryPass::History::ensure_size(Size2i p_size) {
	if (view.size == p_size) {
		return true;
	}
	clear();
	view.prev_scene_color = ScreenSpaceCompute::create_image(p_size, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, "Yutrel Previous Scene Color");
	view.prev_scene_depth = ScreenSpaceCompute::create_image(p_size, RD::DATA_FORMAT_R32_SFLOAT, "Yutrel Previous Scene Depth");
	if (view.prev_scene_color.is_null() || view.prev_scene_depth.is_null()) {
		clear();
		return false;
	}
	view.size = p_size;
	return true;
}

void FrameHistoryPass::capture(History &r_history, const YutrelPipelineTargets &p_targets) {
	r_history.invalidate();
	ERR_FAIL_COND(!p_targets.region.has_area() || !shader.prepare("frame_history_capture.slang"));
	ERR_FAIL_COND(!r_history.ensure_size(p_targets.region.size));

	using Uniform = RD::Uniform;
	const RID set = UniformSetCacheRD::get_singleton()->get_cache(shader.shader.get_shader(), 0,
			Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_targets.scene_color), Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.scene_depth),
			Uniform(RD::UNIFORM_TYPE_IMAGE, 2, r_history.view.prev_scene_color), Uniform(RD::UNIFORM_TYPE_IMAGE, 3, r_history.view.prev_scene_depth));
	ERR_FAIL_COND(set.is_null());

	static_assert(sizeof(Rect2i) == 16);
	const YutrelScopedLabel label("Yutrel Frame History Capture");
	ScreenSpaceCompute::dispatch({}, shader.pipeline, set, p_targets.region, p_targets.region.size);
	r_history.view.valid = true;
}

} // namespace RendererSceneRenderImplementation
