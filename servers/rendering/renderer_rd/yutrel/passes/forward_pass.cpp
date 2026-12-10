/**************************************************************************/
/*  forward_pass.cpp                                                      */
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

#include "forward_pass.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_rt_scene.h"

namespace RendererSceneRenderImplementation {

void ForwardPass::clear() {
	custom_programs.evict_stale();
	for (auto &kv : shader_param_pools) {
		kv.value.bytes.clear();
		kv.value.count = 0;
	}
	prepass_draws.clear();
	opaque_draws.clear();
	pre_transparent_draws.clear();
	transparent_draws.clear();
	opaque_needs_scene_color = false;
	pre_transparent_needs_scene_color = false;
	transparent_needs_scene_color = false;
	any_needs_rt_scene = false;
	instances.clear();
	materials.clear();
	resolved_materials.clear();
	last_resolved_rid = RID();
	has_last_resolved = false;
	custom_materials.clear();
	geometry_uploaded = false;
	lights_uploaded = false;
}

void ForwardPass::add(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, YutrelMaterialBridge &p_material_bridge,
		const Vector3 &p_camera_position, const Vector3 &p_camera_forward, const Transform3D &p_prev_transform,
		const Basis *p_normal_basis, const real_t *p_determinant) {
	const auto &data = *p_instance.data;
	if (data.skeleton.is_valid()) {
		return;
	}
	if (data.base_type == RSE::INSTANCE_MESH) {
		_add_mesh(p_instance, data.base, p_instance.transform, p_prev_transform, p_camera_mirrored, p_material_bridge,
				p_camera_position, p_camera_forward, p_normal_basis, p_determinant, Color(1, 1, 1, 1), Color(0, 0, 0, 0));
	} else if (data.base_type == RSE::INSTANCE_MULTIMESH) {
		RendererRD::MeshStorage::MultiMeshCPUView mm_view;
		if (!RendererRD::MeshStorage::get_singleton()->multimesh_get_cpu_view(data.base, mm_view) || mm_view.count == 0) {
			return;
		}
		if (!_mesh_has_forward_material(p_instance, mm_view.mesh, p_material_bridge)) {
			return;
		}
		const bool has_motion = (&p_prev_transform != &p_instance.transform) && (p_prev_transform != p_instance.transform);
		for (uint32_t i = 0; i < mm_view.count; ++i) {
			const Transform3D local = mm_view.get_transform(i);
			const Transform3D world = p_instance.transform * local;
			const Transform3D prev_world = has_motion ? (p_prev_transform * local) : world;
			_add_mesh(p_instance, mm_view.mesh, world, prev_world, p_camera_mirrored, p_material_bridge,
					p_camera_position, p_camera_forward, nullptr, nullptr, mm_view.get_color(i), mm_view.get_custom_data(i));
		}
	}
}

ForwardPass::CachedForwardMaterial ForwardPass::_resolve_material(RID p_mat_rid, YutrelMaterialBridge &p_material_bridge) {
	if (has_last_resolved && p_mat_rid == last_resolved_rid) {
		return last_resolved_entry;
	}
	if (const CachedForwardMaterial *existing = resolved_materials.getptr(p_mat_rid)) {
		last_resolved_rid = p_mat_rid;
		last_resolved_entry = *existing;
		has_last_resolved = true;
		return *existing;
	}
	CachedForwardMaterial cached;
	YutrelMaterialBridge::Material material;
	if (p_material_bridge.get_material(p_mat_rid, material, true, false)) {
		cached.valid = true;
		cached.next_pass = material.next_pass;
		if (material.is_forward()) {
			cached.mat_id = materials.size();
			cached.custom_shader = material.custom_shader_rid;
			cached.revision = material.revision;
			cached.priority = material.render_priority;
			cached.prepass_enabled = material.render_config.prepass.enabled;
			cached.forward_enabled = material.render_config.forward.enabled;
			cached.forward_queue = material.render_config.queue;
			cached.uses_scene_color = material.render_config.uses_scene_color;
			cached.uses_rt_scene = material.render_config.uses_rt_scene;

			uint32_t param_index = 0;
			const uint32_t param_size = uint32_t(material.custom_ubo_bytes.size());
			if (param_size > 0) {
				ShaderParamPool &pool = shader_param_pools[material.custom_shader_rid];
				param_index = pool.count++;
				const uint32_t byte_offset = pool.bytes.size();
				pool.bytes.resize_uninitialized(byte_offset + param_size);
				uint8_t *dst = pool.bytes.ptr() + byte_offset;
				memcpy(dst, material.custom_ubo_bytes.ptr(), param_size);
				for (const CustomTextureBinding &tex : material.custom_textures) {
					if (tex.param_offset + sizeof(uint32_t) > param_size) {
						continue;
					}
					const uint32_t packed = p_material_bridge.resolve_custom_texture(tex);
					memcpy(dst + tex.param_offset, &packed, sizeof(uint32_t));
				}
			}

			YutrelRasterMaterialData raster_mat;
			raster_mat.param_index = param_index;
			raster_mat.flags = material.data.flags;
			raster_mat.alpha_scissor_threshold = material.data.alpha_scissor_threshold;
			raster_mat.blend_mode = uint32_t(material.blend_mode);
			materials.push_back(raster_mat);
			custom_materials.insert(p_mat_rid, material);
		}
	}
	resolved_materials.insert(p_mat_rid, cached);
	last_resolved_rid = p_mat_rid;
	last_resolved_entry = cached;
	has_last_resolved = true;
	return cached;
}

bool ForwardPass::_mesh_has_forward_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, YutrelMaterialBridge &p_material_bridge) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (!meshes->mesh_get_surfaces_if_rigid(p_mesh_rid, surfaces, surface_count) || surface_count == 0) {
		return false;
	}
	constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
	constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS;
	for (uint32_t surface_index = 0; surface_index < surface_count; ++surface_index) {
		void *surface = surfaces[surface_index];
		const uint64_t format = meshes->mesh_surface_get_format(surface);
		if ((format & required) != required || (format & unsupported) ||
				meshes->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES ||
				meshes->mesh_surface_get_vertices_drawn_count(surface) == 0) {
			continue;
		}
		RID mat_rid = YutrelMaterialBridge::get_surface_material_from_surface(p_instance, surface, int(surface_index));
		RID visited[8];
		int chain_depth = 0;
		while (mat_rid.is_valid() && chain_depth < 8) {
			bool cycle = false;
			for (int v = 0; v < chain_depth; ++v) {
				if (visited[v] == mat_rid) {
					cycle = true;
					break;
				}
			}
			if (cycle) {
				break;
			}
			visited[chain_depth++] = mat_rid;
			const CachedForwardMaterial cached = _resolve_material(mat_rid, p_material_bridge);
			if (!cached.valid) {
				break;
			}
			if (cached.mat_id >= 0 && (cached.prepass_enabled || cached.forward_enabled)) {
				return true;
			}
			mat_rid = cached.next_pass;
		}
	}
	return false;
}

