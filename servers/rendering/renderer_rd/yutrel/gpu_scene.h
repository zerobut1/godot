/**************************************************************************/
/*  gpu_scene.h                                                           */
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

#include "geometry_pool.h"
#include "gpu_types.h"
#include "material_types.h"
#include "passes/particle_pass.h"
#include "rd_helpers.h"

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/pair.h"

class RenderGeometryInstanceBase;

namespace yutrel {

class MaterialSystem;
class SkinningPass;

struct alignas(16) GPUDrawRecord {
	float local_aabb_center[3] = {};
	uint32_t first_index = 0;
	float local_aabb_extent[3] = {};
	uint32_t index_count = 0;
	int32_t vertex_offset = 0;
	uint32_t shader_index = 0;
	uint32_t flags = 0; // bits 0..1 = base_cull_key, bit 2 = alpha_scissor, bit 3 = shadow_double_sided, bit 4 = custom_vertex
	int32_t prev_vertex_offset = 0;
};

static_assert(sizeof(GPUDrawRecord) == 48);
static_assert(alignof(GPUDrawRecord) == 16);

// Persistent GPU scene for GPU-Driven Deferred Opaque/Masked rendering.
// Maintains persistent per-surface GPU instance/draw slots, per-shader MaterialParams SSBOs,
// split-stream Mega-Buffer geometry via GeometryPool, and per-view GPU frustum culling
// + indirect draw bucket compaction.
class GPUScene {
public:
	static constexpr uint32_t INITIAL_SLOT_CAPACITY = 4096;
	static constexpr uint32_t INDIRECT_CMD_SIZE = 20; // sizeof(VkDrawIndexedIndirectCommand)

	struct ActiveBucket {
		uint32_t bucket_id = 0;
		uint32_t cmd_offset_bytes = 0;
		uint32_t count_offset_bytes = 0;
		uint32_t max_draw_count = 0;
		uint32_t shader_index = 0;
		RID custom_shader;
		uint64_t shader_version = 0;
		RID param_buffer;
		uint8_t cull_key = 0; // (mirrored ? 2 : 0) | (double_sided ? 1 : 0)
		bool alpha_scissor = false;
	};

	struct InstanceSyncState {
		uint64_t structural_version = 1;
		uint64_t transform_version = 1;
		void *record = nullptr;
	};

	struct TransparentRun {
		uint32_t first_cmd = 0;
		uint32_t cmd_count = 0;
		uint32_t shader_index = 0;
		RID custom_shader;
		uint64_t shader_version = 0;
		RID param_buffer;
		uint8_t blend_bucket = 0; // 0 = MIX/ADD (premultiplied), 1 = SUB, 2 = MUL
	};

	struct ShadowCascadeView {
		Projection vp;
		bool mirrored = false;
	};

	struct CullHZBParams {
		RID furthest_hzb;
		Size2i hzb_size;
		Size2i view_size;
		uint32_t mip_count = 0;
		Projection vp;

		bool is_valid() const {
			return furthest_hzb.is_valid() && hzb_size.x > 0 && hzb_size.y > 0 && view_size.x > 0 && view_size.y > 0 && mip_count > 0;
		}
	};

private:
	struct DeferredSlotFree {
		uint32_t slot = 0;
		uint64_t free_frame = 0;
	};

	struct ShaderEntry {
		RID shader_rid;
		uint64_t shader_version = 0;
		uint32_t param_stride = 0;
		uint32_t param_count = 0;
		LocalVector<uint32_t> free_param_indices;
		LocalVector<DeferredSlotFree> deferred_free_params;
		LocalVector<uint8_t> param_bytes;
		DynamicStorageBuffer param_buffer;
		bool dirty = false;
	};

	struct MaterialEntry {
		uint32_t material_id = UINT32_MAX;
		uint32_t shader_index = UINT32_MAX;
		uint32_t param_index = UINT32_MAX;
		uint64_t revision = 0;
		uint64_t shader_version = 0;
		uint32_t possible_shading_models = 0;
		uint32_t structural_flags = 0; // bit 0 = alpha_scissor, bit 1 = double_sided, bit 2 = cull_front, bit 3 = custom_vertex
		int32_t priority = 0;
		uint8_t blend_mode = 0;
		bool valid = false;
		bool is_opaque_deferred = false;
		bool is_transparent = false;
		bool is_forward = false;
		bool is_forward_opaque_shadow = false;
		bool is_forward_custom_shadow = false;
		bool cast_shadow = true;
	};

