/**************************************************************************/
/*  custom_shader_program.h                                               */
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

#include "material_types.h"

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/pair.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"

namespace yutrel {

class MaterialSystem;
struct ShaderSource;

struct ForwardStateTracker {
	bool initialized = false;
	RD::PolygonCullMode cull_mode = RD::POLYGON_CULL_BACK;
	RD::PolygonFrontFace front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	bool depth_test = false;
	bool depth_write = false;
	RD::CompareOperator depth_compare = RD::COMPARE_OP_ALWAYS;
	bool stencil_enabled = false;
	RD::StencilOperation stencil_fail = RD::STENCIL_OP_KEEP;
	RD::StencilOperation stencil_pass = RD::STENCIL_OP_KEEP;
	RD::StencilOperation stencil_depth_fail = RD::STENCIL_OP_KEEP;
	RD::CompareOperator stencil_compare = RD::COMPARE_OP_ALWAYS;
	uint32_t stencil_read_mask = 0xFF;
	uint32_t stencil_write_mask = 0xFF;
	uint32_t stencil_reference = 0;
};

struct DecalStateTracker {
	bool initialized = false;
	RD::PolygonCullMode cull_mode = RD::POLYGON_CULL_BACK;
	RD::PolygonFrontFace front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	bool depth_test = true;
	RD::CompareOperator depth_compare = RD::COMPARE_OP_GREATER_OR_EQUAL;
	float depth_bias = 0.0f;
	float slope_bias = 0.0f;
	bool stencil_enabled = false;
	RD::StencilOperation stencil_fail = RD::STENCIL_OP_KEEP;
	RD::StencilOperation stencil_pass = RD::STENCIL_OP_KEEP;
	RD::StencilOperation stencil_depth_fail = RD::STENCIL_OP_KEEP;
	RD::CompareOperator stencil_compare = RD::COMPARE_OP_ALWAYS;
	uint32_t stencil_read_mask = 0xFF;
	uint32_t stencil_write_mask = 0xFF;
	uint32_t stencil_reference = 0;
};

struct ShaderBindingUsage {
	HashMap<uint32_t, Vector<uint32_t>> active_bindings;

	bool uses(uint32_t p_set, uint32_t p_binding) const {
		const Vector<uint32_t> *bindings = active_bindings.getptr(p_set);
		return bindings && bindings->has(p_binding);
	}
};

struct CustomShaderProgram {
	RID shader;
	uint64_t version = 0;
	ShaderBindingUsage reflection;
	PipelineCacheRD pipelines[MATERIAL_BLEND_MODE_COUNT];
	HashMap<uint64_t, RID> state_pipelines;
	RID compute_pipeline;
	mutable RID cached_material_set;
	mutable RID cached_param_buffer;
	mutable uint64_t cached_texture_gen = 0;
	mutable uint64_t cached_texture_array_gen = 0;
	mutable uint64_t cached_texture_3d_gen = 0;

	bool compile(const ShaderSource &p_source, CustomPass p_pass, RID p_id);
	RID get_compute_pipeline();
	RID get_state_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format,
			const PassRenderState &p_state, uint32_t p_color_attachment_count, bool p_transparent_reactive = false);
	RID get_decal_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format, const DecalRenderState &p_state);
	static void apply_forward_dynamic_state(RD::DrawListID p_list, const PassRenderState &p_state, bool p_mirrored, ForwardStateTracker &r_tracker);
	static void apply_decal_dynamic_state(RD::DrawListID p_list, const DecalRenderState &p_state, bool p_mirrored, DecalStateTracker &r_tracker);
	RID material_set(RID p_param_buffer, MaterialSystem &p_bridge) const;
	RID uniform_set(uint32_t p_set, const LocalVector<RD::Uniform> &p_uniforms) const;
	~CustomShaderProgram();
};

class CustomPipelineCache {
	HashMap<Pair<RID, int>, CustomShaderProgram *> programs;

	CustomShaderProgram *_get_or_compile_impl(RID p_shader_rid, uint64_t p_version, CustomPass p_pass, bool &r_freshly_compiled);

public:
	CustomPipelineCache() = default;
	CustomPipelineCache(const CustomPipelineCache &) = delete;
	CustomPipelineCache &operator=(const CustomPipelineCache &) = delete;
	~CustomPipelineCache() { clear(); }

	void clear();
	void evict_stale();

	template <typename SetupFn>
	CustomShaderProgram *get_or_compile(RID p_shader_rid, uint64_t p_version, CustomPass p_pass, SetupFn &&p_setup) {
		bool freshly_compiled = false;
		CustomShaderProgram *program = _get_or_compile_impl(p_shader_rid, p_version, p_pass, freshly_compiled);
		if (program && freshly_compiled) {
			p_setup(*program);
		}
		return program;
	}

	CustomShaderProgram *get_or_compile(RID p_shader_rid, uint64_t p_version, CustomPass p_pass) {
		bool freshly_compiled = false;
		return _get_or_compile_impl(p_shader_rid, p_version, p_pass, freshly_compiled);
	}
};

} // namespace yutrel
