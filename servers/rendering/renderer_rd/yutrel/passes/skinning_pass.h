/**************************************************************************/
/*  skinning_pass.h                                                       */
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

#include "../yutrel_geometry_pool.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_geometry_instance.h"

namespace RendererSceneRenderImplementation {

// Pre-Pass GPU Compute Skinning + Blend Shapes.
// Reads rest-pose split-stream vertices from YutrelGeometryPool and writes:
//   1. Ping-pong skinned vertices into YutrelGeometryPool (curr/prev for exact skinned motion vectors)
//   2. Dynamic 64-byte RTVertex stream into a dedicated GPU vertex buffer for zero-readback BLAS Refit
class SkinningPass {
public:
	static constexpr uint32_t RT_VERTEX_STRIDE = 64;
	static constexpr uint32_t INITIAL_RT_VERTEX_CAPACITY = 65536;

	struct SurfaceSlots {
		uint32_t rest_vertex_offset = 0;
		uint32_t vertex_count = 0;
		uint32_t mega_slot[2] = { 0, 0 };
		uint32_t rt_vertex_offset = 0;
		bool valid = false;
	};

	struct InstanceState {
		RID mesh;
		uint64_t mesh_pool_version = 0;
		uint64_t mesh_geometry_version = 0;
		RID skeleton;
		uint64_t skeleton_version = 0;
		RID mesh_instance;
		uint64_t blend_weights_version = 0;
		RSE::BlendShapeMode blend_shape_mode = RSE::BLEND_SHAPE_MODE_NORMALIZED;

		uint32_t curr_ping = 0;
		uint32_t prev_ping = 0;
		uint64_t last_evaluated_frame = UINT64_MAX;
		uint64_t last_skinned_frame = UINT64_MAX;
		uint64_t pose_revision = 0;
		bool has_valid_pose = false;
		bool has_rt_slots = false;

		LocalVector<SurfaceSlots> surfaces;

		uint32_t get_curr_vertex_offset(uint32_t p_surface) const {
			return surfaces[p_surface].mega_slot[curr_ping];
		}
		uint32_t get_prev_vertex_offset(uint32_t p_surface) const {
			return surfaces[p_surface].mega_slot[prev_ping];
		}
		uint32_t get_rt_vertex_offset(uint32_t p_surface) const {
			return surfaces[p_surface].rt_vertex_offset;
		}
	};

	using ReallocateCallback = void (*)(void *p_userdata);

private:
	struct Range {
		uint32_t offset = 0;
		uint32_t count = 0;
	};

	struct DeferredFree {
		Range range;
		uint64_t free_frame = 0;
	};

	class RangeAllocator {
		LocalVector<Range> free_ranges;
		LocalVector<DeferredFree> deferred_frees;
		uint32_t used_end = 0;

	public:
		uint32_t allocate(uint32_t p_count);
		void free_deferred(Range p_range, uint64_t p_frame);
		void reclaim(uint64_t p_current_frame);
		uint32_t get_used_end() const { return used_end; }
		void clear();
	};

	struct PendingDispatch {
		RID src_skin;
		RID skeleton_buffer;
		RID src_blend_shapes;
		RID blend_weights;
		uint32_t vertex_count = 0;
		uint32_t rest_vertex_offset = 0;
		uint32_t dst_vertex_offset = 0;
		uint32_t dst_rt_vertex_offset = 0;
		uint32_t flags = 0;
		uint32_t bone_count = 0;
		uint32_t skin_stride = 0;
		uint32_t skin_weight_offset = 0;
		uint32_t blend_shape_count = 0;
		uint32_t bs_nt_words = 0;
	};

	ComputePipeline skinning_shader;
	RID rt_vertex_pool;
	RID rt_dummy_vertex_buffer;
	uint32_t rt_vertex_capacity = 0;
	uint64_t current_frame = 0;
	bool rt_supported = false;
	bool rt_checked = false;

	RangeAllocator rt_vertex_allocator;
	HashMap<const RenderGeometryInstanceBase *, InstanceState *> instances;
	LocalVector<PendingDispatch> pending_dispatches;

	ReallocateCallback on_rt_pool_will_reallocate = nullptr;
	void *reallocate_userdata = nullptr;

	bool _is_rt_supported();
	bool _ensure_rt_dummy_buffer();
	bool _ensure_rt_vertex_pool(uint32_t p_min_vertices);
	void _release_instance_slots(InstanceState &p_state, YutrelGeometryPool *p_pool);

public:
	SkinningPass() = default;
	~SkinningPass();

	static bool is_dynamic_skinned_instance(const RenderGeometryInstanceBase &p_instance);

	void set_rt_pool_reallocate_callback(ReallocateCallback p_callback, void *p_userdata);
	bool prepare();
	void begin_frame(uint64_t p_frame);

	// Ensures ping-pong mega-buffer & dynamic RT slots for a skinned/blend-shaped instance and
	// schedules compute skinning if the pose changed since its last evaluation.
	// Returns nullptr for rigid instances (and frees stale state if skeleton was detached).
	const InstanceState *ensure_instance(const RenderGeometryInstanceBase &p_instance, bool p_teleported, YutrelGeometryPool &p_pool);

	const InstanceState *get_instance_state(const RenderGeometryInstanceBase *p_instance) const;

	bool has_pending() const { return !pending_dispatches.is_empty(); }
	bool dispatch_pending(YutrelGeometryPool &p_pool);

	void notify_geometry_freed(const RenderGeometryInstanceBase *p_instance, YutrelGeometryPool &p_pool);

	RID get_rt_vertex_buffer();
	bool has_active_rt_pool() const { return rt_vertex_pool.is_valid(); }
};

} // namespace RendererSceneRenderImplementation
