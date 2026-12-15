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

#include "indirect_lighting_provider.h"
#include "local_light_pass.h"
#include "skinning_pass.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/particles_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_scene.h"
#include "servers/rendering/renderer_rd/yutrel/material_system.h"
#include "servers/rendering/renderer_rd/yutrel/ray_tracing_scene.h"

namespace yutrel {

namespace {

constexpr uint32_t FORWARD_INDIRECT_FLAG_LUMEN_DIFFUSE = 1u << 0;
constexpr uint32_t FORWARD_INDIRECT_FLAG_LUMEN_SPECULAR = 1u << 1;
constexpr uint32_t FORWARD_INDIRECT_FLAG_LUMEN_SRAO = 1u << 2;
constexpr uint32_t FORWARD_INDIRECT_FLAG_RT_REFLECTION = 1u << 3;
constexpr uint32_t FORWARD_INDIRECT_FLAG_RTAO = 1u << 4;

struct ForwardIndirectParamsGPU {
	uint32_t flags = 0;
	float indirect_intensity = 1.0f;
	float reflection_max_roughness = 0.4f;
	float reflection_fade_length = 0.1f;
	float rt_reflection_fade_start = 0.0f;
	float rt_reflection_max_roughness = 0.0f;
	uint32_t forward_rt_reflection_rate = 0;
	float _pad1 = 0.0f;
};
static_assert(sizeof(ForwardIndirectParamsGPU) == 32);
static_assert(offsetof(ForwardIndirectParamsGPU, forward_rt_reflection_rate) == 24);

} // namespace

ForwardPass::~ForwardPass() {
	RD *rd = RD::get_singleton();
	for (RID rid : { indirect_params_buffer, inactive_indirect_params_buffer, fallback_uint_texture }) {
		if (rid.is_valid()) {
			rd->free_rid(rid);
		}
	}
}

void ForwardPass::set_forward_rt_reflection_rate(ForwardRTReflectionRate p_rate, int p_render_width) {
	// The shader only sees resolved rates: full = 0, half = 1, quarter = 2.
	if (p_rate == ForwardRTReflectionRate::AUTO) {
		forward_rt_reflection_rate = p_render_width <= 1920 ? 0 : (p_render_width < 3200 ? 1 : 2);
	} else {
		forward_rt_reflection_rate = uint32_t(p_rate) - uint32_t(ForwardRTReflectionRate::FULL);
	}
}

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
	needs_full_depth_fog = false;
	instances.clear();
	prev_vertex_deltas.clear();
	indirect_cmds.clear();
	pending_particle_jobs.clear();
	pending_particle_instance_slots = 0;
	materials.clear();
	resolved_materials.clear();
	last_resolved_rid = RID();
	has_last_resolved = false;
	custom_materials.clear();
	geometry_uploaded = false;
	lights_uploaded = false;
}

void ForwardPass::add(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, GPUScene &p_gpu_scene, SkinningPass *p_skinning_pass,
		MaterialSystem &p_material_system, const Vector3 &p_camera_position, const Vector3 &p_camera_forward,
		const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant, bool p_teleported, const Vector3 &p_camera_up) {
	const auto &data = *p_instance.data;
	if (data.base_type == RSE::INSTANCE_MESH) {
		_add_mesh(p_instance, data.base, p_instance.transform, p_prev_transform, p_camera_mirrored, p_gpu_scene, p_skinning_pass, p_teleported,
				p_material_system, p_camera_position, p_camera_forward, p_normal_basis, p_determinant, Color(1, 1, 1, 1), Color(0, 0, 0, 0));
	} else if (data.base_type == RSE::INSTANCE_MULTIMESH) {
		RendererRD::MeshStorage::MultiMeshCPUView mm_view;
		if (!RendererRD::MeshStorage::get_singleton()->multimesh_get_cpu_view(data.base, mm_view) || mm_view.count == 0) {
			return;
		}
		if (!_mesh_has_forward_material(p_instance, mm_view.mesh, p_material_system)) {
			return;
		}
		const bool has_motion = (&p_prev_transform != &p_instance.transform) && (p_prev_transform != p_instance.transform);
		for (uint32_t i = 0; i < mm_view.count; ++i) {
			const Transform3D local = mm_view.get_transform(i);
			const Transform3D world = p_instance.transform * local;
			const Transform3D prev_world = has_motion ? (p_prev_transform * local) : world;
			_add_mesh(p_instance, mm_view.mesh, world, prev_world, p_camera_mirrored, p_gpu_scene, nullptr, false,
					p_material_system, p_camera_position, p_camera_forward, nullptr, nullptr, mm_view.get_color(i), mm_view.get_custom_data(i));
		}
	} else if (data.base_type == RSE::INSTANCE_PARTICLES) {
		_add_particles(p_instance, p_camera_mirrored, p_gpu_scene, p_material_system,
				p_camera_position, p_camera_forward, p_camera_up, p_prev_transform, p_determinant);
	}
}

