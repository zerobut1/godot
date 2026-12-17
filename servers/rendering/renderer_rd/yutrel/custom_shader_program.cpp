/**************************************************************************/
/*  custom_shader_program.cpp                                             */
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

#include "custom_shader_program.h"

#include "custom_material_compiler.h"
#include "material_system.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace yutrel {

bool CustomShaderProgram::compile(const ShaderSource &p_source, CustomPass p_pass, RID p_id) {
	version = p_source.version;
	SlangCompilerService::SlangCompileResult result;
	Error error = ShaderRegistry::compile_pass(p_id, p_source, p_pass, result);
	ERR_FAIL_COND_V_MSG(error != OK, false, result.diagnostics);
	Vector<RD::ShaderStageSPIRVData> stages;
	for (const auto &entry : result.entry_points) {
		RD::ShaderStage stage = RD::SHADER_STAGE_FRAGMENT;
		if (entry.stage == SlangCompilerService::ShaderStage::VERTEX) {
			stage = RD::SHADER_STAGE_VERTEX;
		} else if (entry.stage == SlangCompilerService::ShaderStage::COMPUTE) {
			stage = RD::SHADER_STAGE_COMPUTE;
		}
		stages.push_back({ stage, entry.spirv });
	}
	shader = RD::get_singleton()->shader_create_from_spirv(stages, vformat("Yutrel %s pass %d", p_source.path, int(p_pass)));
	reflection.active_bindings = std::move(result.reflection.active_bindings);
	return shader.is_valid();
}

RID CustomShaderProgram::get_compute_pipeline() {
	if (shader.is_null()) {
		return RID();
	}
	if (compute_pipeline.is_null()) {
		compute_pipeline = RD::get_singleton()->compute_pipeline_create(shader);
	}
	return compute_pipeline;
}

namespace {
RD::CompareOperator to_rd_depth_compare(DepthCompare p_cmp) {
	// Yutrel uses reversed-Z (near = 1.0, far = 0.0).
	switch (p_cmp) {
		case DepthCompare::LESS_EQUAL:
			return RD::COMPARE_OP_GREATER_OR_EQUAL;
		case DepthCompare::EQUAL:
			return RD::COMPARE_OP_EQUAL;
		case DepthCompare::LESS:
			return RD::COMPARE_OP_GREATER;
		case DepthCompare::ALWAYS:
			return RD::COMPARE_OP_ALWAYS;
		case DepthCompare::GREATER_EQUAL:
			return RD::COMPARE_OP_LESS_OR_EQUAL;
		case DepthCompare::GREATER:
			return RD::COMPARE_OP_LESS;
	}
	return RD::COMPARE_OP_GREATER_OR_EQUAL;
}

RD::CompareOperator to_rd_compare(CompareOp p_cmp) {
	switch (p_cmp) {
		case CompareOp::ALWAYS:
			return RD::COMPARE_OP_ALWAYS;
		case CompareOp::NEVER:
			return RD::COMPARE_OP_NEVER;
		case CompareOp::EQUAL:
			return RD::COMPARE_OP_EQUAL;
		case CompareOp::NOT_EQUAL:
			return RD::COMPARE_OP_NOT_EQUAL;
		case CompareOp::LESS:
			return RD::COMPARE_OP_LESS;
		case CompareOp::LESS_EQUAL:
			return RD::COMPARE_OP_LESS_OR_EQUAL;
		case CompareOp::GREATER:
			return RD::COMPARE_OP_GREATER;
		case CompareOp::GREATER_EQUAL:
			return RD::COMPARE_OP_GREATER_OR_EQUAL;
	}
	return RD::COMPARE_OP_ALWAYS;
}

RD::StencilOperation to_rd_stencil_op(StencilOp p_op) {
	switch (p_op) {
		case StencilOp::KEEP:
			return RD::STENCIL_OP_KEEP;
		case StencilOp::ZERO:
			return RD::STENCIL_OP_ZERO;
		case StencilOp::REPLACE:
			return RD::STENCIL_OP_REPLACE;
		case StencilOp::INCREMENT_CLAMP:
			return RD::STENCIL_OP_INCREMENT_AND_CLAMP;
		case StencilOp::DECREMENT_CLAMP:
			return RD::STENCIL_OP_DECREMENT_AND_CLAMP;
		case StencilOp::INVERT:
			return RD::STENCIL_OP_INVERT;
		case StencilOp::INCREMENT_WRAP:
			return RD::STENCIL_OP_INCREMENT_AND_WRAP;
		case StencilOp::DECREMENT_WRAP:
			return RD::STENCIL_OP_DECREMENT_AND_WRAP;
	}
	return RD::STENCIL_OP_KEEP;
}

RD::PipelineColorBlendState::Attachment to_rd_blend_attachment(const PassRenderState &p_state) {
	RD::PipelineColorBlendState::Attachment a;
	a.write_r = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_R) != 0;
	a.write_g = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_G) != 0;
	a.write_b = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_B) != 0;
	a.write_a = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_A) != 0;
	switch (p_state.blend) {
		case ForwardBlendMode::OPAQUE:
			a.enable_blend = false;
			break;
		case ForwardBlendMode::ALPHA:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case ForwardBlendMode::PREMULTIPLIED:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case ForwardBlendMode::MULTIPLY:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_SRC_COLOR;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case ForwardBlendMode::ADD:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case ForwardBlendMode::SUB:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.color_blend_op = RD::BLEND_OP_REVERSE_SUBTRACT;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
		case ForwardBlendMode::NONE:
			a.enable_blend = true;
			a.src_color_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			a.color_blend_op = RD::BLEND_OP_ADD;
			a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			a.alpha_blend_op = RD::BLEND_OP_ADD;
			break;
	}
	return a;
}
} // namespace

