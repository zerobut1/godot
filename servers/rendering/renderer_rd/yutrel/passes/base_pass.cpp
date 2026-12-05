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
		RD::PipelineDepthStencilState depth;
		depth.enable_depth_test = true;
		depth.enable_depth_write = true;
		depth.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
		setup_pipeline(depth_pipelines[0], depth_shader.get_shader(), depth, RD::PipelineColorBlendState::create_disabled(0));
	}
	return base_ready && depth_shader.get_shader().is_valid();
}

RID BasePass::_get_frame_set(RID p_shader, RID p_frame_buffer) const {
	return UniformSetCacheRD::get_singleton()->get_cache(p_shader, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, material_buffer.get_buffer()));
}

struct BasePassDraw {
	uint32_t draw_id;
};

bool BasePass::_render_depth(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, RID p_material_sampler) {
	RENDER_TIMESTAMP("Yutrel Depth Prepass");
	const YutrelScopedLabel pass_label("Yutrel Depth Prepass", Color(0.3, 0.5, 0.8));
	RD *rd = RD::get_singleton();
	const RID depth_shader_rid = depth_shader.get_shader();
	const RID depth_set = _get_frame_set(depth_shader_rid, p_frame_buffer);
	ERR_FAIL_COND_V(depth_set.is_null(), false);
	depth_material_sets.clear();
	depth_material_sets.reserve(material_albedos.size());
	const RID white_texture = material_bridge ? material_bridge->get_white_texture() : RID();
	RID cached_white_set;
	for (RID albedo : material_albedos) {
		RID set;
		if (albedo == white_texture && white_texture.is_valid()) {
			if (cached_white_set.is_null()) {
				cached_white_set = UniformSetCacheRD::get_singleton()->get_cache(depth_shader_rid, 1,
						RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, albedo), RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, p_material_sampler));
				ERR_FAIL_COND_V(cached_white_set.is_null(), false);
			}
			set = cached_white_set;
		} else {
			set = UniformSetCacheRD::get_singleton()->get_cache(depth_shader_rid, 1,
					RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, albedo), RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, p_material_sampler));
			ERR_FAIL_COND_V(set.is_null(), false);
		}
		depth_material_sets.push_back(set);
	}

	const RD::FramebufferFormatID format = rd->framebuffer_get_format(p_targets.depth_framebuffer);
	resolve_pass(format, CustomPass::DEPTH, depth_pipelines, geometry_bindings(depth_shader_rid, depth_set, p_frame_buffer), depth_material_sets);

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
	RID base_set;
	if (has_draws()) {
		ERR_FAIL_COND_V(!upload_geometry(), false);
		base_set = _get_frame_set(shader.get_shader(), p_frame_buffer);
		ERR_FAIL_COND_V(base_set.is_null() || !_render_depth(p_targets, p_frame_buffer, p_material_sampler), false);
	}

	RENDER_TIMESTAMP("Yutrel BasePass");
	const YutrelScopedLabel pass_label("Yutrel BasePass", Color(0.2, 0.7, 1.0));
	BitField<RD::DrawFlags> clear = RD::DRAW_CLEAR_COLOR_ALL;
	if (has_draws()) {
		resolve_pass(rd->framebuffer_get_format(p_targets.base_framebuffer), CustomPass::BASE, pipelines, geometry_bindings(shader.get_shader(), base_set, p_frame_buffer), material_sets);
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
