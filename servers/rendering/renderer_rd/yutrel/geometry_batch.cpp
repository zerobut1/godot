/**************************************************************************/
/*  geometry_batch.cpp                                                    */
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

#include "geometry_batch.h"

#include "gpu_scene.h"
#include "passes/skinning_pass.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/particles_storage.h"

#include <algorithm>

namespace yutrel {

GeometryBatch::PipelineTemplate GeometryBatch::make_pass_template(Pass p_pass) {
	PipelineTemplate t;
	t.depth.enable_depth_test = true;
	t.depth.enable_depth_write = true;
	t.depth.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
	t.blend = RD::PipelineColorBlendState::create_disabled(p_pass != OFFSCREEN ? 0 : 3);
	return t;
}

bool GeometryBatch::prepare() {
	ERR_FAIL_COND_V(pass == OFFSCREEN, false); // Capture supplies its own pipeline state.
	ERR_FAIL_COND_V(!RD::get_singleton()->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), false);
	if (!pipeline_template_ready) {
		pipeline_template = make_pass_template(pass);
		pipeline_template_ready = true;
	}
	return true;
}

void GeometryBatch::clear() {
	custom_programs.evict_stale();
	for (KeyValue<RID, ShaderParamPool> &pool : shader_param_pools) {
		pool.value.bytes.clear();
		pool.value.count = 0;
	}
	draws.clear();
	instances.clear();
	shadow_indirect_cmds.clear();
	pending_particle_jobs.clear();
	particle_shadow_ranges.clear();
	materials.clear();
	material_indices.clear();
	last_material_rid = RID();
	has_last_material = false;
	last_mesh_rid = RID();
	last_mesh_surfaces = nullptr;
	last_mesh_surface_count = 0;
}

GeometryBatch::BatchMaterial GeometryBatch::resolve_material(RID p_material, MaterialSystem &p_bridge, bool p_include_transparent) {
	if (has_last_material && p_material == last_material_rid) {
		return last_material_entry;
	}
	if (const BatchMaterial *cached = material_indices.getptr(p_material)) {
		last_material_rid = p_material;
		last_material_entry = *cached;
		has_last_material = true;
		return *cached;
	}

	BatchMaterial entry;
	MaterialSystem::Material material;
	if (p_bridge.get_material(p_material, material, false, false)) {
		if (pass == SHADOW) {
			const bool fwd_custom_shadow = material.is_forward() && material.render_config.cast_shadow &&
					(material.render_config.has_custom_vertex || material.render_config.has_custom_prepass);
			if (!fwd_custom_shadow) {
				material_indices.insert(p_material, entry);
				last_material_rid = p_material;
				last_material_entry = entry;
				has_last_material = true;
				return entry;
			}
		} else {
			if ((pass == OFFSCREEN && material.is_forward()) || material.is_decal()) {
				material_indices.insert(p_material, entry);
				last_material_rid = p_material;
				last_material_entry = entry;
				has_last_material = true;
				return entry;
			}
			const ForwardBlendMode blend = material.render_config.forward.blend;
			const bool blended_forward = pass == HEIGHTFIELD && material.is_forward() &&
					((material.data.flags & MaterialData::TRANSPARENT) || (blend != ForwardBlendMode::OPAQUE && blend != ForwardBlendMode::NONE));
			if ((material.transparent || blended_forward) && !p_include_transparent) {
				// A later capture view may explicitly include this material.
				return entry;
			}
		}
		if (material.custom_shader_rid.is_null()) {
			material_indices.insert(p_material, entry);
			last_material_rid = p_material;
			last_material_entry = entry;
			has_last_material = true;
			return entry;
		}

		entry.rid = p_material;
		entry.custom_shader = material.custom_shader_rid;
		entry.shader_version = material.custom_shader_version;
		entry.revision = material.revision;
		material_system = &p_bridge;
		entry.id = materials.size();
		entry.forward = material.is_forward();
		entry.alpha_scissor = pass == SHADOW || (material.data.flags & MaterialData::ALPHA_SCISSOR) != 0;

		uint32_t param_index = 0;
		const uint32_t param_size = uint32_t(material.custom_ubo_bytes.size());
		if (param_size > 0) {
			ShaderParamPool &pool = shader_param_pools[entry.custom_shader];
			param_index = pool.count++;
			const uint32_t byte_offset = pool.bytes.size();
			pool.bytes.resize_uninitialized(byte_offset + param_size);
			uint8_t *dst = pool.bytes.ptr() + byte_offset;
			memcpy(dst, material.custom_ubo_bytes.ptr(), param_size);
			for (const CustomTextureBinding &tex : material.custom_textures) {
				if (tex.param_offset + sizeof(uint32_t) > param_size) {
					continue;
				}
				const uint32_t packed = p_bridge.resolve_custom_texture(tex);
				memcpy(dst + tex.param_offset, &packed, sizeof(uint32_t));
			}
		}

		RasterMaterialData raster_mat;
		raster_mat.param_index = param_index;
		raster_mat.flags = material.data.flags;
		raster_mat.alpha_scissor_threshold = material.data.alpha_scissor_threshold;
		raster_mat.blend_mode = uint32_t(material.blend_mode);
		materials.push_back(raster_mat);
	}
	material_indices.insert(p_material, entry);
	last_material_rid = p_material;
	last_material_entry = entry;
	has_last_material = true;
	return entry;
}

