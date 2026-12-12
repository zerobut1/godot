/**************************************************************************/
/*  custom_sky_pass.cpp                                                   */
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

#include "custom_sky_pass.h"

#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/yutrel/passes/directional_light_pass.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_material_settings.h"

namespace RendererSceneRenderImplementation {

namespace {

struct CustomSkyCubePushConstants {
	uint32_t face = 0;
	uint32_t size = 0;
};
static_assert(sizeof(CustomSkyCubePushConstants) == 8);

uint64_t hash_float_bits(uint64_t p_hash, float p_value) {
	uint32_t bits = 0;
	memcpy(&bits, &p_value, sizeof(bits));
	return hash_djb2_one_64(bits, p_hash);
}

} // namespace

CustomSkyPass::~CustomSkyPass() {
	for (const KeyValue<RID, CachedMaterialBuffer *> &kv : material_buffers) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	material_buffers.clear();
	for (const KeyValue<RID, SkyScreenPipelines *> &kv : screen_pipelines) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	screen_pipelines.clear();
	if (params_buffer.is_valid()) {
		RD::get_singleton()->free_rid(params_buffer);
		params_buffer = RID();
	}
}

void CustomSkyPass::begin_frame() {
	programs.evict_stale();
	for (auto it = material_buffers.begin(); it;) {
		const auto cur = it;
		++it;
		YutrelMaterialSettings settings;
		if (!YutrelMaterialSettings::get(cur->key, settings)) {
			if (cur->value) {
				memdelete(cur->value);
			}
			material_buffers.remove(cur);
		}
	}
	for (auto it = screen_pipelines.begin(); it;) {
		const auto cur = it;
		++it;
		const uint64_t live_version = YutrelShaderRegistry::get_version(cur->key);
		if (!cur->value || live_version == 0 || live_version != cur->value->version) {
			if (cur->value) {
				memdelete(cur->value);
			}
			screen_pipelines.remove(cur);
		}
	}
	prepared_ibl_program = nullptr;
	prepared_screen_program = nullptr;
	prepared_shader_rid = RID();
	prepared_shader_version = 0;
	prepared_param_buffer = RID();
	ibl_bake_hash = 0;
	ready = false;
}

bool CustomSkyPass::_ensure_params_buffer() {
	if (params_buffer.is_valid()) {
		return true;
	}
	RD *rd = RD::get_singleton();
	params_buffer = rd->uniform_buffer_create(sizeof(CustomSkyGPUParams));
	ERR_FAIL_COND_V(params_buffer.is_null(), false);
	rd->set_resource_name(params_buffer, "Yutrel CustomSky Params");
	return true;
}

bool CustomSkyPass::_pack_material_params(RID p_material_rid, const YutrelMaterialBridge::Material &p_material,
		YutrelMaterialBridge &p_bridge, RID &r_param_buffer) {
	r_param_buffer = RID();
	const uint32_t param_size = uint32_t(p_material.custom_ubo_bytes.size());
	if (param_size == 0) {
		return true;
	}
	CachedMaterialBuffer *&entry = material_buffers[p_material_rid];
	if (!entry) {
		entry = memnew(CachedMaterialBuffer);
	}
	const uint64_t cur_tex_gen = p_bridge.get_bindless_texture_generation();
	const uint64_t cur_arr_gen = p_bridge.get_bindless_texture_array_generation();
	const uint64_t cur_t3d_gen = p_bridge.get_bindless_texture_3d_generation();
	if (entry->buffer.get_buffer().is_null() || entry->revision != p_material.revision ||
			entry->shader_version != p_material.custom_shader_version ||
			entry->tex_gen != cur_tex_gen || entry->arr_gen != cur_arr_gen || entry->t3d_gen != cur_t3d_gen) {
		LocalVector<uint8_t> packed;
		packed.resize_uninitialized(param_size);
		memcpy(packed.ptr(), p_material.custom_ubo_bytes.ptr(), param_size);
		for (const CustomTextureBinding &tex : p_material.custom_textures) {
			if (tex.param_offset + sizeof(uint32_t) > param_size) {
				continue;
			}
			const uint32_t handle = p_bridge.resolve_custom_texture(tex);
			memcpy(packed.ptr() + tex.param_offset, &handle, sizeof(uint32_t));
		}
		if (!entry->buffer.upload(packed, "Yutrel CustomSky Params UBO")) {
			return false;
		}
		entry->revision = p_material.revision;
		entry->shader_version = p_material.custom_shader_version;
		entry->tex_gen = p_bridge.get_bindless_texture_generation();
		entry->arr_gen = p_bridge.get_bindless_texture_array_generation();
		entry->t3d_gen = p_bridge.get_bindless_texture_3d_generation();
	}
	r_param_buffer = entry->buffer.get_buffer();
	return true;
}

CustomSkyPass::SkyScreenPipelines *CustomSkyPass::_get_screen_pipelines(RID p_shader_rid, uint64_t p_shader_version, RID p_rd_shader) {
	SkyScreenPipelines *&entry = screen_pipelines[p_shader_rid];
	if (entry && entry->version == p_shader_version) {
		return entry;
	}
	if (entry) {
		memdelete(entry);
	}
	entry = memnew(SkyScreenPipelines);
	entry->version = p_shader_version;

	RD::PipelineDepthStencilState depth;
	depth.enable_depth_test = true;
	depth.enable_depth_write = false;
	depth.depth_compare_operator = RD::COMPARE_OP_EQUAL;
	auto blend = RD::PipelineColorBlendState::create_disabled(2);
	entry->pipeline.setup(p_rd_shader, RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, blend);
	auto &color = blend.attachments.write[0];
	color.write_r = color.write_g = color.write_b = color.write_a = false;
	entry->velocity_only.setup(p_rd_shader, RD::RENDER_PRIMITIVE_TRIANGLES, {}, {}, depth, blend);
	return entry;
}

bool CustomSkyPass::prepare(const YutrelEnvironmentSettings &p_env, const AtmosphereSunLight &p_sun, const YutrelFrameData &p_frame,
		YutrelMaterialBridge &p_bridge, bool p_need_screen) {
	ready = false;
	prepared_ibl_program = nullptr;
	prepared_screen_program = nullptr;
	prepared_shader_rid = RID();
	prepared_shader_version = 0;
	prepared_param_buffer = RID();
	ibl_bake_hash = 0;

	if (p_env.sky_material_rid.is_null()) {
		return false;
	}

	YutrelMaterialBridge::Material material;
	if (!p_bridge.get_material(p_env.sky_material_rid, material, false, false, true) || !material.is_sky()) {
		return false;
	}

	YutrelCustomProgram *ibl_program = programs.get_or_compile(material.custom_shader_rid, material.custom_shader_version, CustomPass::SKY_IBL_CUBE);
	if (!ibl_program || ibl_program->get_compute_pipeline().is_null()) {
		return false;
	}

	YutrelCustomProgram *screen_program = nullptr;
	if (p_need_screen) {
		screen_program = programs.get_or_compile(material.custom_shader_rid, material.custom_shader_version, CustomPass::SKY_SCREEN);
		if (!screen_program || screen_program->shader.is_null()) {
			return false;
		}
	}

	RID param_buffer;
	if (!_pack_material_params(p_env.sky_material_rid, material, p_bridge, param_buffer)) {
		return false;
	}
	if (!_ensure_params_buffer()) {
		return false;
	}

	const Vector3 sun_dir = p_sun.direction.length_squared() > 1e-6f ? p_sun.direction.normalized() : Vector3(0.32f, 0.72f, -0.61f).normalized();
	const float inv_pi = 1.0f / float(Math::PI);
	const Color sun_color = p_sun.from_scene_light
			? Color(MAX(0.0f, p_sun.illuminance.r * inv_pi), MAX(0.0f, p_sun.illuminance.g * inv_pi), MAX(0.0f, p_sun.illuminance.b * inv_pi))
			: Color(0.0f, 0.0f, 0.0f);
	const float sun_cos_half = Math::cos(CLAMP(p_sun.angular_radius_rad, 1e-4f, float(Math::PI) * 0.49f));

	CustomSkyGPUParams gpu_params;
	gpu_params.sun_dir_cos_half[0] = sun_dir.x;
	gpu_params.sun_dir_cos_half[1] = sun_dir.y;
	gpu_params.sun_dir_cos_half[2] = sun_dir.z;
	gpu_params.sun_dir_cos_half[3] = sun_cos_half;
	gpu_params.sun_color_intensity[0] = sun_color.r;
	gpu_params.sun_color_intensity[1] = sun_color.g;
	gpu_params.sun_color_intensity[2] = sun_color.b;
	gpu_params.sun_color_intensity[3] = MAX(0.0f, p_env.sky_intensity);
	gpu_params.camera_pos_time[0] = p_frame.camera_position[0];
	gpu_params.camera_pos_time[1] = p_frame.camera_position[1];
	gpu_params.camera_pos_time[2] = p_frame.camera_position[2];
	gpu_params.camera_pos_time[3] = p_frame.time;
	gpu_params.frame_index = p_frame.frame_index;
	gpu_params.has_sun = p_sun.from_scene_light ? 1u : 0u;

	const YutrelScopedLabel upload_label("Yutrel Custom Sky Uniforms");
	RD::get_singleton()->buffer_update(params_buffer, 0, sizeof(gpu_params), &gpu_params);

	uint64_t hash = hash_djb2_one_64(p_env.sky_material_rid.get_id(), 0x534b59435553544duLL);
	hash = hash_djb2_one_64(material.revision, hash);
	hash = hash_djb2_one_64(material.custom_shader_rid.get_id(), hash);
	hash = hash_djb2_one_64(material.custom_shader_version, hash);
	hash = hash_djb2_one_64(p_bridge.get_bindless_texture_generation(), hash);
	hash = hash_djb2_one_64(p_bridge.get_bindless_texture_array_generation(), hash);
	hash = hash_djb2_one_64(p_bridge.get_bindless_texture_3d_generation(), hash);
	hash = hash_djb2_one_64(gpu_params.has_sun, hash);
	for (int i = 0; i < 4; ++i) {
		hash = hash_float_bits(hash, gpu_params.sun_dir_cos_half[i]);
	}
	for (int i = 0; i < 3; ++i) {
		hash = hash_float_bits(hash, gpu_params.sun_color_intensity[i]);
	}
	if (p_env.sky_custom_ibl_update == SkyCustomIBLUpdateMode::EVERY_FRAME) {
		hash = hash_djb2_one_64(p_frame.frame_index, hash);
		hash = hash_float_bits(hash, p_frame.time);
	}

	prepared_ibl_program = ibl_program;
	prepared_screen_program = screen_program;
	prepared_shader_rid = material.custom_shader_rid;
	prepared_shader_version = material.custom_shader_version;
	prepared_param_buffer = param_buffer;
	ibl_bake_hash = hash;
	ready = true;
	return true;
}

bool CustomSkyPass::bake_to_cubemap(const LocalVector<RID> &p_cube_faces, uint32_t p_size, YutrelMaterialBridge &p_bridge) const {
	ERR_FAIL_COND_V(!ready || !prepared_ibl_program || p_cube_faces.size() < 6 || params_buffer.is_null(), false);
	const RID pipeline = prepared_ibl_program->get_compute_pipeline();
	ERR_FAIL_COND_V(pipeline.is_null(), false);

	const RID set1 = prepared_ibl_program->material_set(prepared_param_buffer, p_bridge);
	const uint32_t groups = (p_size + 7u) / 8u;
	RD *rd = RD::get_singleton();
	const YutrelScopedLabel stage_label("IBL CustomSky to Cube", Color(0.35, 0.6, 0.85));

	for (uint32_t face = 0; face < 6; ++face) {
		const LocalVector<RD::Uniform> set0_uniforms = {
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, params_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, p_cube_faces[face]),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 2, p_bridge.get_material_sampler()),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_bridge.get_linear_clamp_sampler()),
		};
		const RID set0 = prepared_ibl_program->uniform_set(0, set0_uniforms);
		if (prepared_ibl_program->reflection.uses(0, 1) && set0.is_null()) {
			return false;
		}
		const CustomSkyCubePushConstants push = { face, p_size };
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, pipeline);
		if (set0.is_valid()) {
			rd->compute_list_bind_uniform_set(list, set0, 0);
		}
		if (set1.is_valid()) {
			rd->compute_list_bind_uniform_set(list, set1, 1);
		}
		rd->compute_list_set_push_constant(list, &push, sizeof(push));
		rd->compute_list_dispatch(list, groups, groups, 1u);
		rd->compute_list_end();
	}
	return true;
}

