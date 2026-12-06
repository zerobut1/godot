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

namespace RendererSceneRenderImplementation {

ForwardPass::~ForwardPass() {
	for (const auto &entry : custom_programs) {
		memdelete(entry.value);
	}
	custom_programs.clear();
	if (fallback_sh.is_valid() && RD::get_singleton()) {
		RD::get_singleton()->free_rid(fallback_sh);
	}
}

void ForwardPass::clear() {
	for (auto it = custom_programs.begin(); it;) {
		const auto entry = it;
		++it;
		if (!entry->value || YutrelShaderRegistry::get_version(entry->key.first) != entry->value->version) {
			if (entry->value) {
				memdelete(entry->value);
			}
			custom_programs.remove(entry);
		}
	}
	for (auto &kv : shader_param_pools) {
		kv.value.bytes.clear();
		kv.value.count = 0;
	}
	prepass_draws.clear();
	opaque_draws.clear();
	transparent_draws.clear();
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
	if (data.base_type != RSE::INSTANCE_MESH || data.skeleton.is_valid()) {
		return;
	}
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *const *surfaces = nullptr;
	uint32_t surface_count = 0;
	if (!meshes->mesh_get_surfaces_if_rigid(data.base, surfaces, surface_count)) {
		return;
	}
	const real_t determinant = p_determinant ? *p_determinant : p_instance.transform.basis.determinant();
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

			CachedForwardMaterial cached;
			if (has_last_resolved && mat_rid == last_resolved_rid) {
				cached = last_resolved_entry;
			} else if (const CachedForwardMaterial *existing = resolved_materials.getptr(mat_rid)) {
				cached = *existing;
				last_resolved_rid = mat_rid;
				last_resolved_entry = cached;
				has_last_resolved = true;
			} else {
				YutrelMaterialBridge::Material material;
				if (p_material_bridge.get_material(mat_rid, material, true, false)) {
					cached.valid = true;
					cached.next_pass = material.next_pass;
					if (material.is_forward()) {
						cached.mat_id = materials.size();
						cached.custom_shader = material.custom_shader_rid;
						cached.revision = material.revision;
						cached.priority = material.render_priority;
						cached.prepass_enabled = material.render_config.prepass.enabled;
						cached.forward_enabled = material.render_config.forward.enabled;
						cached.forward_transparent = material.render_config.queue == YutrelForwardQueue::TRANSPARENT;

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
								const uint32_t packed = tex.is_rd_texture
										? p_material_bridge.resolve_bindless_rd_texture(tex.texture_rid, tex.is_normal_hint)
										: p_material_bridge.resolve_bindless_texture(tex.texture_rid, tex.srgb, tex.is_normal_hint, &tex.name);
								memcpy(dst + tex.param_offset, &packed, sizeof(uint32_t));
							}
						}

						YutrelRasterMaterialData raster_mat;
						raster_mat.param_index = param_index;
						raster_mat.flags = material.data.flags;
						raster_mat.alpha_scissor_threshold = material.data.alpha_scissor_threshold;
						raster_mat.blend_mode = uint32_t(material.blend_mode);
						materials.push_back(raster_mat);
						custom_materials.insert(mat_rid, material);
					}
				}
				resolved_materials.insert(mat_rid, cached);
				last_resolved_rid = mat_rid;
				last_resolved_entry = cached;
				has_last_resolved = true;
			}
			if (!cached.valid) {
				break;
			}
			const RID next_rid = cached.next_pass;
			if (cached.mat_id < 0) {
				mat_rid = next_rid;
				continue;
			}

			if (!gpu_instance_ready) {
				gpu_instance.set_transform(p_instance.transform, p_normal_basis ? *p_normal_basis : p_instance.transform.basis.inverse().transposed());
				if (&p_prev_transform == &p_instance.transform) {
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
			const Vector3 world_center = p_instance.transform.xform(surface_aabb.get_center());
			item.distance = (p_camera_position - world_center).dot(p_camera_forward);
			item.mirrored = mirrored;
			item.surface = surface;
			item.index_array = meshes->mesh_surface_get_index_array(surface, 0);

			if (cached.prepass_enabled) {
				prepass_draws.push_back(item);
			}
			if (cached.forward_enabled) {
				if (cached.forward_transparent) {
					transparent_draws.push_back(item);
				} else {
					opaque_draws.push_back(item);
				}
			}

			mat_rid = next_rid;
		}
	}
}

