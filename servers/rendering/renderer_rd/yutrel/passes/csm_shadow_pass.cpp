/**************************************************************************/
/*  csm_shadow_pass.cpp                                                   */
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

#include "csm_shadow_pass.h"

#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

namespace RendererSceneRenderImplementation {

namespace {

void apply_dynamic_cull(RD *p_rd, RD::DrawListID p_list, uint8_t p_cull_key, int8_t &r_cull_mode, int8_t &r_front_face) {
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

} // namespace

void CSMShadowPass::_setup_pipeline(PipelineCacheRD &r_pipeline, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend) {
	RD::PipelineRasterizationState raster;
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;
	r_pipeline.setup(p_shader, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, p_depth, p_blend,
			RD::DYNAMIC_STATE_CULL_MODE | RD::DYNAMIC_STATE_FRONT_FACE);
}

CSMShadowPass::~CSMShadowPass() {
	for (const KeyValue<Pair<RID, int>, YutrelCustomProgram *> &kv : programs) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	programs.clear();
	if (depth_array.is_valid()) {
		RD::get_singleton()->free_rid(depth_array);
	}
}

bool CSMShadowPass::prepare() {
	ERR_FAIL_COND_V(!RD::get_singleton()->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), false);
	ERR_FAIL_COND_V(!RD::get_singleton()->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT), false);
	if (!templates_ready) {
		depth_state = {};
		depth_state.enable_depth_test = true;
		depth_state.enable_depth_write = true;
		depth_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
		depth_blend = RD::PipelineColorBlendState::create_disabled(0);
		templates_ready = true;
	}
	if (refresh_shader(shadow_shader, "shadow_caster.slang")) {
		_setup_pipeline(shadow_opaque_pipeline, shadow_shader.get_shader(), depth_state, depth_blend);
	}
	_evict_stale_programs();
	return shadow_shader.get_shader().is_valid();
}

