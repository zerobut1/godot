/**************************************************************************/
/*  decal_pass.cpp                                                        */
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

#include "decal_pass.h"

#include "skinning_pass.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/yutrel/yutrel_gpu_scene.h"

namespace RendererSceneRenderImplementation {

void DecalPass::clear() {
	custom_programs.evict_stale();
	for (auto &kv : shader_param_pools) {
		kv.value.bytes.clear();
		kv.value.count = 0;
	}
	draws.clear();
	instances.clear();
	indirect_cmds.clear();
	materials.clear();
	resolved_materials.clear();
	last_resolved_rid = RID();
	has_last_resolved = false;
	custom_materials.clear();
	geometry_uploaded = false;
}

void DecalPass::add(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, YutrelGpuScene &p_gpu_scene, SkinningPass *p_skinning_pass,
		YutrelMaterialBridge &p_material_bridge, const Basis *p_normal_basis, const real_t *p_determinant, bool p_teleported) {
	const auto &data = *p_instance.data;
	if (data.base_type == RSE::INSTANCE_MESH) {
		_add_mesh(p_instance, data.base, p_instance.transform, p_camera_mirrored, p_gpu_scene, p_skinning_pass, p_teleported,
				p_material_bridge, p_normal_basis, p_determinant, Color(1, 1, 1, 1), Color(0, 0, 0, 0));
	} else if (data.base_type == RSE::INSTANCE_MULTIMESH) {
		RendererRD::MeshStorage::MultiMeshCPUView mm_view;
		if (!RendererRD::MeshStorage::get_singleton()->multimesh_get_cpu_view(data.base, mm_view) || mm_view.count == 0) {
			return;
		}
		if (!_mesh_has_decal_material(p_instance, mm_view.mesh, p_material_bridge)) {
			return;
		}
		for (uint32_t i = 0; i < mm_view.count; ++i) {
			const Transform3D world = p_instance.transform * mm_view.get_transform(i);
			_add_mesh(p_instance, mm_view.mesh, world, p_camera_mirrored, p_gpu_scene, nullptr, false,
					p_material_bridge, nullptr, nullptr, mm_view.get_color(i), mm_view.get_custom_data(i));
		}
	}
}

DecalPass::CachedDecalMaterial DecalPass::_resolve_material(RID p_mat_rid, YutrelMaterialBridge &p_material_bridge) {
	if (has_last_resolved && p_mat_rid == last_resolved_rid) {
		return last_resolved_entry;
	}
	if (const CachedDecalMaterial *existing = resolved_materials.getptr(p_mat_rid)) {
		last_resolved_rid = p_mat_rid;
		last_resolved_entry = *existing;
		has_last_resolved = true;
		return *existing;
	}
	CachedDecalMaterial cached;
	YutrelMaterialBridge::Material material;
	if (p_material_bridge.get_material(p_mat_rid, material, true, false)) {
		cached.valid = true;
		cached.next_pass = material.next_pass;
		if (material.is_decal() && material.render_config.decal.has_any_write()) {
			cached.mat_id = materials.size();
			cached.custom_shader = material.custom_shader_rid;
			cached.revision = material.revision;
			cached.priority = material.render_priority;
			cached.has_any_write = true;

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

bool DecalPass::_mesh_has_decal_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, YutrelMaterialBridge &p_material_bridge) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (!meshes->mesh_get_surfaces(p_mesh_rid, surfaces, surface_count) || surface_count == 0) {
		return false;
	}
	constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
	constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES;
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
			const CachedDecalMaterial cached = _resolve_material(mat_rid, p_material_bridge);
			if (!cached.valid) {
				break;
			}
			if (cached.mat_id >= 0 && cached.has_any_write) {
				return true;
			}
			mat_rid = cached.next_pass;
		}
	}
	return false;
}