void ForwardPass::_add_mesh(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, const Transform3D &p_transform,
		const Transform3D &p_prev_transform, bool p_camera_mirrored, YutrelMaterialBridge &p_material_bridge,
		const Vector3 &p_camera_position, const Vector3 &p_camera_forward,
		const Basis *p_normal_basis, const real_t *p_determinant,
		const Color &p_instance_color, const Color &p_instance_custom) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (!meshes->mesh_get_surfaces_if_rigid(p_mesh_rid, surfaces, surface_count)) {
		return;
	}
	const real_t determinant = p_determinant ? *p_determinant : p_transform.basis.determinant();
	if (!Math::is_finite(determinant) || determinant == 0) {
		return;
	}

	const bool mirrored = (determinant < 0) != p_camera_mirrored;
	bool gpu_instance_ready = false;
	YutrelInstanceData gpu_instance;

	for (uint32_t surface_index = 0; surface_index < surface_count; surface_index++) {
		void *surface = surfaces[surface_index];
		const uint64_t format = meshes->mesh_surface_get_format(surface);
		constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
		constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS;
		const uint32_t vertices_drawn = meshes->mesh_surface_get_vertices_drawn_count(surface);
		if ((format & required) != required || (format & unsupported) ||
				meshes->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES ||
				vertices_drawn == 0) {
			continue;
		}

		RID mat_rid = YutrelMaterialBridge::get_surface_material_from_surface(p_instance, surface, int(surface_index));
		RID visited[8];
		int chain_depth = 0;
		bool has_surface_aabb = false;
		AABB surface_aabb;
		while (mat_rid.is_valid() && chain_depth < 8) {
			bool cycle = false;
			for (int v = 0; v < chain_depth; ++v) {
				if (visited[v] == mat_rid) {
					cycle = true;
					break;
				}
			}
			if (cycle) {
				break;
			}
			visited[chain_depth++] = mat_rid;

			const CachedForwardMaterial cached = _resolve_material(mat_rid, p_material_bridge);
			if (!cached.valid) {
				break;
			}
			const RID next_rid = cached.next_pass;
			if (cached.mat_id < 0) {
				mat_rid = next_rid;
				continue;
			}

			if (!gpu_instance_ready) {
				gpu_instance.set_transform(p_transform, p_normal_basis ? *p_normal_basis : p_transform.basis.inverse().transposed());
				gpu_instance.set_instance_data(p_instance_color, p_instance_custom);
				if (&p_prev_transform == &p_transform || p_prev_transform == p_transform) {
					memcpy(gpu_instance.prev_model, gpu_instance.model, sizeof(gpu_instance.model));
				} else {
					RendererRD::MaterialStorage::store_transform_transposed_3x4(p_prev_transform, &gpu_instance.prev_model[0][0]);
				}
				gpu_instance_ready = true;
			}
			if (!has_surface_aabb) {
				surface_aabb = meshes->mesh_surface_get_aabb(surface);
				has_surface_aabb = true;
			}

			const uint32_t instance_id = instances.size();
			instances.resize_uninitialized(instance_id + 1);
			YutrelInstanceData &surface_instance = instances[instance_id];
			surface_instance = gpu_instance;
			surface_instance.material_id = uint32_t(cached.mat_id);
			if (format & RSE::ARRAY_FLAG_COMPRESS_ATTRIBUTES) {
				surface_instance.set_compressed_aabb(surface_aabb);
				const Vector4 uv_scale = meshes->mesh_surface_get_uv_scale(surface);
				surface_instance.uv_scale[0] = uv_scale.x;
				surface_instance.uv_scale[1] = uv_scale.y;
				surface_instance.uv_scale[2] = uv_scale.z;
				surface_instance.uv_scale[3] = uv_scale.w;
			}
			if (!(format & RSE::ARRAY_FORMAT_NORMAL)) {
				surface_instance.flags |= YutrelInstanceData::NO_NORMAL;
			} else if (format & RSE::ARRAY_FORMAT_TANGENT) {
				surface_instance.flags |= YutrelInstanceData::HAS_TANGENT;
			}
			if (format & RSE::ARRAY_FORMAT_COLOR) {
				surface_instance.flags |= YutrelInstanceData::HAS_COLOR;
			}
			if (format & RSE::ARRAY_FORMAT_TEX_UV2) {
				surface_instance.flags |= YutrelInstanceData::HAS_UV2;
			}

			DrawItem item;
			item.material_rid = mat_rid;
			item.custom_shader = cached.custom_shader;
			item.revision = cached.revision;
			item.priority = cached.priority;
			item.instance_id = instance_id;
			item.primitive_count = vertices_drawn / 3;
			const Vector3 world_center = p_transform.xform(surface_aabb.get_center());
			item.distance = (p_camera_position - world_center).dot(p_camera_forward);
			item.mirrored = mirrored;
			item.surface = surface;
			item.index_array = meshes->mesh_surface_get_index_array(surface, 0);

			if (cached.prepass_enabled) {
				prepass_draws.push_back(item);
			}
			if (cached.forward_enabled) {
				if (cached.forward_queue == YutrelForwardQueue::TRANSPARENT) {
					transparent_draws.push_back(item);
					transparent_needs_scene_color |= cached.uses_scene_color;
				} else if (cached.forward_queue == YutrelForwardQueue::PRE_TRANSPARENT) {
					pre_transparent_draws.push_back(item);
					pre_transparent_needs_scene_color |= cached.uses_scene_color;
				} else {
					opaque_draws.push_back(item);
					opaque_needs_scene_color |= cached.uses_scene_color;
				}
				any_needs_rt_scene |= cached.uses_rt_scene;
			}

			mat_rid = next_rid;
		}
	}
}

