/**************************************************************************/
/*  rd_helpers.h                                                          */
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

#include "shader_program.h"

#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"

namespace yutrel {

struct ScopedGpuLabel {
	bool active = false;

	ScopedGpuLabel(Span<char> p_label, const Color &p_color = Color(0.5, 0.7, 0.9)) {
		if (!p_label.is_empty()) {
			RD::get_singleton()->draw_command_begin_label(p_label, p_color);
			active = true;
		}
	}

	~ScopedGpuLabel() {
		if (active) {
			RD::get_singleton()->draw_command_end_label();
		}
	}

	ScopedGpuLabel(const ScopedGpuLabel &) = delete;
	ScopedGpuLabel &operator=(const ScopedGpuLabel &) = delete;
};

class DynamicStorageBuffer {
	RID buffer;
	uint32_t capacity = 0;

public:
	~DynamicStorageBuffer() {
		clear();
	}

	void clear() {
		if (buffer.is_valid()) {
			RD::get_singleton()->free_rid(buffer);
			buffer = RID();
		}
		capacity = 0;
	}

	RID get_buffer() const { return buffer; }
	uint32_t get_capacity() const { return capacity; }

	bool ensure_capacity(uint64_t p_bytes, const char *p_name, BitField<RD::StorageBufferUsage> p_usage = 0) {
		if (p_bytes == 0) {
			return true;
		}

		RD *rd = RD::get_singleton();
		// Stay within both 32-bit RD buffer sizes and the device's maxStorageBufferRange.
		constexpr uint64_t hard_limit = uint64_t(1024) * 1024 * 1024;
		const uint64_t device_limit = rd->limit_get(RD::LIMIT_MAX_STORAGE_BUFFER_SIZE);
		const uint64_t limit = device_limit > 0 ? MIN(hard_limit, device_limit) : hard_limit;
		ERR_FAIL_COND_V(p_bytes > limit, false);

		if (p_bytes > capacity) {
			const uint32_t new_capacity = uint32_t(MIN(MAX(p_bytes, uint64_t(capacity) * 2), limit));
			const RID new_buffer = rd->storage_buffer_create(new_capacity, {}, p_usage);
			ERR_FAIL_COND_V(new_buffer.is_null(), false);
			rd->set_resource_name(new_buffer, p_name);
			if (buffer.is_valid()) {
				// UniformSetCacheRD removes dependent sets when their buffer is freed.
				rd->free_rid(buffer);
			}
			buffer = new_buffer;
			capacity = new_capacity;
		}
		return true;
	}

	template <typename T>
	bool upload(const LocalVector<T> &p_data, const char *p_name, BitField<RD::StorageBufferUsage> p_usage = 0) {
		if (p_data.is_empty()) {
			return true;
		}

		const uint64_t bytes = uint64_t(p_data.size()) * sizeof(T);
		if (!ensure_capacity(bytes, p_name, p_usage)) {
			return false;
		}

		const ScopedGpuLabel upload_label(p_name ? Span<char>(p_name, strlen(p_name)) : Span<char>(), Color(0.4, 0.7, 0.6));
		return RD::get_singleton()->buffer_update(buffer, 0, uint32_t(bytes), p_data.ptr()) == OK;
	}
};

inline bool refresh_shader(ShaderProgram &p_shader, const char *p_path, bool p_variable_path = false, const Vector<String> &p_entry_points = {}, int32_t p_push_descriptor_set = -1) {
	const uint64_t version = p_shader.get_version();
	if (p_variable_path || !p_shader.is_loaded()) {
		p_shader.load(p_path, p_entry_points, p_push_descriptor_set);
	}
	p_shader.poll_hot_reload();
	return p_shader.get_version() != version;
}

// Each opaque lighting pass lazily prepares the variant matching its active framebuffer.
struct LightingPipeline {
	ShaderProgram shader;
	PipelineCacheRD pipeline;

	RID prepare(const char *p_path, bool p_split, const char *p_fragment_entry = nullptr, bool p_write_sss = true, const char *p_vertex_entry = "vertex_main", int32_t p_push_descriptor_set = -1) {
		const Vector<String> entries = {
			String(p_vertex_entry ? p_vertex_entry : "vertex_main"),
			p_fragment_entry ? String(p_fragment_entry) : String(p_split ? "fragment_main_sss" : "fragment_main")
		};
		if (refresh_shader(shader, p_path, true, entries, p_push_descriptor_set)) {
			RD::PipelineColorBlendState blend;
			RD::PipelineColorBlendState::Attachment attachment;
			attachment.enable_blend = true;
			attachment.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
			attachment.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			attachment.write_a = false;
			blend.attachments.push_back(attachment);
			if (p_split) {
				RD::PipelineColorBlendState::Attachment sss_attachment = attachment;
				if (!p_write_sss) {
					sss_attachment.enable_blend = false;
					sss_attachment.write_r = false;
					sss_attachment.write_g = false;
					sss_attachment.write_b = false;
					sss_attachment.write_a = false;
				}
				blend.attachments.push_back(sss_attachment);
			}
			pipeline.setup(shader.get_shader(), RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, {}, blend);
		}
		return shader.get_shader();
	}
};

struct ComputePipeline {
	ShaderProgram shader;
	RID pipeline;
	CharString dispatch_label;

