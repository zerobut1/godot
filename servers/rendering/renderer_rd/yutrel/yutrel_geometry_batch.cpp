/**************************************************************************/
/*  yutrel_geometry_batch.cpp                                             */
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

#include "yutrel_geometry_batch.h"

#include "yutrel_rt_scene.h"

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace RendererSceneRenderImplementation {

bool YutrelGeometryBatch::prepare() {
	ERR_FAIL_COND_V(pass == OFFSCREEN, false); // Capture supplies its own shader and pipeline state.
	static constexpr const char *shaders[] = { "base_pass.slang", "shadow_caster.slang", "transparent.slang" };
	return prepare_shader(shader, pipelines, shaders[pass]);
}

bool YutrelGeometryBatch::prepare_shader(YutrelShaderProgram &r_shader, PipelineTable &r_pipelines, const char *p_path, bool p_variable_path) {
	ERR_FAIL_COND_V(pass == OFFSCREEN, false);
	ERR_FAIL_COND_V(!RD::get_singleton()->has_feature(RD::SUPPORTS_EXTENDED_DYNAMIC_STATE), false);
	if (!refresh_shader(r_shader, p_path, p_variable_path)) {
		return r_shader.get_shader().is_valid();
	}
	static constexpr int attachment_count[] = { 6, 0, 2 };
	RD::PipelineColorBlendState blend = RD::PipelineColorBlendState::create_disabled(attachment_count[pass]);
	RD::PipelineDepthStencilState depth;
	depth.enable_depth_test = true;
	depth.enable_depth_write = pass == SHADOW;
	depth.depth_compare_operator = pass == BASE ? RD::COMPARE_OP_EQUAL : RD::COMPARE_OP_GREATER_OR_EQUAL;
	using ShaderData = RendererRD::MaterialStorage::ShaderData;
	static constexpr ShaderData::BlendMode modes[YutrelMaterialBridge::BLEND_MODE_COUNT] = {
		ShaderData::BLEND_MODE_MIX, ShaderData::BLEND_MODE_ADD, ShaderData::BLEND_MODE_SUB, ShaderData::BLEND_MODE_MUL
	};
	const int mode_count = pass == TRANSPARENT ? YutrelMaterialBridge::BLEND_MODE_COUNT : 1;
	for (int mode = 0; mode < mode_count; mode++) {
		if (pass == TRANSPARENT) {
			auto attachment = ShaderData::blend_mode_to_blend_attachment(modes[mode]);
			attachment.write_a = false;
			blend.attachments.write[0] = attachment;
			auto &reactive = blend.attachments.write[1];
			reactive.enable_blend = true;
			reactive.color_blend_op = reactive.alpha_blend_op = RD::BLEND_OP_MAXIMUM;
			reactive.src_color_blend_factor = reactive.dst_color_blend_factor = RD::BLEND_FACTOR_ONE;
			reactive.src_alpha_blend_factor = reactive.dst_alpha_blend_factor = RD::BLEND_FACTOR_ONE;
		}
		setup_pipeline(r_pipelines[mode], r_shader.get_shader(), depth, blend);
	}
	return r_shader.get_shader().is_valid();
}

void YutrelGeometryBatch::setup_pipeline(PipelineCacheRD &r_pipeline, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend) {
	RD::PipelineRasterizationState raster;
	// Godot's projection flips Y for Vulkan's positive-height viewport; cull mode and front face are set dynamically via EDS1.
	raster.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	raster.cull_mode = RD::POLYGON_CULL_BACK;
	r_pipeline.setup(p_shader, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, p_depth, p_blend,
			RD::DYNAMIC_STATE_CULL_MODE | RD::DYNAMIC_STATE_FRONT_FACE);
}

void YutrelGeometryBatch::clear() {
	for (auto it = custom_programs.begin(); it;) {
		const auto entry = it;
		++it;
		YutrelShaderSource source;
		if (!entry->value || !YutrelShaderRegistry::get(entry->key.first, source) || source.version != entry->value->version) {
			if (entry->value) {
				memdelete(entry->value);
			}
			custom_programs.remove(entry);
		}
	}
	custom_materials.clear();
	draws.clear();
	instances.clear();
	materials.clear();
	material_sets.clear();
	material_bindings.clear();
	material_albedos.clear();
	material_indices.clear();
	last_material_rid = RID();
	has_last_material = false;
	last_mesh_rid = RID();
	last_mesh_surfaces = nullptr;
	last_mesh_surface_count = 0;
	visible_shading_models = 0;
}

YutrelGeometryBatch::BatchMaterial YutrelGeometryBatch::resolve_material(RID p_material, YutrelMaterialBridge &p_bridge, YutrelGeometryBatch *p_transparent) {
	if (has_last_material && p_material == last_material_rid) {
		return last_material_entry.transparent && !p_transparent ? BatchMaterial() : last_material_entry;
	}
	const BatchMaterial *cached = material_indices.getptr(p_material);
	if (cached) {
		last_material_rid = p_material;
		last_material_entry = *cached;
		has_last_material = true;
		return cached->transparent && !p_transparent ? BatchMaterial() : *cached;
	}
	BatchMaterial entry;
	YutrelMaterialBridge::Material material;
	if (p_bridge.get_material(p_material, material)) {
		if (material.is_forward()) {
			if (pass != SHADOW || !material.render_config.cast_shadow) {
				material_indices.insert(p_material, entry);
				last_material_rid = p_material;
				last_material_entry = entry;
				has_last_material = true;
				return entry;
			}
		} else if (material.transparent && !p_transparent) {
			if (pass == OFFSCREEN) {
				// A later capture view may explicitly include this material.
				return entry;
			}
			material_indices.insert(p_material, entry);
			last_material_rid = p_material;
			last_material_entry = entry;
			has_last_material = true;
			return entry;
		}
		const bool to_transparent = !material.is_forward() && material.transparent;
		YutrelGeometryBatch &batch = to_transparent ? *p_transparent : *this;
		batch.visible_shading_models |= material.possible_shading_models;
		entry.rid = p_material;
		const bool use_forward_shadow = material.is_forward() && (material.render_config.has_custom_vertex || material.render_config.has_custom_prepass);
		entry.forward_shadow = use_forward_shadow;
		entry.custom_shader = material.is_forward() ? (use_forward_shadow ? material.custom_shader_rid : RID()) : material.custom_shader_rid;
		entry.revision = material.revision;
		if (entry.custom_shader.is_valid()) {
			batch.custom_materials.insert(p_material, material);
		}
		batch.material_bridge = &p_bridge;
		entry.id = batch.materials.size();
		entry.transparent = to_transparent;
		entry.alpha_scissor = use_forward_shadow || (material.data.flags & YutrelMaterialData::ALPHA_SCISSOR) != 0;
		entry.priority = material.render_priority;
		entry.blend = material.blend_mode;
		batch.materials.push_back(material.data);
		if (entry.custom_shader.is_valid() && (pass != SHADOW || entry.alpha_scissor) && pass != OFFSCREEN) {
			batch.material_sets.push_back(RID());
			if (batch.pass == BASE) {
				batch.material_albedos.push_back(p_bridge.get_white_texture());
			}
		} else if (pass == SHADOW) {
			// Opaque specialization never samples; all opaque materials share one descriptor.
			const RID albedo = entry.alpha_scissor ? material.textures[YutrelMaterialBridge::ALBEDO] : p_bridge.get_white_texture();
			const RID sampler = p_bridge.get_material_sampler();
			batch.material_sets.push_back(UniformSetCacheRD::get_singleton()->get_cache(shader.get_shader(), 1,
					RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, albedo), RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, sampler)));
		} else if (pass == OFFSCREEN) {
			batch.material_bindings.push_back(p_bridge.get_bindings(material));
		} else {
			batch.material_sets.push_back(p_bridge.get_uniform_set(batch.shader.get_shader(), material));
			if (batch.pass == BASE) {
				batch.material_albedos.push_back(entry.alpha_scissor ? material.textures[YutrelMaterialBridge::ALBEDO] : p_bridge.get_white_texture());
			}
		}
	}
	material_indices.insert(p_material, entry);
	last_material_rid = p_material;
	last_material_entry = entry;
	has_last_material = true;
	return entry;
}