YutrelCustomProgram *ForwardPass::_get_program(RID p_shader_rid, RID p_material_rid, CustomPass p_pass) {
	return custom_programs.get_or_compile(p_shader_rid, custom_materials[p_material_rid].custom_shader_version, p_pass);
}

bool ForwardPass::_ensure_geometry_uploaded() {
	if (geometry_uploaded) {
		return true;
	}
	if (!instance_buffer.upload(instances, "Yutrel Forward Instance SSBO") ||
			!material_buffer.upload(materials, "Yutrel Forward Raster Material SSBO")) {
		return false;
	}
	for (KeyValue<RID, ShaderParamPool> &kv : shader_param_pools) {
		if (!kv.value.bytes.is_empty() && !kv.value.buffer.upload(kv.value.bytes, "Yutrel Forward Material Params SSBO")) {
			return false;
		}
	}
	geometry_uploaded = true;
	return true;
}

bool ForwardPass::_ensure_lights_uploaded(const LocalVector<DirectionalLightItem> &p_lights) {
	if (lights_uploaded) {
		return true;
	}
	LocalVector<YutrelForwardDirectionalLight> gpu;
	gpu.reserve(MAX(1u, p_lights.size()));
	for (const DirectionalLightItem &light : p_lights) {
		YutrelForwardDirectionalLight entry;
		memcpy(entry.direction, light.params.direction, sizeof(entry.direction));
		entry.shadow_opacity = light.shadow_opacity;
		memcpy(entry.radiance, light.params.radiance, sizeof(entry.radiance));
		entry.shadow_index = light.params.has_shadow ? 0u : UINT32_MAX;
		gpu.push_back(entry);
	}
	if (gpu.is_empty()) {
		gpu.push_back(YutrelForwardDirectionalLight{});
	}
	lights_uploaded = light_buffer.upload(gpu, "Yutrel Forward Directional Lights");
	return lights_uploaded;
}