	struct SurfaceSlot {
		uint32_t slot_id = 0;
		uint32_t material_id = 0;
		uint32_t shader_index = 0;
		uint32_t flags = 0; // bits 0..1 = base_cull_key, bit 2 = alpha_scissor, bit 3 = shadow_double_sided, bit 4 = custom_vertex
		uint32_t primitive_count = 0;
		uint32_t surface_index = 0;
		uint32_t sub_instance = 0;
		int32_t priority = 0;
		uint8_t blend_bucket = 0;
		bool is_transparent = false;
		bool is_shadow_only = false;
		bool cast_shadow = true;
		bool mirrored = false;
		Vector3 world_aabb_center;
		GPUDrawRecord draw_record;
	};

	struct TransparentSortItem {
		int32_t priority = 0;
		float distance = 0.0f;
		uint32_t state_key = 0; // (shader_index << 2) | blend_bucket
		uint32_t slot_id = 0;
		uint32_t shader_index = 0;
		uint8_t blend_bucket = 0;
		uint64_t order_key = 0;
	};

	struct ByTransparentSortItem {
		bool operator()(const TransparentSortItem &a, const TransparentSortItem &b) const {
			if (a.priority != b.priority) {
				return a.priority < b.priority;
			}
			if (a.distance != b.distance) {
				return a.distance > b.distance;
			}
			return a.order_key < b.order_key;
		}
	};

	struct CachedOpaqueBucket {
		uint32_t shader_index = 0;
		uint32_t flags = 0;
		uint32_t count = 0;
		uint32_t surface_index = 0; // MultiMesh only, one resolved surface per winding.
	};

	struct CachedShadowBucket {
		uint32_t bucket = 0;
		uint32_t count = 0;
	};

	struct ParticleSurfaceGroup {
		RID mesh;
		uint32_t surface_index = 0;
		uint32_t material_id = 0;
		uint32_t instance_flags = 0;
		LocalVector<uint32_t> slot_ids;
	};

	struct InstanceRecord {
		const RenderGeometryInstanceBase *owner = nullptr;
		InstanceSyncState *sync = nullptr;
		RID mesh_rid;
		RID multimesh_rid;
		RID particles_rid;
		const GeometryPool::MeshEntry *mesh_entry = nullptr;
		uint64_t synced_structural_version = 0;
		uint64_t synced_transform_version = 0;
		uint64_t synced_pool_version = 0;
		uint64_t synced_mesh_mat_version = 0;
		uint64_t synced_multimesh_version = 0;
		uint64_t synced_mat_structural_version = 0;
		uint64_t motion_frame = 0;
		uint64_t shadow_seen_serial = 0;
		uint64_t synced_skin_pose_revision = 0;
		uint32_t synced_curr_ping = 0;
		uint32_t synced_prev_ping = 0;
		uint32_t synced_particle_amount = 0;
		uint32_t synced_particle_trail_divisor = 1;
		uint32_t particle_sort_id = 0;
		uint64_t particle_expanded_serial = 0;
		bool synced_particle_local_coords = false;
		Vector3 particle_emitter_center;
		LocalVector<RID> synced_particle_meshes;
		LocalVector<const GeometryPool::MeshEntry *> synced_particle_pool_meshes;
		LocalVector<uint64_t> synced_particle_pool_versions;
		LocalVector<uint64_t> synced_particle_mat_versions;
		LocalVector<Pair<RID, RID>> synced_particle_passes;
		LocalVector<Pair<RID, RID>> synced_mesh_passes;
		LocalVector<ParticleSurfaceGroup> particle_groups;
		AABB synced_dynamic_aabb;
		bool is_dynamic_skinned = false;
		bool has_motion_prev = false;
		bool mirrored = false;
		bool cast_double_sided_shadows = false;
		bool has_forward_custom_shadow = false;
		bool has_transparent_slots = false;
		uint32_t visible_shading_models = 0;
		uint32_t opaque_primitive_count = 0;
		LocalVector<SurfaceSlot> slots;
		LocalVector<uint32_t> opaque_slot_ids;
		LocalVector<CachedOpaqueBucket> opaque_bucket_counts;
		LocalVector<uint32_t> shadow_slot_ids;
		LocalVector<CachedShadowBucket> shadow_bucket_counts;
#ifdef TOOLS_ENABLED
		uint64_t cached_hash = 0;
#endif
	};