RID CustomShaderProgram::get_state_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format,
		const PassRenderState &p_state, uint32_t p_color_attachment_count, bool p_transparent_reactive) {
	if (shader.is_null()) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(!rd->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), RID());

	// Cull, front-face, depth test/write/compare, and stencil state are all dynamic via EDS1 + Vulkan 1.0 stencil dynamic states.
	uint64_t key = (uint64_t(p_state.blend) << 4) | uint64_t(p_state.color_write_mask & 0xFu);
	key ^= uint64_t(p_vertex_format) * 1099511628211ull;
	key ^= uint64_t(p_fb_format) * 0x9e3779b97f4a7c15ull;
	key ^= (uint64_t(p_color_attachment_count) << 56) ^ (uint64_t(p_transparent_reactive) << 63);
	if (const RID *cached = state_pipelines.getptr(key); cached && cached->is_valid()) {
		return *cached;
	}

	RD::PipelineRasterizationState raster;
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;

	RD::PipelineDepthStencilState depth;
	depth.enable_depth_test = true;
	depth.enable_depth_write = true;
	depth.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;

	RD::PipelineColorBlendState blend;
	if (p_color_attachment_count > 0) {
		blend.attachments.resize(p_color_attachment_count);
		if (p_transparent_reactive && p_color_attachment_count == 2) {
			blend.attachments.write[0] = to_rd_blend_attachment(p_state);
			auto &reactive = blend.attachments.write[1];
			reactive.enable_blend = true;
			reactive.color_blend_op = reactive.alpha_blend_op = RD::BLEND_OP_MAXIMUM;
			reactive.src_color_blend_factor = reactive.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			reactive.src_alpha_blend_factor = reactive.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			const bool write_reactive = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_RGB) != 0 &&
					p_state.blend != ForwardBlendMode::OPAQUE && p_state.blend != ForwardBlendMode::NONE;
			reactive.write_r = reactive.write_g = reactive.write_b = reactive.write_a = write_reactive;
		} else if (p_color_attachment_count == 1) {
			blend.attachments.write[0] = to_rd_blend_attachment(p_state);
		} else {
			for (uint32_t i = 0; i < p_color_attachment_count; ++i) {
				auto &a = blend.attachments.write[i];
				a.enable_blend = false;
				a.write_r = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_R) != 0;
				a.write_g = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_G) != 0;
				a.write_b = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_B) != 0;
				a.write_a = (p_state.color_write_mask & PassRenderState::COLOR_WRITE_A) != 0;
			}
		}
	}

	const BitField<RD::PipelineDynamicStateFlags> dynamic_states =
			RD::DYNAMIC_STATE_CULL_MODE |
			RD::DYNAMIC_STATE_FRONT_FACE |
			RD::DYNAMIC_STATE_DEPTH_TEST_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_WRITE_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_COMPARE_OP |
			RD::DYNAMIC_STATE_STENCIL_TEST_ENABLE |
			RD::DYNAMIC_STATE_STENCIL_OP |
			RD::DYNAMIC_STATE_STENCIL_COMPARE_MASK |
			RD::DYNAMIC_STATE_STENCIL_WRITE_MASK |
			RD::DYNAMIC_STATE_STENCIL_REFERENCE;

	const RID pipeline = rd->render_pipeline_create(shader, p_fb_format, p_vertex_format, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, depth, blend, dynamic_states, 0);
	ERR_FAIL_COND_V(pipeline.is_null(), RID());
	state_pipelines.insert(key, pipeline);
	return pipeline;
}

