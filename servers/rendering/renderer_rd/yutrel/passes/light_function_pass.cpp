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

#include "servers/rendering/renderer_rd/yutrel/material_settings.h"
#include "servers/rendering/renderer_rd/yutrel/material_system.h"

namespace yutrel {

namespace {

struct LightFunctionScreenParams {
	float light_dir[4] = {};
	int32_t region_origin[2] = {};
	int32_t region_size[2] = {};
	uint32_t has_existing_shadow = 0;
	uint32_t pad[3] = {};
};
static_assert(sizeof(LightFunctionScreenParams) == 48);

struct LightFunctionWorldCacheParams {
	float light_dir[3];
	uint32_t light_index;
};
static_assert(sizeof(LightFunctionWorldCacheParams) == 16);

struct LightFunctionReflectionParams {
	float light_dir[3];
	uint32_t light_index;
	uint32_t max_samples;
	uint32_t max_groups_x;
	uint32_t pad[2] = {};
};
static_assert(sizeof(LightFunctionReflectionParams) == 32);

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
		MaterialSettings settings;
		if (!MaterialSettings::get(cur->key, settings)) {
			if (cur->value) {
				memdelete(cur->value);
			}
			material_buffers.remove(cur);
		}
	}
}

bool LightFunctionPass::is_valid_light_function(RID p_material_rid, MaterialSystem &p_bridge) const {
	if (p_material_rid.is_null()) {
		return false;
	}
	MaterialSystem::Material material;
	return p_bridge.get_material(p_material_rid, material, false, false, true) && material.is_light_function();
}

bool LightFunctionPass::_prepare_material(RID p_material_rid, CustomPass p_pass, MaterialSystem &p_bridge,
		CustomShaderProgram *&r_program, RID &r_param_buffer) {
	if (p_material_rid.is_null()) {
		return false;
	}
	MaterialSystem::Material material;
	if (!p_bridge.get_material(p_material_rid, material, false, false, true) || !material.is_light_function()) {
		return false;
	}
	CustomShaderProgram *program = programs.get_or_compile(material.custom_shader_rid, material.custom_shader_version, p_pass);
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

bool LightFunctionPass::render_screen(const SceneTextures &p_targets, RID p_frame_buffer, const DirectionalLightItem &p_light,
		bool p_has_existing_shadow, MaterialSystem &p_bridge) {
	CustomShaderProgram *program = nullptr;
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

	const ScopedGpuLabel pass_label("Yutrel LightFunctionPass (Screen)", Color(0.95, 0.75, 0.25));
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

bool LightFunctionPass::prepare_world_cache(const DirectionalLightItem &p_light, MaterialSystem &p_bridge, WorldCacheMaterial &r_material) {
	return _prepare_material(p_light.light_function_material, CustomPass::LIGHT_FUNCTION_WORLD_CACHE, p_bridge, r_material.program, r_material.param_buffer);
}

bool LightFunctionPass::render_world_cache(const WorldCacheInputs &p_inputs, const WorldCacheMaterial &p_material,
		const DirectionalLightItem &p_light, MaterialSystem &p_bridge) {
	CustomShaderProgram *program = p_material.program;
	const LocalVector<RD::Uniform> set0_uniforms = {
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, p_inputs.cache_uniforms),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.queue),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.samples),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.sums),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, p_bridge.get_material_sampler()),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, p_bridge.get_linear_clamp_sampler()),
	};
	const RID set0 = program->uniform_set(0, set0_uniforms);
	const RID set1 = program->material_set(p_material.param_buffer, p_bridge);
	ERR_FAIL_COND_V(set0.is_null() || (program->reflection.active_bindings.has(1) && set1.is_null()), false);

	LightFunctionWorldCacheParams params;
	memcpy(params.light_dir, p_light.params.direction, sizeof(params.light_dir));
	params.light_index = p_material.light_index;

	const ScopedGpuLabel pass_label("Yutrel LightFunctionPass (World Cache)", Color(0.95, 0.75, 0.25));
	RD *rd = RD::get_singleton();
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, program->get_compute_pipeline());
	rd->compute_list_bind_uniform_set(list, set0, 0);
	if (set1.is_valid()) {
		rd->compute_list_bind_uniform_set(list, set1, 1);
	}
	rd->compute_list_set_push_constant(list, &params, sizeof(params));
	rd->compute_list_dispatch(list, p_inputs.groups, 1, 1);
	rd->compute_list_end();
	return true;
}

bool LightFunctionPass::prepare_reflection(const DirectionalLightItem &p_light, MaterialSystem &p_bridge, WorldCacheMaterial &r_material) {
	return _prepare_material(p_light.light_function_material, CustomPass::LIGHT_FUNCTION_REFLECTION, p_bridge, r_material.program, r_material.param_buffer);
}

bool LightFunctionPass::render_reflection(const ReflectionInputs &p_inputs, const WorldCacheMaterial &p_material,
		const DirectionalLightItem &p_light, MaterialSystem &p_bridge) {
	CustomShaderProgram *program = p_material.program;
	const LocalVector<RD::Uniform> set0_uniforms = {
		RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_inputs.frame_buffer),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.counts),
		RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.samples),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_bridge.get_material_sampler()),
		RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, p_bridge.get_linear_clamp_sampler()),
	};
	const RID set0 = program->uniform_set(0, set0_uniforms);
	const RID set1 = program->material_set(p_material.param_buffer, p_bridge);
	ERR_FAIL_COND_V(set0.is_null() || (program->reflection.active_bindings.has(1) && set1.is_null()), false);

	LightFunctionReflectionParams params;
	memcpy(params.light_dir, p_light.params.direction, sizeof(params.light_dir));
	params.light_index = p_material.light_index;
	params.max_samples = p_inputs.max_samples;
	params.max_groups_x = p_inputs.max_groups_x;

	const ScopedGpuLabel pass_label("Yutrel LightFunctionPass (Reflections)", Color(0.95, 0.75, 0.25));
	RD *rd = RD::get_singleton();
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, program->get_compute_pipeline());
	rd->compute_list_bind_uniform_set(list, set0, 0);
	if (set1.is_valid()) {
		rd->compute_list_bind_uniform_set(list, set1, 1);
	}
	rd->compute_list_set_push_constant(list, &params, sizeof(params));
	rd->compute_list_dispatch_indirect(list, p_inputs.indirect_args, p_inputs.indirect_offset);
	rd->compute_list_end();
	return true;
}

bool LightFunctionPass::render_volumetric(const VolumetricInputs &p_volumetric, RID p_material_rid, MaterialSystem &p_bridge) {
	if (p_volumetric.grid_w == 0 || p_volumetric.grid_h == 0 || p_volumetric.grid_d == 0 || p_volumetric.output_3d.is_null()) {
		return false;
	}
	CustomShaderProgram *program = nullptr;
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

	const ScopedGpuLabel pass_label("Yutrel LightFunctionPass (Volumetric)", Color(0.95, 0.75, 0.25));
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

} // namespace yutrel