void ForwardPass::_resolve_draws(LocalVector<DrawItem> &r_draws, RD::FramebufferFormatID p_fb_format, CustomPass p_pass, CustomPass p_rt_pass,
		const LocalVector<RD::Uniform> &p_frame_uniforms, YutrelMaterialBridge &p_bridge, YutrelRayTracingScene *p_rt_scene,
		bool p_is_prepass, uint32_t p_color_attachments, bool p_transparent_reactive) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	RD *rd = RD::get_singleton();
	struct CachedShaderState {
		RID frame_set;
		RID material_set;
		RID rt_set;
		uint64_t vertex_mask = 0;
	};
	HashMap<RID, CachedShaderState> shader_states;
	const bool rt_available = p_rt_scene && p_rt_scene->has_tlas();

	for (DrawItem &item : r_draws) {
		const YutrelShaderRenderConfig &cfg = custom_materials[item.material_rid].render_config;
		const bool use_rt = rt_available && cfg.uses_rt_scene && !p_is_prepass;
		YutrelCustomProgram *program = _get_program(item.custom_shader, item.material_rid, use_rt ? p_rt_pass : p_pass);
		if (!program) {
			item.pipeline = RID();
			continue;
		}
		item.shader = program->shader;

		CachedShaderState *cached_shader = shader_states.getptr(program->shader);
		if (!cached_shader) {
			CachedShaderState state;
			state.frame_set = program->uniform_set(0, p_frame_uniforms);
			if (program->reflection.active_bindings.has(1)) {
				const ShaderParamPool *pool = shader_param_pools.getptr(item.custom_shader);
				const RID param_buf = pool ? pool->buffer.get_buffer() : RID();
				state.material_set = program->material_set(param_buf, p_bridge);
			}
			if (use_rt && program->reflection.active_bindings.has(2)) {
				state.rt_set = p_rt_scene->get_uniform_set(program->shader, 2);
			}
			state.vertex_mask = rd->shader_get_vertex_input_attribute_mask(program->shader);
			cached_shader = &shader_states.insert(program->shader, state)->value;
		}
		item.frame_set = cached_shader->frame_set;
		item.material_set = cached_shader->material_set;
		item.rt_set = cached_shader->rt_set;
		if ((program->reflection.active_bindings.has(0) && item.frame_set.is_null()) ||
				(program->reflection.active_bindings.has(1) && item.material_set.is_null()) ||
				(program->reflection.active_bindings.has(2) && item.rt_set.is_null())) {
			item.pipeline = RID();
			continue;
		}

		RD::VertexFormatID vertex_format;
		meshes->mesh_surface_get_vertex_arrays_and_format(item.surface, cached_shader->vertex_mask, false, false, item.vertex_array, vertex_format);

		const YutrelPassRenderState &state = p_is_prepass ? cfg.prepass : cfg.forward;
		item.render_state = state;
		item.pipeline = program->get_state_pipeline(vertex_format, p_fb_format, state, p_color_attachments, p_transparent_reactive);
	}
}