RID CustomShaderProgram::get_decal_pipeline(RD::VertexFormatID p_vertex_format, RD::FramebufferFormatID p_fb_format, const DecalRenderState &p_state) {
	if (shader.is_null()) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(!rd->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), RID());

	uint64_t key = (1ull << 62) | uint64_t(p_state.write_mask_bits()) | (uint64_t(p_state.color_blend) << 8);
	key ^= uint64_t(p_vertex_format) * 1099511628211ull;
	key ^= uint64_t(p_fb_format) * 0x9e3779b97f4a7c15ull;
	if (const RID *cached = state_pipelines.getptr(key); cached && cached->is_valid()) {
		return *cached;
	}

	RD::PipelineRasterizationState raster;
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;
	raster.depth_bias_enabled = true;

	RD::PipelineDepthStencilState depth;
	depth.enable_depth_test = true;
	depth.enable_depth_write = false;
	depth.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;

	// 4 GBuffer MRTs: scene_color (emissive), gbuffer_a (base_color, protect .a=ao),
	// gbuffer_b (normal, protect .a=aux), gbuffer_c (rough/metal/spec, protect .a=shading_model_id).
	// gbuffer_d and velocity are intentionally NOT bound to the decal framebuffer.
	RD::PipelineColorBlendState blend;
	blend.attachments.resize(4);

	// Attachment 0: scene_color (additive HDR emissive; .a preserved).
	{
		auto &a = blend.attachments.write[0];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_ONE;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = p_state.write_emissive;
		a.write_a = false;
	}

	// Attachment 1: gbuffer_a (sRGB hardware linear alpha or stain multiply; .a=material_ao preserved).
	{
		auto &a = blend.attachments.write[1];
		a.enable_blend = true;
		if (p_state.color_blend == DecalBlendMode::STAIN) {
			a.src_color_blend_factor = RD::BLEND_FACTOR_ZERO;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_SRC_COLOR;
		} else {
			a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
			a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		}
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = p_state.write_color;
		a.write_a = false;
	}

	// Attachment 2: gbuffer_b (linear 3D world normal; .a=gbuffer_b_aux preserved).
	{
		auto &a = blend.attachments.write[2];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = a.write_g = a.write_b = p_state.write_normal;
		a.write_a = false;
	}

	// Attachment 3: gbuffer_c (r=roughness, g=metallic, b=specular; .a=shading_model_id STRICTLY preserved).
	{
		auto &a = blend.attachments.write[3];
		a.enable_blend = true;
		a.src_color_blend_factor = RD::BLEND_FACTOR_SRC_ALPHA;
		a.dst_color_blend_factor = RD::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		a.color_blend_op = RD::BLEND_OP_ADD;
		a.src_alpha_blend_factor = RD::BLEND_FACTOR_ZERO;
		a.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		a.alpha_blend_op = RD::BLEND_OP_ADD;
		a.write_r = p_state.write_roughness;
		a.write_g = p_state.write_metallic;
		a.write_b = p_state.write_specular;
		a.write_a = false;
	}

	const BitField<RD::PipelineDynamicStateFlags> dynamic_states =
			RD::DYNAMIC_STATE_CULL_MODE |
			RD::DYNAMIC_STATE_FRONT_FACE |
			RD::DYNAMIC_STATE_DEPTH_TEST_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_WRITE_ENABLE |
			RD::DYNAMIC_STATE_DEPTH_COMPARE_OP |
			RD::DYNAMIC_STATE_DEPTH_BIAS |
			RD::DYNAMIC_STATE_STENCIL_TEST_ENABLE |
			RD::DYNAMIC_STATE_STENCIL_OP |
			RD::DYNAMIC_STATE_STENCIL_COMPARE_MASK |
			RD::DYNAMIC_STATE_STENCIL_WRITE_MASK |
			RD::DYNAMIC_STATE_STENCIL_REFERENCE;

	const RID pipeline = rd->render_pipeline_create(shader, p_fb_format, p_vertex_format, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, depth, blend, dynamic_states, 0);
	ERR_FAIL_COND_V(pipeline.is_null(), RID());
	state_pipelines.insert(key, pipeline);
	return pipeline;
}