ForwardPass::CachedForwardMaterial ForwardPass::_resolve_material(RID p_mat_rid, MaterialSystem &p_material_system) {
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
	MaterialSystem::Material material;
	if (p_material_system.get_material(p_mat_rid, material, true, false)) {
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

			// A forward pass can replace opaque depth after HZB construction or
			// sample inline fog behind that depth. Preserve the full medium in either case.
			const DepthCompare test = material.render_config.forward.depth_test;
			if (cached.forward_enabled && (test == DepthCompare::ALWAYS || test == DepthCompare::GREATER || test == DepthCompare::GREATER_EQUAL)) {
				needs_full_depth_fog = true;
			}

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
					const uint32_t packed = p_material_system.resolve_custom_texture(tex);
					memcpy(dst + tex.param_offset, &packed, sizeof(uint32_t));
				}
			}

			RasterMaterialData raster_mat;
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

bool ForwardPass::_mesh_has_forward_material(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, MaterialSystem &p_material_system) {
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
		RID mat_rid = MaterialSystem::get_surface_material_from_surface(p_instance, surface, int(surface_index));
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
			const CachedForwardMaterial cached = _resolve_material(mat_rid, p_material_system);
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
		const Transform3D &p_prev_transform, bool p_camera_mirrored, GPUScene &p_gpu_scene, SkinningPass *p_skinning_pass,
		bool p_teleported, MaterialSystem &p_material_system,
		const Vector3 &p_camera_position, const Vector3 &p_camera_forward,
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
	InstanceData gpu_instance;
	const GeometryPool::MeshEntry *pool_mesh = nullptr;
	const SkinningPass::InstanceState *skin_state = nullptr;
	bool pool_resolved = false;

	for (uint32_t surface_index = 0; surface_index < surface_count; surface_index++) {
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

		RID mat_rid = MaterialSystem::get_surface_material_from_surface(p_instance, surface, int(surface_index));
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

			const CachedForwardMaterial cached = _resolve_material(mat_rid, p_material_system);
			if (!cached.valid) {
				break;
			}
			const RID next_rid = cached.next_pass;
			if (cached.mat_id < 0) {
				mat_rid = next_rid;
				continue;
			}

			if (!pool_resolved) {
				GeometryPool &pool = p_gpu_scene.get_geometry_pool();
				pool_mesh = pool.ensure_mesh(p_mesh_rid);
				if (pool_mesh && p_skinning_pass) {
					skin_state = p_skinning_pass->ensure_instance(p_instance, p_teleported, pool);
				}
				pool_resolved = true;
			}
			if (!pool_mesh || surface_index >= pool_mesh->surfaces.size() || !pool_mesh->surfaces[surface_index].valid) {
				break;
			}
			const GeometryPool::SurfaceRange &sr = pool_mesh->surfaces[surface_index];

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
				surface_aabb = sr.local_aabb;
				if (skin_state != nullptr && p_instance.data->aabb.has_surface()) {
					surface_aabb.merge_with(p_instance.data->aabb);
				}
				has_surface_aabb = true;
			}

			int32_t curr_voff = int32_t(sr.first_vertex);
			int32_t prev_voff = curr_voff;
			if (skin_state != nullptr && surface_index < skin_state->surfaces.size() && skin_state->surfaces[surface_index].valid) {
				curr_voff = int32_t(skin_state->get_curr_vertex_offset(surface_index));
				prev_voff = int32_t(skin_state->get_prev_vertex_offset(surface_index));
			}

			const uint32_t cmd_id = indirect_cmds.size();
			const uint32_t instance_id = instances.size();
			instances.resize_uninitialized(instance_id + 1);
			InstanceData &surface_instance = instances[instance_id];
			surface_instance = gpu_instance;
			surface_instance.material_id = uint32_t(cached.mat_id);
			if (!(format & RSE::ARRAY_FORMAT_NORMAL)) {
				surface_instance.flags |= InstanceData::NO_NORMAL;
			} else if (format & RSE::ARRAY_FORMAT_TANGENT) {
				surface_instance.flags |= InstanceData::HAS_TANGENT;
			}
			if (format & RSE::ARRAY_FORMAT_COLOR) {
				surface_instance.flags |= InstanceData::HAS_COLOR;
			}
			if (format & RSE::ARRAY_FORMAT_TEX_UV2) {
				surface_instance.flags |= InstanceData::HAS_UV2;
			}

			prev_vertex_deltas.push_back(prev_voff - curr_voff);
			indirect_cmds.push_back({ sr.index_count, 1u, sr.first_index, curr_voff, instance_id });

			DrawItem item;
			item.material_rid = mat_rid;
			item.custom_shader = cached.custom_shader;
			item.revision = cached.revision;
			item.priority = cached.priority;
			item.instance_id = cmd_id;
			item.primitive_count = sr.index_count / 3;
			item.first_index = sr.first_index;
			item.vertex_offset = curr_voff;
			item.pose_revision = skin_state ? skin_state->pose_revision : 0;
			const Vector3 world_center = p_transform.xform(surface_aabb.get_center());
			item.distance = (p_camera_position - world_center).dot(p_camera_forward);
			item.mirrored = mirrored;

			if (cached.prepass_enabled) {
				prepass_draws.push_back(item);
			}
			if (cached.forward_enabled) {
				if (cached.forward_queue == ForwardQueue::TRANSPARENT) {
					transparent_draws.push_back(item);
					transparent_needs_scene_color |= cached.uses_scene_color;
				} else if (cached.forward_queue == ForwardQueue::PRE_TRANSPARENT) {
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

void ForwardPass::_add_particles(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, GPUScene &p_gpu_scene,
		MaterialSystem &p_material_system, const Vector3 &p_camera_position, const Vector3 &p_camera_forward,
		const Vector3 &p_camera_up, const Transform3D &p_prev_transform, const real_t *p_determinant) {
	const ParticlePass::ParticleInfo *info = particle_pass ? particle_pass->get_view_particles(p_instance) : nullptr;
	if (!info) {
		return;
	}
	const ParticlePass::ParticleInfo &p_info = *info;
	auto *ps = RendererRD::ParticlesStorage::get_singleton();
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	if (!ps || !meshes) {
		return;
	}

	const int draw_passes = ps->particles_get_draw_passes(p_instance.data->base);
	if (draw_passes <= 0) {
		return;
	}

	const real_t emitter_det = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
	const bool emitter_mirrored = p_info.use_local_coords && Math::is_finite(emitter_det) && (emitter_det < 0);
	const bool mirrored = emitter_mirrored != p_camera_mirrored;

	const Vector3 local_center = p_instance.data->aabb.has_surface() ? p_instance.data->aabb.get_center() : Vector3();
	const Vector3 world_center = p_instance.transform.xform(local_center);
	const float emitter_distance = (p_camera_position - world_center).dot(p_camera_forward);

	for (int pass_idx = 0; pass_idx < draw_passes; ++pass_idx) {
		const RID mesh_rid = ps->particles_get_draw_pass_mesh(p_instance.data->base, pass_idx);
		if (mesh_rid.is_null()) {
			continue;
		}
		void *const *surfaces = nullptr;
		uint32_t surface_count = 0;
		meshes->mesh_get_surfaces(mesh_rid, surfaces, surface_count);
		if (surface_count == 0) {
			continue;
		}
		const GeometryPool::MeshEntry *pool_mesh = nullptr;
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

			for (RID mat_rid : MaterialSystem::get_surface_passes(p_instance, surface, int(surface_index))) {
				const CachedForwardMaterial cached = _resolve_material(mat_rid, p_material_system);
				if (cached.mat_id < 0 || (!cached.prepass_enabled && !cached.forward_enabled)) {
					continue;
				}

				if (!pool_resolved) {
					pool_mesh = p_gpu_scene.get_geometry_pool().ensure_mesh(mesh_rid);
					pool_resolved = true;
				}
				if (!pool_mesh || surface_index >= pool_mesh->surfaces.size() || !pool_mesh->surfaces[surface_index].valid) {
					break;
				}
				const GeometryPool::SurfaceRange &sr = pool_mesh->surfaces[surface_index];

				if (p_info.trail_divisor > 1) {
					const uint64_t end = uint64_t(instances.size()) + pending_particle_instance_slots + p_info.count;
					const uint64_t limit = MIN(RD::get_singleton()->limit_get(RD::LIMIT_MAX_STORAGE_BUFFER_SIZE), uint64_t(1) << 28);
					if (end * sizeof(InstanceData) > limit) {
						WARN_PRINT_ONCE("Yutrel: skipping particle trail pass exceeding the forward instance buffer limit.");
						continue;
					}
				}
				uint32_t base_flags = 0u;
				if (!(format & RSE::ARRAY_FORMAT_NORMAL)) {
					base_flags |= InstanceData::NO_NORMAL;
				} else if (format & RSE::ARRAY_FORMAT_TANGENT) {
					base_flags |= InstanceData::HAS_TANGENT;
				}
				if (format & RSE::ARRAY_FORMAT_COLOR) {
					base_flags |= InstanceData::HAS_COLOR;
				}
				if (format & RSE::ARRAY_FORMAT_TEX_UV2) {
					base_flags |= InstanceData::HAS_UV2;
				}

				ParticlePass::DispatchItem dispatch = particle_pass->make_dispatch(p_instance, p_prev_transform, p_info, mesh_rid, surface_index, p_gpu_scene.get_geometry_pool());
				ParticlePass::ExpandJob &job = dispatch.job;
				if (job.job_flags & ParticlePass::JOB_DISABLED) {
					continue;
				}
				job.dst_base = pending_particle_instance_slots;
				job.material_id = uint32_t(cached.mat_id);
				job.base_flags |= base_flags;
				job.indirect_cmd_index = indirect_cmds.size();
				pending_particle_instance_slots += p_info.count;

				// Distinct base vertices require one command per trail. Keep these in
				// storage order, including empty commands for particles that have died.
				const bool skinned = job.vertex_count != 0;
				const bool preserve_order = cached.forward_enabled && cached.forward_queue == ForwardQueue::TRANSPARENT &&
						p_info.draw_order != RSE::PARTICLES_DRAW_ORDER_INDEX;
				const bool compact = !skinned && !preserve_order;
				if (skinned) {
					job.job_flags |= ParticlePass::JOB_PER_PARTICLE_INDIRECT;
				} else if (compact) {
					job.job_flags |= ParticlePass::JOB_COMPACT_INDIRECT;
				}
				pending_particle_jobs.push_back(dispatch);
				const uint32_t command_count = skinned ? p_info.count : 1u;
				for (uint32_t i = 0; i < command_count; ++i) {
					const int32_t offset = int32_t(skinned ? job.curr_vertex + i * job.vertex_count : sr.first_vertex);
					prev_vertex_deltas.push_back(int32_t(job.prev_vertex) - int32_t(job.curr_vertex));
					indirect_cmds.push_back({ sr.index_count, (skinned || compact) ? 0u : p_info.count, sr.first_index, offset, job.dst_base + i });

					DrawItem item;
					item.material_rid = mat_rid;
					item.custom_shader = cached.custom_shader;
					item.revision = cached.revision;
					item.priority = cached.priority;
					item.instance_id = job.indirect_cmd_index + i;
					item.primitive_count = (sr.index_count / 3u) * (skinned ? 1u : p_info.count);
					item.first_index = sr.first_index;
					item.vertex_offset = offset;
					item.pose_revision = p_info.frame_counter;
					item.distance = emitter_distance;
					item.mirrored = mirrored;

					if (cached.prepass_enabled) {
						prepass_draws.push_back(item);
					}
					if (cached.forward_enabled) {
						if (cached.forward_queue == ForwardQueue::TRANSPARENT) {
							transparent_draws.push_back(item);
							transparent_needs_scene_color |= cached.uses_scene_color;
						} else if (cached.forward_queue == ForwardQueue::PRE_TRANSPARENT) {
							pre_transparent_draws.push_back(item);
							pre_transparent_needs_scene_color |= cached.uses_scene_color;
						} else {
							opaque_draws.push_back(item);
							opaque_needs_scene_color |= cached.uses_scene_color;
						}
						any_needs_rt_scene |= cached.uses_rt_scene;
					}
				}
			}
		}
	}
}

CustomShaderProgram *ForwardPass::_get_program(RID p_shader_rid, RID p_material_rid, CustomPass p_pass) {
	return custom_programs.get_or_compile(p_shader_rid, custom_materials[p_material_rid].custom_shader_version, p_pass);
}

bool ForwardPass::_ensure_geometry_uploaded() {
	if (geometry_uploaded) {
		return true;
	}
	const uint32_t cpu_inst_count = instances.size();
	const uint32_t total_inst_count = cpu_inst_count + pending_particle_instance_slots;
	if (total_inst_count > 0) {
		ERR_FAIL_COND_V(!instance_buffer.ensure_capacity(uint64_t(total_inst_count) * sizeof(InstanceData), "Yutrel Forward Instance SSBO"), false);
		if (cpu_inst_count > 0) {
			const ScopedGpuLabel upload_label("Yutrel Forward Instance SSBO", Color(0.4, 0.7, 0.6));
			ERR_FAIL_COND_V(RD::get_singleton()->buffer_update(instance_buffer.get_buffer(), 0, cpu_inst_count * sizeof(InstanceData), instances.ptr()) != OK, false);
		}
	}
	for (ParticlePass::DispatchItem &pitem : pending_particle_jobs) {
		pitem.job.dst_base += cpu_inst_count;
		const uint32_t commands = (pitem.job.job_flags & ParticlePass::JOB_PER_PARTICLE_INDIRECT) ? pitem.job.particle_count : 1u;
		for (uint32_t i = 0; i < commands; ++i) {
			indirect_cmds[pitem.job.indirect_cmd_index + i].first_instance = pitem.job.dst_base + i;
		}
	}
	if (!prev_vertex_delta_buffer.upload(prev_vertex_deltas, "Yutrel Forward Prev Vertex Deltas SSBO") ||
			!indirect_cmd_buffer.upload(indirect_cmds, "Yutrel Forward Indirect Cmds", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT) ||
			!material_buffer.upload(materials, "Yutrel Forward Raster Material SSBO")) {
		return false;
	}
	for (KeyValue<RID, ShaderParamPool> &kv : shader_param_pools) {
		if (!kv.value.bytes.is_empty() && !kv.value.buffer.upload(kv.value.bytes, "Yutrel Forward Material Params SSBO")) {
			return false;
		}
	}
	if (!pending_particle_jobs.is_empty() && particle_pass) {
		ERR_FAIL_COND_V(!particle_pass->expand(instance_buffer.get_buffer(), RID(), indirect_cmd_buffer.get_buffer(), pending_particle_jobs), false);
	}
	geometry_uploaded = true;
	return true;
}

bool ForwardPass::_ensure_lights_uploaded(const LocalVector<DirectionalLightItem> &p_lights) {
	if (lights_uploaded) {
		return true;
	}
	LocalVector<ForwardDirectionalLight> gpu;
	gpu.reserve(MAX(1u, p_lights.size()));
	for (const DirectionalLightItem &light : p_lights) {
		ForwardDirectionalLight entry;
		memcpy(entry.direction, light.params.direction, sizeof(entry.direction));
		entry.shadow_opacity = light.shadow_opacity;
		memcpy(entry.radiance, light.params.radiance, sizeof(entry.radiance));
		entry.shadow_index = light.params.has_shadow ? 0u : UINT32_MAX;
		gpu.push_back(entry);
	}
	if (gpu.is_empty()) {
		gpu.push_back(ForwardDirectionalLight{});
	}
	lights_uploaded = light_buffer.upload(gpu, "Yutrel Forward Directional Lights");
	return lights_uploaded;
}

bool ForwardPass::_ensure_indirect_resources() {
	if (indirect_params_buffer.is_valid() && inactive_indirect_params_buffer.is_valid() && fallback_uint_texture.is_valid()) {
		return true;
	}
	const ScopedGpuLabel init_label("Yutrel Forward Fallback Init");
	RD *rd = RD::get_singleton();
	if (indirect_params_buffer.is_null()) {
		Vector<uint8_t> zero;
		zero.resize(sizeof(ForwardIndirectParamsGPU));
		zero.fill(0);
		indirect_params_buffer = rd->uniform_buffer_create(sizeof(ForwardIndirectParamsGPU), zero);
		ERR_FAIL_COND_V(indirect_params_buffer.is_null(), false);
		rd->set_resource_name(indirect_params_buffer, "Yutrel Forward Indirect Params UBO");
	}
	if (inactive_indirect_params_buffer.is_null()) {
		Vector<uint8_t> zero;
		zero.resize(sizeof(ForwardIndirectParamsGPU));
		zero.fill(0);
		inactive_indirect_params_buffer = rd->uniform_buffer_create(sizeof(ForwardIndirectParamsGPU), zero);
		ERR_FAIL_COND_V(inactive_indirect_params_buffer.is_null(), false);
		rd->set_resource_name(inactive_indirect_params_buffer, "Yutrel Forward Inactive Indirect Params UBO");
	}
	if (fallback_uint_texture.is_null()) {
		RD::TextureFormat fmt;
		fmt.texture_type = RD::TEXTURE_TYPE_2D;
		fmt.format = RD::DATA_FORMAT_R32_UINT;
		fmt.width = 1;
		fmt.height = 1;
		fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT;
		// Packed unit normal (0, 1, 0) with ao = 1.0 in RGB111110 format.
		const uint32_t default_packed = (1024u << 21) | (2047u << 10) | 512u;
		Vector<uint8_t> data;
		data.resize(sizeof(uint32_t));
		memcpy(data.ptrw(), &default_packed, sizeof(uint32_t));
		fallback_uint_texture = rd->texture_create(fmt, {}, { data });
		ERR_FAIL_COND_V(fallback_uint_texture.is_null(), false);
		rd->set_resource_name(fallback_uint_texture, "Yutrel Forward Fallback Bent Normal");
	}
	return true;
}

void ForwardPass::_resolve_draws(LocalVector<DrawItem> &r_draws, RD::FramebufferFormatID p_fb_format, CustomPass p_pass, CustomPass p_rt_pass,
		const LocalVector<RD::Uniform> &p_frame_uniforms, MaterialSystem &p_bridge, RayTracingScene *p_rt_scene,
		const LocalLightPass *p_local_lights, bool p_is_prepass, uint32_t p_color_attachments, bool p_transparent_reactive) {
	struct CachedShaderState {
		RID frame_set;
		RID material_set;
		RID rt_set;
		RID local_light_set;
	};
	HashMap<RID, CachedShaderState> shader_states;
	const bool rt_available = p_rt_scene && p_rt_scene->has_tlas();
	LocalVector<RD::Uniform> clustered_uniforms;
	bool clustered_uniforms_ready = false;

	for (DrawItem &item : r_draws) {
		const ShaderRenderConfig &cfg = custom_materials[item.material_rid].render_config;
		const bool use_rt = rt_available && cfg.uses_rt_scene && !p_is_prepass;
		CustomShaderProgram *program = _get_program(item.custom_shader, item.material_rid, use_rt ? p_rt_pass : p_pass);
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
			if (p_local_lights && !p_is_prepass && program->reflection.active_bindings.has(3)) {
				if (!clustered_uniforms_ready) {
					clustered_uniforms = p_local_lights->get_clustered_uniforms();
					clustered_uniforms_ready = true;
				}
				state.local_light_set = program->uniform_set(3, clustered_uniforms);
			}
			cached_shader = &shader_states.insert(program->shader, state)->value;
		}
		item.frame_set = cached_shader->frame_set;
		item.material_set = cached_shader->material_set;
		item.rt_set = cached_shader->rt_set;
		item.local_light_set = cached_shader->local_light_set;
		if ((program->reflection.active_bindings.has(0) && item.frame_set.is_null()) ||
				(program->reflection.active_bindings.has(1) && item.material_set.is_null()) ||
				(program->reflection.active_bindings.has(2) && item.rt_set.is_null()) ||
				(program->reflection.active_bindings.has(3) && item.local_light_set.is_null())) {
			item.pipeline = RID();
			continue;
		}

		const PassRenderState &state = p_is_prepass ? cfg.prepass : cfg.forward;
		item.render_state = state;
		item.pipeline = program->get_state_pipeline(RD::INVALID_FORMAT_ID, p_fb_format, state, p_color_attachments, p_transparent_reactive);
	}
}

template <typename PushConstT>
void ForwardPass::_submit_draws(RD *p_rd, RD::DrawListID p_list, const LocalVector<DrawItem> &p_draws, RID p_index_array, RID p_indirect_buffer, PushConstT &r_pc, RenderingServerTypes::RenderInfo *p_render_info) {
	if (p_index_array.is_null() || p_indirect_buffer.is_null()) {
		return;
	}
	p_rd->draw_list_bind_index_array(p_list, p_index_array);
	RID bound_pipeline;
	RID bound_frame;
	RID bound_material;
	RID bound_rt;
	RID bound_local_lights;
	ForwardStateTracker dynamic_state;
	for (const DrawItem &item : p_draws) {
		if (item.pipeline.is_null()) {
			continue;
		}
		if (item.pipeline != bound_pipeline) {
			p_rd->draw_list_bind_render_pipeline(p_list, item.pipeline);
			bound_pipeline = item.pipeline;
			bound_frame = RID();
			bound_material = RID();
			bound_rt = RID();
			bound_local_lights = RID();
		}
		CustomShaderProgram::apply_forward_dynamic_state(p_list, item.render_state, item.mirrored, dynamic_state);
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
		if (item.local_light_set.is_valid() && item.local_light_set != bound_local_lights) {
			p_rd->draw_list_bind_uniform_set(p_list, item.local_light_set, 3);
			bound_local_lights = item.local_light_set;
		}
		r_pc.draw_id = item.instance_id;
		p_rd->draw_list_set_push_constant(p_list, &r_pc, sizeof(r_pc));
		p_rd->draw_list_draw_indirect(p_list, true, p_indirect_buffer, item.instance_id * sizeof(DrawIndexedIndirectCommand), 1, sizeof(DrawIndexedIndirectCommand));
		if (p_render_info) {
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME]++;
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += item.primitive_count;
		}
	}
}

