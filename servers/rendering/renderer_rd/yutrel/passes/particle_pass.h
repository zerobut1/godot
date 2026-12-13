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

#include "servers/rendering/renderer_rd/yutrel/gpu_types.h"
#include "servers/rendering/renderer_rd/yutrel/rd_helpers.h"

#include "core/templates/local_vector.h"

namespace yutrel {

// GPU Compute expansion of Godot's ParticlesStorage instance buffers into Yutrel InstanceData buffers
// for both GPUScene (Deferred Opaque / Alpha-Scissor / Transparent / CSM Shadows) and ForwardPass (@domain(forward)).
class ParticlePass {
public:
	enum JobFlags : uint32_t {
		JOB_USE_LOCAL_COORDS = 1u << 0,
		JOB_HAS_PREV_BUFFER = 1u << 1,
		JOB_COMPACT_INDIRECT = 1u << 2,
		JOB_USE_SLOT_MAP = 1u << 3,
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
	};

	static_assert(sizeof(ExpandJob) == 128);
	static_assert(alignof(ExpandJob) == 16);

	struct DispatchItem {
		RID src_instance_buffer;
		ExpandJob job;
	};

	struct ParticleInfo {
		RID instance_buffer;
		uint32_t count = 0;
		uint32_t curr_offset = 0;
		uint32_t prev_offset = 0;
		uint32_t frame_counter = 0;
		bool use_local_coords = false;
		RSE::ParticlesDrawOrder draw_order = RSE::PARTICLES_DRAW_ORDER_INDEX;
	};

private:
	ComputePipeline expand_shader;
	DynamicStorageBuffer job_buffer;
	RID dummy_buffer;

public:
	ParticlePass() = default;
	~ParticlePass();

	bool prepare();

	// Resolves and safely bounds-checks Godot's ParticlesStorage state for a 3D GPUParticles3D RID.
	// Bootstraps frame-0 particles when frame_counter == 0 so first visible frame renders cleanly.
	static bool resolve_particles(RID p_particles_rid, const Vector3 &p_camera_forward, const Vector3 &p_camera_up,
			bool p_has_camera_axes, ParticleInfo &r_info);

	bool expand(RID p_dst_instances, RID p_dst_slot_indices, RID p_dst_indirect_cmds,
			const LocalVector<DispatchItem> &p_items);
};

} // namespace yutrel
