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

BasePass::~BasePass() {
	for (const KeyValue<Pair<RID, int>, YutrelCustomProgram *> &kv : programs) {
		memdelete(kv.value);
	}
	programs.clear();
}

void BasePass::_setup_pipeline(PipelineCacheRD &r_pipeline, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend) {
	RD::PipelineRasterizationState raster;
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;
	r_pipeline.setup(p_shader, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, p_depth, p_blend,
			RD::DYNAMIC_STATE_CULL_MODE | RD::DYNAMIC_STATE_FRONT_FACE);
}

void BasePass::_evict_stale_programs() {
	for (auto it = programs.begin(); it;) {
		const auto entry = it;
		++it;
		if (!entry->value || YutrelShaderRegistry::get_version(entry->key.first) != entry->value->version) {
			if (entry->value) {
				memdelete(entry->value);
			}
			programs.remove(entry);
		}
	}
}

bool BasePass::prepare() {
	RD *rd = RD::get_singleton();
	ERR_FAIL_COND_V(!rd->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), false);
	ERR_FAIL_COND_V(!rd->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT), false);
	if (!templates_ready) {
		depth_state.enable_depth_test = true;
		depth_state.enable_depth_write = true;
		depth_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
		depth_blend = RD::PipelineColorBlendState::create_disabled(0);

		base_depth_state.enable_depth_test = true;
		base_depth_state.enable_depth_write = false;
		base_depth_state.depth_compare_operator = RD::COMPARE_OP_EQUAL;
		base_blend = RD::PipelineColorBlendState::create_disabled(6);
		templates_ready = true;
	}
	if (refresh_shader(depth_shader, "depth_prepass.slang")) {
		_setup_pipeline(depth_opaque_pipeline, depth_shader.get_shader(), depth_state, depth_blend);
	}
	_evict_stale_programs();
	return depth_shader.get_shader().is_valid();
}

YutrelCustomProgram *BasePass::_get_program(RID p_shader_rid, uint64_t p_version, CustomPass p_pass) {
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
	if (p_pass == CustomPass::DEPTH) {
		_setup_pipeline(program->pipelines[0], program->shader, depth_state, depth_blend);
	} else {
		_setup_pipeline(program->pipelines[0], program->shader, base_depth_state, base_blend);
	}
	return program;
}

