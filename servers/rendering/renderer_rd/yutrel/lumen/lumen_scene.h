/**************************************************************************/
/*  lumen_scene.h                                                       */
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

#include "lumen_binary_heap.h"
#include "lumen_mesh_cards_builder.h"
#include "lumen_surface_cache_allocator.h"
#include "lumen_surface_cache_feedback.h"
#include "lumen_types.h"

#include "core/templates/hash_set.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

#include <memory>

namespace RendererSceneRenderImplementation {

struct IndirectLightingInputs;
struct YutrelSceneInstanceSnapshot;

constexpr uint32_t LUMEN_INVALID_MESH_CARDS_INDEX = UINT32_MAX;

struct LumenSurfaceMipMap {
	LumenMipMapDesc desc;
	uint32_t page_table_offset = 0;
	uint32_t page_count = 0;
	bool locked = false;
};

using LumenCardSharingId = uint64_t;

struct LumenCard {
	LumenCardSharingId sharing_id = UINT64_MAX;
	uint64_t allocation_generation = 0;
	int last_requested_level = -1;
	int sharing_slot = -1;
	LumenCardOBB local;
	LumenCardOBB world;
	Vector3 mesh_cards_origin;
	Vector3 mesh_cards_extent;
	uint32_t instance_slot = UINT32_MAX;
	uint32_t axis_aligned_direction_index = 0;
	bool axis_x_flipped = false;
	Size2i res_level_xy_bias;
	LumenSurfaceMipMap surface_mip_maps[LumenConstants::NUM_RES_LEVELS];
	int min_allocated_res_level = INT32_MAX;
	int max_allocated_res_level = -1;

	void set_transform(const Transform3D &p_transform, const Vector3 &p_scale);
	LumenMipMapDesc get_mip_map_desc(int p_level) const;
	float distance_to(const Vector3 &p_camera) const;
	int desired_locked_level_from_distance(float p_distance, float p_max_distance, uint32_t p_min_resolution) const;
	int desired_locked_level(const Vector3 &p_camera, float p_max_distance, uint32_t p_min_resolution) const;
};

struct LumenVirtualPage {
	uint32_t card_index = UINT32_MAX;
	int res_level = 0;
	Vector4 card_uv_rect;
	LumenSurfaceCacheAllocator::Allocation allocation;
	bool captured = false;
	struct Sample {
		uint32_t page_index = UINT32_MAX;
		Point2i atlas_bias;
		Size2i card_res_level;

		bool operator==(const Sample &p_other) const {
			return page_index == p_other.page_index && atlas_bias == p_other.atlas_bias && card_res_level == p_other.card_res_level;
		}
		bool operator!=(const Sample &p_other) const { return !(*this == p_other); }
	} sample;
};

struct CardPageRenderData {
	uint32_t page_index;
	Rect2i capture_rect;
	int copy_card_index = -1;
	bool copy_axis_x_flipped = false;
	bool resample_last_lighting = false;
};

class LumenScene {
public:
	struct ActiveView {
		uint64_t view_id = 0;
		RID scenario;
		Vector3 origin;
		float max_trace_distance = 0.0f;
		bool ortho = false;
		uint64_t last_seen_frame = 0;
		float frustum_planes[5][4] = {};

		ActiveView() = default;
		explicit ActiveView(const FrameData &p_frame);
	};

private:
	struct SurfaceCacheRequest {
		uint32_t card;
		int level;
		int local_page; // -1 requests the entire locked mip.
		uint32_t distance_bin;
	};
	struct SharingEntry {
		uint64_t cards_variant_id;
		uint32_t card;
		int level;
		bool flipped;
		bool ready = false;
	};
	struct SharingRemoval {
		LumenCardSharingId id;
		int slot;
		bool operator<(const SharingRemoval &p_other) const {
			return id == p_other.id ? slot < p_other.slot : id < p_other.id;
		}
	};
	struct SharingAddition {
		LumenCardSharingId id;
		SharingEntry entry;
		bool operator<(const SharingAddition &p_other) const {
			if (id != p_other.id) {
				return id < p_other.id;
			}
			return entry.level == p_other.entry.level ? entry.card < p_other.entry.card : entry.level > p_other.entry.level;
		}
	};

	struct Requests {
		LocalVector<SurfaceCacheRequest> entries;
		uint32_t histogram[LumenConstants::NUM_DISTANCE_BUCKETS] = {};
		void add(uint32_t p_card, int p_level, int p_page, float p_distance);
	};

	// Reuse contiguous spans without moving live card or virtual page indices.
	struct SpanPool {
		struct Range {
			uint32_t start, count;
		};
		LocalVector<Range> holes;
		uint32_t end = 0;
		uint32_t allocate(uint32_t p_count);
		void release(uint32_t p_start, uint32_t p_count);
	};

	struct PersistentScatterBuffer {
		RID buffer;
		uint32_t capacity = 0;
		DynamicStorageBuffer upload_indices;
		DynamicStorageBuffer upload_data;

