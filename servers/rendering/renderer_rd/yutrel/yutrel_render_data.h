/**************************************************************************/
/*  yutrel_render_data.h                                                 */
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

#include "yutrel_shader_program.h"

#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"

namespace RendererSceneRenderImplementation {

struct YutrelFrameData {
	// Matrices (384 bytes = 6 x 64-byte cachelines)
	float view_projection[4][4] = {};
	float inv_view_projection[4][4] = {};
	float projection[4][4] = {};
	float unjittered_view_projection[4][4] = {};
	float prev_unjittered_view_projection[4][4] = {};
	float prev_inv_view_projection[4][4] = {};
	// Camera vectors (48 bytes)
	float camera_position[4] = {};
	float prev_camera_position[4] = {};
	float camera_forward[4] = {};
	// Viewport & TAA jitter pairs (32 bytes)
	float viewport_origin[2] = {};
	float inv_viewport_size[2] = {};
	float jitter_uv[2] = {};
	float prev_jitter_uv[2] = {};
	// Scalars packed in 16-byte groups (48 bytes)
	uint32_t frame_index = 0;
	uint32_t history_valid = 0;
	float z_near = 0.0f;
	float z_far = 0.0f;
	float pre_exposure = 1.0f;
	float prev_pre_exposure = 1.0f;
	float exposure = 1.0f;
	float prev_exposure = 1.0f;
	float time = 0.0f;
	float delta_time = 0.0f;
	float prev_time = 0.0f;
	float _frame_pad1 = 0.0f;
};

static_assert(sizeof(YutrelFrameData) == 512);
static_assert(offsetof(YutrelFrameData, view_projection) == 0);
static_assert(offsetof(YutrelFrameData, inv_view_projection) == 64);
static_assert(offsetof(YutrelFrameData, projection) == 128);
static_assert(offsetof(YutrelFrameData, unjittered_view_projection) == 192);
static_assert(offsetof(YutrelFrameData, prev_unjittered_view_projection) == 256);
static_assert(offsetof(YutrelFrameData, prev_inv_view_projection) == 320);
static_assert(offsetof(YutrelFrameData, camera_position) == 384);
static_assert(offsetof(YutrelFrameData, prev_camera_position) == 400);
static_assert(offsetof(YutrelFrameData, camera_forward) == 416);
static_assert(offsetof(YutrelFrameData, viewport_origin) == 432);
static_assert(offsetof(YutrelFrameData, inv_viewport_size) == 440);
static_assert(offsetof(YutrelFrameData, jitter_uv) == 448);
static_assert(offsetof(YutrelFrameData, prev_jitter_uv) == 456);
static_assert(offsetof(YutrelFrameData, frame_index) == 464);
static_assert(offsetof(YutrelFrameData, history_valid) == 468);
static_assert(offsetof(YutrelFrameData, z_near) == 472);
static_assert(offsetof(YutrelFrameData, z_far) == 476);
static_assert(offsetof(YutrelFrameData, pre_exposure) == 480);
static_assert(offsetof(YutrelFrameData, prev_pre_exposure) == 484);
static_assert(offsetof(YutrelFrameData, exposure) == 488);
static_assert(offsetof(YutrelFrameData, prev_exposure) == 492);
static_assert(offsetof(YutrelFrameData, time) == 496);
static_assert(offsetof(YutrelFrameData, delta_time) == 500);
static_assert(offsetof(YutrelFrameData, prev_time) == 504);

struct alignas(16) YutrelInstanceData {
	enum Flags : uint32_t {
		COMPRESSED = 1,
		HAS_TANGENT = 2,
		HAS_COLOR = 4,
		HAS_UV2 = 8,
		NO_NORMAL = 16,
		MIRRORED = 32,
		STATIC_TRANSFORM = 64,
	};

	float model[3][4] = {};
	float normal[3][4] = {};
	float prev_model[3][4] = {};
	float aabb_position[3] = {};
	uint32_t flags = 0;
	float aabb_size[3] = {};
	uint32_t material_id = 0;
	float uv_scale[4] = {};
	float instance_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	float instance_custom[4] = {};

	void set_transform(const Transform3D &p_transform, const Basis &p_normal) {
		RendererRD::MaterialStorage::store_transform_transposed_3x4(p_transform, &model[0][0]);
		for (int row = 0; row < 3; row++) {
			for (int column = 0; column < 3; column++) {
				normal[row][column] = p_normal.rows[row][column];
			}
		}
	}

	void set_instance_data(const Color &p_color, const Color &p_custom) {
		instance_color[0] = p_color.r;
		instance_color[1] = p_color.g;
		instance_color[2] = p_color.b;
		instance_color[3] = p_color.a;
		instance_custom[0] = p_custom.r;
		instance_custom[1] = p_custom.g;
		instance_custom[2] = p_custom.b;
		instance_custom[3] = p_custom.a;
	}

