/**************************************************************************/
/*  base_pass.cpp                                                         */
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

#include "base_pass.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

namespace RendererSceneRenderImplementation {

bool BasePass::prepare() {
	const bool base_ready = YutrelGeometryBatch::prepare();
	if (refresh_shader(depth_shader, "depth_prepass.slang")) {
		depth_template.depth.enable_depth_test = true;
		depth_template.depth.enable_depth_write = true;
		depth_template.depth.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
		depth_template.blends[0] = RD::PipelineColorBlendState::create_disabled(0);
		depth_template.mode_count = 1;
		setup_pipeline(depth_opaque_pipeline, depth_shader.get_shader(), depth_template.depth, depth_template.blends[0]);
	}
	return base_ready && depth_shader.get_shader().is_valid();
}

struct BasePassDraw {
	uint32_t draw_id;
};

bool BasePass::_render_depth(const YutrelPipelineTargets &p_targets, RID p_frame_buffer) {
	RENDER_TIMESTAMP("Yutrel Depth Prepass");
	const YutrelScopedLabel pass_label("Yutrel Depth Prepass", Color(0.3, 0.5, 0.8));
	RD *rd = RD::get_singleton();
	const RID depth_shader_rid = depth_shader.get_shader();
	const RID opaque_frame_set = UniformSetCacheRD::get_singleton()->get_cache(depth_shader_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()));
	ERR_FAIL_COND_V(opaque_frame_set.is_null(), false);

	PassBindings bindings = geometry_bindings(p_frame_buffer);
	bindings.opaque_shader = depth_shader_rid;
	bindings.opaque_frame = opaque_frame_set;
	bindings.opaque_pipeline = &depth_opaque_pipeline;

	const RD::FramebufferFormatID format = rd->framebuffer_get_format(p_targets.depth_framebuffer);
	resolve_pass(format, CustomPass::DEPTH, depth_template, bindings);

	const uint32_t draw_count = draws.size();
	depth_sort_keys.resize_uninitialized(draw_count);
	DepthSortKey *keys = depth_sort_keys.ptr();
	const DrawItem *draw_ptr = draws.ptr();
	for (uint32_t i = 0; i < draw_count; i++) {
		const DrawItem &item = draw_ptr[i];
		const uint32_t dist_bucket = item.distance <= 0.0f ? 0u : MIN(31u, uint32_t(item.distance * 0.25f));
		keys[i].shader_id = item.sets.shader.get_id();
		keys[i].pipeline_id = item.pipeline.get_id();
		keys[i].material_id = item.sets.material.get_id();
		keys[i].vertex_array_id = item.vertex_array.get_id();
		keys[i].bucket = (item.material.alpha_scissor ? 0x80000000u : 0u) | dist_bucket;
		keys[i].instance_id = item.instance_id;
		keys[i].draw_index = i;
		keys[i].cull_key = (item.mirrored ? 2u : 0u) | (item.double_sided ? 1u : 0u);
	}
	depth_sort_keys.sort_custom<ByDepthSortKey>();

	const RD::DrawListID list = rd->draw_list_begin(p_targets.depth_framebuffer, RD::DRAW_CLEAR_DEPTH | RD::DRAW_CLEAR_STENCIL, {}, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	BasePassDraw draw;
	draw_ordered(list, depth_sort_keys, draw);
	rd->draw_list_end();
	return true;
}

bool BasePass::render(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, RID p_material_sampler, const Color &p_clear_color, RenderingServerTypes::RenderInfo *p_render_info) {
	RD *rd = RD::get_singleton();
	if (has_draws()) {
		ERR_FAIL_COND_V(!upload_geometry() || !_render_depth(p_targets, p_frame_buffer), false);
	}

	RENDER_TIMESTAMP("Yutrel BasePass");
	const YutrelScopedLabel pass_label("Yutrel BasePass", Color(0.2, 0.7, 1.0));
	BitField<RD::DrawFlags> clear = RD::DRAW_CLEAR_COLOR_ALL;
	if (has_draws()) {
		resolve_pass(rd->framebuffer_get_format(p_targets.base_framebuffer), CustomPass::BASE, pipeline_template, geometry_bindings(p_frame_buffer));
		sort_pipeline_range(0, draws.size(), pipeline_sort_keys);
	} else {
		clear.set_flag(RD::DRAW_CLEAR_DEPTH);
		clear.set_flag(RD::DRAW_CLEAR_STENCIL);
	}
	const Color zero(0, 0, 0, 0);
	const RD::DrawListID list = rd->draw_list_begin(p_targets.base_framebuffer, clear, Vector<Color>{ p_clear_color, zero, zero, zero, zero, zero }, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	if (has_draws()) {
		BasePassDraw draw;
		draw_ordered(list, pipeline_sort_keys, draw, p_render_info);
	}
	rd->draw_list_end();
	return true;
}

} // namespace RendererSceneRenderImplementation
