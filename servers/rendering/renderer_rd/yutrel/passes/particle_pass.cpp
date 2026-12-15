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

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/particles_storage.h"
#include "servers/rendering/renderer_rd/yutrel/geometry_pool.h"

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
constexpr uint32_t TRAIL_BOUNDS_STRIDE = 32;
constexpr uint32_t MAX_TRAILS_PER_SURFACE = 65535; // One workgroup per particle.

} // namespace

ParticlePass::~ParticlePass() {
	for (const auto &entry : trails) {
		for (const TrailSurface &surface : entry.value) {
			if (surface.bounds.is_valid()) {
				RD::get_singleton()->free_rid(surface.bounds);
			}
		}
	}
	if (dummy_buffer.is_valid()) {
		RD::get_singleton()->free_rid(dummy_buffer);
	}
	if (dummy_output.is_valid()) {
		RD::get_singleton()->free_rid(dummy_output);
	}
}

bool ParticlePass::prepare() {
	if (!expand_shader.prepare("vfx/particle_expand.slang", nullptr, 0)) {
		return false;
	}
	if (dummy_buffer.is_null()) {
		Vector<uint8_t> zeros;
		zeros.resize_initialized(64);
		dummy_buffer = RD::get_singleton()->storage_buffer_create(64, zeros);
		ERR_FAIL_COND_V(dummy_buffer.is_null(), false);
		RD::get_singleton()->set_resource_name(dummy_buffer, "Yutrel Particle Expand Dummy SSBO");
	}
	// RenderingDevice tracks read and read/write bindings separately within a list.
	if (dummy_output.is_null()) {
		dummy_output = RD::get_singleton()->storage_buffer_create(64);
		ERR_FAIL_COND_V(dummy_output.is_null(), false);
		RD::get_singleton()->set_resource_name(dummy_output, "Yutrel Particle Expand Dummy Output");
	}
	return true;
}

void ParticlePass::_release_surface(TrailSurface &r_surface, GeometryPool &p_pool) {
	if (r_surface.capacity) {
		p_pool.free_dynamic_vertices(r_surface.offset, r_surface.capacity);
		allocated_vertices -= r_surface.capacity;
		r_surface.capacity = 0;
	}
	if (r_surface.bounds.is_valid()) {
		RD::get_singleton()->free_rid(r_surface.bounds);
		r_surface.bounds = RID();
	}
}

void ParticlePass::release_trails(const RenderGeometryInstanceBase *p_instance, GeometryPool &p_pool) {
	if (LocalVector<TrailSurface> *surfaces = trails.getptr(p_instance)) {
		for (TrailSurface &surface : *surfaces) {
			_release_surface(surface, p_pool);
		}
		trails.erase(p_instance);
	}
}

void ParticlePass::begin_view(uint64_t p_frame, GeometryPool &p_pool, RID p_view_target, bool p_wants_motion) {
	++view;
	view_target = p_view_target;
	wants_motion = p_wants_motion;
	view_particles.clear();
	pending_skins.clear();
	if (frame == p_frame) {
		return;
	}
	frame = p_frame;
	// Cull stale draw passes, invisible emitters and meshes removed since the last view.
	LocalVector<const RenderGeometryInstanceBase *> empty;
	for (auto &entry : trails) {
		LocalVector<TrailSurface> &surfaces = entry.value;
		for (uint32_t i = surfaces.size(); i > 0; --i) {
			TrailSurface &surface = surfaces[i - 1];
			if (frame > surface.last_frame + 2) {
				_release_surface(surface, p_pool);
				surfaces.remove_at_unordered(i - 1);
			}
		}
		if (surfaces.is_empty()) {
			empty.push_back(entry.key);
		}
	}
	for (const auto *instance : empty) {
		trails.erase(instance);
	}
}