void CustomShaderProgram::apply_forward_dynamic_state(RD::DrawListID p_list, const PassRenderState &p_state, bool p_mirrored, ForwardStateTracker &r_tracker) {
	RD *rd = RD::get_singleton();
	RD::PolygonCullMode cull_mode = RD::POLYGON_CULL_BACK;
	switch (p_state.cull) {
		case CullMode::BACK:
			cull_mode = RD::POLYGON_CULL_BACK;
			break;
		case CullMode::FRONT:
			cull_mode = RD::POLYGON_CULL_FRONT;
			break;
		case CullMode::DISABLED:
			cull_mode = RD::POLYGON_CULL_DISABLED;
			break;
	}
	const RD::PolygonFrontFace front_face = p_mirrored ? RD::POLYGON_FRONT_FACE_COUNTER_CLOCKWISE : RD::POLYGON_FRONT_FACE_CLOCKWISE;
	const bool depth_write = p_state.depth_write;
	const RD::CompareOperator depth_compare = to_rd_depth_compare(p_state.depth_test);
	const bool depth_test = (p_state.depth_test != DepthCompare::ALWAYS) || depth_write;
	const bool stencil_enabled = p_state.stencil.enabled;
	const RD::StencilOperation stencil_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.fail_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_pass = stencil_enabled ? to_rd_stencil_op(p_state.stencil.pass_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_depth_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.depth_fail_op) : RD::STENCIL_OP_KEEP;
	const RD::CompareOperator stencil_compare = stencil_enabled ? to_rd_compare(p_state.stencil.compare_op) : RD::COMPARE_OP_ALWAYS;
	const uint32_t stencil_read_mask = stencil_enabled ? uint32_t(p_state.stencil.read_mask) : 0xFFu;
	const uint32_t stencil_write_mask = stencil_enabled ? uint32_t(p_state.stencil.write_mask) : 0xFFu;
	const uint32_t stencil_reference = stencil_enabled ? uint32_t(p_state.stencil.reference) : 0u;

	const bool force = !r_tracker.initialized;
	if (force || cull_mode != r_tracker.cull_mode) {
		rd->draw_list_set_cull_mode(p_list, cull_mode);
		r_tracker.cull_mode = cull_mode;
	}
	if (force || front_face != r_tracker.front_face) {
		rd->draw_list_set_front_face(p_list, front_face);
		r_tracker.front_face = front_face;
	}
	if (force || depth_test != r_tracker.depth_test) {
		rd->draw_list_set_depth_test_enable(p_list, depth_test);
		r_tracker.depth_test = depth_test;
	}
	if (force || depth_write != r_tracker.depth_write) {
		rd->draw_list_set_depth_write_enable(p_list, depth_write);
		r_tracker.depth_write = depth_write;
	}
	if (force || depth_compare != r_tracker.depth_compare) {
		rd->draw_list_set_depth_compare_op(p_list, depth_compare);
		r_tracker.depth_compare = depth_compare;
	}
	if (force || stencil_enabled != r_tracker.stencil_enabled) {
		rd->draw_list_set_stencil_test_enable(p_list, stencil_enabled);
		r_tracker.stencil_enabled = stencil_enabled;
	}
	if (force || stencil_fail != r_tracker.stencil_fail || stencil_pass != r_tracker.stencil_pass ||
			stencil_depth_fail != r_tracker.stencil_depth_fail || stencil_compare != r_tracker.stencil_compare) {
		rd->draw_list_set_stencil_op(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_fail, stencil_pass, stencil_depth_fail, stencil_compare);
		r_tracker.stencil_fail = stencil_fail;
		r_tracker.stencil_pass = stencil_pass;
		r_tracker.stencil_depth_fail = stencil_depth_fail;
		r_tracker.stencil_compare = stencil_compare;
	}
	if (force || stencil_read_mask != r_tracker.stencil_read_mask) {
		rd->draw_list_set_stencil_compare_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_read_mask);
		r_tracker.stencil_read_mask = stencil_read_mask;
	}
	if (force || stencil_write_mask != r_tracker.stencil_write_mask) {
		rd->draw_list_set_stencil_write_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_write_mask);
		r_tracker.stencil_write_mask = stencil_write_mask;
	}
	if (force || stencil_reference != r_tracker.stencil_reference) {
		rd->draw_list_set_stencil_reference(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_reference);
		r_tracker.stencil_reference = stencil_reference;
	}
	r_tracker.initialized = true;
}