void CustomSkyPass::render_sky(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, bool p_draw_color, YutrelMaterialBridge &p_bridge) {
	if (!ready || !prepared_screen_program || prepared_screen_program->shader.is_null() || params_buffer.is_null()) {
		return;
	}
	SkyScreenPipelines *entry = _get_screen_pipelines(prepared_shader_rid, prepared_shader_version, prepared_screen_program->shader);
	ERR_FAIL_NULL(entry);

	const RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache(p_targets.scene_color, p_targets.velocity, p_targets.scene_depth);
	ERR_FAIL_COND(framebuffer.is_null());

	RD *rd = RD::get_singleton();
	const RID pipeline = (p_draw_color ? entry->pipeline : entry->velocity_only).get_render_pipeline(RD::INVALID_FORMAT_ID, rd->framebuffer_get_format(framebuffer));
	ERR_FAIL_COND(pipeline.is_null());

	const LocalVector<RD::Uniform> set0_uniforms = {
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, params_buffer),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 2, p_bridge.get_material_sampler()),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_bridge.get_linear_clamp_sampler()),
	};
	const RID set0 = prepared_screen_program->uniform_set(0, set0_uniforms);
	const RID set1 = prepared_screen_program->material_set(prepared_param_buffer, p_bridge);

	const YutrelScopedLabel pass_label("Yutrel CustomSkyPass", Color(0.4, 0.55, 0.95));
	const RD::DrawListID list = rd->draw_list_begin(framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 0.0f, 0, p_targets.region);
	rd->draw_list_bind_render_pipeline(list, pipeline);
	if (set0.is_valid()) {
		rd->draw_list_bind_uniform_set(list, set0, 0);
	}
	if (set1.is_valid()) {
		rd->draw_list_bind_uniform_set(list, set1, 1);
	}
	rd->draw_list_draw(list, false, 1, 3);
	rd->draw_list_end();
}

} // namespace RendererSceneRenderImplementation
