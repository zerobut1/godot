/**************************************************************************/
/*  yutrel_custom_material.h                                              */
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

#include "yutrel_material_bridge.h"

#include "core/os/mutex.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"

#include "modules/slang/slang_compiler.h"

namespace RendererSceneRenderImplementation {

enum class CustomPass {
	BASE,
	DEPTH,
	SHADOW,
	TRANSPARENT,
	TRANSPARENT_RT,
	TRANSPARENT_LUMEN,
	TRANSPARENT_LUMEN_RT,
	CAPTURE,
	CARD,
	FORWARD_PREPASS,
	FORWARD,
	FORWARD_RT,
	FORWARD_TRANSPARENT,
	FORWARD_TRANSPARENT_RT,
	FORWARD_SHADOW,
	LIGHT_FUNCTION_SCREEN,
	LIGHT_FUNCTION_LUMEN,
	LIGHT_FUNCTION_VOLUMETRIC,
	SKY_SCREEN,
	SKY_IBL_CUBE,
	VOLUMETRIC_FOG_SETUP,
	DECAL
};

struct YutrelShaderSource {
	String code;
	String path;
	uint64_t version = 0;
	YutrelShaderRenderConfig render_config;
};

class YutrelShaderRegistry {
	static inline Mutex mutex;
	using CompileResult = SlangCompilerService::SlangCompileResult;
	struct Entry {
		YutrelShaderSource source;
		HashMap<CustomPass, CompileResult> passes;
	};
	static inline HashMap<RID, Entry> sources;
	static inline HashMap<RID, HashMap<String, uint64_t>> watched;
	static inline RID standard_shader_rid;
	static inline RID (*standard_shader_provider)() = nullptr;

public:
	static void publish(RID p_id, const YutrelShaderSource &p_source, const CompileResult &p_initial, CustomPass p_initial_pass = CustomPass::BASE);
	static Error compile_pass(RID p_id, const YutrelShaderSource &p_source, CustomPass p_pass, CompileResult &r_result);
	static bool get(RID p_id, YutrelShaderSource &r_source);
	static uint64_t get_version(RID p_id);
	static bool get_reflection(RID p_id, SlangCompilerService::SlangMaterialReflection &r_reflection, uint64_t &r_version);
	static void set_standard_shader_rid(RID p_id);
	static void set_standard_shader_provider(RID (*p_provider)());
	static RID get_standard_shader_rid();
	static bool load_builtin_material_source(const char *p_filename, String &r_code, String &r_path);
	static void erase(RID p_id);
	static void watch(RID p_id, const Vector<String> &p_paths, uint64_t p_version = 0);
	static void poll();
};

struct YutrelForwardDynamicStateTracker {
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

struct YutrelDecalDynamicStateTracker {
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

struct YutrelCustomProgram {
	RID shader;
	uint64_t version = 0;
	SlangCompilerService::SlangMaterialReflection reflection;
	PipelineCacheRD pipelines[YutrelMaterialBridge::BLEND_MODE_COUNT];
	HashMap<uint64_t, RID> state_pipelines;
	RID compute_pipeline;
	mutable RID cached_material_set;
	mutable RID cached_param_buffer;
	mutable uint64_t cached_texture_gen = 0;
	mutable uint64_t cached_texture_array_gen = 0;
	mutable uint64_t cached_texture_3d_gen = 0;
	bool compile(const YutrelShaderSource &p_source, CustomPass p_pass, RID p_id);
	RID get_compute_pipeline();
	RID get_state_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format,
			const YutrelPassRenderState &p_state, uint32_t p_color_attachment_count, bool p_transparent_reactive = false);
	RID get_decal_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format, const YutrelDecalRenderState &p_state);
	static void apply_forward_dynamic_state(RD::DrawListID p_list, const YutrelPassRenderState &p_state, bool p_mirrored, YutrelForwardDynamicStateTracker &r_tracker);
	static void apply_decal_dynamic_state(RD::DrawListID p_list, const YutrelDecalRenderState &p_state, bool p_mirrored, YutrelDecalDynamicStateTracker &r_tracker);
	RID material_set(RID p_param_buffer, YutrelMaterialBridge &p_bridge) const;
	RID uniform_set(uint32_t p_set, const LocalVector<RD::Uniform> &p_uniforms) const;
	~YutrelCustomProgram();
};

class YutrelCustomProgramCache {
	HashMap<Pair<RID, int>, YutrelCustomProgram *> programs;

public:
	YutrelCustomProgramCache() = default;
	YutrelCustomProgramCache(const YutrelCustomProgramCache &) = delete;
	YutrelCustomProgramCache &operator=(const YutrelCustomProgramCache &) = delete;
	~YutrelCustomProgramCache() { clear(); }

	void clear() {
		for (const KeyValue<Pair<RID, int>, YutrelCustomProgram *> &kv : programs) {
			if (kv.value) {
				memdelete(kv.value);
			}
		}
		programs.clear();
	}

	void evict_stale() {
		for (auto it = programs.begin(); it;) {
			const auto cur = it;
			++it;
			if (!cur->value || YutrelShaderRegistry::get_version(cur->key.first) != cur->value->version) {
				if (cur->value) {
					memdelete(cur->value);
				}
				programs.remove(cur);
			}
		}
	}

	template <typename SetupFn>
	YutrelCustomProgram *get_or_compile(RID p_shader_rid, uint64_t p_version, CustomPass p_pass, SetupFn &&p_setup) {
		const Pair<RID, int> key(p_shader_rid, int(p_pass));
		if (YutrelCustomProgram **cached = programs.getptr(key); cached && *cached && (*cached)->version == p_version) {
			return (*cached)->shader.is_valid() ? *cached : nullptr;
		}
		YutrelShaderSource source;
		if (!YutrelShaderRegistry::get(p_shader_rid, source) || source.version != p_version) {
			return nullptr;
		}
		if (YutrelCustomProgram **cached = programs.getptr(key); cached && *cached) {
			memdelete(*cached);
			*cached = nullptr;
		}
		YutrelCustomProgram *program = memnew(YutrelCustomProgram);
		programs[key] = program;
		if (!program->compile(source, p_pass, p_shader_rid)) {
			return nullptr;
		}
		p_setup(*program);
		return program;
	}

	YutrelCustomProgram *get_or_compile(RID p_shader_rid, uint64_t p_version, CustomPass p_pass) {
		return get_or_compile(p_shader_rid, p_version, p_pass, [](YutrelCustomProgram &) {});
	}
};

Error compile_custom_material(const YutrelShaderSource &p_source, CustomPass p_pass, SlangCompilerService::SlangCompileResult &r_result);

} // namespace RendererSceneRenderImplementation