void GeometryBatch::add_mesh_geometry(const RenderGeometryInstanceBase &p_instance, RID p_mesh_rid, const Transform3D &p_transform,
		bool p_camera_mirrored, MaterialSystem &p_bridge, bool p_include_transparent, uint32_t p_view_id,
		const Color &p_instance_color, const Color &p_instance_custom) {
	const auto &data = *p_instance.data;
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (p_mesh_rid == last_mesh_rid) {
		surfaces = last_mesh_surfaces;
		surface_count = last_mesh_surface_count;
	} else {
		if (pass != OFFSCREEN) {
			meshes->mesh_get_surfaces(p_mesh_rid, surfaces, surface_count);
		} else {
			meshes->mesh_get_surfaces_if_rigid(p_mesh_rid, surfaces, surface_count);
		}
		last_mesh_rid = p_mesh_rid;
		last_mesh_surfaces = surfaces;
		last_mesh_surface_count = surface_count;
	}
	if (surface_count == 0) {
		return;
	}
	const real_t determinant = p_transform.basis.determinant();
	if (!Math::is_finite(determinant) || determinant == 0) {
		return;
	}

	const bool mirrored = (determinant < 0) != p_camera_mirrored;
	bool gpu_instance_ready = false;
	InstanceData gpu_instance;
	const GeometryPool::MeshEntry *pool_mesh = nullptr;
	const SkinningPass::InstanceState *skin_state = nullptr;
	bool pool_resolved = false;
	auto init_transform = [&](InstanceData &r_inst) {
		r_inst.set_transform(p_transform, p_transform.basis.inverse().transposed());
		r_inst.set_instance_data(p_instance_color, p_instance_custom);
	};

	for (uint32_t surface_index = 0; surface_index < surface_count; surface_index++) {
		void *surface = surfaces[surface_index];
		const uint64_t format = meshes->mesh_surface_get_format(surface);
		constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX;
		const uint64_t unsupported = (pass != OFFSCREEN)
				? uint64_t(RSE::ARRAY_FLAG_USE_2D_VERTICES)
				: uint64_t(RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS);
		const uint32_t vertices_drawn = meshes->mesh_surface_get_vertices_drawn_count(surface);
		if ((format & required) != required || (format & unsupported) ||
				meshes->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES ||
				vertices_drawn == 0) {
			continue;
		}

		const RID material_rid = MaterialSystem::get_surface_material_from_surface(p_instance, surface, int(surface_index));
		const BatchMaterial entry = resolve_material(material_rid, p_bridge, p_include_transparent);
		if (entry.id < 0) {
			continue;
		}

		GeometryPool::SurfaceRange sr;
		int32_t curr_voff = 0;
		if (pass != OFFSCREEN) {
			if (!shadow_gpu_scene) {
				continue;
			}
			if (!pool_resolved) {
				GeometryPool &pool = shadow_gpu_scene->get_geometry_pool();
				pool_mesh = pool.ensure_mesh(p_mesh_rid);
				if (pool_mesh && data.base_type == RSE::INSTANCE_MESH && shadow_gpu_scene->get_skinning_pass()) {
					skin_state = shadow_gpu_scene->get_skinning_pass()->ensure_instance(p_instance, false, pool);
				}
				pool_resolved = true;
			}
			if (!pool_mesh || surface_index >= pool_mesh->surfaces.size() || !pool_mesh->surfaces[surface_index].valid) {
				continue;
			}
			sr = pool_mesh->surfaces[surface_index];
			curr_voff = int32_t(sr.first_vertex);
			if (skin_state && surface_index < skin_state->surfaces.size() && skin_state->surfaces[surface_index].valid) {
				curr_voff = int32_t(skin_state->get_curr_vertex_offset(surface_index));
			}
		}

		const RasterMaterialData &material = materials[entry.id];

		const uint32_t instance_id = instances.size();
		if (surface_count == 1) {
			instances.resize_initialized(instance_id + 1);
			init_transform(instances[instance_id]);
		} else {
			if (!gpu_instance_ready) {
				init_transform(gpu_instance);
				gpu_instance_ready = true;
			}
			instances.resize_uninitialized(instance_id + 1);
			instances[instance_id] = gpu_instance;
		}
		InstanceData &surface_instance = instances[instance_id];
		surface_instance.material_id = entry.id;

		if (pass == OFFSCREEN && (format & RSE::ARRAY_FLAG_COMPRESS_ATTRIBUTES)) {
			surface_instance.set_compressed_aabb(meshes->mesh_surface_get_aabb(surface));
			const Vector4 uv_scale = meshes->mesh_surface_get_uv_scale(surface);
			surface_instance.uv_scale[0] = uv_scale.x;
			surface_instance.uv_scale[1] = uv_scale.y;
			surface_instance.uv_scale[2] = uv_scale.z;
			surface_instance.uv_scale[3] = uv_scale.w;
		}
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

		if (pass != OFFSCREEN) {
			shadow_indirect_cmds.push_back({ sr.index_count, 1u, sr.first_index, curr_voff, instance_id });
		}

		const uint32_t draw_idx = draws.size();
		draws.resize_initialized(draw_idx + 1);
		DrawItem &item = draws[draw_idx];
		item.surface = surface;
		item.index_array = (pass != OFFSCREEN) ? RID() : meshes->mesh_surface_get_index_array(surface, 0);
		item.instance_id = instance_id;
		item.view_id = p_view_id;
		item.primitive_count = (pass != OFFSCREEN) ? (sr.index_count / 3) : (vertices_drawn / 3);
		item.material = entry;
		item.mirrored = mirrored != ((material.flags & MaterialData::CULL_FRONT) != 0);
		item.double_sided = (pass == SHADOW && data.cast_double_sided_shadows) || (material.flags & MaterialData::DOUBLE_SIDED) != 0;
	}
}