YutrelCustomProgram *ForwardPass::_get_program(RID p_shader_rid, RID p_material_rid, CustomPass p_pass) {
	const Pair<RID, int> key(p_shader_rid, int(p_pass));
	const uint64_t version = custom_materials[p_material_rid].custom_shader_version;
	if (YutrelCustomProgram **cached = custom_programs.getptr(key); cached && *cached && (*cached)->version == version) {
		return (*cached)->shader.is_valid() ? *cached : nullptr;
	}
	YutrelShaderSource source;
	if (!YutrelShaderRegistry::get(p_shader_rid, source) || source.version != version) {
		return nullptr;
	}
	if (YutrelCustomProgram **cached = custom_programs.getptr(key); cached && *cached) {
		memdelete(*cached);
		*cached = nullptr;
	}
	YutrelCustomProgram *program = memnew(YutrelCustomProgram);
	custom_programs[key] = program;
	if (!program->compile(source, p_pass, p_shader_rid)) {
		return nullptr;
	}
	return program;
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

void ForwardPass::_resolve_draws(LocalVector<DrawItem> &r_draws, RD::FramebufferFormatID p_fb_format, CustomPass p_pass,
		const LocalVector<RD::Uniform> &p_frame_uniforms, YutrelMaterialBridge &p_bridge,
		bool p_is_prepass, uint32_t p_color_attachments, bool p_transparent_reactive) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	RD *rd = RD::get_singleton();
	struct CachedShaderState {
		RID frame_set;
		RID material_set;
		uint64_t vertex_mask = 0;
	};
	HashMap<RID, CachedShaderState> shader_states;

	for (DrawItem &item : r_draws) {
		YutrelCustomProgram *program = _get_program(item.custom_shader, item.material_rid, p_pass);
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
			state.vertex_mask = rd->shader_get_vertex_input_attribute_mask(program->shader);
			cached_shader = &shader_states.insert(program->shader, state)->value;
		}
		item.frame_set = cached_shader->frame_set;
		item.material_set = cached_shader->material_set;
		if ((program->reflection.active_bindings.has(0) && item.frame_set.is_null()) ||
				(program->reflection.active_bindings.has(1) && item.material_set.is_null())) {
			item.pipeline = RID();
			continue;
		}

		RD::VertexFormatID vertex_format;
		meshes->mesh_surface_get_vertex_arrays_and_format(item.surface, cached_shader->vertex_mask, false, false, item.vertex_array, vertex_format);

		const YutrelShaderRenderConfig &cfg = custom_materials[item.material_rid].render_config;
		const YutrelPassRenderState &state = p_is_prepass ? cfg.prepass : cfg.forward;
		item.render_state = state;
		item.pipeline = program->get_state_pipeline(vertex_format, p_fb_format, state, p_color_attachments, p_transparent_reactive);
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
	_resolve_draws(prepass_draws, fb_format, CustomPass::FORWARD_PREPASS, frame_uniforms, p_bridge, true, 6, false);
	prepass_draws.sort_custom<PrepassOrder>();

	RENDER_TIMESTAMP("Yutrel Forward Prepass");
	const YutrelScopedLabel label("Yutrel Forward Prepass", Color(0.25, 0.75, 0.85));
	const RD::DrawListID list = rd->draw_list_begin(p_targets.base_framebuffer, RD::DRAW_DEFAULT_ALL, {}, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	RID bound_pipeline;
	RID bound_frame;
	RID bound_material;
	RID bound_vertex_array;
	RID bound_index_array;
	YutrelForwardDynamicStateTracker dynamic_state;
	struct {
		uint32_t draw_id;
	} pc;
	for (const DrawItem &item : prepass_draws) {
		if (item.pipeline.is_null() || item.vertex_array.is_null()) {
			continue;
		}
		if (item.pipeline != bound_pipeline) {
			rd->draw_list_bind_render_pipeline(list, item.pipeline);
			bound_pipeline = item.pipeline;
			bound_frame = RID();
			bound_material = RID();
		}
		YutrelCustomProgram::apply_forward_dynamic_state(list, item.render_state, item.mirrored, dynamic_state);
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
		if (item.vertex_array != bound_vertex_array) {
			rd->draw_list_bind_vertex_array(list, item.vertex_array);
			bound_vertex_array = item.vertex_array;
		}
		if (item.index_array.is_valid() && item.index_array != bound_index_array) {
			rd->draw_list_bind_index_array(list, item.index_array);
			bound_index_array = item.index_array;
		}
		rd->draw_list_draw(list, item.index_array.is_valid(), 1);
		if (p_render_info) {
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME]++;
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += item.primitive_count;
		}
	}
	rd->draw_list_end();
	return true;
}

