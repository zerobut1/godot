/**************************************************************************/
/*  ray_tracing_scene.h                                                   */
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

#include "material_system.h"
#include "rd_helpers.h"
#include "scene_snapshot.h"

class RenderDataRD;

namespace yutrel {

class SkinningPass;
class GeometryPool;

struct RTVertex {
	float position[3];
	float u;
	float normal[3];
	float v;
	float tangent[4];
	float color[4];
};
static_assert(sizeof(RTVertex) == 64);

struct RTInstance {
	float model[3][4];
	float normal[3][4];
	uint32_t first_surface;
	uint32_t surface_count;
	uint32_t flags;
	uint32_t padding;
};
static_assert(sizeof(RTInstance) == 112);

struct RTSurface {
	// Shared with rt_scene_core.slang and the Luisa path tracer.
	static constexpr uint32_t SKIP = 1u;
	static constexpr uint32_t DYNAMIC = 2u;
	static constexpr uint32_t SUBSURFACE = 4u;

	uint32_t vertex_offset;
	uint32_t index_offset;
	uint32_t material_id;
	uint32_t flags;
};
static_assert(sizeof(RTSurface) == 16);

struct RTMaterialTextures {
	uint32_t slots[MaterialSystem::TEXTURE_COUNT];
	uint32_t padding[2];
};
static_assert(sizeof(RTMaterialTextures) == 32);

// FNV-1a over initialized, padding-free GPU records and individual scalar fields.
inline uint64_t rt_hash_bytes(uint64_t p_hash, const void *p_data, size_t p_size) {
	const uint8_t *bytes = static_cast<const uint8_t *>(p_data);
	for (size_t i = 0; i < p_size; i++) {
		p_hash = (p_hash ^ bytes[i]) * UINT64_C(1099511628211);
	}
	return p_hash;
}

// Hash the same ordered geometry on the RT decoder and CPU fallback paths.
struct RTGeometryHash {
	uint64_t lo = UINT64_C(14695981039346656037);
	uint64_t hi = UINT64_C(0x9e3779b97f4a7c15);

	void append(const uint8_t *p_bytes, size_t p_size) {
		lo = rt_hash_bytes(lo, p_bytes, p_size);
		hi = hash64_murmur3_64(rt_hash_bytes(hi, p_bytes, p_size), p_size);
	}
	RTGeometryHash() = default;
	explicit RTGeometryHash(uint32_t p_triangle_count);
	void add_position(const Vector3 &p_position);
};

class RayTracingScene {
	struct MeshEntry;
	struct InstanceUpdate;
	struct Scratch;
	Scratch *scratch = nullptr; // Shared by all worlds on the render thread.
	struct DynamicBLAS {
		RID blas;
		RID mesh_rid;
		uint64_t mesh_version = 0;
		RID rt_vertex_pool;
		uint64_t built_pose_revision = 0;
		LocalVector<uint32_t> surface_rt_offsets;
		LocalVector<uint8_t> surface_opaque_flags;
		bool built = false;
	};
	SkinningPass *skinning_pass = nullptr;
	GeometryPool *geometry_pool = nullptr;
	HashMap<RID, MeshEntry *> meshes;
	HashMap<RID, uint64_t> mesh_versions;
	HashMap<const RenderGeometryInstanceBase *, DynamicBLAS> dynamic_blases;
	LocalVector<RID> deleted_meshes;
	struct ShaderSet {
		RID shader;
		uint32_t set_index;
		RID set;
	};

	struct ScenarioState {
		struct ArenaOffset {
			uint32_t vertex = 0;
			uint32_t index = 0;
		};
		struct FastCheckEntry {
			const RenderGeometryInstanceBase *geometry = nullptr;
			RID base;
			RID skeleton;
			RID mesh_instance;
			RID material_override;
			uint64_t multimesh_version = 0;
			uint64_t skeleton_version = 0;
			uint64_t blend_weights_version = 0;
			uint32_t surface_materials_offset = 0;
			uint32_t surface_materials_count = 0;
			uint32_t layer_mask = 0;
			uint32_t flags = 0;
			Transform3D transform;
		};

		using InstanceKey = Pair<uint64_t, uint32_t>; // (uintptr_t(geometry), sub_index)
		static InstanceKey make_instance_key(const RenderGeometryInstanceBase *p_geometry, uint32_t p_sub_index) {
			return InstanceKey(uint64_t(uintptr_t(p_geometry)), p_sub_index);
		}