template <typename PushConstT>
void ForwardPass::_submit_draws(RD *p_rd, RD::DrawListID p_list, const LocalVector<DrawItem> &p_draws, PushConstT &r_pc, RenderingServerTypes::RenderInfo *p_render_info) {
	RID bound_pipeline;
	RID bound_frame;
	RID bound_material;
	RID bound_rt;
	RID bound_vertex_array;
	RID bound_index_array;
	YutrelForwardDynamicStateTracker dynamic_state;
	for (const DrawItem &item : p_draws) {
		if (item.pipeline.is_null() || item.vertex_array.is_null()) {
			continue;
		}
		if (item.pipeline != bound_pipeline) {
			p_rd->draw_list_bind_render_pipeline(p_list, item.pipeline);
			bound_pipeline = item.pipeline;
			bound_frame = RID();
			bound_material = RID();
			bound_rt = RID();
		}
		YutrelCustomProgram::apply_forward_dynamic_state(p_list, item.render_state, item.mirrored, dynamic_state);
		if (item.frame_set.is_valid() && item.frame_set != bound_frame) {
			p_rd->draw_list_bind_uniform_set(p_list, item.frame_set, 0);
			bound_frame = item.frame_set;
		}
		if (item.material_set.is_valid() && item.material_set != bound_material) {
			p_rd->draw_list_bind_uniform_set(p_list, item.material_set, 1);
			bound_material = item.material_set;
		}
		if (item.rt_set.is_valid() && item.rt_set != bound_rt) {
			p_rd->draw_list_bind_uniform_set(p_list, item.rt_set, 2);
			bound_rt = item.rt_set;
		}
		r_pc.draw_id = item.instance_id;
		p_rd->draw_list_set_push_constant(p_list, &r_pc, sizeof(r_pc));
		if (item.vertex_array != bound_vertex_array) {
			p_rd->draw_list_bind_vertex_array(p_list, item.vertex_array);
			bound_vertex_array = item.vertex_array;
		}
		if (item.index_array.is_valid() && item.index_array != bound_index_array) {
			p_rd->draw_list_bind_index_array(p_list, item.index_array);
			bound_index_array = item.index_array;
		}
		p_rd->draw_list_draw(p_list, item.index_array.is_valid(), 1);
		if (p_render_info) {
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME]++;
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += item.primitive_count;
		}
	}
}

