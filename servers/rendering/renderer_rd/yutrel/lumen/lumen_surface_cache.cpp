/**************************************************************************/
/*  lumen_surface_cache.cpp                                             */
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

#include "lumen_surface_cache.h"

#include "lumen_scene.h"

#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/indirect_lighting_provider.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

namespace RendererSceneRenderImplementation {

namespace {

struct CardCopyRect {
	int32_t src[2];
	int32_t dst[2];
	int32_t size[2];
	uint32_t padding[2];
};
static_assert(sizeof(CardCopyRect) == 32);
static_assert(offsetof(CardCopyRect, dst) == 8);
static_assert(offsetof(CardCopyRect, size) == 16);

Projection page_projection(const LumenCardOBB &p_world, const Vector4 &p_uv) {
	const Vector3 &e = p_world.extent;
	const real_t cx = (p_uv.x + p_uv.z - 1) * e.x;
	const real_t cy = (1 - p_uv.y - p_uv.w) * e.y;
	const Basis basis(p_world.axis_x, p_world.axis_y, p_world.axis_z);
	const Transform3D camera(basis, p_world.origin + basis.xform(Vector3(cx, cy, e.z)));
	const Vector2 half_extents(e.x * (p_uv.z - p_uv.x), e.y * (p_uv.w - p_uv.y));
	return YutrelOffscreenCaptureBatch::build_ortho_view_projection(camera, half_extents, 0, 2 * e.z, true);
}

} // namespace

void LumenSurfaceCache::Atlas::clear() {
	RD *rd = RD::get_singleton();
	if (framebuffer.is_valid()) {
		rd->free_rid(framebuffer);
		framebuffer = RID();
	}
	for (RID &layer : layers) {
		if (layer.is_valid()) {
			rd->free_rid(layer);
			layer = RID();
		}
	}
}

bool LumenSurfaceCache::Atlas::create(int p_size, bool p_physical) {
	clear();
	constexpr RD::DataFormat material_formats[LAYER_COUNT] = { RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::DATA_FORMAT_R8G8_UNORM, RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32, RD::DATA_FORMAT_R16_UNORM };
	constexpr RD::DataFormat capture_formats[LAYER_COUNT] = { RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::DATA_FORMAT_D32_SFLOAT };
	const char *names[LAYER_COUNT] = { "Albedo", "Normal", "Emissive", "Depth" };
	const Color clears[LAYER_COUNT] = { Color(0, 0, 0, 0), Color(0.5f, 0.5f, 0, 0), Color(0, 0, 0, 0), Color(1, 0, 0, 0) };
	RD *rd = RD::get_singleton();
	Vector<RID> attachments;
	for (int i = 0; i < LAYER_COUNT; ++i) {
		RD::TextureFormat format;
		format.width = format.height = p_size;
		format.format = p_physical ? material_formats[i] : capture_formats[i];
		format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | ((!p_physical && i == DEPTH) ? RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT);
		if (p_physical) {
			format.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
			if (rd->texture_is_format_supported_for_usage(format.format, format.usage_bits | RD::TEXTURE_USAGE_STORAGE_BIT)) {
				format.usage_bits |= RD::TEXTURE_USAGE_STORAGE_BIT;
			}
		}
		layers[i] = rd->texture_create(format, {});
		if (layers[i].is_null()) {
			clear();
			return false;
		}
		rd->set_resource_name(layers[i], String(p_physical ? "Lumen Surface Cache " : "Lumen Capture ") + names[i]);
		if (p_physical && rd->texture_clear(layers[i], clears[i], 0, 1, 0, 1) != OK) {
			clear();
			return false;
		}
		attachments.push_back(layers[i]);
	}
	framebuffer = rd->framebuffer_create(attachments);
	return framebuffer.is_valid();
}

bool LumenSurfaceCache::capture_pages(const IndirectLightingInputs &p_inputs, LumenScene &r_scene) {
	const uint64_t frame = RendererCompositor::get_singleton()->get_frame_number();
	if (frame != capture_frame) {
		capture_frame = frame;
		captures_this_frame = 0;
	}
	const uint32_t budget = LumenConstants::CARD_CAPTURES_PER_FRAME - captures_this_frame;
	if (!r_scene.has_pending_captures() || !budget) {
		return true;
	}
	batch.clear();
	LocalVector<CardCopyRect> rects;
	LocalVector<uint32_t> selected;
	Point2i cursor;
	int row_height = 0;
	const auto &instances = p_inputs.rt_scene.get_snapshot().instances;
	const uint32_t count = r_scene.page_count();
	const uint32_t start = capture_cursor % count;
	for (uint32_t n = 0; n < count && rects.size() < budget; ++n) {
		const uint32_t index = (start + n) % count;
		const LumenVirtualPage &page = r_scene.get_page(index);
		if (page.card_index == UINT32_MAX || page.captured || page.allocation.phys_page_coord.x < 0) {
			continue;
		}
		const Rect2i &dst = page.allocation.phys_atlas_rect;
		if (cursor.x + dst.size.x > CAPTURE_SIZE) {
			cursor = Point2i(0, cursor.y + row_height);
			row_height = 0;
		}
		if (cursor.y + dst.size.y > CAPTURE_SIZE) {
			break;
		}
		const LumenCard &card = r_scene.get_card(page.card_index);
		const uint32_t view = batch.add_view(page_projection(card.world, page.card_uv_rect), Rect2i(cursor, dst.size), false, index);
		batch.add_instance(view, instances[card.instance_slot], *p_inputs.material_bridge);
		rects.push_back({ { cursor.x, cursor.y }, { dst.position.x, dst.position.y }, { dst.size.x, dst.size.y }, {} });
		selected.push_back(index);
		cursor.x += dst.size.x;
		row_height = MAX(row_height, dst.size.y);
	}
	if (selected.is_empty()) {
		return true;
	}

	YutrelOffscreenCaptureBatch::Config config;
	config.shader_path = "lumen/lumen_card_capture.slang";
	if (!batch.prepare(config)) {
		return false;
	}
	if (refresh_shader(copy_shader, "lumen/lumen_card_copy.slang")) {
		copy_pipeline.setup(copy_shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, RD::PipelineColorBlendState::create_disabled(LAYER_COUNT));
	}
	RD *rd = RD::get_singleton();
	const RID shader = copy_shader.get_shader();
	ERR_FAIL_COND_V(shader.is_null(), false);
	const RID pipeline = copy_pipeline.get_render_pipeline(RD::INVALID_FORMAT_ID, rd->framebuffer_get_format(physical.framebuffer));
	ERR_FAIL_COND_V(pipeline.is_null() || !rect_buffer.upload(rects, "Lumen Card Copy Rects"), false);
	const RID set = UniformSetCacheRD::get_singleton()->get_cache(shader, 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, rect_buffer.get_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, staging.layers[ALBEDO]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, staging.layers[NORMAL]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, staging.layers[EMISSIVE]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, staging.layers[DEPTH]));
	ERR_FAIL_COND_V(set.is_null(), false);
	const Vector<Color> clears = { Color(0, 0, 0, 0), Color(0.5f, 0.5f, 0, 0), Color(0, 0, 0, 0) };
	if (!batch.render(staging.framebuffer, RD::DRAW_CLEAR_ALL, clears, 0.0f, "Lumen Card Capture")) {
		return false;
	}