void GeometryBatch::add_particle_shadows(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, MaterialSystem &p_bridge) {
	ParticlePass *particles = shadow_gpu_scene ? shadow_gpu_scene->get_particle_pass() : nullptr;
	const ParticlePass::ParticleInfo *info = particles ? particles->get_view_particles(p_instance) : nullptr;
	if (!info || !info->count) {
		return;
	}

	// Reuse the expanded instances and commands when the emitter spans multiple cascades.
	// Each cascade still gets its own draw slice and winding.
	if (const ParticleShadowRange *range = particle_shadow_ranges.getptr(&p_instance)) {
		draws.reserve(draws.size() + range->draw_count);
		for (uint32_t i = 0; i < range->draw_count; ++i) {
			DrawItem item = draws[range->first_draw + i];
			item.mirrored = item.mirrored != (range->camera_mirrored != p_camera_mirrored);
			draws.push_back(item);
		}
		return;
	}

	GeometryPool &pool = shadow_gpu_scene->get_geometry_pool();
	auto *ps = RendererRD::ParticlesStorage::get_singleton();
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	const auto &data = *p_instance.data;
	const uint32_t first_draw = draws.size();
	const uint64_t max_bytes = MIN(RD::get_singleton()->limit_get(RD::LIMIT_MAX_STORAGE_BUFFER_SIZE), uint64_t(1) << 30);
	const bool mirrored = (info->use_local_coords && p_instance.transform.basis.determinant() < 0) != p_camera_mirrored;
	const int pass_count = ps->particles_get_draw_passes(data.base);
	for (int pass_idx = 0; pass_idx < pass_count; ++pass_idx) {
		const RID mesh = ps->particles_get_draw_pass_mesh(data.base, pass_idx);
		void *const *surfaces = nullptr;
		uint32_t surface_count = 0;
		if (mesh.is_null() || !meshes->mesh_get_surfaces(mesh, surfaces, surface_count)) {
			continue;
		}
		const GeometryPool::MeshEntry *pool_mesh = pool.ensure_mesh(mesh);
		if (!pool_mesh) {
			continue;
		}
		for (uint32_t s = 0; s < surface_count && s < pool_mesh->surfaces.size(); ++s) {
			const GeometryPool::SurfaceRange &sr = pool_mesh->surfaces[s];
			if (!sr.valid) {
				continue;
			}
			for (RID mat : MaterialSystem::get_surface_passes(p_instance, surfaces[s], int(s))) {
				const BatchMaterial entry = resolve_material(mat, p_bridge, false);
				if (entry.id < 0 || (uint64_t(instances.size()) + info->count) * sizeof(InstanceData) > max_bytes) {
					continue;
				}
				ParticlePass::DispatchItem dispatch = particles->make_dispatch(p_instance, p_instance.transform, *info, mesh, s, pool);
				ParticlePass::ExpandJob &job = dispatch.job;
				if (job.job_flags & ParticlePass::JOB_DISABLED) {
					continue;
				}
				job.job_flags |= ParticlePass::JOB_PER_PARTICLE_INDIRECT;
				const uint64_t format = meshes->mesh_surface_get_format(surfaces[s]);
				if (!(format & RSE::ARRAY_FORMAT_NORMAL)) {
					job.base_flags |= InstanceData::NO_NORMAL;
				} else if (format & RSE::ARRAY_FORMAT_TANGENT) {
					job.base_flags |= InstanceData::HAS_TANGENT;
				}
				if (format & RSE::ARRAY_FORMAT_COLOR) {
					job.base_flags |= InstanceData::HAS_COLOR;
				}
				if (format & RSE::ARRAY_FORMAT_TEX_UV2) {
					job.base_flags |= InstanceData::HAS_UV2;
				}
				job.material_id = uint32_t(entry.id);
				job.dst_base = instances.size();
				job.indirect_cmd_index = shadow_indirect_cmds.size();
				pending_particle_jobs.push_back(dispatch);

				// FORWARD_SHADOW indexes instances by its draw push constant. Keep one
				// draw per particle, with instance_count set by expansion for live particles.
				const uint32_t flags = materials[entry.id].flags;
				DrawItem item;
				item.material = entry;
				item.surface = surfaces[s];
				item.primitive_count = sr.index_count / 3;
				item.mirrored = mirrored != ((flags & MaterialData::CULL_FRONT) != 0);
				item.double_sided = data.cast_double_sided_shadows || (flags & MaterialData::DOUBLE_SIDED) != 0;
				instances.resize_initialized(job.dst_base + job.particle_count);
				draws.reserve(draws.size() + job.particle_count);
				shadow_indirect_cmds.reserve(job.indirect_cmd_index + job.particle_count);
				for (uint32_t i = 0; i < job.particle_count; ++i) {
					item.instance_id = job.dst_base + i;
					const uint32_t vertex = job.vertex_count ? job.curr_vertex + i * job.vertex_count : sr.first_vertex;
					shadow_indirect_cmds.push_back({ sr.index_count, 0u, sr.first_index, int32_t(vertex), item.instance_id });
					draws.push_back(item);
				}
			}
		}
	}
	particle_shadow_ranges.insert(&p_instance, { first_draw, draws.size() - first_draw, p_camera_mirrored });
}