	GeometryPool geometry_pool;
	SkinningPass *skinning_pass = nullptr;
	ParticlePass *particle_pass = nullptr;
	ComputePipeline scatter_shader;
	ComputePipeline cull_shader;

	// Persistent scene GPU buffers.
	RID gpu_instances;
	RID gpu_draws;
	uint32_t slot_capacity = 0;
	uint32_t next_slot = 0;
	LocalVector<uint32_t> free_slots;
	LocalVector<DeferredSlotFree> deferred_free_slots;

	LocalVector<RasterMaterialData> cpu_materials;
	LocalVector<uint32_t> free_material_ids;
	LocalVector<DeferredSlotFree> deferred_free_material_ids;
	DynamicStorageBuffer gpu_materials;
	bool materials_dirty = false;

	LocalVector<ShaderEntry *> shaders;
	HashMap<RID, uint32_t> shader_indices;
	HashMap<RID, MaterialEntry> material_entries;
	uint64_t last_bridge_revision = 0;
	uint64_t last_tex_gen = 0;
	uint64_t last_tex_array_gen = 0;
	uint64_t last_tex_3d_gen = 0;
	uint64_t mat_structural_version = 1;

	LocalVector<InstanceRecord *> all_records;
	LocalVector<uint32_t> dirty_instance_indices;
	LocalVector<InstanceData> dirty_instance_data;
	LocalVector<uint32_t> dirty_draw_indices;
	LocalVector<GPUDrawRecord> dirty_draw_data;
	DynamicStorageBuffer scatter_inst_indices_buf;
	DynamicStorageBuffer scatter_inst_data_buf;
	DynamicStorageBuffer scatter_draw_indices_buf;
	DynamicStorageBuffer scatter_draw_data_buf;

	// Per-view frame culling & indirect buffers.
	uint64_t current_frame = 0;
	uint64_t view_serial = 0;
	uint32_t next_particle_sort_id = 1;
	bool camera_mirrored = false;
	Vector3 camera_position;
	Vector3 camera_forward;
	Vector3 camera_up = Vector3(0, 1, 0);
	LocalVector<ParticlePass::DispatchItem> pending_particle_jobs;
	LocalVector<uint32_t> pending_particle_slot_map;
	DynamicStorageBuffer particle_slot_map_buf;
	uint32_t visible_shading_models = 0;
	uint32_t visible_object_count = 0;
	uint32_t visible_primitive_count = 0;
	uint32_t transparent_object_count = 0;
	uint32_t transparent_primitive_count = 0;
	LocalVector<uint32_t> visible_slots;
	LocalVector<uint32_t> instance_group_starts;
	LocalVector<uint32_t> instance_group_map;
	LocalVector<uint32_t> depth_bucket_max;
	LocalVector<uint32_t> base_bucket_max;
	LocalVector<uint32_t> depth_bucket_offsets;
	LocalVector<uint32_t> base_bucket_offsets;
	LocalVector<ActiveBucket> active_depth_buckets;
	LocalVector<ActiveBucket> active_base_buckets;
	LocalVector<TransparentSortItem> transparent_items;
	LocalVector<uint32_t> trans_sorted_slots;
	LocalVector<TransparentRun> transparent_runs;

	// Per-frame CSM shadow culling & multi-cascade indirect buffers.
	uint64_t shadow_pass_serial = 0;
	uint32_t shadow_layer_cmd_stride = 0;
	uint32_t shadow_layer_bucket_count = 0;
	LocalVector<uint32_t> shadow_slots;
	LocalVector<uint32_t> shadow_bucket_max;
	LocalVector<uint32_t> shadow_bucket_offsets;
	LocalVector<ActiveBucket> active_shadow_buckets;
#ifdef TOOLS_ENABLED
	uint64_t frame_render_hash = 0;
#endif