void YutrelGeometryBatch::add_geometry(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, YutrelMaterialBridge &p_material_bridge, YutrelGeometryBatch *p_transparent, const Vector3 &p_camera_position, const Vector3 &p_camera_forward, const Transform3D *p_prev_transform, uint32_t p_view_id, const Basis *p_normal_basis, const real_t *p_determinant) {
	const auto &data = *p_instance.data;
	if (data.base_type != RSE::INSTANCE_MESH || data.skeleton.is_valid()) {
		return;
	}
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (data.base == last_mesh_rid) {
		surfaces = last_mesh_surfaces;
		surface_count = last_mesh_surface_count;
	} else {
		meshes->mesh_get_surfaces_if_rigid(data.base, surfaces, surface_count);
		last_mesh_rid = data.base;
		last_mesh_surfaces = surfaces;
		last_mesh_surface_count = surface_count;
	}
	if (surface_count == 0) {
		return;
	}
	const real_t determinant = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
	if (!Math::is_finite(determinant) || determinant == 0) {
		return;
	}

	const bool mirrored = (determinant < 0) != p_camera_mirrored;
	const bool needs_distance = (pass == BASE || pass == TRANSPARENT);
	bool gpu_instance_ready = false;
	YutrelInstanceData gpu_instance;
	auto init_transform = [&](YutrelInstanceData &r_inst) {
		r_inst.set_transform(p_instance.transform, p_normal_basis ? *p_normal_basis : p_instance.transform.basis.inverse().transposed());
		if (p_prev_transform) {
			if (p_prev_transform == &p_instance.transform) {
				memcpy(r_inst.prev_model, r_inst.model, sizeof(r_inst.model));
			} else {
				RendererRD::MaterialStorage::store_transform_transposed_3x4(*p_prev_transform, &r_inst.prev_model[0][0]);
			}
		}
	};

	for (uint32_t surface_index = 0; surface_index < surface_count; surface_index++) {
		void *surface = surfaces[surface_index];
		const uint64_t format = meshes->mesh_surface_get_format(surface);
		constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX | RSE::ARRAY_FORMAT_NORMAL;
		constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS;
		const uint32_t vertices_drawn = meshes->mesh_surface_get_vertices_drawn_count(surface);
		if ((format & required) != required || (format & unsupported) ||
				meshes->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES ||
				vertices_drawn == 0) {
			continue;
		}

		const RID material_rid = YutrelMaterialBridge::get_surface_material_from_surface(p_instance, surface, int(surface_index));
		const BatchMaterial entry = resolve_material(material_rid, p_material_bridge, p_transparent);
		if (entry.id < 0) {
			continue;
		}
		YutrelGeometryBatch &batch = entry.transparent ? *p_transparent : *this;
		const YutrelMaterialData &material = batch.materials[entry.id];

		const uint32_t instance_id = batch.instances.size();
		if (surface_count == 1) {
			batch.instances.resize_initialized(instance_id + 1);
			init_transform(batch.instances[instance_id]);
		} else {
			if (!gpu_instance_ready) {
				init_transform(gpu_instance);
				gpu_instance_ready = true;
			}
			batch.instances.resize_uninitialized(instance_id + 1);
			batch.instances[instance_id] = gpu_instance;
		}
		YutrelInstanceData &surface_instance = batch.instances[instance_id];
		surface_instance.material_id = entry.id;

		const bool compressed = (format & RSE::ARRAY_FLAG_COMPRESS_ATTRIBUTES) != 0;
		AABB surface_aabb;
		if (compressed || needs_distance) {
			surface_aabb = meshes->mesh_surface_get_aabb(surface);
		}
		if (compressed) {
			surface_instance.set_compressed_aabb(surface_aabb);
			const Vector4 uv_scale = meshes->mesh_surface_get_uv_scale(surface);
			surface_instance.uv_scale[0] = uv_scale.x;
			surface_instance.uv_scale[1] = uv_scale.y;
			surface_instance.uv_scale[2] = uv_scale.z;
			surface_instance.uv_scale[3] = uv_scale.w;
		}
		if (format & RSE::ARRAY_FORMAT_TANGENT) {
			surface_instance.flags |= YutrelInstanceData::HAS_TANGENT;
		}
		if (format & RSE::ARRAY_FORMAT_COLOR) {
			surface_instance.flags |= YutrelInstanceData::HAS_COLOR;
		}
		if (format & RSE::ARRAY_FORMAT_TEX_UV2) {
			surface_instance.flags |= YutrelInstanceData::HAS_UV2;
		}

		const uint32_t draw_idx = batch.draws.size();
		batch.draws.resize_initialized(draw_idx + 1);
		DrawItem &item = batch.draws[draw_idx];
		item.surface = surface;
		item.index_array = meshes->mesh_surface_get_index_array(surface, 0);
		item.instance_id = instance_id;
		item.view_id = p_view_id;
		item.primitive_count = vertices_drawn / 3;
		item.material = entry;
		if (needs_distance) {
			const Vector3 world_center = p_instance.transform.xform(surface_aabb.get_center());
			item.distance = (p_camera_position - world_center).dot(p_camera_forward);
		}
		item.mirrored = mirrored != ((material.flags & YutrelMaterialData::CULL_FRONT) != 0);
		item.double_sided = (pass == SHADOW && data.cast_double_sided_shadows) || (material.flags & YutrelMaterialData::DOUBLE_SIDED) != 0;
	}
}

