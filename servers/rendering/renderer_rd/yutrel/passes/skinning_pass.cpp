/**************************************************************************/
/*  skinning_pass.cpp                                                     */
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

#include "skinning_pass.h"

#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/rendering_server_globals.h"

namespace RendererSceneRenderImplementation {

namespace {

constexpr uint32_t SKIN_HAS_SKELETON = 1u;
constexpr uint32_t SKIN_8_WEIGHTS = 2u;
constexpr uint32_t SKIN_HAS_BLEND_SHAPES = 4u;
constexpr uint32_t SKIN_BS_NORMALIZED = 8u;
constexpr uint32_t SKIN_BS_HAS_NORMAL = 16u;
constexpr uint32_t SKIN_BS_HAS_TANGENT = 32u;
constexpr uint32_t SKIN_WRITE_RT = 64u;

struct SkinningParams {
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
	uint32_t _pad0 = 0;
	uint32_t _pad1 = 0;
};

static_assert(sizeof(SkinningParams) == 48);

} // namespace

uint32_t SkinningPass::RangeAllocator::allocate(uint32_t p_count) {
	if (p_count == 0) {
		return 0;
	}
	for (uint32_t i = 0; i < free_ranges.size(); ++i) {
		if (free_ranges[i].count >= p_count) {
			const uint32_t offset = free_ranges[i].offset;
			if (free_ranges[i].count == p_count) {
				free_ranges.remove_at(i);
			} else {
				free_ranges[i].offset += p_count;
				free_ranges[i].count -= p_count;
			}
			return offset;
		}
	}
	const uint32_t offset = used_end;
	used_end += p_count;
	return offset;
}

void SkinningPass::RangeAllocator::free_deferred(Range p_range, uint64_t p_frame) {
	if (p_range.count == 0) {
		return;
	}
	deferred_frees.push_back({ p_range, p_frame });
}

void SkinningPass::RangeAllocator::reclaim(uint64_t p_current_frame) {
	constexpr uint64_t DEFER_FRAMES = 3;
	uint32_t write = 0;
	for (uint32_t i = 0; i < deferred_frees.size(); ++i) {
		const DeferredFree &df = deferred_frees[i];
		if (p_current_frame < df.free_frame + DEFER_FRAMES) {
			if (write != i) {
				deferred_frees[write] = df;
			}
			++write;
			continue;
		}
		Range r = df.range;
		uint32_t pos = 0;
		while (pos < free_ranges.size() && free_ranges[pos].offset < r.offset) {
			++pos;
		}
		if (pos > 0 && free_ranges[pos - 1].offset + free_ranges[pos - 1].count == r.offset) {
			free_ranges[pos - 1].count += r.count;
			if (pos < free_ranges.size() && free_ranges[pos - 1].offset + free_ranges[pos - 1].count == free_ranges[pos].offset) {
				free_ranges[pos - 1].count += free_ranges[pos].count;
				free_ranges.remove_at(pos);
			}
		} else if (pos < free_ranges.size() && r.offset + r.count == free_ranges[pos].offset) {
			free_ranges[pos].offset = r.offset;
			free_ranges[pos].count += r.count;
		} else {
			free_ranges.insert(pos, r);
		}
	}
	deferred_frees.resize(write);
	while (!free_ranges.is_empty()) {
		const Range &back = free_ranges[free_ranges.size() - 1];
		if (back.offset + back.count == used_end) {
			used_end = back.offset;
			free_ranges.remove_at(free_ranges.size() - 1);
		} else {
			break;
		}
	}
}

void SkinningPass::RangeAllocator::clear() {
	free_ranges.clear();
	deferred_frees.clear();
	used_end = 0;
}

SkinningPass::~SkinningPass() {
	for (KeyValue<const RenderGeometryInstanceBase *, InstanceState *> &kv : instances) {
		if (kv.value) {
			memdelete(kv.value);
		}
	}
	instances.clear();
	RD *rd = RD::get_singleton();
	if (rd) {
		if (rt_vertex_pool.is_valid()) {
			rd->free_rid(rt_vertex_pool);
		}
		if (rt_dummy_vertex_buffer.is_valid()) {
			rd->free_rid(rt_dummy_vertex_buffer);
		}
	}
}

bool SkinningPass::is_dynamic_skinned_instance(const RenderGeometryInstanceBase &p_instance) {
	if (!p_instance.data || p_instance.data->base_type != RSE::INSTANCE_MESH) {
		return false;
	}
	auto *storage = RendererRD::MeshStorage::get_singleton();
	const RID mesh = p_instance.data->base;
	if (mesh.is_null()) {
		return false;
	}
	if (storage->mesh_get_blend_shape_count(mesh) > 0) {
		return true;
	}
	if (p_instance.data->skeleton.is_valid() && storage->mesh_has_bone_weights(mesh)) {
		return true;
	}
	return false;
}

void SkinningPass::set_rt_pool_reallocate_callback(ReallocateCallback p_callback, void *p_userdata) {
	on_rt_pool_will_reallocate = p_callback;
	reallocate_userdata = p_userdata;
}

bool SkinningPass::_is_rt_supported() {
	if (!rt_checked) {
		RD *rd = RD::get_singleton();
		rt_supported = rd && rd->has_feature(RD::SUPPORTS_RAY_QUERY);
		rt_checked = true;
	}
	return rt_supported;
}

bool SkinningPass::_ensure_rt_dummy_buffer() {
	if (rt_dummy_vertex_buffer.is_valid()) {
		return true;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);
	const uint8_t zeros[RT_VERTEX_STRIDE] = {};
	const YutrelScopedLabel init_label("Yutrel Skinning Fallback Init");
	rt_dummy_vertex_buffer = rd->storage_buffer_create(RT_VERTEX_STRIDE, { zeros, RT_VERTEX_STRIDE });
	ERR_FAIL_COND_V(rt_dummy_vertex_buffer.is_null(), false);
	rd->set_resource_name(rt_dummy_vertex_buffer, "Yutrel Dynamic RT Vertex Dummy");
	return true;
}

bool SkinningPass::_ensure_rt_vertex_pool(uint32_t p_min_vertices) {
	if (!_is_rt_supported() || p_min_vertices == 0) {
		return true;
	}
	if (p_min_vertices <= rt_vertex_capacity && rt_vertex_pool.is_valid()) {
		return true;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);

	uint32_t new_cap = MAX(rt_vertex_capacity, INITIAL_RT_VERTEX_CAPACITY);
	while (new_cap < p_min_vertices) {
		new_cap *= 2;
	}

	const RID new_pool = rd->vertex_buffer_create(
			new_cap * RT_VERTEX_STRIDE,
			{},
			RD::BUFFER_CREATION_AS_STORAGE_BIT | RD::BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT | RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT);
	ERR_FAIL_COND_V(new_pool.is_null(), false);
	rd->set_resource_name(new_pool, "Yutrel Dynamic RT Vertex Pool");

	if (rt_vertex_pool.is_valid()) {
		const uint32_t copy_verts = MIN(rt_vertex_capacity, rt_vertex_allocator.get_used_end());
		if (copy_verts > 0) {
			const YutrelScopedLabel label("Yutrel Skinning Grow RT Vertex Pool");
			rd->buffer_copy(rt_vertex_pool, new_pool, 0, 0, copy_verts * RT_VERTEX_STRIDE);
		}
		// Notify YutrelRayTracingScene BEFORE freeing the old pool so it cleans up dynamic BLASes
		// cleanly instead of letting RD dependency cascade invalidate its cached RIDs.
		if (on_rt_pool_will_reallocate) {
			on_rt_pool_will_reallocate(reallocate_userdata);
		}
		rd->free_rid(rt_vertex_pool);
	}

	rt_vertex_pool = new_pool;
	rt_vertex_capacity = new_cap;
	return true;
}

bool SkinningPass::prepare() {
	if (!skinning_shader.prepare("skinning.slang", nullptr, 0)) {
		return false;
	}
	return _ensure_rt_dummy_buffer();
}

void SkinningPass::begin_frame(uint64_t p_frame) {
	if (current_frame != p_frame) {
		current_frame = p_frame;
		rt_vertex_allocator.reclaim(current_frame);
	}
}

void SkinningPass::_release_instance_slots(InstanceState &p_state, YutrelGeometryPool *p_pool) {
	for (const SurfaceSlots &s : p_state.surfaces) {
		if (!s.valid) {
			continue;
		}
		if (p_pool) {
			p_pool->free_dynamic_vertices(s.mega_slot[0], s.vertex_count);
			p_pool->free_dynamic_vertices(s.mega_slot[1], s.vertex_count);
		}
		if (p_state.has_rt_slots) {
			rt_vertex_allocator.free_deferred({ s.rt_vertex_offset, s.vertex_count }, current_frame);
		}
	}
	p_state.surfaces.clear();
	p_state.has_rt_slots = false;
	p_state.has_valid_pose = false;
}

const SkinningPass::InstanceState *SkinningPass::ensure_instance(const RenderGeometryInstanceBase &p_instance, bool p_teleported, YutrelGeometryPool &p_pool) {
	if (!is_dynamic_skinned_instance(p_instance)) {
		// If this instance previously had a skeleton that was detached, release its dynamic slots.
		InstanceState **existing = instances.getptr(&p_instance);
		if (existing && *existing) {
			_release_instance_slots(**existing, &p_pool);
			memdelete(*existing);
			instances.erase(&p_instance);
		}
		return nullptr;
	}

	auto *storage = RendererRD::MeshStorage::get_singleton();
	const RID mesh = p_instance.data->base;
	const RID skeleton = p_instance.data->skeleton;
	const RID mesh_instance = p_instance.mesh_instance;
	const int bs_count_i = storage->mesh_get_blend_shape_count(mesh);
	const uint32_t bs_count = bs_count_i > 0 ? uint32_t(bs_count_i) : 0u;
	const RSE::BlendShapeMode bs_mode = storage->mesh_get_blend_shape_mode(mesh);

	if (bs_count > 0 && mesh_instance.is_valid()) {
		storage->mesh_instance_flush_blend_weights(mesh_instance);
	}

	const YutrelGeometryPool::MeshEntry *pool_mesh = p_pool.ensure_mesh(mesh);
	if (!pool_mesh || pool_mesh->surfaces.is_empty()) {
		return nullptr;
	}

	InstanceState *state = nullptr;
	InstanceState **existing = instances.getptr(&p_instance);
	if (existing && *existing) {
		state = *existing;
	} else {
		state = memnew(InstanceState);
		instances.insert(&p_instance, state);
	}

	const bool want_rt = _is_rt_supported();
	const bool structure_changed =
			state->mesh != mesh ||
			state->mesh_pool_version != pool_mesh->pool_version ||
			state->mesh_geometry_version != pool_mesh->geometry_version ||
			state->surfaces.size() != pool_mesh->surfaces.size() ||
			(want_rt && !state->has_rt_slots);

	if (structure_changed) {
		_release_instance_slots(*state, &p_pool);
		state->mesh = mesh;
		state->mesh_pool_version = pool_mesh->pool_version;
		state->mesh_geometry_version = pool_mesh->geometry_version;
		state->curr_ping = 0;
		state->prev_ping = 0;
		state->last_evaluated_frame = UINT64_MAX;
		state->last_skinned_frame = UINT64_MAX;
		state->has_rt_slots = want_rt;
		state->surfaces.resize_initialized(pool_mesh->surfaces.size());

		for (uint32_t s_idx = 0; s_idx < pool_mesh->surfaces.size(); ++s_idx) {
			const YutrelGeometryPool::SurfaceRange &sr = pool_mesh->surfaces[s_idx];
			if (!sr.valid || sr.vertex_count == 0) {
				continue;
			}
			SurfaceSlots &dst = state->surfaces[s_idx];
			dst.rest_vertex_offset = sr.first_vertex;
			dst.vertex_count = sr.vertex_count;
			dst.mega_slot[0] = p_pool.allocate_dynamic_vertices(sr.vertex_count);
			dst.mega_slot[1] = p_pool.allocate_dynamic_vertices(sr.vertex_count);
			if (want_rt) {
				dst.rt_vertex_offset = rt_vertex_allocator.allocate(sr.vertex_count);
			}
			dst.valid = true;
		}
	}

	const uint64_t skel_ver = skeleton.is_valid() ? storage->skeleton_get_version(skeleton) : 0;
	const uint64_t bw_ver = mesh_instance.is_valid() ? storage->mesh_instance_get_blend_weights_version(mesh_instance) : 0;

	if (state->last_evaluated_frame == current_frame) {
		if (p_teleported) {
			state->prev_ping = state->curr_ping;
		}
		return state;
	}

	const uint64_t prev_evaluated_frame = state->last_evaluated_frame;
	state->last_evaluated_frame = current_frame;

	const bool binding_switched = (state->skeleton != skeleton) || (state->mesh_instance != mesh_instance);
	const bool pose_dirty =
			!state->has_valid_pose ||
			binding_switched ||
			state->skeleton_version != skel_ver ||
			state->blend_weights_version != bw_ver ||
			state->blend_shape_mode != bs_mode;

	if (!pose_dirty) {
		// Paused pose: keep current vertices untouched, zero motion vectors, 0 GPU work.
		state->prev_ping = state->curr_ping;
		return state;
	}

	const bool continuous_history =
			state->has_valid_pose &&
			!p_teleported &&
			!binding_switched &&
			prev_evaluated_frame != UINT64_MAX &&
			(prev_evaluated_frame + 1 == current_frame);

	if (state->has_valid_pose) {
		state->curr_ping ^= 1u;
	} else {
		state->curr_ping = 0;
	}
	state->prev_ping = continuous_history ? (state->curr_ping ^ 1u) : state->curr_ping;

	state->skeleton = skeleton;
	state->skeleton_version = skel_ver;
	state->mesh_instance = mesh_instance;
	state->blend_weights_version = bw_ver;
	state->blend_shape_mode = bs_mode;
	state->has_valid_pose = true;
	state->last_skinned_frame = current_frame;
	state->pose_revision++;

	void *const *mesh_surfaces = nullptr;
	uint32_t mesh_surface_count = 0;
	storage->mesh_get_surfaces(mesh, mesh_surfaces, mesh_surface_count);
	const RID skel_buf = skeleton.is_valid() ? storage->skeleton_get_buffer(skeleton) : RID();
	const uint32_t bone_count = skeleton.is_valid() ? storage->skeleton_get_bone_count_fast(skeleton) : 0u;
	const RID bw_buf = mesh_instance.is_valid() ? storage->mesh_instance_get_blend_weights_buffer(mesh_instance) : RID();

	const uint32_t surface_count = MIN(uint32_t(state->surfaces.size()), mesh_surface_count);
	for (uint32_t s_idx = 0; s_idx < surface_count; ++s_idx) {
		const SurfaceSlots &slots = state->surfaces[s_idx];
		if (!slots.valid) {
			continue;
		}
		void *surface = mesh_surfaces[s_idx];
		const uint64_t format = storage->mesh_surface_get_format(surface);
		const RID skin_buf = storage->mesh_surface_get_skin_buffer(surface);
		const uint32_t skin_buf_size = storage->mesh_surface_get_skin_buffer_size(surface);
		const RID bs_buf = storage->mesh_surface_get_blend_shape_buffer(surface);
		const uint32_t bs_buf_size = storage->mesh_surface_get_blend_shape_buffer_size(surface);

		PendingDispatch d;
		d.vertex_count = slots.vertex_count;
		d.rest_vertex_offset = slots.rest_vertex_offset;
		d.dst_vertex_offset = slots.mega_slot[state->curr_ping];
		d.dst_rt_vertex_offset = slots.rt_vertex_offset;

		if (state->has_rt_slots) {
			d.flags |= SKIN_WRITE_RT;
		}

		// Skeleton skinning setup.
		const bool use_8_weights = (format & RSE::ARRAY_FLAG_USE_8_BONE_WEIGHTS) != 0;
		const uint32_t expected_skin_words = use_8_weights ? 8u : 4u;
		if (skel_buf.is_valid() && bone_count > 0 && (format & RSE::ARRAY_FORMAT_BONES) &&
				skin_buf.is_valid() && skin_buf_size >= slots.vertex_count * expected_skin_words * 4u) {
			d.flags |= SKIN_HAS_SKELETON | (use_8_weights ? SKIN_8_WEIGHTS : 0u);
			d.src_skin = skin_buf;
			d.skeleton_buffer = skel_buf;
			d.bone_count = bone_count;
			d.skin_stride = (skin_buf_size / slots.vertex_count) / 4u;
			d.skin_weight_offset = use_8_weights ? 4u : 2u;
		}

		// Blend shapes setup.
		const bool has_normal = (format & RSE::ARRAY_FORMAT_NORMAL) != 0;
		const bool has_tangent = has_normal && ((format & RSE::ARRAY_FORMAT_TANGENT) != 0);
		const uint32_t bs_nt_words = (has_normal ? 1u : 0u) + (has_tangent ? 1u : 0u);
		const uint64_t required_bs_bytes = uint64_t(bs_count) * uint64_t(slots.vertex_count) * uint64_t(3u + bs_nt_words) * 4ULL;
		if (bs_count > 0 && bs_buf.is_valid() && bw_buf.is_valid() && uint64_t(bs_buf_size) >= required_bs_bytes) {
			d.flags |= SKIN_HAS_BLEND_SHAPES;
			if (bs_mode == RSE::BLEND_SHAPE_MODE_NORMALIZED) {
				d.flags |= SKIN_BS_NORMALIZED;
			}
			if (has_normal) {
				d.flags |= SKIN_BS_HAS_NORMAL;
			}
			if (has_tangent) {
				d.flags |= SKIN_BS_HAS_TANGENT;
			}
			d.src_blend_shapes = bs_buf;
			d.blend_weights = bw_buf;
			d.blend_shape_count = bs_count;
			d.bs_nt_words = bs_nt_words;
		}

		pending_dispatches.push_back(d);
	}

	return state;
}

const SkinningPass::InstanceState *SkinningPass::get_instance_state(const RenderGeometryInstanceBase *p_instance) const {
	const InstanceState *const *existing = instances.getptr(p_instance);
	return existing ? *existing : nullptr;
}

bool SkinningPass::dispatch_pending(YutrelGeometryPool &p_pool) {
	if (pending_dispatches.is_empty()) {
		return true;
	}
	ERR_FAIL_COND_V(!prepare(), false);
	ERR_FAIL_COND_V(!p_pool.ensure_capacity(), false);
	if (rt_vertex_allocator.get_used_end() > 0) {
		ERR_FAIL_COND_V(!_ensure_rt_vertex_pool(rt_vertex_allocator.get_used_end()), false);
	}

	RD *rd = RD::get_singleton();
	const RID mega_pos = p_pool.get_position_buffer();
	const RID mega_att = p_pool.get_attribute_buffer();
	const RID dummy = p_pool.get_dummy_buffer();
	const RID rt_dst = rt_vertex_pool.is_valid() ? rt_vertex_pool : rt_dummy_vertex_buffer;

	const YutrelScopedLabel label("Yutrel SkinningPass", Color(0.75, 0.45, 0.85));
	RENDER_TIMESTAMP("Yutrel SkinningPass");

	const RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, skinning_shader.pipeline);
	for (const PendingDispatch &d : pending_dispatches) {
		const RD::Uniform uniforms[7] = {
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, mega_pos),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, mega_att),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, d.src_skin.is_valid() ? d.src_skin : dummy),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, d.skeleton_buffer.is_valid() ? d.skeleton_buffer : dummy),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, d.src_blend_shapes.is_valid() ? d.src_blend_shapes : dummy),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, d.blend_weights.is_valid() ? d.blend_weights : dummy),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, rt_dst),
		};

		SkinningParams pc;
		pc.vertex_count = d.vertex_count;
		pc.rest_vertex_offset = d.rest_vertex_offset;
		pc.dst_vertex_offset = d.dst_vertex_offset;
		pc.dst_rt_vertex_offset = d.dst_rt_vertex_offset;
		pc.flags = d.flags;
		pc.bone_count = d.bone_count;
		pc.skin_stride = d.skin_stride;
		pc.skin_weight_offset = d.skin_weight_offset;
		pc.blend_shape_count = d.blend_shape_count;
		pc.bs_nt_words = d.bs_nt_words;

		rd->compute_list_push_descriptors(cl, uniforms, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch(cl, (d.vertex_count + 63u) / 64u, 1, 1);
	}
	rd->compute_list_end();
	pending_dispatches.clear();
	return true;
}

void SkinningPass::notify_geometry_freed(const RenderGeometryInstanceBase *p_instance, YutrelGeometryPool &p_pool) {
	InstanceState **existing = instances.getptr(p_instance);
	if (existing && *existing) {
		_release_instance_slots(**existing, &p_pool);
		memdelete(*existing);
		instances.erase(p_instance);
	}
}

RID SkinningPass::get_rt_vertex_buffer() {
	if (rt_vertex_pool.is_valid()) {
		return rt_vertex_pool;
	}
	_ensure_rt_dummy_buffer();
	return rt_dummy_vertex_buffer;
}

} // namespace RendererSceneRenderImplementation