bool ForwardPass::render_prepass(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, YutrelMaterialBridge &p_bridge,
		RenderingServerTypes::RenderInfo *p_render_info) {
	if (prepass_draws.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!_ensure_geometry_uploaded(), false);
	RD *rd = RD::get_singleton();
	using Uniform = RD::Uniform;
	LocalVector<Uniform> frame_uniforms = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, material_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, p_bridge.get_linear_clamp_sampler()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, p_bridge.get_material_sampler()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, p_bridge.get_point_clamp_sampler()),
	};

	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(p_targets.base_framebuffer);
	_resolve_draws(prepass_draws, fb_format, CustomPass::FORWARD_PREPASS, CustomPass::FORWARD_PREPASS, frame_uniforms, p_bridge, nullptr, true, 6, false);
	prepass_draws.sort_custom<PrepassOrder>();

	RENDER_TIMESTAMP("Yutrel Forward Prepass");
	const YutrelScopedLabel label("Yutrel Forward Prepass", Color(0.25, 0.75, 0.85));
	const RD::DrawListID list = rd->draw_list_begin(p_targets.base_framebuffer, RD::DRAW_DEFAULT_ALL, {}, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	struct {
		uint32_t draw_id;
	} pc = {};
	_submit_draws(rd, list, prepass_draws, pc, p_render_info);
	rd->draw_list_end();
	return true;
}

