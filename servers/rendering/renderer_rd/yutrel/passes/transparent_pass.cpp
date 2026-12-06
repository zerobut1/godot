/**************************************************************************/
/*  transparent_pass.cpp                                                  */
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

#include "transparent_pass.h"

#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

namespace RendererSceneRenderImplementation {

TransparentPass::~TransparentPass() {
	for (const KeyValue<Pair<RID, int>, YutrelCustomProgram *> &kv : programs) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	programs.clear();
	RD *rd = RD::get_singleton();
	if (rd) {
		for (RID rid : { fallback_sh, fallback_depth }) {
			if (rid.is_valid()) {
				rd->free_rid(rid);
			}
		}
	}
}

bool TransparentPass::prepare() {
	if (!templates_ready) {
		depth_state = {};
		depth_state.enable_depth_test = true;
		depth_state.enable_depth_write = false;
		depth_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;

		using ShaderData = RendererRD::MaterialStorage::ShaderData;
		static constexpr ShaderData::BlendMode modes[BLEND_BUCKET_COUNT] = {
			ShaderData::BLEND_MODE_PREMULTIPLIED_ALPHA, // Bucket 0: MIX + ADD
			ShaderData::BLEND_MODE_SUB, // Bucket 1: SUB
			ShaderData::BLEND_MODE_MUL, // Bucket 2: MUL
		};
		for (uint32_t b = 0; b < BLEND_BUCKET_COUNT; ++b) {
			RD::PipelineColorBlendState blend = RD::PipelineColorBlendState::create_disabled(2);
			auto attachment = ShaderData::blend_mode_to_blend_attachment(modes[b]);
			attachment.write_a = false;
			blend.attachments.write[0] = attachment;
			auto &reactive = blend.attachments.write[1];
			reactive.enable_blend = true;
			reactive.color_blend_op = reactive.alpha_blend_op = RD::BLEND_OP_MAXIMUM;
			reactive.src_color_blend_factor = reactive.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			reactive.src_alpha_blend_factor = reactive.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
			blends[b] = blend;
		}
		templates_ready = true;
	}
	_evict_stale_programs();
	return true;
}

void TransparentPass::_evict_stale_programs() {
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

YutrelCustomProgram *TransparentPass::_get_program(RID p_shader_rid, uint64_t p_version, CustomPass p_pass) {
	const Pair<RID, int> key(p_shader_rid, int(p_pass));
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
	if (!program->compile(source, p_pass, p_shader_rid)) {
		memdelete(program);
		return nullptr;
	}
	RD::PipelineRasterizationState raster;
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_DISABLED;
	for (uint32_t b = 0; b < BLEND_BUCKET_COUNT; ++b) {
		program->pipelines[b].setup(program->shader, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, depth_state, blends[b]);
	}
	programs.insert(key, program);
	return program;
}

bool TransparentPass::_upload_lights(const LocalVector<DirectionalLightItem> &p_lights, const YutrelRayTracingScene *p_rt_scene) {
	LocalVector<YutrelForwardDirectionalLight> lights;
	LocalVector<CSMShadowData> shadows;
	const bool trace_shadows = p_rt_scene && p_rt_scene->has_tlas();
	for (const DirectionalLightItem &item : p_lights) {
		YutrelForwardDirectionalLight light;
		memcpy(light.direction, item.params.direction, sizeof(light.direction));
		memcpy(light.radiance, item.params.radiance, sizeof(light.radiance));
		light.shadow_opacity = trace_shadows && item.shadow_enabled ? item.shadow_opacity : 0;
		if (item.shadow.cascade_count > 0) {
			light.shadow_index = shadows.size();
			shadows.push_back(item.shadow);
		}
		lights.push_back(light);
	}
	if (lights.is_empty()) {
		lights.push_back({});
	}
	ERR_FAIL_COND_V(!light_buffer.upload(lights, "Yutrel Transparent Lights"), false);
	if (shadows.is_empty()) {
		shadows.push_back({});
	}
	return shadow_buffer.upload(shadows, "Yutrel Transparent CSM");
}

void TransparentPass::_build_csm_bindings(RID p_shadow_array, RID p_comparison_sampler, LocalVector<RD::Uniform> &r_bindings) {
	RD *rd = RD::get_singleton();
	if (p_shadow_array.is_null()) {
		if (fallback_depth.is_null()) {
			RD::TextureFormat format;
			format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
			format.format = RD::DATA_FORMAT_D32_SFLOAT;
			format.width = format.height = format.array_layers = 1;
			format.usage_bits = RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
			fallback_depth = rd->texture_create(format, {});
			ERR_FAIL_COND(fallback_depth.is_null());
			rd->set_resource_name(fallback_depth, "Yutrel Empty CSM Array");
		}
		p_shadow_array = fallback_depth;
	}
	r_bindings = LocalVector<RD::Uniform>{
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, shadow_buffer.get_buffer()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_shadow_array),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 2, p_comparison_sampler)
	};
}

