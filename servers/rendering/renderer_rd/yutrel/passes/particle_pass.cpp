/**************************************************************************/
/*  particle_pass.cpp                                                     */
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

#include "particle_pass.h"

#include "servers/rendering/renderer_rd/storage_rd/particles_storage.h"

namespace yutrel {

namespace {

struct ParticleExpandPush {
	uint32_t job_index = 0;
	uint32_t particle_count = 0;
	uint32_t pad0 = 0;
	uint32_t pad1 = 0;
};

static_assert(sizeof(ParticleExpandPush) == 16);

// 3D particle instance layout in particles_copy.glsl: 3x vec4 transform + vec4 color + vec4 custom = 80 bytes.
constexpr uint64_t PARTICLE_3D_INSTANCE_STRIDE = 5u * 4u * sizeof(float);

} // namespace

ParticlePass::~ParticlePass() {
	if (dummy_buffer.is_valid()) {
		RD::get_singleton()->free_rid(dummy_buffer);
	}
}

bool ParticlePass::prepare() {
	if (!expand_shader.prepare("particle_expand.slang", nullptr, 0)) {
		return false;
	}
	if (dummy_buffer.is_null()) {
		Vector<uint8_t> zeros;
		zeros.resize_initialized(64);
		dummy_buffer = RD::get_singleton()->storage_buffer_create(64, zeros);
		ERR_FAIL_COND_V(dummy_buffer.is_null(), false);
		RD::get_singleton()->set_resource_name(dummy_buffer, "Yutrel Particle Expand Dummy SSBO");
	}
	return true;
}

bool ParticlePass::resolve_particles(RID p_particles_rid, const Vector3 &p_camera_forward, const Vector3 &p_camera_up,
		bool p_has_camera_axes, ParticleInfo &r_info) {
	r_info = {};
	auto *ps = RendererRD::ParticlesStorage::get_singleton();
	if (!ps || p_particles_rid.is_null()) {
		return false;
	}
	if (ps->particles_get_mode(p_particles_rid) != RSE::PARTICLES_MODE_3D) {
		return false;
	}
	if (ps->particles_is_inactive(p_particles_rid)) {
		return false;
	}
	if (ps->particles_get_frame_counter(p_particles_rid) == 0) {
		// Bootstrap newly visible particles before their first draw (mirrors ForwardClustered).
		ps->particles_request_process(p_particles_rid);
		ps->update_particles();
		if (p_has_camera_axes) {
			ps->particles_set_view_axis(p_particles_rid, -p_camera_forward, p_camera_up);
		}
	}

	uint32_t trail_divisor = 1;
	const uint32_t total_amount = ps->particles_get_amount(p_particles_rid, trail_divisor);
	if (total_amount == 0) {
		return false;
	}

	const RID inst_buf = ps->particles_get_instance_buffer(p_particles_rid);
	if (inst_buf.is_null()) {
		return false;
	}

	uint32_t curr_off = 0;
	uint32_t prev_off = 0;
	ps->particles_get_instance_buffer_motion_vectors_offsets(p_particles_rid, curr_off, prev_off);

	const uint64_t buf_bytes = RD::get_singleton()->buffer_get_size(inst_buf);
	const uint64_t max_entries = buf_bytes / PARTICLE_3D_INSTANCE_STRIDE;
	if (max_entries == 0 || uint64_t(curr_off) >= max_entries) {
		return false;
	}
	if (uint64_t(prev_off) >= max_entries || uint64_t(prev_off) + total_amount > max_entries) {
		prev_off = curr_off;
	}
	const uint32_t clamped_count = uint32_t(MIN(uint64_t(total_amount), max_entries - uint64_t(curr_off)));
	if (clamped_count == 0) {
		return false;
	}

	r_info.instance_buffer = inst_buf;
	r_info.count = clamped_count;
	r_info.curr_offset = curr_off;
	r_info.prev_offset = prev_off;
	r_info.frame_counter = ps->particles_get_frame_counter(p_particles_rid);
	r_info.use_local_coords = ps->particles_is_using_local_coords(p_particles_rid) != 0;
	r_info.draw_order = ps->particles_get_draw_order(p_particles_rid);
	return true;
}

bool ParticlePass::expand(RID p_dst_instances, RID p_dst_slot_indices, RID p_dst_indirect_cmds,
		const LocalVector<DispatchItem> &p_items) {
	if (p_items.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(p_dst_instances.is_null(), false);
	ERR_FAIL_COND_V(!prepare(), false);

	LocalVector<ExpandJob> jobs;
	jobs.reserve(p_items.size());
	for (const DispatchItem &item : p_items) {
		jobs.push_back(item.job);
	}
	ERR_FAIL_COND_V(!job_buffer.upload(jobs, "Yutrel Particle Expand Jobs"), false);

	const RID slot_buf = p_dst_slot_indices.is_valid() ? p_dst_slot_indices : dummy_buffer;
	const RID indirect_buf = p_dst_indirect_cmds.is_valid() ? p_dst_indirect_cmds : dummy_buffer;
	const RID jobs_rid = job_buffer.get_buffer();

	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel GPU Particle Expand", Color(0.95, 0.75, 0.3));
	const RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, expand_shader.pipeline);
	for (uint32_t idx = 0; idx < p_items.size(); ++idx) {
		const DispatchItem &item = p_items[idx];
		if (item.src_instance_buffer.is_null() || item.job.particle_count == 0) {
			continue;
		}
		const RD::Uniform uniforms[5] = {
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, item.src_instance_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, jobs_rid),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, slot_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_dst_instances),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, indirect_buf),
		};
		const ParticleExpandPush push = { idx, item.job.particle_count, 0u, 0u };
		rd->compute_list_push_descriptors(cl, uniforms, 0);
		rd->compute_list_set_push_constant(cl, &push, sizeof(push));
		rd->compute_list_dispatch(cl, (item.job.particle_count + 63u) / 64u, 1u, 1u);
	}
	rd->compute_list_end();
	return true;
}

} // namespace yutrel