void CustomShaderProgram::apply_decal_dynamic_state(RD::DrawListID p_list, const DecalRenderState &p_state, bool p_mirrored, DecalStateTracker &r_tracker) {
	RD *rd = RD::get_singleton();
	RD::PolygonCullMode cull_mode = RD::POLYGON_CULL_BACK;
	switch (p_state.cull) {
		case CullMode::BACK:
			cull_mode = RD::POLYGON_CULL_BACK;
			break;
		case CullMode::FRONT:
			cull_mode = RD::POLYGON_CULL_FRONT;
			break;
		case CullMode::DISABLED:
			cull_mode = RD::POLYGON_CULL_DISABLED;
			break;
	}
	const RD::PolygonFrontFace front_face = p_mirrored ? RD::POLYGON_FRONT_FACE_COUNTER_CLOCKWISE : RD::POLYGON_FRONT_FACE_CLOCKWISE;
	const RD::CompareOperator depth_compare = to_rd_depth_compare(p_state.depth_test);
	const bool depth_test = p_state.depth_test != DepthCompare::ALWAYS;
	const bool stencil_enabled = p_state.stencil.enabled;
	const RD::StencilOperation stencil_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.fail_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_pass = stencil_enabled ? to_rd_stencil_op(p_state.stencil.pass_op) : RD::STENCIL_OP_KEEP;
	const RD::StencilOperation stencil_depth_fail = stencil_enabled ? to_rd_stencil_op(p_state.stencil.depth_fail_op) : RD::STENCIL_OP_KEEP;
	const RD::CompareOperator stencil_compare = stencil_enabled ? to_rd_compare(p_state.stencil.compare_op) : RD::COMPARE_OP_ALWAYS;
	const uint32_t stencil_read_mask = stencil_enabled ? uint32_t(p_state.stencil.read_mask) : 0xFFu;
	const uint32_t stencil_write_mask = stencil_enabled ? uint32_t(p_state.stencil.write_mask) : 0xFFu;
	const uint32_t stencil_reference = stencil_enabled ? uint32_t(p_state.stencil.reference) : 0u;

	const bool force = !r_tracker.initialized;
	if (force) {
		// Decals strictly never write to the depth buffer.
		rd->draw_list_set_depth_write_enable(p_list, false);
	}
	if (force || cull_mode != r_tracker.cull_mode) {
		rd->draw_list_set_cull_mode(p_list, cull_mode);
		r_tracker.cull_mode = cull_mode;
	}
	if (force || front_face != r_tracker.front_face) {
		rd->draw_list_set_front_face(p_list, front_face);
		r_tracker.front_face = front_face;
	}
	if (force || depth_test != r_tracker.depth_test) {
		rd->draw_list_set_depth_test_enable(p_list, depth_test);
		r_tracker.depth_test = depth_test;
	}
	if (force || depth_compare != r_tracker.depth_compare) {
		rd->draw_list_set_depth_compare_op(p_list, depth_compare);
		r_tracker.depth_compare = depth_compare;
	}
	if (force || p_state.depth_bias != r_tracker.depth_bias || p_state.slope_bias != r_tracker.slope_bias) {
		rd->draw_list_set_depth_bias(p_list, p_state.depth_bias, 0.0f, p_state.slope_bias);
		r_tracker.depth_bias = p_state.depth_bias;
		r_tracker.slope_bias = p_state.slope_bias;
	}
	if (force || stencil_enabled != r_tracker.stencil_enabled) {
		rd->draw_list_set_stencil_test_enable(p_list, stencil_enabled);
		r_tracker.stencil_enabled = stencil_enabled;
	}
	if (force || stencil_fail != r_tracker.stencil_fail || stencil_pass != r_tracker.stencil_pass ||
			stencil_depth_fail != r_tracker.stencil_depth_fail || stencil_compare != r_tracker.stencil_compare) {
		rd->draw_list_set_stencil_op(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_fail, stencil_pass, stencil_depth_fail, stencil_compare);
		r_tracker.stencil_fail = stencil_fail;
		r_tracker.stencil_pass = stencil_pass;
		r_tracker.stencil_depth_fail = stencil_depth_fail;
		r_tracker.stencil_compare = stencil_compare;
	}
	if (force || stencil_read_mask != r_tracker.stencil_read_mask) {
		rd->draw_list_set_stencil_compare_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_read_mask);
		r_tracker.stencil_read_mask = stencil_read_mask;
	}
	if (force || stencil_write_mask != r_tracker.stencil_write_mask) {
		rd->draw_list_set_stencil_write_mask(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_write_mask);
		r_tracker.stencil_write_mask = stencil_write_mask;
	}
	if (force || stencil_reference != r_tracker.stencil_reference) {
		rd->draw_list_set_stencil_reference(p_list, RD::STENCIL_FACE_FRONT_AND_BACK, stencil_reference);
		r_tracker.stencil_reference = stencil_reference;
	}
	r_tracker.initialized = true;
}