#ifdef TOOLS_ENABLED
static uint64_t batch_hash_bytes_u64(uint64_t p_hash, const void *p_data, size_t p_size) {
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

uint64_t YutrelGeometryBatch::get_render_hash(uint64_t p_hash) const {
	p_hash = batch_hash_bytes_u64(p_hash, instances.ptr(), instances.size() * sizeof(YutrelInstanceData));
	p_hash = batch_hash_bytes_u64(p_hash, materials.ptr(), materials.size() * sizeof(YutrelMaterialData));
	for (const DrawItem &item : draws) {
		p_hash = hash_djb2_one_64(uintptr_t(item.surface), p_hash);
		if (item.material.custom_shader.is_valid()) {
			p_hash = hash_djb2_one_64(item.material.rid.get_id(), p_hash);
			p_hash = hash_djb2_one_64(item.material.revision, p_hash);
		}
		p_hash = hash_djb2_one_64(material_sets[item.material.id].get_id(), p_hash);
	}
	return p_hash;
}
#endif

bool YutrelGeometryBatch::upload_geometry() {
	return instance_buffer.upload(instances, "Yutrel Instance SSBO") && material_buffer.upload(materials, "Yutrel Material SSBO");
}

void YutrelGeometryBatch::clear_programs() {
	for (const auto &entry : custom_programs) {
		memdelete(entry.value);
	}
	custom_programs.clear();
}

YutrelGeometryBatch::~YutrelGeometryBatch() {
	clear_programs();
}

YutrelCustomProgram *YutrelGeometryBatch::get_program(const BatchMaterial &p_material, CustomPass p_pass, PipelineTable &p_pipelines) {
	const RID id = p_material.custom_shader;
	const Pair<RID, int> key(id, int(p_pass));
	const uint64_t version = custom_materials[p_material.rid].custom_shader_version;
	if (YutrelCustomProgram **cached = custom_programs.getptr(key); cached && *cached && (*cached)->version == version) {
		return (*cached)->shader.is_valid() ? *cached : nullptr;
	}
	YutrelShaderSource source;
	if (!YutrelShaderRegistry::get(id, source) || source.version != version) {
		return nullptr;
	}
	if (YutrelCustomProgram **cached = custom_programs.getptr(key); cached && *cached) {
		memdelete(*cached);
		*cached = nullptr;
	}
	YutrelCustomProgram *program = memnew(YutrelCustomProgram);
	custom_programs[key] = program;
	if (!program->compile(source, p_pass, id)) {
		return nullptr;
	}
	const int modes = pass == TRANSPARENT ? YutrelMaterialBridge::BLEND_MODE_COUNT : 1;
	for (int mode = 0; mode < modes; mode++) {
		program->pipelines[mode].setup_with_shader(p_pipelines[mode], program->shader);
	}
	return program;
}

YutrelGeometryBatch::PassBindings YutrelGeometryBatch::geometry_bindings(RID p_shader, RID p_frame, RID p_view_buffer) const {
	PassBindings bindings;
	bindings.builtin.shader = p_shader;
	bindings.builtin.frame = p_frame;
	if (custom_materials.is_empty()) {
		return bindings;
	}
	if (p_view_buffer.is_valid()) {
		bindings.frame.push_back(RD::Uniform(pass == OFFSCREEN ? RD::UNIFORM_TYPE_STORAGE_BUFFER : RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_view_buffer));
	}
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, instance_buffer.get_buffer()));
	bindings.frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, material_buffer.get_buffer()));
	return bindings;
}