		void free_gpu();
		bool ensure_capacity(uint32_t p_required, uint32_t p_stride, const char *p_name);
	};

	// O(1) deduplicated dirty index list (matches UE TSparseUniqueList).
	struct SparseDirtyList {
		LocalVector<uint32_t> indices;
		LocalVector<uint8_t> present;

		void add(uint32_t p_index);
		void clear();
		void reset();
		bool is_empty() const { return indices.is_empty(); }
	};

	// Compact per-instance culling data (matches UE FLumenPrimitiveGroupCullingInfo).
	struct PrimitiveCullingInfo {
		Vector3 bounds_min;
		Vector3 bounds_max;
		float max_extent = 0.0f;
		bool valid_mesh_cards = false;
		bool cards_active = false;
		bool emissive = false;
	};

	// Compact per-card culling data (matches UE FLumenCardCullingInfo).
	struct CardCullingInfo {
		Vector3 mesh_cards_origin;
		Vector3 mesh_cards_extent;
		float max_card_extent = 0.0f;
		int last_requested_level = -1;
		bool visible = false;
	};

	struct MeshCards {
		LumenMeshCardsDataGPU gpu = {};
		Transform3D transform;
		AABB local_bounds;
		Vector3 scale;
		bool mirrored = false;
		bool emissive = false;
		bool two_sided_foliage = false;
		bool mostly_two_sided = false;
		uint32_t generation = 0;
		uint32_t active_list_index = UINT32_MAX;
		RID mesh;
		uint64_t mesh_version = 0;
		uint64_t cards_version = 0;
		uint64_t cards_variant_id = 0;
		uint64_t material_hash = 0;
		uint64_t transform_hash = 0;
	};

	struct MeshCardsAdd {
		uint32_t slot;
		float dist_sq;
	};
	struct CullTaskOutput {
		LocalVector<MeshCardsAdd> adds;
		LocalVector<uint32_t> removes;
	};
	struct UpdateMeshCardsOutput {
		LocalVector<SurfaceCacheRequest> requests;
		LocalVector<uint32_t> cards_to_hide;
		LocalVector<Vector3> local_views;
		uint32_t histogram[LumenConstants::NUM_DISTANCE_BUCKETS] = {};
	};

	// Keep packet storage at the high-water mark, consuming only this frame's prefix.
	LocalVector<CullTaskOutput> cull_tasks;
	LocalVector<UpdateMeshCardsOutput> mesh_card_tasks;
	LocalVector<MeshCardsAdd> all_adds;
	Requests feedback_requests;
	LocalVector<SurfaceCacheRequest> selected_sorted;

	LocalVector<MeshCards> meshes;
	LocalVector<PrimitiveCullingInfo> primitive_culling_infos;
	LocalVector<uint32_t> active_mesh_card_slots;
	HashSet<uint32_t> pending_card_slots;
	LocalVector<uint32_t> scene_instance_to_mesh_cards;
	SpanPool card_spans, page_spans;
	LocalVector<LumenCard> cards;
	LocalVector<CardCullingInfo> card_culling_infos;
	LocalVector<LumenVirtualPage> pages;
	struct LockedEvalView {
		Vector3 origin;
		float max_trace_distance = 0.0f;
		bool ortho = false;

		bool operator==(const LockedEvalView &p_other) const {
			return origin == p_other.origin && max_trace_distance == p_other.max_trace_distance && ortho == p_other.ortho;
		}
		bool operator!=(const LockedEvalView &p_other) const { return !(*this == p_other); }
	};

	LocalVector<ActiveView> active_views;
	LocalVector<LockedEvalView> last_locked_eval_views;
	bool locked_levels_converged = false;
	bool last_process_had_unsatisfied_locked = false;
	bool has_pending_primitive_ops = false;
	LumenSurfaceCacheAllocator allocator;
	LumenBinaryHeap unlocked_allocation_heap, last_captured_page_heap, pages_to_recapture_heap;
	std::unique_ptr<LumenSurfaceCacheFeedback> feedback;
	HashMap<LumenCardSharingId, LocalVector<SharingEntry>> card_sharing_map;
	HashMap<LumenCardSharingId, LocalVector<int>> free_sharing_slots;
	LocalVector<SharingRemoval> pending_remove_sharing;
	HashSet<uint32_t> pending_add_sharing;
	LocalVector<CardPageRenderData> card_pages_to_render;
	HashSet<uint32_t> dirty_cards;
	uint64_t render_frame = UINT64_MAX;
	uint32_t captures_this_frame = 0;
	uint32_t refresh_pages_this_frame = 0;
	int refresh_texels_this_frame = 0;
	bool compress_requested = false;
	bool reset_required = false;
	uint64_t revision = UINT64_MAX;
	uint64_t mesh_cards_completion_revision = 0;
	int atlas_size = 0;
	bool full_reupload = true;
	SparseDirtyList dirty_gpu_meshes;
	SparseDirtyList dirty_gpu_cards;
	SparseDirtyList dirty_gpu_pages;
	SparseDirtyList dirty_gpu_instances;
	ComputePipeline scatter_shader;
	PersistentScatterBuffer mesh_buffer, card_buffer, page_buffer, table_buffer, instance_buffer;
	RID uniform_buffer, page_lighting_state_buffer;
	uint32_t lighting_state_capacity = 0;
	uint32_t mapped_tiles = 0;
	uint64_t card_mapping_generation = 0;
	LocalVector<uint32_t> lighting_state_resets;
	bool upload_lighting_state();
	LumenSceneUniformsGPU uniforms = {};