static inline void apply_dynamic_cull(RD *p_rd, RD::DrawListID p_list, uint8_t p_cull_key, int8_t &r_cull_mode, int8_t &r_front_face) {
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

bool BasePass::_render_depth(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_material_bridge, bool p_clear) {
	RENDER_TIMESTAMP(p_clear ? "Yutrel Depth Prepass" : "Yutrel Depth Prepass P2");
	const YutrelScopedLabel pass_label(p_clear ? Span<char>("Yutrel Depth Prepass") : Span<char>("Yutrel Depth Prepass P2"), Color(0.3, 0.5, 0.8));
	RD *rd = RD::get_singleton();
	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(p_targets.depth_framebuffer);
	const RID depth_shader_rid = depth_shader.get_shader();
	const RID opaque_pipeline = depth_opaque_pipeline.get_render_pipeline(RD::INVALID_FORMAT_ID, fb_format);
	const RID opaque_frame_set = UniformSetCacheRD::get_singleton()->get_cache(depth_shader_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_gpu_scene.get_instance_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_gpu_scene.get_position_buffer()));
	ERR_FAIL_COND_V(opaque_pipeline.is_null() || opaque_frame_set.is_null(), false);

	LocalVector<RD::Uniform> masked_frame;
	masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer));
	masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_gpu_scene.get_instance_buffer()));
	masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_gpu_scene.get_material_buffer()));
	masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_material_bridge.get_material_sampler()));
	masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_gpu_scene.get_position_buffer()));
	masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_gpu_scene.get_attribute_buffer()));

	const RID indirect_buf = p_gpu_scene.get_depth_indirect_buffer();
	const RID count_buf = p_gpu_scene.get_depth_count_buffer();

	const BitField<RD::DrawFlags> depth_flags = p_clear ? BitField<RD::DrawFlags>(RD::DRAW_CLEAR_DEPTH | RD::DRAW_CLEAR_STENCIL) : BitField<RD::DrawFlags>(RD::DRAW_DEFAULT_ALL);
	const RD::DrawListID list = rd->draw_list_begin(p_targets.depth_framebuffer, depth_flags, {}, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	rd->draw_list_bind_index_array(list, p_gpu_scene.get_index_array());

	RID bound_pipeline;
	RID bound_shader;
	int8_t bound_cull = -1;
	int8_t bound_face = -1;

	for (const YutrelGpuScene::ActiveBucket &bucket : p_gpu_scene.get_active_depth_buckets()) {
		if (!bucket.alpha_scissor) {
			if (opaque_pipeline != bound_pipeline) {
				rd->draw_list_bind_render_pipeline(list, opaque_pipeline);
				bound_pipeline = opaque_pipeline;
			}
			if (depth_shader_rid != bound_shader) {
				rd->draw_list_bind_uniform_set(list, opaque_frame_set, 0);
				bound_shader = depth_shader_rid;
			}
		} else {
			YutrelCustomProgram *program = _get_program(bucket.custom_shader, bucket.shader_version, CustomPass::DEPTH);
			if (!program) {
				continue;
			}
			const RID pipe = program->pipelines[0].get_render_pipeline(RD::INVALID_FORMAT_ID, fb_format, false, 0, true);
			if (pipe.is_null()) {
				continue;
			}
			if (pipe != bound_pipeline) {
				rd->draw_list_bind_render_pipeline(list, pipe);
				bound_pipeline = pipe;
			}
			if (program->shader != bound_shader) {
				const RID set0 = program->uniform_set(0, masked_frame);
				if (set0.is_null()) {
					continue;
				}
				rd->draw_list_bind_uniform_set(list, set0, 0);
				if (program->reflection.active_bindings.has(1)) {
					const RID set1 = program->material_set(bucket.param_buffer, p_material_bridge);
					if (set1.is_null()) {
						continue;
					}
					rd->draw_list_bind_uniform_set(list, set1, 1);
				}
				bound_shader = program->shader;
			}
		}
		apply_dynamic_cull(rd, list, bucket.cull_key, bound_cull, bound_face);
		rd->draw_list_draw_indirect_count(list, true, indirect_buf, bucket.cmd_offset_bytes, count_buf, bucket.count_offset_bytes, bucket.max_draw_count, YutrelGpuScene::INDIRECT_CMD_SIZE);
	}
	rd->draw_list_end();
	return true;
}