bool ParticlePass::resolve_particles(const RenderGeometryInstanceBase &p_instance, const Vector3 &p_camera_forward, const Vector3 &p_camera_up,
		bool p_teleported, ParticleInfo &r_info) {
	if (const ParticleInfo *cached = get_view_particles(p_instance)) {
		r_info = *cached;
		return true;
	}
	const RID particles_rid = p_instance.data->base;
	r_info = {};
	auto *ps = RendererRD::ParticlesStorage::get_singleton();
	if (!ps || particles_rid.is_null()) {
		return false;
	}
	if (ps->particles_get_mode(particles_rid) != RSE::PARTICLES_MODE_3D) {
		return false;
	}
	if (ps->particles_is_inactive(particles_rid)) {
		return false;
	}
	const bool bootstrap = ps->particles_get_frame_counter(particles_rid) == 0;
	if (bootstrap) {
		// Bootstrap newly visible particles before their first draw (mirrors ForwardClustered).
		ps->particles_request_process(particles_rid);
		ps->update_particles();
	}

	uint32_t trail_divisor = 1;
	const uint32_t total_amount = ps->particles_get_amount(particles_rid, trail_divisor);
	if (total_amount == 0 || trail_divisor == 0) {
		return false;
	}
	// A shared World3D can be collected several times with different billboard axes.
	ps->particles_set_view_axis(particles_rid, -p_camera_forward, p_camera_up);

	const RID inst_buf = ps->particles_get_instance_buffer(particles_rid);
	if (inst_buf.is_null()) {
		return false;
	}

	uint32_t curr_off = 0;
	uint32_t prev_off = 0;
	ps->particles_get_instance_buffer_motion_vectors_offsets(particles_rid, curr_off, prev_off);

	const uint64_t buf_bytes = RD::get_singleton()->buffer_get_size(inst_buf);
	const uint64_t max_entries = buf_bytes / PARTICLE_3D_INSTANCE_STRIDE;
	if (max_entries == 0 || uint64_t(curr_off) >= max_entries) {
		return false;
	}
	const bool valid_offsets = uint64_t(prev_off) + total_amount <= max_entries && uint64_t(curr_off) + total_amount <= max_entries;
	if (!valid_offsets) {
		prev_off = curr_off;
	}
	const uint32_t clamped_count = uint32_t(MIN(uint64_t(total_amount), max_entries - uint64_t(curr_off))) / trail_divisor;
	if (clamped_count == 0) {
		return false;
	}
	if (trail_divisor > 1 && clamped_count > MAX_TRAILS_PER_SURFACE) {
		WARN_PRINT_ONCE("Yutrel: skipping particle trails exceeding the per-surface dispatch limit.");
		return false;
	}

	r_info.instance_buffer = inst_buf;
	r_info.count = clamped_count;
	r_info.trail_divisor = trail_divisor;
	r_info.curr_offset = curr_off;
	r_info.prev_offset = prev_off;
	r_info.frame_counter = ps->particles_get_frame_counter(particles_rid);
	r_info.use_local_coords = ps->particles_is_using_local_coords(particles_rid) != 0;
	r_info.draw_order = ps->particles_get_draw_order(particles_rid);
	r_info.allow_history = valid_offsets && !bootstrap && !p_teleported && r_info.draw_order == RSE::PARTICLES_DRAW_ORDER_INDEX;
	if (trail_divisor > 1 && !r_info.allow_history) {
		r_info.prev_offset = curr_off;
	}
	view_particles.insert(&p_instance, r_info);
	return true;
}

ParticlePass::DispatchItem ParticlePass::make_dispatch(const RenderGeometryInstanceBase &p_instance, const Transform3D &p_prev_transform,
		const ParticleInfo &p_info, RID p_mesh, uint32_t p_surface, GeometryPool &p_pool) {
	DispatchItem item;
	item.src_instance_buffer = p_info.instance_buffer;
	ExpandJob &job = item.job;
	RendererRD::MaterialStorage::store_transform_transposed_3x4(p_instance.transform, &job.emitter_model[0][0]);
	RendererRD::MaterialStorage::store_transform_transposed_3x4(p_prev_transform, &job.prev_emitter_model[0][0]);
	job.particle_count = p_info.count;
	job.src_curr_offset = p_info.curr_offset;
	job.src_prev_offset = p_info.prev_offset;
	job.trail_divisor = p_info.trail_divisor;
	if (p_info.use_local_coords) {
		job.job_flags |= JOB_USE_LOCAL_COORDS;
	}
	if (p_info.curr_offset != p_info.prev_offset) {
		job.job_flags |= JOB_HAS_PREV_BUFFER;
	}
	if (p_info.trail_divisor > 1 && !_queue_trail(item, p_instance, p_info, p_mesh, p_surface, p_pool)) {
		// GPUScene slots persist across views. Explicitly kill them on an allocation failure.
		job.job_flags |= JOB_DISABLED;
	}
	return item;
}