		HashMap<InstanceKey, uint32_t> geometry_to_slot;
		HashMap<const RenderGeometryInstanceBase *, uint32_t> geometry_max_sub;
		LocalVector<uint32_t> free_slots;
		SceneSnapshot snapshot;
		uint32_t last_layer_mask = 0;
		uint64_t last_update_frame = UINT64_MAX;
		uint64_t last_material_revision = 0;
		uint32_t fast_check_scenario_size = 0;
		bool fast_check_valid = false;
		LocalVector<FastCheckEntry> fast_check;
		LocalVector<RID> fast_check_surface_materials;
		LocalVector<RD::AccelerationStructureInstance> cached_builds;
		LocalVector<RTInstance> cached_slot_records;
		uint32_t tlas_updates = 0;
		uint32_t reset_generation = 0;
		bool initialized = false;
		bool scene_invalidated = true;
		RID scenario;
		uint64_t last_seen_frame = 0;
		LocalVector<Pair<RID, uint64_t>> arena_mesh_versions;
		HashMap<RID, ArenaOffset> arena_offsets;
		LocalVector<RID> textures;
		uint64_t textures_revision = 1;
		DynamicStorageBuffer vertices, indices, instances, surfaces, materials, material_textures;
		RID last_dynamic_vertices_buffer;
		RID tlas;
		uint32_t capacity = 0;
		bool tables_valid = false;
		LocalVector<ShaderSet> shader_sets;

		void free_sets();
		~ScenarioState();
	};

public:
	using WorldKey = Pair<uint64_t, uint32_t>;
	// Mixed meshes additionally filter individual surfaces.
	static constexpr uint32_t MASK_SHADOW = 1u;
	static constexpr uint32_t MASK_SURFACE = 2u;
	static constexpr uint32_t MASK_TRANSLUCENT = 4u;
	static constexpr uint32_t MASK_SUBSURFACE = 8u;

private:
	HashMap<WorldKey, ScenarioState *> scenarios;
	ScenarioState *active_scenario = nullptr;

	ScenarioState &_get_or_create_scenario(const WorldKey &p_key, RID p_scenario);
	void _invalidate_all_scenarios();
	void _mark_mesh_deleted(RID p_mesh);
	bool _collect_changes(const ScenarioState &p_state, RID p_scenario, uint32_t p_layer_mask, uint64_t p_material_revision);
	bool _update_changed(ScenarioState &r_state);
	void _record_fast_check(ScenarioState &r_state, RID p_scenario, uint64_t p_material_revision) const;
	bool _update_arena(ScenarioState &r_state, Span<RID> p_meshes);
	void _free_mesh(RID p_mesh);

public:
	struct MeshGeometryView {
		struct Surface {
			int mesh_surface = 0;
			uint32_t first_index = 0;
			uint32_t index_count = 0;
			uint64_t geometry_hash_lo = 0;
			uint64_t geometry_hash_hi = 0;
			uint32_t first_vertex = 0;
			uint32_t vertex_count = 0;
		};
		Span<const Surface> surfaces;
		Span<const RTVertex> vertices;
		Span<const uint32_t> indices;
	};

	// Borrowed until the next scene update. Empty surfaces are a valid cached result.
	bool get_mesh_geometry(RID p_mesh, MeshGeometryView &r_view) const;
	static constexpr uint32_t MAX_TEXTURES = 2048;

	static bool is_supported(uint32_t p_pass_textures);
	static RID get_scenario(const RenderDataRD &p_data);
	static WorldKey get_world_key(const RenderDataRD &p_data);

	RayTracingScene() = default;
	RayTracingScene(const RayTracingScene &) = delete;
	RayTracingScene &operator=(const RayTracingScene &) = delete;
	~RayTracingScene();

	void set_skinning_pass(SkinningPass *p_skinning_pass, GeometryPool *p_geometry_pool) {
		skinning_pass = p_skinning_pass;
		geometry_pool = p_geometry_pool;
	}
	void on_dynamic_rt_pool_will_reallocate();
	static void on_dynamic_rt_pool_will_reallocate_cb(void *p_userdata);

	// Compute passes bind the scene at set 1. Forward geometry uses set 2.
	bool update(const RenderDataRD &p_data, MaterialSystem &p_bridge);
	void prune_destroyed(const WorldKey *p_keep = nullptr);
	void notify_geometry_freed(const RenderGeometryInstanceBase *p_geometry);
	void notify_rd_texture_replaced(RID p_old_texture, RID p_new_texture);
	RID get_uniform_set(RID p_shader, uint32_t p_set_index = 1);
	struct ExportView {
		RID tlas;
		RID vertices;
		RID dynamic_vertices;
		RID indices;
		RID instances;
		RID surfaces;
		RID materials;
		RID material_textures;
		Span<const RID> textures;
		uint64_t scene_hash = 0;
		uint64_t textures_revision = 0;
	};

	bool get_export_view(ExportView &r_view) const;
	const SceneSnapshot &get_snapshot() const;
	uint64_t get_scene_hash() const { return active_scenario ? active_scenario->snapshot.scene_hash : 0; }
	RID get_tlas() const { return active_scenario ? active_scenario->tlas : RID(); }
	bool has_tlas() const { return active_scenario && active_scenario->snapshot.has_tlas(); }
};

} // namespace yutrel