bool BasePass::render(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, YutrelGpuScene &p_gpu_scene,
		YutrelMaterialBridge &p_material_bridge, const Color &p_clear_color, RenderingServerTypes::RenderInfo *p_render_info,
		const TwoPhaseHZB *p_hzb) {
	RD *rd = RD::get_singleton();
	const bool has_draws = p_gpu_scene.has_draws();
	const HZBPass::View prev_view = (p_hzb && p_hzb->prev_hzb_valid && p_hzb->hzb_history) ? p_hzb->hzb_history->get_view() : HZBPass::View{};
	const bool two_phase = has_draws && p_hzb && p_hzb->hzb_pass && p_hzb->hzb_history && prev_view.is_valid() && prev_view.view_size == p_targets.region.size;
	YutrelGpuScene::CullHZBParams prev_hzb_params;
	if (two_phase) {
		prev_hzb_params.furthest_hzb = prev_view.furthest_hzb;
		prev_hzb_params.hzb_size = prev_view.hzb_size;
		prev_hzb_params.view_size = prev_view.view_size;
		prev_hzb_params.mip_count = prev_view.mip_count;
		prev_hzb_params.vp = p_hzb->prev_vp;
	}

	ERR_FAIL_COND_V(!p_gpu_scene.finalize_and_cull_phase1(p_frame_buffer, prev_hzb_params), false);
	if (has_draws) {
		ERR_FAIL_COND_V(!_render_depth(p_targets, p_frame_buffer, p_gpu_scene, p_material_bridge, true), false);
		if (two_phase) {
			RENDER_TIMESTAMP("Yutrel HZB Phase 1");
			p_hzb->hzb_pass->build(*p_hzb->hzb_history, p_targets.scene_depth, p_targets.region);
			const HZBPass::View curr_view = p_hzb->hzb_history->get_view();
			ERR_FAIL_COND_V(!curr_view.is_valid(), false);
			YutrelGpuScene::CullHZBParams curr_hzb_params;
			curr_hzb_params.furthest_hzb = curr_view.furthest_hzb;
			curr_hzb_params.hzb_size = curr_view.hzb_size;
			curr_hzb_params.view_size = curr_view.view_size;
			curr_hzb_params.mip_count = curr_view.mip_count;
			curr_hzb_params.vp = p_hzb->curr_vp;
			ERR_FAIL_COND_V(!p_gpu_scene.cull_phase2(p_frame_buffer, curr_hzb_params), false);
			ERR_FAIL_COND_V(!_render_depth(p_targets, p_frame_buffer, p_gpu_scene, p_material_bridge, false), false);
		}
	}

	RENDER_TIMESTAMP("Yutrel BasePass");
	const YutrelScopedLabel pass_label("Yutrel BasePass", Color(0.2, 0.7, 1.0));
	BitField<RD::DrawFlags> clear = RD::DRAW_CLEAR_COLOR_ALL;
	if (!has_draws) {
		clear.set_flag(RD::DRAW_CLEAR_DEPTH);
		clear.set_flag(RD::DRAW_CLEAR_STENCIL);
	}
	const Color zero(0, 0, 0, 0);
	const RD::DrawListID list = rd->draw_list_begin(p_targets.base_framebuffer, clear, Vector<Color>{ p_clear_color, zero, zero, zero, zero, zero }, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	if (has_draws) {
		const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(p_targets.base_framebuffer);
		LocalVector<RD::Uniform> frame_uniforms;
		frame_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer));
		frame_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_gpu_scene.get_instance_buffer()));
		frame_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_gpu_scene.get_material_buffer()));
		frame_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_material_bridge.get_material_sampler()));
		frame_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_gpu_scene.get_position_buffer()));
		frame_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_gpu_scene.get_attribute_buffer()));

		const RID indirect_buf = p_gpu_scene.get_base_indirect_buffer();
		const RID count_buf = p_gpu_scene.get_base_count_buffer();
		rd->draw_list_bind_index_array(list, p_gpu_scene.get_index_array());

		RID bound_pipeline;
		RID bound_shader;
		int8_t bound_cull = -1;
		int8_t bound_face = -1;
		uint32_t draw_calls = 0;

		for (const YutrelGpuScene::ActiveBucket &bucket : p_gpu_scene.get_active_base_buckets()) {
			YutrelCustomProgram *program = _get_program(bucket.custom_shader, bucket.shader_version, CustomPass::BASE);
			if (!program) {
				continue;
			}
			const RID pipe = program->pipelines[0].get_render_pipeline(RD::INVALID_FORMAT_ID, fb_format, false, 0, bucket.alpha_scissor);
			if (pipe.is_null()) {
				continue;
			}
			if (pipe != bound_pipeline) {
				rd->draw_list_bind_render_pipeline(list, pipe);
				bound_pipeline = pipe;
			}
			if (program->shader != bound_shader) {
				const RID set0 = program->uniform_set(0, frame_uniforms);
				if (set0.is_null()) {
					continue;
				}
				rd->draw_list_bind_uniform_set(list, set0, 0);
				if (program->reflection.active_bindings.has(1)) {
					const RID set1 = program->material_set(bucket.param_buffer, p_material_bridge);
					if (set1.is_null()) {
						continue;
					}
					rd->draw_list_bind_uniform_set(list, set1, 1);
				}
				bound_shader = program->shader;
			}
			apply_dynamic_cull(rd, list, bucket.cull_key, bound_cull, bound_face);
			rd->draw_list_draw_indirect_count(list, true, indirect_buf, bucket.cmd_offset_bytes, count_buf, bucket.count_offset_bytes, bucket.max_draw_count, YutrelGpuScene::INDIRECT_CMD_SIZE);
			++draw_calls;
		}
		if (p_render_info) {
			int *info = p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE];
			info[RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME] += int(draw_calls);
			info[RSE::VIEWPORT_RENDER_INFO_OBJECTS_IN_FRAME] += int(p_gpu_scene.get_visible_object_count());
			info[RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += int(p_gpu_scene.get_visible_primitive_count());
		}
	}
	rd->draw_list_end();
	return true;
}

} // namespace RendererSceneRenderImplementation
