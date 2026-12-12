/**************************************************************************/
/*  light_function_pass.cpp                                               */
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

#include "light_function_pass.h"

#include "servers/rendering/renderer_rd/yutrel/yutrel_material_settings.h"

namespace RendererSceneRenderImplementation {

namespace {

struct LightFunctionScreenParams {
	float light_dir[4] = {};
	int32_t region_origin[2] = {};
	int32_t region_size[2] = {};
	uint32_t has_existing_shadow = 0;
	uint32_t pad[3] = {};
};
static_assert(sizeof(LightFunctionScreenParams) == 48);

struct LightFunctionLumenParams {
	float camera_pos_time[4] = {};
	uint32_t slot = 0;
	uint32_t frame_index = 0;
	uint32_t pad[2] = {};
};
static_assert(sizeof(LightFunctionLumenParams) == 32);

struct LightFunctionVolumetricParams {
	float light_dir[4] = {};
};
static_assert(sizeof(LightFunctionVolumetricParams) == 16);

} // namespace

LightFunctionPass::~LightFunctionPass() {
	for (const KeyValue<RID, CachedMaterialBuffer *> &kv : material_buffers) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	material_buffers.clear();
}

void LightFunctionPass::begin_frame() {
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
}

bool LightFunctionPass::is_valid_light_function(RID p_material_rid, YutrelMaterialBridge &p_bridge) const {
	if (p_material_rid.is_null()) {
		return false;
	}
	YutrelMaterialBridge::Material material;
	return p_bridge.get_material(p_material_rid, material, false, false, true) && material.is_light_function();
}

bool LightFunctionPass::_prepare_material(RID p_material_rid, CustomPass p_pass, YutrelMaterialBridge &p_bridge,
		YutrelCustomProgram *&r_program, RID &r_param_buffer) {
	if (p_material_rid.is_null()) {
		return false;
	}
	YutrelMaterialBridge::Material material;
	if (!p_bridge.get_material(p_material_rid, material, false, false, true) || !material.is_light_function()) {
		return false;
	}
	YutrelCustomProgram *program = programs.get_or_compile(material.custom_shader_rid, material.custom_shader_version, p_pass);
	if (!program || program->get_compute_pipeline().is_null()) {
		return false;
	}

	RID param_buffer;
	const uint32_t param_size = uint32_t(material.custom_ubo_bytes.size());
	if (param_size > 0) {
		CachedMaterialBuffer *&entry = material_buffers[p_material_rid];
		if (!entry) {
			entry = memnew(CachedMaterialBuffer);
		}
		const uint64_t cur_tex_gen = p_bridge.get_bindless_texture_generation();
		const uint64_t cur_arr_gen = p_bridge.get_bindless_texture_array_generation();
		const uint64_t cur_t3d_gen = p_bridge.get_bindless_texture_3d_generation();
		if (entry->buffer.get_buffer().is_null() || entry->revision != material.revision ||
				entry->shader_version != material.custom_shader_version ||
				entry->tex_gen != cur_tex_gen || entry->arr_gen != cur_arr_gen || entry->t3d_gen != cur_t3d_gen) {
			LocalVector<uint8_t> packed;
			packed.resize_uninitialized(param_size);
			memcpy(packed.ptr(), material.custom_ubo_bytes.ptr(), param_size);
			for (const CustomTextureBinding &tex : material.custom_textures) {
				if (tex.param_offset + sizeof(uint32_t) > param_size) {
					continue;
				}
				const uint32_t handle = p_bridge.resolve_custom_texture(tex);
				memcpy(packed.ptr() + tex.param_offset, &handle, sizeof(uint32_t));
			}
			if (!entry->buffer.upload(packed, "Yutrel LightFunction Params")) {
				return false;
			}
			entry->revision = material.revision;
			entry->shader_version = material.custom_shader_version;
			entry->tex_gen = p_bridge.get_bindless_texture_generation();
			entry->arr_gen = p_bridge.get_bindless_texture_array_generation();
			entry->t3d_gen = p_bridge.get_bindless_texture_3d_generation();
		}
		param_buffer = entry->buffer.get_buffer();
	}

	r_program = program;
	r_param_buffer = param_buffer;
	return true;
}

bool LightFunctionPass::render_screen(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const DirectionalLightItem &p_light,
		bool p_has_existing_shadow, YutrelMaterialBridge &p_bridge) {
	YutrelCustomProgram *program = nullptr;
	RID param_buffer;
	if (!_prepare_material(p_light.light_function_material, CustomPass::LIGHT_FUNCTION_SCREEN, p_bridge, program, param_buffer)) {
		return false;
	}

	const LocalVector<RD::Uniform> set0_uniforms = {
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_targets.scene_depth),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 2, p_targets.shadow_mask),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_bridge.get_material_sampler()),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, p_bridge.get_linear_clamp_sampler()),
	};
	const RID set0 = program->uniform_set(0, set0_uniforms);
	const RID set1 = program->material_set(param_buffer, p_bridge);
	if (program->reflection.uses(0, 2) && set0.is_null()) {
		return false;
	}

	LightFunctionScreenParams params;
	memcpy(params.light_dir, p_light.params.direction, sizeof(params.light_dir));
	params.region_origin[0] = p_targets.region.position.x;
	params.region_origin[1] = p_targets.region.position.y;
	params.region_size[0] = p_targets.region.size.x;
	params.region_size[1] = p_targets.region.size.y;
	params.has_existing_shadow = p_has_existing_shadow ? 1u : 0u;

	const YutrelScopedLabel pass_label("Yutrel LightFunctionPass (Screen)", Color(0.95, 0.75, 0.25));
	RD *rd = RD::get_singleton();
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, program->get_compute_pipeline());
	if (set0.is_valid()) {
		rd->compute_list_bind_uniform_set(list, set0, 0);
	}
	if (set1.is_valid()) {
		rd->compute_list_bind_uniform_set(list, set1, 1);
	}
	rd->compute_list_set_push_constant(list, &params, sizeof(params));
	rd->compute_list_dispatch(list, (uint32_t(p_targets.region.size.x) + 7u) / 8u, (uint32_t(p_targets.region.size.y) + 7u) / 8u, 1u);
	rd->compute_list_end();
	return true;
}