RID CustomShaderProgram::uniform_set(uint32_t p_set, const LocalVector<RD::Uniform> &p_uniforms) const {
	LocalVector<RD::Uniform> active;
	for (const auto &uniform : p_uniforms) {
		if (reflection.uses(p_set, uniform.binding)) {
			active.push_back(uniform);
		}
	}
	return active.is_empty() ? RID() : UniformSetCacheRD::get_singleton()->get_cache_vec(shader, p_set, active);
}

RID CustomShaderProgram::material_set(RID p_param_buffer, MaterialSystem &p_bridge) const {
	const bool uses_params = reflection.uses(1, 0);
	const bool uses_textures = reflection.uses(1, 1);
	const bool uses_texture_arrays = reflection.uses(1, 2);
	const bool uses_textures_3d = reflection.uses(1, 3);
	if (!uses_params && !uses_textures && !uses_texture_arrays && !uses_textures_3d) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	const uint64_t tex_gen = uses_textures ? p_bridge.get_bindless_texture_generation() : 0;
	const uint64_t tex_array_gen = uses_texture_arrays ? p_bridge.get_bindless_texture_array_generation() : 0;
	const uint64_t tex_3d_gen = uses_textures_3d ? p_bridge.get_bindless_texture_3d_generation() : 0;
	const RID effective_buf = uses_params ? p_param_buffer : RID();
	if (cached_material_set.is_valid() && cached_param_buffer == effective_buf && cached_texture_gen == tex_gen &&
			cached_texture_array_gen == tex_array_gen && cached_texture_3d_gen == tex_3d_gen && rd->uniform_set_is_valid(cached_material_set)) {
		return cached_material_set;
	}
	if (cached_material_set.is_valid()) {
		if (rd->uniform_set_is_valid(cached_material_set)) {
			rd->free_rid(cached_material_set);
		}
		cached_material_set = RID();
	}
	LocalVector<RD::Uniform> uniforms;
	if (uses_params) {
		ERR_FAIL_COND_V(effective_buf.is_null(), RID());
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, effective_buf));
	}
	if (uses_textures) {
		RD::Uniform tex_uniform;
		tex_uniform.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		tex_uniform.binding = 1;
		for (const RID &tex : p_bridge.get_bindless_textures()) {
			tex_uniform.append_id(tex);
		}
		uniforms.push_back(std::move(tex_uniform));
	}
	if (uses_texture_arrays) {
		RD::Uniform arr_uniform;
		arr_uniform.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		arr_uniform.binding = 2;
		for (const RID &tex : p_bridge.get_bindless_texture_arrays()) {
			arr_uniform.append_id(tex);
		}
		uniforms.push_back(std::move(arr_uniform));
	}
	if (uses_textures_3d) {
		RD::Uniform t3d_uniform;
		t3d_uniform.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		t3d_uniform.binding = 3;
		for (const RID &tex : p_bridge.get_bindless_textures_3d()) {
			t3d_uniform.append_id(tex);
		}
		uniforms.push_back(std::move(t3d_uniform));
	}
	cached_material_set = rd->uniform_set_create(uniforms, shader, 1);
	cached_param_buffer = effective_buf;
	cached_texture_gen = tex_gen;
	cached_texture_array_gen = tex_array_gen;
	cached_texture_3d_gen = tex_3d_gen;
	return cached_material_set;
}