void YutrelGeometryBatch::resolve_pass(RD::FramebufferFormatID p_format, CustomPass p_pass, PipelineTable &p_pipelines, const PassBindings &p_bindings, const LocalVector<RID> &p_sets, bool p_scissor) {
	if (draws.is_empty()) {
		return;
	}
	RD *rd = RD::get_singleton();
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	const uint64_t builtin_vertex_mask = p_bindings.builtin.shader.is_valid() ? rd->shader_get_vertex_input_attribute_mask(p_bindings.builtin.shader) : 0;

	if (surface_vertex_cache.size() != SURFACE_VERTEX_CACHE_SIZE) {
		surface_vertex_cache.resize_initialized(SURFACE_VERTEX_CACHE_SIZE);
	}
	if (local_pipeline_cache.size() != LOCAL_PIPELINE_CACHE_SIZE) {
		local_pipeline_cache.resize_initialized(LOCAL_PIPELINE_CACHE_SIZE);
	}
	++resolve_cache_generation;
	if (unlikely(resolve_cache_generation == 0)) {
		resolve_cache_generation = 1;
		for (SurfaceVertexCacheEntry &entry : surface_vertex_cache) {
			entry.generation = 0;
		}
		for (LocalPipelineCacheEntry &entry : local_pipeline_cache) {
			entry.generation = 0;
		}
	}
	const uint32_t cache_gen = resolve_cache_generation;
	SurfaceVertexCacheEntry *surface_cache = surface_vertex_cache.ptr();
	LocalPipelineCacheEntry *pipeline_cache_entries = local_pipeline_cache.ptr();

	struct CustomShaderSets {
		DrawSets sets;
		uint64_t vertex_mask = 0;
	};
	HashMap<RID, CustomShaderSets> shader_sets;
	HashMap<RID, RID> custom_sets;
	const bool has_custom = !custom_materials.is_empty();
	const bool masked_only = p_pass == CustomPass::DEPTH || p_pass == CustomPass::SHADOW;
	const RID *set_ptr = p_sets.ptr();

	for (DrawItem &item : draws) {
		const auto mode = pass == TRANSPARENT ? item.material.blend : YutrelMaterialBridge::BLEND_MIX;
		const bool specialize = pass == TRANSPARENT ? mode == YutrelMaterialBridge::BLEND_MUL : p_scissor && item.material.alpha_scissor;
		PipelineTable *table = &p_pipelines;
		uint64_t vertex_mask = builtin_vertex_mask;
		item.sets = p_bindings.builtin;
		if (has_custom && item.material.custom_shader.is_valid() && (!masked_only || item.material.alpha_scissor)) {
			const CustomPass effective_pass = (p_pass == CustomPass::SHADOW && item.material.forward_shadow) ? CustomPass::FORWARD_SHADOW : p_pass;
			YutrelCustomProgram *program = get_program(item.material, effective_pass, p_pipelines);
			if (!program) {
				item.pipeline = RID();
				continue;
			}
			table = &program->pipelines;
			CustomShaderSets *sets = shader_sets.getptr(program->shader);
			if (!sets) {
				CustomShaderSets custom;
				custom.sets.shader = program->shader;
				custom.vertex_mask = rd->shader_get_vertex_input_attribute_mask(program->shader);
				LocalVector<RD::Uniform> frame(p_bindings.frame);
				if (effective_pass == CustomPass::FORWARD_SHADOW) {
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, material_bridge->get_linear_clamp_sampler()));
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, material_bridge->get_material_sampler()));
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, material_bridge->get_point_clamp_sampler()));
				} else {
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, pass == TRANSPARENT ? 31 : 3, material_bridge->get_material_sampler()));
				}
				custom.sets.frame = program->uniform_set(0, frame);
				custom.sets.shadows = program->uniform_set(3, p_bindings.shadows);
				custom.sets.clustered = program->uniform_set(4, p_bindings.clustered);
				if (p_bindings.rt_scene && program->reflection.active_bindings.has(2)) {
					custom.sets.scene = p_bindings.rt_scene->get_uniform_set(program->shader, 2);
				}
				const bool missing_required =
						(program->reflection.active_bindings.has(0) && custom.sets.frame.is_null()) ||
						(program->reflection.active_bindings.has(2) && custom.sets.scene.is_null()) ||
						(program->reflection.active_bindings.has(3) && custom.sets.shadows.is_null()) ||
						(program->reflection.active_bindings.has(4) && custom.sets.clustered.is_null());
				if (missing_required) {
					custom.sets.frame = RID();
				}
				sets = &shader_sets.insert(program->shader, custom)->value;
			}
			item.sets = sets->sets;
			vertex_mask = sets->vertex_mask;
			if (item.sets.frame.is_null()) {
				item.pipeline = RID();
				continue;
			}
			if (program->reflection.active_bindings.has(1)) {
				RID *set = custom_sets.getptr(item.material.rid);
				if (!set) {
					set = &custom_sets.insert(item.material.rid, program->material_set(item.material.rid, custom_materials[item.material.rid], *material_bridge))->value;
				}
				item.sets.material = *set;
				if (set->is_null()) {
					item.pipeline = RID();
					continue;
				}
			}
		} else {
			item.sets.material = set_ptr[item.material.id];
			if (item.sets.material.is_null()) {
				item.pipeline = RID();
				continue;
			}
		}

		const uint32_t sslot = (uint32_t(uintptr_t(item.surface) >> 6) ^ uint32_t(uintptr_t(item.surface) >> 15)) & (SURFACE_VERTEX_CACHE_SIZE - 1);
		SurfaceVertexCacheEntry &se = surface_cache[sslot];
		RD::VertexFormatID vertex_format;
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

		PipelineCacheRD &pipeline_cache = (*table)[mode];
		const uint32_t pslot = (uint32_t(uintptr_t(&pipeline_cache) >> 5) ^ uint32_t(uint64_t(vertex_format) * 2654435761u) ^ uint32_t(specialize)) & (LOCAL_PIPELINE_CACHE_SIZE - 1);
		LocalPipelineCacheEntry &pe = pipeline_cache_entries[pslot];
		if (pe.generation == cache_gen && pe.cache == &pipeline_cache && pe.vertex_format == vertex_format && pe.specialize == specialize) {
			item.pipeline = pe.pipeline;
		} else {
			item.pipeline = pipeline_cache.get_render_pipeline(vertex_format, p_format, false, 0, specialize);
			pe.cache = &pipeline_cache;
			pe.vertex_format = vertex_format;
			pe.specialize = specialize;
			pe.pipeline = item.pipeline;
			pe.generation = cache_gen;
		}
	}
}

