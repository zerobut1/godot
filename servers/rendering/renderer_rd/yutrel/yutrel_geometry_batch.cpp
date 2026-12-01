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
		setup_cull_pipelines(r_pipelines[mode], r_shader.get_shader(), depth, blend);
	}
	return r_shader.get_shader().is_valid();
}

void YutrelGeometryBatch::setup_cull_pipelines(CullPipelines &r_pipelines, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend) {
	for (int mirrored = 0; mirrored < 2; mirrored++) {
		for (int double_sided = 0; double_sided < 2; double_sided++) {
			RD::PipelineRasterizationState raster;
			// Godot's projection flips Y for Vulkan's positive-height viewport.
			raster.front_face = mirrored ? RD::POLYGON_FRONT_FACE_COUNTER_CLOCKWISE : RD::POLYGON_FRONT_FACE_CLOCKWISE;
			raster.cull_mode = double_sided ? RD::POLYGON_CULL_DISABLED : RD::POLYGON_CULL_BACK;
			r_pipelines[mirrored][double_sided].setup(p_shader, RD::RENDER_PRIMITIVE_TRIANGLES, raster, {}, p_depth, p_blend);
		}
	}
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
	visible_shading_models = 0;
}

YutrelGeometryBatch::BatchMaterial YutrelGeometryBatch::resolve_material(RID p_material, YutrelMaterialBridge &p_bridge, YutrelGeometryBatch *p_transparent) {
	const BatchMaterial *cached = material_indices.getptr(p_material);
	if (cached) {
		return cached->transparent && !p_transparent ? BatchMaterial() : *cached;
	}
	BatchMaterial entry;
	YutrelMaterialBridge::Material material;
	if (p_bridge.get_material(p_material, material)) {
		if (material.is_forward()) {
			if (pass != SHADOW || !material.render_config.cast_shadow) {
				material_indices.insert(p_material, entry);
				return entry;
			}
		} else if (material.transparent && !p_transparent) {
			if (pass == OFFSCREEN) {
				// A later capture view may explicitly include this material.
				return entry;
			}
			material_indices.insert(p_material, entry);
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
	return entry;
}

void YutrelGeometryBatch::add_geometry(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, YutrelMaterialBridge &p_material_bridge, YutrelGeometryBatch *p_transparent, const Vector3 &p_camera_position, const Vector3 &p_camera_forward, const Transform3D *p_prev_transform, uint32_t p_view_id, const Basis *p_normal_basis, const real_t *p_determinant) {
	const auto &data = *p_instance.data;
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	if (data.base_type != RSE::INSTANCE_MESH || data.skeleton.is_valid() || meshes->mesh_get_blend_shape_count(data.base) != 0) {
		return;
	}
	const real_t determinant = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
	if (!Math::is_finite(determinant) || determinant == 0) {
		return;
	}

	YutrelInstanceData gpu_instance;
	gpu_instance.set_transform(p_instance.transform, p_normal_basis ? *p_normal_basis : p_instance.transform.basis.inverse().transposed());
	if (p_prev_transform) {
		RendererRD::MaterialStorage::store_transform_transposed_3x4(*p_prev_transform, &gpu_instance.prev_model[0][0]);
	}
	const bool mirrored = (determinant < 0) != p_camera_mirrored;
	const int surface_count = meshes->mesh_get_surface_count(data.base);
	for (int surface_index = 0; surface_index < surface_count; surface_index++) {
		void *surface = meshes->mesh_get_surface(data.base, uint32_t(surface_index));
		const uint64_t format = meshes->mesh_surface_get_format(surface);
		constexpr uint64_t required = RSE::ARRAY_FORMAT_VERTEX | RSE::ARRAY_FORMAT_NORMAL;
		constexpr uint64_t unsupported = RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS;
		const uint32_t vertices_drawn = meshes->mesh_surface_get_vertices_drawn_count(surface);
		if ((format & required) != required || (format & unsupported) ||
				meshes->mesh_surface_get_primitive(surface) != RSE::PRIMITIVE_TRIANGLES ||
				vertices_drawn == 0) {
			continue;
		}

		const RID material_rid = YutrelMaterialBridge::get_surface_material(p_instance, data.base, surface_index);
		const BatchMaterial entry = resolve_material(material_rid, p_material_bridge, p_transparent);
		if (entry.id < 0) {
			continue;
		}
		YutrelGeometryBatch &batch = entry.transparent ? *p_transparent : *this;
		const YutrelMaterialData &material = batch.materials[entry.id];

		YutrelInstanceData surface_instance = gpu_instance;
		surface_instance.material_id = entry.id;
		if (format & RSE::ARRAY_FLAG_COMPRESS_ATTRIBUTES) {
			surface_instance.set_compressed_aabb(meshes->mesh_surface_get_aabb(surface));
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

		DrawItem item;
		item.surface = surface;
		item.instance_id = batch.instances.size();
		item.view_id = p_view_id;
		item.primitive_count = vertices_drawn / 3;
		item.material = entry;
		if (pass == BASE || pass == TRANSPARENT) {
			const Vector3 world_center = p_instance.transform.xform(meshes->mesh_surface_get_aabb(surface).get_center());
			item.distance = (p_camera_position - world_center).dot(p_camera_forward);
		}
		item.mirrored = mirrored != ((material.flags & YutrelMaterialData::CULL_FRONT) != 0);
		item.double_sided = (pass == SHADOW && data.cast_double_sided_shadows) || (material.flags & YutrelMaterialData::DOUBLE_SIDED) != 0;
		batch.draws.push_back(item);
		batch.instances.push_back(surface_instance);
	}
}

#ifdef TOOLS_ENABLED
uint64_t YutrelGeometryBatch::get_render_hash(uint64_t p_hash) const {
	p_hash = rt_hash_bytes(p_hash, instances.ptr(), instances.size() * sizeof(YutrelInstanceData));
	p_hash = rt_hash_bytes(p_hash, materials.ptr(), materials.size() * sizeof(YutrelMaterialData));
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

void YutrelGeometryBatch::resolve_draw(DrawItem &r_item, RD::FramebufferFormatID p_format, PipelineCacheRD &p_pipeline, bool p_specialize) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	RD::VertexFormatID vertex_format;
	meshes->mesh_surface_get_vertex_arrays_and_format(r_item.surface, p_pipeline.get_vertex_input_mask(), false, false, r_item.vertex_array, vertex_format);
	r_item.index_array = meshes->mesh_surface_get_index_array(r_item.surface, 0);
	r_item.pipeline = p_pipeline.get_render_pipeline(vertex_format, p_format, false, 0, p_specialize);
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
	int modes = pass == TRANSPARENT ? YutrelMaterialBridge::BLEND_MODE_COUNT : 1;
	for (int mode = 0; mode < modes; mode++) {
		for (int mirror = 0; mirror < 2; mirror++) {
			for (int two_sided = 0; two_sided < 2; two_sided++) {
				program->pipelines[mode][mirror][two_sided].setup_with_shader(p_pipelines[mode][mirror][two_sided], program->shader);
			}
		}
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
	HashMap<RID, DrawSets> shader_sets;
	HashMap<RID, RID> custom_sets;
	for (DrawItem &item : draws) {
		const auto mode = pass == TRANSPARENT ? item.material.blend : YutrelMaterialBridge::BLEND_MIX;
		const bool specialize = pass == TRANSPARENT ? mode == YutrelMaterialBridge::BLEND_MUL : p_scissor && item.material.alpha_scissor;
		PipelineTable *table = &p_pipelines;
		item.sets = p_bindings.builtin;
		const bool masked_only = p_pass == CustomPass::DEPTH || p_pass == CustomPass::SHADOW;
		if (item.material.custom_shader.is_valid() && (!masked_only || item.material.alpha_scissor)) {
			const CustomPass effective_pass = (p_pass == CustomPass::SHADOW && item.material.forward_shadow) ? CustomPass::FORWARD_SHADOW : p_pass;
			YutrelCustomProgram *program = get_program(item.material, effective_pass, p_pipelines);
			if (!program) {
				item.pipeline = RID();
				continue;
			}
			table = &program->pipelines;
			DrawSets *sets = shader_sets.getptr(program->shader);
			if (!sets) {
				DrawSets custom;
				custom.shader = program->shader;
				LocalVector<RD::Uniform> frame(p_bindings.frame);
				if (effective_pass == CustomPass::FORWARD_SHADOW) {
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 8, material_bridge->get_linear_clamp_sampler()));
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, material_bridge->get_material_sampler()));
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, material_bridge->get_point_clamp_sampler()));
				} else {
					frame.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, pass == TRANSPARENT ? 31 : 3, material_bridge->get_material_sampler()));
				}
				custom.frame = program->uniform_set(0, frame);
				custom.shadows = program->uniform_set(3, p_bindings.shadows);
				custom.clustered = program->uniform_set(4, p_bindings.clustered);
				if (p_bindings.rt_scene && program->reflection.active_bindings.has(2)) {
					custom.scene = p_bindings.rt_scene->get_uniform_set(program->shader, 2);
				}
				const bool missing_required =
						(program->reflection.active_bindings.has(0) && custom.frame.is_null()) ||
						(program->reflection.active_bindings.has(2) && custom.scene.is_null()) ||
						(program->reflection.active_bindings.has(3) && custom.shadows.is_null()) ||
						(program->reflection.active_bindings.has(4) && custom.clustered.is_null());
				if (missing_required) {
					custom.frame = RID();
				}
				sets = &shader_sets.insert(program->shader, custom)->value;
			}
			item.sets = *sets;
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
			item.sets.material = p_sets[item.material.id];
			if (item.sets.material.is_null()) {
				item.pipeline = RID();
				continue;
			}
		}
		resolve_draw(item, p_format, (*table)[mode][item.mirrored][item.double_sided], specialize);
	}
}

bool YutrelGeometryBatch::bind_draw(RD::DrawListID p_list, const DrawItem &p_item, RID &r_bound_pipeline, DrawSets &r_bound) {
	if (p_item.pipeline.is_null() || p_item.vertex_array.is_null() || p_item.sets.frame.is_null()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (p_item.pipeline != r_bound_pipeline) {
		rd->draw_list_bind_render_pipeline(p_list, p_item.pipeline);
		r_bound_pipeline = p_item.pipeline;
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
	rd->draw_list_bind_vertex_array(p_list, p_item.vertex_array);
	if (p_item.index_array.is_valid()) {
		rd->draw_list_bind_index_array(p_list, p_item.index_array);
	}
	return true;
}

} // namespace RendererSceneRenderImplementation