CustomShaderProgram::~CustomShaderProgram() {
	if (RD *rd = RD::get_singleton()) {
		if (cached_material_set.is_valid() && rd->uniform_set_is_valid(cached_material_set)) {
			rd->free_rid(cached_material_set);
		}
		cached_material_set = RID();
		for (const KeyValue<uint64_t, RID> &E : state_pipelines) {
			if (E.value.is_valid()) {
				rd->free_rid(E.value);
			}
		}
		state_pipelines.clear();
		if (compute_pipeline.is_valid()) {
			rd->free_rid(compute_pipeline);
		}
		compute_pipeline = RID();
		if (shader.is_valid()) {
			rd->free_rid(shader);
		}
	}
}

void CustomPipelineCache::clear() {
	for (const KeyValue<Pair<RID, int>, CustomShaderProgram *> &kv : programs) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	programs.clear();
}

void CustomPipelineCache::evict_stale() {
	for (auto it = programs.begin(); it;) {
		const auto cur = it;
		++it;
		if (!cur->value || ShaderRegistry::get_version(cur->key.first) != cur->value->version) {
			if (cur->value) {
				memdelete(cur->value);
			}
			programs.remove(cur);
		}
	}
}

CustomShaderProgram *CustomPipelineCache::_get_or_compile_impl(RID p_shader_rid, uint64_t p_version, CustomPass p_pass, bool &r_freshly_compiled) {
	r_freshly_compiled = false;
	const Pair<RID, int> key(p_shader_rid, int(p_pass));
	if (CustomShaderProgram **cached = programs.getptr(key); cached && *cached && (*cached)->version == p_version) {
		return (*cached)->shader.is_valid() ? *cached : nullptr;
	}
	ShaderSource source;
	if (!ShaderRegistry::get(p_shader_rid, source) || source.version != p_version) {
		return nullptr;
	}
	if (CustomShaderProgram **cached = programs.getptr(key); cached && *cached) {
		memdelete(*cached);
		*cached = nullptr;
	}
	CustomShaderProgram *program = memnew(CustomShaderProgram);
	programs[key] = program;
	if (!program->compile(source, p_pass, p_shader_rid)) {
		return nullptr;
	}
	r_freshly_compiled = true;
	return program;
}

} // namespace yutrel