	void set_compressed_aabb(const AABB &p_aabb) {
		flags |= COMPRESSED;
		for (int axis = 0; axis < 3; axis++) {
			aabb_position[axis] = p_aabb.position[axis];
			aabb_size[axis] = p_aabb.size[axis];
		}
	}
};

static_assert(sizeof(YutrelInstanceData) == 224);
static_assert(alignof(YutrelInstanceData) == 16);
static_assert(offsetof(YutrelInstanceData, model) == 0);
static_assert(offsetof(YutrelInstanceData, normal) == 48);
static_assert(offsetof(YutrelInstanceData, prev_model) == 96);
static_assert(offsetof(YutrelInstanceData, aabb_position) == 144);
static_assert(offsetof(YutrelInstanceData, flags) == 156);
static_assert(offsetof(YutrelInstanceData, aabb_size) == 160);
static_assert(offsetof(YutrelInstanceData, material_id) == 172);
static_assert(offsetof(YutrelInstanceData, uv_scale) == 176);
static_assert(offsetof(YutrelInstanceData, instance_color) == 192);
static_assert(offsetof(YutrelInstanceData, instance_custom) == 208);

struct YutrelPipelineTargets {
	RID render_target;
	RID scene_color;
	RID sss_diffuse;
	RID scene_depth;
	RID scene_depth_copy;
	RID scene_color_copy;
	RID path_tracer_accum;
	RID gbuffer_a;
	RID gbuffer_b;
	RID gbuffer_c;
	RID gbuffer_d;
	RID shadow_mask;
	RID primary_shadow_mask;
	RID ao_texture;
	RID rt_reflection_texture;
	RID velocity;
	RID reactive_mask;
	RID upscaled_color;
	RID output_depth;
	RID output_color;
	RID depth_framebuffer;
	RID base_framebuffer;
	RID decal_framebuffer;
	RID forward_framebuffer;
	RID lighting_framebuffer;
	RID sss_lighting_framebuffer;
	RID output_framebuffer;
	Rect2i region;
	Rect2i output_region;
	bool output_linear = false;

	RID get_lighting_framebuffer() const { return sss_lighting_framebuffer.is_valid() ? sss_lighting_framebuffer : lighting_framebuffer; }
};

struct YutrelDrawIndexedIndirectCommand {
	uint32_t index_count = 0;
	uint32_t instance_count = 1;
	uint32_t first_index = 0;
	int32_t vertex_offset = 0;
	uint32_t first_instance = 0;
};

static_assert(sizeof(YutrelDrawIndexedIndirectCommand) == 20);

struct YutrelScopedLabel {
	bool active = false;

	YutrelScopedLabel(Span<char> p_label, const Color &p_color = Color(0.5, 0.7, 0.9)) {
		if (!p_label.is_empty()) {
			RD::get_singleton()->draw_command_begin_label(p_label, p_color);
			active = true;
		}
	}

	~YutrelScopedLabel() {
		if (active) {
			RD::get_singleton()->draw_command_end_label();
		}
	}

	YutrelScopedLabel(const YutrelScopedLabel &) = delete;
	YutrelScopedLabel &operator=(const YutrelScopedLabel &) = delete;
};

class YutrelStorageBuffer {
	RID buffer;
	uint32_t capacity = 0;

public:
	~YutrelStorageBuffer() {
		if (buffer.is_valid()) {
			RD::get_singleton()->free_rid(buffer);
		}
	}

	RID get_buffer() const { return buffer; }

	template <typename T>
	bool upload(const LocalVector<T> &p_data, const char *p_name, BitField<RD::StorageBufferUsage> p_usage = 0) {
		if (p_data.is_empty()) {
			return true;
		}

		const uint64_t bytes = uint64_t(p_data.size()) * sizeof(T);
		RD *rd = RD::get_singleton();
		// Stay within both 32-bit RD buffer sizes and the device's maxStorageBufferRange.
		constexpr uint64_t hard_limit = uint64_t(1024) * 1024 * 1024;
		const uint64_t device_limit = rd->limit_get(RD::LIMIT_MAX_STORAGE_BUFFER_SIZE);
		const uint64_t limit = device_limit > 0 ? MIN(hard_limit, device_limit) : hard_limit;
		ERR_FAIL_COND_V(bytes > limit, false);

		if (bytes > capacity) {
			const uint32_t new_capacity = uint32_t(MIN(MAX(bytes, uint64_t(capacity) * 2), limit));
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

		const YutrelScopedLabel upload_label(p_name ? Span<char>(p_name, strlen(p_name)) : Span<char>(), Color(0.4, 0.7, 0.6));
		return rd->buffer_update(buffer, 0, uint32_t(bytes), p_data.ptr()) == OK;
	}
};

inline bool refresh_shader(YutrelShaderProgram &p_shader, const char *p_path, bool p_variable_path = false, const Vector<String> &p_entry_points = {}, int32_t p_push_descriptor_set = -1) {
	const uint64_t version = p_shader.get_version();
	if (p_variable_path || !p_shader.is_loaded()) {
		p_shader.load(p_path, p_entry_points, p_push_descriptor_set);
	}
	p_shader.poll_hot_reload();
	return p_shader.get_version() != version;
}

// Each opaque lighting pass lazily prepares the variant matching its active framebuffer.
struct YutrelLightingPipeline {
	YutrelShaderProgram shader;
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

struct YutrelComputeShader {
	YutrelShaderProgram shader;
	RID pipeline;
	CharString dispatch_label;

	~YutrelComputeShader();
	bool prepare(const char *p_path, const char *p_entry_point = nullptr, int32_t p_push_descriptor_set = -1);
};

inline YutrelComputeShader::~YutrelComputeShader() {
	if (pipeline.is_valid()) {
		RD::get_singleton()->free_rid(pipeline);
	}
}

inline bool YutrelComputeShader::prepare(const char *p_path, const char *p_entry_point, int32_t p_push_descriptor_set) {
	Vector<String> entries;
	if (p_entry_point && p_entry_point[0] != '\0') {
		entries.push_back(p_entry_point);
	}
	if (refresh_shader(shader, p_path, p_entry_point != nullptr, entries, p_push_descriptor_set)) {
		// YutrelShaderProgram frees the old shader and its dependent compute pipeline.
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

	const YutrelScopedLabel label(p_label, p_color);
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

} // namespace RendererSceneRenderImplementation