void CSMShadowPass::_evict_stale_programs() {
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

YutrelCustomProgram *CSMShadowPass::_get_program(RID p_shader_rid, uint64_t p_version) {
	const Pair<RID, int> key(p_shader_rid, int(CustomPass::SHADOW));
	if (YutrelCustomProgram **cached = programs.getptr(key)) {
		if (*cached && (*cached)->version == p_version) {
			return *cached;
		}
		if (*cached) {
			memdelete(*cached);
		}
		programs.erase(key);
	}
	YutrelShaderSource source;
	if (!YutrelShaderRegistry::get(p_shader_rid, source)) {
		return nullptr;
	}
	YutrelCustomProgram *program = memnew(YutrelCustomProgram);
	if (!program->compile(source, CustomPass::SHADOW, p_shader_rid)) {
		memdelete(program);
		return nullptr;
	}
	_setup_pipeline(program->pipelines[0], program->shader, depth_state, depth_blend);
	programs.insert(key, program);
	return program;
}

bool CSMShadowPass::_ensure_array(uint32_t p_resolution, uint32_t p_layers) {
	if (resolution == p_resolution && p_layers <= framebuffers.size()) {
		return true;
	}
	RD *rd = RD::get_singleton();
	RD::TextureFormat format;
	format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
	format.format = RD::DATA_FORMAT_D32_SFLOAT;
	format.width = format.height = p_resolution;
	format.array_layers = p_layers;
	format.usage_bits = RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	const RID array = rd->texture_create(format, {});
	ERR_FAIL_COND_V(array.is_null(), false);
	rd->set_resource_name(array, "Yutrel CSM depth array");

	LocalVector<RID> new_framebuffers;
	for (uint32_t i = 0; i < p_layers; i++) {
		const RID slice = rd->texture_create_shared_from_slice({}, array, i, 0);
		const RID fb = slice.is_valid() ? FramebufferCacheRD::get_singleton()->get_cache(slice) : RID();
		if (fb.is_null()) {
			rd->free_rid(array);
			return false;
		}
		new_framebuffers.push_back(fb);
	}
	if (depth_array.is_valid()) {
		// RD frees dependent views, framebuffers and descriptor sets.
		rd->free_rid(depth_array);
	}
	framebuffers = std::move(new_framebuffers);
	depth_array = array;
	resolution = p_resolution;
	return true;
}

bool CSMShadowPass::render(const RenderDataRD &p_data, LocalVector<DirectionalLightItem> &r_lights, uint32_t p_resolution, uint32_t p_frame_index,
		YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_bridge, RID p_frame_buffer, ShadowInstanceSyncFn p_sync_fn) {
	ERR_FAIL_NULL_V(p_sync_fn, false);
	auto *storage = RendererRD::LightStorage::get_singleton();
	const uint64_t frame_num = RSG::rasterizer->get_frame_number();
	uint32_t layers = 0;

	p_gpu_scene.begin_shadow_pass();
	forward_shadow_batch.clear();

	LocalVector<YutrelGpuScene::ShadowCascadeView> cascades;
	LocalVector<uint32_t> fwd_draw_ends;
	Projection correction;
	correction.set_depth_correction(true, true, true);

	for (DirectionalLightItem &item : r_lights) {
		const RID base = storage->light_instance_get_base_light(item.instance);
		if (!item.shadow_enabled) {
			continue;
		}
		const auto mode = storage->light_directional_get_shadow_mode(base);
		const int count = mode == RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL ? 1 : (mode == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS ? 2 : 4);
		int shadow_jobs[4] = {};
		int present = 0;
		for (int i = 0; i < p_data.render_shadow_count; i++) {
			const auto &job = p_data.render_shadows[i];
			if (job.light == item.instance && job.pass >= 0 && job.pass < count) {
				shadow_jobs[job.pass] = i;
				present |= 1 << job.pass;
			}
		}
		// A viewport with shadows disabled submits no jobs. Never sample stale layers.
		if (present != (1 << count) - 1) {
			continue;
		}
		auto &shadow = item.shadow;
		item.params.has_shadow = 1;
		shadow.first_layer = layers;
		shadow.cascade_count = count;
		shadow.inv_resolution = 1.0f / p_resolution;
		shadow.normal_bias = storage->light_get_param(base, RSE::LIGHT_PARAM_SHADOW_NORMAL_BIAS);
		shadow.blur_radius = storage->light_get_param(base, RSE::LIGHT_PARAM_SHADOW_BLUR);
		shadow.opacity = item.shadow_opacity;
		shadow.blend_splits = storage->light_directional_get_blend_splits(base);
		shadow.camera_near = p_data.scene_data->z_near;
		for (int i = 0; i < count; i++) {
			const Projection camera = storage->light_instance_get_shadow_camera(item.instance, i);
			const Transform3D transform = storage->light_instance_get_shadow_transform(item.instance, i);
			// SceneCull supplies GL ortho clip space and the light camera's world transform.
			// Store the corrected matrix once for both rasterization and receiver lookup.
			const Projection vp = correction * camera * Projection(transform.affine_inverse());
			for (int row = 0; row < 4; row++) {
				for (int col = 0; col < 4; col++) {
					shadow.view_projection[i][row][col] = vp.columns[col][row];
				}
			}
			shadow.splits[i] = storage->light_instance_get_directional_shadow_split(item.instance, i);
			shadow.world_texel_size[i] = 2.0f * shadow.inv_resolution / Math::abs(camera.columns[0][0]);
			const float z_range = storage->light_instance_get_shadow_range(item.instance, i);
			shadow.depth_bias[i] = storage->light_get_param(base, RSE::LIGHT_PARAM_SHADOW_BIAS) * 0.01f * storage->light_instance_get_shadow_bias_scale(item.instance, i) / z_range;

			const bool mirrored = transform.basis.determinant() < 0;
			cascades.push_back({ vp, mirrored });

			const auto &casters = p_data.render_shadows[shadow_jobs[i]].instances;
			for (uint32_t j = 0; j < casters.size(); j++) {
				const auto &caster = *static_cast<const RenderGeometryInstanceBase *>(casters[j]);
				if (unlikely(p_sync_fn(caster, frame_num, p_gpu_scene, p_bridge))) {
					forward_shadow_batch.add(caster, mirrored, p_bridge);
				}
			}
			fwd_draw_ends.push_back(forward_shadow_batch.get_draw_count());
		}
		const float max_distance = storage->light_get_param(base, RSE::LIGHT_PARAM_SHADOW_MAX_DISTANCE);
		shadow.max_distance = max_distance > 0 ? MIN(max_distance, shadow.splits[count - 1]) : shadow.splits[count - 1];
		shadow.fade_start = shadow.max_distance * storage->light_get_param(base, RSE::LIGHT_PARAM_SHADOW_FADE_START);
		layers += count;
	}
	if (layers == 0) {
		return true;
	}
	ERR_FAIL_COND_V(!_ensure_array(p_resolution, layers), false);
	const YutrelScopedLabel pass_label("Yutrel CSMShadowPass", Color(0.3, 0.4, 0.7));
	RD *rd = RD::get_singleton();
	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(framebuffers[0]);

	ERR_FAIL_COND_V(!p_gpu_scene.cull_shadow_cascades(p_frame_buffer, cascades), false);
	const bool has_gpu_draws = !p_gpu_scene.get_active_shadow_buckets().is_empty();
	const bool has_fwd_draws = forward_shadow_batch.has_draws();
	if (unlikely(has_fwd_draws)) {
		ERR_FAIL_COND_V(!forward_shadow_batch.prepare() || !forward_shadow_batch.prepare_draw(fb_format, p_frame_buffer), false);
	}

	RID opaque_shader_rid;
	RID opaque_pipeline;
	RID opaque_set;
	LocalVector<RD::Uniform> masked_frame;
	if (has_gpu_draws) {
		opaque_shader_rid = shadow_shader.get_shader();
		opaque_pipeline = shadow_opaque_pipeline.get_render_pipeline(RD::INVALID_FORMAT_ID, fb_format);
		opaque_set = UniformSetCacheRD::get_singleton()->get_cache(opaque_shader_rid, 0,
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_gpu_scene.get_instance_buffer()),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_gpu_scene.get_position_buffer()));
		ERR_FAIL_COND_V(opaque_pipeline.is_null() || opaque_set.is_null(), false);

		masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_gpu_scene.get_instance_buffer()));
		masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_gpu_scene.get_material_buffer()));
		masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_bridge.get_material_sampler()));
		masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_gpu_scene.get_position_buffer()));
		masked_frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_gpu_scene.get_attribute_buffer()));
	}

	const RID indirect_buf = p_gpu_scene.get_shadow_indirect_buffer();
	const RID count_buf = p_gpu_scene.get_shadow_count_buffer();
	const uint32_t layer_cmd_stride = p_gpu_scene.get_shadow_layer_cmd_stride_bytes();
	const uint32_t layer_cnt_stride = p_gpu_scene.get_shadow_layer_count_stride_bytes();

	struct ShadowDraw {
		float vp[4][4];
		uint32_t frame_index;
		uint32_t pad;
	};
	static_assert(sizeof(ShadowDraw) == 72);

	uint32_t fwd_begin = 0;
	uint32_t gpu_draw_calls = 0;
	for (const DirectionalLightItem &item : r_lights) {
		for (uint32_t i = 0; i < item.shadow.cascade_count; i++) {
			const uint32_t layer = item.shadow.first_layer + i;
			const uint32_t fwd_end = fwd_draw_ends[layer];
			const RD::DrawListID list = rd->draw_list_begin(framebuffers[layer], RD::DRAW_CLEAR_DEPTH, {}, 0.0f);

			if (has_gpu_draws) {
				ShadowDraw draw;
				memcpy(draw.vp, item.shadow.view_projection[i], sizeof(draw.vp));
				draw.frame_index = p_frame_index;
				draw.pad = 0;

				rd->draw_list_bind_index_array(list, p_gpu_scene.get_index_array());
				RID bound_pipeline;
				RID bound_shader;
				int8_t bound_cull = -1;
				int8_t bound_face = -1;
				const uint32_t cmd_base = layer * layer_cmd_stride;
				const uint32_t cnt_base = layer * layer_cnt_stride;

				for (const YutrelGpuScene::ActiveBucket &bucket : p_gpu_scene.get_active_shadow_buckets()) {
					bool push_needed = false;
					if (!bucket.alpha_scissor) {
						if (opaque_pipeline != bound_pipeline) {
							rd->draw_list_bind_render_pipeline(list, opaque_pipeline);
							bound_pipeline = opaque_pipeline;
							push_needed = true;
						}
						if (opaque_shader_rid != bound_shader) {
							rd->draw_list_bind_uniform_set(list, opaque_set, 0);
							bound_shader = opaque_shader_rid;
							push_needed = true;
						}
					} else {
						YutrelCustomProgram *program = _get_program(bucket.custom_shader, bucket.shader_version);
						if (!program) {
							continue;
						}
						const RID pipe = program->pipelines[0].get_render_pipeline(RD::INVALID_FORMAT_ID, fb_format, false, 0, true);
						if (pipe.is_null()) {
							continue;
						}
						const bool shader_changed = program->shader != bound_shader;
						RID set0, set1;
						if (shader_changed) {
							set0 = program->uniform_set(0, masked_frame);
							if (set0.is_null()) {
								continue;
							}
							if (program->reflection.active_bindings.has(1)) {
								set1 = program->material_set(bucket.param_buffer, p_bridge);
								if (set1.is_null()) {
									continue;
								}
							}
						}
						if (pipe != bound_pipeline) {
							rd->draw_list_bind_render_pipeline(list, pipe);
							bound_pipeline = pipe;
							push_needed = true;
						}
						if (shader_changed) {
							rd->draw_list_bind_uniform_set(list, set0, 0);
							if (set1.is_valid()) {
								rd->draw_list_bind_uniform_set(list, set1, 1);
							}
							bound_shader = program->shader;
							push_needed = true;
						}
					}
					if (push_needed) {
						rd->draw_list_set_push_constant(list, &draw, sizeof(draw));
					}
					apply_dynamic_cull(rd, list, bucket.cull_key, bound_cull, bound_face);
					rd->draw_list_draw_indirect_count(list, true, indirect_buf, cmd_base + bucket.cmd_offset_bytes,
							count_buf, cnt_base + bucket.count_offset_bytes, bucket.max_draw_count, YutrelGpuScene::INDIRECT_CMD_SIZE);
					++gpu_draw_calls;
				}
			}

			if (unlikely(fwd_begin < fwd_end)) {
				forward_shadow_batch.draw_slice(list, fwd_begin, fwd_end, item.shadow.view_projection[i], p_frame_index, p_data.render_info);
			}

			rd->draw_list_end();
			fwd_begin = fwd_end;
		}
	}

	if (p_data.render_info && gpu_draw_calls > 0) {
		p_data.render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_SHADOW][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME] += gpu_draw_calls;
	}
	return true;
}

} // namespace RendererSceneRenderImplementation