	void release_instance(uint32_t p_slot);
	void add_mesh_cards(uint32_t p_slot, const YutrelSceneInstanceSnapshot &p_instance, LumenMeshCardsCache &p_cache, YutrelMaterialBridge &p_bridge, const YutrelRayTracingScene &p_rt_scene);
	void remove_mesh_cards(uint32_t p_slot);
	void sync_instance(uint32_t p_slot, const YutrelSceneInstanceSnapshot &p_instance, LumenMeshCardsCache &p_cache, YutrelMaterialBridge &p_bridge, const YutrelRayTracingScene &p_rt_scene);
	void cull_primitives(const IndirectLightingInputs &p_inputs, LumenMeshCardsCache &p_cache);
	void free_mip(uint32_t p_card_index, int p_level);
	LumenSurfaceMipMap &allocate_mip(uint32_t p_card, int p_level, bool p_lock);
	void unmap_page(uint32_t p_index);
	bool evict_oldest_allocation(uint32_t p_age);
	void update_surface_cache_feedback(Requests &r_requests);
	void process_requests(const LocalVector<SurfaceCacheRequest> &p_sorted_requests, bool p_had_truncated_locked);
	const SharingEntry *find_matching_card_for_copy(const LumenCard &p_card, int p_level) const;
	void remove_card_sharing(LumenCard &r_card);
	void flush_pending_card_sharing();
	void update_sharing_readiness(uint32_t p_card);
	void queue_capture(uint32_t p_index, LumenSurfaceCacheAllocator &r_capture, int p_copy = -1, bool p_flip = false, bool p_resample_lighting = false);
	void map_page(uint32_t p_index, LumenSurfaceMipMap &r_mip);
	void update_card_mip_map_hierarchy(uint32_t p_card_index);
	bool upload_tables();

public:
#ifdef DEV_ENABLED
	struct Stats {
		uint32_t num_locked_pages = 0;
		uint32_t num_hi_res_pages = 0;
		uint32_t num_shared_copies = 0;
		uint32_t num_self_downsamples = 0;
		uint32_t num_evicted_pages = 0;
		uint32_t num_feedback_elements = 0;
		bool compressed_active = false;
	};
	const Stats &get_stats() const { return stats; }
	void log_stats(bool p_compressed);

private:
	bool stats_enabled = false;
	Stats stats;

public:
#endif
	LumenScene();
	~LumenScene();
	bool register_view(uint64_t p_view_id, RID p_scenario, const IndirectLightingInputs &p_inputs, uint64_t p_frame);
	// Registration order, with the current viewport at the back.
	const LocalVector<ActiveView> &get_active_views() const { return active_views; }
	void unregister_view(uint64_t p_view_id);
	void update(const IndirectLightingInputs &p_inputs, LumenMeshCardsCache &p_cache, uint64_t p_view_id = 0);
	bool upload();
	int get_atlas_size() const { return atlas_size; }
	uint64_t get_card_mapping_generation() const { return card_mapping_generation; }
	const LocalVector<CardPageRenderData> &get_captures() const { return card_pages_to_render; }
	LumenSurfaceCacheFeedback &get_feedback() const { return *feedback; }
	uint32_t get_update_frame_index() const { return uniforms.update_frame_index; }
	void invalidate_cache() { reset_required = true; }
	uint32_t page_count() const { return page_spans.end; }
	const LumenVirtualPage &get_page(uint32_t p_index) const { return pages[p_index]; }
	const LumenCard &get_card(uint32_t p_index) const { return cards[p_index]; }
	void mark_captured(uint32_t p_page);

	uint32_t get_mapped_tile_count() const { return mapped_tiles; }
	RID get_page_lighting_state_buffer() const { return page_lighting_state_buffer; }
	RID get_card_buffer() const { return card_buffer.buffer; }
	RID get_mesh_buffer() const { return mesh_buffer.buffer; }
	RID get_page_buffer() const { return page_buffer.buffer; }
	RID get_table_buffer() const { return table_buffer.buffer; }
	RID get_instance_buffer() const { return instance_buffer.buffer; }
	RID get_uniform_buffer() const { return uniform_buffer; }
};

} // namespace RendererSceneRenderImplementation
