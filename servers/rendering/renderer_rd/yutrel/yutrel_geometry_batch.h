/**************************************************************************/
/*  yutrel_geometry_batch.h                                               */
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

#pragma once

#include "yutrel_custom_material.h"
#include "yutrel_render_data.h"

namespace RendererSceneRenderImplementation {

class YutrelRayTracingScene;

class YutrelGeometryBatch {
protected:
	enum Pass {
		BASE,
		SHADOW,
		TRANSPARENT,
		OFFSCREEN,
	};
	const Pass pass;

	struct BatchMaterial {
		int id = -1;
		RID rid;
		RID custom_shader;
		uint64_t revision = 0;
		bool transparent = false;
		bool alpha_scissor = false;
		bool forward_shadow = false;
		int32_t priority = 0;
		YutrelMaterialBridge::BlendMode blend = YutrelMaterialBridge::BLEND_MIX;
	};

	struct DrawSets {
		RID shader;
		RID frame;
		RID material;
		RID scene;
		RID shadows;
		RID clustered;
	};

	struct PassBindings {
		DrawSets builtin;
		LocalVector<RD::Uniform> frame;
		LocalVector<RD::Uniform> shadows;
		LocalVector<RD::Uniform> clustered;
		YutrelRayTracingScene *rt_scene = nullptr;
	};

	struct DrawItem {
		DrawSets sets;
		uint32_t instance_id = 0;
		uint32_t view_id = 0;
		uint32_t primitive_count = 0;
		float distance = 0;
		BatchMaterial material;
		void *surface = nullptr;
		bool mirrored = false;
		bool double_sided = false;
		RID vertex_array;
		RID index_array;
		RID pipeline;
	};

	struct ByPipelineAndMaterial {
		bool operator()(const DrawItem &a, const DrawItem &b) const {
			if (a.sets.shader != b.sets.shader) {
				return a.sets.shader < b.sets.shader;
			}
			if (a.pipeline != b.pipeline) {
				return a.pipeline.get_id() < b.pipeline.get_id();
			}
			if (a.sets.material != b.sets.material) {
				return a.sets.material < b.sets.material;
			}
			return a.instance_id < b.instance_id;
		}
	};

	struct PipelineSortKey {
		uint64_t shader_id = 0;
		uint64_t pipeline_id = 0;
		uint64_t material_id = 0;
		uint64_t vertex_array_id = 0;
		uint32_t instance_id = 0;
		uint32_t draw_index = 0;
		uint8_t cull_key = 0;
	};

	struct ByPipelineSortKey {
		bool operator()(const PipelineSortKey &a, const PipelineSortKey &b) const {
			if (a.shader_id != b.shader_id) {
				return a.shader_id < b.shader_id;
			}
			if (a.pipeline_id != b.pipeline_id) {
				return a.pipeline_id < b.pipeline_id;
			}
			if (a.material_id != b.material_id) {
				return a.material_id < b.material_id;
			}
			if (a.cull_key != b.cull_key) {
				return a.cull_key < b.cull_key;
			}
			if (a.vertex_array_id != b.vertex_array_id) {
				return a.vertex_array_id < b.vertex_array_id;
			}
			return a.instance_id < b.instance_id;
		}
	};

	struct BoundDynamicCull {
		int8_t cull_mode = -1;
		int8_t front_face = -1;
	};

	static constexpr uint32_t SURFACE_VERTEX_CACHE_SIZE = 512;
	static constexpr uint32_t LOCAL_PIPELINE_CACHE_SIZE = 64;

	struct SurfaceVertexCacheEntry {
		void *surface = nullptr;
		uint64_t mask = 0;
		RID vertex_array;
		RD::VertexFormatID vertex_format = RD::INVALID_FORMAT_ID;
		uint32_t generation = 0;
	};

	struct LocalPipelineCacheEntry {
		PipelineCacheRD *cache = nullptr;
		RD::VertexFormatID vertex_format = RD::INVALID_FORMAT_ID;
		RID pipeline;
		uint32_t generation = 0;
		bool specialize = false;
	};

	YutrelShaderProgram shader;
	using PipelineTable = PipelineCacheRD[YutrelMaterialBridge::BLEND_MODE_COUNT];
	PipelineTable pipelines;
	HashMap<Pair<RID, int>, YutrelCustomProgram *> custom_programs;
	HashMap<RID, YutrelCustomMaterialData> custom_materials;
	YutrelMaterialBridge *material_bridge = nullptr;
	void clear_programs();
	YutrelCustomProgram *get_program(const BatchMaterial &p_material, CustomPass p_pass, PipelineTable &p_pipelines);
	void resolve_pass(RD::FramebufferFormatID p_format, CustomPass p_pass, PipelineTable &p_pipelines, const PassBindings &p_bindings, const LocalVector<RID> &p_sets, bool p_scissor = true);
	PassBindings geometry_bindings(RID p_shader, RID p_frame, RID p_view_buffer = RID()) const;
	YutrelStorageBuffer instance_buffer;
	YutrelStorageBuffer material_buffer;
	LocalVector<DrawItem> draws;
	LocalVector<YutrelInstanceData> instances;
	LocalVector<YutrelMaterialData> materials;
	LocalVector<RID> material_sets;
	LocalVector<YutrelMaterialBridge::Bindings> material_bindings; // Rebuild offscreen sets after a shader change.
	LocalVector<RID> material_albedos; // Depth-only descriptors use white for solid surfaces.
	HashMap<RID, BatchMaterial> material_indices;
	RID last_material_rid;
	BatchMaterial last_material_entry;
	bool has_last_material = false;
	RID last_mesh_rid;
	void *const *last_mesh_surfaces = nullptr;
	uint32_t last_mesh_surface_count = 0;
	LocalVector<PipelineSortKey> pipeline_sort_keys;
	LocalVector<SurfaceVertexCacheEntry> surface_vertex_cache;
	LocalVector<LocalPipelineCacheEntry> local_pipeline_cache;
	uint32_t resolve_cache_generation = 0;
	uint32_t visible_shading_models = 0;