bool ForwardPass::render_prepass(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, MaterialSystem &p_bridge,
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
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 18, p_gpu_scene.get_position_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 19, p_gpu_scene.get_attribute_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 20, prev_vertex_delta_buffer.get_buffer()),
	};

	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(p_targets.base_framebuffer);
	_resolve_draws(prepass_draws, fb_format, CustomPass::FORWARD_PREPASS, CustomPass::FORWARD_PREPASS, frame_uniforms, p_bridge, nullptr, nullptr, true, 6, false);
	prepass_draws.sort_custom<PrepassOrder>();

	RENDER_TIMESTAMP("Yutrel Forward Prepass");
	const ScopedGpuLabel label("Yutrel Forward Prepass", Color(0.25, 0.75, 0.85));
	const RD::DrawListID list = rd->draw_list_begin(p_targets.base_framebuffer, RD::DRAW_DEFAULT_ALL, {}, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	struct {
		uint32_t draw_id;
	} pc = {};
	_submit_draws(rd, list, prepass_draws, p_gpu_scene.get_index_array(), indirect_cmd_buffer.get_buffer(), pc, p_render_info);
	rd->draw_list_end();
	return true;
}

bool ForwardPass::_render_forward(ForwardQueue p_queue, const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene,
		const LocalVector<DirectionalLightItem> &p_lights, RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky,
		MaterialSystem &p_bridge, RayTracingScene *p_rt_scene, const LocalLightPass *p_local_lights,
		const ForwardIndirectOutputs *p_indirect, bool p_clear_reactive, const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	LocalVector<DrawItem> &draws = p_queue == ForwardQueue::TRANSPARENT
			? transparent_draws
			: (p_queue == ForwardQueue::PRE_TRANSPARENT ? pre_transparent_draws : opaque_draws);
	if (draws.is_empty()) {
		return true;
	}
	const bool is_transparent = p_queue != ForwardQueue::OPAQUE;
	ERR_FAIL_COND_V(!_ensure_geometry_uploaded() || !_ensure_lights_uploaded(p_lights) || !_ensure_indirect_resources(), false);
	RD *rd = RD::get_singleton();
	const RID sh_buf = p_has_ibl ? p_ibl.get_sh_buffer() : p_bridge.get_empty_sh_buffer();
	ERR_FAIL_COND_V(sh_buf.is_null(), false);
	using TextureStorage = RendererRD::TextureStorage;
	TextureStorage *tex_storage = TextureStorage::get_singleton();
	const RID cube = p_has_ibl ? p_ibl.get_prefilter_cubemap() : tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID default_black = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID default_transparent = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_TRANSPARENT);
	const RID shadow_mask = p_targets.primary_shadow_mask.is_valid() ? p_targets.primary_shadow_mask : p_bridge.get_white_texture();
	const RID depth_copy = p_targets.scene_depth_copy.is_valid() ? p_targets.scene_depth_copy : p_bridge.get_white_texture();
	const RID color_copy = p_targets.scene_color_copy.is_valid() ? p_targets.scene_color_copy : p_bridge.get_white_texture();
	const RID prepass_aux = p_targets.gbuffer_d.is_valid() ? p_targets.gbuffer_d : p_bridge.get_white_texture();
	const RID gbuffer_a = p_targets.gbuffer_a.is_valid() ? p_targets.gbuffer_a : p_bridge.get_white_texture();
	const RID gbuffer_b = p_targets.gbuffer_b.is_valid() ? p_targets.gbuffer_b : p_bridge.get_flat_normal_texture();
	const RID gbuffer_c = p_targets.gbuffer_c.is_valid() ? p_targets.gbuffer_c : p_bridge.get_white_texture();
	const RID linear_clamp = p_bridge.get_linear_clamp_sampler();

	RID indirect_ubo = inactive_indirect_params_buffer;
	RID indirect_diffuse = default_black;
	RID indirect_rough_spec = default_black;
	RID indirect_specular = default_transparent;
	RID indirect_bent_normal = fallback_uint_texture;
	RID indirect_ao = p_bridge.get_white_texture();
	if (!is_transparent && p_indirect) {
		ForwardIndirectParamsGPU indirect_params;
		indirect_params.forward_rt_reflection_rate = forward_rt_reflection_rate;
		if (p_indirect->use_lumen_diffuse && p_indirect->diffuse_indirect.is_valid() && p_indirect->rough_specular_indirect.is_valid()) {
			indirect_params.flags |= FORWARD_INDIRECT_FLAG_LUMEN_DIFFUSE;
			indirect_params.indirect_intensity = p_indirect->indirect_intensity;
			indirect_params.reflection_max_roughness = p_indirect->reflection_max_roughness;
			indirect_params.reflection_fade_length = p_indirect->reflection_fade_length;
			indirect_diffuse = p_indirect->diffuse_indirect;
			indirect_rough_spec = p_indirect->rough_specular_indirect;
		}
		if (p_indirect->use_lumen_specular && p_indirect->specular_indirect.is_valid()) {
			indirect_params.flags |= FORWARD_INDIRECT_FLAG_LUMEN_SPECULAR;
			indirect_specular = p_indirect->specular_indirect;
		} else if (p_indirect->use_rt_reflection && p_indirect->specular_indirect.is_valid()) {
			indirect_params.flags |= FORWARD_INDIRECT_FLAG_RT_REFLECTION;
			indirect_params.rt_reflection_fade_start = p_indirect->rt_reflection_fade_start;
			indirect_params.rt_reflection_max_roughness = p_indirect->rt_reflection_max_roughness;
			indirect_specular = p_indirect->specular_indirect;
		}
		if (p_indirect->use_lumen_srao && p_indirect->short_range_ao.is_valid()) {
			indirect_params.flags |= FORWARD_INDIRECT_FLAG_LUMEN_SRAO;
			indirect_bent_normal = p_indirect->short_range_ao;
		}
		if (p_indirect->use_rtao && p_indirect->ao_texture.is_valid()) {
			indirect_params.flags |= FORWARD_INDIRECT_FLAG_RTAO;
			indirect_ao = p_indirect->ao_texture;
		}
		const ScopedGpuLabel upload_label("Yutrel Forward Indirect Uniforms");
		ERR_FAIL_COND_V(rd->buffer_update(indirect_params_buffer, 0, sizeof(indirect_params), &indirect_params) != OK, false);
		indirect_ubo = indirect_params_buffer;
	} else if (inactive_buffer_rate != forward_rt_reflection_rate) {
		// Both transparent queues keep indirect lighting disabled but still support inline RT.
		ERR_FAIL_COND_V(rd->buffer_update(inactive_indirect_params_buffer, offsetof(ForwardIndirectParamsGPU, forward_rt_reflection_rate),
								sizeof(forward_rt_reflection_rate), &forward_rt_reflection_rate) != OK, false);
		inactive_buffer_rate = forward_rt_reflection_rate;
	}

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
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 18, p_gpu_scene.get_position_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 19, p_gpu_scene.get_attribute_buffer()),
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 20, prev_vertex_delta_buffer.get_buffer()),
		Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 21, indirect_ubo),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 22, indirect_diffuse),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 23, indirect_rough_spec),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 24, indirect_specular),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 25, indirect_bent_normal),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 26, indirect_ao),
		Uniform(RD::UNIFORM_TYPE_TEXTURE, 31, p_local_lights ? p_local_lights->get_area_light_atlas() : p_bridge.get_white_texture()),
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
			frame_uniforms, p_bridge, p_rt_scene, p_local_lights, false, is_transparent ? 2u : 1u, is_transparent);
	if (is_transparent) {
		draws.sort_custom<TransparentOrder>();
	} else {
		draws.sort_custom<OpaqueOrder>();
	}

	struct {
		uint32_t draw_id;
		uint32_t light_count;
		uint32_t has_ibl;
		SkyParams sky;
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

	const char *pass_name = p_queue == ForwardQueue::TRANSPARENT
			? "Yutrel Custom Forward Transparent"
			: (p_queue == ForwardQueue::PRE_TRANSPARENT ? "Yutrel Custom Forward Pre-Transparent" : "Yutrel Custom Forward");
	const Color label_color = p_queue == ForwardQueue::TRANSPARENT
			? Color(0.95, 0.7, 0.35)
			: (p_queue == ForwardQueue::PRE_TRANSPARENT ? Color(0.25, 0.75, 0.95) : Color(0.95, 0.55, 0.25));
	RENDER_TIMESTAMP(pass_name);
	const ScopedGpuLabel label(p_queue == ForwardQueue::TRANSPARENT
					? Span<char>("Yutrel Custom Forward Transparent")
					: (p_queue == ForwardQueue::PRE_TRANSPARENT ? Span<char>("Yutrel Custom Forward Pre-Transparent") : Span<char>("Yutrel Custom Forward")),
			label_color);
	const bool clear_reactive = is_transparent && p_clear_reactive;
	const BitField<RD::DrawFlags> flags = clear_reactive ? RD::DRAW_CLEAR_COLOR_1 : RD::DRAW_DEFAULT_ALL;
	const Vector<Color> clear_colors = clear_reactive ? Vector<Color>{ Color(), Color(0, 0, 0, 0) } : Vector<Color>();
	const RD::DrawListID list = rd->draw_list_begin(framebuffer, flags, clear_colors, 0.0f, 0, p_targets.region,
			is_transparent ? RDD::BreadcrumbMarker::TRANSPARENT_PASS : RDD::BreadcrumbMarker::OPAQUE_PASS);
	_submit_draws(rd, list, draws, p_gpu_scene.get_index_array(), indirect_cmd_buffer.get_buffer(), pc, p_render_info);
	rd->draw_list_end();
	return true;
}