bool ParticlePass::_queue_trail(DispatchItem &r_item, const RenderGeometryInstanceBase &p_instance, const ParticleInfo &p_info, RID p_mesh,
		uint32_t p_surface, GeometryPool &p_pool) {
	auto *meshes = RendererRD::MeshStorage::get_singleton();
	void *surface = meshes->mesh_get_surface(p_mesh, p_surface);
	if (!surface) {
		return false;
	}
	const uint64_t format = meshes->mesh_surface_get_format(surface);
	constexpr uint64_t skin_format = RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS;
	if ((format & skin_format) != skin_format) {
		// Rigid draw passes on the same emitter follow only the head.
		return true;
	}
	const GeometryPool::MeshEntry *mesh = p_pool.ensure_mesh(p_mesh);
	if (!mesh || p_surface >= mesh->surfaces.size() || !mesh->surfaces[p_surface].valid) {
		return false;
	}
	const GeometryPool::SurfaceRange &range = mesh->surfaces[p_surface];
	const RID skin = meshes->mesh_surface_get_skin_buffer(surface);
	const uint32_t stride = (format & RSE::ARRAY_FLAG_USE_8_BONE_WEIGHTS) ? 8u : 4u;
	if (skin.is_null() || uint64_t(range.vertex_count) * stride * sizeof(uint32_t) > meshes->mesh_surface_get_skin_buffer_size(surface)) {
		return false;
	}

	ExpandJob &job = r_item.job;
	LocalVector<TrailSurface> &surfaces = trails[&p_instance];
	TrailSurface *state = nullptr;
	bool shared_view = false;
	for (TrailSurface &candidate : surfaces) {
		if (candidate.mesh != p_mesh || candidate.surface != p_surface) {
			continue;
		}
		if (candidate.target == view_target) {
			state = &candidate;
		} else if (candidate.last_frame + 1 >= frame) {
			shared_view = true;
		}
	}
	if (!state) {
		surfaces.push_back(TrailSurface{});
		state = &surfaces[surfaces.size() - 1];
		state->mesh = p_mesh;
		state->surface = p_surface;
		state->target = view_target;
	}

	// All material passes and shadow cascades share a single deformation per view.
	if (state->last_view != view) {
		const bool index_order = p_info.draw_order == RSE::PARTICLES_DRAW_ORDER_INDEX;
		const bool continuous = state->index_order && state->local_coords == p_info.use_local_coords &&
				state->divisor == job.trail_divisor && state->source == r_item.src_instance_buffer && state->pool_version == mesh->pool_version &&
				state->count == job.particle_count && (state->last_frame == frame ? state->history_valid : state->last_frame + 1 == frame);
		// Native history can contain a different viewport's billboard orientation.
		// Keep the previous deformed range for shared views and Yutrel-only upscaling.
		const bool native_history = (job.job_flags & JOB_HAS_PREV_BUFFER) && !shared_view;
		const bool double_buffer = native_history || (wants_motion && index_order);
		const uint64_t vertices = uint64_t(job.particle_count) * range.vertex_count;
		const uint64_t required = vertices * (double_buffer ? 2u : 1u);
		const bool resize = state->capacity != required || state->count != job.particle_count;
		const bool has_prev = continuous && p_info.allow_history && double_buffer && (!resize || native_history);
		if (resize) {
			_release_surface(*state, p_pool);
			if (required > TRAIL_VERTEX_BUDGET - allocated_vertices) {
				WARN_PRINT_ONCE("Yutrel: skipping particle trail surface exceeding the dynamic vertex budget.");
				return false;
			}
			RD *rd = RD::get_singleton();
			if (pool_limit == 0) {
				// GeometryPool doubles capacity. Bound even the rounded attribute buffer.
				const uint64_t limit = MIN(rd->limit_get(RD::LIMIT_MAX_STORAGE_BUFFER_SIZE), uint64_t(1) << 30);
				pool_limit = 1;
				while (uint64_t(pool_limit) * 2 * GeometryPool::ATTRIBUTE_STRIDE <= limit) {
					pool_limit *= 2;
				}
			}
			state->offset = p_pool.allocate_dynamic_vertices(uint32_t(required), pool_limit);
			if (state->offset == UINT32_MAX) {
				WARN_PRINT_ONCE("Yutrel: skipping particle trail surface exceeding the geometry buffer limit.");
				return false;
			}
			state->capacity = uint32_t(required);
			allocated_vertices += state->capacity;
			state->bounds = rd->storage_buffer_create(job.particle_count * TRAIL_BOUNDS_STRIDE);
			if (state->bounds.is_null()) {
				_release_surface(*state, p_pool);
				return false;
			}
			rd->set_resource_name(state->bounds, "Yutrel Particle Trail Bounds");
		}
		if (resize || !double_buffer) {
			state->curr_vertex = state->offset;
		} else if (state->last_frame != frame) {
			state->curr_vertex = state->curr_vertex == state->offset ? state->offset + uint32_t(vertices) : state->offset;
		}
		const uint32_t other = state->curr_vertex == state->offset ? state->offset + uint32_t(vertices) : state->offset;
		state->prev_vertex = has_prev ? other : state->curr_vertex;
		state->last_view = view;
		state->last_frame = frame;
		state->history_valid = has_prev;
		state->index_order = index_order;
		state->local_coords = p_info.use_local_coords;
		state->divisor = job.trail_divisor;
		state->source = r_item.src_instance_buffer;
		state->pool_version = mesh->pool_version;
		state->count = job.particle_count;
		pending_skins.push_back({ skin, state->source, state->bounds, state->count,
				{ range.first_vertex, range.vertex_count, state->curr_vertex, state->prev_vertex,
						job.src_curr_offset, native_history ? job.src_prev_offset : job.src_curr_offset, job.trail_divisor, stride } });
	}
	r_item.trail_bounds = state->bounds;
	job.vertex_count = range.vertex_count;
	job.curr_vertex = state->curr_vertex;
	job.prev_vertex = state->prev_vertex;
	job.base_flags |= InstanceData::HAS_COLOR;
	return true;
}