void GeometryBatch::add_geometry(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, MaterialSystem &p_bridge,
		bool p_include_transparent, uint32_t p_view_id) {
	const auto &data = *p_instance.data;
	if (pass == OFFSCREEN && data.skeleton.is_valid()) {
		return;
	}
	if (data.base_type == RSE::INSTANCE_MESH) {
		add_mesh_geometry(p_instance, data.base, p_instance.transform, p_camera_mirrored, p_bridge, p_include_transparent, p_view_id);
	} else if (data.base_type == RSE::INSTANCE_PARTICLES && pass == SHADOW) {
		add_particle_shadows(p_instance, p_camera_mirrored, p_bridge);
	} else if (data.base_type == RSE::INSTANCE_MULTIMESH) {
		RendererRD::MeshStorage::MultiMeshCPUView mm_view;
		if (!RendererRD::MeshStorage::get_singleton()->multimesh_get_cpu_view(data.base, mm_view)) {
			return;
		}
		for (uint32_t i = 0; i < mm_view.count; ++i) {
			add_mesh_geometry(p_instance, mm_view.mesh, p_instance.transform * mm_view.get_transform(i),
					p_camera_mirrored, p_bridge, p_include_transparent, p_view_id, mm_view.get_color(i), mm_view.get_custom_data(i));
		}
	}
}