bool ForwardPass::render_opaque(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky, MaterialSystem &p_bridge,
		RayTracingScene *p_rt_scene, const LocalLightPass *p_local_lights, const ForwardIndirectOutputs *p_indirect,
		const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	return _render_forward(ForwardQueue::OPAQUE, p_targets, p_frame_buffer, p_gpu_scene, p_lights, p_dfg_lut, p_ibl, p_has_ibl, p_sky, p_bridge, p_rt_scene, p_local_lights, p_indirect, false, p_fog, p_render_info);
}

bool ForwardPass::render_pre_transparent(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky, MaterialSystem &p_bridge,
		RayTracingScene *p_rt_scene, const LocalLightPass *p_local_lights, bool p_clear_reactive,
		const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	return _render_forward(ForwardQueue::PRE_TRANSPARENT, p_targets, p_frame_buffer, p_gpu_scene, p_lights, p_dfg_lut, p_ibl, p_has_ibl, p_sky, p_bridge, p_rt_scene, p_local_lights, nullptr, p_clear_reactive, p_fog, p_render_info);
}

bool ForwardPass::render_transparent(const SceneTextures &p_targets, RID p_frame_buffer, const GPUScene &p_gpu_scene, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const SkyParams &p_sky, MaterialSystem &p_bridge,
		RayTracingScene *p_rt_scene, const LocalLightPass *p_local_lights, bool p_clear_reactive,
		const FogPass *p_fog, RenderingServerTypes::RenderInfo *p_render_info) {
	return _render_forward(ForwardQueue::TRANSPARENT, p_targets, p_frame_buffer, p_gpu_scene, p_lights, p_dfg_lut, p_ibl, p_has_ibl, p_sky, p_bridge, p_rt_scene, p_local_lights, nullptr, p_clear_reactive, p_fog, p_render_info);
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
		p_hash = forward_hash_bytes_u64(p_hash, instances.ptr(), instances.size() * sizeof(InstanceData));
	}
	if (!materials.is_empty()) {
		p_hash = forward_hash_bytes_u64(p_hash, materials.ptr(), materials.size() * sizeof(RasterMaterialData));
	}
	for (const KeyValue<RID, ShaderParamPool> &kv : shader_param_pools) {
		if (!kv.value.bytes.is_empty()) {
			p_hash = hash_djb2_one_64(kv.key.get_id(), p_hash);
			p_hash = forward_hash_bytes_u64(p_hash, kv.value.bytes.ptr(), kv.value.bytes.size());
		}
	}
	auto hash_draws = [&](const LocalVector<DrawItem> &p_list) {
		for (const DrawItem &item : p_list) {
			p_hash = hash_djb2_one_64((uint64_t(item.first_index) << 32) | uint32_t(item.vertex_offset), p_hash);
			p_hash = hash_djb2_one_64(item.pose_revision, p_hash);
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

} // namespace yutrel
