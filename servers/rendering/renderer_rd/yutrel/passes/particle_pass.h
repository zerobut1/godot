/**************************************************************************/
/*  particle_pass.h                                                       */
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

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

class RenderGeometryInstanceBase;

namespace yutrel {

class GeometryPool;

// Expands native particle instances for GPUScene, forward draws and custom shadows.
// Trails share one skinned GeometryPool range per emitter surface and view.
class ParticlePass {
public:
	// 64 MiB across both mega streams, including any previous-frame ranges.
	static constexpr uint32_t TRAIL_VERTEX_BUDGET = 1u << 20;

	enum JobFlags : uint32_t {
		JOB_USE_LOCAL_COORDS = 1u << 0,
		JOB_HAS_PREV_BUFFER = 1u << 1,
		JOB_COMPACT_INDIRECT = 1u << 2,
		JOB_USE_SLOT_MAP = 1u << 3,
		JOB_PER_PARTICLE_INDIRECT = 1u << 4,
		JOB_DISABLED = 1u << 5,
	};

	struct alignas(16) ExpandJob {
		float emitter_model[3][4] = {};
		float prev_emitter_model[3][4] = {};
		uint32_t particle_count = 0;
		uint32_t src_curr_offset = 0;
		uint32_t src_prev_offset = 0;
		uint32_t dst_base = 0;
		uint32_t material_id = 0;
		uint32_t base_flags = 0;
		uint32_t job_flags = 0;
		uint32_t indirect_cmd_index = 0;
		uint32_t trail_divisor = 1;
		uint32_t vertex_count = 0;
		uint32_t curr_vertex = 0;
		uint32_t prev_vertex = 0;
	};

	static_assert(sizeof(ExpandJob) == 144);
	static_assert(alignof(ExpandJob) == 16);

	struct DispatchItem {
		RID src_instance_buffer;
		ExpandJob job;
		RID trail_bounds;
	};

	struct ParticleInfo {
		RID instance_buffer;
		uint32_t count = 0;
		uint32_t trail_divisor = 1;
		uint32_t curr_offset = 0;
		uint32_t prev_offset = 0;
		uint32_t frame_counter = 0;
		bool use_local_coords = false;
		bool allow_history = false;
		RSE::ParticlesDrawOrder draw_order = RSE::PARTICLES_DRAW_ORDER_INDEX;
	};

private:
	struct TrailSurface {
		RID mesh;
		RID source;
		RID bounds;
		RID target;
		uint32_t surface = 0;
		uint32_t count = 0;
		uint32_t divisor = 0;
		uint32_t offset = 0;
		uint32_t capacity = 0;
		uint32_t curr_vertex = 0;
		uint32_t prev_vertex = 0;
		uint64_t pool_version = 0;
		uint64_t last_view = 0;
		uint64_t last_frame = 0;
		bool history_valid = false;
		bool index_order = false;
		bool local_coords = false;
	};

	struct SkinDispatch {
		RID skin;
		RID source;
		RID bounds;
		uint32_t count;
		struct Params {
			uint32_t rest_vertex;
			uint32_t vertex_count;
			uint32_t curr_vertex;
			uint32_t prev_vertex;
			uint32_t curr_offset;
			uint32_t prev_offset;
			uint32_t trail_divisor;
			uint32_t skin_stride;
		} params;
	};
	static_assert(sizeof(SkinDispatch::Params) == 32);

	HashMap<const RenderGeometryInstanceBase *, LocalVector<TrailSurface>> trails;
	HashMap<const RenderGeometryInstanceBase *, ParticleInfo> view_particles;
	LocalVector<SkinDispatch> pending_skins;
	uint64_t frame = 0;
	uint64_t view = 0;
	RID view_target;
	bool wants_motion = false;
	uint32_t allocated_vertices = 0;
	uint32_t pool_limit = 0;
	ComputePipeline trail_shader;
	ComputePipeline expand_shader;
	DynamicStorageBuffer job_buffer;
	RID dummy_buffer;
	RID dummy_output;

	void _release_surface(TrailSurface &r_surface, GeometryPool &p_pool);
	bool _queue_trail(DispatchItem &r_item, const RenderGeometryInstanceBase &p_instance, const ParticleInfo &p_info, RID p_mesh,
			uint32_t p_surface, GeometryPool &p_pool);

public:
	ParticlePass() = default;
	~ParticlePass();

	bool prepare();
	void begin_view(uint64_t p_frame, GeometryPool &p_pool, RID p_view_target, bool p_wants_motion);
	void release_trails(const RenderGeometryInstanceBase *p_instance, GeometryPool &p_pool);

	// Resolves and safely bounds-checks Godot's ParticlesStorage state for a 3D GPUParticles3D RID.
	// Bootstraps frame-0 particles when frame_counter == 0 so first visible frame renders cleanly.
	bool resolve_particles(const RenderGeometryInstanceBase &p_instance, const Vector3 &p_camera_forward, const Vector3 &p_camera_up,
			bool p_teleported, ParticleInfo &r_info);
	const ParticleInfo *get_view_particles(const RenderGeometryInstanceBase &p_instance) const { return view_particles.getptr(&p_instance); }
	DispatchItem make_dispatch(const RenderGeometryInstanceBase &p_instance, const Transform3D &p_prev_transform,
			const ParticleInfo &p_info, RID p_mesh, uint32_t p_surface, GeometryPool &p_pool);
	bool dispatch_pending(GeometryPool &p_pool);

	bool expand(RID p_dst_instances, RID p_dst_slot_indices, RID p_dst_indirect_cmds,
			const LocalVector<DispatchItem> &p_items, RID p_dst_draws = RID());
};

} // namespace yutrel