	~ComputePipeline();
	bool prepare(const char *p_path, const char *p_entry_point = nullptr, int32_t p_push_descriptor_set = -1);
};

inline ComputePipeline::~ComputePipeline() {
	if (pipeline.is_valid()) {
		RD::get_singleton()->free_rid(pipeline);
	}
}

inline bool ComputePipeline::prepare(const char *p_path, const char *p_entry_point, int32_t p_push_descriptor_set) {
	Vector<String> entries;
	if (p_entry_point && p_entry_point[0] != '\0') {
		entries.push_back(p_entry_point);
	}
	if (refresh_shader(shader, p_path, p_entry_point != nullptr, entries, p_push_descriptor_set)) {
		// ShaderProgram frees the old shader and its dependent compute pipeline.
		pipeline = RID();
	}
	if (pipeline.is_null() && shader.get_shader().is_valid()) {
		// Use the module name (and optional entry point) for multi-stage passes without formatting per dispatch.
		String label_name = String(p_path).get_file().get_basename();
		if (p_entry_point && p_entry_point[0] != '\0') {
			label_name += ":" + String(p_entry_point);
		}
		dispatch_label = label_name.utf8();
		pipeline = RD::get_singleton()->compute_pipeline_create(shader.get_shader());
	}
	return pipeline.is_valid();
}

inline void setup_dynamic_cull_pipeline(PipelineCacheRD &r_pipeline, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend) {
	RD::PipelineRasterizationState raster;
	// Godot's projection flips Y for Vulkan's positive-height viewport; cull mode and front face are set dynamically via EDS1.
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;
	r_pipeline.setup(p_shader, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, p_depth, p_blend,
			RD::DYNAMIC_STATE_CULL_MODE | RD::DYNAMIC_STATE_FRONT_FACE);
}

inline void apply_dynamic_cull(RD *p_rd, RD::DrawListID p_list, uint8_t p_cull_key, int8_t &r_cull_mode, int8_t &r_front_face) {
	const RD::PolygonCullMode cull = (p_cull_key & 1u) ? RD::POLYGON_CULL_DISABLED : RD::POLYGON_CULL_BACK;
	if (int8_t(cull) != r_cull_mode) {
		p_rd->draw_list_set_cull_mode(p_list, cull);
		r_cull_mode = int8_t(cull);
	}
	const RD::PolygonFrontFace face = (p_cull_key & 2u) ? RD::POLYGON_FRONT_FACE_COUNTER_CLOCKWISE : RD::POLYGON_FRONT_FACE_CLOCKWISE;
	if (int8_t(face) != r_front_face) {
		p_rd->draw_list_set_front_face(p_list, face);
		r_front_face = int8_t(face);
	}
}

inline void draw_fullscreen_push(Span<char> p_label, const Color &p_color, const Rect2i &p_region, RID p_framebuffer, PipelineCacheRD &p_pipeline, VectorView<RD::Uniform> p_uniforms, const void *p_constants = nullptr, uint32_t p_constants_size = 0, bool p_clear = false, RID p_scene_set = RID(), RID p_extra_set = RID(), uint32_t p_extra_set_index = 2) {
	RD *rd = RD::get_singleton();
	const RID pipeline = p_pipeline.get_render_pipeline(RD::INVALID_FORMAT_ID, rd->framebuffer_get_format(p_framebuffer));
	ERR_FAIL_COND(pipeline.is_null() || p_uniforms.size() == 0);

	const ScopedGpuLabel label(p_label, p_color);
	const Vector<Color> clear_colors = p_clear ? Vector<Color>{ Color(0, 0, 0, 0) } : Vector<Color>();
	const RD::DrawListID list = rd->draw_list_begin(p_framebuffer, p_clear ? RD::DRAW_CLEAR_COLOR_0 : RD::DRAW_DEFAULT_ALL, clear_colors, 0.0f, 0, p_region);
	rd->draw_list_bind_render_pipeline(list, pipeline);
	rd->draw_list_push_descriptors(list, p_uniforms, 0);
	if (p_scene_set.is_valid()) {
		rd->draw_list_bind_uniform_set(list, p_scene_set, 1);
	}
	if (p_extra_set.is_valid()) {
		rd->draw_list_bind_uniform_set(list, p_extra_set, p_extra_set_index);
	}
	if (p_constants) {
		rd->draw_list_set_push_constant(list, p_constants, p_constants_size);
	}
	rd->draw_list_draw(list, false, 1, 3);
	rd->draw_list_end();
}

} // namespace yutrel