void DecalPass::_add_mesh(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, const Transform3D &p_transform,
		bool p_camera_mirrored, YutrelGpuScene &p_gpu_scene, SkinningPass *p_skinning_pass,
		bool p_teleported, YutrelMaterialBridge &p_material_bridge,
		const Basis *p_normal_basis, const real_t *p_determinant,
		const Color &p_instance_color, const Color &p_instance_custom) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (!meshes->mesh_get_surfaces(p_mesh_rid, surfaces, surface_count)) {
		return;
	}
	const real_t determinant = p_determinant ? *p_determinant : p_transform.basis.determinant();
	if (!Math::is_finite(determinant) || determinant == 0) {
		return;
	}

	const bool mirrored = (determinant < 0) != p_camera_mirrored;
	bool gpu_instance_ready = false;
	YutrelInstanceData gpu_instance;
	const YutrelGeometryPool::MeshEntry *pool_mesh = nullptr;
	const SkinningPass::InstanceState *skin_state = nullptr;
	bool pool_resolved = false;

	for (uint32_t surface_index = 0; surface_index < surface_count; ++surface_index) {
		void *surface = surfaces[surface_index];
		const uint64_t format = meshes->mesh_surface_get_format(surface);
		constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
		constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES;
		const uint32_t vertices_drawn = meshes->mesh_surface_get_vertices_drawn_count(surface);
		if ((format & required) != required || (format & unsupported) ||
				meshes->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES ||
				vertices_drawn == 0) {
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

			const CachedDecalMaterial cached = _resolve_material(mat_rid, p_material_bridge);
			if (!cached.valid) {
				break;
			}
			const RID next_rid = cached.next_pass;
			if (cached.mat_id < 0 || !cached.has_any_write) {
				mat_rid = next_rid;
				continue;
			}

			if (!pool_resolved) {
				YutrelGeometryPool &pool = p_gpu_scene.get_geometry_pool();
				pool_mesh = pool.ensure_mesh(p_mesh_rid);
				if (pool_mesh && p_skinning_pass) {
					skin_state = p_skinning_pass->ensure_instance(p_instance, p_teleported, pool);
				}
				pool_resolved = true;
			}
			if (!pool_mesh || surface_index >= pool_mesh->surfaces.size() || !pool_mesh->surfaces[surface_index].valid) {
				break;
			}
			const YutrelGeometryPool::SurfaceRange &sr = pool_mesh->surfaces[surface_index];

			if (!gpu_instance_ready) {
				gpu_instance.set_transform(p_transform, p_normal_basis ? *p_normal_basis : p_transform.basis.inverse().transposed());
				gpu_instance.set_instance_data(p_instance_color, p_instance_custom);
				memcpy(gpu_instance.prev_model, gpu_instance.model, sizeof(gpu_instance.model));
				gpu_instance_ready = true;
			}

			int32_t curr_voff = int32_t(sr.first_vertex);
			if (skin_state != nullptr && surface_index < skin_state->surfaces.size() && skin_state->surfaces[surface_index].valid) {
				curr_voff = int32_t(skin_state->get_curr_vertex_offset(surface_index));
			}

			const uint32_t instance_id = instances.size();
			instances.resize_uninitialized(instance_id + 1);
			YutrelInstanceData &surface_instance = instances[instance_id];
			surface_instance = gpu_instance;
			surface_instance.material_id = uint32_t(cached.mat_id);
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

			indirect_cmds.push_back({ sr.index_count, 1u, sr.first_index, curr_voff, instance_id });

			DrawItem item;
			item.material_rid = mat_rid;
			item.custom_shader = cached.custom_shader;
			item.revision = cached.revision;
			item.priority = cached.priority;
			item.instance_id = instance_id;
			item.primitive_count = sr.index_count / 3;
			item.first_index = sr.first_index;
			item.vertex_offset = curr_voff;
			item.pose_revision = skin_state ? skin_state->pose_revision : 0;
			item.mirrored = mirrored;
			draws.push_back(item);

			mat_rid = next_rid;
		}
	}
}

YutrelCustomProgram *DecalPass::_get_program(RID p_shader_rid, RID p_material_rid) {
	return custom_programs.get_or_compile(p_shader_rid, custom_materials[p_material_rid].custom_shader_version, CustomPass::DECAL);
}

bool DecalPass::_ensure_geometry_uploaded() {
	if (geometry_uploaded) {
		return true;
	}
	if (!instance_buffer.upload(instances, "Yutrel Decal Instance SSBO") ||
			!indirect_cmd_buffer.upload(indirect_cmds, "Yutrel Decal Indirect Cmds", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT) ||
			!material_buffer.upload(materials, "Yutrel Decal Raster Material SSBO")) {
		return false;
	}
	for (KeyValue<RID, ShaderParamPool> &kv : shader_param_pools) {
		if (!kv.value.bytes.is_empty() && !kv.value.buffer.upload(kv.value.bytes, "Yutrel Decal Material Params SSBO")) {
			return false;
		}
	}
	geometry_uploaded = true;
	return true;
}

