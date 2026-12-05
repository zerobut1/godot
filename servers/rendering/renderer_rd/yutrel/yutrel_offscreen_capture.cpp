/**************************************************************************/
/*  yutrel_offscreen_capture.cpp                                          */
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

#include "yutrel_offscreen_capture.h"

#include "yutrel_scene_snapshot.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace RendererSceneRenderImplementation {

struct CaptureDrawData {
	uint32_t draw_id;
	uint32_t view_id;
};
static_assert(sizeof(CaptureDrawData) == 8);
static_assert(offsetof(CaptureDrawData, view_id) == 4);

static bool same_blend_state(const RD::PipelineColorBlendState &p_a, const RD::PipelineColorBlendState &p_b) {
	if (p_a.enable_logic_op != p_b.enable_logic_op || p_a.logic_op != p_b.logic_op || p_a.blend_constant != p_b.blend_constant || p_a.attachments.size() != p_b.attachments.size()) {
		return false;
	}
	if (p_a.attachments.ptr() == p_b.attachments.ptr()) {
		return true;
	}
	for (int i = 0; i < p_a.attachments.size(); i++) {
		const auto &a = p_a.attachments[i];
		const auto &b = p_b.attachments[i];
		if (a.enable_blend != b.enable_blend || a.color_blend_op != b.color_blend_op || a.alpha_blend_op != b.alpha_blend_op ||
				a.src_color_blend_factor != b.src_color_blend_factor || a.dst_color_blend_factor != b.dst_color_blend_factor ||
				a.src_alpha_blend_factor != b.src_alpha_blend_factor || a.dst_alpha_blend_factor != b.dst_alpha_blend_factor ||
				a.write_r != b.write_r || a.write_g != b.write_g || a.write_b != b.write_b || a.write_a != b.write_a) {
			return false;
		}
	}
	return true;
}

bool YutrelOffscreenCaptureBatch::prepare(const Config &p_config) {
	ERR_FAIL_COND_V(p_config.shader_path && !p_config.shader_path[0], false);
	ERR_FAIL_COND_V(p_config.color_attachment_count > RD::get_singleton()->limit_get(RD::LIMIT_MAX_FRAMEBUFFER_COLOR_ATTACHMENTS), false);
	const RD::PipelineColorBlendState &blend = p_config.blend_state;
	ERR_FAIL_COND_V(!blend.attachments.is_empty() && blend.attachments.size() != int(p_config.color_attachment_count), false);

	const uint64_t version = shader.get_version();
	shader.load(p_config.shader_path ? p_config.shader_path : "offscreen_surface_capture.slang");
	shader.poll_hot_reload();
	ERR_FAIL_COND_V(shader.get_shader().is_null(), false);

	if (shader.get_version() != version) {
		// RD invalidates sets dependent on the old shader. Keep the submitted geometry and texture bindings.
		material_sets.clear();
	} else if (pipeline_config.color_attachment_count == p_config.color_attachment_count &&
			pipeline_config.enable_depth_test == p_config.enable_depth_test && pipeline_config.enable_depth_write == p_config.enable_depth_write &&
			pipeline_config.depth_compare == p_config.depth_compare && pipeline_config.specialize_alpha_scissor == p_config.specialize_alpha_scissor &&
			same_blend_state(pipeline_config.blend_state, blend)) {
		return true;
	}

	ERR_FAIL_COND_V(!RD::get_singleton()->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), false);
	RD::PipelineDepthStencilState depth;
	depth.enable_depth_test = p_config.enable_depth_test;
	depth.enable_depth_write = p_config.enable_depth_write;
	depth.depth_compare_operator = p_config.depth_compare;
	setup_pipeline(pipelines[YutrelMaterialBridge::BLEND_MIX], shader.get_shader(), depth,
			blend.attachments.is_empty() ? RD::PipelineColorBlendState::create_disabled(int(p_config.color_attachment_count)) : blend);
	clear_programs();
	capture_pass = p_config.shader_path && String(p_config.shader_path) == "lumen/lumen_card_capture.slang" ? CustomPass::CARD : CustomPass::CAPTURE;
	pipeline_config = p_config;
	pipeline_config.shader_path = nullptr; // YutrelShaderProgram owns the module path.
	return true;
}

void YutrelOffscreenCaptureBatch::clear() {
	YutrelGeometryBatch::clear();
	views.clear();
	view_regions.clear();
}

Projection YutrelOffscreenCaptureBatch::build_ortho_view_projection(const Transform3D &p_camera_transform, Vector2 p_half_extents, float p_z_near, float p_z_far, bool p_reverse_z) {
	const Projection ortho = Projection::create_orthogonal(-p_half_extents.x, p_half_extents.x, -p_half_extents.y, p_half_extents.y, p_z_near, p_z_far);
	Projection correction;
	correction.set_depth_correction(true, p_reverse_z, true);
	return correction * ortho * Projection(p_camera_transform.affine_inverse());
}