	DynamicStorageBuffer visible_slots_buf;
	DynamicStorageBuffer instance_group_map_buf;
	DynamicStorageBuffer depth_bucket_offsets_buf;
	DynamicStorageBuffer base_bucket_offsets_buf;
	DynamicStorageBuffer trans_sorted_slots_buf;
	DynamicStorageBuffer shadow_slots_buf;
	DynamicStorageBuffer shadow_bucket_offsets_buf;
	RID depth_indirect_cmds_buf;
	RID base_indirect_cmds_buf;
	RID phase2_candidates_buf;
	RID visible_instance_slots_buf;
	uint32_t cull_slot_capacity = 0;
	uint32_t indirect_cmd_capacity = 0;
	RID trans_indirect_cmds_buf;
	uint32_t trans_indirect_capacity = 0;
	RID shadow_indirect_cmds_buf;
	uint32_t shadow_indirect_capacity = 0;
	RID depth_draw_counts_buf;
	RID base_draw_counts_buf;
	RID cull_counts_buf;
	uint32_t draw_count_capacity = 0;
	RID shadow_draw_counts_buf;
	uint32_t shadow_draw_count_capacity = 0;

	// Small inline cache for mesh material version checks inside tight loop.
	RID last_checked_mesh_rid;
	uint64_t last_checked_mesh_mat_ver = 0;

	uint32_t _alloc_slot();
	void _free_record_slots(InstanceRecord &r_rec);
	void _rebuild_record_slot_cache(InstanceRecord &r_rec);
	void _reclaim_slots();
	uint32_t _alloc_material_id();
	void _free_material_id(uint32_t p_material_id);
	uint32_t _alloc_param_index(ShaderEntry &r_se);
	void _free_param_index(uint32_t p_shader_index, uint32_t p_param_index);
	void _release_material_slots(MaterialEntry &r_entry);
	bool _ensure_slot_buffers(uint32_t p_min_slots);
	bool _ensure_indirect_buffers(uint32_t p_min_cmds, uint32_t p_min_counts, uint32_t p_min_slots = 1);
	bool _ensure_transparent_indirect_buffer(uint32_t p_min_cmds);
	bool _ensure_shadow_indirect_buffers(uint32_t p_min_cmds, uint32_t p_min_counts);
	bool _sync_scene_buffers();
	InstanceRecord *_sync_record(const RenderGeometryInstanceBase &p_instance, InstanceSyncState &r_sync,
			const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant, MaterialSystem &p_bridge, bool p_teleported = false);
	uint32_t _get_or_create_shader_entry(RID p_shader_rid, uint64_t p_version, uint32_t p_param_stride);
	const MaterialEntry &_resolve_material(RID p_material_rid, MaterialSystem &p_bridge);
	void _refresh_dirty_materials(MaterialSystem &p_bridge);
	void _rebuild_record(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance, const Transform3D &p_prev_transform,
			const Basis *p_normal_basis, const real_t *p_determinant, MaterialSystem &p_bridge, bool p_teleported = false);
	void _rebuild_particle_record(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance,
			const ParticlePass::ParticleInfo &p_info, const real_t *p_determinant, MaterialSystem &p_bridge);
	void _queue_particle_expand(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance,
			const Transform3D &p_prev_transform, const ParticlePass::ParticleInfo &p_info);
	void _update_record_transform(InstanceRecord &r_rec, const RenderGeometryInstanceBase &p_instance, const Transform3D &p_prev_transform,
			const Basis *p_normal_basis, const real_t *p_determinant);
	void _scatter_updates();
	void _fill_cull_uniforms(RD::Uniform (&r_uniforms)[15], RID p_frame_buffer, RID p_slots, RID p_offsets_a, RID p_offsets_b,
			RID p_cmds_a, RID p_counts_a, RID p_hzb_tex) const;

public:
	GPUScene() = default;
	~GPUScene();

	void set_skinning_pass(SkinningPass *p_skinning_pass) { skinning_pass = p_skinning_pass; }
	SkinningPass *get_skinning_pass() const { return skinning_pass; }
	void set_particle_pass(ParticlePass *p_particle_pass) { particle_pass = p_particle_pass; }
	ParticlePass *get_particle_pass() const { return particle_pass; }
	GeometryPool &get_geometry_pool() { return geometry_pool; }
	const GeometryPool &get_geometry_pool() const { return geometry_pool; }