bool DecalPass::render(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const YutrelGpuScene &p_gpu_scene, YutrelMaterialBridge &p_bridge,
		RenderingServerTypes::RenderInfo *p_render_info) {
	if (draws.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(p_targets.decal_framebuffer.is_null(), false);
	ERR_FAIL_COND_V(!_ensure_geometry_uploaded(), false);

	RD *rd = RD::get_singleton();
	using Uniform = RD::Uniform;
	LocalVector<Uniform> frame_uniforms = {
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_frame_buffer),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, material_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, p_bridge.get_material_sampler()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, p_bridge.get_linear_clamp_sampler()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, p_bridge.get_point_clamp_sampler()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_gpu_scene.get_position_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_gpu_scene.get_attribute_buffer()),
	};

	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(p_targets.decal_framebuffer);
	for (DrawItem &item : draws) {
		const YutrelCustomMaterialData &mat = custom_materials[item.material_rid];
		YutrelCustomProgram *program = _get_program(item.custom_shader, item.material_rid);
		if (!program) {
			continue;
		}
		item.render_state = mat.render_config.decal;
		const ShaderParamPool *pool = shader_param_pools.getptr(item.custom_shader);
		const RID param_buf = pool ? pool->buffer.get_buffer() : RID();
		item.shader = program->shader;
		item.pipeline = program->get_decal_pipeline(RD::INVALID_FORMAT_ID, fb_format, item.render_state);
		item.frame_set = program->uniform_set(0, frame_uniforms);
		item.material_set = program->material_set(param_buf, p_bridge);
	}
	draws.sort_custom<DecalOrder>();

	const YutrelScopedLabel label("Yutrel Deferred Decals", Color(0.85, 0.55, 0.25));
	const RD::DrawListID list = rd->draw_list_begin(p_targets.decal_framebuffer, RD::DRAW_DEFAULT_ALL, {}, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	rd->draw_list_bind_index_array(list, p_gpu_scene.get_index_array());

	RID bound_pipeline;
	RID bound_frame;
	RID bound_material;
	YutrelDecalDynamicStateTracker dynamic_state;
	struct {
		uint32_t draw_id;
	} pc = {};

	for (const DrawItem &item : draws) {
		if (item.pipeline.is_null()) {
			continue;
		}
		if (item.pipeline != bound_pipeline) {
			rd->draw_list_bind_render_pipeline(list, item.pipeline);
			bound_pipeline = item.pipeline;
			bound_frame = RID();
			bound_material = RID();
		}
		YutrelCustomProgram::apply_decal_dynamic_state(list, item.render_state, item.mirrored, dynamic_state);
		if (item.frame_set.is_valid() && item.frame_set != bound_frame) {
			rd->draw_list_bind_uniform_set(list, item.frame_set, 0);
			bound_frame = item.frame_set;
		}
		if (item.material_set.is_valid() && item.material_set != bound_material) {
			rd->draw_list_bind_uniform_set(list, item.material_set, 1);
			bound_material = item.material_set;
		}
		pc.draw_id = item.instance_id;
		rd->draw_list_set_push_constant(list, &pc, sizeof(pc));
		rd->draw_list_draw_indirect(list, true, indirect_cmd_buffer.get_buffer(), item.instance_id * sizeof(YutrelDrawIndexedIndirectCommand), 1, sizeof(YutrelDrawIndexedIndirectCommand));
		if (p_render_info) {
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME]++;
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += item.primitive_count;
		}
	}
	rd->draw_list_end();
	return true;
}

#ifdef TOOLS_ENABLED
static uint64_t decal_hash_bytes_u64(uint64_t p_hash, const void *p_data, size_t p_size) {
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

uint64_t DecalPass::get_render_hash(uint64_t p_hash) const {
	if (!instances.is_empty()) {
		p_hash = decal_hash_bytes_u64(p_hash, instances.ptr(), instances.size() * sizeof(YutrelInstanceData));
	}
	if (!materials.is_empty()) {
		p_hash = decal_hash_bytes_u64(p_hash, materials.ptr(), materials.size() * sizeof(YutrelRasterMaterialData));
	}
	for (const KeyValue<RID, ShaderParamPool> &kv : shader_param_pools) {
		if (!kv.value.bytes.is_empty()) {
			p_hash = hash_djb2_one_64(kv.key.get_id(), p_hash);
			p_hash = decal_hash_bytes_u64(p_hash, kv.value.bytes.ptr(), kv.value.bytes.size());
		}
	}
	for (const DrawItem &item : draws) {
		p_hash = hash_djb2_one_64((uint64_t(item.first_index) << 32) | uint32_t(item.vertex_offset), p_hash);
		p_hash = hash_djb2_one_64(item.pose_revision, p_hash);
		p_hash = hash_djb2_one_64(item.material_rid.get_id(), p_hash);
		p_hash = hash_djb2_one_64(item.revision, p_hash);
		p_hash = hash_djb2_one_64(uint64_t(item.priority), p_hash);
	}
	return p_hash;
}
#endif

} // namespace RendererSceneRenderImplementation