bool GeometryBatch::upload_geometry() {
	if (!instance_buffer.upload(instances, "Yutrel Instances") || !material_buffer.upload(materials, "Yutrel Materials")) {
		return false;
	}
	if (pass != OFFSCREEN && !shadow_indirect_cmds.is_empty()) {
		if (!shadow_indirect_buffer.upload(shadow_indirect_cmds, "Yutrel Forward Shadow Indirect Cmds", RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT)) {
			return false;
		}
		if (!pending_particle_jobs.is_empty()) {
			ParticlePass *particles = shadow_gpu_scene->get_particle_pass();
			ERR_FAIL_COND_V(!particles->expand(instance_buffer.get_buffer(), RID(), shadow_indirect_buffer.get_buffer(), pending_particle_jobs), false);
		}
	}
	for (KeyValue<RID, ShaderParamPool> &pool : shader_param_pools) {
		if (!pool.value.bytes.is_empty() && !pool.value.buffer.upload(pool.value.bytes, "Yutrel Material Params")) {
			return false;
		}
	}
	return true;
}

CustomShaderProgram *GeometryBatch::get_program(const BatchMaterial &p_material, CustomPass p_pass, const PipelineTemplate &p_template) {
	return custom_programs.get_or_compile(p_material.custom_shader, p_material.shader_version, p_pass, [&](CustomShaderProgram &r_program) {
		setup_dynamic_cull_pipeline(r_program.pipelines[0], r_program.shader, p_template.depth, p_template.blend);
	});
}

GeometryBatch::PassBindings GeometryBatch::geometry_bindings(RID p_view_buffer) const {
	PassBindings bindings;
	if (p_view_buffer.is_valid()) {
		bindings.frame.push_back(RD::Uniform(pass == OFFSCREEN ? RD::UNIFORM_TYPE_STORAGE_BUFFER : RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_view_buffer));
	}
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()));
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, material_buffer.get_buffer()));
	return bindings;
}

RID GeometryBatch::upload_shadow_vertex_deltas() {
	LocalVector<int32_t> deltas;
	deltas.resize_initialized(shadow_indirect_cmds.size());
	for (const ParticlePass::DispatchItem &dispatch : pending_particle_jobs) {
		const ParticlePass::ExpandJob &job = dispatch.job;
		std::fill_n(deltas.ptr() + job.indirect_cmd_index, job.particle_count, int32_t(job.prev_vertex) - int32_t(job.curr_vertex));
	}
	ERR_FAIL_COND_V(!shadow_prev_vertex_delta_buffer.upload(deltas, "Yutrel Shadow Previous Vertex Deltas"), RID());
	return shadow_prev_vertex_delta_buffer.get_buffer();
}