	bool prepare();
	void begin_view(uint64_t p_frame, bool p_camera_mirrored, const Vector3 &p_camera_position, const Vector3 &p_camera_forward, MaterialSystem &p_bridge, const Vector3 &p_camera_up = Vector3(0, 1, 0));
	void add_instance(const RenderGeometryInstanceBase &p_instance, InstanceSyncState &r_sync,
			const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant,
			MaterialSystem &p_bridge, bool p_teleported = false);
	void notify_geometry_freed(InstanceSyncState &r_sync);
	bool finalize_and_cull_phase1(RID p_frame_buffer, const CullHZBParams &p_prev_hzb = {});
	bool cull_phase2(RID p_frame_buffer, const CullHZBParams &p_curr_hzb);
	bool cull_transparent(RID p_frame_buffer, const CullHZBParams &p_opaque_hzb = {});

	void begin_shadow_pass();
	// Registers/updates a shadow caster and returns true if it needs CustomPass::FORWARD_SHADOW fallback.
	bool add_shadow_instance(const RenderGeometryInstanceBase &p_instance, InstanceSyncState &r_sync,
			const Transform3D &p_prev_transform, const Basis *p_normal_basis, const real_t *p_determinant,
			MaterialSystem &p_bridge, bool p_teleported = false);
	bool cull_shadow_cascades(RID p_frame_buffer, const LocalVector<ShadowCascadeView> &p_cascades);

	bool has_draws() const { return !visible_slots.is_empty(); }
	bool has_transparent_draws() const { return !transparent_items.is_empty(); }
	bool is_camera_mirrored() const { return camera_mirrored; }
	uint32_t get_visible_shading_models() const { return visible_shading_models; }
	uint32_t get_visible_object_count() const { return visible_object_count; }
	uint32_t get_visible_primitive_count() const { return visible_primitive_count; }
	uint32_t get_transparent_object_count() const { return transparent_object_count; }
	uint32_t get_transparent_primitive_count() const { return transparent_primitive_count; }
	uint32_t get_shadow_layer_cmd_stride_bytes() const { return shadow_layer_cmd_stride * INDIRECT_CMD_SIZE; }
	uint32_t get_shadow_layer_count_stride_bytes() const { return shadow_layer_bucket_count * sizeof(uint32_t); }
	const LocalVector<ActiveBucket> &get_active_depth_buckets() const { return active_depth_buckets; }
	const LocalVector<ActiveBucket> &get_active_base_buckets() const { return active_base_buckets; }
	const LocalVector<TransparentRun> &get_transparent_runs() const { return transparent_runs; }
	const LocalVector<ActiveBucket> &get_active_shadow_buckets() const { return active_shadow_buckets; }

	RID get_instance_buffer() const { return gpu_instances; }
	RID get_draw_buffer() const { return gpu_draws; }
	RID get_visible_instance_buffer() const { return visible_instance_slots_buf; }
	RID get_material_buffer() const { return gpu_materials.get_buffer(); }
	RID get_position_buffer() const { return geometry_pool.get_position_buffer(); }
	RID get_attribute_buffer() const { return geometry_pool.get_attribute_buffer(); }
	RID get_index_array() const { return geometry_pool.get_index_array(); }
	RID get_depth_indirect_buffer() const { return depth_indirect_cmds_buf; }
	RID get_depth_count_buffer() const { return depth_draw_counts_buf; }
	RID get_base_indirect_buffer() const { return base_indirect_cmds_buf; }
	RID get_base_count_buffer() const { return base_draw_counts_buf; }
	RID get_transparent_indirect_buffer() const { return trans_indirect_cmds_buf; }
	RID get_shadow_indirect_buffer() const { return shadow_indirect_cmds_buf; }
	RID get_shadow_count_buffer() const { return shadow_draw_counts_buf; }
#ifdef TOOLS_ENABLED
	uint64_t get_render_hash(uint64_t p_hash) const;
#endif
};

} // namespace yutrel