bool ParticlePass::dispatch_pending(GeometryPool &p_pool) {
	if (pending_skins.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!trail_shader.prepare("vfx/particle_trail_skin.slang", nullptr, 0), false);
	ERR_FAIL_COND_V(!p_pool.ensure_capacity(), false);
	RD *rd = RD::get_singleton();
	const ScopedGpuLabel label("Yutrel Particle Trail Skinning", Color(0.95, 0.65, 0.3));
	const RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, trail_shader.pipeline);
	for (const SkinDispatch &d : pending_skins) {
		const RD::Uniform uniforms[] = {
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_pool.get_position_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_pool.get_attribute_buffer()),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, d.skin),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, d.source),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, d.bounds),
		};
		rd->compute_list_push_descriptors(cl, uniforms, 0);
		rd->compute_list_set_push_constant(cl, &d.params, sizeof(d.params));
		rd->compute_list_dispatch(cl, d.count, 1, 1);
	}
	rd->compute_list_end();
	pending_skins.clear();
	return true;
}

bool ParticlePass::expand(RID p_dst_instances, RID p_dst_slot_indices, RID p_dst_indirect_cmds,
		const LocalVector<DispatchItem> &p_items, RID p_dst_draws) {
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
	const RID indirect_buf = p_dst_indirect_cmds.is_valid() ? p_dst_indirect_cmds : dummy_output;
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
		const RD::Uniform uniforms[] = {
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, item.src_instance_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, jobs_rid),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, slot_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_dst_instances),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, indirect_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_dst_draws.is_valid() ? p_dst_draws : dummy_output),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, item.trail_bounds.is_valid() ? item.trail_bounds : dummy_buffer),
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