void GeometryBatch::resolve_pass(RD::FramebufferFormatID p_format, CustomPass p_pass, const PipelineTemplate &p_template, const PassBindings &p_bindings, bool p_scissor) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	RD *rd = RD::get_singleton();

	if (surface_vertex_cache.size() != SURFACE_VERTEX_CACHE_SIZE) {
		surface_vertex_cache.resize_initialized(SURFACE_VERTEX_CACHE_SIZE);
	}
	if (local_pipeline_cache.size() != LOCAL_PIPELINE_CACHE_SIZE) {
		local_pipeline_cache.resize_initialized(LOCAL_PIPELINE_CACHE_SIZE);
	}
	if (++resolve_cache_generation == 0) {
		memset(surface_vertex_cache.ptr(), 0, surface_vertex_cache.size() * sizeof(SurfaceVertexCacheEntry));
		memset(local_pipeline_cache.ptr(), 0, local_pipeline_cache.size() * sizeof(LocalPipelineCacheEntry));
		resolve_cache_generation = 1;
	}
	const uint32_t cache_gen = resolve_cache_generation;
	SurfaceVertexCacheEntry *surface_cache = surface_vertex_cache.ptr();
	LocalPipelineCacheEntry *pipeline_cache_entries = local_pipeline_cache.ptr();

	struct ResolvedShaderSets {
		DrawSets sets;
		uint64_t vertex_mask = 0;
	};
	HashMap<RID, ResolvedShaderSets> shader_sets;
	RID prev_deltas;
	RID last_custom_shader;
	uint64_t last_shader_version = 0;
	CustomShaderProgram *last_program = nullptr;
	const ResolvedShaderSets *last_sets = nullptr;

	for (DrawItem &item : draws) {
		const CustomPass effective_pass = item.material.forward ? CustomPass::FORWARD_SHADOW : p_pass;
		const bool specialize = p_scissor && item.material.alpha_scissor;
		const uint32_t specializations = uint32_t(specialize) | ((pass == HEIGHTFIELD && item.material.forward) ? (1u << 1) : 0u);
		CustomShaderProgram *program = nullptr;
		const ResolvedShaderSets *sets = nullptr;
		if (last_program && item.material.custom_shader == last_custom_shader && item.material.shader_version == last_shader_version) {
			program = last_program;
			sets = last_sets;
		} else {
			program = get_program(item.material, effective_pass, p_template);
			if (!program) {
				item.pipeline = RID();
				continue;
			}
			ResolvedShaderSets *found = shader_sets.getptr(program->shader);
			if (!found) {
				ResolvedShaderSets resolved;
				resolved.sets.shader = program->shader;
				resolved.vertex_mask = rd->shader_get_vertex_input_attribute_mask(program->shader);
				LocalVector<RD::Uniform> frame(p_bindings.frame);
				if (effective_pass == CustomPass::FORWARD_SHADOW) {
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, material_system->get_linear_clamp_sampler()));
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, material_system->get_material_sampler()));
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, material_system->get_point_clamp_sampler()));
					if (shadow_gpu_scene) {
						frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 18, shadow_gpu_scene->get_position_buffer()));
						frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 19, shadow_gpu_scene->get_attribute_buffer()));
						// Standard shadow vertices omit motion. Only supply the per-draw
						// stream when a custom forward vertex actually references it.
						if (program->reflection.uses(0, 20)) {
							if (prev_deltas.is_null()) {
								prev_deltas = upload_shadow_vertex_deltas();
								ERR_FAIL_COND(prev_deltas.is_null());
							}
							frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 20, prev_deltas));
						}
					}
				} else {
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, material_system->get_material_sampler()));
				}
				resolved.sets.frame = program->uniform_set(0, frame);
				if (program->reflection.active_bindings.has(1)) {
					const ShaderParamPool *pool = shader_param_pools.getptr(item.material.custom_shader);
					const RID param_buf = pool ? pool->buffer.get_buffer() : RID();
					resolved.sets.material = program->material_set(param_buf, *material_system);
				}
				const bool missing_required =
						(program->reflection.active_bindings.has(0) && resolved.sets.frame.is_null()) ||
						(program->reflection.active_bindings.has(1) && resolved.sets.material.is_null());
				if (missing_required) {
					resolved.sets.frame = RID();
				}
				found = &shader_sets.insert(program->shader, resolved)->value;
			}
			sets = found;
			last_custom_shader = item.material.custom_shader;
			last_shader_version = item.material.shader_version;
			last_program = program;
			last_sets = sets;
		}

		item.sets = sets->sets;
		if (item.sets.frame.is_null()) {
			item.pipeline = RID();
			continue;
		}

		RD::VertexFormatID vertex_format = RD::INVALID_FORMAT_ID;
		if (pass != OFFSCREEN) {
			item.vertex_array = RID();
			item.index_array = shadow_gpu_scene ? shadow_gpu_scene->get_index_array() : RID();
		} else {
			const uint64_t vertex_mask = sets->vertex_mask;
			const uint32_t sslot = (uint32_t(uintptr_t(item.surface) >> 6) ^ uint32_t(uintptr_t(item.surface) >> 15)) & (SURFACE_VERTEX_CACHE_SIZE - 1);
			SurfaceVertexCacheEntry &se = surface_cache[sslot];
			if (se.generation == cache_gen && se.surface == item.surface && se.mask == vertex_mask) {
				item.vertex_array = se.vertex_array;
				vertex_format = se.vertex_format;
			} else {
				meshes->mesh_surface_get_vertex_arrays_and_format(item.surface, vertex_mask, false, false, item.vertex_array, vertex_format);
				se.surface = item.surface;
				se.mask = vertex_mask;
				se.vertex_array = item.vertex_array;
				se.vertex_format = vertex_format;
				se.generation = cache_gen;
			}
		}

		PipelineCacheRD *pipeline_cache = &program->pipelines[0];
		const uint32_t pslot = (uint32_t(uintptr_t(pipeline_cache) >> 5) ^ uint32_t(uint64_t(vertex_format) * 2654435761u) ^ specializations) & (LOCAL_PIPELINE_CACHE_SIZE - 1);
		LocalPipelineCacheEntry &pe = pipeline_cache_entries[pslot];
		if (pe.generation == cache_gen && pe.cache == pipeline_cache && pe.vertex_format == vertex_format && pe.specializations == specializations) {
			item.pipeline = pe.pipeline;
		} else {
			item.pipeline = pipeline_cache->get_render_pipeline(vertex_format, p_format, false, 0, specializations);
			pe.cache = pipeline_cache;
			pe.vertex_format = vertex_format;
			pe.specializations = specializations;
			pe.pipeline = item.pipeline;
			pe.generation = cache_gen;
		}
	}
}

