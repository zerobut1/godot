/**************************************************************************/
/*  hzb_pass.cpp                                                          */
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

#include "hzb_pass.h"

#include "screen_space_compute.h"

#include "core/math/math_funcs_binary.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace RendererSceneRenderImplementation {

void HZBPass::History::clear() {
	// RD frees dependent mip views and cached uniform sets with each parent texture.
	if (furthest_hzb.is_valid()) {
		RD::get_singleton()->free_rid(furthest_hzb);
		furthest_hzb = RID();
	}
	if (closest_hzb.is_valid()) {
		RD::get_singleton()->free_rid(closest_hzb);
		closest_hzb = RID();
	}
	mips.clear();
	hzb_size = Size2i();
	view_size = Size2i();
}

bool HZBPass::History::ensure_size(Size2i p_size) {
	if (hzb_size == p_size) {
		return true;
	}
	clear();
	uint32_t mip_count = 1;
	for (Size2i size = p_size; size.x > 1 || size.y > 1; size = (size / 2).maxi(1)) {
		++mip_count;
	}
	furthest_hzb = ScreenSpaceCompute::create_image(p_size, RD::DATA_FORMAT_R16_SFLOAT, "Yutrel Furthest HZB", mip_count);
	closest_hzb = ScreenSpaceCompute::create_image(p_size, RD::DATA_FORMAT_R16_SFLOAT, "Yutrel Closest HZB", mip_count);
	if (furthest_hzb.is_null() || closest_hzb.is_null()) {
		clear();
		return false;
	}

	RD *rd = RD::get_singleton();
	mips.resize(mip_count);
	for (uint32_t i = 0; i < mip_count; ++i) {
		Mip &mip = mips[i];
		mip.furthest = rd->texture_create_shared_from_slice({}, furthest_hzb, 0, i);
		mip.closest = rd->texture_create_shared_from_slice({}, closest_hzb, 0, i);
		if (mip.furthest.is_null() || mip.closest.is_null()) {
			clear();
			return false;
		}
	}
	hzb_size = p_size;
	return true;
}

HZBPass::View HZBPass::History::get_view() const {
	if (view_size == Size2i()) {
		return {};
	}
	const Vector2 uv_factor = Vector2(view_size) / (Vector2(hzb_size) * 2.0f);
	return { furthest_hzb, closest_hzb, hzb_size, view_size, uv_factor, Vector2(1, 1) / uv_factor, Vector2(1, 1) / Vector2(hzb_size), mips.size() };
}

void HZBPass::build(History &r_history, RID p_scene_depth, const Rect2i &p_region) {
	// Publish a view only once the entire chain for this frame has been recorded.
	r_history.view_size = Size2i();
	ERR_FAIL_COND(p_scene_depth.is_null() || !p_region.has_area() || !shader.prepare("hzb_build.slang"));
	const Size2i hzb_size(MAX(1u, Math::next_power_of_2(uint32_t(p_region.size.x)) >> 1),
			MAX(1u, Math::next_power_of_2(uint32_t(p_region.size.y)) >> 1));
	ERR_FAIL_COND(!r_history.ensure_size(hzb_size));

	struct BuildParams {
		Rect2i source_region;
		Size2i dest_size;
		uint32_t is_mip0;
		uint32_t padding;
	};
	static_assert(sizeof(BuildParams) == 32);
	static_assert(offsetof(BuildParams, dest_size) == 16);
	static_assert(offsetof(BuildParams, is_mip0) == 24);

	const YutrelScopedLabel label("Yutrel Build HZB");
	using Uniform = RD::Uniform;
	BuildParams params = { p_region, hzb_size, 1, 0 };
	RID src_furthest = p_scene_depth;
	RID src_closest = p_scene_depth;
	for (const History::Mip &mip : r_history.mips) {
		const RID set = UniformSetCacheRD::get_singleton()->get_cache(shader.shader.get_shader(), 0,
				Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, src_furthest), Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, src_closest),
				Uniform(RD::UNIFORM_TYPE_IMAGE, 2, mip.furthest), Uniform(RD::UNIFORM_TYPE_IMAGE, 3, mip.closest));
		ERR_FAIL_COND(set.is_null());
		ScreenSpaceCompute::dispatch({}, shader.pipeline, set, params, params.dest_size);
		src_furthest = mip.furthest;
		src_closest = mip.closest;
		params.source_region = Rect2i(Point2i(), params.dest_size);
		params.dest_size = (params.dest_size / 2).maxi(1);
		params.is_mip0 = 0;
	}
	r_history.view_size = p_region.size;
}

} // namespace RendererSceneRenderImplementation