bool LightFunctionPass::render_lumen(const LumenInputs &p_lumen, RID p_material_rid, YutrelMaterialBridge &p_bridge) {
	YutrelCustomProgram *program = nullptr;
	RID param_buffer;
	if (!_prepare_material(p_material_rid, CustomPass::LIGHT_FUNCTION_LUMEN, p_bridge, program, param_buffer)) {
		return false;
	}

	const LocalVector<RD::Uniform> set0_uniforms = {
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_lumen.pages),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_lumen.cards),
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 2, p_lumen.scene_uniforms),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_lumen.depths),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_lumen.normals),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_lumen.albedo),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_lumen.emissive),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_lumen.lights),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, p_lumen.slot_counts),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, p_lumen.slot_offsets),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 10, p_lumen.compact_tiles),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, p_lumen.shadow_masks),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, p_bridge.get_material_sampler()),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, p_bridge.get_linear_clamp_sampler()),
	};
	const RID set0 = program->uniform_set(0, set0_uniforms);
	const RID set1 = program->material_set(param_buffer, p_bridge);
	if (set0.is_null()) {
		return false;
	}

	LightFunctionLumenParams params;
	params.camera_pos_time[0] = p_lumen.camera_pos.x;
	params.camera_pos_time[1] = p_lumen.camera_pos.y;
	params.camera_pos_time[2] = p_lumen.camera_pos.z;
	params.camera_pos_time[3] = p_lumen.time;
	params.slot = p_lumen.slot;
	params.frame_index = p_lumen.frame_index;

	const YutrelScopedLabel pass_label("Yutrel LightFunctionPass (Lumen)", Color(0.95, 0.75, 0.25));
	RD *rd = RD::get_singleton();
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, program->get_compute_pipeline());
	rd->compute_list_bind_uniform_set(list, set0, 0);
	if (set1.is_valid()) {
		rd->compute_list_bind_uniform_set(list, set1, 1);
	}
	rd->compute_list_set_push_constant(list, &params, sizeof(params));
	rd->compute_list_dispatch_indirect(list, p_lumen.slot_args, p_lumen.slot_args_offset);
	rd->compute_list_end();
	return true;
}

bool LightFunctionPass::render_volumetric(const VolumetricInputs &p_volumetric, RID p_material_rid, YutrelMaterialBridge &p_bridge) {
	if (p_volumetric.grid_w == 0 || p_volumetric.grid_h == 0 || p_volumetric.grid_d == 0 || p_volumetric.output_3d.is_null()) {
		return false;
	}
	YutrelCustomProgram *program = nullptr;
	RID param_buffer;
	if (!_prepare_material(p_material_rid, CustomPass::LIGHT_FUNCTION_VOLUMETRIC, p_bridge, program, param_buffer)) {
		return false;
	}

	const LocalVector<RD::Uniform> set0_uniforms = {
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_volumetric.frame_buffer),
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, p_volumetric.fog_uniforms),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_volumetric.blue_noise),
		RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 3, p_volumetric.output_3d),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, p_bridge.get_material_sampler()),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, p_bridge.get_linear_clamp_sampler()),
		RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_volumetric.furthest_hzb),
	};
	const RID set0 = program->uniform_set(0, set0_uniforms);
	const RID set1 = program->material_set(param_buffer, p_bridge);
	if (program->reflection.uses(0, 3) && set0.is_null()) {
		return false;
	}

	LightFunctionVolumetricParams params;
	memcpy(params.light_dir, p_volumetric.light_dir, sizeof(params.light_dir));

	const YutrelScopedLabel pass_label("Yutrel LightFunctionPass (Volumetric)", Color(0.95, 0.75, 0.25));
	RD *rd = RD::get_singleton();
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, program->get_compute_pipeline());
	if (set0.is_valid()) {
		rd->compute_list_bind_uniform_set(list, set0, 0);
	}
	if (set1.is_valid()) {
		rd->compute_list_bind_uniform_set(list, set1, 1);
	}
	rd->compute_list_set_push_constant(list, &params, sizeof(params));
	rd->compute_list_dispatch(list, (p_volumetric.grid_w + 3u) / 4u, (p_volumetric.grid_h + 3u) / 4u, (p_volumetric.grid_d + 3u) / 4u);
	rd->compute_list_end();
	return true;
}

} // namespace RendererSceneRenderImplementation