bool ForwardPass::render_opaque(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const YutrelSkyParams &p_sky, YutrelMaterialBridge &p_bridge,
		RenderingServerTypes::RenderInfo *p_render_info) {
	if (opaque_draws.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!_ensure_geometry_uploaded() || !_ensure_lights_uploaded(p_lights), false);
	RD *rd = RD::get_singleton();
	if (!p_has_ibl && fallback_sh.is_null()) {
		fallback_sh = rd->storage_buffer_create(9 * 4 * sizeof(float));
		ERR_FAIL_COND_V(fallback_sh.is_null(), false);
		rd->set_resource_name(fallback_sh, "Yutrel Forward Empty SH");
	}
	using TextureStorage = RendererRD::TextureStorage;
	const RID cube = p_has_ibl ? p_ibl.get_prefilter_cubemap() : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID shadow_mask = p_targets.primary_shadow_mask.is_valid() ? p_targets.primary_shadow_mask : p_bridge.get_white_texture();
	const RID depth_copy = p_targets.scene_depth_copy.is_valid() ? p_targets.scene_depth_copy : p_bridge.get_white_texture();
	const RID prepass_aux = p_targets.gbuffer_d.is_valid() ? p_targets.gbuffer_d : p_bridge.get_white_texture();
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
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, p_has_ibl ? p_ibl.get_sh_buffer() : fallback_sh),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, p_bridge.get_material_sampler()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, p_bridge.get_point_clamp_sampler()),
	};

	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(p_targets.forward_framebuffer);
	_resolve_draws(opaque_draws, fb_format, CustomPass::FORWARD, frame_uniforms, p_bridge, false, 1, false);
	opaque_draws.sort_custom<OpaqueOrder>();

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

	RENDER_TIMESTAMP("Yutrel Custom Forward");
	const YutrelScopedLabel label("Yutrel Custom Forward", Color(0.95, 0.55, 0.25));
	const RD::DrawListID list = rd->draw_list_begin(p_targets.forward_framebuffer, RD::DRAW_DEFAULT_ALL, {}, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::OPAQUE_PASS);
	RID bound_pipeline;
	RID bound_frame;
	RID bound_material;
	RID bound_vertex_array;
	RID bound_index_array;
	YutrelForwardDynamicStateTracker dynamic_state;
	for (const DrawItem &item : opaque_draws) {
		if (item.pipeline.is_null() || item.vertex_array.is_null()) {
			continue;
		}
		if (item.pipeline != bound_pipeline) {
			rd->draw_list_bind_render_pipeline(list, item.pipeline);
			bound_pipeline = item.pipeline;
			bound_frame = RID();
			bound_material = RID();
		}
		YutrelCustomProgram::apply_forward_dynamic_state(list, item.render_state, item.mirrored, dynamic_state);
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
		if (item.vertex_array != bound_vertex_array) {
			rd->draw_list_bind_vertex_array(list, item.vertex_array);
			bound_vertex_array = item.vertex_array;
		}
		if (item.index_array.is_valid() && item.index_array != bound_index_array) {
			rd->draw_list_bind_index_array(list, item.index_array);
			bound_index_array = item.index_array;
		}
		rd->draw_list_draw(list, item.index_array.is_valid(), 1);
		if (p_render_info) {
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME]++;
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += item.primitive_count;
		}
	}
	rd->draw_list_end();
	return true;
}