void TransparentPass::render(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_material_bridge,
		const YutrelGpuScene::CullHZBParams &p_opaque_hzb, const LocalVector<DirectionalLightItem> &p_lights, const LocalLightPass &p_local,
		YutrelRayTracingScene *p_rt_scene, RID p_shadow_array, RID p_comparison_sampler, RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl,
		const YutrelSkyParams &p_sky, const WorldGIBindings &p_world_gi, const TransparentIndirectExtension &p_indirect_extension,
		RenderingServerTypes::RenderInfo *p_render_info) {
	ERR_FAIL_COND(!prepare());
	const bool use_extension = p_indirect_extension.is_valid();
	const YutrelScopedLabel pass_label("Yutrel TransparentPass", Color(0.5, 0.7, 0.9));
	ERR_FAIL_COND(!p_gpu_scene.cull_transparent(p_frame_buffer, p_opaque_hzb) || !_upload_lights(p_lights, p_rt_scene));

	LocalVector<RD::Uniform> shadow_bindings;
	_build_csm_bindings(p_shadow_array, p_comparison_sampler, shadow_bindings);
	ERR_FAIL_COND(shadow_bindings.is_empty());

	RD *rd = RD::get_singleton();
	if (!p_has_ibl && fallback_sh.is_null()) {
		fallback_sh = rd->storage_buffer_create(9 * 4 * sizeof(float));
		ERR_FAIL_COND(fallback_sh.is_null());
		rd->set_resource_name(fallback_sh, "Yutrel Empty SH");
	}
	using TextureStorage = RendererRD::TextureStorage;
	const RID cube = p_has_ibl ? p_ibl.get_prefilter_cubemap() : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID linear = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	using Uniform = RD::Uniform;
	LocalVector<Uniform> frame_uniforms = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_gpu_scene.get_instance_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_gpu_scene.get_material_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, light_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_gpu_scene.get_position_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_gpu_scene.get_attribute_buffer()),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, p_dfg_lut),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, linear),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, cube),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 10, p_has_ibl ? p_ibl.get_cube_sampler() : linear),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, p_has_ibl ? p_ibl.get_sh_buffer() : fallback_sh),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 31, p_material_bridge.get_material_sampler()),
	};
	if (use_extension) {
		for (const Uniform &uniform : p_indirect_extension.uniforms) {
			frame_uniforms.push_back(uniform);
		}
	} else {
		ERR_FAIL_COND(p_world_gi.uniform_buffer.is_null());
		p_world_gi.append_uniforms(frame_uniforms, 12);
	}
	const LocalVector<Uniform> clustered_uniforms = p_local.get_clustered_uniforms();

	const RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache(p_targets.scene_color, p_targets.reactive_mask, p_targets.scene_depth);
	ERR_FAIL_COND(framebuffer.is_null());
	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(framebuffer);
	const CustomPass variant = use_extension
			? (p_rt_scene ? CustomPass::TRANSPARENT_LUMEN_RT : CustomPass::TRANSPARENT_LUMEN)
			: (p_rt_scene ? CustomPass::TRANSPARENT_RT : CustomPass::TRANSPARENT);

	struct {
		uint32_t camera_mirrored;
		uint32_t light_count;
		uint32_t has_ibl;
		YutrelSkyParams sky;
		float prefilter_max_mip;
		uint32_t pad;
	} draw = { p_gpu_scene.is_camera_mirrored() ? 1u : 0u, p_lights.size(), uint32_t(p_has_ibl), p_sky, IBLPass::get_prefilter_max_mip(), 0 };
	static_assert(sizeof(draw) == 32);

	const RID indirect_buf = p_gpu_scene.get_transparent_indirect_buffer();
	const RD::DrawListID list = rd->draw_list_begin(framebuffer, RD::DRAW_CLEAR_COLOR_1, Vector<Color>{ Color(), Color(0, 0, 0, 0) }, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::TRANSPARENT_PASS);
	rd->draw_list_bind_index_array(list, p_gpu_scene.get_index_array());

	RID bound_pipeline;
	RID bound_shader;
	uint32_t draw_calls = 0;

	for (const YutrelGpuScene::TransparentRun &run : p_gpu_scene.get_transparent_runs()) {
		YutrelCustomProgram *program = _get_program(run.custom_shader, run.shader_version, variant);
		if (!program) {
			continue;
		}
		const RID pipe = program->pipelines[run.blend_bucket].get_render_pipeline(RD::INVALID_FORMAT_ID, fb_format, false, 0, run.blend_bucket == 2);
		if (pipe.is_null()) {
			continue;
		}
		const bool shader_changed = program->shader != bound_shader;
		RID set0, set1, set2, set3, set4;
		if (shader_changed) {
			set0 = program->uniform_set(0, frame_uniforms);
			set3 = program->uniform_set(3, shadow_bindings);
			set4 = program->uniform_set(4, clustered_uniforms);
			if (p_rt_scene && program->reflection.active_bindings.has(2)) {
				set2 = p_rt_scene->get_uniform_set(program->shader, 2);
			}
			if (program->reflection.active_bindings.has(1)) {
				set1 = program->material_set(run.param_buffer, p_material_bridge);
			}
			const bool missing_required =
					(program->reflection.active_bindings.has(0) && set0.is_null()) ||
					(program->reflection.active_bindings.has(1) && set1.is_null()) ||
					(program->reflection.active_bindings.has(2) && set2.is_null()) ||
					(program->reflection.active_bindings.has(3) && set3.is_null()) ||
					(program->reflection.active_bindings.has(4) && set4.is_null());
			if (missing_required) {
				continue;
			}
		}

		const bool pipe_changed = pipe != bound_pipeline;
		if (pipe_changed) {
			rd->draw_list_bind_render_pipeline(list, pipe);
			bound_pipeline = pipe;
		}
		if (shader_changed) {
			if (set0.is_valid()) {
				rd->draw_list_bind_uniform_set(list, set0, 0);
			}
			if (set1.is_valid()) {
				rd->draw_list_bind_uniform_set(list, set1, 1);
			}
			if (set2.is_valid()) {
				rd->draw_list_bind_uniform_set(list, set2, 2);
			}
			if (set3.is_valid()) {
				rd->draw_list_bind_uniform_set(list, set3, 3);
			}
			if (set4.is_valid()) {
				rd->draw_list_bind_uniform_set(list, set4, 4);
			}
			bound_shader = program->shader;
		}
		if (pipe_changed || shader_changed) {
			rd->draw_list_set_push_constant(list, &draw, sizeof(draw));
		}
		rd->draw_list_draw_indirect(list, true, indirect_buf, run.first_cmd * YutrelGpuScene::INDIRECT_CMD_SIZE, run.cmd_count, YutrelGpuScene::INDIRECT_CMD_SIZE);
		++draw_calls;
	}
	rd->draw_list_end();

	if (p_render_info) {
		p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME] += draw_calls;
		p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_OBJECTS_IN_FRAME] += p_gpu_scene.get_transparent_object_count();
		p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += p_gpu_scene.get_transparent_primitive_count();
	}
}

} // namespace RendererSceneRenderImplementation