bool ForwardPass::_render_forward(YutrelForwardQueue p_queue, const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const YutrelSkyParams &p_sky, YutrelMaterialBridge &p_bridge,
		YutrelRayTracingScene *p_rt_scene, bool p_clear_reactive, const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	LocalVector<DrawItem> &draws = p_queue == YutrelForwardQueue::TRANSPARENT
			? transparent_draws
			: (p_queue == YutrelForwardQueue::PRE_TRANSPARENT ? pre_transparent_draws : opaque_draws);
	if (draws.is_empty()) {
		return true;
	}
	const bool is_transparent = p_queue != YutrelForwardQueue::OPAQUE;
	ERR_FAIL_COND_V(!_ensure_geometry_uploaded() || !_ensure_lights_uploaded(p_lights), false);
	RD *rd = RD::get_singleton();
	const RID sh_buf = p_has_ibl ? p_ibl.get_sh_buffer() : p_bridge.get_empty_sh_buffer();
	ERR_FAIL_COND_V(sh_buf.is_null(), false);
	using TextureStorage = RendererRD::TextureStorage;
	const RID cube = p_has_ibl ? p_ibl.get_prefilter_cubemap() : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID shadow_mask = p_targets.primary_shadow_mask.is_valid() ? p_targets.primary_shadow_mask : p_bridge.get_white_texture();
	const RID depth_copy = p_targets.scene_depth_copy.is_valid() ? p_targets.scene_depth_copy : p_bridge.get_white_texture();
	const RID color_copy = p_targets.scene_color_copy.is_valid() ? p_targets.scene_color_copy : p_bridge.get_white_texture();
	const RID prepass_aux = p_targets.gbuffer_d.is_valid() ? p_targets.gbuffer_d : p_bridge.get_white_texture();
	const RID gbuffer_a = p_targets.gbuffer_a.is_valid() ? p_targets.gbuffer_a : p_bridge.get_white_texture();
	const RID gbuffer_b = p_targets.gbuffer_b.is_valid() ? p_targets.gbuffer_b : p_bridge.get_flat_normal_texture();
	const RID gbuffer_c = p_targets.gbuffer_c.is_valid() ? p_targets.gbuffer_c : p_bridge.get_white_texture();
	const RID linear_clamp = p_bridge.get_linear_clamp_sampler();

	using Uniform = RD::Uniform;
	LocalVector<Uniform> frame_uniforms = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, material_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, light_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, shadow_mask),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, depth_copy),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, prepass_aux),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, p_dfg_lut),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, linear_clamp),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, cube),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 10, p_has_ibl ? p_ibl.get_cube_sampler() : linear_clamp),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, sh_buf),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, p_bridge.get_material_sampler()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, p_bridge.get_point_clamp_sampler()),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 14, color_copy),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 15, gbuffer_a),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 16, gbuffer_b),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 17, gbuffer_c),
	};
	if (p_fog) {
		p_fog->append_inline_uniforms(frame_uniforms);
	}

	const RID framebuffer = is_transparent
			? FramebufferCacheRD::get_singleton()->get_cache(p_targets.scene_color, p_targets.reactive_mask, p_targets.scene_depth)
			: p_targets.forward_framebuffer;
	ERR_FAIL_COND_V(framebuffer.is_null(), false);
	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(framebuffer);
	_resolve_draws(draws, fb_format,
			is_transparent ? CustomPass::FORWARD_TRANSPARENT : CustomPass::FORWARD,
			is_transparent ? CustomPass::FORWARD_TRANSPARENT_RT : CustomPass::FORWARD_RT,
			frame_uniforms, p_bridge, p_rt_scene, false, is_transparent ? 2u : 1u, is_transparent);
	if (is_transparent) {
		draws.sort_custom<TransparentOrder>();
	} else {
		draws.sort_custom<OpaqueOrder>();
	}

	struct {
		uint32_t draw_id;
		uint32_t light_count;
		uint32_t has_ibl;
		YutrelSkyParams sky;
		float prefilter_max_mip;
		uint32_t has_primary_shadow;
	} pc = {
		0,
		p_lights.size(),
		uint32_t(p_has_ibl),
		p_sky,
		IBLPass::get_prefilter_max_mip(),
		uint32_t(!p_lights.is_empty() && p_lights[0].params.has_shadow),
	};
	static_assert(sizeof(pc) == 32);

	const char *pass_name = p_queue == YutrelForwardQueue::TRANSPARENT
			? "Yutrel Custom Forward Transparent"
			: (p_queue == YutrelForwardQueue::PRE_TRANSPARENT ? "Yutrel Custom Forward Pre-Transparent" : "Yutrel Custom Forward");
	const Color label_color = p_queue == YutrelForwardQueue::TRANSPARENT
			? Color(0.95, 0.7, 0.35)
			: (p_queue == YutrelForwardQueue::PRE_TRANSPARENT ? Color(0.25, 0.75, 0.95) : Color(0.95, 0.55, 0.25));
	RENDER_TIMESTAMP(pass_name);
	const YutrelScopedLabel label(p_queue == YutrelForwardQueue::TRANSPARENT
					? Span<char>("Yutrel Custom Forward Transparent")
					: (p_queue == YutrelForwardQueue::PRE_TRANSPARENT ? Span<char>("Yutrel Custom Forward Pre-Transparent") : Span<char>("Yutrel Custom Forward")),
			label_color);
	const bool clear_reactive = is_transparent && p_clear_reactive;
	const BitField<RD::DrawFlags> flags = clear_reactive ? RD::DRAW_CLEAR_COLOR_1 : RD::DRAW_DEFAULT_ALL;
	const Vector<Color> clear_colors = clear_reactive ? Vector<Color>{ Color(), Color(0, 0, 0, 0) } : Vector<Color>();
	const RD::DrawListID list = rd->draw_list_begin(framebuffer, flags, clear_colors, 0.0f, 0, p_targets.region,
			is_transparent ? RDD::BreadcrumbMarker::TRANSPARENT_PASS : RDD::BreadcrumbMarker::OPAQUE_PASS);
	_submit_draws(rd, list, draws, pc, p_render_info);
	rd->draw_list_end();
	return true;
}