void GeometryBatch::sort_pipeline_range(uint32_t p_begin, uint32_t p_end, LocalVector<PipelineSortKey> &r_keys) const {
	const uint32_t count = p_end - p_begin;
	r_keys.resize_uninitialized(count);
	PipelineSortKey *dst = r_keys.ptr();
	const DrawItem *src = draws.ptr() + p_begin;
	for (uint32_t i = 0; i < count; i++) {
		const DrawItem &item = src[i];
		dst[i].shader_id = item.sets.shader.get_id();
		dst[i].pipeline_id = item.pipeline.get_id();
		dst[i].material_id = item.sets.material.get_id();
		dst[i].vertex_array_id = item.vertex_array.get_id();
		dst[i].instance_id = item.instance_id;
		dst[i].draw_index = p_begin + i;
		dst[i].cull_key = (item.mirrored ? 2u : 0u) | (item.double_sided ? 1u : 0u);
	}
	r_keys.sort_custom<ByPipelineSortKey>();
}

bool GeometryBatch::bind_draw(RD::DrawListID p_list, const DrawItem &p_item, RID &r_bound_pipeline, DrawSets &r_bound, RID &r_bound_vertex_array, RID &r_bound_index_array, BoundDynamicCull &r_bound_cull) {
	if (p_item.pipeline.is_null() || p_item.sets.frame.is_null() || (pass == OFFSCREEN && p_item.vertex_array.is_null()) || (pass != OFFSCREEN && p_item.index_array.is_null())) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (p_item.pipeline != r_bound_pipeline) {
		rd->draw_list_bind_render_pipeline(p_list, p_item.pipeline);
		r_bound_pipeline = p_item.pipeline;
	}
	const uint8_t cull_key = (p_item.double_sided ? 1u : 0u) | (p_item.mirrored ? 2u : 0u);
	apply_dynamic_cull(rd, p_list, cull_key, r_bound_cull.cull_mode, r_bound_cull.front_face);
	const DrawSets &sets = p_item.sets;
	const bool shader_changed = sets.shader != r_bound.shader;
	if (shader_changed) {
		rd->draw_list_bind_uniform_set(p_list, sets.frame, 0);
		if (sets.material.is_valid()) {
			rd->draw_list_bind_uniform_set(p_list, sets.material, 1);
		}
		r_bound = sets;
	} else if (sets.material.is_valid() && sets.material != r_bound.material) {
		rd->draw_list_bind_uniform_set(p_list, sets.material, 1);
		r_bound.material = sets.material;
	}
	if (pass == OFFSCREEN && p_item.vertex_array != r_bound_vertex_array) {
		rd->draw_list_bind_vertex_array(p_list, p_item.vertex_array);
		r_bound_vertex_array = p_item.vertex_array;
	}
	if (p_item.index_array.is_valid() && p_item.index_array != r_bound_index_array) {
		rd->draw_list_bind_index_array(p_list, p_item.index_array);
		r_bound_index_array = p_item.index_array;
	}
	return true;
}

} // namespace yutrel