bool ForwardPass::render_transparent(const YutrelPipelineTargets &p_targets, RID p_frame_buffer, const LocalVector<DirectionalLightItem> &p_lights,
		RID p_dfg_lut, const IBLPass &p_ibl, bool p_has_ibl, const YutrelSkyParams &p_sky, YutrelMaterialBridge &p_bridge,
		bool p_clear_reactive, RenderingServerTypes::RenderInfo *p_render_info) {
	if (transparent_draws.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!_ensure_geometry_uploaded() || !_ensure_lights_uploaded(p_lights), false);
	RD *rd = RD::get_singleton();
	if (!p_has_ibl && fallback_sh.is_null()) {
		fallback_sh = rd->storage_buffer_create(9 * 4 * sizeof(float));
		ERR_FAIL_COND_V(fallback_sh.is_null(), false);
		rd->set_resource_name(fallback_sh, "Yutrel Forward Empty SH");
	}
	using TextureStorage = RendererRD::TextureStorage;
	const RID cube = p_has_ibl ? p_ibl.get_prefilter_cubemap() : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_CUBEMAP_BLACK);
	const RID shadow_mask = p_targets.primary_shadow_mask.is_valid() ? p_targets.primary_shadow_mask : p_bridge.get_white_texture();
	const RID depth_copy = p_targets.scene_depth_copy.is_valid() ? p_targets.scene_depth_copy : p_bridge.get_white_texture();
	const RID prepass_aux = p_targets.gbuffer_d.is_valid() ? p_targets.gbuffer_d : p_bridge.get_white_texture();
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
		Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, p_has_ibl ? p_ibl.get_sh_buffer() : fallback_sh),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 12, p_bridge.get_material_sampler()),
		Uniform(RD::UNIFORM_TYPE_SAMPLER, 13, p_bridge.get_point_clamp_sampler()),
	};

	const RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache(p_targets.scene_color, p_targets.reactive_mask, p_targets.scene_depth);
	ERR_FAIL_COND_V(framebuffer.is_null(), false);
	const RD::FramebufferFormatID fb_format = rd->framebuffer_get_format(framebuffer);
	_resolve_draws(transparent_draws, fb_format, CustomPass::FORWARD_TRANSPARENT, frame_uniforms, p_bridge, false, 2, true);
	transparent_draws.sort_custom<TransparentOrder>();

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

	RENDER_TIMESTAMP("Yutrel Custom Forward Transparent");
	const YutrelScopedLabel label("Yutrel Custom Forward Transparent", Color(0.95, 0.7, 0.35));
	const BitField<RD::DrawFlags> flags = p_clear_reactive ? RD::DRAW_CLEAR_COLOR_1 : RD::DRAW_DEFAULT_ALL;
	const Vector<Color> clear_colors = p_clear_reactive ? Vector<Color>{ Color(), Color(0, 0, 0, 0) } : Vector<Color>();
	const RD::DrawListID list = rd->draw_list_begin(framebuffer, flags, clear_colors, 0.0f, 0, p_targets.region, RDD::BreadcrumbMarker::TRANSPARENT_PASS);
	RID bound_pipeline;
	RID bound_frame;
	RID bound_material;
	RID bound_vertex_array;
	RID bound_index_array;
	YutrelForwardDynamicStateTracker dynamic_state;
	for (const DrawItem &item : transparent_draws) {
		if (item.pipeline.is_null() || item.vertex_array.is_null()) {
			continue;
		}
		if (item.pipeline != bound_pipeline) {
			rd->draw_list_bind_render_pipeline(list, item.pipeline);
			bound_pipeline = item.pipeline;
			bound_frame = RID();
			bound_material = RID();
		}
		YutrelCustomProgram::apply_forward_dynamic_state(list, item.render_state, item.mirrored, dynamic_state);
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
		if (item.vertex_array != bound_vertex_array) {
			rd->draw_list_bind_vertex_array(list, item.vertex_array);
			bound_vertex_array = item.vertex_array;
		}
		if (item.index_array.is_valid() && item.index_array != bound_index_array) {
			rd->draw_list_bind_index_array(list, item.index_array);
			bound_index_array = item.index_array;
		}
		rd->draw_list_draw(list, item.index_array.is_valid(), 1);
		if (p_render_info) {
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME]++;
			p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += item.primitive_count;
		}
	}
	rd->draw_list_end();
	return true;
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
	hash_draws(transparent_draws);
	return p_hash;
}
#endif

} // namespace RendererSceneRenderImplementation