uint32_t YutrelOffscreenCaptureBatch::add_view(const Projection &p_view_projection, const Rect2i &p_viewport, bool p_camera_mirrored, uint32_t p_user_data, uint32_t p_frame_index) {
	ERR_FAIL_COND_V(!p_viewport.has_area() || p_viewport.position.x < 0 || p_viewport.position.y < 0, UINT32_MAX);
	YutrelCaptureView view;
	for (int row = 0; row < 4; row++) {
		for (int column = 0; column < 4; column++) {
			view.view_projection[row][column] = float(p_view_projection.columns[column][row]);
		}
	}
	view.viewport_rect[0] = float(p_viewport.position.x);
	view.viewport_rect[1] = float(p_viewport.position.y);
	view.viewport_rect[2] = float(p_viewport.size.x);
	view.viewport_rect[3] = float(p_viewport.size.y);
	view.frame_index = p_frame_index;
	view.user_data = p_user_data;
	const uint32_t view_id = views.size();
	views.push_back(view);
	view_regions.push_back({ p_viewport, p_camera_mirrored });
	return view_id;
}

bool YutrelOffscreenCaptureBatch::add_instance(uint32_t p_view_id, const RenderGeometryInstanceBase &p_instance, YutrelMaterialBridge &p_bridge, bool p_include_transparent) {
	ERR_FAIL_UNSIGNED_INDEX_V(p_view_id, views.size(), false);
	if (!p_instance.data) {
		return false;
	}
	const uint32_t before = draws.size();
	add_geometry(p_instance, view_regions[p_view_id].camera_mirrored, p_bridge, p_include_transparent ? this : nullptr, {}, {}, nullptr, p_view_id);
	return draws.size() != before;
}

bool YutrelOffscreenCaptureBatch::add_instance(uint32_t p_view_id, const YutrelSceneInstanceSnapshot &p_snapshot, YutrelMaterialBridge &p_bridge, bool p_include_transparent) {
	return p_snapshot.active && p_snapshot.geometry != nullptr && add_instance(p_view_id, *p_snapshot.geometry, p_bridge, p_include_transparent);
}

bool YutrelOffscreenCaptureBatch::_resolve_capture_draws(RID p_framebuffer) {
	RD *rd = RD::get_singleton();
	const Size2i size = rd->framebuffer_get_size(p_framebuffer);
	for (const DrawItem &item : draws) {
		const Rect2i &tile = view_regions[item.view_id].viewport;
		ERR_FAIL_COND_V(tile.position.x > size.x - tile.size.x || tile.position.y > size.y - tile.size.y, false);
	}
	while (material_sets.size() < material_bindings.size()) {
		const RID set = YutrelMaterialBridge::get_uniform_set(shader.get_shader(), material_bindings[material_sets.size()]);
		ERR_FAIL_COND_V(set.is_null(), false);
		material_sets.push_back(set);
	}
	return true;
}

bool YutrelOffscreenCaptureBatch::render(RID p_framebuffer, BitField<RD::DrawFlags> p_clear_flags, const Vector<Color> &p_clear_colors, float p_clear_depth, Span<char> p_label, const Color &p_label_color) {
	if (!has_draws() && p_clear_flags == RD::DRAW_DEFAULT_ALL) {
		return true;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(!rd->framebuffer_is_valid(p_framebuffer), false);
	RID capture_set;
	if (has_draws()) {
		ERR_FAIL_COND_V(shader.get_shader().is_null() || !_resolve_capture_draws(p_framebuffer), false);
		ERR_FAIL_COND_V(!view_buffer.upload(views, "Yutrel Capture View SSBO") || !upload_geometry(), false);
		capture_set = UniformSetCacheRD::get_singleton()->get_cache(shader.get_shader(), 0,
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, view_buffer.get_buffer()),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, material_buffer.get_buffer()));
		ERR_FAIL_COND_V(capture_set.is_null(), false);
		resolve_pass(rd->framebuffer_get_format(p_framebuffer), capture_pass, pipelines, geometry_bindings(shader.get_shader(), capture_set, view_buffer.get_buffer()), material_sets, pipeline_config.specialize_alpha_scissor);
		for (const DrawItem &item : draws) {
			ERR_FAIL_COND_V(item.pipeline.is_null() || item.vertex_array.is_null(), false);
		}
		draws.sort_custom<ByViewPipelineMaterial>();
	}

	const YutrelScopedLabel label(p_label, p_label_color);
	const RD::DrawListID list = rd->draw_list_begin(p_framebuffer, p_clear_flags, p_clear_colors, p_clear_depth);
	ERR_FAIL_COND_V(list == RD::INVALID_ID, false);
	if (has_draws()) {
		uint32_t active_view = UINT32_MAX;
		RID bound_pipeline;
		DrawSets bound;
		RID bound_vertex_array;
		RID bound_index_array;
		BoundDynamicCull bound_cull;
		for (const DrawItem &item : draws) {
			if (active_view != item.view_id) {
				active_view = item.view_id;
				const Rect2i &tile = view_regions[active_view].viewport;
				rd->draw_list_set_viewport(list, Rect2(tile));
				// RD adds the active viewport origin to the scissor rectangle.
				rd->draw_list_enable_scissor(list, Rect2(Vector2(), tile.size));
			}
			if (bind_draw(list, item, bound_pipeline, bound, bound_vertex_array, bound_index_array, bound_cull)) {
				const CaptureDrawData draw = { item.instance_id, item.view_id };
				rd->draw_list_set_push_constant(list, &draw, sizeof(draw));
				rd->draw_list_draw(list, item.index_array.is_valid());
			}
		}
		rd->draw_list_disable_scissor(list);
	}
	rd->draw_list_end();
	return true;
}

} // namespace RendererSceneRenderImplementation