bool ForwardPass::render_opaque(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const YutrelSkyParams &p_sky, YutrelMaterialBridge &p_bridge,
		YutrelRayTracingScene *p_rt_scene, const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	return _render_forward(YutrelForwardQueue::OPAQUE, p_targets, p_frame_buffer, p_lights, p_dfg_lut, p_ibl, p_has_ibl, p_sky, p_bridge, p_rt_scene, false, p_fog, p_render_info);
}

bool ForwardPass::render_pre_transparent(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const YutrelSkyParams &p_sky, YutrelMaterialBridge &p_bridge,
		YutrelRayTracingScene *p_rt_scene, bool p_clear_reactive, const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	return _render_forward(YutrelForwardQueue::PRE_TRANSPARENT, p_targets, p_frame_buffer, p_lights, p_dfg_lut, p_ibl, p_has_ibl, p_sky, p_bridge, p_rt_scene, p_clear_reactive, p_fog, p_render_info);
}

bool ForwardPass::render_transparent(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const YutrelSkyParams &p_sky, YutrelMaterialBridge &p_bridge,
		YutrelRayTracingScene *p_rt_scene, bool p_clear_reactive, const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	return _render_forward(YutrelForwardQueue::TRANSPARENT, p_targets, p_frame_buffer, p_lights, p_dfg_lut, p_ibl, p_has_ibl, p_sky, p_bridge, p_rt_scene, p_clear_reactive, p_fog, p_render_info);
}

#ifdef TOOLS_ENABLED
static uint64_t forward_hash_bytes_u64(uint64_t p_hash, const void *p_data, size_t p_size) {
	const uint8_t *bytes = static_cast<const uint8_t *>(p_data);
	const size_t words = p_size / sizeof(uint64_t);
	const uint64_t *u64 = reinterpret_cast<const uint64_t *>(bytes);
	for (size_t i = 0; i < words; ++i) {
		p_hash = (p_hash ^ u64[i]) * 1099511628211ull;
	}
	for (size_t i = words * sizeof(uint64_t); i < p_size; ++i) {
		p_hash = (p_hash ^ bytes[i]) * 1099511628211ull;
	}
	return p_hash;
}

uint64_t ForwardPass::get_render_hash(uint64_t p_hash) const {
	if (!instances.is_empty()) {
		p_hash = forward_hash_bytes_u64(p_hash, instances.ptr(), instances.size() * sizeof(YutrelInstanceData));
	}
	if (!materials.is_empty()) {
		p_hash = forward_hash_bytes_u64(p_hash, materials.ptr(), materials.size() * sizeof(YutrelRasterMaterialData));
	}
	for (const KeyValue<RID, ShaderParamPool> &kv : shader_param_pools) {
		if (!kv.value.bytes.is_empty()) {
			p_hash = hash_djb2_one_64(kv.key.get_id(), p_hash);
			p_hash = forward_hash_bytes_u64(p_hash, kv.value.bytes.ptr(), kv.value.bytes.size());
		}
	}
	auto hash_draws = [&](const LocalVector<DrawItem> &p_list) {
		for (const DrawItem &item : p_list) {
			p_hash = hash_djb2_one_64(uintptr_t(item.surface), p_hash);
			p_hash = hash_djb2_one_64(item.material_rid.get_id(), p_hash);
			p_hash = hash_djb2_one_64(item.revision, p_hash);
			p_hash = hash_djb2_one_64(uint64_t(item.priority), p_hash);
		}
	};
	hash_draws(prepass_draws);
	hash_draws(opaque_draws);
	hash_draws(pre_transparent_draws);
	hash_draws(transparent_draws);
	return p_hash;
}
#endif

} // namespace RendererSceneRenderImplementation