	const YutrelScopedLabel label("Lumen Dilate And Copy Card Pages", Color(0.6f, 0.5f, 0.8f));
	const RD::DrawListID list = rd->draw_list_begin(physical.framebuffer, RD::DRAW_DEFAULT_ALL);
	ERR_FAIL_COND_V(list == RD::INVALID_ID, false);
	rd->draw_list_bind_render_pipeline(list, pipeline);
	rd->draw_list_bind_uniform_set(list, set, 0);
	const float inv_size = 1.0f / atlas_size;
	rd->draw_list_set_push_constant(list, &inv_size, sizeof(inv_size));
	rd->draw_list_draw(list, false, rects.size(), 6);
	rd->draw_list_end();

	for (uint32_t index : selected) {
		r_scene.mark_captured(index);
	}
	captures_this_frame += selected.size();
	capture_cursor = selected[selected.size() - 1] + 1;
	return true;
}

bool LumenSurfaceCache::update_and_capture(const IndirectLightingInputs &p_inputs, LumenScene &r_scene) {
	if (atlas_size != r_scene.get_atlas_size() || physical.framebuffer.is_null()) {
		if (!physical.create(r_scene.get_atlas_size(), true)) {
			return false;
		}
		atlas_size = r_scene.get_atlas_size();
		capture_cursor = 0;
	}
	if (staging.framebuffer.is_null() && !staging.create(CAPTURE_SIZE, false)) {
		return false;
	}
	if (!capture_pages(p_inputs, r_scene)) {
		return false;
	}
	return r_scene.upload();
}

} // namespace RendererSceneRenderImplementation