	explicit YutrelGeometryBatch(Pass p_pass) : pass(p_pass) {}
	bool upload_geometry();
	bool prepare_shader(YutrelShaderProgram &r_shader, PipelineTable &r_pipelines, const char *p_path, bool p_variable_path = false);
	static void setup_pipeline(PipelineCacheRD &r_pipeline, RID p_shader, const RD::PipelineDepthStencilState &p_depth, const RD::PipelineColorBlendState &p_blend);
	BatchMaterial resolve_material(RID p_material, YutrelMaterialBridge &p_bridge, YutrelGeometryBatch *p_transparent);
	void add_geometry(const RenderGeometryInstanceBase &p_instance, bool p_camera_mirrored, YutrelMaterialBridge &p_bridge,
			YutrelGeometryBatch *p_transparent = nullptr, const Vector3 &p_camera_position = {}, const Vector3 &p_camera_forward = {}, const Transform3D *p_prev_transform = nullptr, uint32_t p_view_id = 0,
			const Basis *p_normal_basis = nullptr, const real_t *p_determinant = nullptr);
	bool bind_draw(RD::DrawListID p_list, const DrawItem &p_item, RID &r_bound_pipeline, DrawSets &r_bound, RID &r_bound_vertex_array, RID &r_bound_index_array, BoundDynamicCull &r_bound_cull);
	void sort_pipeline_range(uint32_t p_begin, uint32_t p_end, LocalVector<PipelineSortKey> &r_keys) const;

	template <typename T>
	void draw_range(RD::DrawListID p_list, uint32_t p_begin, uint32_t p_end, T &r_constants, RenderingServerTypes::RenderInfo *p_render_info = nullptr) {
		RD *rd = RD::get_singleton();
		RID bound_pipeline;
		DrawSets bound_sets;
		RID bound_vertex_array;
		RID bound_index_array;
		BoundDynamicCull bound_cull;
		int *info = p_render_info ? p_render_info->info[pass == SHADOW ? RSE::VIEWPORT_RENDER_INFO_TYPE_SHADOW : RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE] : nullptr;
		const DrawItem *draw_ptr = draws.ptr();
		for (uint32_t i = p_begin; i < p_end; i++) {
			const DrawItem &item = draw_ptr[i];
			if (bind_draw(p_list, item, bound_pipeline, bound_sets, bound_vertex_array, bound_index_array, bound_cull)) {
				r_constants.draw_id = item.instance_id;
				rd->draw_list_set_push_constant(p_list, &r_constants, sizeof(T));
				rd->draw_list_draw(p_list, item.index_array.is_valid());
				if (info) {
					info[RSE::VIEWPORT_RENDER_INFO_OBJECTS_IN_FRAME] += 1;
					info[RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += int(item.primitive_count);
					info[RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME] += 1;
				}
			}
		}
	}

	template <typename KeyT, typename ConstT>
	void draw_ordered(RD::DrawListID p_list, const LocalVector<KeyT> &p_order, ConstT &r_constants, RenderingServerTypes::RenderInfo *p_render_info = nullptr) {
		RD *rd = RD::get_singleton();
		RID bound_pipeline;
		DrawSets bound_sets;
		RID bound_vertex_array;
		RID bound_index_array;
		BoundDynamicCull bound_cull;
		int *info = p_render_info ? p_render_info->info[pass == SHADOW ? RSE::VIEWPORT_RENDER_INFO_TYPE_SHADOW : RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE] : nullptr;
		const DrawItem *draw_ptr = draws.ptr();
		const KeyT *order_ptr = p_order.ptr();
		const uint32_t count = p_order.size();
		for (uint32_t i = 0; i < count; i++) {
			const DrawItem &item = draw_ptr[order_ptr[i].draw_index];
			if (bind_draw(p_list, item, bound_pipeline, bound_sets, bound_vertex_array, bound_index_array, bound_cull)) {
				r_constants.draw_id = item.instance_id;
				rd->draw_list_set_push_constant(p_list, &r_constants, sizeof(ConstT));
				rd->draw_list_draw(p_list, item.index_array.is_valid());
				if (info) {
					info[RSE::VIEWPORT_RENDER_INFO_OBJECTS_IN_FRAME] += 1;
					info[RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += int(item.primitive_count);
					info[RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME] += 1;
				}
			}
		}
	}

public:
	~YutrelGeometryBatch();
	bool prepare();
	void clear();
#ifdef TOOLS_ENABLED
	uint64_t get_render_hash(uint64_t p_hash) const;
#endif
	bool has_draws() const { return !draws.is_empty(); }
	bool has_custom_materials() const { return !custom_materials.is_empty(); }
	uint32_t get_visible_shading_models() const { return visible_shading_models; }
	uint32_t get_max_material_textures() const {
		uint32_t max_textures = YutrelMaterialBridge::TEXTURE_COUNT;
		for (const KeyValue<RID, YutrelCustomMaterialData> &entry : custom_materials) {
			max_textures = MAX(max_textures, uint32_t(entry.value.custom_textures.size()));
		}
		return max_textures;
	}
};

} // namespace RendererSceneRenderImplementation