void YutrelGeometryBatch::sort_pipeline_range(uint32_t p_begin, uint32_t p_end, LocalVector<PipelineSortKey> &r_keys) const {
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

bool YutrelGeometryBatch::bind_draw(RD::DrawListID p_list, const DrawItem &p_item, RID &r_bound_pipeline, DrawSets &r_bound, RID &r_bound_vertex_array, RID &r_bound_index_array, BoundDynamicCull &r_bound_cull) {
	if (p_item.pipeline.is_null() || p_item.vertex_array.is_null() || p_item.sets.frame.is_null()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (p_item.pipeline != r_bound_pipeline) {
		rd->draw_list_bind_render_pipeline(p_list, p_item.pipeline);
		r_bound_pipeline = p_item.pipeline;
	}
	const RD::PolygonCullMode cull_mode = p_item.double_sided ? RD::POLYGON_CULL_DISABLED : RD::POLYGON_CULL_BACK;
	if (int8_t(cull_mode) != r_bound_cull.cull_mode) {
		rd->draw_list_set_cull_mode(p_list, cull_mode);
		r_bound_cull.cull_mode = int8_t(cull_mode);
	}
	const RD::PolygonFrontFace front_face = p_item.mirrored ? RD::POLYGON_FRONT_FACE_COUNTER_CLOCKWISE : RD::POLYGON_FRONT_FACE_CLOCKWISE;
	if (int8_t(front_face) != r_bound_cull.front_face) {
		rd->draw_list_set_front_face(p_list, front_face);
		r_bound_cull.front_face = int8_t(front_face);
	}
	const DrawSets &sets = p_item.sets;
	const bool shader_changed = sets.shader != r_bound.shader;
	if (shader_changed) {
		rd->draw_list_bind_uniform_set(p_list, sets.frame, 0);
		if (sets.scene.is_valid()) {
			rd->draw_list_bind_uniform_set(p_list, sets.scene, 2);
		}
		if (sets.shadows.is_valid()) {
			rd->draw_list_bind_uniform_set(p_list, sets.shadows, 3);
		}
		if (sets.clustered.is_valid()) {
			rd->draw_list_bind_uniform_set(p_list, sets.clustered, 4);
		}
	}
	if (sets.material.is_valid() && (shader_changed || sets.material != r_bound.material)) {
		rd->draw_list_bind_uniform_set(p_list, sets.material, 1);
	}
	r_bound = sets;
	if (p_item.vertex_array != r_bound_vertex_array) {
		rd->draw_list_bind_vertex_array(p_list, p_item.vertex_array);
		r_bound_vertex_array = p_item.vertex_array;
	}
	if (p_item.index_array.is_valid() && p_item.index_array != r_bound_index_array) {
		rd->draw_list_bind_index_array(p_list, p_item.index_array);
		r_bound_index_array = p_item.index_array;
	}
	return true;
}

} // namespace RendererSceneRenderImplementation
